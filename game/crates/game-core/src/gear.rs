//! Native equipment slots used by the Equipment page. Assignment and clearing use its own operations.

use crate::call::{self, Caller, OwnThread};
use crate::flags::{FlagKind, GameData, hash};
use crate::layout::items::{LIVE_EQUIPMENT, POUCH_SAVE_CONTEXT};
use crate::locations::Location;
use crate::{items, mem, quick_select, travel};

const EQUIPMENT_LIST: u64 = 1;
const MASK_CATEGORY: u64 = 9;
const BOOTS_CATEGORY: u64 = 10;
const ADULT: u64 = 0;
const LIVE_TUNIC_SLOT: u64 = 1;
const LENS: &str = "Armor_GlassTruth";
// The first four masks in loan order, then the masks available after the final payment.
const MASKS: [&str; 8] = [
    "Armor_Child_Mask_Keaton",
    "Armor_Child_Mask_Skull",
    "Armor_Child_Mask_Spooky",
    "Armor_Child_Mask_Bunny",
    "Armor_Child_Mask_Goron",
    "Armor_Child_Mask_Zora",
    "Armor_Child_Mask_Gerudo",
    "Armor_Child_Mask_Truth",
];

/// A native slot supported by the equipment operations.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Slot {
    /// The equipped sword.
    Weapon,
    /// The equipped shield.
    Shield,
    /// The equipped tunic.
    Tunic,
    /// The accessory assigned to D-pad Up.
    Accessory,
    /// The special boots assigned to D-pad Down.
    Boots,
}

impl Slot {
    /// Every slot, in the API's order (`EquipmentSlot`).
    pub const ALL: [Self; 5] = [Self::Weapon, Self::Shield, Self::Tunic, Self::Accessory, Self::Boots];

    /// The `PlayerStatus` flag that names what the slot holds.
    fn flag(self) -> &'static [u8] {
        match self {
            Self::Weapon => b"PlayerStatus.EquipWeapon",
            Self::Shield => b"PlayerStatus.EquipShield",
            Self::Tunic => b"PlayerStatus.EquipArmor",
            Self::Accessory => b"PlayerStatus.EquipHeadArmor",
            Self::Boots => b"PlayerStatus.EquipBoot",
        }
    }

    fn member(self) -> u32 {
        hash(match self {
            Self::Weapon => b"EquipWeapon",
            Self::Shield => b"EquipShield",
            Self::Tunic => b"EquipArmor",
            Self::Accessory => b"EquipHeadArmor",
            Self::Boots => b"EquipBoot",
        })
    }

    fn matches(self, name: &str) -> bool {
        match self {
            Self::Weapon => name.starts_with("Weapon_Sword_"),
            Self::Shield => name.starts_with("Weapon_Shield_"),
            Self::Tunic => matches!(name, "Armor_Adult_Goron" | "Armor_Adult_Zora"),
            Self::Accessory => name == LENS || MASKS.contains(&name),
            Self::Boots => matches!(name, "Armor_Adult_HeavyBoot" | "Armor_Adult_HoverBoot"),
        }
    }

    fn wear_category(self) -> Option<u64> {
        match self {
            Self::Accessory => Some(MASK_CATEGORY),
            Self::Boots => Some(BOOTS_CATEGORY),
            _ => None,
        }
    }
}

/// The confirmed assignment of a native equipment slot for the current age.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Assignment {
    /// The native age index.
    pub age: u64,
    /// The slot represented by this assignment.
    pub slot: Slot,
    /// The actor name, or empty for an unassigned slot or the default tunic.
    pub actor: String,
    /// Whether the assigned accessory or boots are worn. Other slots use false.
    pub worn: bool,
}

fn current_actor(context: quick_select::Context, slot: Slot) -> Option<String> {
    let mut caller = OwnThread;
    let manager = GameData::current()?;
    let record = mem::at(context.pouch, POUCH_SAVE_CONTEXT.offset(), 8)?;
    let output = caller.stack_pointer()?.checked_sub(16)? & !15;
    if !mem::write(output, 0, 0u64) {
        return None;
    }
    let args = [manager.addr(), output, record, u64::from(slot.member()), 0];
    if caller.call_at(Location::items_readEquipment.func()?, output, &args).ok()? & 1 == 0 {
        return None;
    }
    if mem::read::<u64>(output, 0)? == 0 {
        return Some(String::new());
    }
    let mut buffer = [0; 64];
    Some(quick_select::read_name(output, &mut buffer)?.to_owned())
}

fn worn(context: quick_select::Context, category: u64) -> Option<bool> {
    call::at(&mut OwnThread, Location::items_accessoryWorn, &[context.pouch, category]).ok().map(|value| value & 1 != 0)
}

/// Read the authoritative assignment. The PlayerStatus mirrors are updated by a later game frame.
pub fn assignment(slot: Slot) -> Option<Assignment> {
    let context = quick_select::context()?;
    let mut actor = current_actor(context, slot)?;
    if slot == Slot::Tunic && actor == "Armor_Adult_Normal" {
        actor.clear();
    }
    let worn = match slot.wear_category() {
        Some(category) if !actor.is_empty() => worn(context, category)?,
        _ => false,
    };
    Some(Assignment { age: context.age, slot, actor, worn })
}

/// Put a confirmed assignment back through the equipment and wear operations.
pub fn restore(assignment: &Assignment) -> bool {
    if !quick_select::context().is_some_and(|context| context.age == assignment.age) {
        return false;
    }
    let desired = (!assignment.actor.is_empty()).then_some(assignment.actor.as_str());
    apply(assignment.slot, desired)
        && (assignment.slot.wear_category().is_none()
            || desired.is_none()
            || set_worn(assignment.slot, assignment.worn))
        && self::assignment(assignment.slot).as_ref() == Some(assignment)
}

/// Whether this build has the native change and clear routines.
pub fn available() -> bool {
    quick_select::selection_available()
        && [
            Location::items_readEquipment,
            Location::items_accessoryWorn,
            Location::items_equipByName,
            Location::items_clearEquipment,
            Location::items_equipmentChanged,
        ]
        .into_iter()
        .all(|location| location.func().is_some())
}

/// Whether this build has the native shortcut wear operation.
pub fn wear_available() -> bool {
    available() && Location::items_setAccessoryWorn.func().is_some()
}

// Up holds an actor name separately from the shop's single loan. Only change that assignment.
// Each hint follows taking the loan. Selling it and paying the shop keep the earlier masks available,
// but waiting to borrow the next one does not unlock it.
fn unlocked_mask(actor: &str) -> Option<bool> {
    let data = GameData::current()?;
    let acquired = data.bool(hash(format!("IsGet.{actor}").as_bytes()));
    if acquired == Some(true) {
        return Some(true);
    }
    let step = data.number(FlagKind::Enum, hash(b"Step_SubEvent_MaskSalesman"))?;
    let at = |name: &str| step == i64::from(hash(name.as_bytes()));
    let count = if at("Complete") {
        MASKS.len()
    } else if at("Step07_Hint") || at("Step07") || at("Step08") {
        4
    } else if at("Step05_Hint") || at("Step05") || at("Step06") || at("UntilRentMaskOfBunny") {
        3
    } else if at("Step03_Hint") || at("Step03") || at("Step04") || at("UntilRentMaskOfSpooky") {
        2
    } else if at("Step01_Hint") || at("Step01") || at("Step02") || at("UntilRentMaskOfSkull") {
        1
    } else if at("NotReady") || at("Ready") || at("UntilRentMaskOfKeaton") {
        0
    } else {
        return None;
    };
    // Either source can prove an unlock. Both must rule it out to report a locked mask.
    Some(MASKS[..count].contains(&actor) || acquired?)
}

/// Whether the actor can be assigned now, including unlocked masks outside the current loan.
pub fn eligible(slot: Slot, actor: &str) -> Option<bool> {
    let context = quick_select::context()?;
    if !slot.matches(actor) {
        return Some(false);
    }
    if slot == Slot::Boots {
        return Some(context.age == ADULT && items::held(actor)? > 0);
    }
    if slot == Slot::Accessory {
        let carried = items::held(actor)? > 0;
        if carried || actor == LENS {
            return Some(carried);
        }
        return Some(items::held(&travel::mask_alias(actor)?)? > 0 || unlocked_mask(actor)?);
    }
    Some(quick_select::eligible_name(context, actor, EQUIPMENT_LIST)?.is_some())
}

fn name_frame(caller: &mut OwnThread, name: &str) -> Option<u64> {
    if name.len() >= 64 {
        return None;
    }
    let frame = caller.stack_pointer()?.checked_sub(80)? & !15;
    let mut text = [0; 80];
    text[..8].copy_from_slice(&(frame + 12).to_le_bytes());
    text[8..12].copy_from_slice(&64u32.to_le_bytes());
    text[12..12 + name.len()].copy_from_slice(name.as_bytes());
    mem::write_bytes(frame, 0, &text).then_some(frame)
}

fn apply_inner(slot: Slot, desired: Option<&str>) -> Option<()> {
    let context = quick_select::context()?;
    let current = current_actor(context, slot)?;
    let clear_live_tunic = desired.is_none() && matches!(slot, Slot::Tunic) && context.age == ADULT;
    let name = match desired {
        Some(name) if eligible(slot, name) == Some(true) => name,
        Some(_) => return None,
        None if clear_live_tunic && matches!(current.as_str(), "" | "Armor_Adult_Normal") => "",
        None if current.is_empty() => return Some(()),
        None if slot.matches(&current) => current.as_str(),
        None => return None,
    };
    if desired == Some(current.as_str()) {
        return Some(());
    }
    if quick_select::context()? != context {
        return None;
    }
    let mut caller = OwnThread;
    if desired.is_some() {
        let frame = name_frame(&mut caller, name)?;
        caller.call_at(Location::items_equipByName.func()?, frame, &[context.pouch, frame, 3, 0, 0]).ok()?;
        caller.call_at(Location::items_equipmentChanged.func()?, frame, &[context.pouch, frame, 1, 0, 0]).ok()?;
        return Some(());
    }

    let live_tunic = if clear_live_tunic {
        Some((Location::items_clearLiveEquipment.func()?, LIVE_EQUIPMENT.read_ptr(context.pouch)?))
    } else {
        None
    };
    if !name.is_empty() {
        let frame = name_frame(&mut caller, name)?;
        caller.call_at(Location::items_clearEquipment.func()?, frame, &[context.pouch, frame, 0, 0, 0]).ok()?;
    }
    if let Some((clear_live, equipment)) = live_tunic {
        // Selecting Armor_Adult_Normal in the game clears the adult tunic's live slot.
        let cleared = caller.call(clear_live, &[equipment, LIVE_TUNIC_SLOT, 0]).ok()?;
        if cleared & 1 == 0 {
            return None;
        }
    }
    Some(())
}

/// Apply an eligible native assignment or clear the selected slot.
pub fn apply(slot: Slot, desired: Option<&str>) -> bool {
    let accepted = apply_inner(slot, desired).is_some();
    quick_select::invalidate_candidates();
    accepted && assignment(slot).is_some_and(|value| value.actor == desired.unwrap_or_default())
}

/// What Link wears in `slot` now, as the game's `PlayerStatus` flags show it (a frame or so after a change): the sword,
/// shield and tunic equipped (the default tunic, `""` or `Armor_Adult_Normal`, is none); the mask or the boots assigned
/// while worn (the mask's wear `PlayerStatus.IsActiveHeadArmor`, the boots' the game's own wear getter, as
/// [`is_worn`] reads it). `Some(None)` for nothing worn there; `None` when it cannot be read now (no flags, no pouch).
pub fn wearing(slot: Slot) -> Option<Option<String>> {
    let manager = GameData::current()?;
    let name = manager.text(hash(slot.flag()))?;
    if name.is_empty() || (slot == Slot::Tunic && name == "Armor_Adult_Normal") {
        return Some(None);
    }
    let on = match slot {
        Slot::Accessory => manager.bool(hash(b"PlayerStatus.IsActiveHeadArmor"))?,
        Slot::Boots => worn(quick_select::context()?, BOOTS_CATEGORY)?,
        Slot::Weapon | Slot::Shield | Slot::Tunic => true,
    };
    Some(on.then_some(name))
}

/// Whether the native shortcut's assignment is currently worn.
pub fn is_worn(slot: Slot) -> Option<bool> {
    slot.wear_category()?;
    Some(assignment(slot)?.worn)
}

fn set_worn_inner(slot: Slot, desired: bool) -> Option<()> {
    let category = slot.wear_category()?;
    let context = quick_select::context()?;
    let actor = current_actor(context, slot)?;
    if !slot.matches(&actor) {
        return None;
    }
    if worn(context, category)? == desired {
        return Some(());
    }
    if (desired && eligible(slot, &actor) != Some(true)) || quick_select::context()? != context {
        return None;
    }
    let mut caller = OwnThread;
    let frame = name_frame(&mut caller, &actor)?;
    let enabled = u64::from(desired);
    caller.call_at(Location::items_setAccessoryWorn.func()?, frame, &[context.pouch, category, enabled]).ok()?;
    caller.call_at(Location::items_equipmentChanged.func()?, frame, &[context.pouch, frame, enabled]).ok()?;
    Some(())
}

/// Set the shortcut's worn state while preserving its assignment.
pub fn set_worn(slot: Slot, worn: bool) -> bool {
    set_worn_inner(slot, worn).is_some()
        && assignment(slot).is_some_and(|value| !value.actor.is_empty() && value.worn == worn)
}
