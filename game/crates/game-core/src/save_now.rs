//! The power menu's saves. The save manager is asked for an autosave on the main thread at a frame's end ([`step`]),
//! in play and while the game's pause menu is up, then watched until the host has committed a save the game began
//! after the request ([`host_sys::files::save_progress`]) and the mods' data of it is stored.
//!
//! Any such save counts, the menu's own or one the game made meanwhile: [`manager::ready_manager`] found nothing of an
//! earlier one left, so it holds the progress the player had when they asked, or newer. What follows it (Quit, Restart)
//! must never lose progress.

use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Mutex, MutexGuard, OnceLock};

use host_sys::files::SaveProgress;

mod manager;
pub(crate) use manager::manager_status;
mod request;
pub use manager::{Check, Failure, ready_manager, restricted};
pub use request::{choosing, chosen, declined, mount_changed};
pub(crate) use request::{pause_allow, pause_release, pause_wait, requested};

use crate::call;
use crate::lock;
use crate::pause::PauseType;

/// Time from the request to the save's commit, and to a Quit or Restart after it.
pub const CONFIRM_TIMEOUT_NS: i64 = 10_000_000_000;
/// Normal saves started in 254–424 ms in tests on one CPU core, including a run with writes capped at 1 MB/s.
/// Report a delay if the host still has not seen a new write when it checks at or after this deadline.
const START_TIMEOUT_NS: i64 = 2_000_000_000;

/// The pause types the game's pause menu holds while it is up.
const PAUSE_MENU: u32 = PauseType::PreGame.bit() | PauseType::Game.bit() | PauseType::PostGame.bit();

/// Why a save failed, by its place in [`WHYS`].
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
#[repr(u8)]
enum Why {
    /// None of the others: the log says what.
    #[default]
    Other,
    /// The title screen or the file select is up.
    Title,
    /// The game is loading.
    Loading,
    /// An event or movie is active. Events include conversations and cutscenes.
    Cutscene,
    /// The pause menu is opening or closing, the native Save confirmation is open, or the paused request was revoked.
    Paused,
    /// No new write has started. The game may still save later.
    StartTimedOut,
    /// The save manager is still handling an earlier save.
    Pending,
    /// No slot can safely accept an autosave.
    NoSlot,
    /// Game Over is active or the game's safety check blocks saving.
    Restricted,
    /// No save was committed in time.
    Unconfirmed,
    /// The game's files were committed, but a mod's data of the save was not written.
    ModStorageFailed,
    /// The game's files were committed, but the mods' data was not written in time.
    PublishedUnconfirmed,
}

/// Where the save under way is.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
enum At {
    /// None asked for yet.
    #[default]
    Idle,
    /// Asked for, the game not yet told.
    Asked,
    /// The game told, as `Wait` has it.
    Waiting(Wait),
    /// Committed.
    Saved,
    /// The menu stopped waiting without confirming a save.
    Failed(Why),
}

/// What a request waits for.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Wait {
    /// The last write the host knew when the game was asked: only a later one counts.
    before: u64,
    /// The per-save mod writes that had failed by then.
    failures: u32,
    mount: u64,
    /// A write must have begun by this time...
    hold: i64,
    /// ... and be committed by this one.
    until: i64,
}

/// The mods' per-save data as the storage has it ([`step`]).
#[derive(Clone, Copy, Default, Debug)]
pub struct StorageReceipt {
    /// The highest host write number whose commit the storage has handled, its mod files handed to the worker.
    pub write: u64,
    /// The worker has written everything it was given.
    pub idle: bool,
    /// Per-save writes and removals that failed so far.
    pub failures: u32,
}

/// What a frame sees of a save.
#[derive(Clone, Copy, Default)]
struct Seen {
    now: i64,
    saves: SaveProgress,
    storage: StorageReceipt,
    mount: u64,
    /// The request ended before the game chose a slot.
    ended: Option<Why>,
}

/// The menu keeps the specific action to run after a successful save.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub enum Intent {
    /// Report the result and keep playing.
    #[default]
    Save,
    /// The player can cancel the exit while the write finishes.
    SaveThenExit,
}

#[derive(Debug, Default)]
struct SaveRequest {
    /// Which request is the latest, counted from 1.
    run: u32,
    at: At,
    /// The latest request came while an earlier one's save was being made: it is made after that one.
    again: bool,
    /// Only Save and Quit or Save and Restart can have a pending exit to cancel.
    intent: Intent,
    cancelled: bool,
}

impl SaveRequest {
    fn awaiting_result(&self) -> bool {
        matches!(self.at, At::Asked | At::Waiting(_))
    }

    /// A save asked for: always a new one, of the game as it is now or later.
    fn ask(&mut self, intent: Intent) {
        self.intent = intent;
        self.cancelled = false;
        self.run = self.run.wrapping_add(1);
        if matches!(self.at, At::Waiting(_)) {
            self.again = true;
        } else {
            self.at = At::Asked;
        }
    }

    fn cancel(&mut self, run: u32) {
        if run != self.run || self.intent != Intent::SaveThenExit || !self.awaiting_result() {
            return;
        }
        self.cancelled = true;
        self.again = false;
        if self.at == At::Asked {
            self.at = At::Failed(Why::Other);
        }
    }

    /// A frame: the game asked (`submit`), or what became of the save it was asked for.
    fn step(&mut self, seen: Seen, submit: impl FnOnce() -> Result<Wait, Why>) {
        let over = match self.at {
            At::Asked => match submit() {
                Ok(wait) => {
                    self.at = At::Waiting(wait);
                    return;
                }
                Err(why) => At::Failed(why),
            },
            At::Waiting(wait) => match self.outcome(wait, seen) {
                Some(over) => over,
                None => return,
            },
            _ => return,
        };
        self.at = if std::mem::take(&mut self.again) {
            At::Asked
        } else if self.cancelled {
            At::Failed(Why::Other)
        } else {
            over
        };
    }

    /// `None` while the save may still come.
    fn outcome(&self, wait: Wait, seen: Seen) -> Option<At> {
        let Seen { now, saves, storage, mount, ended } = seen;
        let failed = |why| Some(At::Failed(why));
        if mount != wait.mount {
            return failed(other("the save folder changed"));
        }
        if saves.done > wait.before && saves.done_ns <= wait.until {
            return if storage.failures != wait.failures {
                failed(Why::ModStorageFailed)
            } else if storage.write >= saves.done && storage.idle && (self.intent == Intent::Save || now <= wait.until)
            {
                Some(At::Saved)
            } else if now >= wait.until {
                failed(Why::PublishedUnconfirmed)
            } else {
                None
            };
        }
        if saves.begun == wait.before {
            if now >= wait.hold {
                return failed(Why::StartTimedOut);
            }
            if let Some(why) = ended {
                return failed(why);
            }
        }
        if now >= wait.until { failed(Why::Unconfirmed) } else { None }
    }

    fn state(&self) -> u8 {
        match self.at {
            At::Idle => 0,
            At::Asked | At::Waiting(_) => 1,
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

/// The state's names, by [`SaveRequest::state`].
const STATES: [&str; 4] = ["", "saving", "saved", "failed"];
/// The failures' reasons, by [`SaveRequest::why`]: `""` for any other.
const WHYS: [&str; 12] = [
    "",
    "title",
    "loading",
    "cutscene",
    "paused",
    "busy",
    "pending",
    "no_slot",
    "restricted",
    "unconfirmed",
    "mod_storage_failed",
    "published_unconfirmed",
];

static SAVE: Mutex<SaveRequest> =
    Mutex::new(SaveRequest { run: 0, at: At::Idle, again: false, intent: Intent::Save, cancelled: false });
/// [`status`] without the lock, read every frame: the run, then the reason in the second byte and the state in the low
/// byte.
static STATUS: AtomicU64 = AtomicU64::new(0);

fn save() -> MutexGuard<'static, SaveRequest> {
    lock(&SAVE)
}

fn publish(s: &SaveRequest) {
    STATUS.store(u64::from(s.run) << 16 | u64::from(s.why()) << 8 | u64::from(s.state()), Ordering::Release);
}

/// Submit a menu request. The main thread rechecks availability before telling the game.
pub fn ask(intent: Intent) {
    let mut s = save();
    s.ask(intent);
    publish(&s);
}

/// Cancel only the matching exit. The game still makes the save it was asked for.
pub fn cancel_power(run: u32) {
    let mut s = save();
    let cancelled = s.cancelled;
    s.cancel(run);
    publish(&s);
    if !cancelled && s.cancelled {
        host_sys::log::info("save now: cancelled");
    }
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
/// (one of the entries in `WHYS`).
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

/// Where a save is asked from.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Route {
    Gameplay,
    /// The game's pause menu is fully open.
    Paused,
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
    fn now(held: Option<u32>) -> Self {
        let mgr = crate::flags::GameData::current();
        let loading = mgr.and_then(crate::state::loading);
        let event = crate::state::event();
        Self {
            title: crate::menus::title_up(),
            loading: loading == Some(true),
            event: event == Some(true),
            movie: crate::video::movie_playing(),
            paused: pause_menu_up(held, crate::menus::pause_up),
            played: loading.is_some()
                && event.is_some()
                && mgr.and_then(crate::state::map).is_some_and(|m| !m.is_empty())
                && crate::player::seen_ns().is_some(),
        }
    }

    /// Only a stable game pause can qualify for the scheduler exception.
    fn availability(self, held: Option<u32>) -> Result<Route, Why> {
        // Game Over can keep the last map and player visible without holding a menu pause.
        if held.is_some_and(|types| types & PauseType::GameOver.bit() != 0) {
            return Err(Why::Restricted);
        }
        match self.refusal() {
            None => Ok(Route::Gameplay),
            Some(Why::Paused) if self.played && held == Some(PauseType::Game.bit()) => Ok(Route::Paused),
            Some(why) => Err(why),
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

/// The autosave's slot chosen as the game's chooser will, so that a request with none is never made.
type Preflight = fn(&mut call::OwnThread) -> Check<()>;
static PREFLIGHT: OnceLock<Preflight> = OnceLock::new();

/// Install the game's slot policy at startup.
pub fn install(preflight: Preflight) {
    let _ = PREFLIGHT.set(preflight);
}

/// [`Why::Other`], its cause in the log.
fn other(detail: &str) -> Why {
    host_sys::log::warn(&format!("save now: {detail}"));
    Why::Other
}

impl From<Failure> for Why {
    fn from(failure: Failure) -> Self {
        match failure {
            Failure::Pending => Self::Pending,
            Failure::Restricted => Self::Restricted,
            Failure::Event => Self::Cutscene,
            Failure::NoSlot(detail) => {
                host_sys::log::info(&format!("save now: {detail}"));
                Self::NoSlot
            }
            Failure::Unavailable(detail) => other(detail),
        }
    }
}

/// The game asked for a save.
fn submit(caller: &mut call::OwnThread, failures: u32) -> Result<Wait, Why> {
    let held = crate::pause::types();
    let paused = Game::now(held).availability(held)? == Route::Paused;
    if paused {
        match crate::menus::manual_save_confirmation() {
            Some(true) => {
                host_sys::log::info("save now: the game's Save confirmation is open");
                return Err(Why::Paused);
            }
            None => return Err(Why::Paused),
            Some(false) => {}
        }
    }
    manager::check_safety(caller)?;
    let mount = host_sys::files::save_mount();
    if mount == 0 {
        return Err(other("no writable save folder"));
    }
    (PREFLIGHT.get().ok_or_else(|| other("no slot policy"))?)(caller)?;
    let manager = ready_manager(caller)?;
    // (after the manager was found ready: a write the host knows by now may hold older progress, a later one cannot)
    let before = host_sys::files::save_progress();
    if before.writing {
        return Err(Why::Pending);
    }
    let now = host_sys::time::now_ns();
    let permit = request::Permit::now(paused, now);
    if paused && permit.is_none() {
        return Err(Why::Paused);
    }
    manager::ask(caller, manager, paused, permit)?;
    let (hold, until) = (now.saturating_add(START_TIMEOUT_NS), now.saturating_add(CONFIRM_TIMEOUT_NS));
    Ok(Wait { before: before.begun, failures, mount, hold, until })
}

/// Why the request under way ended before the game chose a slot.
fn ended(caller: &mut call::OwnThread) -> Option<Why> {
    request::refusal().or_else(|| {
        request::discarded().then(|| match restricted(caller) {
            Some(true) => Why::Restricted,
            _ => other("the game dropped the request (a scene change, or a restriction of its own)"),
        })
    })
}

/// A frame's end, on the main thread.
pub fn step(caller: &mut call::OwnThread, storage: impl FnOnce() -> StorageReceipt) {
    // (idle: one atomic read)
    if STATUS.load(Ordering::Acquire) & 0xff != 1 {
        return;
    }
    let mut s = save();
    if !s.awaiting_result() {
        return;
    }
    let before = s.at;
    let saves = host_sys::files::save_progress();
    let storage = storage();
    let ended = matches!(before, At::Waiting(w) if saves.begun == w.before).then(|| ended(caller)).flatten();
    let seen = Seen { now: host_sys::time::now_ns(), saves, storage, mount: host_sys::files::save_mount(), ended };
    s.step(seen, || submit(caller, storage.failures));
    publish(&s);
    if s.at == before || s.cancelled {
        return;
    }
    let (state, why) = (STATES[usize::from(s.state())], WHYS[usize::from(s.why())]);
    match s.at {
        At::Failed(Why::Unconfirmed | Why::PublishedUnconfirmed | Why::ModStorageFailed) => {
            host_sys::log::warn(&format!("save now: {state} ({why})"));
        }
        At::Failed(reason) if reason != Why::Other => host_sys::log::info(&format!("save now: {state} ({why})")),
        _ => host_sys::log::info(&format!("save now: {state}")),
    }
}

#[cfg(test)]
mod tests;
