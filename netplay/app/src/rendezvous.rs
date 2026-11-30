//! Hosting a room and joining one through the nodes, which introduce the two apps: each node passes
//! the guest's request to the host and, once the host accepts, the host's addresses to the guest. The
//! app uses every node it knows at once, so any one of them is enough.

use crate::net::Net;
use crate::play::{Event, Ui, log};
use sm64_online_proto::{Code, Packet, Refusal, Rendezvous, decode, encode_rendezvous};
use std::collections::{HashMap, HashSet};
use std::net::{Ipv4Addr, SocketAddr, SocketAddrV4, UdpSocket};
use std::time::{Duration, Instant};

/// How often the host lists its room again (nodes drop it 30 s after the last time).
const HOST_EVERY: Duration = Duration::from_secs(5);
/// How often the guest asks again until the host answers.
const JOIN_EVERY: Duration = Duration::from_secs(1);
/// No node has answered after this long: give up.
const NODE_SILENCE: Duration = Duration::from_secs(10);
/// Every node has said it has no such room, and this long has passed: give up.
const NO_ROOM_AFTER: Duration = Duration::from_secs(2);

/// The other app, as the node introduced it.
pub struct Found {
    /// The join's random id, which the two apps use as the session.
    pub session: u64,
    pub name: String,
    /// Every address the other app might have: public as the node saw it, then home network.
    pub candidates: Vec<SocketAddrV4>,
    /// Host only: its accepting answer, to send again if a node knocks again.
    pub answer: Option<Rendezvous>,
}

pub fn random_u64() -> u64 {
    getrandom::u64().expect("the operating system's random numbers")
}

fn random_code() -> Code {
    let mut bytes = [0u8; 5];
    getrandom::fill(&mut bytes).expect("the operating system's random numbers");
    Code::from_random(bytes)
}

/// This computer's address on its home network: the interface that would reach the internet
/// (connecting a UDP socket sends nothing).
pub fn lan_address(port: u16) -> Option<SocketAddrV4> {
    let probe = UdpSocket::bind(("0.0.0.0", 0)).ok()?;
    probe.connect(("8.8.8.8", 80)).ok()?;
    match probe.local_addr().ok()? {
        SocketAddr::V4(a) if !a.ip().is_unspecified() => Some(SocketAddrV4::new(*a.ip(), port)),
        _ => None,
    }
}

fn candidates(public: SocketAddrV4, lan: &[SocketAddrV4]) -> Vec<SocketAddrV4> {
    let mut all = vec![];
    for &a in std::iter::once(&public).chain(lan) {
        if *a.ip() != Ipv4Addr::UNSPECIFIED && !all.contains(&a) {
            all.push(a);
        }
    }
    all
}

struct Pending {
    join: u64,
    name: String,
    candidates: Vec<SocketAddrV4>,
    /// The nodes that passed the request on, to answer through.
    nodes: Vec<SocketAddrV4>,
}

/// Lists a room on the nodes and waits for a guest the host accepts; None if the person left.
pub fn host(net: &mut Net, nodes: &[SocketAddrV4], name: &str, lan: &[SocketAddrV4], ui: &mut dyn Ui) -> Result<Option<Found>, String> {
    let owner = random_u64();
    let mut code = random_code();
    let start = Instant::now();
    let mut listed = false;
    let mut next_host = start;
    let mut answers: HashMap<u64, bool> = HashMap::new();
    let mut pending: Option<Pending> = None;
    let mut warned = HashSet::new();
    loop {
        if ui.stopped() {
            return Ok(None);
        }
        let now = Instant::now();
        if now >= next_host {
            let message = encode_rendezvous(&Rendezvous::Host { code, owner, name: name.into(), lan: lan.to_vec() });
            for &node in nodes {
                net.send_to(message.clone(), node);
            }
            next_host = now + HOST_EVERY;
        }
        if !listed && now - start > NODE_SILENCE {
            return Err("No node answered: check the node addresses and the internet connection.".into());
        }
        for (data, from) in net.receive(Duration::from_millis(50)) {
            let Ok(Packet::Rendezvous(message)) = decode(&data) else { continue };
            if !nodes.contains(&from) {
                continue;
            }
            match message {
                Rendezvous::Hosting { code: c, .. } if c == code && !listed => {
                    listed = true;
                    ui.report(Event::Room(code));
                }
                Rendezvous::Refused { code: c, reason: Refusal::CodeTaken } if c == code => {
                    code = random_code();
                    listed = false;
                    next_host = now;
                }
                Rendezvous::Refused { code: c, reason: Refusal::TooManyRooms } if c == code && warned.insert(from) => {
                    log(ui, format!("Node {from} won't list another room from this address."));
                }
                Rendezvous::Knock { code: c, join, name: guest, public, lan: guest_lan } if c == code => {
                    if let Some(&accept) = answers.get(&join) {
                        net.send_now(&encode_rendezvous(&Rendezvous::Answer { code, owner, join, accept }), from);
                    } else if let Some(p) = &mut pending {
                        if p.join == join && !p.nodes.contains(&from) {
                            p.nodes.push(from);
                        }
                        // Someone else while one is pending: they ask again every second.
                    } else {
                        ui.ask(&guest);
                        pending = Some(Pending { join, name: guest, candidates: candidates(public, &guest_lan), nodes: vec![from] });
                    }
                }
                _ => {}
            }
        }
        if let Some(p) = &pending
            && let Some(accept) = ui.answer()
        {
            answers.insert(p.join, accept);
            let answer = Rendezvous::Answer { code, owner, join: p.join, accept };
            for &node in &p.nodes {
                net.send_now(&encode_rendezvous(&answer), node);
            }
            if accept {
                return Ok(Some(Found { session: p.join, name: p.name.clone(), candidates: p.candidates.clone(), answer: Some(answer) }));
            }
            log(ui, format!("Declined {}.", p.name));
            pending = None;
        }
    }
}

/// Asks the nodes to join the room and waits for the host's answer; None if the person left.
pub fn join(net: &mut Net, nodes: &[SocketAddrV4], code: Code, name: &str, lan: &[SocketAddrV4], ui: &mut dyn Ui) -> Result<Option<Found>, String> {
    let join = random_u64();
    let start = Instant::now();
    let mut next_join = start;
    let mut heard = false;
    let mut asked = false;
    let mut no_room = HashSet::new();
    loop {
        if ui.stopped() {
            return Ok(None);
        }
        let now = Instant::now();
        if now >= next_join {
            let message = encode_rendezvous(&Rendezvous::Join { code, join, name: name.into(), lan: lan.to_vec() });
            for &node in nodes {
                net.send_to(message.clone(), node);
            }
            next_join = now + JOIN_EVERY;
        }
        if !heard && now - start > NODE_SILENCE {
            return Err("No node answered: check the node addresses and the internet connection.".into());
        }
        if no_room.len() == nodes.len() && now - start > NO_ROOM_AFTER {
            return Err(format!("No room {code}: check the code (a room closes when the host's app stops)."));
        }
        for (data, from) in net.receive(Duration::from_millis(50)) {
            let Ok(Packet::Rendezvous(message)) = decode(&data) else { continue };
            if !nodes.contains(&from) {
                continue;
            }
            match message {
                Rendezvous::NoRoom { join: j } if j == join => {
                    heard = true;
                    no_room.insert(from);
                }
                Rendezvous::Asked { join: j } if j == join => {
                    heard = true;
                    no_room.remove(&from);
                    if !asked {
                        asked = true;
                        log(ui, "Asked the host; waiting for them to accept...");
                    }
                }
                Rendezvous::Answered { join: j, accept, name: host, public, lan: host_lan } if j == join => {
                    if !accept {
                        return Err(format!("{host} declined."));
                    }
                    log(ui, format!("{host} accepted."));
                    return Ok(Some(Found { session: join, name: host, candidates: candidates(public, &host_lan), answer: None }));
                }
                _ => {}
            }
        }
    }
}
