#include "view.h"
#include "hack.h"

extern u8 *gCamera;

#ifdef LOCAL_PLAYER
/* Values the game logic set, put back after drawing so both consoles' logic sees the same thing. */
static u8 *logic_camera;
static void *logic_area_camera;
static u8 *swapped_area;
#endif

void view_before_render(void) {
#ifdef LOCAL_PLAYER
    u8 *area = gCurrentArea;
    swapped_area = area;
    if (area == 0) {
        return;
    }
    void *local_camera = *(void **)(area + (LOCAL_PLAYER == 0 ? AREA_CAMERA_P1 : AREA_CAMERA_P2));
    /* render_game's full-screen path draws the area's camera (its split path copies the drawn view's
     * camera there first), and the scene's camera node takes its position from the Lakitu state of
     * gCamera's player (update_graph_node_camera, 0x8018933C). Both point at the last camera the
     * logic updated, so point them at the local player's camera for drawing. */
    logic_camera = gCamera;
    logic_area_camera = *(void **)(area + AREA_CAMERA);
    gCamera = local_camera;
    *(void **)(area + AREA_CAMERA) = local_camera;
#endif
}

void view_after_render(void) {
#ifdef LOCAL_PLAYER
    if (swapped_area != 0) {
        gCamera = logic_camera;
        *(void **)(swapped_area + AREA_CAMERA) = logic_area_camera;
    }
    /* render_game recomputes this from player 1's action; keep the whole screen cleared and clipped. */
    gFullScreenFrame = 1;
    /* Game logic reads gSplitscreenView (Kaze's "which half this pass draws"), so it must be the same
     * on both consoles: always 0. render_game's full-screen path already clears it, but render_game
     * returns early in some states. */
    gSplitscreenView = 0;
#endif
}
