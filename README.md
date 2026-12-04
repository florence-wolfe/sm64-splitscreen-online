# SM64 Splitscreen Online

Online play for Kaze Emanuar's *SM64 Multiplayer Splitscreen* hack on real Nintendo 64 hardware. Both
consoles run the same two-player game, and each frame the consoles swap only their controller input,
over each console's SummerCart64 USB link to a computer and then the internet. Enemies, coins and stars
stay in sync because both consoles simulate the same game from the same inputs.

## Status

Not on hardware yet. What works, in Ares:

- **Fixed ticks:** one logic tick per game-loop pass at 30 a second, so the game depends only on its
  inputs (Kaze's hack schedules logic from real time).
- **Single view:** `VIEW=1` / `VIEW=2` builds draw only that player's camera and HUD, full screen. The
  two builds produce identical game state for all 3688 ticks of the recorded castle route (grounds,
  castle rooms, basement door, Bob-omb Battlefield).
- **Catching up:** in single-view builds a console whose passes run long (HMC, WDW) skips drawing a
  pass now and then instead of slowing the game down; drawing never decides the game state, so the
  consoles stay in step (`src/tick.c`).
- **Whose stars:** single-view builds show two star counts, player 1's with a red star and player 2's
  under it with a green one, and the act selector shows the head of whoever got each star over its
  number. A star belongs to whoever first collects it; stars from before count as
  player 1's. The owners are saved with the file on a 16 kbit EEPROM, which the ROM's header asks for
  (on a flashcart whose menu sets the save type by hand, pick EEPROM 16k); with a 4 kbit one they last
  until the console is turned off.
- **Lockstep netplay in Ares, computer to computer:** a `NET=1` ROM, the same for either player,
  exchanges inputs and per-tick state hashes with the other console through the `sm64-online` app
  on each computer, which links to its console and talks UDP straight to the other app, picking each
  player's input delay from the ping and then from how early their inputs reach the other console. An
  earlier Python version played between a Mac and a Windows desktop on a home network.
- **Rooms** ([netplay/](netplay/README.md), Rust and a Cloudflare Worker): the host gets a short room
  code, the guest types it in, the host accepts, and the apps connect directly. Without the room
  server, the players swap player codes (each app's addresses, from public STUN servers) instead. The
  app has a window and a command line. Tested on one Mac so far.
- **On screen, in the HUD font:** "WAITING TO CONNECT" at power-on, "WAITING FOR PLAYER N" while a
  pass waits for the other console, then "CONNECTED TO NAME" for 3 seconds.
- **Stand-in for the other console** in non-`NET` builds: player 2 replays player 1's input from 15
  passes earlier (not in `LOCAL=1` builds, where controller 2 plays player 2).
- **Game modes** (`NET=1` and `LOCAL=1` builds, on the `modes` branch): **HORSE**, from its own button
  on the file select screen, takes turns at stars: see [Game modes](#game-modes).

Next: the SummerCart64 USB link on real hardware (the ROM runs on a console; the USB link isn't tried
yet), then a release. [docs/roadmap.md](docs/roadmap.md) has the plan, including the stretch
goal of the two players being in different stages at once, and why we aren't taking sm64coopdx's
approach.

## Base ROM

Apply Kaze's `SM64 Multiplayer Splitscreen.bps` to Super Mario 64 (USA)
(SHA-1 `9bef1128717f958171a4afac3ed78ee2bb4e86ce`) and save the result as `baserom.z64` in this
directory. The build checks its CRC32 (`0x2DA17419`). `NET=1` builds also need the vanilla ROM itself
as `vanilla.z64`, for its HUD font (Kaze's has a Z where the D was). ROMs are never committed.

## Release patch

`make NET=1 LINK=sc64 patch` writes `build/net-sc64/sm64-online.bps`: one patch from Super
Mario 64 (USA) to the ROM, Kaze's hack included, which players apply to their own vanilla ROM with any
BPS patcher. It copies what it can from that ROM (vanilla's font block among it) instead of carrying
it (`tools/bps.py`, which also applies patches and checks they reproduce the ROM).

`tools/release.sh VERSION` (like `v0.1.0`) publishes a GitHub release: it builds and checks the patch,
pushes the tag, and creates the release with the patch; GitHub Actions then adds the app builds.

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
- `NET=1` plays one side of a lockstep game with another console (`.../net/`), either player's: the
  app says which when the consoles connect (the host plays player 1). The controller in port 1 is the
  local player's. At power-on the console waits for the other one; after that each pass's input is
  used that player's input delay (picked by the app, and changed during the game) passes later on both
  consoles, and a pass waits for the other console's input. A mismatched state hash prints `net: desync
  at tick N`. With `REPLAY=`, player
  1's console replays the route as player 1 and player 2's console replays it 15 passes late, as the
  mirror stand-in did.
  Network builds' title screens read "Online Multiplayer" under the logo (`src/title.c`, made at build
  time from Kaze's subtitle by `tools/subtitle.py`), without the "By Kaze Emanuar" credit, and the
  crash screen asks to send it to Flo.
  `LINK=sc64` builds it for a real console on a SummerCart64 (`.../net-sc64/`), linked over USB to
  `sm64-online --sc64`; not tried on hardware yet.
- `LOCAL=1` plays on one console or in one Ares, without the network or the 15-pass mirror: player 2
  plays from controller 2, as in Kaze's hack (`.../local/`), with the game modes and without Kaze's
  credit on the title screen. `LOCAL=1 VIEW=1`
  (`.../local/view1/`) suits HORSE: one full-screen view, which follows whoever is running.
- `FIXED_TICKS=0` keeps Kaze's real-time logic scheduling, for comparison (`.../realtime/`).
- Quick display: `NET=1` builds, and `LOCAL=1` ones with `VIEW`, show each pass's frame at the end of
  that pass when the RDP finishes it in time, instead of with the next pass's, as Kaze's game (and
  vanilla) does: up to a pass (33 ms) less between the controller and the screen, for both players. A
  frame that misses goes up after the next pass's logic if it's finished by then, a video frame sooner
  than Kaze's; otherwise when Kaze's would. `QUICK_DISPLAY=0` shows each frame a pass later, as Kaze's
  (`.../no-quick-display/`). Only drawing changes, so it doesn't affect the game state, and a console
  with quick display can play one without. The perf log's `late=N sooner=M` counts frames that missed
  their own pass, and those shown a video frame sooner.
- `EXTRA_CFLAGS=...` for one-off diagnostics (rebuild from clean): `-DPERF_DETAIL_FROM=N
  -DPERF_DETAIL_TO=M` prints one line per pass in that range, `-DCHECKSUM_DUMP_TICK=N` dumps both
  MarioStates at tick N, `-DRENDER_WRITE_CHECK` reports drawing that changes an object
  (`renderwrite` lines; there should be none), `-DSKIP_TEST=N` has player N's console skip every third
  pass's drawing (the state hashes should still match). `-DMODES_TEST` with `AUTOPLAY=1` and `LOCAL=1` (or
  `NET=1`) clicks HORSE on the file select screen and plays a scripted game through every rule
  (`src/modes.c`, `src/autoplay.c`); add `-DMODES_TEST_SLOW` to leave each message up its full time,
  for screenshots. `-DMODES_TEST -DMODES_TEST_CHOICES` instead works the pick screen with the stick and
  goes through the choices: 100 coins then another star, an act, TTC's clock, WDW's water, DDD's sub,
  THI's tiny island,
  every star outside the main courses, Lakitu Skip and a Bowser course to the pipe, logging what each
  course has (`horse test:` lines).

## Testing

Every build prints over IS-Viewer, which Ares shows on the terminal it was started from:

- `perf` every 60 passes: pass time and its split into logic, drawing and waiting.
- `sum` every logic tick: a hash of the random seed, both MarioStates and every active object.
- `act` whenever player 1's action changes.

Tools:

- `tools/run_ares.sh ROM SECONDS OUTDIR [SECOND...]` runs a ROM in Ares unthrottled with its window
  moved to the second display, saves the log, and screenshots only the Ares window. The run ends after
  SECONDS, when Ares is closed, or at logic tick N with `STOP_AT_TICK=N`; `SHOT_AT_TICKS="N ..."`
  screenshots at those ticks, and `SHOT_ON=REGEX` a moment (`SHOT_DELAY`, 0.3 s) after each log line
  that matches it (game modes log `horse: chosen`, `horse: show N`, `horse: pick` and `horse: run ...`).
- `tools/compare_sums.py LOG1 LOG2` reports the first tick at which two runs diverge. For lockstep,
  `VIEW=1` and `VIEW=2` runs of the same input must not diverge.
- `tools/online_test.sh ROM SECONDS OUTDIR [sm64-online option...]` plays a `NET=1` ROM against itself
  in two Ares instances stacked on the second display, each with its own `sm64-online`: in a room on
  `ROOM_SERVER=URL`, or swapping player codes without it. `--sim-latency-ms`, `--sim-jitter-ms` and `--sim-loss` simulate the internet.
  Logs go to `OUTDIR/player1` and `OUTDIR/player2`.

Ares saves `--setting` values into its settings file on exit, so the scripts run it with a copy of
the user's.

Recorded routes live in `routes/` (`make REPLAY=routes/<name>.log VIEW=1`):

- `castle.log`: power-on, Game A, the intro, into the castle, through the basement door and back,
  around the lobby, then into the Bob-omb Battlefield painting (3688 ticks).

## Playing online

With `sm64-online` ([netplay/README.md](netplay/README.md)) on each computer and the `NET=1` ROM:
`build/net/` for Ares, `build/net-sc64/` for a real console on a SummerCart64. The host plays player 1
and gets a room code; the other player types it in to join as player 2; the host accepts.

- **Real console:** boot the ROM from the SummerCart64's SD card as usual, with its USB plugged into
  the computer, then run `sm64-online` for its window, or `sm64-online host --sc64 --server URL` /
  `sm64-online join CODE --sc64 --server URL`. The USB link isn't tried on hardware yet.
- **Ares** (for tests, from the command line): start Ares with
  `--setting DebugServer/Enabled=true --setting DebugServer/Port=9123 --setting Input/Defocus=Allow`
  first (by default Ares pauses the game while it's in the background, as it is while the code is
  typed). Ares has to keep full speed on both computers, or both games slow down to the slower one.
- If the connection drops mid-game, both games freeze with "WAITING FOR PLAYER N" on screen and the
  apps keep trying for up to 5 minutes; the games carry on when they get through. Closing Ares or the
  app on either computer ends the game (Ares accepts its debug client only once).

## Game modes

On the `modes` branch, `NET=1` and `LOCAL=1` builds have game modes. The file select screen has a
fourth button, HORSE, next to SCORE, COPY and ERASE (where vanilla has its sound button). Picking a
file plays Kaze's game, where both players play at once, as before.

**HORSE** is the basketball game with a star's time as the shot. Mario collects L-U-I-G-I and Luigi
M-A-R-I-O; five letters lose.

1. Warm-up: a random star (one of the 15 courses' six act stars). Each player accepts it (A) or vetoes
   it (B); once either accepts, it's the warm-up star, and if both veto, another comes up. Mario runs
   it, then Luigi; the faster sets the first star (a coin toss on a tie, or if neither gets it). No
   letters.
2. Each round the setter picks a star and runs it first; the other player then runs the same star to
   match the time. On the pick screen the stick moves up and down between rows and changes the one
   between `< >` with left and right:
   - **Course**: the 15 courses, then BITDW, BITFS, BITS, PSS, COTMC, TOTWC, VCUTM, WMOTR, SA and
     CASTLE.
   - **Star**: a course's six stars and 100 coins; the red coins (and in the Bowser courses the
     **route** to the pipe, without the star); PSS's box and its under-21-seconds star; in the castle
     Toads 1-3, MIPS 1 and 2, and the **Lakitu Skip** route.
   - **Then star** (100 coins only): another star to get after the 100-coin star, which doesn't leave
     the course; the run ends with the second. Grabbing the second first fails, as it leaves the course.
   - **Level as star**: the act the course loads as, by default the star's own (act 1 for 100 coins):
     WF as star 1 for star 3, without the bird, the cannon's Bob-omb and the fortress.
   - **Clock** (TTC: slow, fast, random or stopped, by default stopped), **water** (WDW: low, middle or
     high, by default low), **island** (THI: huge or tiny, by default huge) and **sub** (DDD: whether
     Bowser's sub is there, by default yes): what entering through the castle's painting would have
     set, and DDD's sub until Bowser in the Fire Sea is beaten.
3. Before every run the runner presses A when ready; the ready check shows the star, the choices that
   aren't the star's usual ones and, for the second run, the time to beat.

| The setter's run | The other player's run | Letter | Sets the next star |
|---|---|---|---|
| Dies or fails | Doesn't run | None | The other player |
| Gets the star in time T | Slower than T, dies or fails | The other player | The setter |
| Gets the star in time T | Exactly T (to the 1/30 s tick) | None | The setter |
| Gets the star in time T | Faster than T | None | The other player |

A run starts when the course has loaded (no act select, no course intro) and ends when the runner grabs
a star or dies. Grabbing a different star, Exit Course from the pause menu, or leaving the course
fails. The Bowser and secret courses start as entered from the castle. Toad's and MIPS's stars start at
the nearest door (the basement's for Toad 1 and MIPS, upstairs for Toads 2 and 3), with 50 stars and
the doors they open in the save (and MIPS's first star for his second). Routes end as the runner
enters the pipe, or opens the castle's front door: Lakitu Skip starts in the castle grounds as on a new
file, with the bridge's Lakitu, from the intro's pipe (without Peach's letter and the flight over the
grounds), and its time starts once Mario can move. HORSE plays on a save of its own, in file A's place in memory only (never written to the
cartridge): no stars, every cap switch pressed. So every star can be played, and two consoles start
alike whatever their own saves hold. Every run starts from it with full health, and a round's two runs
start from the same random seed. While one player runs, the other is taken out of the level, and both
screens follow the runner. Online, a run has no input delay for the runner: their console plays it as
offline and sends their input as it goes, and the other console replays it a moment later (it can be
up to half a second behind before the runner's waits for it); the consoles go back to lockstep for the
result. The time runs at the bottom right, by the camera icon, and both players'
letters stay at the bottom left, by their names (online, the names they connected with; otherwise
MARIO and LUIGI). Messages stop the game and wait for a player to press A; they sit on a translucent
box, and stars' names are in the game's own text font, from its own list. L while a star is being
picked asks whether to quit. When HORSE ends, the game goes back to the title screen with the player's
own save. The warm-up star and coin toss come from HORSE's own random numbers, seeded from both players'
inputs since power-on.

In `LOCAL=1` builds either controller plays whoever's turn it is, and a controller whose player has
voted votes for the other player too, so one person can try it alone.
Single-view builds (`VIEW=`, `NET=1`) put the power meter back at the top centre, as vanilla has it.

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
- `src/view.c` and `src/hud.c` draw one player's view and HUD in single-view builds; `src/stars.c` keeps
  whose stars are whose.
- `src/room.c` keeps both players' rooms updated whichever view is drawn (Kaze computes a player's
  room while drawing their view).
- `src/render_state.c` undoes drawing's changes to objects' animation state (`oAnimState`), which
  would otherwise depend on which objects are on screen.
- `src/net.c` is the lockstep: connecting, delaying and exchanging inputs, comparing state hashes. In
  passes only one player plays (HORSE runs, `modes_solo_player`), that player's console goes ahead
  without delay and the other follows.
  It talks to the other console through `src/link.h`; `src/link_ares.c` is the Ares mailbox at
  `0x80270000`; `src/link_sc64.c` (`LINK=sc64`) is USB through a SummerCart64. `src/notice.c` draws the notices in the HUD font.
- `netplay/` is the computer's side (see its README): the `sm64-online` app in Rust (rooms and player
  codes, the console link through Ares's debug server or a SummerCart64, UDP hole punching, the input
  delay, a reliable ordered stream of the consoles' messages) and the room server, a Cloudflare Worker.
  `tools/online_test.sh` plays a game on one computer.
- `src/checksum.c`, `src/perf.c`, `src/render_check.c` and `src/isviewer.c` are the test output;
  `src/autoplay.c` the scripted input.
- `src/hack.h` and `src/hack.ld` describe the parts of Kaze's hack the code touches.
