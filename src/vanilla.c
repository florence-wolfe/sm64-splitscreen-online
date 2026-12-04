/* Vanilla SM64's versions of functions Kaze changed in ways two players don't need (NET=1 and LOCAL=1
 * builds, tools/patch_rom.py --vanilla-gameplay). Each is the decomp's code; Kaze's function's start
 * becomes a jump here (same arguments, same caller). The changes themselves are in docs/hack-notes.md. */
#include "hack.h"

struct WallCollisionData {
    f32 x, y, z;
    f32 offsetY;
    f32 radius;
    s16 unused;
    s16 numWalls;
    void *walls[4];
};

s32 find_wall_collisions(struct WallCollisionData *colData);

/* Kaze's returns the wall that most faces the current object's move angle; vanilla returns the last
 * wall found, which is the wall Mario's corner wall kicks, bonks and ledge grabs use. */
void *vanilla_resolve_and_return_wall_collisions(f32 *pos, f32 offset, f32 radius) {
    struct WallCollisionData collisionData;
    void *wall = 0;

    collisionData.x = pos[0];
    collisionData.y = pos[1];
    collisionData.z = pos[2];
    collisionData.radius = radius;
    collisionData.offsetY = offset;

    if (find_wall_collisions(&collisionData)) {
        wall = collisionData.walls[collisionData.numWalls - 1];
    }

    pos[0] = collisionData.x;
    pos[1] = collisionData.y;
    pos[2] = collisionData.z;
    return wall;
}

/* NPC dialogs. Kaze stubbed all four functions (ready, "speaking", and both object dialogs answering
 * YES at once), so NPCs skipped their text: the bridge Lakitu never came, Koopa the Quick raced at once,
 * the cannon Bob-omb opened the cannon at once, and Mario kept hold of the baby penguin. These are the
 * decomp's, for two players: an NPC talks with the player reading its dialog (usedObj is the NPC), or
 * else the player it targets (gMarioObject, the nearer one). Vanilla stops time for everyone; here only
 * that player stops, in ACT_READING_NPC_DIALOG (intangible), and the other plays on. */
#define FIELD(type, base, offset) (*(type *)((u8 *)(base) + (offset)))
#define MARIO_STATE_SIZE 0xE8
#define M_ACTION 0x0C
#define M_ACTION_STATE 0x18
#define M_USED_OBJ 0x80
#define M_MARIO_OBJ 0x88
#define M_HEALTH 0xAE
#define O_MARIO_STATE 0x218 /* Kaze's: a Mario object's MarioState */
#define O_DIALOG_RESPONSE 0x90
#define O_DIALOG_STATE 0x92
#define O_BHV_PARAMS_2ND_BYTE 0x144

#define ACT_READING_NPC_DIALOG 0x20001306
#define ACT_WAITING_FOR_DIALOG 0x0000130A
#define ACT_FIRST_PERSON 0x0C000227
#define ACT_GROUP_MASK 0x000001C0
#define ACT_GROUP_STATIONARY 0x00000000
#define ACT_GROUP_MOVING 0x00000040
#define ACT_FLAG_RIDING_SHELL (1 << 16)
#define ACT_FLAG_INVULNERABLE (1 << 17)

#define MARIO_DIALOG_STOP 0
#define MARIO_DIALOG_STATUS_NONE 0
#define MARIO_DIALOG_STATUS_START 1
#define MARIO_DIALOG_STATUS_SPEAK 2

#define DIALOG_STATUS_ENABLE_TIME_STOP 0
#define DIALOG_STATUS_INTERRUPT 1
#define DIALOG_STATUS_START_DIALOG 2
#define DIALOG_STATUS_STOP_DIALOG 3
#define DIALOG_STATUS_DISABLE_TIME_STOP 4
#define DIALOG_FLAG_TURN_TO_MARIO (1 << 0)
#define DIALOG_FLAG_TEXT_DEFAULT (1 << 1)
#define DIALOG_FLAG_TEXT_RESPONSE (1 << 2)
#define DIALOG_FLAG_TIME_STOP_ENABLED (1 << 4)
#define DIALOG_RESPONSE_NONE 0
#define DIALOG_RESPONSE_YES 1
#define DIALOG_RESPONSE_NOT_DEFINED 3
#define DIALOG_NONE -1
#define DIALOG_001 1
#define DIALOG_010 10
#define DIALOG_BOX_TICK 10 /* cutscene_dialog_create_dialog_box's cutscene_event */
#define CUTSCENE_CAP_SWITCH_PRESS 161
#define CUTSCENE_RACE_DIALOG 163

extern u8 gMarioStates[];
extern u8 *gMarioObject;
extern u8 *gCurrentObject;
extern s32 gDialogResponse;
extern s16 gCurrSaveFileNum;
extern u16 gAreaUpdateCounter;

u32 set_mario_action(u8 *m, u32 action, u32 actionArg);
void create_dialog_box(s16 dialog);
void create_dialog_box_with_response(s16 dialog);
s16 get_dialog_id(void);
void save_file_do_save(s32 fileIndex);
s32 cur_obj_rotate_yaw_toward(s16 target, s16 increment);
s16 obj_angle_to_object(u8 *obj1, u8 *obj2);

/* The player reading this NPC's dialog, if one is. */
static u8 *reader(u8 *npc) {
    for (u32 p = 0; p < 2; p++) {
        u8 *m = gMarioStates + p * MARIO_STATE_SIZE;
        if (FIELD(u32, m, M_ACTION) == ACT_READING_NPC_DIALOG && FIELD(u8 *, m, M_USED_OBJ) == npc) {
            return m;
        }
    }
    return 0;
}

/* Who the current object talks with: its reader, else a player who pressed B at it (check_npc_talk:
 * waiting, with the NPC as usedObj), else the player it targets. */
static u8 *talker(void) {
    u8 *m = reader(gCurrentObject);
    if (m != 0) {
        return m;
    }
    for (u32 p = 0; p < 2; p++) {
        m = gMarioStates + p * MARIO_STATE_SIZE;
        if (FIELD(u32, m, M_ACTION) == ACT_WAITING_FOR_DIALOG && FIELD(u8 *, m, M_USED_OBJ) == gCurrentObject) {
            return m;
        }
    }
    return gMarioObject != 0 ? FIELD(u8 *, gMarioObject, O_MARIO_STATE) : gMarioStates;
}

/* Kaze's callers pass the player (cur_obj_can_mario_activate_textbox); vanilla's took none. */
s32 vanilla_mario_ready_to_speak(u8 *m) {
    u32 action = FIELD(u32, m, M_ACTION);
    u32 actionGroup = action & ACT_GROUP_MASK;
    return (action == ACT_WAITING_FOR_DIALOG || actionGroup == ACT_GROUP_STATIONARY ||
            actionGroup == ACT_GROUP_MOVING) &&
           !(action & (ACT_FLAG_RIDING_SHELL | ACT_FLAG_INVULNERABLE)) && action != ACT_FIRST_PERSON;
}

s32 vanilla_set_mario_npc_dialog(s32 actionArg) {
    u8 *m = talker();
    s32 dialogState = MARIO_DIALOG_STATUS_NONE;

    if (FIELD(u32, m, M_ACTION) == ACT_READING_NPC_DIALOG) {
        if (FIELD(u8 *, m, M_USED_OBJ) != gCurrentObject) {
            return MARIO_DIALOG_STATUS_NONE; /* reading another NPC (time doesn't stop for them) */
        }
        if (FIELD(u16, m, M_ACTION_STATE) < 8) {
            dialogState = MARIO_DIALOG_STATUS_START;
        }
        if (FIELD(u16, m, M_ACTION_STATE) == 8) {
            if (actionArg == MARIO_DIALOG_STOP) {
                FIELD(u16, m, M_ACTION_STATE)++;
            } else {
                dialogState = MARIO_DIALOG_STATUS_SPEAK;
            }
        }
    } else if (actionArg != 0 && vanilla_mario_ready_to_speak(m)) {
        FIELD(u8 *, m, M_USED_OBJ) = gCurrentObject;
        set_mario_action(m, ACT_READING_NPC_DIALOG, actionArg);
        dialogState = MARIO_DIALOG_STATUS_START;
    }
    return dialogState;
}

/* An NPC's conversation "cutscene". Vanilla starts a camera cutscene that stops time, opens the text box
 * 10 ticks in and answers once the box has closed (CUTSCENE_RACE_DIALOG and the cap switch's with the
 * player's yes or no, the rest "not defined"); Kaze runs it on every player's camera. Here the text box
 * opens on the same tick and answers the same way, without the camera move or the stop, so only the
 * player reading is held. There is one text box, so one conversation at a time; one whose NPC stopped
 * asking (unloaded, say) gives way. */
static struct {
    u8 *obj;
    u16 last_tick;
    s16 ticks;
    s16 response; /* the box sets its answer while closing and clears it once closed: kept from then */
} talk;

s16 vanilla_cutscene_object_with_dialog(u8 cutscene, u8 *o, s16 dialogID) {
    u16 now = gAreaUpdateCounter;
    if (talk.obj != o) {
        if (talk.obj != 0 && (u16)(now - talk.last_tick) <= 1) {
            return DIALOG_RESPONSE_NONE; /* another NPC is talking */
        }
        talk.obj = o;
        talk.ticks = 0;
    }
    talk.last_tick = now;
    if (talk.ticks < DIALOG_BOX_TICK) {
        if (talk.ticks + 1 == DIALOG_BOX_TICK && get_dialog_id() != DIALOG_NONE) {
            return DIALOG_RESPONSE_NONE; /* a sign's text is up: wait for it */
        }
        if (++talk.ticks == DIALOG_BOX_TICK) {
            talk.response = DIALOG_RESPONSE_NONE;
            if (cutscene == CUTSCENE_CAP_SWITCH_PRESS) {
                create_dialog_box_with_response(FIELD(s32, o, O_BHV_PARAMS_2ND_BYTE) + DIALOG_010);
            } else if (cutscene == CUTSCENE_RACE_DIALOG) {
                create_dialog_box_with_response(dialogID);
            } else {
                create_dialog_box(dialogID != DIALOG_NONE ? dialogID : DIALOG_001);
            }
        }
        return DIALOG_RESPONSE_NONE;
    }
    if (gDialogResponse != DIALOG_RESPONSE_NONE) {
        talk.response = gDialogResponse;
    }
    if (get_dialog_id() != DIALOG_NONE) {
        return DIALOG_RESPONSE_NONE;
    }
    s16 response = DIALOG_RESPONSE_NOT_DEFINED;
    if ((cutscene == CUTSCENE_CAP_SWITCH_PRESS || cutscene == CUTSCENE_RACE_DIALOG) &&
        talk.response != DIALOG_RESPONSE_NONE) {
        response = talk.response;
    }
    if (cutscene == CUTSCENE_CAP_SWITCH_PRESS && response == DIALOG_RESPONSE_YES) {
        save_file_do_save(gCurrSaveFileNum - 1); /* the cutscene's cap_switch_save */
    }
    talk.obj = 0;
    return response;
}

/* Signs. Kaze's interact_text reads neither signs nor NPCs (tools/patch_rom.py puts vanilla's back);
 * this is vanilla's act_reading_sign without the camera cutscene and the time stop: Mario turns to the
 * sign, the text box opens 10 ticks in, and the action ends when it closes. Only the reader is held. */
#define M_ACTION_TIMER 0x1A
#define M_FACE_YAW 0x2E
#define M_POS 0x3C
#define O_GFX_ANGLE 0x1A
#define O_GFX_POS 0x20
#define O_READING_SIGN_DYAW 0x108
#define O_READING_SIGN_DPOS_X 0x10C
#define O_READING_SIGN_DPOS_Z 0x110
#define ACT_IDLE 0x0C400201
#define MARIO_ANIM_FIRST_PERSON 0xC2
#define SOUND_ACTION_READ_SIGN 0x045BFF81
#define MARIO_ACTION_SOUND_PLAYED 0x00010000

void play_sound_if_no_flag(u8 *m, u32 soundBits, u32 flags);
s16 set_mario_animation(u8 *m, s32 targetAnimID);
void create_dialog_inverted_box(s16 dialog);
void vec3f_copy(f32 *dest, f32 *src);
void vec3s_set(s16 *dest, s16 x, s16 y, s16 z);

s32 vanilla_act_reading_sign(u8 *m) {
    u8 *marioObj = FIELD(u8 *, m, M_MARIO_OBJ);

    play_sound_if_no_flag(m, SOUND_ACTION_READ_SIGN, MARIO_ACTION_SOUND_PLAYED);
    switch (FIELD(u16, m, M_ACTION_STATE)) {
        case 0: /* vanilla starts the camera cutscene and stops time here */
            set_mario_animation(m, MARIO_ANIM_FIRST_PERSON);
            FIELD(u16, m, M_ACTION_STATE) = 1;
            /* fall through */
        case 1:
            FIELD(s16, m, M_FACE_YAW) += FIELD(s32, marioObj, O_READING_SIGN_DYAW) / 11;
            FIELD(f32, m, M_POS) += FIELD(f32, marioObj, O_READING_SIGN_DPOS_X) / 11.0f;
            FIELD(f32, m, M_POS + 8) += FIELD(f32, marioObj, O_READING_SIGN_DPOS_Z) / 11.0f;
            if (FIELD(u16, m, M_ACTION_TIMER)++ == 10) {
                create_dialog_inverted_box(FIELD(s16, FIELD(u8 *, m, M_USED_OBJ), O_BHV_PARAMS_2ND_BYTE + 2));
                FIELD(u16, m, M_ACTION_STATE) = 2;
            }
            break;
        case 2: /* vanilla waits for the cutscene, which ends with the text box */
            if (get_dialog_id() == DIALOG_NONE) {
                set_mario_action(m, ACT_IDLE, 0);
            }
            break;
    }
    vec3f_copy((f32 *)(marioObj + O_GFX_POS), (f32 *)(m + M_POS));
    vec3s_set((s16 *)(marioObj + O_GFX_ANGLE), 0, FIELD(s16, m, M_FACE_YAW), 0);
    return 0;
}

static void end_dialog(u8 *o, s32 dialogFlags, s32 dialogResult) {
    FIELD(s16, o, O_DIALOG_RESPONSE) = dialogResult;
    FIELD(s16, o, O_DIALOG_STATE)++;
    if (!(dialogFlags & DIALOG_FLAG_TIME_STOP_ENABLED)) {
        vanilla_set_mario_npc_dialog(MARIO_DIALOG_STOP);
    }
}

s32 vanilla_cur_obj_update_dialog(s32 actionArg, s32 dialogFlags, s32 dialogID, s32 unused) {
    u8 *o = gCurrentObject;
    s32 dialogResponse = DIALOG_RESPONSE_NONE;
    (void)unused;

    switch (FIELD(s16, o, O_DIALOG_STATE)) {
        case DIALOG_STATUS_ENABLE_TIME_STOP: /* vanilla stops time here */
            if (FIELD(s16, talker(), M_HEALTH) >= 0x100) {
                FIELD(s16, o, O_DIALOG_STATE)++;
            }
            break;

        case DIALOG_STATUS_INTERRUPT:
            if (vanilla_set_mario_npc_dialog(actionArg) == MARIO_DIALOG_STATUS_SPEAK) {
                FIELD(s16, o, O_DIALOG_STATE)++;
            }
            break;

        case DIALOG_STATUS_START_DIALOG:
            if (dialogFlags & DIALOG_FLAG_TEXT_RESPONSE) {
                create_dialog_box_with_response(dialogID);
            } else if (dialogFlags & DIALOG_FLAG_TEXT_DEFAULT) {
                create_dialog_box(dialogID);
            }
            FIELD(s16, o, O_DIALOG_STATE)++;
            break;

        case DIALOG_STATUS_STOP_DIALOG:
            if (dialogFlags & DIALOG_FLAG_TEXT_RESPONSE) {
                if (gDialogResponse != DIALOG_RESPONSE_NONE) {
                    end_dialog(o, dialogFlags, gDialogResponse);
                }
            } else if (dialogFlags & DIALOG_FLAG_TEXT_DEFAULT) {
                if (get_dialog_id() == DIALOG_NONE) {
                    end_dialog(o, dialogFlags, DIALOG_RESPONSE_NOT_DEFINED);
                }
            } else {
                end_dialog(o, dialogFlags, DIALOG_RESPONSE_NOT_DEFINED);
            }
            break;

        case DIALOG_STATUS_DISABLE_TIME_STOP: /* vanilla starts time again here */
            if (reader(o) == 0 || (dialogFlags & DIALOG_FLAG_TIME_STOP_ENABLED)) {
                dialogResponse = FIELD(s16, o, O_DIALOG_RESPONSE);
                FIELD(s16, o, O_DIALOG_STATE) = DIALOG_STATUS_ENABLE_TIME_STOP;
            }
            break;

        default:
            FIELD(s16, o, O_DIALOG_STATE) = DIALOG_STATUS_ENABLE_TIME_STOP;
            break;
    }
    return dialogResponse;
}

s32 vanilla_cur_obj_update_dialog_with_cutscene(s32 actionArg, s32 dialogFlags, s32 cutsceneTable, s32 dialogID) {
    u8 *o = gCurrentObject;
    s32 dialogResponse = DIALOG_RESPONSE_NONE;
    s32 doneTurning = 1;

    switch (FIELD(s16, o, O_DIALOG_STATE)) {
        case DIALOG_STATUS_ENABLE_TIME_STOP: /* vanilla stops time here */
            if (FIELD(s16, talker(), M_HEALTH) >= 0x100) {
                FIELD(s16, o, O_DIALOG_STATE)++;
                FIELD(s16, o, O_DIALOG_RESPONSE) = DIALOG_RESPONSE_NONE;
            }
            break;

        case DIALOG_STATUS_INTERRUPT:
            if (dialogFlags & DIALOG_FLAG_TURN_TO_MARIO) {
                u8 *player = FIELD(u8 *, talker(), M_MARIO_OBJ);
                doneTurning = cur_obj_rotate_yaw_toward(obj_angle_to_object(o, player), 0x800);
                if (FIELD(s16, o, O_DIALOG_RESPONSE) >= 33) {
                    doneTurning = 1;
                }
            }
            if (vanilla_set_mario_npc_dialog(actionArg) == MARIO_DIALOG_STATUS_SPEAK && doneTurning) {
                FIELD(s16, o, O_DIALOG_RESPONSE) = 0;
                FIELD(s16, o, O_DIALOG_STATE)++;
            } else {
                FIELD(s16, o, O_DIALOG_RESPONSE)++;
            }
            break;

        case DIALOG_STATUS_START_DIALOG:
            if (cutsceneTable == CUTSCENE_CAP_SWITCH_PRESS) {
                FIELD(s16, o, O_DIALOG_RESPONSE) = vanilla_cutscene_object_with_dialog(cutsceneTable, o, DIALOG_NONE);
            } else {
                FIELD(s16, o, O_DIALOG_RESPONSE) = vanilla_cutscene_object_with_dialog(cutsceneTable, o, dialogID);
            }
            if (FIELD(s16, o, O_DIALOG_RESPONSE) != 0) {
                FIELD(s16, o, O_DIALOG_STATE)++;
            }
            break;

        case DIALOG_STATUS_STOP_DIALOG:
            if (dialogFlags & DIALOG_FLAG_TIME_STOP_ENABLED) {
                dialogResponse = FIELD(s16, o, O_DIALOG_RESPONSE);
                FIELD(s16, o, O_DIALOG_STATE) = DIALOG_STATUS_ENABLE_TIME_STOP;
            } else if (reader(o) == 0) { /* vanilla starts time again here */
                dialogResponse = FIELD(s16, o, O_DIALOG_RESPONSE);
                FIELD(s16, o, O_DIALOG_STATE) = DIALOG_STATUS_ENABLE_TIME_STOP;
            } else {
                vanilla_set_mario_npc_dialog(MARIO_DIALOG_STOP);
            }
            break;
    }
    return dialogResponse;
}

/* A Toad that has faded in. Kaze's starts talking as soon as Mario is within 700 (and again each time he
 * comes back), since his interact_text never let Mario talk to NPCs; vanilla's waits for check_npc_talk,
 * a player pressing A or B at him. */
#define O_TOAD_MESSAGE_RECENTLY_TALKED 0x10C
#define O_TOAD_MESSAGE_STATE 0x110
#define O_INTERACT_STATUS 0x134
#define O_DISTANCE_TO_MARIO 0x15C
#define O_INTERACTION_SUBTYPE 0x190
#define TOAD_MESSAGE_FADING 3
#define TOAD_MESSAGE_TALKING 4
#define INT_SUBTYPE_NPC (1 << 14)
#define INT_STATUS_INTERACTED (1 << 15)

void play_toads_jingle(void);

void vanilla_toad_message_opaque(void) {
    u8 *o = gCurrentObject;
    if (FIELD(f32, o, O_DISTANCE_TO_MARIO) > 700.0f) {
        FIELD(s32, o, O_TOAD_MESSAGE_STATE) = TOAD_MESSAGE_FADING;
    } else if (!FIELD(s32, o, O_TOAD_MESSAGE_RECENTLY_TALKED)) {
        FIELD(s32, o, O_INTERACTION_SUBTYPE) = INT_SUBTYPE_NPC;
        if (FIELD(s32, o, O_INTERACT_STATUS) & INT_STATUS_INTERACTED) {
            FIELD(s32, o, O_INTERACT_STATUS) = 0;
            FIELD(s32, o, O_TOAD_MESSAGE_STATE) = TOAD_MESSAGE_TALKING;
            play_toads_jingle();
        }
    }
}

/* King Bob-omb's first action, vanilla's with Kaze's per-player boss camera focus: Kaze dropped the
 * dialog before the fight ("You've got some nerve...") and went straight to it. */
#define O_FLAGS 0x8C
#define O_VEL_Y 0xB0
#define O_FORWARD_VEL 0xB8
#define O_ACTION 0x14C
#define O_SUB_ACTION 0x150
#define O_HEALTH 0x184
#define OBJ_FLAG_HOLDABLE (1 << 10)
#define MARIO_DIALOG_LOOK_UP 2
#define CUTSCENE_DIALOG 162
#define DIALOG_017 17
#define SEQ_PLAYER_LEVEL 0

extern u8 *gSecondCameraFocus[2]; /* Kaze's: one per player */
void cur_obj_become_intangible(void);
void cur_obj_init_animation_with_sound(s32 animIndex);
void cur_obj_set_pos_to_home(void);
s32 cur_obj_can_mario_activate_textbox_2(f32 radius, f32 height);
void seq_player_lower_volume(u8 player, u16 fadeDuration, u8 percentage);

void vanilla_king_bobomb_act_0(void) {
    u8 *o = gCurrentObject;
    FIELD(f32, o, O_FORWARD_VEL) = 0.0f;
    FIELD(f32, o, O_VEL_Y) = 0.0f;
    if (FIELD(s32, o, O_SUB_ACTION) == 0) {
        cur_obj_become_intangible();
        gSecondCameraFocus[0] = gSecondCameraFocus[1] = o;
        cur_obj_init_animation_with_sound(5);
        cur_obj_set_pos_to_home();
        FIELD(s32, o, O_HEALTH) = 3;
        if (cur_obj_can_mario_activate_textbox_2(500.0f, 100.0f)) {
            FIELD(s32, o, O_SUB_ACTION)++;
            seq_player_lower_volume(SEQ_PLAYER_LEVEL, 60, 40);
        }
    } else if (vanilla_cur_obj_update_dialog_with_cutscene(MARIO_DIALOG_LOOK_UP, DIALOG_FLAG_TURN_TO_MARIO,
                                                           CUTSCENE_DIALOG, DIALOG_017)) {
        FIELD(s32, o, O_ACTION) = 2;
        FIELD(u32, o, O_FLAGS) |= OBJ_FLAG_HOLDABLE;
    }
}

/* Sleeping, as vanilla: Kaze took out the snoring and the music lowering while Mario sleeps. Sounds play
 * where Kaze keeps each object's position relative to the camera (+0x260; vanilla's is +0x54). */
#define M_INPUT 0x02
#define M_BODY_STATE 0x98
#define M_QUICKSAND_DEPTH 0xC0
#define O_CAMERA_TO_OBJECT 0x260
#define BODY_EYE_STATE 5
#define MARIO_EYES_CLOSED 3
#define ACT_WAKING_UP 0x0C000204
#define INPUT_WAKES_UP 0xA41F /* stick, A, off floor, above slide, first person, stomped, B, Z */
#define MARIO_ANIM_SLEEP_IDLE 0x85
#define MARIO_ANIM_SLEEP_START_LYING 0x86
#define MARIO_ANIM_SLEEP_LYING 0x87
#define SOUND_MARIO_SNORING1 0x240E8081
#define SOUND_MARIO_SNORING2 0x240F8081
#define SOUND_MARIO_SNORING3 0x2435FF81
#define SOUND_ACTION_TERRAIN_BODY_HIT_GROUND 0x04188081

f32 find_floor_height_relative_polar(u8 *m, s16 angleFromMario, f32 distFromMario);
s32 stationary_ground_step(u8 *m);
s32 is_anim_at_end(u8 *m);
void play_sound(s32 soundBits, f32 *pos);
void play_mario_heavy_landing_sound(u8 *m, u32 soundBits);
void lower_background_noise(s32 a);

s32 vanilla_act_sleeping(u8 *m) {
    u16 state = FIELD(u16, m, M_ACTION_STATE);
    f32 *soundPos = (f32 *)(FIELD(u8 *, m, M_MARIO_OBJ) + O_CAMERA_TO_OBJECT);

    if (FIELD(u16, m, M_INPUT) & INPUT_WAKES_UP) {
        return set_mario_action(m, ACT_WAKING_UP, state);
    }
    if (FIELD(f32, m, M_QUICKSAND_DEPTH) > 30.0f) {
        return set_mario_action(m, ACT_WAKING_UP, state);
    }
    if (FIELD(f32, m, M_POS + 4) - find_floor_height_relative_polar(m, -0x8000, 60.0f) > 24.0f) {
        return set_mario_action(m, ACT_WAKING_UP, state);
    }
    FIELD(s8, FIELD(u8 *, m, M_BODY_STATE), BODY_EYE_STATE) = MARIO_EYES_CLOSED;
    stationary_ground_step(m);

    switch (state) {
        case 0: {
            s32 animFrame = set_mario_animation(m, MARIO_ANIM_SLEEP_IDLE);
            if (animFrame == -1 && FIELD(u16, m, M_ACTION_TIMER) == 0) {
                lower_background_noise(2);
            }
            if (animFrame == 2) {
                play_sound(SOUND_MARIO_SNORING1, soundPos);
            }
            if (animFrame == 20) {
                play_sound(SOUND_MARIO_SNORING2, soundPos);
            }
            if (is_anim_at_end(m)) {
                if (++FIELD(u16, m, M_ACTION_TIMER) > 45) {
                    FIELD(u16, m, M_ACTION_STATE)++;
                }
            }
            break;
        }
        case 1:
            if (set_mario_animation(m, MARIO_ANIM_SLEEP_START_LYING) == 18) {
                play_mario_heavy_landing_sound(m, SOUND_ACTION_TERRAIN_BODY_HIT_GROUND);
            }
            if (is_anim_at_end(m)) {
                FIELD(u16, m, M_ACTION_STATE)++;
            }
            break;
        case 2:
            set_mario_animation(m, MARIO_ANIM_SLEEP_LYING);
            play_sound_if_no_flag(m, SOUND_MARIO_SNORING3, MARIO_ACTION_SOUND_PLAYED);
            break;
    }
    return 0;
}

/* The new-file intro's warp pipe, as vanilla, one per player. Both players' intros spawn a pipe at the
 * same spot, and Kaze's code keeps only the last in sIntroWarpPipeObj: the first never sank or went away,
 * and both players lowered the second, twice as fast as vanilla's 5 a tick, which ends the intro sooner. */
#define M_VEL_Y 0x4C
#define M_STATUS_FOR_CAMERA 0x94
#define CAMERA_EVENT 0x1E
#define CAM_EVENT_START_INTRO 9
#define O_POS_Y 0xA4
#define TIMER_SPAWN_PIPE 37
#define TIMER_RAISE_PIPE 38
#define MODEL_CASTLE_GROUNDS_WARP_PIPE 22
#define SOUND_MENU_EXIT_PIPE 0x7017A081
#define SOUND_MENU_ENTER_PIPE 0x7016A081

extern u8 *sIntroWarpPipeObj;
extern const u32 bhvStaticObject[];
u8 *spawn_object_abs_with_rot(u8 *parent, s16 uselessArg, u32 model, const u32 *behavior, s16 x, s16 y, s16 z,
                              s16 rx, s16 ry, s16 rz);
void advance_cutscene_step(u8 *m);
f32 camera_approach_f32_symmetric(f32 value, f32 target, f32 increment);
void obj_mark_for_deletion(u8 *obj);
void stop_and_set_height_to_floor(u8 *m);

static u8 *intro_pipe[2];

static u8 **pipe_of(u8 *m) {
    return &intro_pipe[m == gMarioStates ? 0 : 1];
}

void vanilla_intro_cutscene_peach_lakitu_scene(u8 *m) {
    if (FIELD(s16, FIELD(u8 *, m, M_STATUS_FOR_CAMERA), CAMERA_EVENT) != CAM_EVENT_START_INTRO) {
        if (FIELD(u16, m, M_ACTION_TIMER)++ == TIMER_SPAWN_PIPE) {
            *pipe_of(m) = sIntroWarpPipeObj = spawn_object_abs_with_rot(
                gCurrentObject, 0, MODEL_CASTLE_GROUNDS_WARP_PIPE, bhvStaticObject, -1328, 60, 4664, 0, 180, 0);
            advance_cutscene_step(m);
        }
    }
}

void vanilla_intro_cutscene_raise_pipe(u8 *m) {
    u8 *pipe = *pipe_of(m);
    FIELD(f32, pipe, O_POS_Y) = camera_approach_f32_symmetric(FIELD(f32, pipe, O_POS_Y), 260.0f, 10.0f);
    if (FIELD(u16, m, M_ACTION_TIMER) == 0) {
        play_sound(SOUND_MENU_EXIT_PIPE, (f32 *)(pipe + O_CAMERA_TO_OBJECT));
    }
    if (FIELD(u16, m, M_ACTION_TIMER)++ == TIMER_RAISE_PIPE) {
        FIELD(f32, m, M_VEL_Y) = 60.0f;
        advance_cutscene_step(m);
    }
}

void vanilla_intro_cutscene_lower_pipe(u8 *m) {
    u8 *pipe = *pipe_of(m);
    if (FIELD(u16, m, M_ACTION_TIMER)++ == 0) {
        play_sound(SOUND_MENU_ENTER_PIPE, (f32 *)(pipe + O_CAMERA_TO_OBJECT));
        set_mario_animation(m, MARIO_ANIM_FIRST_PERSON);
    }
    FIELD(f32, pipe, O_POS_Y) -= 5.0f;
    if (FIELD(f32, pipe, O_POS_Y) <= 50.0f) {
        obj_mark_for_deletion(pipe);
        advance_cutscene_step(m);
    }
    stop_and_set_height_to_floor(m);
}

/* Hurtboxes. Touching an enemy's hitbox marks it "delay invincibility" until Mario is inside its smaller
 * hurtbox too (detect_object_hurtbox_overlap), and vanilla's damage won't hurt Mario while it's marked.
 * Vanilla marks only for gMarioObject, which Kaze points at either player, so he dropped the check from
 * take_damage_and_knock_back: enemies hurt from as far as their hitbox reaches. Here each player has a
 * bit of its own, and before a player's interactions the vanilla bit is set from theirs, so the
 * interaction code that still checks it sees that player's. */
#define O_NUM_COLLIDED_OBJS 0x76
#define O_COLLIDED_OBJS 0x78
#define O_INTERACT_STATUS 0x134
#define O_DAMAGE_OR_COIN_VALUE 0x180
#define O_INTERACTION_SUBTYPE 0x190
#define O_HITBOX_HEIGHT 0x1FC
#define O_HURTBOX_RADIUS 0x200
#define O_HURTBOX_HEIGHT 0x204
#define O_HITBOX_DOWN_OFFSET 0x208
#define M_FLAGS 0x04
#define M_FORWARD_VEL 0x54
#define M_INTERACT_OBJ 0x78
#define M_INVULNERABLE 0xD8 /* Kaze's per-player sInvulnerable */
#define MARIO_VANISH_CAP 0x2
#define INT_SUBTYPE_DELAY_INVINCIBILITY 0x2
#define INT_SUBTYPE_BIG_KNOCKBACK 0x8
#define INT_STATUS_INTERACTED_AND_ATTACKED_MARIO 0xA000
#define SOUND_MARIO_ATTACKED 0x240AFF81
#define DELAY_INVINCIBILITY_P1 0x00020000 /* ours: free bits of oInteractionSubtype */
#define DELAY_INVINCIBILITY_P2 0x00010000

u32 take_damage_from_interact_object(u8 *m);
void update_mario_sound_and_camera(u8 *m);
u32 determine_knockback_action(u8 *m, s32 damage);
u32 drop_and_set_mario_action(u8 *m, u32 action, u32 actionArg);
void mario_process_interactions(u8 *m);

static u32 delay_bit(u8 *marioObj) {
    if (marioObj == FIELD(u8 *, gMarioStates, M_MARIO_OBJ)) {
        return DELAY_INVINCIBILITY_P1;
    }
    if (marioObj == FIELD(u8 *, gMarioStates + MARIO_STATE_SIZE, M_MARIO_OBJ)) {
        return DELAY_INVINCIBILITY_P2;
    }
    return 0;
}

s32 vanilla_detect_object_hurtbox_overlap(u8 *a, u8 *b) {
    f32 aBottom = FIELD(f32, a, O_POS_Y) - FIELD(f32, a, O_HITBOX_DOWN_OFFSET);
    f32 bBottom = FIELD(f32, b, O_POS_Y) - FIELD(f32, b, O_HITBOX_DOWN_OFFSET);
    f32 dx = FIELD(f32, a, 0xA0) - FIELD(f32, b, 0xA0);
    f32 dz = FIELD(f32, a, 0xA8) - FIELD(f32, b, 0xA8);
    f32 radius = FIELD(f32, a, O_HURTBOX_RADIUS) + FIELD(f32, b, O_HURTBOX_RADIUS);
    f32 dist = __builtin_sqrtf(dx * dx + dz * dz);
    u32 bit = delay_bit(a);

    FIELD(u32, b, O_INTERACTION_SUBTYPE) |= bit;
    if (radius > dist) {
        if (aBottom > FIELD(f32, b, O_HURTBOX_HEIGHT) + bBottom) {
            return 0;
        }
        if (FIELD(f32, a, O_HITBOX_HEIGHT) + aBottom < bBottom) {
            return 0;
        }
        FIELD(u32, b, O_INTERACTION_SUBTYPE) &= ~bit;
        return 1;
    }
    return 0;
}

/* Called instead of Kaze's mario_process_interactions, for each player. */
void vanilla_process_interactions(u8 *m) {
    u8 *marioObj = FIELD(u8 *, m, M_MARIO_OBJ);
    u32 bit = delay_bit(marioObj);
    for (s32 i = 0; i < FIELD(s16, marioObj, O_NUM_COLLIDED_OBJS) && i < 4; i++) {
        u8 *o = FIELD(u8 *, marioObj, O_COLLIDED_OBJS + 4 * i);
        if (FIELD(u32, o, O_INTERACTION_SUBTYPE) & bit) {
            FIELD(u32, o, O_INTERACTION_SUBTYPE) |= INT_SUBTYPE_DELAY_INVINCIBILITY;
        } else {
            FIELD(u32, o, O_INTERACTION_SUBTYPE) &= ~INT_SUBTYPE_DELAY_INVINCIBILITY;
        }
    }
    mario_process_interactions(m);
}

/* Vanilla's, with Kaze's per-player invulnerability. */
u32 vanilla_take_damage_and_knock_back(u8 *m, u8 *o) {
    if (!FIELD(s16, m, M_INVULNERABLE) && !(FIELD(u32, m, M_FLAGS) & MARIO_VANISH_CAP) &&
        !(FIELD(u32, o, O_INTERACTION_SUBTYPE) & INT_SUBTYPE_DELAY_INVINCIBILITY)) {
        FIELD(u32, o, O_INTERACT_STATUS) = INT_STATUS_INTERACTED_AND_ATTACKED_MARIO;
        FIELD(u8 *, m, M_INTERACT_OBJ) = o;
        u32 damage = take_damage_from_interact_object(m);
        if (FIELD(u32, o, O_INTERACTION_SUBTYPE) & INT_SUBTYPE_BIG_KNOCKBACK) {
            FIELD(f32, m, M_FORWARD_VEL) = 40.0f;
        }
        if (FIELD(s32, o, O_DAMAGE_OR_COIN_VALUE) > 0) {
            play_sound(SOUND_MARIO_ATTACKED, (f32 *)(FIELD(u8 *, m, M_MARIO_OBJ) + O_CAMERA_TO_OBJECT));
        }
        update_mario_sound_and_camera(m);
        return drop_and_set_mario_action(m, determine_knockback_action(m, FIELD(s32, o, O_DAMAGE_OR_COIN_VALUE)),
                                         damage);
    }
    return 0;
}

#ifdef VANILLA_TRANSPLANT
void dma_read(u8 *dest, u8 *srcStart, u8 *srcEnd);
void osInvalICache(void *vaddr, s32 nbytes);

/* Vanilla functions as the decomp compiles them with IDO -O2 (vanilla/transplant.bin, made by
 * tools/kaze_audit/transplant.py), relocated to run at VANILLA_TRANSPLANT_RAM. tools/patch_rom.py puts
 * them in ROM and makes the Kaze functions they replace jump there; none of those runs before the
 * first game-loop pass, which loads them. */
void vanilla_transplant_load(void) {
    dma_read((u8 *)VANILLA_TRANSPLANT_RAM, (u8 *)VANILLA_TRANSPLANT_ROM,
             (u8 *)VANILLA_TRANSPLANT_ROM + VANILLA_TRANSPLANT_SIZE);
    osInvalICache((void *)VANILLA_TRANSPLANT_RAM, VANILLA_TRANSPLANT_SIZE);
}
#endif
