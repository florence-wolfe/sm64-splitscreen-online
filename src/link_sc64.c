/* The link on a SummerCart64: USB to the computer, through the cartridge's own commands (SummerCart64
 * docs 01_memory_map.md, 02_n64_commands.md). The cartridge has an 8 KiB buffer that the N64 reaches
 * over the PI: data from the computer is copied into its first half (USB_READ), and data for the
 * computer is sent from its second half (USB_WRITE).
 *
 * The cartridge drops data from the computer that the N64 hasn't taken within a second (a level load
 * comes close), and tells only the computer. So the computer numbers its messages: each packet from it
 * is the first message's number, then the messages; each packet from here is the number of the next
 * message expected, then one message. From that number the computer resends what was dropped, and
 * here messages already had are skipped.
 *
 * The PI is shared with the game's DMAs, so every access goes through src/pi.h. */
#if defined(NET) && defined(LINK_SC64)
#include "link.h"
#include "isviewer.h"
#include "pi.h"

#define UNCACHED(pi) (0xA0000000 | (pi))

#define SC64_SCR UNCACHED(0x1FFF0000)
#define SC64_DATA0 UNCACHED(0x1FFF0004)
#define SC64_DATA1 UNCACHED(0x1FFF0008)
#define SC64_IDENTIFIER UNCACHED(0x1FFF000C)
#define SC64_KEY UNCACHED(0x1FFF0010)
#define SCR_BUSY (1u << 31)
#define SCR_ERROR (1u << 30)
#define SC64_ID 0x53437632 /* "SCv2" */
#define SC64_UNLOCK_1 0x5F554E4C
#define SC64_UNLOCK_2 0x4F434B5F

#define CMD_USB_READ 'm'
#define CMD_USB_WRITE 'M'
#define CMD_USB_READ_STATUS 'u'
#define CMD_USB_WRITE_STATUS 'U'
#define USB_BUSY (1u << 31)
#define USB_TYPE 'N' /* our packets' USB data type */

#define RX_BUFFER 0x1FFE0000 /* the cartridge's buffer, as the PI addresses it */
#define TX_BUFFER 0x1FFE1000
#define RX_BUFFER_SIZE 0x1000
#define RX_MAX 64 /* messages per packet from the computer */
/* A command the cartridge hasn't finished in this long has failed. */
#define COMMAND_TIMEOUT (CPU_COUNT_HZ / 20) /* 50 ms */

/* Runs a cartridge command and returns its two results; 0 if it failed or didn't finish. */
static int command(u32 id, u32 arg0, u32 arg1, u32 result[2]) {
    pi_write32(SC64_DATA0, arg0);
    pi_write32(SC64_DATA1, arg1);
    pi_write32(SC64_SCR, id);
    u32 start = cpu_count();
    u32 scr;
    do {
        scr = pi_read32(SC64_SCR);
        if (cpu_count() - start > COMMAND_TIMEOUT) {
            return 0;
        }
    } while (scr & SCR_BUSY);
    if (scr & SCR_ERROR) {
        return 0;
    }
    result[0] = pi_read32(SC64_DATA0);
    result[1] = pi_read32(SC64_DATA1);
    return 1;
}

static u32 in_next; /* the number of the next message expected from the computer */
static struct net_msg received[RX_MAX];
static u32 received_count;
static u32 received_taken;

/* The cartridge's registers are locked at power-on and reset. */
int link_init(void) {
    pi_write32(SC64_KEY, 0);
    pi_write32(SC64_KEY, SC64_UNLOCK_1);
    pi_write32(SC64_KEY, SC64_UNLOCK_2);
    u32 id = pi_read32(SC64_IDENTIFIER);
    if (id != SC64_ID) {
        isv_printf("net: no SummerCart64 (identifier %x)\n", id);
        return 0;
    }
    in_next = 0;
    received_count = 0;
    received_taken = 0;
    return 1;
}

int link_send(const struct net_msg *msg) {
    u32 status[2];
    if (!command(CMD_USB_WRITE_STATUS, 0, 0, status) || (status[0] & USB_BUSY)) {
        return 0; /* the last packet is still going out */
    }
    const u32 *words = (const u32 *)msg;
    pi_write32(UNCACHED(TX_BUFFER), in_next);
    for (u32 i = 0; i < 4; i++) {
        pi_write32(UNCACHED(TX_BUFFER) + 4 + 4 * i, words[i]);
    }
    command(CMD_USB_WRITE, TX_BUFFER, (USB_TYPE << 24) | 20, status);
    return 1;
}

/* Takes the packet waiting from the computer, if any, keeping the messages not had yet. */
static void take_packet(void) {
    u32 status[2];
    if (!command(CMD_USB_READ_STATUS, 0, 0, status) || status[1] == 0) {
        return;
    }
    u32 type = status[0] & 0xFF;
    u32 length = status[1] & 0xFFFFFF;
    if (length > RX_BUFFER_SIZE) {
        length = RX_BUFFER_SIZE; /* the computer never sends that much */
    }
    if (!command(CMD_USB_READ, RX_BUFFER, length, status)) {
        return;
    }
    do {
        command(CMD_USB_READ_STATUS, 0, 0, status);
    } while (status[0] & USB_BUSY);
    if (type != USB_TYPE || length < 4 || (length - 4) % sizeof(struct net_msg) != 0) {
        isv_printf("net: unexpected USB packet type %u length %u\n", type, length);
        return;
    }
    u32 first = pi_read32(UNCACHED(RX_BUFFER));
    u32 count = (length - 4) / sizeof(struct net_msg);
    received_count = 0;
    received_taken = 0;
    for (u32 i = 0; i < count && received_count < RX_MAX; i++) {
        if (first + i != in_next) {
            continue; /* had it already (a resend), or after a dropped packet that will come again */
        }
        u32 *words = (u32 *)&received[received_count++];
        for (u32 w = 0; w < 4; w++) {
            words[w] = pi_read32(UNCACHED(RX_BUFFER) + 4 + 16 * i + 4 * w);
        }
        in_next++;
    }
}

int link_recv(struct net_msg *msg) {
    if (received_taken == received_count) {
        take_packet();
    }
    if (received_taken == received_count) {
        return 0;
    }
    *msg = received[received_taken++];
    return 1;
}
#endif
