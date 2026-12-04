#include "perf.h"
#include "isviewer.h"

#define PERF_REPORT_PASSES 60

/* Defining PERF_DETAIL_FROM and PERF_DETAIL_TO also prints one line per pass in [FROM, TO). */

/* Totals for passes that started with gSplitscreenView 0 (player 1's half) or 1 (player 2's). */
struct view_stats {
    u32 passes;
    u32 ticks;    /* gAreaUpdateCounter increments: object updates, i.e. game logic */
    u32 timer;    /* gGlobalTimer increments */
    u32 pass;     /* CPU Count ticks from one pass start to the next */
    u32 pass_max;
    u32 lse;      /* level_script_execute, which includes render_game */
    u32 render;   /* render_game */
    u32 vsync;    /* display_and_vsync */
    u32 net;      /* net_pass */
    u32 late;     /* frames that missed the end of their pass (QUICK_DISPLAY builds: src/display.c) */
    u32 sooner;   /* of those, ones that went up after the next pass's logic */
    u32 skipped;  /* passes that caught up without drawing (single view: src/tick.c) */
};

static struct view_stats stats[2];
static u32 total_passes;
static u32 pass_number; /* since power-on, for placing autoplay steps */
static int started;

/* The pass in progress. */
static u32 pass_start;
static u16 area_counter_start;
static u32 timer_start;
static u8 view;
static u32 lse_time;
static u32 render_time;
static u32 vsync_time;
static u32 net_time;
static u32 late_frames;
static u32 sooner_frames;
static u32 skipped_passes;

/* Tenths of a millisecond, for printing as %u.%u. */
static u32 ms10(u32 count) {
    return count / (CPU_COUNT_HZ / 10000);
}

static void report_view(u32 v) {
    const struct view_stats *s = &stats[v];
    if (s->passes == 0) {
        isv_printf(" | v%u: none", v);
        return;
    }
    u32 pass = ms10(s->pass / s->passes);
    u32 pass_max = ms10(s->pass_max);
    u32 render = ms10(s->render / s->passes);
    u32 logic = ms10((s->lse - s->render) / s->passes);
    u32 vsync = ms10(s->vsync / s->passes);
    u32 net = ms10(s->net / s->passes);
    isv_printf(" | v%u: n=%u ticks=%u timer=%u pass=%u.%u max=%u.%u logic=%u.%u render=%u.%u vsync=%u.%u "
               "net=%u.%u",
               v, s->passes, s->ticks, s->timer, pass / 10, pass % 10, pass_max / 10, pass_max % 10,
               logic / 10, logic % 10, render / 10, render % 10, vsync / 10, vsync % 10, net / 10,
               net % 10);
#ifdef QUICK_DISPLAY
    isv_printf(" late=%u sooner=%u", s->late, s->sooner);
#endif
    isv_printf(" skipped=%u", s->skipped);
}

static void report(void) {
    u32 action = *(u32 *)(gMarioStates + 0xC);
    isv_printf("perf pass=%u act=%x area=%x", pass_number, action, (u32)gCurrentArea);
    report_view(0);
    report_view(1);
    isv_printf("\n");
}

void perf_pass_start(void) {
    pass_number++;
    if (started) {
        struct view_stats *s = &stats[view & 1];
        u32 pass = cpu_count() - pass_start;
        s->passes++;
        s->ticks += (u16)(gAreaUpdateCounter - area_counter_start);
        s->timer += gGlobalTimer - timer_start;
        s->pass += pass;
        if (pass > s->pass_max) {
            s->pass_max = pass;
        }
        s->lse += lse_time;
        s->render += render_time;
        s->vsync += vsync_time;
        s->net += net_time;
        s->late += late_frames;
        s->sooner += sooner_frames;
        s->skipped += skipped_passes;
#ifdef PERF_DETAIL_FROM
        if (pass_number - 1 >= PERF_DETAIL_FROM && pass_number - 1 < PERF_DETAIL_TO) {
            u32 ms = ms10(pass);
            isv_printf("pass %u view=%u ticks=%u timer=%u cb=%x countdown=%d time=%u.%u\n",
                       pass_number - 1, view, (u16)(gAreaUpdateCounter - area_counter_start),
                       gGlobalTimer - timer_start, gPlayModeCallback, gPlayModeCountdown,
                       ms / 10, ms % 10);
        }
#endif
        if (++total_passes == PERF_REPORT_PASSES) {
            report();
            total_passes = 0;
            stats[0] = (struct view_stats){ 0 };
            stats[1] = (struct view_stats){ 0 };
        }
    } else {
        isv_printf("sm64-splitscreen-online: perf trace, report every %u passes\n", PERF_REPORT_PASSES);
        started = 1;
    }

    /* Taken after reporting so printing doesn't count against the next pass. */
    pass_start = cpu_count();
    area_counter_start = gAreaUpdateCounter;
    timer_start = gGlobalTimer;
    view = gSplitscreenView;
    lse_time = 0;
    render_time = 0;
    vsync_time = 0;
    net_time = 0;
    late_frames = 0;
    sooner_frames = 0;
    skipped_passes = 0;
}

void perf_skipped_pass(void) {
    skipped_passes++;
}

void perf_late_frame(int sooner) {
    if (sooner) {
        sooner_frames++;
    } else {
        late_frames++;
    }
}

void perf_add(enum perf_part part, u32 count) {
    switch (part) {
        case PERF_LEVEL_SCRIPT:
            lse_time += count;
            break;
        case PERF_RENDER:
            render_time += count;
            break;
        case PERF_VSYNC:
            vsync_time += count;
            break;
        case PERF_NET:
            net_time += count;
            break;
    }
}
