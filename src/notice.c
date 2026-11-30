/* The CPU draws the notice straight into the framebuffer the VI is scanning out, over the frame that
 * froze when the wait began. The game draws every pixel of each frame, so the notice goes away with the
 * next one. Display only: nothing here touches game state. */
#ifdef NET
#include "notice.h"

#define VI_STATUS (*(volatile u32 *)0xA4400000)
#define VI_ORIGIN (*(volatile u32 *)0xA4400004)
#define VI_WIDTH (*(volatile u32 *)0xA4400008)
#define VI_TYPE_MASK 3
#define VI_TYPE_16BIT 2
#define FIRST_FRAMEBUFFER 0x1000 /* lower origins aren't the game's framebuffers */
#define LINES 240
#define SCALE 2 /* screen pixels per font pixel */
#define PAD 6
#define WHITE 0xFFFF /* RGBA5551 */
#define BLACK 0x0001

/* 5x7 glyphs for the characters the notice uses, a byte per row, bit 4 the left column. */
static const char glyph_chars[] = "AEFGILNOPRTWY12";
static const u8 glyphs[][7] = {
    { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, /* A */
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F }, /* E */
    { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 }, /* F */
    { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F }, /* G */
    { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E }, /* I */
    { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F }, /* L */
    { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 }, /* N */
    { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E }, /* O */
    { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 }, /* P */
    { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 }, /* R */
    { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 }, /* T */
    { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A }, /* W */
    { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 }, /* Y */
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E }, /* 1 */
    { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F }, /* 2 */
};

static const u8 *glyph(char c) {
    for (u32 i = 0; i < sizeof(glyphs) / sizeof(glyphs[0]); i++) {
        if (glyph_chars[i] == c) {
            return glyphs[i];
        }
    }
    return 0;
}

static void fill(volatile u16 *fb, u32 width, u32 x, u32 y, u32 w, u32 h, u16 color) {
    for (u32 row = y; row < y + h; row++) {
        for (u32 col = x; col < x + w; col++) {
            fb[row * width + col] = color;
        }
    }
}

u32 notice_waiting(u32 player, u32 drawn) {
    u32 origin = VI_ORIGIN & 0x00FFFFFF;
    u32 width = VI_WIDTH & 0xFFF;
    /* Before the game's first frame the origin is a small offset from address 0 (0x27F in Ares). */
    if ((VI_STATUS & VI_TYPE_MASK) != VI_TYPE_16BIT || origin < FIRST_FRAMEBUFFER || (origin & 1) ||
        origin == drawn) {
        return drawn;
    }
    char text[] = "WAITING FOR PLAYER 0";
    u32 length = sizeof(text) - 1;
    text[length - 1] = '0' + player;

    u32 box_w = length * 6 * SCALE - SCALE + 2 * PAD;
    u32 box_h = 7 * SCALE + 2 * PAD;
    if (width < box_w) {
        return drawn;
    }
    u32 x0 = (width - box_w) / 2;
    u32 y0 = (LINES - box_h) / 2;
    volatile u16 *fb = (volatile u16 *)(0xA0000000 | origin); /* uncached: the VI reads RDRAM */
    fill(fb, width, x0, y0, box_w, box_h, BLACK);
    for (u32 i = 0; i < length; i++) {
        const u8 *g = glyph(text[i]);
        if (g == 0) {
            continue;
        }
        for (u32 row = 0; row < 7; row++) {
            for (u32 col = 0; col < 5; col++) {
                if (g[row] & (0x10 >> col)) {
                    fill(fb, width, x0 + PAD + (i * 6 + col) * SCALE, y0 + PAD + row * SCALE, SCALE, SCALE,
                         WHITE);
                }
            }
        }
    }
    return origin;
}
#endif
