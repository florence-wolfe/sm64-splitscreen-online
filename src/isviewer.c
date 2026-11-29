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

/* The cartridge bus is shared with libultra's PI manager, which the audio thread uses to stream
 * from ROM. With interrupts off no other thread can start a DMA, so waiting for the bus to go idle
 * before each write is enough to avoid colliding with one. */
static void isv_write(const char *s, u32 len) {
    u32 sr = cpu_disable_interrupts();
    for (u32 i = 0; i < len; i += 4) {
        u32 word = 0;
        for (u32 j = 0; j < 4; j++) {
            word = (word << 8) | (i + j < len ? (u8)s[i + j] : 0);
        }
        while (PI_STATUS & PI_STATUS_BUSY) {
        }
        ISV_BUFFER[i / 4] = word;
    }
    while (PI_STATUS & PI_STATUS_BUSY) {
    }
    ISV_WRITE_LEN = len;
    while (PI_STATUS & PI_STATUS_BUSY) {
    }
    cpu_restore_interrupts(sr);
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
