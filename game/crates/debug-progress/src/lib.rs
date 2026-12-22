//! The Progress and Collectibles pages' catalog (the system mod `system/debug-progress`, through `longshot/progress-host`):
//! the game's saved flags, read from the player's own RomFS, named, and grouped into the story's parts, the side quests
//! and the collectibles of each area; and the changes that a group done or undone makes (docs/dev/reference/debug-progress.md).
//!
//! **Nothing of the game is in this crate** but the story's order and the words that tell a group's flags
//! ([`groups::GROUPS`]). Which flags there are and their kinds come from `GameData/GameDataList` (hashes only), their
//! names from the strings of the game's event flows and logic files, hashed and matched, the chests and collectibles
//! from the maps' placements, and every text the pages show (the quest log's, the items' and the areas' names) from the
//! player's text archive. [`extract::extract`] reads them through [`extract::Files`], which the game gives (its RomFS,
//! on threads of its own) and tests fake.
//!
//! - [`raw`]: GameDataList read, every flag of a slot's save, named from the files' strings.
//! - [`catalog`]: what the pages show, the flags they need only, as the game keeps it in its cache (JSON).
//! - [`groups`]: the groups' table and the rules that give each flag and chest its group.
//! - [`plan`]: a group's state from the values read, and the changes that make it done or not done.
//! - [`extract`]: the whole read, file by file.

pub mod catalog;
pub mod extract;
pub mod groups;
pub mod plan;
pub mod raw;
pub mod uses;

pub use catalog::{
    Area, Catalog, Chapter, Chest, Collectible, Depend, Flag, Gift, Group, GroupStep, Kind, Placed, Prize, Step, Stones,
};
pub use plan::{Change, GroupState};

/// The hash the game names a flag (and an Enum's value) by: MurmurHash3 (x86, 32 bits, seed 0) of the name's bytes.
#[must_use]
pub fn hash(name: &[u8]) -> u32 {
    const C1: u32 = 0xcc9e_2d51;
    const C2: u32 = 0x1b87_3593;
    let mut h: u32 = 0;
    let (chunks, rest) = name.as_chunks::<4>();
    for c in chunks {
        let mut k = u32::from_le_bytes(*c);
        k = k.wrapping_mul(C1).rotate_left(15).wrapping_mul(C2);
        h ^= k;
        h = h.rotate_left(13).wrapping_mul(5).wrapping_add(0xe654_6b64);
    }
    if !rest.is_empty() {
        let mut k: u32 = 0;
        for (i, &b) in rest.iter().enumerate() {
            k |= u32::from(b) << (8 * i);
        }
        h ^= k.wrapping_mul(C1).rotate_left(15).wrapping_mul(C2);
    }
    // (the length's low 32 bits, as the game's own: no name is longer)
    h ^= name.len() as u32;
    h ^= h >> 16;
    h = h.wrapping_mul(0x85eb_ca6b);
    h ^= h >> 13;
    h = h.wrapping_mul(0xc2b2_ae35);
    h ^ (h >> 16)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_hash_is_murmur3_x86_32_seed_0() {
        // (the reference implementation's values)
        assert_eq!(hash(b""), 0);
        assert_eq!(hash(b"a"), 0x3c25_69b2);
        assert_eq!(hash(b"abc"), 0xb3dd_93fa);
        assert_eq!(hash(b"Hello, world!"), 0xc036_3e43);
        assert_eq!(hash(b"The quick brown fox jumps over the lazy dog"), 0x2e4f_f723);
    }
}
