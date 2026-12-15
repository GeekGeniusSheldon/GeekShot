//! Calls into the game for the title screen's skip (`crate::title`): the caption manager's records and the game
//! data's blackboard, as the save list's pick (SaveCard_Pick) makes them.  The function each call goes to is the
//! run's build's (`layout::title::places_for`), so it is a parameter here.

use guest::GameFn;

use crate::call::{self, Caller, GameCallError};

/// The i-th caption record into the pointer at `out` (its frame below the stack at `sp`), calling `at`:
/// whether there is one.
pub fn record(
    c: &mut impl Caller,
    sp: u64,
    captions: u64,
    out: u64,
    i: u64,
    at: GameFn,
) -> Result<bool, GameCallError> {
    let f = call::fixed(at, "the save list's records")?;
    Ok(c.call_at(f, sp, &[captions, out, i])? & 1 != 0)
}

/// The blackboard's struct `hash` into the handle at `out`, calling `at`: whether it was found.
pub fn find_struct(
    c: &mut impl Caller,
    sp: u64,
    blackboard: u64,
    out: u64,
    hash: u32,
    at: GameFn,
) -> Result<bool, GameCallError> {
    let f = call::fixed(at, "the game data's struct lookup")?;
    Ok(c.call_at(f, sp, &[blackboard, out, u64::from(hash)])? & 1 != 0)
}

/// Sets the int field `hash` of the struct at `handle` to `value`, calling `at`.
pub fn set_int(
    c: &mut impl Caller,
    sp: u64,
    blackboard: u64,
    value: u32,
    handle: u64,
    hash: u32,
    at: GameFn,
) -> Result<(), GameCallError> {
    let f = call::fixed(at, "the game data's int setter")?;
    c.call_at(f, sp, &[blackboard, u64::from(value), handle, u64::from(hash)])?;
    Ok(())
}
