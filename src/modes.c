/* Game modes. Kaze's game is semi-cooperative: both players play the same level at once. HORSE takes
 * turns at stars instead, with the rules of the basketball game and the time as the shot:
 *
 * - A warm-up first: a random star, which either player can accept (A) or veto (B); if both veto,
 *   another. Player 1 runs it first, then player 2; the faster sets the first star (a coin toss if
 *   neither finished or it's a tie). No letters.
 * - Each round the setter picks a star and runs it; the other player then runs it to match that time.
 *   The setter can also pick the act the course loads as (WF's star 1 for its star 3, say), a second
 *   star to get after the 100-coin star (which doesn't end the run, as it doesn't leave the course),
 *   and what entering the course through the castle's painting would have set: TTC's clock, WDW's
 *   water, THI's island (which painting), and whether DDD has Bowser's sub (gone once Bowser in the
 *   Fire Sea is beaten).
 * - The setter dies or fails: no letter, the other player sets next.
 * - The other player is slower, dies or fails: they get a letter, the setter keeps setting.
 * - The other player ties (to the tick): no letter, the setter keeps setting.
 * - The other player is faster: no letter, and they set next.
 * - Five letters lose: Mario collects L-U-I-G-I, Luigi M-A-R-I-O.
 *
 * A run starts when the course has loaded and ends when the runner grabs a star (the chosen one, or the
 * run fails) or turns into Kaze's death bubble (dying, or Exit Course from the pause menu). Its time is
 * the number of logic ticks in between (30 a second), so both consoles time it alike. Each run starts
 * from HORSE's save (below) and, within a round, the same random seed. The runner plays in player 1's
 * slot whoever they are (their controller drives it), and player 2's slot is taken out of the level
 * (parked: no action, invisible, intangible, far above): Kaze's hack does some things for player 1 only
 * (NPC dialogs, held objects such as the penguin, warps within a level, the object updates' target),
 * and with player 1 parked those broke (dialogs skipped, a teleport that never ended, a crash). Both
 * consoles show that slot's camera.
 *
 * HORSE starts from the file select screen, from a fourth button (vanilla's purple sound button, which
 * Kaze's menu leaves out) labelled HORSE. It plays on its own save, put in file A's place in memory
 * only: an existing file with no stars and every cap switch pressed, so every star can be played and
 * both consoles start alike whatever their own saves hold. The player's save comes back when HORSE
 * ends, at the title screen. L while a star is being picked asks whether to quit. Before each run, the
 * runner says they're ready (A). Messages stay up until a player presses A. Messages and menus stop the
 * game underneath (play mode 3 with no end, as the game's dialogs do). In LOCAL=1 builds a controller
 * whose player has voted votes for the other player too, so one person can play.
 *
 * Random choices (the warm-up star, the coin toss) come from HORSE's own generator, seeded from a hash
 * of every input since power-on and the pass HORSE was chosen on: different every time people play, yet
 * the same on both consoles. (The game's own random seed hardly moves before the castle.)
 *
 * Everything here runs at the start of a game-loop pass on both consoles alike, from the game state and
 * both players' input; only the text it shows is per console (src/notice.c draws it). Addresses are in
 * docs/hack-notes.md ("Levels, warps, stars and deaths"). */
#ifdef MODES
#include "modes.h"
#include "courses.h"
#include "isviewer.h"
#include "net.h"
#include "notice.h"

#define A_BUTTON 0x8000
#define B_BUTTON 0x4000
#define U_JPAD 0x0800
#define D_JPAD 0x0400
#define L_JPAD 0x0200
#define R_JPAD 0x0100
#define L_TRIG 0x0020
#define STICK_PUSH 50

/* MarioState (0xE8 bytes in Kaze's hack) and object fields. */
#define MARIO_STATE_SIZE 0xE8
#define M_ACTION 0x0C
#define M_POS 0x3C
#define M_POS_Y 0x40
#define M_INTERACT_OBJ 0x78
#define M_MARIO_OBJ 0x88
#define M_NUM_LIVES 0xAD
#define M_HEALTH 0xAE
#define O_GFX_FLAGS 0x02
#define O_GFX_POS_Y 0x24
#define O_INTANGIBLE_TIMER 0x9C
#define O_POS_Y 0xA4
#define O_BHV_PARAMS 0x188
#define GRAPH_RENDER_INVISIBLE 0x10
/* The area's two entry dialogs, shown while the course has no star in the save; 0xFF is none. */
#define AREA_DIALOG 0x34
#define DIALOG_NONE 0xFF

#define ACT_BUBBLE 0x1373 /* Kaze's: a dead player floats towards the other in a bubble */
#define ACT_IDLE 0x0C400201
#define ACT_DISAPPEARED 0x1300 /* entering a pipe, until its warp */
#define ACT_PULLING_DOOR 0x1320
#define ACT_PUSHING_DOOR 0x1321
#define ACT_INTRO_CUTSCENE 0x04001301
#define INTRO_CUTSCENE_PEACH_LAKITU_SCENE 1 /* the intro's step (its action argument): waits out the camera's
                                               * intro, then spawns the pipe */
#define M_FACE_ANGLE_YAW 0x2E
#define GRAPH_RENDER_ACTIVE 0x01
/* The castle grounds' start (MARIO_POS), where the intro's pipe rises, facing the castle. */
static const f32 intro_pos[3] = { -1328.0f, 260.0f, 4664.0f };
#define INTRO_YAW 0x8000
static const u32 star_actions[] = { 0x1302, 0x1303, 0x1307, 0x1904, 0x1909 };

#define COURSE_ENTRY_NODE 0x0A /* every course's painting entry, in area 1 */
#define WARP_SPECIAL_TITLE -2  /* the level script's Mario head title screen */
#define PARK_Y 20000.0f
#define RUN_SLOT 0  /* the runner plays as player 1 */
#define PARK_SLOT 1
#define LIVES 4
#define FULL_HEALTH 0x880

/* The file select screen (Kaze's menu segment, loaded at 0x8041E000 with Goddard's code). */
#define MODEL_PURPLE_BUTTON 11 /* vanilla's sound button, still loaded by the menu level */
#define HORSE_BUTTON_X 6400    /* where vanilla puts it, right of ERASE */
#define CLICK_DEPTH 200.0f     /* as check_main_menu_clicked_buttons uses */
#define MENU_BUTTON_HORSE 28   /* an id Kaze's menu switches leave alone (they stop at 27) */
#define MENU_LABEL_CENTER 0xFE /* vanilla's sound label, centred under the button */
#define MENU_LABEL_Y 0x27
#define O_POS_X 0xA0
#define O_MENU_BUTTON_STATE 0xF4
#define O_MENU_BUTTON_SCALE 0x108
#define MENU_BUTTON_STATE_GROWING 1
#define MENU_BUTTON_STATE_FULLSCREEN 2
#define SOUND_MENU_FILE 0x7023FF81 /* as the file buttons play */
#define HORSE_FILE 1
#define SAVE_FILE_SIZE 0x38
#define SAVE_FILE_FLAGS 0x08
/* SAVE_FLAG_FILE_EXISTS and the wing, metal and vanish cap switches. */
#define HORSE_SAVE_FLAGS 0x0000000F

extern s8 sSelectedButtonID;
extern s8 sSelectedFileNum;
extern f32 gGlobalSoundSource[3];
void check_main_menu_clicked_buttons(void);
s32 check_clicked_button(s16 x, s16 y, f32 depth);
void *spawn_object_rel_with_rot(void *parent, u32 model, const void *behavior, s16 x, s16 y, s16 z, s16 rx,
                                s16 ry, s16 rz);
s16 get_str_x_pos_from_center(s16 center, const u8 *text, f32 scale);
void print_generic_string(s16 x, s16 y, const u8 *text);
void play_sound(u32 bits, f32 *position);
void fade_into_special_warp(s32 arg, u32 color);
u32 set_mario_action(u8 *m, u32 action, u32 actionArg);
void create_dl_ortho_matrix(void);
void *segmented_to_virtual(u32 address);
extern u32 *gDisplayListHead;

#define LETTERS 5
#define FAILED 0xFFFF
#define INPUT_AFTER 15 /* passes before a message, vote or ready check takes input */

enum state {
    OFF,  /* Kaze's game */
    MENU, /* quit HORSE? */
    SHOW,  /* a message, then `then` once a player presses A */
    VOTE,  /* the players accept or veto the warm-up star */
    PICK,  /* the setter picks a star */
    READY, /* the next runner says they're ready */
    WARP, /* a run's course is loading */
    RUN,  /* a player runs for the star */
};

enum then { THEN_JUDGE, THEN_PICK, THEN_QUIT };

enum message { MSG_RESULT, MSG_FIRST_SETTER, MSG_ROUND, MSG_WIN };

enum vote { VOTE_NONE, VOTE_ACCEPT, VOTE_VETO };

enum fail { FAIL_NONE, FAIL_DIED, FAIL_WRONG_STAR, FAIL_LEFT, FAIL_ORDER };

/* The pick screen's rows: the setter moves between them with the stick up and down, and changes one
 * with left and right. ROW_STAR2 is there only for the 100-coin star, ROW_SETTING only in a course
 * with a setting. */
enum row { ROW_COURSE, ROW_STAR, ROW_STAR2, ROW_ACT, ROW_SETTING, ROWS };

enum outcome { OUT_MISS, OUT_LETTER, OUT_TIE, OUT_BEAT };

/* Everything that decides what happens, identical on both consoles (hashed into the state checksum). */
static struct {
    u8 state, then, message, horse;
    u8 chosen;  /* the HORSE button was clicked: it's zooming in */
    u8 pending; /* HORSE starts when the game does: 1 leaving the menu, 2 loading the game */
    u8 menu_player;
    u8 warmup, setter, runner, turn; /* turn 0: the round's first run (the setter's), 1: the other's */
    u8 letters[2];
    u8 course, star; /* 1-based */
    u8 star2;        /* with the 100-coin star: the star to get after it (1-based), or 0 */
    u8 act;          /* the act the course loads as */
    u8 setting;      /* the course's setting (course_settings), if it has one */
    u8 row;          /* the pick screen's row being changed */
    u8 got_coins;    /* the run has the 100-coin star and goes on for star2 */
    u8 grabbing;     /* the runner was grabbing a star last pass */
    u8 intro;        /* Lakitu Skip's run is waiting for the runner to come out of the intro's pipe */
    u8 fail, outcome, coin_toss, last_dir[2];
    u8 watch; /* whose camera both consoles show: the last runner, or 0xFF for each console's own */
    u8 vote[2];
    u16 shown;    /* passes a message, vote or ready check has been up */
    u16 times[2]; /* this round's runs, in ticks, or FAILED */
    u16 ticks;    /* the current run's */
    u16 last_counter;
    u16 seed; /* gRandomSeed16 when the round's first run started */
    u16 last_buttons[2];
    u32 inputs; /* a hash of every input since power-on */
    u32 random; /* HORSE's random generator */
} h __attribute__((aligned(4)));

/* The player's save, put back when HORSE ends, and HORSE's (the same with its own file A), which every
 * run starts from. */
static u8 player_save[SAVE_BUFFER_SIZE];
static u8 player_save_modified;
static u8 horse_save[SAVE_BUFFER_SIZE];
/* The HORSE button on the file select screen (it exists only there). */
static u8 *horse_button;
/* "HORSE" in the menu font: 0-9, then A-Z from 0x0A; 0xFF ends it. */
static const u8 horse_label[] = { 0x11, 0x18, 0x1B, 0x1C, 0x0E, 0xFF };

static u8 *mario(u32 player) {
    return gMarioStates + player * MARIO_STATE_SIZE;
}

#define FIELD(type, base, offset) (*(type *)((u8 *)(base) + (offset)))

#ifdef MODES_TEST
/* Test runs (LOCAL=1 AUTOPLAY=1 builds with EXTRA_CFLAGS=-DMODES_TEST; src/autoplay.c works the menus):
 * every run is for WF's star 3, and at the given tick the runner is moved onto star 3, or onto star 6
 * (the wrong one), or killed (0). Both stars are there in every act. The players start with three
 * letters each, so the schedule goes through every rule and ends with Luigi winning.
 *
 * With -DMODES_TEST_CHOICES as well, the setters' sticks pick instead (test_picks): WF's 100-coin star
 * then star 3, loading as act 2, which the setter gets (99 coins, then onto a coin, the 100-coin star
 * and star 3) and the other player gets in the wrong order; then TTC stopped, WDW high, DDD without the
 * sub and with it, the Bowser and secret courses' first stars and the castle's five, each run logging
 * what the course has (TEST_LOG) and dying; then Lakitu Skip to the castle's door and BITDW to the
 * pipe, each a tie; then THI's tiny island. */
#define O_ACTIVE_FLAGS 0x74
#define O_INTERACT_TYPE 0x130
#define O_BEHAVIOR 0x20C
#define INTERACT_COIN 0x10
#define INTERACT_STAR_OR_KEY 0x1000
#define M_WATER_LEVEL 0x76
#define M_NUM_COINS 0xA8
/* Kaze's behavior scripts, found by their calls: bhv_bowsers_sub_loop (0x801BAC44),
 * bhv_toad_message_init (0x80178FC0), bhv_mips_init (0x801E5668), bhv_camera_lakitu_init (0x801EE85C). */
#define BHV_BOWSERS_SUB 0x130022D8u
#define BHV_TOAD_MESSAGE 0x13002EF8u
#define BHV_MIPS 0x13004498u
#define BHV_CAMERA_LAKITU 0x130048F0u /* the bridge's, there only while the castle was never entered */
#define O_BHV_PARAMS_2ND_BYTE 0x144 /* MIPS's: 0 gives star 4 (index 3), 1 star 5 */
#define TEST_COINS 100
#define TEST_LOG 101
#define TEST_TO_SUB 102 /* over DDD's instant-warp floor (SURFACE_INSTANT_WARP_1E) into the sub's area */
#define TEST_DOOR 103   /* walking into the castle's front door (the moat's is below 0): two ticks, as
                         * interactions use the collisions found the tick before */
#define TEST_PIPE 104   /* the warp pipe onto the runner */
#define INTERACT_WARP_DOOR 0x800
#define INTERACT_WARP 0x2000
#define ACT_WALKING 0x04000440
#define O_COLLISION_DATA 0x218
#define WARP_PIPE_COLLISION 0x03009AC8u /* what Kaze's interact_warp tells pipes by */
static const struct {
    u8 run;
    u16 tick;
    u8 what;
} test_steps[] = {
#ifdef MODES_TEST_CHOICES
    { 1, 90, 3 }, { 2, 60, 3 },                                /* warm-up: Luigi sets first */
    { 3, 30, TEST_COINS }, { 3, 40, TEST_LOG }, { 3, 199, TEST_LOG },
    { 3, 200, 7 }, { 3, 300, 3 },                              /* Luigi: 100 coins, then star 3 */
    { 4, 60, 3 },                                              /* Mario: star 3 first, a letter */
    { 5, 20, TEST_LOG }, { 5, 30, 0 },                         /* Luigi at TTC: he missed */
    { 6, 20, TEST_LOG }, { 6, 30, 0 },                         /* Mario at WDW: he missed */
    { 7, 20, TEST_TO_SUB }, { 7, 60, TEST_LOG }, { 7, 70, 0 }, /* Luigi at DDD, no sub */
    { 8, 20, TEST_TO_SUB }, { 8, 60, TEST_LOG }, { 8, 70, 0 }, /* Mario at DDD, the sub */
    /* The Bowser and secret courses' first stars, then the castle's five. */
#define LOG_AND_DIE(run) { run, 45, TEST_LOG }, { run, 50, 0 }
    LOG_AND_DIE(9),  LOG_AND_DIE(10), LOG_AND_DIE(11), LOG_AND_DIE(12), LOG_AND_DIE(13), LOG_AND_DIE(14),
    LOG_AND_DIE(15), LOG_AND_DIE(16), LOG_AND_DIE(17), LOG_AND_DIE(18), LOG_AND_DIE(19), LOG_AND_DIE(20),
    LOG_AND_DIE(21), LOG_AND_DIE(22),
    { 23, 20, TEST_LOG }, { 23, 30, TEST_DOOR }, { 23, 31, TEST_DOOR }, /* Lakitu Skip, the bridge's Lakitu */
    { 24, 30, TEST_DOOR }, { 24, 31, TEST_DOOR },                       /* a tie */
    { 25, 45, TEST_PIPE }, { 26, 45, TEST_PIPE }, /* BITDW to the pipe: a tie */
    LOG_AND_DIE(27),                              /* THI's tiny island */
#else
    { 1, 90, 3 }, { 2, 60, 3 },   /* warm-up: Luigi is faster and sets first */
    { 3, 60, 3 }, { 4, 90, 3 },   /* Mario is slower: a letter */
    { 5, 30, 0 },                 /* Luigi dies: he missed, Mario sets */
    { 6, 60, 3 }, { 7, 30, 6 },   /* Luigi grabs the wrong star: a letter */
    { 8, 60, 3 }, { 9, 60, 3 },   /* a tie: no letter, Mario keeps setting */
    { 10, 90, 3 }, { 11, 30, 3 }, /* Luigi is faster: no letter, Luigi sets */
    { 12, 60, 3 }, { 13, 30, 0 }, /* Mario dies: his fifth letter, Luigi wins */
#endif
};
static u32 test_run;

/* Moves the first object of the interaction type (and star index, for stars) onto the runner: moving
 * the runner into the air instead lands them on the floor below it. */
static int test_move_onto(u8 *m, u32 interact_type, u32 star) {
    for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
        u8 *obj = gObjectPool + i * OBJECT_SIZE;
        u32 index = (FIELD(u32, obj, O_BHV_PARAMS) >> 24) & 0x1F;
        int collectible = FIELD(s32, obj, O_INTANGIBLE_TIMER) == 0 &&
                          !(FIELD(s16, obj, O_GFX_FLAGS) & GRAPH_RENDER_INVISIBLE);
        if ((FIELD(s16, obj, O_ACTIVE_FLAGS) & 1) && FIELD(u32, obj, O_INTERACT_TYPE) == interact_type &&
            (interact_type != INTERACT_STAR_OR_KEY || index == star - 1) &&
            (interact_type != INTERACT_COIN || collectible)) {
            for (u32 axis = 0; axis < 3; axis++) {
                FIELD(f32, obj, O_POS_X + 4 * axis) = FIELD(f32, m, M_POS + 4 * axis);
            }
            return 1;
        }
    }
    return 0;
}

static void test_step(u8 *m, u8 what) {
    if (what == 0) {
        FIELD(s16, m, M_HEALTH) = 0xFF;
    } else if (what == TEST_COINS) {
        FIELD(s16, m, M_NUM_COINS) = 99;
        if (!test_move_onto(m, INTERACT_COIN, 0)) {
            isv_printf("horse test: no coin\n");
        }
    } else if (what == TEST_DOOR || what == TEST_PIPE) {
        const void *pipe = segmented_to_virtual(WARP_PIPE_COLLISION);
        for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
            u8 *obj = gObjectPool + i * OBJECT_SIZE;
            if (!(FIELD(s16, obj, O_ACTIVE_FLAGS) & 1)) {
                continue;
            }
            if (what == TEST_DOOR && FIELD(u32, obj, O_INTERACT_TYPE) == INTERACT_WARP_DOOR &&
                FIELD(f32, obj, O_POS_Y) > 0.0f) {
                for (u32 axis = 0; axis < 3; axis++) {
                    FIELD(f32, m, M_POS + 4 * axis) = FIELD(f32, obj, O_POS_X + 4 * axis);
                }
                FIELD(u32, m, M_ACTION) = ACT_WALKING;
                return;
            }
            if (what == TEST_PIPE && FIELD(u32, obj, O_INTERACT_TYPE) == INTERACT_WARP &&
                FIELD(const void *, obj, O_COLLISION_DATA) == pipe) {
                for (u32 axis = 0; axis < 3; axis++) {
                    FIELD(f32, obj, O_POS_X + 4 * axis) = FIELD(f32, m, M_POS + 4 * axis);
                }
                return;
            }
        }
        isv_printf("horse test: no %s\n", what == TEST_DOOR ? "door" : "pipe");
    } else if (what == TEST_TO_SUB) {
        FIELD(f32, m, M_POS) = 4200.0f;
        FIELD(f32, m, M_POS + 4) = -300.0f;
        FIELD(f32, m, M_POS + 8) = 0.0f;
    } else if (what == TEST_LOG) {
        const void *sub_bhv = segmented_to_virtual(BHV_BOWSERS_SUB);
        const void *toad_bhv = segmented_to_virtual(BHV_TOAD_MESSAGE);
        const void *mips_bhv = segmented_to_virtual(BHV_MIPS); /* not `mips`: the compiler defines it */
        const void *lakitu_bhv = segmented_to_virtual(BHV_CAMERA_LAKITU);
        u32 subs = 0, toads = 0, mipses = 0, mips_star = 0, lakitus = 0;
        for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
            u8 *obj = gObjectPool + i * OBJECT_SIZE;
            int active = FIELD(s16, obj, O_ACTIVE_FLAGS) & 1;
            const void *behavior = active ? FIELD(const void *, obj, O_BEHAVIOR) : 0;
            subs += behavior == sub_bhv;
            toads += behavior == toad_bhv;
            mipses += behavior == mips_bhv;
            lakitus += behavior == lakitu_bhv;
            if (behavior == mips_bhv) {
                mips_star = 4 + FIELD(s32, obj, O_BHV_PARAMS_2ND_BYTE);
            }
        }
        u32 stars = 0; /* a bit per star index */
        for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
            u8 *obj = gObjectPool + i * OBJECT_SIZE;
            u32 index = (FIELD(u32, obj, O_BHV_PARAMS) >> 24) & 0x1F;
            int active = FIELD(s16, obj, O_ACTIVE_FLAGS) & 1;
            if (active && FIELD(u32, obj, O_INTERACT_TYPE) == INTERACT_STAR_OR_KEY) {
                stars |= 1 << index;
            }
        }
        isv_printf("horse test: level %d area %d, act %u, ttc speed %d, water %d, subs %u, coins %d, "
                   "stars %x, toads %u, mips %u (star %u), lakitus %u\n", gCurrLevelNum, *(s8 *)gCurrentArea,
                   gCurrActNum, gTTCSpeedSetting, FIELD(s16, m, M_WATER_LEVEL), subs,
                   FIELD(s16, m, M_NUM_COINS), stars, toads, mipses, mips_star, lakitus);
    } else if (!test_move_onto(m, INTERACT_STAR_OR_KEY, what)) {
        isv_printf("horse test: no star %u\n", what);
    }
}

static void test_act(u8 *m) {
    for (u32 i = 0; i < sizeof(test_steps) / sizeof(test_steps[0]); i++) {
        if (test_steps[i].run == test_run && test_steps[i].tick == h.ticks) {
            test_step(m, test_steps[i].what);
        }
    }
}

#ifdef MODES_TEST_CHOICES
/* The setter's stick on each pick screen: up, down, left, right, one move every other pass. */
static const char *const test_picks[] = {
    "DRRRRDRRRDR",    /* WF: star 7 (100 coins), then star 3, act 2 */
    "RRRRRRRRRRRR",   /* TTC (course 14), its clock left stopped */
    "LLLURR",         /* WDW (11): water low to high */
    "LLUR",           /* DDD (9): no sub */
    "UR",             /* the sub again */
    "RRRRRRR",        /* BITDW (16), then the next course each time to the castle (25) */
    "R", "R", "R", "R", "R", "R", "R", "R", "R",
    "DR", "DR", "DR", "DR", /* the castle's stars 2-5 */
    "DR",                   /* Lakitu Skip */
    "LLLLLLLLLDR",          /* BITDW (16), to the pipe */
    "LLLUR",                /* THI (13), the tiny island */
};
static u32 test_pick_screens, test_pick_pass;

static void test_pick(OSContPad pads[2]) {
    if (h.state != PICK) {
        test_pick_pass = 0;
        return;
    }
    if (test_pick_pass == 0) {
        test_pick_screens++;
    }
    u32 n = test_pick_pass++;
    if (test_pick_screens > sizeof(test_picks) / sizeof(test_picks[0]) || n % 2 != 0) {
        return;
    }
    const char *script = test_picks[test_pick_screens - 1];
    for (u32 k = 0; k < n / 2; k++) {
        if (script[k] == 0) {
            return;
        }
    }
    OSContPad *pad = &pads[h.setter];
    switch (script[n / 2]) {
        case 'U':
            pad->stick_y = 80;
            break;
        case 'D':
            pad->stick_y = -80;
            break;
        case 'L':
            pad->stick_x = -80;
            break;
        case 'R':
            pad->stick_x = 80;
            break;
    }
}
#endif
#endif

/* The game's state stops until the next warp. */
static void freeze(void) {
    gPlayModeCountdown = -1;
    gPlayModeCallback = 0;
    set_play_mode(PLAY_MODE_CHANGE_AREA);
}

static void warp(s16 level, s16 area, s16 node) {
    /* Action 0 (a parked player) is "not set up yet" to init_mario_after_warp, which then skips
     * spawning Mario for player 1. No logic runs before the level reloads. */
    for (u32 p = 0; p < 2; p++) {
        if (FIELD(u32, mario(p), M_ACTION) == 0) {
            FIELD(u32, mario(p), M_ACTION) = ACT_IDLE;
        }
    }
    sDelayedWarpOp = 0;
    gPlayModeCountdown = 0;
    gPlayModeCallback = 0;
    initiate_warp(level, area, node, 0);
    /* Also into the course already loaded (a round's second run): a full reload, Mario objects too. */
    sWarpDest[0] = WARP_TYPE_CHANGE_LEVEL;
    set_play_mode(PLAY_MODE_CHANGE_LEVEL);
}

/* Into a level as the game loads one from the file select, without a warp: Mario at its start. */
static void load_level(s16 level) {
    for (u32 p = 0; p < 2; p++) { /* as in warp */
        if (FIELD(u32, mario(p), M_ACTION) == 0) {
            FIELD(u32, mario(p), M_ACTION) = ACT_IDLE;
        }
    }
    sDelayedWarpOp = 0;
    sWarpDest[0] = 0; /* play_mode_change_level then returns the special warp */
    fade_into_special_warp(level, 0);
}

/* xorshift32, seeded in choose_horse. */
static u32 random(u32 range) {
    u32 x = h.random;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    h.random = x;
    return x % range;
}

#define STAR_100_COINS COURSE_STARS
#define LEVEL_WDW 11
#define LEVEL_THI 13
#define THI_TINY 1 /* the tiny island's painting leads to area 2, the huge one's to area 1 */
#define LEVEL_TTC 14
#define LEVEL_DDD 23
#define SUB_GONE 1
/* Set by beating Bowser in the Fire Sea and opening the door upstairs; Bowser's sub then deletes itself. */
#define SAVE_FLAG_UNLOCKED_UPSTAIRS_DOOR 0x80
#define SAVE_COURSE_STARS 0x0C /* a byte per course, a bit per star (the top bit is its cannon) */
#define CASTLE_STARS 50
/* The two keys' doors and the doors 50 stars open (PSS, WF, CCM, JRB, BITDW, BITFS, the third floor's),
 * as a game with 50 stars has them: no door's unlocking cutscene in the run. */
#define CASTLE_DOORS 0x0010FCC0
#define SAVE_FLAG_COLLECTED_MIPS_STAR_1 0x08000000

/* What entering a course through its painting sets, and the setter sets instead. */
static const struct {
    u8 level, count, initial;
    const char *name;
    const char *values[4];
} course_settings[] = {
    { LEVEL_TTC, 4, 3, "CLOCK", { "SLOW", "FAST", "RANDOM", "STOPPED" } }, /* gTTCSpeedSetting's values */
    { LEVEL_WDW, 3, 0, "WATER", { "LOW", "MIDDLE", "HIGH" } },
    { LEVEL_THI, 2, 0, "ISLAND", { "HUGE", "TINY" } },
    { LEVEL_DDD, 2, 0, "SUB", { "YES", "NO" } },
};
/* WDW's water is low below 1382.4, high from 1600 (geo_wdw_set_initial_water_level). */
static const f32 wdw_entry_heights[] = { 0.0f, 1500.0f, 2000.0f };

/* The course's entry in course_settings, or -1. */
static s32 course_setting(void) {
    for (u32 i = 0; i < sizeof(course_settings) / sizeof(course_settings[0]); i++) {
        if (course_settings[i].level == courses[h.course - 1].level) {
            return i;
        }
    }
    return -1;
}

static int main_course(void) {
    return h.course <= MAIN_COURSES;
}

/* Where a star's run starts, what it grabs and what its save needs: a main course's from its entry
 * (THI's from the island's). */
static struct extra_star goal(u8 star) {
    const struct course *course = &courses[h.course - 1];
    if (course->extra != 0) {
        return course->extra[star - 1];
    }
    u8 area = course->level == LEVEL_THI && h.setting == THI_TINY ? 2 : 1;
    struct extra_star main = { star - 1, course->level, area, COURSE_ENTRY_NODE, SETUP_PLAIN, 0 };
    return main;
}

/* The act a star loads its course as unless the setter changes it: its own (act 1 for 100 coins, and
 * outside the main courses, which have no acts). */
static u8 star_act(u8 star) {
    return main_course() && star < STAR_100_COINS ? star : 1;
}

/* After the course or star changes: no second star, the star's act, the course's usual setting (and
 * star 1 in a course with fewer stars). */
static void default_choices(void) {
    s32 setting = course_setting();
    if (h.star > courses[h.course - 1].stars) {
        h.star = 1;
    }
    h.star2 = 0;
    h.act = star_act(h.star);
    h.setting = setting >= 0 ? course_settings[setting].initial : 0;
}

static u8 *horse_file(void) {
    return gSaveBuffer + (HORSE_FILE - 1) * 2 * SAVE_FILE_SIZE;
}

/* Before the warp: the course's setting, where the course's objects will read it. */
static void apply_setting(void) {
    u8 level = courses[h.course - 1].level;
    if (level == LEVEL_TTC) {
        gTTCSpeedSetting = h.setting;
    } else if (level == LEVEL_WDW) {
        gPaintingMarioYEntry = wdw_entry_heights[h.setting];
    } else if (level == LEVEL_DDD && h.setting == SUB_GONE) {
        FIELD(u32, horse_file(), SAVE_FILE_FLAGS) |= SAVE_FLAG_UNLOCKED_UPSTAIRS_DOOR;
    }
}

/* Toad's and MIPS's stars need stars in the save (12 to 50), and MIPS's second his first. */
static void castle_save(u8 setup) {
    if (setup != SETUP_CASTLE && setup != SETUP_CASTLE_MIPS) {
        return;
    }
    u8 *file = horse_file();
    for (u32 stars = 0, course = 0; stars < CASTLE_STARS; course++) {
        u32 n = CASTLE_STARS - stars < COURSE_STARS ? CASTLE_STARS - stars : COURSE_STARS;
        file[SAVE_COURSE_STARS + course] = (1 << n) - 1;
        stars += n;
    }
    FIELD(u32, file, SAVE_FILE_FLAGS) |= CASTLE_DOORS;
    if (setup == SETUP_CASTLE_MIPS) {
        FIELD(u32, file, SAVE_FILE_FLAGS) |= SAVE_FLAG_COLLECTED_MIPS_STAR_1;
    }
}

/* A random star for the warm-up, other than the one shown (not a 100-coin star). */
static void random_star(void) {
    u8 course = h.course, star = h.star;
    do {
        h.course = 1 + random(MAIN_COURSES);
        h.star = 1 + random(COURSE_STARS - 1);
    } while (h.course == course && h.star == star);
#ifdef MODES_TEST
    h.course = 2;
    h.star = 3;
#endif
    default_choices();
}

static void enter(enum state state) {
    h.state = state;
    h.shown = 0;
    h.vote[0] = h.vote[1] = VOTE_NONE;
}

/* The ready check before the runner's run. */
static void get_ready(u32 runner) {
    h.runner = runner;
    enter(READY);
}

static void show(enum message message, enum then then) {
    h.state = SHOW;
    h.message = message;
    h.then = then;
    h.shown = 0;
    isv_printf("horse: show %u\n", message);
}

static void copy(u8 *to, const u8 *from, u32 bytes) {
    for (u32 i = 0; i < bytes; i++) {
        to[i] = from[i];
    }
}

static void restore_save(void) {
    copy(gSaveBuffer, horse_save, SAVE_BUFFER_SIZE);
    gSaveFileModified = 0;
}

static void reset_players(void) {
    for (u32 p = 0; p < 2; p++) {
        FIELD(s8, mario(p), M_NUM_LIVES) = LIVES;
        FIELD(s16, mario(p), M_HEALTH) = FULL_HEALTH;
    }
}

/* Takes the player out of the level: no action (execute_mario_action does nothing), hidden,
 * intangible, and far above it, out of the objects' reach. Repeated every pass of a run. */
static void park(u32 player) {
    u8 *m = mario(player);
    u8 *obj = FIELD(u8 *, m, M_MARIO_OBJ);
    FIELD(u32, m, M_ACTION) = 0;
    FIELD(f32, m, M_POS_Y) = PARK_Y;
    if (obj != 0) {
        FIELD(s16, obj, O_GFX_FLAGS) |= GRAPH_RENDER_INVISIBLE;
        FIELD(s32, obj, O_INTANGIBLE_TIMER) = -1;
        FIELD(f32, obj, O_POS_Y) = PARK_Y;
        FIELD(f32, obj, O_GFX_POS_Y) = PARK_Y;
    }
}

static void start_run(void) {
    restore_save();
    if (h.turn == 0) {
        h.seed = gRandomSeed16;
    } else {
        gRandomSeed16 = h.seed;
    }
    struct extra_star start = goal(h.star);
    gCurrActNum = h.act;
    sWarpCheckpointActive = 1; /* no act select */
    apply_setting();
    castle_save(start.setup);
    if (start.setup == SETUP_NEW_FILE) {
        gNeverEnteredCastle = 1;
        load_level(start.level);
    } else {
        warp(start.level, start.area, start.node);
    }
    h.times[h.turn] = FAILED;
    h.fail = FAIL_NONE;
    h.got_coins = h.grabbing = h.intro = 0;
    h.watch = RUN_SLOT;
    h.state = WARP;
#ifdef MODES_TEST
    test_run++;
#endif
    isv_printf("horse: run %u by player %u, course %u star %u then %u, act %u, setting %u\n", h.turn,
               h.runner + 1, h.course, h.star, h.star2, h.act, h.setting);
}

static void start_horse(void) {
    freeze();
    h.horse = 1;
    h.letters[0] = h.letters[1] = 0;
    h.warmup = 1;
    h.watch = 0xFF;
    h.turn = 0;
    h.runner = 0;
    h.course = h.star = 0;
    random_star();
#ifdef MODES_TEST
    h.letters[0] = h.letters[1] = 3;
#endif
    enter(VOTE);
    isv_printf("horse: start, warm-up course %u star %u\n", h.course, h.star);
}

/* Back to the title screen, with the player's save. */
static void end_horse(void) {
    copy(gSaveBuffer, player_save, SAVE_BUFFER_SIZE);
    gSaveFileModified = player_save_modified;
    reset_players();
    h.horse = 0;
    h.watch = 0xFF;
    h.state = OFF;
    sWarpCheckpointActive = 0;
    sDelayedWarpOp = 0;
    sWarpDest[0] = 0; /* play_mode_change_level then returns the special warp */
    fade_into_special_warp(WARP_SPECIAL_TITLE, 0);
    isv_printf("horse: end\n");
}

/* The HORSE button has zoomed in: the game starts on HORSE's save. */
static void choose_horse(void) {
    copy(player_save, gSaveBuffer, SAVE_BUFFER_SIZE);
    player_save_modified = gSaveFileModified;
    u8 *file = horse_file();
    for (u32 i = 0; i < SAVE_FILE_SIZE; i++) {
        file[i] = 0;
    }
    FIELD(u32, file, SAVE_FILE_FLAGS) = HORSE_SAVE_FLAGS;
    copy(horse_save, gSaveBuffer, SAVE_BUFFER_SIZE);
    gSaveFileModified = 0;
    sSelectedFileNum = HORSE_FILE;
    h.random = (h.inputs ^ gGlobalTimer * 0x9E3779B9u) | 1; /* xorshift needs a nonzero seed */
    horse_button = 0;
    h.chosen = 0;
    h.pending = 1;
    isv_printf("horse: chosen\n");
}

/* File select screen (tools/patch_rom.py points Kaze's menu code here). */

/* In place of the main menu's spawn of its ERASE button: that, then the HORSE button beside it. */
void *modes_spawn_menu_buttons(void *parent, u32 model, const void *behavior, s16 x, s16 y, s16 z, s16 rx,
                               s16 ry, s16 rz) {
    void *erase = spawn_object_rel_with_rot(parent, model, behavior, x, y, z, rx, ry, rz);
    horse_button =
        spawn_object_rel_with_rot(parent, MODEL_PURPLE_BUTTON, behavior, HORSE_BUTTON_X, y, z, rx, ry, rz);
    if (horse_button != 0) {
        FIELD(f32, horse_button, O_MENU_BUTTON_SCALE) = 1.0f;
    }
    return erase;
}

/* In place of check_main_menu_clicked_buttons, while no button is selected: Kaze's seven, then HORSE.
 * Once clicked, it zooms in as a file's button does, and modes_pass starts the game when it's done. */
void modes_main_menu_clicks(void) {
    check_main_menu_clicked_buttons();
    if (sSelectedButtonID != -1 || horse_button == 0) {
        return;
    }
    s32 clicked = check_clicked_button((s16)FIELD(f32, horse_button, O_POS_X),
                                       (s16)FIELD(f32, horse_button, O_POS_X + 4), CLICK_DEPTH);
#ifdef MODES_TEST
    static u32 menu_frames;
    clicked |= ++menu_frames == 40; /* the test clicks HORSE by itself */
#endif
    if (clicked) {
        FIELD(s32, horse_button, O_MENU_BUTTON_STATE) = MENU_BUTTON_STATE_GROWING;
        sSelectedButtonID = MENU_BUTTON_HORSE;
        play_sound(SOUND_MENU_FILE, gGlobalSoundSource);
        h.chosen = 1;
    }
}

/* In place of print_main_menu_strings' sound label, which Kaze positions but never prints: HORSE,
 * under its button, in the font of SCORE, COPY and ERASE. */
s16 modes_main_menu_label(s16 center, const u8 *text, f32 scale) {
    (void)center;
    (void)text;
    s16 x = get_str_x_pos_from_center(MENU_LABEL_CENTER, horse_label, scale);
    print_generic_string(x, MENU_LABEL_Y, horse_label);
    return x;
}

static void end_run(u16 time, enum fail fail) {
    freeze();
    sDelayedWarpOp = 0; /* the star exit or death warp the game had started */
    h.times[h.turn] = time;
    h.fail = fail;
    show(MSG_RESULT, THEN_JUDGE);
    isv_printf("horse: run %u by player %u: %u ticks, fail %u\n", h.turn, h.runner + 1, time, fail);
}

/* After a run's result: what the rules say happens next. */
static void judge(void) {
    u32 other = 1 - h.setter;
    if (h.warmup) {
        if (h.turn == 0) {
            h.turn = 1;
            get_ready(1);
            return;
        }
        h.coin_toss = h.times[0] == h.times[1]; /* a tie, or neither finished */
        h.setter = h.coin_toss ? random(2) : h.times[1] < h.times[0];
        h.warmup = 0;
        show(MSG_FIRST_SETTER, THEN_PICK);
        return;
    }
    if (h.turn == 0) {
        if (h.times[0] == FAILED) {
            h.outcome = OUT_MISS;
            h.setter = other;
            show(MSG_ROUND, THEN_PICK);
            return;
        }
        h.turn = 1;
        get_ready(other);
        return;
    }
    u16 target = h.times[0], time = h.times[1];
    if (time > target) { /* FAILED is larger than any time */
        h.outcome = OUT_LETTER;
        h.letters[other]++;
    } else if (time == target) {
        h.outcome = OUT_TIE;
    } else {
        h.outcome = OUT_BEAT;
        h.setter = other;
    }
    isv_printf("horse: outcome %u, letters %u %u\n", h.outcome, h.letters[0], h.letters[1]);
    if (h.letters[0] == LETTERS || h.letters[1] == LETTERS) {
        show(MSG_WIN, THEN_QUIT);
    } else {
        show(MSG_ROUND, THEN_PICK);
    }
}

static void pick(void) {
    isv_printf("horse: pick, player %u\n", h.setter + 1);
    enter(PICK);
    h.turn = 0;
    h.runner = h.setter;
    h.row = ROW_COURSE;
}

/* Who a controller votes for: its own player, or in LOCAL=1 builds the other player once its own has
 * voted (so one person can play). -1: nobody left. */
static s32 answering(u32 controller, const u8 answered[2]) {
    if (!answered[controller]) {
        return controller;
    }
#ifdef LOCAL
    if (!answered[1 - controller]) {
        return 1 - controller;
    }
#endif
    return -1;
}

static int is_star_action(u32 action) {
    for (u32 i = 0; i < sizeof(star_actions) / sizeof(star_actions[0]); i++) {
        if (action == star_actions[i]) {
            return 1;
        }
    }
    return 0;
}

static void run(void) {
    u8 *m = mario(RUN_SLOT);
    u16 counter = gAreaUpdateCounter;
    u32 ticks = h.ticks + (u16)(counter - h.last_counter);
    h.ticks = ticks < FAILED ? ticks : FAILED - 1;
    h.last_counter = counter;
    park(PARK_SLOT);
#ifdef MODES_TEST
    test_act(m);
#endif

    /* A star grab is judged as it starts: the 100-coin star's dance, which a second star follows, goes
     * on for a while. */
    u32 action = FIELD(u32, m, M_ACTION);
    u8 route = goal(h.star).index;
    if ((route == GOAL_DOOR && (action == ACT_PULLING_DOOR || action == ACT_PUSHING_DOOR)) ||
        (route == GOAL_PIPE && action == ACT_DISAPPEARED)) {
        end_run(h.ticks, FAIL_NONE);
        return;
    }
    int grabbing = is_star_action(action);
    int grabbed = grabbing && !h.grabbing;
    h.grabbing = grabbing;
    if (grabbed) {
        u8 *star = FIELD(u8 *, m, M_INTERACT_OBJ);
        u32 index = star != 0 ? (FIELD(u32, star, O_BHV_PARAMS) >> 24) & 0x1F : 0xFF;
        u32 next = h.star2 != 0 && h.got_coins ? h.star2 : h.star;
        if (index != goal(next).index) {
            /* The second star first: in the game it leaves the course before the 100-coin star. */
            end_run(FAILED, h.star2 != 0 && index == (u32)h.star2 - 1 ? FAIL_ORDER : FAIL_WRONG_STAR);
        } else if (h.star2 != 0 && !h.got_coins) {
            h.got_coins = 1;
            isv_printf("horse: 100 coins at %u ticks\n", h.ticks);
        } else {
            end_run(h.ticks, FAIL_NONE);
        }
    } else if (action == ACT_BUBBLE) {
        end_run(FAILED, FAIL_DIED);
    } else if (gCurrLevelNum != goal(h.star).level) {
        end_run(FAILED, FAIL_LEFT);
    }
}

/* Lakitu Skip: the new file's intro from where Mario waits in the pipe (without Peach's letter and the
 * camera's flight over the grounds): the pipe rises, he jumps out, it sinks. 1 once he can move. */
static int intro(void) {
    u8 *m = mario(RUN_SLOT);
    park(PARK_SLOT);
    if (!h.intro) {
        h.intro = 1;
        set_mario_action(m, ACT_INTRO_CUTSCENE, INTRO_CUTSCENE_PEACH_LAKITU_SCENE);
        for (u32 axis = 0; axis < 3; axis++) {
            FIELD(f32, m, M_POS + 4 * axis) = intro_pos[axis];
        }
        FIELD(s16, m, M_FACE_ANGLE_YAW) = INTRO_YAW;
        u8 *obj = FIELD(u8 *, m, M_MARIO_OBJ);
        if (obj != 0) { /* hidden in the pipe until he jumps out, as the intro's first step does */
            FIELD(s16, obj, O_GFX_FLAGS) &= ~GRAPH_RENDER_ACTIVE;
        }
        isv_printf("horse: intro\n");
    }
    return FIELD(u32, m, M_ACTION) != ACT_INTRO_CUTSCENE;
}

/* The course has loaded: the run starts. */
static void arrive(void) {
    u8 *area = gCurrentArea;
    struct extra_star start = goal(h.star);
    if (sCurrPlayMode != PLAY_MODE_NORMAL || area == 0 || gCurrLevelNum != start.level) {
        return;
    }
    if (start.setup == SETUP_NEW_FILE && !intro()) {
        return;
    }
    area[AREA_DIALOG] = DIALOG_NONE; /* no course intro text */
    area[AREA_DIALOG + 1] = DIALOG_NONE;
    reset_players(); /* health carries over from level to level */
    park(PARK_SLOT);
    u8 *obj = FIELD(u8 *, mario(RUN_SLOT), M_MARIO_OBJ);
    if (obj != 0) { /* in case the game keeps Mario objects between levels */
        FIELD(s32, obj, O_INTANGIBLE_TIMER) = 0;
    }
    h.ticks = 0;
    h.last_counter = gAreaUpdateCounter;
    h.state = RUN;
}

/* Stick or D-pad: 1 up, 2 down, 3 left, 4 right, 0 none. */
static u8 direction(const OSContPad *pad) {
    if (pad->stick_y >= STICK_PUSH || (pad->button & U_JPAD)) {
        return 1;
    }
    if (pad->stick_y <= -STICK_PUSH || (pad->button & D_JPAD)) {
        return 2;
    }
    if (pad->stick_x <= -STICK_PUSH || (pad->button & L_JPAD)) {
        return 3;
    }
    if (pad->stick_x >= STICK_PUSH || (pad->button & R_JPAD)) {
        return 4;
    }
    return 0;
}

static u32 wrap_add(u32 value, s32 step, u32 count) { /* 1-based */
    return (value - 1 + count + step) % count + 1;
}

static int row_shown(u32 row) {
    return (row != ROW_STAR2 || (main_course() && h.star == STAR_100_COINS)) &&
           (row != ROW_ACT || main_course()) && (row != ROW_SETTING || course_setting() >= 0);
}

/* Left or right on a row of the pick screen. */
static void change(u32 row, s32 step) {
    switch (row) {
        case ROW_COURSE:
            h.course = wrap_add(h.course, step, COURSES);
            default_choices();
            break;
        case ROW_STAR:
            h.star = wrap_add(h.star, step, courses[h.course - 1].stars);
            default_choices();
            break;
        case ROW_STAR2: /* 0 (none), then stars 1-6 */
            h.star2 = (h.star2 + STAR_100_COINS + step) % STAR_100_COINS;
            break;
        case ROW_ACT:
            h.act = wrap_add(h.act, step, COURSE_STARS - 1);
            break;
        case ROW_SETTING: {
            u32 count = course_settings[course_setting()].count;
            h.setting = (h.setting + count + step) % count;
            break;
        }
    }
}

#ifdef LOCAL
/* The player whose input the mode is using, or -1. */
static s32 active_player(void) {
    switch (h.state) {
        case MENU:
            return h.menu_player;
        case PICK:
            return h.setter;
        case READY:
        case WARP:
        case RUN:
            return h.runner;
        default:
            return -1;
    }
}

static OSContPad merge(OSContPad a, OSContPad b) {
    OSContPad out = a;
    out.button = a.button | b.button;
    if (b.stick_x * b.stick_x + b.stick_y * b.stick_y > a.stick_x * a.stick_x + a.stick_y * a.stick_y) {
        out.stick_x = b.stick_x;
        out.stick_y = b.stick_y;
    }
    return out;
}
#endif

/* Text (display only). */

#define MAX_LINES 10
#define LINE_CHARS 22 /* 268 pixels: inside the part of the picture TVs show */
#define MESSAGE_TOP 62 /* up to 7 lines end above the letters; more start higher */
#define MESSAGE_LINES 7
#define LINE_HEIGHT 18 /* src/notice.c's */
/* The HUD's bottom row, where the camera status sits at the right (x 282, y 216): the run's time just
 * left of it, and both players' letters at the left. */
#define HUD_BOTTOM_Y 216
#define TIMER_RIGHT 278
#define LETTERS_X 16
#define LABEL_SPACING 18
#define LABEL_TIME 2
static char text[MAX_LINES][LINE_CHARS + 1];
static const char *lines[MAX_LINES];
static u32 line_count;
static char label_text[NOTICE_LABELS][LINE_CHARS + 1];
static u32 message_top;
/* Blank lines where modes_draw puts stars' names: the star's, and the one after the 100-coin star. */
#define STAR_NAMES 2
static struct {
    u8 line, star;
} star_names[STAR_NAMES];
static u32 star_name_count;
static char *put_end; /* the end of the line or label being written */

static const char *const names[2] = { "MARIO", "LUIGI" };
static const char *const spelled[2] = { "LUIGI", "MARIO" }; /* the letters each player collects */

/* A player's name: the one they play under online, else MARIO or LUIGI. */
static const char *player_name(u32 player) {
#ifdef NET
    const char *name = net_player_name(player);
    if (name[0] != 0) {
        return name;
    }
#endif
    return names[player];
}


static char *line(void) {
    if (line_count == MAX_LINES) {
        line_count--;
    }
    text[line_count][0] = 0;
    lines[line_count] = text[line_count];
    put_end = text[line_count] + LINE_CHARS;
    return text[line_count++];
}

/* Text at a spot of the HUD (src/notice.c's labels). */
static char *label(u32 slot, u32 x, u32 y, int right_aligned) {
    label_text[slot][0] = 0;
    put_end = label_text[slot] + LINE_CHARS;
    notice_label(slot, x, y, right_aligned, label_text[slot]);
    return label_text[slot];
}

static char *put(char *at, const char *s) {
    while (*s && at < put_end) {
        *at++ = *s++;
    }
    *at = 0;
    return at;
}

static char *put_number(char *at, u32 value, u32 digits) {
    char buffer[10];
    u32 n = 0;
    do {
        buffer[n++] = '0' + value % 10;
        value /= 10;
    } while (value != 0 || n < digits);
    char out[11];
    for (u32 i = 0; i < n; i++) {
        out[i] = buffer[n - 1 - i];
    }
    out[n] = 0;
    return put(at, out);
}

/* m'ss"hh, as Usamune's ROM shows times: hundredths from the 30 ticks a second. */
static char *put_time(char *at, u16 ticks) {
    at = put_number(at, ticks / 1800, 1);
    at = put(at, "'");
    at = put_number(at, ticks / 30 % 60, 2);
    at = put(at, "\"");
    return put_number(at, ticks % 30 * 100 / 30, 2);
}

/* A blank line for a star's name, which modes_draw writes in the game's font. */
static void put_star_name(u8 star) {
    if (star_name_count < STAR_NAMES) {
        star_names[star_name_count].line = line_count;
        star_names[star_name_count++].star = star;
    }
    line();
}

/* "STAR n", or "ROUTE". */
static char *put_star_label(char *at, u8 star) {
    return goal(star).index >= GOAL_DOOR ? put(at, "ROUTE") : put_number(put(at, "STAR "), star, 1);
}

/* The course's setting, if it has one. */
static char *put_setting(char *at) {
    s32 setting = course_setting();
    if (setting < 0) {
        return at;
    }
    at = put(at, course_settings[setting].name);
    at = put(at, ": ");
    return put(at, course_settings[setting].values[h.setting]);
}

/* The course and star and its name, the star after 100 coins and its name, the act if it isn't the
 * star's own, and the course's setting. */
static void put_choices(void) {
    put_star_label(put(put(line(), courses[h.course - 1].name), " "), h.star);
    put_star_name(h.star);
    if (h.star2 != 0) {
        put_number(put(line(), "THEN STAR "), h.star2, 1);
        put_star_name(h.star2);
    }
    if (h.act != star_act(h.star)) {
        put_number(put(line(), "LEVEL AS STAR "), h.act, 1);
    }
    if (course_setting() >= 0) {
        put_setting(line());
    }
}

/* A line for a row of the pick screen; the row being changed goes between < and >. */
static char *row_start(u32 row) {
    char *at = line();
    return h.row == row ? put(at, "< ") : at;
}

static void row_end(u32 row, char *at) {
    if (h.row == row) {
        put(at, " >");
    }
}

/* The pick screen's rows: every choice, the act and setting even when they're the usual ones. */
static void put_rows(void) {
    row_end(ROW_COURSE, put(put(row_start(ROW_COURSE), "COURSE "), courses[h.course - 1].name));
    row_end(ROW_STAR, put_star_label(row_start(ROW_STAR), h.star));
    put_star_name(h.star);
    if (row_shown(ROW_STAR2)) {
        char *at = put(row_start(ROW_STAR2), "THEN STAR");
        row_end(ROW_STAR2, h.star2 != 0 ? put_number(put(at, " "), h.star2, 1) : put(at, ": NONE"));
        if (h.star2 != 0) {
            put_star_name(h.star2);
        }
    }
    if (row_shown(ROW_ACT)) {
        row_end(ROW_ACT, put_number(put(row_start(ROW_ACT), "LEVEL AS STAR "), h.act, 1));
    }
    if (row_shown(ROW_SETTING)) {
        row_end(ROW_SETTING, put_setting(row_start(ROW_SETTING)));
    }
}


/* Both players' letters, at the bottom left: Mario's L-U-I-G-I above Luigi's M-A-R-I-O. */
static void put_letters(void) {
    for (u32 p = 0; p < 2; p++) {
        char *at = put(label(p, LETTERS_X, HUD_BOTTOM_Y - (1 - p) * LABEL_SPACING, 0), player_name(p));
        at = put(at, " ");
        for (u32 i = 0; i < LETTERS; i++) {
            char letter[2] = { i < h.letters[p] ? spelled[p][i] : '-', 0 };
            at = put(at, letter);
        }
    }
}

static void put_result(u32 player, u16 time) {
    char *at = put(line(), player_name(player));
    at = put(at, " ");
    if (time == FAILED) {
        put(at, "FAILED");
    } else {
        put_time(at, time);
    }
}

static void render(void) {
    line_count = 0;
    star_name_count = 0;
    for (u32 slot = 0; slot < NOTICE_LABELS; slot++) {
        notice_label(slot, 0, 0, 0, 0);
    }
    if (h.horse) {
        put_letters();
    }
    switch (h.state) {
        case OFF:
        case WARP:
            break;
        case MENU:
            put(line(), "QUIT HORSE?");
            put(line(), "A: QUIT   B: BACK");
            break;
        case VOTE:
            put(line(), "HORSE: WARM UP");
            put_choices();
            put(line(), "A: ACCEPT   B: VETO");
            for (u32 p = 0; p < 2; p++) {
                put(put(line(), player_name(p)),
                    h.vote[p] == VOTE_ACCEPT ? ": ACCEPT" : h.vote[p] == VOTE_VETO ? ": VETO" : ": ?");
            }
            break;
        case READY:
            put(put(line(), player_name(h.runner)), h.warmup ? "'S WARM-UP RUN" : "'S TURN");
            put_choices();
            if (!h.warmup && h.turn == 1) {
                put_time(put(line(), "TIME TO BEAT "), h.times[0]);
            }
            put(put(line(), player_name(h.runner)), ": PRESS A TO GO");
            break;
        case PICK:
            put(put(line(), player_name(h.setter)), " SETS THE STAR");
            put_rows();
            put(line(), "A: GO   L: QUIT");
            break;
        case RUN: /* the time to beat is on the ready check, not during the run */
            put_time(label(LABEL_TIME, TIMER_RIGHT, HUD_BOTTOM_Y, 1), h.ticks);
            break;
        case SHOW:
            switch (h.message) {
                case MSG_RESULT:
                    put_result(h.runner, h.times[h.turn]);
                    if (h.fail == FAIL_WRONG_STAR || h.fail == FAIL_LEFT) {
                        put(line(), h.fail == FAIL_WRONG_STAR ? "WRONG STAR" : "LEFT THE COURSE");
                    } else if (h.fail == FAIL_ORDER) {
                        put(line(), "STAR BEFORE 100 COINS");
                    }
                    break;
                case MSG_FIRST_SETTER:
                    put_result(0, h.times[0]);
                    put_result(1, h.times[1]);
                    if (h.coin_toss) {
                        put(line(), "COIN TOSS");
                    }
                    put(put(line(), player_name(h.setter)), " SETS FIRST");
                    break;
                case MSG_ROUND: {
                    u32 other = h.outcome == OUT_BEAT || h.outcome == OUT_MISS ? h.setter : 1 - h.setter;
                    if (h.outcome == OUT_MISS) {
                        put(put(line(), player_name(1 - h.setter)), " MISSED");
                    } else if (h.outcome == OUT_LETTER) {
                        put(put(line(), player_name(other)), " GETS A LETTER");
                    } else if (h.outcome == OUT_TIE) {
                        put(line(), "A TIE: NO LETTER");
                    } else {
                        put(put(line(), player_name(h.setter)), " WAS FASTER");
                    }
                    put(put(line(), player_name(h.setter)), " SETS NEXT");
                    break;
                }
                case MSG_WIN:
                    put(put(line(), player_name(h.letters[0] == LETTERS)), " WINS!");
                    break;
            }
            put(line(), "A: CONTINUE");
            break;
    }
    message_top = MESSAGE_TOP - (line_count > MESSAGE_LINES ? (line_count - MESSAGE_LINES) * LINE_HEIGHT : 0);
    notice_lines(lines, line_count, message_top);
}

void modes_pass(OSContPad pads[2]) {
    OSContPad none = { 0 };
#ifdef LOCAL
    /* One console: either controller plays the player whose turn it is, so one person can try it. */
    s32 active = active_player();
    if (active >= 0) {
        pads[active] = merge(pads[0], pads[1]);
        pads[1 - active] = none;
    }
#endif
#ifdef MODES_TEST_CHOICES
    test_pick(pads);
#endif
    u16 pressed[2];
    u8 moved[2];
    for (u32 p = 0; p < 2; p++) {
        u32 pad = (u32)pads[p].button << 16 | (u8)pads[p].stick_x << 8 | (u8)pads[p].stick_y;
        h.inputs = (h.inputs ^ pad) * 0x01000193; /* FNV-1a */
        pressed[p] = pads[p].button & ~h.last_buttons[p];
        h.last_buttons[p] = pads[p].button;
        u8 dir = direction(&pads[p]);
        moved[p] = dir != h.last_dir[p] ? dir : 0;
        h.last_dir[p] = dir;
    }

    if (h.chosen && horse_button != 0 &&
        FIELD(s32, horse_button, O_MENU_BUTTON_STATE) == MENU_BUTTON_STATE_FULLSCREEN) {
        choose_horse();
    }
    if (h.horse || h.pending) {
        gSaveFileModified = 0; /* HORSE's save must never reach the cartridge */
    }

    switch (h.state) {
        case OFF:
            /* The file select level ends (its area goes), then the game's first level loads. */
            if (h.pending == 1 && gCurrentArea == 0) {
                h.pending = 2;
            } else if (h.pending == 2 && gCurrentArea != 0 && sCurrPlayMode == PLAY_MODE_NORMAL &&
                       FIELD(u32, mario(0), M_ACTION) != 0) {
                h.pending = 0;
                start_horse();
            }
            break;
        case MENU: {
            u32 p = h.menu_player;
            if (pressed[p] & A_BUTTON) {
                end_horse();
            } else if (pressed[p] & (B_BUTTON | L_TRIG)) {
                enter(PICK);
            }
            break;
        }
        case SHOW:
            if (++h.shown >= INPUT_AFTER && ((pressed[0] | pressed[1]) & A_BUTTON)) {
                switch (h.then) {
                    case THEN_JUDGE:
                        judge();
                        break;
                    case THEN_PICK:
                        pick();
                        break;
                    case THEN_QUIT:
                        end_horse();
                        break;
                }
            }
            break;
        case VOTE:
            if (++h.shown < INPUT_AFTER) {
                break;
            }
            for (u32 c = 0; c < 2; c++) {
                s32 p = answering(c, h.vote);
                if (p >= 0 && (pressed[c] & (A_BUTTON | B_BUTTON))) {
                    h.vote[p] = pressed[c] & A_BUTTON ? VOTE_ACCEPT : VOTE_VETO;
                }
            }
            if (h.vote[0] == VOTE_ACCEPT || h.vote[1] == VOTE_ACCEPT) {
                isv_printf("horse: warm-up accepted\n");
                get_ready(0);
            } else if (h.vote[0] == VOTE_VETO && h.vote[1] == VOTE_VETO) {
                random_star();
                isv_printf("horse: vetoed, now course %u star %u\n", h.course, h.star);
                enter(VOTE);
            }
            break;
        case READY: /* only the runner: the other player has nothing to get ready for */
            if (++h.shown >= INPUT_AFTER && (pressed[h.runner] & A_BUTTON)) {
                start_run();
            }
            break;
        case PICK: {
            u32 p = h.setter;
            if (moved[p] == 1 || moved[p] == 2) {
                do {
                    h.row = (h.row + ROWS + (moved[p] == 1 ? -1 : 1)) % ROWS;
                } while (!row_shown(h.row));
            } else if (moved[p] == 3 || moved[p] == 4) {
                change(h.row, moved[p] == 3 ? -1 : 1);
            } else if (pressed[p] & A_BUTTON) {
                get_ready(h.setter);
            } else if (pressed[p] & L_TRIG) {
                h.state = MENU;
                h.menu_player = p;
            }
            break;
        }
        case WARP:
            arrive();
            break;
        case RUN:
            run();
            break;
    }

    /* What the game sees: nothing while a menu or message is up, and during a run the runner's input as
     * player 1's. */
    if (h.state == MENU || h.state == SHOW || h.state == PICK) {
        pads[0] = pads[1] = none;
    } else if (h.state == WARP || h.state == RUN) {
        pads[RUN_SLOT] = pads[h.runner]; /* the runner's controller plays player 1 */
        pads[PARK_SLOT] = none;
    }
    render();
}

/* The star's name as the game's pause menu shows it: from its own table, in its white text font. */
#define ACT_NAME_TABLE 0x02011898u /* segment 2: the act names, 6 per course */
#define DL_IA_TEXT_BEGIN 0x02011C28u
#define DL_IA_TEXT_END 0x02011CB0u
#define G_DL 0x06000000u
#define G_SETENVCOLOR 0xFB000000u
#define TEXT_CENTER_X 160
#define TEXT_SCALE 10.0f
#define TEXT_GLYPH_HEIGHT 16
#define SCREEN_HEIGHT 240
/* "100 COINS" in the game's text encoding (0-9, A-Z from 0x0A, space 0x9E, 0xFF ends it). */
static const u8 hundred_coins[] = { 0x01, 0x00, 0x00, 0x9E, 0x0C, 0x18, 0x12, 0x17, 0x1C, 0xFF };
#define TEXT_SPACE 0x9E
#define TEXT_END 0xFF
static u8 extra_names[STAR_NAMES][24];

/* A star's name in the game's text encoding, in name slot `slot`: outside the main courses, ours
 * (src/courses.c: digits, A-Z and spaces). */
static const u8 *star_name(u8 star, u32 slot) {
    const struct course *course = &courses[h.course - 1];
    if (course->extra != 0) {
        const char *s = course->extra[star - 1].name;
        u8 *out = extra_names[slot];
        u32 i = 0;
        for (; s[i] != 0 && i < sizeof(extra_names[0]) - 1; i++) {
            out[i] = s[i] >= 'A' ? s[i] - 'A' + 10 : s[i] >= '0' ? s[i] - '0' : TEXT_SPACE;
        }
        out[i] = TEXT_END;
        return out;
    }
    if (star == STAR_100_COINS) {
        return hundred_coins;
    }
    u32 *table = segmented_to_virtual(ACT_NAME_TABLE);
    return segmented_to_virtual(table[(h.course - 1) * (COURSE_STARS - 1) + star - 1]);
}

void modes_draw(void) {
    const u8 *name[STAR_NAMES];
    s16 x[STAR_NAMES];
    s16 left = TEXT_CENTER_X;
    for (u32 i = 0; i < star_name_count; i++) {
        name[i] = star_name(star_names[i].star, i);
        x[i] = get_str_x_pos_from_center(TEXT_CENTER_X, name[i], TEXT_SCALE);
        left = x[i] < left ? x[i] : left;
    }
    notice_backdrop(2 * (TEXT_CENTER_X - left));
    if (star_name_count == 0) {
        return;
    }
    create_dl_ortho_matrix();
    u32 *dl = gDisplayListHead;
    dl[0] = G_DL, dl[1] = DL_IA_TEXT_BEGIN;
    dl[2] = G_SETENVCOLOR, dl[3] = 0xFFFFFFFF; /* white */
    gDisplayListHead = dl + 4;
    /* print_generic_string's y is the glyphs' bottom, from the bottom of the screen. */
    for (u32 i = 0; i < star_name_count; i++) {
        u32 top = message_top + star_names[i].line * LINE_HEIGHT;
        print_generic_string(x[i], SCREEN_HEIGHT - TEXT_GLYPH_HEIGHT - top, name[i]);
    }
    dl = gDisplayListHead;
    dl[0] = G_DL, dl[1] = DL_IA_TEXT_END;
    gDisplayListHead = dl + 2;
}

u32 modes_view_player(u32 local) {
    return h.horse && h.watch != 0xFF ? h.watch : local;
}

/* In WARP and RUN, modes_pass uses only the runner's pad. */
s32 modes_solo_player(void) {
    return h.horse && (h.state == WARP || h.state == RUN) ? h.runner : -1;
}

int modes_horse(void) {
    return h.horse;
}

const void *modes_state(u32 *bytes) {
    *bytes = sizeof(h) & ~3u;
    return &h;
}
#endif
