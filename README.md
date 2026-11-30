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
- **Lockstep netplay in Ares, computer to computer:** `NET=1` builds exchange inputs and per-tick
  state hashes with the other console. `tools/netplay.py` on each computer reads and writes the
  console's mailbox in RAM through Ares's debug server and talks UDP straight to the other computer,
  picking the input delay from the ping. Played between a Mac and a Windows desktop on a home network.
- **Rooms and an app with a window** ([netplay/](netplay/README.md), Rust): the host gets a room code,
  the guest types it in, the host accepts. Rendezvous nodes that anyone can run introduce the two
  apps, which then connect directly. Tested on one Mac so far; replaces `netplay.py` once packaged.
- **Stand-in for the other console** in non-`NET` builds: player 2 replays player 1's input from 15
  passes earlier.

Next: packaging the app for Windows, the Steam Deck and the Mac, a first public node, then the
SummerCart64 USB link. [docs/roadmap.md](docs/roadmap.md) has the plan, including the stretch
goal of the two players being in different stages at once, and why we aren't taking sm64coopdx's
approach.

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
- `NET=1` (with `VIEW=1` or `VIEW=2`) plays that player's side of a lockstep game with another
  console (`.../net/view1/`). The controller in port 1 is the local player's. At power-on the console
  waits for the other one; after that each pass's input is used the input delay (picked by
  `tools/netplay.py`) passes later on both consoles, and a pass waits for the other console's input. A mismatched state hash prints
  `net: desync at tick N`. With `REPLAY=`, player 1's console replays the route as player 1 and player
  2's console replays it 15 passes late, as the mirror stand-in did.
  `LINK=sc64` builds it for a real console on a SummerCart64 (`.../net-sc64/`), linked over USB to
  `sm64-online --sc64`; not tried on hardware yet.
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
- `tools/net_test.sh ROM1 ROM2 SECONDS OUTDIR [netplay.py option...]` plays two `NET=1` builds against
  each other in two Ares instances stacked on the second display, each with its own
  `tools/netplay.py`, the two talking over localhost. `--sim-latency-ms`, `--sim-jitter-ms` and
  `--sim-loss` simulate the internet. Logs go to `OUTDIR/player1` and `OUTDIR/player2`.

Ares saves `--setting` values into its settings file on exit, so the scripts run it with a copy of
the user's.

Recorded routes live in `routes/` (`make REPLAY=routes/<name>.log VIEW=1`):

- `castle.log`: power-on, Game A, the intro, into the castle, through the basement door and back,
  around the lobby, then into the Bob-omb Battlefield painting (3688 ticks).

## Playing online

So far in Ares, on macOS, Linux (Steam Deck) or Windows. Each player needs Ares (v148), Python 3 (on
SteamOS already; on Windows from python.org), a controller, this repository's `tools/` folder, and
the ROM for their player: `make NET=1 VIEW=1` for player 1, `make NET=1 VIEW=2` for player 2
(`build/net/view1/`, `build/net/view2/`).

For Windows, `python3 tools/package_windows.py` puts all of it (Ares, a portable Python, both ROMs, a
launcher per player) in `build/sm64-splitscreen-online-windows.zip`: unzip it there and double-click
`Player 2.bat`. It has the ROMs in it, so it is for your own computers. Elsewhere:

1. Start the ROM in Ares with its debug server on, and with input allowed while Ares is in the
   background (by default Ares pauses the game then):
   `ares --setting DebugServer/Enabled=true --setting DebugServer/Port=9123 --setting Input/Defocus=Allow ROM`
   (Ares keeps the settings afterwards). The console waits on a black screen.
2. Run `python3 tools/netplay.py` (Windows: `py tools\netplay.py`). It prints a code, the computer's
   public and home-network addresses; send it to the other player and paste theirs when asked.
3. When both are connected, player 1's side picks the input delay from the ping (1 pass, 33 ms, when
   it can), and both games start.

- Ares has to keep full speed on both computers, or both games slow down to the slower one. Keep its
  normal speed settings (the test scripts run it unthrottled, which is different).
- If the codes don't connect (some routers and mobile networks block it): install Tailscale on both
  computers and use `--peer <the other computer's Tailscale address>:46464`, or forward UDP port 46464
  on one router and give the other player that public address.
- If the connection drops mid-game, both games freeze with "WAITING FOR PLAYER N" on screen and
  `netplay.py` keeps trying for up to 5 minutes; the games carry on when it gets through. Closing Ares
  or `netplay.py` on either computer ends the game (Ares accepts its debug client only once).
- Windows Firewall asks whether to allow Python on the first run.
- Not tried yet on the Steam Deck or Windows.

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
- `src/net.c` is the lockstep: connecting, delaying and exchanging inputs, comparing state hashes.
  It talks to the other console through `src/link.h`; `src/link_ares.c` is the Ares mailbox at
  `0x80270000`; `src/link_sc64.c` (`LINK=sc64`) is USB through a SummerCart64. `src/notice.c` draws "WAITING FOR PLAYER N" over the frozen frame when a pass has
  waited half a second.
- `netplay/` is the Rust app and rendezvous node that replace `netplay.py` (see its README);
  `tools/room_test.sh` plays a game through a room on one computer.
- `tools/netplay.py` is the computer's side: connection codes (STUN), UDP hole punching, choosing
  the input delay, and a reliable ordered stream of the consoles' messages. `tools/ares_link.py`
  reads and writes the mailbox through `tools/ares_gdb.py`, a minimal client for Ares's debug server.
- `src/checksum.c`, `src/perf.c`, `src/render_check.c` and `src/isviewer.c` are the test output;
  `src/autoplay.c` the scripted input.
- `src/hack.h` and `src/hack.ld` describe the parts of Kaze's hack the code touches.
