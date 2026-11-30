//! One game from start to end, the same from the command line and the window: link to the console,
//! meet the other player through the nodes, play.

use crate::console::{Console, Msg};
use crate::link::Link;
use crate::sc64::Sc64;
use crate::net::{Net, Simulation};
use crate::rendezvous;
use crate::session::{self, Game, NET_HELLO, Stream};

const NET_ROLE: u8 = 5; // src/link.h
const NET_ROLE_NAME: usize = 2;
const NET_PROTOCOL: u32 = 3; // src/net.c
/// Characters of the other player's name the console shows.
const CONSOLE_NAME: usize = 6;

/// Tells the console which player it plays, and the other player's name, as it can show it: upper
/// case letters, digits and spaces.
fn role_message(player: u8, other: &str) -> Msg {
    let mut m = [0u8; 16];
    m[0] = NET_ROLE;
    m[1] = player;
    let shown = other.chars().filter(|c| c.is_ascii_alphanumeric() || *c == ' ').map(|c| c.to_ascii_uppercase() as u8);
    for (to, c) in m[NET_ROLE_NAME..NET_ROLE_NAME + CONSOLE_NAME].iter_mut().zip(shown) {
        *to = c;
    }
    m
}
use sm64_online_proto::Code;
use std::net::SocketAddrV4;
use std::time::Duration;

/// What the netcode tells the person playing.
pub enum Event {
    /// A line for the log.
    Log(String),
    /// The host's room is listed under this code.
    Room(Code),
    /// Matched with the other player (their name); the game starts once the apps reach each other.
    Playing(String),
    /// The connection's latest numbers, every few seconds during play.
    Status(String),
}

/// The command line or the window.
pub trait Ui {
    fn report(&mut self, event: Event);
    /// Host: someone asks to join.
    fn ask(&mut self, guest: &str);
    /// Host: the answer to the last `ask`, once there is one.
    fn answer(&mut self) -> Option<bool>;
    /// Guest: joining failed (`why`); another code to try, or None to give up.
    fn retry_code(&mut self, why: &str) -> Option<Code>;
    /// The person left: end the game.
    fn stopped(&self) -> bool;
}

pub fn log(ui: &mut dyn Ui, line: impl Into<String>) {
    ui.report(Event::Log(line.into()));
}

pub struct Setup {
    pub host: bool,
    /// Guest: the room to join.
    pub code: Option<Code>,
    pub nodes: Vec<SocketAddrV4>,
    pub name: String,
    pub ares_port: u16,
    pub port: u16,
    /// Host: the input delay to use instead of the one from the ping.
    pub delay: Option<u32>,
    pub sim: Simulation,
    /// A real console on a SummerCart64 instead of Ares; its log (IS-Viewer) goes to `isv_log`.
    pub sc64: bool,
    pub isv_log: Option<std::path::PathBuf>,
}

/// Plays one game. Ok says how it ended normally (the other player left), Err why it couldn't go on.
pub fn play(setup: &Setup, ui: &mut dyn Ui) -> Result<String, String> {
    // The console: its first message is its hello, with its protocol version. It repeats the hello
    // until it hears back; only the first goes to the other player.
    let mut console: Box<dyn Link> = if setup.sc64 {
        log(ui, "Connecting to the SummerCart64...");
        let isv: Option<Box<dyn std::io::Write + Send>> = match &setup.isv_log {
            Some(path) => Some(Box::new(std::fs::File::create(path).map_err(|e| format!("Can't write {}: {e}", path.display()))?)),
            None => None,
        };
        Box::new(Sc64::open(isv)?)
    } else {
        log(ui, format!("Connecting to Ares's debug server on port {}...", setup.ares_port));
        Box::new(Console::connect(setup.ares_port, Duration::from_secs(60), &|| ui.stopped()).map_err(|e| format!("Can't reach Ares: {e}"))?)
    };
    let mut stream = Stream::default();
    let mut hello = None;
    while hello.is_none() {
        if ui.stopped() {
            return Ok("Left.".into());
        }
        for m in console.exchange().map_err(|e| e.to_string())? {
            if m[0] == NET_HELLO {
                if hello.is_some() {
                    continue;
                }
                hello = Some(m);
            }
            stream.push(m);
        }
        for line in console.console_lines() {
            log(ui, line);
        }
    }
    let protocol = u32::from_be_bytes(hello.unwrap()[12..16].try_into().unwrap());
    if protocol != NET_PROTOCOL {
        return Err(format!("The ROM speaks protocol {protocol} and this app {NET_PROTOCOL}: use matching versions."));
    }
    // The host plays player 1.
    let player: u8 = if setup.host { 0 } else { 1 };
    // Allowance for a message's trip between the console and this app: it waits for the next
    // exchange, then takes about half of one. The median, as the first exchanges are slow.
    let mut times = vec![];
    for _ in 0..20 {
        let fresh: Vec<Msg> = console.exchange().map_err(|e| e.to_string())?;
        stream.extend(fresh.into_iter().filter(|m| m[0] != NET_HELLO));
        times.push(console.last_round_trip());
    }
    times.sort();
    let link_ms = (1.5 * times[times.len() / 2].as_secs_f64() * 1000.0).round() as u16;
    log(ui, format!("Console ready (link to the console about {link_ms} ms)."));

    let mut net = Net::bind(setup.port, setup.sim).map_err(|e| format!("Can't use UDP port {}: {e}", setup.port))?;
    let lan: Vec<SocketAddrV4> = rendezvous::lan_address(setup.port).into_iter().collect();
    let found = if setup.host {
        rendezvous::host(&mut net, &setup.nodes, &setup.name, &lan, ui)?
    } else {
        let mut code = setup.code.ok_or("Join which room?")?;
        loop {
            match rendezvous::join(&mut net, &setup.nodes, code, &setup.name, &lan, ui) {
                Ok(found) => break found,
                Err(why) => code = ui.retry_code(&why).ok_or(why)?,
            }
        }
    };
    let Some(found) = found else { return Ok("Left.".into()) };
    ui.report(Event::Playing(found.name.clone()));
    console.send(role_message(player, &found.name));

    let game = Game {
        player,
        link_ms,
        session: found.session,
        candidates: found.candidates,
        answer: found.answer,
        delay: setup.delay,
    };
    session::run(console.as_mut(), &mut net, stream, game, ui)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn role_names_fit_the_console() {
        let m = role_message(1, "Zoë-Q (laptop)");
        assert_eq!((m[0], m[1]), (NET_ROLE, 1));
        // What the console can't show is dropped, then the first 6 characters, upper case.
        assert_eq!(&m[NET_ROLE_NAME..NET_ROLE_NAME + 6], b"ZOQ LA");
        assert_eq!(&role_message(0, "Flo")[NET_ROLE_NAME..NET_ROLE_NAME + 6], b"FLO\0\0\0");
    }
}
