/* Whose stars (single-view builds). The save has a bit per star; this keeps, for each save file, a bit
 * per star for "player 2 (Luigi) got it", set when the star goes into the save: the handler table's
 * star interaction comes here, which knows the player. A star collected again keeps its owner. Stars
 * collected before, or by no known player, are player 1's (Mario's).
 *
 * The bits go to the cartridge with their file, when the game writes it (save_file_do_save), past
 * vanilla's 64 blocks in a 16 kbit EEPROM: a record of 4 blocks per file from block 64. tools/patch_rom.py
 * marks the ROM's header for a 16 kbit EEPROM and lets libultra's EEPROM functions reach past block
 * 64. With a 4 kbit EEPROM the bits last until the console is turned off. A bit only counts while its
 * star is in the save, so an erased file's leftover bits don't matter: each star gets its bit again
 * when it's collected. Display only: nothing here changes game state. */
#include "view.h"
#ifdef LOCAL_PLAYER
#include "stars.h"
#include "isviewer.h"
#ifdef MODES
#include "modes.h"
#endif

#define FIELD(type, base, offset) (*(type *)((u8 *)(base) + (offset)))
#define SAVE_FILES 4
#define SAVE_FILE_SIZE 0x38         /* each file is there twice */
#define SAVE_FILE_FLAGS 0x08        /* u32: the castle's stars in bits 24-30 */
#define SAVE_FILE_COURSE_STARS 0x0C /* u8[25]: a course's stars in bits 0-6, its cannon in bit 7 */
#define COURSES 25
#define STAR_BYTES (COURSES + 1)    /* the courses', then the castle's */
#define MARIO_STATE_SIZE 0xE8

#define OWNERS_BLOCK 64             /* vanilla's save is blocks 0-63 */
#define RECORD_BLOCKS 4
#define RECORD_MAGIC 0x4C47
#define CONT_EEP16K 0x4000

typedef struct {
    u16 type;
    u8 status;
    u8 error;
} OSContStatus;

struct record {
    u16 magic;
    u8 player2[STAR_BYTES];
    u16 unused;
    u16 checksum;
};
_Static_assert(sizeof(struct record) == RECORD_BLOCKS * 8, "a record is 4 EEPROM blocks");

extern s16 gCurrSaveFileNum;
extern u8 gSIEventMesgQueue[];
void save_file_load_all(void);
void save_file_copy(s32 src, s32 dest);
s32 write_eeprom_data(void *buffer, s32 size);
u32 interact_star_or_key(u8 *m, u32 interact_type, u8 *o);
s32 osEepromLongRead(void *mq, u8 address, u8 *buffer, s32 length);
s32 osEepromLongWrite(void *mq, u8 address, u8 *buffer, s32 length);
void __osSiGetAccess(void);
void __osSiRelAccess(void);
s32 __osEepStatus(void *mq, OSContStatus *status);

static u8 player2[SAVE_FILES][STAR_BYTES];
/* What the cartridge has, to write a file's record only when it changes. */
static struct record saved[SAVE_FILES] __attribute__((aligned(8)));
static u8 eeprom_16k;

static void collected(s32 file, u8 *stars) {
    u8 *save = gSaveBuffer + file * 2 * SAVE_FILE_SIZE;
    for (u32 i = 0; i < COURSES; i++) {
        stars[i] = save[SAVE_FILE_COURSE_STARS + i] & 0x7F;
    }
    stars[COURSES] = (FIELD(u32, save, SAVE_FILE_FLAGS) >> 24) & 0x7F;
}

static u32 bits(u32 byte) {
    u32 n = 0;
    for (; byte != 0; byte &= byte - 1) {
        n++;
    }
    return n;
}

static u16 checksum(const struct record *r) {
    const u8 *bytes = (const u8 *)r;
    u16 sum = 0;
    for (u32 i = 0; i < sizeof(*r) - sizeof(r->checksum); i++) {
        sum += bytes[i];
    }
    return sum;
}

/* osEepromProbe as libultra's later versions have it: Kaze's (SM64's) answers 4 kbit for both. */
static int probe_16k(void) {
    OSContStatus status;
    __osSiGetAccess();
    s32 error = __osEepStatus(gSIEventMesgQueue, &status);
    __osSiRelAccess();
    return error == 0 && (status.type & CONT_EEP16K);
}

/* The boot's call to save_file_load_all comes here. */
void stars_load_all(void) {
    save_file_load_all();
    eeprom_16k = probe_16k();
    if (!eeprom_16k) {
        isv_printf("stars: no 16 kbit EEPROM: owners last until power off\n");
        return;
    }
    s32 error = osEepromLongRead(gSIEventMesgQueue, OWNERS_BLOCK, (u8 *)saved, sizeof(saved));
    for (u32 file = 0; file < SAVE_FILES; file++) {
        struct record *r = &saved[file];
        if (error != 0 || r->magic != RECORD_MAGIC || r->checksum != checksum(r)) {
            r->magic = 0; /* none yet (or unreadable): the file's next write writes one */
            continue;
        }
        for (u32 i = 0; i < STAR_BYTES; i++) {
            player2[file][i] = r->player2[i];
        }
    }
    isv_printf("stars: owners read (error %d)\n", (int)error);
}

/* save_file_do_save's call to write_eeprom_data comes here: buffer is a file's two copies. */
s32 stars_write_file(void *buffer, s32 size) {
    s32 status = write_eeprom_data(buffer, size);
    s32 file = ((u8 *)buffer - gSaveBuffer) / (2 * SAVE_FILE_SIZE);
    if (!eeprom_16k || file < 0 || file >= SAVE_FILES) {
        return status;
    }
    static struct record r __attribute__((aligned(8)));
    r.magic = RECORD_MAGIC;
    for (u32 i = 0; i < STAR_BYTES; i++) {
        r.player2[i] = player2[file][i];
    }
    r.unused = 0;
    r.checksum = checksum(&r);
    const u8 *a = (const u8 *)&r, *b = (const u8 *)&saved[file];
    u32 same = 1;
    for (u32 i = 0; i < sizeof(r); i++) {
        same &= a[i] == b[i];
    }
    if (!same) {
        s32 error = osEepromLongWrite(gSIEventMesgQueue, OWNERS_BLOCK + file * RECORD_BLOCKS, (u8 *)&r, sizeof(r));
        if (error == 0) {
            saved[file] = r;
        }
        isv_printf("stars: file %d owners written (error %d)\n", (int)file + 1, (int)error);
    }
    return status;
}

/* The file select's call to save_file_copy comes here: the copy keeps its stars' owners. */
void stars_copy_file(s32 src, s32 dest) {
    for (u32 i = 0; i < STAR_BYTES; i++) {
        player2[dest][i] = player2[src][i];
    }
    save_file_copy(src, dest);
}

/* INTERACT_STAR_OR_KEY's handler: interact_star_or_key, which puts a star in the save at once. */
u32 stars_interact_star_or_key(u8 *m, u32 interact_type, u8 *o) {
    s32 file = gCurrSaveFileNum - 1;
    int track = file >= 0 && file < SAVE_FILES;
#ifdef MODES
    track = track && !modes_horse(); /* HORSE's save never reaches the cartridge */
#endif
    u8 before[STAR_BYTES], after[STAR_BYTES];
    if (track) {
        collected(file, before);
    }
    u32 result = interact_star_or_key(m, interact_type, o);
    if (!track) {
        return result;
    }
    collected(file, after);
    u32 player = m == gMarioStates + MARIO_STATE_SIZE;
    for (u32 i = 0; i < STAR_BYTES; i++) {
        u8 new = after[i] & ~before[i];
        if (new != 0) {
            player2[file][i] = player ? player2[file][i] | new : player2[file][i] & ~new;
            isv_printf("stars: player %u got %x of course index %u\n", player + 1, new, i); /* 25: the castle */
        }
    }
    return result;
}

void stars_course(u32 course, u8 *got, u8 *of_player2) {
    *got = *of_player2 = 0;
    s32 file = gCurrSaveFileNum - 1;
    if (file < 0 || file >= SAVE_FILES || course >= STAR_BYTES) {
        return;
    }
    u8 stars[STAR_BYTES];
    collected(file, stars);
    *got = stars[course];
    *of_player2 = stars[course] & player2[file][course];
}

void stars_counts(u32 counts[2]) {
    counts[0] = counts[1] = 0;
    s32 file = gCurrSaveFileNum - 1;
    if (file < 0 || file >= SAVE_FILES) {
        return;
    }
    u8 stars[STAR_BYTES];
    collected(file, stars);
    for (u32 i = 0; i < STAR_BYTES; i++) {
        counts[0] += bits(stars[i] & ~player2[file][i]);
        counts[1] += bits(stars[i] & player2[file][i]);
    }
}
#endif
