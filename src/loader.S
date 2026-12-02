/* Boot-time loader. tools/patch_rom.py places it in dead code at the end of the game loop and points
 * the game's one call to load_engine_code_segment here. It runs that function, then copies the blob
 * from ROM into its reserved RAM. BLOB_RAM, BLOB_ROM and BLOB_SIZE come from the Makefile.
 * Every value loaded in a delay slot must fit in one instruction; --fatal-warnings enforces that. */
    .set noreorder
    .set noat
    .text
    .globl loader
loader:
    addiu $sp, $sp, -0x18
    sw    $ra, 0x14($sp)
    jal   load_engine_code_segment
    nop

    /* dma_read(dest, romStart, romEnd) */
    li    $a0, BLOB_RAM
    li    $a1, BLOB_ROM
    jal   dma_read
    li    $a2, BLOB_ROM + BLOB_SIZE

    /* dma_read only invalidates the data cache; stale instruction-cache lines must go too. BLOB_SIZE
     * takes two instructions, so it goes first; the cave has room for 18 in all. */
    li    $a1, BLOB_SIZE
    lui   $a0, %hi(BLOB_RAM)
    jal   osInvalICache
    addiu $a0, $a0, %lo(BLOB_RAM)

    lw    $ra, 0x14($sp)
    jr    $ra
    addiu $sp, $sp, 0x18
