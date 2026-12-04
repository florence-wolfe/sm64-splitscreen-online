/* QUICK_DISPLAY builds: each pass's frame shown at the end of that pass instead of the next (src/display.c). */
#pragma once

#include "hack.h"

/* Waits for the RDP to finish the frame this pass drew, as long as it can still be shown on the video
 * frame that ends the pass, and returns it (a framebuffer for osViSwapBuffer); 0 if it can't. */
void *display_wait_frame(void);

/* After the logic of the pass after one whose frame missed its video frame: that frame, if the RDP has
 * finished it by now, to go up a video frame sooner than display_and_vsync would show it; 0 if not. */
void *display_late_frame(void);
