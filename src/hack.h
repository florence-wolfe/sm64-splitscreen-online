/* Types and functions from Kaze Emanuar's SM64 Splitscreen Multiplayer. Layouts match the SM64 decomp
 * (n64decomp/sm64) and were confirmed against the hack's code; addresses live in hack.ld. */
#pragma once

typedef unsigned char u8;
typedef signed char s8;
typedef unsigned short u16;
typedef signed short s16;
typedef unsigned int u32;
typedef signed int s32;
typedef unsigned long long u64;
typedef float f32;

/* libultra's raw controller data, one per port. */
typedef struct {
    u16 button;
    s8 stick_x;
    s8 stick_y;
    u8 errnum; /* libultra calls this errno */
} OSContPad;

/* The game's per-player controller state, filled from controllerData every frame. */
struct Controller {
    s16 rawStickX;
    s16 rawStickY;
    f32 stickX;
    f32 stickY;
    f32 stickMag;
    u16 buttonDown;
    u16 buttonPressed;
    void *statusData;
    OSContPad *controllerData;
};

/* The hack's code indexes these with stride 6 and 0x1C and reads controllerData at +0x18. */
_Static_assert(sizeof(OSContPad) == 6, "OSContPad layout");
_Static_assert(sizeof(struct Controller) == 0x1C, "Controller layout");
_Static_assert(__builtin_offsetof(struct Controller, controllerData) == 0x18, "Controller layout");

/* Player 1 and player 2. */
extern struct Controller gControllers[2];

/* Incremented once per object update (area_update_objects, 0x8017C6A0). */
extern u16 gAreaUpdateCounter;
/* Incremented at the end of display_and_vsync. */
extern u32 gGlobalTimer;
/* Which half the next render_game draws: 0 = player 1 (top), 1 = player 2 (bottom). render_game
 * flips it after drawing. */
extern u8 gSplitscreenView;
/* Nonzero makes the next init_rcp clear and clip the whole screen instead of one half, and makes
 * display_and_vsync swap buffers every pass. render_game sets it each frame (true during some player 1
 * cutscene actions); only display code reads it. */
extern u32 gFullScreenFrame;
extern void *gCurrentArea;
/* Set together by 0x80156828(countdown, callback); the per-pass update at 0x80156840 calls the
 * callback unless it is -1, in which case it updates the camera of the view being drawn. */
extern u32 gPlayModeCallback;
extern s16 gPlayModeCountdown;
/* MarioState is 0xE8 bytes in this hack; only the action word at +0xC is read here. */
extern u8 gMarioStates[];

/* Incremented by the vblank handler (0x801514BC) on every video frame. */
extern u32 gNumVblanks;
/* Receives a message on every video frame; display_and_vsync waits on it. Opaque here. */
extern u8 gGameVblankQueue[];
extern void *gMainReceivedMesg;
/* Receives a message when a frame's graphics task is done; display_and_vsync waits on it for the last
 * pass's at the start of each pass. An OSMesgQueue: its message count is the s32 at +8. */
extern u8 gGfxVblankQueue[];
/* The three framebuffers (physical addresses), which one the frame being drawn goes into, and the one
 * before it, which display_and_vsync shows at the end of the pass. */
extern u32 gPhysicalFrameBuffers[3];
extern u16 sRenderingFramebuffer;
extern u16 sRenderedFramebuffer;
/* Goddard's (the title screen's Mario head), which display_and_vsync calls and clears once a frame. */
extern void (*gGoddardVblankCallback)(void);

/* play_mode_normal (0x801563B0) runs one logic tick per PLAY_TICK of osGetTime counts accumulated
 * since the last call: 1/30 s at 46.875 MHz. A tick needs more than PLAY_TICK in the accumulator. */
#define PLAY_TICK 0x17D878u
extern u64 gPlayTimeLast;
extern u64 gPlayTimeAccumulator;

extern u16 gRandomSeed16;

/* Kaze's objects are vanilla's 0x260 bytes plus a second cameraToObject at 0x260. */
#define OBJECT_POOL_CAPACITY 240
#define OBJECT_SIZE 0x26C
extern u8 gObjectPool[];

/* Each player has a camera: gCurrentArea + 0x40 for player 1, + 0x3C for player 2. update_camera reads
 * the player through sMarioCamState, which points into gPlayerCameraState (vanilla's 0x24-byte
 * PlayerCameraState, one per player). */
#define AREA_CAMERA 0x24 /* the camera the scene is drawn with */
#define AREA_CAMERA_P1 0x40
#define AREA_CAMERA_P2 0x3C
#define PLAYER_CAMERA_STATE_SIZE 0x24
extern u8 *sMarioCamState;
extern u8 gPlayerCameraState[];
void update_camera(void *camera);

void osContGetReadData(OSContPad *pads);
#define OS_MESG_NOBLOCK 0
#define OS_MESG_BLOCK 1
int osRecvMesg(void *queue, void *msg, int flags);
/* Runs one pass of level script commands, then init_rcp, render_game and the end of the display list. */
void *level_script_execute(void *cmd);
void render_game(void);
/* Submits the frame's display list and waits on the previous frame and vblank. */
void display_and_vsync(void);

/* Levels, warps and the save (docs/hack-notes.md, "Levels, warps, stars and deaths"). */
#define PLAY_MODE_NORMAL 0
#define PLAY_MODE_CHANGE_AREA 3
#define PLAY_MODE_CHANGE_LEVEL 4
extern s16 sCurrPlayMode;
void set_play_mode(s16 mode);
/* Sets sWarpDest. With PLAY_MODE_CHANGE_LEVEL set at once, the level changes on the next update. */
void initiate_warp(s16 level, s16 area, s16 node, s32 arg);
/* u8 type, level, area, node; u32 arg. A warp into the level being played is typed "same area" (3) or
 * "change area" (2), which reloads the level without spawning the Mario objects again
 * (init_mario_after_warp only spawns them for "change level"). */
#define WARP_TYPE_CHANGE_LEVEL 1
extern u8 sWarpDest[8];
extern s16 gCurrLevelNum;
extern s16 gCurrActNum;
/* Set before a level change, lvl_set_current_level skips the act select. */
extern u8 sWarpCheckpointActive;
/* Read when a course's objects load, as the castle's paintings leave them: TTC's speed (0 slow, 1 fast,
 * 2 random, 3 stopped) and the height Mario entered WDW's painting at, which sets its water. */
extern s16 gTTCSpeedSetting;
extern f32 gPaintingMarioYEntry;
/* Set while the save has never been in the castle: the castle grounds' bridge Lakitu then appears. */
extern s8 gNeverEnteredCastle;
extern s16 sDelayedWarpOp;
u16 random_u16(void);
/* Vanilla's layout: 4 files of 2 copies of 0x38 bytes, then the menu data. */
#define SAVE_BUFFER_SIZE 0x200
extern u8 gSaveBuffer[SAVE_BUFFER_SIZE];
extern u8 gSaveFileModified;
