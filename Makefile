# SwarmGCS - Ground Control Station for Multi-Drone Coordination
# Makefile for building all components

CC = gcc
CFLAGS = -Wall -Wextra -pedantic -std=c11
LDFLAGS_SERVER = -pthread

# Targets
SERVER = server
CLIENT = client
ADMIN = admin

# Source files
SERVER_SRC = server.c
CLIENT_SRC = client.c
ADMIN_SRC = admin.c
HEADERS = telemetry.h formations.h

.PHONY: all clean run demo help

# Default target: build all
all: $(SERVER) $(CLIENT) $(ADMIN)
	@echo "Build complete!"

# Server binary
$(SERVER): $(SERVER_SRC) $(HEADERS)
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS_SERVER)
	@echo "Built: $@"

# Client binary
$(CLIENT): $(CLIENT_SRC) $(HEADERS)
	$(CC) $(CFLAGS) -o $@ $<
	@echo "Built: $@"

# Admin binary
$(ADMIN): $(ADMIN_SRC) $(HEADERS)
	$(CC) $(CFLAGS) -o $@ $<
	@echo "Built: $@"

# Run the launch script
run: all
	@chmod +x launch.sh
	@./launch.sh

# Demo with slower battery drain (for presentations)
demo: all
	@echo "Starting demo mode..."
	@chmod +x launch.sh
	@./launch.sh

# Clean build artifacts
clean:
	rm -f $(SERVER) $(CLIENT) $(ADMIN)
	rm -f anomalies.log
	rm -f *.o
	@echo "Cleaned build artifacts"

# Help target
help:
	@echo "SwarmGCS Makefile Targets:"
	@echo ""
	@echo "  make all      - Build server, client, and admin binaries"
	@echo "  make run      - Build and launch the demo"
	@echo "  make clean    - Remove all build artifacts"
	@echo ""
	@echo "Workflow (drones start at base):"
	@echo "  1. make run                 - Start server + all drones"
	@echo "  2. ./admin LAUNCH           - Launch drones into formation"
	@echo "  3. ./admin FORM:n           - Change formation (n=0-6)"
	@echo "  4. ./admin RTB              - Return all to base"
	@echo "  5. ./admin RECHARGE         - Recharge drones at base"
	@echo ""
	@echo "Admin commands:"
	@echo "  ./admin LAUNCH              - Launch drones from base"
	@echo "  ./admin STATUS              - Get swarm status"
	@echo "  ./admin RTB                 - Return to base"
	@echo "  ./admin RECHARGE            - Recharge drones at base"
	@echo "  ./admin FORM:0-6            - Change formation"
	@echo "  ./admin SHUTDOWN            - Shutdown server"
	@echo ""
	@echo "Formations: 0=V  1=Line  2=Diamond  3=Arc"
	@echo "            4=Cross  5=Wave  6=Star"
	@echo ""
	@echo "To add more drones: Edit MAX_DRONES in telemetry.h"
	@echo "                    Add positions in formations.h"
