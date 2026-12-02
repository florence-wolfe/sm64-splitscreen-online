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
    /* Gameplay starts around pass 2330 (logic tick = pass - 436 from here on). Head for the castle. */
    { 2360, 300, 0, -20, 80 },
};

/* Castle intro: B every 40 passes closes Peach's letter and Lakitu's dialog whenever they appear. */
#define INTRO_B_FROM 620
#define INTRO_B_TO 2340
#define INTRO_B_EVERY 40

#ifdef MODES_TEST
/* HORSE test (LOCAL=1 or NET=1 builds with EXTRA_CFLAGS=-DMODES_TEST; src/modes.c clicks the HORSE button
 * and moves the runners): Start at the title; once HORSE is up, B twice, which vetoes the first warm-up
 * star for both players; then A now and then, which accepts the next, readies the runner, moves on
 * from messages and starts the star the setter is on. */
#define MODES_B_AT 640
#define MODES_A_FROM 700
#ifdef MODES_TEST_SLOW
#define MODES_A_EVERY 200 /* messages stay up their full time, for screenshots */
#else
#define MODES_A_EVERY 50
#endif
#endif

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
#ifdef MODES_TEST
    /* Only Start from the script: HORSE replaces the rest. */
    out.button &= BTN_START;
    out.stick_x = out.stick_y = 0;
    if (pass >= MODES_A_FROM && (pass - MODES_A_FROM) % MODES_A_EVERY < 2) {
        out.button |= BTN_A;
    }
    if (pass - MODES_B_AT < 2 || pass - (MODES_B_AT + 20) < 2) {
        out.button |= BTN_B;
    }
#else
    if (pass >= INTRO_B_FROM && pass < INTRO_B_TO && (pass - INTRO_B_FROM) % INTRO_B_EVERY < 2) {
        out.button |= BTN_B;
    }
#endif
    *pad = out;
}
