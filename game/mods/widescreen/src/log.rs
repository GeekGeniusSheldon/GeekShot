//! The mod's log lines, kept from any thread until its frame writes them (`game_core::log_lines`).

use game_core::log_lines::LogLines;

static LINES: LogLines = LogLines::new("wide ui");

/// A line for the log.
pub fn say(line: String) {
    LINES.say(line);
}

/// The lines kept, oldest first, and none kept after.
pub fn take() -> Vec<String> {
    LINES.take()
}
