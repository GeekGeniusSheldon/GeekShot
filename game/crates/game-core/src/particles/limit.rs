//! How many of the game's particle effects can play at once: the mod API's `content.particleLimit`. What was read of
//! the game: docs/dev/reference/particles.md#how-many-play-at-once.
//!
//! The game holds 512 in three places, each made once at its start: the slots of its particle system (a settings file),
//! the effect links' list (a number in its code, its memory from a heap of a fixed size, another file), and, inside its
//! effect module, the list of the effects it updates in a frame: past that an effect stands still.
//!
//! Two typed patches raise the files ([`limit_patches`]). The rest follows the slots the game read from its file:
//!
//! - `particles.list` ([`on_list`], once): the module's memory is asked for longer, with room for a list after it.
//! - `particles.listStart` ([`on_list_start`], once a frame): the list's two counters start past the module's end, so
//!   the game's own writer and readers, which all go by them, use that room.
//! - `particles.listFull` ([`on_list_full`]): the list is full at that room's end, not at 512. Asked past entry 511.
//! - `particles.links` ([`on_links`], once): the links' list is made for as many effects, never more than the list
//!   above and the heap have room for.
//!
//! With the game's own files nothing changes: the first and the last answer the game's numbers, the third is never
//! asked, and the second is one call out of the lifted code a frame, for a load and a compare.

use std::sync::atomic::{AtomicBool, AtomicU32, Ordering, fence};

use game_sites::SiteCx;

use crate::layout::fixes::heap;
use crate::layout::particles as at;
use crate::mem;

/// The effects the game itself can play at once.
pub const LIMIT_OWN: u32 = 512;
/// The most `content.particleLimit` takes, and the most any list here is raised to: as many as were seen working in the
/// game. The memory of that many effects can pass the game's list of ended ones, which `particles.ended` keeps whole.
pub const LIMIT_MOST: u32 = 1024;
/// The sites the limit needs, each of them: without one, effects past 512 would not play, or not move, or their memory
/// could run past the game's list of it as they end.
pub const LIMIT_SITES: &[&str] =
    &["particles.list", "particles.listStart", "particles.listFull", "particles.links", "particles.ended"];

/// The entries there is room for after the effect module, 0 while the game's own list is used.
static ROOM: AtomicU32 = AtomicU32::new(0);
/// The game's own list was cleared (it is never written once the other is used, and the game does not clear it).
static CLEARED: AtomicBool = AtomicBool::new(false);

/// Whether this build places every site the limit needs.
#[must_use]
pub fn limit_available() -> bool {
    LIMIT_SITES.iter().all(|s| game_sites::placed(s))
}

/// The settings file of the game's particle system, and the one that sizes its modules' heaps (in KB).
const CONFIG: &str = "gsys/ParticleConfigParam/Main.gsys__ParticleConfigParam.bgyml";
const HEAPS: &str = "System/HeapSize/Product.Nin_Ounce_NVN2.HeapDef.byml.zs";
/// What the effect module's heap holds beside the links' list, in KB, with a margin: the game's 2,048 is this and its
/// own 512 effects at 1 KB each (904 bytes: an event, an executor and two containers).
const HEAP_REST_KB: u32 = 1536;

/// The typed patches for at least `count` effects: the particle system's slots, and the heap the links' list is in.
#[must_use]
pub fn limit_patches(count: u32) -> [String; 2] {
    let one = |target: &str, path: &str, least: u32| {
        format!(
            r#"{{"target": "{target}", "ops": [{{"op": "set", "path": "{path}", "value": {{"$atLeast": {least}}}}}]}}"#
        )
    };
    [one(CONFIG, "MaxEmitterSet", count), one(HEAPS, "Heaps/Effect/Size", count.saturating_add(HEAP_REST_KB))]
}

/// `particles.list` (once, as the game makes its effect module): room for a list after it, one entry a slot.
pub(crate) fn on_list(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let slots = at::SETTINGS_SLOTS.read(g.x(at::LIST_SETTINGS_REG)).unwrap_or(0).min(LIMIT_MOST);
    let raised = slots > LIMIT_OWN && g.w(at::LIST_SIZE_REG) == at::MODULE_SIZE;
    if raised {
        g.set_w(at::LIST_SIZE_REG, at::MODULE_SIZE + slots * at::LIST_ENTRY);
    }
    CLEARED.store(false, Ordering::Relaxed);
    ROOM.store(if raised { slots } else { 0 }, Ordering::Release);
    0
}

/// `particles.listStart` (each frame, the list's counters just zeroed, before it is marked ready): both start at the
/// first entry past the module. The readers' first, so none can take an entry of the game's own list in between.
///
/// The game marks the list ready before it fills it, and counts an entry before it writes it: a job that is there first
/// stops at an empty entry. So the new room, which nothing else has written, is emptied before the first frame.
pub(crate) fn on_list_start(cx: &mut SiteCx<'_, '_>) -> i32 {
    let room = ROOM.load(Ordering::Acquire);
    if room == 0 {
        return 0;
    }
    let module = cx.guest().x(at::LIST_MODULE_REG);
    if !CLEARED.swap(true, Ordering::Relaxed) {
        let _ = mem::write_bytes(module, at::LIST, &[0; (LIMIT_OWN * at::LIST_ENTRY) as usize]);
        let new = [0; (LIMIT_MOST * at::LIST_ENTRY) as usize];
        let _ = mem::write_bytes(module, at::MODULE_SIZE.into(), &new[..(room * at::LIST_ENTRY) as usize]);
    }
    let _ = at::LIST_NEXT.write(module, at::LIST_FIRST);
    fence(Ordering::Release);
    let _ = at::LIST_COUNT.write(module, at::LIST_FIRST);
    0
}

/// `particles.listFull` (an entry past 511 is about to be left out; w8 its number): non-zero leaves it out.
pub(crate) fn on_list_full(cx: &mut SiteCx<'_, '_>) -> i32 {
    let room = ROOM.load(Ordering::Relaxed);
    let entry = cx.guest().w(at::LIST_INDEX_REG);
    i32::from(room == 0 || entry.wrapping_sub(at::LIST_FIRST) >= room)
}

/// The events the links' list is made for: the particle `system`'s slots when that is more than the game's `own`, as
/// far as the update list's `room` and the `heap` go.
fn links(system: u64, heap_at: u64, room: u32, own: u32) -> u32 {
    let slots = at::SYSTEM_SLOTS.read(system).unwrap_or(0);
    let kb = u32::try_from(heap::SIZE.read(heap_at).unwrap_or(0) >> 10).unwrap_or(u32::MAX);
    own.max(slots.min(room).min(kb.saturating_sub(HEAP_REST_KB)))
}

/// `particles.links` (once, as the game makes its effect links).
pub(crate) fn on_links(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let (own, room) = (g.w(at::LINKS_COUNT_REG), ROOM.load(Ordering::Acquire));
    let heap_at = at::INIT_HEAP.read(g.x(at::LINKS_INIT_REG)).unwrap_or(0);
    let n = links(g.x(at::LINKS_SYSTEM_REG), heap_at, room, own);
    if n != own {
        g.set_w(at::LINKS_COUNT_REG, n);
    }
    if room != 0 {
        host_sys::log::info(&format!("game: particle effects: up to {n} at once (the game's own: {own})"));
        if n < room {
            host_sys::log::info(&format!(
                "game: particle effects: {room} were asked for, but the game's Effect heap has room for {n} \
                 (Heaps/Effect/Size of {HEAPS})"
            ));
        }
    }
    0
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::fake;
    use std::sync::{Mutex, MutexGuard, PoisonError};

    const SETTINGS: u64 = 0x4000_0000;
    const MODULE: u64 = 0x4001_0000;
    const SYSTEM: u64 = 0x4002_0000;
    const INIT: u64 = 0x4003_0000;
    const HEAP: u64 = 0x4004_0000;

    /// The tests share the statics, as the game's one module does.
    static ONE: Mutex<()> = Mutex::new(());

    fn game(slots: u32, heap_kb: u64) -> MutexGuard<'static, ()> {
        let one = ONE.lock().unwrap_or_else(PoisonError::into_inner);
        fake::reset();
        for a in [SETTINGS, SYSTEM, INIT, HEAP] {
            fake::map(a, 0x1000);
        }
        fake::map(MODULE, 0x4000);
        assert!(at::SETTINGS_SLOTS.write(SETTINGS, slots));
        assert!(at::SYSTEM_SLOTS.write(SYSTEM, slots));
        assert!(at::INIT_HEAP.write(INIT, HEAP));
        assert!(heap::SIZE.write(HEAP, heap_kb << 10));
        one
    }

    fn run(site: &str, set: &[(usize, u64)]) -> (i32, guest::Ctx) {
        let mut regs = guest::Ctx::zeroed();
        for (r, v) in set {
            regs.x[*r] = *v;
        }
        let answer = crate::engine::run_site(site, &mut regs);
        (answer, regs)
    }

    /// The module's size asked for, and the count the links' list is made for.
    fn start() -> (u64, u64) {
        let (a, made) = run("particles.list", &[(at::LIST_SETTINGS_REG, SETTINGS), (at::LIST_SIZE_REG, 7016)]);
        let (b, linked) = run(
            "particles.links",
            &[(at::LINKS_SYSTEM_REG, SYSTEM), (at::LINKS_INIT_REG, INIT), (at::LINKS_COUNT_REG, 512)],
        );
        assert_eq!((a, b), (0, 0));
        assert_eq!((made.x[at::LIST_SETTINGS_REG], linked.x[at::LINKS_SYSTEM_REG]), (SETTINGS, SYSTEM));
        (made.x[at::LIST_SIZE_REG], linked.x[at::LINKS_COUNT_REG])
    }

    fn full(entry: u64) -> bool {
        run("particles.listFull", &[(at::LIST_INDEX_REG, entry)]).0 != 0
    }

    #[test]
    fn the_games_own_files_change_nothing() {
        let _one = game(512, 2048);
        assert_eq!(start(), (7016, 512));
        assert!(at::LIST_COUNT.write(MODULE, 0u32) && at::LIST_NEXT.write(MODULE, 0u32));
        run("particles.listStart", &[(at::LIST_MODULE_REG, MODULE)]);
        assert_eq!((at::LIST_COUNT.read(MODULE), at::LIST_NEXT.read(MODULE)), (Some(0), Some(0)));
        assert!(full(512), "the game's own test stands");
    }

    #[test]
    fn a_raise_gives_the_update_list_room_past_the_module() {
        let _one = game(1024, 2560);
        assert_eq!(start(), (7016 + 1024 * 8, 1024));
        assert!(mem::write_bytes(MODULE, at::LIST, &[0xaa; 512 * 8]));
        assert!(mem::write_bytes(MODULE, 7016, &[0xaa; 1024 * 8 + 8]));
        run("particles.listStart", &[(at::LIST_MODULE_REG, MODULE)]);
        assert_eq!((at::LIST_COUNT.read(MODULE), at::LIST_NEXT.read(MODULE)), (Some(874), Some(874)));
        assert_eq!(at::LIST + 874 * 8, 7016, "the first entry is the first byte past the module");
        let mut old = [1u8; 512 * 8];
        assert!(mem::read_bytes(MODULE, at::LIST, &mut old));
        assert!(old.iter().all(|b| *b == 0), "nothing stale left in the game's own list");
        let mut new = [1u8; 1024 * 8 + 8];
        assert!(mem::read_bytes(MODULE, 7016, &mut new));
        assert!(new[..1024 * 8].iter().all(|b| *b == 0), "an entry not written yet is empty: a job there first stops");
        assert_eq!(new[1024 * 8..], [0xaa; 8], "and nothing past the room is touched");
        assert!(!full(874) && !full(874 + 1023), "every entry the module's memory has room for");
        assert!(full(874 + 1024) && full(512), "and no other");
        // (the next frame: the counters again, the old list not cleared a second time)
        assert!(mem::write_bytes(MODULE, at::LIST, &[0xaa; 8]) && at::LIST_COUNT.write(MODULE, 0u32));
        run("particles.listStart", &[(at::LIST_MODULE_REG, MODULE)]);
        assert_eq!((mem::read(MODULE, at::LIST), at::LIST_COUNT.read(MODULE)), (Some(0xaau8), Some(874)));
        // (a module made again with the game's own slots: the game's own list)
        assert!(at::SETTINGS_SLOTS.write(SETTINGS, 512u32) && at::SYSTEM_SLOTS.write(SYSTEM, 512u32));
        assert_eq!(start(), (7016, 512));
        assert!(at::LIST_COUNT.write(MODULE, 0u32));
        run("particles.listStart", &[(at::LIST_MODULE_REG, MODULE)]);
        assert_eq!(at::LIST_COUNT.read(MODULE), Some(0));
        assert!(full(512));
    }

    #[test]
    fn the_links_list_is_never_made_for_more_than_there_is_room_for() {
        for (slots, heap_kb, want) in [
            (1024, 2048, 512),     // a mod's patch of the slots alone: the heap has no room for more
            (1024, 2236, 700),     // a heap raised less than the slots
            (1 << 20, 8192, 1024), // past the most
            (64, 2560, 512),       // fewer slots: the list as it was
        ] {
            let _one = game(slots, heap_kb);
            assert_eq!(start().1, want, "{slots} slots, {heap_kb} KB");
        }
        let _one = game(1024, 2560);
        ROOM.store(0, Ordering::Relaxed);
        let (_, r) = run(
            "particles.links",
            &[(at::LINKS_SYSTEM_REG, SYSTEM), (at::LINKS_INIT_REG, INIT), (at::LINKS_COUNT_REG, 512)],
        );
        assert_eq!(r.x[at::LINKS_COUNT_REG], 512, "no longer update list: effects past 512 would not move");
        assert_eq!(links(0, 0, 1024, 512), 512, "nothing that can be read");
    }

    #[test]
    fn a_module_of_another_size_is_left_alone() {
        let _one = game(1024, 2560);
        let (_, r) = run("particles.list", &[(at::LIST_SETTINGS_REG, SETTINGS), (at::LIST_SIZE_REG, 7000)]);
        assert_eq!((r.x[at::LIST_SIZE_REG], ROOM.load(Ordering::Relaxed)), (7000, 0));
    }

    #[test]
    fn the_patches_raise_the_slots_and_the_heap() {
        let [slots, heap] = limit_patches(1024);
        assert!(slots.contains(r#""path": "MaxEmitterSet", "value": {"$atLeast": 1024}"#), "{slots}");
        assert!(heap.contains(r#""path": "Heaps/Effect/Size", "value": {"$atLeast": 2560}"#), "{heap}");
    }
}
