/* Single-word reads and writes on the cartridge bus (PI), for addresses in its uncached range
 * (0xA5000000 and up: the cartridge's ROM, its registers). The bus is shared with the game's DMAs
 * (audio streams from ROM), so each access waits for it to be idle, with interrupts off so that no
 * thread can start a DMA in between. */
#pragma once

#include "cpu.h"

#define PI_STATUS (*(volatile u32 *)0xA4600010)
#define PI_STATUS_BUSY 3 /* DMA busy | IO busy */

static inline u32 pi_read32(u32 address) {
    u32 sr = cpu_disable_interrupts();
    while (PI_STATUS & PI_STATUS_BUSY) {
    }
    u32 value = *(volatile u32 *)address;
    cpu_restore_interrupts(sr);
    return value;
}

static inline void pi_write32(u32 address, u32 value) {
    u32 sr = cpu_disable_interrupts();
    while (PI_STATUS & PI_STATUS_BUSY) {
    }
    *(volatile u32 *)address = value;
    while (PI_STATUS & PI_STATUS_BUSY) {
    }
    cpu_restore_interrupts(sr);
}
