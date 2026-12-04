#include "tick.h"
#include "cpu.h"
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

void tick_pace_frame(u32 frames) {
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
