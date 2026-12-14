//! The effects root and fluid manager fields.

use crate::mem::Field;

/// The effects object held by the root.
pub const EFFECTS: Field<u64> = Field::new(0x1e8);
/// The fluid manager held by the effects object.
pub const MANAGER: Field<u64> = Field::new(0xb68);
/// The fluid manager's first word, its class.
pub const VTABLE: Field<u64> = Field::new(0);
/// Whether the fluid manager runs its simulation.
pub const ENABLED: Field<u8> = Field::new(0x30);
