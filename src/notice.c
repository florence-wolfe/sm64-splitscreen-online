/* Notices on screen in NET=1 builds, in the game's HUD font, drawn by the CPU straight into
 * framebuffers: over the frame that froze while a pass waits for the other console, on a black screen
 * at power-on (the game hasn't shown anything yet), and over the frames the game shows for a few
 * seconds after connecting. The game draws every pixel of each frame, so nothing lingers; and nothing
 * here touches game state.
 *
 * The HUD font is a table of 16x16 RGBA16 glyphs (0-9, then A-Z) at segment 2 0x02007900. Like vanilla's
 * it has no J, Q, V or X, and Kaze put a Z where vanilla's D was (the rest is vanilla's, pixel for
 * pixel). The D here is vanilla's, unpacked from a copy of vanilla's segment 2 that the patch takes from
 * the player's vanilla ROM; Z is Kaze's; J, Q, V and X come from a small 5x7 font, white with a black
 * outline.
 *
 * At power-on the game has blanked the video (osViBlack at boot, in thread 3, as vanilla does), so the
 * waiting screen turns it back on; the game never blanks it again. */
#ifdef NET
#include "notice.h"
#include "pi.h"

#define VI_STATUS (*(volatile u32 *)0xA4400000)
#define VI_ORIGIN (*(volatile u32 *)0xA4400004)
#define VI_WIDTH (*(volatile u32 *)0xA4400008)
#define VI_TYPE_MASK 3
#define VI_TYPE_16BIT 2
#define FIRST_FRAMEBUFFER 0x1000 /* lower origins aren't the game's framebuffers */
#define WIDTH 320
#define LINES 240
#define UNCACHED(address) (((u32)(address) & 0x1FFFFFFF) | 0xA0000000)

#define HUD_FONT 0x02007900
#define GLYPH_SIZE 16
#define GLYPH_ADVANCE 12 /* as print_text spaces them */
#define HUD_FONT_D 13 /* Kaze's Z */
#define WHITE 0xFFFF     /* RGBA5551 */
#define BLACK 0x0001

extern u32 gPhysicalFrameBuffers[3];
void *segmented_to_virtual(u32 address);
void osViSwapBuffer(void *framebuffer);
void osViBlack(u8 black);

/* 5x7 glyphs for the letters the HUD font lacks, a byte per row, bit 4 the left column. */
static const char fallback_chars[] = "JQVX";
static const u8 fallback[][7] = {
    { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C }, /* J */
    { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D }, /* Q */
    { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 }, /* V */
    { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 }, /* X */
};

static const u16 *letter_d(void);

/* The HUD font's glyph for c (upper case), or 0. */
static const u16 *hud_glyph(char c) {
    u32 index;
    if (c == 'D') {
        return letter_d();
    }
    if (c >= '0' && c <= '9') {
        index = c - '0';
    } else if (c == 'Z') {
        index = HUD_FONT_D;
    } else if (c >= 'A' && c <= 'Y' && c != 'D') {
        index = 10 + c - 'A';
    } else {
        return 0;
    }
    /* Uncached: segment 2 was loaded by DMA. */
    u32 texture = ((volatile u32 *)UNCACHED(segmented_to_virtual(HUD_FONT)))[index];
    return texture ? (const u16 *)UNCACHED(segmented_to_virtual(texture)) : 0;
}

/* Vanilla's segment 2, MIO0-compressed as in vanilla's ROM, copied to our ROM by tools/patch_rom.py:
 * the output from VANILLA_D is vanilla's D. MIO0: a header (magic, size, then the offsets of the
 * back-reference stream and of the literal stream), then layout bits, one per token: 1 a literal byte,
 * 0 a 16-bit back-reference (length 3-18, distance 1-4096). */
#define VANILLA_FONT (0xB0000000 | VANILLA_FONT_ROM) /* uncached cartridge ROM */
#define VANILLA_D 0x1A00
#define MIO0_MAGIC 0x4D494F30
#define MIO0_WINDOW 4096

static u16 glyph_d[GLYPH_SIZE * GLYPH_SIZE];
static int have_glyph_d;

/* A byte of the copy in ROM, through the last word read from the same stream. */
struct rom_stream {
    u32 at;
    u32 word_at;
    u32 word;
};

static u32 stream_byte(struct rom_stream *s) {
    u32 aligned = s->at & ~3u;
    if (s->word_at != aligned + 1) { /* +1: no word is cached at first */
        s->word = pi_read32(VANILLA_FONT + aligned);
        s->word_at = aligned + 1;
    }
    u32 byte = (s->word >> (24 - 8 * (s->at & 3))) & 0xFF;
    s->at++;
    return byte;
}

/* Decompresses up to the end of vanilla's D, once, keeping the last 4 KiB the back-references reach. */
static const u16 *letter_d(void) {
    if (have_glyph_d) {
        return glyph_d;
    }
    if (pi_read32(VANILLA_FONT) != MIO0_MAGIC) {
        return 0;
    }
    static u8 window[MIO0_WINDOW];
    u8 *d = (u8 *)glyph_d;
    struct rom_stream refs = { pi_read32(VANILLA_FONT + 8), 0, 0 };
    struct rom_stream literals = { pi_read32(VANILLA_FONT + 12), 0, 0 };
    u32 layout_at = 16, layout = 0, bits = 0, out = 0;
    while (out < VANILLA_D + sizeof(glyph_d)) {
        if (bits == 0) {
            layout = pi_read32(VANILLA_FONT + layout_at);
            layout_at += 4;
            bits = 32;
        }
        bits--;
        u32 length = 1, distance = 0;
        if (!(layout >> bits & 1)) {
            u32 ref = stream_byte(&refs) << 8;
            ref |= stream_byte(&refs);
            length = (ref >> 12) + 3;
            distance = (ref & 0xFFF) + 1;
        }
        for (u32 i = 0; i < length; i++, out++) {
            u8 byte = distance ? window[(out - distance) % MIO0_WINDOW] : stream_byte(&literals);
            window[out % MIO0_WINDOW] = byte;
            if (out >= VANILLA_D && out < VANILLA_D + sizeof(glyph_d)) {
                d[out - VANILLA_D] = byte;
            }
        }
    }
    have_glyph_d = 1;
    return glyph_d;
}

static void draw_glyph(volatile u16 *fb, u32 width, u32 x, u32 y, char c) {
    const u16 *glyph = hud_glyph(c);
    if (glyph) {
        for (u32 row = 0; row < GLYPH_SIZE; row++) {
            for (u32 col = 0; col < GLYPH_SIZE; col++) {
                u16 pixel = glyph[row * GLYPH_SIZE + col];
                if (pixel & 1) { /* alpha */
                    fb[(y + row) * width + x + col] = pixel;
                }
            }
        }
        return;
    }
    for (u32 i = 0; fallback_chars[i]; i++) {
        if (fallback_chars[i] != c) {
            continue;
        }
        /* 10x14 in the glyph's cell: an outline (each pixel's 4x4 surround) in black, then the
         * letter's 2x2 pixels in white. */
        for (u32 pass = 0; pass < 2; pass++) {
            for (u32 row = 0; row < 7; row++) {
                for (u32 col = 0; col < 5; col++) {
                    if (!(fallback[i][row] & (0x10 >> col))) {
                        continue;
                    }
                    u32 top = y + 1 + 2 * row, left = x + 3 + 2 * col;
                    u32 size = pass == 0 ? 4 : 2;
                    if (pass == 0) {
                        top--, left--;
                    }
                    for (u32 dy = 0; dy < size; dy++) {
                        for (u32 dx = 0; dx < size; dx++) {
                            fb[(top + dy) * width + left + dx] = pass == 0 ? BLACK : WHITE;
                        }
                    }
                }
            }
        }
    }
}

/* One line of upper-case text centred on a framebuffer `width` pixels wide. */
static void draw_text(volatile u16 *fb, u32 width, const char *text) {
    u32 length = 0;
    while (text[length]) {
        length++;
    }
    u32 text_width = length * GLYPH_ADVANCE + (GLYPH_SIZE - GLYPH_ADVANCE);
    if (length == 0 || text_width > width) {
        return;
    }
    u32 x = (width - text_width) / 2;
    u32 y = (LINES - GLYPH_SIZE) / 2;
    for (u32 i = 0; i < length; i++) {
        draw_glyph(fb, width, x + i * GLYPH_ADVANCE, y, text[i]);
    }
}

u32 notice_waiting(u32 player, u32 drawn) {
    u32 origin = VI_ORIGIN & 0x00FFFFFF;
    /* Before the game's first frame the origin is a small offset from address 0 (0x27F in Ares). */
    if ((VI_STATUS & VI_TYPE_MASK) != VI_TYPE_16BIT || origin < FIRST_FRAMEBUFFER || (origin & 1) ||
        origin == drawn) {
        return drawn;
    }
    char text[] = "WAITING FOR PLAYER 0";
    text[sizeof(text) - 2] = '0' + player;
    draw_text((volatile u16 *)UNCACHED(origin), VI_WIDTH & 0xFFF, text);
    return origin;
}

void notice_power_on(const char *text) {
    volatile u32 *words = (volatile u32 *)UNCACHED(gPhysicalFrameBuffers[0]);
    for (u32 i = 0; i < WIDTH * LINES / 2; i++) {
        words[i] = (BLACK << 16) | BLACK;
    }
    draw_text((volatile u16 *)words, WIDTH, text);
    osViSwapBuffer((void *)(gPhysicalFrameBuffers[0] | 0x80000000));
    osViBlack(0);
}

static const char *shown_text;
static u32 shown_frames;

void notice_show(const char *text, u32 frames) {
    shown_text = text;
    shown_frames = frames;
}

void notice_swap(void *framebuffer) {
    if (shown_frames > 0) {
        shown_frames--;
        draw_text((volatile u16 *)UNCACHED(framebuffer), WIDTH, shown_text);
    }
    osViSwapBuffer(framebuffer);
}
#endif
