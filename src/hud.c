/* Single-view HUD. Kaze's render_hud (0x801D5130) draws lives, the power meter, and the camera status
 * for each player at that player's split-screen position. In single-view builds tools/patch_rom.py
 * points those calls here, which draw only the local player, at full-screen positions: lives and power
 * meter at the top left, camera status at the bottom right. Display only: nothing here touches game
 * state. */
#include "view.h"
#ifdef LOCAL_PLAYER
#include "hack.h"

#define HUD_TOP_Y 0xDE         /* render_hud_mario_lives' y for player 1 (text coordinates) */
#define CAMERA_STATUS_Y 216    /* render_hud_camera_status' y for player 2: 120 * 1 + 0x60 */
#define MARIO_STATE_SIZE 0xE8
#define MARIO_NUM_LIVES 0xAD   /* s8 */
#define MARIO_CAMERA 0xD4      /* the player's camera, set by update_camera */
#define CAMERA_STATUS 0x72     /* s16 */
#define G_DL 0x06000000u
#define DL_HUD_IMG_BEGIN 0x02011A20u
#define DL_HUD_IMG_END 0x02011A88u
#define CAMERA_TEXTURE_LUT 0x02007E7Cu

extern const char gHudMarioHeadText[], gHudLuigiHeadText[], gHudCrossText[], gHudIntFormat[];
extern u32 *gDisplayListHead;
void print_text(int x, int y, const char *text);
void print_text_fmt_int(int x, int y, const char *format, int value);
void render_hud_tex_lut(int x, int y, void *texture);
void render_hud_small_tex_lut(int x, int y, void *texture);
void render_hud_power_meter(int player);
void *segmented_to_virtual(u32 address);

static u8 *local_mario(void) {
    return gMarioStates + LOCAL_PLAYER * MARIO_STATE_SIZE;
}

static void display_list(u32 address) {
    gDisplayListHead[0] = G_DL;
    gDisplayListHead[1] = address;
    gDisplayListHead += 2;
}

/* render_hud_mario_lives (0x801D4AC4) for the local player, in player 1's spot. */
void hud_lives(void) {
    print_text(4, HUD_TOP_Y, LOCAL_PLAYER == 0 ? gHudMarioHeadText : gHudLuigiHeadText);
    print_text(0x14, HUD_TOP_Y, gHudCrossText);
    print_text_fmt_int(0x24, HUD_TOP_Y, gHudIntFormat, *(s8 *)(local_mario() + MARIO_NUM_LIVES));
}

/* render_hud draws the power meter for player 1 and then player 2; this replaces the first call and
 * the patcher drops the second. The patcher also makes the meter's position player-independent. */
void hud_power_meter(void) {
    render_hud_power_meter(LOCAL_PLAYER);
}

/* render_hud_camera_status (0x801D4F28) for the local player, in player 2's spot (the bottom right,
 * where vanilla SM64 draws it). Like the original, it draws nothing until the camera has a status. */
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
    render_hud_tex_lut(0x11A, CAMERA_STATUS_Y, lut[0]);
    switch (status & 7) {
        case 1:
            render_hud_tex_lut(0x12A, CAMERA_STATUS_Y, LOCAL_PLAYER == 0 ? lut[1] : lut[6]);
            break;
        case 2:
            render_hud_tex_lut(0x12A, CAMERA_STATUS_Y, lut[2]);
            break;
        case 4:
            render_hud_tex_lut(0x12A, CAMERA_STATUS_Y, lut[3]);
            break;
    }
    switch (status & 0x18) {
        case 8:
            render_hud_small_tex_lut(0x11E, CAMERA_STATUS_Y + 16, lut[5]);
            break;
        case 0x10:
            render_hud_small_tex_lut(0x11E, CAMERA_STATUS_Y - 8, lut[4]);
            break;
    }
    display_list(DL_HUD_IMG_END);
}
#endif
