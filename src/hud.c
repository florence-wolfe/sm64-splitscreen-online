/* Single-view HUD. Kaze's render_hud (0x801D5130) draws lives, the power meter, and the camera status
 * for each player at that player's split-screen position. In single-view builds tools/patch_rom.py
 * points those calls here, which draw only the local player, where vanilla draws them: lives at the top
 * left, camera status at the bottom right; and the star count. The top row is at vanilla's height (the
 * patcher puts the coin count there too). Display only: nothing here touches game state. */
#include "view.h"
#ifdef LOCAL_PLAYER
#include "hack.h"

#define HUD_TOP_Y 209          /* vanilla's top row (US; text coordinates); Kaze's is 0xDE */
#define CAMERA_STATUS_X 266    /* vanilla's render_hud_camera_status: 54 from the right edge */
#define CAMERA_STATUS_Y 205
#define MARIO_STATE_SIZE 0xE8
#define MARIO_NUM_LIVES 0xAD   /* s8 */
#define MARIO_CAMERA 0xD4      /* the player's camera, set by update_camera */
#define CAMERA_STATUS 0x72     /* s16 */
#define G_DL 0x06000000u
#define DL_HUD_IMG_BEGIN 0x02011A20u
#define DL_HUD_IMG_END 0x02011A88u
#define CAMERA_TEXTURE_LUT 0x02007E7Cu

extern const char gHudMarioHeadText[], gHudLuigiHeadText[], gHudCrossText[], gHudIntFormat[], gHudStarText[];
extern s8 gHudFlash;
extern s16 gHudDisplayStars;
extern u32 *gDisplayListHead;
void print_text(int x, int y, const char *text);
void print_text_fmt_int(int x, int y, const char *format, int value);
void render_hud_tex_lut(int x, int y, void *texture);
void render_hud_small_tex_lut(int x, int y, void *texture);
void render_hud_power_meter(int player);
void *segmented_to_virtual(u32 address);

static u8 *local_mario(void) {
    return gMarioStates + VIEW_PLAYER * MARIO_STATE_SIZE;
}

static void display_list(u32 address) {
    gDisplayListHead[0] = G_DL;
    gDisplayListHead[1] = address;
    gDisplayListHead += 2;
}

/* render_hud_mario_lives (0x801D4AC4) for the local player, where vanilla draws it (Kaze's is at x 4). */
void hud_lives(void) {
    print_text(22, HUD_TOP_Y, VIEW_PLAYER == 0 ? gHudMarioHeadText : gHudLuigiHeadText);
    print_text(38, HUD_TOP_Y, gHudCrossText);
    print_text_fmt_int(54, HUD_TOP_Y, gHudIntFormat, *(s8 *)(local_mario() + MARIO_NUM_LIVES));
}

/* render_hud_stars (0x801D4CA0) where vanilla draws it. Kaze's is 10 further right, at the right edge
 * of the screen, and keeps the cross at 100 stars and more, so the last digit of a three-digit count
 * was cut off; vanilla's drops the cross then. It flashes as Kaze's does. */
void hud_stars(void) {
    if (gHudFlash == 1 && (gGlobalTimer & 0x10)) {
        return;
    }
    int cross = gHudDisplayStars < 100;
    print_text(242, HUD_TOP_Y, gHudStarText);
    if (cross) {
        print_text(258, HUD_TOP_Y, gHudCrossText);
    }
    print_text_fmt_int(258 + cross * 14, HUD_TOP_Y, gHudIntFormat, gHudDisplayStars);
}

/* Kaze shrank the power meter's model to fit half the screen: its base's vertices (dl_power_meter_base's,
 * 0x03029400) from vanilla's 32 either side of the middle to 22, and the health wedges' (0x03029530) from
 * 16 to 12. Vanilla's go back before each draw; it's drawing data, which no game logic reads. */
static const s16 meter_base[8][2] = { { -32, -32 }, { 0, -32 }, { 0, 32 }, { -32, 32 },
                                      { 0, -32 },   { 32, -32 }, { 32, 32 }, { 0, 32 } };
static const s16 meter_wedges[4][2] = { { -16, -16 }, { 15, -16 }, { 15, 16 }, { -16, 16 } };

static void vanilla_size(u32 vertices, const s16 (*xy)[2], u32 count) {
    s16 *vtx = segmented_to_virtual(vertices); /* Vtx: s16 x, y, z, flag, s, t; 4 color bytes */
    for (u32 i = 0; i < count; i++) {
        vtx[i * 8] = xy[i][0];
        vtx[i * 8 + 1] = xy[i][1];
    }
}

/* render_hud draws the power meter for player 1 and then player 2; this replaces the first call and
 * the patcher drops the second. The patcher also makes the meter's position player-independent. */
void hud_power_meter(void) {
    vanilla_size(0x03029400, meter_base, 8);
    vanilla_size(0x03029530, meter_wedges, 4);
    render_hud_power_meter(VIEW_PLAYER);
}

/* render_hud_camera_status (0x801D4F28) for the local player, where vanilla draws it (Kaze's player 2's
 * spot is 16 further right and 11 lower). Like the original, it draws nothing until the camera has a
 * status. */
void hud_camera_status(void) {
    u8 *camera = *(u8 **)(local_mario() + MARIO_CAMERA);
    if (camera == 0) {
        return;
    }
    void **lut = segmented_to_virtual(CAMERA_TEXTURE_LUT);
    s16 status = *(s16 *)(camera + CAMERA_STATUS);
    if (status == 0) {
        return;
    }

    display_list(DL_HUD_IMG_BEGIN);
    render_hud_tex_lut(CAMERA_STATUS_X, CAMERA_STATUS_Y, lut[0]);
    switch (status & 7) {
        case 1:
            render_hud_tex_lut(CAMERA_STATUS_X + 16, CAMERA_STATUS_Y, VIEW_PLAYER == 0 ? lut[1] : lut[6]);
            break;
        case 2:
            render_hud_tex_lut(CAMERA_STATUS_X + 16, CAMERA_STATUS_Y, lut[2]);
            break;
        case 4:
            render_hud_tex_lut(CAMERA_STATUS_X + 16, CAMERA_STATUS_Y, lut[3]);
            break;
    }
    switch (status & 0x18) {
        case 8:
            render_hud_small_tex_lut(CAMERA_STATUS_X + 4, CAMERA_STATUS_Y + 16, lut[5]);
            break;
        case 0x10:
            render_hud_small_tex_lut(CAMERA_STATUS_X + 4, CAMERA_STATUS_Y - 8, lut[4]);
            break;
    }
    display_list(DL_HUD_IMG_END);
}
#endif
