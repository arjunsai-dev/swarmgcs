#ifndef TELEMETRY_H
#define TELEMETRY_H

#include <stdint.h>

/*
 * CONFIGURATION - Change these to adjust the system
 * If you change MAX_DRONES, also update formations.h with positions for all drones
 */
#define SERVER_PORT 8080
#define GRID_HEIGHT 20
#define GRID_WIDTH 50
#define MAX_DRONES 5              // Change this and update formations.h
#define TICK_INTERVAL_US 250000   // 4Hz tick rate (250ms)
#define BATTERY_CRITICAL 15

// Base area: drones land here (below the visible grid)
#define BASE_Y (GRID_HEIGHT + 1)  // Y coordinate for "at base"

// Client types
#define CLIENT_DRONE 'D'
#define CLIENT_ADMIN 'A'

// Command types (Admin)
#define CMD_UPDATE "UPDATE"       // Drone position update
#define CMD_RTB "RTB"             // Return all to base
#define CMD_SHUTDOWN "SHUTDOWN"   // Shutdown server
#define CMD_STATUS "STATUS"       // Get swarm status
#define CMD_FORMATION "FORM"      // Change formation: FORM:0, FORM:1, etc.
#define CMD_LAUNCH "LAUNCH"       // Launch drones from base into formation
#define CMD_RECHARGE "RECHARGE"   // Recharge all drones at base

// Response status codes
#define STATUS_OK          0
#define STATUS_ERROR      -1
#define STATUS_RTB         1
#define STATUS_NEW_TARGET  2      // New formation target assigned
#define STATUS_LAUNCHED    3      // Drone launched from base
#define STATUS_REJECTED    4      // Connection rejected (duplicate ID, etc.)
#define STATUS_RECHARGED   5      // Battery recharged (assigned_x = new battery %)

// Telemetry payload sent from clients to server
struct Payload {
    char type;           // 'D' for Drone, 'A' for Admin
    char id;             // Drone: 'A'-'E', Admin: '0'-'9'
    int current_x;       // Current X position (0 to GRID_WIDTH-1)
    int current_y;       // Current Y position (0 to GRID_HEIGHT-1)
    int target_x;        // Target X position
    int target_y;        // Target Y position
    int battery;         // Battery percentage (0-100)
    char command[16];    // Command string
};

// Server response to clients
struct Response {
    int status;          // 0 = OK, -1 = Error, 1 = RTB ordered
    int assigned_x;      // Server-assigned target X
    int assigned_y;      // Server-assigned target Y
    char message[64];    // Status message
};

// Drone state tracked by server
struct DroneState {
    char id;
    int socket_fd;
    int x;
    int y;
    int target_x;
    int target_y;
    int battery;
    int active;
    int rtb_mode;           // 1 if returning to base
    int new_target_pending; // 1 if formation change needs to be sent
    int recharge_pending;   // 1 if battery recharge needs to be sent
    pthread_t thread_id;
};

// ANSI color codes for terminal rendering
#define ANSI_RESET      "\033[0m"
#define ANSI_BOLD       "\033[1m"
#define ANSI_RED        "\033[31m"
#define ANSI_GREEN      "\033[32m"
#define ANSI_YELLOW     "\033[33m"
#define ANSI_BLUE       "\033[34m"
#define ANSI_MAGENTA    "\033[35m"
#define ANSI_CYAN       "\033[36m"
#define ANSI_WHITE      "\033[37m"
#define ANSI_BOLD_RED   "\033[1;31m"
#define ANSI_BOLD_GREEN "\033[1;32m"
#define ANSI_BG_BLACK   "\033[40m"
#define ANSI_CLEAR      "\033[2J\033[H"

#endif // TELEMETRY_H
