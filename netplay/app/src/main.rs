//! sm64-online: online play for SM64 Splitscreen in Ares. The host plays player 1 and gets a room
//! code; the guest plays player 2 and types it in; the host accepts; then the two apps link their
//! consoles directly, with no server in between.
//!
//! With no arguments it opens its window, which also starts Ares. From the command line, start the ROM
//! (player 1 to host, player 2 to join) in Ares with its debug server on first:
//!   --setting DebugServer/Enabled=true --setting DebugServer/Port=9123 --setting Input/Defocus=Allow
//!
//! usage: sm64-online host --node ADDR... [--yes] [options]
//!        sm64-online join CODE --node ADDR... [options]
//! options: --name NAME, --ares-port N (9123), --port N (UDP, 46464), --delay N (host: input delay
//! instead of the one from the ping), --sc64 (a real console on a SummerCart64, its ROM uploaded with
//! sc64deployer, instead of Ares), --isv-log PATH (with --sc64: where the console's log goes); for
//! tests: --sim-latency-ms N, --sim-jitter-ms N, --sim-loss P, --seed N

mod console;
mod gdb;
mod gui;
mod link;
mod net;
mod play;
mod rendezvous;
mod sc64;
mod session;

use net::Simulation;
use play::{Event, Setup, Ui};
use sm64_online_proto::{Code, DEFAULT_APP_PORT, DEFAULT_NODE_PORT};
use std::net::{SocketAddr, SocketAddrV4, ToSocketAddrs};
use std::sync::mpsc;
use std::time::Duration;

fn usage(problem: &str) -> ! {
    eprintln!("{problem}\nusage: sm64-online host --node ADDR... [--yes] [options]\n       sm64-online join CODE --node ADDR... [options]");
    std::process::exit(2);
}

/// "host[:port]", the port 46400 if left out.
pub fn node_address(text: &str) -> Option<SocketAddrV4> {
    let text = text.trim();
    let with_port = if text.contains(':') { text.to_string() } else { format!("{text}:{DEFAULT_NODE_PORT}") };
    with_port.to_socket_addrs().ok()?.find_map(|a| match a {
        SocketAddr::V4(a) => Some(a),
        _ => None,
    })
}

pub fn default_name() -> String {
    std::env::var("USER").or_else(|_| std::env::var("USERNAME")).unwrap_or_else(|_| "Player".into())
}

fn parse_args(mut args: impl Iterator<Item = String>, host: bool) -> (Setup, bool) {
    let code = (!host).then(|| {
        let text = args.next().unwrap_or_else(|| usage("join which room code?"));
        Code::parse(&text).unwrap_or_else(|| usage(&format!("{text} isn't a room code (8 letters and digits)")))
    });
    let mut setup = Setup {
        host,
        code,
        nodes: vec![],
        name: default_name(),
        ares_port: 9123,
        port: DEFAULT_APP_PORT,
        delay: None,
        sim: Simulation::default(),
        sc64: false,
        isv_log: None,
    };
    let mut yes = false;
    while let Some(flag) = args.next() {
        if flag == "--yes" {
            yes = true;
            continue;
        }
        if flag == "--sc64" {
            setup.sc64 = true;
            continue;
        }
        let value = args.next().unwrap_or_else(|| usage(&format!("{flag} needs a value")));
        let number = || value.parse::<f64>().unwrap_or_else(|_| usage(&format!("{flag} {value}: not a number")));
        match flag.as_str() {
            "--node" => setup.nodes.push(node_address(&value).unwrap_or_else(|| usage(&format!("can't find node {value}")))),
            "--name" => setup.name = value.clone(),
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
    if setup.nodes.is_empty() {
        usage("which node? --node ADDR");
    }
    (setup, yes)
}

/// The command line: prints, and asks on the terminal (or accepts the first guest, with --yes).
struct Terminal {
    yes: bool,
    lines: Option<mpsc::Receiver<String>>,
}

impl Ui for Terminal {
    fn report(&mut self, event: Event) {
        match event {
            Event::Log(line) | Event::Status(line) => println!("{line}"),
            Event::Room(code) => println!("Room code: {code}  (give it to the other player)"),
            Event::Playing(name) => println!("Playing with {name}."),
        }
    }

    fn ask(&mut self, guest: &str) {
        if self.yes {
            println!("{guest} wants to join: accepting.");
            return;
        }
        println!("{guest} wants to join. Accept? [y/n]");
        if self.lines.is_none() {
            let (send, lines) = mpsc::channel();
            std::thread::spawn(move || {
                for line in std::io::stdin().lines().map_while(Result::ok) {
                    if send.send(line).is_err() {
                        break;
                    }
                }
            });
            self.lines = Some(lines);
        }
    }

    fn answer(&mut self) -> Option<bool> {
        if self.yes {
            return Some(true);
        }
        match self.lines.as_ref()?.try_recv().ok()?.trim().to_lowercase().as_str() {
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
