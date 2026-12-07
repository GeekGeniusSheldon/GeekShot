//! The action ring's screen (`UIDoCommandScreen`): its own open, as the game's `OneShotOpenDoCommand` node calls it.

use guest::GameFn;

use super::{Caller, GameCallError, fixed};
use crate::layout::action_prompt as layout;
use crate::mem;

/// Opens the ring's screen (`screen->vtable[+0x28](screen, 1)`: its In, as the open node does), from a site's context.
pub fn open(c: &mut impl Caller, screen: u64) -> Result<(), GameCallError> {
    let vtable = mem::read_ptr(screen, 0).ok_or(GameCallError::NotInBuild("the ring screen's table"))?;
    let f = mem::read::<u64>(vtable, layout::SCREEN_OPEN_SLOT).unwrap_or(0);
    let f = fixed(GameFn(f), "the ring screen's open")?;
    c.call(f, &[screen, 1])?;
    Ok(())
}
