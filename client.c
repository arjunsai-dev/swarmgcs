#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <signal.h>
#include <time.h>

#include "telemetry.h"
#include "formations.h"

volatile int running = 1;

void handle_signal(int sig) {
    (void)sig;
    running = 0;
}

int main(int argc, char *argv[]) {
    if (argc < 2) {
        printf("Usage: %s <drone_id: A-%c> [server_ip]\n", argv[0], 'A' + MAX_DRONES - 1);
        printf("Example: %s A\n", argv[0]);
        printf("         %s B 192.168.1.100\n", argv[0]);
        return EXIT_FAILURE;
    }

    char drone_id = argv[1][0];
    // Validate drone ID based on MAX_DRONES
    if (drone_id < 'A' || drone_id >= 'A' + MAX_DRONES) {
        printf("Error: Drone ID must be A through %c (MAX_DRONES=%d)\n", 
               'A' + MAX_DRONES - 1, MAX_DRONES);
        return EXIT_FAILURE;
    }

    const char *server_ip = (argc >= 3) ? argv[2] : "127.0.0.1";

    // Signal handling for graceful shutdown
    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    // Seed random number generator
    srand(time(NULL) ^ (getpid() << 16));

    // Create socket
    int sock_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (sock_fd < 0) {
        perror("Socket creation failed");
        return EXIT_FAILURE;
    }

    // Configure server address
    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(SERVER_PORT);

    if (inet_pton(AF_INET, server_ip, &server_addr.sin_addr) <= 0) {
        perror("Invalid server address");
        close(sock_fd);
        return EXIT_FAILURE;
    }

    // Connect to server
    printf("Drone %c connecting to %s:%d...\n", drone_id, server_ip, SERVER_PORT);
    if (connect(sock_fd, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        perror("Connection failed");
        close(sock_fd);
        return EXIT_FAILURE;
    }

    // Initialize drone state
    int drone_index = drone_id - 'A';
    int at_base = 1;  // Start at base, waiting for LAUNCH
    
    // Get our base pad position (start position)
    int base_x, base_y;
    get_base_pad(drone_index, &base_x, &base_y);

    struct Payload payload;
    struct Response response;
    memset(&response, 0, sizeof(response));
    
    payload.type = CLIENT_DRONE;
    payload.id = drone_id;
    payload.current_x = base_x;
    payload.current_y = base_y;  // Start at base (below grid)
    payload.target_x = base_x;   // Target is also base initially
    payload.target_y = base_y;
    payload.battery = 100;
    strcpy(payload.command, CMD_UPDATE);

    // Send initial registration payload
    if (write(sock_fd, &payload, sizeof(payload)) != sizeof(payload)) {
        perror("Failed to send initial payload");
        close(sock_fd);
        return EXIT_FAILURE;
    }

    // Read initial server response to check for rejection
    ssize_t init_bytes = read(sock_fd, &response, sizeof(response));
    if (init_bytes <= 0) {
        printf("Drone %c: Server disconnected during handshake\n", drone_id);
        close(sock_fd);
        return EXIT_FAILURE;
    }
    if (response.status == STATUS_REJECTED) {
        printf("Drone %c: REJECTED - %s\n", drone_id, response.message);
        close(sock_fd);
        return EXIT_FAILURE;
    }
    
    // Connection accepted!
    printf("Drone %c: Connected to GCS!\n", drone_id);
    printf("Drone %c: At base pad (%d,%d), waiting for LAUNCH command...\n",
           drone_id, payload.current_x, payload.current_y);

    int blocked_last_tick = 0;

    // Main telemetry loop
    while (running) {
        // Simulate battery drain (slower when at base)
        if (!at_base && rand() % 100 < 25) {
            payload.battery--;
            if (payload.battery < 0) payload.battery = 0;
        }

        // Calculate movement
        int dx = 0;
        int dy = 0;

        if (!at_base) {
            // Move towards target
            if (payload.current_x < payload.target_x) dx = 1;
            else if (payload.current_x > payload.target_x) dx = -1;

            if (payload.current_y < payload.target_y) dy = 1;
            else if (payload.current_y > payload.target_y) dy = -1;
            
            // Collision avoidance side-stepping
            if (blocked_last_tick) {
                if (dx != 0 && dy == 0) { 
                    dy = (rand() % 2 == 0) ? 1 : -1; 
                    dx = 0;
                } 
                else if (dx == 0 && dy != 0) { 
                    dx = (rand() % 2 == 0) ? 1 : -1; 
                    dy = 0;
                } 
                else if (dx != 0 && dy != 0) { 
                    if (rand() % 2 == 0) dx = 0; 
                    else dy = 0;
                }
                blocked_last_tick = 0; 
            }
        }

        // Apply movement
        payload.current_x += dx;
        payload.current_y += dy;

        // Send telemetry update
        strcpy(payload.command, CMD_UPDATE);
        if (write(sock_fd, &payload, sizeof(payload)) != sizeof(payload)) {
            perror("Failed to send telemetry");
            break;
        }

        // Read server response
        ssize_t bytes = read(sock_fd, &response, sizeof(response));
        if (bytes <= 0) {
            printf("Drone %c: Server disconnected\n", drone_id);
            break;
        }

        // Handle server response
        switch (response.status) {
            case STATUS_LAUNCHED:
            case STATUS_NEW_TARGET:
                // Launch or formation change - update target and take off
                if (at_base) {
                    printf("Drone %c: LAUNCHING! %s\n", drone_id, response.message);
                    at_base = 0;
                } else {
                    printf("Drone %c: %s -> (%d,%d)\n", drone_id, response.message,
                           response.assigned_x, response.assigned_y);
                }
                payload.target_x = response.assigned_x;
                payload.target_y = response.assigned_y;
                break;

            case STATUS_RTB:
                // Return to base
                if (!at_base && payload.current_y < GRID_HEIGHT) {
                    printf("Drone %c: RTB! Returning to pad (%d,%d)\n",
                           drone_id, response.assigned_x, response.assigned_y);
                }
                payload.target_x = response.assigned_x;
                payload.target_y = response.assigned_y;
                
                // Check if landed
                if (payload.current_y >= GRID_HEIGHT) {
                    if (!at_base) {
                        printf("Drone %c: Landed at base. Battery: %d%%\n", 
                               drone_id, payload.battery);
                    }
                    at_base = 1;
                }
                break;
                
            case STATUS_ERROR:
                // Position blocked - revert
                payload.current_x = response.assigned_x;
                payload.current_y = response.assigned_y;
                blocked_last_tick = 1;
                break;

            case STATUS_RECHARGED:
                // Battery recharged by GCS
                payload.battery = response.assigned_x;  // New battery value
                printf("Drone %c: %s (Battery: %d%%)\n", 
                       drone_id, response.message, payload.battery);
                break;
                
            case STATUS_OK:
            default:
                break;
        }

        // Sleep for tick interval
        usleep(TICK_INTERVAL_US);
    }

    close(sock_fd);
    printf("Drone %c: Shutdown complete\n", drone_id);
    return EXIT_SUCCESS;
}
