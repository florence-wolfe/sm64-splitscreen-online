/* Recording and replaying player 1's input, so a route someone plays once can be re-run exactly in
 * any build. RECORD=1 builds print a line over IS-Viewer whenever the input changes:
 *   in <pass> <buttons, hex> <stick x> <stick y>
 * and REPLAY=<log> builds compile those lines in (tools/replay_to_c.py) and play them back from
 * power-on in place of the controller. */
#pragma once

#include "hack.h"

struct replay_input {
    u32 pass;
    u16 button;
    s8 stick_x;
    s8 stick_y;
};

void record_input(const OSContPad *pad, u32 pass);
void replay_apply(OSContPad *pad, u32 pass);
