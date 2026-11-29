/* Diagnostic (EXTRA_CFLAGS=-DRENDER_WRITE_CHECK): finds drawing code that writes into objects.
 * Drawing only runs for objects on screen, so any such write makes the game state depend on which view
 * a console draws. Before and after render_game this fingerprints each active object in 64-byte
 * chunks, and prints each (behavior, chunk) that drawing changed, once:
 *   renderwrite <tick> obj=<index> bhv=<behavior> chunk=<offset> */
#ifdef RENDER_WRITE_CHECK
#include "hack.h"
#include "isviewer.h"

#define CHUNK 0x40
#define OBJECT_HASHED_END 0x260
#define CHUNKS (OBJECT_HASHED_END / CHUNK)
#define MAX_REPORTS 64

static u32 before[OBJECT_POOL_CAPACITY][CHUNKS];
static struct {
    u32 behavior;
    u32 chunk;
} reported[MAX_REPORTS];
static u32 report_count;

/* Skips what drawing legitimately writes the same way on every console: GraphNode links and flags,
 * animation frame and timer (advanced for every object in the area), throwMatrix and cameraToObject. */
static int skipped(u32 offset) {
    return offset < 0x14 || (offset >= 0x38 && offset < 0x4C) || (offset >= 0x50 && offset < 0x60);
}

static u32 fingerprint(const u8 *obj, u32 chunk) {
    u32 hash = 0x811C9DC5;
    for (u32 offset = chunk * CHUNK; offset < (chunk + 1) * CHUNK; offset += 4) {
        if (!skipped(offset)) {
            hash = (hash ^ *(const u32 *)(obj + offset)) * 0x01000193;
        }
    }
    return hash;
}

void render_check_before(void) {
    for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
        const u8 *obj = gObjectPool + i * OBJECT_SIZE;
        for (u32 c = 0; c < CHUNKS; c++) {
            before[i][c] = fingerprint(obj, c);
        }
    }
}

void render_check_after(void) {
    for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
        const u8 *obj = gObjectPool + i * OBJECT_SIZE;
        if (!(*(const s16 *)(obj + 0x74) & 1)) {
            continue;
        }
        u32 behavior = *(const u32 *)(obj + 0x20C);
        for (u32 c = 0; c < CHUNKS; c++) {
            if (fingerprint(obj, c) == before[i][c]) {
                continue;
            }
            u32 seen = 0;
            for (u32 r = 0; r < report_count; r++) {
                seen |= reported[r].behavior == behavior && reported[r].chunk == c;
            }
            if (!seen && report_count < MAX_REPORTS) {
                reported[report_count].behavior = behavior;
                reported[report_count].chunk = c;
                report_count++;
                isv_printf("renderwrite %u obj=%u bhv=%x chunk=%x\n", gAreaUpdateCounter, i, behavior,
                           c * CHUNK);
            }
        }
    }
}
#endif
