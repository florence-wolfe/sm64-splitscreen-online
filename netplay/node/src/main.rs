//! Rendezvous node: lists rooms by code and passes join requests and answers between hosts and guests,
//! so the two apps learn each other's public addresses and can connect directly. Game traffic never
//! comes here, and rooms live only in memory. Anyone can run one; apps use several at once.
//!
//! usage: sm64-online-node [--port N]   (UDP, default 46400)

use sm64_online_proto::{Code, DEFAULT_NODE_PORT, Packet, Refusal, Rendezvous, decode, encode_rendezvous};
use std::collections::HashMap;
use std::net::{Ipv4Addr, SocketAddr, SocketAddrV4, UdpSocket};
use std::time::{Duration, Instant};

/// A room is dropped this long after its host last refreshed it.
const ROOM_LIFE: Duration = Duration::from_secs(30);
/// A join request is forgotten this long after the guest last asked.
const KNOCK_LIFE: Duration = Duration::from_secs(120);
const MAX_ROOMS: usize = 10_000;
const MAX_ROOMS_PER_ADDRESS: usize = 4;
const MAX_KNOCKS_PER_ROOM: usize = 16;
/// Different codes one address may try per TRY_WINDOW, against guessing.
const MAX_CODES_TRIED: usize = 10;
const TRY_WINDOW: Duration = Duration::from_secs(60);

struct Room {
    owner: u64,
    host: SocketAddrV4,
    name: String,
    lan: Vec<SocketAddrV4>,
    seen: Instant,
    knocks: HashMap<u64, Knock>,
}

struct Knock {
    guest: SocketAddrV4,
    answer: Option<bool>,
    seen: Instant,
}

struct Tries {
    since: Instant,
    codes: Vec<Code>,
}

#[derive(Default)]
struct Node {
    rooms: HashMap<Code, Room>,
    tries: HashMap<Ipv4Addr, Tries>,
}

const NOWHERE: SocketAddrV4 = SocketAddrV4::new(Ipv4Addr::UNSPECIFIED, 0);

impl Node {
    /// The messages to send in reply to one from `from`.
    fn handle(&mut self, from: SocketAddrV4, message: Rendezvous, now: Instant) -> Vec<(SocketAddrV4, Rendezvous)> {
        match message {
            Rendezvous::Host { code, owner, name, lan } => vec![(from, self.host(from, code, owner, name, lan, now))],
            Rendezvous::Join { code, join, name, lan } => self.join(from, code, join, name, lan, now),
            Rendezvous::Answer { code, owner, join, accept } => self.answer(code, owner, join, accept),
            _ => vec![], // messages for apps
        }
    }

    fn host(&mut self, from: SocketAddrV4, code: Code, owner: u64, name: String, lan: Vec<SocketAddrV4>, now: Instant) -> Rendezvous {
        match self.rooms.get_mut(&code) {
            Some(room) if room.owner != owner => return Rendezvous::Refused { code, reason: Refusal::CodeTaken },
            Some(room) => {
                (room.host, room.name, room.lan, room.seen) = (from, name, lan, now);
            }
            None => {
                let hosted = self.rooms.values().filter(|r| r.host.ip() == from.ip()).count();
                if self.rooms.len() >= MAX_ROOMS || hosted >= MAX_ROOMS_PER_ADDRESS {
                    return Rendezvous::Refused { code, reason: Refusal::TooManyRooms };
                }
                self.rooms.insert(code, Room { owner, host: from, name, lan, seen: now, knocks: HashMap::new() });
                println!("room {code} listed ({} rooms)", self.rooms.len());
            }
        }
        Rendezvous::Hosting { code, public: from }
    }

    fn join(&mut self, from: SocketAddrV4, code: Code, join: u64, name: String, lan: Vec<SocketAddrV4>, now: Instant) -> Vec<(SocketAddrV4, Rendezvous)> {
        let tries = self.tries.entry(*from.ip()).or_insert(Tries { since: now, codes: vec![] });
        if now - tries.since > TRY_WINDOW {
            *tries = Tries { since: now, codes: vec![] };
        }
        if !tries.codes.contains(&code) {
            if tries.codes.len() >= MAX_CODES_TRIED {
                return vec![];
            }
            tries.codes.push(code);
        }
        let Some(room) = self.rooms.get_mut(&code) else {
            return vec![(from, Rendezvous::NoRoom { join })];
        };
        if !room.knocks.contains_key(&join) && room.knocks.len() >= MAX_KNOCKS_PER_ROOM {
            return vec![];
        }
        let knock = room.knocks.entry(join).or_insert(Knock { guest: from, answer: None, seen: now });
        (knock.guest, knock.seen) = (from, now);
        match knock.answer {
            Some(accept) => vec![(from, answered(room, join, accept))],
            None => vec![
                (room.host, Rendezvous::Knock { code, join, name, public: from, lan }),
                (from, Rendezvous::Asked { join }),
            ],
        }
    }

    fn answer(&mut self, code: Code, owner: u64, join: u64, accept: bool) -> Vec<(SocketAddrV4, Rendezvous)> {
        let Some(room) = self.rooms.get_mut(&code).filter(|r| r.owner == owner) else {
            return vec![];
        };
        let Some(knock) = room.knocks.get_mut(&join) else {
            return vec![];
        };
        if knock.answer.is_none() {
            println!("room {code}: join {}", if accept { "accepted" } else { "declined" });
        }
        knock.answer = Some(accept);
        let guest = knock.guest;
        vec![(guest, answered(room, join, accept))]
    }

    fn expire(&mut self, now: Instant) {
        self.rooms.retain(|code, room| {
            room.knocks.retain(|_, k| now - k.seen < KNOCK_LIFE);
            let keep = now - room.seen < ROOM_LIFE;
            if !keep {
                println!("room {code} closed");
            }
            keep
        });
        self.tries.retain(|_, t| now - t.since <= TRY_WINDOW);
    }
}

/// Where to find the host, only if it accepted.
fn answered(room: &Room, join: u64, accept: bool) -> Rendezvous {
    let (public, lan) = if accept { (room.host, room.lan.clone()) } else { (NOWHERE, vec![]) };
    Rendezvous::Answered { join, accept, name: room.name.clone(), public, lan }
}

fn main() {
    let mut port = DEFAULT_NODE_PORT;
    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        match (arg.as_str(), args.next().and_then(|v| v.parse().ok())) {
            ("--port", Some(p)) => port = p,
            _ => {
                eprintln!("usage: sm64-online-node [--port N]");
                std::process::exit(2);
            }
        }
    }
    let socket = UdpSocket::bind(("0.0.0.0", port)).unwrap_or_else(|e| {
        eprintln!("can't listen on UDP port {port}: {e}");
        std::process::exit(1);
    });
    socket.set_read_timeout(Some(Duration::from_secs(1))).expect("read timeout");
    println!("sm64-online node on UDP port {port}");

    let mut node = Node::default();
    let mut buf = [0u8; 2048];
    let mut next_expiry = Instant::now();
    loop {
        if let Ok((len, SocketAddr::V4(from))) = socket.recv_from(&mut buf)
            && let Ok(Packet::Rendezvous(message)) = decode(&buf[..len])
        {
            for (to, reply) in node.handle(from, message, Instant::now()) {
                let _ = socket.send_to(&encode_rendezvous(&reply), to);
            }
        }
        let now = Instant::now();
        if now >= next_expiry {
            node.expire(now);
            next_expiry = now + Duration::from_secs(1);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const HOST: &str = "203.0.113.5:61000";
    const GUEST: &str = "198.51.100.7:52000";

    fn addr(s: &str) -> SocketAddrV4 {
        s.parse().unwrap()
    }

    fn code() -> Code {
        Code::parse("K7QX-2M4P").unwrap()
    }

    fn host(owner: u64) -> Rendezvous {
        Rendezvous::Host { code: code(), owner, name: "Host".into(), lan: vec![addr("192.168.1.2:46464")] }
    }

    fn join(id: u64) -> Rendezvous {
        Rendezvous::Join { code: code(), join: id, name: "Guest".into(), lan: vec![] }
    }

    #[test]
    fn host_join_accept() {
        let mut node = Node::default();
        let t = Instant::now();
        assert_eq!(node.handle(addr(HOST), host(1), t), vec![(addr(HOST), Rendezvous::Hosting { code: code(), public: addr(HOST) })]);

        // The guest asks; the node knocks on the host's public address.
        let replies = node.handle(addr(GUEST), join(42), t);
        assert_eq!(replies, vec![
            (addr(HOST), Rendezvous::Knock { code: code(), join: 42, name: "Guest".into(), public: addr(GUEST), lan: vec![] }),
            (addr(GUEST), Rendezvous::Asked { join: 42 }),
        ]);

        // The host accepts: the guest learns where the host is, now and if it asks again.
        let answered = Rendezvous::Answered { join: 42, accept: true, name: "Host".into(), public: addr(HOST), lan: vec![addr("192.168.1.2:46464")] };
        let accept = Rendezvous::Answer { code: code(), owner: 1, join: 42, accept: true };
        assert_eq!(node.handle(addr(HOST), accept, t), vec![(addr(GUEST), answered.clone())]);
        assert_eq!(node.handle(addr(GUEST), join(42), t), vec![(addr(GUEST), answered)]);
    }

    #[test]
    fn declined_guests_learn_nothing() {
        let mut node = Node::default();
        let t = Instant::now();
        node.handle(addr(HOST), host(1), t);
        node.handle(addr(GUEST), join(42), t);
        let decline = Rendezvous::Answer { code: code(), owner: 1, join: 42, accept: false };
        let replies = node.handle(addr(HOST), decline, t);
        assert_eq!(replies, vec![(addr(GUEST), Rendezvous::Answered { join: 42, accept: false, name: "Host".into(), public: NOWHERE, lan: vec![] })]);
    }

    #[test]
    fn only_the_owner_answers_or_refreshes() {
        let mut node = Node::default();
        let t = Instant::now();
        node.handle(addr(HOST), host(1), t);
        node.handle(addr(GUEST), join(42), t);
        let forged = Rendezvous::Answer { code: code(), owner: 2, join: 42, accept: true };
        assert_eq!(node.handle(addr(GUEST), forged, t), vec![]);
        assert_eq!(node.handle(addr(GUEST), host(2), t), vec![(addr(GUEST), Rendezvous::Refused { code: code(), reason: Refusal::CodeTaken })]);
        // Still the first host's room, unanswered.
        assert!(matches!(node.handle(addr(GUEST), join(42), t)[0].1, Rendezvous::Knock { .. }));
    }

    #[test]
    fn unknown_rooms_and_guessing() {
        let mut node = Node::default();
        let t = Instant::now();
        for i in 0..MAX_CODES_TRIED as u8 {
            let other = Rendezvous::Join { code: Code::from_random([i; 5]), join: 1, name: String::new(), lan: vec![] };
            assert_eq!(node.handle(addr(GUEST), other, t), vec![(addr(GUEST), Rendezvous::NoRoom { join: 1 })]);
        }
        // One more code from the same address is ignored, until the window has passed.
        assert_eq!(node.handle(addr(GUEST), join(1), t), vec![]);
        let later = t + TRY_WINDOW + Duration::from_secs(1);
        assert_eq!(node.handle(addr(GUEST), join(1), later), vec![(addr(GUEST), Rendezvous::NoRoom { join: 1 })]);
    }

    #[test]
    fn rooms_per_address() {
        let mut node = Node::default();
        let t = Instant::now();
        for i in 0..=MAX_ROOMS_PER_ADDRESS as u8 {
            let code = Code::from_random([i; 5]);
            let reply = node.handle(addr(HOST), Rendezvous::Host { code, owner: 1, name: String::new(), lan: vec![] }, t);
            let expected = if usize::from(i) < MAX_ROOMS_PER_ADDRESS {
                Rendezvous::Hosting { code, public: addr(HOST) }
            } else {
                Rendezvous::Refused { code, reason: Refusal::TooManyRooms }
            };
            assert_eq!(reply, vec![(addr(HOST), expected)]);
        }
    }

    #[test]
    fn rooms_expire_unless_refreshed() {
        let mut node = Node::default();
        let t = Instant::now();
        node.handle(addr(HOST), host(1), t);
        node.expire(t + ROOM_LIFE / 2);
        node.handle(addr(HOST), host(1), t + ROOM_LIFE / 2);
        node.expire(t + ROOM_LIFE);
        assert!(node.rooms.contains_key(&code()));
        node.expire(t + ROOM_LIFE * 2);
        assert!(node.rooms.is_empty());
    }
}
