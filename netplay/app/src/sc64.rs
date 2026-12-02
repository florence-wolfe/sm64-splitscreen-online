//! The console link on a SummerCart64: the cartridge's USB serial protocol (SummerCart64 docs
//! 03_usb_interface.md; the ROM's side is src/link_sc64.c).
//!
//! Packets to the console are USB_WRITE commands of type 'N': the first message's number, then the
//! messages. The cartridge drops one the console hasn't taken within a second and says so (DATA_FLUSHED),
//! so messages stay here until the console acknowledges them, and everything unacknowledged goes again
//! after a drop; the console skips what it already has. Packets from the console are DATA packets of
//! type 'N': the number of the next message it expects (the acknowledgement), then one message.
//! The console's IS-Viewer text (its log) comes as IS_VIEWER_64 packets.

use crate::console::Msg;
use crate::link::{Link, LinkError};
use serialport::{SerialPort, SerialPortType};
use std::collections::VecDeque;
use std::io::{Read, Write};
use std::time::{Duration, Instant};

const VID: u16 = 0x0403;
const PID: u16 = 0x6014;
const USB_TYPE: u8 = b'N';
/// Most messages in one packet to the console (src/link_sc64.c's RX_MAX).
const MAX_PER_PACKET: usize = 64;
/// Config option ROM_WRITE_ENABLE: lets the console write the cartridge's memory, which its IS-Viewer
/// log needs (the cartridge reads the text from there; sc64deployer turns both on together).
const CONFIG_ROM_WRITE_ENABLE: u32 = 1;
/// Config option ISV_ADDRESS: where the console's IS-Viewer buffer is, from the ROM's base (0: off).
const CONFIG_ISV_ADDRESS: u32 = 4;
const ISV_OFFSET: u32 = 0x03FF_0000;
const RESET_TIMEOUT: Duration = Duration::from_secs(1);
const RESPONSE_TIMEOUT: Duration = Duration::from_secs(2);
/// Tries at resetting the link and identifying the cartridge: the first sometimes gets no answer (the
/// first console-to-Ares game), and the next does.
const OPEN_ATTEMPTS: u32 = 3;

/// A packet from the cartridge.
#[derive(Debug, PartialEq)]
enum Packet {
    /// The response to a command (`CMP`, `RSP` in the docs), or its error (`ERR`).
    Response { id: u8, error: bool, data: Vec<u8> },
    /// Something the console or the cartridge sent on its own (`PKT`).
    Async { id: u8, data: Vec<u8> },
}

/// Takes the complete packets off the front of `buffer`.
fn parse_packets(buffer: &mut Vec<u8>) -> Result<Vec<Packet>, String> {
    let mut packets = vec![];
    let mut at = 0;
    while buffer.len() - at >= 8 {
        let length = u32::from_be_bytes(buffer[at + 4..at + 8].try_into().unwrap()) as usize;
        if buffer.len() - at < 8 + length {
            break;
        }
        let id = buffer[at + 3];
        let data = buffer[at + 8..at + 8 + length].to_vec();
        packets.push(match &buffer[at..at + 3] {
            b"CMP" | b"RSP" => Packet::Response { id, error: false, data },
            b"ERR" => Packet::Response { id, error: true, data },
            b"PKT" => Packet::Async { id, data },
            token => return Err(format!("unexpected packet {token:?} from the SummerCart64")),
        });
        at += 8 + length;
    }
    buffer.drain(..at);
    Ok(packets)
}

/// The SummerCart64's serial port, by its USB ids and name.
fn find() -> Result<String, String> {
    let ports = serialport::available_ports().map_err(|e| format!("Can't list serial ports: {e}"))?;
    let mut found: Vec<String> = ports
        .into_iter()
        .filter(|p| match &p.port_type {
            SerialPortType::UsbPort(usb) => {
                usb.vid == VID
                    && usb.pid == PID
                    && (usb.product.as_deref() == Some("SC64") || usb.serial_number.as_deref().is_some_and(|s| s.starts_with("SC64")))
            }
            _ => false,
        })
        .map(|p| p.port_name)
        .collect();
    // macOS lists each device twice; the call-out device (cu) doesn't wait for a carrier.
    found.sort_by_key(|name| !name.contains("/cu."));
    found.into_iter().next().ok_or_else(|| "No SummerCart64 found: is it plugged in, with the console on?".into())
}

pub struct Sc64 {
    port: Box<dyn SerialPort>,
    incoming: Vec<u8>,
    next_seq: u32,
    /// Sent to the console, not acknowledged yet.
    unacked: VecDeque<(u32, Msg)>,
    to_console: VecDeque<Msg>,
    resend: bool,
    /// The console's log, a line at a time: written here and, for its "net:" lines, returned by
    /// `console_lines`.
    isv: Option<Box<dyn Write + Send>>,
    isv_partial: Vec<u8>,
    net_lines: Vec<String>,
    round_trips: u32,
    round_trip_total: Duration,
    last_round_trip: Duration,
}

fn io(e: impl std::fmt::Display) -> String {
    format!("SummerCart64: {e}")
}

impl Sc64 {
    /// Opens the cartridge's port, resets the USB link, and turns IS-Viewer forwarding (with the ROM write
    /// it needs) on if there's a log for it, off if not.
    pub fn open(isv: Option<Box<dyn Write + Send>>) -> Result<Sc64, String> {
        let name = find()?;
        let port = serialport::new(&name, 115_200).timeout(Duration::from_millis(1)).open().map_err(|e| format!("Can't open {name}: {e}"))?;
        let mut sc64 = Sc64 {
            port,
            incoming: vec![],
            next_seq: 0,
            unacked: VecDeque::new(),
            to_console: VecDeque::new(),
            resend: false,
            isv,
            isv_partial: vec![],
            net_lines: vec![],
            round_trips: 0,
            round_trip_total: Duration::ZERO,
            last_round_trip: Duration::ZERO,
        };
        let mut attempt = 1;
        let id = loop {
            let answer = sc64.reset().and_then(|()| sc64.command(b'v', 0, 0, &[]));
            match answer {
                Ok(id) => break id,
                Err(_) if attempt < OPEN_ATTEMPTS => attempt += 1,
                Err(e) => return Err(e),
            }
        };
        if id != b"SCv2" {
            return Err(format!("{name} answers as {id:?}, not a SummerCart64 v2"));
        }
        let logging = sc64.isv.is_some();
        sc64.command(b'C', CONFIG_ROM_WRITE_ENABLE, u32::from(logging), &[])?;
        sc64.command(b'C', CONFIG_ISV_ADDRESS, if logging { ISV_OFFSET } else { 0 }, &[])?;
        Ok(sc64)
    }

    /// Resets the serial link (it can be out of step after an aborted transfer): DTR high until the
    /// cartridge raises DSR, clear the buffers, then DTR low until it drops DSR.
    fn reset(&mut self) -> Result<(), String> {
        for level in [true, false] {
            self.port.write_data_terminal_ready(level).map_err(io)?;
            let start = Instant::now();
            while self.port.read_data_set_ready().map_err(io)? != level {
                if start.elapsed() > RESET_TIMEOUT {
                    return Err("The SummerCart64 didn't answer the reset".into());
                }
                std::thread::sleep(Duration::from_millis(1));
            }
            if level {
                self.port.clear(serialport::ClearBuffer::All).map_err(io)?;
            }
        }
        Ok(())
    }

    fn write_command(&mut self, id: u8, arg0: u32, arg1: u32, data: &[u8]) -> Result<(), String> {
        let mut packet = Vec::with_capacity(12 + data.len());
        packet.extend_from_slice(b"CMD");
        packet.push(id);
        packet.extend_from_slice(&arg0.to_be_bytes());
        packet.extend_from_slice(&arg1.to_be_bytes());
        packet.extend_from_slice(data);
        self.port.write_all(&packet).map_err(io)?;
        self.port.flush().map_err(io)
    }

    /// Runs a command and waits for its response. Only used while opening: console messages that come
    /// in meanwhile are dropped, which is fine before the game, as the console repeats its hello.
    fn command(&mut self, id: u8, arg0: u32, arg1: u32, data: &[u8]) -> Result<Vec<u8>, String> {
        self.write_command(id, arg0, arg1, data)?;
        let start = Instant::now();
        loop {
            for packet in self.read_packets()? {
                match packet {
                    Packet::Response { id: r, error, data } if r == id => {
                        if error {
                            return Err(format!("SummerCart64 command {:?} failed", char::from(id)));
                        }
                        return Ok(data);
                    }
                    Packet::Response { .. } => {}
                    Packet::Async { id, data } => {
                        self.handle_async(id, &data);
                    }
                }
            }
            if start.elapsed() > RESPONSE_TIMEOUT {
                return Err(format!("The SummerCart64 didn't answer command {:?}", char::from(id)));
            }
        }
    }

    fn read_packets(&mut self) -> Result<Vec<Packet>, String> {
        let waiting = self.port.bytes_to_read().map_err(io)? as usize;
        let mut buf = vec![0u8; waiting.max(1)];
        match self.port.read(&mut buf) {
            Ok(n) => self.incoming.extend_from_slice(&buf[..n]),
            Err(e) if e.kind() == std::io::ErrorKind::TimedOut => {}
            Err(e) => return Err(io(e)),
        }
        parse_packets(&mut self.incoming)
    }

    /// An asynchronous packet; returns the console's messages in it.
    fn handle_async(&mut self, id: u8, data: &[u8]) -> Vec<Msg> {
        match id {
            b'U' if data.len() >= 4 && data[0] == USB_TYPE => {
                let payload = &data[4..];
                if payload.len() < 4 || !(payload.len() - 4).is_multiple_of(16) {
                    return vec![];
                }
                let ack = u32::from_be_bytes(payload[..4].try_into().unwrap());
                while self.unacked.front().is_some_and(|(seq, _)| (seq.wrapping_sub(ack) as i32) < 0) {
                    self.unacked.pop_front();
                }
                payload[4..].chunks(16).map(|m| m.try_into().unwrap()).collect()
            }
            b'G' => {
                self.resend = true; // a packet to the console was dropped
                vec![]
            }
            b'I' => {
                self.isv_text(data);
                vec![]
            }
            _ => vec![],
        }
    }

    fn isv_text(&mut self, text: &[u8]) {
        // The console pads its messages to whole words with NULs (src/isviewer.c).
        let text: Vec<u8> = text.iter().copied().filter(|&b| b != 0).collect();
        if let Some(log) = &mut self.isv {
            let _ = log.write_all(&text);
        }
        self.isv_partial.extend_from_slice(&text);
        while let Some(end) = self.isv_partial.iter().position(|&b| b == b'\n') {
            let line: Vec<u8> = self.isv_partial.drain(..=end).collect();
            let line = String::from_utf8_lossy(&line).trim_end().to_string();
            if line.starts_with("net:") {
                self.net_lines.push(line);
            }
        }
    }

    fn send_packet(&mut self, messages: &[(u32, Msg)]) -> Result<(), String> {
        let Some(&(first, _)) = messages.first() else { return Ok(()) };
        let mut data = first.to_be_bytes().to_vec();
        for (_, m) in messages {
            data.extend_from_slice(m);
        }
        self.write_command(b'U', u32::from(USB_TYPE), data.len() as u32, &data)
    }
}

impl Link for Sc64 {
    fn send(&mut self, message: Msg) {
        self.to_console.push_back(message);
    }

    fn exchange(&mut self) -> Result<Vec<Msg>, LinkError> {
        let start = Instant::now();
        if self.resend {
            self.resend = false;
            let all: Vec<(u32, Msg)> = self.unacked.iter().take(MAX_PER_PACKET).copied().collect();
            self.send_packet(&all).map_err(LinkError::Lost)?;
        }
        let count = self.to_console.len().min(MAX_PER_PACKET);
        if count > 0 {
            let new: Vec<(u32, Msg)> = self
                .to_console
                .drain(..count)
                .map(|m| {
                    let seq = self.next_seq;
                    self.next_seq = self.next_seq.wrapping_add(1);
                    (seq, m)
                })
                .collect();
            self.unacked.extend(new.iter().copied());
            self.send_packet(&new).map_err(LinkError::Lost)?;
        }
        let mut messages = vec![];
        for packet in self.read_packets().map_err(LinkError::Lost)? {
            if let Packet::Async { id, data } = packet {
                messages.extend(self.handle_async(id, &data));
            }
        }
        self.last_round_trip = start.elapsed();
        self.round_trips += 1;
        self.round_trip_total += self.last_round_trip;
        Ok(messages)
    }

    fn last_round_trip(&self) -> Duration {
        self.last_round_trip
    }

    fn average_round_trip(&self) -> Duration {
        self.round_trip_total / self.round_trips.max(1)
    }

    fn console_lines(&mut self) -> Vec<String> {
        std::mem::take(&mut self.net_lines)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn packet(token: &[u8; 3], id: u8, data: &[u8]) -> Vec<u8> {
        [&token[..], &[id], &(data.len() as u32).to_be_bytes(), data].concat()
    }

    #[test]
    fn packets_split_anywhere() {
        let stream = [packet(b"CMP", b'v', b"SCv2"), packet(b"PKT", b'I', b"sum 1\n"), packet(b"ERR", b'C', &[])].concat();
        // Fed a byte at a time, the same packets come out, each once complete.
        let mut buffer = vec![];
        let mut packets = vec![];
        for &b in &stream {
            buffer.push(b);
            packets.extend(parse_packets(&mut buffer).unwrap());
        }
        assert_eq!(packets, vec![
            Packet::Response { id: b'v', error: false, data: b"SCv2".to_vec() },
            Packet::Async { id: b'I', data: b"sum 1\n".to_vec() },
            Packet::Response { id: b'C', error: true, data: vec![] },
        ]);
        assert!(buffer.is_empty());
    }

    #[test]
    fn garbage_is_an_error() {
        let mut buffer = packet(b"XYZ", 0, &[]);
        assert!(parse_packets(&mut buffer).is_err());
    }
}
