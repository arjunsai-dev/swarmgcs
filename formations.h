/*
 * formations.h - Drone Formation Definitions
 * 
 * HOW TO ADD/MODIFY FORMATIONS:
 * 1. Each formation is an array of [x, y] coordinates
 * 2. Index 0 = Drone A, Index 1 = Drone B, etc.
 * 3. Grid is GRID_WIDTH (50) x GRID_HEIGHT (20)
 * 4. If you change MAX_DRONES in telemetry.h, update formations here too
 * 
 * HOW TO ADD MORE DRONES:
 * 1. Change MAX_DRONES in telemetry.h
 * 2. Add coordinates for the new drones in each formation below
 * 3. Update BASE_PADS array if needed
 */

#ifndef FORMATIONS_H
#define FORMATIONS_H

#include "telemetry.h"

// Formation IDs
#define FORMATION_V        0
#define FORMATION_LINE     1
#define FORMATION_DIAMOND  2
#define FORMATION_ARC      3
#define FORMATION_CROSS    4
#define FORMATION_WAVE     5
#define FORMATION_STAR     6
#define NUM_FORMATIONS     7

// Formation names for display
static const char *FORMATION_NAMES[NUM_FORMATIONS] = {
    "V-Shape", "Line", "Diamond", "Arc", 
    "Cross", "Wave", "Star"
};

/*
 * Formation definitions: FORMATIONS[formation_id][drone_index] = {x, y}
 * 
 * Currently configured for MAX_DRONES = 5 (A, B, C, D, E)
 * Grid: 50 wide x 20 tall
 * 
 * To add more drones: add more {x, y} pairs to each formation
 */
static const int FORMATIONS[NUM_FORMATIONS][MAX_DRONES][2] = {
    // FORMATION_V (0) - Classic V shape
    //   A=tip, B/C=wings, D/E=outer wings
    {
        {25, 2},   // A - tip
        {18, 8},   // B - left wing
        {32, 8},   // C - right wing
        {11, 14},  // D - far left
        {39, 14}   // E - far right
    },
    
    // FORMATION_LINE (1) - Horizontal line across middle
    {
        {5, 10},   // A
        {15, 10},  // B
        {25, 10},  // C
        {35, 10},  // D
        {45, 10}   // E
    },
    
    // FORMATION_DIAMOND (2) - Diamond shape
    {
        {25, 2},   // A - top
        {15, 10},  // B - left
        {35, 10},  // C - right
        {25, 18},  // D - bottom
        {25, 10}   // E - center
    },
    
    // FORMATION_ARC (3) - Semi-circle / Arc shape
    //   Drones form upper half of a circle
    {
        {25, 4},   // A - top center
        {12, 8},   // B - left upper
        {38, 8},   // C - right upper
        {6, 14},   // D - left edge
        {44, 14}   // E - right edge
    },
    
    // FORMATION_CROSS (4) - Plus/cross shape
    {
        {25, 2},   // A - top
        {25, 10},  // B - center
        {25, 18},  // C - bottom
        {10, 10},  // D - left
        {40, 10}   // E - right
    },
    
    // FORMATION_WAVE (5) - Sine wave pattern
    {
        {5, 10},   // A
        {15, 5},   // B
        {25, 10},  // C
        {35, 15},  // D
        {45, 10}   // E
    },
    
    // FORMATION_STAR (6) - Star/pentagon points
    {
        {25, 2},   // A - top
        {10, 8},   // B - left upper
        {18, 18},  // C - left lower
        {32, 18},  // D - right lower
        {40, 8}    // E - right upper
    }
};

/*
 * Base landing pad positions - each drone has its own pad
 * Pads are evenly distributed across the grid width
 * Y coordinate is BASE_Y (below visible grid)
 */
static inline void get_base_pad(int drone_index, int *x, int *y) {
    // Distribute pads evenly across grid width
    int spacing = GRID_WIDTH / (MAX_DRONES + 1);
    *x = spacing * (drone_index + 1);
    *y = BASE_Y;
}

/*
 * Get formation position for a specific drone
 */
static inline void get_formation_position(int formation_id, int drone_index, int *x, int *y) {
    if (formation_id >= 0 && formation_id < NUM_FORMATIONS && 
        drone_index >= 0 && drone_index < MAX_DRONES) {
        *x = FORMATIONS[formation_id][drone_index][0];
        *y = FORMATIONS[formation_id][drone_index][1];
    } else {
        // Default to center if invalid
        *x = GRID_WIDTH / 2;
        *y = GRID_HEIGHT / 2;
    }
}

#endif // FORMATIONS_H
