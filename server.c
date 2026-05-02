#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <signal.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>

#include "telemetry.h"
#include "formations.h"

//Global shared resources
char sky_grid[GRID_HEIGHT][GRID_WIDTH];
struct DroneState drones[MAX_DRONES];
int drone_count = 0;
int server_fd = -1;
volatile sig_atomic_t server_running = 1;  //volatile for signal handler safety
int log_fd = -1;

//Current formation (-1 = drones at base, not in formation)
//Protected by drone_list_mutex
int current_formation = -1;

//Mutexes for thread safety
pthread_mutex_t grid_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t drone_list_mutex = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;

//Render thread
pthread_t render_thread;

//Function prototypes
void *handle_drone(void *arg);
void *render_loop(void *arg);
void handle_emergency(int sig);
void handle_shutdown(int sig);
void init_grid(void);
void log_anomaly(const char *message);
int authorize_command(char client_type, const char *command);
void cleanup(void);
const char *get_drone_color(int drone_idx);

//Get color for drone (cycles through colors if more than 5 drones)
const char *get_drone_color(int drone_idx) {
    static const char *colors[] = {
        ANSI_GREEN, ANSI_BLUE, ANSI_MAGENTA, ANSI_CYAN, ANSI_YELLOW,
        ANSI_RED, ANSI_WHITE
    };
    int num_colors = sizeof(colors) / sizeof(colors[0]);
    return colors[drone_idx % num_colors];
}

int main(void) {
    struct sockaddr_in server_addr, client_addr;
    socklen_t client_len = sizeof(client_addr);
    int client_fd;

    //Register signal handlers
    signal(SIGUSR1, handle_emergency);
    signal(SIGINT, handle_shutdown);
    signal(SIGTERM, handle_shutdown);

    //Initialize the sky grid
    init_grid();

    //Open anomaly log file
    log_fd = open("anomalies.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (log_fd < 0) {
        perror("Failed to open anomaly log");
        exit(EXIT_FAILURE);
    }

    //Create TCP socket
    server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("Socket creation failed");
        exit(EXIT_FAILURE);
    }

    //Allow socket reuse (immediately after shutdown)
    int opt = 1;
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        perror("setsockopt failed");
        exit(EXIT_FAILURE);
    }

    //Configure server address
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(SERVER_PORT);

    //Bind socket
    if (bind(server_fd, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        perror("Bind failed");
        close(server_fd);
        exit(EXIT_FAILURE);
    }

    //Listen for connections
    if (listen(server_fd, MAX_DRONES + 5) < 0) {
        perror("Listen failed");
        close(server_fd);
        exit(EXIT_FAILURE);
    }

    printf(ANSI_BOLD_GREEN "=== SwarmGCS: Ground Control Station ===" ANSI_RESET "\n");
    printf("Listening on port %d...\n", SERVER_PORT);
    printf("Press Ctrl+C to shutdown gracefully.\n\n");

    //Start the render thread
    if (pthread_create(&render_thread, NULL, render_loop, NULL) != 0) {
        perror("Failed to create render thread");
        cleanup();
        exit(EXIT_FAILURE);
    }

    //Main accept loop
    while (server_running) {
        client_fd = accept(server_fd, (struct sockaddr *)&client_addr, &client_len);
        if (client_fd < 0) {
            if (errno == EINTR) continue;  //Interrupted by signal
            if (!server_running) break;
            perror("Accept failed");
            continue;
        }

        //Read initial payload to identify client
        struct Payload init_payload;
        ssize_t bytes = read(client_fd, &init_payload, sizeof(init_payload));
        if (bytes != sizeof(init_payload)) {
            close(client_fd);
            continue;
        }

        if (init_payload.type == CLIENT_DRONE) {
            pthread_mutex_lock(&drone_list_mutex);
            
            //Count active drones and check for duplicate/inactive slot
            int active_count = 0;
            int duplicate_idx = -1;
            int inactive_slot = -1;
            
            for (int i = 0; i < drone_count; i++) {
                if (drones[i].active) {
                    active_count++;
                    if (drones[i].id == init_payload.id) {
                        duplicate_idx = i;  //Found active drone with same ID
                    }
                } else if (drones[i].id == init_payload.id) {
                    inactive_slot = i;  //Found inactive slot for this drone ID
                }
            }
            
            //Reject if duplicate active drone
            if (duplicate_idx >= 0) {
                pthread_mutex_unlock(&drone_list_mutex);
                printf("Drone %c already connected, rejecting duplicate.\n", init_payload.id);
                struct Response resp = {STATUS_REJECTED, 0, 0, "Drone ID already in use"};
                write(client_fd, &resp, sizeof(resp));
                close(client_fd);
                continue;
            }
            
            //Reject if max active drones reached and no reusable slot
            if (active_count >= MAX_DRONES && inactive_slot < 0) {
                pthread_mutex_unlock(&drone_list_mutex);
                printf("Max drones reached, rejecting Drone %c.\n", init_payload.id);
                struct Response resp = {STATUS_REJECTED, 0, 0, "Max drones reached"};
                write(client_fd, &resp, sizeof(resp));
                close(client_fd);
                continue;
            }

            //Determine slot index - reuse inactive slot or use new one
            int idx;
            if (inactive_slot >= 0) {
                idx = inactive_slot;  //Reuse existing slot for reconnecting drone
            } else if (drone_count < MAX_DRONES) {
                idx = drone_count;
                drone_count++;
            } else {
                //Find any inactive slot
                idx = -1;
                for (int i = 0; i < drone_count; i++) {
                    if (!drones[i].active) {
                        idx = i;
                        break;
                    }
                }
                if (idx < 0) {
                    pthread_mutex_unlock(&drone_list_mutex);
                    printf("No slot available for Drone %c.\n", init_payload.id);
                    struct Response resp = {STATUS_REJECTED, 0, 0, "No slot available"};
                    write(client_fd, &resp, sizeof(resp));
                    close(client_fd);
                    continue;
                }
            }

            //Initialize drone state
            drones[idx].id = init_payload.id;
            drones[idx].socket_fd = client_fd;
            drones[idx].x = init_payload.current_x;
            drones[idx].y = init_payload.current_y;
            drones[idx].target_x = init_payload.target_x;
            drones[idx].target_y = init_payload.target_y;
            drones[idx].battery = init_payload.battery;
            drones[idx].active = 1;
            drones[idx].rtb_mode = 1;  //Start in RTB mode (at base)
            drones[idx].new_target_pending = 0;
            drones[idx].recharge_pending = 0;

            //Create handler thread for this drone
            if (pthread_create(&drones[idx].thread_id, NULL, handle_drone, &drones[idx]) != 0) {
                perror("Failed to create drone thread");
                drones[idx].active = 0;
                close(client_fd);
                pthread_mutex_unlock(&drone_list_mutex);
                continue;
            }
            pthread_detach(drones[idx].thread_id);
            
            //Send initial connection confirmation
            struct Response conn_resp = {STATUS_OK, 0, 0, "Connected to GCS"};
            write(client_fd, &conn_resp, sizeof(conn_resp));
            
            pthread_mutex_unlock(&drone_list_mutex);

            char log_msg[128];
            snprintf(log_msg, sizeof(log_msg), "Drone %c connected from %s",
                     init_payload.id, inet_ntoa(client_addr.sin_addr));
            log_anomaly(log_msg);
        }
        else if (init_payload.type == CLIENT_ADMIN) {
            //Handle admin commands directly (single command, then close)
            if (authorize_command(CLIENT_ADMIN, init_payload.command)) {
                if (strcmp(init_payload.command, CMD_SHUTDOWN) == 0) {
                    log_anomaly("Admin issued SHUTDOWN command");
                    struct Response resp = {STATUS_OK, 0, 0, "Shutdown initiated"};
                    write(client_fd, &resp, sizeof(resp));
                    close(client_fd);
                    raise(SIGINT);
                }
                else if (strcmp(init_payload.command, CMD_STATUS) == 0) {
                    //Return swarm status
                    pthread_mutex_lock(&drone_list_mutex);
                    int active = 0, landed = 0, flying = 0, rtb = 0;
                    int total_battery = 0;
                    for (int i = 0; i < drone_count; i++) {
                        if (drones[i].active) {
                            active++;
                            total_battery += drones[i].battery;
                            if (drones[i].y >= GRID_HEIGHT) landed++;
                            else if (drones[i].rtb_mode) rtb++;
                            else flying++;
                        }
                    }
                    pthread_mutex_unlock(&drone_list_mutex);
                    
                    char msg[64];
                    const char *form_name = (current_formation >= 0) ? 
                                            FORMATION_NAMES[current_formation] : "None";
                    snprintf(msg, sizeof(msg), "%d active: %d fly, %d rtb, %d land. Form: %s",
                             active, flying, rtb, landed, form_name);
                    struct Response resp = {STATUS_OK, active, 
                                           (active > 0) ? total_battery / active : 0, ""};
                    strncpy(resp.message, msg, sizeof(resp.message) - 1);
                    write(client_fd, &resp, sizeof(resp));
                }
                else if (strcmp(init_payload.command, CMD_RTB) == 0) {
                    log_anomaly("Admin issued RTB (Return to Base) command");
                    pthread_mutex_lock(&drone_list_mutex);
                    current_formation = -1;  //No longer in formation
                    for (int i = 0; i < drone_count; i++) {
                        if (drones[i].active) {
                            drones[i].rtb_mode = 1;
                            int drone_idx = drones[i].id - 'A';
                            int pad_x, pad_y;
                            get_base_pad(drone_idx, &pad_x, &pad_y);
                            drones[i].target_x = pad_x;
                            drones[i].target_y = pad_y;
                            drones[i].new_target_pending = 1;
                        }
                    }
                    pthread_mutex_unlock(&drone_list_mutex);
                    struct Response resp = {STATUS_RTB, 0, 0, "RTB broadcast sent"};
                    write(client_fd, &resp, sizeof(resp));
                }
                else if (strcmp(init_payload.command, CMD_LAUNCH) == 0) {
                    //Launch all drones from base into current formation (or V if none)
                    pthread_mutex_lock(&drone_list_mutex);
                    int form_id = (current_formation >= 0) ? current_formation : FORMATION_V;
                    current_formation = form_id;
                    pthread_mutex_unlock(&drone_list_mutex);
                    
                    char log_msg[128];
                    snprintf(log_msg, sizeof(log_msg), 
                             "Admin launched drones into %s formation", FORMATION_NAMES[form_id]);
                    log_anomaly(log_msg);
                    
                    pthread_mutex_lock(&drone_list_mutex);
                    int launched = 0;
                    for (int i = 0; i < drone_count; i++) {
                        if (drones[i].active) {
                            drones[i].rtb_mode = 0;  //Clear RTB mode
                            int drone_idx = drones[i].id - 'A';
                            int tx, ty;
                            get_formation_position(form_id, drone_idx, &tx, &ty);
                            drones[i].target_x = tx;
                            drones[i].target_y = ty;
                            drones[i].new_target_pending = 1;
                            launched++;
                        }
                    }
                    pthread_mutex_unlock(&drone_list_mutex);
                    
                    char msg[64];
                    snprintf(msg, sizeof(msg), "Launched %d drones into %s", 
                             launched, FORMATION_NAMES[form_id]);
                    struct Response resp = {STATUS_LAUNCHED, launched, form_id, ""};
                    strncpy(resp.message, msg, sizeof(resp.message) - 1);
                    write(client_fd, &resp, sizeof(resp));
                }
                else if (strncmp(init_payload.command, CMD_FORMATION, 4) == 0) {
                    //Parse formation ID from command (FORM:n)
                    int form_id = -1;
                    if (strlen(init_payload.command) > 5 && init_payload.command[4] == ':') {
                        form_id = atoi(&init_payload.command[5]);
                    }
                    
                    if (form_id >= 0 && form_id < NUM_FORMATIONS) {
                        char log_msg[128];
                        snprintf(log_msg, sizeof(log_msg), 
                                 "Admin changed formation to %s", FORMATION_NAMES[form_id]);
                        log_anomaly(log_msg);
                        
                        pthread_mutex_lock(&drone_list_mutex);
                        current_formation = form_id;
                        //Update all drone targets to new formation
                        for (int i = 0; i < drone_count; i++) {
                            if (drones[i].active && !drones[i].rtb_mode) {
                                int drone_idx = drones[i].id - 'A';
                                int tx, ty;
                                get_formation_position(form_id, drone_idx, &tx, &ty);
                                drones[i].target_x = tx;
                                drones[i].target_y = ty;
                                drones[i].new_target_pending = 1;
                            }
                        }
                        pthread_mutex_unlock(&drone_list_mutex);
                        
                        char msg[64];
                        snprintf(msg, sizeof(msg), "Formation: %s", FORMATION_NAMES[form_id]);
                        struct Response resp = {STATUS_NEW_TARGET, form_id, 0, ""};
                        strncpy(resp.message, msg, sizeof(resp.message) - 1);
                        write(client_fd, &resp, sizeof(resp));
                    } else {
                        char msg[64];
                        snprintf(msg, sizeof(msg), "Invalid formation ID (0-%d)", NUM_FORMATIONS-1);
                        struct Response resp = {STATUS_ERROR, 0, 0, ""};
                        strncpy(resp.message, msg, sizeof(resp.message) - 1);
                        write(client_fd, &resp, sizeof(resp));
                    }
                }
                else if (strcmp(init_payload.command, CMD_RECHARGE) == 0) {
                    //Recharge all drones that are currently at base
                    pthread_mutex_lock(&drone_list_mutex);
                    int recharged = 0;
                    for (int i = 0; i < drone_count; i++) {
                        if (drones[i].active && drones[i].y >= GRID_HEIGHT) {
                            drones[i].battery = 100;
                            drones[i].recharge_pending = 1;  //Notify drone
                            recharged++;
                        }
                    }
                    pthread_mutex_unlock(&drone_list_mutex);
                    
                    log_anomaly("Admin issued RECHARGE command");
                    
                    char msg[64];
                    snprintf(msg, sizeof(msg), "Recharged %d drones at base", recharged);
                    struct Response resp = {STATUS_OK, recharged, 0, ""};
                    strncpy(resp.message, msg, sizeof(resp.message) - 1);
                    write(client_fd, &resp, sizeof(resp));
                }
                else {
                    struct Response resp = {STATUS_OK, 0, 0, "Unknown command"};
                    write(client_fd, &resp, sizeof(resp));
                }
            } else {
                struct Response resp = {STATUS_ERROR, 0, 0, "Unauthorized command"};
                write(client_fd, &resp, sizeof(resp));
            }
            close(client_fd);
        }
        else {
            printf("Unknown client type: %c\n", init_payload.type);
            close(client_fd);
        }
    }

    cleanup();
    return 0;
}




void init_grid(void) {
    pthread_mutex_lock(&grid_mutex);
    for (int y = 0; y < GRID_HEIGHT; y++) {
        for (int x = 0; x < GRID_WIDTH; x++) {
            sky_grid[y][x] = '.';
        }
    }
    pthread_mutex_unlock(&grid_mutex);
}




int authorize_command(char client_type, const char *command) {
    //Role-Based Authorization
    if (client_type == CLIENT_ADMIN) {
        //Admins can issue: SHUTDOWN, RTB, STATUS, FORM:n, LAUNCH, RECHARGE
        if (strcmp(command, CMD_SHUTDOWN) == 0 ||
            strcmp(command, CMD_RTB) == 0 ||
            strcmp(command, CMD_STATUS) == 0 ||
            strcmp(command, CMD_LAUNCH) == 0 ||
            strcmp(command, CMD_RECHARGE) == 0 ||
            strncmp(command, CMD_FORMATION, 4) == 0) {
            return 1;
        }
    }
    else if (client_type == CLIENT_DRONE) {
        //Drones can only: UPDATE their position
        if (strcmp(command, CMD_UPDATE) == 0) {
            return 1;
        }
        //UNAUTHORIZED: Drone attempting admin command
        char log_msg[128];
        snprintf(log_msg, sizeof(log_msg), 
                 "UNAUTHORIZED: Drone attempted command '%s'", command);
        log_anomaly(log_msg);
    }
    return 0;
}





void *handle_drone(void *arg) {
    struct DroneState *drone = (struct DroneState *)arg;
    struct Payload payload;
    struct Response response;
    ssize_t bytes;
    int drone_idx = drone->id - 'A';

    printf("Drone %c handler started\n", drone->id);

    while (server_running && drone->active) {
        bytes = read(drone->socket_fd, &payload, sizeof(payload));
        
        if (bytes <= 0) {
            //Connection closed or error
            break;
        }

        if (bytes != sizeof(payload)) {
            fprintf(stderr, "Warning: Received partial packet (%zd/%zu bytes). Skipping tick.\n", bytes, sizeof(payload));
            continue;
        }

        //Authorization check for drone commands
        if (!authorize_command(CLIENT_DRONE, payload.command)) {
            printf(ANSI_BOLD_RED "UNAUTHORIZED: Drone %c attempted '%s'" ANSI_RESET "\n",
                   drone->id, payload.command);
            response.status = STATUS_ERROR;
            strcpy(response.message, "Unauthorized operation");
            write(drone->socket_fd, &response, sizeof(response));
            continue;
        }

        //Lock drone state for battery/RTB updates (released before grid operations)
        pthread_mutex_lock(&drone_list_mutex);

        //Update drone state (skip battery if recharge is pending, to preserve the 100%)
        if (!drone->recharge_pending) {
            drone->battery = payload.battery;
        }

        //Check for low battery - trigger emergency RTB
        if (payload.battery < BATTERY_CRITICAL && !drone->rtb_mode) {
            char log_msg[128];
            snprintf(log_msg, sizeof(log_msg),
                     "CRITICAL: Drone %c battery at %d%% - initiating RTB",
                     drone->id, payload.battery);
            log_anomaly(log_msg);
            
            drone->rtb_mode = 1;
            int pad_x, pad_y;
            get_base_pad(drone_idx, &pad_x, &pad_y);
            drone->target_x = pad_x;
            drone->target_y = pad_y;
            
            //Raise SIGUSR1 to alert main process
            raise(SIGUSR1);
        }

        pthread_mutex_unlock(&drone_list_mutex);

        //Calculate new position
        int new_x = payload.current_x;
        int new_y = payload.current_y;

        //Check if drone is returning to base (below grid)
        //Lock order: grid_mutex first, then drone_list_mutex (same as render_loop)
        pthread_mutex_lock(&grid_mutex);
        pthread_mutex_lock(&drone_list_mutex);
        
        if (drone->rtb_mode && new_y >= GRID_HEIGHT) {
            //Drone has reached base - remove from grid, snap to pad position
            if (drone->y >= 0 && drone->y < GRID_HEIGHT &&
                drone->x >= 0 && drone->x < GRID_WIDTH) {
                sky_grid[drone->y][drone->x] = '.';
            }
            
            //Snap to exact base pad position
            int pad_x2, pad_y2;
            get_base_pad(drone_idx, &pad_x2, &pad_y2);
            drone->x = pad_x2;
            drone->y = pad_y2;
            
            pthread_mutex_unlock(&drone_list_mutex);
            pthread_mutex_unlock(&grid_mutex);
            
            char log_msg[64];
            snprintf(log_msg, sizeof(log_msg), "Drone %c landed at base pad (%d,%d)", 
                     drone->id, pad_x2, pad_y2);
            log_anomaly(log_msg);
            
            response.status = STATUS_RTB;
            response.assigned_x = pad_x2;
            response.assigned_y = pad_y2;
            strcpy(response.message, "Landed at base");
            write(drone->socket_fd, &response, sizeof(response));
            continue;
        }
        
        //Release locks temporarily for bounds clamping (will re-acquire for grid ops)
        pthread_mutex_unlock(&drone_list_mutex);
        pthread_mutex_unlock(&grid_mutex);

        //Clamp to grid bounds (for normal flight)
        if (new_x < 0) new_x = 0;
        if (new_x >= GRID_WIDTH) new_x = GRID_WIDTH - 1;
        if (new_y < 0) new_y = 0;

        //Lock order: grid_mutex first, then drone_list_mutex (matches render_loop)
        pthread_mutex_lock(&grid_mutex);
        pthread_mutex_lock(&drone_list_mutex);

        //Re-check rtb_mode under lock for y clamping
        if (!drone->rtb_mode && new_y >= GRID_HEIGHT) new_y = GRID_HEIGHT - 1;

        //Collision detection - check if cell is occupied (only within grid)
        if (new_y < GRID_HEIGHT && 
            sky_grid[new_y][new_x] != '.' && sky_grid[new_y][new_x] != drone->id) {
            //Cell occupied by another drone - don't move
            char log_msg[128];
            snprintf(log_msg, sizeof(log_msg),
                     "Collision avoided: Drone %c blocked at (%d,%d) by Drone %c",
                     drone->id, new_x, new_y, sky_grid[new_y][new_x]);
            log_anomaly(log_msg);
            
            response.status = STATUS_ERROR;
            response.assigned_x = drone->x;
            response.assigned_y = drone->y;
            strcpy(response.message, "Position blocked");
        } 
        else {
            //Clear old position from grid
            if (drone->y >= 0 && drone->y < GRID_HEIGHT &&
                drone->x >= 0 && drone->x < GRID_WIDTH) {
                sky_grid[drone->y][drone->x] = '.';
            }
            
            drone->x = new_x;
            drone->y = new_y;
            
            if (new_y < GRID_HEIGHT) {
                sky_grid[new_y][new_x] = drone->id;
            }
            
            //Determine response based on mode
            if (drone->recharge_pending) {
                response.status = STATUS_RECHARGED;
                response.assigned_x = drone->battery;
                response.assigned_y = 0;
                strcpy(response.message, "Battery recharged!");
                drone->recharge_pending = 0;
            } else if (drone->rtb_mode) {
                int pad_x, pad_y;
                get_base_pad(drone_idx, &pad_x, &pad_y);
                response.status = STATUS_RTB;
                response.assigned_x = pad_x;
                response.assigned_y = pad_y;
                strcpy(response.message, "RTB Active");
            } else if (drone->new_target_pending) {
                //Send new formation target
                response.status = STATUS_NEW_TARGET;
                response.assigned_x = drone->target_x;
                response.assigned_y = drone->target_y;
                snprintf(response.message, sizeof(response.message), 
                         "New formation: %s", FORMATION_NAMES[current_formation]);
                drone->new_target_pending = 0;
            } else {
                response.status = STATUS_OK;
                response.assigned_x = drone->target_x;
                response.assigned_y = drone->target_y;
                strcpy(response.message, "OK");
            }
        }

        pthread_mutex_unlock(&drone_list_mutex);
        pthread_mutex_unlock(&grid_mutex);

        //Send response
        write(drone->socket_fd, &response, sizeof(response));
    }

    //Cleanup drone on disconnect
    pthread_mutex_lock(&grid_mutex);
    if (drone->y >= 0 && drone->y < GRID_HEIGHT &&
        drone->x >= 0 && drone->x < GRID_WIDTH) {
        sky_grid[drone->y][drone->x] = '.';
    }
    pthread_mutex_unlock(&grid_mutex);

    close(drone->socket_fd);
    
    //Mark drone as inactive and decrement count
    pthread_mutex_lock(&drone_list_mutex);
    drone->active = 0;
    //Note: We don't decrement drone_count to preserve slot positions
    //Instead, we allow reconnection to reuse the slot
    pthread_mutex_unlock(&drone_list_mutex);
    
    char log_msg[64];
    snprintf(log_msg, sizeof(log_msg), "Drone %c disconnected", drone->id);
    log_anomaly(log_msg);
    
    printf("Drone %c handler terminated\n", drone->id);
    return NULL;
}





void *render_loop(void *arg) {
    (void)arg;  //Unused
    
    //Total width: 3 (Y label) + 1 (border) + 50 (grid) + 1 (border) = 55 chars
    #define BOX_WIDTH 55
    
    while (server_running) {
        //Lock grid to prevent dirty reads during render
        pthread_mutex_lock(&grid_mutex);
        
        //Clear screen and move cursor to top-left
        printf(ANSI_CLEAR);
        
        //Print header with current formation
        const char *form_name = (current_formation >= 0 && current_formation < NUM_FORMATIONS) 
                                ? FORMATION_NAMES[current_formation] : "At Base";
        
        //Count active drones for display
        pthread_mutex_lock(&drone_list_mutex);
        int active_drone_count = 0;
        for (int i = 0; i < drone_count; i++) {
            if (drones[i].active) active_drone_count++;
        }
        pthread_mutex_unlock(&drone_list_mutex);
        
        printf(ANSI_BOLD "╔═══════════════════════════════════════════════════════╗" ANSI_RESET "\n");
        printf(ANSI_BOLD "║             SwarmGCS - Ground Control Station         ║" ANSI_RESET "\n");
        printf(ANSI_BOLD "║" ANSI_RESET "   Formation: " ANSI_CYAN "%-10s" ANSI_RESET 
               "   Drones: " ANSI_GREEN "%d/%d" ANSI_RESET "              " ANSI_BOLD "  ║" ANSI_RESET "\n", 
               form_name, active_drone_count, MAX_DRONES);
        printf(ANSI_BOLD "╠═══════════════════════════════════════════════════════╣" ANSI_RESET "\n");
        
        //Print X-axis markers (top) - show 0, 10, 20, 30, 40
        printf(ANSI_BOLD "║" ANSI_RESET "   ");  //Y-axis space
        for (int x = 0; x < GRID_WIDTH; x++) {
            if (x % 10 == 0) {
                if (x == 0) {
                    printf(ANSI_CYAN "0" ANSI_RESET);
                } else {
                    //Print two-digit number, but we already advanced one position
                    printf(ANSI_CYAN "%d" ANSI_RESET, x);
                    x++;  //Skip next position since we printed 2 chars
                }
            } else {
                printf(" ");
            }
        }
        printf(ANSI_BOLD "║" ANSI_RESET "\n");
        
        //Print top border of grid
        printf(ANSI_BOLD "║" ANSI_RESET "   ┌");
        for (int x = 0; x < GRID_WIDTH; x++) {
            printf("─");
        }
        printf("┐" ANSI_BOLD "║" ANSI_RESET "\n");
        
        //Print grid rows with Y-axis labels
        for (int y = 0; y < GRID_HEIGHT; y++) {
            //Y-axis label
            if (y % 5 == 0) {
                printf(ANSI_BOLD "║" ANSI_RESET ANSI_CYAN "%2d" ANSI_RESET " │", y);
            } else {
                printf(ANSI_BOLD "║" ANSI_RESET "   │");
            }
            
            //Grid cells
            printf(ANSI_BG_BLACK);
            for (int x = 0; x < GRID_WIDTH; x++) {
                char cell = sky_grid[y][x];
                //Check if cell is a drone (A-Z range for flexibility)
                if (cell >= 'A' && cell < 'A' + MAX_DRONES) {
                    int drone_idx = cell - 'A';
                    //Check if this drone is in RTB mode
                    int is_rtb = 0;
                    pthread_mutex_lock(&drone_list_mutex);
                    for (int i = 0; i < drone_count; i++) {
                        if (drones[i].id == cell && drones[i].rtb_mode) {
                            is_rtb = 1;
                            break;
                        }
                    }
                    pthread_mutex_unlock(&drone_list_mutex);
                    
                    if (is_rtb) {
                        printf(ANSI_BOLD_RED "%c" ANSI_RESET ANSI_BG_BLACK, cell);
                    } else {
                        printf("%s%c" ANSI_RESET ANSI_BG_BLACK, 
                               get_drone_color(drone_idx), cell);
                    }
                } else {
                    printf(" ");  //Empty space
                }
            }
            printf(ANSI_RESET "│" ANSI_BOLD "║" ANSI_RESET "\n");
        }
        
        //Print bottom border of flight area with Y=20 marker
        printf(ANSI_BOLD "║" ANSI_RESET ANSI_CYAN "%2d" ANSI_RESET " └", GRID_HEIGHT);
        for (int x = 0; x < GRID_WIDTH; x++) {
            printf("═");
        }
        printf("┘" ANSI_BOLD "║" ANSI_RESET "\n");
        
        //Print base area (landing pads)
        printf(ANSI_BOLD "║" ANSI_RESET ANSI_YELLOW "  BASE:" ANSI_RESET);
        pthread_mutex_lock(&drone_list_mutex);
        for (int pad = 0; pad < MAX_DRONES; pad++) {
            //Check if drone is at this pad (y >= GRID_HEIGHT) and is still active
            char pad_char = '_';
            const char *pad_color = ANSI_WHITE;
            for (int i = 0; i < drone_count; i++) {
                int d_idx = drones[i].id - 'A';
                if (d_idx == pad && drones[i].active && drones[i].y >= GRID_HEIGHT) {
                    pad_char = drones[i].id;
                    pad_color = get_drone_color(d_idx);
                    break;
                }
            }
            //Print pad
            printf(" %s[%c]" ANSI_RESET, pad_color, pad_char);
        }
        pthread_mutex_unlock(&drone_list_mutex);
        //Pad the rest of the line to align with box width
        int pad_chars = GRID_WIDTH - 4 - (MAX_DRONES * 4);  //4 for "BASE:", 4 per pad
        for (int i = 0; i < pad_chars; i++) printf(" ");
        printf(ANSI_BOLD "║" ANSI_RESET "\n");
        
        printf(ANSI_BOLD "╚═══════════════════════════════════════════════════════╝" ANSI_RESET "\n");
        
        pthread_mutex_unlock(&grid_mutex);
        
        //Print drone status
        printf("\n" ANSI_BOLD "Drone Status:" ANSI_RESET "\n");
        pthread_mutex_lock(&drone_list_mutex);
        for (int i = 0; i < drone_count; i++) {
            if (drones[i].active) {
                int d_idx = drones[i].id - 'A';
                const char *color = drones[i].rtb_mode ? ANSI_BOLD_RED : get_drone_color(d_idx);
                const char *status;
                if (drones[i].y >= GRID_HEIGHT) {
                    status = "LANDED";
                } else if (drones[i].rtb_mode) {
                    status = "RTB";
                } else {
                    status = "OK";
                }
                printf("  %s[%c]%s Pos:(%2d,%2d) Batt:%3d%% %s\n",
                       color, drones[i].id, ANSI_RESET,
                       drones[i].x, drones[i].y,
                       drones[i].battery, status);
            }
        }
        pthread_mutex_unlock(&drone_list_mutex);
        
        printf("\n" ANSI_YELLOW "Press Ctrl+C to shutdown" ANSI_RESET "\n");
        printf(ANSI_CYAN "Admin: ./admin LAUNCH | FORM:n (0-6) | RTB | RECHARGE | STATUS" ANSI_RESET "\n");
        
        fflush(stdout);
        
        //Sleep for tick interval (2Hz = 500ms)
        usleep(TICK_INTERVAL_US);
    }
    
    return NULL;
}




void log_anomaly(const char *message) {
    if (log_fd < 0) return;
    
    //Get current timestamp
    time_t now = time(NULL);
    struct tm *tm_info = localtime(&now);
    char timestamp[32];
    strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", tm_info);
    
    //Prepare log entry
    char log_entry[256];
    int len = snprintf(log_entry, sizeof(log_entry), "[%s] %s\n", timestamp, message);
    
    //Advisory file locking using fcntl
    struct flock lock;
    lock.l_type = F_WRLCK;      //Exclusive write lock
    lock.l_whence = SEEK_END;   //Lock at end of file
    lock.l_start = 0;
    lock.l_len = 0;             //Lock to EOF
    
    //Acquire lock (blocking)
    if (fcntl(log_fd, F_SETLKW, &lock) == -1) {
        perror("Failed to acquire file lock");
        return;
    }
    
    //Write log entry
    write(log_fd, log_entry, len);
    
    //Release lock
    lock.l_type = F_UNLCK;
    fcntl(log_fd, F_SETLK, &lock);
}



void handle_emergency(int sig) {
    (void)sig;  //Unused
    log_anomaly("EMERGENCY: SIGUSR1 received - Low battery RTB initiated");
}




void handle_shutdown(int sig) {
    (void)sig;
    
    printf("\n" ANSI_YELLOW "Shutdown signal received. Cleaning up..." ANSI_RESET "\n");
    server_running = 0;
    
    log_anomaly("Server shutdown initiated");
    
    //Close server socket to unblock accept()
    if (server_fd >= 0) {
        shutdown(server_fd, SHUT_RDWR);
        close(server_fd);
        server_fd = -1;
    }
}

void cleanup(void) {
    printf("Performing cleanup...\n");
    
    //Close all drone connections to unblock their read() calls
    pthread_mutex_lock(&drone_list_mutex);
    for (int i = 0; i < drone_count; i++) {
        if (drones[i].active) {
            shutdown(drones[i].socket_fd, SHUT_RDWR);
            close(drones[i].socket_fd);
            drones[i].active = 0;
        }
    }
    pthread_mutex_unlock(&drone_list_mutex);
    
    //Give drone threads time to finish and log their disconnect messages
    usleep(500000);
    
    //Close log file AFTER drone threads have had time to finish
    if (log_fd >= 0) {
        close(log_fd);
        log_fd = -1;
    }
    
    //Close server socket
    if (server_fd >= 0) {
        close(server_fd);
        server_fd = -1;
    }
    
    printf("Cleanup complete. Goodbye!\n");
}
