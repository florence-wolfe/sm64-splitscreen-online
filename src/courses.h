/* The 15 courses for picking a star in game modes: their levels and short names. The stars' names come
 * from the game itself (src/modes.c). */
#pragma once

#include "hack.h"

#define COURSES 15
#define COURSE_STARS 7 /* six acts' stars, then the 100-coin star */

/* Index course - 1. */
extern const u8 course_levels[COURSES];
extern const char *const course_names[COURSES];
