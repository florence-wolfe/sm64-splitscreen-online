#include "tick.h"
#include "cpu.h"
#include "view.h"
#ifdef NET
#include "net.h"
#endif

static u32 last_frame_vblank;
u32 tick_pass_start;

/* play_mode_normal adds (returned time - gPlayTimeLast) to gPlayTimeAccumulator and runs a tick while
 * the accumulator exceeds PLAY_TICK, subtracting PLAY_TICK each time. Emptying the accumulator and
 * returning exactly one tick past the last time therefore gives one tick per call, with nothing left
 * over to drift into an extra tick later. */
u64 tick_play_mode_time(void) {
    gPlayTimeAccumulator = 0;
    return gPlayTimeLast + PLAY_TICK + 1;
}

/* With one tick per pass, passes must come at the 30 Hz tick rate. Split-screen gameplay normally runs
 * a pass per video frame; menus already take two. The game's vblank queue gets a message every video
 * frame, so receiving from it until enough frames have passed paces the loop without busy-waiting. */
static void update_player_camera(u8 *area, u32 player) {
    sMarioCamState = gPlayerCameraState + player * PLAYER_CAMERA_STATE_SIZE;
    update_camera(*(void **)(area + (player == 0 ? AREA_CAMERA_P1 : AREA_CAMERA_P2)));
}

/* Kaze's code updates a player's camera only on the passes that draw that player's view, so a console
 * that skips the other player's view would never update their camera, and Mario's movement depends
 * on his camera's yaw. update_camera leaves gCamera at the last camera updated, and drawing takes its
 * camera from gCamera's player, so src/view.c points gCamera at the local player's camera just for
 * drawing. The update order itself doesn't change the game state (checked both ways on the castle
 * route), but every console uses the same one anyway. */
void tick_update_cameras(u8 *area) {
    update_player_camera(area, 0);
    update_player_camera(area, 1);
}

/* Single-view builds catch up when a pass runs long: passes are due every TICK_FRAMES_PER_PASS video
 * frames, and one that ends a video frame or more behind has the next skip its drawing, the larger
 * part of a pass, so the game keeps its speed and shows a frame twice instead of going slow (HMC's
 * passes ran over 33 ms). The game state is the same either way: render_game still runs, and drawing
 * never decides the game state (each console draws a different view). More than CATCH_UP_FRAMES behind,
 * as after a level loads, the schedule starts again from now instead. */
#define CATCH_UP_FRAMES 8

#define VBLANK_COUNT (CPU_COUNT_HZ / 1000 * 1001 / 60) /* a video frame (NTSC) in CPU counts */

int tick_skip_drawing;
#ifdef LOCAL_PLAYER
static u32 due;
static u32 waited;
#endif

#ifdef LOCAL_PLAYER
#define M_MARIO_OBJ 0x88
#define MARIO_STATE_SIZE 0xE8
s32 obj_is_in_view(void *node, void *matrix);

/* geo_process_object's call to obj_is_in_view (0x8017E4E0): on a pass that catches up without drawing,
 * every object but the players' Marios counts as out of view, so their models aren't processed, which
 * is most of render_game. geo_process_object has advanced their animations by then, which the logic
 * reads. The Marios are processed as on any pass, since what they hold is placed only when they're
 * drawn (vanilla's HOLP) and their throws use it. */
s32 tick_obj_is_in_view(u8 *obj, void *matrix) {
    if (tick_skip_drawing && obj != *(u8 **)(gMarioStates + M_MARIO_OBJ) &&
        obj != *(u8 **)(gMarioStates + MARIO_STATE_SIZE + M_MARIO_OBJ)) {
        return 0;
    }
    return obj_is_in_view(obj, matrix);
}
#endif

void tick_waited(u32 count) {
#ifdef LOCAL_PLAYER
    waited += count;
    while (waited >= VBLANK_COUNT) {
        waited -= VBLANK_COUNT;
        due++;
    }
#else
    (void)count;
#endif
}

void tick_pace_frame(u32 frames) {
#ifdef LOCAL_PLAYER
    due += frames;
    if ((s32)(gNumVblanks - due) > CATCH_UP_FRAMES) {
        due = gNumVblanks;
    }
    tick_skip_drawing = (s32)(gNumVblanks - due) >= 1;
#ifdef SKIP_TEST
    /* EXTRA_CFLAGS=-DSKIP_TEST=N: player N's console also skips every third pass's drawing, for checking
     * that skipping doesn't change the game state. */
    if (LOCAL_PLAYER == SKIP_TEST - 1 && gGlobalTimer % 3 == 0) {
        tick_skip_drawing = 1;
    }
#endif
    last_frame_vblank = due - frames;
#endif
    while (gNumVblanks - last_frame_vblank < frames) {
#ifdef NET
        /* The same receive, polling the link while it waits (net_idle). */
        while (osRecvMesg(gGameVblankQueue, &gMainReceivedMesg, OS_MESG_NOBLOCK) != 0) {
            net_idle();
        }
#else
        osRecvMesg(gGameVblankQueue, &gMainReceivedMesg, OS_MESG_BLOCK);
#endif
    }
    last_frame_vblank = gNumVblanks;
    tick_pass_start = cpu_count();
}
