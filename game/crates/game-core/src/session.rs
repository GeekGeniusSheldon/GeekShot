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

use std::sync::OnceLock;
use std::sync::atomic::{AtomicI64, Ordering};

use game_sites::SiteCx;
use guest::GuestCtx;
use host_sys::log;

use crate::flags::GameData;
use crate::layout::session as layout;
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

// ---- the save requests ----

/// Whether `HOS_GAME_TRACE_SAVES` is on: each save request logged, read once.
fn trace_saves() -> bool {
    static ON: OnceLock<bool> = OnceLock::new();
    *ON.get_or_init(|| host_sys::paths::switch("HOS_GAME_TRACE_SAVES").is_some_and(|v| switch_on(&v)))
}

/// A switch's value read as the switches' one rule (`env_on`): "", "0", "false", "off" or "no" (any case, spaces
/// around it not counted) is off; anything else on.
#[must_use]
pub fn switch_on(value: &str) -> bool {
    let v = value.trim_matches([' ', '\t']).to_ascii_lowercase();
    !matches!(v.as_str(), "" | "0" | "false" | "off" | "no")
}

/// Whether a save request is the Transition autosave's, which the setting may drop: asked through the save manager's
/// queueing call (`caller`, the site's LR) from one of the transition's sites (`parent`, kept on the stack) with its
/// reason (w1), and mode 0 (w2).
#[must_use]
pub fn is_transition_autosave(caller: u64, parent: u64, reason: u32, mode: u32) -> bool {
    caller == layout::SAVE_QUEUE_CALLER && mode == 0 && layout::TRANSITION_SITES.contains(&(parent, reason))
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
    let parent = if caller == layout::SAVE_QUEUE_CALLER { layout::SAVE_PARENT.read(g.sp()).unwrap_or(0) } else { 0 };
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

/// Whether the record at `actor` is Link's (`hos_game_is_player`): the player's vtable, which other actors share, and
/// a resource named "Player".
#[must_use]
pub fn is_player(actor: u64) -> bool {
    if mem::read::<u64>(actor, 0) != Some(layout::PLAYER_VTABLE) {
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
        assert!(is_transition_autosave(0x80bc_7764, 0x80bc_7710, 6, 0));
        assert!(is_transition_autosave(0x80bc_7764, 0x80bc_7864, 2, 0));
        assert!(is_transition_autosave(0x80bc_7764, 0x832a_9764, 1, 0));
        assert!(!is_transition_autosave(0x80bc_7764, 0x80bc_7710, 2, 0), "another reason from that site");
        assert!(!is_transition_autosave(0x80bc_7764, 0x80bc_7710, 6, 1), "a mode other than 0");
        assert!(!is_transition_autosave(0x8000_0000, 0x80bc_7710, 6, 0), "through another caller");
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
    fn switches_read_as_env_on() {
        for off in ["", "0", " off ", "FALSE", "No"] {
            assert!(!switch_on(off), "{off:?}");
        }
        for on in ["1", "yes", "anything"] {
            assert!(switch_on(on), "{on:?}");
        }
    }

    #[test]
    fn link_is_the_player_record_named_player() {
        fake::reset();
        fake::map(MEM, 0x1000);
        let actor = MEM;
        let resource = MEM + 0x100;
        fake::write_u64(actor, layout::PLAYER_VTABLE);
        fake::write_u64(actor + layout::PLAYER_RESOURCE.offset(), resource);
        fake::write(resource + layout::RESOURCE_NAME_HEAD.offset(), b"Player\0");
        assert!(is_player(actor));
        fake::write(resource + layout::RESOURCE_NAME_HEAD.offset(), b"Players");
        assert!(!is_player(actor), "a longer name");
        fake::write_u64(actor, 0x1234);
        assert!(!is_player(actor));
    }
}
