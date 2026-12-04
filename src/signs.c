/* Signs (builds with vanilla's dialogs: NET=1, LOCAL=1). Kaze's hack has none: his levels leave out
 * vanilla's signposts and signs on walls, and his ROM has no sign behaviors, though the signpost's model
 * (0x7C) and its collision (0x0302DD80) are still there, and the signs on the castle's walls are part of
 * its textures. src/vanilla.c brings reading back (interact_text, act_reading_sign); this spawns the
 * signs where vanilla's macro objects put them (src/signs_list.h), with vanilla's two behaviors, each
 * time an area with signs loads. Both consoles spawn them on the same pass, so they stay in step. */
#ifdef VANILLA_TRANSPLANT
#include "signs.h"
#include "isviewer.h"

#define SIGN_POST 0
#define SIGN_ON_WALL 1
#define MODEL_NONE 0
#define MODEL_WOODEN_SIGNPOST 0x7C
#define MAX_AREA_SIGNS 16 /* the most in one area is 13 (Bob-omb Battlefield) */

#define O_AREA_INDEX 0x18        /* s8 header.gfx.areaIndex */
#define O_ACTIVE_AREA_INDEX 0x19 /* s8 header.gfx.activeAreaIndex */
#define O_PARENT 0x68
#define O_ACTIVE_FLAGS 0x74      /* s16 */
#define O_BHV_PARAMS_2ND_BYTE 0x144
#define O_BHV_PARAMS 0x188
#define O_BEHAVIOR 0x20C
#define ACTIVE_FLAG_ACTIVE 1
#define FIELD(type, base, offset) (*(type *)((u8 *)(base) + (offset)))

struct vanilla_sign {
    u8 level, area, kind;
    s16 x, y, z;
    u16 yaw;
    u8 dialog;
};
#include "signs_list.h"

extern void **gLoadedGraphNodes;
extern f32 gVec3fZero[3];
extern s16 gVec3sZero[3];
void *create_object(const u32 *behavior);
void geo_obj_init(void *graph_node, void *shared_child, f32 *pos, s16 *angle);
void obj_set_pos(void *obj, s16 x, s16 y, s16 z);
void obj_set_angle(void *obj, s16 pitch, s16 yaw, s16 roll);
void load_object_collision_model(void);

/* Vanilla's bhvMessagePanel and bhvSignOnWall, word for word but for load_object_collision_model's
 * address (checked against Super Mario 64 (USA)'s at ROM 0x21D0E0). In .fixed (src/blob.ld): a sign
 * holds its behavior's address, which the state hash takes in. */
__attribute__((section(".fixed"))) static const u32 sign_post_behavior[] = {
    0x00090000,                          /* BEGIN(OBJ_LIST_SURFACE) */
    0x11010001,                          /* OR_INT(oFlags, OBJ_FLAG_UPDATE_GFX_POS_AND_ANGLE) */
    0x2A000000, 0x0302DD80,              /* LOAD_COLLISION_DATA(wooden_signpost_seg3_collision_0302DD80) */
    0x2F000000, 0x00800000,              /* SET_INTERACT_TYPE(INTERACT_TEXT) */
    0x10421000,                          /* SET_INT(oInteractionSubtype, INT_SUBTYPE_SIGN) */
    0x1E000000,                          /* DROP_TO_FLOOR() */
    0x23000000, 0x00960050,              /* SET_HITBOX(150, 80) */
    0x101B0000,                          /* SET_INT(oWoodenPostTotalMarioAngle, 0) */
    0x08000000,                          /* BEGIN_LOOP() */
    0x10050000,                          /*     SET_INT(oIntangibleTimer, 0) */
    0x0C000000, (u32)load_object_collision_model, /* CALL_NATIVE(load_object_collision_model) */
    0x102B0000,                          /*     SET_INT(oInteractStatus, 0) */
    0x09000000,                          /* END_LOOP() */
};

__attribute__((section(".fixed"))) static const u32 sign_on_wall_behavior[] = {
    0x00090000,             /* BEGIN(OBJ_LIST_SURFACE) */
    0x11010001,             /* OR_INT(oFlags, OBJ_FLAG_UPDATE_GFX_POS_AND_ANGLE) */
    0x2F000000, 0x00800000, /* SET_INTERACT_TYPE(INTERACT_TEXT) */
    0x10421000,             /* SET_INT(oInteractionSubtype, INT_SUBTYPE_SIGN) */
    0x23000000, 0x00960050, /* SET_HITBOX(150, 80) */
    0x101B0000,             /* SET_INT(oWoodenPostTotalMarioAngle, 0) */
    0x08000000,             /* BEGIN_LOOP() */
    0x10050000,             /*     SET_INT(oIntangibleTimer, 0) */
    0x102B0000,             /*     SET_INT(oInteractStatus, 0) */
    0x09000000,             /* END_LOOP() */
};

/* The signs spawned for the area loaded, which go when it unloads. */
static u8 *spawned[MAX_AREA_SIGNS];
static u32 spawned_count;
static u8 *spawned_area;
static s16 spawned_level;

/* As spawn_object_abs_with_rot (0x8019F278) does, without its segmented_to_virtual, which only takes
 * segment addresses; and with a macro object's parameters (spawn_macro_objects). */
static u8 *spawn(const u32 *behavior, u32 model, const struct vanilla_sign *sign, s8 area_index) {
    u8 *obj = create_object(behavior);
    if (obj == 0) {
        return 0; /* the object pool is full */
    }
    FIELD(u8 *, obj, O_PARENT) = obj;
    FIELD(s8, obj, O_AREA_INDEX) = area_index;
    FIELD(s8, obj, O_ACTIVE_AREA_INDEX) = area_index;
    geo_obj_init(obj, gLoadedGraphNodes[model], gVec3fZero, gVec3sZero);
    obj_set_pos(obj, sign->x, sign->y, sign->z);
    obj_set_angle(obj, 0, (s16)sign->yaw, 0);
    FIELD(u32, obj, O_BHV_PARAMS) = (u32)sign->dialog << 16;
    FIELD(s32, obj, O_BHV_PARAMS_2ND_BYTE) = sign->dialog;
    return obj;
}

/* Whether the signs spawned for this area are all still there. */
static int still_there(void) {
    for (u32 i = 0; i < spawned_count; i++) {
        u8 *obj = spawned[i];
        if (!(FIELD(s16, obj, O_ACTIVE_FLAGS) & ACTIVE_FLAG_ACTIVE) ||
            (FIELD(const u32 *, obj, O_BEHAVIOR) != sign_post_behavior &&
             FIELD(const u32 *, obj, O_BEHAVIOR) != sign_on_wall_behavior)) {
            return 0;
        }
    }
    return 1;
}

void signs_pass(void) {
    u8 *area = gCurrentArea;
    if (area == 0) {
        spawned_area = 0;
        return;
    }
    if (area == spawned_area && gCurrLevelNum == spawned_level && still_there()) {
        return;
    }
    /* A new area, or this one loaded again (its objects went with the old load). */
    s8 area_index = *(s8 *)area; /* struct Area's index */
    spawned_area = area;
    spawned_level = gCurrLevelNum;
    spawned_count = 0;
    for (u32 i = 0; i < sizeof(vanilla_signs) / sizeof(vanilla_signs[0]) && spawned_count < MAX_AREA_SIGNS; i++) {
        const struct vanilla_sign *sign = &vanilla_signs[i];
        if (sign->level != gCurrLevelNum || sign->area != area_index) {
            continue;
        }
        u8 *obj;
        if (sign->kind == SIGN_POST) {
            if (gLoadedGraphNodes[MODEL_WOODEN_SIGNPOST] == 0) {
                continue; /* the level doesn't load the model */
            }
            obj = spawn(sign_post_behavior, MODEL_WOODEN_SIGNPOST, sign, area_index);
        } else {
            obj = spawn(sign_on_wall_behavior, MODEL_NONE, sign, area_index);
        }
        if (obj != 0) {
            spawned[spawned_count++] = obj;
        }
    }
    if (spawned_count != 0) {
        isv_printf("signs: %u in level %d area %d\n", spawned_count, gCurrLevelNum, area_index);
    }
}
#endif
