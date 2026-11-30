/* Notices on screen in NET=1 builds, in the game's HUD font (src/notice.c). Text is upper case. */
#pragma once

#include "hack.h"

/* Draws "WAITING FOR PLAYER <player>" into the frame the VI is showing, which stays on screen while the
 * game is stopped. Pass the framebuffer it returned last time during the same wait (0 at first): it
 * draws only when the VI has moved to another framebuffer since. */
u32 notice_waiting(u32 player, u32 drawn);

/* At power-on, before the game has shown anything: the text on a black screen. */
void notice_power_on(const char *text);

/* The text over the next `frames` frames the game shows. */
void notice_show(const char *text, u32 frames);

/* In place of the game's osViSwapBuffer calls in display_and_vsync (tools/patch_rom.py): draws the
 * shown text, if any, into the finished frame, then shows it. */
void notice_swap(void *framebuffer);
