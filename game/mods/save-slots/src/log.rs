//! The mod's lines in the game's log. Its sites run on the game's worker threads and its engine callbacks before it
//! starts, where no API reaches the log: they write the host's log directly, as Voice language's do.

use std::sync::Mutex;

/// A line of the mod's at info.
pub fn say(line: String) {
    host_sys::log::info(&line);
}

/// A line at debug: what a choice was made from (the records), for a run that asks for it.
pub fn debug(line: String) {
    host_sys::log::debug(&line);
}

/// A line said once a run (a warning that would repeat at every Save).
pub fn once(line: &'static str) {
    static SAID: Mutex<Vec<&'static str>> = Mutex::new(Vec::new());
    let mut said = SAID.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    if !said.contains(&line) {
        said.push(line);
        host_sys::log::warn(line);
    }
}
