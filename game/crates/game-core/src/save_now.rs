//! The power menu's Save: the save manager asked for an autosave (`saves.request`, with [`REASON`]), then watched
//! until the host has committed a save the game began after the request ([`host_sys::files::save_progress`]). Asked
//! from any thread; made on the main thread at the frame's end ([`step`]). Only such a save counts: what follows it
//! (Quit, Restart) must never lose progress.

use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Mutex, MutexGuard, PoisonError};

use host_sys::files::SaveProgress;

use crate::call::{self, Caller};
use crate::locations::Location;
use crate::mem;

/// How long a save may take to be committed before it counts as not made.
pub const WAIT_NS: i64 = 10_000_000_000;

/// The request's reason. The save manager holds every other one back while its timer runs (shortly after a load or a
/// save); this one is the player's own, so it is not.
const REASON: u64 = 0;
/// The component of the holder the save manager is (`saves.managerOf`).
const MANAGER: u64 = 12;

/// Where the save under way is.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
enum At {
    /// None asked for yet.
    #[default]
    Idle,
    /// Asked for, the game not yet told.
    Asked,
    /// The game told; `before` the latest save it had begun until then.
    Waiting { before: u32, until: i64 },
    /// Committed.
    Saved,
    /// Not made.
    Failed,
}

#[derive(Debug, Default)]
struct Save {
    /// Which request is the latest, counted from 1.
    run: u32,
    at: At,
    /// The latest request came while an earlier one's save was being made: it is made after that one.
    again: bool,
}

impl Save {
    fn busy(&self) -> bool {
        matches!(self.at, At::Asked | At::Waiting { .. })
    }

    /// A save asked for: always a new one, of the game as it is now or later.
    fn ask(&mut self) {
        self.run = self.run.wrapping_add(1);
        if matches!(self.at, At::Waiting { .. }) {
            self.again = true;
        } else {
            self.at = At::Asked;
        }
    }

    /// A frame: `can` whether the game is one to save now, `saves` the host's saves so far, `request` the game's own
    /// (false: not made).
    fn step(&mut self, now: i64, saves: SaveProgress, can: impl FnOnce() -> bool, request: impl FnOnce() -> bool) {
        let over = match self.at {
            At::Asked => {
                if can() && request() {
                    self.at = At::Waiting { before: saves.begun, until: now.saturating_add(WAIT_NS) };
                    return;
                }
                At::Failed
            }
            At::Waiting { before, until } if saves.done > before && saves.done_ns <= until => At::Saved,
            At::Waiting { until, .. } if now >= until => At::Failed,
            _ => return,
        };
        self.at = if std::mem::take(&mut self.again) { At::Asked } else { over };
    }

    fn state(&self) -> u8 {
        match self.at {
            At::Idle => 0,
            At::Asked | At::Waiting { .. } => 1,
            At::Saved => 2,
            At::Failed => 3,
        }
    }
}

/// The state's names, by [`Save::state`].
const STATES: [&str; 4] = ["", "saving", "saved", "failed"];

static SAVE: Mutex<Save> = Mutex::new(Save { run: 0, at: At::Idle, again: false });
/// [`status`] without the lock, read every frame: the run, then the state in the low byte.
static STATUS: AtomicU64 = AtomicU64::new(0);

fn save() -> MutexGuard<'static, Save> {
    SAVE.lock().unwrap_or_else(PoisonError::into_inner)
}

fn publish(s: &Save) {
    STATUS.store(u64::from(s.run) << 8 | u64::from(s.state()), Ordering::Release);
}

/// A save asked for.
pub fn ask() {
    let mut s = save();
    s.ask();
    publish(&s);
}

/// A test's status in place of the real one, until `None`.
#[cfg(feature = "fake")]
static SAID: Mutex<Option<(u32, String)>> = Mutex::new(None);

/// A test's: [`status`] says this, `state` one of its names.
#[cfg(feature = "fake")]
pub fn set_for_tests(said: Option<(u32, &str)>) {
    *SAID.lock().unwrap_or_else(PoisonError::into_inner) = said.map(|(run, state)| (run, state.to_owned()));
}

/// The latest request: which, and `""` (none yet), `"saving"`, `"saved"` or `"failed"`.
#[must_use]
pub fn status() -> (u32, &'static str) {
    #[cfg(feature = "fake")]
    if let Some((run, state)) = SAID.lock().unwrap_or_else(PoisonError::into_inner).as_ref() {
        return (*run, STATES.iter().find(|s| *s == state).copied().unwrap_or(""));
    }
    let v = STATUS.load(Ordering::Acquire);
    (u32::try_from(v >> 8).unwrap_or(0), STATES.get((v & 0xff) as usize).copied().unwrap_or(""))
}

/// What of the game says whether there is progress to save now.
#[derive(Debug, Clone, Copy, Default)]
struct Game {
    /// The title screen or the file select is up.
    title: bool,
    loading: bool,
    event: bool,
    movie: bool,
    /// A map is named, and Link has updated in this run. (However long ago: the game's own pause menu stops him.)
    played: bool,
}

impl Game {
    fn now() -> Self {
        let Some(mgr) = crate::flags::GameData::current() else { return Self::default() };
        Self {
            title: crate::menus::title_up(),
            loading: crate::state::loading(mgr) == Some(true),
            event: crate::state::event() == Some(true),
            movie: crate::video::movie_playing(),
            played: crate::state::map(mgr).is_some_and(|m| !m.is_empty()) && crate::player::seen_ns().is_some(),
        }
    }

    fn can_save(self) -> bool {
        self.played && !self.title && !self.loading && !self.event && !self.movie
    }
}

/// The game asked to save: false when this build or this moment has no save manager.
fn request(caller: &mut impl Caller) -> bool {
    let holder = mem::read_ptr(Location::saves_managerHolder.addr(), 0).and_then(|p| mem::read_ptr(p, 0));
    let Some(holder) = holder else { return false };
    let manager = match call::at(caller, Location::saves_managerOf, &[holder, MANAGER]) {
        Ok(m) if m != 0 => m,
        _ => return false,
    };
    call::at(caller, Location::saves_request, &[manager, REASON, 0]).is_ok()
}

/// A frame's end, on the main thread.
pub fn step(caller: &mut impl Caller) {
    // (idle: one atomic read)
    if STATUS.load(Ordering::Acquire) & 0xff != 1 {
        return;
    }
    let mut s = save();
    if !s.busy() {
        return;
    }
    let before = s.at;
    s.step(host_sys::time::now_ns(), host_sys::files::save_progress(), || Game::now().can_save(), || request(caller));
    publish(&s);
    if s.at != before {
        host_sys::log::info(&format!("save now: {}", STATES[usize::from(s.state())]));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn saves(begun: u32, done: u32, done_ns: i64) -> SaveProgress {
        SaveProgress { begun, done, done_ns }
    }

    fn told(s: &mut Save, begun: u32) {
        s.step(0, saves(begun, 0, 0), || true, || true);
    }

    fn look(s: &mut Save, now: i64, p: SaveProgress) {
        s.step(now, p, || unreachable!(), || unreachable!());
    }

    #[test]
    fn only_a_save_begun_after_the_request_counts() {
        let mut s = Save::default();
        s.ask();
        told(&mut s, 3);
        // (one begun before the request, committed after it)
        look(&mut s, 1, saves(3, 3, 1));
        assert_eq!((s.run, s.state()), (1, 1));
        look(&mut s, 2, saves(4, 4, 2));
        assert_eq!((s.run, s.state()), (1, 2));
    }

    #[test]
    fn the_deadline_is_the_commit_s_not_the_look_s() {
        let mut s = Save::default();
        s.ask();
        told(&mut s, 0);
        look(&mut s, WAIT_NS + 5, saves(1, 1, WAIT_NS + 1));
        assert_eq!(s.state(), 3, "committed too late");
        s.ask();
        told(&mut s, 1);
        look(&mut s, WAIT_NS + 5, saves(2, 2, WAIT_NS - 1));
        assert_eq!(s.state(), 2, "in time, seen late");
    }

    #[test]
    fn a_request_during_a_save_is_made_after_it() {
        let mut s = Save::default();
        s.ask();
        told(&mut s, 0);
        s.ask();
        look(&mut s, 1, saves(1, 1, 1));
        assert_eq!((s.run, s.state()), (2, 1), "the first save does not answer the second request");
        told(&mut s, 1);
        look(&mut s, 2, saves(1, 1, 1));
        assert_eq!(s.state(), 1);
        look(&mut s, 3, saves(2, 2, 3));
        assert_eq!((s.run, s.state()), (2, 2));
    }

    #[test]
    fn refused_or_never_committed_fails() {
        let mut s = Save::default();
        s.ask();
        s.step(0, saves(0, 0, 0), || false, || unreachable!());
        assert_eq!(s.state(), 3);
        s.ask();
        told(&mut s, 0);
        look(&mut s, WAIT_NS, saves(1, 0, 0));
        assert_eq!((s.run, s.state()), (2, 3));
    }

    #[test]
    fn no_save_off_play_and_one_in_a_long_pause() {
        // (a pause menu held for any time keeps these: Link has updated, the map is named)
        let play = Game { played: true, ..Game::default() };
        assert!(play.can_save());
        // (back on the title, the map flag kept)
        assert!(!Game { title: true, ..play }.can_save());
        assert!(!Game { loading: true, ..play }.can_save());
        assert!(!Game { event: true, ..play }.can_save());
        assert!(!Game { movie: true, ..play }.can_save());
        assert!(!Game::default().can_save());
    }
}
