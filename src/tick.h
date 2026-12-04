/* Deterministic game-loop timing: exactly one logic tick per game-loop pass, at 30 passes a second.
 * Kaze's hack instead runs logic from a real-time accumulator, so which pass a tick lands on (and
 * which input it sees) depends on timing; lockstep netplay needs ticks fixed to passes. */
#pragma once

#include "hack.h"

/* Replaces play_mode_normal's osGetTime() call (see tools/patch_rom.py). */
u64 tick_play_mode_time(void);

/* A pass's video frames, for one logic tick each 1/30 s. */
#define TICK_FRAMES_PER_PASS 2

/* Waits until at least `frames` video frames have passed since the previous call: normally
 * TICK_FRAMES_PER_PASS (src/net.c may ask for none or one more). */
void tick_pace_frame(u32 frames);

/* The CPU count when tick_pace_frame last returned: when the current pass started. */
extern u32 tick_pass_start;

/* Replaces play_mode_normal's camera update, which updated only the camera of the view being drawn
 * that pass, with an update of both players' cameras every tick. */
void tick_update_cameras(u8 *area);
