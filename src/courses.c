#include "courses.h"

/* Level numbers (vanilla's; Kaze's gLevelToCourseNumTable, 0x80215D98, matches). */
const u8 course_levels[COURSES] = { 9, 24, 12, 5, 4, 7, 22, 8, 23, 10, 11, 36, 13, 14, 15 };

/* Short, as speedrunners and Usamune's ROM write them. */
const char *const course_names[COURSES] = {
    "BOB", "WF", "JRB", "CCM", "BBH", "HMC", "LLL", "SSL", "DDD", "SL", "WDW", "TTM", "THI", "TTC", "RR",
};
