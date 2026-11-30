# sm64-online

Online play for Kaze Emanuar's *SM64 Multiplayer Splitscreen* with the `NET=1` ROMs from this
repository: lockstep input netplay, where both consoles run the same game and swap only controller input.
The host plays player 1 and gets a room code; the guest plays player 2 and types it in; the host accepts;
then the two apps connect directly, with no server in between.

- `app`: the program each player runs (`sm64-online`). It starts Ares with the right ROM, links to the
  console through Ares's debug server, meets the other player through the nodes, and relays the
  consoles' messages.
- `node`: the rendezvous server (`sm64-online-node`). It lists rooms by code and passes join requests
  and answers between hosts and guests, so the two apps learn each other's public addresses. Game
  traffic never goes through it.
- `proto`: the message formats both share (UDP; documented in `proto/src/lib.rs`).

## Building

Rust 1.92 or newer: `cargo build --release`. The programs go to `target/release/`.

## Running a node

```sh
sm64-online-node [--port N]    # UDP, default 46400
```

Open that UDP port to the internet. A node keeps rooms only in memory, sees only IP addresses, room
codes and names, and limits how many rooms one address can list and how many codes it can try. Apps use
every node in their list at once, so any one node that's up is enough to meet.

## Playing

Run `sm64-online` with no arguments for its window. In Settings, set where Ares and the ROM are, and
the nodes (one `address[:port]` per line). Then:

- **Host a game**: Ares starts, and the window shows the room code to send to the other player. When
  they join, accept or decline. The host plays player 1.
- **Join**: type the code. Ares starts; the guest plays player 2.

It's the same ROM either way: the app tells the console which player it plays when they connect.

If the connection drops mid-game, both games freeze and the apps keep trying for up to 5 minutes.
Ares accepts its debug connection once per launch, so the app starts a new Ares for each game, and
closes it when the app closes.

A real console on a SummerCart64 (`--sc64` on the command line) boots the ROM from its SD card as
usual and links to the app over USB; not tried on hardware yet. From the command line with Ares,
start the ROM in Ares yourself with
`--setting DebugServer/Enabled=true --setting DebugServer/Port=9123 --setting Input/Defocus=Allow`, then:

```sh
sm64-online host --node ADDR [--yes]
sm64-online join CODE --node ADDR
```

`--yes` accepts the first guest. `../tools/room_test.sh` plays a game between two Ares instances this
way, with a node, all on one computer.

## How it works

1. Each app sends to the nodes from its one UDP socket, so a node sees the public address the app's
   router gives that socket. The host lists its room every 5 seconds; the guest asks to join every
   second until answered.
2. The node passes the guest's request (name, public and home-network addresses) to the host. The host
   answers through the node, which, on accept, tells the guest the host's addresses.
3. Both apps send hellos to every address the other might have. The first to get through opens a path
   through both routers (UDP hole punching). Every peer packet carries the join's random id, so stray
   packets are ignored.
4. The host's app picks the input delay from the ping: the fewest 33 ms passes that cover the one-way
   trip and both console links.
5. Each peer packet carries every console message the other side hasn't acknowledged, so a lost packet
   is made up by the next one.

Routers that change the public port for every destination (some mobile and corporate networks) defeat
step 3; Tailscale works around them.
