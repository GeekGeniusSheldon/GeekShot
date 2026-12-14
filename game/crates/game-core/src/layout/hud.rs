//! The HUD's parts, for the heart gauge (`crate::hud`; build e0f3ccfa).

use crate::mem::Field;

/// The key the HUD's directory finds the parts' holder by (what the action's enter looks it up with).
pub const PARTS_KEY: u64 = 0x5c7f_1c3c;
/// Of the parts' holder: the heart gauge.
pub const GAUGE: Field<u64> = Field::new(792);
/// Of the parts' holder: the member the enter's second call takes.
pub const SHOW: Field<u64> = Field::new(800);
