//! One game from start to end, the same from the command line and the window: link to the console,
//! meet the other player (in a room on the room server, or by swapping player codes), play.

use crate::console::{Console, Msg};
use crate::direct;
use crate::link::Link;
use crate::sc64::Sc64;
use crate::net::{Net, Simulation};
use crate::rooms;
use crate::session::{self, Game, NET_HELLO, Stream};

const NET_ROLE: u8 = 5; // src/link.h
const NET_ROLE_NAME: usize = 2;
const NET_ROLE_OWN_NAME: usize = 8;
const NET_PROTOCOL: u32 = 6; // src/net.c
/// Characters of a player's name the other console shows.
pub const NAME_MAX: usize = 6;

/// A name as the console can show it: letters, digits and spaces, at most `NAME_MAX` of them.
pub fn player_name(text: &str) -> String {
    text.chars().filter(|c| c.is_ascii_alphanumeric() || *c == ' ').take(NAME_MAX).collect()
}

/// Tells the console which player it plays, the other player's name and its own player's, in upper
/// case (the HUD font has no lower case).
pub fn role_message(player: u8, own: &str, other: &str) -> Msg {
    let mut m = [0u8; 16];
    m[0] = NET_ROLE;
    m[1] = player;
    for (at, name) in [(NET_ROLE_NAME, other), (NET_ROLE_OWN_NAME, own)] {
        for (to, c) in m[at..at + NAME_MAX].iter_mut().zip(player_name(name).bytes()) {
            *to = c.to_ascii_uppercase();
        }
    }
    m
}
use sm64_online_proto::{Code, PlayerCode};
use std::time::Duration;

/// What the netcode tells the person playing.
pub enum Event {
    /// A line for the log.
    Log(String),
    /// The host's room, under this code.
    Room(Code),
    /// This app's code, to send to the other player (again if it changed).
    Code(PlayerCode),
    /// What was typed as the other player's code won't do (why): ask again.
    BadCode(String),
    /// Reached the other player (their name).
    Playing(String),
    /// The connection's latest numbers, every few seconds during play.
    Status(String),
}

/// The command line or the window.
pub trait Ui {
    fn report(&mut self, event: Event);
    /// Host, in a room: someone asks to join.
    fn ask(&mut self, guest: &str);
    /// Host, in a room: the answer to the last `ask`, once there is one.
    fn answer(&mut self) -> Option<bool>;
    /// Guest, in a room: no such room (`why`); another code to try, or None to give up.
    fn retry_code(&mut self, why: &str) -> Option<Code>;
    /// Player codes: the other player's code as typed, once there is one.
    fn their_code(&mut self) -> Option<String>;
    /// The person left: end the game.
    fn stopped(&self) -> bool;
}

pub fn log(ui: &mut dyn Ui, line: impl Into<String>) {
    ui.report(Event::Log(line.into()));
}

pub struct Setup {
    /// The host plays player 1, the other player player 2.
    pub host: bool,
    /// The room server, or None to swap player codes.
    pub server: Option<String>,
    /// Guest, with a room server: the room to join.
    pub code: Option<Code>,
    pub name: String,
    pub ares_port: u16,
    pub port: u16,
    /// Host: both players' input delay, kept all game, instead of following the connection.
    pub delay: Option<u32>,
    pub sim: Simulation,
    /// A real console on a SummerCart64 instead of Ares; its log (IS-Viewer) goes to `isv_log`.
    pub sc64: bool,
    /// The cartridge's serial port; None finds it.
    pub sc64_port: Option<String>,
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
        let sc64 = Sc64::open(setup.sc64_port.as_deref(), isv)?;
        log(ui, "SummerCart64 found. Waiting for the game: start it from the SD card.");
        Box::new(sc64)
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
    // The app updates itself (update.rs); the ROM on the SD card doesn't.
    if protocol < NET_PROTOCOL {
        return Err(format!(
            "The ROM is older than this app (protocol {protocol}, the app's {NET_PROTOCOL}): patch your ROM again with sm64-online.bps from release v{}.",
            env!("CARGO_PKG_VERSION")
        ));
    }
    if protocol > NET_PROTOCOL {
        return Err(format!("The ROM is newer than this app (protocol {protocol}, the app's {NET_PROTOCOL}): update the app."));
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
    let met = match &setup.server {
        None => direct::meet(&mut net, setup.port, ui)?,
        Some(server) if setup.host => rooms::host(server, &mut net, setup.port, &setup.name, ui)?,
        Some(server) => {
            let code = setup.code.ok_or("Join which room?")?;
            rooms::join(server, &mut net, setup.port, &setup.name, code, ui)?
        }
    };
    let Some(met) = met else { return Ok("Left.".into()) };
    let game = Game {
        player,
        link_ms,
        session: met.session,
        candidates: met.candidates,
        delay: setup.delay,
        name: setup.name.clone(),
    };
    session::run(console.as_mut(), &mut net, stream, game, ui)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn role_names_fit_the_console() {
        let m = role_message(1, "Flo", "Zoë-Q (laptop)");
        assert_eq!((m[0], m[1]), (NET_ROLE, 1));
        // What the console can't show is dropped, then the first 6 characters, upper case.
        assert_eq!(&m[NET_ROLE_NAME..NET_ROLE_NAME + 6], b"ZOQ LA");
        assert_eq!(&m[NET_ROLE_OWN_NAME..NET_ROLE_OWN_NAME + 6], b"FLO\0\0\0");
        assert_eq!(&m[NET_ROLE_OWN_NAME + 6..], [0, 0]);
    }

    #[test]
    fn names_are_cut_to_what_the_console_shows() {
        assert_eq!(player_name("florencewolfe"), "floren");
        assert_eq!(player_name("Zoë-Q (laptop)"), "ZoQ la");
        assert_eq!(player_name("!?"), "");
    }
}
