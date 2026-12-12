//! Calls into the game for the core fixes: a heap's own methods, from its vtable (the heap retry), and an actor
//! handle's release (the owned horse).
//!
//! Each is called as the game would call it, with every register put back afterwards (the host's `game_call`). The heap
//! methods get the failed call's return address as LR; the handle's release gets the default guest call's (LR 0).

use guest::{CallOpts, GameFn};

use crate::call::{self, Caller, GameCallError};
use crate::locations::Location;

/// A heap's free size (its vtable's +0x80, `getFreeSize`): the bytes it could still hand out. `f` is the method read
/// from the heap's vtable.
pub fn heap_free_size(c: &mut impl Caller, f: u64, heap: u64, lr: u64) -> Result<u64, GameCallError> {
    let f = call::fixed(GameFn(f), "a heap's getFreeSize")?;
    let opts = CallOpts { lr: Some(lr), ..CallOpts::default() };
    Ok(c.call_with(f, opts, &[heap, 0, 0])?.x0)
}

/// A heap's `tryAlloc(size, alignment)` (its vtable's +0x30): the block, 0 when the heap has no room. `f` is the
/// method read from the heap's vtable.
pub fn heap_try_alloc(
    c: &mut impl Caller,
    f: u64,
    heap: u64,
    size: u64,
    align: u64,
    lr: u64,
) -> Result<u64, GameCallError> {
    let f = call::fixed(GameFn(f), "a heap's tryAlloc")?;
    let opts = CallOpts { lr: Some(lr), ..CallOpts::default() };
    Ok(c.call_with(f, opts, &[heap, size, align])?.x0)
}

/// An actor handle's slot released as OwnedHorseMgr's reset releases it (actors.handleRelease, `(slot, arg)`):
/// whether the handle was freed, the game then having cleared the slot. An empty slot answers `true` at once.
pub fn handle_release(c: &mut impl Caller, slot: u64, arg: u64) -> Result<bool, GameCallError> {
    Ok(call::at(c, Location::actors_handleRelease, &[slot, arg])? & 1 != 0)
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::call::CallResult;
    use host_sys::fake;

    #[test]
    fn a_heap_method_gets_its_three_arguments() {
        fake::reset();
        fake::add_function(0x8100_0000, |a| CallResult { x0: a[0] + a[1] + a[2], ..CallResult::default() });
        let mut raw = guest::Ctx::zeroed();
        let mut g = guest::GuestCtx::new(&mut raw);
        assert_eq!(heap_try_alloc(&mut g, 0x8100_0000, 1, 2, 3, 0x8045_6910), Ok(6));
        assert_eq!(heap_free_size(&mut g, 0x8100_0000, 5, 0), Ok(5));
        assert!(heap_free_size(&mut g, 0x8100_0004, 5, 0).is_err(), "no function there");
    }
}
