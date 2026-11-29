/* Scripted player 1 input for unattended test runs (AUTOPLAY=1 builds only). */
#pragma once

#include "hack.h"

/* Overrides *pad while a script entry covers this game-loop pass. */
void autoplay_apply(OSContPad *pad, u32 pass);
