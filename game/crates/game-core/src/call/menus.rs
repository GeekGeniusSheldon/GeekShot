//! Calls into the game for the menus' mouse: the focus setter, Key Items' lookups and refresh. Each is made on the
//! game's thread, at a screen's update (the site's context).

use guest::CallOpts;

use crate::call::{self, Caller, GameCallError};
use crate::layout::menus as layout;

/// The game's focus setter on a button: whether it took it (x0's bit 0).
pub fn set_focus(c: &mut impl Caller, screen: u64, button: u64) -> Result<bool, GameCallError> {
    let f = call::fixed(layout::focus_set(), "the menus' focus setter")?;
    Ok(c.call(f, &[screen, button, 0])? & 1 != 0)
}

/// The pause overlay's native directional cue. Its sound event was read on one game build only: on a build nobody has
/// read it the cue is left unplayed, rather than made at an address that that build may use for something else.
pub fn pause_tab_sound(c: &mut impl Caller, overlay: u64, right: bool) -> bool {
    if !host_sys::info::build_id().starts_with(layout::TAB_SOUND_BUILD) {
        return false;
    }
    let Ok(f) = call::fixed(guest::GameFn(0x8045_e400), "pause overlay sound event") else { return false };
    // (the only address left written here: 113-24 has a candidate for the other build, and the row lands with the
    // device check, so the gate stays until then)
    let Some(sp) = c.stack_pointer().and_then(|sp| sp.checked_sub(16)).map(|sp| sp & !15) else { return false };
    let key = if right { b"mc_TabToRight\0".as_slice() } else { b"mc_TabToLeft\0".as_slice() };
    crate::mem::write_bytes(sp, 0, key) && c.call_at(f, sp, &[overlay, sp]).is_ok()
}

/// One of the item database's lists.
pub fn item_list(c: &mut impl Caller, db: u64, which: u64) -> Result<u64, GameCallError> {
    let f = call::fixed(layout::item_list(), "the item database's list")?;
    Ok(c.call(f, &[db, which])?)
}

/// An item entry's key, a string, made in three steps; 0 when a step gives none.
pub fn item_key(c: &mut impl Caller, entry: u64) -> Result<u64, GameCallError> {
    let mut k = entry;
    for (f, what) in [
        (layout::item_key_a(), "an item's key"),
        (layout::item_key_b(), "an item's key"),
        (layout::item_key_c(), "an item's key"),
    ] {
        let f = call::fixed(f, what)?;
        k = c.call(f, &[k, 0])?;
    }
    Ok(k)
}

/// An item entry's pane's name.
pub fn item_pane_name(c: &mut impl Caller, entry: u64) -> Result<u64, GameCallError> {
    let f = call::fixed(layout::item_pane_name(), "an item's pane name")?;
    Ok(c.call(f, &[entry, 0])?)
}

/// The pane of a name in a screen's layout.
pub fn layout_pane(c: &mut impl Caller, layout_obj: u64, name: u64) -> Result<u64, GameCallError> {
    let f = call::fixed(layout::layout_pane(), "a layout's pane by name")?;
    Ok(c.call(f, &[layout_obj, name])?)
}

/// A pane's position in the layout's units: x in s0, y in s1.
pub fn pane_pos(c: &mut impl Caller, pane: u64) -> Result<(f32, f32), GameCallError> {
    let f = call::fixed(layout::pane_pos(), "a pane's position")?;
    let r = c.call_with(f, CallOpts::default(), &[pane, 0])?;
    Ok((r.s0, r.s1))
}

/// Key Items' refresh from its key buffer (the screen, and the buffer just after it).
pub fn item_refresh(c: &mut impl Caller, screen: u64) -> Result<(), GameCallError> {
    let f = call::fixed(layout::item_refresh(), "Key Items' refresh")?;
    c.call(f, &[screen, screen.wrapping_add(layout::KEYS_BUFFER)])?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::call::CallResult;
    use host_sys::fake;

    #[test]
    fn the_focus_setter_answers_its_bit_0() {
        fake::reset();
        layout::fake_functions();
        fake::add_function(layout::focus_set().0, |a| CallResult { x0: a[1] & 3, ..CallResult::default() });
        let mut raw = guest::Ctx::zeroed();
        let mut g = guest::GuestCtx::new(&mut raw);
        assert_eq!(set_focus(&mut g, 1, 3), Ok(true));
        assert_eq!(set_focus(&mut g, 1, 2), Ok(false));
        fake::reset();
        assert_eq!(set_focus(&mut g, 1, 3), Err(GameCallError::NotInBuild("the menus' focus setter")));
    }
}
