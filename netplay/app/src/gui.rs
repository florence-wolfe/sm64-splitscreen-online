//! The window: host or join; then the room code to share and the host's accept or decline, or, without
//! a room server, this player's code to share and a field for the other's; the game's status and log. It plays the game (play.rs) on another thread, which reports here through channels, with
//! the console on a SummerCart64 (Ares is for testing, from the command line).

use crate::net::Simulation;
use crate::play::{self, Event, NAME_MAX, Setup, Ui};
use crate::update::{self, Release};
use eframe::egui::{self, Color32, CornerRadius, FontFamily, FontId, Margin, RichText, TextStyle, Vec2};
use sm64_online_proto::{Code, DEFAULT_APP_PORT, PlayerCode};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, mpsc};
use std::time::Duration;

const TITLE: &str = "SM64 Splitscreen Online";
/// The window's icon (its title bar, and the taskbar on Windows and Linux): packaging/icon.png at
/// 128x128 as raw RGBA, from `magick packaging/icon.png -resize 128x128 -depth 8 rgba:packaging/icon-128.rgba`.
const ICON: &[u8] = include_bytes!("../../packaging/icon-128.rgba");
const ICON_SIZE: u32 = 128;
const LOG_LINES: usize = 500;
/// The window's width; its height follows what's in it.
const WIDTH: f32 = 440.0;
const MARGIN: i8 = 24;
const FIELD_MARGIN: Margin = Margin::symmetric(10, 8);
/// The room server (netplay/worker) new installs use; empty in Settings means swapping player codes.
const DEFAULT_SERVER: &str = "https://sm64-online-rooms.simbojimbo.workers.dev";
const BAD_ROOM_CODE: &str = "A room code is 8 letters and digits, like K7QX-2M4P.";

const BACKGROUND: Color32 = Color32::from_rgb(0x16, 0x17, 0x1c);
const CARD: Color32 = Color32::from_rgb(0x22, 0x24, 0x2c);
const FIELD: Color32 = Color32::from_rgb(0x2e, 0x31, 0x3b);
const HOVER: Color32 = Color32::from_rgb(0x3a, 0x3e, 0x4a);
const TEXT: Color32 = Color32::from_rgb(0xec, 0xed, 0xf0);
const MUTED: Color32 = Color32::from_rgb(0x9a, 0xa0, 0xad);
const RED: Color32 = Color32::from_rgb(0xd9, 0x3a, 0x30);
const GREEN: Color32 = Color32::from_rgb(0x2f, 0x9e, 0x5b);
const WARN: Color32 = Color32::from_rgb(0xff, 0x9b, 0x8f);
/// Font weights, for the variable system fonts (macOS); others ignore them.
const BOLD: f32 = 700.0;
const SEMIBOLD: f32 = 600.0;

/// The system's interface font where it's at a known place: egui's own reads thin.
const SYSTEM_FONTS: [&str; 4] = [
    "/System/Library/Fonts/SFNS.ttf",
    "C:\\Windows\\Fonts\\segoeui.ttf",
    "/usr/share/fonts/noto/NotoSans-Regular.ttf", // SteamOS, Arch
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", // Debian, Ubuntu
];

pub fn run() -> eframe::Result {
    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_title(TITLE)
            .with_inner_size([WIDTH, 420.0])
            .with_resizable(false)
            .with_icon(egui::IconData { rgba: ICON.to_vec(), width: ICON_SIZE, height: ICON_SIZE }),
        ..Default::default()
    };
    eframe::run_native(
        TITLE,
        options,
        Box::new(|cc| {
            style(&cc.egui_ctx);
            Ok(Box::new(App::new(cc)))
        }),
    )
}

fn style(ctx: &egui::Context) {
    if let Some(font) = SYSTEM_FONTS.iter().find_map(|path| std::fs::read(path).ok()) {
        let mut fonts = egui::FontDefinitions::default();
        fonts.font_data.insert("system".into(), Arc::new(egui::FontData::from_owned(font)));
        fonts.families.entry(FontFamily::Proportional).or_default().insert(0, "system".into());
        ctx.set_fonts(fonts);
    }
    ctx.set_theme(egui::Theme::Dark);
    ctx.all_styles_mut(|style| {
        style.text_styles = [
            (TextStyle::Heading, FontId::proportional(24.0)),
            (TextStyle::Body, FontId::proportional(16.0)),
            (TextStyle::Button, FontId::proportional(16.0)),
            (TextStyle::Small, FontId::proportional(13.0)),
            (TextStyle::Monospace, FontId::monospace(16.0)),
        ]
        .into();
        style.spacing.item_spacing = Vec2::new(8.0, 10.0);
        style.spacing.button_padding = Vec2::new(16.0, 8.0);
        let v = &mut style.visuals;
        v.panel_fill = BACKGROUND;
        v.extreme_bg_color = FIELD; // text fields
        v.selection.bg_fill = RED.gamma_multiply(0.6);
        v.selection.stroke.color = TEXT;
        let w = &mut v.widgets;
        for (state, fill) in [(&mut w.noninteractive, CARD), (&mut w.inactive, FIELD), (&mut w.hovered, HOVER), (&mut w.active, HOVER), (&mut w.open, FIELD)] {
            state.bg_fill = fill;
            state.weak_bg_fill = fill;
            state.fg_stroke.color = TEXT;
            state.corner_radius = CornerRadius::same(8);
        }
        w.noninteractive.bg_stroke.color = FIELD; // separators
        w.inactive.bg_stroke = egui::Stroke::NONE;
    });
}

/// A rounded panel, the full width.
fn card(ui: &mut egui::Ui, add: impl FnOnce(&mut egui::Ui)) {
    egui::Frame::new().fill(CARD).corner_radius(12).inner_margin(16).show(ui, |ui| {
        ui.set_width(ui.available_width());
        add(ui);
    });
}

/// A small label over a field or a value.
fn caption(ui: &mut egui::Ui, text: &str) {
    ui.label(RichText::new(text).small().color(MUTED));
}

/// A button filled with a colour, at least `size` (0 high: as high as a text field).
fn solid(ui: &mut egui::Ui, text: &str, fill: Color32, size: Vec2) -> bool {
    let text = RichText::new(text).color(Color32::WHITE).variation(*b"wght", SEMIBOLD);
    let button = egui::Button::new(centered(text)).fill(fill).stroke(egui::Stroke::NONE);
    ui.add(button.min_size(size)).clicked()
}

fn plain(ui: &mut egui::Ui, text: &str, size: Vec2) -> bool {
    ui.add(egui::Button::new(centered(text)).min_size(size)).clicked()
}

/// A button's text in the middle of it, whatever the layout around it.
fn centered<'a>(text: impl Into<egui::Atom<'a>>) -> (egui::Atom<'a>, egui::Atom<'a>, egui::Atom<'a>) {
    (egui::Atom::grow(), text.into(), egui::Atom::grow())
}

/// A line of text that wraps, in a colour.
fn note(ui: &mut egui::Ui, text: impl Into<String>, color: Color32) {
    ui.add(egui::Label::new(RichText::new(text).color(color)).wrap());
}

/// Sizes the window to its contents, which change with what it shows.
fn fit_height(ctx: &egui::Context, height: f32) {
    let height = height.ceil();
    let now = ctx.input(|i| i.viewport().inner_rect.map(|r| r.height()));
    if now.is_some_and(|now| (now - height).abs() >= 1.0) {
        ctx.send_viewport_cmd(egui::ViewportCommand::InnerSize(Vec2::new(WIDTH, height)));
    }
}

struct Settings {
    name: String,
    port: String,
    /// The room server's address; empty to swap player codes.
    server: String,
    /// The SummerCart64's serial port; empty to find it.
    sc64_port: String,
}

impl Settings {
    fn rooms(&self) -> bool {
        !self.server.trim().is_empty()
    }
}

impl Settings {
    fn load(storage: Option<&dyn eframe::Storage>) -> Settings {
        let get = |key: &str, default: String| storage.and_then(|s| s.get_string(key)).unwrap_or(default);
        Settings {
            name: play::player_name(&get("name", crate::default_name())),
            port: get("port", DEFAULT_APP_PORT.to_string()),
            server: get("server", DEFAULT_SERVER.into()),
            sc64_port: get("sc64_port", String::new()),
        }
    }

    fn save(&self, storage: &mut dyn eframe::Storage) {
        for (key, value) in [("name", &self.name), ("port", &self.port), ("server", &self.server), ("sc64_port", &self.sc64_port)] {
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
    room_codes: mpsc::Receiver<Code>,
    /// The other player's code, as typed.
    codes: mpsc::Receiver<String>,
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
            match self.room_codes.recv_timeout(Duration::from_millis(100)) {
                Ok(code) => return Some(code),
                Err(mpsc::RecvTimeoutError::Timeout) => {}
                Err(mpsc::RecvTimeoutError::Disconnected) => break,
            }
        }
        None
    }

    fn their_code(&mut self) -> Option<String> {
        self.codes.try_recv().ok()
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
    room_codes: mpsc::Sender<Code>,
    codes: mpsc::Sender<String>,
    stop: Arc<AtomicBool>,
    room: Option<Code>,
    knock: Option<String>,
    code_rejected: Option<String>,
    /// This app's code, once it has one.
    my_code: Option<PlayerCode>,
    /// The other player's code went to the game, which hasn't said it's wrong.
    code_sent: bool,
    bad_code: Option<String>,
    playing: Option<String>,
    status: Option<String>,
    ended: Option<Result<String, String>>,
}

/// A newer release (update.rs).
enum Update {
    Available(Release),
    Downloading(Release),
    /// Downloaded and checked; installs when the app quits.
    Ready(Release, PathBuf),
}

/// From the threads that check for and download updates.
enum FromUpdate {
    Found(Release),
    Downloaded(Release, Result<PathBuf, String>),
}

struct App {
    settings: Settings,
    /// The room code to join, or the other player's code, as typed.
    code: String,
    game: Option<Game>,
    log: Vec<String>,
    problem: Option<String>,
    update: Option<Update>,
    update_to_app: mpsc::Sender<FromUpdate>,
    from_update: mpsc::Receiver<FromUpdate>,
}

impl App {
    fn new(cc: &eframe::CreationContext) -> App {
        let (update_to_app, from_update) = mpsc::channel();
        // Only installed builds update (not ones run from cargo's target folder).
        if update::install_path().is_some() {
            let (to_app, ctx) = (update_to_app.clone(), cc.egui_ctx.clone());
            std::thread::spawn(move || {
                if let Ok(Some(release)) = update::check() {
                    let _ = to_app.send(FromUpdate::Found(release));
                    ctx.request_repaint();
                }
            });
        }
        // Left by the install script if the last update couldn't be installed.
        let problem = update::take_failure_notice().map(|why| format!("The last update failed: {why}"));
        App { settings: Settings::load(cc.storage), code: String::new(), game: None, log: vec![], problem, update: None, update_to_app, from_update }
    }

    fn receive_update(&mut self) {
        while let Ok(message) = self.from_update.try_recv() {
            self.update = Some(match message {
                FromUpdate::Found(release) => Update::Available(release),
                FromUpdate::Downloaded(release, Ok(path)) => Update::Ready(release, path),
                FromUpdate::Downloaded(release, Err(why)) => {
                    self.problem = Some(format!("Update failed: {why}"));
                    Update::Available(release)
                }
            });
        }
    }

    /// The update button: download (and check) an available update, or install a downloaded one by
    /// quitting.
    fn update_clicked(&mut self, ctx: &egui::Context) {
        match self.update.take() {
            Some(Update::Available(release)) => {
                self.update = Some(Update::Downloading(release.clone()));
                let (to_app, ctx) = (self.update_to_app.clone(), ctx.clone());
                std::thread::spawn(move || {
                    let result = update::download(&release, &std::env::temp_dir().join("sm64-online-update"));
                    let _ = to_app.send(FromUpdate::Downloaded(release, result));
                    ctx.request_repaint();
                });
            }
            Some(Update::Ready(release, path)) => {
                let installed = update::install_path()
                    .ok_or_else(|| "this build can't update itself".to_string())
                    .and_then(|install| update::install_after_exit(&path, &install, true));
                match installed {
                    // The script waits for the app to quit.
                    Ok(()) => ctx.send_viewport_cmd(egui::ViewportCommand::Close),
                    Err(why) => {
                        self.problem = Some(format!("Update failed: {why}"));
                        self.update = Some(Update::Ready(release, path));
                    }
                }
            }
            other => self.update = other,
        }
    }

    /// A newer release, on the menu only: installing it quits the app, which would end a game.
    fn update_offer(&mut self, ui: &mut egui::Ui) {
        let (text, button) = match &self.update {
            None => return,
            Some(Update::Available(r)) => (format!("Version {} is out.", r.version), Some(("Update", FIELD))),
            Some(Update::Downloading(r)) => (format!("Downloading version {}...", r.version), None),
            Some(Update::Ready(r, _)) => (format!("Version {} is ready.", r.version), Some(("Restart to update", GREEN))),
        };
        let mut clicked = false;
        let height = 36.0;
        card(ui, |ui| {
            ui.horizontal(|ui| {
                ui.set_min_height(height); // the button's, so the text centers beside it
                ui.label(RichText::new(text).color(TEXT));
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| match button {
                    Some((label, fill)) => clicked = solid(ui, label, fill, Vec2::new(0.0, height)),
                    None => {
                        ui.spinner();
                    }
                });
            });
        });
        if clicked {
            self.update_clicked(ui.ctx());
        }
    }

    fn log(&mut self, line: String) {
        self.log.push(line);
        if self.log.len() > LOG_LINES {
            self.log.remove(0);
        }
    }

    fn start(&mut self, host: bool, ctx: &egui::Context) {
        self.problem = None;
        let name = self.settings.name.trim().to_string();
        if name.is_empty() {
            self.problem = Some("Type your name first.".into());
            return;
        }
        let rooms = self.settings.rooms();
        let code = if rooms && !host {
            match Code::parse(&self.code) {
                Some(code) => Some(code),
                None => {
                    self.problem = Some(BAD_ROOM_CODE.into());
                    return;
                }
            }
        } else {
            None
        };
        let Ok(port) = self.settings.port.trim().parse() else {
            self.problem = Some("Check the UDP port in Settings.".into());
            return;
        };
        if let Some(game) = &self.game {
            game.stop.store(true, Ordering::Relaxed);
        }

        let setup = Setup {
            host,
            server: rooms.then(|| self.settings.server.trim().to_string()),
            code,
            name,
            ares_port: 0, // not used with the SummerCart64
            port,
            delay: None,
            sim: Simulation::default(),
            sc64: true,
            sc64_port: (!self.settings.sc64_port.is_empty()).then(|| self.settings.sc64_port.clone()),
            isv_log: None,
        };
        let (to_app, from_game) = mpsc::channel();
        let (answers, answers_in) = mpsc::channel();
        let (room_codes, room_codes_in) = mpsc::channel();
        let (codes, codes_in) = mpsc::channel();
        let stop = Arc::new(AtomicBool::new(false));
        let mut window = Window { to_app, answers: answers_in, room_codes: room_codes_in, codes: codes_in, stop: stop.clone(), ctx: ctx.clone() };
        std::thread::spawn(move || {
            let end = play::play(&setup, &mut window);
            window.send(FromGame::Ended(end));
        });
        self.log.clear();
        if !rooms {
            self.code.clear(); // for the other player's code
        }
        self.game = Some(Game {
            host,
            from_game,
            answers,
            room_codes,
            codes,
            stop,
            room: None,
            knock: None,
            code_rejected: None,
            my_code: None,
            code_sent: false,
            bad_code: None,
            playing: None,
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
                FromGame::Event(Event::Code(code)) => game.my_code = Some(code),
                FromGame::Event(Event::BadCode(why)) => {
                    lines.push(why.clone());
                    game.bad_code = Some(why);
                    game.code_sent = false;
                }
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
        self.update_offer(ui);
        note(ui, "Start the game from your SummerCart64's SD card, with the cartridge's USB plugged into this computer.", MUTED);
        ui.add_space(4.0);
        caption(ui, "YOUR NAME");
        ui.horizontal(|ui| {
            let field = egui::TextEdit::singleline(&mut self.settings.name).char_limit(NAME_MAX).desired_width(120.0).margin(FIELD_MARGIN);
            if ui.add(field).changed() {
                self.settings.name = play::player_name(&self.settings.name);
            }
            ui.label(RichText::new(format!("Up to {NAME_MAX} letters or digits")).small().color(MUTED));
        });
        ui.add_space(4.0);
        if solid(ui, "Host a game", RED, Vec2::new(ui.available_width(), 44.0)) {
            self.start(true, ui.ctx());
        }
        if self.settings.rooms() {
            ui.add_space(4.0);
            ui.separator();
            caption(ui, "OR JOIN WITH A ROOM CODE");
            ui.horizontal(|ui| {
                let field = egui::TextEdit::singleline(&mut self.code)
                    .hint_text("K7QX-2M4P")
                    .font(TextStyle::Monospace)
                    .desired_width(ui.available_width() - 100.0)
                    .margin(FIELD_MARGIN);
                let field = ui.add(field);
                let entered = field.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                if plain(ui, "Join", Vec2::new(ui.available_width(), 0.0)) || entered {
                    self.start(false, ui.ctx());
                }
            });
        } else {
            if plain(ui, "Join a game", Vec2::new(ui.available_width(), 44.0)) {
                self.start(false, ui.ctx());
            }
            note(ui, "One of you hosts (player 1), the other joins (player 2). Then you swap codes.", MUTED);
        }
        let ended = self.game.as_ref().and_then(|g| g.ended.as_ref());
        if let Some(why) = self.problem.as_ref().or(ended.and_then(|e| e.as_ref().err())) {
            ui.add_space(4.0);
            let why = why.clone();
            card(ui, |ui| note(ui, why, WARN));
        }
    }

    fn playing(&mut self, ui: &mut egui::Ui) {
        let step = self.log.last().cloned().unwrap_or_default();
        let Some(game) = &mut self.game else { return };
        if let Some(name) = &game.playing {
            card(ui, |ui| {
                caption(ui, "PLAYING WITH");
                ui.label(RichText::new(name).size(26.0).variation(*b"wght", BOLD).color(TEXT));
                if let Some(status) = &game.status {
                    ui.label(RichText::new(status).small().color(MUTED));
                }
            });
        } else if let (true, Some(code)) = (game.host, game.room) {
            card(ui, |ui| {
                caption(ui, "ROOM CODE");
                ui.horizontal(|ui| {
                    ui.label(RichText::new(code.to_string()).monospace().size(30.0).color(TEXT));
                    if ui.button("Copy").clicked() {
                        ui.ctx().copy_text(code.to_string());
                    }
                });
                note(ui, "Send it to the other player: they join with it.", MUTED);
            });
        } else if let Some(code) = game.my_code {
            card(ui, |ui| {
                caption(ui, if game.host { "YOUR CODE · PLAYER 1" } else { "YOUR CODE · PLAYER 2" });
                ui.horizontal(|ui| {
                    ui.label(RichText::new(code.to_string()).monospace().size(20.0).color(TEXT));
                    if ui.button("Copy").clicked() {
                        ui.ctx().copy_text(code.to_string());
                    }
                });
                note(ui, "Send it to the other player, and type theirs below.", MUTED);
                ui.add_space(4.0);
                caption(ui, "THEIR CODE");
                ui.horizontal(|ui| {
                    let field = egui::TextEdit::singleline(&mut self.code)
                        .font(TextStyle::Monospace)
                        .desired_width(ui.available_width() - 120.0)
                        .margin(FIELD_MARGIN);
                    let field = ui.add_enabled(!game.code_sent, field);
                    let entered = field.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                    let size = Vec2::new(ui.available_width(), 0.0);
                    let clicked = ui.add_enabled_ui(!game.code_sent, |ui| solid(ui, "Connect", GREEN, size)).inner;
                    if (clicked || entered) && !game.code_sent && !self.code.trim().is_empty() {
                        let _ = game.codes.send(self.code.clone());
                        game.code_sent = true;
                        game.bad_code = None;
                    }
                });
                if let Some(why) = &game.bad_code {
                    note(ui, why, WARN);
                }
            });
        }
        // The latest step, so it doesn't look stuck while it waits (for the console, the other player).
        if game.playing.is_none() {
            ui.horizontal(|ui| {
                ui.spinner();
                note(ui, step, MUTED);
            });
        } else {
            note(ui, step, MUTED);
        }
        if let Some(name) = game.knock.clone() {
            card(ui, |ui| {
                ui.label(RichText::new(format!("{name} wants to join.")).variation(*b"wght", SEMIBOLD).color(TEXT));
                ui.horizontal(|ui| {
                    let half = Vec2::new((ui.available_width() - 8.0) / 2.0, 0.0);
                    for (accept, clicked) in [(true, solid(ui, "Accept", GREEN, half)), (false, plain(ui, "Decline", half))] {
                        if clicked {
                            let _ = game.answers.send(accept);
                            game.knock = None;
                        }
                    }
                });
            });
        }
        if let Some(why) = game.code_rejected.clone() {
            card(ui, |ui| {
                note(ui, why, WARN);
                ui.horizontal(|ui| {
                    let field = egui::TextEdit::singleline(&mut self.code)
                        .hint_text("K7QX-2M4P")
                        .font(TextStyle::Monospace)
                        .desired_width(ui.available_width() - 120.0)
                        .margin(FIELD_MARGIN);
                    ui.add(field);
                    if plain(ui, "Try again", Vec2::new(ui.available_width(), 0.0)) {
                        match Code::parse(&self.code) {
                            Some(code) => {
                                let _ = game.room_codes.send(code);
                                game.code_rejected = None;
                            }
                            None => game.code_rejected = Some(BAD_ROOM_CODE.into()),
                        }
                    }
                });
            });
        }
        ui.add_space(4.0);
        if plain(ui, "Leave", Vec2::new(120.0, 0.0)) {
            game.stop.store(true, Ordering::Relaxed);
        }
    }

    fn settings(&mut self, ui: &mut egui::Ui) {
        egui::CollapsingHeader::new(RichText::new("Settings").color(MUTED)).show(ui, |ui| {
            caption(ui, "ROOM SERVER (EMPTY: SWAP PLAYER CODES INSTEAD)");
            ui.add(egui::TextEdit::singleline(&mut self.settings.server).desired_width(f32::INFINITY).margin(FIELD_MARGIN));
            caption(ui, "UDP PORT");
            ui.add(egui::TextEdit::singleline(&mut self.settings.port).desired_width(120.0).margin(FIELD_MARGIN));
            caption(ui, "SUMMERCART64 PORT");
            let chosen = &mut self.settings.sc64_port;
            let shown = if chosen.is_empty() { "Automatic".to_string() } else { chosen.clone() };
            egui::ComboBox::from_id_salt("sc64_port").selected_text(shown).width(ui.available_width()).show_ui(ui, |ui| {
                ui.selectable_value(chosen, String::new(), "Automatic");
                for port in crate::sc64::usb_ports() {
                    ui.selectable_value(chosen, port.clone(), port);
                }
            });
            caption(ui, &format!("VERSION {}", update::VERSION));
        });
    }

    fn log_view(&self, ui: &mut egui::Ui) {
        if self.log.is_empty() {
            return;
        }
        egui::CollapsingHeader::new(RichText::new("Log").color(MUTED)).show(ui, |ui| {
            egui::ScrollArea::vertical().max_height(180.0).stick_to_bottom(true).auto_shrink([false, true]).show(ui, |ui| {
                for line in &self.log {
                    ui.add(egui::Label::new(RichText::new(line).small().color(MUTED)).wrap());
                }
            });
        });
    }
}

impl eframe::App for App {
    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        self.receive();
        self.receive_update();
        let frame = egui::Frame::new().fill(BACKGROUND).inner_margin(MARGIN);
        let height = egui::CentralPanel::default()
            .frame(frame)
            .show(ui, |ui| {
                ui.vertical(|ui| {
                    ui.label(RichText::new(TITLE).heading().variation(*b"wght", BOLD).color(TEXT));
                    ui.add_space(4.0);
                    if self.game.as_ref().is_some_and(|g| g.ended.is_none()) {
                        self.playing(ui);
                    } else {
                        self.menu(ui);
                        self.settings(ui);
                    }
                    self.log_view(ui);
                })
                .response
                .rect
                .height()
            })
            .inner;
        fit_height(ui.ctx(), height + 2.0 * f32::from(MARGIN));
    }

    fn save(&mut self, storage: &mut dyn eframe::Storage) {
        self.settings.save(storage);
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        if let Some(game) = &self.game {
            game.stop.store(true, Ordering::Relaxed);
            std::thread::sleep(Duration::from_millis(100)); // time to tell the other player
        }
    }
}
