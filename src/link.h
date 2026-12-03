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
    NET_START = 4, /* from this console's computer, before play: value is the input delay */
    NET_ROLE = 5,  /* from this console's computer, before play: player is this console's player, the 6
                    * bytes from NET_ROLE_NAME the other player's name, and the 6 from NET_ROLE_OWN_NAME
                    * this console's player's (upper case, 0-padded) */
    NET_SOLO_INPUT = 6, /* the input of a pass only this console's player plays, used at once (src/net.c) */
};

#define NET_ROLE_NAME 2
#define NET_ROLE_OWN_NAME 8

struct net_msg {
    u8 type;
    u8 player;  /* ROLE: this console's player index */
    u16 button; /* INPUT, SOLO_INPUT */
    s8 stick_x; /* INPUT, SOLO_INPUT */
    s8 stick_y; /* INPUT, SOLO_INPUT */
    u16 unused;
    u32 pass;   /* INPUT, SOLO_INPUT: the pass the input is for; SUM: the logic tick */
    u32 value;  /* HELLO: protocol version; SUM: the state hash; START: the input delay */
};

_Static_assert(sizeof(struct net_msg) == 16, "net_msg is four words (src/link_ares.c)");

/* Returns 0 when there's no link to use (no SummerCart64). */
int link_init(void);
/* Returns 0 when the outgoing queue is full. */
int link_send(const struct net_msg *msg);
/* Returns 0 when no message has arrived. */
int link_recv(struct net_msg *msg);
