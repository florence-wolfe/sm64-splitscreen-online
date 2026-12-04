#ifdef NET
#include "net.h"
#include "cpu.h"
#include "isviewer.h"
#include "link.h"
#include "modes.h"
#include "notice.h"
#include "perf.h"
#include "tick.h"
#include "view.h"

/* Both consoles must agree on this (checked when they connect). */
#define NET_PROTOCOL 7
#define REMOTE_PLAYER (1 - LOCAL_PLAYER)

/* Inputs are kept by pass in rings this long. The other console can be up to this console's input
 * delay ahead, and sends its input its own input delay ahead of its own pass. */
#define INPUT_RING 32
_Static_assert(2 * NET_MAX_INPUT_DELAY + 1 <= INPUT_RING, "input ring too short for NET_MAX_INPUT_DELAY");
/* Recent state hashes by tick, from both consoles, compared once both have arrived. */
#define SUM_RING 32
/* In a pass only one player plays (solo_pass), their console goes ahead of the other by at most this
 * many passes, so that neither console's rings wrap before the other has read them. */
#define SOLO_LEAD 16
_Static_assert(SOLO_LEAD + NET_MAX_INPUT_DELAY < INPUT_RING && SOLO_LEAD < SUM_RING, "SOLO_LEAD too long");
/* The console following a solo player catches up (net_hurry) from this many passes behind: fewer and
 * its picture would jerk with the network's jitter. */
#define SOLO_HURRY 3
/* While waiting on the other console, the link is polled this often. */
#define POLL_INTERVAL (CPU_COUNT_HZ / 4000) /* 0.25 ms */
/* While a pass waits for its video frame, this often: often enough to time the other console's inputs
 * for NET_LEAD, without taking the cartridge bus from the game's audio. */
#define IDLE_POLL_INTERVAL (CPU_COUNT_HZ / 1000) /* 1 ms */
/* A pass: two NTSC video frames, 1001/30000 s. */
#define PASS_COUNT (CPU_COUNT_HZ / 1000 * 1001 / 30)
#define FRAME_COUNT (PASS_COUNT / 2)
/* A pass longer than this ran long: its picture came a video frame late. */
#define LONG_PASS (PASS_COUNT + CPU_COUNT_HZ / 500) /* 2 ms over */
/* A wait this long says so on screen. */
#define NOTICE_AFTER (CPU_COUNT_HZ / 2) /* 0.5 s */
/* "CONNECTED TO <name>" stays this many passes. */
#define CONNECTED_PASSES 90 /* 3 s */
#define NAME_LENGTH 6

struct input_slot {
    u32 pass;
    u32 valid;
    u32 arrived; /* the CPU count when it arrived, for the other console's */
    OSContPad pad;
};

struct sum_slot {
    u32 tick;
    u32 hash;
    u32 valid;
};

static struct input_slot local_inputs[INPUT_RING];
static struct input_slot remote_inputs[INPUT_RING];
static struct input_slot solo_inputs[INPUT_RING]; /* the other console's, for passes only it plays */
/* The latest pass the other console has sent its (lockstep) input from. */
static u32 remote_pass;
/* The first pass this console hasn't sent its input for, and the buttons of a pass whose input it
 * didn't send (its delay went down), which go into the next one sent. */
static u32 next_input;
static u16 skipped_buttons;
/* The current pass, whether this console is following a solo player in it, and since the last passes
 * like that began: how many, the latest pass the solo player has sent, and how far behind it this
 * console was at most (logged when they end). */
static u32 current_pass;
static int following;
static u32 solo_passes;
static u32 solo_latest;
static u32 solo_most_behind;
static struct sum_slot local_sums[SUM_RING];
static struct sum_slot remote_sums[SUM_RING];
static int connected;
static int desynced;
/* Each player's passes between reading their controller and using its input, from player 1's
 * computer (NET_DELAY), which may change them during the game. Only this console's player's matters
 * here: a pass waits for the other console's input for that pass, whenever it was read. */
static u32 input_delays[2];
static u32 have_delays; /* a bit per player */
static int started;     /* NET_START */
/* For NET_LEAD, the NET_LEAD_PASSES passes so far: the least time the other console's input arrived
 * before it was needed (negative: this console waited that long), on how many passes, and how many of
 * those ran long, waiting for it (a hitch on screen, which a longer delay for the other player fixes) or
 * not (this console's own load, which no delay fixes). Measured on lockstep passes, from the second
 * NET_LEAD_PASSES on, except the first after a HORSE run, which waits for the other console to catch up.
 * Then for the pass before this one: when it started, whether it was measured, and how long it waited. */
static s32 least_lead = 0x7FFFFFFF;
static u32 measured_passes;
static u32 waiting_long_passes;
static u32 long_passes;
static u32 last_start;
static int last_measured;
static u32 last_wait;
static u32 last_idle_poll;
/* NET_HOLD: the next pass takes a video frame longer; whether the last one did. */
static int hold;
static int last_held;
static struct net_msg peer_hello;
static int have_peer_hello;
/* Which player this console plays, from its computer (NET_ROLE), before anything is drawn. */
u32 net_local_player;
static int have_role;
static char connected_text[] = "CONNECTED TO ......";
/* Both players' names, from NET_ROLE. */
static char player_names[2][NAME_LENGTH + 1];

static void spin(void) {
    u32 start = cpu_count();
    while (cpu_count() - start < POLL_INTERVAL) {
    }
}

static void compare_sums(u32 index) {
    struct sum_slot *local = &local_sums[index];
    struct sum_slot *remote = &remote_sums[index];
    if (!local->valid || !remote->valid || local->tick != remote->tick) {
        return;
    }
    if (local->hash != remote->hash && !desynced) {
        desynced = 1;
        isv_printf("net: desync at tick %u: player %u hash %x, player %u hash %x\n", local->tick,
                   LOCAL_PLAYER + 1, local->hash, REMOTE_PLAYER + 1, remote->hash);
    }
    local->valid = 0;
    remote->valid = 0;
}

static void receive(void) {
    struct net_msg msg;
    while (link_recv(&msg)) {
        if (msg.type == NET_INPUT || msg.type == NET_SOLO_INPUT) {
            int solo = msg.type == NET_SOLO_INPUT;
            struct input_slot *slot = &(solo ? solo_inputs : remote_inputs)[msg.pass % INPUT_RING];
            if (!solo && msg.value > remote_pass) {
                remote_pass = msg.value;
            }
            if (solo && msg.pass > solo_latest) {
                solo_latest = msg.pass;
            }
            slot->pass = msg.pass;
            slot->valid = 1;
            slot->arrived = cpu_count();
            slot->pad.button = msg.button;
            slot->pad.stick_x = msg.stick_x;
            slot->pad.stick_y = msg.stick_y;
            slot->pad.errnum = 0;
        } else if (msg.type == NET_SUM) {
            u32 index = msg.pass % SUM_RING;
            remote_sums[index].tick = msg.pass;
            remote_sums[index].hash = msg.value;
            remote_sums[index].valid = 1;
            compare_sums(index);
        } else if (msg.type == NET_HELLO) {
            peer_hello = msg;
            have_peer_hello = 1;
        } else if (msg.type == NET_START) {
            started = 1;
        } else if (msg.type == NET_DELAY) {
            if (msg.player > 1 || msg.value > NET_MAX_INPUT_DELAY) {
                isv_printf("net: can't use input delay %u for player %u\n", msg.value, msg.player + 1);
            } else {
                input_delays[msg.player] = msg.value;
                have_delays |= 1u << msg.player;
                isv_printf("net: player %u input delay %u\n", msg.player + 1, msg.value);
            }
        } else if (msg.type == NET_HOLD) {
            if (msg.player == LOCAL_PLAYER) {
                hold = 1;
                isv_printf("net: holding back a frame at pass %u\n", current_pass);
            }
        } else if (msg.type == NET_ROLE) {
            net_local_player = msg.player;
            have_role = 1;
            for (u32 own = 0; own < 2 && net_local_player <= 1; own++) { /* connect() refuses others */
                const u8 *name = (const u8 *)&msg + (own ? NET_ROLE_OWN_NAME : NET_ROLE_NAME);
                char *to = player_names[own ? LOCAL_PLAYER : REMOTE_PLAYER];
                u32 length = 0;
                while (length < NAME_LENGTH && name[length] != 0) {
                    to[length] = name[length];
                    length++;
                }
                to[length] = 0;
            }
            char *to = connected_text + sizeof("CONNECTED TO ") - 1;
            const char *from = player_names[REMOTE_PLAYER];
            while ((*to++ = *from++) != 0) {
            }
        } else {
            isv_printf("net: unexpected message type %u\n", msg.type);
        }
    }
}

/* One poll of the link while a pass waits for the other console, since the CPU count `since`. Once the
 * wait has gone on for NOTICE_AFTER, the frozen frame says so (src/notice.c); `drawn` is the notice's
 * state for this wait, 0 at first. Not at power-on, before the game has shown a frame. */
static void wait_poll(u32 since, u32 *drawn) {
    spin();
    receive();
    if (cpu_count() - since >= NOTICE_AFTER) {
        *drawn = notice_waiting(REMOTE_PLAYER + 1, *drawn);
    }
}

static void send(const struct net_msg *msg) {
    while (!link_send(msg)) {
        receive();
        spin();
    }
}

/* Says hello and waits for this console's computer to say which player it plays (NET_ROLE), for the
 * other console's hello, and for the input delays (NET_DELAY, then NET_START). The other console's
 * first inputs may arrive in between, and are kept. Both consoles start their first pass from the same
 * power-on state.
 * The hello goes again every second until something arrives: the computer may connect later, and
 * resetting a SummerCart64's USB link when it does drops what was waiting. */
static void connect(void) {
    /* First, so the screen says something even if the link never comes up. */
    notice_power_on("WAITING TO CONNECT");
    if (!link_init()) {
        notice_power_on("NO SUMMERCART64");
        for (;;) {
            spin();
        }
    }
    struct net_msg hello = { 0 };
    hello.type = NET_HELLO;
    hello.value = NET_PROTOCOL;
    isv_printf("net: waiting to connect\n");

    /* The hello waits its turn without blocking: with no computer reading the link, it may not go
     * out at all. */
    int said_hello = 0;
    u32 said_hello_at = 0;
    int said_waiting = 0;
    while (!have_role || !have_peer_hello || !started) {
        spin();
        receive();
        int heard = have_role || have_peer_hello || started;
        if (!heard && (!said_hello || cpu_count() - said_hello_at >= CPU_COUNT_HZ) && link_send(&hello)) {
            said_hello = 1;
            said_hello_at = cpu_count();
        }
        if (have_role && !said_waiting) {
            said_waiting = 1;
            char text[] = "WAITING FOR PLAYER 0";
            text[sizeof(text) - 2] = '0' + REMOTE_PLAYER + 1;
            notice_power_on(text);
        }
    }
    if (net_local_player > 1 || peer_hello.value != NET_PROTOCOL || !(have_delays & (1u << net_local_player))) {
        isv_printf("net: can't play: player %u, protocol %u here and %u on the other console, input delays %x\n",
                   net_local_player + 1, NET_PROTOCOL, peer_hello.value, have_delays);
        for (;;) {
            spin();
        }
    }
    isv_printf("net: player %u, %s (player %u)\n", LOCAL_PLAYER + 1, connected_text, REMOTE_PLAYER + 1);
    notice_show(connected_text, CONNECTED_PASSES);
}

const char *net_player_name(u32 player) {
    return player_names[player];
}

static void net_connect(void) {
    if (!connected) {
        connect();
        connected = 1;
    }
}

/* `pass` is the pass the input is for; the message also says the pass it was sent from. */
static void send_input(u8 type, OSContPad pad, u32 pass) {
    struct net_msg msg = { 0 };
    msg.type = type;
    msg.button = pad.button;
    msg.stick_x = pad.stick_x;
    msg.stick_y = pad.stick_y;
    msg.pass = pass;
    msg.value = current_pass;
    send(&msg);
}

/* Sends this console's input for the next pass it hasn't sent one for. */
static void send_next_input(OSContPad pad) {
    struct input_slot *slot = &local_inputs[next_input % INPUT_RING];
    slot->pass = next_input;
    slot->valid = 1;
    slot->pad = pad;
    slot->pad.errnum = 0;
    send_input(NET_INPUT, pad, next_input);
    next_input++;
}

/* The input this console sends for `pass`: the controller's, read this pass, or in REPLAY builds the
 * recorded route's for that pass, which keeps a replay the same whatever the delays do. */
static OSContPad input_for(OSContPad local, u32 pass) {
#ifdef REPLAY
    (void)local;
    return hook_replay_input(pass);
#else
    (void)pass;
    return local;
#endif
}

/* Sends this pass's input for the pass this console's player's delay puts it on. Every pass gets
 * exactly one input whatever the delay does, so both consoles still use the same ones: when the delay
 * goes up, this input goes for the pass skipped too, and when it goes down, this pass's slot is
 * already taken, so it isn't sent and its buttons go with the next one (a press isn't lost). */
static void send_local(OSContPad local, u32 pass) {
    u32 later = pass + input_delays[LOCAL_PLAYER];
    if (pass == 0) {
        OSContPad none = { 0 };
        while (next_input < later) {
            send_next_input(none); /* nobody has input before the first pass read */
        }
    }
    if (later < next_input) {
        skipped_buttons |= local.button;
        return;
    }
    local.button |= skipped_buttons;
    skipped_buttons = 0;
    while (next_input <= later) {
        send_next_input(input_for(local, next_input));
    }
}

/* Sends what was measured over the last NET_LEAD_PASSES passes (`window`: the first pass /
 * NET_LEAD_PASSES) and starts over. */
static void report_lead(u32 window) {
    struct net_msg msg = { 0 };
    msg.type = NET_LEAD;
    msg.player = LOCAL_PLAYER;
    msg.button = measured_passes;
    msg.stick_x = waiting_long_passes;
    msg.stick_y = long_passes;
    msg.pass = window;
    msg.value = least_lead;
    send(&msg);
    least_lead = 0x7FFFFFFF;
    measured_passes = waiting_long_passes = long_passes = 0;
}

/* At the start of a pass: how long the last one took, if it was measured, and the report when that
 * was the last of NET_LEAD_PASSES. */
static void measure_last_pass(u32 pass, u32 start) {
    if (last_measured) {
        u32 length = start - last_start - (last_held ? FRAME_COUNT : 0);
        if (length > LONG_PASS) {
            if (length - last_wait <= LONG_PASS) {
                waiting_long_passes++; /* it would have been on time without the wait */
            } else {
                long_passes++;
            }
        }
    }
    if (pass != 0 && pass % NET_LEAD_PASSES == 0) {
        report_lead(pass / NET_LEAD_PASSES - 1);
    }
    last_start = start;
    last_measured = 0;
    last_held = 0;
}

void net_idle(void) {
    if (connected && cpu_count() - last_idle_poll >= IDLE_POLL_INTERVAL) {
        last_idle_poll = cpu_count();
        receive();
    }
}

#ifdef MODES
/* A pass only `player` plays (src/modes.c: a HORSE run). Their console plays it at once with its
 * controller's input, as offline, and sends that; the other console replays it as it arrives, a little
 * behind, which only its picture shows. The other player's pad is empty on both. The leading console
 * stays within SOLO_LEAD passes of the other, whose lockstep inputs say which pass it sent them from:
 * both keep exchanging those, so the passes after the run have theirs. */
static void solo_pass(OSContPad local, OSContPad pads[2], u32 pass, u32 player, u32 start) {
    u32 drawn = 0;
    if (player == LOCAL_PLAYER) {
        while (remote_pass + SOLO_LEAD < pass) {
            wait_poll(start, &drawn);
        }
        pads[LOCAL_PLAYER] = local;
        pads[LOCAL_PLAYER].errnum = 0;
        send_input(NET_SOLO_INPUT, local, pass);
    } else {
        struct input_slot *slot = &solo_inputs[pass % INPUT_RING];
        while (!(slot->valid && slot->pass == pass)) {
            wait_poll(start, &drawn);
        }
        pads[REMOTE_PLAYER] = slot->pad;
        slot->valid = 0;
        following = 1;
        if (solo_latest - pass > solo_most_behind) {
            solo_most_behind = solo_latest - pass;
        }
    }
    solo_passes++;
    if (drawn != 0) {
        notice_show(connected_text, CONNECTED_PASSES); /* the wait was long enough to show */
    }
}
#endif

u32 net_pace_frames(void) {
    receive();
    struct input_slot *ahead = &solo_inputs[(current_pass + SOLO_HURRY) % INPUT_RING];
    if (following && ahead->valid && ahead->pass == current_pass + SOLO_HURRY) {
        return 0;
    }
    if (hold) {
        hold = 0;
        last_held = 1;
        return TICK_FRAMES_PER_PASS + 1;
    }
    return TICK_FRAMES_PER_PASS;
}

void net_pass(OSContPad local, OSContPad pads[2], u32 pass) {
    u32 start = cpu_count();
    net_connect();
    current_pass = pass;
    following = 0;
    measure_last_pass(pass, start);
    send_local(local, pass);

    OSContPad none = { 0 };
    pads[LOCAL_PLAYER] = none;
    pads[REMOTE_PLAYER] = none;
    receive();
    s32 solo = -1;
#ifdef MODES
    solo = modes_solo_player();
    if (solo >= 0) {
        solo_pass(local, pads, pass, solo, start);
    }
#endif
    if (solo < 0) {
        pads[LOCAL_PLAYER] = local_inputs[pass % INPUT_RING].pad;
        struct input_slot *remote = &remote_inputs[pass % INPUT_RING];
        u32 needed = cpu_count();
        u32 drawn = 0;
        while (!(remote->valid && remote->pass == pass)) {
            wait_poll(start, &drawn);
        }
        if (drawn != 0) {
            notice_show(connected_text, CONNECTED_PASSES); /* the wait was long enough to show */
        }
        pads[REMOTE_PLAYER] = remote->pad;
        remote->valid = 0;
        if (pass >= NET_LEAD_PASSES && solo_passes == 0) {
            s32 lead = (s32)(needed - remote->arrived); /* negative when it arrived during the wait */
            if (lead < least_lead) {
                least_lead = lead;
            }
            measured_passes++;
            last_measured = 1;
            last_wait = lead < 0 ? (u32)-lead : 0;
        }
    }
    if (solo < 0 && solo_passes != 0) {
        /* The first pass in lockstep again: the leading console has waited for the other to catch up. */
        isv_printf("net: %u solo passes, at most %u behind; then waited %u ms\n", solo_passes,
                   solo_most_behind, (cpu_count() - start) / (CPU_COUNT_HZ / 1000));
        solo_passes = solo_most_behind = 0;
    }
    tick_waited(cpu_count() - start); /* mostly waiting for the other console */
    perf_add(PERF_NET, cpu_count() - start);
}

void net_check_sum(u16 tick, u32 hash) {
    if (!connected) {
        return;
    }
    u32 index = tick % SUM_RING;
    local_sums[index].tick = tick;
    local_sums[index].hash = hash;
    local_sums[index].valid = 1;
    struct net_msg msg = { 0 };
    msg.type = NET_SUM;
    msg.pass = tick;
    msg.value = hash;
    send(&msg);
    compare_sums(index);
}
#endif
