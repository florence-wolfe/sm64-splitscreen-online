/* Lockstep netplay (NET=1 builds, playing either player): both consoles run the same game from the
 * same inputs. Each pass, this console's controller input goes to the other console, and both use it
 * the input delay later; a pass waits until the other console's input for it has arrived. The
 * computers pick the input delay from the ping when they connect. Each logic tick's state hash is
 * exchanged too, so a desync is reported on the tick it happens. A pass only one player plays (a HORSE
 * run) takes no delay on their console: it plays it at once and sends the input, and the other console
 * replays it as it arrives. */
#pragma once

#include "hack.h"

/* The largest input delay (passes between reading a controller and using its input) a computer may
 * choose. */
#define NET_MAX_INPUT_DELAY 8

/* Waits for the other console to connect, the first time; returns the input delay. */
u32 net_connect(void);

/* Call once per pass with this console's controller input; fills both players' pads for the pass,
 * waiting for the other console's input if it hasn't arrived. The first call waits for the other
 * console to connect. */
void net_pass(OSContPad local, OSContPad pads[2], u32 pass);

/* At the end of a pass: whether this console is following a solo player (a HORSE run) and has fallen
 * behind them, after a network hiccup; the next pass may then start at once, to catch up. Only this
 * console's picture shows it. */
int net_hurry(void);

/* Call with each logic tick's state hash. */
void net_check_sum(u16 tick, u32 hash);

/* A player's name, as their app sent it (upper case, at most 6 characters; empty from an older app). */
const char *net_player_name(u32 player);
