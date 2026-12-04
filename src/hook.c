/* The game's calls that tools/patch_rom.py points at our code, one per point in a game-loop pass:
 * controller read, level script (logic, then render_game), and display_and_vsync. */
#include "autoplay.h"
#include "checksum.h"
#include "hack.h"
#include "modes.h"
#include "net.h"
#include "notice.h"
#include "perf.h"
#include "render_state.h"
#include "replay.h"
#include "signs.h"
#include "tick.h"
#include "title.h"
#include "view.h"

/* Milestone 1 test, without NET or LOCAL: player 2 replays player 1's input from this many game-loop
 * passes ago. */
#define MIRROR_DELAY_FRAMES 15

#if !defined(NET) && !defined(LOCAL)
static OSContPad history[MIRROR_DELAY_FRAMES];
static unsigned int head;
#endif
static u32 pass;

#if defined(NET) && defined(REPLAY)
/* Each console replays the route as its own player's input, and player 2's console
 * MIRROR_DELAY_FRAMES late: then both players get the input they got on each pass when the route was
 * recorded with the mirror, and a net game reproduces the recording. src/net.c asks for each pass's
 * input when it sends it, in pass order, after the consoles have connected (which says which player
 * this console is). */
OSContPad hook_replay_input(u32 for_pass) {
    u32 shift = LOCAL_PLAYER == 0 ? 0 : MIRROR_DELAY_FRAMES;
    OSContPad pad = { 0 };
    if (for_pass >= shift) {
        replay_apply(&pad, for_pass - shift);
    }
    return pad;
}
#endif

/* Replaces the game loop's osContGetReadData(gControllerPads) call, the start of each pass. */
void hook_controller_read(OSContPad *pads) {
#ifdef VANILLA_TRANSPLANT
    if (pass == 0) {
        void vanilla_transplant_load(void);
        vanilla_transplant_load();
    }
#endif
    perf_pass_start();
    checksum_report();
    osContGetReadData(pads);
    /* osContGetReadData updates only the ports a controller answered on; the others keep whatever was
     * in their pad, which modes_pass writes to (one console's merge put A in an empty port 2 for good,
     * on hardware: Ares answers on every port). Their error stays, saying there's no controller. */
    for (u32 port = 0; port < 2; port++) {
        if (pads[port].errnum != 0) {
            pads[port].button = 0;
            pads[port].stick_x = 0;
            pads[port].stick_y = 0;
        }
    }
#if defined(REPLAY) && !defined(NET) /* NET builds replay in net_pass (hook_replay_input) */
    replay_apply(&pads[0], pass);
#elif defined(AUTOPLAY)
    autoplay_apply(&pads[0], pass);
#endif
#ifdef RECORD
    record_input(&pads[0], pass);
#endif
#ifdef NET
    /* This console's controller is in port 1 whichever player it plays. */
    net_pass(pads[0], pads, pass);
#endif
    pass++;

    /* At boot the game links a player slot only to ports that had a controller plugged in, so with one
     * controller per console player 2 would read nothing. Pin both slots to ports 1 and 2. */
    gControllers[0].controllerData = &pads[0];
    gControllers[1].controllerData = &pads[1];

#if !defined(NET) && !defined(LOCAL)
    pads[1] = history[head];
    history[head] = pads[0];
    head = (head + 1) % MIRROR_DELAY_FRAMES;
#endif
#ifdef MODES
    modes_pass(pads);
#endif
#ifdef VANILLA_TRANSPLANT
    signs_pass();
#endif
}

void *hook_level_script_execute(void *cmd) {
    u32 start = cpu_count();
    void *next = level_script_execute(cmd);
    perf_add(PERF_LEVEL_SCRIPT, cpu_count() - start);
    return next;
}

/* Called from inside level_script_execute, after the logic. */
void hook_render_game(void) {
    u32 start = cpu_count();
#ifdef QUICK_DISPLAY
    notice_late_frame();
#endif
#ifdef NET
    title_subtitle();
#endif
    view_before_render();
#ifdef RENDER_WRITE_CHECK
    void render_check_before(void);
    void render_check_after(void);
    render_check_before();
#endif
#ifndef REALTIME_TICKS
    render_state_save();
#endif
    render_game();
#ifdef MODES
    modes_draw();
#endif
#ifndef REALTIME_TICKS
    render_state_restore();
#endif
#ifdef RENDER_WRITE_CHECK
    render_check_after();
#endif
    view_after_render();
    perf_add(PERF_RENDER, cpu_count() - start);
}

#ifdef LOCAL_PLAYER
/* A pass that catches up without drawing (tick_skip_drawing): of display_and_vsync, only what isn't
 * drawing. Its frame isn't sent to the RSP, swapped in or counted as drawn, so the screen keeps the
 * last one. That last frame's graphics task must be done (its message stays for display_and_vsync to
 * take next pass) before the next pass builds a display list in the pool it used. */
static void skip_display(void) {
    while (*(volatile s32 *)(gGfxVblankQueue + 8) == 0) { /* the queue's message count */
#ifdef NET
        net_idle();
#endif
    }
    if (gGoddardVblankCallback != 0) {
        gGoddardVblankCallback();
        gGoddardVblankCallback = 0;
    }
    gGlobalTimer++;
    perf_skipped_pass();
}
#endif

/* The end of the pass, so it also paces the game loop. */
void hook_display_and_vsync(void) {
    u32 start = cpu_count();
#ifdef LOCAL_PLAYER
    if (tick_skip_drawing) {
        skip_display();
    } else {
        display_and_vsync();
    }
#else
    display_and_vsync();
#endif
#ifndef REALTIME_TICKS
    u32 frames = TICK_FRAMES_PER_PASS;
#ifdef NET
    frames = net_pace_frames();
#endif
    tick_pace_frame(frames);
#endif
    perf_add(PERF_VSYNC, cpu_count() - start);
}
