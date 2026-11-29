/* Deterministic game-loop timing: exactly one logic tick per game-loop pass, at 30 passes a second.
 * Kaze's hack instead runs logic from a real-time accumulator, so which pass a tick lands on (and
 * which input it sees) depends on timing; lockstep netplay needs ticks fixed to passes. */
#pragma once

#include "hack.h"

/* Replaces play_mode_normal's osGetTime() call (see tools/patch_rom.py). */
u64 tick_play_mode_time(void);

/* Waits until at least two video frames have passed since the previous call. */
void tick_pace_frame(void);

/* Replaces play_mode_normal's camera update, which updated only the camera of the view being drawn
 * that pass, with an update of both players' cameras every tick. */
void tick_update_cameras(u8 *area);
