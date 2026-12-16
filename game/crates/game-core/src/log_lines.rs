//! A system mod's log lines, kept from any thread until they are written.
//!
//! A site handler (and the host's reads and present) runs on a thread with no API to log through: the lines wait here,
//! at most [`LOG_KEPT`] (the oldest dropped first, counted), until the mod's frame takes them ([`LogLines::take`]) and
//! writes them through its API's log (`ModApi::log`, under the mod's id).

use std::collections::VecDeque;
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, Ordering};

use crate::lock;

/// The most lines kept.
pub const LOG_KEPT: usize = 64;

struct Kept {
    lines: VecDeque<String>,
    dropped: usize,
}

/// One mod's lines.
pub struct LogLines {
    /// What the line that counts the dropped ones starts with.
    name: &'static str,
    kept: Mutex<Kept>,
    /// Whether a line waits: a frame's [`LogLines::take`] with none takes no lock and makes nothing.
    waiting: AtomicBool,
}

impl LogLines {
    /// None yet; `name` starts the line that counts the dropped ones.
    #[must_use]
    pub const fn new(name: &'static str) -> Self {
        Self { name, kept: Mutex::new(Kept { lines: VecDeque::new(), dropped: 0 }), waiting: AtomicBool::new(false) }
    }

    /// A line for the log.
    pub fn say(&self, line: String) {
        let mut k = lock(&self.kept);
        if k.lines.len() == LOG_KEPT {
            k.lines.pop_front();
            k.dropped += 1;
        }
        k.lines.push_back(line);
        self.waiting.store(true, Ordering::Release);
    }

    /// The lines kept, oldest first (a line saying how many were dropped before them, when some were), and none kept
    /// after.
    pub fn take(&self) -> Vec<String> {
        if !self.waiting.swap(false, Ordering::Acquire) {
            return Vec::new();
        }
        let mut k = lock(&self.kept);
        let mut out = Vec::with_capacity(k.lines.len() + 1);
        if k.dropped > 0 {
            out.push(format!("{}: {} log lines dropped", self.name, k.dropped));
            k.dropped = 0;
        }
        out.extend(k.lines.drain(..));
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_oldest_lines_go_first_and_are_counted() {
        let log = LogLines::new("wide ui");
        for i in 0..LOG_KEPT + 2 {
            log.say(format!("{i}"));
        }
        let got = log.take();
        assert_eq!(got[0], "wide ui: 2 log lines dropped");
        assert_eq!(got[1], "2");
        assert_eq!(got.len(), LOG_KEPT + 1);
        assert!(log.take().is_empty());
        assert_eq!(log.take().capacity(), 0, "a frame with no line makes nothing");
    }
}
