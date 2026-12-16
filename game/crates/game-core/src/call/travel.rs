//! Calls into the game for travel: the event request the teleport builds, as `SeqOneShotRequestEvent` makes it.
//!
//! Each runs on the stack at the arg (the C's `game_call(c, f, arg, ...)`): the arg lies below the caller's stack, and
//! these functions keep their own frames below it.

use crate::call::{Caller, GameCallError, fixed};
use crate::layout::travel as layout;

/// Whether this build has every function the teleport calls.
#[must_use]
pub fn has_event_request() -> bool {
    [layout::make_arg(), layout::request(), layout::set_link(), layout::release_link()].iter().all(|f| f.exists())
}

/// Makes the request's arg at `arg` empty (`EventRequestArg`'s constructor).
pub fn make_arg(caller: &mut impl Caller, arg: u64) -> Result<(), GameCallError> {
    let f = fixed(layout::make_arg(), "the event request's arg")?;
    caller.call_at(f, arg, &[arg])?;
    Ok(())
}

/// Links the actor into the arg's link at `link` (`(link, actor, 0)`).
pub fn set_link(caller: &mut impl Caller, arg: u64, link: u64, actor: u64) -> Result<(), GameCallError> {
    let f = fixed(layout::set_link(), "the actor link's set")?;
    caller.call_at(f, arg, &[link, actor, 0])?;
    Ok(())
}

/// Sends the request in `arg` to the event manager: its answer (0 when it did not take it, which may yet be slow).
pub fn request(caller: &mut impl Caller, events: u64, arg: u64) -> Result<u64, GameCallError> {
    let f = fixed(layout::request(), "the event request")?;
    Ok(caller.call_at(f, arg, &[events, arg])?)
}

/// Releases the arg's actor link at `link`.
pub fn release_link(caller: &mut impl Caller, arg: u64, link: u64) -> Result<(), GameCallError> {
    let f = fixed(layout::release_link(), "the actor link's release")?;
    caller.call_at(f, arg, &[link])?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::call::CallResult;
    use host_sys::fake;

    #[test]
    fn the_request_is_called_with_the_manager_and_the_arg() {
        fake::reset();
        layout::fake_functions();
        assert!(!has_event_request());
        fake::add_function(layout::request().0, |a| CallResult { x0: a[0] ^ a[1], ..CallResult::default() });
        let mut raw = guest::Ctx::zeroed();
        let mut g = guest::GuestCtx::new(&mut raw);
        assert_eq!(request(&mut g, 0x10, 0x01), Ok(0x11));
        assert!(matches!(make_arg(&mut g, 0x8000), Err(GameCallError::NotInBuild(_))));
    }
}
