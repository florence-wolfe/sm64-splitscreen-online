/* Links loader.S at its final address. LOADER_RAM and LOADER_MAX come from the Makefile. */
OUTPUT_ARCH(mips)
INCLUDE hack.ld

SECTIONS
{
    . = LOADER_RAM;
    .text : { *(.text) }
    /DISCARD/ : { *(*) }
}

ASSERT(SIZEOF(.text) <= LOADER_MAX, "loader does not fit in the dead code it replaces")
