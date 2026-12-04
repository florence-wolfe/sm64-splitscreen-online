# sm64-online

Online play for Kaze Emanuar's *SM64 Multiplayer Splitscreen* with the `NET=1` ROMs from this
repository: lockstep input netplay, where both consoles run the same game and swap only controller input.
The host plays player 1 and gets a short room code; the other player (join) plays player 2 and types it
in; the host accepts; then the two apps connect directly. Without the room server, the players swap
player codes instead (in a chat, say), which hold each app's addresses.

- `app`: the program each player runs (`sm64-online`). It links to the console (a SummerCart64's USB,
  or for tests Ares's debug server), meets the other player in a room or by player codes, and relays
  the consoles' messages.
- `worker`: the room server, a Cloudflare Worker. It keeps each room in a Durable Object and passes
  join requests and answers between hosts and guests. Game traffic never goes through it.
- `node`: an older rendezvous server (`sm64-online-node`, UDP) for rooms; the app doesn't use it any
  more.
- `proto`: the message formats the apps share (UDP; documented in `proto/src/lib.rs`).

## Building

Rust 1.92 or newer: `cargo build --release`. The programs go to `target/release/`. On Linux,
serialport needs libudev (`libudev-dev` on Debian and Ubuntu).

GitHub Actions (`.github/workflows/build.yml`) tests and builds the app for macOS (Apple Silicon),
Windows and Linux on every push, and adds the builds to the release for each tag like `v0.1.0`
(`../tools/release.sh` makes the release, with the ROM patch).
On macOS the build is an app, `SM64 Splitscreen Online.app` (`packaging/macos-app.sh`), so the Finder opens its
window without a Terminal window; the command line is inside it, at
`"SM64 Splitscreen Online.app/Contents/MacOS/sm64-online"`. macOS stops a downloaded app Apple hasn't notarized:
right-click it and choose Open the first time, or run `xattr -dr com.apple.quarantine "SM64 Splitscreen Online.app"`.
On Windows, opened from Explorer, the program closes the console window Windows gives it; run from a
terminal, it keeps printing there. It carries its icon and version information (`app/build.rs`), without
which Defender takes an unsigned program for malware more readily; the icon is
`packaging/icon.png`, drawn for the app.

The window checks GitHub for a newer release when it opens (`app/src/update.rs`, as in Frameback) and
offers it on its first screen, not during a game. The update downloads that platform's build, checks it
against the release's `SHA256SUMS` (which the workflow adds), and after the app quits a script puts it
in place of the old one (the app on macOS, the program elsewhere) and opens it again. Builds run from
cargo's `target/` folder never update. A release's tag has to match the app's version in `Cargo.toml`,
which the workflow and `tools/release.sh` check.

## The room server

It runs on Cloudflare's free plan. From `worker/`, with [wrangler](https://developers.cloudflare.com/workers/wrangler/)
(`npx wrangler login` once):

```sh
npx wrangler dev       # locally, on http://127.0.0.1:8787
npx wrangler deploy    # to your Cloudflare account
```

`src/index.ts` documents its requests. Ours is `https://sm64-online-rooms.simbojimbo.workers.dev`,
which the window uses unless Settings says otherwise. It sees the players' IP addresses and names, as
any server that introduces them would. A room closes 30 seconds after the host's app stops asking for
news.

## Playing

Run `sm64-online` with no arguments for its window. It plays a real console on a SummerCart64: boot
the ROM (`build/net-sc64/`) from the SD card as usual, with the cartridge's USB plugged into the
computer. Then:

- **Host a game** (player 1): the window shows the room code to send to the other player. When they
  join, accept or decline.
- **Join** (player 2): type the room code first.

With the room server's address cleared in Settings, the window swaps player codes instead: one of you
clicks Host, the other Join, and each window shows that player's code to send to the other, with a
field for theirs. Player codes hold the app's public IP address, so send them only to the other
player.

It's the same ROM either way: the app tells the console which player it plays when they connect.

The app finds the cartridge's serial port by itself. A Mac with FTDI's driver installed beside Apple's
lists the cartridge twice, and only one port answers (the one named after the cartridge's serial
number, which the app tries first); if the app still picks the wrong one, choose the port under
**SummerCart64 port** in Settings, or pass `--sc64-port PATH` on the command line.

If the connection drops mid-game, both games freeze and the apps keep trying for up to 5 minutes.

For tests, the command line also plays in Ares. Start the Ares ROM (`build/net/`) in Ares with
`--setting DebugServer/Enabled=true --setting DebugServer/Port=9123 --setting Input/Defocus=Allow`, then:

```sh
sm64-online host --server URL [--yes]      # prints the room code; --yes accepts the first guest
sm64-online join CODE --server URL
sm64-online host                           # or join: prints a player code, reads the other's
```

Add `--sc64` for a console on a SummerCart64 instead (`--sc64-port PATH` to name its serial port, and
`--isv-log PATH` for the console's log). Ares accepts its debug connection once per
launch, so restart it for each game. `../tools/online_test.sh` plays a game between two Ares instances
this way, all on one computer (in a room with `ROOM_SERVER=URL`, by player codes without).

## How it works

1. Each app asks public STUN servers (Google's and Cloudflare's) for the public address its router
   gives its one UDP socket. While it waits for the other player it asks again every 20 seconds, so
   the router keeps that address.
2. In a room, each app sends that address and its home-network address to the room server, which,
   once the host accepts, gives each the other's and a session number. With player codes, each app
   shows its addresses as a 20-character code (4 bits of which are a check against typing mistakes),
   the players swap codes, and each app makes the session from the two codes.
3. Both apps send hellos (with the player's name) to every address the other might have. The first to
   get through opens a path through both routers (UDP hole punching). Every peer packet carries the
   session, so stray packets are ignored.
4. The host's app picks both players' input delays. They start the same, from the ping: the fewest
   33 ms passes that cover the one-way trip (from the 90th-percentile ping of the first 25, so one stray
   slow ping doesn't set it) and both console links. Then they follow what the consoles measure: every
   second each console reports how early the other player's inputs arrived and whether its picture
   hitched waiting for one. Between them the two delays have to cover the round trip, whatever the
   split: when the two leads together fall short and a console hitched waiting (not because a console
   was running slow on its own, which no delay fixes), the lower delay goes up a pass; when together
   they have had a pass to spare for 5 seconds, the higher comes down. So the two players' delays can
   differ by a pass. How the spare time splits between them depends on how the two consoles' frames
   line up, which drifts: the faster console runs ahead until it waits for the other's input every
   pass. When one player's inputs have more than a pass to spare beyond the other's (more than a video
   frame once a console hitched), the host's app tells that player's console to hold one pass back a
   video frame, which repeats a frame on its screen. `--delay N` keeps both delays at N all game
   instead.
5. Each peer packet carries every console message the other side hasn't acknowledged, so a lost packet
   is made up by the next one.

Routers that change the public port for every destination (some mobile and corporate networks) defeat
step 3; Tailscale works around them.
