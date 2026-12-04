# Notes on the base ROM

The base ROM is Kaze Emanuar's *SM64 Multiplayer Splitscreen* `.bps` applied to Super Mario 64 (USA)
(SHA-1 `9bef1128717f958171a4afac3ed78ee2bb4e86ce`). The `.bps` records source CRC32 `0x3CE60709` and
target CRC32 `0x2DA17419`; `tools/patch_rom.py` refuses any other base ROM.

The hack is a full rebuild, not a patch of vanilla code: its main segment loads at `0x80151000`
instead of `0x80246000`, so vanilla addresses don't apply. Everything below was found by matching
code patterns against the SM64 decomp (n64decomp/sm64) and reading the hack's disassembly with radare2.

## Addresses

| What | Address | How it was found |
|---|---|---|
| `adjust_analog_stick` | `0x8015356C` | the only `slti -7` (stick deadzone) pair in the main segment |
| pad → player conversion | `0x80153758` | the only caller of `adjust_analog_stick`; loops over the player count |
| game loop, with the controller read inlined | `0x80153BD0`–`0x80153C94` | calls the conversion after `osRecvMesg` + `osContGetReadData` |
| hook site: `jal osContGetReadData` | `0x80153C64` (ROM `0x3C64`) | the only call to `osContGetReadData`; delay slot passes `&gControllerPads` |
| `osContGetReadData` | `0x8020BA54` | same instructions as vanilla's libultra copy apart from relocated addresses |
| `osRecvMesg` | `0x8020A730` | called with `OS_MESG_BLOCK` right before the read |
| `init_controllers` | `0x801538A8` | calls `osContInit(&gSIEventMesgQueue, &gControllerBits, ...)`; same port loop as vanilla |
| `alloc_pool` | `0x801511A0` | calls `main_pool_init(0x8030B000, 0x80800000)` then `mem_pool_init(0x4000, LEFT)` |
| `load_engine_code_segment` | `0x8017A8BC` | called right after `alloc_pool` in the boot thread, as in vanilla |
| `dma_read(dest, romStart, romEnd)` | `0x8017A558` | 4 KiB `osPiStartDma` + `osRecvMesg` loop, as in vanilla |
| `osInvalICache` | `0x8020C540` | `cache 0x10` loop with a 16 KiB size check |
| `gControllers` | `0x80223190` | stride `0x1C`, `controllerData` at `+0x18` |
| `gControllerPads` | `0x802231F8` | stride 6 |
| `gControllerBits` | `0x80223280` | written by `osContInit` |
| player count | `0x802155C4` | byte, initialized to 2, no direct stores |
| `level_script_execute` | `0x80289CAC` (engine) | called by the game loop; ends with `init_rcp`, `render_game`, `end_master_display_list`, `alloc_display_list(0)` as in vanilla |
| `render_game` | `0x8017C874` | called from `level_script_execute` at `0x80289E08` |
| `end_master_display_list` | `0x80152774` | `draw_screen_borders`, then `draw_profiler` if `gShowProfiler`, then full sync and `0xB8` (Fast3D end of display list) |
| `display_and_vsync` | `0x80152A78` | called by the game loop; ends with the two mod-3 framebuffer counters and `gGlobalTimer++` |
| `area_update_objects` | `0x8017C6A0` | `gAreaUpdateCounter++` then `update_objects(0)` (`0x8019E3EC`) |
| `gAreaUpdateCounter` | `0x80215F18` | u16; also stored into each object's `animTimer` while drawing |
| `gGlobalTimer` | `0x802154D4` | u32 |
| `gCurrentArea` | `0x80215DCC` | `render_game` returns early when it's null |
| `gMarioStates` | `0x80223390` | stride `0xE8` (vanilla is `0xC4`); action at `+0xC` |
| `gSplitscreenView` (our name) | `0x80215934` | which half `render_game` draws next; see "Split screen" below |
| `draw_profiler` | `0x8017FE78` | stubbed to `jr ra`: the vanilla profiler is gone |

## Split screen

Kaze's `render_game` draws one half of the screen per game-loop pass, chosen by the byte at
`0x80215934`, and flips the byte afterwards:

- 0: player 1's camera (`gCurrentArea + 0x40`) into the top half.
- 1: player 2's camera (`gCurrentArea + 0x3C`) into the bottom half.
- The byte at `0x80215E00` picks a left/right split instead of top/bottom.
- `0x8017CA80` draws full-screen; it's taken for some player 1 actions (`0x1918`, `0x1319`, `0x131A`)
  and when `0x80215DFC == 1`.

The same byte also decides whether the game loop converts controller input (`0x80153C6C`), which
framebuffer is drawn into (`0x80152840`), whether `display_and_vsync` swaps buffers (`0x80152B5C`),
camera and HUD state in the level update (`0x80156318`, `0x801565F0`, `0x8015685C`), and per-object
setup in `level_script_execute` (`0x80289D48`). The microcode is vanilla's Fast3D
(`RSP SW Version: 2.0D, 04-01-96`).

## Game loop timing (measured in Ares with the perf trace)

- In gameplay the game loop runs once per video frame (about 16.7 ms), alternating view 0 and view 1.
- Game logic does not run every pass. `update_level` (`0x801569FC`, vanilla's play-mode switch) calls
  `play_mode_normal` (`0x801563B0`), which adds `osGetTime()` (`0x8020CFA0`) minus the last time
  (u64 at `0x80215920`) to an accumulator (u64 at `0x80215928`) and runs a logic tick for each
  `0x17D878` counts (1/30 s at the 46.875 MHz count rate). The other play modes reset both.
- So logic ticks at 30 Hz on every other pass, catching up with two ticks in a row after slow passes,
  which also moves the ticks from view-0 passes to view-1 passes or back.
- The game loop converts controller input only on view-0 passes, so a tick on a view-1 pass sees input
  sampled one pass earlier. Which input a tick sees therefore depends on timing.
- Castle intro cutscene, per pass: about 4 ms of logic on passes with a tick, 4.5-6 ms to draw one
  half, the rest waiting for vsync.
- Cameras follow the views, not the ticks: after the tick loop, `play_mode_normal` (`0x801565F0`-
  `0x8015662C`) points `sMarioCamState` (`0x80215F64`) at that view's player camera state
  (`0x80224880` + 0x24 per player) and calls `update_camera` (`0x80187B48`) on that view's camera
  (`gCurrentArea + 0x40` for player 1, `+ 0x3C` for player 2). Each camera therefore updates once per
  pass of its view, 30 times a second in split-screen gameplay. Other play modes do the same at
  `0x8015635C`/`0x80156398` and `0x801568B0`/`0x801568F4`.
- `display_and_vsync` waits for the previous frame's graphics task (`0x80223228`), submits, waits for an
  extra video frame unless `0x8021593C` is set (split screen) or a full-screen case applies, swaps
  framebuffers (`osViSwapBuffer`, `0x8020B930`), then waits for a video frame on the game vblank queue
  (`0x80223210`). `gNumVblanks` is at `0x802154B0`.
- Which frame it shows: `gPhysicalFrameBuffers[sRenderedFramebuffer]` (`0x80223250`, index a u16 at
  `0x802154D8`), while `select_framebuffer` draws into `[sRenderingFramebuffer]` (`0x802154DC`), one
  ahead; both step on at the end of `display_and_vsync`. So, as in vanilla (`render_init` starts the
  drawing index one ahead), the screen shows the frame the last pass drew: a frame goes up with the next
  pass's swap, two or three video frames after the pass that drew it started, and the RDP has a whole
  pass to finish it. The graphics task's "done" message goes to `0x80223228` when the RDP finishes, not
  at a video frame (checked in Ares: arrivals spread over 6-50 ms after the pass starts). In Ares the
  castle grounds' frames take the RSP and RDP 4-28 ms after the CPU hands them over at ~17 ms.
  Single-view net and local builds (`src/display.c`; not with `QUICK_DISPLAY=0`) show a frame at the end
  of its own pass when it's finished in time.

## Fixed ticks (src/tick.c)

The default build replaces the real-time scheduling with one logic tick per game-loop pass, so the
game's logic depends only on its inputs (`FIXED_TICKS=0` keeps Kaze's):

- `play_mode_normal`'s `osGetTime` call (`0x801563B8`) returns exactly one tick past the last time with
  the accumulator emptied.
- The game loop converts input on every pass (the `bnez` at `0x80153C70` is removed).
- The camera block updates both players' cameras every tick.
- The end of each pass waits until two video frames have passed, for 30 passes a second.

Other real-time inputs to logic were checked: only libultra reads the CPU count register, only the
vblank handler touches `gNumVblanks`, and the other `osGetTime` callers in `update_level` just reset the
accumulator.

Measured with the checksums: updating the cameras in either order gives identical game state through
3000 ticks, and a single-view build matched the fixed-tick split-screen build through 3000 ticks of
the castle-grounds intro and early gameplay. The player 1 and player 2 single-view builds match each
other through 3006 ticks (intro, dialogs, both players walking and punching), and a build matches
itself across runs.

Timing on the castle grounds in Ares (CPU side; Ares doesn't model RDP time reliably): Kaze's
split screen takes 21-26 ms per pass instead of 16.7, so each half updates about 20 times a second
(about 10 ms to build one half's display list, 4 ms of logic on passes with a tick). Single-view holds
33.4 ms per pass with 8-13 ms to build the full view's display list, 4-6 ms of logic, and 10-15 ms
idle.

On a real console (NTSC, Expansion Pak, SummerCart64; the `-DMODES_TEST -DMODES_TEST_CHOICES` single-view
build, its log over the cart's USB), averaged over 60-pass windows that are mostly gameplay. Logic is
one tick; drawing is building the display list; idle is the rest of the 33.4 ms, waiting for the RDP
and the video frame:

| Course | Logic | Drawing | Idle |
|---|---|---|---|
| TTC | 11.7 ms | 4.3 ms | 11.1 ms |
| THI | 10.6 ms | 10.3 ms | 8.6 ms |
| DDD | 10.0 ms (17.7 at worst) | 6.3 ms | 12.0 ms |
| WDW | 9.8 ms | 10.2 ms | 15.3 ms (passes average 41 ms) |
| SA | 9.4 ms | 14.9 ms | 2.0 ms |
| WF | 6.3 ms | 12.5 ms | 9.7 ms |
| PSS, COTMC, VCUTM | 3-4 ms | 3.5-4.7 ms | 21-23 ms |

The console's state hashes matched the same ROM's in Ares on every one of the run's 8778 ticks.

### Catching up (src/tick.c)

With one tick per pass, a pass that runs long slows the game down (WDW's averaged 41 ms on the
console; standing at HMC's entrance took 35-37 ms in Ares, before the state hash got cheaper).
Single-view builds keep the passes on a schedule of video frames, and one that ends a video frame or
more behind has the next pass skip its drawing, so the game keeps its speed and shows a frame twice.
Time spent waiting for the other console's input moves the schedule on instead, since skipping can't
make that up. A skipped pass still runs `render_game`: its geometry pass advances every object's
animation (`geo_process_object`, `0x8017E8xx`, calls the animation update at `0x8017E010` before
`obj_is_in_view`), which the logic reads, and `render_game` also runs the text boxes and menus. But
`obj_is_in_view` (`0x8017E4E0`, its one call at `0x8017E8F8`) says no for every object but the two
Marios, which leaves most of the drawing out (about 8 ms instead of 17 in HMC); the Marios are drawn as
on any pass, since what they hold is placed only when they're drawn (vanilla's HOLP) and their throws
use it. Of `display_and_vsync` (`0x80152A78`: wait for the last frame's task, Goddard's callback
`0x802155AC`, `send_display_list`, a vblank, the swap, a vblank, the framebuffer indices, then
`gGlobalTimer++`), a skipped pass does only the callback and `gGlobalTimer`, after waiting for the last
frame's task to finish (without taking its message) so the next pass can build in its pool. The screen
keeps the last frame. Checked in Ares: with player 2's console skipping every third pass's drawing
(`-DSKIP_TEST=2`), with quick display and without, both consoles' state hashes matched each other and
a run without skips on all 3440 ticks of the castle route; with 10 ms of extra drawing a pass in HMC,
the passes averaged 33.4 ms with about half skipped.

## Single view (src/view.c)

- `render_game` branches to its full-screen path (`0x8017CA80`) for level 1 (`gCurrLevelNum`,
  `0x80215DFC`), when `0x8019FFD0(0x13003048)` is true, or when `0x8022359C` is set. The single-view
  patch makes that branch (`0x8017C8E0`) unconditional, and `src/view.c` points `gCurrentArea + 0x24`
  at the local player's camera first.
- The full-screen path alone still drew only the top half: `init_rcp`'s `init_z_buffer`
  (`0x80151E24`) and `select_framebuffer` (`0x80151FAC`, scissor at `0x8015210C`) clear and clip one
  half unless `gCurrLevelNum == 1`, `0x8021593C` is set, or `0x8022359C` is set. `0x8022359C` is only
  read by display code (`init_z_buffer`, `select_framebuffer`, `display_and_vsync`, `render_game`),
  and `render_game` recomputes it each frame (true for player 1 actions `0x1918`, `0x1319`, `0x131A`),
  so single-view builds set it to 1 after every `render_game`.
- Cameras: Kaze keeps a Lakitu state per player (array at `0x80224AC8`, `0xC0` bytes each). The scene's
  camera node is filled by `geo_camera_main` (`0x801893E8`, the `GEO_CAMERA` callback in 46 geo
  layouts) via `update_graph_node_camera` (`0x8018933C`), which copies pos (`+0x8C`), focus (`+0x80`)
  and roll (`+0x7A`) from the Lakitu state of `gCamera`'s player. `update_camera` leaves `gCamera` at
  the last camera updated, so single-view builds point `gCamera` (and `gCurrentArea + 0x24`) at the
  local camera for the duration of `render_game` and restore both afterwards. Split-screen builds with fixed ticks need
  the same for each half: the logic leaves `gCamera` at player 2's, so both halves showed player 2's
  view until `src/view.c` pointed it at the half being drawn (`gSplitscreenView`). The order the two
  cameras update in doesn't change the game state; both consoles use player 1 then player 2.
- Field of view: Kaze's camera sets 35 degrees wherever vanilla's sets 45 (each player's `sFOVState`,
  `0x1C` bytes from `0x80224920`, the angle at `+4`; `reset_camera`, the pyramid top cutscenes,
  `set_fov_45` `0x8019B9A8`, `fov_default` `0x8019BA68`, `approach_fov_45` `0x8019BC88`, `set_fov_bbh`
  `0x8019BD48`), which suits his half-height views; `geo_camera_fov` (`0x8019BDF0`) copies it into the
  frustum, so the geo layouts' 45 and 64 don't count. Full screen, 35 looks zoomed in; single-view
  builds patch the 11 constants back to 45. Only drawing changes: the network replay's state hashes
  are the same either way.
- Drawing writes `oAnimState` (`+0xF0`), and only for objects on screen, so two consoles drawing
  different views disagree (the recorded castle route diverged at tick 2118 on a castle-grounds
  object). `geo_switch_anim_state` (`0x8019E76C`, vanilla's) resets an out-of-range state to 0 when
  it draws the object, and `geo_update_layer_transparency` (around `0x8019E5D8`) sets it to 0 or 1 from
  `oOpacity`. A diagnostic build (`-DRENDER_WRITE_CHECK`, `src/render_check.c`) fingerprints objects
  around `render_game`; on the castle route every drawing-time write was in this field. `src/
  render_state.c` saves and restores every object's `oAnimState` around `render_game`, and
  `geo_switch_anim_state` jumps to a C version that wraps an out-of-range state (modulo) instead of
  writing it back, so incrementing animations such as coins still loop. Other drawing-time writers
  that the castle route didn't hit: a per-draw counter at object `+0x1AE` (`0x801B2C0C`) and
  vanilla's `geo_switch_bowser_eyes` (`oBowserEyesTimer`).
- HUD: `render_hud` (`0x801D5130`, vanilla's flags in `0x80223594`) draws each player's lives
  (`0x801D4AC4`, a loop over the player count with y = `0xDE / (i + 1) - 8i`), power meter
  (`0x801D49B8`, a0 = player; `render_dl_power_meter` `0x801D459C` puts it at y = `y0 / (p + 1) -
  19p`), and camera status (`0x801D4F28`, y = `120p + 0x60`). Single-view builds point the lives and
  camera status calls at `src/hud.c`, which draws only the local player, where vanilla draws them (lives at
  x 22 and camera status at 266, 205, where Kaze has 4 and 282, 216; the top row at vanilla's y 209
  instead of his `0xDE`), drop the second power-meter call, and patch the
  meter's y to `y0` for every player. Kaze also shrank the meter's model to fit half the screen
  (`dl_power_meter_base`'s vertices at `0x03029400` 22 either side of the middle instead of 32, the
  health wedges' at `0x03029530` 12 instead of 16); `src/hud.c` writes vanilla's back before drawing it. The coin count (`0x801D4C38`, both players' coins added) is
  drawn once at the right edge on the line between the halves (x `0xFC`, y `0x67`); single-view builds
  move it to vanilla's spot in the top row (x 168, y 209). Stars (`0x801D4CA0`) are at the top right (x
  `0xFC`, y `0xDE`), 10 further right than vanilla's, with the cross even at 100 stars and more, so a
  three-digit count's last digit is cut off at the screen's edge; single-view builds draw two counts
  with `src/hud.c` at vanilla's x (242), dropping the cross at 100 as vanilla does: player 1's stars
  with a red star in the top row, player 2's with a green one under it (y 192), each star
  `print_hud_lut_string` (`0x801CB84C`, glyph 53 of the HUD font) between `dl_rgba16_text_begin`
  (`0x02011AC0`) and `dl_rgba16_text_end` (`0x02011B28`), tinted by the environment colour (see "Whose
  stars"). Text glyph strings: `0x80220610` Mario head, `0x80220614` Luigi
  head, `0x80220618` `*`, `0x8022061C` `%d`; `print_text` `0x801CA844`, `print_text_fmt_int`
  `0x801CA640`, `render_hud_tex_lut` `0x801D4250`, `render_hud_small_tex_lut` `0x801D4338`.
- Rooms: `geo_switch_area` is `0x8019E7B8`, the callback of the `GEO_SWITCH_CASE` commands at ROM
  `0x3829B0`, `0x3CF6B0`, `0x3CFB08`, `0x3CFEC0` and `0x3E6770` (the room levels' geo layouts). During
  drawing it finds the floor under the Mario of `gCamera`'s player (`gCamera` at `0x80225518`, player
  index at camera `+0x70`, set by `update_camera` `0x80187B48`; `gMarioObject` `0x8024A5E0`), stores
  the floor's room in the per-player array at `0x8024A6E0` (unless the floor belongs to an object), and
  selects that room's geometry (`selectedCase` at node `+0x1E`). About a dozen places in the logic read
  the array. Since a player's room only updated when their view was drawn, `src/room.c` replaces the
  callback in those five layouts with one that runs Kaze's function for both players (pointing
  `gCamera` at each player's camera with a scratch node) and then selects the geometry for the view
  being drawn.

## State checksum (src/checksum.c)

Per tick: `gRandomSeed16` (`0x80296EE0`, u16; `random_u16` at `0x8028C748`), both MarioStates, the
number of active objects, and the active objects in an eighth of `gObjectPool`'s slots (`0x80225DC8`,
240 objects of `0x26C` bytes, from `init_free_object_list` at `0x801C1478`; slot % 8 == tick % 8, so all
of them every 8 ticks) except drawing-only fields. Hashing every object every tick took about 4 ms of
HMC's passes (12% of the CPU, sampled in Ares: some 85 KB read a pass, mostly cache misses). Kaze's objects are vanilla's
`0x260` bytes plus a second `cameraToObject` at `0x260` (`play_sound` callers pass `marioObj + 0x260`).
The save buffer isn't hashed.

## Levels, warps, stars and deaths (groundwork for modes)

Found for game modes (a HORSE-style mode needs to send both players into a chosen star, time a run,
take one player out of the level, and restart the course), from the decomp and the disassembly, and
checked in Ares where noted. Levels, courses and acts are numbered as in vanilla
(`gLevelToCourseNumTable`, `0x80215D98`, matches it).

### Addresses

| What | Address | Notes |
|---|---|---|
| `sCurrPlayMode` | `0x80223560` | s16; 0 normal, 2 paused, 3 change area, 4 change level |
| `set_play_mode` | `0x80154650` | |
| `sTransitionTimer`, `sTransitionUpdate` | `0x80223564`, `0x80223568` | `gPlayModeCountdown` and `gPlayModeCallback` in `hack.h`; `level_set_transition` is `0x80156828` |
| `warp_area` | `0x80154EEC` | first call in `play_mode_normal` |
| `check_instant_warp` | `0x80155128` | called once per player |
| `update_hud_values` | `0x801560C4` | |
| `initiate_painting_warp`, `initiate_delayed_warp` | `0x80155700`, `0x80155EA4` | |
| `play_mode_paused`, `play_mode_change_area`, `play_mode_change_level` | `0x801566FC`, `0x80156840`, `0x8015695C` | |
| `level_trigger_warp(m, op)` | `0x80155868` | jump table at `0x8021E3B8` |
| `initiate_warp(level, area, node, arg)` | `0x80155594` | |
| `sWarpDest` | `0x80223570` | u8 type, level, area, node; u32 arg at `+4` |
| `sDelayedWarpOp`, `sDelayedWarpTimer`, `sSourceWarpNodeId`, `sDelayedWarpArg` | `0x8022357A`, `0x8022357C`, `0x8022357E`, `0x80223580` | |
| `play_transition` | `0x8017C6D4` | |
| `area_get_warp_node` | `0x8017C1AC` | |
| `lvl_set_current_level` | `0x80157188` | as vanilla, plus clearing both players' coins |
| `sWarpCheckpointActive` | `0x80215930` | u8 |
| `gCurrSaveFileNum`, `gCurrCourseNum`, `gCurrActNum`, `gCurrAreaIndex`, `gSavedCourseNum` | `0x80215DF8`, `0x80223E26`, `0x80223E28`, `0x80223E2A`, `0x80223E2C` | s16; from `level_cmd_get_or_set_var` (engine, around `0x80289BC4`) |
| `gCurrCourseStarFlags` | `0x80215D90` | |
| `gHudDisplay` | `0x80223588` | one more s16 than vanilla before `flags`: `flags` at `+0xC` (`0x80223594`), `timer` at `+0xE` (`0x80223596`) |
| `sTimerRunning` | `0x80223586` | u8; `play_mode_normal` adds 1 to the timer per tick while it's set, up to 17999 |
| `render_hud_timer` | `0x801D4D94` | drawn by `render_hud` when `flags & 0x40` |
| `gSaveBuffer` | `0x800A9700` | 0x200 bytes in vanilla's layout: 4 files of 2 copies of 0x38 bytes (`courseStars[25]` at `+0xC`), then the menu data at `+0x1C0` |
| `save_file_load_all`, `read_eeprom_data` | `0x8017B3F0`, `0x8017AD78` | |
| `save_file_collect_star_or_key`, `save_file_get_star_flags`, `save_file_get_total_star_count` | `0x8017B680`, `0x8017BB18`, `0x8017B9C8` | |
| `gSaveFileModified`, `gMainMenuDataModified` | `0x802237C5`, `0x802237C6` | |
| `execute_mario_action(obj, player)` | `0x8015DB44` | does nothing while the action is 0 |
| `init_mario` (both players) | `0x8015DD58` | |
| `set_mario_action` | `0x8015C6C0` | |
| `interact_star_or_key` | `0x801587A0` | |
| Mario cutscene-action dispatch | `0x80167880` | `0x1373` → `0x80166E50`, `0x1371` → `0x80166B00` (not looked into) |
| `gMarioStates[1]` | `0x80223478` | |
| Mario objects | `0x8024A5E0`, `0x8024A5E4` | player 1's (also the object updates' target, below) and player 2's |
| `gCurrentObject` | `0x8024A5E8` | |
| `cur_obj_update` | `0x8028DC08` (engine) | |

### What happens

- **Star grab** (`interact_star_or_key`, vanilla's): the player's action becomes `0x1302`, `0x1303`,
  `0x1307`, `0x1904` or `0x1909` (vanilla's star dances), `interactObj` (`+0x78`) is the star, and
  its index is `(oBhvParams >> 24) & 0x1F` (`+0x188`). The star goes into the save buffer at once
  (with the grabbing player's coins as the coin score). The star exit (`WARP_OP_STAR_EXIT`) is
  vanilla's and warps both players out, since there's one level for both.
- **Death** (checked in Ares): death actions set `sSourceWarpNodeId` to `0xF1` and call
  `level_trigger_warp(m, WARP_OP_DEATH)`, and falling off the level does the same with
  `WARP_OP_WARP_FLOOR`. Kaze's code then puts that player in action `0x1373`, a bubble: a life
  less, full health, and the bubble flies towards the other player (its height climbed towards a
  player parked 20000 units up; in the castle, near the other player, it lasted under half a second
  and play went on). The level is left (Bowser's laugh, to the death warp node) only once every
  player is in `0x1373`; otherwise the warp is cancelled. A player who dies with no lives left turns
  invisible with lives at -1 instead.
- **Exit Course** from the pause menu: `sSourceWarpNodeId = 0xF1`, then `level_trigger_warp(both
  players, WARP_OP_WARP_FLOOR)`, which takes a life from each and leaves the level as a death, then
  lives are raised to 2 if lower.
- **Which player objects react to:** at the start of `cur_obj_update`, if both Mario objects
  exist, the target (`0x8024A5E0`) becomes player 2's object when player 2 is nearer to the object
  than the current target. After Mario's own object updates, the target is set back to player 1's
  (`0x8028DF8C`). Nothing switches it back within a tick, so objects updated after one that chose
  player 2 compare against player 2. A player far away is never chosen, either way round.
- **Course intro dialogs:** `load_level_init_text` (vanilla's) shows the course's intro text on entry
  while the course has no stars in the save (Bob-omb Battlefield's, for one), and holds play mode 3
  until the dialog is closed.

### Recipes, checked in Ares (split screen, `AUTOPLAY=1`, both players in the castle grounds)

- **Straight into a course and act, without the act select:** set `gCurrActNum`, set
  `sWarpCheckpointActive` (so `lvl_set_current_level` returns 0), call `initiate_warp(level, 1,
  0x0A, 0)` (`0x0A` is the painting entry node), then `set_play_mode(4)`. Without the last step,
  `warp_area` at the start of the next `play_mode_normal` treats the pending warp as one within the
  current level: both players respawned in the castle grounds instead. Done at the start of a
  game-loop pass, it loaded Bob-omb Battlefield act 1 on the next pass, both players spinning in
  from the entry.
- **Park a player:** action 0, `GRAPH_RENDER_INVISIBLE` on the Mario object (`+2`), `oIntangibleTimer`
  (`+0x9C`) -1, and 20000 units added to the height (MarioState `+0x40`, object `+0xA4` and the
  graph node's `+0x24`). The player stayed there, hidden, and the other player played on, died, and
  turned into a bubble without the level ending.
- Marking a star of the course in `gSaveBuffer` stopped Bob-omb Battlefield's intro dialog, which
  also confirms the buffer's address and layout.

### Whose stars (src/stars.c)

Single-view builds keep, per save file, a bit per star for "player 2 got it" (26 bytes: the courses'
`courseStars` bits 0-6, then the castle's flag bits 24-30), set when the star goes into the save.
`INTERACT_STAR_OR_KEY`'s entry in the interaction handler table (`0x80215950`: type `0x1000`,
`interact_star_or_key` `0x801587A0`) points to `stars_interact_star_or_key`, which compares the file's
stars before and after. They go to the cartridge as a 32-byte record per file (magic `0x4C47`, the 26
bytes, a byte sum) in blocks 64-79 of a 16 kbit EEPROM, written after the file when `save_file_do_save`
(`0x8017B2A8`) writes it (its `write_eeprom_data` call at `0x8017B2F8`), only when it changed; read after
`save_file_load_all` at boot (`0x80153B74`); copied with the file by the file select's `save_file_copy`
(`0x8017B378`, called at `0x8041FEB0`). `save_file_erase` is `0x8017B320`.

SM64's libultra only knows the 4 kbit EEPROM:
- `osEepromProbe` (`0x8020BFB0`, its result in `gEepromProbe` `0x80223281`) answers 1 for both sizes;
  `src/stars.c` reads the status itself (`__osSiGetAccess` `0x80210820`, `__osEepStatus` `0x80210CDC`,
  `__osSiRelAccess` `0x80210864`): type `0xC000` is 16 kbit, `0x8000` 4 kbit.
- `osEepromRead` (`0x80211080`) and `osEepromWrite` (`0x80210A20`) want the type to be exactly `0x8000`
  and otherwise return without releasing the SI, so the next controller read waits forever: on a 16
  kbit EEPROM the game hangs at boot, before its first frame (seen in Ares). The patcher makes them
  test the bit (`andi t9, t9, 0x8000; bnez`).
- They and `osEepromLongRead`/`osEepromLongWrite` (`0x8020C5C0`, `0x8020C700`) refuse blocks past 64
  (`slti ..., 0x41`); the patcher raises that to 256.
- `read_eeprom_data` and `write_eeprom_data` (`0x8017AD78`, `0x8017AE18`) take the block from the
  buffer's offset in `gSaveBuffer`, through the SI queue `0x80223178`.

The act selector (menu segment): `geo_act_selector_strings`' call to `print_act_selector_strings`
(`0x804242D0`, called at `0x80424628`) goes to `hud_act_selector_strings` (`src/hud.c`), which then draws
the owner's head (HUD font glyph 52, Mario's, or 55, Luigi's, where vanilla has the beta key) 16 by 16
over each collected act's number. The numbers are vanilla's: `print_menu_generic_string` (`0x801CBA90`)
at x `34 * act - 17 * sVisibleStars + 139`, y 38, with `sVisibleStars` at `0x80458882` (s8);
`gCurrCourseNum` is `0x80223E26`.

The header says which EEPROM: game ID `ED` with the save type in the version byte's top nibble (2:
16 kbit), the homebrew header that flashcart menus, `sc64deployer` and Ares read. With it, Ares makes
a 2 KiB `.eeprom`; Kaze's `SM` gets 4 kbit. Checked in Ares: player 2 grabbing TTC's first star (moved
onto them) counted as theirs, the record written when the save menu saved, and read back after a
reboot (counts 0 and 1); the network replay's hashes are unchanged.

### What building HORSE turned up (src/modes.c)

- **A warp into the level already loaded** (a round's second run in the same course) is typed "same
  area" or "change area" by `initiate_warp`. With `set_play_mode(4)` the level still reloads, but
  `init_mario_after_warp` spawns the Mario objects only for "change level" warps, so `init_mario`
  stored a null Mario object and crashed (exception 03 at `0x8015DEB0`). The mode sets
  `sWarpDest.type` to 1 (change level) after `initiate_warp`.
- **Action 0 is "Mario not set up yet"** to `init_mario_after_warp` (vanilla's `ACT_UNINITIALIZED`
  check), which then skips spawning and setting up Mario for player 1. Warping while player 1 was
  parked left the game targeting a dead object: the cannon's code (`0x801A7D58`) reads
  `gMarioObject + 0x218` and crashed (exception 02 at `0x801A7D74`). Parked players get `ACT_IDLE`
  (`0x0C400201`) back right before a warp; no logic runs before the level reloads.
- **Mario object `+0x218`** holds the player's MarioState: `spawn_objects_from_info` (around
  `0x8019E090`) makes the first Mario spawn of a level player 1's (`0x8024A5E0`, `gMarioStates[0]`) and
  the next player 2's (`0x8024A5E4`, `gMarioStates[1]`).
- **Course intro text:** `load_level_init_text` (`0x801546EC`) reads the dialog from `gCurrentArea +
  0x34 + n`, `0xFF` being none; setting both to `0xFF` when a run's course has loaded skips the intro
  without touching the save.
- **Stopping the game** as dialogs do: `sTransitionTimer = -1`, `sTransitionUpdate = 0`,
  `set_play_mode(3)`. `play_mode_change_area` then waits forever; setting the timer to 0 resumes
  normal play on the next pass. A warp from there needs the timer at 0 first, or
  `play_mode_change_level` counts down from -1 and never changes level.
- **Health carries over** from level to level, so the mode sets it (and lives) when a run's course has
  loaded.
- **Kaze's HUD font** also has `'` (index 56) and `"` (57), used for times; the other punctuation slots
  are empty.
- In `LOCAL=1` builds a run's grab came 2 ticks after the test moved the runner onto the star, or at
  tick 49 when moved before then: during the spawn animation (about 45 ticks) Mario doesn't collect
  stars.

### What the pick screen's choices turned up (checked in Ares with `-DMODES_TEST_CHOICES`)

| What | Address | Notes |
|---|---|---|
| `gTTCSpeedSetting` | `0x8024A6EA` | s16, read by TTC's objects as they load (18 loads); 0 slow, 1 fast, 2 random, 3 stopped |
| `gPaintingMarioYEntry` | `0x80218F3C` | f32; `geo_wdw_set_initial_water_level` (`0x801C5F60`) keeps vanilla's thresholds: low up to 1382.4, high from 1600 |
| `gNeverEnteredCastle` | `0x80223598` | s8; the bridge's Lakitu deletes itself unless it's set |
| `bhvBowsersSub`, `bhvToadMessage`, `bhvMips`, `bhvCameraLakitu` | `0x130022D8`, `0x13002EF8`, `0x13004498`, `0x130048F0` | found by their scripts' calls to `bhv_bowsers_sub_loop` (`0x801BAC44`), `bhv_toad_message_init` (`0x80178FC0`), `bhv_mips_init` (`0x801E5668`), `bhv_camera_lakitu_init` (`0x801EE85C`) |
| `interact_coin` | `0x801586E0` | spawns the 100-coin star when both players' coins together reach 100 |
| `interact_warp` | `0x801589F4` | Kaze's: a pipe puts the player in `ACT_DISAPPEARED` (`0x1300`, argument `0x40002`, the warp to follow) unless a player already is; fading warps go through actions `0x1336` and `0x1337` (not looked into) |
| `init_level` | `0x80156B30` | with no warp, both players get `ACT_IDLE`, or `ACT_INTRO_CUTSCENE` when the save file doesn't exist |

- **Setting a course up as its painting would** works by setting `gTTCSpeedSetting` or
  `gPaintingMarioYEntry` before the warp: TTC read 3 after loading with it stopped, and WDW's water
  stood at 2823 with the high height. Bowser's sub deletes itself (vanilla's `bhv_bowsers_sub_loop`)
  while the save has Bowser in the Fire Sea's key or the upstairs door unlocked; it's in DDD's area 2,
  which area 1's `SURFACE_INSTANT_WARP_1E` floor (around `(4200, -511, 0)`) leads to.
- **Toad's and MIPS's stars** are vanilla's: Toads at 12, 25 and 35 stars give stars 0-2 of the castle
  (`COURSE_NONE`); MIPS gives star 3 from 15 stars, or star 4 from 50 once star 3 is in the save. The
  star doors (`interact_door`) count the save's stars too. Toad 1 and MIPS are in the castle's area 3
  (the basement), Toads 2 and 3 in area 2 (upstairs; Toad 3 past the 50-star door).
- **The new file's intro:** `act_intro_cutscene` switches on its action argument (vanilla's
  `advance_cutscene_step` clears the state and adds 1 to the argument), not the action state. Started at
  step 1 (`INTRO_CUTSCENE_PEACH_LAKITU_SCENE`) with the camera event not `CAM_EVENT_START_INTRO`, only
  its pipe part plays: 37 ticks, the pipe rises, Mario jumps out, lands, the pipe sinks, `ACT_IDLE`.
  Step 0 sets the event that starts the camera's Peach letter and flight.
- **Loading a level without a warp,** as from the file select: `sWarpDest.type` 0 and
  `fade_into_special_warp(level, 0)`; `play_mode_change_level` then returns the level, and Mario
  starts at its `MARIO_POS`.
- **Warp doors** (`interact_warp_door`, vanilla's) start `ACT_PULLING_DOOR` or `ACT_PUSHING_DOOR` as
  Mario walks into one; the warp comes later in the action. Interactions use the collisions found the
  tick before.
- `mips` is a macro in the MIPS compiler: a variable named `mips` doesn't compile.

### The file select screen

Its code is in the segment loaded with Goddard's at `0x8041E000` (ROM `0x22E9B0`), DMA'd as it
starts. Vanilla's `file_select.c`, with Kaze's changes:

| What | Address | Notes |
|---|---|---|
| `bhv_menu_button_manager_init` | ends `0x80421048` | spawns the four files, then SCORE (model 7, x -6400), COPY (5, -2134), ERASE (4, 2134), all at y -3500, with `spawn_object_rel_with_rot` (`0x8019F2D0`) |
| `bhv_menu_button_manager_loop` | `0x8042120C` | switch on `sSelectedButtonID` for ids -1 to 27 (jump table `0x80446FBC`), others do nothing |
| `check_main_menu_clicked_buttons` | `0x8042104C` | checks only the first seven buttons: Kaze's menu has no sound button |
| `load_main_menu_save_file(button, file)` | `0x80420748` | sets `sSelectedFileNum` (`0x80446CFC`, s8) once the button is full screen (state 2) |
| `check_clicked_button(x, y, depth)` | `0x8041EBE0` | the main menu passes the button's position and 200.0 |
| `sMainMenuButtons` | `0x804587D8` | |
| `sSelectedButtonID` | `0x80446CC0` | s8; `print_file_select_strings` (`0x804238F0`) only switches on -1 to 10 |
| `print_main_menu_strings` | around `0x80421B04` | SCORE, COPY, ERASE with `print_generic_string` (`0x801CB4FC`) at y `0x27`; it positions the sound label (`get_str_x_pos_from_center`, `0x801CC1E8`, at `0x80421C74`) but never prints it, and `handle_cursor_button_input` forces `sSoundMode` (`0x80446CF0`) to 3 every frame |
| Menu models | level script at ROM `0x2A5120` | 3 to 12 as vanilla's, including 11, the purple sound button |

The STEREO, MONO and HEADSET strings are still at ROM `0x2576E0`, `0x2576E8` and `0x2576F0`.

### Text and HUD for modes

- **The game's text font in gameplay:** `print_generic_string(x, y, text)` (`0x801CB4FC`, y from the
  bottom of the screen) between the display lists `dl_ia_text_begin` (`0x02011C28`) and
  `dl_ia_text_end` (`0x02011CB0`), after `create_dl_ortho_matrix` (`0x801CB27C`) and a white
  `G_SETENVCOLOR`; `get_str_x_pos_from_center` (`0x801CC1E8`) centres it. Text is in the game's encoding
  (0-9, A-Z from `0x0A`, a-z from `0x24`, space `0x9E`, `0xFF` ends it).
- **Segment 2 text tables:** course names `0x02010ED4`, act (star) names `0x02011898` (course x 6 +
  act), the dialog table `0x020109D4`.
- **Power meter:** `sPowerMeterHUD` is one 12-byte struct per player at `0x8021A600` (s8 animation,
  s16 x, s16 y). Kaze set x to 26 (the left of each half); the y animation is vanilla's (appears at 166,
  settles at 200, hides past 301). Single-view builds patch x back to vanilla's 140.

Game modes add the HORSE button there: spawned after ERASE (model 11 at x 6400), clicked through
`check_clicked_button` after Kaze's check, and marked selected with id 28, which every switch on
`sSelectedButtonID` leaves alone. Its label goes where the sound label would be. Once it's full
screen, `sSelectedFileNum` starts the game.

## Kaze's changes to vanilla gameplay

Kaze built the decomp's C (US) with IDO `-O2`; vanilla SM64 (US) was built unoptimised, so its ROM
can't be compared with his. Compiling the decomp's `src/game` and `src/engine` with IDO 5.3 `-O2`
gives his code instruction for instruction wherever he didn't change it (`update_walking_speed`, for
example). How to redo the comparison: clone n64decomp/sm64 into `build/decomp` (Docker under Colima only
sees the home folder), `make -C tools ido-static-recomp` there in the libdragon-sdk image, compile each
file with the decomp's flags plus `-O2 -mips2 -DVERSION_US=1 -DF3D_OLD=1 -D_FINALROM=1` (`ingame_menu.c`
needs the generated `text_strings.h`), `mips64-elf-objdump -dr` the objects and `-D -b binary` Kaze's
code, then `build/decomp/o2diff.py` matches functions (call targets, RAM addresses and branch distances
normalised; float constants compared by value; `--semantic` also ignores register naming). 895 of 2787
functions are unchanged or differ only by `cameraToObject` moving from `+0x54` to `+0x260`.

Most differences in the Mario code are for two players: each player's camera (`MarioState + 0xD4`,
replacing `m->area->camera`), the death bubble (`0x1373`), per-player pole/cannon/grab state and coins,
doors and warp pipes for two. These are gameplay changes, with what `--vanilla-gameplay` does:

| Function | Kaze | Vanilla | Patch |
|---|---|---|---|
| `act_walking` (`0x8016C098`) | stick held back at 0 < speed < 10 turns Mario on the spot | turns 0x800 a tick until speed 16, then skids round | `0x8016C198` |
| `mario_update_windy_ground` | push `3.2 + gGlobalTimer % 8` | `% 4` | `0x8015E940` |
| `update_mario_geometry_inputs` | ceiling found from `pos[1]` | from `floorHeight` | `0x8015D204` |
| `perform_air_quarter_step` | no landing while rising (`vel[1] > 0`) with `gMarioObject->platform` set | lands whenever the next position is at or below the floor | `0x8015F0A0` |
| `resolve_and_return_wall_collisions` (`0x8015B800`) | the wall most facing `gCurrentObject`'s move angle | the last wall found | `src/vanilla.c` |
| `mario_ready_to_speak`, `set_mario_npc_dialog` (`0x8015FF30`, `0x8015FF3C`) | stubs: always ready, always "speaking", so NPCs skip their dialog (bridge Lakitu never starts, Koopa the Quick races at once, the cannon Bob-omb opens it at once, Mario keeps holding the baby penguin) | Mario reads (`ACT_READING_NPC_DIALOG`, still at `0x8015FF48`) | `src/vanilla.c` |
| `cur_obj_update_dialog`, `cur_obj_update_dialog_with_cutscene` (`0x801A39E8`, `0x801A3A00`) | stubs answering YES at once | the dialog state machines | same |
| `cutscene_object_with_dialog` (`0x801906EC`) | runs the dialog camera cutscene on every player's camera (per-player copies of `sObjectCutscene`, `gRecentCutscene`, `sCutsceneDialogID`) | one camera cutscene that stops time | same, without the camera move or the stop |
| `interact_text` (`0x8015A5A4`, `INTERACT_TEXT` in the handler table at `0x80215940`) | only pushes Mario away: signs can't be read, NPCs can't be talked to (`check_read_sign` and `check_npc_talk` are still there, uncalled) | reads signs, talks to NPCs (A or B in the US version) | transplant |
| `act_reading_sign` (`0x8016035C`) | vanilla's, per-player camera | camera cutscene and time stop | `src/vanilla.c`, without them |
| the cannon Bob-omb (`bobomb_buddy_act_idle`, `_act_talk`, `_cannon_dialog`) | opens the cannon when Mario comes within 200 units, no text | talks when spoken to, then opens it | transplant |
| Koopa the Quick (`koopa_the_quick_act_show_init_text`, `_act_after_race`, `obj_begin_race`) | races at once, no text | asks first, holds Mario until the gun | transplant |
| `toad_message_opaque` (`0x80178D68`) | a Toad talks as soon as Mario is within 700 (again each time he comes back) | talks when spoken to (`INT_STATUS_INTERACTED`) | `src/vanilla.c` |
| `king_bobomb_act_0` (`0x801A55E4`) | fights at once; boss camera focus per player (`0x80215F38`, `+4`) | "You've got some nerve" first | `src/vanilla.c`, focus kept per player |
| signs (vanilla's `bhvMessagePanel`, `bhvSignOnWall`) | none: no sign behaviors in the ROM and no signposts or signs on walls in the levels (vanilla's 83 and 8), though the signpost's model (`0x7C`) and collision (`0x0302DD80`) are still there | readable signs | `src/signs.c` spawns vanilla's from `src/signs_list.h` (`tools/vanilla_signs.py`, from the decomp) |
| `act_sleeping` (`0x8016824C`) | no snoring, music not lowered | snores, lowers the music | `src/vanilla.c` |
| intro pipe (`intro_cutscene_peach_lakitu_scene`, `_raise_pipe`, `_lower_pipe`) | each player's intro spawns a pipe, `sIntroWarpPipeObj` keeps the last: the first never sinks or goes away, the second sinks twice as fast | one pipe, sinking 5 a tick | `src/vanilla.c`, a pipe per player |
| `take_damage_and_knock_back` (`0x801585A0`), `detect_object_hurtbox_overlap` (`0x801C0F34`) | no `INT_SUBTYPE_DELAY_INVINCIBILITY` check: enemies hurt from their hitbox's reach | hurt only inside the smaller hurtbox; the flag is set against `gMarioObject` only | `src/vanilla.c`, the flag per player (bits `0x20000`, `0x10000`, copied to `0x2` before each player's interactions by a hook on `0x8015DBAC`) |

The dialogs work for two players: an NPC talks with the player reading its dialog (`usedObj`), else one
who pressed A or B at it, else the one it targets; only that player stops (reading is intangible), and
the text box opens without the camera move. Checked in Ares: the bridge Lakitu, Koopa the Quick (player
1 and 2: the whole speech, "yes", the race), the cannon Bob-omb (text, the cannon opening, the second
text) and King Bob-omb's speech before the fight; two consoles stay identical through the Lakitu dialog.
The other NPCs (the penguin mother, toads, Hoot, Wiggler, Whomp, Eyerok, Yoshi, MIPS, Dorrie, the snowmen)
still call the dialog functions in Kaze's code, so the restored functions are all they need; not each
checked yet. Either player's A or B moves any text box on (Kaze's text box reads both controllers).
`VANILLA_DIALOGS=0` builds without them.

Rendering, too: Kaze's render-mode tables (`renderModeTable_1Cycle` at `0x80215E80`, `_2Cycle` at
`0x80215EC0`, read only by `geo_process_master_list_sub`) drop `IM_RD` from the three z-buffered opaque
layers, so the blender can't mix an edge pixel with what is behind it: edges are jagged and show gaps
(the title logo shows it). `VANILLA_RENDER_WORD_PATCHES` puts vanilla's modes back; the title logo is then
pixel for pixel vanilla's in Ares. It costs a framebuffer read per opaque pixel, as vanilla does. The video
mode (`OS_VI_NTSC_LAN1`) and VI features are vanilla's.

### Transplants (tools/kaze_audit/transplant.py)

Where Kaze removed code from a vanilla function, vanilla's compiled function is put back as it is:
taken from the decomp's objects (statics found through `.mdebug`), relocated against Kaze's ROM and run
from RAM `0x80271000` (ROM `0x7F0000`, loaded by `src/vanilla.c` on the first game-loop pass), with
Kaze's function's first two words replaced by a jump. Addresses come from `symbols.txt`, from Kaze's
instructions that line up with vanilla's (exact matches weigh most; the address an instruction forms is
followed through `lui`/`addiu`), from Kaze's callers' calls, from tables of function pointers, or by
hand (`name@0xADDR`); constants and jump tables are copied along. Every resolved address is listed in
`vanilla/transplant.json`. Check it: a vanilla global that Kaze made per player (`gSecondCameraFocus`)
lines up with only one of his stores, which once put a data address in libultra's code (a crash on
entering Bob-omb Battlefield act 1); data addresses in code are now refused and `bhv*` addresses must
start with `BEGIN`, but functions that write such globals are better written in C (`king_bobomb_act_0`).
Regenerate with `tools/kaze_audit/setup.sh` then `python3 tools/kaze_audit/transplant.py build/decomp
0x80271000 0x7F0000 vanilla/transplant <names>` (the list is in `vanilla/transplant.json`).

Read and kept (vanilla, or vanilla made per player): floor, wall, ceiling, water and gas lookups and
surface loading (vanish-cap walls check the colliding player, water regions are read through fixed
addresses); platform displacement (each player's platform and position, vanilla's 4-unit threshold and
math); object collision (squared distances instead of `sqrtf`, and pairs Kaze excludes for two players);
swimming (the death warp node `0xF1`, each player's camera); knockback (per-player `sInvulnerable` at
`MarioState + 0xD8`), coins and cap flags per player. Not read yet: the camera, the HUD (all of `hud.c`
differs) and the pause menu.

## RAM above the main segment

| Range | Contents |
|---|---|
| `0x80151000`–`0x80222780` | main code and data |
| `0x80222780`–`0x8024F660` | main BSS (cleared by the entry point) |
| `0x8024F660`–`0x80251000` | end of the boot code's 1 MiB copy; libultra variables up to about `0x80250900` |
| `0x80251000`–`0x80283800` | unreferenced; our code uses `0x80258000`–`0x80270000` (until HORSE's choices outgrew 64 KiB, `0x80260000`), and `NET` builds in Ares the link mailbox at `0x80270000`–`0x80270820` (`src/link_ares.c`) |
| `0x80283800`–`0x8029A800` | engine segment, loaded from ROM `0xD2780`–`0xE2C10` |
| `0x8029A800`–`0x8030B000` | three 320×240 16-bit framebuffers |
| `0x8030B000`–`0x80800000` | main pool; Goddard is loaded at a fixed `0x8041E000`, and ROM `0xE2C40`–`0x117FC0` is DMA'd straight to `0x80780000` |

How `0x80251000`–`0x80283800` was checked: resolving every `lui`-built address in the main, engine and
Goddard code (dropping a register's `lui` value once anything else writes it) finds nothing above
`0x80250750`, libultra's exception save area. No instruction anywhere in the ROM is `lui 0x8026` or
`lui 0x8027`, the only `lui 0x8028`s build `0x80283800`, and the few ROM words with values in the range
sit inside texture or audio data. Nothing bzeroes or DMAs into it either, since those calls would show
up as references.

## Why not take memory from the pool

The first build reserved 64 KiB from the start of the main pool and crashed on the title screen. The
intro's level script loads Goddard to the fixed address `0x8041E000`, which caps the pool's left side,
then `level_cmd_load_mario_head` asks for a fixed `0xE1000`-byte heap from the left. With 64 KiB gone that
request fails, the game skips the head's setup without an error, and Goddard code later reads a field of
a null object (exception 02, PC `0x804448FC`).

## What the patch changes

- **Load the code:** the boot thread's `jal load_engine_code_segment` (`0x80151798`) calls `src/loader.S`
  instead, which runs that function and then copies ROM `0x7C8000`–`0x7E0000` (free in Kaze's ROM, all
  `0xFF`) to `0x80258000`.
- **Where the loader lives:** `0x80153C98`–`0x80153CDC`, 18 instructions after the game loop's
  unconditional branch back (6 nops and the epilogue of a function that never returns). Nothing branches
  there.
- **Hook:** the game loop's `jal osContGetReadData` (`0x80153C64`) jumps to `net_hook` in the blob.
- **Checksum:** the CIC-6102 header CRC is recomputed. The patcher first checks its CRC code against the
  base ROM's own header.

## Gotchas

- Runs of zero words in the main segment are not free space. A zero word disassembles as `nop`, and the
  120-word run at `0x80180040` is data the game writes to.
- Data in the main segment also disassembles as plausible code: `jal 0x80543054` and friends are
  repeating RGBA16 pixels (`0C150C15`), not calls into high RAM.
- `init_controllers` links player slots only to ports that had a controller at boot, so the hook pins
  player 1 and player 2 to ports 1 and 2 itself.
- The editor's host clang reports the `hack.h` layout asserts as failing because macOS pointers are
  8 bytes; the MIPS o32 build is what counts.
- Ares's debug server (v148, `DebugServer/Enabled`, `DebugServer/Port`) listens on IPv6 localhost
  only, and drops a client whose first message isn't `+$qSupported...`. It halts the emulation when a
  client connects; `c` resumes it with no reply, and memory reads and writes (`m`, `M`) are answered
  while it runs. A request waits for a point in Ares's emulation loop: from about 1 ms to over 20 ms
  while the game is busy, but several requests sent together are answered together, so
  the app (`netplay/app/src/console.rs`) sends one batch per round. Large reads (1 KiB) slow the emulation
  noticeably, so it reads only the counters and the next few messages. A client attached before
  the emulated console powers on gets a stop (`S10`) at power-on and the emulation stays halted. The
  stop comes in among the replies to the requests in flight, which still get their own replies, so
  the app's GDB client sets it aside and resumes the emulation if the console hasn't sent anything
  yet (the app's window starts Ares and connects at once). Resetting
  the console also stops it (`S10`). The server takes one client: once that client disconnects, Ares
  refuses new connections (still refusing 20 s later), so the app can't be restarted
  mid-game without restarting Ares.
- SummerCart64 USB (`src/link_sc64.c`, `netplay/app/src/sc64.rs`; from the SC64 docs and its
  v2.20.2 sources, not tried on hardware yet): registers at PI `0x1FFF0000`, unlocked by writing
  `0x5F554E4C` then `0x4F434B5F` to KEY (`+0x10`); a command is DATA0, DATA1, then the ID to SCR,
  then polling SCR bit 31. USB transfers may use the cartridge's 8 KiB buffer at PI `0x1FFE0000`.
  Data from the computer that the N64 doesn't take within 1 s is dropped, and only the computer is told
  (`PKT G`), so the computer numbers its messages and resends from the console's acknowledgement.
  The firmware answers commands with `CMP` where the docs say `RSP`. Resetting the serial link (DTR,
  DSR) when the app opens it drops what was waiting, so the console repeats its hello every second.
- SummerCart64 IS-Viewer (firmware v2.20, `sw/controller/src/isv.c`): the cartridge doesn't print on a
  write to `+0x14` as Ares does. It polls its memory for the token `IS64` at `+0x00`, sends the ring
  from its read pointer (`+0x04`, which it moves) to the write pointer (`+0x14`), the ring being from
  `+0x20`, and sends nothing without the token. The console's writes reach that memory only with
  `ROM_WRITE_ENABLE` on, which `sc64deployer debug --isv` turns on with `ISV_ADDRESS`; sm64-online does
  both with `--isv-log` and turns both off without it. `LINK=sc64` builds write the log that way
  (`src/isviewer.c`). The first console-to-Ares game also saw the app's first identify command go
  unanswered once, so the app tries the reset and identify three times.
- `src/notice.c` draws notices with the CPU into framebuffers (RGBA16, `VI_WIDTH` 320). A frozen
  frame is the one at `VI_ORIGIN` (`0xA4400004`); before the game's first frame the origin is `0x27F`, a
  small offset from address 0, and drawing there (misaligned halfword stores over low RAM) crashed the
  console, so origins below `0x1000` or odd ones are skipped. At power-on the notice goes into the
  game's framebuffer 0 (`gPhysicalFrameBuffers`, `0x80223250`: `0x29A800`, `0x2C0000`, `0x2E5800`, set
  by then), shown with `osViSwapBuffer` (`0x8020B930`). The game blanks the video at boot (`osViBlack`,
  `0x8020B270`, called once with 1, right after `osViSetMode`, as vanilla's thread 3 does), so the
  notice turns it back on. On running frames, display_and_vsync's two `osViSwapBuffer` calls
  (`0x80152B88`, `0x80152BB8`, each passing `gPhysicalFrameBuffers[sRenderedFramebuffer]`, the index
  a u16 at `0x802154D8`) go to `notice_swap`, which draws into the finished frame first.
- The HUD font (`print_text`'s glyphs): a table of 36 segmented addresses at `0x02007900` (0-9, then
  A-Z), each a 16x16 RGBA16 texture. Segment 2 is loaded by power-on (segment table `0x80223720`; from
  MIO0 at ROM `0x117FC0`, the only copy of the font in the ROM). J, Q, V and X are empty, as in vanilla,
  and the D slot (`0x02001A00`, vanilla's D) holds a Z, so the font has no D; every other glyph is
  vanilla's, pixel for pixel. Vanilla's segment 2 is MIO0 at vanilla ROM `0x108A40`-`0x114750` (its
  table at `0x02007700`); net builds copy that block to ROM `0x7E0000`, and `src/notice.c` unpacks it
  as far as the D (output `0x1A00`).
- Title screens: Kaze's credit is the string "By Kade Emanuar" (the D prints as his Z) at RAM
  `0x8021E278` and `0x8021F2D0` (ROM `0xCE278`, `0xCF2D0`; the second before "NO PLAYER 1
  CONTROLLER"), drawn in the HUD font; net builds blank both. The logo's "Splitscreen Multiplayer" is
  a 128x16 RGBA16 texture at `0xB4A0` in the intro's segment 7 (MIO0 at ROM `0x269670`, `0xC940` bytes
  unpacked; its `G_SETTIMG` at `0xC6B8`), light letters on an opaque near-black background. The
  crash screen's "SEND THIS SCREEN TO KAZE!" (ROM `0xCDD2C`) says FLO in net builds.
- Ares applies a `.bps` named like the ROM (`x.bps` next to `x.z64`) when it loads the ROM. The release
  patch (vanilla to our ROM) applied to our ROM garbles it, and the boot code's checksum check then
  hangs (Ares: "PIF boot timeout"), so the patch is named `sm64-online.bps`.
- Ares pauses the emulation while its window is in the background (`Input/Defocus` is `Pause` by
  default), which would freeze a lockstep game while the player pastes the code; the instructions and
  launchers set it to `Allow`.
- Ares saves `--setting` values into `~/Library/Application Support/ares/settings.bml` on exit, so
  `tools/run_ares.sh` gives it a copy (`--settings-file`).
