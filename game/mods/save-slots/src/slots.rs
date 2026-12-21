//! More slots: the caption manager made for N slots, the slot choosers over them, a saved slot's caption refreshed
//! past the 6th, and the save cards drawn for each save they show.
//!
//! The game keeps 6 slots (Master Quest's: the same 6 as `slot_06` to `slot_11`). Its caption manager, what Continue,
//! Load and the save list show of each slot, is one 0xb8-byte object with two arrays of 6 record pointers inside it
//! (normal at +8, Master Quest at +72: `{num i32, max i32, ptrs}`). Its records are made later, one per place up to
//! `max`, and the lists are as long as `max`. So the manager is allocated 16 bytes a slot bigger
//! (`save.captionMgrSize`) and, once constructed, both arrays point into that tail with N places
//! (`save.captionMgrMade`). Each quest has its own array and folder mapping.
//!
//! The list shows its entries on 6 reused cards; a card's base, hearts, Autosave badge and screenshot are drawn into a
//! texture by a capture pane once, so a card reused for a 7th save kept the 1st's picture. The game re-arms a layout's
//! captures with `f_8045b200` (`saves.rearmCaptures`), as another card's fill does at its end; `save.cardFill` does the
//! same for each save card as it is filled.

use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering};

use game_core::call;
use game_core::layout::fixes::heap as hl;
use game_core::locations::Location;
use game_core::mem;
use game_sites::SiteCx;
use guest::{GameFn, GuestCtx};

use crate::choose::{self, AutoReq, Now, Rec};
use crate::config::{self, Boot};
use crate::layout as l;
use crate::log;
use game_core::lock;

pub mod power;

// ---- the caption manager, made for N slots (engine callbacks: the game makes it as it boots)

/// `save.captionMgrSize` (replace `mov w0, #0xb8`): the size the manager is allocated with, room for two arrays of N
/// pointers after it when the run has more slots. The instruction's work is done here in every case.
pub fn on_caption_mgr_size(cx: &mut SiteCx<'_, '_>) -> i32 {
    let made_for = config::made(Boot::read());
    // (a manager made again in one run — a return to the title — starts the records' heaps over, as a boot does)
    reset_caption_heaps();
    let extra = u64::try_from(made_for).unwrap_or(0) * 16;
    cx.guest().set_x(0, l::MGR_SIZE + extra);
    0
}

/// `save.captionMgrMade` (replace `mov x0, x20`, after the constructor): both arrays pointed into the tail, N places
/// each. The instruction's work (x0 = x20) is done here in every case.
pub fn on_caption_mgr_made(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let mgr = g.x(20);
    g.set_x(0, mgr);
    let n = config::made_for();
    if n == 0 || mgr == 0 {
        return 0;
    }
    let n = n as u64;
    let tail = mgr + l::MGR_SIZE;
    let cleared = (0..2 * n).all(|i| mem::write::<u64>(tail, 8 * i, 0));
    let pointed = cleared
        && mem::write::<u64>(mgr, l::MGR_NORMAL + 8, tail)
        && mem::write::<u32>(mgr, l::MGR_NORMAL + 4, n as u32)
        && mem::write::<u64>(mgr, l::MGR_MQ + 8, tail + 8 * n)
        && mem::write::<u32>(mgr, l::MGR_MQ + 4, n as u32);
    if !pointed {
        log::say(format!("save slots: the caption manager's arrays could not be pointed at {n} places: the game's 6"));
        return 0;
    }
    log::say(format!(
        "save slots: the caption manager holds {n} slots (autosaves {}; manual saves in the rest)",
        config::auto_limit()
    ));
    0
}

// ---- a caption heap for the records the game had no room for (#3509)

/// The game's create (`f_809df710`), the heap its records' "CaptionData" is made in, and the name it is given: kept
/// from the records' creation for the load site, which makes the heaps of records whose saves load. The creation
/// writes them (Release), on the boot's thread, before any record's save loads on the game's worker.
static CREATE: AtomicU64 = AtomicU64::new(0);
static PARENT: AtomicU64 = AtomicU64::new(0);
static NAME: AtomicU64 = AtomicU64::new(0);
/// The records made so far (the normal loop first, then Master Quest's): which quest a creation is.
static MADE: AtomicU32 = AtomicU32::new(0);
/// The extra heaps made at the records' creation, normal and Master Quest's free ones, and the first free room seen
/// there (before any of them).
static EXTRA_NORMAL: AtomicU32 = AtomicU32::new(0);
static EXTRA_MQ: AtomicU32 = AtomicU32::new(0);
static FREE_BEFORE: AtomicU64 = AtomicU64::new(NO_FREE);
/// The slots of each quest that hold a save on disk ([`saved_in`]: bit `slot`, normal then Master Quest), read once a
/// run at its first record's creation: those records' heaps come before the unused ones' (BeanBot L3).
static SAVED: [AtomicU64; 2] = [AtomicU64::new(0), AtomicU64::new(0)];
/// Whether this run's saves on disk were read.
static SCANNED: AtomicBool = AtomicBool::new(false);
/// Whether the load site's line was said, and whether each site's refusal line was said, this run.
static LOAD_SAID: AtomicBool = AtomicBool::new(false);
static BOOT_REFUSED: AtomicBool = AtomicBool::new(false);
static LOAD_REFUSED: AtomicBool = AtomicBool::new(false);

/// No free room was read (the value [`FREE_BEFORE`] starts at, and what a refused read leaves).
const NO_FREE: u64 = u64::MAX;

/// Clears what the records' creation fills in this run: called as the game makes its caption manager (the boot does,
/// and a manager made again starts its counts over). The create, parent and name are not cleared: they are read
/// until the new run's first record creation writes them again, and that creation runs with the manager (one boot
/// function makes both). Clearing them here would leave the load site with nothing if the records did not run.
fn reset_caption_heaps() {
    MADE.store(0, Ordering::Relaxed);
    EXTRA_NORMAL.store(0, Ordering::Relaxed);
    EXTRA_MQ.store(0, Ordering::Relaxed);
    FREE_BEFORE.store(NO_FREE, Ordering::Relaxed);
    LOAD_SAID.store(false, Ordering::Relaxed);
    BOOT_REFUSED.store(false, Ordering::Relaxed);
    LOAD_REFUSED.store(false, Ordering::Relaxed);
    SCANNED.store(false, Ordering::Relaxed);
    for q in &SAVED {
        q.store(0, Ordering::Relaxed);
    }
}

/// The slots of each quest that hold a save in `profile` (a `save/<user>` folder): bit `slot` of `[normal, Master
/// Quest]` for each `slot_NN` folder with its `progress.sav` and `caption.sav` (the file list's loadable save, as the
/// title skip reads it), numbered as the mod's folders are ([`api::save_start::quest_slot`]).
#[must_use]
pub fn saved_in(profile: &Path) -> [u64; 2] {
    let mut saved = [0u64; 2];
    let Ok(dir) = std::fs::read_dir(profile) else { return saved };
    for p in dir.filter_map(Result::ok).map(|e| e.path()) {
        let folder = p.file_name().and_then(|n| n.to_str()).and_then(api::save_start::slot_number);
        let Some((mq, slot)) = folder.and_then(api::save_start::quest_slot) else { continue };
        if slot < 64 && api::title_skip::loadable(&p).is_some() {
            saved[usize::from(mq)] |= 1 << slot;
        }
    }
    saved
}

/// The run's saves on disk, read once (the account mounted by the game); none when there is
/// none or it cannot be read.
fn scan_saves() {
    if SCANNED.swap(true, Ordering::Relaxed) {
        return;
    }
    let profile =
        host_sys::paths::dir(host_sys::paths::Dir::Saves).map(|root| root.join("save").join(api::save_start::ACCOUNT));
    let saved = profile.map_or([0; 2], |p| saved_in(&p));
    for (q, v) in SAVED.iter().zip(saved) {
        q.store(v, Ordering::Relaxed);
    }
}

/// Whether `slot` of a quest holds a save on disk, and how many of the records made after it do (the normal loop's
/// later slots and all of Master Quest's, or Master Quest's later ones), from `saved` ([`saved_in`]).
#[must_use]
pub fn saves_around(saved: [u64; 2], mq: bool, slot: u32) -> (bool, u32) {
    let bit = |v: u64, s: u32| s < 64 && v >> s & 1 != 0;
    let after = |v: u64| if slot >= 63 { 0 } else { v >> (slot + 1) };
    let quest = saved[usize::from(mq)];
    let later = after(quest).count_ones() + if mq { 0 } else { saved[1].count_ones() };
    (bit(quest, slot), later)
}

/// Master Quest's free records ([`l::MQ_FREE`] of them) whose slot holds no save on disk, from `saved`
/// ([`saved_in`]): each of them is made after every normal record, so an unused normal record must leave room for
/// these before it takes its own (the user's order at the largest picture: MQ's first 13 funded before Normal's
/// unused records past 13, so a fresh Master Quest there still has 13). A free slot with a save is counted with the
/// saves ([`saves_around`]), not here.
#[must_use]
pub fn mq_free_left(saved: [u64; 2]) -> u32 {
    (0..l::MQ_FREE).filter(|s| saved[1] >> s & 1 == 0).count() as u32
}

/// The free room an extra heap at boot leaves its parent: the reserve ([`l::CAPTION_RESERVE`]) for a record that holds
/// a save; an unused one also leaves room for the heaps ahead of it (`later` of `need` each: the saves' records made
/// after it, and for a normal record also Master Quest's free ones, which are all made after it), so empty records
/// never take the room of a save or of Master Quest's free records (BeanBot L3). The game's own create had no room
/// for this one, so it has none for the later ones either: each of those needs an extra too.
#[must_use]
pub fn boot_reserve(saved: bool, later: u32, need: u64) -> u64 {
    if saved { l::CAPTION_RESERVE } else { l::CAPTION_RESERVE.saturating_add(need.saturating_mul(u64::from(later))) }
}

/// Whether a parent heap keeps `reserve` after `need` more: where the extra heaps stop at a smaller output (the
/// README, "Caption heaps").
#[must_use]
pub fn room_for_extra(free: Option<u64>, need: u64, reserve: u64) -> bool {
    free.is_some_and(|f| f >= need.saturating_add(reserve))
}

/// Whether a record's creation is given a heap at boot: every normal record's, Master Quest's first [`l::MQ_FREE`] and
/// each one whose slot holds a save on disk (`saved`). Master Quest's others get one as a save made in play loads
/// ([`on_caption_heap_load`]), so only its saved slots take one. `slot` is the record's (`+4`): the loop's index, which
/// its init (`f_80bcff10`) writes before the create is called.
#[must_use]
pub fn gets_heap_at_boot(mq: bool, slot: u32, saved: bool) -> bool {
    !mq || slot < l::MQ_FREE || saved
}

/// The parent of a heap: GameUI's is ModuleSystem, one level up as `game_core::fixes::heap_retry::walk_parents`
/// walks it. `None` when it cannot be read or is the heap itself.
fn heap_parent(parent: u64) -> Option<u64> {
    let up = hl::PARENT.read(parent)?;
    (up != 0 && up != parent).then_some(up)
}

/// A heap's free room (its vtable's +0x80, `getFreeSize`), `None` when it cannot be read or called.
fn heap_free(g: &mut GuestCtx<'_>, heap: u64) -> Option<u64> {
    let vt = mem::read_ptr(heap, 0)?;
    let f = hl::VT_FREE_SIZE.read(vt)?;
    if f == 0 || !GameFn(f).exists() {
        return None;
    }
    let lr = g.lr();
    call::fixes::heap_free_size(g, f, heap, lr).ok()
}

/// The game's create run with `args` (x0 to x5 as the site's `bl` had them), its x0; 0 when the host refused the
/// call (a heap was not made: the size must not be taken for one).
fn run_create(g: &mut GuestCtx<'_>, create: u64, args: [u64; 6]) -> u64 {
    for (i, v) in args.iter().enumerate() {
        g.set_x(i, *v);
    }
    if g.run(GameFn(create)).is_err() {
        g.set_x(0, 0);
        return 0;
    }
    g.x(0)
}

/// The game's heap create called for `rec` in `parent` (its argument frame, the name's, built below the stack and the
/// call run on it, its registers put back), the heap stored in the record (`+0x20`, as the game's caller stores it):
/// whether it was made and stored.
fn create_heap(g: &mut GuestCtx<'_>, create: u64, rec: u64, parent: u64, name: u64) -> bool {
    let size = mem::read::<u64>(rec, l::REC_PICTURE).unwrap_or(0);
    if size == 0 {
        return false;
    }
    let frame = (g.sp() & !0xf).wrapping_sub(l::FRAME_BELOW);
    if !mem::write::<u64>(frame, 0, name) {
        return false;
    }
    let opts = guest::CallOpts { sp: frame, lr: Some(g.lr()), ..guest::CallOpts::default() };
    let Ok(r) = g.call_with(GameFn(create), opts, &[size.saturating_add(l::CAPTION_EXTRA), frame, parent, 8, 1, 0])
    else {
        return false;
    };
    r.x0 != 0 && mem::write::<u64>(rec, l::REC_CAPTION_HEAP, r.x0)
}

/// `save.captionHeap` (replace `bl f_809df710` at f_80bd1590 + 0x1a8; x19 the record, x0 the size, x1 the name's
/// pointer, one word as the game's call has it, x2 the parent heap): the game's own create first, as the call did, so
/// the records it has room for are as on `main`; when it returns null, the heap made in the parent's parent (GameUI's
/// is ModuleSystem) while it keeps the reserve ([`boot_reserve`]: the saves' records first, then Master Quest's free
/// ones before normal's unused records past the game's 13). A normal record gets one;
/// Master Quest's first [`l::MQ_FREE`] and those whose slot holds a save on disk too, its others as a save made in play
/// loads ([`on_caption_heap_load`]). The heap is left in x0, where the game's next
/// instruction (`str x0, [x19, #0x20]`) stores it in the record.
pub fn on_caption_heap(cx: &mut SiteCx<'_, '_>) -> i32 {
    let create = cx.callee();
    let made_for = if config::on() { config::made_for() } else { 0 };
    caption_heap(cx.guest(), create, made_for);
    0
}

/// [`on_caption_heap`]'s work, with the create and the run's slots as its callback found them (0: the run is the
/// game's own; the tests call it with a fake create).
fn caption_heap(g: &mut GuestCtx<'_>, create: u64, made_for: i32) {
    let rec = g.x(19);
    let args = [g.x(0), g.x(1), g.x(2), g.x(3), g.x(4), g.x(5)];
    let made = run_create(g, create, args);
    if made_for <= 0 || rec == 0 {
        return;
    }
    // (what the load site needs, on the game's worker later: the create, the heap its records are made in, and the
    // name's text)
    CREATE.store(create, Ordering::Release);
    PARENT.store(args[2], Ordering::Release);
    if let Some(name) = mem::read::<u64>(args[1], 0) {
        NAME.store(name, Ordering::Release);
    }
    let n = made_for.max(1) as u32;
    let mq = MADE.fetch_add(1, Ordering::Relaxed) >= n;
    scan_saves();
    // (the record's init, f_80bcff10, wrote the creation loop's index into +4 just before this create)
    let slot = mem::read::<u32>(rec, l::REC_SLOT).unwrap_or(u32::MAX);
    let on_disk = [SAVED[0].load(Ordering::Relaxed), SAVED[1].load(Ordering::Relaxed)];
    let (saved, later_saves) = saves_around(on_disk, mq, slot);
    // (an unused normal record also leaves room for Master Quest's free records, all made after the normal loop:
    // at the largest picture they come before normal's unused records past 13, so its last one is refused instead)
    let ahead = later_saves + if mq { 0 } else { mq_free_left(on_disk) };
    if made == 0
        && gets_heap_at_boot(mq, slot, saved)
        && let Some(up) = heap_parent(args[2])
    {
        let _allocation = caption_allocation();
        let need = args[0].saturating_add(l::HEAP_HEADER);
        let room = heap_free(g, up);
        let _ = FREE_BEFORE.compare_exchange(NO_FREE, room.unwrap_or(NO_FREE), Ordering::Relaxed, Ordering::Relaxed);
        if room_for_extra(room, need, boot_reserve(saved, ahead, need)) {
            let mut retry = args;
            retry[2] = up;
            if run_create(g, create, retry) != 0 {
                if mq {
                    EXTRA_MQ.fetch_add(1, Ordering::Relaxed);
                } else {
                    EXTRA_NORMAL.fetch_add(1, Ordering::Relaxed);
                }
            }
        } else if !BOOT_REFUSED.swap(true, Ordering::Relaxed) {
            log::say(
                "save slots: an extra caption heap was refused at boot (the reserve, or no free room was read) (#3509)"
                    .to_owned(),
            );
        }
    }
    // (the last record made: the run's summary, once; the load site's heaps come later, with their own line)
    if mq && slot == n - 1 {
        let before = FREE_BEFORE.load(Ordering::Relaxed);
        let after = heap_parent(args[2]).and_then(|up| heap_free(g, up));
        let mb = |v: u64| format!("{:.1} MB", v as f64 / f64::from(1 << 20));
        let before = if before == NO_FREE { "?".to_owned() } else { mb(before) };
        let after = after.map_or_else(|| "?".to_owned(), mb);
        log::say(format!(
            "save slots: extra caption heaps at boot: {} normal, {} Master Quest (its first {} and its saves); saves on disk, their records first: {} normal, {} Master Quest; ModuleSystem free {before} before, {after} after (#3509)",
            EXTRA_NORMAL.load(Ordering::Relaxed),
            EXTRA_MQ.load(Ordering::Relaxed),
            l::MQ_FREE,
            SAVED[0].load(Ordering::Relaxed).count_ones(),
            SAVED[1].load(Ordering::Relaxed).count_ones(),
        ));
    }
}

// Only caption workers share this lock. A worker waiting for another's
// guest call must give up its virtual core. Drop the lock before waiting
// to get a core back, then retry the record and reserve checks together.
fn caption_allocation() -> std::sync::MutexGuard<'static, ()> {
    use std::sync::{Mutex, TryLockError};
    static LOCK: Mutex<()> = Mutex::new(());
    loop {
        match LOCK.try_lock() {
            Ok(guard) => return guard,
            Err(TryLockError::Poisoned(err)) => return err.into_inner(),
            Err(TryLockError::WouldBlock) => {
                let away = host_sys::sched::vcore_away();
                drop(lock(&LOCK));
                if away {
                    host_sys::sched::vcore_back();
                }
            }
        }
    }
}

/// `save.captionHeapLoad` (f_80bce850's entry, x0 the record): a record that holds a save but has no caption heap (a
/// Master Quest save made in play, or one the reserve stopped) gets one in the same parent, while it keeps the reserve, before the
/// picture step reads it (#3509). The step runs afterwards, with the record in x0 and the caller's x30 as it had them.
/// A record's save loads at boot and again as a save refreshes it in play (the same step), so this runs whenever a
/// record with a save and no heap is read.
pub fn on_caption_heap_load(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let rec = g.x(0);
    let lr = g.lr();
    if config::on() && config::made_for() > 0 {
        caption_heap_load(g, rec);
    }
    // (the game's picture step runs as it had them: x0 the record, x30 the caller's return address)
    g.set_x(0, rec);
    g.set_x(30, lr);
    0
}

/// [`on_caption_heap_load`]'s work for `rec`, with the create, parent and name the records' creation kept.
fn caption_heap_load(g: &mut GuestCtx<'_>, rec: u64) {
    let _allocation = caption_allocation();
    if rec == 0 || has_caption_heap(rec) || !mem::read::<u8>(rec, l::REC_USABLE).is_some_and(|u| u & 1 != 0) {
        return;
    }
    // (one run's three values: the boot's creation wrote them together and nothing resets them, so these loads see
    // the same run's set; a manager made again rewrites all three with the new run's first record creation)
    let (create, parent, name) =
        (CREATE.load(Ordering::Acquire), PARENT.load(Ordering::Acquire), NAME.load(Ordering::Acquire));
    if create == 0 || parent == 0 || name == 0 {
        return;
    }
    let Some(up) = heap_parent(parent) else { return };
    let size = mem::read::<u64>(rec, l::REC_PICTURE).unwrap_or(0);
    let need = size.saturating_add(l::CAPTION_EXTRA).saturating_add(l::HEAP_HEADER);
    if size == 0 {
        return;
    }
    if !room_for_extra(heap_free(g, up), need, l::CAPTION_RESERVE_LOAD) {
        if !LOAD_REFUSED.swap(true, Ordering::Relaxed) {
            log::say(
                "save slots: a save's caption heap was refused as it loaded (the reserve, or no free room was read): its card stays blank (#3509)"
                    .to_owned(),
            );
        }
        return;
    }
    if create_heap(g, create, rec, up, name) && !LOAD_SAID.swap(true, Ordering::Relaxed) {
        let after = heap_free(g, up);
        log::say(format!(
            "save slots: a save's caption heap was made as it loaded, ModuleSystem free bytes {after:?} (#3509)"
        ));
    }
}

// ---- the records

/// The caption manager, as the list and the refresh reach it (`[[saves.captionRef]]`), 0 when there is none.
#[must_use]
pub fn caption_manager() -> u64 {
    mem::read_ptr(Location::saves_captionRef.addr(), 0).and_then(|r| mem::read_ptr(r, 0)).unwrap_or(0)
}

/// How many records of the manager's active array hold a save (the array is kept newest first, the empty records
/// after: the game sorts it as it loads and after each save), `None` when it cannot be read.
#[must_use]
pub fn saves_held(mgr: u64) -> Option<u32> {
    let (num, ptrs) = active_array(mgr)?;
    Some(
        (0..u64::from(num))
            .filter(|&i| {
                mem::read_ptr(ptrs, 8 * i).is_some_and(|r| mem::read::<u8>(r, l::REC_USABLE).unwrap_or(0) & 1 != 0)
            })
            .count() as u32,
    )
}

/// Whether the active array has a record with no save in it and a caption heap, a slot a new save can take (#3509: a
/// record without a heap draws a blank card), with room left for the autosaves ([`keeps_autosave_room`]); `None` when
/// the manager cannot be read.
#[must_use]
pub fn has_free(mgr: u64) -> Option<bool> {
    let (num, ptrs) = active_array(mgr)?;
    let room = caption_room(mgr)?;
    let (mut free, mut manual) = (false, 0);
    for i in 0..u64::from(num) {
        let Some(r) = mem::read_ptr(ptrs, 8 * i).filter(|&r| has_caption_heap(r)) else { continue };
        let Some(usable) = mem::read::<u8>(r, l::REC_USABLE).map(|u| u & 1 != 0) else { continue };
        free |= !usable;
        manual += usize::from(usable && mem::read::<u8>(r, l::REC_AUTOSAVE) != Some(1));
    }
    Some(free && keeps_autosave_room(manual, room as usize, num as usize, config::auto_limit()))
}

/// Whether one more manual save leaves the autosaves their room (#3509): with `room` of the `total` records with a
/// caption heap (0 < room < total), the manual saves among them stay below `room - min(auto_limit, room - 1)`, so the
/// autosaves keep as many slots with a heap as they are kept in (one manual save at least). The autosaves already held
/// need no count: while a slot with a heap is free they are below that too, and with none free there is no new save.
/// With no record with a heap, or all of them, always (the choosers then go by every slot, as read).
#[must_use]
pub fn keeps_autosave_room(manual: usize, room: usize, total: usize, auto_limit: i32) -> bool {
    if room == 0 || room >= total {
        return true;
    }
    let autos = usize::try_from(auto_limit).unwrap_or(0).min(room - 1);
    manual + autos < room
}

/// Whether a record has its caption heap (`+0x20`).
fn has_caption_heap(rec: u64) -> bool {
    rec != 0 && mem::read_ptr(rec, l::REC_CAPTION_HEAP).is_some_and(|h| h != 0)
}

/// How many records of the active array have a caption heap: the records a save can be shown from, wherever their slot
/// numbers are ([`within_room`]), `None` when the manager cannot be read.
/// The first answer from a ready manager (every record of both arrays made) is said in the log, once a run.
#[must_use]
pub fn caption_room(mgr: u64) -> Option<u32> {
    static SAID: AtomicBool = AtomicBool::new(false);
    let count = |off: u64| -> Option<(u32, u32)> {
        let num = mem::read::<u32>(mgr, off)?;
        if num > l::MAX_RECORDS {
            return None;
        }
        let ptrs = if num > 0 { mem::read_ptr(mgr, off + 8)? } else { 0 };
        let with = (0..u64::from(num)).filter(|&i| mem::read_ptr(ptrs, 8 * i).is_some_and(has_caption_heap)).count();
        Some((with as u32, num))
    };
    let mq = mem::read::<u8>(mgr, l::MGR_MQ_MODE)? != 0;
    let room = count(if mq { l::MGR_MQ } else { l::MGR_NORMAL })?.0;
    if !SAID.load(Ordering::Relaxed) && ready(mgr) && !SAID.swap(true, Ordering::Relaxed) {
        let (normal, num) = count(l::MGR_NORMAL).unwrap_or((0, 0));
        let master = count(l::MGR_MQ).map_or(0, |c| c.0);
        // (the manual saves Save as New lets there be: the records with a heap, less the autosaves' room)
        let autos = u32::try_from(config::auto_limit()).unwrap_or(0).min(normal.saturating_sub(1));
        let cap = if normal == 0 || normal >= num { normal } else { normal - autos };
        let takes = if normal == 0 {
            "Save as New takes no slot".to_owned()
        } else if normal >= num {
            "every slot has room: Save as New takes any free one".to_owned()
        } else {
            format!("Save as New takes at most {cap} manual saves beside {autos} autosaves")
        };
        log::say(format!(
            "save slots: {normal} of {num} records have room for a caption (Master Quest: {master}); {takes} (#3509)"
        ));
    }
    Some(room)
}

/// The choosers' view of the records with a caption heap (#3509), in the array's order. The choosers number their slots
/// `0..n`, and the records with a heap are no run of slot numbers (the game gives its first 13 made one, the mod the
/// others, Master Quest's its free ones and its saves'): each such record is the choosers' slot `k`, its place in [`Room::recs`],
/// and [`Room::real`] turns a slot of theirs back into the game's.
#[derive(Debug, Clone, PartialEq, Eq)]
struct Room {
    /// The records with a heap, renumbered `0..`: a record with a save keeps everything but its number.
    recs: Vec<Rec>,
    /// Each one's real slot: a record with a save its own; an unused one the lowest slot no save holds, in any record
    /// (a heap or none), so a new save never takes a save's number. The refresh then puts that save into an unused
    /// record with a heap, whatever its number ([`refresh_record`]).
    real: Vec<i32>,
}

impl Room {
    /// The game's slot of the choosers' `slot` (-1 stays none; past the records, none).
    fn real(&self, slot: i32) -> i32 {
        usize::try_from(slot).ok().and_then(|k| self.real.get(k).copied()).unwrap_or(-1)
    }
}

/// The records with a caption heap alone ([`Room`]), when some records have one and some none (#3509): the choosers
/// then never pick a record without one, and with all of those held they answer as with every slot held. `heaps` says
/// which of `recs` have one. `None` with no record with a heap (the game's own run) or all of them: the choosers go
/// by every record, as read. It goes by each record's heap, as `entries_with` and `has_free` do.
fn within_room(recs: &[Rec], heaps: &[bool]) -> Option<Room> {
    let with = heaps.iter().filter(|&&h| h).count();
    if with == 0 || with >= recs.len() {
        return None;
    }
    let held = |s: i32| recs.iter().any(|r| r.usable && r.slot == s);
    let past = i32::try_from(recs.len()).unwrap_or(i32::MAX);
    let mut free = (0..past).filter(|&s| !held(s));
    let mut room = Room { recs: Vec::with_capacity(with), real: Vec::with_capacity(with) };
    for (r, _) in recs.iter().zip(heaps).filter(|(_, h)| **h) {
        let real = if r.usable && r.slot >= 0 {
            r.slot
        } else {
            let Some(s) = free.next() else { continue };
            s
        };
        let k = i32::try_from(room.recs.len()).unwrap_or(i32::MAX);
        room.recs.push(Rec { slot: k, ..r.clone() });
        room.real.push(real);
    }
    Some(room)
}

/// Which records of `at` have a caption heap.
fn heaps_of(at: &[u64]) -> Vec<bool> {
    at.iter().map(|&a| has_caption_heap(a)).collect()
}

/// The active array of the manager: `(num, ptrs)`.
fn active_array(mgr: u64) -> Option<(u32, u64)> {
    let mq = mem::read::<u8>(mgr, l::MGR_MQ_MODE)? != 0;
    let arr = mgr + if mq { l::MGR_MQ } else { l::MGR_NORMAL };
    let num = mem::read::<u32>(arr, 0)?;
    let ptrs = if num > 0 { mem::read_ptr(arr, 8)? } else { 0 };
    (num <= l::MAX_RECORDS).then_some((num, ptrs))
}

/// Whether the manager is there and ready, as both choosers require: state 4, every record of both arrays in state 5.
fn ready(mgr: u64) -> bool {
    if mgr == 0 || mem::read::<u8>(mgr, l::MGR_STATE) != Some(l::MGR_READY) {
        return false;
    }
    [l::MGR_NORMAL, l::MGR_MQ].iter().all(|&off| {
        let arr = mgr + off;
        let Some(count) = mem::read::<u32>(arr, 0) else { return false };
        if count > l::MAX_RECORDS {
            return false;
        }
        let ptrs = if count > 0 { mem::read_ptr(arr, 8).unwrap_or(0) } else { 0 };
        (0..u64::from(count)).all(|i| {
            mem::read_ptr(ptrs, 8 * i).is_some_and(|r| r != 0 && mem::read::<u8>(r, l::REC_STATE) == Some(l::REC_READY))
        })
    })
}

/// A guest string in a buffer of `cap` bytes, as the game cuts it (its last byte a NUL), at most [`l::PLACE_MAX`] - 1.
fn read_string(ptr: u64, cap: i32) -> String {
    let mut limit = l::PLACE_MAX - 1;
    if let Ok(c) = usize::try_from(cap)
        && c > 0
    {
        limit = limit.min(c - 1);
    }
    let mut out = Vec::new();
    for k in 0..limit as u64 {
        match mem::read::<u8>(ptr, k) {
            Some(0) | None => break,
            Some(b) => out.push(b),
        }
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// The records of slots `0..n` of the active array (an unusable one where there is none), and each one's address.
fn read_records(mgr: u64, n: usize) -> (Vec<Rec>, Vec<u64>) {
    let (count, ptrs) = active_array(mgr).unwrap_or((0, 0));
    let mut recs = Vec::with_capacity(n);
    let mut at = Vec::with_capacity(n);
    for i in 0..n {
        let slot = i as i32;
        let rec = if (i as u32) < count { mem::read_ptr(ptrs, 8 * i as u64).unwrap_or(0) } else { 0 };
        at.push(rec);
        if rec == 0 {
            recs.push(Rec { slot, ..Rec::default() });
            continue;
        }
        let u32_at = |off: u64| mem::read::<u32>(rec, off).unwrap_or(0);
        let byte = |off: u64| mem::read::<u8>(rec, off).unwrap_or(0);
        let mut r = Rec {
            slot: u32_at(l::REC_SLOT) as i32,
            usable: byte(l::REC_USABLE) & 1 != 0,
            autosave: byte(l::REC_AUTOSAVE),
            flag1435: byte(l::REC_FLAG_1435),
            date: core::array::from_fn(|k| u32_at(l::REC_DATE + 4 * k as u64)),
            ..Rec::default()
        };
        if r.usable && r.flag1435 == 1 {
            // (the game reads +560 of these alone)
            let p = mem::read_ptr(rec, l::REC_PLACE).unwrap_or(0);
            r.place = read_string(p, u32_at(l::REC_PLACE_CAP) as i32);
        }
        recs.push(r);
    }
    (recs, at)
}

/// The scratch frame below the hooked function's stack, where the game's functions run.
fn frame(g: &GuestCtx<'_>) -> u64 {
    (g.sp() - l::FRAME_BELOW) & !0xf
}

/// The current place's string (`saves.placeNow`), `None` when the call was refused.
fn place_now(g: &mut impl call::Caller, frame: u64) -> Option<String> {
    let buf = frame + l::FRAME_PLACE;
    let data = frame + l::FRAME_PLACE_DATA;
    if !(mem::write::<u64>(buf, 0, data)
        && mem::write::<u32>(buf, 8, l::FRAME_PLACE_CAP)
        && mem::write::<u8>(data, 0, 0)
        && mem::write::<u8>(data, 127, 0))
    {
        return None;
    }
    call::at_sp(g, Location::saves_placeNow, frame, &[buf]).ok()?;
    let p = mem::read_ptr(buf, 0)?;
    Some(read_string(p, mem::read::<i32>(buf, 8)?))
}

/// The clock's now as calendar fields (`saves.clockNow`, then `saves.calendar` over 1970-01-01, a Thursday, as the
/// game fills it).
fn clock_now(g: &mut impl call::Caller, frame: u64) -> Option<[u32; 6]> {
    let secs = frame + l::FRAME_SECS;
    let cal = frame + l::FRAME_CAL;
    mem::write::<u64>(secs, 0, 0).then_some(())?;
    call::at_sp(g, Location::saves_clockNow, frame, &[secs]).ok()?;
    for (i, v) in [1970u32, 1, 1, 4, 0, 0, 0].iter().enumerate() {
        mem::write::<u32>(cal, 4 * i as u64, *v).then_some(())?;
    }
    call::at_sp(g, Location::saves_calendar, frame, &[secs, cal]).ok()?;
    let f = |k: u64| mem::read::<u32>(cal, 4 * k);
    // (year, month, day, weekday, hour, minute, second: the weekday left out)
    Some([f(0)?, f(1)?, f(2)?, f(4)?, f(5)?, f(6)?])
}

// ---- the choosers' glue (engine callbacks: outcome sites)

/// An autosave's choice: its slot (-1 none), the autosaves held and the limit kept, for the log.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Auto {
    slot: i32,
    autos: usize,
    limit: i32,
}

/// The autosave's slot over the records of slots `0..n` of the manager's active array: each usable record's "later
/// than the clock" asked of `later` (the game's `saves.dateLater` of its address; `None`, refused: no choice), then
/// [`choose::choose_auto`] with `auto_limit` autosaves kept (the game's 6, 5 beside a manual save).
///
/// While some records have a caption heap and some none (#3509), the choice is over the slots with one
/// ([`within_room`]), and the autosaves there keep one of them for a manual save (at most `room - 1`, as Save as New
/// leaves them: [`keeps_autosave_room`]), so that autosaves alone never leave the first manual save a blank card or an
/// autosave to replace. When none of those slots fits, the game's own choice over all of them stands, so that the cap
/// never keeps an autosave the game would write: past the slots with a heap (a blank card, as before), or none when the
/// game's rules refuse it too. Should that choice be the slot kept for a manual save, the autosave takes the first
/// free slot past them instead. With none free, rotate an eligible autosave or decline the write.
fn auto_choice(
    mgr: u64,
    n: usize,
    rq: AutoReq,
    now: &Now,
    auto_limit: i32,
    many_manual: bool,
    mut later: impl FnMut(u64) -> Option<bool>,
) -> Option<Auto> {
    let (mut recs, at) = read_records(mgr, n);
    for (r, &a) in recs.iter_mut().zip(&at) {
        // (the game asks of the newest alone; asking of each changes nothing)
        if r.usable {
            r.in_future = later(a)?;
        }
    }
    let choose = |recs: &[Rec], most: i32| {
        let mut limit = auto_limit.max(1);
        if !many_manual && choose::first_manual(recs) != -1 {
            limit -= 1; // (the game's 6, 5 beside a manual save)
        }
        let limit = limit.min(most);
        let autos = recs.iter().filter(|r| r.usable && r.autosave == 1).count();
        let slot = if limit < 1 {
            -1 // (one slot with a heap: the manual save's)
        } else {
            choose::choose_auto(recs, rq, now, usize::try_from(limit).unwrap_or(1), true)
        };
        Auto { slot, autos, limit }
    };
    let Some(room) = within_room(&recs, &heaps_of(&at)) else {
        return Some(choose(&recs, i32::MAX)); // (no record with a heap, or all of them: as read)
    };
    let most = i32::try_from(room.recs.len()).unwrap_or(i32::MAX);
    // An overflow save still counts toward the player's limit. At capacity
    // let the full chooser rotate the oldest eligible save across both pools.
    let total = recs.iter().filter(|r| r.usable && r.autosave == 1).count();
    if many_manual && total >= auto_limit.max(1) as usize {
        return Some(choose(&recs, i32::MAX));
    }
    let auto = choose(&room.recs, most - 1);
    if auto.slot != -1 {
        return Some(Auto { slot: room.real(auto.slot), autos: total, ..auto });
    }
    // (no slot with a heap fits: the game's own choice over every slot, so that the cap never keeps an autosave the
    // game would write; -1, the game's rules refuse it too)
    let mut all = choose(&recs, i32::MAX);
    let free = |s: i32| !recs.iter().any(|r| r.usable && r.slot == s);
    let in_room = |s: i32| room.real.contains(&s);
    if in_room(all.slot) && free(all.slot) {
        // (the slot kept for a manual save: the autosave takes the first free one past the slots with a heap)
        let past = i32::try_from(recs.len()).unwrap_or(i32::MAX);
        all.slot = (0..past).find(|&s| free(s) && !in_room(s)).unwrap_or_else(|| {
            // With no free overflow slot, rotate an eligible existing autosave
            // across both pools. A protected list returns -1 and leaves the
            // first manual record intact, even below the configured limit.
            if total == 0 { -1 } else { choose::choose_auto(&recs, rq, now, total, true) }
        });
    }
    if all.slot >= 0 && !in_room(all.slot) {
        log::once(
            "save slots: no slot with a caption heap for the autosave: it goes past them, its card blank (#3509)",
        );
    }
    Some(all)
}

/// `save.chooseAuto` (Save_ChooseSlot's entry, can return; x0 the request): the autosave's slot over N, written where
/// the game writes it (`req+0`, `req+4 = 3`), and the function returns. The game's own while the run's counts are the
/// game's, or the manager is not ready, or a call is refused.
pub fn on_choose_auto(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let (req, fr) = (g.x(0), frame(g));
    let watching = game_core::save_now::choosing(req);
    if !config::on() && !watching {
        return 0;
    }
    choose_for(g, req, fr, watching)
}

/// [`on_choose_auto`] for the request `req`, the game's functions called at `fr`: 1 when it is answered here.
fn choose_for(g: &mut impl call::Caller, req: u64, fr: u64, watching: bool) -> i32 {
    let store = |slot: i32| {
        mem::write::<u32>(req, l::REQ_SLOT, slot as u32) && mem::write::<u8>(req, l::REQ_STATE, l::REQ_CHOSEN)
    };
    // No slot fits. The game asks again every frame until the request is answered, and refuses every later save
    // meanwhile. The menu's own request is withdrawn; any other gets the game's own answer, -1.
    let decline = || {
        let withdrawn = watching && game_core::save_now::declined(req);
        i32::from(withdrawn || store(-1) || watching)
    };
    // No answer from here: the game's own chooser, but never for the menu, since it can replace a second manual save.
    let stand_aside = || if watching { decline() } else { 0 };
    let mgr = mem::read_ptr(Location::saves_manager.addr(), 0).unwrap_or(0);
    if req == 0 || !ready(mgr) {
        return stand_aside();
    }
    let n = config::slot_count() as usize;
    let many_manual = n as i32 > l::GAME_SLOTS;
    let Some(place) = place_now(g, fr) else { return stand_aside() };
    let Some(date) = clock_now(g, fr) else { return stand_aside() };
    let now = Now { date, place };
    let rq = AutoReq {
        near_place: mem::read::<u8>(req, l::REQ_FLAGS).unwrap_or(0) & l::REQ_NEAR_PLACE != 0,
        window: mem::read::<u32>(req, l::REQ_WINDOW).unwrap_or(0),
    };
    let later = |a: u64| call::at_sp(g, Location::saves_dateLater, fr, &[a]).ok().map(|v| v & 1 != 0);
    let Some(Auto { slot, autos, limit }) = auto_choice(mgr, n, rq, &now, config::auto_limit(), many_manual, later)
    else {
        return stand_aside();
    };
    if !(0..n as i32).contains(&slot) {
        return decline();
    }
    if watching {
        if power::validate(mgr, slot).is_err() {
            return decline();
        }
        if !game_core::save_now::chosen(req, || store(slot)) {
            return 1;
        }
    } else if !store(slot) {
        return 0;
    }
    log::say(format!(
        "save slots: an autosave into slot_{slot:02} ({autos} autosaves of {limit} kept, {n} slots; same-place {}, window {} s)",
        u8::from(rq.near_place),
        rq.window
    ));
    1
}

/// The slot the save list's player picked for the next manual save (-1: none, the game's rule). It stays until set
/// again: the query can be asked more than once for one save. Any thread.
#[cfg(not(test))]
static PICKED: AtomicU32 = AtomicU32::new(u32::MAX);

#[cfg(test)]
thread_local! {
    static PICKED: AtomicU32 = const { AtomicU32::new(u32::MAX) };
}

fn with_picked<T>(f: impl FnOnce(&AtomicU32) -> T) -> T {
    #[cfg(not(test))]
    {
        f(&PICKED)
    }
    #[cfg(test)]
    {
        PICKED.with(f)
    }
}

/// Sets the picked slot (negative: none).
pub fn set_picked(slot: i32) {
    with_picked(|picked| picked.store(if slot < 0 { u32::MAX } else { slot as u32 }, Ordering::Relaxed));
}

/// The picked slot, -1 for none.
#[must_use]
pub fn picked() -> i32 {
    match with_picked(|picked| picked.load(Ordering::Relaxed)) {
        u32::MAX => -1,
        s => s as i32,
    }
}

/// Only visible manuals are candidates for an implicit overwrite. If autosaves
/// occupy every visible slot, an ordinary Save may use an empty overflow slot
/// but must leave hidden saves alone, even if there is no room left.
fn manual_choice(mgr: u64, n: usize, pick: i32, place: impl FnOnce() -> Option<String>) -> Option<i32> {
    if pick >= 0 {
        return Some(pick);
    }
    let (recs, at) = read_records(mgr, n);
    let room = within_room(&recs, &heaps_of(&at));
    let kept = room.as_ref().map_or(recs.as_slice(), |r| r.recs.as_slice());
    let all_auto = kept.iter().all(|r| r.usable && r.autosave == 1);
    if kept.len() < recs.len() && all_auto {
        let free = (0..n as i32).find(|&slot| !recs.iter().any(|r| r.usable && r.slot == slot));
        return Some(free.unwrap_or(-1));
    }
    let here = if all_auto { place()? } else { String::new() };
    let slot = choose::choose_manual(kept, &here, pick);
    Some(room.as_ref().map_or(slot, |r| r.real(slot)))
}

/// `save.chooseManual` (the manual save query's evaluate, can return; x0 the node): the slot written to the node's
/// output (the pick, else the game's rule over N), with the game's notice of a changed value, and the function returns.
pub fn on_choose_manual(cx: &mut SiteCx<'_, '_>) -> i32 {
    if !config::on() {
        return 0;
    }
    let g = cx.guest();
    let node = g.x(0);
    let mgr = caption_manager();
    if node == 0 || !ready(mgr) {
        return 0; // (the game's function answers 0 then)
    }
    let out = mem::read::<u64>(node, l::QUERY_OUT).unwrap_or(0);
    let dst = out & !3;
    if dst == 0 {
        return 0;
    }
    let n = config::slot_count() as usize;
    let Some(value) = manual_choice(mgr, n, picked(), || place_now(g, frame(g))) else { return 0 };
    if out & 2 != 0 && mem::read::<u32>(dst, 0) != Some(value as u32) {
        // (the game's notice of a changed value: its TLS word's top bit, set again)
        if let Some(owner) = mem::read_ptr(Location::saves_noticeOwner.addr(), 0).filter(|o| *o != 0) {
            // (nn::os's GetTlsValue and SetTlsValue, as the game calls them: the calling thread's slot)
            let tls = mem::read::<u32>(owner, l::NOTICE_TLS).unwrap_or(0);
            if host_sys::thread::tls_get(tls) >> 31 & 1 != 0 {
                host_sys::thread::tls_set(tls, l::NOTICE_SET);
            }
        }
    }
    if !mem::write::<u32>(dst, 0, value as u32) {
        return 0;
    }
    1
}

// ---- after a save, and the cards

/// Overwrites stay on their record. For a new slot, reproduce the chooser's
/// mapping: unused heaps go to the lowest unheld slot numbers, in order.
/// An overflow autosave must leave that capacity for a later manual save.
fn refresh_record(ptrs: u64, num: u64, slot: u32) -> Option<u64> {
    let mut held = 0u64;
    let mut free_heaps = 0;
    let mut heaped = None;
    let mut bare = None;
    for i in 0..num {
        let Some(rec) = mem::read_ptr(ptrs, 8 * i).filter(|&r| r != 0) else { continue };
        if mem::read::<u8>(rec, l::REC_USABLE)? & 1 != 0 {
            let saved = mem::read::<u32>(rec, l::REC_SLOT)?;
            if saved == slot {
                return Some(rec);
            }
            held |= 1u64.checked_shl(saved).unwrap_or(0);
        } else if has_caption_heap(rec) {
            free_heaps += 1;
            heaped.get_or_insert(rec);
        } else {
            bare.get_or_insert(rec);
        }
    }
    let lower = 1u64.checked_shl(slot)?.wrapping_sub(1);
    if (lower & !held).count_ones() < free_heaps { heaped } else { bare.or(heaped) }
}

/// `save.captionRefresh` (the refresh's entry, can return; x0 points at the slot just saved): the game looks for that
/// slot's record among the first 6 places only, else the first unused one; past 6 it refreshed a null record. Done
/// here over all N: the record found refreshed, the latest slot set, the arrays sorted again, and "a save exists".
pub fn on_caption_refresh(cx: &mut SiteCx<'_, '_>) -> i32 {
    let n = config::made_for();
    if n == 0 {
        return 0;
    }
    let g = cx.guest();
    let at = g.x(0);
    let mgr = caption_manager();
    let (Some(slot), true) = (mem::read::<u32>(at, 0), mgr != 0) else { return 0 };
    let Some((num, ptrs)) = active_array(mgr) else { return 0 };
    let num = u64::from(num).min(n as u64);
    let rec = refresh_record(ptrs, num, slot);
    let Some(rec) = rec else {
        log::say(format!(
            "save slots: no caption record for slot_{slot:02} after its save ({num} places): its card is not refreshed"
        ));
        return 1;
    };
    // (the slot, as the game passes it on to the record's re-init, which writes it into the record's +4 — where its
    // creation put its index — and the new save's fields follow)
    let _ = call::at(g, Location::saves_recordRefresh, &[rec, u64::from(slot)]);
    let rec_slot = u64::from(mem::read::<u32>(rec, l::REC_SLOT).unwrap_or(slot));
    let _ = call::at(g, Location::saves_setLatest, &[mgr, rec_slot]);
    let _ = call::at(g, Location::saves_sortCaptions, &[mgr]);
    let _ = mem::write::<u8>(mgr, l::MGR_HAS_SAVE, 1);
    if mem::read::<u8>(mgr, l::MGR_MQ_MODE) == Some(1) {
        let _ = mem::write::<u8>(mgr, l::MGR_HAS_SAVE_MQ, 1);
    }
    1
}

/// `save.cardFill` (a save card's fill, x0 the card): its captures taken again when it is next drawn. Only with more
/// slots: 6 cards for 6 saves are never reused.
pub fn on_card_fill(cx: &mut SiteCx<'_, '_>) -> i32 {
    if config::made_for() == 0 {
        return cx.next();
    }
    let g = cx.guest();
    let card = g.x(0);
    let layout = if card != 0 { mem::read_ptr(card, l::CARD_LAYOUT).unwrap_or(0) } else { 0 };
    if layout != 0 {
        // (the call puts back the context's registers: the fill's arguments stay)
        let _ = call::at(g, Location::saves_rearmCaptures, &[layout]);
    }
    cx.next()
}

#[cfg(test)]
mod tests {
    use super::*;

    const MGR: u64 = 0x8600_0000;
    const PTRS: u64 = MGR + 0x400;
    const RECS: u64 = 0x8601_0000;
    const STRIDE: u64 = 0x600;
    /// A record's address (record i of the boot's order), and its caption heap's (as before the fix, or where the
    /// reserve stopped the extras: the game's own first 13 made have one, #3509).
    const fn rec_at(i: u64) -> u64 {
        RECS + STRIDE * i
    }
    const HEAP: u64 = 0x8604_0000;
    const CAPTION_HEAP: u64 = 0x20;

    /// One caption record laid out: its slot, a caption heap or none, and its save (none, a manual save 0 or an
    /// autosave 1, saved in the year `age`: a larger one newer), the save's place under the place test (`protect`).
    #[derive(Clone, Copy)]
    struct Lay {
        slot: u32,
        heap: bool,
        save: Option<u8>,
        age: u32,
        protect: bool,
    }

    /// The game's own record `i` at boot, as before the fix (or where the reserve stopped the extras): slot i, a heap
    /// when i < 13, no save.
    fn boot(i: u32) -> Lay {
        Lay { slot: i, heap: i < 13, save: None, age: 0, protect: false }
    }

    /// A manager in its ready state, its normal array the records `lay` in that order (record `k` at [`rec_at`]`(k)`);
    /// no Master Quest record.
    fn manager(lay: &[Lay]) {
        manager_in(lay, false);
    }

    /// [`manager`] with `lay` the active array of `master_quest`'s list (the manager in that mode), the other empty.
    fn manager_in(lay: &[Lay], master_quest: bool) {
        host_sys::fake::reset();
        host_sys::fake::map(MGR, 0x5_0000);
        let (arr, other) = if master_quest { (l::MGR_MQ, l::MGR_NORMAL) } else { (l::MGR_NORMAL, l::MGR_MQ) };
        assert!(mem::write::<u8>(MGR, l::MGR_STATE, l::MGR_READY));
        assert!(mem::write::<u8>(MGR, l::MGR_MQ_MODE, u8::from(master_quest)));
        assert!(mem::write::<u32>(MGR, arr, lay.len() as u32) && mem::write::<u32>(MGR, arr + 4, lay.len() as u32));
        assert!(mem::write::<u64>(MGR, arr + 8, PTRS) && mem::write::<u32>(MGR, other, 0));
        for (k, r) in lay.iter().enumerate() {
            let rec = rec_at(k as u64);
            assert!(mem::write::<u64>(PTRS, 8 * k as u64, rec) && mem::write::<u8>(rec, l::REC_STATE, l::REC_READY));
            assert!(mem::write::<u32>(rec, l::REC_SLOT, r.slot));
            assert!(mem::write::<u64>(rec, CAPTION_HEAP, if r.heap { HEAP + 0x100 * k as u64 } else { 0 }));
            assert!(mem::write::<u8>(rec, l::REC_USABLE, if r.save.is_some() { 0xff } else { 0xfc }));
            assert!(mem::write::<u8>(rec, l::REC_AUTOSAVE, r.save.unwrap_or(0)));
            assert!(mem::write::<u8>(rec, l::REC_FLAG_1435, u8::from(r.protect)));
            assert!(mem::write::<u32>(rec, l::REC_DATE, r.age));
        }
    }

    /// The autosave's slot over the manager as [`on_choose_auto`] reads it (50 slots, no date later than now).
    fn auto_slot(auto_limit: i32) -> i32 {
        let now = Now::default();
        auto_choice(MGR, 50, AutoReq::default(), &now, auto_limit, true, |_| Some(false)).expect("chosen").slot
    }

    mod power_rotation {
        use super::*;
        use game_core::{locations::fake as locations, save_now::Failure};
        use host_sys::{call::CallResult, fake};

        const SAVE_MGR: u64 = MGR + 0x4_8000;
        const JOB: u64 = SAVE_MGR + 0x200;
        const HOLDER: u64 = JOB + 0x100;
        const PLACE: u64 = JOB + 0x200;
        const COUNT: i32 = l::GAME_SLOTS;

        fn bind(at: Location, offset: u64, f: impl Fn(&[u64]) -> CallResult + 'static) {
            let addr = HOLDER + offset;
            locations::set(at, addr);
            fake::add_function(addr, f);
        }

        fn fixture(protect: bool) {
            let mut lay: Vec<_> = (0..COUNT as u32).map(boot).collect();
            lay[0].save = Some(0);
            lay[1].save = Some(1);
            lay[1].protect = protect;
            manager(&lay);
            locations::reset();
            fake::set_own_sp(Some(SAVE_MGR + 0x1000));
            locations::set(Location::saves_managerHolder, HOLDER);
            assert!(mem::write(HOLDER, 0, HOLDER + 8));
            assert!(mem::write(HOLDER, 8, HOLDER + 16));
            assert!(mem::write(SAVE_MGR, 0x130, JOB));
            bind(Location::saves_managerOf, 0x20, |args| {
                assert_eq!(args[0], HOLDER + 16);
                CallResult { x0: SAVE_MGR, ..CallResult::default() }
            });
            bind(Location::saves_pausedReady, 0x30, |args| {
                assert_eq!(args[0], SAVE_MGR);
                CallResult { x0: 1, ..CallResult::default() }
            });
            bind(Location::saves_placeNow, 0x40, |args| {
                assert!(mem::write_bytes(mem::read_ptr(args[0], 0).unwrap(), 0, b"Village\0"));
                CallResult::default()
            });
            bind(Location::saves_clockNow, 0x50, |_| CallResult::default());
            bind(Location::saves_dateLater, 0x60, |_| CallResult::default());
            let record = rec_at(1);
            for (i, field) in [2026_u32, 12, 15, 12, 1, 40].into_iter().enumerate() {
                assert!(mem::write(record, l::REC_DATE + i as u64 * 4, field));
            }
            assert!(mem::write(record, l::REC_PLACE, PLACE));
            assert!(mem::write(record, l::REC_PLACE_CAP, 16_u32));
            assert!(mem::write_bytes(PLACE, 0, b"Village\0"));
        }

        fn clock(hour: u32, minute: u32, second: u32) {
            bind(Location::saves_calendar, 0x70, move |args| {
                for (i, field) in [2026, 12, 15, 2, hour, minute, second].into_iter().enumerate() {
                    assert!(mem::write(args[1], i as u64 * 4, field));
                }
                CallResult::default()
            });
        }

        fn select() -> game_core::save_now::Check<i32> {
            power::choose_slot(&mut call::OwnThread, MGR, COUNT, 6).map(|(slot, _)| slot)
        }

        #[test]
        fn live_window_reuses_a_recent_autosave_before_using_a_free_slot() {
            fixture(false);
            for (window, hour, minute, second, slot) in [
                (30_u32, 12, 2, 9, 1),
                (30, 12, 2, 10, 2),
                (5, 12, 1, 44, 1),
                (5, 12, 1, 45, 2),
                (0, 12, 1, 40, 2),
                (3600, 13, 1, 41, 2),
            ] {
                assert!(mem::write(JOB, l::REQ_WINDOW, window));
                clock(hour, minute, second);
                assert_eq!(select(), Ok(slot), "{window}s at {hour:02}:{minute:02}:{second:02}");
            }
        }

        #[test]
        fn live_window_reuses_a_recent_autosave_when_the_free_slot_is_reserved() {
            fixture(false);
            set_picked(2);
            assert!(mem::write(JOB, l::REQ_WINDOW, 30_u32));

            clock(12, 2, 9);
            let reused = select().unwrap();
            assert_eq!(reused, 1);
            assert_eq!(power::destination(MGR, reused, COUNT), Ok((1, true)));

            clock(12, 2, 10);
            let free = select().unwrap();
            assert_eq!(free, 2);
            assert_eq!(power::validate(MGR, free), Err(Failure::NoSlot("slot reserved for a manual save")));
        }

        #[test]
        fn same_place_bit_can_reuse_a_protected_autosave_with_a_zero_window() {
            fixture(true);
            clock(12, 1, 45);
            assert_eq!(select(), Ok(2));
            assert!(mem::write(JOB, l::REQ_FLAGS, 0x10_u8));
            assert_eq!(select(), Ok(1));
        }

        /// The scheduler runs the chooser again each frame while the request stays at stage two, and every later save
        /// waits behind it.
        #[test]
        fn an_autosave_with_no_eligible_slot_is_answered_as_the_game_answers_it() {
            fixture(false);
            clock(12, 2, 0);
            locations::set(Location::saves_manager, HOLDER + 0x18);
            assert!(mem::write(HOLDER, 0x18, MGR));
            for slot in 0..COUNT as u64 {
                assert!(
                    mem::write(rec_at(slot), l::REC_USABLE, 1_u8) && mem::write(rec_at(slot), l::REC_AUTOSAVE, 0_u8)
                );
            }
            assert!(mem::write(JOB, l::REQ_STATE, 2_u8));
            assert_eq!(choose_for(&mut call::OwnThread, JOB, SAVE_MGR + 0x400, false), 1);
            assert_eq!(mem::read::<u32>(JOB, l::REQ_SLOT), Some(u32::MAX));
            assert_eq!(mem::read::<u8>(JOB, l::REQ_STATE), Some(l::REQ_CHOSEN));
        }

        #[test]
        fn unreadable_or_busy_native_jobs_cannot_choose_a_power_save_slot() {
            fixture(false);
            clock(12, 2, 0);
            assert!(mem::write(JOB, l::REQ_FLAGS, 1_u8));
            assert_eq!(select(), Err(Failure::Pending));
            const SHORT_JOB: u64 = MGR + 0x6_0000;
            fake::map(SHORT_JOB, 8);
            assert!(mem::write(SAVE_MGR, 0x130, SHORT_JOB));
            assert!(matches!(select(), Err(Failure::Unavailable(_))));
        }
    }

    #[test]
    fn a_manual_save_is_never_the_menu_s_destination() {
        for (n, slot) in [(6, 2), (50, 6)] {
            for master in [false, true] {
                let mut lay = (0..n).map(boot).collect::<Vec<_>>();
                let file = crate::files::file_slot(master, slot as u32);
                for (save, want) in [(None, Some(false)), (Some(1), Some(true)), (Some(0), None)] {
                    lay[slot].save = save;
                    manager_in(&lay, master);
                    assert_eq!(power::destination(MGR, slot as i32, n as i32).ok(), want.map(|e| (file, e)));
                }
            }
        }
    }

    #[test]
    fn a_six_slot_autosave_preserves_every_manual_record() {
        for mq in [false, true] {
            let mut lay = (0..6).map(boot).collect::<Vec<_>>();
            for r in &mut lay {
                r.save = Some(0);
            }
            manager_in(&lay, mq);
            let select =
                || auto_choice(MGR, 6, AutoReq::default(), &Now::default(), 6, false, |_| Some(false)).unwrap().slot;
            assert_eq!(select(), -1);
            lay[3].save = None;
            manager_in(&lay, mq);
            assert_eq!(select(), 3);
        }
    }

    #[test]
    fn protected_autosave_refresh_leaves_the_manual_heap_free() {
        manager_in(&(0..50).map(boot).collect::<Vec<_>>(), true);
        for slot in 0..12 {
            save_into(slot, 1, 2000, true);
        }
        let slot = u32::try_from(auto_slot(13)).unwrap();
        assert!(slot >= 13);
        let rec = refresh_record(PTRS, 50, slot).unwrap();
        assert!(!has_caption_heap(rec));
        assert!(mem::write::<u32>(rec, l::REC_SLOT, slot));
        assert!(mem::write::<u8>(rec, l::REC_USABLE, 0xff));
        assert!(mem::write::<u8>(rec, l::REC_AUTOSAVE, 1));
        let manual = manual_choice(MGR, 50, -1, || Some(String::new())).unwrap();
        assert_eq!(manual, 12);
        assert!(has_caption_heap(refresh_record(PTRS, 50, manual as u32).unwrap()));
    }

    #[test]
    fn full_overflow_cannot_take_the_first_manual_caption() {
        manager(&(0..50).map(boot).collect::<Vec<_>>());
        for slot in 0..12 {
            save_into(slot, 1, 2000, true);
        }
        for slot in 13..50 {
            save_into(slot, 0, 2001, false);
        }
        assert_eq!(auto_slot(13), -1, "no replaceable auto or free overflow record");
        assert_eq!(manual_choice(MGR, 50, -1, || None), Some(12));
        assert!(has_caption_heap(refresh_record(PTRS, 50, 12).unwrap()));
        save_into(37, 1, 1999, false);
        assert_eq!(auto_slot(40), 37, "an eligible overflow autosave still rotates");
        save_into(5, 1, 1998, false);
        assert_eq!(auto_slot(13), 5, "an eligible visible autosave still rotates");
    }

    #[test]
    fn ordinary_save_preserves_hidden_manual_saves() {
        manager(&(0..50).map(boot).collect::<Vec<_>>());
        for slot in 0..15 {
            save_into(slot, u8::from(slot < 13), 2000, false);
        }
        assert_eq!(manual_choice(MGR, 50, -1, || None), Some(15));
        for slot in 15..50 {
            save_into(slot, 0, 2001, false);
        }
        assert_eq!(manual_choice(MGR, 50, -1, || None), Some(-1));
        assert_eq!(manual_choice(MGR, 50, 14, || None), Some(14));
    }

    #[test]
    fn overflow_autosaves_count_toward_the_limit() {
        manager(&(0..50).map(boot).collect::<Vec<_>>());
        for slot in 13..19 {
            save_into(slot, 1, 2000 + slot as u32, false);
        }
        assert_eq!(auto_slot(6), 13);
    }

    /// The ordinary Save's slot (no pick: the game's own confirm) over the manager as [`on_choose_manual`] reads it.
    fn manual_slot() -> i32 {
        manual_choice(MGR, 50, -1, || Some(String::new())).unwrap()
    }

    /// #3509: 10 manual saves and 3 autosaves in the game's own 13 records with a caption heap (the reserve-stopped
    /// case), 37 records without one unused: the autosave takes an autosave's slot, not a record without a heap.
    #[test]
    fn an_autosave_never_goes_into_a_record_without_a_caption_heap() {
        let lay: Vec<Lay> = (0..50)
            .map(|i| match i {
                0..10 => Lay { save: Some(0), age: 2000 + i, ..boot(i) },
                10..13 => Lay { save: Some(1), age: 2000 + i, ..boot(i) },
                _ => boot(i),
            })
            .collect();
        manager(&lay);
        let slot = auto_slot(6);
        assert!(
            (0..13).contains(&slot),
            "the autosave went into slot {slot}, whose record has no caption heap: a blank card (#3509)"
        );
        assert_eq!(slot, 10, "the oldest autosave's, as with every slot held");
    }

    /// #3509: a manual save with no pick (the game's own confirm) goes over the first manual save in the array, the
    /// newest: one made before in a record without a caption heap is passed over for one with a heap.
    #[test]
    fn a_manual_save_never_goes_into_a_record_without_a_caption_heap() {
        let mut lay = vec![Lay { save: Some(0), age: 2030, ..boot(20) }];
        lay.extend((0..13).map(|i| Lay { save: Some(if i < 7 { 0 } else { 1 }), age: 2000 + i, ..boot(i) }));
        lay.extend((13..50).filter(|&i| i != 20).map(boot));
        manager(&lay);
        let slot = manual_choice(MGR, 50, -1, || Some(String::new())).unwrap();
        assert!(
            (0..13).contains(&slot),
            "the manual save went over slot {slot}, whose record has no caption heap: a blank card (#3509)"
        );
    }

    /// #3509: after a save into a slot no record holds, the refresh takes an unused record with a caption heap before
    /// one without, whatever their order in the array (here a record without a heap first).
    #[test]
    fn the_refresh_after_a_new_save_takes_a_record_with_a_caption_heap() {
        let mut lay: Vec<Lay> = (0..12).map(|i| Lay { save: Some(0), age: 2000 + i, ..boot(i) }).collect();
        lay.push(boot(13));
        lay.push(boot(12));
        lay.extend((14..50).map(boot));
        manager(&lay);
        assert_eq!(refresh_record(PTRS, 50, 3), Some(rec_at(3)), "a slot's own usable record");
        let rec = refresh_record(PTRS, 50, 12).expect("a record");
        assert_eq!(
            rec,
            rec_at(13),
            "the save into slot 12 refreshed the record at {rec:#x}, which has no caption heap: a blank card (#3509)"
        );
    }

    /// #3509's stopgap, the reserve-stopped case: manual saves made before hold all 13 slots with a heap, no autosave
    /// among them: the autosave still goes somewhere (past them, a blank card, as before), never nowhere.
    #[test]
    fn an_autosave_is_written_when_manual_saves_hold_every_slot_with_a_caption_heap() {
        let lay: Vec<Lay> =
            (0..50).map(|i| if i < 13 { Lay { save: Some(0), age: 2000 + i, ..boot(i) } } else { boot(i) }).collect();
        manager(&lay);
        assert_eq!(auto_slot(6), 13, "no slot with a heap fits: the autosave goes where it went, not nowhere (-1)");
        // every one of the 50 held by a manual save: none, as before
        let all: Vec<Lay> = (0..50).map(|i| Lay { save: Some(0), age: 2000 + i, ..boot(i) }).collect();
        manager(&all);
        assert_eq!(auto_slot(6), -1);
    }

    /// #3509: the fallback past the slots with a heap is for the cap alone. The autosaves are all there and the game's
    /// own rules refuse every one (a full list, each place-protected with the same-place rule off: `full_auto`): the
    /// game writes no autosave, and the fallback must not write one into a record without a heap (a blank card)
    /// instead.
    #[test]
    fn an_autosave_is_not_written_when_the_game_itself_refuses_it() {
        let lay: Vec<Lay> = (0..50)
            .map(|i| match i {
                0..7 => Lay { save: Some(0), age: 2000 + i, ..boot(i) },
                7..13 => Lay { save: Some(1), age: 2000 + i, protect: true, ..boot(i) },
                _ => boot(i),
            })
            .collect();
        manager(&lay);
        assert_eq!(
            auto_slot(6),
            -1,
            "the game's own rules refused the autosave: none is written, not a blank card past the heaps (#3509)"
        );
        // (manual saves hold every slot with a heap and no autosave is among them: the cap is the reason, and it goes
        // where it went, blank, so that autosaving never stops)
        let lay: Vec<Lay> =
            (0..50).map(|i| if i < 13 { Lay { save: Some(0), age: 2000 + i, ..boot(i) } } else { boot(i) }).collect();
        manager(&lay);
        assert_eq!(auto_slot(6), 13);
    }

    #[test]
    fn save_as_new_leaves_the_autosaves_their_room() {
        // 13 of 50 with a heap, 6 autosaves kept: 7 manual saves at most
        assert!(keeps_autosave_room(6, 13, 50, 6) && !keeps_autosave_room(7, 13, 50, 6));
        // more autosaves kept than slots with a heap: one manual save at most
        assert!(keeps_autosave_room(0, 13, 50, 13) && !keeps_autosave_room(1, 13, 50, 13));
        assert!(!keeps_autosave_room(1, 13, 50, 40));
        // none kept (no such setting, the slider's least is 1): every slot with a heap
        assert!(keeps_autosave_room(12, 13, 50, 0) && keeps_autosave_room(12, 13, 50, -3));
        // one slot with a heap: its one manual save
        assert!(keeps_autosave_room(0, 1, 50, 6) && !keeps_autosave_room(1, 1, 50, 6));
        // no record with a heap (Master Quest beside 50 normal ones), or all of them: no limit here
        assert!(keeps_autosave_room(49, 0, 50, 6) && keeps_autosave_room(49, 50, 50, 6));
        assert!(keeps_autosave_room(5, 6, 6, 6), "the game's own 6");
    }

    /// #3509: a fresh quest, Save as New as often as the list lets it, autosaves between: every autosave finds a slot
    /// with a caption heap, whatever the autosaves kept.
    #[test]
    fn a_fresh_quest_always_has_a_slot_with_a_caption_heap_for_its_autosave() {
        use crate::menu::{ListRec, entries_with};
        for limit in [1, 2, 6, 12, 13, 40, 49] {
            let mut recs: Vec<Rec> = (0..50).map(|slot| Rec { slot, ..Rec::default() }).collect();
            let heaps: Vec<bool> = (0..50).map(|s| s < 13).collect();
            let now = Now::default();
            for step in 0..400u32 {
                let date = [2000 + step, 0, 0, 0, 0, 0];
                if step % 3 != 2 {
                    let list: Vec<ListRec> = recs
                        .iter()
                        .map(|r| ListRec { slot: r.slot, usable: r.usable, autosave: r.autosave, caption: r.slot < 13 })
                        .collect();
                    let new = entries_with(&list, limit).1;
                    if new >= 0 {
                        recs[new as usize] = Rec { slot: new, usable: true, date, ..Rec::default() };
                    }
                    continue;
                }
                let room = within_room(&recs, &heaps).expect("13 of 50 with a heap");
                let slot = room.real(choose::choose_auto(&room.recs, AutoReq::default(), &now, limit as usize, true));
                assert!((0..13).contains(&slot), "autosaves kept {limit}, step {step}: the autosave's slot {slot}");
                recs[slot as usize] = Rec { slot, usable: true, autosave: 1, date, ..Rec::default() };
            }
            let manual = recs.iter().filter(|r| r.usable && r.autosave != 1).count();
            assert_eq!(manual, 13 - limit.min(12) as usize, "autosaves kept {limit}: the manual saves made");
        }
    }

    /// #3509's stopgap, the reserve-stopped case: an overwrite refreshes the slot's own record, a heap or none (a save
    /// made before), and the refresh takes an unused record without a heap only when none with one is left.
    #[test]
    fn the_refresh_falls_back_to_a_record_without_a_caption_heap() {
        let mut lay: Vec<Lay> = (0..13).map(|i| Lay { save: Some(0), age: 2000 + i, ..boot(i) }).collect();
        lay.push(Lay { save: Some(0), age: 1999, ..boot(20) });
        lay.extend((13..50).filter(|&i| i != 20).map(boot));
        manager(&lay);
        assert_eq!(refresh_record(PTRS, 50, 20), Some(rec_at(13)), "slot 20's own record, saved over");
        assert_eq!(refresh_record(PTRS, 50, 14), Some(rec_at(14)), "every one with a heap held: the first unused");
    }

    /// #3509 (BeanBot L1): Master Quest's records with a caption heap are no run of slot numbers: free ones with a
    /// heap at boot (here slots 0 to 2) and the record of each save as the save loads (here slot 13, its one manual save,
    /// newest first in the array as the game sorts it). The choosers go by those records as the Save's list does: the
    /// ordinary Save goes over that manual save (the list's one entry, the game's confirm), never into slot 0 beside
    /// it, and an autosave goes into a free record with a heap, never over the save nor into a slot whose record has
    /// none.
    #[test]
    fn a_sparse_master_quest_is_chosen_over_by_its_records_with_a_heap() {
        use crate::menu::{ListRec, entries_with};
        let mut lay = vec![Lay { heap: true, save: Some(0), age: 2030, ..boot(13) }];
        lay.extend((0..50).filter(|&i| i != 13).map(|i| Lay { heap: i < 3, ..boot(i) }));
        manager_in(&lay, true);
        assert_eq!(caption_room(MGR), Some(4), "three free records and the save's");
        let list: Vec<ListRec> = lay
            .iter()
            .map(|r| ListRec { slot: r.slot as i32, usable: r.save.is_some(), autosave: 0, caption: r.heap })
            .collect();
        assert_eq!(entries_with(&list, 6).0, [(0, 13)], "the Save's list: the one manual save, slot 13");
        assert_eq!(manual_slot(), 13, "the ordinary Save goes over the list's one manual save, slot 13, not beside it");
        let auto = auto_slot(6);
        assert!(
            (0..3).contains(&auto),
            "the autosave went into slot {auto}: not a free record with a caption heap (#3509)"
        );
    }

    #[test]
    fn a_place_string_is_cut_as_the_game_cuts_it() {
        host_sys::fake::reset();
        host_sys::fake::map(0x8400_0000, 0x1000);
        assert!(mem::write_bytes(0x8400_0000, 0, b"Kakariko Village\0"));
        assert_eq!(read_string(0x8400_0000, 0x80), "Kakariko Village");
        assert_eq!(read_string(0x8400_0000, 5), "Kaka", "its last byte the NUL");
        assert_eq!(read_string(0x8400_0000, -1), "Kakariko Village", "a capacity of none: to the NUL");
        assert_eq!(read_string(0, 0x80), "", "no string");
    }

    #[test]
    fn the_choosers_keep_to_the_slots_with_a_caption_heap() {
        // 50 slots, the first 13 with a heap (#3509, the reserve-stopped case): 13 manual saves in them, the rest unused
        let rec = |slot: i32, usable: bool, autosave: u8| Rec { slot, usable, autosave, ..Rec::default() };
        let recs: Vec<Rec> = (0..50).map(|s| rec(s, s < 13, 0)).collect();
        let heaps: Vec<bool> = (0..50).map(|s| s < 13).collect();
        let now = Now::default();
        let req = AutoReq::default();
        let auto = |recs: &[Rec], heaps: &[bool]| {
            let room = within_room(recs, heaps).expect("some with a heap");
            room.real(choose::choose_auto(&room.recs, req, &now, 6, true))
        };
        assert_eq!(choose::choose_auto(&recs, req, &now, 6, true), 13, "as read: a slot past the heaps");
        let room = within_room(&recs, &heaps).expect("13 of 50");
        assert_eq!(room.recs.len(), 13);
        assert_eq!(room.real(choose::choose_manual(&room.recs, "", -1)), 0, "the first manual save in the array");
        assert_eq!(auto(&recs, &heaps), -1, "every slot with a heap held: none");
        // an autosave among them: the autosave is replaced, as with every slot held
        let mut with_auto = recs.clone();
        with_auto[7].autosave = 1;
        assert_eq!(auto(&with_auto, &heaps), 7);
        // one slot with a heap free: it, also when the array's order is not the slots'
        let mut free = recs.clone();
        free[12].usable = false;
        free.reverse();
        let mut rev = heaps.clone();
        rev.reverse();
        let room = within_room(&free, &rev).expect("13 of 50");
        assert_eq!(room.real[0], 12, "the array's order kept");
        assert_eq!(auto(&free, &rev), 12);
        assert_eq!(room.real(choose::choose_manual(&room.recs, "", -1)), 11, "the newest manual save, first");
        // an unused record with a heap whose number a save holds (a refresh moved that save into another record): a
        // free number in its place, never the save's
        let mut moved = recs.clone();
        (moved[12].slot, moved[12].usable) = (5, false);
        (moved[40].slot, moved[40].usable) = (12, true);
        let room = within_room(&moved, &heaps).expect("13 of 50");
        assert_eq!(room.real[12], 13, "the lowest slot no save holds");
        assert_eq!(auto(&moved, &heaps), 13);
        // no record with a heap (the game's own run), or all of them: as read
        assert_eq!(within_room(&recs, &[false; 50]), None);
        assert_eq!(within_room(&recs, &[true; 50]), None);
        assert_eq!(room.real(-1), -1, "none stays none");
        assert_eq!(room.real(13), -1, "past the records: none");
    }

    #[test]
    fn the_pick_is_kept_until_set_again() {
        set_picked(7);
        assert_eq!(picked(), 7);
        assert_eq!(picked(), 7, "asked twice for one save");
        set_picked(-3);
        assert_eq!(picked(), -1, "a negative pick is none");
    }

    /// A save written into the record of `slot` as the game leaves it at boot (record i, slot i): an autosave (1) or a
    /// manual save (0), saved in the year `age`, its place under the place test or not (`protect`; the current place
    /// is empty, so every such record is protected).
    fn save_into(slot: i32, save: u8, age: u32, protect: bool) {
        let rec = rec_at(slot as u64);
        assert!(mem::write::<u8>(rec, l::REC_USABLE, 0xff) && mem::write::<u8>(rec, l::REC_AUTOSAVE, save));
        assert!(mem::write::<u8>(rec, l::REC_FLAG_1435, u8::from(protect)) && mem::write::<u32>(rec, l::REC_DATE, age));
    }

    /// Whether the record of `slot` holds an autosave.
    fn holds_autosave(slot: i32) -> bool {
        let rec = rec_at(slot as u64);
        mem::read::<u8>(rec, l::REC_USABLE).is_some_and(|u| u & 1 != 0)
            && mem::read::<u8>(rec, l::REC_AUTOSAVE) == Some(1)
    }

    /// #3509: a fresh quest played on autosaves alone before its first manual save. However many autosaves are kept,
    /// they leave one slot with a caption heap free, and the first manual save (the game's own confirm, no pick) goes
    /// into it: never past the slots with a heap (a blank card), never over an autosave.
    #[test]
    fn autosaves_alone_leave_the_first_manual_save_a_slot_with_a_caption_heap() {
        for protect in [false, true] {
            for limit in [6, 12, 13, 40] {
                manager(&(0..50).map(boot).collect::<Vec<_>>());
                for step in 0..60u32 {
                    let slot = auto_slot(limit);
                    if slot < 0 {
                        continue; // (every autosave protected at a full list: the game writes none either)
                    }
                    if !protect {
                        assert!(
                            (0..13).contains(&slot),
                            "autosaves kept {limit}, step {step}: an autosave into slot {slot}, which has no caption \
                             heap: a blank card (#3509)"
                        );
                    }
                    save_into(slot, 1, 2000 + step, protect);
                }
                let slot = manual_choice(MGR, 50, -1, || Some(String::new())).unwrap();
                assert!(
                    (0..13).contains(&slot),
                    "autosaves kept {limit} (protected: {protect}): the first manual save into slot {slot}, which has \
                     no caption heap: a blank card (#3509)"
                );
                assert!(
                    !holds_autosave(slot),
                    "autosaves kept {limit} (protected: {protect}): the first manual save over the autosave in slot \
                     {slot}: the slot left for it was taken"
                );
            }
        }
    }

    /// #3509: autosaves made before hold every slot with a caption heap (a run without the cap, or more autosaves
    /// kept than those slots): an ordinary Save (no pick) never saves over one of them unasked. It goes where the game
    /// sent it before, the first slot no save holds.
    #[test]
    fn an_ordinary_save_never_replaces_an_autosave_unasked() {
        manager(&(0..50).map(boot).collect::<Vec<_>>());
        for s in 0..13 {
            save_into(s, 1, 2000 + s as u32, false);
        }
        let slot = manual_choice(MGR, 50, -1, || Some(String::new())).unwrap();
        assert!(!holds_autosave(slot), "the manual save went over the autosave in slot {slot} with no choice asked");
        assert_eq!(slot, 13, "where the game sent it before: the first slot no save holds");
    }

    /// #3509: the cap on the slots with a caption heap never keeps an autosave the game would write. Eight manual
    /// saves and five autosaves hold the 13 slots with a heap, six autosaves kept and all five protected by the place
    /// rule: below their limit, the game writes the autosave into the first free slot (13, past the heaps, blank, as
    /// before). Six of them at the limit: the game's own rules refuse it, and none is written.
    #[test]
    fn an_autosave_below_its_limit_is_written_where_the_game_writes_it() {
        manager(&(0..50).map(boot).collect::<Vec<_>>());
        for s in 0..13 {
            save_into(s, u8::from(s >= 8), 2000 + s as u32, s >= 8);
        }
        assert_eq!(auto_slot(6), 13, "five protected autosaves of six kept: the game writes this one, so must we");
        manager(&(0..50).map(boot).collect::<Vec<_>>());
        for s in 0..13 {
            save_into(s, u8::from(s >= 7), 2000 + s as u32, s >= 7);
        }
        assert_eq!(auto_slot(6), -1, "six protected autosaves of six kept: the game writes none, nor do we");
    }

    /// #3509: an extra caption heap is made only where the parent keeps the reserve, and a free room that cannot be
    /// read is not risked. The creation site keeps the game's later room; the load site, after it, only a margin.
    #[test]
    fn an_extra_caption_heap_stops_at_the_reserve() {
        let need = 0xCC000 + l::CAPTION_EXTRA + l::HEAP_HEADER;
        for reserve in [l::CAPTION_RESERVE, l::CAPTION_RESERVE_LOAD] {
            assert!(!room_for_extra(None, need, reserve), "the free room was not read");
            assert!(!room_for_extra(Some(need + reserve - 1), need, reserve));
            assert!(room_for_extra(Some(need + reserve), need, reserve));
            assert!(room_for_extra(Some(u64::MAX), need, reserve), "no overflow on a made-up free size");
        }
        const { assert!(l::CAPTION_RESERVE_LOAD < l::CAPTION_RESERVE, "the load site runs after the room is taken") };
    }

    /// #3509 (BeanBot L4): a fresh Master Quest game has as many records with a heap as Normal has from the game (13),
    /// so Save as New is offered for 7 manual saves beside the 6 autosaves, as in Normal, not 1 beside its three.
    /// That the budget at the largest picture still funds all 13 is checked end to end by
    /// `a_full_boot_at_the_largest_picture_funds_master_quests_free_records_before_normal_s_unused_ones`.
    #[test]
    fn a_fresh_master_quest_has_room_for_as_many_saves_as_normal() {
        const { assert!(l::MQ_FREE == 13, "normal's records the game gives a heap") };
        let room = (0..50).filter(|&slot| gets_heap_at_boot(true, slot, false)).count();
        assert_eq!(room, 13, "a fresh Master Quest's records with a heap at boot");
        for manual in 0..7 {
            assert!(keeps_autosave_room(manual, room, 50, 6), "Save as New with {manual} manual saves");
        }
        assert!(!keeps_autosave_room(7, room, 50, 6), "the autosaves keep their 6");
    }

    /// #3509: every normal record gets a heap at boot; Master Quest its first free ones and those whose slot holds a
    /// save on disk, its others as a save made in play loads.
    #[test]
    fn master_quest_gets_only_its_free_and_saved_records_at_boot() {
        for slot in 0..l::MQ_FREE {
            assert!(gets_heap_at_boot(true, slot, false), "Master Quest's free record {slot}");
        }
        assert!(!gets_heap_at_boot(true, l::MQ_FREE, false), "an unused one comes with its save");
        assert!(!gets_heap_at_boot(true, 49, false));
        assert!(gets_heap_at_boot(true, 27, true), "a slot with a save on disk");
        for slot in 0..50 {
            assert!(gets_heap_at_boot(false, slot, false), "every normal record");
        }
    }

    /// #3509 (BeanBot L3): which slots hold a save on disk, each quest's own, as the mod numbers the folders: a folder
    /// without its `caption.sav` or an empty `progress.sav` is none, and a folder that is no slot is passed over.
    #[test]
    fn the_saves_on_disk_are_read_by_quest_and_slot() {
        let profile = std::env::temp_dir().join(format!("longshot-save-slots-saved-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&profile);
        let root = profile;
        let profile = root.join("save").join(api::save_start::ACCOUNT);
        for (folder, progress, caption) in [
            ("slot_026", "x", true),
            ("slot_032", "x", true),
            ("slot_00", "x", true),
            ("slot_26", "x", true),  // normal 13
            ("slot_07", "x", true),  // Master Quest 1
            ("slot_27", "x", true),  // Master Quest 13
            ("slot_28", "x", false), // no caption.sav
            ("slot_30", "", true),   // an empty progress.sav
            ("slot_100", "x", true), // no slot
        ] {
            let dir = profile.join(folder);
            std::fs::create_dir_all(&dir).unwrap();
            std::fs::write(dir.join("progress.sav"), progress).unwrap();
            if caption {
                std::fs::write(dir.join("caption.sav"), "x").unwrap();
            }
        }
        assert_eq!(saved_in(&profile), [1 | 1 << 13, 1 << 1 | 1 << 13]);
        assert_eq!(saved_in(&profile.join("none")), [0, 0], "no folder: no save");
        let other = root.join("save/other/slot_04");
        std::fs::create_dir_all(&other).unwrap();
        for file in ["progress.sav", "caption.sav"] {
            std::fs::write(other.join(file), "x").unwrap();
        }
        // (written through a handle that may write: Windows sets no time through a read-only one)
        std::fs::File::options()
            .write(true)
            .open(other.join("progress.sav"))
            .unwrap()
            .set_modified(std::time::SystemTime::now() + std::time::Duration::from_secs(60))
            .unwrap();
        let _guard = lock(&CAPTION_RUN);
        host_sys::fake::reset();
        host_sys::fake::set_dir(host_sys::paths::Dir::Saves, &root);
        forget_caption_run();
        scan_saves();
        assert_eq!(SAVED.each_ref().map(|q| q.load(Ordering::Relaxed)), [1 | 1 << 13, 1 << 1 | 1 << 13]);
        forget_caption_run();
        let _ = std::fs::remove_dir_all(&root);
        let saved = [1 << 13 | 1 << 40, 1 << 1 | 1 << 13];
        assert_eq!(saves_around(saved, false, 13), (true, 3), "normal 40 and Master Quest's two after it");
        assert_eq!(saves_around(saved, false, 41), (false, 2), "Master Quest's two after the normal loop");
        assert_eq!(saves_around(saved, true, 1), (true, 1));
        assert_eq!(saves_around(saved, true, 49), (false, 0));
    }

    /// #3509 (BeanBot L3): at the largest output the room for extra heaps is short. A player with no normal save and
    /// eight Master Quest saves past its free records: unused normal records no longer take the room first, so every
    /// save's record gets its heap at boot, and the unused ones take only the room left (the cap keeps new saves off
    /// those without one). An unused normal record also leaves room for Master Quest's free records (all made after
    /// it), so here none of them is made: the 9 heaps of room are the 8 saves and the first free Master Quest record.
    /// The boot as the creation site walks it: the game's parent full from normal record 13 on, each extra taking
    /// `need` of the free room. Driven end to end through the creation site, this order is
    /// `a_full_boot_at_the_largest_picture_funds_master_quests_free_records_before_normal_s_unused_ones`.
    #[test]
    fn saves_on_disk_take_the_room_before_unused_records() {
        let need = 0xCC000 + l::CAPTION_EXTRA + l::HEAP_HEADER;
        let saved: [u64; 2] = [0, (20..28).fold(0, |v, s| v | 1 << s)];
        // (room for the reserve and 9 heaps: the 8 saves of Master Quest, and one more)
        let mut free = l::CAPTION_RESERVE + 9 * need;
        let mut heaped = [Vec::new(), Vec::new()];
        for (mq, slots) in [(false, 13..50), (true, 0..50)] {
            for slot in slots {
                let (is_saved, later_saves) = saves_around(saved, mq, slot);
                let ahead = later_saves + if mq { 0 } else { mq_free_left(saved) };
                if gets_heap_at_boot(mq, slot, is_saved)
                    && room_for_extra(Some(free), need, boot_reserve(is_saved, ahead, need))
                {
                    free -= need;
                    heaped[usize::from(mq)].push(slot);
                }
            }
        }
        let mq_saves: Vec<u32> = (20..28).collect();
        assert!(
            mq_saves.iter().all(|s| heaped[1].contains(s)),
            "every Master Quest save's record gets its heap at boot, before unused normal records: {heaped:?}"
        );
        assert!(heaped[0].is_empty(), "an unused normal record keeps the saves' and MQ free records' room: {heaped:?}");
        assert_eq!(heaped[1][0], 0, "the one heap past the saves': Master Quest's first free record");
        assert_eq!(&heaped[1][1..], mq_saves.as_slice(), "then its saves");
        assert_eq!(free, l::CAPTION_RESERVE, "the reserve kept");
    }

    /// #3509: the game's create is called in the parent with the record's size and the name, and a heap's free room is
    /// its vtable's getFreeSize (the guest calls the callbacks make).
    #[test]
    fn the_create_is_called_in_a_parent_that_knows_its_free_room() {
        use host_sys::call::CallResult;
        host_sys::fake::reset();
        host_sys::fake::map(0x8500_0000, 0x8000);
        host_sys::fake::map(0x8510_0000, 0x1000);
        let (rec, parent, name) = (0x8510_0000, 0x8500_0000, 0x8400_0000u64);
        assert!(mem::write::<u64>(rec, l::REC_PICTURE, 0xCC000));
        // (the parent heap's vtable, its getFreeSize at +0x80: the heap itself is the answer)
        let (heap, vt, free) = (0x8500_1000, 0x8500_2000, 0x8500_3000);
        assert!(mem::write::<u64>(heap, 0, vt));
        assert!(mem::write::<u64>(vt, hl::VT_FREE_SIZE.offset(), free));
        host_sys::fake::add_function(free, move |a| CallResult {
            x0: if a[0] == heap { 0x12_3456 } else { 0 },
            ..CallResult::default()
        });
        // (the create: the size, the name's frame, the parent, and the game's 8, 1 and 0)
        let create = 0x8500_4000;
        host_sys::fake::add_function(create, move |a| {
            let name_ok = host_sys::fake::read(a[1], 8) == name.to_le_bytes().to_vec();
            let ok =
                a[0] == 0xCC000 + l::CAPTION_EXTRA && a[2] == parent && a[3] == 8 && a[4] == 1 && a[5] == 0 && name_ok;
            CallResult { x0: if ok { 0x8600_0000 } else { 0 }, ..CallResult::default() }
        });
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = 0x8510_0800; // (the frame the create's name goes in, below the site's stack)
        let mut g = GuestCtx::new(&mut raw);
        assert_eq!(heap_free(&mut g, heap), Some(0x12_3456), "getFreeSize called with the heap");
        assert_eq!(heap_parent(heap), None, "this heap names no parent");
        // (a call the host refuses is no heap: x0 is 0, not the size the registers held)
        assert_eq!(run_create(&mut g, 0x8500_5000, [7; 6]), 0, "a refused create made nothing");
        assert!(create_heap(&mut g, create, rec, parent, name), "the create got its arguments");
        assert_eq!(mem::read::<u64>(rec, l::REC_CAPTION_HEAP), Some(0x8600_0000), "the heap is the record's");
        assert!(!create_heap(&mut g, create, 0, parent, name), "no record's size, no call");
        assert!(!create_heap(&mut g, create, rec, heap, name), "a create that made nothing is no heap");
        assert_eq!(
            mem::read::<u64>(rec, l::REC_CAPTION_HEAP),
            Some(0x8600_0000),
            "a failed create leaves the record's heap alone (its x0, 0, is not stored)"
        );
    }

    /// The caption heaps' statics are one run's: the tests that set them take turns.
    static CAPTION_RUN: std::sync::Mutex<()> = std::sync::Mutex::new(());

    /// Leaves no fake address in the load site's statics: the stand-in memory they named is gone after a test.
    fn forget_caption_run() {
        SCANNED.store(false, Ordering::Relaxed);
        CREATE.store(0, Ordering::Relaxed);
        PARENT.store(0, Ordering::Relaxed);
        NAME.store(0, Ordering::Relaxed);
    }

    /// #3509: the game's create has no room for the record (it answers null in GameUI's heap), so the mod makes the
    /// heap one level up, in ModuleSystem (the retry's x2), and leaves it in x0, where the game's next instruction
    /// (`str x0, [x19, #0x20]`) stores it in the record. The name is the game's: x1 points at its pointer, one word
    /// (`str x10, [sp, #0x20]`; f_809df710 reads `[x1]`), which the mod's frame carries.
    #[test]
    fn a_record_the_game_had_no_room_for_gets_its_heap_from_module_system() {
        use host_sys::call::CallResult;
        use std::sync::{Arc, Mutex};
        let _run = lock(&CAPTION_RUN);
        host_sys::fake::reset();
        const BASE: u64 = 0x8700_0000;
        host_sys::fake::map(BASE, 0x4000);
        let (gameui, module, vt, free) = (BASE + 0x100, BASE + 0x200, BASE + 0x300, BASE + 0x400);
        let (rec, name_cell, name_text) = (BASE + 0x500, BASE + 0x600, BASE + 0x700);
        let (create, new_heap, stack) = (BASE + 0x800, BASE + 0x3000, BASE + 0x3e00);
        let need = 0xCC000 + l::CAPTION_EXTRA + l::HEAP_HEADER;
        assert!(mem::write::<u64>(rec, l::REC_PICTURE, 0xCC000) && mem::write::<u32>(rec, l::REC_SLOT, 5));
        assert!(mem::write::<u64>(rec, l::REC_CAPTION_HEAP, 0));
        // (GameUI's parent, ModuleSystem; its getFreeSize leaves the heap, the reserve and the room this unused
        // normal record keeps for Master Quest's 13 free records ahead of it; no save on disk, as preset below)
        assert!(mem::write::<u64>(gameui, hl::PARENT.offset(), module));
        assert!(mem::write::<u64>(module, 0, vt) && mem::write::<u64>(vt, hl::VT_FREE_SIZE.offset(), free));
        host_sys::fake::add_function(free, move |_| CallResult {
            x0: need + l::CAPTION_RESERVE + 13 * need + 1,
            ..CallResult::default()
        });
        SAVED[0].store(0, Ordering::Relaxed);
        SAVED[1].store(0, Ordering::Relaxed);
        SCANNED.store(true, Ordering::Relaxed);
        assert!(mem::write::<u64>(name_cell, 0, name_text));
        let calls = Arc::new(Mutex::new(Vec::new()));
        let seen = Arc::clone(&calls);
        host_sys::fake::add_function(create, move |a| {
            lock(&seen).push(a[2]);
            let name_ok = host_sys::fake::read(a[1], 8) == name_text.to_le_bytes().to_vec();
            let ok = a[0] == 0xCC000 + l::CAPTION_EXTRA && a[3] == 8 && a[4] == 1 && a[5] == 0 && name_ok;
            CallResult { x0: if ok && a[2] == module { new_heap } else { 0 }, ..CallResult::default() }
        });
        let mut raw = guest::Ctx::zeroed();
        raw.x[19] = rec;
        raw.x[0] = 0xCC000 + l::CAPTION_EXTRA;
        raw.x[1] = name_cell;
        raw.x[2] = gameui;
        raw.x[3] = 8;
        raw.x[4] = 1;
        raw.x[5] = 0;
        raw.x[31] = stack;
        let mut g = GuestCtx::new(&mut raw);
        caption_heap(&mut g, create, 50);
        assert_eq!(*lock(&calls), [gameui, module], "the game's create in GameUI, then the retry in ModuleSystem");
        assert_eq!(g.x(0), new_heap, "the heap left in x0 for the game's `str x0, [x19, #0x20]`");
        assert_eq!(mem::read::<u64>(rec, l::REC_CAPTION_HEAP), Some(0), "the creation site leaves +0x20 to the game");
        // (what the load site reads: the create, the heap its records are made in, and the name's pointer)
        assert_eq!(CREATE.load(Ordering::Relaxed), create, "the load site's create kept");
        assert_eq!(PARENT.load(Ordering::Relaxed), gameui, "the load site's parent kept");
        assert_eq!(NAME.load(Ordering::Relaxed), name_text, "the load site's name kept");
        forget_caption_run();
    }

    /// #3509: the run's counters cleared as a manager is made, and the load site's create, parent and name kept: a
    /// manager made again (the boot makes both it and the records) starts its counts over, and a clear that took the
    /// create would leave the load site with nothing if the records did not run after it.
    #[test]
    fn a_manager_made_again_starts_the_run_s_counts_over() {
        let _run = lock(&CAPTION_RUN);
        MADE.store(7, Ordering::Relaxed);
        EXTRA_NORMAL.store(3, Ordering::Relaxed);
        EXTRA_MQ.store(1, Ordering::Relaxed);
        FREE_BEFORE.store(123, Ordering::Relaxed);
        LOAD_SAID.store(true, Ordering::Relaxed);
        BOOT_REFUSED.store(true, Ordering::Relaxed);
        LOAD_REFUSED.store(true, Ordering::Relaxed);
        CREATE.store(0x8700_0100, Ordering::Relaxed);
        PARENT.store(0x8700_0200, Ordering::Relaxed);
        NAME.store(0x8700_0300, Ordering::Relaxed);
        reset_caption_heaps();
        assert_eq!(MADE.load(Ordering::Relaxed), 0, "the records made start over");
        assert_eq!((EXTRA_NORMAL.load(Ordering::Relaxed), EXTRA_MQ.load(Ordering::Relaxed)), (0, 0));
        assert_eq!(FREE_BEFORE.load(Ordering::Relaxed), NO_FREE);
        assert!(!LOAD_SAID.load(Ordering::Relaxed) && !BOOT_REFUSED.load(Ordering::Relaxed));
        assert!(!LOAD_REFUSED.load(Ordering::Relaxed), "a new run's refusals are said again");
        assert_eq!(CREATE.load(Ordering::Relaxed), 0x8700_0100, "the load site keeps its create");
        assert_eq!(PARENT.load(Ordering::Relaxed), 0x8700_0200, "and its parent");
        assert_eq!(NAME.load(Ordering::Relaxed), 0x8700_0300, "and its name");
        forget_caption_run();
    }

    /// #3509: a record whose save loads gets its heap from the same create when it has none (a Master Quest save, or
    /// one the reserve stopped) and it is stored in its `+0x20`; a record without a save, one with a heap, a create
    /// that makes nothing, and a parent with less than the reserve left are all left as they were.
    #[test]
    fn a_saving_record_without_a_heap_gets_one_as_its_save_loads() {
        use host_sys::call::CallResult;
        use std::sync::Arc;
        use std::sync::atomic::AtomicUsize;
        let _run = lock(&CAPTION_RUN);
        host_sys::fake::reset();
        const BASE: u64 = 0x8800_0000;
        host_sys::fake::map(BASE, 0x4000);
        let (gameui, module, vt, free) = (BASE + 0x100, BASE + 0x200, BASE + 0x300, BASE + 0x400);
        let (rec, name_text) = (BASE + 0x500, BASE + 0x700);
        let (create, new_heap, stack) = (BASE + 0x800, BASE + 0x3000, BASE + 0x3e00);
        let need = 0xCC000 + l::CAPTION_EXTRA + l::HEAP_HEADER;
        assert!(mem::write::<u64>(rec, l::REC_PICTURE, 0xCC000) && mem::write::<u8>(rec, l::REC_USABLE, 1));
        assert!(mem::write::<u64>(rec, l::REC_CAPTION_HEAP, 0));
        assert!(mem::write::<u64>(gameui, hl::PARENT.offset(), module));
        assert!(mem::write::<u64>(module, 0, vt) && mem::write::<u64>(vt, hl::VT_FREE_SIZE.offset(), free));
        host_sys::fake::add_function(free, move |_| CallResult {
            x0: need + l::CAPTION_RESERVE_LOAD + 1,
            ..CallResult::default()
        });
        // (each call's heap a different one: a second heap made for a record that has one is seen)
        let calls = Arc::new(AtomicUsize::new(0));
        let counted = Arc::clone(&calls);
        host_sys::fake::add_function(create, move |a| {
            let n = counted.fetch_add(1, Ordering::Relaxed) as u64;
            CallResult {
                x0: if a[0] == 0xCC000 + l::CAPTION_EXTRA && a[2] == module { new_heap + n } else { 0 },
                ..CallResult::default()
            }
        });
        CREATE.store(create, Ordering::Relaxed);
        PARENT.store(gameui, Ordering::Relaxed);
        NAME.store(name_text, Ordering::Relaxed);
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = stack;
        let mut g = GuestCtx::new(&mut raw);
        caption_heap_load(&mut g, rec);
        assert_eq!(mem::read::<u64>(rec, l::REC_CAPTION_HEAP), Some(new_heap), "the heap stored in the record");
        assert_eq!(calls.load(Ordering::Relaxed), 1, "one create");
        // (a record without a save: no heap, no create)
        assert!(mem::write::<u64>(rec, l::REC_CAPTION_HEAP, 0) && mem::write::<u8>(rec, l::REC_USABLE, 0));
        caption_heap_load(&mut g, rec);
        assert_eq!(mem::read::<u64>(rec, l::REC_CAPTION_HEAP), Some(0), "no save, no heap");
        assert_eq!(calls.load(Ordering::Relaxed), 1, "no save, no create");
        // (a record with a heap already: as it is, no second heap — the game reads a record once a save and once a refresh)
        assert!(mem::write::<u64>(rec, l::REC_CAPTION_HEAP, new_heap) && mem::write::<u8>(rec, l::REC_USABLE, 1));
        caption_heap_load(&mut g, rec);
        assert_eq!(mem::read::<u64>(rec, l::REC_CAPTION_HEAP), Some(new_heap), "a heap already, unchanged");
        assert_eq!(calls.load(Ordering::Relaxed), 1, "a heap already: no second create, no second heap");
        // (the create makes nothing: nothing is stored, the size is not taken for a heap)
        assert!(mem::write::<u64>(rec, l::REC_CAPTION_HEAP, 0));
        let nothing = BASE + 0x900;
        host_sys::fake::add_function(nothing, |_| CallResult::default());
        CREATE.store(nothing, Ordering::Relaxed);
        caption_heap_load(&mut g, rec);
        assert_eq!(mem::read::<u64>(rec, l::REC_CAPTION_HEAP), Some(0), "a create that made nothing, no heap");
        assert_eq!(calls.load(Ordering::Relaxed), 1, "the create that makes nothing is not a heap");
        // (the load site's reserve: less than it left, no create)
        let tight = BASE + 0xa00;
        assert!(mem::write::<u64>(vt, hl::VT_FREE_SIZE.offset(), tight));
        host_sys::fake::add_function(tight, move |_| CallResult {
            x0: need + l::CAPTION_RESERVE_LOAD - 1,
            ..CallResult::default()
        });
        CREATE.store(create, Ordering::Relaxed);
        caption_heap_load(&mut g, rec);
        assert_eq!(mem::read::<u64>(rec, l::REC_CAPTION_HEAP), Some(0), "the reserve kept, no heap");
        assert_eq!(calls.load(Ordering::Relaxed), 1, "the reserve kept, no create");
        forget_caption_run();
    }

    /// #3509 (BeanBot S3, the user's budget order): a full boot driven through the creation site itself — the game's
    /// create in GameUI succeeding for its first 13 normal records only, then null, the mod's retry in ModuleSystem
    /// taking `need` of a fake free room for each heap it makes — at the largest picture's room (636.1 MiB free
    /// before the extras, a heap 852,224 B + 0x20, the 596 MiB reserve: room for 49 extras). With no save on disk,
    /// Master Quest's 13 free records are funded before normal's unused records past 13, so the last of those is
    /// the one refused (normal 49 of 50 records heaped, Master Quest 13), not Master Quest's last free one. The
    /// boot's first free read is kept, the refusal is said once a run, the load site leaves an unusable record and
    /// one with a heap alone, and a manager made again (a return to the title) starts the counts over. A second
    /// boot with saves on disk past Master Quest's free records funds those saves first. A third boot with saves
    /// on disk in all of Master Quest's free records (and a fourth with some of them) funds normal's unused
    /// records past 13 as before: those saves are counted once, with the saves ahead of an unused normal record,
    /// not again as its free records.
    #[test]
    fn a_full_boot_at_the_largest_picture_funds_master_quests_free_records_before_normal_s_unused_ones() {
        use host_sys::call::CallResult;
        use std::sync::Arc;
        use std::sync::atomic::AtomicUsize;
        let _run = lock(&CAPTION_RUN);
        host_sys::fake::reset();
        const BASE: u64 = 0x8900_0000;
        const RECS2: u64 = BASE + 0x1_0000;
        const STACK: u64 = BASE + 0x3_f000;
        host_sys::fake::map(BASE, 0x4_0000);
        let (gameui, module, vt, free_fn, create_fn) =
            (BASE + 0x100, BASE + 0x200, BASE + 0x300, BASE + 0x400, BASE + 0x800);
        let (name_cell, name_text) = (BASE + 0x500, BASE + 0x700);
        let need = 0xCC000 + l::CAPTION_EXTRA + l::HEAP_HEADER;
        assert_eq!(need, 852_224 + 0x20, "a caption heap at the largest picture");
        // (636.1 MiB free before the extras, as the boot log reads it: the reserve and 49 heaps, not 50)
        let free0: u64 = 6361 * (1 << 20) / 10;
        assert!(
            free0 >= l::CAPTION_RESERVE + 49 * need && free0 < l::CAPTION_RESERVE + 50 * need,
            "room for 49 extras"
        );
        assert!(mem::write::<u64>(gameui, hl::PARENT.offset(), module));
        assert!(mem::write::<u64>(module, 0, vt) && mem::write::<u64>(vt, hl::VT_FREE_SIZE.offset(), free_fn));
        assert!(mem::write::<u64>(name_cell, 0, name_text));
        let free_now = Arc::new(AtomicU64::new(free0));
        let free_seen = Arc::clone(&free_now);
        host_sys::fake::add_function(free_fn, move |_| CallResult {
            x0: free_seen.load(Ordering::Relaxed),
            ..CallResult::default()
        });
        let gui_calls = Arc::new(AtomicUsize::new(0));
        let mod_calls = Arc::new(AtomicUsize::new(0));
        let heap_seq = Arc::new(AtomicU64::new(0));
        let (gui_seen, mod_seen, seq_seen, free_charged) =
            (Arc::clone(&gui_calls), Arc::clone(&mod_calls), Arc::clone(&heap_seq), Arc::clone(&free_now));
        host_sys::fake::add_function(create_fn, move |a| {
            let name_ok = host_sys::fake::read(a[1], 8) == name_text.to_le_bytes().to_vec();
            if a[0] != 0xCC000 + l::CAPTION_EXTRA || a[3] != 8 || a[4] != 1 || a[5] != 0 || !name_ok {
                return CallResult::default();
            }
            let heap = |seen: &Arc<AtomicU64>| 0x8b00_0000 + 0x1000 * seen.fetch_add(1, Ordering::Relaxed);
            if a[2] == gameui {
                // (the game's parent, sized for its own records: its first 13 creations succeed, then null)
                let n = gui_seen.fetch_add(1, Ordering::Relaxed);
                CallResult { x0: if n < 13 { heap(&seq_seen) } else { 0 }, ..CallResult::default() }
            } else if a[2] == module {
                mod_seen.fetch_add(1, Ordering::Relaxed);
                free_charged.fetch_sub(need, Ordering::Relaxed);
                CallResult { x0: heap(&seq_seen), ..CallResult::default() }
            } else {
                CallResult::default()
            }
        });
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = STACK;
        let mut g = GuestCtx::new(&mut raw);
        // (one boot through the creation site: the normal loop, then Master Quest's, each record's heap left in x0
        // and stored by the game's own next instruction, as the site's caller does)
        let boot = |g: &mut GuestCtx<'_>, saved: [u64; 2]| {
            reset_caption_heaps();
            SAVED[0].store(saved[0], Ordering::Relaxed);
            SAVED[1].store(saved[1], Ordering::Relaxed);
            SCANNED.store(true, Ordering::Relaxed);
            gui_calls.store(0, Ordering::Relaxed);
            mod_calls.store(0, Ordering::Relaxed);
            free_now.store(free0, Ordering::Relaxed);
            for i in 0..100u64 {
                let rec = RECS2 + 0x600 * i;
                assert!(
                    mem::write::<u32>(rec, l::REC_SLOT, (i % 50) as u32)
                        && mem::write::<u64>(rec, l::REC_PICTURE, 0xCC000)
                        && mem::write::<u64>(rec, l::REC_CAPTION_HEAP, 0)
                        && mem::write::<u8>(rec, l::REC_USABLE, 0)
                );
            }
            for i in 0..100u64 {
                let rec = RECS2 + 0x600 * i;
                g.set_x(19, rec);
                g.set_x(0, 0xCC000 + l::CAPTION_EXTRA);
                g.set_x(1, name_cell);
                g.set_x(2, gameui);
                g.set_x(3, 8);
                g.set_x(4, 1);
                g.set_x(5, 0);
                g.set_x(31, STACK);
                caption_heap(g, create_fn, 50);
                assert!(mem::write::<u64>(rec, l::REC_CAPTION_HEAP, g.x(0)), "the game's store of the heap in +0x20");
            }
        };
        let heaped = |i: u64| mem::read::<u64>(RECS2 + 0x600 * i, l::REC_CAPTION_HEAP).unwrap_or(0) != 0;
        // (no save on disk: Master Quest's free records before normal's unused ones past 13)
        boot(&mut g, [0, 0]);
        assert_eq!(FREE_BEFORE.load(Ordering::Relaxed), free0, "the first free read, before any extra");
        assert_eq!(EXTRA_NORMAL.load(Ordering::Relaxed), 36, "normal's extras: slots 13 to 48");
        assert_eq!(EXTRA_MQ.load(Ordering::Relaxed), 13, "Master Quest's free records, all of them");
        assert!(BOOT_REFUSED.load(Ordering::Relaxed), "the refusal at the largest picture is said (once a run)");
        assert_eq!((0..50).filter(|&i| heaped(i)).count(), 49, "normal: its game's 13 and 36 extras, one refused");
        assert!(!heaped(49), "the last unused normal record past 13 is the one refused");
        assert_eq!((0..13).filter(|&s| heaped(50 + s)).count(), 13, "Master Quest: its first 13 records");
        assert!((13..50).all(|s| !heaped(50 + s)), "Master Quest's other unused records get no heap at boot");
        assert_eq!(free_now.load(Ordering::Relaxed), free0 - 49 * need, "49 extras taken, the reserve kept");
        assert_eq!(mod_calls.load(Ordering::Relaxed), 49, "49 heaps made in ModuleSystem");
        assert_eq!(CREATE.load(Ordering::Relaxed), create_fn, "the load site's create kept from the boot");
        assert_eq!(PARENT.load(Ordering::Relaxed), gameui, "and its parent");
        assert_eq!(NAME.load(Ordering::Relaxed), name_text, "and its name");
        // (the load site's early returns: a record with no save, and one with a heap already, are left alone)
        let refused_rec = RECS2 + 0x600 * 49;
        caption_heap_load(&mut g, refused_rec);
        assert_eq!(mem::read::<u64>(refused_rec, l::REC_CAPTION_HEAP), Some(0), "no save: no heap");
        assert!(mem::write::<u8>(RECS2 + 0x600 * 50, l::REC_USABLE, 1));
        caption_heap_load(&mut g, RECS2 + 0x600 * 50);
        assert!(heaped(50), "a heap already: unchanged");
        assert_eq!(mod_calls.load(Ordering::Relaxed), 49, "neither early return made a heap");
        // (a manager made again, as on a return to the title: the run's counts start over, the load site's kept)
        reset_caption_heaps();
        assert_eq!(MADE.load(Ordering::Relaxed), 0);
        assert_eq!(FREE_BEFORE.load(Ordering::Relaxed), NO_FREE);
        assert!(!BOOT_REFUSED.load(Ordering::Relaxed), "the next run's refusal is said again");
        assert_eq!(CREATE.load(Ordering::Relaxed), create_fn, "the load site keeps its create across the reset");
        // (saves on disk past Master Quest's free records: theirs first, then MQ's free ones, then normal's unused)
        let mq_saves = (20..28).fold(0u64, |v, s| v | 1 << s);
        boot(&mut g, [1 << 40, mq_saves]);
        assert_eq!(FREE_BEFORE.load(Ordering::Relaxed), free0, "the new run's first free read");
        assert_eq!(
            EXTRA_NORMAL.load(Ordering::Relaxed),
            28,
            "normal's extras: its save's and its unused ones to slot 39"
        );
        assert_eq!(EXTRA_MQ.load(Ordering::Relaxed), 21, "Master Quest's extras: its 13 free records and its 8 saves");
        assert!(heaped(40), "normal's save past 13 got its heap");
        assert!((41..50).all(|i| !heaped(i)), "normal's unused records past its save are refused first");
        assert!((0..13).all(|s| heaped(50 + s)), "Master Quest's free records all got theirs");
        assert!((20..28).all(|s| heaped(50 + s)), "every Master Quest save past 13 got its heap at boot");
        assert!(
            (13..20).all(|s| !heaped(50 + s)) && (28..50).all(|s| !heaped(50 + s)),
            "its other unused records: none"
        );
        assert_eq!(free_now.load(Ordering::Relaxed), free0 - 49 * need, "the same 49 extras, the reserve kept");
        // (saves on disk in Master Quest's free records: counted once, with the saves ahead of an unused normal
        // record, not again as its free ones — all 13 held, none free left, so an unused normal record keeps room
        // for those 13 saves alone and normal still gets its 36 extras, not 23 as the double count would leave)
        let mq_free_saves = (0..13).fold(0u64, |v, s| v | 1 << s);
        boot(&mut g, [0, mq_free_saves]);
        assert_eq!(
            EXTRA_NORMAL.load(Ordering::Relaxed),
            36,
            "normal's extras: slots 13 to 48 (the 13 ahead are Master Quest's saves, counted once)"
        );
        assert_eq!(EXTRA_MQ.load(Ordering::Relaxed), 13, "Master Quest's extras: its 13 saved free records");
        assert_eq!(mq_free_left([0, mq_free_saves]), 0, "no Master Quest free record is free");
        assert_eq!((0..50).filter(|&i| heaped(i)).count(), 49, "normal: its game's 13 and 36 extras, one refused");
        assert!(!heaped(49), "the last unused normal record past 13 is the one refused");
        assert!((0..13).all(|s| heaped(50 + s)), "every saved Master Quest free record got its heap");
        assert!((13..50).all(|s| !heaped(50 + s)), "Master Quest's other unused records get no heap at boot");
        assert_eq!(free_now.load(Ordering::Relaxed), free0 - 49 * need, "the same 49 extras, the reserve kept");
        assert_eq!(mod_calls.load(Ordering::Relaxed), 49, "49 heaps made in ModuleSystem");
        // (some of Master Quest's free records held: 5 saves and 8 free left, 13 ahead of an unused normal record
        // either way, so the same 36 normal extras and 13 Master Quest ones)
        let mq_some_free_saves = (0..5).fold(0u64, |v, s| v | 1 << s);
        boot(&mut g, [0, mq_some_free_saves]);
        assert_eq!(
            EXTRA_NORMAL.load(Ordering::Relaxed),
            36,
            "normal's extras: slots 13 to 48 (5 saves and 8 free records ahead, 13 in all)"
        );
        assert_eq!(EXTRA_MQ.load(Ordering::Relaxed), 13, "Master Quest's extras: its first 13 records");
        assert_eq!(mq_free_left([0, mq_some_free_saves]), 8, "Master Quest's free records still free: slots 5 to 12");
        assert_eq!((0..50).filter(|&i| heaped(i)).count(), 49, "normal: its game's 13 and 36 extras, one refused");
        assert!(!heaped(49), "the last unused normal record past 13 is the one refused");
        assert!((0..13).all(|s| heaped(50 + s)), "Master Quest's first 13 records all got theirs");
        assert!((13..50).all(|s| !heaped(50 + s)), "Master Quest's other unused records get no heap at boot");
        assert_eq!(free_now.load(Ordering::Relaxed), free0 - 49 * need, "the same 49 extras, the reserve kept");
        assert_eq!(mod_calls.load(Ordering::Relaxed), 49, "49 heaps made in ModuleSystem");
        forget_caption_run();
    }
}
