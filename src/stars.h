/* Whose stars: player 1's (Mario's) or player 2's (Luigi's), for the HUD's two star counters
 * (src/stars.c). */
#pragma once

#include "hack.h"

/* The current save file's stars: counts[0] player 1's, counts[1] player 2's. */
void stars_counts(u32 counts[2]);

/* The current save file's stars in a course (its index: course number - 1), a bit per star: the ones
 * collected, and which of those are player 2's. Nothing collected without a save file. */
void stars_course(u32 course, u8 *got, u8 *of_player2);
