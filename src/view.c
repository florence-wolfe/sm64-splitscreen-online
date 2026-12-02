#include "view.h"
#include "hack.h"

extern u8 *gCamera;

/* Values the game logic set, put back after drawing so both consoles' logic sees the same thing. */
static u8 *logic_camera;
#ifdef LOCAL_PLAYER
static void *logic_area_camera;
#endif
static u8 *swapped_area;

void view_before_render(void) {
#ifdef LOCAL_PLAYER
    u8 *area = gCurrentArea;
    swapped_area = area;
    if (area == 0) {
        return;
    }
    void *local_camera = *(void **)(area + (VIEW_PLAYER == 0 ? AREA_CAMERA_P1 : AREA_CAMERA_P2));
    /* render_game's full-screen path draws the area's camera (its split path copies the drawn view's
     * camera there first), and the scene's camera node takes its position from the Lakitu state of
     * gCamera's player (update_graph_node_camera, 0x8018933C). Both point at the last camera the
     * logic updated, so point them at the local player's camera for drawing. */
    logic_camera = gCamera;
    logic_area_camera = *(void **)(area + AREA_CAMERA);
    gCamera = local_camera;
    *(void **)(area + AREA_CAMERA) = local_camera;
#else
    /* Split screen: render_game draws one half a pass (gSplitscreenView, which it flips afterwards) and
     * its split path puts that half's camera in the area, but the camera node still follows gCamera's
     * player. With fixed ticks the logic updates both cameras every tick and leaves gCamera at player
     * 2's, so both halves showed player 2's view; point it at the drawn half's camera. */
    u8 *area = gCurrentArea;
    swapped_area = area;
    if (area == 0) {
        return;
    }
    logic_camera = gCamera;
    gCamera = *(u8 **)(area + (gSplitscreenView == 0 ? AREA_CAMERA_P1 : AREA_CAMERA_P2));
#endif
}

void view_after_render(void) {
    if (swapped_area != 0) {
        gCamera = logic_camera;
#ifdef LOCAL_PLAYER
        *(void **)(swapped_area + AREA_CAMERA) = logic_area_camera;
#endif
    }
#ifdef LOCAL_PLAYER
    /* render_game recomputes this from player 1's action; keep the whole screen cleared and clipped. */
    gFullScreenFrame = 1;
    /* Game logic reads gSplitscreenView (Kaze's "which half this pass draws"), so it must be the same
     * on both consoles: always 0. render_game's full-screen path already clears it, but render_game
     * returns early in some states. */
    gSplitscreenView = 0;
#endif
}
