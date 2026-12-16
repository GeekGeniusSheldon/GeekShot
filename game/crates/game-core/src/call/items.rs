//! Calls into the game for the items: the event action that adds or removes a pouch content, the pouch manager's
//! count, and the pickup window (its screen and the event action that asks it to show an item).

use super::{Caller, GameCallError, func};
use crate::locations::Location;

/// Runs the event action OneShotAddOrRemovePouchContent over the event built at `event` (below the caller's stack:
/// the call runs on the stack there, so the event's parameters stay put while it reads them through pointers).
pub fn add_or_remove(caller: &mut impl Caller, event: u64) -> Result<(), GameCallError> {
    let f = func(Location::items_addOrRemove)?;
    caller.call_at(f, event, &[event])?;
    Ok(())
}

/// The pouch manager's count of the content the name record at `frame` names (the manager, the record, 0, 0), run on
/// the stack at `frame`.
pub fn pouch_count(caller: &mut impl Caller, frame: u64, manager: u64) -> Result<i32, GameCallError> {
    let f = func(Location::items_pouchCount)?;
    // (the count is the function's int)
    Ok(caller.call_at(f, frame, &[manager, frame, 0, 0])? as i32)
}

/// The most of the content the name record at `frame` names that Link can hold now (the manager, the record, 0, 0, as
/// [`pouch_count`]'s), run on the stack at `frame`: the pouch's add cuts its count to it.
pub fn pouch_max(caller: &mut impl Caller, frame: u64, manager: u64) -> Result<i32, GameCallError> {
    let f = func(Location::items_pouchMax)?;
    Ok(caller.call_at(f, frame, &[manager, frame, 0, 0])? as i32)
}

/// Runs the event action OneShotRequestOpenPickUpWindow over the event built at `event` (as [`add_or_remove`]'s: the
/// action reads the item's name through the same pointers).
pub fn pick_up_window(caller: &mut impl Caller, event: u64) -> Result<(), GameCallError> {
    let f = func(Location::items_pickUpWindow)?;
    caller.call_at(f, event, &[event])?;
    Ok(())
}

/// The screen the UI's manager keeps under `key` (the manager, the key), run on the stack at `frame`: 0 for none.
pub fn ui_screen(caller: &mut impl Caller, frame: u64, manager: u64, key: u64) -> Result<u64, GameCallError> {
    let f = func(Location::items_uiScreen)?;
    Ok(caller.call_at(f, frame, &[manager, key])?)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::locations::fake as locations;
    use host_sys::call::CallResult;
    use host_sys::fake;

    #[test]
    fn the_count_is_the_functions_int() {
        fake::reset();
        locations::reset();
        fake::add_function(0x8120_0000, |a| CallResult { x0: u64::from(u32::MAX) - a[2], ..CallResult::default() });
        locations::set(Location::items_pouchCount, 0x8120_0000);
        let mut raw = guest::Ctx::zeroed();
        let mut g = guest::GuestCtx::new(&mut raw);
        assert_eq!(pouch_count(&mut g, 0x9000_0000, 0x9100_0000), Ok(-1));
        locations::reset();
        assert_eq!(pouch_count(&mut g, 0x9000_0000, 0x9100_0000), Err(GameCallError::NotInBuild("items.pouchCount")));
    }

    #[test]
    fn the_most_is_the_functions_int_with_the_counts_arguments() {
        fake::reset();
        locations::reset();
        fake::add_function(0x8121_0000, |a| {
            assert_eq!((a[0], a[1], a[2], a[3]), (0x9100_0000, 0x9000_0000, 0, 0), "the count's arguments");
            CallResult { x0: 9, ..CallResult::default() }
        });
        locations::set(Location::items_pouchMax, 0x8121_0000);
        let mut raw = guest::Ctx::zeroed();
        let mut g = guest::GuestCtx::new(&mut raw);
        assert_eq!(pouch_max(&mut g, 0x9000_0000, 0x9100_0000), Ok(9));
        locations::reset();
        assert_eq!(pouch_max(&mut g, 0x9000_0000, 0x9100_0000), Err(GameCallError::NotInBuild("items.pouchMax")));
    }
}
