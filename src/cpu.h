/* VR4300 coprocessor-0 helpers. */
#pragma once

#include "hack.h"

/* CP0 Count runs at half the 93.75 MHz CPU clock. */
#define CPU_COUNT_HZ 46875000u

static inline u32 cpu_count(void) {
    u32 count;
    __asm__ volatile("mfc0 %0, $9" : "=r"(count));
    return count;
}

/* Clears Status.IE and returns the previous Status for cpu_restore_interrupts. */
static inline u32 cpu_disable_interrupts(void) {
    u32 sr;
    __asm__ volatile("mfc0 %0, $12" : "=r"(sr));
    __asm__ volatile("mtc0 %0, $12\n\tnop\n\tnop" : : "r"(sr & ~1u) : "memory");
    return sr;
}

static inline void cpu_restore_interrupts(u32 sr) {
    __asm__ volatile("mtc0 %0, $12\n\tnop\n\tnop" : : "r"(sr) : "memory");
}
