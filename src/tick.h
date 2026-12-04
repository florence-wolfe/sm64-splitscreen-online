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
 * TICK_FRAMES_PER_PASS (src/net.c may ask for none or one more). Single-view builds keep the passes on a
 * schedule instead, `frames` after the last one's due time, and catch up when behind (tick_skip_drawing). */
void tick_pace_frame(u32 frames);

/* Single-view builds: time the pass spent waiting for the other console (src/net.c), in CPU counts. The
 * schedule moves on by it, since skipping drawing can't make up for the other console: only a
 * console's own slow passes have it catch up. */
void tick_waited(u32 count);

/* Single-view builds: the coming pass catches up by not drawing. Its logic and render_game run as
 * always, but its frame isn't sent to the RSP or shown (src/hook.c). */
extern int tick_skip_drawing;

/* The CPU count when tick_pace_frame last returned: when the current pass started. */
extern u32 tick_pass_start;

/* Replaces play_mode_normal's camera update, which updated only the camera of the view being drawn
 * that pass, with an update of both players' cameras every tick. */
void tick_update_cameras(u8 *area);
