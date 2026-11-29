#include "autoplay.h"

#define BTN_A 0x8000
#define BTN_B 0x4000
#define BTN_START 0x1000

struct step {
    u32 pass; /* first game-loop pass the input is held */
    u32 passes;
    u16 button;
    s8 stick_x;
    s8 stick_y;
};

/* Pass numbers are from power-on in Ares, which runs the game deterministically. */
static const struct step script[] = {
    { 400, 2, BTN_START, 0, 0 }, /* title screen */
    { 560, 2, BTN_A, 0, 0 },     /* file select: the cursor starts on Game A */
    /* Castle grounds once the intro is over (fixed-tick builds reach gameplay around pass 1900): run,
     * jump, turn, run again with three jumps in a row, then curve away. */
    { 2000, 120, 0, 0, 80 },
    { 2030, 3, BTN_A, 0, 80 },
    { 2120, 45, 0, 80, 0 },
    { 2165, 120, 0, 0, 80 },
    { 2200, 3, BTN_A, 0, 80 },
    { 2212, 3, BTN_A, 0, 80 },
    { 2224, 3, BTN_A, 0, 80 },
    { 2290, 90, 0, -60, 60 },
};

/* Castle intro: B every 40 passes closes Peach's letter and Lakitu's dialog whenever they appear. */
#define INTRO_B_FROM 620
#define INTRO_B_TO 3600
#define INTRO_B_EVERY 40

/* Steps can overlap: their buttons combine, and the stick comes from whichever step sets one. The real
 * controller is ignored entirely, so a keypress in an Ares window can't change a test run. */
void autoplay_apply(OSContPad *pad, u32 pass) {
    OSContPad out = { 0 };
    for (u32 i = 0; i < sizeof(script) / sizeof(script[0]); i++) {
        const struct step *s = &script[i];
        if (pass >= s->pass && pass < s->pass + s->passes) {
            out.button |= s->button;
            if (s->stick_x != 0 || s->stick_y != 0) {
                out.stick_x = s->stick_x;
                out.stick_y = s->stick_y;
            }
        }
    }
    if (pass >= INTRO_B_FROM && pass < INTRO_B_TO && (pass - INTRO_B_FROM) % INTRO_B_EVERY < 2) {
        out.button |= BTN_B;
    }
    *pad = out;
}
