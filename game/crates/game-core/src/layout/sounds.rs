//! The layout of an actor's sounds (crate::sounds): from the actor to its sound user and the user's table of sound
//! events, each by its key, as the game's own play by name (`actors.soundPlay`, f_8045fbd0 in e0f3ccfa) reaches them.
//!
//! An actor's components hold its sound object at +0x68 (every caller of the play by name reaches it as `actor ->
//! +0x270 -> +0x68`; Navi's voice object is hers, `layout::map::NAVI_PATH`'s last two steps). The object holds two
//! users: +0x70 the effects', +0x78 the sounds'. The play by name in mode 1 plays the sound user's event of that key
//! alone. The user's search (f_80460170) finds the key in its live table: user +0x58 -> +0x18 is the tables' holder,
//! its u32 at +0x18 the live one's index (below 2) and its tables' pointers at +0x20; a table is ready when its byte at
//! +0xb0 is 1; its +8 leads to a header whose u32 at +8 is the count of events; +0x20 is a sorted index (u16s), +0x28
//! the events, 0x30 bytes each, an event's first word the pointer to its key's text.

use crate::mem::Field;

/// Of an actor's components: its sound object.
pub const SOUND_OBJECT: Field<u64> = Field::new(0x68);
/// Of a sound object: its sound user (the effects' user is at +0x70).
pub const SOUND_USER: Field<u64> = Field::new(0x78);
/// Of a sound user: what leads to its tables.
pub const USER_TABLES: Field<u64> = Field::new(0x58);
/// ... then the tables' holder.
pub const TABLES_HOLDER: Field<u64> = Field::new(0x18);
/// Of the holder: the live table's index (u32, below [`TABLES`]).
pub const HOLDER_LIVE: Field<u32> = Field::new(0x18);
/// Of the holder: the tables' pointers.
pub const HOLDER_TABLES: u64 = 0x20;
/// The tables a holder has.
pub const TABLES: u32 = 2;
/// Of a table: 1 once it is set up.
pub const TABLE_READY: Field<u8> = Field::new(0xb0);
/// Of a table: its header ...
pub const TABLE_HEADER: Field<u64> = Field::new(0x08);
/// ... whose u32 at +8 is the count of events.
pub const HEADER_COUNT: Field<u32> = Field::new(0x08);
/// Of a table: its events.
pub const TABLE_EVENTS: Field<u64> = Field::new(0x28);
/// An event's bytes.
pub const EVENT_SIZE: u64 = 0x30;
/// Of an event: the pointer to its key's text.
pub const EVENT_KEY: Field<u64> = Field::new(0x00);
/// The play by name's mode that plays the sound user's event alone.
pub const PLAY_SOUND_MODE: u64 = 1;
/// What the play by name hands back through x8: two handles of 8 bytes, the effects' and the sound's. A plain value,
/// nothing to release: the game's own callers copy it with a load and a store pair into a field of theirs
/// (`f_8045fb20`) or drop it and return with no call after (`f_80624400`, `f_80628cd0`), so a play may drop it too.
pub const PLAY_RESULT_SIZE: usize = 0x10;
/// Below the caller's stack: the frame the play runs on (its own frame goes below that) ...
pub const PLAY_FRAME: u64 = 0x200;
/// ... in which, above the frame's start, the cell holding the key's pointer ...
pub const PLAY_CELL: u64 = 0x80;
/// ... and the handles the play hands back.
pub const PLAY_RESULT: u64 = 0x60;

// (the cell and the result stay between the frame's bottom and the caller's stack)
const _: () = assert!(PLAY_RESULT + PLAY_RESULT_SIZE as u64 <= PLAY_CELL && PLAY_CELL + 8 <= PLAY_FRAME);
