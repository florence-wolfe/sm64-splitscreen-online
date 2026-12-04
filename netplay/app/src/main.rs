//! sm64-online: online play for SM64 Splitscreen, on a real console with a SummerCart64 or, for tests,
//! in Ares. The host plays player 1, the other player (join) player 2. They meet in a room on the room
//! server (netplay/worker): the host gets a short code, the guest types it in, the host accepts. Or
//! without a server: each app shows a player code (its addresses) and the players send each other
//! theirs. Either way the apps then link their consoles directly.
//!
//! With no arguments it opens its window, for a console on a SummerCart64. The command line links to
//! Ares by default: start the ROM in Ares with its debug server on first:
//!   --setting DebugServer/Enabled=true --setting DebugServer/Port=9123 --setting Input/Defocus=Allow
//! Without --server it prints this app's player code, then reads the other player's from the terminal.
//!
//! usage: sm64-online host [--server URL [--yes]] [options]
//!        sm64-online join [CODE --server URL] [options]
//! options: --server URL (the room server; --yes: accept the first guest), --name NAME, --ares-port N (9123), --port N (UDP, 46464), --delay N (host: both players' input delay, kept all game,
//! instead of following the connection), --sc64 (a real console on a SummerCart64, the ROM booted from its
//! SD card, instead of Ares), --sc64-port PATH (the cartridge's serial port, if the one found is wrong;
//! implies --sc64), --isv-log PATH (with --sc64: where the console's log goes); for
//! tests: --sim-latency-ms N, --sim-jitter-ms N, --sim-loss P, --seed N

mod console;
mod delays;
mod direct;
mod gdb;
mod gui;
mod link;
mod net;
mod play;
mod rooms;
mod sc64;
mod session;
mod stun;
mod update;

use net::Simulation;
use play::{Event, Setup, Ui};
use sm64_online_proto::{Code, DEFAULT_APP_PORT};
use std::sync::mpsc;
use std::time::Duration;

fn usage(problem: &str) -> ! {
    eprintln!("{problem}\nusage: sm64-online host [--server URL [--yes]] [options]\n       sm64-online join [CODE --server URL] [options]");
    std::process::exit(2);
}

pub fn default_name() -> String {
    play::player_name(&std::env::var("USER").or_else(|_| std::env::var("USERNAME")).unwrap_or_else(|_| "Player".into()))
}

fn parse_args(args: impl Iterator<Item = String>, host: bool) -> (Setup, bool) {
    let mut args = args.peekable();
    let code = match args.peek() {
        Some(text) if !host && !text.starts_with("--") => {
            let text = args.next().unwrap();
            Some(Code::parse(&text).unwrap_or_else(|| usage(&format!("{text} isn't a room code (8 letters and digits)"))))
        }
        _ => None,
    };
    let mut setup = Setup {
        host,
        server: None,
        code,
        name: default_name(),
        ares_port: 9123,
        port: DEFAULT_APP_PORT,
        delay: None,
        sim: Simulation::default(),
        sc64: false,
        sc64_port: None,
        isv_log: None,
    };
    let mut yes = false;
    while let Some(flag) = args.next() {
        match flag.as_str() {
            "--sc64" => setup.sc64 = true,
            "--yes" => yes = true,
            _ => {}
        }
        if flag == "--sc64" || flag == "--yes" {
            continue;
        }
        let value = args.next().unwrap_or_else(|| usage(&format!("{flag} needs a value")));
        let number = || value.parse::<f64>().unwrap_or_else(|_| usage(&format!("{flag} {value}: not a number")));
        match flag.as_str() {
            "--server" => setup.server = Some(value.clone()),
            "--name" => setup.name = play::player_name(&value),
            "--ares-port" => setup.ares_port = number() as u16,
            "--port" => setup.port = number() as u16,
            "--delay" => setup.delay = Some(number() as u32),
            "--sim-latency-ms" => setup.sim.latency = Duration::from_secs_f64(number() / 1000.0),
            "--sim-jitter-ms" => setup.sim.jitter = Duration::from_secs_f64(number() / 1000.0),
            "--sim-loss" => setup.sim.loss = number(),
            "--seed" => setup.sim.seed = number() as u64,
            "--isv-log" => setup.isv_log = Some(value.clone().into()),
            "--sc64-port" => {
                setup.sc64 = true;
                setup.sc64_port = Some(value.clone());
            }
            _ => usage(&format!("unknown option {flag}")),
        }
    }
    match (setup.host, &setup.server, setup.code) {
        (false, Some(_), None) => usage("join which room? sm64-online join CODE --server URL"),
        (false, None, Some(_)) => usage("a room code needs its room server: --server URL"),
        _ => {}
    }
    (setup, yes)
}

/// The command line: prints, and reads the other player's code or the host's answer from the
/// terminal (or accepts the first guest, with --yes).
#[derive(Default)]
struct Terminal {
    yes: bool,
    lines: Option<mpsc::Receiver<String>>,
}

impl Terminal {
    /// The next line typed, if there is one yet.
    fn line(&mut self) -> Option<String> {
        let lines = self.lines.get_or_insert_with(|| {
            let (send, lines) = mpsc::channel();
            std::thread::spawn(move || {
                for line in std::io::stdin().lines().map_while(Result::ok) {
                    if send.send(line).is_err() {
                        break;
                    }
                }
            });
            lines
        });
        lines.try_recv().ok()
    }
}

impl Ui for Terminal {
    fn report(&mut self, event: Event) {
        match event {
            Event::Log(line) | Event::Status(line) | Event::BadCode(line) => println!("{line}"),
            Event::Room(code) => println!("Room code: {code}  (send it to the other player)"),
            Event::Code(code) => println!("Your code: {code}\nSend it to the other player, then type theirs:"),
            Event::Playing(name) => println!("Playing with {name}."),
        }
    }

    fn ask(&mut self, guest: &str) {
        if self.yes {
            println!("{guest} wants to join: accepting.");
        } else {
            println!("{guest} wants to join. Accept? [y/n]");
        }
    }

    fn answer(&mut self) -> Option<bool> {
        if self.yes {
            return Some(true);
        }
        match self.line()?.trim().to_lowercase().as_str() {
            "y" | "yes" => Some(true),
            "n" | "no" => Some(false),
            _ => {
                println!("Accept? [y/n]");
                None
            }
        }
    }

    fn retry_code(&mut self, _why: &str) -> Option<Code> {
        None
    }

    fn their_code(&mut self) -> Option<String> {
        self.line().filter(|line| !line.trim().is_empty())
    }

    fn stopped(&self) -> bool {
        false
    }
}

/// Windows ends timed waits (a socket read timeout) on its timer tick, 15.6 ms apart by default,
/// which would turn the game loop's 1 ms wait into up to 15.6 ms. Ask for a 1 ms tick.
#[cfg(windows)]
fn fine_timers() {
    #[link(name = "winmm")]
    unsafe extern "system" {
        fn timeBeginPeriod(period: u32) -> u32;
    }
    unsafe {
        timeBeginPeriod(1);
    }
}

#[cfg(not(windows))]
fn fine_timers() {}

/// Opened from Explorer, a console program gets a console window of its own, which would sit behind
/// the app's window. Close it unless another program shares it, as the terminal the app was started
/// from would.
#[cfg(windows)]
fn close_own_console() {
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn GetConsoleProcessList(process_ids: *mut u32, count: u32) -> u32;
        fn FreeConsole() -> i32;
    }
    let mut ids = [0u32; 2];
    unsafe {
        if GetConsoleProcessList(ids.as_mut_ptr(), ids.len() as u32) == 1 {
            FreeConsole();
        }
    }
}

#[cfg(not(windows))]
fn close_own_console() {}

fn main() {
    fine_timers();
    // Old macOS versions tell an app opened from the Finder its process serial number (-psn_...).
    let mut args = std::env::args().skip(1).filter(|arg| !arg.starts_with("-psn_"));
    let host = match args.next().as_deref() {
        None => {
            close_own_console();
            if let Err(e) = gui::run() {
                eprintln!("{e}");
                std::process::exit(1);
            }
            return;
        }
        Some("host") => true,
        Some("join") => false,
        _ => usage("host or join?"),
    };
    let (setup, yes) = parse_args(args, host);
    let mut terminal = Terminal { yes, lines: None };
    match play::play(&setup, &mut terminal) {
        Ok(why) => println!("{why}"),
        Err(why) => {
            println!("{why}");
            std::process::exit(1);
        }
    }
}
