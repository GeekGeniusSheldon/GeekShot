//! Invincible's fields (`crate::invincible`), build e0f3ccfa: Link's life component's list of the names that hold him
//! invincible with no reaction to a hit (docs/dev/reference/actors.md#invincibility has how they were found).
//!
//! The list is a ring of name hashes (u32): its storage, its size, where it starts and how many it holds. The game
//! takes "invincible" as it or the other list (the names that hold him invincible with a reaction) holding any name,
//! unless a hit is marked to land anyway; the names are added and taken off by its own function
//! (`Location::player_lifeInvincible`), which also tells his other components when the list fills or empties.

use crate::mem::Field;

/// The ring's storage: a pointer to its u32 hashes.
pub const NAMES: Field<u64> = Field::new(0x1c60);
/// How many the storage holds.
pub const NAMES_SIZE: Field<i32> = Field::new(0x1c68);
/// The ring's first hash: its index in the storage.
pub const NAMES_START: Field<i32> = Field::new(0x1c6c);
/// How many hashes the ring holds.
pub const NAMES_COUNT: Field<i32> = Field::new(0x1c70);

/// The most hashes the ring is read with: the game's own names are a few at a time; a count above this is no list.
pub const NAMES_MOST: i32 = 64;

/// Longshot's name in the list: a hash no name of the game's is (the game hashes its names; this is "LSIV" as bytes).
pub const NAME: u32 = u32::from_le_bytes(*b"LSIV");
