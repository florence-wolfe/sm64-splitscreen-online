/* The courses for picking a star in game modes: the 15 main courses, then the Bowser and secret courses
 * and the castle. Their levels and short names, and the stars outside the main courses. The main
 * courses' stars' names come from the game itself (src/modes.c). */
#pragma once

#include "hack.h"

#define COURSES 25
#define MAIN_COURSES 15
#define COURSE_STARS 7 /* a main course's: six acts' stars, then the 100-coin star */

/* How a run starts besides warping in (src/modes.c): for Toad's and MIPS's stars, a save with 50 stars
 * (and for MIPS's second, his first); for Lakitu Skip, the castle grounds as on a new file, from the
 * intro's pipe. */
enum star_setup { SETUP_PLAIN, SETUP_CASTLE, SETUP_CASTLE_MIPS, SETUP_NEW_FILE };

/* Routes instead of stars (stars' numbers are 5 bits): the run ends as the runner opens the castle's
 * front door, or enters the course's pipe. */
#define GOAL_DOOR 0x20
#define GOAL_PIPE 0x21

/* A star outside the main courses, or a route: its number in the save (the star object's
 * oBhvParams >> 24) or GOAL_*, where its run starts (level, area, warp node), and its name. */
struct extra_star {
    u8 index, level, area, node, setup;
    const char *name;
};

struct course {
    const char *name; /* short, as speedrunners and Usamune's ROM write them */
    u8 level;
    u8 stars;
    const struct extra_star *extra; /* 0 for a main course: its stars start at area 1's node 0x0A */
};

/* Index course - 1. */
extern const struct course courses[COURSES];
