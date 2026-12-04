/* Single-view HUD. Kaze's render_hud (0x801D5130) draws lives, the power meter, and the camera status
 * for each player at that player's split-screen position. In single-view builds tools/patch_rom.py
 * points those calls here, which draw only the local player, where vanilla draws them: lives at the top
 * left, camera status at the bottom right; and the star counts, each player's. The top row is at
 * vanilla's height (the patcher puts the coin count there too). Display only: nothing here touches game
 * state. */
#include "view.h"
#ifdef LOCAL_PLAYER
#include "hack.h"
#include "stars.h"
#ifdef MODES
#include "modes.h"
#endif

#define HUD_TOP_Y 209          /* vanilla's top row (US; text coordinates); Kaze's is 0xDE */
#define CAMERA_STATUS_X 266    /* vanilla's render_hud_camera_status: 54 from the right edge */
#define CAMERA_STATUS_Y 205
#define MARIO_STATE_SIZE 0xE8
#define MARIO_NUM_LIVES 0xAD   /* s8 */
#define MARIO_CAMERA 0xD4      /* the player's camera, set by update_camera */
#define CAMERA_STATUS 0x72     /* s16 */
#define G_DL 0x06000000u
#define G_SETENVCOLOR 0xFB000000u
#define DL_HUD_IMG_BEGIN 0x02011A20u
#define DL_HUD_IMG_END 0x02011A88u
#define DL_RGBA16_TEXT_BEGIN 0x02011AC0u /* 1-cycle text, its colour times the environment colour */
#define DL_RGBA16_TEXT_END 0x02011B28u
#define HUD_LUT_GLOBAL 2
#define GLYPH_MARIO_HEAD 52
#define GLYPH_STAR 53
#define GLYPH_LUIGI_HEAD 55 /* vanilla's beta key */
#define TEXT_TO_SCREEN_Y(y) (224 - (y)) /* render_textrect's */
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
void print_hud_lut_string(s8 lut, s16 x, s16 y, const u8 *glyphs);
void print_act_selector_strings(void);
extern s16 gCurrCourseNum;
extern s8 sVisibleStars; /* the act selector's stars */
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

/* A star count where vanilla draws it, its star tinted (0xRRGGBBAA), or plain with no tint. */
static void star_count(int y, u32 tint, s32 count) {
    if (tint == 0) {
        print_text(242, y, gHudStarText);
    } else {
        static const u8 star[] = { GLYPH_STAR, 0xFF };
        display_list(DL_RGBA16_TEXT_BEGIN);
        gDisplayListHead[0] = G_SETENVCOLOR;
        gDisplayListHead[1] = tint;
        gDisplayListHead += 2;
        print_hud_lut_string(HUD_LUT_GLOBAL, 242, TEXT_TO_SCREEN_Y(y), star);
        display_list(DL_RGBA16_TEXT_END);
    }
    int cross = count < 100;
    if (cross) {
        print_text(258, y, gHudCrossText);
    }
    print_text_fmt_int(258 + cross * 14, y, gHudIntFormat, count);
}

/* render_hud_stars (0x801D4CA0) where vanilla draws it: player 1's stars with a red star, and player
 * 2's under them with a green one (src/stars.c). Kaze's one count is 10 further right, at the right
 * edge of the screen, and keeps the cross at 100 stars and more, so the last digit of a three-digit
 * count was cut off; vanilla's drops the cross then. The counts flash as Kaze's does. HORSE's save
 * has no owners: its count stays one, as vanilla's. */
void hud_stars(void) {
    if (gHudFlash == 1 && (gGlobalTimer & 0x10)) {
        return;
    }
#ifdef MODES
    if (modes_horse()) {
        star_count(HUD_TOP_Y, 0, gHudDisplayStars);
        return;
    }
#endif
    u32 counts[2];
    stars_counts(counts);
    star_count(HUD_TOP_Y, 0xFF0000FF, counts[0]);
    star_count(HUD_TOP_Y - 17, 0x00FF00FF, counts[1]);
}

/* geo_act_selector_strings' call to print_act_selector_strings (0x804242D0) comes here: after the act
 * numbers, the head of whoever got each collected act's star, over its number (src/stars.c). The
 * numbers are 8 wide at x 34 * act - 17 * sVisibleStars + 139, y 38, as vanilla's; the heads are the
 * HUD font's, 16 by 16. */
void hud_act_selector_strings(void) {
    print_act_selector_strings();
    u8 collected, of_player2;
    stars_course(gCurrCourseNum - 1, &collected, &of_player2);
    if (collected == 0) {
        return;
    }
    display_list(DL_RGBA16_TEXT_BEGIN);
    for (s32 act = 1; act <= sVisibleStars; act++) {
        u8 bit = 1 << (act - 1);
        if (collected & bit) {
            u8 head[] = { of_player2 & bit ? GLYPH_LUIGI_HEAD : GLYPH_MARIO_HEAD, 0xFF };
            print_hud_lut_string(HUD_LUT_GLOBAL, 34 * act - 17 * sVisibleStars + 139 + 4 - 8, 18, head);
        }
    }
    display_list(DL_RGBA16_TEXT_END);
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
