#!/usr/bin/env python3
"""Builds the online ROM from Kaze's SM64 Splitscreen Multiplayer ROM.

Every patch checks the bytes it replaces first, so a different base ROM fails instead of producing a
broken ROM. Addresses are documented in docs/hack-notes.md.
"""
import argparse
import json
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
    # (y 0x67); move it to vanilla's spot in the top row (x 168, 184, 198, y 209), between lives and stars.
    (0x801D4C48, 0x240400FC, 0x240400A8, "coins: coin glyph x 0xFC -> 168"),
    (0x801D4C50, 0x24050067, 0x240500D1, "coins: coin glyph y 0x67 -> 209"),
    (0x801D4C5C, 0x2404010C, 0x240400B8, "coins: cross x 0x10C -> 184"),
    (0x801D4C64, 0x24050067, 0x240500D1, "coins: cross y 0x67 -> 209"),
    (0x801D4C80, 0x2404011A, 0x240400C6, "coins: count x 0x11A -> 198"),
    (0x801D4C84, 0x24050067, 0x240500D1, "coins: count y 0x67 -> 209"),
    # Kaze narrowed the camera's field of view from vanilla's 45 degrees to 35, for the half-height split
    # views; full screen, 35 shows about a quarter less each way than vanilla. Vanilla's 45 goes back
    # wherever his code sets the field of view (each player's sFOVState, from 0x80224920): reset_camera,
    # the pyramid top cutscenes, set_fov_45, fov_default, approach_fov_45 and set_fov_bbh.
    (0x80188738, 0x3C01420C, 0x3C014234, "reset_camera: field of view 35 -> 45"),
    (0x8019651C, 0x3C01420C, 0x3C014234, "pyramid top explode warp: field of view 35 -> 45"),
    (0x8019671C, 0x3C01420C, 0x3C014234, "pyramid top explode closeup: field of view 35 -> 45"),
    (0x8019B9AC, 0x3C01420C, 0x3C014234, "set_fov_45: 35 -> 45"),
    (0x8019BB58, 0x3C01420C, 0x3C014234, "fov_default: step's target 35 -> 45"),
    (0x8019BB70, 0x3C05420C, 0x3C054234, "fov_default: approach target 35 -> 45"),
    (0x8019BBC0, 0x3C01420C, 0x3C014234, "fov_default: unused cutscene's 35 -> 45"),
    (0x8019BCBC, 0x3C01420C, 0x3C014234, "approach_fov_45: 35 -> 45"),
    (0x8019BD60, 0x3C01420C, 0x3C014234, "set_fov_bbh: 35 -> 45"),
    (0x8019BD70, 0x3C01420C, 0x3C014234, "set_fov_bbh: 35 -> 45"),
    (0x8019BD80, 0x3C01420C, 0x3C014234, "set_fov_bbh: 35 -> 45"),
)

# Single-view HUD (src/hud.c): calls in render_hud.
SINGLE_VIEW_CALL_HOOKS = (
    (0x801D51C0, 0x801D4AC4, "hud_lives"),          # render_hud_mario_lives
    (0x801D5210, 0x801D49B8, "hud_power_meter"),    # render_hud_power_meter(0)
    (0x801D5220, 0x801D4F28, "hud_camera_status"),  # render_hud_camera_status
    (0x801D51E8, 0x801D4CA0, "hud_stars"),          # render_hud_stars
    (0x8017E8F8, 0x8017E4E0, "tick_obj_is_in_view"),  # geo_process_object: catching up (src/tick.c)
)

# Net and local builds (src/notice.c): display_and_vsync's two osViSwapBuffer calls, so text can be drawn
# into each finished frame before it's shown.
# Whose stars (src/stars.c), in single-view builds: the boot's save_file_load_all, save_file_do_save's
# write_eeprom_data, the file select's save_file_copy and the act selector's print_act_selector_strings
# call the blob, and so does INTERACT_STAR_OR_KEY's entry in the interaction handler table (0x80215940).
STAR_OWNER_CALL_HOOKS = (
    (0x80153B74, 0x8017B3F0, "stars_load_all"),
    (0x8017B2F8, 0x8017AE18, "stars_write_file"),
    (0x8041FEB0, 0x8017B378, "stars_copy_file"),
    (0x80424628, 0x804242D0, "hud_act_selector_strings"),  # geo_act_selector_strings
)
STAR_OWNER_DATA_POINTERS = (
    (0xC5954, 0x801587A0, "stars_interact_star_or_key"),  # was interact_star_or_key
)
# SM64's libultra knows only the 4 kbit EEPROM. osEepromRead and osEepromWrite want the EEPROM's type to
# be exactly CONT_EEPROM (0x8000); a 16 kbit one is 0xC000, and they then return without releasing the
# SI, so the next controller read waits forever (the game hangs at boot). They now take any EEPROM.
# And the EEPROM functions refuse blocks past 64, a 4 kbit EEPROM's last (vanilla's save fills 0-63);
# the owners are in blocks 64-79 of a 16 kbit one.
STAR_OWNER_WORD_PATCHES = (
    (0x80210A80, 0x34018000, 0x33398000, "osEepromWrite: ori at, zero, 0x8000 -> andi t9, t9, 0x8000"),
    (0x80210A84, 0x13210003, 0x17200003, "osEepromWrite: beq t9, at -> bnez t9"),
    (0x802110E4, 0x34018000, 0x33398000, "osEepromRead: ori at, zero, 0x8000 -> andi t9, t9, 0x8000"),
    (0x802110E8, 0x13210003, 0x17200003, "osEepromRead: beq t9, at -> bnez t9"),
    (0x8020C5D4, 0x29C10041, 0x29C10100, "osEepromLongRead: slti at, t6, 0x41 -> 0x100"),
    (0x8020C714, 0x29C10041, 0x29C10100, "osEepromLongWrite: slti at, t6, 0x41 -> 0x100"),
    (0x80211094, 0x29E10041, 0x29E10100, "osEepromRead: slti at, t7, 0x41 -> 0x100"),
    (0x80210A34, 0x29E10041, 0x29E10100, "osEepromWrite: slti at, t7, 0x41 -> 0x100"),
)
# The header's game ID and version byte as the homebrew ROM header has them, which flashcart menus,
# sc64deployer and emulators read for the save type: "ED", then 2 (16 kbit EEPROM) in the version byte's
# top nibble. Kaze's are SM64's ("SM", version 0: a 4 kbit EEPROM). The region stays "E".
STAR_OWNER_HEADER = (0x3C, b"SME\x00", b"EDE\x20")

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

# (address, original word, new word, why): Kaze's gameplay changes undone, for vanilla play with two players.
VANILLA_GAMEPLAY_WORD_PATCHES = (
    # act_walking: with the stick held back below speed 10 (and above 0), Kaze's walk faces the stick at
    # once (0x8016C1A0-0x8016C1C8). Vanilla turns 0x800 a tick (a semicircle) until speed 16, where it
    # skids round; turning on the spot at low speed walks Mario off ledges slowly enough to grab them.
    (0x8016C198, 0x4502000F, 0x5000000F, "act_walking: bc1fl -> beql zero, zero: no turn on the spot"),
    # mario_update_windy_ground: standing in wind pushes 3.2 + gGlobalTimer % 4 (Kaze: % 8, for his 60 Hz
    # loop; with fixed ticks the timer counts ticks, as vanilla's does).
    (0x8015E940, 0x33190007, 0x33190003, "mario_update_windy_ground: andi t9, t8, 3"),
    # update_mario_geometry_inputs: vanilla finds the ceiling from the floor's height, Kaze from Mario's.
    (0x8015D204, 0x8E050040, 0x8E050070, "update_mario_geometry_inputs: ceiling from m->floorHeight"),
    # perform_air_quarter_step: Kaze doesn't land Mario while he rises with a platform under him
    # (gMarioObject->platform); vanilla lands him whenever his next position is at or below the floor.
    (0x8015F0A0, 0x51800012, 0x54000012, "perform_air_quarter_step: beql t4, zero -> bnel zero, zero"),
)

# (address, original word, new word, why): Kaze's render-mode tables (renderModeTable_1Cycle at 0x80215E80,
# _2Cycle at 0x80215EC0) drop IM_RD (0x40) from the z-buffered opaque layers, so edge pixels can't blend
# with what is behind them and come out jagged. Vanilla's modes put it back.
VANILLA_RENDER_WORD_PATCHES = (
    (0x80215EA4, 0x00442038, 0x00442078, "1-cycle LAYER_OPAQUE: G_RM_AA_ZB_OPA_SURF"),
    (0x80215EA8, 0x00442D18, 0x00442D58, "1-cycle LAYER_OPAQUE_DECAL: G_RM_AA_ZB_OPA_DECAL"),
    (0x80215EAC, 0x00442438, 0x00442478, "1-cycle LAYER_OPAQUE_INTER: G_RM_AA_ZB_OPA_INTER"),
    (0x80215EE4, 0x00112038, 0x00112078, "2-cycle LAYER_OPAQUE: G_RM_AA_ZB_OPA_SURF2"),
    (0x80215EE8, 0x00112D18, 0x00112D58, "2-cycle LAYER_OPAQUE_DECAL: G_RM_AA_ZB_OPA_DECAL2"),
    (0x80215EEC, 0x00112438, 0x00112478, "2-cycle LAYER_OPAQUE_INTER: G_RM_AA_ZB_OPA_INTER2"),
)

# (call site, original target, blob function): src/vanilla.c.
VANILLA_GAMEPLAY_CALL_HOOKS = (
    # execute_mario_action's call to mario_process_interactions: the player's hurtbox bit first.
    (0x8015DBAC, 0x8015A71C, "vanilla_process_interactions"),
)

# (function address, its first two words, blob function): src/vanilla.c.
VANILLA_GAMEPLAY_FUNCTION_REPLACEMENTS = (
    (0x8015B800, (0x27BDFF88, 0xAFBF0034), "vanilla_resolve_and_return_wall_collisions"),
    # act_sleeping: Kaze dropped the snoring and the music lowering.
    (0x8016824C, (0x27BDFFE0, 0xAFBF001C), "vanilla_act_sleeping"),
    # The new-file intro's warp pipe, one per player (both players' intros spawn one).
    (0x80162B38, (0x27BDFFD0, 0xAFBF002C), "vanilla_intro_cutscene_peach_lakitu_scene"),
    (0x80162BD0, (0x3C0E8022, 0x8DCE35C0), "vanilla_intro_cutscene_raise_pipe"),
    (0x80162DA8, (0x27BDFFE0, 0xAFBF001C), "vanilla_intro_cutscene_lower_pipe"),
    # Hurtboxes: a "delay invincibility" bit per player, and the damage check Kaze dropped.
    (0x801C0F34, (0x27BDFFD0, 0xAFBF0014), "vanilla_detect_object_hurtbox_overlap"),
    (0x801585A0, (0x27BDFFD8, 0xAFBF001C), "vanilla_take_damage_and_knock_back"),
)

# (function address, its first two words, blob function): NPC dialogs and signs (src/vanilla.c). Kaze also
# changed NPCs to do without them (Koopa the Quick raced at once, the cannon Bob-omb opened the cannon as
# Mario passed); their vanilla code comes with --transplant.
VANILLA_DIALOG_FUNCTION_REPLACEMENTS = (
    # Kaze's stubs: ready to speak (return 1), "speaking" (return 2), and both object dialogs (YES).
    (0x8015FF30, (0xAFA40000, 0x03E00008), "vanilla_mario_ready_to_speak"),
    (0x8015FF3C, (0xAFA40000, 0x03E00008), "vanilla_set_mario_npc_dialog"),
    (0x801A39E8, (0xAFA40000, 0xAFA50004), "vanilla_cur_obj_update_dialog"),
    (0x801A3A00, (0xAFA40000, 0xAFA50004), "vanilla_cur_obj_update_dialog_with_cutscene"),
    # Kaze's runs the dialog camera cutscene on every player's camera.
    (0x801906EC, (0x27BDFFB8, 0x3C028021), "vanilla_cutscene_object_with_dialog"),
    # Signs: vanilla's reading without the camera cutscene and the time stop (Kaze's could never run).
    (0x8016035C, (0x27BDFFE0, 0xAFBF001C), "vanilla_act_reading_sign"),
    # King Bob-omb's first action without its dialog.
    (0x801A55E4, (0x27BDFFE0, 0xAFB00018), "vanilla_king_bobomb_act_0"),
    # Toads talking as Mario comes near, rather than when he talks to them.
    (0x80178D68, (0x3C038025, 0x2463A5E8), "vanilla_toad_message_opaque"),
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
    parser.add_argument("--vanilla-gameplay", action="store_true",
                        help="undo Kaze's gameplay and rendering changes that two players don't need")
    parser.add_argument("--vanilla-dialogs", action="store_true",
                        help="with --vanilla-gameplay: NPC dialogs and signs (VANILLA_DIALOG_FUNCTION_REPLACEMENTS)")
    parser.add_argument("--transplant", metavar="PREFIX",
                        help="vanilla functions to put in: PREFIX.bin at its ROM address, and Kaze's functions "
                             "listed in PREFIX.json jumping to them (tools/kaze_audit/transplant.py)")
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
        call_hooks += SINGLE_VIEW_CALL_HOOKS + STAR_OWNER_CALL_HOOKS
        word_patches += SINGLE_VIEW_WORD_PATCHES + STAR_OWNER_WORD_PATCHES
        data_pointers += STAR_OWNER_DATA_POINTERS
    if args.notices:
        call_hooks += NOTICE_CALL_HOOKS
    if args.modes:
        call_hooks += MODES_CALL_HOOKS
    if args.vanilla_gameplay:
        word_patches += VANILLA_GAMEPLAY_WORD_PATCHES + VANILLA_RENDER_WORD_PATCHES
        replacements += VANILLA_GAMEPLAY_FUNCTION_REPLACEMENTS
        call_hooks += VANILLA_GAMEPLAY_CALL_HOOKS
        if args.vanilla_dialogs:
            replacements += VANILLA_DIALOG_FUNCTION_REPLACEMENTS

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
                f"data pointer to {name}")
    if args.transplant:
        meta = json.load(open(args.transplant + ".json"))
        code = open(args.transplant + ".bin", "rb").read()
        replace(rom, meta["rom"], b"\xff" * len(code), code, "vanilla transplant")
        for fn in meta["functions"]:
            replace(rom, rom_offset(fn["kaze"]), struct.pack(">II", *fn["kaze_words"]),
                    struct.pack(">II", j(fn["kaze"], fn["entry"]), 0), f"{fn['name']} -> vanilla")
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

    if args.single_view:
        replace(rom, STAR_OWNER_HEADER[0], *STAR_OWNER_HEADER[1:], "header: a 16 kbit EEPROM")
    rom[0x10:0x18] = struct.pack(">II", *cic_6102_crc(rom))
    open(args.out, "wb").write(rom)
    print(f"wrote {args.out}: loader {len(loader)} bytes, blob {len(blob)} of {args.blob_size} bytes")


if __name__ == "__main__":
    main()
