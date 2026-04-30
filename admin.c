#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <arpa/inet.h>

#include "telemetry.h"
#include "formations.h"

void print_usage(const char *program) {
    printf("SwarmGCS Admin Console\n");
    printf("Usage: %s <command> [server_ip]\n\n", program);
    printf("Commands:\n");
    printf("  LAUNCH     - Launch all drones from base into formation\n");
    printf("  RTB        - Return all drones to base\n");
    printf("  RECHARGE   - Recharge all drones currently at base\n");
    printf("  STATUS     - Get swarm status\n");
    printf("  FORM:n     - Change formation (n = 0-%d)\n", NUM_FORMATIONS - 1);
    printf("  SHUTDOWN   - Shutdown the server\n");
    printf("\nFormations:\n");
    for (int i = 0; i < NUM_FORMATIONS; i++) {
        printf("  %d: %-10s", i, FORMATION_NAMES[i]);
        if ((i + 1) % 4 == 0) printf("\n");
    }
    if (NUM_FORMATIONS % 4 != 0) printf("\n");
    printf("\nWorkflow:\n");
    printf("  1. Start server and drones (all start at base)\n");
    printf("  2. ./admin LAUNCH       - Launch into V formation\n");
    printf("  3. ./admin FORM:1       - Change to Line formation\n");
    printf("  4. ./admin RTB          - Return all to base\n");
    printf("  5. ./admin RECHARGE     - Recharge drones at base\n");
    printf("\nExamples:\n");
    printf("  %s LAUNCH\n", program);
    printf("  %s FORM:2\n", program);
    printf("  %s STATUS\n", program);
    printf("  %s RECHARGE\n", program);
}

int main(int argc, char *argv[]) {
    if (argc < 2) {
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }

    const char *command = argv[1];
    const char *server_ip = (argc >= 3) ? argv[2] : "127.0.0.1";

    // Validate command
    int is_valid = (strcmp(command, CMD_RTB) == 0 || 
                    strcmp(command, CMD_SHUTDOWN) == 0 ||
                    strcmp(command, CMD_STATUS) == 0 ||
                    strcmp(command, CMD_LAUNCH) == 0 ||
                    strcmp(command, CMD_RECHARGE) == 0 ||
                    strncmp(command, CMD_FORMATION, 4) == 0);
    
    // Additional validation for FORM command
    if (strncmp(command, CMD_FORMATION, 4) == 0) {
        if (strlen(command) < 6 || command[4] != ':') {
            printf("Error: Invalid FORM command. Use FORM:n (n = 0-%d)\n\n", NUM_FORMATIONS - 1);
            print_usage(argv[0]);
            return EXIT_FAILURE;
        }
        int form_id = atoi(&command[5]);
        if (form_id < 0 || form_id >= NUM_FORMATIONS) {
            printf("Error: Formation ID must be 0-%d, got %d\n\n", NUM_FORMATIONS - 1, form_id);
            print_usage(argv[0]);
            return EXIT_FAILURE;
        }
    }
    
    if (!is_valid) {
        printf("Error: Unknown command '%s'\n\n", command);
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }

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
    printf("Connecting to %s:%d...\n", server_ip, SERVER_PORT);
    if (connect(sock_fd, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        perror("Connection failed");
        close(sock_fd);
        return EXIT_FAILURE;
    }

    // Prepare admin payload
    struct Payload payload;
    memset(&payload, 0, sizeof(payload));
    payload.type = CLIENT_ADMIN;
    payload.id = '0';
    strncpy(payload.command, command, sizeof(payload.command) - 1);

    // Send command
    printf("Sending: %s\n", command);
    if (write(sock_fd, &payload, sizeof(payload)) != sizeof(payload)) {
        perror("Failed to send command");
        close(sock_fd);
        return EXIT_FAILURE;
    }

    // Read response
    struct Response response;
    ssize_t bytes = read(sock_fd, &response, sizeof(response));
    if (bytes > 0) {
        printf("\n");
        const char *status_str;
        switch (response.status) {
            case STATUS_OK:         status_str = "OK"; break;
            case STATUS_RTB:        status_str = "RTB"; break;
            case STATUS_NEW_TARGET: status_str = "Formation"; break;
            case STATUS_LAUNCHED:   status_str = "Launched"; break;
            case STATUS_ERROR:      status_str = "Error"; break;
            default:                status_str = "Unknown"; break;
        }
        printf("[%s] %s\n", status_str, response.message);
        
        // Extra info for STATUS command
        if (strcmp(command, CMD_STATUS) == 0 && response.status == STATUS_OK) {
            printf("  Active drones: %d\n", response.assigned_x);
            printf("  Avg battery: %d%%\n", response.assigned_y);
        }
        // Extra info for RECHARGE command
        if (strcmp(command, CMD_RECHARGE) == 0 && response.status == STATUS_OK) {
            printf("  Drones recharged: %d\n", response.assigned_x);
        }
    } else {
        printf("No response from server\n");
    }

    close(sock_fd);
    return EXIT_SUCCESS;
}
