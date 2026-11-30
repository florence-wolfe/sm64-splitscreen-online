//! The app's UDP socket, with simulated latency, jitter and loss for tests.

use std::cmp::Reverse;
use std::collections::BinaryHeap;
use std::io;
use std::net::{SocketAddr, SocketAddrV4, UdpSocket};
use std::time::{Duration, Instant};

/// Test-only network conditions, applied to every packet this app sends.
#[derive(Clone, Copy, Default)]
pub struct Simulation {
    pub latency: Duration,
    pub jitter: Duration,
    pub loss: f64,
    pub seed: u64,
}

/// A packet held back by the simulated latency: when to send it, a tiebreak, where, and what.
type Delayed = Reverse<(Instant, u64, SocketAddrV4, Vec<u8>)>;

pub struct Net {
    socket: UdpSocket,
    sim: Simulation,
    rng: Rng,
    delayed: BinaryHeap<Delayed>,
    counter: u64,
}

impl Net {
    pub fn bind(port: u16, sim: Simulation) -> io::Result<Net> {
        let socket = UdpSocket::bind(("0.0.0.0", port))?;
        Ok(Net { socket, sim, rng: Rng(sim.seed | 1), delayed: BinaryHeap::new(), counter: 0 })
    }

    pub fn send_to(&mut self, data: Vec<u8>, to: SocketAddrV4) {
        if self.sim.loss > 0.0 && self.rng.unit() < self.sim.loss {
            return;
        }
        if self.sim.latency.is_zero() && self.sim.jitter.is_zero() {
            self.send_now(&data, to);
            return;
        }
        let due = Instant::now() + self.sim.latency + self.sim.jitter.mul_f64(self.rng.unit());
        self.counter += 1;
        self.delayed.push(Reverse((due, self.counter, to, data)));
    }

    /// Unreachable for now is fine: the next packet tries again.
    pub fn send_now(&self, data: &[u8], to: SocketAddrV4) {
        let _ = self.socket.send_to(data, to);
    }

    fn flush(&mut self) {
        let now = Instant::now();
        while self.delayed.peek().is_some_and(|Reverse((due, ..))| *due <= now) {
            let Reverse((_, _, to, data)) = self.delayed.pop().unwrap();
            self.send_now(&data, to);
        }
    }

    /// The packets that arrive within `timeout`; returns at the first arrivals.
    pub fn receive(&mut self, timeout: Duration) -> Vec<(Vec<u8>, SocketAddrV4)> {
        let mut timeout = timeout;
        if let Some(Reverse((due, ..))) = self.delayed.peek() {
            timeout = timeout.min(due.saturating_duration_since(Instant::now()));
        }
        let mut packets = vec![];
        let mut buf = [0u8; 2048];
        // A zero read timeout is an error; a microsecond is close enough to polling.
        let _ = self.socket.set_read_timeout(Some(timeout.max(Duration::from_micros(1))));
        let mut wait = true;
        loop {
            match self.socket.recv_from(&mut buf) {
                Ok((len, SocketAddr::V4(from))) => packets.push((buf[..len].to_vec(), from)),
                Ok(_) => {} // IPv6: not ours
                // Windows reports an earlier send's ICMP error here.
                Err(e) if e.kind() == io::ErrorKind::ConnectionReset => {}
                Err(_) => break, // timed out, or nothing more waiting
            }
            if wait {
                wait = false;
                let _ = self.socket.set_nonblocking(true);
            }
        }
        if !wait {
            let _ = self.socket.set_nonblocking(false);
        }
        self.flush();
        packets
    }
}

/// xorshift64*: enough for simulated loss and jitter.
struct Rng(u64);

impl Rng {
    fn unit(&mut self) -> f64 {
        self.0 ^= self.0 >> 12;
        self.0 ^= self.0 << 25;
        self.0 ^= self.0 >> 27;
        (self.0.wrapping_mul(0x2545F4914F6CDD1D) >> 11) as f64 / (1u64 << 53) as f64
    }
}
