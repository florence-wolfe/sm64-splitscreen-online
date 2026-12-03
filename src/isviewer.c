#include "isviewer.h"
#include "cpu.h"

#include <stdarg.h>

#define PI_STATUS (*(volatile u32 *)0xA4600010)
#define PI_STATUS_BUSY 3 /* DMA busy | IO busy */
#define ISV_WRITE_LEN (*(volatile u32 *)0xB3FF0014)
#define ISV_BUFFER ((volatile u32 *)0xB3FF0020)

static char *put_unsigned(char *p, char *end, u32 value, u32 base) {
    char digits[10];
    int n = 0;
    do {
        u32 d = value % base;
        digits[n++] = d < 10 ? '0' + d : 'a' + d - 10;
        value /= base;
    } while (value != 0);
    while (n > 0 && p < end) {
        *p++ = digits[--n];
    }
    return p;
}

static void pi_wait(void) {
    while (PI_STATUS & PI_STATUS_BUSY) {
    }
}

/* The cartridge bus is shared with libultra's PI manager, which the audio thread uses to stream
 * from ROM. With interrupts off no other thread can start a DMA, so waiting for the bus to go idle
 * before each access is enough to avoid colliding with one. */

/* A SummerCart64 (firmware v2.20, sw/controller/src/isv.c) polls a ring in its memory instead of
 * printing what's written: the token "IS64" at +0x00, its read pointer at +0x04 (moved past what it has
 * sent over USB), the write pointer at +0x14, and the ring from +0x20. The console can write there only
 * while the cartridge's ROM write is on, which sm64-online turns on with the IS-Viewer when asked for
 * the console's log (--isv-log); until then the token doesn't read back and nothing is written.
 * Messages are padded to whole words with NULs (the app drops them) and dropped when the ring is full:
 * the game never waits on its log. */
#define ISV_TOKEN 0x49533634 /* "IS64" */
#define ISV_RING_SIZE (0x10000 - 0x20)
#define ISV_TOKEN_WORD (*(volatile u32 *)0xB3FF0000)
#define ISV_READ_POINTER (*(volatile u32 *)0xB3FF0004)
#define ISV_WRITE_POINTER ISV_WRITE_LEN

static int listening;
static u32 write_pointer;

static void sc64_write(const char *s, u32 len) {
    u32 sr = cpu_disable_interrupts();
    pi_wait();
    ISV_TOKEN_WORD = ISV_TOKEN;
    pi_wait();
    if (ISV_TOKEN_WORD != ISV_TOKEN) {
        listening = 0;
        cpu_restore_interrupts(sr);
        return;
    }
    pi_wait();
    u32 read_pointer = ISV_READ_POINTER;
    if (!listening || read_pointer >= ISV_RING_SIZE || (read_pointer & 3)) {
        /* Just turned on (the pointers hold whatever was there): start the ring over. */
        listening = 1;
        read_pointer = write_pointer = 0;
        pi_wait();
        ISV_READ_POINTER = 0;
        pi_wait();
        ISV_WRITE_POINTER = 0;
    }
    u32 bytes = (len + 3) & ~3u;
    u32 used = (write_pointer + ISV_RING_SIZE - read_pointer) % ISV_RING_SIZE;
    if (used + bytes < ISV_RING_SIZE) {
        for (u32 i = 0; i < len; i += 4) {
            u32 word = 0;
            for (u32 j = 0; j < 4; j++) {
                word = (word << 8) | (i + j < len ? (u8)s[i + j] : 0);
            }
            pi_wait();
            ISV_BUFFER[write_pointer / 4] = word;
            write_pointer = (write_pointer + 4) % ISV_RING_SIZE;
        }
        pi_wait();
        ISV_WRITE_POINTER = write_pointer;
    }
    pi_wait();
    cpu_restore_interrupts(sr);
}

/* Ares (and the IS-Viewer itself) prints the text at the start of the buffer when its length is
 * written. */
static void plain_write(const char *s, u32 len) {
    u32 sr = cpu_disable_interrupts();
    for (u32 i = 0; i < len; i += 4) {
        u32 word = 0;
        for (u32 j = 0; j < 4; j++) {
            word = (word << 8) | (i + j < len ? (u8)s[i + j] : 0);
        }
        pi_wait();
        ISV_BUFFER[i / 4] = word;
    }
    pi_wait();
    ISV_WRITE_LEN = len;
    pi_wait();
    cpu_restore_interrupts(sr);
}

/* Which of the two: whether the cartridge is a SummerCart64, from its identifier register, which its key
 * unlocks (as src/link_sc64.c does; the registers lock at power-on and reset). Checked once, so every
 * build logs over a SummerCart64's USB as well as in Ares. */
#define SC64_IDENTIFIER (*(volatile u32 *)0xBFFF000C)
#define SC64_KEY (*(volatile u32 *)0xBFFF0010)
#define SC64_ID 0x53437632 /* "SCv2" */
static const u32 sc64_unlock[] = { 0, 0x5F554E4C, 0x4F434B5F };
enum cartridge { UNCHECKED, SUMMERCART64, OTHER };
static u8 cartridge;

static void isv_write(const char *s, u32 len) {
    if (cartridge == UNCHECKED) {
        u32 sr = cpu_disable_interrupts();
        for (u32 i = 0; i < sizeof(sc64_unlock) / sizeof(sc64_unlock[0]); i++) {
            pi_wait();
            SC64_KEY = sc64_unlock[i];
        }
        pi_wait();
        cartridge = SC64_IDENTIFIER == SC64_ID ? SUMMERCART64 : OTHER;
        pi_wait();
        cpu_restore_interrupts(sr);
    }
    if (cartridge == SUMMERCART64) {
        sc64_write(s, len);
    } else {
        plain_write(s, len);
    }
}

void isv_printf(const char *fmt, ...) {
    char line[128];
    char *p = line;
    char *end = line + sizeof(line);
    va_list args;

    va_start(args, fmt);
    for (; *fmt != '\0' && p < end; fmt++) {
        if (*fmt != '%') {
            *p++ = *fmt;
            continue;
        }
        switch (*++fmt) {
            case 'u':
                p = put_unsigned(p, end, va_arg(args, u32), 10);
                break;
            case 'd': {
                int v = va_arg(args, int);
                if (v < 0 && p < end) {
                    *p++ = '-';
                    v = -v;
                }
                p = put_unsigned(p, end, (u32)v, 10);
                break;
            }
            case 'x':
                p = put_unsigned(p, end, va_arg(args, u32), 16);
                break;
            case 's':
                for (const char *s = va_arg(args, const char *); *s != '\0' && p < end; s++) {
                    *p++ = *s;
                }
                break;
            default:
                *p++ = *fmt;
                break;
        }
    }
    va_end(args);
    isv_write(line, p - line);
}
