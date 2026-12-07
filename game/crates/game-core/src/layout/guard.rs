//! A blocked hit, as the game hands it to the defender's life component (build e0f3ccfa;
//! docs/dev/reference/actors.md, "A blocked hit", has how each was found).

use crate::mem::Field;

/// `actors.guard`'s registers at the entry of the game's guard function: the defender's guard
/// record, inside its life component.
pub const RECORD_REG: usize = 0;
/// The blocked hit's data.
pub const HIT_REG: usize = 1;

/// The guard record's place in the life component: the record is the life component plus this.
pub const RECORD_IN_LIFE: u64 = 0x88;

/// Where the hit's actor link to what dealt it is (a link as `layout::rules` reads one: class, handle, id): the actor
/// that struck for a blow, the projectile for a shot. Runs read it at each of 43 blocks, the only live link in the
/// hit's first 0xa0 bytes: Link's sword (the Master Sword, Biggoron's Sword) when a Wolfos blocked it, a Wolfos on his
/// shield, a rock, a Tektite his Nayru's Love took. The record keeps the same link later (life component `+0x108`);
/// the hit is read at the entry instead.
pub const HIT_SOURCE_AT: u64 = 0x00;

/// The hit's guard type: the reaction the block gives the defender, named by [`REACTIONS`]. The guard
/// function changes the value before it keeps the record, so it is read at the function's entry.
pub const HIT_GUARD_TYPE: Field<u32> = Field::new(0x58);
/// Whether the hit was blocked: non-zero for a block (2 in the runs, 0xc once for a block that knocked Link back), 0
/// for a hit that landed. The guard function runs for both (a landed hit with guard type 0), so only a hit with this set
/// is a block. Kept in the record at life component `+0xd8`.
pub const HIT_GUARDED: Field<u32> = Field::new(0x64);
/// A byte of the hit's guard flags, kept in the record at life component `+0xdf`.
pub const HIT_GUARD_FLAGS: Field<u8> = Field::new(0x8a);
/// In [`HIT_GUARD_FLAGS`]: the defender's Nayru's Love took the hit (a run: set for each Nayru's Love block, clear for a
/// shield's).
pub const NAYRUS_LOVE: u8 = 0x20;

/// The guard types a run saw in a block, by the API's own names (`GuardReaction`), each for what the block did to the
/// defender in the runs: 3 the guard held (a rock on Link's shield, a hit his Nayru's Love took, an enemy blocking his
/// sword), 4 the defender staggered (a Skulltula turning his sword away), 5 it was knocked back (a heavy blow on Link's
/// shield or his Nayru's Love). A value no run has seen in a block has no name yet.
pub const REACTIONS: [(u32, &str); 3] = [(3, "held"), (4, "staggered"), (5, "knockedBack")];
