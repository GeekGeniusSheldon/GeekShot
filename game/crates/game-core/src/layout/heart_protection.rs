//! Heart protection's registers and fields (`crate::heart_protection`): the hook sites `player.lifeHit` (before the
//! damage's cas: the hit in x9, whole, before the game clamped the life at 0) and `player.lifeWrite` (before the
//! other cas), build e0f3ccfa. Link is told by `crate::layout::session`'s fields.

use crate::mem::Field;

/// The hit, at `player.lifeHit`.
pub const HIT_REG: usize = 9;
/// The life before the write (w11), quarter hearts.
pub const OLD_REG: usize = 11;
/// The life the game writes (w12): what the site may change.
pub const NEW_REG: usize = 12;
/// The life field written (x13).
pub const FIELD_REG: usize = 13;
/// The life component written (x19: named the actor here as the site's code has it, but its fields read here are the
/// life component's own: its life pointer at +0x1c10, `crate::layout::actors::LIFE_CURRENT`, and its resource at +0x10,
/// `LIFE_RESOURCE`, whose name "Player" `crate::session::is_player` reads; not the GameActor, whose life component is
/// at its components' +0x2b8).
pub const ACTOR_REG: usize = 19;
/// The actor's life record: its life field is this pointer plus [`LIFE_VALUE_AT`].
pub const ACTOR_LIFE: Field<u64> = Field::new(7184);
/// The life's place in the life record.
pub const LIFE_VALUE_AT: u64 = 8;
