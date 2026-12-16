//! The power menu's Save: the save manager asked for an autosave (`saves.request`, with [`REASON`]), then watched
//! until the host has committed a save the game began after the request ([`host_sys::files::save_progress`]). Asked
//! from any thread; made on the main thread at the frame's end ([`step`]). Only such a save counts: what follows it
//! (Quit, Restart) must never lose progress.

use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Mutex, MutexGuard};

use host_sys::files::SaveProgress;

use crate::call::{self, Caller};
use crate::locations::Location;
use crate::lock;
use crate::mem;
use crate::pause::PauseType;

/// How long a save may take to be committed before it counts as not made.
pub const WAIT_NS: i64 = 10_000_000_000;
/// Normal saves started in 254–424 ms in tests on one CPU core, including a run with writes capped at 1 MB/s.
/// Allow two seconds before reporting a delay. The host sees file opens, so the cause is an estimate.
pub const HOLD_NS: i64 = 2_000_000_000;

/// The request's reason. The save manager holds every other one back while its timer runs (shortly after a load or a
/// save); this one is the player's own, so it is not.
const REASON: u64 = 0;
/// The component of the holder the save manager is (`saves.managerOf`).
const MANAGER: u64 = 12;
/// The pause types the game's pause menu holds while it is up.
const PAUSE_MENU: u32 = PauseType::PreGame.bit() | PauseType::Game.bit() | PauseType::PostGame.bit();

/// The reason the menu gives when a save fails. Each value indexes [`WHYS`] in the published status.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
enum Why {
    /// None of the others (a timeout, a build or a moment with no save manager).
    #[default]
    Other = 0,
    /// The title screen or the file select is up.
    Title = 1,
    Loading = 2,
    /// A conversation, cutscene or movie is playing.
    Cutscene = 3,
    /// The game's pause menu is up: it holds its autosaves.
    Paused = 4,
    /// No new save started before the menu stopped waiting. The game may still save later.
    Busy = 5,
}

/// Where the save under way is.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
enum At {
    /// None asked for yet.
    #[default]
    Idle,
    /// Asked for, the game not yet told.
    Asked,
    /// `before` is the last save number at request time. Check for a missing write from `hold` onward.
    /// The host must commit by `until`.
    Waiting { before: u32, until: i64, hold: i64 },
    /// Committed.
    Saved,
    /// The menu stopped waiting without confirming a save.
    Failed(Why),
}

#[derive(Debug, Default)]
struct Save {
    /// Which request is the latest, counted from 1.
    run: u32,
    at: At,
    /// The latest request came while an earlier one's save was being made: it is made after that one.
    again: bool,
    /// Last write number before a request whose write has yet to start.
    pending_before: Option<u32>,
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

    /// Check for a refusal before calling the save manager. On later frames, check the host's write progress.
    fn step(
        &mut self,
        now: i64,
        saves: SaveProgress,
        refusal: impl FnOnce() -> Option<Why>,
        request: impl FnOnce() -> bool,
    ) {
        // Once the write starts, a retry records its number in `before`. A late commit of that
        // write cannot satisfy the retry, and a discarded write may never commit.
        if self.pending_before.is_some_and(|before| saves.begun > before) {
            self.pending_before = None;
        }
        let over = match self.at {
            At::Asked => {
                if let Some(why) = refusal() {
                    At::Failed(why)
                } else if self.pending_before.is_some() {
                    // The game can combine requests made before the first write starts.
                    At::Failed(Why::Busy)
                } else if saves.writing {
                    // Mod storage takes the pending snapshot when progress.sav closes. A new request replaces it.
                    At::Failed(Why::Other)
                } else if request() {
                    self.pending_before = Some(saves.begun);
                    self.at = At::Waiting {
                        before: saves.begun,
                        until: now.saturating_add(WAIT_NS),
                        hold: now.saturating_add(HOLD_NS),
                    };
                    return;
                } else {
                    At::Failed(Why::Other)
                }
            }
            At::Waiting { before, until, .. } if saves.done > before && saves.done_ns <= until => At::Saved,
            // Leave the request with the game. Clearing it can stall the save manager and block every
            // subsequent save until the game restarts.
            At::Waiting { before, hold, .. } if now >= hold && saves.begun == before => At::Failed(Why::Busy),
            At::Waiting { until, .. } if now >= until => At::Failed(Why::Other),
            _ => return,
        };
        self.at = if std::mem::take(&mut self.again) { At::Asked } else { over };
    }

    fn state(&self) -> u8 {
        match self.at {
            At::Idle => 0,
            At::Asked | At::Waiting { .. } => 1,
            At::Saved => 2,
            At::Failed(_) => 3,
        }
    }

    /// Why it failed ([`WHYS`]'s index), 0 when it did not.
    fn why(&self) -> u8 {
        match self.at {
            At::Failed(why) => why as u8,
            _ => 0,
        }
    }
}

/// The state's names, by [`Save::state`].
const STATES: [&str; 4] = ["", "saving", "saved", "failed"];
/// The failures' reasons, by [`Save::why`]: `""` for any other.
const WHYS: [&str; 6] = ["", "title", "loading", "cutscene", "paused", "busy"];

static SAVE: Mutex<Save> = Mutex::new(Save { run: 0, at: At::Idle, again: false, pending_before: None });
/// [`status`] without the lock, read every frame: the run, then the reason in the second byte and the state in the low
/// byte.
static STATUS: AtomicU64 = AtomicU64::new(0);

fn save() -> MutexGuard<'static, Save> {
    lock(&SAVE)
}

fn publish(s: &Save) {
    STATUS.store(u64::from(s.run) << 16 | u64::from(s.why()) << 8 | u64::from(s.state()), Ordering::Release);
}

/// A save asked for.
pub fn ask() {
    let mut s = save();
    s.ask();
    publish(&s);
}

/// A test's status in place of the real one, until `None`.
#[cfg(feature = "fake")]
static SAID: Mutex<Option<(u32, String, String)>> = Mutex::new(None);

/// Override the request number, state and reason returned by [`status`] in menu tests.
#[cfg(feature = "fake")]
pub fn set_for_tests(said: Option<(u32, &str, &str)>) {
    *lock(&SAID) = said.map(|(run, state, why)| (run, state.to_owned(), why.to_owned()));
}

/// The latest request: which, its state (`""` none yet, `"saving"`, `"saved"` or `"failed"`), and when it failed, why
/// (`"title"`, `"loading"`, `"cutscene"`, `"paused"`, `"busy"`, else `""`).
#[must_use]
pub fn status() -> (u32, &'static str, &'static str) {
    #[cfg(feature = "fake")]
    if let Some((run, state, why)) = lock(&SAID).as_ref() {
        let name = |names: &[&'static str], by: &str| names.iter().find(|s| *s == &by).copied().unwrap_or("");
        return (*run, name(&STATES, state), name(&WHYS, why));
    }
    let v = STATUS.load(Ordering::Acquire);
    (
        u32::try_from(v >> 16).unwrap_or(0),
        STATES.get((v & 0xff) as usize).copied().unwrap_or(""),
        WHYS.get(((v >> 8) & 0xff) as usize).copied().unwrap_or(""),
    )
}

/// What of the game says whether there is progress to save now.
#[derive(Debug, Clone, Copy, Default)]
struct Game {
    /// The title screen or the file select is up.
    title: bool,
    loading: bool,
    event: bool,
    movie: bool,
    /// The game's pause menu is up.
    paused: bool,
    /// A map is named, and Link has updated in this run. (However long ago: the game's own pause menu stops him.)
    played: bool,
}

impl Game {
    fn now() -> Self {
        let mgr = crate::flags::GameData::current();
        Self {
            title: crate::menus::title_up(),
            loading: mgr.and_then(crate::state::loading) == Some(true),
            event: crate::state::event() == Some(true),
            movie: crate::video::movie_playing(),
            paused: pause_menu_up(crate::pause::types(), crate::menus::pause_up),
            played: mgr.and_then(crate::state::map).is_some_and(|m| !m.is_empty())
                && crate::player::seen_ns().is_some(),
        }
    }

    /// Reject the request before it reaches the save manager. The title screen can also set the loading flag.
    fn refusal(self) -> Option<Why> {
        if self.title {
            Some(Why::Title)
        } else if self.loading {
            Some(Why::Loading)
        } else if self.event || self.movie {
            Some(Why::Cutscene)
        } else if self.paused {
            Some(Why::Paused)
        } else if !self.played {
            Some(Why::Other)
        } else {
            None
        }
    }
}

/// Fall back to the pause screen's updates only when the pause manager is unavailable.
fn pause_menu_up(types: Option<u32>, recent_menu: impl FnOnce() -> bool) -> bool {
    types.map_or_else(recent_menu, |held| held & PAUSE_MENU != 0)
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
    s.step(host_sys::time::now_ns(), host_sys::files::save_progress(), || Game::now().refusal(), || request(caller));
    publish(&s);
    if s.at != before {
        let (state, why) = (STATES[usize::from(s.state())], WHYS[usize::from(s.why())]);
        if why.is_empty() {
            host_sys::log::info(&format!("save now: {state}"));
        } else {
            host_sys::log::info(&format!("save now: {state} ({why})"));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn saves(begun: u32, done: u32, done_ns: i64) -> SaveProgress {
        SaveProgress { begun, writing: false, done, done_ns }
    }

    fn told(s: &mut Save, begun: u32) {
        s.step(0, saves(begun, 0, 0), || None, || true);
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
        s.step(0, saves(0, 0, 0), || None, || false);
        assert_eq!((s.state(), s.why()), (3, 0), "the game did not take the request");
        s.ask();
        told(&mut s, 0);
        look(&mut s, WAIT_NS, saves(1, 0, 0));
        assert_eq!((s.run, s.state(), s.why()), (2, 3, 0));
        s.ask();
        s.step(WAIT_NS + 1, saves(1, 0, 0), || None, || true);
        look(&mut s, WAIT_NS + 2, saves(1, 1, WAIT_NS + 2));
        assert_eq!((s.run, s.state()), (3, 1), "the timed-out write cannot answer the retry");
        look(&mut s, WAIT_NS + 3, saves(2, 2, WAIT_NS + 3));
        assert_eq!(s.at, At::Saved);
    }

    #[test]
    fn a_retry_can_save_after_a_discarded_write() {
        let mut s = Save::default();
        s.ask();
        told(&mut s, 0);
        // The host opened progress.sav but discarded the write. Its number never becomes done.
        look(&mut s, HOLD_NS, saves(1, 0, 0));
        look(&mut s, WAIT_NS, saves(1, 0, 0));
        assert_eq!(s.at, At::Failed(Why::Other));

        // Storage is writable again. No other save has committed in the meantime.
        let retry = 60_000_000_000;
        s.ask();
        let mut requested = false;
        s.step(
            retry,
            saves(1, 0, 0),
            || None,
            || {
                requested = true;
                true
            },
        );
        assert!(requested, "the retry never reached the save manager");
        look(&mut s, retry + 1, saves(2, 0, 0));
        assert_eq!(s.state(), 1);
        look(&mut s, retry + 2, saves(2, 2, retry + 2));
        assert_eq!((s.run, s.at), (2, At::Saved));
    }

    #[test]
    fn a_retry_cannot_replace_the_mod_snapshot_before_the_progress_file_closes() {
        let mut s = Save::default();
        s.ask();
        told(&mut s, 0);
        let open = SaveProgress { writing: true, ..saves(1, 0, 0) };
        look(&mut s, WAIT_NS, open);
        s.ask();
        s.step(WAIT_NS + 1, open, || None, || unreachable!("the first write still needs its snapshot"));
        assert_eq!(s.at, At::Failed(Why::Other));

        s.ask();
        s.step(WAIT_NS + 2, saves(1, 0, 0), || None, || true);
        look(&mut s, WAIT_NS + 3, saves(2, 2, WAIT_NS + 3));
        assert_eq!(s.at, At::Saved);
    }

    #[test]
    fn only_the_pause_menu_blocks_a_save_by_pause_type() {
        for kind in PauseType::ALL {
            let menu = matches!(kind, PauseType::PreGame | PauseType::Game | PauseType::PostGame);
            assert_eq!(pause_menu_up(Some(kind.bit()), || unreachable!()), menu, "{kind:?}");
        }
        assert!(!pause_menu_up(Some(0), || true));
        assert!(pause_menu_up(None, || true));
        assert!(!pause_menu_up(None, || false));
    }

    #[test]
    fn the_title_screen_is_known_before_game_data_exists() {
        use host_sys::fake;

        let _alone = crate::menus::PAUSE_TESTS.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        fake::reset();
        crate::locations::fake::reset();
        crate::layout::menus::fake_classes(0x8f00_0000);
        crate::menus::forget_screens();
        fake::set_now(1);
        crate::menus::forget_screens();
        crate::menus::note_screen(crate::layout::menus::title_screen_vtable());
        assert!(crate::flags::GameData::current().is_none());
        assert_eq!(Game::now().refusal(), Some(Why::Title));
        crate::menus::forget_screens();
    }

    #[test]
    fn without_the_pause_manager_only_the_pause_screen_counts() {
        use crate::layout::menus::{key_items_vtable, panel_frame_vtable, pause_screen_vtable, threads_vtable};
        use host_sys::fake;

        let _alone = crate::menus::PAUSE_TESTS.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        fake::reset();
        crate::locations::fake::reset();
        crate::layout::menus::fake_classes(0x8f00_0000);
        crate::menus::forget_screens();
        fake::set_now(1);
        crate::menus::forget_screens();
        assert!(crate::pause::types().is_none());
        for screen in [panel_frame_vtable(), key_items_vtable(), threads_vtable(), pause_screen_vtable()] {
            crate::menus::note_screen(screen);
            assert!(crate::menus::up_now());
            assert_eq!(Game::now().paused, screen == pause_screen_vtable(), "screen {screen:#x}");
        }
        fake::advance(200_000_000);
        assert!(!Game::now().paused);
        crate::menus::forget_screens();
    }

    #[test]
    fn a_refusal_says_why() {
        let play = Game { played: true, ..Game::default() };
        assert_eq!(play.refusal(), None);
        // (back on the title, the map flag kept)
        assert_eq!(Game { title: true, loading: true, ..play }.refusal(), Some(Why::Title));
        assert_eq!(Game { loading: true, ..play }.refusal(), Some(Why::Loading));
        assert_eq!(Game { event: true, ..play }.refusal(), Some(Why::Cutscene));
        assert_eq!(Game { movie: true, ..play }.refusal(), Some(Why::Cutscene));
        assert_eq!(Game { paused: true, ..play }.refusal(), Some(Why::Paused));
        assert_eq!(Game::default().refusal(), Some(Why::Other));
        for (why, name) in
            [(Why::Title, "title"), (Why::Loading, "loading"), (Why::Cutscene, "cutscene"), (Why::Paused, "paused")]
        {
            let mut s = Save::default();
            s.ask();
            s.step(0, saves(0, 0, 0), || Some(why), || unreachable!());
            assert_eq!((s.state(), WHYS[usize::from(s.why())]), (3, name));
        }
    }

    #[test]
    fn a_late_commit_does_not_revive_a_busy_request() {
        let mut s = Save::default();
        s.ask();
        told(&mut s, 0);
        look(&mut s, HOLD_NS - 1, saves(0, 0, 0));
        assert_eq!(s.state(), 1, "before the hold");
        look(&mut s, HOLD_NS, saves(0, 0, 0));
        assert_eq!((s.state(), WHYS[usize::from(s.why())]), (3, "busy"), "no save begun by then");
        look(&mut s, HOLD_NS + 1, saves(1, 1, HOLD_NS + 1));
        assert_eq!(s.at, At::Failed(Why::Busy), "a late commit must not trigger Quit or Restart");
        s.ask();
        s.step(HOLD_NS + 2, saves(1, 1, HOLD_NS + 1), || None, || true);
        look(&mut s, HOLD_NS + 3, saves(2, 2, HOLD_NS + 3));
        assert_eq!((s.run, s.at), (2, At::Saved));
    }

    #[test]
    fn a_retry_after_a_delay_needs_a_separate_write() {
        let mut s = Save::default();
        s.ask();
        told(&mut s, 0);
        look(&mut s, HOLD_NS, saves(0, 0, 0));
        assert_eq!(s.at, At::Failed(Why::Busy));

        s.ask();
        s.step(HOLD_NS + 1, saves(0, 0, 0), || None, || unreachable!());
        assert_eq!((s.run, s.at), (2, At::Failed(Why::Busy)));
        look(&mut s, HOLD_NS + 3, saves(1, 1, HOLD_NS + 3));
        assert_eq!((s.run, s.at), (2, At::Failed(Why::Busy)));

        s.ask();
        s.step(HOLD_NS + 4, saves(1, 1, HOLD_NS + 3), || None, || true);
        look(&mut s, HOLD_NS + 5, saves(1, 1, HOLD_NS + 3));
        assert_eq!((s.run, s.state()), (3, 1));
        look(&mut s, HOLD_NS + 6, saves(2, 2, HOLD_NS + 6));
        assert_eq!((s.run, s.at), (3, At::Saved));
    }

    #[test]
    fn a_retry_during_the_hold_cannot_use_the_delayed_write() {
        let mut s = Save::default();
        s.ask();
        told(&mut s, 0);
        s.ask();
        look(&mut s, HOLD_NS, saves(0, 0, 0));
        assert_eq!((s.run, s.at), (2, At::Asked));
        s.step(HOLD_NS + 1, saves(1, 0, 0), || None, || true);
        look(&mut s, HOLD_NS + 2, saves(1, 1, HOLD_NS + 2));
        assert_eq!((s.run, s.state()), (2, 1), "the delayed write cannot answer the retry");
        look(&mut s, HOLD_NS + 3, saves(2, 2, HOLD_NS + 3));
        assert_eq!(s.at, At::Saved);
    }

    #[test]
    fn a_write_seen_after_a_frame_stall_still_counts() {
        let mut s = Save::default();
        s.ask();
        told(&mut s, 0);
        look(&mut s, HOLD_NS - 1, saves(0, 0, 0));
        look(&mut s, HOLD_NS + 2, saves(1, 1, HOLD_NS + 1));
        assert_eq!(s.at, At::Saved);
    }

    #[test]
    fn a_save_in_progress_has_until_the_commit_deadline() {
        let mut s = Save::default();
        s.ask();
        told(&mut s, 0);
        look(&mut s, HOLD_NS, saves(1, 0, 0));
        assert_eq!(s.state(), 1);
        look(&mut s, WAIT_NS - 1, saves(1, 1, WAIT_NS - 1));
        assert_eq!(s.state(), 2);
    }

    #[test]
    fn the_status_carries_the_reason() {
        let mut s = Save::default();
        s.ask();
        s.step(0, saves(0, 0, 0), || Some(Why::Cutscene), || unreachable!());
        publish(&s);
        assert_eq!(status(), (1, "failed", "cutscene"));
        s.ask();
        publish(&s);
        assert_eq!(status(), (2, "saving", ""), "a new request has no reason yet");
    }
}
