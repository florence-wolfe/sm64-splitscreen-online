# SM64 Splitscreen Online

Online play for Kaze Emanuar's *SM64 Multiplayer Splitscreen* hack on real Nintendo 64 hardware. Both
consoles run the same two-player game, and each frame the consoles swap only their controller input,
over each console's SummerCart64 USB link to a computer and then the internet. Enemies, coins and stars
stay in sync because both consoles simulate the same game from the same inputs.

## Status

No networking yet. What works, in Ares:

- **Fixed ticks:** one logic tick per game-loop pass at 30 a second, so the game depends only on its
  inputs (Kaze's hack schedules logic from real time).
- **Single view:** `VIEW=1` / `VIEW=2` builds draw only that player's camera and HUD, full screen. The
  two builds produce identical game state for all 3688 ticks of the recorded castle route (grounds,
  castle rooms, basement door, Bob-omb Battlefield).
- **Stand-in for the other console:** player 2 replays player 1's input from 15 passes earlier.

Next: the USB link. [docs/roadmap.md](docs/roadmap.md) has the plan, including the stretch goal of the
two players being in different stages at once, and why we aren't taking sm64coopdx's approach.

## Base ROM

Apply Kaze's `SM64 Multiplayer Splitscreen.bps` to Super Mario 64 (USA)
(SHA-1 `9bef1128717f958171a4afac3ed78ee2bb4e86ce`) and save the result as `baserom.z64` in this
directory. The build checks its CRC32 (`0x2DA17419`). ROMs are never committed.

## Build

The toolchain comes from the locally built `libdragon-sdk` Docker image (setup is in the balatro-64
README). From this directory:

```sh
docker run --rm -v "$PWD":/src libdragon-sdk:latest make            # split screen
docker run --rm -v "$PWD":/src libdragon-sdk:latest make VIEW=1     # player 1's view only
docker run --rm -v "$PWD":/src libdragon-sdk:latest make VIEW=2     # player 2's view only
```

ROMs go to `build/`, `build/view1/` and `build/view2/`. Only the compiler is used, not the libdragon
library, because our code runs inside a libultra game. Other options:

- `AUTOPLAY=1` adds scripted player 1 input (`src/autoplay.c`) that goes from power-on through the
  castle intro and runs around, ignoring the real controller. Builds into `build/autoplay/...`.
- `RECORD=1` logs every change in player 1's input over IS-Viewer; `REPLAY=<log>` compiles such a log
  in and plays it back from power-on, ignoring the real controller (`src/replay.c`). Record a route
  once in Ares, then replay it in any build.
- `FIXED_TICKS=0` keeps Kaze's real-time logic scheduling, for comparison (`.../realtime/`).
- `EXTRA_CFLAGS=...` for one-off diagnostics (rebuild from clean): `-DPERF_DETAIL_FROM=N
  -DPERF_DETAIL_TO=M` prints one line per pass in that range, `-DCHECKSUM_DUMP_TICK=N` dumps both
  MarioStates at tick N, `-DRENDER_WRITE_CHECK` reports drawing that changes an object
  (`renderwrite` lines; there should be none).

## Testing

Every build prints over IS-Viewer, which Ares shows on the terminal it was started from:

- `perf` every 60 passes: pass time and its split into logic, drawing and waiting.
- `sum` every logic tick: a hash of the random seed, both MarioStates and every active object.
- `act` whenever player 1's action changes.

Tools:

- `tools/run_ares.sh ROM SECONDS OUTDIR [SECOND...]` runs a ROM in Ares unthrottled with its window
  moved to the second display, saves the log, and screenshots only the Ares window. The run ends after
  SECONDS, when Ares is closed, or at logic tick N with `STOP_AT_TICK=N`; `SHOT_AT_TICKS="N ..."`
  screenshots at those ticks.
- `tools/compare_sums.py LOG1 LOG2` reports the first tick at which two runs diverge. For lockstep,
  `VIEW=1` and `VIEW=2` runs of the same input must not diverge.

Recorded routes live in `routes/` (`make REPLAY=routes/<name>.log VIEW=1`):

- `castle.log`: power-on, Game A, the intro, into the castle, through the basement door and back,
  around the lobby, then into the Bob-omb Battlefield painting (3688 ticks).

## How it works

`tools/patch_rom.py` redirects a handful of the game's calls to our code, puts a loader in dead code
and our code in unused ROM, and recomputes the checksum. It checks every word it replaces, so a
different base ROM fails instead of producing a broken one. [docs/hack-notes.md](docs/hack-notes.md)
has every address and how it was found.

- `src/loader.S` copies our code at boot into 64 KiB of RAM that nothing in the game uses.
- `src/hook.c` is where the game calls in: the controller read at the start of each pass, the level
  script (logic), `render_game`, and `display_and_vsync`.
- `src/tick.c` runs exactly one logic tick per pass, updates both players' cameras every tick, and paces
  the loop at 30 passes a second.
- `src/view.c` and `src/hud.c` draw one player's view and HUD in single-view builds.
- `src/room.c` keeps both players' rooms updated whichever view is drawn (Kaze computes a player's
  room while drawing their view).
- `src/render_state.c` undoes drawing's changes to objects' animation state (`oAnimState`), which
  would otherwise depend on which objects are on screen.
- `src/checksum.c`, `src/perf.c`, `src/render_check.c` and `src/isviewer.c` are the test output;
  `src/autoplay.c` the scripted input.
- `src/hack.h` and `src/hack.ld` describe the parts of Kaze's hack the code touches.
