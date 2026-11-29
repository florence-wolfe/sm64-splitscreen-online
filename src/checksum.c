#include "checksum.h"
#include "hack.h"
#include "isviewer.h"

#define MARIO_STATE_SIZE 0xE8
#define OBJ_ACTIVE_FLAGS 0x74
#define ACTIVE_FLAG_ACTIVE 1

/* Parts of an object that only drawing writes, which legitimately differ between the split-screen and
 * single-view builds: GraphNode links/flags (0x00-0x13), throwMatrix and cameraToObject (0x50-0x5F),
 * and Kaze's second cameraToObject (0x260-0x26B). Everything else is hashed: position, angle, scale,
 * animation state, object list links, rawData, behavior state, hitboxes, transform. */
static const struct {
    u32 start;
    u32 end;
} object_ranges[] = {
    { 0x14, 0x50 },
    { 0x60, 0x260 },
};

static u16 last_tick;
static u32 last_action;

static u32 hash_words(u32 hash, const u8 *data, u32 bytes) {
    const u32 *words = (const u32 *)data;
    for (u32 i = 0; i < bytes / 4; i++) {
        hash = (hash ^ words[i]) * 0x01000193; /* FNV-1a over words */
    }
    return hash;
}

void checksum_report(void) {
    u16 tick = gAreaUpdateCounter;
    if (tick == last_tick) {
        return;
    }
    last_tick = tick;

    u32 mario = hash_words(0x811C9DC5, gMarioStates, 2 * MARIO_STATE_SIZE);
    u32 objects = 0x811C9DC5;
    u32 active = 0;
    for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
        const u8 *obj = gObjectPool + i * OBJECT_SIZE;
        if (!(*(const s16 *)(obj + OBJ_ACTIVE_FLAGS) & ACTIVE_FLAG_ACTIVE)) {
            continue;
        }
        active++;
        objects = hash_words(objects, (const u8 *)&i, 4);
        for (u32 r = 0; r < sizeof(object_ranges) / sizeof(object_ranges[0]); r++) {
            objects = hash_words(objects, obj + object_ranges[r].start,
                                 object_ranges[r].end - object_ranges[r].start);
        }
    }
    isv_printf("sum %u rng=%x mario=%x obj=%x n=%u\n", tick, gRandomSeed16, mario, objects, active);

#ifdef CHECKSUM_DUMP_TICK
    /* Diagnostic (EXTRA_CFLAGS=-DCHECKSUM_DUMP_TICK=N): both MarioStates word by word, to find which
     * field two builds disagree on. */
    if (tick == CHECKSUM_DUMP_TICK) {
        for (u32 offset = 0; offset < 2 * MARIO_STATE_SIZE; offset += 4) {
            isv_printf("dump mario %x %x\n", offset, *(u32 *)(gMarioStates + offset));
        }
    }
#endif

    /* Player 1's action changes mark the timeline (cutscene steps, dialogs, gameplay) for comparing
     * builds whose state hashes are expected to differ. */
    u32 action = *(u32 *)(gMarioStates + 0xC);
    if (action != last_action) {
        last_action = action;
        isv_printf("act %u %x\n", tick, action);
    }
}
