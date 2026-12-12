//! The run's slots: whether the mod has them this run, and how many autosaves are kept.
//!
//! The game makes its caption manager as it boots, before any mod starts, and its size cannot change afterwards. So
//! the run is decided when the game makes it ([`Boot::read`], at `save.captionMgrSize`): on when the loader's scan loads
//! the mod in this run (`api::system::loads_at_start`), with the autosave setting as the options file holds it
//! (`api::settings::options::early_line`). It holds for the run; a change applies after a restart.
//!
//! On, the manager holds 50 slots a quest ([`crate::files`] names their folders): the available caption heaps limit
//! new manual saves. Autosaves follow the setting. Nothing shows until the player asks for a second manual save (Save as New):
//! with one, Save is the game's own. Off (the mod switched off in the Mods tab), the game is as it shipped.

use std::sync::atomic::{AtomicBool, AtomicI32, Ordering};

use crate::layout::{GAME_SLOTS, MAX_SLOTS};

/// The mod's id.
pub const ID: &str = "system/save-slots";
/// The autosaves kept (a slider, 1 to 40).
pub const AUTOSAVES: &str = "save_autosaves";
/// The game's autosaves.
pub const GAME_AUTOSAVES: i32 = 6;

/// The run as the caption manager was made.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Boot {
    /// Whether the mod has the slots this run.
    pub on: bool,
    /// The autosaves kept, 1 to 98.
    pub autosaves: i32,
}

impl Boot {
    /// The game's own.
    pub const GAME: Boot = Boot { on: false, autosaves: GAME_AUTOSAVES };

    /// The run's: on with the stored setting when the mod loads in it, the game's otherwise.
    #[must_use]
    pub fn read() -> Boot {
        if !slots_at_boot() {
            return Boot::GAME;
        }
        let autosaves = api::settings::options::early_line(AUTOSAVES)
            .and_then(|t| t.trim().parse::<i32>().ok())
            .unwrap_or(GAME_AUTOSAVES);
        Boot::on(autosaves)
    }

    /// On, with `autosaves` kept to 1..49.
    #[must_use]
    pub fn on(autosaves: i32) -> Boot {
        Boot { on: true, autosaves: autosaves.clamp(1, MAX_SLOTS - 1) }
    }

    /// The slots the caption manager holds: 50 a quest when on, its 6 otherwise.
    #[must_use]
    pub fn slots(self) -> i32 {
        if self.on { MAX_SLOTS } else { GAME_SLOTS }
    }
}

/// Whether the mod has the slots this run, as the loader's scan chose at the start: what the folder numbering and the
/// caption manager's size go by from the game's boot on (both read before any mod starts).
#[must_use]
pub fn slots_at_boot() -> bool {
    api::system::loads_at_start(ID)
}

/// Whether the run has the mod's slots (set as the caption manager is made).
static ON: AtomicBool = AtomicBool::new(false);
/// The run's autosaves.
static AUTOS: AtomicI32 = AtomicI32::new(GAME_AUTOSAVES);
/// The slots the caption manager was made for: 0 for the game's own allocation.
static MADE_FOR: AtomicI32 = AtomicI32::new(0);
/// Whether the mod runs (its save list: the prompts and the picks happen while the game runs, after the mods start).
static RUNNING: AtomicBool = AtomicBool::new(false);

/// Keeps the run the caption manager is made for: its slot count, 0 for the game's own.
pub fn made(b: Boot) -> i32 {
    let n = b.slots();
    let made_for = if b.on && n > GAME_SLOTS { n } else { 0 };
    AUTOS.store(b.autosaves, Ordering::Relaxed);
    MADE_FOR.store(made_for, Ordering::Relaxed);
    ON.store(b.on, Ordering::Release);
    made_for
}

/// Whether the run has the mod's slots: the choosers take over.
#[must_use]
pub fn on() -> bool {
    ON.load(Ordering::Acquire)
}

/// The slots the caption manager was made for, 0 for the game's own 6.
#[must_use]
pub fn made_for() -> i32 {
    MADE_FOR.load(Ordering::Relaxed)
}

/// The slots the choosers look over: the manager's.
#[must_use]
pub fn slot_count() -> i32 {
    match made_for() {
        0 => GAME_SLOTS,
        n => n,
    }
}

/// The autosaves kept.
#[must_use]
pub fn auto_limit() -> i32 {
    AUTOS.load(Ordering::Relaxed)
}

/// Whether Pause > Save opens the list (and Continue and Load show the saves alone): the mod runs and has the slots.
#[must_use]
pub fn list_on() -> bool {
    RUNNING.load(Ordering::Acquire) && on()
}

/// The mod running or not (its start, and its stop through the journal).
pub fn set_running(on: bool) {
    RUNNING.store(on, Ordering::Release);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn off_is_the_game_s_six_slots() {
        assert_eq!(Boot::GAME, Boot { on: false, autosaves: 6 });
        assert_eq!(Boot::GAME.slots(), 6);
    }

    #[test]
    fn on_is_fifty_slots_a_quest_and_the_autosaves_kept_to_1_to_49() {
        assert_eq!(Boot::on(9).slots(), 50);
        assert_eq!(Boot::on(9).autosaves, 9);
        assert_eq!(Boot::on(120).autosaves, 49);
        assert_eq!(Boot::on(-4).autosaves, 1);
    }

    #[test]
    fn a_run_keeps_its_manager_s_counts() {
        assert_eq!(made(Boot::on(9)), 50);
        assert!(on() && slot_count() == 50 && auto_limit() == 9);
        set_running(false);
        assert!(!list_on(), "no list while the mod does not run");
        set_running(true);
        assert!(list_on());
        assert_eq!(made(Boot::GAME), 0);
        assert!(!on() && slot_count() == 6 && !list_on(), "the game's: no list");
        set_running(false);
    }
}
