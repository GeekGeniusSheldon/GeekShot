//! Calls into the game for the actors' writes (their sounds too) and the verbs' names (crate::actors, crate::sounds).
//!
//! Each runs the function on the stack at `sp`, below which the caller has put what the function reads through a
//! pointer (a vector, a matrix, a hit record, a query node). They are made from the actor's own update (the site
//! `actors.write`), except [`verb_name`], made from the main thread at the acquire phase.

use super::{Caller, GameCallError, func};
use crate::locations::Location;

/// The character controller moved by its own method (OneShotPhysicsCctChangePosition's, f_806d2530): `arg` holds the
/// position, four floats (metres, the fourth 0).
pub fn cct_change_position(caller: &mut impl Caller, controller: u64, arg: u64) -> Result<(), GameCallError> {
    let f = func(Location::actors_cctChangePosition)?;
    caller.call_at(f, arg, &[controller, arg])?;
    Ok(())
}

/// An actor's position set by its own set, directly (`SeqOneShotSetPlayerPos`'s, f_80964e70 with 0): its world matrix,
/// body and controller at once, no sweep; shown from its second update on. `arg` holds three floats.
pub fn set_position_direct(caller: &mut impl Caller, actor: u64, arg: u64) -> Result<(), GameCallError> {
    let f = func(Location::actors_setPositionDirect)?;
    caller.call_at(f, arg, &[actor, arg, 0])?;
    Ok(())
}

/// The character controller turned by its own method (OneShotCctChangeRotation's): `arg` holds a 3x3 by rows.
pub fn cct_change_rotation(caller: &mut impl Caller, controller: u64, arg: u64) -> Result<(), GameCallError> {
    let f = func(Location::actors_cctChangeRotation)?;
    caller.call_at(f, arg, &[controller, arg])?;
    Ok(())
}

/// The character controller's velocity set (ExecutePhysicsCctSetLinearVelocityMps's): `arg` holds four floats,
/// metres a second, the fourth 0.
pub fn cct_set_velocity(caller: &mut impl Caller, controller: u64, arg: u64) -> Result<(), GameCallError> {
    let f = func(Location::actors_cctSetVelocity)?;
    caller.call_at(f, arg, &[controller, arg])?;
    Ok(())
}

/// A rigid body's linear velocity set (body, vector, 0: OneShotPhysicsRigidBodySetVelocityMps's).
pub fn body_set_velocity(caller: &mut impl Caller, body: u64, arg: u64) -> Result<(), GameCallError> {
    let f = func(Location::actors_bodySetVelocity)?;
    caller.call_at(f, arg, &[body, arg, 0])?;
    Ok(())
}

/// A rigid body's transform set whole (body, a 3x4 by rows: OneShotPhysicsRigidBodyChangePositionAndRotation's). It
/// takes the body's lock.
pub fn body_set_transform(caller: &mut impl Caller, body: u64, arg: u64) -> Result<(), GameCallError> {
    let f = func(Location::actors_bodySetTransform)?;
    caller.call_at(f, arg, &[body, arg])?;
    Ok(())
}

/// A model unit's material shown or hidden by the unit's own method (its virtual +0x1c8): the material's bit set, and
/// the unit's change callback told when it changed (crate::materials, from the actor's own update).
pub fn material_set_visible(caller: &mut impl Caller, unit: u64, index: u16, shown: bool) -> Result<(), GameCallError> {
    let f = func(Location::actors_materialSetVisible)?;
    caller.call(f, &[unit, u64::from(index), u64::from(shown)])?;
    Ok(())
}

/// An internal hit registered with the life component's internal damage calculator (`calculator`, 0, `record`): the
/// life apply later in the actor's update makes the subtraction and the game's death processing.
pub fn register_damage(caller: &mut impl Caller, calculator: u64, record: u64) -> Result<(), GameCallError> {
    let f = func(Location::actors_registerDamage)?;
    caller.call_at(f, record, &[calculator, 0, record])?;
    Ok(())
}

/// The game's query that names a BSA verb (QueryBSAActionVerbToString's execute), on the query node at `node`.
pub fn verb_name(caller: &mut impl Caller, node: u64) -> Result<(), GameCallError> {
    let f = func(Location::actors_bsaVerbName)?;
    caller.call_at(f, node, &[node])?;
    Ok(())
}

/// One of an actor's sound events played by its key (the play by name, f_8045fbd0 in e0f3ccfa: its sound object, `cell`
/// holding the pointer to the key's text, mode 1 for the sound user's event alone; x8 `out`, the 16 bytes of handles it
/// hands back), running on the stack at `sp` (crate::sounds, from the actor's own update).
pub fn sound_play(caller: &mut impl Caller, object: u64, cell: u64, out: u64, sp: u64) -> Result<(), GameCallError> {
    let f = func(Location::actors_soundPlay)?;
    let opts = guest::CallOpts { sp, x8: Some(out), lr: None };
    caller.call_with(f, opts, &[object, cell, crate::layout::sounds::PLAY_SOUND_MODE])?;
    Ok(())
}
