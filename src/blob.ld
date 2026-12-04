/* Links the hook code at its reserved RAM. BLOB_RAM and BLOB_SIZE come from the Makefile. The ROM
 * image pads the blob with zeros up to BLOB_SIZE, so .bss is zero once the loader has copied it. */
OUTPUT_ARCH(mips)
ENTRY(hook_controller_read)
INCLUDE hack.ld

SECTIONS
{
    . = BLOB_RAM;
    /* First, so its address doesn't move with the code: data game objects point at (src/signs.c's
     * behaviors), which the state hashes take in, so builds with different code still hash alike. */
    .fixed : { *(.fixed) }
    .text : { *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) *(.sdata .sdata.*) }
    .bss : { *(.bss .bss.*) *(.sbss .sbss.*) *(COMMON) }
    __blob_end = .;
    /DISCARD/ : { *(.MIPS.abiflags) *(.reginfo) *(.pdr) *(.comment) *(.gnu.attributes) *(.mdebug.*) }
}

ASSERT(__blob_end - BLOB_RAM <= BLOB_SIZE, "blob does not fit in its reserved RAM")
