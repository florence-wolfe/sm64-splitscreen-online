/* The link between this console and the computer that relays its messages to the other console.
 * Messages arrive in order and none are lost; the computer side deals with the internet. In Ares the
 * link is a mailbox in RAM that the computer reads and writes through Ares's debug server
 * (src/link_ares.c); on a SummerCart64 it is USB (src/link_sc64.c). */
#pragma once

#include "hack.h"

enum net_msg_type {
    NET_HELLO = 1,
    NET_INPUT = 2,
    NET_SUM = 3,
    NET_START = 4, /* from this console's computer, before play, after both players' NET_DELAY */
    NET_ROLE = 5,  /* from this console's computer, before play: player is this console's player, the 6
                    * bytes from NET_ROLE_NAME the other player's name, and the 6 from NET_ROLE_OWN_NAME
                    * this console's player's (upper case, 0-padded) */
    NET_SOLO_INPUT = 6, /* the input of a pass only this console's player plays, used at once (src/net.c) */
    NET_LEAD = 7,  /* to the computers, every NET_LEAD_PASSES passes: how early the other console's inputs
                    * arrived (src/net.c), for their choice of input delays */
    NET_DELAY = 8, /* from this console's computer, before play and whenever it changes: a player's input
                    * delay */
    NET_HOLD = 9,  /* from this console's computer: the player whose console holds its next pass a video
                    * frame longer, to line the consoles' passes up with the network (src/net.c) */
};

#define NET_ROLE_NAME 2
#define NET_ROLE_OWN_NAME 8
/* The passes each NET_LEAD covers: a second. */
#define NET_LEAD_PASSES 30

struct net_msg {
    u8 type;
    u8 player;  /* ROLE: this console's player index; LEAD: the sender's player; DELAY: whose delay;
                 * HOLD: whose console */
    u16 button; /* INPUT, SOLO_INPUT; LEAD: the passes measured */
    s8 stick_x; /* INPUT, SOLO_INPUT; LEAD: of those, how many ran long waiting for the input */
    s8 stick_y; /* INPUT, SOLO_INPUT; LEAD: of those, how many ran long without waiting */
    u16 unused;
    u32 pass;   /* INPUT, SOLO_INPUT: the pass the input is for; SUM: the logic tick; LEAD: which
                 * NET_LEAD_PASSES passes it covers (the first pass / NET_LEAD_PASSES) */
    u32 value;  /* HELLO: protocol version; INPUT, SOLO_INPUT: the sender's pass when it sent the input;
                 * SUM: the state hash; LEAD: the least time an input arrived before it was needed, in CPU
                 * counts (signed: negative is a wait); DELAY: the input delay */
};

_Static_assert(sizeof(struct net_msg) == 16, "net_msg is four words (src/link_ares.c)");

/* Returns 0 when there's no link to use (no SummerCart64). */
int link_init(void);
/* Returns 0 when the outgoing queue is full. */
int link_send(const struct net_msg *msg);
/* Returns 0 when no message has arrived. */
int link_recv(struct net_msg *msg);
