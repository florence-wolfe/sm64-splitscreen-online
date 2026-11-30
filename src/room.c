/* Rooms (castle interior, Big Boo's Haunt, Hazy Maze Cave, ...). Kaze's geo_switch_area (0x8019E7B8)
 * is a GEO_SWITCH_CASE callback, so it runs while drawing: it finds the floor under the Mario of the
 * camera being drawn with, stores that floor's room in gMarioCurrentRooms[player] (which object logic
 * reads), and picks the room geometry to draw. A player's room therefore only updated when their view
 * was drawn, so two single-view consoles would disagree about rooms.
 *
 * tools/patch_rom.py points the level geo layouts at room_geo_switch_area instead, which updates both
 * players' rooms every time (by running Kaze's function once per player) and then picks the geometry
 * for the view being drawn. The room state is then the same whichever view a console draws. */
#include "hack.h"
#include "view.h"

#define GEO_CONTEXT_RENDER 1
#define SWITCH_SELECTED_CASE 0x1E /* s16 in GraphNodeSwitchCase */
#define SWITCH_NODE_SIZE 0x20

extern s16 gMarioCurrentRooms[2];
extern void *gMarioObject;
extern u8 *gCamera;
void *geo_switch_area(int callContext, void *node);

static u8 scratch_node[SWITCH_NODE_SIZE];

static u32 drawn_player(void) {
#ifdef LOCAL_PLAYER
    return LOCAL_PLAYER;
#else
    return gSplitscreenView; /* the half render_game is drawing; it flips the flag afterwards */
#endif
}

void *room_geo_switch_area(int callContext, u8 *node) {
    s16 *selected = (s16 *)(node + SWITCH_SELECTED_CASE);
    u8 *area = gCurrentArea;
    if (callContext != GEO_CONTEXT_RENDER || gMarioObject == 0 || area == 0) {
        *selected = 0;
        return 0;
    }

    /* geo_switch_area takes the player from gCamera, so point it at each player's camera in turn. */
    u8 *drawing_camera = gCamera;
    gCamera = *(u8 **)(area + AREA_CAMERA_P1);
    geo_switch_area(GEO_CONTEXT_RENDER, scratch_node);
    gCamera = *(u8 **)(area + AREA_CAMERA_P2);
    geo_switch_area(GEO_CONTEXT_RENDER, scratch_node);
    gCamera = drawing_camera;

    s16 room = gMarioCurrentRooms[drawn_player()] - 1;
    if (room >= 0) {
        *selected = room;
    }
    return 0;
}
