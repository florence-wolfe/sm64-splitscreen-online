#include "courses.h"

/* The red coins' star, entered as from the castle (node 0x0A of area 1). */
#define RED_COINS(level) { 0, level, 1, 0x0A, SETUP_PLAIN, "RED COINS" }
/* A Bowser course without its star: to the pipe into Bowser's arena. */
#define TO_THE_PIPE(level) { GOAL_PIPE, level, 1, 0x0A, SETUP_PLAIN, "TO THE PIPE" }

static const struct extra_star bitdw[] = { RED_COINS(17), TO_THE_PIPE(17) };
static const struct extra_star bitfs[] = { RED_COINS(19), TO_THE_PIPE(19) };
static const struct extra_star bits[] = { RED_COINS(21), TO_THE_PIPE(21) };
static const struct extra_star cotmc[] = { RED_COINS(28) };
static const struct extra_star totwc[] = { RED_COINS(29) };
static const struct extra_star vcutm[] = { RED_COINS(18) };
static const struct extra_star wmotr[] = { RED_COINS(31) };
static const struct extra_star sa[] = { RED_COINS(20) };
/* The box at the bottom, and the star finishing the slide in under 21 seconds spawns (pss_end_slide). */
static const struct extra_star pss[] = {
    { 0, 27, 1, 0x0A, SETUP_PLAIN, "THE BOX" },
    { 1, 27, 1, 0x0A, SETUP_PLAIN, "UNDER 21 SECONDS" },
};
/* From the nearest door: the basement's (area 3) for Toad 1 and MIPS, upstairs (area 2) for Toads 2 and
 * 3. Node 0 is the left door of each pair, where the lobby's door leads. Then Lakitu Skip, in the castle
 * grounds (level 16) from the pipe the game starts with, to the castle's door. */
static const struct extra_star castle[] = {
    { 0, 6, 3, 0x00, SETUP_CASTLE, "TOAD 1" },
    { 1, 6, 2, 0x00, SETUP_CASTLE, "TOAD 2" },
    { 2, 6, 2, 0x00, SETUP_CASTLE, "TOAD 3" },
    { 3, 6, 3, 0x00, SETUP_CASTLE, "MIPS 1" },
    { 4, 6, 3, 0x00, SETUP_CASTLE_MIPS, "MIPS 2" },
    { GOAL_DOOR, 16, 1, 0x00, SETUP_NEW_FILE, "LAKITU SKIP" },
};

#define EXTRA(name, level, stars) { name, level, sizeof(stars) / sizeof(stars[0]), stars }

/* Level numbers are vanilla's; Kaze's gLevelToCourseNumTable (0x80215D98) matches. */
const struct course courses[COURSES] = {
    { "BOB", 9, COURSE_STARS, 0 },  { "WF", 24, COURSE_STARS, 0 },  { "JRB", 12, COURSE_STARS, 0 },
    { "CCM", 5, COURSE_STARS, 0 },  { "BBH", 4, COURSE_STARS, 0 },  { "HMC", 7, COURSE_STARS, 0 },
    { "LLL", 22, COURSE_STARS, 0 }, { "SSL", 8, COURSE_STARS, 0 },  { "DDD", 23, COURSE_STARS, 0 },
    { "SL", 10, COURSE_STARS, 0 },  { "WDW", 11, COURSE_STARS, 0 }, { "TTM", 36, COURSE_STARS, 0 },
    { "THI", 13, COURSE_STARS, 0 }, { "TTC", 14, COURSE_STARS, 0 }, { "RR", 15, COURSE_STARS, 0 },
    EXTRA("BITDW", 17, bitdw),      EXTRA("BITFS", 19, bitfs),      EXTRA("BITS", 21, bits),
    EXTRA("PSS", 27, pss),          EXTRA("COTMC", 28, cotmc),      EXTRA("TOTWC", 29, totwc),
    EXTRA("VCUTM", 18, vcutm),      EXTRA("WMOTR", 31, wmotr),      EXTRA("SA", 20, sa),
    EXTRA("CASTLE", 6, castle),
};
