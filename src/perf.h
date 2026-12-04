/* Per-pass timing of the game loop, reported over IS-Viewer every PERF_REPORT_PASSES passes. */
#pragma once

#include "cpu.h"

enum perf_part {
    PERF_LEVEL_SCRIPT, /* level_script_execute, which includes render_game */
    PERF_RENDER,       /* render_game */
    PERF_VSYNC,        /* display_and_vsync and the pacing wait after it */
    PERF_NET,          /* net_pass, mostly waiting for the other console's input */
};

/* Call once per game-loop pass, at the same point each time. */
void perf_pass_start(void);

/* Adds count CPU Count ticks to part of the pass in progress. */
void perf_add(enum perf_part part, u32 count);

/* QUICK_DISPLAY builds: a frame wasn't finished in time to go up at the end of its pass (0), or went up
 * after the next pass's logic instead (1). */
void perf_late_frame(int sooner);

/* Single-view builds: a pass caught up without drawing (src/tick.c). */
void perf_skipped_pass(void);
