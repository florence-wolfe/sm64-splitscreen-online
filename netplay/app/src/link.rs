//! The link between this app and its console: Ares's debug server (console.rs) or a SummerCart64's
//! USB (sc64.rs). Either way, 16-byte messages in order (src/link.h in the ROM).

use crate::console::Msg;
use crate::gdb::GdbError;
use std::fmt;
use std::time::Duration;

pub enum LinkError {
    /// The console was reset or powered off: the game can't go on.
    Reset(String),
    Lost(String),
}

impl fmt::Display for LinkError {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        match self {
            LinkError::Reset(e) | LinkError::Lost(e) => write!(f, "{e}"),
        }
    }
}

impl From<GdbError> for LinkError {
    fn from(e: GdbError) -> LinkError {
        match e {
            GdbError::Stopped(_) => LinkError::Reset(e.to_string()),
            e => LinkError::Lost(e.to_string()),
        }
    }
}

pub trait Link {
    /// Queues a message for the console; it goes out in a later exchange.
    fn send(&mut self, message: Msg);
    /// One round with the console: sends what's queued, returns the console's new messages.
    fn exchange(&mut self) -> Result<Vec<Msg>, LinkError>;
    /// How long the last exchange took.
    fn last_round_trip(&self) -> Duration;
    fn average_round_trip(&self) -> Duration;
    /// The console's "net:" log lines since the last call, where the app sees its log (SummerCart64).
    fn console_lines(&mut self) -> Vec<String> {
        vec![]
    }
}
