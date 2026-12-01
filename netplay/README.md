# sm64-online

Online play for Kaze Emanuar's *SM64 Multiplayer Splitscreen* with the `NET=1` ROMs from this
repository: lockstep input netplay, where both consoles run the same game and swap only controller input.
Each player's app shows a code; the two players send each other theirs (in a chat, say); then the two
apps connect directly, with no server of ours in between. The host plays player 1, the other player
(join) player 2.

- `app`: the program each player runs (`sm64-online`). It links to the console (a SummerCart64's USB,
  or for tests Ares's debug server), meets the other player by codes, and relays the consoles'
  messages.
- `node`: a rendezvous server (`sm64-online-node`) for short room codes instead of swapped player
  codes: it lists rooms and passes join requests and answers between hosts and guests. The app doesn't
  use it for now; it's kept for later.
- `proto`: the message formats both share (UDP; documented in `proto/src/lib.rs`).

## Building

Rust 1.92 or newer: `cargo build --release`. The programs go to `target/release/`.

## Running a node

```sh
sm64-online-node [--port N]    # UDP, default 46400
```

Not used by the app for now. Open that UDP port to the internet. A node keeps rooms only in memory, sees only IP addresses, room
codes and names, and limits how many rooms one address can list and how many codes it can try. Apps use
every node in their list at once, so any one node that's up is enough to meet.

## Playing

Run `sm64-online` with no arguments for its window. It plays a real console on a SummerCart64: boot
the ROM (`build/net-sc64/`) from the SD card as usual, with the cartridge's USB plugged into the
computer. One of you clicks **Host a game** (player 1), the other **Join a game** (player 2). Each
window then shows that player's code: send it to the other player, type theirs in, and click Connect.

It's the same ROM either way: the app tells the console which player it plays when they connect. The
USB link isn't tried on hardware yet.

If the connection drops mid-game, both games freeze and the apps keep trying for up to 5 minutes.

For tests, the command line also plays in Ares. Start the Ares ROM (`build/net/`) in Ares with
`--setting DebugServer/Enabled=true --setting DebugServer/Port=9123 --setting Input/Defocus=Allow`, then:

```sh
sm64-online host    # or join
```

It prints its code and reads the other player's from the terminal. Add `--sc64` for a console on a
SummerCart64 instead. Ares accepts its debug connection once per launch, so restart it for each game.
`../tools/online_test.sh` plays a game between two Ares instances this way, all on one computer.

## How it works

1. Each app asks public STUN servers (Google's and Cloudflare's) for the public address its router
   gives its one UDP socket, and shows it with its home-network address as a 20-character code, 4 bits
   of which are a check against typing mistakes. While it waits for the other player's code it asks
   again every 20 seconds, so the router keeps that address.
2. The players send each other their codes. Each app makes the session, a number both share, from the
   two codes.
3. Both apps send hellos (with the player's name) to every address the other might have. The first to
   get through opens a path through both routers (UDP hole punching). Every peer packet carries the
   session, so stray packets are ignored.
4. The host's app picks the input delay from the ping: the fewest 33 ms passes that cover the one-way
   trip and both console links.
5. Each peer packet carries every console message the other side hasn't acknowledged, so a lost packet
   is made up by the next one.

Routers that change the public port for every destination (some mobile and corporate networks) defeat
step 3; Tailscale works around them.
