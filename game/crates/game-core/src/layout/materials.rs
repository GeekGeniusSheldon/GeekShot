//! The layout of a model's units and their materials: what hiding a part of a model reads.
//!
//! Read from the lifted code of build e0f3ccfa (docs/dev/reference/actors.md#hiding-a-part-of-a-model):
//!
//! - an actor's model (its components' +0x08, the model component; its +0x18, the model: as [`super::pose`] has them)
//!   holds its units: a count (i32) at +0x20 and an array of pointers at +0x28, each to an entry whose first word is
//!   the unit (the game's own walk, f_83b3d2f0, reads them so);
//! - a unit's class has its material visibility setter at +0x1c8 (`actors.materialSetVisible`: the unit, the
//!   material's index, shown) and its reader at +0x1d0; the bits are one a material, 32 to a word, in the array at
//!   +0xe8, and the setter tells the unit's change callback (+0x148, given the unit's +0xd8) when one changes. The
//!   bones' bits are the same, at +0xe0, set at +0x90;
//! - a unit's model resource (the model file's FMDL, as the game relocated it) is its +0xd8's +0x60's +0x10 (the
//!   unit's material name and index methods, +0xd8 and +0xd0, read it so): the material records at +0x38, 0xb0 bytes
//!   each, their name at +0x08 (a pointer to the name's length, u16, and its bytes), their count (u16) at +0x6c.

use crate::mem::Field;

/// The game build these numbers were read from ([`super::BUILDS`] lists the builds they were checked against).
pub const BUILD: &str = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348";

// ---- a model's units ----

/// Of the model: how many units (read as u32; [`UNITS_MAX`] bounds it).
pub const MODEL_UNIT_COUNT: Field<u32> = Field::new(0x20);
/// Of the model: its units' entries, an array of pointers.
pub const MODEL_UNITS: Field<u64> = Field::new(0x28);
/// Of a unit's entry: the unit.
pub const ENTRY_UNIT: Field<u64> = Field::new(0x00);
/// Units a model is read with, at most (more: not a model).
pub const UNITS_MAX: u32 = 64;

// ---- a unit ----

/// Of a unit: its class's vtable.
pub const UNIT_VTABLE: Field<u64> = Field::new(0x00);
/// Of a unit's vtable: the material visibility setter (`actors.materialSetVisible` in the classes read).
pub const VTABLE_MATERIAL_SET: Field<u64> = Field::new(0x1c8);
/// Of a unit: its materials' shown bits, an array of u32 words (bit `i % 32` of word `i / 32`).
pub const UNIT_MATERIAL_BITS: Field<u64> = Field::new(0xe8);
/// Of a unit: the object its model resource hangs from ...
pub const UNIT_OWNER: Field<u64> = Field::new(0xd8);
/// ... whose +0x60 ...
pub const OWNER_RESOURCE: Field<u64> = Field::new(0x60);
/// ... whose +0x10 is the model resource (FMDL).
pub const RESOURCE_MODEL: Field<u64> = Field::new(0x10);

// ---- the model resource (the file's FMDL, relocated) ----

/// Of the model resource: its magic, `FMDL`.
pub const FMDL_MAGIC: Field<u32> = Field::new(0x00);
/// `FMDL` as a little-endian word.
pub const FMDL: u32 = u32::from_le_bytes(*b"FMDL");
/// Of the model resource: its material records.
pub const FMDL_MATERIALS: Field<u64> = Field::new(0x38);
/// Of the model resource: how many materials (u16).
pub const FMDL_MATERIAL_COUNT: Field<u16> = Field::new(0x6c);
/// A material record's bytes.
pub const MATERIAL_SIZE: u64 = 0xb0;
/// Of a material record: its magic, `FMAT`.
pub const FMAT_MAGIC: Field<u32> = Field::new(0x00);
/// `FMAT` as a little-endian word.
pub const FMAT: u32 = u32::from_le_bytes(*b"FMAT");
/// Of a material record: its name, a pointer to the name's length (u16) and then its bytes.
pub const MATERIAL_NAME: Field<u64> = Field::new(0x08);
/// Materials a model is read with, at most (more: not a model).
pub const MATERIALS_MAX: u16 = 1024;
