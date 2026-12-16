//! The title screen's skip on the game's side: whether the title's graph has started, and the pick of a save the save
//! list's card makes (SaveCard_Pick), made for a slot. With the title graph changed (`content::ainb::title`), the game
//! then loads that save its own way. `api::title_skip` picks on the main thread for automatic starts and at the title button wait for explicit slots.
//!
//! The pick: once the caption manager has loaded its records, the one of the slot, usable and with its screenshot, is
//! the save; its slot is written into the game data's `CaptionData.SelectedSavePathIndex` through the blackboard, as
//! the card does. The records' order need not be the slots'. The list holds the game's six records, or the save slots
//! mod's fifty a quest, each quest in its own array: a save's quest must be the list's (the manager's Master Quest
//! mode), or the same slot number would name the other quest's save.

use crate::call::{self, Caller};
use crate::flags::{self, GameData};
use crate::layout::title as layout;
use crate::mem;

/// What a pick came to.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Pick {
    /// Not yet: the title has not started, or the save list's records are not loaded. Asked again.
    NotYet,
    /// Picked: the game loads the slot's save.
    Picked,
    /// Picked another save than the one the files chose: the list's newest usable record, and the quest its list is
    /// in, because the chosen one's is not on the list (no usable record, or the list is the other quest's). Only for
    /// the automatic start in the newest save: a slot the launcher asked for is never swapped for another save.
    FellBack {
        /// The record's slot in that quest's list.
        record: u32,
        /// The quest the list is in: the save's folder is that quest's record (`save_start::file_slot`).
        master_quest: bool,
    },
    /// The list is there, but its manager or one of its records is still being read: ask again in a frame.
    Unready,
    /// It cannot be made (the reason, for the log).
    Cannot(&'static str),
}

/// Whether this is a game build the pick's addresses are of (`layout::title::places_for`): on another, nothing of
/// the skip's is made.
#[must_use]
pub fn this_build() -> bool {
    layout::places_for(&host_sys::info::build_id()).is_some()
}

/// Whether the title's graph has started (its first node set `UI_Debug_IsOpenedTitle`).
#[must_use]
pub fn opened() -> bool {
    GameData::current().and_then(|g| g.bool(flags::hash(layout::TITLE_OPENED.as_bytes()))) == Some(true)
}

/// The save list's pick of `record` in `quest`'s list, on `c`'s guest thread with a frame below its stack: `records`
/// is the list's length (the game's 6, or the save slots mod's 50 a quest), and `quest` the quest the save's folder
/// names, `None` for the game's own slots alone (no quest to tell apart, as before the mod). `fallback` says the
/// record is the automatic start's (the newest save, no slot asked for), not a slot the launcher asked for.
///
/// A record that is not on the list — the game gave its save no usable record (#3509's records without a caption
/// heap), or the list is the other quest's — is the end of a slot asked for: [`Pick::Cannot`], nothing picked, as
/// main (a start in the slot asked for, or none). For the automatic start (`fallback`) the newest usable record of
/// the list is picked in its place ([`Pick::FellBack`]), as the list's own pick would have. A manager or any record of
/// its list still being read is [`Pick::Unready`], never a list without a save: the list is read whole before the pick
/// ([`route`]).
pub fn pick(c: &mut impl Caller, quest: Option<bool>, record: u32, records: u32, fallback: bool) -> Pick {
    let Some(places) = layout::places_for(&host_sys::info::build_id()) else {
        return Pick::Cannot("this is not the game build the save list's addresses are of");
    };
    if !opened() {
        return Pick::NotYet;
    }
    if !(places.record.exists() && places.find_struct.exists() && places.set_int.exists()) {
        return Pick::Cannot("this game build has not the save list's functions");
    }
    let (Some(captions), Some(blackboard)) =
        (mem::read_ptr(places.captions_holder, 0), mem::read_ptr(places.blackboard_holder, 0))
    else {
        return Pick::NotYet;
    };
    if captions == 0 || blackboard == 0 {
        return Pick::NotYet;
    }
    // (the manager reads its records as the title starts: until it is ready there is no list to read, and a record
    // read too early looks like a list with no save at all)
    if mem::read::<u8>(captions, layout::MANAGER_STATE) != Some(layout::MANAGER_READY) {
        return Pick::Unready;
    }
    let Some(mq) = mem::read::<u8>(captions, layout::MANAGER_MQ) else { return Pick::NotYet };
    let master_quest = mq != 0;
    // (the list's quest must be the save's: the same record number names the other quest's save otherwise)
    let same_quest = quest.is_none_or(|q| q == master_quest);
    let Some(sp) = c.stack_pointer().and_then(|s| s.checked_sub(layout::FRAME)).map(|s| s & !0xf) else {
        return Pick::NotYet;
    };
    let out = sp + layout::FRAME_RECORD;
    // (every record of the list read first, the pick after: a record still being read anywhere in the list, before or
    // after the asked one, holds the pick, so it is never made from a list read in part)
    let mut list = Vec::new();
    // (the manager's `record` answers 0 past its list's own length, so the bound only has to be no short of it)
    for i in 0..u64::from(records) {
        if !mem::write::<u64>(out, 0, 0) {
            return Pick::NotYet;
        }
        match call::title::record(c, sp, captions, out, i, places.record) {
            Ok(true) => {}
            Ok(false) => break,
            Err(_) => return Pick::Cannot("the save list's records could not be read"),
        }
        let Some(rec) = mem::read_ptr(out, 0).filter(|&r| r != 0) else { continue };
        // (state 4 says the manager and every record of both arrays are read; a record of the active array that still
        // is not is not a save the list has, so ask again rather than take it for one)
        let read = layout::RECORD_READ.read(rec) == Some(layout::RECORD_READY);
        let usable = layout::RECORD_STATE.read(rec).is_some_and(|s| s & layout::RECORD_USABLE != 0)
            && layout::RECORD_SHOT.read(rec).is_some_and(|s| s != u64::MAX);
        list.push(Seen { read, usable, slot: layout::RECORD_SLOT.read(rec) });
    }
    match route(&list, same_quest, record, fallback) {
        Route::Wait => Pick::Unready,
        Route::Select { slot, asked: true } => set_selected(c, sp, blackboard, slot, places),
        Route::Select { slot, asked: false } => match set_selected(c, sp, blackboard, slot, places) {
            Pick::Picked => Pick::FellBack { record: slot, master_quest },
            other => other,
        },
        // (the manager is ready and its list read: a list with no usable record is a list with no save, at once)
        Route::NoSave => Pick::Cannot("the save list has no usable record of the slot"),
        Route::AskedNotOnList => Pick::Cannot(
            "the slot asked for is no usable record of the save list (no caption heap, or the other quest's), and a \
             slot asked for is never swapped for another save",
        ),
    }
}

/// A record of the save list as the pick read it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Seen {
    /// The record is read (its state byte the read one's).
    pub read: bool,
    /// Its save is one the list can load: usable, with its screenshot.
    pub usable: bool,
    /// Its slot number, when it could be read.
    pub slot: Option<u32>,
}

/// What the pick makes of the list it read ([`route`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Route {
    /// A record is still being read: nothing is picked yet.
    Wait,
    /// The list's record of `slot` is picked: the one asked for (`asked`), else the list's newest usable one.
    Select {
        /// The record's slot.
        slot: u32,
        /// Whether it is the record asked for.
        asked: bool,
    },
    /// The list is read and holds no usable record: no save to pick.
    NoSave,
    /// The list is read, the record asked for is not a usable one of it, and the pick may not fall back: nothing is
    /// picked (a slot the launcher asked for, asked for but not on the list).
    AskedNotOnList,
}

/// The pick's branch, from the list alone (kept newest first): wait while any of its records is still being read;
/// then the asked `record` when it is usable and the list is the save's quest (`same_quest`), else, when the pick may
/// fall back (`fallback`, the automatic start), the newest usable record, and when it may not, [`Route::AskedNotOnList`];
/// no usable record at all, no save.
#[must_use]
pub fn route(list: &[Seen], same_quest: bool, record: u32, fallback: bool) -> Route {
    if list.iter().any(|r| !r.read) {
        return Route::Wait;
    }
    let mut usable = list.iter().filter(|r| r.usable).filter_map(|r| r.slot);
    let newest = usable.clone().next();
    if same_quest && usable.any(|s| s == record) {
        return Route::Select { slot: record, asked: true };
    }
    match newest {
        None => Route::NoSave,
        Some(slot) if fallback => Route::Select { slot, asked: false },
        Some(_) => Route::AskedNotOnList,
    }
}

/// The list's record of `slot` made its pick, as the card does: `CaptionData.SelectedSavePathIndex` set through the
/// blackboard.
fn set_selected(c: &mut impl Caller, sp: u64, blackboard: u64, slot: u32, places: layout::Places) -> Pick {
    // (the struct's handle: 16 bytes cleared at the frame's base)
    if !mem::write_bytes(sp, 0, &[0u8; 16]) {
        return Pick::NotYet;
    }
    match call::title::find_struct(c, sp, blackboard, sp, layout::CAPTION_DATA, places.find_struct) {
        Ok(true) => match call::title::set_int(c, sp, blackboard, slot, sp, layout::SELECTED_SAVE, places.set_int) {
            Ok(()) => Pick::Picked,
            Err(_) => Pick::Cannot("the game data's int could not be set"),
        },
        Ok(false) => Pick::Cannot("the game data has no CaptionData"),
        Err(_) => Pick::Cannot("the game data's struct lookup could not be called"),
    }
}

/// The fake game the pick's tests drive, shared with the crates above game-core (`api`'s `title_skip::step` tests,
/// which set the skip to `changed` and let the pick run): the title's flag, the caption manager's records and the
/// blackboard, in the stand-in host's memory.
#[cfg(any(test, feature = "fake"))]
pub mod fake {
    use super::*;
    use crate::flags::FlagKind;
    use crate::locations::{Location, fake as locations};
    use host_sys::call::CallResult;
    use host_sys::fake;

    /// The caption manager's stand-in address.
    pub const MGR: u64 = 0x8000_0000;
    /// The stand-in holder the flags manager pointer is read through.
    pub const HOLDER: u64 = 0x8100_0000;
    /// The guest stack the pick calls on.
    pub const STACK: u64 = 0x8200_0000;
    /// Where the records the manager hands out stand.
    pub const REC: u64 = 0x8300_0000;
    /// The slots the two holders sit in: this test's build's own, named in the table like the game's pair. (0x2000
    /// apart: each is mapped for two pages around its slot, and the fake host refuses an overlapping map.)
    pub const CAPTIONS_SLOT: u64 = 0x9800_0000;
    /// ... and the blackboard's.
    pub const BLACKBOARD_SLOT: u64 = 0x9800_2000;
    /// The caption manager.
    pub const CAPTIONS: u64 = 0x8400_0000;
    /// The game data's blackboard.
    pub const BLACKBOARD: u64 = 0x8500_0000;
    /// Where this fake build's record reader, struct finder and int setter stand (never mapped: the fake host answers
    /// them by name, as it does every function a test registers).
    pub const RECORD_FN: u64 = 0x9d00_2000;
    /// ... the struct finder's.
    pub const FIND_FN: u64 = 0x9d00_2100;
    /// ... and the int setter's.
    pub const SET_INT_FN: u64 = 0x9d00_2200;

    /// The game as the pick sees it: the title's flag (`opened`), the caption manager's records (slot 4 at index 1,
    /// usable, with its screenshot) and the blackboard; the int set noted in `set`.
    pub fn game(opened: bool) -> std::rc::Rc<std::cell::Cell<Option<(u64, u64)>>> {
        game_with(opened, &[(0, 2), (1, 4)], false)
    }

    /// [`game`] with `records` as the manager's (index, slot) and its Master Quest mode `mq`.
    pub fn game_with(
        opened: bool,
        records: &[(u64, u32)],
        mq: bool,
    ) -> std::rc::Rc<std::cell::Cell<Option<(u64, u64)>>> {
        game_on(layout::BUILD, opened, records, mq)
    }

    /// [`game`] on `places`, the addresses of `build`: the two holders it reads through and the three functions it
    /// calls.
    pub fn game_on(
        build: &str,
        opened: bool,
        records: &[(u64, u32)],
        mq: bool,
    ) -> std::rc::Rc<std::cell::Cell<Option<(u64, u64)>>> {
        fake::reset();
        fake::set_build("test", build);
        locations::reset();
        // (the two holders are named locations now: this test's build names its own pair, as each game build does)
        locations::set(Location::saves_manager, CAPTIONS_SLOT);
        locations::set(Location::title_blackboardHolder, BLACKBOARD_SLOT);
        // (and its three functions, so the pick can call them through the fake host)
        locations::set(Location::title_captionRecord, RECORD_FN);
        locations::set(Location::title_blackboardFind, FIND_FN);
        locations::set(Location::title_blackboardSetInt, SET_INT_FN);
        let places = layout::places_for(build).expect("the places of the build under test");
        for (at, len) in [(MGR, 0x10_0000), (HOLDER, 0x1000), (STACK, 0x1_0000), (REC, 0x1000), (CAPTIONS, 0x1000)] {
            fake::map(at, len);
        }
        fake::map(places.captions_holder & !0xfff, 0x2000);
        fake::map(places.blackboard_holder & !0xfff, 0x2000);
        // (GameDataMgr's bool container: one flag, UI_Debug_IsOpenedTitle)
        locations::set(Location::flags_manager, HOLDER);
        fake::write_u64(HOLDER, HOLDER + 0x100);
        fake::write_u64(HOLDER + 0x100, MGR);
        let c = FlagKind::Bool.container();
        let (entries, table) = (MGR + 0x1_0000, MGR + 0x2_0000);
        fake::write_u32(MGR + c.at + 8, 1);
        fake::write_u64(MGR + c.at + 16, entries);
        fake::write_u64(MGR + c.at + 24, table);
        fake::write_u32(MGR + c.at + 36, 4);
        let h = crate::flags::hash(layout::TITLE_OPENED.as_bytes());
        fake::write_u32(table + u64::from(h % 4) * 8, h);
        fake::write(entries + c.value, &[u8::from(opened)]);
        fake::write_u64(places.captions_holder, CAPTIONS);
        fake::write_u64(places.blackboard_holder, BLACKBOARD);
        fake::write(CAPTIONS + layout::MANAGER_MQ, &[u8::from(mq)]);
        fake::write(CAPTIONS + layout::MANAGER_STATE, &[layout::MANAGER_READY]);
        for &(i, slot) in records {
            let r = REC + i * 0x400;
            fake::write(r, &[layout::RECORD_READY]);
            fake::write_u32(r + 4, slot);
            fake::write(r + 640, &[2]);
            fake::write_u64(r + 240, 0x1234);
        }
        let count = records.iter().map(|(i, _)| i + 1).max().unwrap_or(0);
        fake::add_function(places.record.0, move |a| {
            if a[0] != CAPTIONS || a[2] >= count {
                return CallResult::default();
            }
            fake::write_u64(a[1], REC + a[2] * 0x400);
            CallResult { x0: 1, ..CallResult::default() }
        });
        fake::add_function(places.find_struct.0, |a| CallResult {
            x0: u64::from(a[0] == BLACKBOARD && a[2] == u64::from(layout::CAPTION_DATA)),
            ..CallResult::default()
        });
        let set = std::rc::Rc::new(std::cell::Cell::new(None));
        let noted = std::rc::Rc::clone(&set);
        fake::add_function(places.set_int.0, move |a| {
            if a[0] == BLACKBOARD && a[3] == u64::from(layout::SELECTED_SAVE) {
                noted.set(Some((a[1], a[3])));
            }
            CallResult::default()
        });
        set
    }
}

#[cfg(test)]
mod tests {
    use super::fake::{CAPTIONS, REC, STACK, game, game_on, game_with};
    use super::*;
    use host_sys::fake;

    fn pick_on(slot: u32) -> Pick {
        pick_quest(None, slot, 6)
    }

    /// The automatic start's pick (the newest save, which may fall back).
    fn pick_quest(quest: Option<bool>, record: u32, records: u32) -> Pick {
        pick_as(quest, record, records, true)
    }

    fn pick_as(quest: Option<bool>, record: u32, records: u32, fallback: bool) -> Pick {
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = STACK + 0x8000;
        pick(&mut guest::GuestCtx::new(&mut raw), quest, record, records, fallback)
    }

    #[test]
    fn the_slots_record_is_picked_through_the_blackboard() {
        let set = game(true);
        assert!(opened());
        assert_eq!(pick_on(4), Pick::Picked);
        assert_eq!(set.get(), Some((4, u64::from(layout::SELECTED_SAVE))), "SelectedSavePathIndex = 4");
    }

    #[test]
    fn nothing_before_the_title_and_no_usable_record_at_all_cannot_be() {
        let set = game(false);
        assert_eq!(pick_on(4), Pick::NotYet, "the title has not started");
        let set2 = game(true);
        // (a list whose records are not usable: no save it can load)
        for i in [0u64, 0x400] {
            fake::write(REC + i + 640, &[0xfd]);
            fake::write_u64(REC + i + 240, u64::MAX);
        }
        assert!(matches!(pick_on(4), Pick::Cannot(_)), "no usable record of slot 4");
        assert_eq!((set.get(), set2.get()), (None, None));
    }

    /// #3509: the manager reads its records as the title starts. Read before it is ready, every record looks unusable:
    /// that is not a list with no save, so the pick waits rather than ending the skip with the title gone. A record of
    /// a ready manager that is still being read is waited for too (the manager's state alone is not the end of it).
    #[test]
    fn a_list_still_reading_its_records_is_not_a_list_without_a_save() {
        let set = game(true);
        fake::write(CAPTIONS + layout::MANAGER_STATE, &[0]);
        assert_eq!(pick_on(4), Pick::Unready, "the manager is still being made");
        assert_eq!(set.get(), None);
        fake::write(CAPTIONS + layout::MANAGER_STATE, &[layout::MANAGER_READY]);
        fake::write(REC + 0x400, &[0]);
        assert_eq!(pick_on(4), Pick::Unready, "a record is still being read");
        assert_eq!(set.get(), None);
        fake::write(REC + 0x400, &[layout::RECORD_READY]);
        assert_eq!(pick_on(4), Pick::Picked);
        assert_eq!(set.get(), Some((4, u64::from(layout::SELECTED_SAVE))));
    }

    /// #3509 (BeanBot L5): the asked record found first does not end the reading: a record after it still being read
    /// holds the pick too, so nothing is picked from a list read in part.
    #[test]
    fn a_record_still_reading_after_the_asked_one_holds_the_pick() {
        let set = game_with(true, &[(0, 4), (1, 2)], false);
        fake::write(REC + 0x400, &[0]);
        assert_eq!(pick_on(4), Pick::Unready, "record 4 is first and read, but slot 2's record after it is not");
        assert_eq!(set.get(), None, "nothing picked");
        fake::write(REC + 0x400, &[layout::RECORD_READY]);
        assert_eq!(pick_on(4), Pick::Picked);
        assert_eq!(set.get(), Some((4, u64::from(layout::SELECTED_SAVE))));
    }

    /// #3509 (BeanBot L1, L9): the pick's branch from a fake list alone. A record still being read, wherever it is,
    /// waits; a list with no usable record has no candidate and is no save; otherwise the asked record when the list
    /// is its quest's, else the newest usable one.
    #[test]
    fn the_pick_s_branch_from_a_list_alone() {
        let rec = |read, usable, slot| Seen { read, usable, slot: Some(slot) };
        let list = [rec(true, true, 4), rec(true, false, 13), rec(true, true, 2)];
        assert_eq!(route(&list, true, 4, true), Route::Select { slot: 4, asked: true });
        assert_eq!(
            route(&list, true, 2, true),
            Route::Select { slot: 2, asked: true },
            "not the first: still the asked one"
        );
        assert_eq!(
            route(&list, true, 13, true),
            Route::Select { slot: 4, asked: false },
            "unusable: the newest usable"
        );
        assert_eq!(route(&list, false, 4, true), Route::Select { slot: 4, asked: false }, "the other quest's list");
        // (delayed reads: before, at and after the asked record)
        for late in 0..3 {
            let mut l = list;
            l[late].read = false;
            assert_eq!(route(&l, true, 2, true), Route::Wait, "record {late} still being read");
        }
        // (no candidate: nothing usable, or nothing at all)
        assert_eq!(route(&[rec(true, false, 13), rec(true, false, 14)], true, 13, true), Route::NoSave);
        assert_eq!(route(&[], true, 13, true), Route::NoSave);
        assert_eq!(route(&[rec(false, false, 13)], true, 13, true), Route::Wait, "unread: not yet a list with no save");
        // (#3509, BeanBot L2 on #3635: a slot the launcher asked for keeps its contract: it, or nothing)
        assert_eq!(route(&list, true, 4, false), Route::Select { slot: 4, asked: true }, "asked and usable");
        assert_eq!(route(&list, true, 13, false), Route::AskedNotOnList, "asked, unusable: not the newest instead");
        assert_eq!(route(&list, false, 4, false), Route::AskedNotOnList, "asked, the other quest's list");
        assert_eq!(route(&[rec(true, false, 13)], true, 13, false), Route::NoSave);
        assert_eq!(route(&[rec(false, true, 4)], true, 13, false), Route::Wait);
    }

    /// #3509 (BeanBot L2 on #3635): a slot the launcher asked for that the list cannot load is never swapped for the
    /// newest save: the pick says it cannot and writes no selection, where the automatic start falls back.
    #[test]
    fn a_slot_asked_for_is_never_swapped_for_another_save() {
        let set = game_with(true, &[(0, 2), (1, 13)], false);
        fake::write(REC + 0x400 + 640, &[0xfd]);
        fake::write_u64(REC + 0x400 + 240, u64::MAX);
        assert!(matches!(pick_as(Some(false), 13, 50, false), Pick::Cannot(_)), "heapless record 13 asked for");
        assert_eq!(set.get(), None, "nothing selected");
        let set = game_with(true, &[(0, 2), (1, 6)], true);
        assert!(matches!(pick_as(Some(false), 6, 50, false), Pick::Cannot(_)), "the other quest's list");
        assert_eq!(set.get(), None);
        let set = game_with(true, &[(0, 2), (1, 13)], false);
        assert_eq!(pick_as(Some(false), 13, 50, false), Pick::Picked, "asked and usable: picked");
        assert_eq!(set.get(), Some((13, u64::from(layout::SELECTED_SAVE))));
    }

    /// #3509 (BeanBot L1): the list read and nothing on it usable, the asked record heapless or the list the other
    /// quest's: the pick says it cannot and writes no selection.
    #[test]
    fn a_list_with_no_usable_record_writes_no_selection() {
        let set = game_with(true, &[(0, 13)], false);
        fake::write(REC + 640, &[0xfd]);
        fake::write_u64(REC + 240, u64::MAX);
        assert!(matches!(pick_quest(Some(false), 13, 50), Pick::Cannot(_)), "only a heapless record 13");
        assert_eq!(set.get(), None);
        let set = game_with(true, &[(0, 6)], true);
        fake::write(REC + 640, &[0xfd]);
        fake::write_u64(REC + 240, u64::MAX);
        assert!(matches!(pick_quest(Some(false), 0, 50), Pick::Cannot(_)), "Master Quest's list, none usable");
        assert_eq!(set.get(), None);
    }

    /// #3509: a save whose record the game could not give a caption heap is not usable on the list, and a folder
    /// numbered past the game's six (the save slots mod's) names such a record: the newest usable save is picked in
    /// its place, as the list's pick would have, rather than the skip ending with the title gone.
    #[test]
    fn a_save_the_list_cannot_show_gives_way_to_the_newest_it_can() {
        let set = game_with(true, &[(0, 2), (1, 13)], false);
        // (record 13's save was made into a record without a caption heap: the game clears its usable bit)
        fake::write(REC + 0x400 + 640, &[0xfd]);
        fake::write_u64(REC + 0x400 + 240, u64::MAX);
        assert_eq!(
            pick_quest(Some(false), 13, 50),
            Pick::FellBack { record: 2, master_quest: false },
            "the newest usable record, slot 2"
        );
        assert_eq!(set.get(), Some((2, u64::from(layout::SELECTED_SAVE))), "SelectedSavePathIndex = 2");
        // (the other quest's list: the save's record number names a different save, so the newest of this list goes)
        let set = game_with(true, &[(0, 2), (1, 6)], true);
        assert_eq!(pick_quest(Some(false), 6, 50), Pick::FellBack { record: 2, master_quest: true });
        assert_eq!(set.get(), Some((2, u64::from(layout::SELECTED_SAVE))));
    }

    /// A slot that is not on the list at all (its folder was chosen from the files alone) is picked as the newest
    /// usable save, not left to end the skip: the mod's list holds the record, the game's own list of six does not.
    #[test]
    fn a_slot_past_the_list_gives_way_to_the_newest_it_holds() {
        let set = game(true);
        assert_eq!(
            pick_on(3),
            Pick::FellBack { record: 2, master_quest: false },
            "slot 2, the first usable record; slot 3 is not on the list"
        );
        assert_eq!(set.get(), Some((2, u64::from(layout::SELECTED_SAVE))));
    }

    /// The save slots mod's list holds 50 records a quest: a record past the game's six is found at its own place,
    /// and a Master Quest save is only picked while the list is in Master Quest mode (its slot number names the other
    /// quest's save otherwise).
    #[test]
    fn a_record_past_six_is_picked_in_its_quest() {
        let set = game_with(true, &[(0, 2), (1, 4), (2, 11), (3, 13)], false);
        assert_eq!(pick_quest(Some(false), 13, 50), Pick::Picked, "record 13, past the game's six");
        assert_eq!(set.get(), Some((13, u64::from(layout::SELECTED_SAVE))), "SelectedSavePathIndex = 13");
        let set = game_with(true, &[(0, 6), (1, 13)], true);
        assert_eq!(
            pick_quest(Some(false), 6, 50),
            Pick::FellBack { record: 6, master_quest: true },
            "Master Quest's list, not the title's: the newest save of this list goes"
        );
        assert_eq!(set.get(), Some((6, u64::from(layout::SELECTED_SAVE))));
        let set = game_with(true, &[(0, 6), (1, 13)], true);
        assert_eq!(pick_quest(Some(true), 6, 50), Pick::Picked, "the title's list is Master Quest's");
        assert_eq!(set.get(), Some((6, u64::from(layout::SELECTED_SAVE))));
    }

    /// Build b2881798 moved the two holders and the three functions. The fake stands at its addresses alone, so a
    /// constant still of e0f3ccfa anywhere on the pick's path fails the test rather than passing on the old one.
    #[test]
    fn the_next_build_is_picked_with_its_own_places() {
        let set = game_on(layout::BUILD_B2881798, true, &[(0, 2), (1, 4)], false);
        assert!(this_build());
        assert_eq!(pick_on(4), Pick::Picked);
        assert_eq!(set.get(), Some((4, u64::from(layout::SELECTED_SAVE))));
    }

    /// The pick follows the build's table, not the build's name: a run whose table names no save list is never picked,
    /// which is what an unsupported build's table looks like, since nothing in it is named.
    #[test]
    fn a_build_that_names_no_holders_is_never_picked() {
        let set = game(true);
        crate::locations::fake::reset();
        assert!(!this_build());
        assert!(matches!(pick_on(4), Pick::Cannot(_)));
        assert_eq!(set.get(), None, "nothing set");
    }
}
