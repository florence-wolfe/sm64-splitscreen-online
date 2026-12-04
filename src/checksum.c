#include "checksum.h"
#include "hack.h"
#include "isviewer.h"
#include "modes.h"
#include "net.h"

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

/* Objects are hashed an eighth of the pool's slots a tick (slot % OBJECT_SLICES == tick % OBJECT_SLICES),
 * so the whole pool every 8 ticks: hashing every active object every tick read about 85 KB a pass in
 * HMC, mostly cache misses, about 4 ms of the 33. A lasting difference in an object still shows within
 * 8 ticks; the players and the random seed are hashed every tick. */
#define OBJECT_SLICES 8

static u16 last_tick;
static u32 last_action;
static u32 last_rooms;

extern s16 gMarioCurrentRooms[2];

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
    /* Each player's room (src/room.c), which object logic reads; part of the players' state. */
    mario = hash_words(mario, (const u8 *)gMarioCurrentRooms, sizeof(gMarioCurrentRooms));
#ifdef MODES
    /* Game modes' rules state (src/modes.c), which decides warps and who plays. */
    u32 modes_bytes;
    const void *modes = modes_state(&modes_bytes);
    mario = hash_words(mario, modes, modes_bytes);
#endif
    u32 active = 0;
    for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
        active += *(const s16 *)(gObjectPool + i * OBJECT_SIZE + OBJ_ACTIVE_FLAGS) & ACTIVE_FLAG_ACTIVE;
    }
    u32 objects = 0x811C9DC5;
    for (u32 i = tick % OBJECT_SLICES; i < OBJECT_POOL_CAPACITY; i += OBJECT_SLICES) {
        const u8 *obj = gObjectPool + i * OBJECT_SIZE;
        if (!(*(const s16 *)(obj + OBJ_ACTIVE_FLAGS) & ACTIVE_FLAG_ACTIVE)) {
            continue;
        }
        objects = hash_words(objects, (const u8 *)&i, 4);
        for (u32 r = 0; r < sizeof(object_ranges) / sizeof(object_ranges[0]); r++) {
            objects = hash_words(objects, obj + object_ranges[r].start,
                                 object_ranges[r].end - object_ranges[r].start);
        }
    }
    isv_printf("sum %u rng=%x mario=%x obj=%x n=%u\n", tick, gRandomSeed16, mario, objects, active);
#ifdef NET
    u32 parts[] = { gRandomSeed16, mario, objects, active };
    net_check_sum(tick, hash_words(0x811C9DC5, (const u8 *)parts, sizeof(parts)));
#endif

#ifdef CHECKSUM_DUMP_TICK
    /* Diagnostic (EXTRA_CFLAGS=-DCHECKSUM_DUMP_TICK=N): both MarioStates and every active object's
     * hashed words, to find which field two builds disagree on. */
    if (tick == CHECKSUM_DUMP_TICK) {
        for (u32 offset = 0; offset < 2 * MARIO_STATE_SIZE; offset += 4) {
            isv_printf("dump mario %x %x\n", offset, *(u32 *)(gMarioStates + offset));
        }
        for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
            const u8 *obj = gObjectPool + i * OBJECT_SIZE;
            if (!(*(const s16 *)(obj + OBJ_ACTIVE_FLAGS) & ACTIVE_FLAG_ACTIVE)) {
                continue;
            }
            for (u32 r = 0; r < sizeof(object_ranges) / sizeof(object_ranges[0]); r++) {
                for (u32 offset = object_ranges[r].start; offset < object_ranges[r].end; offset += 4) {
                    isv_printf("dump obj %u %x %x %x\n", i, *(u32 *)(obj + 0x20C), offset,
                               *(u32 *)(obj + offset));
                }
            }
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
    u32 rooms = ((u32)(u16)gMarioCurrentRooms[0] << 16) | (u16)gMarioCurrentRooms[1];
    if (rooms != last_rooms) {
        last_rooms = rooms;
        isv_printf("room %u %d %d\n", tick, gMarioCurrentRooms[0], gMarioCurrentRooms[1]);
    }
}
