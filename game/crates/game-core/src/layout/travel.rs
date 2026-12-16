//! What the teleports, the map line and the pouch counts read and write: the event request the game's entrances send,
//! the flags that say where Link is, and the learned songs' flags.
//!
//! A map change in this game only runs through an event: an entrance actor asks for the `Dm_SY_BancChangeGo` event with
//! `NextBanc`, `NextStartPos` and `BootEventName` arguments, the event calls GameSystemActor's ReserveBancChange, and
//! the sequence's ChangeBancOnEvent loads the map when the event ends. The teleport builds that same request
//! (`SeqOneShotRequestEvent`'s arg, an `EventRequestArg`). Build e0f3ccfa.

use guest::GameFn;

use crate::mem::Field;

// ---- the event manager (its holder is the named location state.eventMgr) ----

/// The event manager's word that is not 0 while an event plays (the Main sequence's "Event" test).
pub const EVENT_PLAYING: Field<u64> = Field::new(104);

// ---- the event request's arg (EventRequestArg), built on the stack below the caller's ----

/// The bytes `SeqOneShotRequestEvent` reserves on its stack for the arg.
pub const EVENT_ARG_SIZE: u64 = 0x1b20;
/// The room left below the stack pointer before the arg (the arg is at `(sp - size - this) & !0xf`).
pub const EVENT_ARG_GAP: u64 = 0x100;
/// The arg's arguments: their capacity.
pub const ARG_CAPACITY: Field<u32> = Field::new(0);
/// ... their array of [`ARG_ENTRY_SIZE`]-byte entries.
pub const ARG_ENTRIES: Field<u64> = Field::new(8);
/// ... how many are filled.
pub const ARG_COUNT: Field<u32> = Field::new(16);
/// One argument's size.
pub const ARG_ENTRY_SIZE: u64 = 200;
/// An argument's type ([`ARG_STRING`] or [`ARG_BOOL`]).
pub const ENTRY_TYPE: Field<u32> = Field::new(0);
/// An argument's name buffer.
pub const ENTRY_NAME: Field<u64> = Field::new(8);
/// ... its capacity.
pub const ENTRY_NAME_CAP: Field<u32> = Field::new(16);
/// An argument's value: a string's pointer (which the request does not copy) ...
pub const ENTRY_VALUE: Field<u64> = Field::new(152);
/// ... or a bool's byte.
pub const ENTRY_VALUE_BOOL: Field<u8> = Field::new(152);
/// An argument's type: a string pointer (as `QueryBancChangeEventRequestArg`, `f_829df380`, fills them).
pub const ARG_STRING: u32 = 1;
/// An argument's type: a bool.
pub const ARG_BOOL: u32 = 4;
/// The event's name: the arg points at its buffer here (what `SeqOneShotRequestEvent` reads; the opening skip reads
/// the same pointer: also layout::session).
pub const ARG_EVENT_NAME: Field<u64> = Field::new(6800);
/// ... and the buffer's capacity.
pub const ARG_EVENT_NAME_CAP: Field<u32> = Field::new(6808);
/// The arg's starter actor link, as `OneShotEventMemberRequestEventByEventName` sets it.
pub const ARG_STARTER_LINK: u64 = 0x1950;
/// The arg's other actor link (`SeqOneShotRequestEvent` releases both after the request).
pub const ARG_OTHER_LINK: u64 = 0x1968;
/// What `SeqOneShotRequestEvent`'s clean-up writes into a link before releasing it (0: this build names none, and the
/// caller skips the write rather than putting a 0 into a field whose meaning it does not know; the release call still
/// runs).
pub fn link_released() -> u64 {
    crate::locations::Location::travel_linkReleased.addr()
}

/// The arg made empty (`EventRequestArg`'s constructor): (arg). (0: this build names none, and the callers refuse.)
pub fn make_arg() -> GameFn {
    GameFn(crate::locations::Location::travel_argMake.addr())
}

/// The event request itself (`SeqOneShotRequestEvent`'s call): (event manager, arg), its answer in x0. (0: this build
/// names none, and the callers refuse.)
pub fn request() -> GameFn {
    GameFn(crate::locations::Location::travel_eventRequest.addr())
}

/// An actor link set: (link, actor, 0). (0: this build names none, and the callers refuse.)
pub fn set_link() -> GameFn {
    GameFn(crate::locations::Location::travel_linkSet.addr())
}

/// An actor link released: (link). (0: this build names none, and the callers refuse.)
pub fn release_link() -> GameFn {
    GameFn(crate::locations::Location::travel_linkRelease.addr())
}

/// The four functions of a fake build, named in the table the way a real build's table names its own. Tests only: a
/// test that drives a teleport names them here and then registers what they answer.
#[cfg(test)]
pub fn fake_functions() {
    for (at, f) in [
        (crate::locations::Location::travel_argMake, FAKE_ARG_MAKE),
        (crate::locations::Location::travel_eventRequest, FAKE_REQUEST),
        (crate::locations::Location::travel_linkSet, FAKE_SET_LINK),
        (crate::locations::Location::travel_linkRelease, FAKE_RELEASE_LINK),
    ] {
        crate::locations::fake::set(at, f);
    }
}

/// Where a fake build's event arg maker stands.
#[cfg(test)]
pub const FAKE_ARG_MAKE: u64 = 0x9d00_1000;
/// Where a fake build's event request stands.
#[cfg(test)]
pub const FAKE_REQUEST: u64 = 0x9d00_1100;
/// Where a fake build's link setter stands.
#[cfg(test)]
pub const FAKE_SET_LINK: u64 = 0x9d00_1200;
/// Where a fake build's link release stands.
#[cfg(test)]
pub const FAKE_RELEASE_LINK: u64 = 0x9d00_1300;

// ---- the teleport's strings: guest memory that stays, since the event reads them after the request returns ----

/// The strings' block.
pub const STRINGS_SIZE: u64 = 512;
/// Its alignment.
pub const STRINGS_ALIGN: u64 = 16;
/// The map (`NextBanc`) at the block's start; the start position here ...
pub const STRINGS_START_AT: u64 = 128;
/// ... and the boot event here. Each has 128 bytes, its NUL included.
pub const STRINGS_BOOT_AT: u64 = 256;

// ---- the flags (GameDataMgr's, by the MurmurHash3 of their names) ----

/// `Sequence_IsChildhood`: Link is the child (what the Temple of Time's event sets). (also layout::session)
pub const SEQ_IS_CHILDHOOD: u32 = 0xcea2_20d3;
/// `Sequence_CurrentBanc`: the map Link is in.
pub const SEQ_CURRENT_BANC: u32 = 0x1d61_89da;
/// `Sequence_ReservedNextBanc`: the map a map change has reserved, "" when none.
pub const SEQ_RESERVED_NEXT_BANC: u32 = 0xee27_bf71;
/// `Sequence_IsLoadingBanc`: a map is loading. (also layout::session)
pub const SEQ_IS_LOADING_BANC: u32 = 0xef2b_60c2;
/// `MapIconDeactivateByAreaActor`: a saved flag a map-hiding area sets; a teleport that skips the area's exit leaves
/// it set, and the minimap stays hidden.
pub const MAP_ICON_DEACTIVATE: u32 = 0x9a4d_d779;
/// `PlayerStatus.Life`, in quarter hearts.
pub const PLAYER_LIFE: u32 = 0x31ab_5580;
/// `PlayerStatus.MaxLife`, in quarter hearts.
pub const PLAYER_MAX_LIFE: u32 = 0xfbe0_1da1;
/// `PlayerStatus.CurrentRupee`.
pub const PLAYER_RUPEES: u32 = 0xa779_21d7;

/// The learned songs: saved `IsGet.<actor>` Bool flags rather than pouch counts, by the song's pouch name
/// (MurmurHash3 x86-32, seed 0, as the C has them).
pub const SONG_FLAGS: [(&str, u32); 12] = [
    ("Item_Melody_ZeldaLullaby", 0x01c2_0002),
    ("Item_Melody_EponaSong", 0xb492_ac33),
    ("Item_Melody_SariaSong", 0xd3f8_bfcc),
    ("Item_Melody_SunSong", 0x165d_d1ad),
    ("Item_Melody_TimeSong", 0x03b3_450e),
    ("Item_Melody_StormSong", 0x2b39_dd4f),
    ("Item_Melody_ForestMinuet", 0xdc0a_0b54),
    ("Item_Melody_FireBolero", 0x4904_1ab9),
    ("Item_Melody_WaterSerenade", 0x3fa6_3986),
    ("Item_Melody_ShadowNocturne", 0xc2fb_95f4),
    ("Item_Melody_SpiritRequiem", 0x802a_36a8),
    ("Item_Melody_LightPrelude", 0xd632_0ba4),
];

// ---- Link (also layout::debug) ----

/// Link's actor: his position, three floats (`+0x31c`, as the state tap reads it).
pub const ACTOR_POS: u64 = 796;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_flags_are_their_names_hashes() {
        assert_eq!(crate::flags::hash(b"PlayerStatus.Life"), PLAYER_LIFE);
        assert_eq!(crate::flags::hash(b"Sequence_IsChildhood"), SEQ_IS_CHILDHOOD);
        assert_eq!(crate::flags::hash(b"Sequence_CurrentBanc"), SEQ_CURRENT_BANC);
        assert_eq!(crate::flags::hash(b"Sequence_IsLoadingBanc"), SEQ_IS_LOADING_BANC);
    }

    #[test]
    fn the_name_links_and_values_are_inside_their_records() {
        assert!(ARG_EVENT_NAME_CAP.offset() + 4 <= EVENT_ARG_SIZE);
        const { assert!(ARG_OTHER_LINK + 8 <= EVENT_ARG_SIZE) }
        assert!(ENTRY_VALUE.offset() + 8 <= ARG_ENTRY_SIZE);
        const { assert!(STRINGS_BOOT_AT + 128 <= STRINGS_SIZE) }
    }
}
