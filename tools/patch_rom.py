#!/usr/bin/env python3
"""Builds the online ROM from Kaze's SM64 Splitscreen Multiplayer ROM.

Every patch checks the bytes it replaces first, so a different base ROM fails instead of producing a
broken ROM. Addresses are documented in docs/hack-notes.md.
"""
import argparse
import struct
import sys
import zlib

BASEROM_CRC32 = 0x2DA17419  # target CRC32 recorded in Kaze's .bps
ROM_SIZE = 0x800000
VANILLA_CRC32 = 0x3CE60709  # Super Mario 64 (USA): source CRC32 recorded in Kaze's .bps
# Vanilla's segment 2 (HUD font among it), MIO0-compressed. Kaze's has a Z where vanilla's D was, so net
# and local builds carry this copy and src/notice.c unpacks vanilla's D from it. The release patch, made
# from the vanilla ROM, copies it from the player's own ROM.
VANILLA_SEGMENT_2 = (0x108A40, 0x114750)
# Kaze's credit on the title screens ("Kade": his HUD font has a Z where the D was), blanked in net and
# local builds.
CREDIT = b"By Kade Emanuar\0"
CREDITS = (0xCE278, 0xCF2D0)
# The crash screen's request, under the register dump.
CRASH_REQUEST = (0xCDD2C, b"SEND THIS SCREEN TO KAZE!\0", b"SEND THIS SCREEN TO FLO!\0")

# (start vram, end vram, rom offset of start). The boot code copies the main segment from ROM 0x1000
# to the hack's entry point; load_engine_code_segment copies the engine segment at boot.
SEGMENTS = (
    (0x80151000, 0x80222780, 0x1000),   # main
    (0x80283800, 0x80293C90, 0xD2780),  # engine
    (0x8041E000, 0x804587C0, 0x22E9B0), # the file select's code, with Goddard's (DMA'd when it loads)
)

# RAM that no code or pointer in the ROM references: above the boot code's 1 MiB copy (which also
# covers libultra's variables) and below the engine segment. Taking memory from the main pool instead
# breaks the title screen (see docs/hack-notes.md).
FREE_RAM_START = 0x80251000
FREE_RAM_END = 0x80283800

LOADER_CALL = 0x80151798  # jal load_engine_code_segment, in the boot thread
LOAD_ENGINE_CODE_SEGMENT = 0x8017A8BC

# (call site, the function it calls now, the blob function to call instead).
CALL_HOOKS = (
    (0x80153C64, 0x8020BA54, "hook_controller_read"),       # game loop: osContGetReadData
    (0x80153C80, 0x80289CAC, "hook_level_script_execute"),  # game loop
    (0x80153C88, 0x80152A78, "hook_display_and_vsync"),     # game loop
    (0x80289E08, 0x8017C874, "hook_render_game"),           # level_script_execute (engine segment)
)

# Single view (src/view.c): render_game always takes its full-screen path, which Kaze uses for some
# cutscenes, instead of drawing one half per pass.
SINGLE_VIEW_WORD_PATCHES = (
    (0x8017C8E0, 0x11E10067, 0x10000067, "render_game: beq t7, at -> b to the full-screen path"),
    # render_hud draws the power meter for player 2 as well; src/hud.c draws only the local one.
    (0x801D5218, 0x0C07526E, 0x00000000, "render_hud: drop player 2's power meter"),
    # render_dl_power_meter places player p's meter at y = y0 / (p + 1) - 19p; use y0 for every player.
    (0x801D45DC, 0x24680001, 0x24080001, "power meter y: addiu t0, v1, 1 -> addiu t0, zero, 1"),
    (0x801D45F0, 0x00034880, 0x00004825, "power meter y: sll t1, v1, 2 -> move t1, zero"),
    (0x801D45F8, 0x01234821, 0x00000000, "power meter y: addu t1, t1, v1 -> nop"),
    (0x801D4604, 0x01234823, 0x00000000, "power meter y: subu t1, t1, v1 -> nop"),
    # Each player's sPowerMeterHUD (0x8021A600, 12 bytes each: s8 animation, s16 x, s16 y) has x 26, the
    # left of a half; vanilla's 140 puts the meter back at the top centre. Its y animation is vanilla's.
    (0x8021A600, 0x0000001A, 0x0000008C, "player 1's power meter x 26 -> 140"),
    (0x8021A60C, 0x0000001A, 0x0000008C, "player 2's power meter x 26 -> 140"),
    # render_hud_coins draws the shared coin count at the right edge on the line between the halves
    # (y 0x67); move it to the top row, at vanilla's x (168, 184, 198), between lives and stars.
    (0x801D4C48, 0x240400FC, 0x240400A8, "coins: coin glyph x 0xFC -> 168"),
    (0x801D4C50, 0x24050067, 0x240500DE, "coins: coin glyph y 0x67 -> 0xDE"),
    (0x801D4C5C, 0x2404010C, 0x240400B8, "coins: cross x 0x10C -> 184"),
    (0x801D4C64, 0x24050067, 0x240500DE, "coins: cross y 0x67 -> 0xDE"),
    (0x801D4C80, 0x2404011A, 0x240400C6, "coins: count x 0x11A -> 198"),
    (0x801D4C84, 0x24050067, 0x240500DE, "coins: count y 0x67 -> 0xDE"),
)

# Single-view HUD (src/hud.c): calls in render_hud.
SINGLE_VIEW_CALL_HOOKS = (
    (0x801D51C0, 0x801D4AC4, "hud_lives"),          # render_hud_mario_lives
    (0x801D5210, 0x801D49B8, "hud_power_meter"),    # render_hud_power_meter(0)
    (0x801D5220, 0x801D4F28, "hud_camera_status"),  # render_hud_camera_status
)

# Net and local builds (src/notice.c): display_and_vsync's two osViSwapBuffer calls, so text can be drawn
# into each finished frame before it's shown.
NOTICE_CALL_HOOKS = (
    (0x80152B88, 0x8020B930, "notice_swap"),
    (0x80152BB8, 0x8020B930, "notice_swap"),
)

# Game modes (src/modes.c): a HORSE button on the file select screen, next to SCORE, COPY and ERASE.
MODES_CALL_HOOKS = (
    (0x80421014, 0x8019F2D0, "modes_spawn_menu_buttons"),  # menu init: spawn the ERASE button
    (0x80421240, 0x8042104C, "modes_main_menu_clicks"),    # menu loop: check_main_menu_clicked_buttons
    (0x80421C74, 0x801CC1E8, "modes_main_menu_label"),     # print_main_menu_strings: the sound label's x
)

# Fixed ticks (src/tick.c): one logic tick per game-loop pass instead of Kaze's real-time accumulator.
FIXED_TICK_CALL_HOOKS = (
    (0x801563B8, 0x8020CFA0, "tick_play_mode_time"),        # play_mode_normal: osGetTime
)

# (ROM offset, original word, blob function): GEO_SWITCH_CASE commands in the room levels' geo layouts
# whose callback is Kaze's geo_switch_area (0x8019E7B8). src/room.c keeps both players' rooms updated.
FIXED_TICK_DATA_POINTERS = (
    (0x3829B4, 0x8019E7B8, "room_geo_switch_area"),
    (0x3CF6B4, 0x8019E7B8, "room_geo_switch_area"),
    (0x3CFB0C, 0x8019E7B8, "room_geo_switch_area"),
    (0x3CFEC4, 0x8019E7B8, "room_geo_switch_area"),
    (0x3E6774, 0x8019E7B8, "room_geo_switch_area"),
)

# (function address, its first two words, blob function): the function's start becomes a jump to ours
# (same arguments and caller). src/render_state.c.
FIXED_TICK_FUNCTION_REPLACEMENTS = (
    (0x8019E76C, (0x24010001, 0x1481000F), "anim_state_switch"),  # geo_switch_anim_state
)

# (address, original word, blob function): a call placed over an instruction that isn't a call.
FIXED_TICK_CALL_INSERTS = (
    # play_mode_normal's camera block (0x801565F0-0x8015662C) updates only the camera of the view
    # being drawn this pass; tick_update_cameras updates both. a0 = gCurrentArea, still in v0.
    (0x801565F0, 0x91EF5934, "tick_update_cameras"),        # was lbu t7, gSplitscreenView
)

# (address, original word, new word, why).
FIXED_TICK_WORD_PATCHES = (
    # The game loop converts controller input only on passes that draw view 0 (bnez t9, +3 skips the
    # call). With one logic tick per pass, every pass must see fresh input.
    (0x80153C70, 0x17200003, 0x00000000, "convert input every pass"),
    (0x801565F4, 0x3C0B8022, 0x00402025, "camera block: move a0, v0"),
    (0x801565F8, 0x256B4880, 0x1000000D, "camera block: b 0x80156630, past the old updates"),
    (0x801565FC, 0x11E00009, 0x00000000, "camera block: nop"),
)

# Dead code after the game loop's unconditional branch back: 6 nops, the never-reached epilogue, 2 nops.
LOADER_CAVE = 0x80153C98
LOADER_CAVE_ORIGINAL = bytes.fromhex(
    "000000000000000000000000000000000000000000000000"
    "8fbf00348fb000188fb1001c8fb200208fb300248fb400288fb5002c8fb60030"
    "03e0000827bd0038"
    "0000000000000000"
)

CIC_6102_SEED = 0xF8CA4DDC
CRC_START = 0x1000
CRC_END = 0x101000


def rom_offset(vram):
    for start, end, rom in SEGMENTS:
        if start <= vram < end:
            return vram - start + rom
    sys.exit(f"{vram:#x} is not in a segment loaded from ROM")


def read_symbols(path):
    """Parses `nm` output into {name: address}."""
    symbols = {}
    for line in open(path):
        fields = line.split()
        if len(fields) == 3:
            symbols[fields[2]] = int(fields[0], 16)
    return symbols


def jal(call_site, target):
    if (call_site & 0xF0000000) != (target & 0xF0000000):
        sys.exit(f"jal at {call_site:#x} cannot reach {target:#x}")
    return 0x0C000000 | ((target >> 2) & 0x03FFFFFF)


def j(site, target):
    if (site & 0xF0000000) != (target & 0xF0000000):
        sys.exit(f"j at {site:#x} cannot reach {target:#x}")
    return 0x08000000 | ((target >> 2) & 0x03FFFFFF)


def replace(rom, offset, expected, new, what):
    actual = bytes(rom[offset:offset + len(expected)])
    if actual != expected:
        sys.exit(f"{what}: expected {expected.hex()} at ROM {offset:#x}, found {actual.hex()}")
    if len(new) > len(expected):
        sys.exit(f"{what}: {len(new)} bytes do not fit in {len(expected)}")
    rom[offset:offset + len(expected)] = new.ljust(len(expected), b"\0")


def replace_word(rom, vram, expected, new, what):
    replace(rom, rom_offset(vram), struct.pack(">I", expected), struct.pack(">I", new), what)


def cic_6102_crc(rom):
    """The header checksum the console's boot code verifies (CIC-NUS-6102, which SM64 uses)."""
    mask = 0xFFFFFFFF
    t1 = t2 = t3 = t4 = t5 = t6 = CIC_6102_SEED
    for (d,) in struct.iter_unpack(">I", rom[CRC_START:CRC_END]):
        if (t6 + d) & mask < t6:
            t4 = (t4 + 1) & mask
        t6 = (t6 + d) & mask
        t3 ^= d
        r = ((d << (d & 0x1F)) | (d >> (32 - (d & 0x1F)))) & mask
        t5 = (t5 + r) & mask
        t2 = t2 ^ r if t2 > d else t2 ^ t6 ^ d
        t1 = (t1 + (t5 ^ d)) & mask
    return t6 ^ t4 ^ t3, t5 ^ t2 ^ t1


def header_crc(rom):
    return struct.unpack(">II", rom[0x10:0x18])


def check_layout(args):
    if not (FREE_RAM_START <= args.blob_ram and args.blob_ram + args.blob_size <= FREE_RAM_END):
        sys.exit(f"the blob must fit in free RAM {FREE_RAM_START:#x}-{FREE_RAM_END:#x}")
    if args.blob_rom + args.blob_size > ROM_SIZE:
        sys.exit("the blob does not fit in the ROM")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baserom")
    parser.add_argument("loader_bin")
    parser.add_argument("blob_bin")
    parser.add_argument("blob_syms")
    parser.add_argument("out")
    for name in ("blob-ram", "blob-rom", "blob-size", "loader-ram"):
        parser.add_argument(f"--{name}", type=lambda s: int(s, 0), required=True)
    parser.add_argument("--realtime-ticks", action="store_true",
                        help="keep Kaze's real-time logic scheduling")
    parser.add_argument("--single-view", action="store_true",
                        help="draw one player's view full screen instead of the split screen")
    parser.add_argument("--credit", action="store_true",
                        help="blank Kaze's title credit; the crash screen asks for the screen to be sent to Flo")
    parser.add_argument("--notices", action="store_true", help="draw text into frames (src/notice.c)")
    parser.add_argument("--modes", action="store_true", help="game modes: the HORSE button (src/modes.c)")
    parser.add_argument("--vanilla", help="with --notices: the vanilla ROM, for its HUD font")
    parser.add_argument("--vanilla-font-rom", type=lambda s: int(s, 0), help="where its font goes in ROM")
    parser.add_argument("--no-room-fix", action="store_true",
                        help="keep Kaze's room callback (for showing that the room test catches it)")
    args = parser.parse_args()
    check_layout(args)
    if args.loader_ram != LOADER_CAVE:
        sys.exit(f"the loader is linked at {args.loader_ram:#x}, but the cave is at {LOADER_CAVE:#x}")

    rom = bytearray(open(args.baserom, "rb").read())
    if len(rom) != ROM_SIZE or zlib.crc32(rom) != BASEROM_CRC32:
        sys.exit("baserom.z64 is not SM64 Multiplayer Splitscreen: apply Kaze's .bps to "
                 "Super Mario 64 (USA) and use the result")
    if cic_6102_crc(rom) != header_crc(rom):
        sys.exit("checksum self-test failed: our CRC does not match the base ROM's header")

    loader = open(args.loader_bin, "rb").read()
    blob = open(args.blob_bin, "rb").read()
    if len(blob) > args.blob_size:
        sys.exit("the blob is larger than BLOB_SIZE")

    symbols = read_symbols(args.blob_syms)

    replace_word(rom, LOADER_CALL, jal(LOADER_CALL, LOAD_ENGINE_CODE_SEGMENT),
                 jal(LOADER_CALL, LOADER_CAVE), "loader call")
    call_hooks = CALL_HOOKS
    call_inserts = ()
    word_patches = ()
    data_pointers = ()
    replacements = ()
    if not args.realtime_ticks:
        call_hooks += FIXED_TICK_CALL_HOOKS
        call_inserts += FIXED_TICK_CALL_INSERTS
        word_patches += FIXED_TICK_WORD_PATCHES
        replacements += FIXED_TICK_FUNCTION_REPLACEMENTS
        if not args.no_room_fix:
            data_pointers += FIXED_TICK_DATA_POINTERS
    if args.single_view:
        call_hooks += SINGLE_VIEW_CALL_HOOKS
        word_patches += SINGLE_VIEW_WORD_PATCHES
    if args.notices:
        call_hooks += NOTICE_CALL_HOOKS
    if args.modes:
        call_hooks += MODES_CALL_HOOKS

    def blob_function(name):
        if name not in symbols:
            sys.exit(f"the blob has no function {name}")
        return symbols[name]

    for site, original, name in call_hooks:
        replace_word(rom, site, jal(site, original), jal(site, blob_function(name)), f"call to {name}")
    for site, original, name in call_inserts:
        replace_word(rom, site, original, jal(site, blob_function(name)), f"call to {name}")
    for address, original, new, why in word_patches:
        replace_word(rom, address, original, new, why)
    for address, (first, second), name in replacements:
        replace(rom, rom_offset(address), struct.pack(">II", first, second),
                struct.pack(">II", j(address, blob_function(name)), 0), f"replace function with {name}")
    for offset, original, name in data_pointers:
        replace(rom, offset, struct.pack(">I", original), struct.pack(">I", blob_function(name)),
                f"geo layout pointer to {name}")
    replace(rom, rom_offset(LOADER_CAVE), LOADER_CAVE_ORIGINAL, loader, "loader")
    replace(rom, args.blob_rom, b"\xff" * args.blob_size, blob, "blob")
    if args.notices:
        vanilla = open(args.vanilla, "rb").read()
        if zlib.crc32(vanilla) != VANILLA_CRC32:
            sys.exit(f"{args.vanilla} is not Super Mario 64 (USA) (CRC32 {zlib.crc32(vanilla):#010x})")
        start, end = VANILLA_SEGMENT_2
        replace(rom, args.vanilla_font_rom, b"\xff" * (end - start), vanilla[start:end], "vanilla segment 2")
    if args.credit:
        for at in CREDITS:
            replace(rom, at, CREDIT, b"", "title credit")
        replace(rom, *CRASH_REQUEST, "crash screen request")

    rom[0x10:0x18] = struct.pack(">II", *cic_6102_crc(rom))
    open(args.out, "wb").write(rom)
    print(f"wrote {args.out}: loader {len(loader)} bytes, blob {len(blob)} of {args.blob_size} bytes")


if __name__ == "__main__":
    main()
