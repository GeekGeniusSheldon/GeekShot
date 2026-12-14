//! The HUD's heart gauge, which keeps a copy of Link's life and heart containers of its own.
//!
//! The gauge draws from what it holds, not from the flags `PlayerStatus.Life` and `PlayerStatus.MaxLife` each frame: it
//! takes them at the game's own moments, when a heart is given or life restored (`ExecuteStartRecoverOrAddHeartGauge`,
//! which the game starts then), and animates toward them. A write of the flags alone (a mod's `player.set({ maxLife })`)
//! left it with hearts missing their fill and with containers that were not there, and a run of them left it stuck
//! (the first game runs, 2026-12-09: the flags and Link's life component were right, the picture was not). [`refresh`]
//! does what that action's enter does: the gauge takes the flags as they are now, and its animation starts.

use crate::call::{Caller, GameCallError, at};
use crate::layout::hud::{GAUGE, PARTS_KEY, SHOW};
use crate::locations::Location;
use crate::mem;

/// The heart gauge made to take Link's life and heart containers from the flags (the enter of the game's
/// `ExecuteStartRecoverOrAddHeartGauge`: the gauge's sync, then its holder's other member's). `Ok(false)` while the HUD
/// is not there (the title screen, a load). Main thread, the acquire phase: where the game runs its actions.
pub fn refresh(caller: &mut impl Caller) -> Result<bool, GameCallError> {
    let holder = mem::read_ptr(Location::saves_screenMgrRef.addr(), 0);
    let Some(directory) = holder.and_then(|h| mem::read_ptr(h, 0)) else { return Ok(false) };
    let parts = at(caller, Location::hud_find, &[directory, PARTS_KEY])?;
    if parts == 0 {
        return Ok(false);
    }
    let Some(gauge) = GAUGE.read_ptr(parts) else { return Ok(false) };
    at(caller, Location::hud_heartGaugeSync, &[gauge])?;
    if let Some(show) = SHOW.read_ptr(parts) {
        at(caller, Location::hud_heartGaugeShow, &[show])?;
    }
    Ok(true)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::call::OwnThread;

    #[test]
    fn nothing_is_called_where_the_build_has_no_hud() {
        host_sys::fake::reset();
        assert!(matches!(refresh(&mut OwnThread), Ok(false)), "no directory read: no HUD");
    }
}
