#ifdef NET
#include "net.h"
#include "cpu.h"
#include "isviewer.h"
#include "link.h"
#include "modes.h"
#include "notice.h"
#include "perf.h"
#include "view.h"

/* Both consoles must agree on this (checked when they connect). */
#define NET_PROTOCOL 5
#define REMOTE_PLAYER (1 - LOCAL_PLAYER)

/* Inputs are kept by pass in rings this long. The other console can be up to the input delay ahead,
 * and sends its input the input delay ahead of its own pass. */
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
/* A wait this long says so on screen. */
#define NOTICE_AFTER (CPU_COUNT_HZ / 2) /* 0.5 s */
/* "CONNECTED TO <name>" stays this many passes. */
#define CONNECTED_PASSES 90 /* 3 s */
#define NAME_LENGTH 6

struct input_slot {
    u32 pass;
    u32 valid;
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
/* The latest pass the other console has sent its (lockstep) input for: its own pass plus the delay. */
static u32 remote_seen;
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
/* Passes between reading a controller and using its input, chosen by the computers from the ping
 * (NET_START) and the same on both consoles. */
static u32 input_delay;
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
            if (!solo && msg.pass > remote_seen) {
                remote_seen = msg.pass;
            }
            if (solo && msg.pass > solo_latest) {
                solo_latest = msg.pass;
            }
            slot->pass = msg.pass;
            slot->valid = 1;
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
            input_delay = msg.value;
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
 * other console's hello, and for the input delay (NET_START). The other console's first inputs may
 * arrive in between, and are kept. Both consoles start their first pass from the same power-on state.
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
    while (!have_role || !have_peer_hello || input_delay == 0) {
        spin();
        receive();
        int heard = have_role || have_peer_hello || input_delay != 0;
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
    if (net_local_player > 1 || peer_hello.value != NET_PROTOCOL || input_delay > NET_MAX_INPUT_DELAY) {
        isv_printf("net: can't play: player %u, protocol %u here and %u on the other console, input delay %u\n",
                   net_local_player + 1, NET_PROTOCOL, peer_hello.value, input_delay);
        for (;;) {
            spin();
        }
    }
    isv_printf("net: player %u, %s (player %u), input delay %u\n", LOCAL_PLAYER + 1, connected_text,
               REMOTE_PLAYER + 1, input_delay);
    notice_show(connected_text, CONNECTED_PASSES);
}

const char *net_player_name(u32 player) {
    return player_names[player];
}

u32 net_connect(void) {
    if (!connected) {
        connect();
        connected = 1;
    }
    return input_delay;
}

static void send_input(u8 type, OSContPad pad, u32 pass) {
    struct net_msg msg = { 0 };
    msg.type = type;
    msg.button = pad.button;
    msg.stick_x = pad.stick_x;
    msg.stick_y = pad.stick_y;
    msg.pass = pass;
    send(&msg);
}

#ifdef MODES
/* A pass only `player` plays (src/modes.c: a HORSE run). Their console plays it at once with its
 * controller's input, as offline, and sends that; the other console replays it as it arrives, a little
 * behind, which only its picture shows. The other player's pad is empty on both. The leading console
 * stays within SOLO_LEAD passes of the other, which the other's lockstep inputs place: both keep
 * exchanging those, so the passes after the run have theirs. */
static void solo_pass(OSContPad local, OSContPad pads[2], u32 pass, u32 player, u32 start) {
    u32 drawn = 0;
    if (player == LOCAL_PLAYER) {
        while (remote_seen + SOLO_LEAD < pass + input_delay) {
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

int net_hurry(void) {
    if (!following) {
        return 0;
    }
    receive();
    struct input_slot *ahead = &solo_inputs[(current_pass + SOLO_HURRY) % INPUT_RING];
    return ahead->valid && ahead->pass == current_pass + SOLO_HURRY;
}

void net_pass(OSContPad local, OSContPad pads[2], u32 pass) {
    u32 start = cpu_count();
    net_connect();
    current_pass = pass;
    following = 0;

    u32 later = pass + input_delay;
    struct input_slot *slot = &local_inputs[later % INPUT_RING];
    slot->pass = later;
    slot->valid = 1;
    slot->pad = local;
    slot->pad.errnum = 0;
    send_input(NET_INPUT, local, later);

    /* Nobody has input for the first input_delay passes. */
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
    if (solo < 0 && pass >= input_delay) {
        pads[LOCAL_PLAYER] = local_inputs[pass % INPUT_RING].pad;
        struct input_slot *remote = &remote_inputs[pass % INPUT_RING];
        u32 drawn = 0;
        while (!(remote->valid && remote->pass == pass)) {
            wait_poll(start, &drawn);
        }
        if (drawn != 0) {
            notice_show(connected_text, CONNECTED_PASSES); /* the wait was long enough to show */
        }
        pads[REMOTE_PLAYER] = remote->pad;
        remote->valid = 0;
    }
    if (solo < 0 && solo_passes != 0) {
        /* The first pass in lockstep again: the leading console has waited for the other to catch up. */
        isv_printf("net: %u solo passes, at most %u behind; then waited %u ms\n", solo_passes,
                   solo_most_behind, (cpu_count() - start) / (CPU_COUNT_HZ / 1000));
        solo_passes = solo_most_behind = 0;
    }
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
