//! A play session's plumbing: the save trace and the Transition autosave, whether a map loads, and when Link's update
//! last ran; and the opening sites, where the mods' skipped events answer.
//!
//! # The new-game opening (build e0f3ccfa)
//!
//! `Sequence/Opening.module.ainb` asks for the events `Opening_Introduction` and `Opening_LoadingKokiriForest`
//! (`SeqOneShotRequestEvent`, `f_80d9a820`: the event's name is the pointer at the request's arg + 6800, the site
//! opening.request). `Opening_Introduction`'s flowchart writes the state on both of its paths: the clock at 6:00,
//! Meet_DekuTree's challenge Step01, the forest terrain pin, then an EventTransition to the timeline `Dm_Kokiri_0030`.
//! Its own skip query (`IsEventSkipedMostRecent`, `f_80de6cb0`, the site opening.skipQuery) then takes the short
//! edge: Navi warped to the position that edge names, the in-game music, Navi's talked flag, the camera handed back,
//! and an autosave. `Opening_LoadingKokiriForest`'s flowchart plays the timeline `Dm_Kokiri_0000` and then waits until
//! the forest's map has loaded. Neither timeline writes save data. Meet_DekuTree is a later flow, not one of these.
//!
//! Skip opening (the Skip title screen mod's row) is two of the mods' skipped events ([`crate::skips`]): the request
//! is still sent, so the flowchart applies that short edge; the timelines are not started (`f_83b5bfb0` is their only
//! starter, the EventTransition at `0x80eaba00`, the site opening.timeline): leaving bit 0 of the timeline player's
//! `+0xf25` clear makes that caller take its own exit, which finishes the action node. The skip query is answered yes
//! only while one of the skipped requests is the latest. The arm drops at the request of any other event, and once
//! Link updates with no event playing.

use std::sync::atomic::{AtomicI64, Ordering};
use std::sync::{Mutex, OnceLock};

use game_sites::SiteCx;
use guest::GuestCtx;
use host_sys::log;

use crate::flags::GameData;
use crate::layout::session as layout;
use crate::locations::Location;
use crate::mem;

// ---- the game's settings read here ----

/// Whether Transition autosave is on: the Debug tab's Autosave (`autosave:`, its old option number 59), read from the
/// game's settings snapshot at each save request, so no knob can be left unset; on with no snapshot yet (the game's
/// own autosave as Link crosses between maps, as shipped). Off, the save manager's requests of it are dropped.
#[must_use]
pub fn transition_autosave() -> bool {
    host_sys::settings_link::now().is_none_or(|s| s.autosave != 0)
}

// ---- the opening sites ----

/// opening.request (entry): the mods' skips observe the request; the function goes on.
pub(crate) fn on_opening_request(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let _ = crate::skips::site(g, crate::skips::SiteMode::Request);
    0
}

/// opening.timeline (entry, can return): non-zero leaves the timeline unstarted (a mod's skip).
pub(crate) fn on_opening_timeline(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    i32::from(crate::skips::site(g, crate::skips::SiteMode::Timeline) == Some(true))
}

/// opening.skipQuery (entry, can return): non-zero answers the query (x0 set by the mods' skips).
pub(crate) fn on_opening_skip_query(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    i32::from(crate::skips::site(g, crate::skips::SiteMode::SkipQuery) == Some(true))
}

// ---- Debug > Skip cinematics (event.skip) ----

const EVENT_SKIP_GRACE_NS: i64 = 750_000_000;

/// How many reasons for not skipping the log says in a run, each once (the rest go unsaid).
const EVENT_SKIP_TOLD_MAX: usize = 32;

/// The longest event name the log writes out (a name the game's events have: letters, digits and `_`).
const EVENT_NAME_LOGGED_MAX: usize = 64;

/// What the site read for its event player's name, for the log's notes only (the skip takes the name as before).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum NameRead {
    /// No event player (x23 is 0).
    NoPlayer,
    /// The event player's name pointer reads 0.
    NoPointer,
    /// The pointer, or a byte it points at, cannot be read.
    Unreadable,
    /// No end (a 0 byte) in the first 79 bytes.
    Unterminated,
    /// Bytes that are not UTF-8, up to a 0.
    NotUtf8,
    /// Bytes that are not UTF-8, and a byte after them that cannot be read.
    UnreadableNotUtf8,
    /// Bytes that are not UTF-8, and no end (a 0 byte) in the first 79.
    UnterminatedNotUtf8,
    /// A whole name (possibly empty).
    Read,
}

#[derive(Default)]
struct EventSkipState {
    seen_player: u64,
    seen_start_ns: i64,
    seen_name: String,
    logged_name: String,
    /// Whether the log said the setting is on and its site reached (once a run).
    reached: bool,
    /// What the log said was not skipped, each once a run: an event's name, or a reason with no name (no event player,
    /// no name, a name not read whole, one not of an event name's form).
    told: Vec<String>,
}

impl EventSkipState {
    fn reset(&mut self) {
        self.seen_player = 0;
        self.seen_start_ns = 0;
        self.seen_name.clear();
    }
}

static EVENT_SKIP: Mutex<EventSkipState> = Mutex::new(EventSkipState {
    seen_player: 0,
    seen_start_ns: 0,
    seen_name: String::new(),
    logged_name: String::new(),
    reached: false,
    told: Vec::new(),
});

/// Whether the skip takes a name for a cutscene it skips: a `Dm_*` name, not a map change's `Dm_SY_BancChange*` (the
/// name as taken: whole, or the UTF-8 bytes read before a read stopped). The log's notes follow the same rule.
fn event_skip_cutscene(name: &str) -> bool {
    name.starts_with("Dm_") && !name.starts_with("Dm_SY_BancChange")
}

/// Pure decision helper for `on_event_skip`: enforces gameplay state, `Dm_*` filtering
/// (excluding `Dm_SY_BancChange*`), and a frame-rate-independent 750 ms fade-in grace period.
fn event_skip_step(
    state: &mut EventSkipState,
    enabled: bool,
    in_game: bool,
    player: u64,
    name: &str,
    now_ns: i64,
) -> (bool, bool) {
    if !enabled || !in_game {
        state.reset();
        return (false, false);
    }
    if !event_skip_cutscene(name) {
        return (false, false);
    }
    if state.seen_player != player || state.seen_name != name {
        state.seen_player = player;
        state.seen_name.clear();
        state.seen_name.push_str(name);
        state.seen_start_ns = now_ns;
    }
    if now_ns - state.seen_start_ns < EVENT_SKIP_GRACE_NS {
        return (false, false);
    }
    let newly_logged = if state.logged_name != name {
        state.logged_name.clear();
        state.logged_name.push_str(name);
        true
    } else {
        false
    };
    (true, newly_logged)
}

/// Whether a name has an event name's form, the only names the log writes out: 1 to 64 letters, digits and `_` (so no
/// other guest text, and no line break, reaches the log).
fn event_name_form(name: &str) -> bool {
    (1..=EVENT_NAME_LOGGED_MAX).contains(&name.len()) && name.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_')
}

/// The log's lines for one pass of the site with the setting on, in a game, when it does not skip: the first such pass
/// of a run says the site is reached (so a run with the setting on and no such line had no pass of the site that got
/// past the setting and the game's state), and a reason not to skip says itself once a run (the same event name twice,
/// or two nameless passes for one reason, say it once). The reasons: no event player, no name pointer, a name not read
/// whole (unreadable, no end, not UTF-8), an empty name, a name not of an event name's form (not written out), not a
/// cutscene's `Dm_*`, a map change's `Dm_SY_BancChange*`. A name the skip takes for a cutscene (`event_skip_cutscene`,
/// a read cut short included) is in its grace period here and gives no reason (the reach line may still come). At most
/// 32 reasons a run; nothing is allocated for one already said or past the cap.
fn event_skip_notes(state: &mut EventSkipState, player: u64, read: NameRead, name: &str) -> Vec<String> {
    let mut out = Vec::new();
    if !state.reached {
        state.reached = true;
        out.push("cinematic skip: on, and the game reaches its site (event.skip)".to_owned());
    }
    if event_skip_cutscene(name) {
        return out;
    }
    let named = read == NameRead::Read && event_name_form(name);
    let why = match read {
        NameRead::NoPlayer => "the site has no event player",
        NameRead::NoPointer => "its event player has no name pointer",
        NameRead::Unreadable => "its event player's name cannot be read",
        NameRead::Unterminated => "its event player's name has no end within 79 bytes",
        NameRead::NotUtf8 => "its event player's name is not UTF-8",
        NameRead::UnreadableNotUtf8 => "its event player's name cannot be read, and the bytes before are not UTF-8",
        NameRead::UnterminatedNotUtf8 => "its event player's name has no end within 79 bytes, and is not UTF-8",
        NameRead::Read if name.is_empty() => "its event player has no name",
        NameRead::Read if !named => "its event player's name is not an event name (not written out)",
        NameRead::Read if !name.starts_with("Dm_") => "not a cutscene (Dm_*)",
        NameRead::Read if name.starts_with("Dm_SY_BancChange") => "a map change's",
        NameRead::Read => return out,
    };
    // (the key: the event's name, or the reason when no name is written out; a reason has spaces, a name none)
    let key = if named { name } else { why };
    if state.told.len() >= EVENT_SKIP_TOLD_MAX || state.told.iter().any(|k| k == key) {
        return out;
    }
    state.told.push(key.to_owned());
    out.push(if named {
        format!("cinematic skip: {name} not skipped: {why}")
    } else {
        format!("cinematic skip: not skipped: {why} (event player {player:#x})")
    });
    out
}

/// An event player's name, read a byte at a time (`byte(i)`, `None` where it cannot be read) into `name`: the bytes up to
/// a 0, a failed read or 79 of them, when they are UTF-8 (`name` left empty otherwise); and what the read found.
fn event_name_read(byte: impl Fn(u64) -> Option<u8>, name: &mut String) -> NameRead {
    let mut buf = [0u8; 80];
    let mut len = 0;
    let mut end = NameRead::Unterminated;
    for (i, at) in buf.iter_mut().enumerate().take(79) {
        let Some(b) = byte(i as u64) else {
            end = NameRead::Unreadable;
            break;
        };
        if b == 0 {
            end = NameRead::Read;
            break;
        }
        *at = b;
        len = i + 1;
    }
    match std::str::from_utf8(&buf[..len]) {
        Ok(s) => {
            name.push_str(s);
            end
        }
        Err(_) => match end {
            NameRead::Unreadable => NameRead::UnreadableNotUtf8,
            NameRead::Unterminated => NameRead::UnterminatedNotUtf8,
            _ => NameRead::NotUtf8,
        },
    }
}

/// event.skip (`f_83b6b870+0x6f0`): when Debug > Skip cinematics is enabled during gameplay,
/// sets bit 2 of `w8` after a 750 ms fade-in grace period so EventManager skips `Dm_*` cutscenes.
pub(crate) fn on_event_skip(cx: &mut SiteCx<'_, '_>) -> i32 {
    let enabled = host_sys::settings_link::now().is_some_and(|s| s.skip_cinematics != 0);
    let in_game = crate::state::read().is_some_and(|s| s.mode != crate::state::Mode::Title);
    let player = cx.guest().x(23);
    let mut name = String::new();
    // (what was read, for the log's notes; the name the skip takes is as before: the bytes up to a 0, a failed read
    // or 79 of them, when they are UTF-8)
    let mut read = NameRead::NoPlayer;
    if enabled && in_game && player != 0 {
        read = match mem::read::<u64>(player, 8) {
            None => NameRead::Unreadable,
            Some(0) => NameRead::NoPointer,
            Some(name_ptr) => event_name_read(|i| mem::read::<u8>(name_ptr, i), &mut name),
        };
    }
    let now_ns = host_sys::time::now_ns();
    let (skip, newly_logged, notes) = {
        let mut st = EVENT_SKIP.lock().unwrap_or_else(|e| e.into_inner());
        let (skip, newly_logged) = event_skip_step(&mut st, enabled, in_game, player, &name, now_ns);
        let notes =
            if enabled && in_game && !skip { event_skip_notes(&mut st, player, read, &name) } else { Vec::new() };
        (skip, newly_logged, notes)
    };
    for line in notes {
        log::info(&line);
    }
    if skip {
        let x8 = cx.guest().x(8);
        cx.guest().set_x(8, x8 | 4);
        if newly_logged {
            log::info(&format!("cinematic skip: {name} triggered EventManager skip"));
        }
    }
    0
}

// ---- the save requests ----

/// Whether `HOS_GAME_TRACE_SAVES` is on: each save request logged, read once.
fn trace_saves() -> bool {
    static ON: OnceLock<bool> = OnceLock::new();
    *ON.get_or_init(|| host_sys::paths::switch_on("HOS_GAME_TRACE_SAVES"))
}

/// Whether a save request is the Transition autosave's, which the setting may drop: asked through the save manager's
/// queueing call (`caller`, the site's LR) from one of the transition's sites (`parent`, kept on the stack) with its
/// reason (w1), and mode 0 (w2).
#[must_use]
pub fn is_transition_autosave(caller: u64, parent: u64, reason: u32, mode: u32) -> bool {
    caller != 0
        && caller == layout::save_queue_caller()
        && mode == 0
        && layout::transition_sites().iter().any(|&(site, r)| site != 0 && site == parent && r == reason)
}

/// Who is told of a save request that goes on, beside the item service and the game watch: the script mods'
/// storage, from [`crate::engine::Wiring`] at the start. Any thread; it must be cheap.
static SAVE_LISTENER: OnceLock<fn()> = OnceLock::new();

/// The start's wiring taken ([`crate::engine::install`]).
pub(crate) fn wire(w: crate::engine::Wiring) {
    let _ = SAVE_LISTENER.set(w.save_request);
}

/// save.request (`hos_game_trace_save`): a save request before the save manager queues it, traced, and dropped when it
/// is the Transition autosave and that is off (`true`: dropped, x0 = 0). One that goes on is told to the item service,
/// the game watch and the API's storage.
pub fn trace_save(g: &mut GuestCtx<'_>) -> bool {
    let caller = g.lr();
    let parent = if caller != 0 && caller == layout::save_queue_caller() {
        layout::SAVE_PARENT.read(g.sp()).unwrap_or(0)
    } else {
        0
    };
    let trace = trace_saves();
    if trace {
        log::info(&format!(
            "save trace: reason={} mode={} caller={caller:#x} request_site={:#x}",
            g.w(1),
            g.w(2),
            if parent != 0 { parent } else { caller }
        ));
    }
    if is_transition_autosave(caller, parent, g.w(1), g.w(2)) && !transition_autosave() {
        if trace {
            log::info("save trace: transition autosave suppressed");
        }
        g.set_x(0, 0);
        return true;
    }
    // (the game's save moment: the script mods' storage, the item service's grants given before it are in this save,
    // and longshot/game's saveWriting at the next frame)
    if let Some(f) = SAVE_LISTENER.get() {
        f();
    }
    crate::items::note_save();
    crate::watch::note_save();
    false
}

/// save.request (entry, can return): non-zero drops the request (x0 = 0 set by [`trace_save`]).
pub(crate) fn on_save_request(cx: &mut SiteCx<'_, '_>) -> i32 {
    i32::from(trace_save(cx.guest()))
}

// ---- loading, and Link seen ----

/// Whether the game is loading a map (`hos_game_loading`): GameDataMgr's `Sequence_IsLoadingBanc`; `false` before
/// GameDataMgr is made or without the flag. Any thread: one byte of the game's, read.
#[must_use]
pub fn loading() -> bool {
    GameData::current().and_then(|m| m.bool(layout::SEQ_IS_LOADING_BANC)) == Some(true)
}

/// Link's update counts as now for this long after it ran.
pub const PLAYER_SEEN_NS: i64 = 250_000_000;

/// When Link's update last ran (the host's clock), 0 never.
static PLAYER_SEEN: AtomicI64 = AtomicI64::new(0);

/// Link's update ran now (from the player's update: [`crate::debug::player_update`]).
pub fn note_player_seen() {
    PLAYER_SEEN.store(host_sys::time::now_ns(), Ordering::Release);
}

/// When Link's update last ran (`hos_game_player_seen_ns`, the Discord status's), `None` never.
#[must_use]
pub fn player_seen_ns() -> Option<i64> {
    let t = PLAYER_SEEN.load(Ordering::Acquire);
    (t != 0).then_some(t)
}

/// Whether Link's update ran within [`PLAYER_SEEN_NS`] (`hos_game_player_seen`: Skip title's wait for play, the
/// flight's double jump).
#[must_use]
pub fn player_seen() -> bool {
    player_seen_ns().is_some_and(|t| host_sys::time::now_ns() - t < PLAYER_SEEN_NS)
}

/// Whether the record at `actor` is Link's (`hos_game_is_player`): its class, which the life component shares, read
/// from the tables for the running build (the named location `rules.lifeVtable`; measured on the Deck on 2026-12-15,
/// where a player record named "Player" carries 0x84b4d468 on build b2881798 and 0x84b6c460 on e0f3ccfa), and a
/// resource named "Player". Other actors are of this class too, which is why the name is checked as well; on a build
/// whose tables were not read there is no class to compare and no player is recognised.
#[must_use]
pub fn is_player(actor: u64) -> bool {
    let class = Location::rules_lifeVtable.addr();
    if class == 0 || mem::read::<u64>(actor, 0) != Some(class) {
        return false;
    }
    let Some(resource) = layout::PLAYER_RESOURCE.read_ptr(actor) else { return false };
    layout::RESOURCE_NAME_HEAD.read(resource) == Some(layout::RESOURCE_NAME_HEAD_IS)
        && layout::RESOURCE_NAME_TAIL.read(resource) == Some(layout::RESOURCE_NAME_TAIL_IS)
        && layout::RESOURCE_NAME_END.read(resource) == Some(0)
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::fake;

    const MEM: u64 = 0x8000_0000;

    #[test]
    fn only_the_transition_autosave_is_dropped() {
        // (one build's places, named in its table and set here as the game's start sets them)
        use crate::locations::Location;
        const QUEUE: u64 = 0x80bc_7764;
        const FROM_BEFORE: u64 = 0x80bc_7710;
        const FROM_AFTER: u64 = 0x80bc_7864;
        const FROM_SEQUENCE: u64 = 0x832a_9764;
        crate::locations::fake::set(Location::saves_queueCaller, QUEUE);
        crate::locations::fake::set(Location::saves_transitionSiteReason6, FROM_BEFORE);
        crate::locations::fake::set(Location::saves_transitionSiteReason2, FROM_AFTER);
        crate::locations::fake::set(Location::saves_transitionSiteReason1, FROM_SEQUENCE);
        assert!(is_transition_autosave(QUEUE, FROM_BEFORE, 6, 0));
        assert!(is_transition_autosave(QUEUE, FROM_AFTER, 2, 0));
        assert!(is_transition_autosave(QUEUE, FROM_SEQUENCE, 1, 0));
        assert!(!is_transition_autosave(QUEUE, FROM_BEFORE, 2, 0), "another reason from that site");
        assert!(!is_transition_autosave(QUEUE, FROM_BEFORE, 6, 1), "a mode other than 0");
        assert!(!is_transition_autosave(0x8000_0000, FROM_BEFORE, 6, 0), "through another caller");
    }

    #[test]
    fn a_build_naming_none_of_those_places_matches_no_request() {
        // (a build whose table names none reads every one as 0: two missing places must not match each other, and a
        // request seen through some other caller must not be read as one of them either)
        crate::locations::fake::reset();
        assert!(!is_transition_autosave(0, 0, 6, 0));
        assert!(!is_transition_autosave(0x8000_0000, 0, 6, 0));
        assert!(!is_transition_autosave(0, 0x8000_0000, 6, 0));
    }

    #[test]
    fn autosave_off_in_the_settings_drops_the_transition_autosave() {
        use host_sys::settings_abi::LsSettings;
        use host_sys::settings_link::apply;
        let with = |autosave: i32| -> &'static LsSettings {
            Box::leak(Box::new(LsSettings { autosave, ..LsSettings::new(1) }))
        };
        apply(with(0), with(0));
        assert!(!transition_autosave(), "Autosave: Off");
        apply(with(1), with(1));
        assert!(transition_autosave());
    }

    #[test]
    fn link_is_the_player_record_named_player() {
        use crate::locations::fake as locations;
        fake::reset();
        fake::map(MEM, 0x1000);
        let actor = MEM;
        let resource = MEM + 0x100;
        let class = 0x8f00_1000;
        locations::set(Location::rules_lifeVtable, class);
        fake::write_u64(actor, class);
        fake::write_u64(actor + layout::PLAYER_RESOURCE.offset(), resource);
        fake::write(resource + layout::RESOURCE_NAME_HEAD.offset(), b"Player\0");
        assert!(is_player(actor));
        // the class is the running build's: a record of another class reads as no player until that build's entry is the
        // one set, and a build whose tables were not read recognises no player at all
        locations::set(Location::rules_lifeVtable, 0x8f00_2000);
        assert!(!is_player(actor), "the other build's class word");
        fake::write_u64(actor, 0x8f00_2000);
        assert!(is_player(actor), "the second build reads with its own class word");
        locations::set(Location::rules_lifeVtable, 0);
        assert!(!is_player(actor), "a build whose tables were not read recognises no player");
        // and the class is shared with other actors, so the name is what picks Link out
        locations::set(Location::rules_lifeVtable, class);
        fake::write_u64(actor, class);
        fake::write(resource + layout::RESOURCE_NAME_HEAD.offset(), b"Players");
        assert!(!is_player(actor), "a longer name");
    }

    #[test]
    fn event_skip_says_once_why_an_event_is_not_skipped() {
        use NameRead::*;
        let mut st = EventSkipState::default();
        assert_eq!(
            event_skip_notes(&mut st, 0, NoPlayer, ""),
            [
                "cinematic skip: on, and the game reaches its site (event.skip)",
                "cinematic skip: not skipped: the site has no event player (event player 0x0)"
            ]
        );
        assert!(event_skip_notes(&mut st, 0, NoPlayer, "").is_empty(), "each said once");
        assert_eq!(
            event_skip_notes(&mut st, 0x500, Read, ""),
            ["cinematic skip: not skipped: its event player has no name (event player 0x500)"]
        );
        for (read, why) in [
            (NoPointer, "its event player has no name pointer"),
            (Unreadable, "its event player's name cannot be read"),
            (Unterminated, "its event player's name has no end within 79 bytes"),
            (NotUtf8, "its event player's name is not UTF-8"),
        ] {
            assert_eq!(
                event_skip_notes(&mut st, 0x500, read, "Npc_Partial"),
                [format!("cinematic skip: not skipped: {why} (event player 0x500)")],
                "a name not read whole is never written out, nor taken for an event's (a Dm_ one: in its grace)"
            );
        }
        assert_eq!(
            event_skip_notes(&mut st, 0x500, Read, "Npc_Hylia_001"),
            ["cinematic skip: Npc_Hylia_001 not skipped: not a cutscene (Dm_*)"]
        );
        assert_eq!(
            event_skip_notes(&mut st, 0x500, Read, "Dm_SY_BancChangeArrive_01"),
            ["cinematic skip: Dm_SY_BancChangeArrive_01 not skipped: a map change's"]
        );
        assert!(
            event_skip_notes(&mut st, 0x600, Read, "Npc_Hylia_001").is_empty(),
            "a name said once, whoever plays it"
        );
        // (other guest text, a line break in it or not: only the reason, never the text)
        for text in ["a\ncinematic skip: forged", "Npc Hylia", &"N".repeat(65)] {
            let lines = event_skip_notes(&mut st, 0x500, Read, text);
            assert!(lines.iter().all(|l| !l.contains(text) && !l.contains('\n')), "{lines:?}");
        }
        assert!(
            event_skip_notes(&mut st, 0x500, Read, "Dm_HrlCastle_0000").is_empty(),
            "a cutscene waits its grace silently"
        );
        for k in 0..40 {
            let _ = event_skip_notes(&mut st, 0x500, Read, &format!("Npc_{k}"));
        }
        assert_eq!(st.told.len(), EVENT_SKIP_TOLD_MAX, "the lines stop after a few");
    }

    #[test]
    fn a_name_read_cut_short_says_why_it_stopped_even_when_not_utf8() {
        // (a read that stops at an unreadable byte, or after 79 bytes, of bytes that are not UTF-8: the note names
        // both, the stop and the encoding)
        for (bytes, stop) in [(vec![0xff, 0xfe], "cannot be read"), (vec![0xff; 100], "has no end within 79 bytes")] {
            let mut name = String::new();
            let read = event_name_read(|i| bytes.get(i as usize).copied(), &mut name);
            assert!(name.is_empty(), "no name taken from bytes not UTF-8");
            let mut st = EventSkipState { reached: true, ..Default::default() };
            let lines = event_skip_notes(&mut st, 0x500, read, &name);
            assert!(lines.len() == 1 && lines[0].contains(stop) && lines[0].contains("not UTF-8"), "{stop}: {lines:?}");
        }
        // (whole reads are as before)
        let mut name = String::new();
        assert_eq!(event_name_read(|i| b"Dm_Kokiri\0".get(i as usize).copied(), &mut name), NameRead::Read);
        assert_eq!(name, "Dm_Kokiri");
        let mut name = String::new();
        assert_eq!(event_name_read(|i| [0xff, 0].get(i as usize).copied(), &mut name), NameRead::NotUtf8);
        let mut name = String::new();
        assert_eq!(event_name_read(|i| b"Dm_K".get(i as usize).copied(), &mut name), NameRead::Unreadable);
        assert_eq!(name, "Dm_K", "the skip takes the bytes read, as before");
    }

    #[test]
    fn a_cutscene_name_read_cut_short_waits_its_grace_silently() {
        // (a name cut short but UTF-8, `Dm_...`: the skip takes it for a cutscene and waits its grace; the notes say
        // nothing then, as for a whole one)
        for (read, name) in
            [(NameRead::Unreadable, "Dm_K".to_owned()), (NameRead::Unterminated, format!("Dm_{}", "K".repeat(76)))]
        {
            let mut st = EventSkipState { reached: true, ..Default::default() };
            assert_eq!(event_skip_step(&mut st, true, true, 0x500, &name, 0), (false, false), "in its grace");
            assert!(event_skip_notes(&mut st, 0x500, read, &name).is_empty(), "{read:?}: silent in the grace");
        }
        // (one the skip does not take, cut short, still says why)
        let mut st = EventSkipState { reached: true, ..Default::default() };
        let lines = event_skip_notes(&mut st, 0x500, NameRead::Unreadable, "Npc_K");
        assert!(lines.len() == 1 && lines[0].contains("cannot be read"), "{lines:?}");
    }

    #[test]
    fn event_skip_respects_grace_period_and_filters() {
        let mut st = EventSkipState::default();
        // Disabled or title screen never skips.
        assert_eq!(event_skip_step(&mut st, false, true, 0x500, "Dm_HrlCastle_0000", 1_000_000_000), (false, false));
        assert_eq!(event_skip_step(&mut st, true, false, 0x500, "Dm_HrlCastle_0000", 2_000_000_000), (false, false));
        // Non-cinematic events (Dm_SY_BancChange*, Npc_*) are ignored even after >750 ms.
        assert_eq!(
            event_skip_step(&mut st, true, true, 0x500, "Dm_SY_BancChangeArrive_01", 3_000_000_000),
            (false, false)
        );
        assert_eq!(event_skip_step(&mut st, true, true, 0x500, "Npc_Hylia_001", 4_000_000_000), (false, false));
        // 60 FPS simulation: waits 750 ms before skipping.
        let mut t = 5_000_000_000i64;
        for _ in 0..45 {
            assert_eq!(event_skip_step(&mut st, true, true, 0x500, "Dm_HrlCastle_0000", t), (false, false));
            t += 16_666_667;
        }
        assert_eq!(event_skip_step(&mut st, true, true, 0x500, "Dm_HrlCastle_0000", t), (true, true));
        // 120 FPS simulation reusing the same EventPlayer* for a new cutscene resets grace period.
        for _ in 0..90 {
            assert_eq!(event_skip_step(&mut st, true, true, 0x500, "Dm_Kokiri_0000", t), (false, false));
            t += 8_333_333;
        }
        t += 8_333_333;
        assert_eq!(event_skip_step(&mut st, true, true, 0x500, "Dm_Kokiri_0000", t), (true, true));
    }
}
