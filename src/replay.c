#include "replay.h"
#include "isviewer.h"

#ifdef RECORD
static OSContPad last_recorded;

void record_input(const OSContPad *pad, u32 pass) {
    if (pad->button == last_recorded.button && pad->stick_x == last_recorded.stick_x &&
        pad->stick_y == last_recorded.stick_y) {
        return;
    }
    last_recorded = *pad;
    isv_printf("in %u %x %d %d\n", pass, pad->button, pad->stick_x, pad->stick_y);
}
#endif

#ifdef REPLAY
/* Generated from the log by tools/replay_to_c.py, in pass order. */
extern const struct replay_input replay_inputs[];
extern const u32 replay_input_count;

static u32 next_input;
static OSContPad current;

/* Holds each recorded input until the next one. The real controller is ignored. */
void replay_apply(OSContPad *pad, u32 pass) {
    while (next_input < replay_input_count && replay_inputs[next_input].pass <= pass) {
        current.button = replay_inputs[next_input].button;
        current.stick_x = replay_inputs[next_input].stick_x;
        current.stick_y = replay_inputs[next_input].stick_y;
        next_input++;
    }
    *pad = current;
}
#endif
