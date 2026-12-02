/* Single-view builds draw only the local player's camera, full screen, instead of Kaze's split screen.
 * VIEW=1 or VIEW=2 builds fix the local player at build time (LOCAL_PLAYER 0 or 1). A NET=1 build plays
 * either side: its computer says which when the consoles connect, before anything is drawn
 * (src/net.c). tools/patch_rom.py makes render_game always take its full-screen path;
 * view_before_render chooses whose camera that path draws. */
#pragma once

#include "hack.h"

#ifdef NET
extern u32 net_local_player;
#define LOCAL_PLAYER net_local_player
#endif

/* Whose camera and HUD this console shows: its own player's, or in game modes the runner's
 * (src/modes.c). */
#ifdef MODES
#include "modes.h"
#define VIEW_PLAYER modes_view_player(LOCAL_PLAYER)
#else
#define VIEW_PLAYER LOCAL_PLAYER
#endif

/* Call right before and right after render_game: they point gCamera at the camera of the view being
 * drawn (the local one, or in split screen the half drawn this pass) and put the logic's back. */
void view_before_render(void);
void view_after_render(void);
