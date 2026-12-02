/* Game modes. Kaze's game is semi-cooperative: both players play the same level at once. HORSE takes
 * turns at stars instead, with the rules of the basketball game and the time as the shot:
 *
 * - A warm-up first: a random star, which either player can accept (A) or veto (B); if both veto,
 *   another. Player 1 runs it first, then player 2; the faster sets the first star (a coin toss if
 *   neither finished or it's a tie). No letters.
 * - Each round the setter picks a star and runs it; the other player then runs it to match that time.
 * - The setter dies or fails: no letter, the other player sets next.
 * - The other player is slower, dies or fails: they get a letter, the setter keeps setting.
 * - The other player ties (to the tick): no letter, the setter keeps setting.
 * - The other player is faster: no letter, and they set next.
 * - Five letters lose: Mario collects L-U-I-G-I, Luigi M-A-R-I-O.
 *
 * A run starts when the course has loaded and ends when the runner grabs a star (the chosen one, or the
 * run fails) or turns into Kaze's death bubble (dying, or Exit Course from the pause menu). Its time is
 * the number of logic ticks in between (30 a second), so both consoles time it alike. Each run starts
 * from HORSE's save (below) and, within a round, the same random seed. The
 * waiting player is taken out of the level (parked: no action, invisible, intangible, far above) and
 * watches the runner's camera.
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
static const u32 star_actions[] = { 0x1302, 0x1303, 0x1307, 0x1904, 0x1909 };

#define COURSE_ENTRY_NODE 0x0A /* every course's painting entry, in area 1 */
#define WARP_SPECIAL_TITLE -2  /* the level script's Mario head title screen */
#define PARK_Y 20000.0f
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

enum fail { FAIL_NONE, FAIL_DIED, FAIL_WRONG_STAR, FAIL_LEFT };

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
 * letters each, so the schedule goes through every rule and ends with Luigi winning. */
#define O_ACTIVE_FLAGS 0x74
#define O_INTERACT_TYPE 0x130
#define INTERACT_STAR_OR_KEY 0x1000
#define M_POS 0x3C
static const struct {
    u16 tick;
    u8 what;
} test_runs[] = {
    { 90, 3 }, { 60, 3 }, /* warm-up: Luigi is faster and sets first */
    { 60, 3 }, { 90, 3 }, /* Mario is slower: a letter */
    { 30, 0 },            /* Luigi dies: he missed, Mario sets */
    { 60, 3 }, { 30, 6 }, /* Luigi grabs the wrong star: a letter */
    { 60, 3 }, { 60, 3 }, /* a tie: no letter, Mario keeps setting */
    { 90, 3 }, { 30, 3 }, /* Luigi is faster: no letter, Luigi sets */
    { 60, 3 }, { 30, 0 }, /* Mario dies: his fifth letter, Luigi wins */
};
static u32 test_run;

static void test_act(u8 *m) {
    if (test_run == 0 || test_run > sizeof(test_runs) / sizeof(test_runs[0]) ||
        h.ticks != test_runs[test_run - 1].tick) {
        return;
    }
    u8 what = test_runs[test_run - 1].what;
    if (what == 0) {
        FIELD(s16, m, M_HEALTH) = 0xFF;
        return;
    }
    for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
        u8 *obj = gObjectPool + i * OBJECT_SIZE;
        if ((FIELD(s16, obj, O_ACTIVE_FLAGS) & 1) && FIELD(u32, obj, O_INTERACT_TYPE) == INTERACT_STAR_OR_KEY &&
            ((FIELD(u32, obj, O_BHV_PARAMS) >> 24) & 0x1F) == (u32)what - 1) {
            for (u32 axis = 0; axis < 3; axis++) {
                FIELD(f32, m, M_POS + 4 * axis) = FIELD(f32, obj, O_POS_X + 4 * axis);
            }
            return;
        }
    }
    isv_printf("horse test: no star %u\n", what);
}
#endif

/* The game's state stops until the next warp. */
static void freeze(void) {
    gPlayModeCountdown = -1;
    gPlayModeCallback = 0;
    set_play_mode(PLAY_MODE_CHANGE_AREA);
}

static void warp(s16 level, s16 node) {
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
    initiate_warp(level, 1, node, 0);
    /* Also into the course already loaded (a round's second run): a full reload, Mario objects too. */
    sWarpDest[0] = WARP_TYPE_CHANGE_LEVEL;
    set_play_mode(PLAY_MODE_CHANGE_LEVEL);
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

/* A random star for the warm-up, other than the one shown (not a 100-coin star). */
static void random_star(void) {
    u8 course = h.course, star = h.star;
    do {
        h.course = 1 + random(COURSES);
        h.star = 1 + random(COURSE_STARS - 1);
    } while (h.course == course && h.star == star);
#ifdef MODES_TEST
    h.course = 2;
    h.star = 3;
#endif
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
    gCurrActNum = h.star < COURSE_STARS ? h.star : 1; /* the 100-coin star in act 1 */
    sWarpCheckpointActive = 1;                         /* no act select */
    warp(course_levels[h.course - 1], COURSE_ENTRY_NODE);
    h.times[h.turn] = FAILED;
    h.fail = FAIL_NONE;
    h.watch = h.runner;
    h.state = WARP;
#ifdef MODES_TEST
    test_run++;
#endif
    isv_printf("horse: run %u by player %u, course %u star %u\n", h.turn, h.runner + 1, h.course, h.star);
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
    u8 *file = gSaveBuffer + (HORSE_FILE - 1) * 2 * SAVE_FILE_SIZE;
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
    u8 *m = mario(h.runner);
    u16 counter = gAreaUpdateCounter;
    u32 ticks = h.ticks + (u16)(counter - h.last_counter);
    h.ticks = ticks < FAILED ? ticks : FAILED - 1;
    h.last_counter = counter;
    park(1 - h.runner);
#ifdef MODES_TEST
    test_act(m);
#endif

    u32 action = FIELD(u32, m, M_ACTION);
    if (is_star_action(action)) {
        u8 *star = FIELD(u8 *, m, M_INTERACT_OBJ);
        u32 index = star != 0 ? (FIELD(u32, star, O_BHV_PARAMS) >> 24) & 0x1F : 0xFF;
        if (index == (u32)h.star - 1) {
            end_run(h.ticks, FAIL_NONE);
        } else {
            end_run(FAILED, FAIL_WRONG_STAR);
        }
    } else if (action == ACT_BUBBLE) {
        end_run(FAILED, FAIL_DIED);
    } else if (gCurrLevelNum != course_levels[h.course - 1]) {
        end_run(FAILED, FAIL_LEFT);
    }
}

/* The course has loaded: the run starts. */
static void arrive(void) {
    u8 *area = gCurrentArea;
    if (sCurrPlayMode != PLAY_MODE_NORMAL || area == 0 || gCurrLevelNum != course_levels[h.course - 1]) {
        return;
    }
    area[AREA_DIALOG] = DIALOG_NONE; /* no course intro text */
    area[AREA_DIALOG + 1] = DIALOG_NONE;
    reset_players(); /* health carries over from level to level */
    park(1 - h.runner);
    u8 *obj = FIELD(u8 *, mario(h.runner), M_MARIO_OBJ);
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

#define MAX_LINES 8
#define LINE_CHARS 22 /* 268 pixels: inside the part of the picture TVs show */
#define MESSAGE_TOP 62 /* up to 7 lines end above the letters */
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
static s32 star_line = -1; /* the blank line where modes_draw puts the star's name, or -1 */
static char *put_end; /* the end of the line or label being written */

static const char *const names[2] = { "MARIO", "LUIGI" };
static const char *const spelled[2] = { "LUIGI", "MARIO" }; /* the letters each player collects */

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

/* The course and star, then a blank line for the star's name (modes_draw). */
static void put_star(void) {
    char *at = put(line(), course_names[h.course - 1]);
    at = put(at, " STAR ");
    put_number(at, h.star, 1);
    star_line = line_count;
    line();
}

/* A player's name by their letters: the one they play under online, else MARIO or LUIGI. */
static const char *player_name(u32 player) {
#ifdef NET
    const char *name = net_player_name(player);
    if (name[0] != 0) {
        return name;
    }
#endif
    return names[player];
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
    char *at = put(line(), names[player]);
    at = put(at, " ");
    if (time == FAILED) {
        put(at, "FAILED");
    } else {
        put_time(at, time);
    }
}

static void render(void) {
    line_count = 0;
    star_line = -1;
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
            put_star();
            put(line(), "A: ACCEPT   B: VETO");
            for (u32 p = 0; p < 2; p++) {
                put(put(line(), names[p]),
                    h.vote[p] == VOTE_ACCEPT ? ": ACCEPT" : h.vote[p] == VOTE_VETO ? ": VETO" : ": ?");
            }
            break;
        case READY:
            put(put(line(), names[h.runner]), h.warmup ? "'S WARM-UP RUN" : "'S TURN");
            put_star();
            if (!h.warmup && h.turn == 1) {
                put_time(put(line(), "TIME TO BEAT "), h.times[0]);
            }
            put(put(line(), names[h.runner]), ": PRESS A TO GO");
            break;
        case PICK:
            put(put(line(), names[h.setter]), " SETS THE STAR");
            put_star();
            put(line(), "STICK: CHOOSE   A: GO");
            put(line(), "L: QUIT");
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
                    }
                    break;
                case MSG_FIRST_SETTER:
                    put_result(0, h.times[0]);
                    put_result(1, h.times[1]);
                    if (h.coin_toss) {
                        put(line(), "COIN TOSS");
                    }
                    put(put(line(), names[h.setter]), " SETS FIRST");
                    break;
                case MSG_ROUND: {
                    u32 other = h.outcome == OUT_BEAT || h.outcome == OUT_MISS ? h.setter : 1 - h.setter;
                    if (h.outcome == OUT_MISS) {
                        put(put(line(), names[1 - h.setter]), " MISSED");
                    } else if (h.outcome == OUT_LETTER) {
                        put(put(line(), names[other]), " GETS A LETTER");
                    } else if (h.outcome == OUT_TIE) {
                        put(line(), "A TIE: NO LETTER");
                    } else {
                        put(put(line(), names[h.setter]), " WAS FASTER");
                    }
                    put(put(line(), names[h.setter]), " SETS NEXT");
                    break;
                }
                case MSG_WIN:
                    put(put(line(), names[h.letters[0] == LETTERS]), " WINS!");
                    break;
            }
            put(line(), "A: CONTINUE");
            break;
    }
    notice_lines(lines, line_count, MESSAGE_TOP);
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
                h.course = wrap_add(h.course, moved[p] == 1 ? -1 : 1, COURSES);
            } else if (moved[p] == 3 || moved[p] == 4) {
                h.star = wrap_add(h.star, moved[p] == 3 ? -1 : 1, COURSE_STARS);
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

    /* What the game sees: nothing while a menu or message is up, and only the runner during a run. */
    if (h.state == MENU || h.state == SHOW || h.state == PICK) {
        pads[0] = pads[1] = none;
    } else if (h.state == WARP || h.state == RUN) {
        pads[1 - h.runner] = none;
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

static const u8 *star_name(void) {
    if (h.star == COURSE_STARS) {
        return hundred_coins;
    }
    u32 *table = segmented_to_virtual(ACT_NAME_TABLE);
    return segmented_to_virtual(table[(h.course - 1) * (COURSE_STARS - 1) + h.star - 1]);
}

void modes_draw(void) {
    const u8 *name = star_line >= 0 ? star_name() : 0;
    s16 x = name != 0 ? get_str_x_pos_from_center(TEXT_CENTER_X, name, TEXT_SCALE) : TEXT_CENTER_X;
    notice_backdrop(2 * (TEXT_CENTER_X - x));
    if (name == 0) {
        return;
    }
    create_dl_ortho_matrix();
    u32 *dl = gDisplayListHead;
    dl[0] = G_DL, dl[1] = DL_IA_TEXT_BEGIN;
    dl[2] = G_SETENVCOLOR, dl[3] = 0xFFFFFFFF; /* white */
    gDisplayListHead = dl + 4;
    /* print_generic_string's y is the glyphs' bottom, from the bottom of the screen. */
    print_generic_string(x, SCREEN_HEIGHT - TEXT_GLYPH_HEIGHT - (MESSAGE_TOP + star_line * 18), name);
    dl = gDisplayListHead;
    dl[0] = G_DL, dl[1] = DL_IA_TEXT_END;
    gDisplayListHead = dl + 2;
}

u32 modes_view_player(u32 local) {
    return h.horse && h.watch != 0xFF ? h.watch : local;
}

const void *modes_state(u32 *bytes) {
    *bytes = sizeof(h) & ~3u;
    return &h;
}
#endif
