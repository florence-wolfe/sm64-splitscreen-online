/* QUICK_DISPLAY builds (single view): which frame goes up when. Kaze's display_and_vsync, like
 * vanilla's, shows the frame the last pass drew, which the RDP has had a whole pass to finish, so the
 * picture runs a pass (33 ms) behind the logic: the frame a pass draws goes up with the next pass's,
 * two or three video frames after the pass started. Here it goes up at the end of its own pass when
 * the RDP finishes it in time for that video frame; when not, after the next pass's logic if finished
 * by then, a video frame sooner than Kaze's. The last pass's frame still goes up first at the end of a
 * pass (src/notice.c), so a frame the RDP is slow with never slows the game. Drawing only: the game
 * state is the same either way. In Ares the RSP and RDP take 4-28 ms for a frame of the castle grounds
 * after the CPU's ~17 ms, so many frames miss their own pass there. */
#ifdef QUICK_DISPLAY
#include "display.h"
#include "cpu.h"
#include "perf.h"
#include "tick.h"
#ifdef NET
#include "net.h"
#endif

/* How long after a pass starts its frame can still go up on the video frame that ends it: 2 ms short
 * of the pass (1001/30000 s), for the notices to be drawn and the swap to reach the video interface. */
#define SHOW_BY (CPU_COUNT_HZ / 1000 * 1001 / 30 - CPU_COUNT_HZ / 500)

/* The graphics task's "done" message, which display_and_vsync takes at the start of the next pass:
 * only its count (OSMesgQueue.validCount) is read here, the message stays. */
#define DONE (*(volatile s32 *)(gGfxVblankQueue + 8))

/* The last pass's frame missed its video frame. */
static int late;

void *display_wait_frame(void) {
    while (DONE == 0) {
        if (cpu_count() - tick_pass_start >= SHOW_BY) {
            perf_late_frame(0);
            late = 1;
            return 0;
        }
#ifdef NET
        net_idle();
#endif
    }
    late = 0;
    return (void *)(gPhysicalFrameBuffers[sRenderingFramebuffer] | 0x80000000);
}

void *display_late_frame(void) {
    if (!late || DONE == 0) {
        return 0;
    }
    late = 0;
    perf_late_frame(1);
    /* display_and_vsync has moved on a frame since: the last pass's is the one it shows next. */
    return (void *)(gPhysicalFrameBuffers[sRenderedFramebuffer] | 0x80000000);
}
#endif
