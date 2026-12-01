//! Rooms on the room server (`netplay/worker`, a Cloudflare Worker), over HTTPS: the host's app opens a
//! room and gets a short code with no address in it; the guest types the code in and asks to join; the
//! host accepts or declines; then the server gives each app the other's addresses (public, from STUN,
//! and on its home network) and a session number. Game traffic never goes through it.

use crate::direct::{Met, Public, candidates, lan_address};
use crate::net::Net;
use crate::play::{Event, Ui, log};
use sm64_online_proto::{Code, PlayerCode};
use std::collections::HashMap;
use std::net::{Ipv4Addr, SocketAddrV4};
use std::time::{Duration, Instant};

/// How often the host asks for guests (which also keeps the room open) and the guest for the answer.
const POLL_EVERY: Duration = Duration::from_secs(1);
const TIMEOUT: Duration = Duration::from_secs(10);
/// A poll can fail now and then (Wi-Fi); give up when they've failed for this long.
const GIVE_UP: Duration = Duration::from_secs(20);

type Form = HashMap<String, String>;

/// A URL-encoded value: `+` for spaces and `%XX` for other bytes.
fn unescape(text: &str) -> String {
    let bytes = text.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        let hex = bytes.get(i + 1..i + 3).and_then(|h| u8::from_str_radix(std::str::from_utf8(h).ok()?, 16).ok());
        match (bytes[i], hex) {
            (b'+', _) => out.push(b' '),
            (b'%', Some(byte)) => {
                out.push(byte);
                i += 2;
            }
            (b, _) => out.push(b),
        }
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

fn decode_form(text: &str) -> Form {
    text.split('&').filter_map(|pair| pair.split_once('=')).map(|(k, v)| (unescape(k), unescape(v))).collect()
}

fn address(form: &Form, key: &str) -> SocketAddrV4 {
    form.get(key).and_then(|a| a.parse().ok()).unwrap_or(SocketAddrV4::new(Ipv4Addr::UNSPECIFIED, 0))
}

/// The other player as the server describes them.
fn other(form: &Form) -> PlayerCode {
    PlayerCode { public: address(form, "public"), lan: address(form, "lan") }
}

struct Server {
    agent: ureq::Agent,
    url: String,
}

impl Server {
    fn new(url: &str) -> Server {
        let agent = ureq::Agent::config_builder().timeout_global(Some(TIMEOUT)).build().into();
        Server { agent, url: url.trim().trim_end_matches('/').to_string() }
    }

    /// The answer; None for 404 (no such room or guest).
    fn request(&self, path: &str, post: Option<&[(&str, &str)]>) -> Result<Option<Form>, String> {
        let url = format!("{}{path}", self.url);
        let result = match post {
            Some(form) => self.agent.post(&url).send_form(form.iter().copied()),
            None => self.agent.get(&url).call(),
        };
        let unreachable = |e: ureq::Error| format!("Can't reach the room server {}: {e}", self.url);
        match result {
            Ok(mut response) => Ok(Some(decode_form(&response.body_mut().read_to_string().map_err(unreachable)?))),
            Err(ureq::Error::StatusCode(404)) => Ok(None),
            Err(e) => Err(unreachable(e)),
        }
    }

    fn get(&self, path: &str) -> Result<Option<Form>, String> {
        self.request(path, None)
    }

    fn post(&self, path: &str, form: &[(&str, &str)]) -> Result<Option<Form>, String> {
        self.request(path, Some(form))
    }
}

/// Polls that fail for a while end the wait; one that fails now and then doesn't.
#[derive(Default)]
struct Failures(Option<Instant>);

impl Failures {
    fn check<T>(&mut self, result: Result<T, String>) -> Result<Option<T>, String> {
        match result {
            Ok(value) => {
                self.0 = None;
                Ok(Some(value))
            }
            Err(e) if self.0.get_or_insert_with(Instant::now).elapsed() > GIVE_UP => Err(e),
            Err(_) => Ok(None),
        }
    }
}

/// The session from a join id (16 hex digits).
fn session(join: &str) -> Result<u64, String> {
    u64::from_str_radix(join, 16).map_err(|_| format!("The room server sent a bad join id: {join}"))
}

fn address_changed(ui: &mut dyn Ui) {
    log(ui, "Your public address changed. If the other player can't connect, start again.");
}

/// A guest asking to join.
struct Guest {
    join: String,
    name: String,
    code: PlayerCode,
}

/// Opens a room and waits for a guest the host accepts; None if the person left.
pub fn host(url: &str, net: &mut Net, port: u16, name: &str, ui: &mut dyn Ui) -> Result<Option<Met>, String> {
    let Some(mut public) = Public::find(net, ui) else { return Ok(None) };
    let server = Server::new(url);
    let (public_text, lan_text) = (public.address().to_string(), lan_address(port).to_string());
    let opened = server.post("/rooms", &[("name", name), ("public", &public_text), ("lan", &lan_text)])?;
    let opened = opened.ok_or_else(|| format!("{url} isn't a room server: check the address in Settings."))?;
    let (Some(code), Some(owner)) = (opened.get("code").and_then(|c| Code::parse(c)), opened.get("owner")) else {
        return Err(format!("{url} isn't a room server: check the address in Settings."));
    };
    ui.report(Event::Room(code));

    let mut asked: Option<Guest> = None;
    let mut next_poll = Instant::now();
    let mut failures = Failures::default();
    loop {
        if ui.stopped() {
            return Ok(None);
        }
        if Instant::now() >= next_poll {
            next_poll += POLL_EVERY;
            match failures.check(server.get(&format!("/rooms/{code}/knock?owner={owner}")))? {
                Some(None) => return Err("The room closed: the room server stopped hearing from this app.".into()),
                Some(Some(knock)) if asked.is_none() => {
                    if let Some(join) = knock.get("join") {
                        let guest = Guest { join: join.clone(), name: knock.get("name").cloned().unwrap_or_default(), code: other(&knock) };
                        ui.ask(&guest.name);
                        asked = Some(guest);
                    }
                }
                _ => {}
            }
        }
        if let Some(guest) = &asked
            && let Some(accept) = ui.answer()
        {
            let answer = if accept { "yes" } else { "no" };
            server.post(&format!("/rooms/{code}/answer"), &[("owner", owner.as_str()), ("join", guest.join.as_str()), ("accept", answer)])?;
            if accept {
                return Ok(Some(Met { session: session(&guest.join)?, candidates: candidates(guest.code) }));
            }
            log(ui, format!("Declined {}.", guest.name));
            asked = None;
        }
        if public.keep(net, ui).is_some() {
            address_changed(ui);
        }
    }
}

/// Asks to join a room and waits for the host's answer; None if the person left.
pub fn join(url: &str, net: &mut Net, port: u16, name: &str, mut code: Code, ui: &mut dyn Ui) -> Result<Option<Met>, String> {
    let Some(mut public) = Public::find(net, ui) else { return Ok(None) };
    let server = Server::new(url);
    let (public_text, lan_text) = (public.address().to_string(), lan_address(port).to_string());
    let join = loop {
        match server.post(&format!("/rooms/{code}/join"), &[("name", name), ("public", &public_text), ("lan", &lan_text)])? {
            Some(joined) => break joined.get("join").cloned().unwrap_or_default(),
            None => match ui.retry_code(&format!("No room {code}: check the code (a room closes when the host's app stops).")) {
                Some(retry) => code = retry,
                None => return Ok(None),
            },
        }
    };
    let session = session(&join)?;
    log(ui, "Asked the host; waiting for them to accept...");

    let mut next_poll = Instant::now();
    let mut failures = Failures::default();
    loop {
        if ui.stopped() {
            return Ok(None);
        }
        if Instant::now() >= next_poll {
            next_poll += POLL_EVERY;
            if let Some(status) = failures.check(server.get(&format!("/rooms/{code}/join/{join}")))? {
                let status = status.ok_or("The room closed before the host answered.")?;
                let host = status.get("name").cloned().unwrap_or_default();
                match status.get("status").map(String::as_str) {
                    Some("accepted") => {
                        log(ui, format!("{host} accepted."));
                        return Ok(Some(Met { session, candidates: candidates(other(&status)) }));
                    }
                    Some("declined") => return Err(format!("{host} declined.")),
                    _ => {}
                }
            }
        }
        if public.keep(net, ui).is_some() {
            address_changed(ui);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn forms_decode() {
        let form = decode_form("status=accepted&name=Zo%C3%AB+Q&public=203.0.113.5%3A61000&lan=bad");
        assert_eq!(form["name"], "Zoë Q");
        assert_eq!(other(&form).public, "203.0.113.5:61000".parse::<SocketAddrV4>().unwrap());
        assert!(other(&form).lan.ip().is_unspecified()); // unreadable: left out of the candidates
        assert_eq!(decode_form(""), Form::new());
        assert_eq!(unescape("100%"), "100%"); // a stray % stays
    }

    #[test]
    fn join_ids_are_sessions() {
        assert_eq!(session("45eeb4f5aeffa754"), Ok(0x45ee_b4f5_aeff_a754));
        assert!(session("nope").is_err());
    }
}
