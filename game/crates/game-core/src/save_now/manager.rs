//! The game's save manager: whether it can take a request now, and the request itself.
use super::request;
use crate::call::{self, Caller};
use crate::layout::session::{SAVE_JOB, SAVE_JOB_BUSY, SAVE_JOB_STATE};
use crate::locations::Location;
use crate::mem;

/// The request's reason. The save manager holds every other one back while its timer runs (shortly after a load or a
/// save); this one is the player's own, so it is not.
const REASON: u64 = 0;
/// The component of the holder the save manager is (`saves.managerOf`).
const MANAGER: u64 = 12;
/// The component the safety restriction is (`saves.safetyManager`).
const SAFETY: u64 = 28;

/// Why the game cannot take a save now. Only confirmed conditions have a menu message of their own.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Failure {
    /// An earlier save still has the manager.
    Pending,
    /// The game disabled System Save.
    Restricted,
    /// An event began after the menu opened.
    Event,
    /// No slot can safely accept this save.
    NoSlot(&'static str),
    /// A required service or check was unavailable.
    Unavailable(&'static str),
}

impl From<&'static str> for Failure {
    fn from(detail: &'static str) -> Self {
        Self::Unavailable(detail)
    }
}

/// A checked operation on the save manager or its slots.
pub type Check<T> = Result<T, Failure>;

fn holder() -> Option<u64> {
    mem::read_ptr(Location::saves_managerHolder.addr(), 0).and_then(|p| mem::read_ptr(p, 0)).filter(|&h| h != 0)
}

/// System Save's safety restriction, `None` when the game cannot tell. An event is not part of it.
pub fn restricted(caller: &mut impl Caller) -> Option<bool> {
    let safety = call::at(caller, Location::saves_safetyManager, &[holder()?, SAFETY]).ok().filter(|&m| m != 0)?;
    Some(call::at(caller, Location::saves_restricted, &[safety]).ok()? & 1 != 0)
}

/// Neither the safety restriction nor an event stands against a save. An unknown answer does.
pub(super) fn check_safety(caller: &mut impl Caller) -> Check<()> {
    match (restricted(caller), crate::state::event()) {
        (Some(true), _) => Err(Failure::Restricted),
        (Some(false), Some(false)) => Ok(()),
        (Some(false), Some(true)) => Err(Failure::Event),
        _ => Err("the game cannot tell whether saving is allowed".into()),
    }
}

/// The save manager, when it has nothing of an earlier save left: its job idle and not asked for, every file write
/// finished. The game serializes the progress only once it has queued a write, so whatever it writes after this holds
/// the player's progress as it is now, or newer.
pub fn ready_manager(caller: &mut impl Caller) -> Check<u64> {
    let (manager, writer_ready, state) = manager_status(caller)?;
    if !writer_ready || state & SAVE_JOB_BUSY != 0 {
        return Err(Failure::Pending);
    }
    Ok(manager)
}

/// Manager, write readiness and the job state sampled for this attempt.
pub(crate) fn manager_status(caller: &mut impl Caller) -> Check<(u64, bool, u16)> {
    let holder = holder().ok_or("no save manager holder")?;
    let manager = call::at(caller, Location::saves_managerOf, &[holder, MANAGER]).map_err(|_| "no save manager")?;
    if manager == 0 {
        return Err("no save manager".into());
    }
    // (the game's own answer leaves out a request the job has not begun)
    let ready = call::at(caller, Location::saves_pausedReady, &[manager]).map_err(|_| "no answer from the manager")?;
    let job = SAVE_JOB.read_ptr(manager).ok_or("no save job")?;
    let state = SAVE_JOB_STATE.read(job).ok_or("no save job state")?;
    Ok((manager, ready & 1 != 0, state))
}

/// The job does nothing and is asked for nothing.
pub(super) fn job_idle(job: u64) -> bool {
    SAVE_JOB_STATE.read(job).is_some_and(|state| state & SAVE_JOB_BUSY == 0)
}

/// The game asked for an autosave: `permit`'s, until the game has chosen its slot.
pub(super) fn ask(caller: &mut impl Caller, manager: u64, paused: bool, permit: Option<request::Permit>) -> Check<()> {
    let job = SAVE_JOB.read_ptr(manager).ok_or("no save job")?;
    request::open(job, paused, permit);
    let asked = request::submitting(|| call::at(caller, Location::saves_request, &[manager, REASON, 0]));
    if asked.is_err() || request::discarded() {
        request::close();
        return Err("the game refused the request".into());
    }
    Ok(())
}
