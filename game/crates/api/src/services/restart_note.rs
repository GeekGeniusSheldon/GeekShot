//! The note that a change to the game's files may need a restart to show: a rebuild of the RomFS layers while the game
//! runs (hot reload, `Loader`'s rebuild) that changes a file the game opened since it started
//! (`content::layers::Layers::opened`) sets it ([`RestartNote::changed`]), and it stays until the next start. What the
//! game loaded keeps its bytes until it loads them again, and it keeps files across maps, so only a restart is sure to
//! show all of a change. The map is not entered again for it: arriving can start a story event (Longshot #3148).

use std::sync::atomic::{AtomicBool, Ordering};

/// The note: the game has one ([`RESTART_NOTE`]); tests make their own.
#[derive(Debug, Default)]
pub struct RestartNote {
    due: AtomicBool,
}

/// The game's note.
pub static RESTART_NOTE: RestartNote = RestartNote::new();

impl RestartNote {
    /// Nothing noted.
    #[must_use]
    pub const fn new() -> RestartNote {
        RestartNote { due: AtomicBool::new(false) }
    }

    /// A rebuild changed `paths` paths the game had opened (`rel` the first): noted, and said in the log.
    pub fn changed(&self, paths: u32, rel: &str) {
        if paths == 0 {
            return;
        }
        self.due.store(true, Ordering::Relaxed);
        let was = if paths == 1 { " was" } else { "s were" };
        let more = if paths > 1 { " and more" } else { "" };
        host_sys::log::info(&format!(
            "mods: {paths} changed path{was} loaded by the game ({rel}{more}): parts of this change may need a restart \
             to show"
        ));
    }

    /// Something other than a file needs a restart to show all of it (`why`, said in the log): noted.
    pub fn needed(&self, why: &str) {
        self.due.store(true, Ordering::Relaxed);
        host_sys::log::info(&format!("mods: {why}: parts of this change may need a restart to show"));
    }

    /// Whether a change may need a restart to show. Any thread.
    #[must_use]
    pub fn due(&self) -> bool {
        self.due.load(Ordering::Relaxed)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_change_to_a_loaded_path_is_noted_until_the_next_start() {
        let note = RestartNote::new();
        note.changed(0, "");
        assert!(!note.due());
        note.changed(2, "Model/Made_Up.bfres.zs");
        assert!(note.due());
        note.changed(0, "");
        assert!(note.due(), "stays");
        let other = RestartNote::new();
        other.needed("a map mod started");
        assert!(other.due());
    }
}
