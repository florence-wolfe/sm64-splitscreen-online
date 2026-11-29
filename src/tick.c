#include "tick.h"

#define VBLANKS_PER_PASS 2

static u32 last_frame_vblank;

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
 * on his camera's yaw. The order of the two updates doesn't change the game state (both orders gave
 * identical checksums), but drawing uses state the last update leaves behind, so a single-view
 * console updates its own player's camera last. */
void tick_update_cameras(u8 *area) {
#ifdef LOCAL_PLAYER
    update_player_camera(area, 1 - LOCAL_PLAYER);
    update_player_camera(area, LOCAL_PLAYER);
#else
    update_player_camera(area, 0);
    update_player_camera(area, 1);
#endif
}

void tick_pace_frame(void) {
    while (gNumVblanks - last_frame_vblank < VBLANKS_PER_PASS) {
        osRecvMesg(gGameVblankQueue, &gMainReceivedMesg, OS_MESG_BLOCK);
    }
    last_frame_vblank = gNumVblanks;
}
