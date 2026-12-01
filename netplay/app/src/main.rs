//! sm64-online: online play for SM64 Splitscreen, on a real console with a SummerCart64 or, for tests,
//! in Ares. Each app shows a code (its addresses); the two players send each other theirs; then the
//! apps link their consoles directly, with no server in between. The host plays player 1, the other
//! player (join) player 2.
//!
//! With no arguments it opens its window, for a console on a SummerCart64. The command line links to
//! Ares by default: start the ROM in Ares with its debug server on first:
//!   --setting DebugServer/Enabled=true --setting DebugServer/Port=9123 --setting Input/Defocus=Allow
//! It prints this app's code, then reads the other player's from the terminal.
//!
//! usage: sm64-online host|join [options]
//! options: --name NAME, --ares-port N (9123), --port N (UDP, 46464), --delay N (host: input delay
//! instead of the one from the ping), --sc64 (a real console on a SummerCart64, the ROM booted from its
//! SD card, instead of Ares), --isv-log PATH (with --sc64: where the console's log goes); for
//! tests: --sim-latency-ms N, --sim-jitter-ms N, --sim-loss P, --seed N

mod console;
mod direct;
mod gdb;
mod gui;
mod link;
mod net;
mod play;
mod sc64;
mod session;
mod stun;

use net::Simulation;
use play::{Event, Setup, Ui};
use sm64_online_proto::DEFAULT_APP_PORT;
use std::sync::mpsc;
use std::time::Duration;

fn usage(problem: &str) -> ! {
    eprintln!("{problem}\nusage: sm64-online host|join [options]");
    std::process::exit(2);
}

pub fn default_name() -> String {
    play::player_name(&std::env::var("USER").or_else(|_| std::env::var("USERNAME")).unwrap_or_else(|_| "Player".into()))
}

fn parse_args(mut args: impl Iterator<Item = String>, host: bool) -> Setup {
    let mut setup = Setup {
        host,
        name: default_name(),
        ares_port: 9123,
        port: DEFAULT_APP_PORT,
        delay: None,
        sim: Simulation::default(),
        sc64: false,
        isv_log: None,
    };
    while let Some(flag) = args.next() {
        if flag == "--sc64" {
            setup.sc64 = true;
            continue;
        }
        let value = args.next().unwrap_or_else(|| usage(&format!("{flag} needs a value")));
        let number = || value.parse::<f64>().unwrap_or_else(|_| usage(&format!("{flag} {value}: not a number")));
        match flag.as_str() {
            "--name" => setup.name = play::player_name(&value),
            "--ares-port" => setup.ares_port = number() as u16,
            "--port" => setup.port = number() as u16,
            "--delay" => setup.delay = Some(number() as u32),
            "--sim-latency-ms" => setup.sim.latency = Duration::from_secs_f64(number() / 1000.0),
            "--sim-jitter-ms" => setup.sim.jitter = Duration::from_secs_f64(number() / 1000.0),
            "--sim-loss" => setup.sim.loss = number(),
            "--seed" => setup.sim.seed = number() as u64,
            "--isv-log" => setup.isv_log = Some(value.clone().into()),
            _ => usage(&format!("unknown option {flag}")),
        }
    }
    setup
}

/// The command line: prints, and reads the other player's code from the terminal.
#[derive(Default)]
struct Terminal {
    lines: Option<mpsc::Receiver<String>>,
}

impl Ui for Terminal {
    fn report(&mut self, event: Event) {
        match event {
            Event::Log(line) | Event::Status(line) | Event::BadCode(line) => println!("{line}"),
            Event::Code(code) => println!("Your code: {code}\nSend it to the other player, then type theirs:"),
            Event::Playing(name) => println!("Playing with {name}."),
        }
    }

    fn their_code(&mut self) -> Option<String> {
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
        lines.try_recv().ok().filter(|line| !line.trim().is_empty())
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

fn main() {
    fine_timers();
    let mut args = std::env::args().skip(1);
    let host = match args.next().as_deref() {
        None => {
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
    let setup = parse_args(args, host);
    let mut terminal = Terminal::default();
    match play::play(&setup, &mut terminal) {
        Ok(why) => println!("{why}"),
        Err(why) => {
            println!("{why}");
            std::process::exit(1);
        }
    }
}
