/* Links the hook code at its reserved RAM. BLOB_RAM and BLOB_SIZE come from the Makefile. The ROM
 * image pads the blob with zeros up to BLOB_SIZE, so .bss is zero once the loader has copied it. */
OUTPUT_ARCH(mips)
ENTRY(hook_controller_read)
INCLUDE hack.ld

SECTIONS
{
    . = BLOB_RAM;
    .text : { *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) *(.sdata .sdata.*) }
    .bss : { *(.bss .bss.*) *(.sbss .sbss.*) *(COMMON) }
    __blob_end = .;
    /DISCARD/ : { *(.MIPS.abiflags) *(.reginfo) *(.pdr) *(.comment) *(.gnu.attributes) *(.mdebug.*) }
}

ASSERT(__blob_end - BLOB_RAM <= BLOB_SIZE, "blob does not fit in its reserved RAM")
