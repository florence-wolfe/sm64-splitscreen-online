/* The link in Ares: a mailbox in RAM that nothing else uses (docs/hack-notes.md), which
 * the app (netplay/app/src/console.rs) reads and writes with Ares's debug server. Both sides
 * use the uncached address, so neither depends on the CPU's data cache being written back.
 *
 * Two rings of 16-byte messages, each with a free-running head (messages written) and tail (messages
 * taken): "out" is written here and emptied by the computer, "in" the other way round. Each side writes a
 * message before the head that publishes it, and reads the head before the message. The counters come
 * first so the computer reads them in one go; the layout is repeated in netplay/app/src/console.rs. */
#if defined(NET) && !defined(LINK_SC64)
#include "link.h"

#define LINK_MAILBOX 0xA0270000 /* uncached 0x80270000 */
#define LINK_MAGIC 0x4C4E4B31   /* "LNK1": written last, so the computer knows the rings are reset */
#define LINK_SLOTS 64
#define MSG_WORDS 4

struct link_mailbox {
    u32 magic;
    u32 out_head;
    u32 out_tail;
    u32 in_head;
    u32 in_tail;
    u32 unused[3];
    u32 out[LINK_SLOTS][MSG_WORDS];
    u32 in[LINK_SLOTS][MSG_WORDS];
};

static volatile struct link_mailbox *const mailbox = (volatile struct link_mailbox *)LINK_MAILBOX;

int link_init(void) {
    mailbox->magic = 0;
    mailbox->out_head = 0;
    mailbox->out_tail = 0;
    mailbox->in_head = 0;
    mailbox->in_tail = 0;
    mailbox->magic = LINK_MAGIC;
    return 1;
}

int link_send(const struct net_msg *msg) {
    u32 head = mailbox->out_head;
    if (head - mailbox->out_tail >= LINK_SLOTS) {
        return 0;
    }
    const u32 *words = (const u32 *)msg;
    for (u32 i = 0; i < MSG_WORDS; i++) {
        mailbox->out[head % LINK_SLOTS][i] = words[i];
    }
    mailbox->out_head = head + 1;
    return 1;
}

int link_recv(struct net_msg *msg) {
    u32 tail = mailbox->in_tail;
    if (tail == mailbox->in_head) {
        return 0;
    }
    u32 *words = (u32 *)msg;
    for (u32 i = 0; i < MSG_WORDS; i++) {
        words[i] = mailbox->in[tail % LINK_SLOTS][i];
    }
    mailbox->in_tail = tail + 1;
    return 1;
}
#endif
