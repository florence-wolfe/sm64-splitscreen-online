//! Message formats for sm64-online: UDP, big-endian.
//!
//! Two kinds of packet share each app's one UDP socket, told apart by their first four bytes:
//! - rendezvous (`S64R`), between an app and a node: hosting a room, asking to join one, and the
//!   host's answer. A node sees each app's public address as the source of its packets, which is what
//!   the other app needs to reach it through its router.
//! - peer (`S64N`), between the two apps once the host has accepted: the hello that opens the path
//!   through both routers, pings, and the consoles' messages. Each carries the session, the join's
//!   random id that only the two apps and the node know, so stray packets are ignored.
//!
//! Every packet starts with the magic, the protocol version and the message type.

use std::fmt;
use std::net::{Ipv4Addr, SocketAddrV4};

pub const VERSION: u8 = 1;
pub const RENDEZVOUS_MAGIC: [u8; 4] = *b"S64R";
pub const PEER_MAGIC: [u8; 4] = *b"S64N";
/// A console message (src/link.h in the ROM): 16 bytes.
pub const CONSOLE_MSG: usize = 16;
/// Most console messages in one peer packet: 1 KiB, well under a typical path MTU.
pub const MAX_PER_PACKET: usize = 64;
/// Longest player name, in bytes of UTF-8.
pub const MAX_NAME: usize = 32;
/// Most home-network addresses an app lists for itself.
pub const MAX_LAN: usize = 4;
pub const DEFAULT_NODE_PORT: u16 = 46400;
pub const DEFAULT_APP_PORT: u16 = 46464;

/// A room code: 40 random bits, written as 8 characters of Crockford's base32 (digits and capital
/// letters without I, L, O and U), as `K7QX-2M4P`.
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub struct Code(u64);

const ALPHABET: &[u8; 32] = b"0123456789ABCDEFGHJKMNPQRSTVWXYZ";
const CODE_CHARS: usize = 8;

impl Code {
    pub fn from_random(bytes: [u8; 5]) -> Code {
        Code(bytes.iter().fold(0, |code, &b| code << 8 | u64::from(b)))
    }

    /// Reads a code as people type it: any case, with or without the dash or spaces, and the
    /// look-alikes I and L for 1 and O for 0.
    pub fn parse(text: &str) -> Option<Code> {
        let mut code = 0u64;
        let mut chars = 0;
        for c in text.chars().filter(|c| *c != '-' && !c.is_whitespace()) {
            let c = match c.to_ascii_uppercase() {
                'I' | 'L' => '1',
                'O' => '0',
                c => c,
            };
            let value = ALPHABET.iter().position(|&a| char::from(a) == c)?;
            code = code << 5 | value as u64;
            chars += 1;
        }
        (chars == CODE_CHARS).then_some(Code(code))
    }

    fn to_bytes(self) -> [u8; 5] {
        let b = self.0.to_be_bytes();
        [b[3], b[4], b[5], b[6], b[7]]
    }
}

impl fmt::Display for Code {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        for i in 0..CODE_CHARS {
            if i == CODE_CHARS / 2 {
                f.write_str("-")?;
            }
            let value = (self.0 >> (5 * (CODE_CHARS - 1 - i))) & 31;
            write!(f, "{}", char::from(ALPHABET[value as usize]))?;
        }
        Ok(())
    }
}

/// Between an app and a node.
#[derive(Clone, Debug, PartialEq)]
pub enum Rendezvous {
    /// App to node, every few seconds while hosting: list the room, or keep it listed. `owner` is a
    /// secret the host made up, so only it can answer for the room.
    Host { code: Code, owner: u64, name: String, lan: Vec<SocketAddrV4> },
    /// Node to app: the room is listed; `public` is the host's address as the node sees it.
    Hosting { code: Code, public: SocketAddrV4 },
    /// Node to app: the room isn't listed.
    Refused { code: Code, reason: Refusal },
    /// App to node, every second until answered: ask to join a room. `join` is a random id for
    /// this attempt, which becomes the session once the host accepts.
    Join { code: Code, join: u64, name: String, lan: Vec<SocketAddrV4> },
    /// Node to app: this node has no room with that code.
    NoRoom { join: u64 },
    /// Node to app: the host has been asked.
    Asked { join: u64 },
    /// Node to host: someone asks to join; `public` is the guest's address as the node sees it.
    Knock { code: Code, join: u64, name: String, public: SocketAddrV4, lan: Vec<SocketAddrV4> },
    /// Host to node: the answer to a knock.
    Answer { code: Code, owner: u64, join: u64, accept: bool },
    /// Node to guest: the host's answer and, if accepted, where to find it.
    Answered { join: u64, accept: bool, name: String, public: SocketAddrV4, lan: Vec<SocketAddrV4> },
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Refusal {
    /// Another host has this code: make up another.
    CodeTaken = 1,
    /// This address hosts as many rooms as the node allows.
    TooManyRooms = 2,
}

/// Between the two apps, with the session.
#[derive(Clone, Debug, PartialEq)]
pub enum Peer {
    /// Sent to every address the other app might have until it answers; `heard` says this app has
    /// heard from it. `link_ms` is this app's allowance for its console link.
    Hello { player: u8, heard: bool, link_ms: u16 },
    /// `sent_us` is the sender's clock, returned as is in the pong.
    Ping { sent_us: u64 },
    Pong { sent_us: u64 },
    /// A reliable, ordered stream of console messages: every message not yet acknowledged, the
    /// first numbered `first`, and `ack`, the next number expected from the other side.
    Data { ack: u32, first: u32, messages: Vec<[u8; CONSOLE_MSG]> },
    /// Leaving on purpose.
    Bye,
}

#[derive(Debug, PartialEq)]
pub enum Packet {
    Rendezvous(Rendezvous),
    Peer { session: u64, message: Peer },
}

#[derive(Debug, PartialEq, Eq)]
pub enum DecodeError {
    /// Not an sm64-online packet.
    NotOurs,
    /// Another protocol version.
    Version(u8),
    Malformed,
}

pub fn encode_rendezvous(message: &Rendezvous) -> Vec<u8> {
    use Rendezvous::*;
    let mut w = Writer::new(RENDEZVOUS_MAGIC);
    match message {
        Host { code, owner, name, lan } => {
            w.u8(1).code(*code).u64(*owner).name(name).addrs(lan);
        }
        Hosting { code, public } => {
            w.u8(2).code(*code).addr(*public);
        }
        Refused { code, reason } => {
            w.u8(3).code(*code).u8(*reason as u8);
        }
        Join { code, join, name, lan } => {
            w.u8(4).code(*code).u64(*join).name(name).addrs(lan);
        }
        NoRoom { join } => {
            w.u8(5).u64(*join);
        }
        Asked { join } => {
            w.u8(6).u64(*join);
        }
        Knock { code, join, name, public, lan } => {
            w.u8(7).code(*code).u64(*join).name(name).addr(*public).addrs(lan);
        }
        Answer { code, owner, join, accept } => {
            w.u8(8).code(*code).u64(*owner).u64(*join).u8(u8::from(*accept));
        }
        Answered { join, accept, name, public, lan } => {
            w.u8(9).u64(*join).u8(u8::from(*accept)).name(name).addr(*public).addrs(lan);
        }
    }
    w.0
}

pub fn encode_peer(session: u64, message: &Peer) -> Vec<u8> {
    use Peer::*;
    let mut w = Writer::new(PEER_MAGIC);
    match message {
        Hello { player, heard, link_ms } => {
            w.u8(1).u64(session).u8(*player).u8(u8::from(*heard)).u16(*link_ms);
        }
        Ping { sent_us } => {
            w.u8(2).u64(session).u64(*sent_us);
        }
        Pong { sent_us } => {
            w.u8(3).u64(session).u64(*sent_us);
        }
        Data { ack, first, messages } => {
            let count = messages.len().min(MAX_PER_PACKET);
            w.u8(4).u64(session).u32(*ack).u32(*first).u8(count as u8);
            for m in &messages[..count] {
                w.bytes(m);
            }
        }
        Bye => {
            w.u8(5).u64(session);
        }
    }
    w.0
}

pub fn decode(data: &[u8]) -> Result<Packet, DecodeError> {
    let mut r = Reader { data, pos: 0 };
    let magic: [u8; 4] = r.take(4).ok_or(DecodeError::NotOurs)?.try_into().unwrap();
    if magic != RENDEZVOUS_MAGIC && magic != PEER_MAGIC {
        return Err(DecodeError::NotOurs);
    }
    let version = r.u8().ok_or(DecodeError::Malformed)?;
    if version != VERSION {
        return Err(DecodeError::Version(version));
    }
    let kind = r.u8().ok_or(DecodeError::Malformed)?;
    let packet = if magic == RENDEZVOUS_MAGIC {
        decode_rendezvous(kind, &mut r).map(Packet::Rendezvous)
    } else {
        decode_peer(kind, &mut r)
    };
    match packet {
        Some(packet) if r.pos == data.len() => Ok(packet),
        _ => Err(DecodeError::Malformed),
    }
}

fn decode_rendezvous(kind: u8, r: &mut Reader) -> Option<Rendezvous> {
    use Rendezvous::*;
    Some(match kind {
        1 => Host { code: r.code()?, owner: r.u64()?, name: r.name()?, lan: r.addrs()? },
        2 => Hosting { code: r.code()?, public: r.addr()? },
        3 => Refused {
            code: r.code()?,
            reason: match r.u8()? {
                1 => Refusal::CodeTaken,
                2 => Refusal::TooManyRooms,
                _ => return None,
            },
        },
        4 => Join { code: r.code()?, join: r.u64()?, name: r.name()?, lan: r.addrs()? },
        5 => NoRoom { join: r.u64()? },
        6 => Asked { join: r.u64()? },
        7 => Knock { code: r.code()?, join: r.u64()?, name: r.name()?, public: r.addr()?, lan: r.addrs()? },
        8 => Answer { code: r.code()?, owner: r.u64()?, join: r.u64()?, accept: r.flag()? },
        9 => Answered { join: r.u64()?, accept: r.flag()?, name: r.name()?, public: r.addr()?, lan: r.addrs()? },
        _ => return None,
    })
}

fn decode_peer(kind: u8, r: &mut Reader) -> Option<Packet> {
    use Peer::*;
    let session = r.u64()?;
    let message = match kind {
        1 => Hello { player: r.u8()?, heard: r.flag()?, link_ms: r.u16()? },
        2 => Ping { sent_us: r.u64()? },
        3 => Pong { sent_us: r.u64()? },
        4 => {
            let (ack, first, count) = (r.u32()?, r.u32()?, usize::from(r.u8()?));
            if count > MAX_PER_PACKET {
                return None;
            }
            let mut messages = Vec::with_capacity(count);
            for _ in 0..count {
                messages.push(r.take(CONSOLE_MSG)?.try_into().ok()?);
            }
            Data { ack, first, messages }
        }
        5 => Bye,
        _ => return None,
    };
    Some(Packet::Peer { session, message })
}

struct Writer(Vec<u8>);

impl Writer {
    fn new(magic: [u8; 4]) -> Writer {
        let mut w = Writer(Vec::with_capacity(64));
        w.bytes(&magic).u8(VERSION);
        w
    }
    fn bytes(&mut self, b: &[u8]) -> &mut Writer {
        self.0.extend_from_slice(b);
        self
    }
    fn u8(&mut self, v: u8) -> &mut Writer {
        self.bytes(&[v])
    }
    fn u16(&mut self, v: u16) -> &mut Writer {
        self.bytes(&v.to_be_bytes())
    }
    fn u32(&mut self, v: u32) -> &mut Writer {
        self.bytes(&v.to_be_bytes())
    }
    fn u64(&mut self, v: u64) -> &mut Writer {
        self.bytes(&v.to_be_bytes())
    }
    fn code(&mut self, code: Code) -> &mut Writer {
        self.bytes(&code.to_bytes())
    }
    fn addr(&mut self, a: SocketAddrV4) -> &mut Writer {
        self.bytes(&a.ip().octets()).u16(a.port())
    }
    /// Cut to MAX_NAME bytes at a character boundary.
    fn name(&mut self, name: &str) -> &mut Writer {
        let mut end = name.len().min(MAX_NAME);
        while !name.is_char_boundary(end) {
            end -= 1;
        }
        self.u8(end as u8).bytes(&name.as_bytes()[..end])
    }
    fn addrs(&mut self, addrs: &[SocketAddrV4]) -> &mut Writer {
        let addrs = &addrs[..addrs.len().min(MAX_LAN)];
        self.u8(addrs.len() as u8);
        for a in addrs {
            self.addr(*a);
        }
        self
    }
}

struct Reader<'a> {
    data: &'a [u8],
    pos: usize,
}

impl<'a> Reader<'a> {
    fn take(&mut self, n: usize) -> Option<&'a [u8]> {
        let b = self.data.get(self.pos..self.pos + n)?;
        self.pos += n;
        Some(b)
    }
    fn u8(&mut self) -> Option<u8> {
        Some(self.take(1)?[0])
    }
    fn flag(&mut self) -> Option<bool> {
        match self.u8()? {
            0 => Some(false),
            1 => Some(true),
            _ => None,
        }
    }
    fn u16(&mut self) -> Option<u16> {
        Some(u16::from_be_bytes(self.take(2)?.try_into().ok()?))
    }
    fn u32(&mut self) -> Option<u32> {
        Some(u32::from_be_bytes(self.take(4)?.try_into().ok()?))
    }
    fn u64(&mut self) -> Option<u64> {
        Some(u64::from_be_bytes(self.take(8)?.try_into().ok()?))
    }
    fn code(&mut self) -> Option<Code> {
        Some(Code::from_random(self.take(5)?.try_into().ok()?))
    }
    fn addr(&mut self) -> Option<SocketAddrV4> {
        let ip: [u8; 4] = self.take(4)?.try_into().ok()?;
        Some(SocketAddrV4::new(Ipv4Addr::from(ip), self.u16()?))
    }
    fn name(&mut self) -> Option<String> {
        let len = usize::from(self.u8()?);
        if len > MAX_NAME {
            return None;
        }
        String::from_utf8(self.take(len)?.to_vec()).ok()
    }
    fn addrs(&mut self) -> Option<Vec<SocketAddrV4>> {
        let count = usize::from(self.u8()?);
        if count > MAX_LAN {
            return None;
        }
        (0..count).map(|_| self.addr()).collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn addr(s: &str) -> SocketAddrV4 {
        s.parse().unwrap()
    }

    #[test]
    fn codes_print_and_parse() {
        let code = Code::from_random([0xA5, 0x3C, 0x0F, 0xF0, 0x81]);
        let text = code.to_string();
        assert_eq!(text.len(), 9);
        assert_eq!(&text[4..5], "-");
        assert_eq!(Code::parse(&text), Some(code));
        assert_eq!(Code::parse(&text.to_lowercase().replace('-', " ")), Some(code));
        assert_eq!(Code::from_random([0; 5]).to_string(), "0000-0000");
        assert_eq!(Code::from_random([0xFF; 5]).to_string(), "ZZZZ-ZZZZ");
    }

    #[test]
    fn code_look_alikes_and_mistakes() {
        assert_eq!(Code::parse("OOOO-IIII"), Code::parse("0000-1111"));
        assert_eq!(Code::parse("oooo-llll"), Code::parse("0000-1111"));
        assert_eq!(Code::parse("0000-111"), None); // too short
        assert_eq!(Code::parse("0000-11111"), None); // too long
        assert_eq!(Code::parse("0000-111U"), None); // U isn't in the alphabet
    }

    #[test]
    fn rendezvous_round_trip() {
        let code = Code::parse("K7QX-2M4P").unwrap();
        let lan = vec![addr("192.168.1.20:46464"), addr("10.0.0.5:46464")];
        let messages = [
            Rendezvous::Host { code, owner: 7, name: "Flo".into(), lan: lan.clone() },
            Rendezvous::Hosting { code, public: addr("203.0.113.5:61000") },
            Rendezvous::Refused { code, reason: Refusal::CodeTaken },
            Rendezvous::Refused { code, reason: Refusal::TooManyRooms },
            Rendezvous::Join { code, join: u64::MAX, name: "Luigi ✓".into(), lan: vec![] },
            Rendezvous::NoRoom { join: 3 },
            Rendezvous::Asked { join: 4 },
            Rendezvous::Knock { code, join: 5, name: "G".into(), public: addr("198.51.100.1:1"), lan: lan.clone() },
            Rendezvous::Answer { code, owner: 8, join: 5, accept: true },
            Rendezvous::Answered { join: 5, accept: false, name: String::new(), public: addr("0.0.0.0:0"), lan },
        ];
        for m in messages {
            assert_eq!(decode(&encode_rendezvous(&m)), Ok(Packet::Rendezvous(m.clone())), "{m:?}");
        }
    }

    #[test]
    fn peer_round_trip() {
        let messages = [
            Peer::Hello { player: 1, heard: true, link_ms: 3 },
            Peer::Ping { sent_us: 123_456 },
            Peer::Pong { sent_us: 123_456 },
            Peer::Data { ack: 9, first: 4, messages: vec![[7; 16], [8; 16]] },
            Peer::Data { ack: 0, first: 0, messages: vec![] },
            Peer::Bye,
        ];
        for m in messages {
            let packet = Packet::Peer { session: 0xDEAD_BEEF, message: m.clone() };
            assert_eq!(decode(&encode_peer(0xDEAD_BEEF, &m)), Ok(packet), "{m:?}");
        }
    }

    #[test]
    fn data_packets_carry_at_most_max_per_packet() {
        let m = Peer::Data { ack: 0, first: 0, messages: vec![[1; 16]; MAX_PER_PACKET + 10] };
        match decode(&encode_peer(1, &m)) {
            Ok(Packet::Peer { message: Peer::Data { messages, .. }, .. }) => {
                assert_eq!(messages.len(), MAX_PER_PACKET)
            }
            other => panic!("{other:?}"),
        }
    }

    #[test]
    fn long_names_are_cut_at_a_character_boundary() {
        let name = "é".repeat(MAX_NAME); // 2 bytes each
        let host = Rendezvous::Host { code: Code(0), owner: 0, name, lan: vec![] };
        match decode(&encode_rendezvous(&host)) {
            Ok(Packet::Rendezvous(Rendezvous::Host { name, .. })) => assert_eq!(name, "é".repeat(MAX_NAME / 2)),
            other => panic!("{other:?}"),
        }
    }

    #[test]
    fn bad_packets() {
        assert_eq!(decode(b"HTTP/1.1"), Err(DecodeError::NotOurs));
        assert_eq!(decode(b"S6"), Err(DecodeError::NotOurs));
        let mut packet = encode_peer(1, &Peer::Bye);
        packet[4] = VERSION + 1;
        assert_eq!(decode(&packet), Err(DecodeError::Version(VERSION + 1)));
        let packet = encode_peer(1, &Peer::Ping { sent_us: 5 });
        assert_eq!(decode(&packet[..packet.len() - 1]), Err(DecodeError::Malformed));
        let mut long = packet.clone();
        long.push(0);
        assert_eq!(decode(&long), Err(DecodeError::Malformed));
        let mut unknown = encode_peer(1, &Peer::Bye);
        unknown[5] = 99;
        assert_eq!(decode(&unknown), Err(DecodeError::Malformed));
    }
}
