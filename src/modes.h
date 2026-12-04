/* Game modes on top of Kaze's game (NET=1 and LOCAL=1 builds): so far HORSE, where the players take
 * turns at a star (src/modes.c). */
#pragma once

#include "hack.h"

/* Call at the start of every game-loop pass, once both players' input for the pass is known. Menus
 * take the input they use away from the game. */
void modes_pass(OSContPad pads[2]);

/* Adds the modes' backdrop and the star's name, in the game's own text font, to the display list being
 * built: call after render_game. Display only. */
void modes_draw(void);

/* Whose camera and HUD a console that plays `local` shows: the runner's during a run. */
u32 modes_view_player(u32 local);

/* The player who alone plays the coming pass (a HORSE run, from the warp into its course), or -1: the
 * other player's input isn't used then. Call before modes_pass; it depends only on the game state,
 * so both consoles agree. */
s32 modes_solo_player(void);

/* Whether HORSE is on: the game is on HORSE's save, not the player's. */
int modes_horse(void);

/* The modes' state, for the state hash: the same on both consoles. */
const void *modes_state(u32 *bytes);
