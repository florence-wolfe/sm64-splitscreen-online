/* The game's calls that tools/patch_rom.py points at our code, one per point in a game-loop pass:
 * controller read, level script (logic, then render_game), and display_and_vsync. */
#include "autoplay.h"
#include "checksum.h"
#include "hack.h"
#include "perf.h"
#include "render_state.h"
#include "replay.h"
#include "tick.h"
#include "view.h"

/* Milestone 1 test: player 2 replays player 1's input from this many game-loop passes ago. */
#define MIRROR_DELAY_FRAMES 15

static OSContPad history[MIRROR_DELAY_FRAMES];
static unsigned int head;
static u32 pass;

/* Replaces the game loop's osContGetReadData(gControllerPads) call, the start of each pass. */
void hook_controller_read(OSContPad *pads) {
    perf_pass_start();
    checksum_report();
    osContGetReadData(pads);
#if defined(REPLAY)
    replay_apply(&pads[0], pass);
#elif defined(AUTOPLAY)
    autoplay_apply(&pads[0], pass);
#endif
#ifdef RECORD
    record_input(&pads[0], pass);
#endif
    pass++;

    /* At boot the game links a player slot only to ports that had a controller plugged in, so with one
     * controller per console player 2 would read nothing. Pin both slots to ports 1 and 2. */
    gControllers[0].controllerData = &pads[0];
    gControllers[1].controllerData = &pads[1];

    pads[1] = history[head];
    history[head] = pads[0];
    head = (head + 1) % MIRROR_DELAY_FRAMES;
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
#ifndef REALTIME_TICKS
    render_state_restore();
#endif
#ifdef RENDER_WRITE_CHECK
    render_check_after();
#endif
    view_after_render();
    perf_add(PERF_RENDER, cpu_count() - start);
}

/* The end of the pass, so it also paces the game loop. */
void hook_display_and_vsync(void) {
    u32 start = cpu_count();
    display_and_vsync();
#ifndef REALTIME_TICKS
    tick_pace_frame();
#endif
    perf_add(PERF_VSYNC, cpu_count() - start);
}
