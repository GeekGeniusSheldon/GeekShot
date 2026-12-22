//! The layout of the game's effect module that the particle limit reads and writes ([`crate::particles`]'s `limit`) and
//! of the heap its effects' memory is freed by (`ended`), of the supported build (e0f3ccfa), and their sites' registers.

use crate::mem::Field;

/// The settings the particle system is made from: its slots (`MaxEmitterSet`).
pub const SETTINGS_SLOTS: Field<u32> = Field::new(3456);
/// The made particle system: its slots.
pub const SYSTEM_SLOTS: Field<u32> = Field::new(1632);

/// The effect module's size (f_8087c140 asks for it).
pub const MODULE_SIZE: u32 = 7016;
/// The module's list of the effects to update in a frame: 512 pointers here ...
pub const LIST: u64 = 24;
/// ... of this many bytes each ...
pub const LIST_ENTRY: u32 = 8;
/// ... how many it holds ...
pub const LIST_COUNT: Field<u32> = Field::new(4120);
/// ... and the next one a job takes.
pub const LIST_NEXT: Field<u32> = Field::new(4124);
/// The entry whose pointer is the first past the module's end.
pub const LIST_FIRST: u32 = (MODULE_SIZE - LIST as u32) / LIST_ENTRY;

/// A module's start (its argument): the heap made for it.
pub const INIT_HEAP: Field<u64> = Field::new(0);

/// particles.list's registers: the settings' base (its only caller's, f_836cf4b0) ...
pub const LIST_SETTINGS_REG: usize = 21;
/// ... and the size asked for.
pub const LIST_SIZE_REG: usize = 0;
/// particles.listStart's: the module.
pub const LIST_MODULE_REG: usize = 0;
/// particles.listFull's: the entry's number.
pub const LIST_INDEX_REG: usize = 8;
/// particles.links': the start's argument ...
pub const LINKS_INIT_REG: usize = 20;
/// ... the particle system ...
pub const LINKS_SYSTEM_REG: usize = 22;
/// ... and the links' count.
pub const LINKS_COUNT_REG: usize = 23;

/// The effects' heap, its ended blocks: the lists, one a buffered frame, each a record of [`ENDED_LIST_SIZE`] ...
pub const ENDED_LISTS: Field<u64> = Field::new(8);
/// ... the blocks on each, an [`ENDED_COUNT`] a list ...
pub const ENDED_COUNTS: Field<u64> = Field::new(32);
/// ... how many lists there are ...
pub const ENDED_LISTS_N: Field<u8> = Field::new(552);
/// ... and the one being filled.
pub const ENDED_FILL: Field<u8> = Field::new(553);
/// A list's record: its entries, a pointer each.
pub const ENDED_ENTRIES: Field<u64> = Field::new(0);
/// A list's record's size.
pub const ENDED_LIST_SIZE: u64 = 24;
/// One of the counts.
pub const ENDED_COUNT: Field<u32> = Field::new(0);
/// The entries a list is made with (32,768 bytes, a number in f_812bb860), which the game does not check.
pub const ENDED_ROOM: u32 = 4096;
/// particles.ended's registers: the heap ...
pub const ENDED_HEAP_REG: usize = 19;
/// ... the block ...
pub const ENDED_BLOCK_REG: usize = 20;
/// ... and the count of the list being filled.
pub const ENDED_COUNT_REG: usize = 9;
