//! The window: host or join, the room code to share, the host's accept or decline, the game's status
//! and log. It starts Ares with the right ROM (host: player 1, guest: player 2) and plays the game
//! (play.rs) on another thread, which reports here through channels.

use crate::net::Simulation;
use crate::play::{self, Event, Setup, Ui};
use eframe::egui;
use sm64_online_proto::{Code, DEFAULT_APP_PORT};
use std::process::{Child, Command};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, mpsc};
use std::time::Duration;

const TITLE: &str = "SM64 Splitscreen Online";
const ARES_PORT: u16 = 9123;
const LOG_LINES: usize = 500;

pub fn run() -> eframe::Result {
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default().with_title(TITLE).with_inner_size([460.0, 560.0]),
        ..Default::default()
    };
    eframe::run_native(TITLE, options, Box::new(|cc| Ok(Box::new(App::new(cc)))))
}

/// Next to this program, where the packages put Ares and the ROMs.
fn beside_app(relative: &str) -> String {
    let exe = std::env::current_exe().ok();
    exe.and_then(|exe| exe.parent().map(|dir| dir.join(relative).display().to_string())).unwrap_or_default()
}

fn default_ares() -> String {
    if cfg!(target_os = "macos") {
        "/Applications/ares.app/Contents/MacOS/ares".into()
    } else if cfg!(windows) {
        beside_app("ares/ares.exe")
    } else {
        "flatpak run dev.ares.ares".into()
    }
}

struct Settings {
    name: String,
    /// The program, or "flatpak run ID".
    ares: String,
    rom1: String,
    rom2: String,
    /// One address[:port] per line.
    nodes: String,
    port: String,
}

impl Settings {
    fn load(storage: Option<&dyn eframe::Storage>) -> Settings {
        let get = |key: &str, default: String| storage.and_then(|s| s.get_string(key)).unwrap_or(default);
        Settings {
            name: get("name", crate::default_name()),
            ares: get("ares", default_ares()),
            rom1: get("rom1", beside_app("roms/player1.z64")),
            rom2: get("rom2", beside_app("roms/player2.z64")),
            nodes: get("nodes", String::new()),
            port: get("port", DEFAULT_APP_PORT.to_string()),
        }
    }

    fn save(&self, storage: &mut dyn eframe::Storage) {
        for (key, value) in [
            ("name", &self.name),
            ("ares", &self.ares),
            ("rom1", &self.rom1),
            ("rom2", &self.rom2),
            ("nodes", &self.nodes),
            ("port", &self.port),
        ] {
            storage.set_string(key, value.clone());
        }
    }
}

/// From the game's thread.
enum FromGame {
    Event(Event),
    Knock(String),
    CodeRejected(String),
    Ended(Result<String, String>),
}

/// The game's side of the channels: play.rs's Ui.
struct Window {
    to_app: mpsc::Sender<FromGame>,
    answers: mpsc::Receiver<bool>,
    codes: mpsc::Receiver<Code>,
    stop: Arc<AtomicBool>,
    ctx: egui::Context,
}

impl Window {
    fn send(&self, message: FromGame) {
        let _ = self.to_app.send(message);
        self.ctx.request_repaint();
    }
}

impl Ui for Window {
    fn report(&mut self, event: Event) {
        self.send(FromGame::Event(event));
    }

    fn ask(&mut self, guest: &str) {
        self.send(FromGame::Knock(guest.into()));
    }

    fn answer(&mut self) -> Option<bool> {
        self.answers.try_recv().ok()
    }

    fn retry_code(&mut self, why: &str) -> Option<Code> {
        self.send(FromGame::CodeRejected(why.into()));
        while !self.stopped() {
            match self.codes.recv_timeout(Duration::from_millis(100)) {
                Ok(code) => return Some(code),
                Err(mpsc::RecvTimeoutError::Timeout) => {}
                Err(mpsc::RecvTimeoutError::Disconnected) => break,
            }
        }
        None
    }

    fn stopped(&self) -> bool {
        self.stop.load(Ordering::Relaxed)
    }
}

/// The app's side of a game.
struct Game {
    host: bool,
    from_game: mpsc::Receiver<FromGame>,
    answers: mpsc::Sender<bool>,
    codes: mpsc::Sender<Code>,
    stop: Arc<AtomicBool>,
    room: Option<Code>,
    playing: Option<String>,
    knock: Option<String>,
    code_rejected: Option<String>,
    status: Option<String>,
    ended: Option<Result<String, String>>,
}

struct App {
    settings: Settings,
    code: String,
    game: Option<Game>,
    ares: Option<Child>,
    log: Vec<String>,
    problem: Option<String>,
}

impl App {
    fn new(cc: &eframe::CreationContext) -> App {
        App { settings: Settings::load(cc.storage), code: String::new(), game: None, ares: None, log: vec![], problem: None }
    }

    fn log(&mut self, line: String) {
        self.log.push(line);
        if self.log.len() > LOG_LINES {
            self.log.remove(0);
        }
    }

    fn close_ares(&mut self) {
        if let Some(mut ares) = self.ares.take() {
            let _ = ares.kill();
            let _ = ares.wait();
        }
    }

    fn start_ares(&mut self, rom: &str) -> Result<(), String> {
        if !std::path::Path::new(rom).is_file() {
            return Err(format!("No ROM at {rom} (see Settings)."));
        }
        let mut words = self.settings.ares.split_whitespace();
        let mut command = if self.settings.ares.starts_with("flatpak ") {
            let mut c = Command::new(words.next().unwrap());
            c.args(words);
            c
        } else {
            Command::new(&self.settings.ares)
        };
        command.args(["--setting", "DebugServer/Enabled=true", "--setting", &format!("DebugServer/Port={ARES_PORT}")]);
        // Ares pauses the game while its window is in the background, as it is while the code is typed.
        command.args(["--setting", "Input/Defocus=Allow", rom]);
        let child = command.spawn().map_err(|e| format!("Can't start Ares ({}): {e} (see Settings).", self.settings.ares))?;
        self.ares = Some(child);
        Ok(())
    }

    fn start(&mut self, host: bool, ctx: &egui::Context) {
        self.problem = None;
        let code = if host {
            None
        } else {
            match Code::parse(&self.code) {
                Some(code) => Some(code),
                None => {
                    self.problem = Some("A room code is 8 letters and digits, like K7QX-2M4P.".into());
                    return;
                }
            }
        };
        let lines: Vec<&str> = self.settings.nodes.lines().map(str::trim).filter(|l| !l.is_empty()).collect();
        let nodes: Option<Vec<_>> = lines.iter().map(|l| crate::node_address(l)).collect();
        let (Some(nodes), false) = (nodes, lines.is_empty()) else {
            self.problem = Some("Check the nodes in Settings: one address per line.".into());
            return;
        };
        let Ok(port) = self.settings.port.trim().parse() else {
            self.problem = Some("Check the UDP port in Settings.".into());
            return;
        };
        if let Some(game) = &self.game {
            game.stop.store(true, Ordering::Relaxed);
        }
        self.close_ares();
        let rom = if host { self.settings.rom1.clone() } else { self.settings.rom2.clone() };
        if let Err(e) = self.start_ares(&rom) {
            self.problem = Some(e);
            return;
        }

        let setup = Setup {
            host,
            code,
            nodes,
            name: self.settings.name.trim().to_string(),
            ares_port: ARES_PORT,
            port,
            delay: None,
            sim: Simulation::default(),
            sc64: false,
            isv_log: None,
        };
        let (to_app, from_game) = mpsc::channel();
        let (answers, answers_in) = mpsc::channel();
        let (codes, codes_in) = mpsc::channel();
        let stop = Arc::new(AtomicBool::new(false));
        let mut window = Window { to_app, answers: answers_in, codes: codes_in, stop: stop.clone(), ctx: ctx.clone() };
        std::thread::spawn(move || {
            let end = play::play(&setup, &mut window);
            window.send(FromGame::Ended(end));
        });
        self.log.clear();
        self.game = Some(Game {
            host,
            from_game,
            answers,
            codes,
            stop,
            room: None,
            playing: None,
            knock: None,
            code_rejected: None,
            status: None,
            ended: None,
        });
    }

    /// What the game's thread has said since the last frame.
    fn receive(&mut self) {
        let Some(game) = &mut self.game else { return };
        let mut lines = vec![];
        while let Ok(message) = game.from_game.try_recv() {
            match message {
                FromGame::Event(Event::Log(line)) => lines.push(line),
                FromGame::Event(Event::Room(code)) => game.room = Some(code),
                FromGame::Event(Event::Playing(name)) => {
                    lines.push(format!("Playing with {name}."));
                    game.playing = Some(name);
                }
                FromGame::Event(Event::Status(line)) => game.status = Some(line),
                FromGame::Knock(name) => {
                    lines.push(format!("{name} wants to join."));
                    game.knock = Some(name);
                }
                FromGame::CodeRejected(why) => {
                    lines.push(why.clone());
                    game.code_rejected = Some(why);
                }
                FromGame::Ended(end) => {
                    lines.push(match &end {
                        Ok(why) | Err(why) => why.clone(),
                    });
                    game.ended = Some(end);
                }
            }
        }
        for line in lines {
            self.log(line);
        }
    }

    fn menu(&mut self, ui: &mut egui::Ui) {
        ui.horizontal(|ui| {
            ui.label("Your name");
            ui.text_edit_singleline(&mut self.settings.name);
        });
        ui.add_space(8.0);
        if ui.button("Host a game").clicked() {
            self.start(true, ui.ctx());
        }
        ui.add_space(4.0);
        ui.horizontal(|ui| {
            ui.label("or join with a room code");
            ui.add(egui::TextEdit::singleline(&mut self.code).desired_width(90.0).hint_text("K7QX-2M4P"));
            if ui.button("Join").clicked() {
                self.start(false, ui.ctx());
            }
        });
    }

    fn playing(&mut self, ui: &mut egui::Ui) {
        let Some(game) = &mut self.game else { return };
        if let Some(name) = &game.playing {
            ui.label(egui::RichText::new(format!("Playing with {name}")).size(18.0).strong());
        } else if !game.host {
            ui.label("Joining...");
        } else {
            match game.room {
                Some(code) => {
                    ui.horizontal(|ui| {
                        ui.label("Room code");
                        ui.label(egui::RichText::new(code.to_string()).monospace().size(24.0).strong());
                        if ui.button("Copy").clicked() {
                            ui.ctx().copy_text(code.to_string());
                        }
                    });
                    ui.label("Send it to the other player.");
                }
                None => {
                    ui.label("Opening a room...");
                }
            }
        }
        if let Some(name) = game.knock.clone() {
            ui.add_space(8.0);
            ui.label(egui::RichText::new(format!("{name} wants to join.")).strong());
            ui.horizontal(|ui| {
                for (label, accept) in [("Accept", true), ("Decline", false)] {
                    if ui.button(label).clicked() {
                        let _ = game.answers.send(accept);
                        game.knock = None;
                    }
                }
            });
        }
        if let Some(why) = game.code_rejected.clone() {
            ui.add_space(8.0);
            ui.label(why);
            ui.horizontal(|ui| {
                ui.add(egui::TextEdit::singleline(&mut self.code).desired_width(90.0).hint_text("K7QX-2M4P"));
                if ui.button("Try again").clicked() {
                    match Code::parse(&self.code) {
                        Some(code) => {
                            let _ = game.codes.send(code);
                            game.code_rejected = None;
                        }
                        None => game.code_rejected = Some("A room code is 8 letters and digits, like K7QX-2M4P.".into()),
                    }
                }
            });
        }
        if let Some(status) = &game.status {
            ui.add_space(8.0);
            ui.label(status);
        }
        ui.add_space(8.0);
        if ui.button("Leave").clicked() {
            game.stop.store(true, Ordering::Relaxed);
        }
    }

    fn settings(&mut self, ui: &mut egui::Ui) {
        ui.collapsing("Settings", |ui| {
            egui::Grid::new("settings").num_columns(2).show(ui, |ui| {
                let s = &mut self.settings;
                for (label, value) in [("Ares", &mut s.ares), ("Player 1 ROM", &mut s.rom1), ("Player 2 ROM", &mut s.rom2), ("UDP port", &mut s.port)] {
                    ui.label(label);
                    ui.add(egui::TextEdit::singleline(value).desired_width(f32::INFINITY));
                    ui.end_row();
                }
                ui.label("Nodes");
                ui.add(egui::TextEdit::multiline(&mut s.nodes).desired_rows(3).desired_width(f32::INFINITY).hint_text("address[:port], one per line"));
                ui.end_row();
            });
        });
    }
}

impl eframe::App for App {
    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        self.receive();
        egui::CentralPanel::default().show(ui, |ui| {
            ui.heading(TITLE);
            ui.add_space(8.0);
            let active = self.game.as_ref().is_some_and(|g| g.ended.is_none());
            if active {
                self.playing(ui);
            } else {
                self.menu(ui);
                if let Some(Some(Err(why))) = self.game.as_ref().map(|g| &g.ended) {
                    ui.add_space(8.0);
                    ui.colored_label(ui.visuals().warn_fg_color, why);
                }
            }
            if let Some(problem) = &self.problem {
                ui.add_space(8.0);
                ui.colored_label(ui.visuals().warn_fg_color, problem);
            }
            ui.add_space(8.0);
            self.settings(ui);
            ui.separator();
            egui::ScrollArea::vertical().stick_to_bottom(true).auto_shrink([false, false]).show(ui, |ui| {
                for line in &self.log {
                    ui.label(line);
                }
            });
        });
    }

    fn save(&mut self, storage: &mut dyn eframe::Storage) {
        self.settings.save(storage);
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        if let Some(game) = &self.game {
            game.stop.store(true, Ordering::Relaxed);
            std::thread::sleep(Duration::from_millis(100)); // time to tell the other player
        }
        self.close_ares();
    }
}
