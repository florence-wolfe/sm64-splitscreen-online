#include "view.h"
#include "hack.h"

void view_before_render(void) {
#ifdef LOCAL_PLAYER
    u8 *area = gCurrentArea;
    if (area == 0) {
        return;
    }
    /* render_game's split path copies the drawn view's camera here; its full-screen path draws
     * whatever is here. */
    *(void **)(area + AREA_CAMERA) = *(void **)(area + (LOCAL_PLAYER == 0 ? AREA_CAMERA_P1 : AREA_CAMERA_P2));
#endif
}

void view_after_render(void) {
#ifdef LOCAL_PLAYER
    /* render_game recomputes this from player 1's action; keep the whole screen cleared and clipped. */
    gFullScreenFrame = 1;
    /* Game logic reads gSplitscreenView (Kaze's "which half this pass draws"), so it must be the same
     * on both consoles: always 0. render_game's full-screen path already clears it, but render_game
     * returns early in some states. */
    gSplitscreenView = 0;
#endif
}
