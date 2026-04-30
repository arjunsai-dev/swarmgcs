#!/bin/bash

# SwarmGCS - Ground Control Station Launch Script
# This script compiles and launches the drone fleet management system

set -e  # Exit on any error

# Colors for terminal output
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
CYAN='\033[0;36m'
NC='\033[0m' # No Color

echo -e "${CYAN}╔════════════════════════════════════════════════════╗${NC}"
echo -e "${CYAN}║     SwarmGCS - Ground Control Station             ║${NC}"
echo -e "${CYAN}║     Distributed Drone Fleet Management            ║${NC}"
echo -e "${CYAN}╚════════════════════════════════════════════════════╝${NC}"
echo ""

# Store PIDs for cleanup
DRONE_PIDS=()
SERVER_PID=""

# Cleanup function to kill all background processes
cleanup() {
    echo -e "\n${YELLOW}Shutting down...${NC}"
    
    # Kill drone clients
    for pid in "${DRONE_PIDS[@]}"; do
        if kill -0 "$pid" 2>/dev/null; then
            kill "$pid" 2>/dev/null || true
        fi
    done
    
    # Kill server
    if [ -n "$SERVER_PID" ] && kill -0 "$SERVER_PID" 2>/dev/null; then
        kill "$SERVER_PID" 2>/dev/null || true
    fi
    
    # Wait a moment then force kill any remaining
    sleep 1
    for pid in "${DRONE_PIDS[@]}"; do
        if kill -0 "$pid" 2>/dev/null; then
            kill -9 "$pid" 2>/dev/null || true
        fi
    done
    
    echo -e "${GREEN}All processes terminated.${NC}"
    exit 0
}

# Register cleanup on script exit
trap cleanup SIGINT SIGTERM EXIT

# Check for required files
echo -e "${YELLOW}[1/4] Checking source files...${NC}"
required_files=("server.c" "client.c" "admin.c" "telemetry.h" "formations.h")
for file in "${required_files[@]}"; do
    if [ ! -f "$file" ]; then
        echo -e "${RED}Error: Missing required file: $file${NC}"
        exit 1
    fi
done
echo -e "${GREEN}      All source files present.${NC}"

# Compile the programs
echo -e "${YELLOW}[2/4] Compiling...${NC}"

echo -n "      Compiling server.c... "
gcc -Wall -Wextra -o server server.c -pthread
echo -e "${GREEN}done${NC}"

echo -n "      Compiling client.c... "
gcc -Wall -Wextra -o client client.c
echo -e "${GREEN}done${NC}"

echo -n "      Compiling admin.c... "
gcc -Wall -Wextra -o admin admin.c
echo -e "${GREEN}done${NC}"

echo -e "${GREEN}      Compilation successful!${NC}"

# Clear any existing anomalies log
echo -e "${YELLOW}[3/4] Initializing environment...${NC}"
> anomalies.log
echo -e "${GREEN}      Cleared anomalies.log${NC}"

# Start server in background and capture its output initially
echo -e "${YELLOW}[4/4] Launching swarm...${NC}"

# Start the server in background
./server &
SERVER_PID=$!
echo -e "${GREEN}      Server started (PID: $SERVER_PID)${NC}"

# Wait for server to initialize
sleep 1

# Check if server is still running
if ! kill -0 "$SERVER_PID" 2>/dev/null; then
    echo -e "${RED}Error: Server failed to start${NC}"
    exit 1
fi

# Launch drone clients in background
echo -e "${GREEN}      Launching drones...${NC}"
for drone_id in A B C D E; do
    ./client "$drone_id" > /dev/null 2>&1 &
    pid=$!
    DRONE_PIDS+=("$pid")
    echo -e "${CYAN}        Drone $drone_id launched (PID: $pid)${NC}"
    sleep 0.2  # Stagger launches slightly
done

echo ""
echo -e "${GREEN}═══════════════════════════════════════════════════════${NC}"
echo -e "${GREEN}  Swarm ready! All drones at base.${NC}"
echo -e "${CYAN}  Run: ./admin LAUNCH    to launch drones${NC}"
echo -e "${CYAN}       ./admin FORM:n    to change formation (n=0-7)${NC}"
echo -e "${CYAN}       ./admin RTB       to return to base${NC}"
echo -e "${GREEN}  Press Ctrl+C to shutdown.${NC}"
echo -e "${GREEN}═══════════════════════════════════════════════════════${NC}"
echo ""

# Bring server to foreground by waiting on it
# This allows Ctrl+C to be caught and cleanup to run
wait $SERVER_PID
