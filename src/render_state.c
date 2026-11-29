/* Drawing must not change game state, or two consoles drawing different views would disagree: drawing
 * only runs for objects that are on screen. In this ROM, drawing writes oAnimState (found with
 * RENDER_WRITE_CHECK on the recorded castle route):
 *
 * - geo_switch_anim_state (0x8019E76C) resets an oAnimState past the model's last frame to 0. Behaviors
 *   like coins just increment oAnimState and rely on that reset to loop their animation.
 * - geo_update_layer_transparency (around 0x8019E5D8) sets oAnimState to 0 or 1 from oOpacity, for the
 *   frame switch drawn right after it.
 *
 * So oAnimState is saved before render_game and restored after it, and geo_switch_anim_state is
 * replaced by a version that wraps an out-of-range state instead of writing it back, which loops those
 * animations the same way. */
#include "hack.h"

#define GEO_CONTEXT_RENDER 1
#define O_ANIM_STATE 0xF0
#define SWITCH_NUM_CASES 0x1C     /* s16 */
#define SWITCH_SELECTED_CASE 0x1E /* s16 */
#define HELD_OBJECT_NODE_OBJECT 0x1C

extern u8 *gCurGraphNodeObject;
extern u8 *gCurGraphNodeHeldObject;

static s32 saved_anim_state[OBJECT_POOL_CAPACITY];

void render_state_save(void) {
    for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
        saved_anim_state[i] = *(s32 *)(gObjectPool + i * OBJECT_SIZE + O_ANIM_STATE);
    }
}

void render_state_restore(void) {
    for (u32 i = 0; i < OBJECT_POOL_CAPACITY; i++) {
        *(s32 *)(gObjectPool + i * OBJECT_SIZE + O_ANIM_STATE) = saved_anim_state[i];
    }
}

/* tools/patch_rom.py makes geo_switch_anim_state jump here (same arguments, same caller). */
void *anim_state_switch(int callContext, u8 *node) {
    if (callContext != GEO_CONTEXT_RENDER) {
        return 0;
    }
    u8 *obj = gCurGraphNodeObject;
    if (gCurGraphNodeHeldObject != 0) {
        obj = *(u8 **)(gCurGraphNodeHeldObject + HELD_OBJECT_NODE_OBJECT);
    }
    s32 state = *(s32 *)(obj + O_ANIM_STATE);
    s16 cases = *(s16 *)(node + SWITCH_NUM_CASES);
    if (state >= cases) {
        state = cases > 0 ? state % cases : 0;
    }
    *(s16 *)(node + SWITCH_SELECTED_CASE) = state;
    return 0;
}
