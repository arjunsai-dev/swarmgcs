# SwarmGCS: Distributed Ground Control System for Multi-Drone Coordination

A real-time drone fleet management system demonstrating concurrent process coordination, collision avoidance, and emergency response using OS primitives. Built as a pure C client-server architecture managing multiple autonomous drones with centralized command and control.

## Problem Statement

Modern applications like **agricultural surveying**, **search & rescue operations**, **warehouse logistics**, and **aerial monitoring** require coordinating multiple autonomous drones simultaneously. This presents key challenges:

- **Collision Avoidance**: Multiple drones sharing airspace must not collide
- **Real-time Telemetry**: Ground control needs live position and battery data
- **Emergency Response**: Low battery or failures require immediate safe landing
- **Concurrent Operations**: Many drones updating state simultaneously
- **Access Control**: Only authorized operators can issue fleet commands

This project implements a **Ground Control Station (GCS)** that solves these problems using core Operating Systems concepts.

## OS Concepts Demonstrated

| # | Concept | Implementation | Real-World Parallel |
|---|---------|----------------|---------------------|
| 1 | **Role-Based Authorization** | Admin vs Drone roles with different permissions | Air Traffic Control clearances |
| 2 | **File Locking** | `fcntl()` advisory locks on flight log | Black box recorder safety |
| 3 | **Concurrency Control** | 3 mutexes + pthreads for thread safety | Multi-aircraft radar tracking |
| 4 | **Data Consistency** | Atomic grid updates prevent race conditions | Airspace deconfliction |
| 5 | **Socket Programming** | TCP client-server for drone telemetry | MAVLink/drone protocols |
| 6 | **IPC (Signals)** | SIGUSR1 emergency, SIGINT/SIGTERM shutdown | Avionics interrupt handling |

## Features

- **Fleet Telemetry Aggregation**: Real-time position and battery monitoring for all drones
- **Collision Avoidance System**: Mutex-protected airspace grid prevents mid-air collisions
- **Emergency RTB (Return-to-Base)**: Automatic safe landing when battery critical
- **Formation Flight Control**: Coordinated movement patterns (V, Line, Diamond, etc.)
- **Graceful Degradation**: Individual drone failure doesn't crash the system
- **Scalable Architecture**: Variable drone count via configuration

## Architecture

```
┌──────────────────────────────────────────────────────────────────┐
│                    GROUND CONTROL STATION (server.c)             │
│  ┌─────────────┐  ┌──────────────┐  ┌─────────────────────────┐  │
│  │ Main Thread │  │ Render Thread│  │ Drone Handler Threads  │  │
│  │ (accept())  │  │ (telemetry)  │  │ (one per aircraft)     │  │
│  └──────┬──────┘  └──────┬───────┘  └───────────┬─────────────┘  │
│         │                │                      │                │
│         │         ┌──────┴───────┐              │                │
│         │         │  AIRSPACE    │◄─────────────┤                │
│         │         │  (mutex)     │  collision   │                │
│         │         └──────────────┘  detection   │                │
│         │                                       │                │
│         │         ┌──────────────┐              │                │
│         │         │ FLIGHT LOG   │◄─────────────┤                │
│         │         │ (fcntl lock) │  anomalies   │                │
│         │         └──────────────┘              │                │
└─────────┼───────────────────────────────────────┼────────────────┘
          │ TCP :8080                             │
          ▼                                       ▼
    ┌───────────┐                         ┌────────────────┐
    │  ADMIN    │                         │  DRONE FLEET   │
    │ CONSOLE   │                         │  (client.c)    │
    │ (admin.c) │                         │  A, B, C, D, E │
    └───────────┘                         └────────────────┘
```

## Building

```bash
make all        # Build GCS server, drone client, and admin console
make clean      # Remove build artifacts
```

## Usage

### Quick Start

```bash
# Terminal 1: Launch GCS and drone fleet
make run

# Terminal 2: Admin console commands
./admin LAUNCH        # Launch drones from base into formation
./admin STATUS        # Get fleet status
./admin FORM:2        # Change to Diamond formation
./admin RTB           # Return all drones to base
./admin SHUTDOWN      # Shutdown GCS
```

### Manual Execution

```bash
# Terminal 1: Start Ground Control Station
./server

# Terminals 2-6: Start individual drones
./client A
./client B
./client C
./client D
./client E

# Admin commands from any terminal
./admin LAUNCH
./admin FORM:0        # V-Shape
./admin FORM:1        # Line
./admin FORM:2        # Diamond
./admin FORM:3        # Circle
./admin FORM:4        # Arrow
./admin FORM:5        # Cross
./admin FORM:6        # Wave
./admin FORM:7        # Star
```

## File Structure

```
swarmgcs/
├── telemetry.h      # Protocol definitions, config (MAX_DRONES, ports)
├── formations.h     # Formation coordinates (easily extensible)
├── server.c         # Ground Control Station with threading & collision avoidance
├── client.c         # Drone flight controller (simulated)
├── admin.c          # Admin console for fleet commands
├── launch.sh        # Orchestration script
├── Makefile         # Build automation
└── anomalies.log    # Flight log with file locking
```

## Safety Features

### Collision Avoidance
```c
pthread_mutex_lock(&grid_mutex);
if (airspace[new_y][new_x] != EMPTY) {
    // Cell occupied - reject move, log event
    log_anomaly("Collision avoided");
}
pthread_mutex_unlock(&grid_mutex);
```
Each position update is atomic - no two drones can occupy the same cell.

### Emergency Response
When battery falls below 15%, the drone:
1. Raises `SIGUSR1` signal to alert GCS
2. Automatically enters RTB mode
3. Returns to its designated landing pad
4. Logs the emergency to flight log

### Flight Logging with File Locking
```c
struct flock lock = { .l_type = F_WRLCK, .l_whence = SEEK_END };
fcntl(log_fd, F_SETLKW, &lock);  // Acquire exclusive lock
write(log_fd, log_entry, len);    // Write log
lock.l_type = F_UNLCK;
fcntl(log_fd, F_SETLK, &lock);    // Release lock
```
Multiple drone threads can safely log without corrupting entries.

## Role-Based Access Control

| Role | Permissions | Restricted |
|------|-------------|------------|
| **Admin** | LAUNCH, RTB, FORM, STATUS, SHUTDOWN | - |
| **Drone** | UPDATE (position telemetry only) | All admin commands |

Unauthorized command attempts are logged and rejected.

## Extending the System

### Adding More Drones
1. Edit `telemetry.h`: Change `MAX_DRONES` (e.g., to 8)
2. Edit `formations.h`: Add coordinates for new drones in each formation
3. Recompile and run additional clients: `./client F`, `./client G`, `./client H`

### Adding New Formations
Edit `formations.h` and add a new formation array with coordinates for each drone.

## Real-World Applications

- **Agricultural Drone Fleets**: Coordinated field surveying
- **Search & Rescue**: Formation searching with automatic RTB
- **Warehouse Logistics**: Multi-drone package handling
- **Infrastructure Inspection**: Bridge/pipeline monitoring
- **Event Coverage**: Aerial photography coordination

## License

Educational project for OS Lab (EGC 301P).
