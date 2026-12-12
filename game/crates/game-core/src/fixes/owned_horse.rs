//! A held owned horse whose copy was torn down is released before the scene load waits on it (owned.horseWait).
//!
//! Registering a horse (EventCopyAndRegisterOwnedHorse) makes a copy of its actor, keeps the copy's handle in the
//! owned horse manager's slot and marks the copy held. At the next map change the copy is torn down with the map, but
//! nothing of the game's releases the handle: the manager's update acts on a made one only, its unregister needs a
//! flag the copy does not set, and its reset is not reached. The scene load's step that waits for the manager's horses
//! (SeqExecuteOwnedHorseWaitCreateHorses) counts a handle in a teardown state as pending, so the load waited for ever
//! (child Link with young Epona registered, a mod's). At the wait's check, a slot whose handle is torn down is
//! released the way the reset releases it (actors.handleRelease, with 1), and the copy marked free (-1) as the reset
//! and the unregister do; the wait then sees the slot empty, and the load goes on. Only a handle whose actor is gone
//! (states 8 and 9, [`layout::STATES_GONE`]) is released; one still being torn down (7) is left for the next poll.
//! Adult Epona in normal play has no copy, and is not touched.
//!
//! What keeps the slot steady: the hook runs at the wait's entry, on the scene load's thread, before the wait itself
//! reads the slot, and does what the game's own reset (f_832bbee0) does: read the slot and release it with no manager
//! lock (the register, f_832bd500, takes the manager's mutex at +32; the reset and the unregister do not). The handle's
//! own state change is under the handles' lock and the handle's, inside the release, which reads the slot again and
//! checks the state again there. A register racing the scene load's wait is not a case the game itself guards against.

use std::sync::atomic::{AtomicU32, Ordering};

use game_sites::{SiteCx, SiteFn};
use guest::GuestCtx;

use crate::call;
use crate::layout::fixes::owned_horse as layout;
use crate::locations::Location;

/// Whether a handle in `state` (its first word) is one whose actor is torn down: the slot is to be released.
#[must_use]
pub fn torn_down(state: u32) -> bool {
    layout::STATES_GONE.contains(&(state & layout::STATE_MASK))
}

/// The slots of `manager` whose handle is torn down, released: how many were. `manager` not the owned horse
/// manager, or a build that names no `actors.ownedHorseVtable`, releases nothing.
pub fn release_torn_down(c: &mut impl call::Caller, manager: u64) -> u32 {
    let vtable = Location::actors_ownedHorseVtable.addr();
    if manager == 0 || vtable == 0 || layout::VTABLE_FIELD.read(manager) != Some(vtable) {
        return 0;
    }
    let mut released = 0;
    for off in [layout::HANDLE_FIRST, layout::HANDLE_SECOND] {
        let handle = crate::mem::read_ptr(manager, off).unwrap_or(0);
        let Some(state) = (handle != 0).then(|| layout::HANDLE_STATE.read(handle)).flatten() else { continue };
        if !torn_down(state) {
            continue;
        }
        if !matches!(call::fixes::handle_release(c, manager + off, layout::RELEASE_ARG), Ok(true)) {
            continue;
        }
        if off == layout::HANDLE_FIRST {
            let _ = layout::HELD.write(manager, layout::HELD_FREE);
        }
        released += 1;
        tell(state & layout::STATE_MASK);
    }
    released
}

/// The log line of a release, the first 8.
fn tell(state: u32) {
    static TOLD: AtomicU32 = AtomicU32::new(0);
    if TOLD.fetch_add(1, Ordering::Relaxed) < 8 {
        host_sys::log::info(&format!("game: owned horse: released a handle observed in teardown state {state}"));
    }
}

fn wait_site(g: &mut GuestCtx<'_>) -> i32 {
    let manager = g.x(layout::MANAGER_REG);
    release_torn_down(g, manager);
    0
}

pub(crate) fn on_owned_horse_wait(cx: &mut SiteCx<'_, '_>) -> i32 {
    wait_site(cx.guest())
}

/// This module's engine callbacks, by site (for `engine::install`).
pub(crate) const ENGINE_CALLBACKS: &[(&str, SiteFn)] = &[("owned.horseWait", on_owned_horse_wait)];

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::call::CallResult;
    use host_sys::fake;

    use crate::locations::fake as locations;

    const MGR: u64 = 0x8000_1000;
    const HANDLE: u64 = 0x8000_2000;
    const HANDLE2: u64 = 0x8000_3000;
    const RELEASE: u64 = 0x8100_0000;
    const VTABLE: u64 = 0x84bc_1b28;

    /// The manager with a held copy whose handle is in `state`, and a release that lets go of a handle in 8 or 9
    /// only, clearing its slot, as f_80b4fa30 does.
    fn held(state: u32) -> guest::Ctx {
        fake::reset();
        fake::map(MGR, 0x400);
        fake::map(HANDLE, 0x40);
        fake::map(HANDLE2, 0x40);
        fake::write_u64(MGR, VTABLE);
        locations::set(Location::actors_ownedHorseVtable, VTABLE);
        fake::write_u64(MGR + layout::HANDLE_FIRST, HANDLE);
        fake::write_u32(MGR + layout::HELD.offset(), 0);
        fake::write_u32(HANDLE, 0x0005_0000 | state);
        locations::set(Location::actors_handleRelease, RELEASE);
        fake::add_function(RELEASE, |a| {
            let h = u64::from_le_bytes(fake::read(a[0], 8).try_into().unwrap());
            let state = u32::from_le_bytes(fake::read(h, 4).try_into().unwrap()) & 0xffff;
            if a[1] != 1 || !(state == 8 || state == 9) {
                return CallResult::default();
            }
            fake::write_u64(a[0], 0);
            CallResult { x0: 1, ..CallResult::default() }
        });
        guest::Ctx::zeroed()
    }

    fn slot() -> u64 {
        slot_at(layout::HANDLE_FIRST)
    }

    fn slot_at(off: u64) -> u64 {
        u64::from_le_bytes(fake::read(MGR + off, 8).try_into().unwrap())
    }

    fn held_word() -> i32 {
        i32::from_le_bytes(fake::read(MGR + layout::HELD.offset(), 4).try_into().unwrap())
    }

    #[test]
    fn only_the_gone_states_8_and_9_are_released() {
        let torn: Vec<u32> = (0..16).filter(|&s| torn_down(s)).collect();
        assert_eq!(torn, [8, 9]);
        assert!(torn_down(0x0003_0009), "the state is the low 16 bits");
        assert!(!torn_down(0x0009_0003));
    }

    #[test]
    fn a_torn_down_held_copy_is_released_and_the_slot_freed() {
        let mut raw = held(9);
        let mut g = GuestCtx::new(&mut raw);
        assert_eq!(release_torn_down(&mut g, MGR), 1);
        assert_eq!(slot(), 0, "the wait sees no handle: done");
        assert_eq!(held_word(), layout::HELD_FREE);
        assert!(fake::log_lines().iter().any(|(_, l)| l.contains("teardown state 9")));
    }

    #[test]
    fn a_state_8_handle_is_let_go_too() {
        let mut raw = held(8);
        let mut g = GuestCtx::new(&mut raw);
        assert_eq!(release_torn_down(&mut g, MGR), 1);
        assert_eq!(slot(), 0);
        assert_eq!(held_word(), layout::HELD_FREE);
    }

    #[test]
    fn a_torn_down_second_slot_is_released_and_the_held_copy_kept() {
        let mut raw = held(5);
        fake::write_u64(MGR + layout::HANDLE_SECOND, HANDLE2);
        fake::write_u32(HANDLE2, 0x0002_0009);
        let mut g = GuestCtx::new(&mut raw);
        assert_eq!(release_torn_down(&mut g, MGR), 1);
        assert_eq!(slot(), HANDLE, "the live first slot stays");
        assert_eq!(slot_at(layout::HANDLE_SECOND), 0, "the torn-down second slot is released");
        assert_eq!(held_word(), 0, "the held copy is the first slot's: kept");
    }

    #[test]
    fn a_made_live_or_tearing_down_copy_is_left_alone() {
        for state in [0, 3, 4, 5, 6, 7, 10, 11] {
            let mut raw = held(state);
            let mut g = GuestCtx::new(&mut raw);
            assert_eq!(release_torn_down(&mut g, MGR), 0, "state {state}");
            assert_eq!(slot(), HANDLE);
            assert_eq!(held_word(), 0);
        }
    }

    #[test]
    fn a_release_declined_keeps_the_slot_for_the_next_poll() {
        let mut raw = held(9);
        fake::add_function(RELEASE, |_| CallResult::default());
        let mut g = GuestCtx::new(&mut raw);
        assert_eq!(release_torn_down(&mut g, MGR), 0);
        assert_eq!(slot(), HANDLE);
        assert_eq!(held_word(), 0);
    }

    #[test]
    fn another_object_or_none_is_left_alone() {
        let mut raw = held(9);
        fake::write_u64(MGR, VTABLE + 8);
        let mut g = GuestCtx::new(&mut raw);
        assert_eq!(release_torn_down(&mut g, MGR), 0);
        assert_eq!(release_torn_down(&mut g, 0), 0);
        assert_eq!(slot(), HANDLE);
    }

    #[test]
    fn a_build_without_the_manager_vtable_is_left_alone() {
        let mut raw = held(9);
        locations::set(Location::actors_ownedHorseVtable, 0);
        let mut g = GuestCtx::new(&mut raw);
        assert_eq!(release_torn_down(&mut g, MGR), 0);
        assert_eq!(slot(), HANDLE);
    }

    #[test]
    fn every_callback_names_a_site_of_the_def() {
        for (site, _) in ENGINE_CALLBACKS {
            assert!(game_sites::SiteId::by_name(site).is_some(), "{site}");
        }
    }
}
