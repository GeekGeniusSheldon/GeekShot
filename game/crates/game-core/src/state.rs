//! The game's state as a whole: what the game is doing, the map, Link's age, the time of day, whether a map loads or
//! an event plays. The control bridge's samples and the mods' `game.state()` read here.
//!
//! Made for the acquire phase (the main thread, between its frames) and cheap enough for every frame there: a few
//! bounded guest reads (the flags', [`crate::flags`], and EventMgr's) and no lock, no allocation but the map's name,
//! no call into the game. Every read is bounded, never a fault, so any thread may call it.
//!
//! What may be mid-update: the game's background threads (actor create and delete, loading, placement) run through
//! the acquire phase, and that the job workers have joined there is not proven. A map change writes
//! `Sequence_CurrentBanc`, `Sequence_IsLoadingBanc` and EventMgr from those threads, so one read can hold the old
//! map's name with the new load's flag, or the reverse, for a frame: each field is as the game left it at its read,
//! never torn within a field (a String64's text is copied whole and ended; a Bool is one byte; EventMgr's pointer is 8
//! bytes). A field that cannot be read (outside the guest window, a flag the build does not have, a table being
//! resized) is `None`, never a guess.

use crate::flags::GameData;
use crate::layout::state as layout;
use crate::locations::Location;
use crate::mem;
use std::sync::atomic::{AtomicI64, Ordering};

/// Link updated within this long (ns of the host's clock): he is in play.
pub const PLAYER_PRESENT_NS: i64 = 250_000_000;
/// Within this long of Link's last update, a map is still loaded (a built-in mod's status keeps the place this long);
/// for as long as the game is held still by a pause, too.
pub const IN_MAP_NS: i64 = 90_000_000_000;

/// After a hold of the game ends ([`read`]'s `held`), how long a map whose Link has not updated for [`IN_MAP_NS`] still
/// reads as loaded: Link's update starts again a frame or a few later. The title's screen ends the wait at once.
pub const RESUME_NS: i64 = 2_000_000_000;

/// What the game is doing, as the host can tell it.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum Mode {
    /// The title screen: no map, or Link never updated or not for [`IN_MAP_NS`] with no pause holding the game (none
    /// does once the title's screen has shown since his last update).
    #[default]
    Title,
    /// A map loads.
    Loading,
    /// Link plays.
    Play,
    /// Link's update stopped, within [`IN_MAP_NS`] or while a pause holds the game (and [`RESUME_NS`] after it lets
    /// go), nothing loading or playing: inferred (the pause menu stops Link's update; any other stop of it reads paused
    /// too, and back at the title it reads paused until [`IN_MAP_NS`] has passed, whatever pause the game keeps set).
    Paused,
    /// An event plays (a cutscene, a map change's), or a movie while Link is not updated.
    Movie,
}

/// The fields this service reads, as bits of [`features`].
pub mod field {
    /// The mode.
    pub const MODE: u32 = 1 << 0;
    /// The map.
    pub const MAP: u32 = 1 << 1;
    /// Link's age.
    pub const AGE: u32 = 1 << 2;
    /// The time of day: the world's clock, as `QueryWorldGetCurrentTime` reads it.
    pub const TIME_OF_DAY: u32 = 1 << 3;
    /// Whether a map loads.
    pub const LOADING: u32 = 1 << 4;
    /// Whether the game is paused.
    pub const PAUSED: u32 = 1 << 5;
    /// Whether an event plays.
    pub const EVENT: u32 = 1 << 6;
    /// Whether a movie plays.
    pub const MOVIE: u32 = 1 << 7;
    /// All of them.
    pub const ALL: u32 = (1 << 8) - 1;
}

/// The fields this build can provide, as [`field`] bits (`game_state_features`): every one, on this game.
#[must_use]
pub fn features() -> u32 {
    field::ALL
}

/// The game's state now, as [`read`] reads it. A field that was not read is `None`.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct State {
    /// What the game is doing.
    pub mode: Mode,
    /// The game's own name of the map (`Sequence_CurrentBanc`), `None` when there is none (and on the title).
    pub map: Option<String>,
    /// Link's age: `true` the child, `false` the adult (not on the title).
    pub child: Option<bool>,
    /// The time of day, 0 up to 24 (the world's clock, whole seconds; not on the title).
    pub hours: Option<f64>,
    /// Whether a map loads.
    pub loading: Option<bool>,
    /// Whether the mode is [`Mode::Paused`].
    pub paused: bool,
    /// Whether an event (a cutscene, a map change's) plays.
    pub event: Option<bool>,
    /// Whether a movie player updated in the last quarter second.
    pub movie: bool,
}

/// The time of day by the world's clock, 0 up to 24 (`game_state_hours`): `None` when not read.
#[must_use]
pub fn hours() -> Option<f64> {
    let aligned = |p: u64| (p != 0 && p & 7 == 0).then_some(p);
    let holder = mem::read::<u64>(Location::state_world.addr(), 0)?;
    let world = aligned(mem::read::<u64>(holder, 0)?)?;
    let clock = aligned(layout::WORLD_CLOCK.read(world)?)?;
    let vtable = layout::CLOCK_VTABLE.read(clock)?;
    let method = layout::CLOCK_TIME_METHOD.read(vtable)?;
    let expected = Location::state_worldClockTime.addr();
    if expected == 0 || method != expected {
        return None;
    }
    let record = aligned(layout::CLOCK_RECORD.read(clock)?)?;
    let flags = layout::RECORD_FLAGS.read(record)?;
    let seconds =
        if flags & layout::RECORD_LATE_BIT != 0 { layout::RECORD_SECONDS_LATE } else { layout::RECORD_SECONDS };
    Some(hours_of(seconds.read(record)?))
}

/// Seconds since midnight as hours: the query takes them modulo a day, as here.
fn hours_of(seconds: i32) -> f64 {
    const DAY: i64 = 86_400;
    i64::from(seconds).rem_euclid(DAY) as f64 / 3600.0
}

/// The map (`game_state_map`): the game's own name, `Some("")` when the flag holds none, `None` when not read.
#[must_use]
pub fn map(mgr: GameData) -> Option<String> {
    mgr.text(layout::FLAG_CURRENT_BANC)
}

/// The map a map change was asked for (`game_state_reserved_map`): GameSystemActor's ReserveBancChange, which every
/// change's event calls (an entrance, a warp, the host's own teleport and the mods' travel). `Some("")` when none is
/// reserved, `None` when not read.
#[must_use]
pub fn reserved_map(mgr: GameData) -> Option<String> {
    mgr.text(layout::FLAG_RESERVED_BANC)
}

/// Whether a map loads (`game_state_loading`), `None` when not read.
#[must_use]
pub fn loading(mgr: GameData) -> Option<bool> {
    mgr.bool(layout::FLAG_LOADING_BANC)
}

/// Whether Link is the child (`game_state_child`), `None` when not read.
#[must_use]
pub fn child(mgr: GameData) -> Option<bool> {
    mgr.bool(layout::FLAG_CHILDHOOD)
}

/// Whether an event plays (`game_state_event`): EventMgr's event, `None` when not read.
#[must_use]
pub fn event() -> Option<bool> {
    let holder = mem::read::<u64>(Location::state_eventMgr.addr(), 0)?;
    let events = mem::read::<u64>(holder, 0)?;
    layout::EVENTMGR_EVENT.read(events).map(|e| e != 0)
}

/// Non-faulting copy variant of [`event`] safe to call from non-game threads.
#[must_use]
pub fn event_copied() -> Option<bool> {
    let holder = mem::copy::<u64>(Location::state_eventMgr.addr(), 0).filter(|&p| p != 0 && p & 7 == 0)?;
    let events = mem::copy::<u64>(holder, 0).filter(|&p| p != 0 && p & 7 == 0)?;
    layout::EVENTMGR_EVENT.copy(events).map(|e| e != 0)
}

/// Whether an event (a conversation, a cutscene) is running: the event manager has an active event, the field the
/// game's `SeqQueryIsEventRunning` reads. No event manager reads as none (Sprint and walk's walk holds still then).
#[must_use]
pub fn event_running() -> bool {
    event() == Some(true)
}

/// Whether Link is playing or in an event now ([`Mode::Play`] or [`Mode::Movie`], the map not read): what changes in the
/// save then is mostly the player's doing: a save loaded from the title writes its flags before Link's update first
/// runs, and a map's load while it loads (one loaded from the pause menu writes them in play, after its map's load).
#[must_use]
pub fn in_play(mgr: GameData) -> bool {
    let since = crate::player::seen_ns().map(|seen| host_sys::time::now_ns() - seen);
    // (a pause is no play, held or not: the held read is [`held_still`], for [`read`]'s mode, and left out here.)
    matches!(
        mode_of(true, since, loading(mgr) == Some(true), event() == Some(true), crate::video::movie_playing(), false),
        Mode::Play | Mode::Movie
    )
}

/// The pause types that hold the game still for [`read`]'s mode: its own pause (its pause menu, the game over screen:
/// [`crate::pause::MENU_TYPES`]) and a mod's (`DebugPause`).
const HOLDING: u32 = crate::pause::MENU_TYPES | crate::pause::PauseType::Debug.bit();

/// When the game was last seen held still ([`held_still`]; ns of the host's clock, 0: not since the title showed).
static HELD_NS: AtomicI64 = AtomicI64::new(0);

/// Whether the game is held still, as [`mode_of`]'s `held`, with a map (`has_map`) whose Link last updated
/// `since_seen` ago, at `now`: [`held_by`] with the title's screen, the game's pause manager and the pause screen.
fn held_still(has_map: bool, since_seen: Option<i64>, now: i64) -> bool {
    held_by(
        has_map,
        since_seen,
        now,
        &HELD_NS,
        crate::menus::title_seen_ns,
        crate::pause::types,
        crate::menus::pause_up,
    )
}

/// [`held_still`] by its parts, in this order. Read only for a map whose Link has not updated for [`IN_MAP_NS`] less
/// [`RESUME_NS`]: before, a pause decides nothing, and nothing is read at every state read. Then the title: its screen
/// or the file select seen since Link's last update (`title_seen`, when it last updated: [`crate::menus::title_seen_ns`])
/// holds nothing, whatever the pause manager holds (back at the title from the game over screen, its pause stays set),
/// and ends a wait after a hold. A latch, not "up lately": the title's movie may stop its screen's updates. Then held
/// by a [`HOLDING`] type of the pause manager's (`types`, [`crate::pause::types`]), or where the manager cannot be
/// read, by the pause screen updated lately (`pause_screen`, the pause menu's own, not a panel's page); or let go less
/// than [`RESUME_NS`] ago (`last`: when it was last seen held) while Link's update has not started again.
fn held_by(
    has_map: bool,
    since_seen: Option<i64>,
    now: i64,
    last: &AtomicI64,
    title_seen: impl FnOnce() -> Option<i64>,
    types: impl FnOnce() -> Option<u32>,
    pause_screen: impl FnOnce() -> bool,
) -> bool {
    let Some(since) = since_seen.filter(|&since| has_map && since >= IN_MAP_NS - RESUME_NS) else {
        return false;
    };
    if title_seen().is_some_and(|at| at > now - since) {
        // (the title's screen since Link's last update: no save Link comes back to)
        last.store(0, Ordering::Relaxed);
        return false;
    }
    if types().map_or_else(pause_screen, |held| held & HOLDING != 0) {
        last.fetch_max(now, Ordering::Relaxed);
        return true;
    }
    let at = last.load(Ordering::Relaxed);
    at != 0 && (0..RESUME_NS).contains(&(now - at))
}

/// The mode by the host's rules, in this order: the title (no map, Link never updated, or not for [`IN_MAP_NS`] while
/// the game is not `held` still: [`held_still`], where the title's screen seen since comes first), a load, an event,
/// play (Link updated within [`PLAYER_PRESENT_NS`]), a movie, else paused. (Link does not update while the pause menu
/// is up, and a player may keep it up for minutes: #2980.)
fn mode_of(has_map: bool, since_seen: Option<i64>, loading: bool, event: bool, movie: bool, held: bool) -> Mode {
    match since_seen {
        Some(since) if has_map && (since < IN_MAP_NS || held) => {
            if loading {
                Mode::Loading
            } else if event {
                Mode::Movie
            } else if since < PLAYER_PRESENT_NS {
                Mode::Play
            } else if movie {
                Mode::Movie
            } else {
                Mode::Paused
            }
        }
        _ => Mode::Title,
    }
}

/// The state now (`game_state_read`): `None` before the game's flags exist (the first frames: the title, nothing
/// read). On the title the map, the age and the time of day are left out (the flags keep the last save's, which are
/// not now's).
#[must_use]
pub fn read() -> Option<State> {
    let mgr = GameData::current()?;
    let mut s = State {
        map: map(mgr).filter(|m| !m.is_empty()),
        child: child(mgr),
        loading: loading(mgr),
        event: event(),
        hours: hours(),
        movie: crate::video::movie_playing(),
        ..State::default()
    };
    let now = host_sys::time::now_ns();
    let since = crate::player::seen_ns().map(|seen| now - seen);
    let held = held_still(s.map.is_some(), since, now);
    s.mode = mode_of(s.map.is_some(), since, s.loading == Some(true), s.event == Some(true), s.movie, held);
    s.paused = s.mode == Mode::Paused;
    if s.mode == Mode::Title {
        s.map = None;
        s.child = None;
        s.hours = None;
    }
    Some(s)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::locations::fake as locations;
    use host_sys::fake;

    #[test]
    fn the_mode_follows_the_hosts_rules_in_order() {
        const S: i64 = 1_000_000_000;
        assert_eq!(mode_of(false, Some(0), false, false, false, false), Mode::Title, "no map");
        assert_eq!(mode_of(true, None, false, false, false, false), Mode::Title, "Link never updated");
        assert_eq!(mode_of(true, Some(IN_MAP_NS), true, true, true, false), Mode::Title, "not for 90 s");
        assert_eq!(mode_of(true, Some(0), true, true, false, false), Mode::Loading, "a load first");
        assert_eq!(mode_of(true, Some(0), false, true, false, false), Mode::Movie, "an event next");
        assert_eq!(mode_of(true, Some(0), false, false, true, false), Mode::Play, "Link updated: play, a movie or not");
        assert_eq!(mode_of(true, Some(S), false, false, true, false), Mode::Movie, "not updated while a movie plays");
        assert_eq!(mode_of(true, Some(S), false, false, false, false), Mode::Paused);
        assert_eq!(mode_of(true, Some(PLAYER_PRESENT_NS - 1), false, false, false, false), Mode::Play);
    }

    #[test]
    fn a_pause_is_no_title_however_long_it_lasts() {
        // (Link does not update while the game's pause menu is up: a player who reads it, or the Insert menu over it,
        // for 90 s had the title, the Debug tab's inventory locked and its edits dropped (#2980), and the mods' save
        // data let go. The pause manager holds the pause for as long as it lasts, a frame late or not.)
        for since in [IN_MAP_NS, 10 * IN_MAP_NS] {
            assert_eq!(mode_of(true, Some(since), false, false, false, true), Mode::Paused, "{since} ns");
        }
        assert_eq!(
            mode_of(true, Some(IN_MAP_NS), false, false, false, false),
            Mode::Title,
            "the pause gone: the title"
        );
        assert_eq!(mode_of(false, Some(IN_MAP_NS), false, false, false, true), Mode::Title, "no map");
        assert_eq!(mode_of(true, None, false, false, false, true), Mode::Title, "Link never updated");
    }

    #[test]
    fn a_long_hold_let_go_is_no_title_while_link_starts_again() {
        // (A mod's game.pause(), or the pause menu, held 95 s, then let go: Link's update starts again a frame or so
        // later, and a read in between had the title, and the mods' save data let go with it. The wait is bounded,
        // and the title's screen ends it at once.)
        const S: i64 = 1_000_000_000;
        use crate::pause::PauseType;
        let last = AtomicI64::new(0);
        let at = 1_000 * S;
        // (Link last updated 95 s before `at`)
        // (`title`: when the title's screen last updated)
        let mode = |now: i64, types: u32, title: Option<i64>| {
            let since = Some(95 * S + now - at);
            let held =
                held_by(true, since, now, &last, || title, || Some(types), || unreachable!("the manager is read"));
            mode_of(true, since, false, false, false, held)
        };
        for t in [PauseType::Debug, PauseType::Game, PauseType::GameOver] {
            assert_eq!(mode(at, t.bit(), None), Mode::Paused, "{t:?} held");
        }
        assert_eq!(mode(at + S / 10, 0, None), Mode::Paused, "let go a moment ago, Link not updated yet");
        assert_eq!(mode(at + RESUME_NS - 1, 0, None), Mode::Paused);
        assert_eq!(mode(at + RESUME_NS, 0, None), Mode::Title, "Link never came back: the title");
        assert_eq!(mode(at + 3 * S, PauseType::Game.bit(), None), Mode::Paused);
        assert_eq!(
            mode(at + 3 * S + 1, 0, Some(at + 3 * S + 1)),
            Mode::Title,
            "the title's screen up: the title at once"
        );
        assert_eq!(mode(at + 3 * S + 2, 0, None), Mode::Title, "and the wait is over");
        let last = AtomicI64::new(0);
        let loading = PauseType::Loading.bit();
        assert!(!held_by(true, Some(95 * S), at, &last, || None, || Some(loading), || true), "a load holds nothing");
    }

    #[test]
    fn a_pause_left_counted_at_the_title_holds_nothing() {
        // (Link died, the game over screen stayed up past 90 s, then the title: the game keeps its game over pause
        // set at the title, so a read held by it never had the title. The Debug tab's inventory stayed unlocked and its
        // edit waiting reached the next save (#2980). The title's screen seen since Link's last update decides first;
        // its movie may stop the screen's updates, so it is when it was seen, not whether it is up.)
        const S: i64 = 1_000_000_000;
        use crate::pause::PauseType;
        use std::sync::atomic::Ordering;
        let game_over = PauseType::GameOver.bit();
        let last = AtomicI64::new(0);
        let at = 1_000 * S;
        // (Link last updated at `link`, the title's screen at `title`)
        let mode = |now: i64, link: i64, title: Option<i64>| {
            let since = Some(now - link);
            let held = held_by(true, since, now, &last, || title, || Some(game_over), || unreachable!("the manager"));
            mode_of(true, since, false, false, false, held)
        };
        let died = at - 95 * S;
        assert_eq!(mode(at, died, None), Mode::Paused, "the game over screen up 95 s");
        assert_eq!(mode(at + S, died, Some(at + S)), Mode::Title, "to the title, the game over pause still set");
        assert_eq!(mode(at + 11 * S, died, Some(at + S)), Mode::Title, "10 s on, the title's screen not updated since");
        assert_eq!(last.load(Ordering::Relaxed), 0, "and no wait after the hold");
        let loaded = at + 20 * S;
        assert_eq!(
            mode(loaded + 95 * S, loaded, Some(at + S)),
            Mode::Paused,
            "a save loaded from the title since: its game over screen up 95 s holds it"
        );
    }

    #[test]
    fn the_pause_manager_is_read_only_when_it_can_decide_the_mode() {
        // (Every state read, each frame's storage poll among them, would read the pause manager's table: only a map whose
        // Link has not updated for nearly IN_MAP_NS needs it, from RESUME_NS before, so that a hold let go then is seen.)
        let last = AtomicI64::new(0);
        let reads = std::cell::Cell::new(0);
        let held = |has_map: bool, since: Option<i64>| {
            let read = || {
                reads.set(reads.get() + 1);
                Some(crate::pause::PauseType::Game.bit())
            };
            held_by(has_map, since, 1_000 * IN_MAP_NS, &last, || None, read, || true)
        };
        for (has_map, since) in
            [(true, Some(0)), (true, Some(IN_MAP_NS - RESUME_NS - 1)), (false, Some(10 * IN_MAP_NS)), (true, None)]
        {
            assert!(!held(has_map, since), "{has_map} {since:?}");
        }
        assert_eq!(reads.get(), 0, "not read while it decides nothing");
        assert!(held(true, Some(IN_MAP_NS - RESUME_NS)));
        assert_eq!(reads.get(), 1);
    }

    #[test]
    fn without_the_pause_manager_only_the_pause_screen_holds_the_game() {
        // (A panel's page (the map, Key Items, Threads of Time) updates where the pause menu is not up: it is no pause.)
        use crate::layout::menus::{KEY_ITEMS_VTABLE, PANEL_FRAME_VTABLE, PAUSE_SCREEN_VTABLE, THREADS_VTABLE};
        use std::sync::atomic::Ordering;
        let _alone = crate::menus::PAUSE_TESTS.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        fake::reset();
        locations::reset();
        let now = 1;
        fake::set_now(now);
        crate::menus::forget_screens();
        HELD_NS.store(0, Ordering::Relaxed);
        assert!(crate::pause::types().is_none());
        for screen in [PANEL_FRAME_VTABLE, KEY_ITEMS_VTABLE, THREADS_VTABLE] {
            crate::menus::note_screen(screen);
            assert!(!held_still(true, Some(IN_MAP_NS), now), "screen {screen:#x}");
        }
        crate::menus::note_screen(PAUSE_SCREEN_VTABLE);
        assert!(held_still(true, Some(IN_MAP_NS), now), "the pause screen");
        crate::menus::forget_screens();
        HELD_NS.store(0, Ordering::Relaxed);
    }

    #[test]
    fn hours_are_the_seconds_modulo_a_day() {
        assert_eq!(hours_of(0), 0.0);
        assert_eq!(hours_of(43_200), 12.0);
        assert_eq!(hours_of(86_400 + 3_600), 1.0);
        assert_eq!(hours_of(-3_600), 23.0);
    }

    #[test]
    fn the_clock_is_read_only_through_the_games_method() {
        const SLOT: u64 = 0x8000_0000;
        const WORLD: u64 = 0x8001_0000;
        const CLOCK: u64 = 0x8002_0000;
        const VTABLE: u64 = 0x8003_0000;
        const RECORD: u64 = 0x8004_0000;
        fake::reset();
        locations::reset();
        for a in [SLOT, WORLD, CLOCK, VTABLE, RECORD] {
            fake::map(a, 0x1000);
        }
        locations::set(Location::state_world, SLOT);
        fake::write_u64(SLOT, SLOT + 0x100);
        fake::write_u64(SLOT + 0x100, WORLD);
        fake::write_u64(WORLD + 0x578, CLOCK);
        fake::write_u64(CLOCK, VTABLE);
        fake::write_u64(VTABLE + 0x30, 0x8100_0000);
        fake::write_u64(CLOCK + 0xd48, RECORD);
        fake::write_u32(RECORD + 8 + 0x20, 6 * 3600);
        fake::write_u32(RECORD + 8 + 0x50, 18 * 3600);
        assert_eq!(hours(), None, "the build names no clock method");
        locations::set(Location::state_worldClockTime, 0x8100_0000);
        assert_eq!(hours(), Some(6.0));
        fake::write(RECORD + 9, &[2]);
        assert_eq!(hours(), Some(18.0), "the flags' bit 1: the later time");
        fake::write_u64(VTABLE + 0x30, 0x8100_0004);
        assert_eq!(hours(), None, "a clock of another class");
    }

    #[test]
    fn an_event_is_eventmgrs_pointer() {
        const SLOT: u64 = 0x8000_0000;
        fake::reset();
        locations::reset();
        assert_eq!(event(), None, "no EventMgr named");
        fake::map(SLOT, 0x1000);
        locations::set(Location::state_eventMgr, SLOT);
        fake::write_u64(SLOT, SLOT + 0x100);
        fake::write_u64(SLOT + 0x100, SLOT + 0x200);
        assert_eq!(event(), Some(false));
        fake::write_u64(SLOT + 0x200 + 104, 0x1234_5678);
        assert_eq!(event(), Some(true));
        assert!(event_running());
    }
}
