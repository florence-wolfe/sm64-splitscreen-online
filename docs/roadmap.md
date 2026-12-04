# Roadmap

## Next: netplay

1. **Netplay in Ares between two computers** (macOS, Steam Deck, Windows):
   - Done: lockstep (`src/net.c`, `NET=1`). The consoles connect at power-on, swap inputs every pass,
     and swap per-tick state hashes so a desync is caught on the tick it happens.
   - Done: a Python relay on each computer (since replaced by the app). Connection codes from STUN, UDP hole punching, the
     input delay picked from the ping, and every packet carrying all unacknowledged messages so a lost
     packet costs no resend wait. Tested on one Mac over localhost with simulated latency and loss.
   - Done: Mac to Windows on a home network (the Python relay, input delay 1, no desync). Connection drops
     freeze both games with "WAITING FOR PLAYER N" on screen until the link is back (up to 5 minutes).
   - Done: the `netplay/` Rust app (window and command line) and rendezvous node: room codes, the host
     accepts or declines, nodes anyone can run, apps using several nodes at once.
   - Done: player codes instead of the node, for now (two friends playing, no server to run): each app
     shows its public address (from public STUN servers) as a code, and the players swap codes.
   - Done: rooms again, on a Cloudflare Worker (`netplay/worker`, a Durable Object per room) instead
     of the UDP node: short room codes with no address in them, the host accepts. Player codes stay
     for when the room server can't be reached.
   - Done: each player's own input delay, changed during the game from what the consoles measure (how
     early each player's inputs arrive, and hitches), and the console that runs ahead holding a pass back
     a frame (`netplay/README.md`, step 4). Between two Ares paced in real time with 30-40 ms simulated
     one way, the delays stay at 2-3 and both consoles' state hashes match through every change. Ares's
     clocks jitter by tens of ms against real time, so it holds a console back every few seconds there;
     next, how often on two consoles, and whether the thresholds in `netplay/app/src/delays.rs` suit
     real networks (Wi-Fi's jitter spikes).
   - Next: packages of the app for Windows, the Steam Deck and the Mac; trying it over the internet.
2. **USB netplay on hardware** (needs a SummerCart64; Ares doesn't emulate the cartridge's USB): the ROM
   runs on a console and shows "WAITING TO CONNECT"; the USB link isn't tried yet. `src/link_sc64.c`
   (`LINK=sc64`) behind `src/link.h`, sharing the cartridge bus with the game's ROM and audio reads, and
   the app's window or `sm64-online --sc64` (`netplay/app/src/sc64.rs`). First test: the real console against Ares on the same Mac, both
   replaying the castle route, comparing their state hashes.
3. **One-console hardware test:** the computer plays player 2 from a recorded route over USB, which
   tests the whole input path before a second console is involved.
4. **Two consoles on a home network, then over the internet.** Measure performance on hardware,
   mainly graphics (RDP) time, which Ares doesn't measure, then try further performance levers such as
   RDP settings and microcode.

Lockstep adds input delay: together, the two players' delays cover the round trip (including the
console links), rounded up to whole 33 ms passes; the app starts both from the ping and then follows
how early each player's inputs actually arrive (`netplay/README.md`). Fine within a region,
noticeable across continents. Rollback netcode would hide it by re-running several
ticks of logic in one frame; that probably doesn't fit in the 10-15 ms of idle time
per pass measured in Ares, but measure it before ruling it out.

## Game modes (the `modes` branch)

Done in Ares (`LOCAL=1 VIEW=1`, and over netplay between two Ares with simulated latency and loss,
identical through a whole game): HORSE from its button on the file select screen, on its own save,
with the warm-up vote, picking a star, the runner's ready check, timed runs, the waiting player parked, both screens
following the runner, letters by the players' names, and back to the title screen at the end. A scripted game (`-DMODES_TEST`) goes through
every rule.

Next:

- Try it on a console from the SD card (`LOCAL=1`) and between two computers.
- In split-screen `LOCAL=1` builds the waiting player's half shows their own camera, up in the sky where
  they're parked; it should follow the runner too.
- More modes.

## Later: snapshot resync

One console sends its game state to the other, which loads it and carries on in lockstep. The object
pool alone is about 145 KiB (240 x `0x26C`), so a snapshot is a few hundred KiB: a short pause. The
work is finding every piece of state the logic reads; the per-tick checksum shows what was missed.

It recovers from a dropped connection or a desync, and it is the base for the stretch goal below.

## Stretch goal: players in different stages

SM64 holds one level in memory, so with lockstep both players are always in the same level: in Kaze's
hack, when one player enters a painting, both warp (tick 3337 of `routes/castle.log`). The plan for
separate stages:

- While the players are in different stages, each console runs only its own stage. The consoles send
  each other events: a star collected, a death, a level entered. Star, key and door flags are bits, so
  the two save files merge by ORing them.
- When one player enters the other's stage, the consoles go back to lockstep. Events can't rebuild that
  stage, which has been running on the other console (enemies moved, coins collected, the random seed
  advanced), so the joining console needs an exact copy:
  - **Reload on join (first version, castle only):** both consoles reload the area together with both
    players' positions. Loading an area from the same inputs gives the same result on both. It resets
    the area's enemies and coins, which is fine in the castle but loses a player's progress in a course.
  - **Snapshot join (anywhere):** the host console sends its state (see snapshot resync above).
- Changes to Kaze's hack, from the binary only: warp only the player who entered, and run a world with
  the other player parked (absent).

## Not planned: sm64coopdx's approach

sm64coopdx has each client simulate its own stage and replicate objects between clients. It suits a
PC with source code; for this project:

- Every kind of object needs its own sync rules (which client owns it, which fields are sent), which
  needs the game's source: a rewrite for the N64 rather than a patch over Kaze's hack.
- Packaging object state costs CPU every frame on the hardware we're trying to speed up.
- The clients' worlds can disagree (both players kill the same Goomba), which needs conflict rules.

Its one real advantage is that a player's own character never waits for the network (no input delay).
