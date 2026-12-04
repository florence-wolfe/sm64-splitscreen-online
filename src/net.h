/* Lockstep netplay (NET=1 builds, playing either player): both consoles run the same game from the
 * same inputs. Each pass, this console's controller input goes to the other console, and both use it
 * this console's player's input delay later; a pass waits until the other console's input for it has
 * arrived. The players' delays may differ and change during the game: player 1's computer picks them
 * from the ping when the consoles connect, then from how early each console's inputs arrive at the
 * other (NET_LEAD); it also has a console that runs ahead of the other hold a pass back a video frame
 * (NET_HOLD). Each logic tick's state hash is exchanged too, so a desync is reported on the tick it
 * happens. A pass only one player plays (a HORSE run) takes no delay on their console: it plays it at
 * once and sends the input, and the other console replays it as it arrives. */
#pragma once

#include "hack.h"

/* The largest input delay (passes between reading a controller and using its input) a computer may
 * choose. */
#define NET_MAX_INPUT_DELAY 8

/* Call once per pass with this console's controller input; fills both players' pads for the pass,
 * waiting for the other console's input if it hasn't arrived. The first call waits for the other
 * console to connect. */
void net_pass(OSContPad local, OSContPad pads[2], u32 pass);

/* Call over and over while a pass waits for its video frame: takes what the link has brought, so
 * that the other console's inputs are timed as they arrive. */
void net_idle(void);

/* At the end of a pass: the video frames it should take. Normally TICK_FRAMES_PER_PASS; none when
 * this console is following a solo player (a HORSE run) and has fallen behind them, after a network
 * hiccup, so the next pass starts at once, to catch up; one more when its computer asked it to hold
 * back (NET_HOLD). Only this console's picture shows either. */
u32 net_pace_frames(void);

/* Call with each logic tick's state hash. */
void net_check_sum(u16 tick, u32 hash);

/* A player's name, as their app sent it (upper case, at most 6 characters; empty from an older app). */
const char *net_player_name(u32 player);

#ifdef REPLAY
/* In src/hook.c: this console's player's input for a pass, from the recorded route. */
OSContPad hook_replay_input(u32 pass);
#endif
