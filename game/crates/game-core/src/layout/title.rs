//! The layout the title screen's skip reads (`crate::title`): the save list's caption records and the game data's
//! CaptionData, and the functions of the game's it calls (builds e0f3ccfa and b2881798; the first as #1577 and #2464
//! read them).  Every offset, value and hash below holds in both builds; the two holders and the three functions are
//! the only addresses that moved, and [`places_for`] gives those of the build a run is on.

use guest::GameFn;

use crate::mem::Field;

/// The game build these addresses are of (the skip refuses any other).
pub const BUILD: &str = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348";
/// The build after it: the same offsets and names, other holders and functions.
pub const BUILD_B2881798: &str = "b28817987aebb30dd74f48b5868d084771b9fcfa";
/// The game data flag the title's graph sets at its first node (`UI_Debug_IsOpenedTitle`).
pub const TITLE_OPENED: &str = "UI_Debug_IsOpenedTitle";
/// `CaptionMgr_Record` on the other build this skip was read for (the same contract: 40 instructions).
pub const RECORD_B2881798: GameFn = GameFn(0x833a_4ed0);
/// The blackboard's struct lookup by name there (41 instructions).
pub const FIND_STRUCT_B2881798: GameFn = GameFn(0x8094_d010);
/// The blackboard's int setter there (110 instructions).
pub const SET_INT_B2881798: GameFn = GameFn(0x8094_cb00);
/// `CaptionMgr_Record(captions, &out, i)`: the i-th record into `out`, bit 0 of x0 when there is one.
pub const RECORD: GameFn = GameFn(0x833c_d490);
/// The blackboard's struct lookup by name (`blackboard, &out, hash`): bit 0 of x0 when found.
pub const FIND_STRUCT: GameFn = GameFn(0x809d_3eb0);
/// The blackboard's int setter (`blackboard, value, &struct, field hash`).
pub const SET_INT: GameFn = GameFn(0x809d_39e0);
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

/// The places of `build` (its id, or its first eight hex digits), or None on a build the skip does not read.
///
/// The two holders are named locations, so they are the run's build's own: `saves.manager` for the caption manager
/// (the save list already names that slot) and `title.blackboardHolder` for the blackboard. The three functions are
/// still the ones whose contracts and sizes were read for that build, which is why a build outside the pair stays
/// None: reading the blackboard through functions nobody checked is not something this skip does.
#[must_use]
pub fn places_for(build: &str) -> Option<Places> {
    let (record, find_struct, set_int) = if build.starts_with("e0f3ccfa") {
        (RECORD, FIND_STRUCT, SET_INT)
    } else if build.starts_with("b2881798") {
        (RECORD_B2881798, FIND_STRUCT_B2881798, SET_INT_B2881798)
    } else {
        return None;
    };
    let (captions_holder, blackboard_holder) =
        (crate::locations::Location::saves_manager.addr(), crate::locations::Location::title_blackboardHolder.addr());
    if captions_holder == 0 || blackboard_holder == 0 {
        return None;
    }
    Some(Places { captions_holder, blackboard_holder, record, find_struct, set_int })
}
