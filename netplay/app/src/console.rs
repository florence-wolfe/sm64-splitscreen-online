//! The console end of the link for a NET=1 build running in Ares: the mailbox in RAM
//! (src/link_ares.c in the ROM), read and written through Ares's debug server.
//!
//! Ares answers a debug request only at certain points in its emulation loop, so each `exchange` is
//! one batch: the messages waiting for the console (as far as its incoming ring has room) and the
//! counters this side owns, then reads of the counters and the next few outgoing messages. Large
//! reads slow the emulation down, hence the small window.

use crate::gdb::{Gdb, GdbError, Result, check_written, read_data, read_request, write_request};
use crate::link::{Link, LinkError};
use std::collections::VecDeque;
use std::time::{Duration, Instant};

pub type Msg = [u8; 16];

// src/link_ares.c
const MAILBOX: u32 = 0xA0270000;
const MAGIC: u32 = 0x4C4E4B31;
const SLOTS: u32 = 64;
const MSG: u32 = 16;
const COUNTERS: usize = 20; // magic, out_head, out_tail, in_head, in_tail
const OUT_TAIL: u32 = 8; // out_tail, then in_head: the two counters this side writes
const OUT: u32 = 0x20;
const IN: u32 = OUT + SLOTS * MSG;
const WINDOW: u32 = 8; // outgoing slots read per exchange

pub struct Console {
    gdb: Gdb,
    /// The console has reset the rings (link_init).
    ready: bool,
    out_tail: u32,
    in_head: u32,
    in_tail: u32,
    written_counters: (u32, u32),
    to_console: VecDeque<Msg>,
}

impl Console {
    /// Connects to Ares's debug server, retrying until `wait` has passed (Ares may still be
    /// starting) or `stopped`, and lets the emulation run.
    pub fn connect(port: u16, wait: Duration, stopped: &dyn Fn() -> bool) -> Result<Console> {
        let deadline = Instant::now() + wait;
        let mut gdb = loop {
            match Gdb::connect(port) {
                Ok(gdb) => break gdb,
                Err(e) if Instant::now() > deadline || stopped() => return Err(e),
                Err(_) => std::thread::sleep(Duration::from_millis(200)),
            }
        };
        gdb.resume()?;
        Ok(Console {
            gdb,
            ready: false,
            out_tail: 0,
            in_head: 0,
            in_tail: 0,
            written_counters: (0, 0),
            to_console: VecDeque::new(),
        })
    }

    /// One round trip with Ares. Returns the console's new outgoing messages.
    fn exchange_gdb(&mut self) -> Result<Vec<Msg>> {
        let mut writes: Vec<(u32, Vec<u8>)> = vec![];
        if self.ready {
            // Messages first, in at most two runs (the ring wraps), then the counters that publish them.
            let space = SLOTS - self.in_head.wrapping_sub(self.in_tail);
            let count = (space as usize).min(self.to_console.len());
            let batch: Vec<Msg> = self.to_console.drain(..count).collect();
            let mut i = 0;
            while i < batch.len() {
                let slot = (self.in_head + i as u32) % SLOTS;
                let run = (batch.len() - i).min((SLOTS - slot) as usize);
                writes.push((MAILBOX + IN + slot * MSG, batch[i..i + run].concat()));
                i += run;
            }
            self.in_head = self.in_head.wrapping_add(batch.len() as u32);
            let counters = (self.out_tail, self.in_head);
            if counters != self.written_counters {
                writes.push((MAILBOX + OUT_TAIL, [counters.0.to_be_bytes(), counters.1.to_be_bytes()].concat()));
                self.written_counters = counters;
            }
        }

        let first = self.out_tail % SLOTS;
        let run = WINDOW.min(SLOTS - first);
        let mut reads = vec![(MAILBOX, COUNTERS), (MAILBOX + OUT + first * MSG, (run * MSG) as usize)];
        if run < WINDOW {
            reads.push((MAILBOX + OUT, ((WINDOW - run) * MSG) as usize));
        }
        let requests: Vec<String> = writes
            .iter()
            .map(|(a, d)| write_request(*a, d))
            .chain(reads.iter().map(|(a, n)| read_request(*a, *n)))
            .collect();
        let replies = match self.gdb.batch(&requests) {
            // Before the console's first message, this is the halt at power-on that follows
            // attaching before it. There were no writes in this batch.
            Err(GdbError::Stopped(_)) if !self.ready => {
                self.gdb.resume()?;
                return Ok(vec![]);
            }
            result => result?,
        };
        for ((address, data), reply) in writes.iter().zip(&replies) {
            check_written(reply, *address, data.len())?;
        }
        let mut data = vec![];
        for ((address, len), reply) in reads.iter().zip(&replies[writes.len()..]) {
            data.push(read_data(reply, *address, *len)?);
        }

        let word = |i: usize| u32::from_be_bytes(data[0][4 * i..4 * i + 4].try_into().unwrap());
        if word(0) != MAGIC {
            return Ok(vec![]);
        }
        self.ready = true;
        let out_head = word(1);
        self.in_tail = word(4);
        // The counters were read before the slots, and the console writes a slot before the head
        // that publishes it, so every slot below out_head is in the window.
        let count = out_head.wrapping_sub(self.out_tail);
        if count > SLOTS {
            return Err(GdbError::Protocol(format!("console out ring head {out_head} tail {}", self.out_tail)));
        }
        let count = count.min(WINDOW) as usize;
        let window = data[1..].concat();
        self.out_tail = self.out_tail.wrapping_add(count as u32);
        Ok((0..count).map(|i| window[i * 16..(i + 1) * 16].try_into().unwrap()).collect())
    }
}

impl Link for Console {
    fn send(&mut self, message: Msg) {
        self.to_console.push_back(message);
    }

    fn exchange(&mut self) -> std::result::Result<Vec<Msg>, LinkError> {
        self.exchange_gdb().map_err(LinkError::from)
    }

    fn last_round_trip(&self) -> Duration {
        self.gdb.last_round_trip
    }

    fn average_round_trip(&self) -> Duration {
        self.gdb.round_trip_total / self.gdb.round_trips.max(1)
    }
}
