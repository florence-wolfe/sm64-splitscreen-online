/* On-screen notice while a pass waits for the other console (NET=1 builds). */
#pragma once

#include "hack.h"

/* Draws "WAITING FOR PLAYER <player>" into the frame the VI is showing, which stays on screen while the
 * game is stopped. Pass the framebuffer it returned last time during the same wait (0 at first): it
 * draws only when the VI has moved to another framebuffer since. */
u32 notice_waiting(u32 player, u32 drawn);
