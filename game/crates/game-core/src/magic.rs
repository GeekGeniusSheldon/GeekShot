//! Link's native magic meter, refill and full-meter presentation.

use std::collections::BTreeSet;
use std::sync::{LazyLock, Mutex, MutexGuard};

use game_sites::SiteCx;

use crate::call::{self, Caller, OwnThread};
use crate::flags::GameData;
use crate::layout::{items as items_layout, magic as layout};
use crate::locations::Location;
use crate::{items, mem, player};

// The native pouch getter keys its subrecord by the member names. The global flag uses PlayerStatus.MP.
const MAX_MAGIC: u32 = 0x39e8_a20d; // MPMax
const CURRENT_MAGIC: u32 = 0xcbca_2f4d; // MP
const HIGHLIGHT_SITE: &str = "magic.fullHighlight";

/// A checked snapshot of the native meter, in the game's own units.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Meter {
    /// Magic currently usable.
    pub current: i32,
    /// Capacity; zero before the meter is acquired.
    pub capacity: i32,
}

impl Meter {
    fn checked(current: i32, capacity: i32) -> Option<Self> {
        (0 <= current && current <= capacity && capacity <= 480).then_some(Self { current, capacity })
    }

    fn full(self) -> bool {
        self.capacity > 0 && self.current == self.capacity
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
struct Context {
    mgr: GameData,
    data: u64,
    actor: u64,
}

impl Context {
    fn active() -> Option<Self> {
        if !items::native_play() {
            return None;
        }
        let manager = mem::read_ptr(Location::items_pouchManager.addr(), 0)?;
        Some(Self {
            mgr: GameData::current()?,
            data: mem::at(manager, items_layout::POUCH_SAVE_CONTEXT.offset(), 8)?,
            actor: player::actor()?,
        })
    }

    fn value(self, caller: &mut OwnThread, hash: u32) -> Option<i32> {
        let getter = Location::magic_readValue.func()?;
        let output = caller.stack_pointer()?.checked_sub(16)? & !15;
        let result = caller.call_at(getter, output, &[self.mgr.addr(), output, self.data, u64::from(hash), 0]).ok()?;
        (result & 1 != 0).then(|| mem::read(output, 0)).flatten()
    }

    fn meter(self, caller: &mut OwnThread) -> Option<Meter> {
        Meter::checked(self.value(caller, CURRENT_MAGIC)?, self.value(caller, MAX_MAGIC)?)
    }

    fn set_current(self, caller: &mut OwnThread, value: i32) -> Option<()> {
        let args = [self.mgr.addr(), value as u64, self.data, u64::from(CURRENT_MAGIC), 0];
        call::at(caller, Location::magic_writeValue, &args).ok()?;
        (self.value(caller, CURRENT_MAGIC)? == value).then_some(())
    }
}

/// Whether this build has the native meter's getter.
pub fn read_available() -> bool {
    Location::magic_readValue.func().is_some()
}

/// Whether this build has the meter and its native refill paths.
pub fn refill_available() -> bool {
    read_available()
        && Location::magic_componentVtable.addr() != 0
        && [Location::magic_component, Location::magic_refill, Location::magic_writeValue]
            .into_iter()
            .all(|location| location.func().is_some())
}

/// Read the live in-play meter through the game's own getter.
pub fn read() -> Option<Meter> {
    Context::active()?.meter(&mut OwnThread)
}

fn refill_inside() -> Option<()> {
    let active = Context::active()?;
    let mut caller = OwnThread;
    let meter = active.meter(&mut caller)?;
    if meter.capacity == 0 {
        return None;
    }
    let component = call::at(&mut caller, Location::magic_component, &[active.actor]).ok()?;
    if layout::COMPONENT_VTABLE.read(component)? != Location::magic_componentVtable.addr()
        || layout::COMPONENT_OWNER.read(component)? != active.actor
        || layout::REFILL_GUARD.read(component)? > 0
        || Context::active()? != active
    {
        return None;
    }
    let display = layout::DISPLAY_VALUE.read(component)?;
    if !(0..=meter.capacity).contains(&display) {
        return None;
    }
    if display < meter.capacity {
        call::at(&mut caller, Location::magic_refill, &[component]).ok()?;
    }
    if !meter.full() {
        active.set_current(&mut caller, meter.capacity)?;
    }
    Some(())
}

/// Refill an acquired meter during gameplay, including its native animation.
pub fn refill() -> bool {
    refill_inside().is_some()
}

/// Restore a prior amount through the same authoritative setter as a native refill.
pub fn restore(meter: Meter) -> bool {
    let Some(context) = Context::active() else { return false };
    let mut caller = OwnThread;
    let Some(now) = context.meter(&mut caller) else { return false };
    now.capacity == meter.capacity
        && Context::active() == Some(context)
        && context.set_current(&mut caller, meter.current).is_some()
}

static HIGHLIGHT: LazyLock<Mutex<BTreeSet<String>>> = LazyLock::new(Default::default);

fn highlight_owners() -> MutexGuard<'static, BTreeSet<String>> {
    HIGHLIGHT.lock().unwrap_or_else(|error| error.into_inner())
}

/// Whether the native full-meter visual site is in this build.
pub fn highlight_available() -> bool {
    game_sites::placed(HIGHLIGHT_SITE)
}

/// Hold or release this mod's full-meter visual request.
pub fn highlight(owner: &str, enabled: bool) {
    let mut owners = highlight_owners();
    if enabled {
        owners.insert(owner.to_owned());
    } else {
        owners.remove(owner);
    }
}

pub(crate) fn full_highlight(site: &mut SiteCx<'_, '_>) -> i32 {
    let g = site.guest();
    let widget = g.x(19);
    if !highlight_owners().is_empty()
        && layout::WIDGET_CURRENT
            .read(widget)
            .zip(layout::WIDGET_CAPACITY.read(widget))
            .and_then(|(current, capacity)| Meter::checked(current, capacity))
            .is_some_and(Meter::full)
    {
        g.set_x(23, g.x(23) & !1);
    }
    0
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_a_valid_acquired_full_meter_gets_the_override() {
        assert!(!Meter::checked(0, 0).unwrap().full());
        assert!(!Meter::checked(80, 240).unwrap().full());
        assert!(Meter::checked(480, 480).unwrap().full());
        assert!(Meter::checked(1, 0).is_none());
        assert!(Meter::checked(-1, 240).is_none());
    }
}
