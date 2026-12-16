//! The layout the title screen's skip reads (`crate::title`): the save list's caption records and the game data's
//! CaptionData, and the functions of the game's it calls (the first build's read as #1577 and #2464 read them).  Every
//! offset, value and hash below holds in both builds; the two holders and the three functions are the only addresses
//! that moved between them, and all five are named locations now, so [`places_for`] gives the run's build's own and
//! says nothing about a build that names no holders.

use guest::GameFn;

use crate::mem::Field;

/// The game build these addresses are of (the skip refuses any other).
pub const BUILD: &str = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348";
/// The build after it: the same offsets and names, other holders and functions.
pub const BUILD_B2881798: &str = "b28817987aebb30dd74f48b5868d084771b9fcfa";
/// The game data flag the title's graph sets at its first node (`UI_Debug_IsOpenedTitle`).
pub const TITLE_OPENED: &str = "UI_Debug_IsOpenedTitle";
/// The manager's state byte: 4 once it and every record of both arrays are read (the save slots mod's
/// `MGR_STATE`/`MGR_READY`).
pub const MANAGER_STATE: u64 = 140;
/// The state of a manager whose records are read.
pub const MANAGER_READY: u8 = 4;
/// The manager's byte that says which array its records are read from: 1 in Master Quest mode.
pub const MANAGER_MQ: u64 = 145;
/// A record's state byte: 5 once the record is read (the save slots mod's `REC_STATE`/`REC_READY`).
pub const RECORD_READ: Field<u8> = Field::new(0);
/// The state of a record that is read.
pub const RECORD_READY: u8 = 5;
/// A record's slot number.
pub const RECORD_SLOT: Field<u32> = Field::new(4);
/// A record's state: bit 1 when its save is usable.
pub const RECORD_STATE: Field<u8> = Field::new(640);
/// The usable bit.
pub const RECORD_USABLE: u8 = 2;
/// A record's screenshot: all ones when it has none (as SaveCard_Fill asks).
pub const RECORD_SHOT: Field<u64> = Field::new(240);
/// The murmur3 of `CaptionData`, the struct the save list's pick writes.
pub const CAPTION_DATA: u32 = 0x4692_6d32;
/// The murmur3 of its `SelectedSavePathIndex`.
pub const SELECTED_SAVE: u32 = 0xd13d_898b;
/// The frame below the caller's stack: the struct handle at +0, the record's pointer at +0x40.
pub const FRAME: u64 = 0x100;
/// Where in the frame the record's pointer is written.
pub const FRAME_RECORD: u64 = 0x40;

/// The addresses the skip reads that move between the two builds: the two holders it reads through and the three
/// functions it calls.  Everything else in this module is the same in both.
#[derive(Clone, Copy)]
pub struct Places {
    /// The pointer to the caption manager.
    pub captions_holder: u64,
    /// The pointer to the game data's blackboard.
    pub blackboard_holder: u64,
    /// `CaptionMgr_Record`.
    pub record: GameFn,
    /// The blackboard's struct lookup.
    pub find_struct: GameFn,
    /// The blackboard's int setter.
    pub set_int: GameFn,
}

/// The places the skip reads on the build a run is on, or None when that build names neither holder.
///
/// All five are named locations now: `saves.manager` and `title.blackboardHolder` for the two holders (the save list
/// already named the first), and `title.captionRecord`, `title.blackboardFind` and `title.blackboardSetInt` for the
/// three functions it calls. A build that names no holders is not a build whose save list this skip knows, so it gets
/// None. A build that names the holders but not a function still gets its places, because the caller asks whether each
/// function is in the build before calling it and does nothing when it is not: the same answer every other part of
/// this code gives when the build does not say.
#[must_use]
pub fn places_for(_build: &str) -> Option<Places> {
    use crate::locations::Location;
    let (captions_holder, blackboard_holder) =
        (Location::saves_manager.addr(), Location::title_blackboardHolder.addr());
    if captions_holder == 0 || blackboard_holder == 0 {
        return None;
    }
    let (record, find_struct, set_int) = (
        GameFn(Location::title_captionRecord.addr()),
        GameFn(Location::title_blackboardFind.addr()),
        GameFn(Location::title_blackboardSetInt.addr()),
    );
    Some(Places { captions_holder, blackboard_holder, record, find_struct, set_int })
}
