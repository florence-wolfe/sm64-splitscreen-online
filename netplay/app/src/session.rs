//! The game between the two apps, once each has the other's code (direct.rs): open a path through both
//! routers (each sends hellos to every address the other might have until one answers), ping, pick
//! both players' input delays (the host, player 1: from the ping, then from what the consoles measure,
//! delays.rs), and relay the consoles' messages as a reliable, ordered stream in which every packet
//! carries all messages the other side hasn't acknowledged, so a lost packet is made up by the next one
//! instead of a resend after a timeout.
//!
//! If the other app goes quiet (Wi-Fi or internet dropping out), both games freeze where they are and
//! this keeps trying for up to RECONNECT; the games carry on when it gets through again.

use crate::console::Msg;
use crate::delays::{Action, Delays, Report, Why};
use crate::link::{Link, LinkError};
use crate::net::Net;
use crate::play::{Event, Ui, log, role_message};
use sm64_online_proto::{DecodeError, MAX_PER_PACKET, Packet, Peer, VERSION, decode, encode_peer};
use std::collections::VecDeque;
use std::net::SocketAddrV4;
use std::time::{Duration, Instant};

pub const NET_HELLO: u8 = 1; // src/link.h
const NET_START: u8 = 4;
const NET_DELAY: u8 = 8;
const NET_HOLD: u8 = 9;
pub const MAX_DELAY: u32 = 8; // NET_MAX_INPUT_DELAY, src/net.h
/// A game-loop pass: two NTSC video frames.
pub const PASS: f64 = 2.0 * 1001.0 / 60000.0;
const MARGIN: f64 = 0.003;
const RESEND: Duration = Duration::from_millis(10);
const KEEPALIVE: Duration = Duration::from_millis(250);
const HELLO_EVERY: Duration = Duration::from_millis(100);
const PING_EVERY: Duration = Duration::from_secs(1);
/// Pings before the input delay is chosen, and how often.
const PINGS_FOR_DELAY: usize = 25;
const FAST_PING_EVERY: Duration = Duration::from_millis(20);
const STATUS_EVERY: Duration = Duration::from_secs(5);
/// Quiet this long while opening the path: give up. The other player may still be typing this
/// app's code.
const PUNCH: Duration = Duration::from_secs(300);
/// Quiet this long: the connection is lost, but keep trying.
const LOST: Duration = Duration::from_secs(5);
/// Quiet this long: give up.
const RECONNECT: Duration = Duration::from_secs(300);

/// The reliable, ordered stream of console messages.
#[derive(Default)]
pub struct Stream {
    next_seq: u32,
    unacked: VecDeque<(u32, Msg)>,
    /// The next sequence number from the other side.
    expected: u32,
}

impl Stream {
    pub fn push(&mut self, message: Msg) {
        self.unacked.push_back((self.next_seq, message));
        self.next_seq += 1;
    }

    pub fn extend(&mut self, messages: impl IntoIterator<Item = Msg>) {
        for m in messages {
            self.push(m);
        }
    }

    fn packet(&self) -> Peer {
        let first = self.unacked.front().map_or(self.next_seq, |(seq, _)| *seq);
        let messages = self.unacked.iter().take(MAX_PER_PACKET).map(|(_, m)| *m).collect();
        Peer::Data { ack: self.expected, first, messages }
    }

    /// Returns the messages that are new, in order.
    fn receive(&mut self, ack: u32, first: u32, messages: &[Msg]) -> Vec<Msg> {
        while self.unacked.front().is_some_and(|(seq, _)| *seq < ack) {
            self.unacked.pop_front();
        }
        let mut new = vec![];
        for (i, m) in messages.iter().enumerate() {
            if first + i as u32 == self.expected {
                new.push(*m);
                self.expected += 1;
            }
        }
        new
    }
}

/// The share of pings the input delay covers: a stray slow ping (the first game between a console
/// and Ares saw 447 ms among pings of a few) costs a stutter, not a quarter second of lag all game.
const DELAY_COVERS: f64 = 0.9;

/// The fewest passes that cover the one-way trip (half the DELAY_COVERS-percentile ping, both console
/// links and a margin), and that one-way time in seconds.
fn choose_delay(rtts: &[f64], local_link_ms: u16, peer_link_ms: u16) -> (u32, f64) {
    let mut sorted = rtts.to_vec();
    sorted.sort_by(f64::total_cmp);
    let index = ((sorted.len() as f64 * DELAY_COVERS).ceil() as usize).clamp(1, sorted.len().max(1)) - 1;
    let ping = sorted.get(index).copied().unwrap_or(0.0);
    let one_way = ping / 2.0 + f64::from(local_link_ms + peer_link_ms) / 1000.0 + MARGIN;
    ((one_way / PASS).ceil().clamp(1.0, f64::from(MAX_DELAY)) as u32, one_way)
}

/// Tells the consoles a player's input delay (NET_DELAY), or to hold that player's console back a frame
/// (NET_HOLD).
fn console_message(kind: u8, player: usize, value: u32) -> Msg {
    let mut m = [0u8; 16];
    m[0] = kind;
    m[1] = player as u8;
    m[12..].copy_from_slice(&value.to_be_bytes());
    m
}

/// Both players' input delays, this app's player's first: "you 1 (33 ms), BOB 2 (67 ms)".
fn delays_text(player: u8, delays: [u32; 2], other: &str) -> String {
    let [own, theirs] = if player == 0 { delays } else { [delays[1], delays[0]] };
    let ms = |d: u32| f64::from(d) * PASS * 1000.0;
    format!("you {own} ({:.0} ms), {other} {theirs} ({:.0} ms)", ms(own), ms(theirs))
}

/// What player 1's app told the consoles, for its log.
fn action_text(action: &Action, player: u8, other: &str) -> String {
    let whose = |p: usize| if p == usize::from(player) { "Your".to_string() } else { format!("{other}'s") };
    match *action {
        Action::Delay { player: p, delay, ref why } => {
            let ms = f64::from(delay) * PASS * 1000.0;
            match why {
                Why::Spare(spare) => format!(
                    "{} input delay down to {delay} ({ms:.0} ms): the round trip had {:.0} ms to spare.",
                    whose(p),
                    spare * 1000.0
                ),
                Why::Hitches(n) => format!("{} input delay up to {delay} ({ms:.0} ms): {n} hitches in a second, waiting for inputs.", whose(p)),
            }
        }
        Action::Hold { player: p, ahead } => {
            format!("{} console holds back a frame: its player's inputs had {:.0} ms more to spare than the other's.", whose(p), ahead * 1000.0)
        }
    }
}

pub struct Game {
    pub player: u8,
    pub link_ms: u16,
    pub session: u64,
    pub candidates: Vec<SocketAddrV4>,
    /// Player 1 only: both players' input delay, kept all game, instead of the ones from the ping and
    /// the consoles' measurements.
    pub delay: Option<u32>,
    /// This player's, for the other app.
    pub name: String,
}

/// Plays until the game ends. Ok says how it ended normally (the other player left, or this one),
/// Err why it couldn't go on.
pub fn run(console: &mut dyn Link, net: &mut Net, mut stream: Stream, game: Game, ui: &mut dyn Ui) -> Result<String, String> {
    let Game { player, link_ms, session, candidates, delay: delay_override, name } = game;
    let mut peer_name: Option<String> = None;
    let clock = Instant::now();
    let mut peer: Option<SocketAddrV4> = None;
    let mut peer_heard_us = false;
    let mut peer_link_ms = 0u16;
    let mut rtts: Vec<f64> = vec![];
    // Both players' input delays, once the game has started (NET_START).
    let mut started = false;
    let mut delays = [0u32; 2];
    // Player 1's app, unless the delay is fixed: what changes them during the game.
    let mut adjusting: Option<Delays> = None;
    // How early each player's inputs arrived at the other console in its latest report (NET_LEAD).
    let mut leads: [Option<f64>; 2] = [None, None];
    let now = Instant::now();
    let (mut last_received, mut last_sent, mut next_hello, mut next_ping) = (now, now, now, now);
    let mut next_status = now + STATUS_EVERY;
    let mut announced = false;
    let mut lost = false;
    log(ui, "Connecting to the other player...");

    let bye = |net: &Net, peer: Option<SocketAddrV4>, end: Result<String, String>| {
        if let Some(peer) = peer {
            for _ in 0..3 {
                net.send_now(&encode_peer(session, &Peer::Bye), peer);
            }
        }
        end
    };

    loop {
        if ui.stopped() {
            return bye(net, peer, Ok("Left the game.".into()));
        }
        let now = Instant::now();
        let connected = peer.is_some() && peer_heard_us;
        // Player 1's app: what to tell the consoles from this round's reports, sent below.
        let mut actions: Vec<Action> = vec![];

        // Opening the path: hellos to every address the other app might have until it answers.
        if !connected && now >= next_hello {
            if now - last_received > PUNCH {
                return Err("Couldn't reach the other player. Check that you both typed each other's code; if you did, a router may block it: try Tailscale.".into());
            }
            let hello = encode_peer(session, &Peer::Hello { player, heard: peer.is_some(), link_ms, name: name.clone() });
            let targets = match peer {
                Some(peer) => vec![peer],
                None => candidates.clone(),
            };
            for to in targets {
                net.send_to(hello.clone(), to);
            }
            next_hello = now + HELLO_EVERY;
        }

        // The console, once the consoles may start. Its new messages (inputs) go out at once.
        if connected {
            let fresh = match console.exchange() {
                Ok(fresh) => fresh,
                Err(LinkError::Reset(e)) => {
                    return bye(net, peer, Err(format!("{e}. The game can't go on across a reset; restart both.")));
                }
                Err(LinkError::Lost(e)) => return bye(net, peer, Err(format!("Lost the console ({e}).")))
            };
            // The console repeats its hello until it hears back; the other player had the first.
            let fresh: Vec<Msg> = fresh.into_iter().filter(|m| m[0] != NET_HELLO).collect();
            let has_fresh = !fresh.is_empty();
            for m in fresh {
                if let Some(report) = Report::decode(&m) {
                    leads[1 - report.from] = (report.passes > 0).then_some(report.least_lead);
                    if let Some(adjusting) = &mut adjusting {
                        actions.extend(adjusting.report(report));
                    }
                }
                stream.push(m);
            }
            for line in console.console_lines() {
                log(ui, line);
            }
            let since = Instant::now() - last_sent;
            let resend = if lost { KEEPALIVE } else { RESEND };
            if has_fresh || (!stream.unacked.is_empty() && since >= resend) || since >= KEEPALIVE {
                net.send_to(encode_peer(session, &stream.packet()), peer.unwrap());
                last_sent = Instant::now();
            }
        }

        // Player 1's side picks the input delays once it has enough pings: the same for both, from the
        // ping, and then (unless fixed) following what the consoles measure.
        if connected && player == 0 && !started && rtts.len() >= PINGS_FOR_DELAY {
            let (chosen, one_way) = choose_delay(&rtts, link_ms, peer_link_ms);
            let chosen = delay_override.unwrap_or(chosen);
            if delay_override.is_none() {
                adjusting = Some(Delays::new(chosen));
            }
            let mut start = [0u8; 16];
            start[0] = NET_START;
            for m in [console_message(NET_DELAY, 0, chosen), console_message(NET_DELAY, 1, chosen), start] {
                console.send(m);
                stream.push(m);
            }
            net.send_to(encode_peer(session, &stream.packet()), peer.unwrap());
            last_sent = Instant::now();
            started = true;
            delays = [chosen; 2];
            let (min, max) = (rtts.iter().copied().fold(f64::MAX, f64::min), rtts.iter().copied().fold(0.0, f64::max));
            let then = if delay_override.is_some() { "kept all game" } else { "then following what the consoles measure" };
            log(
                ui,
                format!(
                    "Ping {:.0}-{:.0} ms; input delay {chosen} for both ({:.0} ms, enough for {:.0} ms one way), {then}.",
                    min * 1000.0,
                    max * 1000.0,
                    f64::from(chosen) * PASS * 1000.0,
                    one_way * 1000.0
                ),
            );
        }
        if connected && now >= next_ping {
            let ping = Peer::Ping { sent_us: clock.elapsed().as_micros() as u64 };
            net.send_to(encode_peer(session, &ping), peer.unwrap());
            last_sent = Instant::now();
            next_ping = now + if started { PING_EVERY } else { FAST_PING_EVERY };
        }

        let wait = if connected { Duration::from_millis(1) } else { Duration::from_millis(50) };
        for (data, from) in net.receive(wait) {
            let message = match decode(&data) {
                Ok(Packet::Peer { session: s, message }) if s == session => message,
                Err(DecodeError::Version(v)) if Some(from) == peer || candidates.contains(&from) => {
                    return Err(format!("The other player's app speaks protocol version {v}, this one {VERSION}: update both."));
                }
                _ => continue,
            };
            // Packets with our session count from any address, and replies go where the latest came
            // from: there can be two working paths (home network and public), and if each app kept
            // the first one it heard from, they could keep different ones and drop each other's
            // packets. Following the latest also follows a router that moves the mapping.
            peer = Some(from);
            let now = Instant::now();
            if lost {
                lost = false;
                log(ui, format!("The other player is back after {:.0} s; the games go on.", (now - last_received).as_secs_f64()));
            }
            last_received = now;
            match message {
                Peer::Hello { player: other, heard, link_ms: theirs, name: their_name } => {
                    peer_link_ms = theirs;
                    if other == player {
                        let chose = if player == 0 { "Host" } else { "Join" };
                        return bye(net, peer, Err(format!("You both chose {chose}: one of you has to pick the other.")));
                    }
                    if peer_name.is_none() {
                        ui.report(Event::Playing(their_name.clone()));
                        console.send(role_message(player, &name, &their_name));
                        peer_name = Some(their_name);
                    }
                    peer_heard_us |= heard;
                    if !heard || connected {
                        net.send_to(encode_peer(session, &Peer::Hello { player, heard: true, link_ms, name: name.clone() }), from);
                    }
                }
                Peer::Ping { sent_us } => {
                    net.send_to(encode_peer(session, &Peer::Pong { sent_us }), from);
                    peer_heard_us = true;
                }
                Peer::Pong { sent_us } => {
                    let rtt = (clock.elapsed().as_micros() as u64).saturating_sub(sent_us) as f64 / 1e6;
                    rtts.push(rtt);
                    if rtts.len() > 30 {
                        rtts.remove(0);
                    }
                }
                Peer::Data { ack, first, messages } => {
                    peer_heard_us = true;
                    for m in stream.receive(ack, first, &messages) {
                        let other = peer_name.as_deref().unwrap_or("the other player");
                        if m[0] == NET_DELAY && m[1] <= 1 {
                            delays[usize::from(m[1])] = u32::from_be_bytes(m[12..16].try_into().unwrap());
                            if started {
                                log(ui, format!("Input delay now {}.", delays_text(player, delays, other)));
                            }
                        }
                        if m[0] == NET_START && !started {
                            started = true;
                            log(ui, format!("Input delay {}, from player 1.", delays_text(player, delays, other)));
                        }
                        // Reports are for player 1's app, not the console.
                        if let Some(report) = Report::decode(&m) {
                            leads[1 - report.from] = (report.passes > 0).then_some(report.least_lead);
                            if let Some(adjusting) = &mut adjusting {
                                actions.extend(adjusting.report(report));
                            }
                            continue;
                        }
                        console.send(m);
                    }
                }
                Peer::Bye => return Ok("The other player left.".into()),
            }
            if !announced && peer_heard_us {
                announced = true;
                log(ui, format!("Connected to {from} (player {}).", 2 - player));
            }
        }
        for action in actions {
            let m = match action {
                Action::Delay { player: p, delay, .. } => {
                    delays[p] = delay;
                    console_message(NET_DELAY, p, delay)
                }
                Action::Hold { player: p, .. } => console_message(NET_HOLD, p, 1),
            };
            console.send(m);
            stream.push(m);
            log(ui, action_text(&action, player, peer_name.as_deref().unwrap_or("the other player")));
        }

        let connected = peer.is_some() && peer_heard_us;
        let quiet = Instant::now() - last_received;
        if connected && quiet > RECONNECT {
            return bye(net, peer, Err(format!("Gave up on the other player after {} minutes.", RECONNECT.as_secs() / 60)));
        }
        if connected && quiet > LOST && !lost {
            lost = true;
            log(ui, format!("Lost the connection to the other player. Both games are frozen; trying for up to {} minutes...", RECONNECT.as_secs() / 60));
        }
        if connected && !lost && now >= next_status && started && !rtts.is_empty() {
            let recent = &rtts[rtts.len().saturating_sub(5)..];
            let (min, max) = (recent.iter().copied().fold(f64::MAX, f64::min), recent.iter().copied().fold(0.0, f64::max));
            let p = usize::from(player);
            let lead = |l: Option<f64>| l.map_or("?".to_string(), |l| format!("{:.0}", l * 1000.0));
            ui.report(Event::Status(format!(
                "ping {:.0}-{:.0} ms, input delay {}, inputs early by {} ms (yours) and {} ms, console link {:.0} ms, waiting to send {}",
                min * 1000.0,
                max * 1000.0,
                delays_text(player, delays, peer_name.as_deref().unwrap_or("the other player")),
                lead(leads[p]),
                lead(leads[1 - p]),
                console.average_round_trip().as_secs_f64() * 1000.0,
                stream.unacked.len()
            )));
            next_status = now + STATUS_EVERY;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn msg(n: u8) -> Msg {
        [n; 16]
    }

    #[test]
    fn stream_delivers_in_order_once() {
        let (mut a, mut b) = (Stream::default(), Stream::default());
        for n in 0..3 {
            a.push(msg(n));
        }
        let Peer::Data { ack, first, messages } = a.packet() else { panic!() };
        assert_eq!((ack, first, messages.len()), (0, 0, 3));
        assert_eq!(b.receive(ack, first, &messages), vec![msg(0), msg(1), msg(2)]);
        // The same packet again (a resend) delivers nothing new.
        assert!(b.receive(ack, first, &messages).is_empty());
        // b's packet acknowledges all three, so a stops resending them.
        let Peer::Data { ack, first, messages } = b.packet() else { panic!() };
        assert_eq!(ack, 3);
        a.receive(ack, first, &messages);
        assert!(a.unacked.is_empty());
    }

    #[test]
    fn stream_survives_a_lost_packet() {
        let (mut a, mut b) = (Stream::default(), Stream::default());
        a.push(msg(0));
        let _lost = a.packet();
        a.push(msg(1));
        // The next packet still carries message 0, unacknowledged.
        let Peer::Data { ack, first, messages } = a.packet() else { panic!() };
        assert_eq!(b.receive(ack, first, &messages), vec![msg(0), msg(1)]);
    }

    #[test]
    fn stream_ignores_messages_after_a_gap() {
        let mut b = Stream::default();
        // Messages 2 and 3 without 0 and 1 (a packet from before b's acknowledgements caught up
        // can't do this, but the stream must not skip ahead).
        assert!(b.receive(0, 2, &[msg(2), msg(3)]).is_empty());
        assert_eq!(b.receive(0, 0, &[msg(0)]), vec![msg(0)]);
    }

    #[test]
    fn delay_covers_the_one_way_trip() {
        // 20 ms ping, 1 ms links: 10 + 2 + 3 = 15 ms, one pass.
        assert_eq!(choose_delay(&[0.010, 0.020], 1, 1).0, 1);
        // 80 ms ping: 40 + 2 + 3 = 45 ms, two passes (33.4 ms each).
        assert_eq!(choose_delay(&[0.080], 1, 1).0, 2);
        // Never below 1 or above MAX_DELAY.
        assert_eq!(choose_delay(&[0.0], 0, 0).0, 1);
        assert_eq!(choose_delay(&[5.0], 0, 0).0, MAX_DELAY);
    }

    #[test]
    fn a_stray_slow_ping_doesnt_set_the_delay() {
        // The first console-to-Ares game: 24 pings of a few ms and one of 447 ms chose the maximum.
        let mut rtts = vec![0.003; 24];
        rtts.insert(0, 0.447);
        assert_eq!(choose_delay(&rtts, 2, 8).0, 1);
        // A slow connection is still slow: most pings decide.
        let mut slow = vec![0.200; 23];
        slow.extend([0.010, 0.010]);
        assert_eq!(choose_delay(&slow, 2, 2).0, 4);
    }
}
