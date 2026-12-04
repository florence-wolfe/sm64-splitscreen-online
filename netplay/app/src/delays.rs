//! Both players' input delays during a game, which player 1's app keeps (session.rs). They start from
//! the ping, then follow what the consoles measure: every second each console reports how early the
//! other player's inputs arrived there, and which of its passes ran long (NET_LEAD, src/net.c).
//!
//! How early one player's inputs arrive depends on how the two consoles' passes line up as well as on
//! the network: a console that runs ahead of the other gets the other's inputs later, and its own reach
//! the other earlier, by the same amount. Left alone, the faster of two consoles runs ahead until it
//! waits for the other's input every pass, where it hitches whenever a pass has no time to spare, and a
//! longer delay for the other player only lets it run further ahead. So:
//! - The delays follow the sum of both players' leads, which doesn't depend on how the passes line up:
//!   what the round trip leaves of the two delays together. They go up a pass when there's too little
//!   and a console hitched waiting for an input (not when a console ran long on its own: no delay helps
//!   the other console wait for a slow one), the lower delay first; and come down by every pass there
//!   has been to spare for a while, the higher first.
//! - When one player's inputs have more than a pass to spare beyond the other's (more than a video frame
//!   once a console hitched), their console is ahead: it holds a pass back a frame (NET_HOLD), which
//!   moves a frame's lead from them to the other player.

use crate::console::Msg;
use crate::session::{MAX_DELAY, PASS};
use std::collections::VecDeque;

pub const NET_LEAD: u8 = 7; // src/link.h
const CPU_COUNT_HZ: f64 = 46_875_000.0; // src/cpu.h
/// A video frame: what a hold moves.
const FRAME: f64 = PASS / 2.0;
/// What each player's inputs should have to spare, for the network's jitter.
const MARGIN: f64 = 0.004;
/// What the two players' inputs need to spare between them: each a margin, and a frame, since lining
/// the consoles up a frame at a time leaves them up to a frame apart.
const NEEDED: f64 = FRAME + 2.0 * MARGIN;
/// Seconds of a pass to spare before the delays come down.
const SPARE_FOR: u32 = 5;
/// Seconds after the one a change came from whose reports may still show the delays or the consoles'
/// passes from before it: the change goes to a console, and its effect comes back in the reports.
const SETTLE: u32 = 1;
/// Seconds after a raise before the delays may come down again; when the raise undid a lowering from
/// the last RECENT seconds, twice the last wait (up to LONGEST_WAIT).
const WAIT: u32 = 10;
const RECENT: u32 = 30;
const LONGEST_WAIT: u32 = 300;

/// A console's NET_LEAD: a second of the game, measured on that console.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Report {
    /// The player whose console sent it: it's about the other player's inputs, and its own passes.
    pub from: usize,
    /// Which second of the game it covers.
    pub second: u32,
    /// The passes measured; none while only one player plays (a HORSE run).
    pub passes: u32,
    /// The least time the other player's input arrived before it was needed, in seconds; negative when
    /// the console waited for it.
    pub least_lead: f64,
    /// Passes that ran long because they waited for the other player's input: hitches.
    pub hitches: u32,
    /// Passes that ran long without waiting: the console's own load.
    pub long_passes: u32,
}

impl Report {
    pub fn decode(m: &Msg) -> Option<Report> {
        (m[0] == NET_LEAD && m[1] <= 1).then(|| Report {
            from: usize::from(m[1]),
            passes: u32::from(u16::from_be_bytes([m[2], m[3]])),
            hitches: u32::from(m[4]),
            long_passes: u32::from(m[5]),
            second: u32::from_be_bytes(m[8..12].try_into().unwrap()),
            least_lead: f64::from(i32::from_be_bytes(m[12..16].try_into().unwrap())) / CPU_COUNT_HZ,
        })
    }
}

/// What to tell the consoles.
#[derive(Debug, PartialEq)]
pub enum Action {
    /// A player's delay changed.
    Delay { player: usize, delay: u32, why: Why },
    /// A player's console is to hold a pass back a frame: their inputs had this much more to spare
    /// than the other player's (seconds).
    Hold { player: usize, ahead: f64 },
}

#[derive(Debug, PartialEq)]
pub enum Why {
    /// The round trip left at least this long (seconds) to spare beyond what's needed, for SPARE_FOR
    /// seconds.
    Spare(f64),
    /// Consoles hitched this many times in a second, waiting for an input.
    Hitches(u32),
}

pub struct Delays {
    delay: [u32; 2],
    /// Each console's reports waiting for the other's on the same second.
    waiting: [VecDeque<Report>; 2],
    /// Seconds in a row with a pass to spare, and the least spare among them.
    spare_for: u32,
    least_spare: f64,
    /// Reports from before this second may show how things were before the last change.
    settled_from: u32,
    /// No lowering before this second.
    lower_from: u32,
    wait: u32,
    lowered_at: Option<u32>,
}

impl Delays {
    pub fn new(delay: u32) -> Delays {
        Delays {
            delay: [delay; 2],
            waiting: Default::default(),
            spare_for: 0,
            least_spare: 0.0,
            settled_from: 0,
            lower_from: 0,
            wait: 0,
            lowered_at: None,
        }
    }

    /// Takes a console's report; returns what to tell the consoles, once the other console's report on
    /// the same second is in too.
    pub fn report(&mut self, report: Report) -> Vec<Action> {
        self.waiting[report.from].push_back(report);
        let mut actions = vec![];
        while let (Some(&a), Some(&b)) = (self.waiting[0].front(), self.waiting[1].front()) {
            // Each console reports every second in order, so one the other skipped has no partner.
            if a.second != b.second {
                self.waiting[usize::from(a.second > b.second)].pop_front();
                continue;
            }
            self.waiting[0].pop_front();
            self.waiting[1].pop_front();
            actions.extend(self.judge(&[a, b]));
        }
        actions
    }

    /// One second, from both consoles' reports (player 1's console's first).
    fn judge(&mut self, reports: &[Report; 2]) -> Vec<Action> {
        let second = reports[0].second;
        if second < self.settled_from || reports.iter().any(|r| r.passes == 0) {
            return vec![];
        }
        // Each player's inputs were measured on the other's console.
        let lead = [reports[1].least_lead, reports[0].least_lead];
        let spare = lead[0] + lead[1] - NEEDED;
        // A console hitched waiting for a player's input, and that player's console didn't run long.
        let hitches: u32 = (0..2).filter(|&p| reports[p].long_passes == 0).map(|p| reports[1 - p].hitches).sum();
        if spare >= PASS {
            self.least_spare = if self.spare_for == 0 { spare } else { self.least_spare.min(spare) };
            self.spare_for += 1;
        } else {
            self.spare_for = 0;
        }

        if hitches > 0 && spare < 0.0 && self.delay.iter().any(|&d| d < MAX_DELAY) {
            // The lower delay, or the player whose inputs were later, or player 1.
            let player = (0..2)
                .min_by(|&p, &q| self.delay[p].cmp(&self.delay[q]).then(lead[p].total_cmp(&lead[q])).then(p.cmp(&q)))
                .unwrap();
            let player = if self.delay[player] < MAX_DELAY { player } else { 1 - player };
            self.delay[player] += 1;
            self.spare_for = 0;
            self.settled_from = second + SETTLE + 1;
            self.wait = match self.lowered_at {
                Some(at) if second - at <= RECENT => (self.wait.max(WAIT) * 2).min(LONGEST_WAIT),
                _ => WAIT,
            };
            self.lower_from = second + self.wait;
            return vec![Action::Delay { player, delay: self.delay[player], why: Why::Hitches(hitches) }];
        }

        // A hold moves two frames between the players' leads (one off one, one onto the other), so it
        // evens them out when one has more than a frame over the other. A console that hitched waiting
        // needs that; otherwise only more than a pass over, which a hold can't overshoot, so that the
        // network's jitter in the leads doesn't hold one console back and then the other.
        let ahead = if lead[0] > lead[1] { 0 } else { 1 };
        let over = if hitches > 0 { FRAME + MARGIN } else { PASS };
        if lead[ahead] - lead[1 - ahead] > over {
            self.settled_from = second + SETTLE + 1;
            return vec![Action::Hold { player: ahead, ahead: lead[ahead] - lead[1 - ahead] }];
        }

        if self.spare_for < SPARE_FOR || second < self.lower_from || self.delay == [0, 0] {
            return vec![];
        }
        let mut passes = (self.least_spare / PASS).floor() as u32;
        let before = self.delay;
        while passes > 0 && self.delay != [0, 0] {
            // The higher delay, or the player whose inputs were earlier, or player 1.
            let player = (0..2)
                .max_by(|&p, &q| self.delay[p].cmp(&self.delay[q]).then(lead[p].total_cmp(&lead[q])).then(q.cmp(&p)))
                .unwrap();
            self.delay[player] -= 1;
            passes -= 1;
        }
        let why = self.least_spare;
        self.spare_for = 0;
        self.settled_from = second + SETTLE + 1;
        self.lowered_at = Some(second);
        (0..2)
            .filter(|&p| self.delay[p] != before[p])
            .map(|p| Action::Delay { player: p, delay: self.delay[p], why: Why::Spare(why) })
            .collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const MS: f64 = 0.001;

    fn report(from: usize, second: u32, least_lead: f64, hitches: u32, long_passes: u32) -> Report {
        Report { from, second, passes: 30, least_lead, hitches, long_passes }
    }

    /// Both consoles' reports on `second`: player 1's inputs arrived `lead_1` early at player 2's
    /// console, and player 2's `lead_2` at player 1's.
    fn second(delays: &mut Delays, second: u32, lead_1: f64, lead_2: f64) -> Vec<Action> {
        let mut actions = delays.report(report(0, second, lead_2, 0, 0));
        actions.extend(delays.report(report(1, second, lead_1, 0, 0)));
        actions
    }

    /// The holds: whose console, and how far ahead, in whole milliseconds.
    fn holds(actions: &[Action]) -> Vec<(usize, f64)> {
        actions
            .iter()
            .filter_map(|a| match a {
                Action::Hold { player, ahead } => Some((*player, (ahead / MS).round())),
                Action::Delay { .. } => None,
            })
            .collect()
    }

    fn delays(actions: &[Action]) -> Vec<(usize, u32)> {
        actions
            .iter()
            .filter_map(|a| match a {
                Action::Delay { player, delay, .. } => Some((*player, *delay)),
                Action::Hold { .. } => None,
            })
            .collect()
    }

    #[test]
    fn decodes_what_the_console_sends() {
        // src/net.c's report_lead: player 2's console, second 7, 29 passes, 1 hitch, 2 long passes,
        // inputs at least 0.5 ms late (23437 CPU counts).
        let mut m = [0u8; 16];
        m[..6].copy_from_slice(&[NET_LEAD, 1, 0, 29, 1, 2]);
        m[8..12].copy_from_slice(&7u32.to_be_bytes());
        m[12..].copy_from_slice(&(-23437i32).to_be_bytes());
        let r = Report::decode(&m).unwrap();
        assert_eq!((r.from, r.second, r.passes, r.hitches, r.long_passes), (1, 7, 29, 1, 2));
        assert!((r.least_lead + 0.5 * MS).abs() < 0.001 * MS);
    }

    #[test]
    fn come_down_a_pass_once_the_round_trip_has_had_one_to_spare() {
        let mut d = Delays::new(2);
        // 40 ms each: 80 ms between them, 55 ms beyond what's needed.
        for s in 0..SPARE_FOR - 1 {
            assert_eq!(second(&mut d, s, 40.0 * MS, 40.0 * MS), vec![]);
        }
        let actions = second(&mut d, SPARE_FOR - 1, 40.0 * MS, 40.0 * MS);
        assert_eq!(delays(&actions), vec![(0, 1)]);
        assert!(matches!(actions[0], Action::Delay { why: Why::Spare(s), .. } if (s - (80.0 * MS - NEEDED)).abs() < 1e-9));
    }

    #[test]
    fn come_down_by_every_pass_to_spare_the_higher_first() {
        let mut d = Delays::new(3);
        let mut actions = vec![];
        // 200 ms between them: five passes beyond what's needed, of the six there are.
        for s in 0..SPARE_FOR {
            actions.extend(second(&mut d, s, 100.0 * MS, 100.0 * MS));
        }
        assert_eq!(delays(&actions), vec![(0, 0), (1, 1)]);
    }

    #[test]
    fn a_second_short_of_spare_starts_over() {
        let mut d = Delays::new(2);
        for s in 0..SPARE_FOR - 1 {
            second(&mut d, s, 40.0 * MS, 40.0 * MS);
        }
        assert_eq!(second(&mut d, SPARE_FOR - 1, 20.0 * MS, 20.0 * MS), vec![]);
        for s in SPARE_FOR..2 * SPARE_FOR - 1 {
            assert_eq!(second(&mut d, s, 40.0 * MS, 40.0 * MS), vec![]);
        }
        assert_eq!(delays(&second(&mut d, 2 * SPARE_FOR - 1, 40.0 * MS, 40.0 * MS)), vec![(0, 1)]);
    }

    #[test]
    fn the_console_ahead_holds_back() {
        let mut d = Delays::new(2);
        // Player 1's inputs arrive 60 ms early, player 2's 5 ms: player 1's console is ahead.
        let actions = second(&mut d, 3, 60.0 * MS, 5.0 * MS);
        assert_eq!((holds(&actions), actions.len()), (vec![(0, 55.0)], 1));
        // The next second may be from before the hold.
        assert_eq!(second(&mut d, 4, 60.0 * MS, 5.0 * MS), vec![]);
        // Within a pass of each other, and no hitches: nothing to do.
        assert_eq!(second(&mut d, 5, 50.0 * MS, 25.0 * MS), vec![]);
        assert_eq!(holds(&second(&mut d, 6, 5.0 * MS, 60.0 * MS)), vec![(1, 55.0)]);
    }

    #[test]
    fn after_a_hitch_holds_back_from_a_frame_over() {
        let mut d = Delays::new(2);
        // Player 2's inputs have 29 ms more to spare than player 1's: under a pass, so no hold while
        // nothing hitches...
        assert_eq!(second(&mut d, 3, 2.0 * MS, 31.0 * MS), vec![]);
        // ...but once player 2's console, which is ahead, hitches waiting for player 1's input, it
        // holds back.
        d.report(report(0, 4, 27.0 * MS, 0, 0));
        assert_eq!(holds(&d.report(report(1, 4, -2.0 * MS, 1, 0))), vec![(1, 29.0)]);
    }

    #[test]
    fn a_hitch_with_room_between_the_players_is_a_hold_not_a_raise() {
        let mut d = Delays::new(2);
        // Player 1's console waited for player 2's input, but player 1's inputs arrived 80 ms early:
        // player 1's console is too far ahead, which a longer delay for player 2 wouldn't fix.
        d.report(report(0, 3, -10.0 * MS, 2, 0));
        let actions = d.report(report(1, 3, 80.0 * MS, 0, 0));
        assert_eq!((holds(&actions), actions.len()), (vec![(0, 90.0)], 1));
    }

    #[test]
    fn go_up_on_hitches_without_room_the_lower_first() {
        let mut d = Delays::new(1);
        // Player 2's console waited for player 1's input, and there's no room between them.
        d.report(report(0, 3, 10.0 * MS, 0, 0));
        let actions = d.report(report(1, 3, -5.0 * MS, 2, 0));
        assert_eq!(actions, vec![Action::Delay { player: 0, delay: 2, why: Why::Hitches(2) }]);
        // Then player 2's, now the lower.
        d.report(report(0, SETTLE + 4, -5.0 * MS, 1, 0));
        assert_eq!(delays(&d.report(report(1, SETTLE + 4, 10.0 * MS, 0, 0))), vec![(1, 2)]);
    }

    #[test]
    fn not_for_a_console_that_ran_long_on_its_own() {
        let mut d = Delays::new(1);
        // Player 2's console waited for player 1's input, but player 1's console ran long itself.
        d.report(report(0, 3, 10.0 * MS, 0, 4));
        assert_eq!(d.report(report(1, 3, -5.0 * MS, 2, 0)), vec![]);
    }

    #[test]
    fn waits_for_both_consoles_and_drops_a_second_only_one_reported() {
        let mut d = Delays::new(1);
        assert_eq!(d.report(report(1, 0, -5.0 * MS, 2, 0)), vec![]);
        // Player 1's console never reported second 0; its second 1 pairs with player 2's.
        assert_eq!(d.report(report(0, 1, 10.0 * MS, 0, 0)), vec![]);
        assert_eq!(delays(&d.report(report(1, 1, -5.0 * MS, 1, 0))), vec![(0, 2)]);
    }

    #[test]
    fn seconds_without_lockstep_passes_count_for_nothing() {
        let mut d = Delays::new(2);
        let mut actions = vec![];
        for s in 0..2 * SPARE_FOR {
            if s % 2 == 0 {
                actions.extend(second(&mut d, s, 40.0 * MS, 40.0 * MS));
            } else {
                // A HORSE run: nothing measured, even a hitch.
                d.report(Report { passes: 0, ..report(0, s, -50.0 * MS, 3, 0) });
                actions.extend(d.report(Report { passes: 0, ..report(1, s, 0.0, 0, 0) }));
            }
        }
        assert_eq!(delays(&actions), vec![(0, 1)]);
    }

    #[test]
    fn a_raise_waits_before_lowering_longer_each_time_a_lowering_fails() {
        let mut d = Delays::new(2);
        let mut log = vec![];
        let mut s = 0;
        let mut run = |d: &mut Delays, lead: f64, hitches: u32| {
            d.report(report(0, s, lead, hitches, 0));
            log.extend(delays(&d.report(report(1, s, lead, 0, 0))).into_iter().map(|(_, delay)| (s, delay)));
            s += 1;
        };
        // Spare until lowered at second 4; hitches without room as soon as they count (second 6):
        // raised, then twice the usual wait, 20 s; then spare again.
        for _ in 0..6 {
            run(&mut d, 40.0 * MS, 0);
        }
        run(&mut d, 5.0 * MS, 1);
        for _ in 0..22 {
            run(&mut d, 40.0 * MS, 0);
        }
        assert_eq!(log, vec![(4, 1), (6, 2), (26, 1)]);
    }
}
