/* Text on screen in the game's HUD font (src/notice.c): notices in NET=1 builds, and game modes' lines
 * (src/modes.c). Text is upper case; the font also has digits, ' " , - ! ? & . : < and >. */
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

/* Lines of text over every frame the game shows from now on, each centred, the first with its top at
 * y = top and the rest 18 pixels apart; lines longer than 26 characters aren't drawn. The lines are
 * read when frames are shown, so they must stay valid until replaced. count 0 clears them. */
void notice_lines(const char *const *lines, u32 count, u32 top);

/* Text at a spot over every frame the game shows from now on, in one of NOTICE_LABELS slots: its left
 * edge at x, or its right edge there if right_aligned, its top at y. Like notice_lines, the text is read
 * when frames are shown; 0 clears the slot. */
#define NOTICE_LABELS 4
void notice_label(u32 slot, u32 x, u32 y, int right_aligned, const char *text);

/* Adds a translucent box behind the lines, at least min_width wide (for text drawn into the display
 * list too), to the display list being built: call after render_game. The lines themselves are drawn
 * into the finished frame by notice_swap. */
void notice_backdrop(u32 min_width);

/* In place of the game's osViSwapBuffer calls in display_and_vsync (tools/patch_rom.py): draws the
 * shown text, if any, into the finished frame, then shows it; in QUICK_DISPLAY builds then this pass's
 * frame as well, once it's finished, if it can still go up in time (src/display.c). */
void notice_swap(void *framebuffer);

/* QUICK_DISPLAY builds, after the logic: the last pass's frame, with the shown text, if it missed its
 * video frame and is finished now (src/display.c). */
void notice_late_frame(void);
