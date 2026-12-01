//! Meeting the other player without a node: this app asks public STUN servers for its public address
//! and shows it, with its home-network address, as a code (`PlayerCode`); the two players send each
//! other their codes; then each app knows where to send, and the session opens the path through both
//! routers (session.rs).

use crate::net::Net;
use crate::play::{Event, Ui, log};
use crate::stun;
use sm64_online_proto::PlayerCode;
use std::net::{Ipv4Addr, SocketAddr, SocketAddrV4, ToSocketAddrs, UdpSocket};
use std::time::{Duration, Instant};

/// Public STUN servers, asked at once.
const STUN_SERVERS: [&str; 2] = ["stun.l.google.com:19302", "stun.cloudflare.com:3478"];
const STUN_EVERY: Duration = Duration::from_millis(500);
const STUN_GIVE_UP: Duration = Duration::from_secs(3);
/// While waiting for the other player's code, ask again this often: a router forgets an idle public
/// address after a minute or so, and the code would stop working.
const REFRESH_EVERY: Duration = Duration::from_secs(20);
const BAD_CODE: &str = "That isn't a player code: it's 20 letters and digits. Copy and paste it if you can.";

/// The other player, from their code.
pub struct Met {
    /// The same number on both sides, made from both codes.
    pub session: u64,
    /// Every address the other app might have: public, then home network.
    pub candidates: Vec<SocketAddrV4>,
}

/// This computer's address on its home network: the interface that would reach the internet
/// (connecting a UDP socket sends nothing).
fn lan_address(port: u16) -> Option<SocketAddrV4> {
    let probe = UdpSocket::bind(("0.0.0.0", 0)).ok()?;
    probe.connect(("8.8.8.8", 80)).ok()?;
    match probe.local_addr().ok()? {
        SocketAddr::V4(a) if !a.ip().is_unspecified() => Some(SocketAddrV4::new(*a.ip(), port)),
        _ => None,
    }
}

fn stun_servers() -> Vec<SocketAddrV4> {
    let first_v4 = |name: &str| {
        name.to_socket_addrs().ok()?.find_map(|a| match a {
            SocketAddr::V4(a) => Some(a),
            _ => None,
        })
    };
    STUN_SERVERS.iter().filter_map(|name| first_v4(name)).collect()
}

/// The same number from the same two codes, whichever is whose.
fn session(a: PlayerCode, b: PlayerCode) -> u64 {
    let (a, b) = (a.to_bytes(), b.to_bytes());
    let (first, second) = if a <= b { (a, b) } else { (b, a) };
    // FNV-1a
    first.iter().chain(&second).fold(0xCBF2_9CE4_8422_2325, |h, &byte| (h ^ u64::from(byte)).wrapping_mul(0x0100_0000_01B3))
}

fn candidates(theirs: PlayerCode) -> Vec<SocketAddrV4> {
    let mut all = vec![];
    for a in [theirs.public, theirs.lan] {
        if !a.ip().is_unspecified() && a.port() != 0 && !all.contains(&a) {
            all.push(a);
        }
    }
    all
}

/// Shows this app's code and waits for the other player's; None if the person left.
pub fn meet(net: &mut Net, port: u16, ui: &mut dyn Ui) -> Result<Option<Met>, String> {
    let lan = lan_address(port).unwrap_or(SocketAddrV4::new(Ipv4Addr::UNSPECIFIED, port));
    let servers = stun_servers();
    let mut transaction = [0u8; 12];
    getrandom::fill(&mut transaction).expect("the operating system's random numbers");
    let ask = |net: &Net| {
        for &server in &servers {
            net.send_now(&stun::request(transaction), server);
        }
    };

    // The first server to answer gives the public address, and is the one asked to keep it.
    let start = Instant::now();
    let mut public: Option<(SocketAddrV4, SocketAddrV4)> = None; // (address, server)
    let mut next_ask = start;
    while public.is_none() && !servers.is_empty() && start.elapsed() < STUN_GIVE_UP {
        if ui.stopped() {
            return Ok(None);
        }
        if Instant::now() >= next_ask {
            ask(net);
            next_ask += STUN_EVERY;
        }
        for (data, from) in net.receive(Duration::from_millis(50)) {
            if public.is_none()
                && let Some(a) = stun::mapped_address(&data, transaction)
            {
                public = Some((a, from));
            }
        }
    }
    if public.is_none() {
        log(ui, "No STUN server answered, so your code only works on your home network.");
    }
    let mut code = PlayerCode { public: public.map_or(SocketAddrV4::new(Ipv4Addr::UNSPECIFIED, 0), |(a, _)| a), lan };
    ui.report(Event::Code(code));

    let mut next_refresh = Instant::now() + REFRESH_EVERY;
    let mut warned = false;
    loop {
        if ui.stopped() {
            return Ok(None);
        }
        if let Some(text) = ui.their_code() {
            match PlayerCode::parse(&text) {
                None => ui.report(Event::BadCode(BAD_CODE.into())),
                Some(theirs) if theirs == code => ui.report(Event::BadCode("That's your own code: type the other player's.".into())),
                Some(theirs) => return Ok(Some(Met { session: session(code, theirs), candidates: candidates(theirs) })),
            }
        }
        if Instant::now() >= next_refresh {
            ask(net);
            next_refresh += REFRESH_EVERY;
        }
        // The other player's hellos can come in already if they have this app's code; the session
        // takes them once this player types theirs.
        for (data, from) in net.receive(Duration::from_millis(50)) {
            let Some(a) = stun::mapped_address(&data, transaction) else { continue };
            match public {
                Some((_, server)) if from != server => {
                    if a != code.public && !warned {
                        warned = true;
                        log(ui, "Your router gives each destination its own port, so the other player may not get through to you. If you can't connect, try Tailscale.");
                    }
                }
                _ => {
                    public = Some((a, from));
                    if a != code.public {
                        code.public = a;
                        log(ui, "Your public address changed: send the other player your new code.");
                        ui.report(Event::Code(code));
                    }
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn code(public: &str, lan: &str) -> PlayerCode {
        PlayerCode { public: public.parse().unwrap(), lan: lan.parse().unwrap() }
    }

    #[test]
    fn both_sides_make_the_same_session() {
        let (a, b) = (code("203.0.113.5:61000", "192.168.1.28:46464"), code("198.51.100.9:4242", "10.0.0.2:46464"));
        assert_eq!(session(a, b), session(b, a));
        assert_ne!(session(a, b), session(a, code("198.51.100.9:4243", "10.0.0.2:46464")));
    }

    #[test]
    fn unknown_addresses_are_left_out() {
        let theirs = code("0.0.0.0:0", "10.0.0.2:46464");
        assert_eq!(candidates(theirs), vec!["10.0.0.2:46464".parse().unwrap()]);
        let same = code("10.0.0.2:46464", "10.0.0.2:46464");
        assert_eq!(candidates(same).len(), 1);
    }
}
