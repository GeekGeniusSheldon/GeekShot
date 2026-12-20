//! Native equipment, Quick Select and magic on the fake game's existing pouch and flags.

use super::{FlagKind, FlagValue, Location, World, hash, held, mem_text, read_u64};
use game_core::layout::{items as li, magic as lm};
use host_sys::{Ctx, call::CallResult, fake};

const ITEMS: &[(&str, i32, bool)] = &[
    ("Weapon_Range_Bow", 4, true),
    ("Item_Arrow_Fire", 46, true),
    ("Item_DinFire", 30, false),
    ("Item_NayruLove", 31, false),
];

const GEAR: &[(&str, usize, Option<bool>)] = &[
    ("Weapon_Sword_Kokiri", 0, Some(true)),
    ("Weapon_Sword_Master", 0, Some(false)),
    ("Weapon_Shield_Deku", 1, Some(true)),
    ("Weapon_Shield_Hylian", 1, None),
    ("Armor_Adult_Goron", 2, Some(false)),
    ("Armor_Adult_Zora", 2, Some(false)),
    ("Armor_Child_Mask_Keaton", 3, None),
];
const BOOTS: &[(&str, usize, Option<bool>)] =
    &[("Armor_Adult_HeavyBoot", 4, Some(false)), ("Armor_Adult_HoverBoot", 4, Some(false))];

// The native operation takes a name, even for headgear outside the equipment list's shared mask entry.
fn equipment_slot(name: &str) -> Option<usize> {
    if name == "Armor_GlassTruth" || name.starts_with("Armor_Child_Mask_") {
        return Some(3);
    }
    GEAR.iter().chain(BOOTS).find(|row| row.0 == name).map(|row| row.1)
}

const SLOTS: [&str; 5] = [
    "PlayerStatus.EquipWeapon",
    "PlayerStatus.EquipShield",
    "PlayerStatus.EquipArmor",
    "PlayerStatus.EquipHeadArmor",
    "PlayerStatus.EquipBoot",
];
// Separate from World::alloc, so these added fixtures leave existing actor addresses in place.
const BOOTS_BASE: u64 = 0x50_0000_0000;
const BOOTS_WORN: u64 = BOOTS_BASE + 0x100;
const WORN: &str = "PlayerStatus.IsActiveHeadArmor";
const MP: &str = "PlayerStatus.MP";
const CAPACITY: &str = "PlayerStatus.MPMax";

fn read_int(addr: u64) -> i32 {
    game_core::mem::read(addr, 0).unwrap_or_default()
}

fn write_actor_wrapper(wrapper: u64, name: &str) -> u64 {
    fake::write_u64(wrapper, wrapper + 8);
    fake::write(wrapper + 8, name.as_bytes());
    wrapper
}

fn owns(name: &str) -> bool {
    held(name) > 0 || name.strip_prefix("Armor_Child_Mask_").is_some_and(|mask| held(&format!("Item_Mask_{mask}")) > 0)
}

fn allowed(name: &str, child: bool) -> bool {
    if !owns(name) {
        return false;
    }
    if let Some((_, _, adult)) = ITEMS.iter().find(|(actor, _, _)| *actor == name) {
        return !*adult || !child;
    }
    GEAR.iter()
        .chain(BOOTS)
        .find(|(actor, _, _)| *actor == name)
        .is_some_and(|(_, _, age)| age.is_none_or(|expected| expected == child))
}

#[cfg(test)]
fn site(name: &str, context: &mut Ctx) -> i32 {
    game_sites::SiteId::by_name(name).map_or(0, |site| game_sites::chain::fake_hit(site, context))
}

impl World {
    fn native_function(&mut self, location: Location, run: impl Fn(&[u64]) -> u64 + 'static) -> u64 {
        let address = self.method(location);
        fake::add_function(address, move |args| CallResult { x0: run(args), ..Default::default() });
        address
    }

    fn native_flag(&mut self, name: &str, kind: FlagKind, seed: FlagValue) -> u64 {
        self.set_flag(name, &seed);
        let (entry, _) = self.entry(kind, hash(name.as_bytes())).expect("space for a fake native flag");
        let value = entry + kind.container().value;
        if kind == FlagKind::Text { read_u64(value) } else { value }
    }

    fn actor_wrapper(&mut self, name: &str) -> u64 {
        write_actor_wrapper(self.alloc(8 + 64), name)
    }

    fn shortcut_list(&mut self, names: &[&str], extra: &[u64]) -> (u64, Vec<u64>) {
        let len = names.len() + extra.len();
        let entries = self.alloc(len as u64 * 8);
        let header = self.alloc(li::SHORTCUT_GROUPS.offset() + 8);
        fake::write_u32(header + li::SHORTCUT_GROUP_COUNT.offset(), len as u32);
        fake::write_u64(header + li::SHORTCUT_GROUPS.offset(), entries);
        let list: Vec<_> = names.iter().map(|name| self.actor_wrapper(name)).chain(extra.iter().copied()).collect();
        for (i, &wrapper) in list.iter().enumerate() {
            fake::write_u64(entries + i as u64 * 8, wrapper);
        }
        (header, list)
    }

    /// Link wears `item` in the slot (`game.setEquipment`; `SLOTS`' order, the API's): its `PlayerStatus` flag names
    /// it (`""` none) and, for the accessory and the boots, `worn` says whether it is on (the mask's flag, the boots'
    /// wear word the game's wear getter reads). False for a slot that is not one.
    pub(crate) fn set_equipment(&mut self, slot: usize, item: &str, worn: bool) -> bool {
        let Some(flag) = SLOTS.get(slot) else { return false };
        self.set_flag(flag, &FlagValue::Text(item.to_owned()));
        let on = worn && !item.is_empty();
        match slot {
            3 => {
                self.set_flag(WORN, &FlagValue::Bool(on));
            }
            4 => fake::write(BOOTS_WORN, &[u8::from(on)]),
            _ => {}
        }
        true
    }

    pub(super) fn make_native_hud(&mut self, pouch: u64, state: u64, manager: u64) {
        self.make_shortcuts(state);
        self.make_equipment(pouch);
        self.make_magic(manager);
    }

    fn make_shortcuts(&mut self, state: u64) {
        fake::map(BOOTS_BASE, 0x1000);
        let boots: Vec<_> = BOOTS
            .iter()
            .enumerate()
            .map(|(i, (name, _, _))| write_actor_wrapper(BOOTS_BASE + i as u64 * 0x80, name))
            .collect();
        let (items, usable) = self.shortcut_list(&ITEMS.iter().map(|row| row.0).collect::<Vec<_>>(), &[]);
        let (gear, equipment) = self.shortcut_list(&GEAR.iter().map(|row| row.0).collect::<Vec<_>>(), &boots);
        self.native_function(Location::items_shortcutGroups, move |args| if args[1] == 0 { items } else { gear });
        self.native_function(Location::items_shortcutEntry, move |args| {
            fake::write_u32(args[3], 0);
            fake::write_u32(args[4], 0);
            let list = if args[1] == 0 { &usable } else { &equipment };
            list.get(args[2] as usize).copied().unwrap_or_default()
        });
        self.native_function(Location::items_shortcutName, |args| args[0]);
        self.native_function(Location::items_shortcutAllowed, |args| {
            u64::from(allowed(&mem_text(read_u64(args[1])), args[4] != 0))
        });
        self.native_function(Location::items_shortcutId, |args| {
            let name = mem_text(read_u64(args[1]));
            ITEMS.iter().find(|row| row.0 == name).map_or(-1, |row| row.1) as u64
        });
        let selected = self.alloc(8);
        fake::write_u32(selected, u32::MAX);
        fake::write_u32(selected + 4, u32::MAX);
        self.native_function(Location::items_shortcutCurrent, move |args| read_int(selected + 4 * args[1]) as u64);
        self.native_function(Location::items_shortcutSelect, move |args| {
            let [pouch, age, id, ..] = args else { return 0 };
            if *age > 1 || li::SHORTCUT_AGE.read(state).map(u64::from) != Some(*age) {
                return 0;
            }
            if *id as i32 != -1 && !ITEMS.iter().any(|row| row.1 == *id as i32 && allowed(row.0, *age != 0)) {
                return 0;
            }
            fake::write_u32(selected + 4 * age, *id as u32);
            let mut context = Ctx::zeroed();
            context.x[..3].copy_from_slice(&[*pouch, *age, *id]);
            if let Some(id) = game_sites::SiteId::by_name("items.nativeSelected")
                && let Some(callback) =
                    game_core::engine::callbacks().into_iter().find(|callback| callback.site == "items.nativeSelected")
            {
                callback.handler.run_for_test(id, &mut context);
            }
            1
        });
        // These are the callers the filter checks. Each fake call site has its own address.
        for location in [
            Location::items_shortcutWheelQuery,
            Location::items_shortcutWheelOpen,
            Location::items_shortcutWheelRefresh,
            Location::items_shortcutWheelSort,
        ] {
            self.function(location);
        }
    }

    fn make_equipment(&mut self, pouch: u64) {
        let names = SLOTS.map(|flag| self.native_flag(flag, FlagKind::Text, FlagValue::Text(String::new())));
        let worn = [self.native_flag(WORN, FlagKind::Bool, FlagValue::Bool(false)), BOOTS_WORN];
        let members = SLOTS.map(|name| hash(name.trim_start_matches("PlayerStatus.").as_bytes()));
        self.native_function(Location::items_readEquipment, move |args| {
            let Some(slot) = members.iter().position(|&member| u64::from(member) == args[3]) else { return 0 };
            if args[2] != pouch + li::POUCH_SAVE_CONTEXT.offset() {
                return 0;
            }
            fake::write_u64(args[1], names[slot]);
            1
        });
        self.native_function(Location::items_accessoryWorn, move |args| {
            let address = worn.get(args[1].wrapping_sub(9) as usize);
            u64::from(args[0] == pouch && address.is_some_and(|&addr| game_core::mem::read::<u8>(addr, 0) == Some(1)))
        });
        self.native_function(Location::items_equipByName, move |args| {
            let name = mem_text(read_u64(args[1]));
            if let Some(slot) = equipment_slot(&name) {
                let mut value = [0; 64];
                value[..name.len()].copy_from_slice(name.as_bytes());
                fake::write(names[slot], &value);
                if let Some(&addr) = worn.get(slot.wrapping_sub(3)) {
                    fake::write(addr, &[0]);
                }
            }
            0
        });
        self.native_function(Location::items_clearEquipment, move |args| {
            let name = mem_text(read_u64(args[1]));
            if let Some(slot) = equipment_slot(&name) {
                fake::write(names[slot], &[0; 64]);
                if let Some(&addr) = worn.get(slot.wrapping_sub(3)) {
                    fake::write(addr, &[0]);
                }
            }
            0
        });
        self.function(Location::items_equipmentChanged);
        self.native_function(Location::items_setAccessoryWorn, move |args| {
            let index = args[1].wrapping_sub(9) as usize;
            if let Some(&addr) = worn.get(index)
                && !mem_text(names[index + 3]).is_empty()
            {
                fake::write(addr, &[args[2] as u8]);
            }
            0
        });
        let live = self.alloc(8);
        fake::write_u64(pouch + li::LIVE_EQUIPMENT.offset(), live);
        self.native_function(Location::items_clearLiveEquipment, move |args| {
            u64::from(args[0] == live && args[1] == 1)
        });
    }

    fn make_magic(&mut self, manager: u64) {
        let current = self.native_flag(MP, FlagKind::Int, FlagValue::Int(0));
        let capacity = self.native_flag(CAPACITY, FlagKind::Int, FlagValue::Int(0));
        let data = manager + li::POUCH_SAVE_CONTEXT.offset();
        let mp = hash(b"MP");
        let max = hash(b"MPMax");
        self.native_function(Location::magic_readValue, move |args| {
            let src = if args[3] == u64::from(mp) {
                current
            } else if args[3] == u64::from(max) {
                capacity
            } else {
                return 0;
            };
            if args[2] != data {
                return 0;
            }
            fake::write_u32(args[1], read_int(src) as u32);
            1
        });
        let component = self.alloc(lm::DISPLAY_VALUE.offset() + 4);
        let vtable = self.method(Location::magic_componentVtable);
        let link = self.link;
        fake::write_u64(component + lm::COMPONENT_VTABLE.offset(), vtable);
        fake::write_u64(component + lm::COMPONENT_OWNER.offset(), link);
        self.native_function(Location::magic_component, move |args| if args[0] == link { component } else { 0 });
        self.native_function(Location::magic_refill, move |args| {
            if args[0] == component {
                fake::write_u32(component + lm::DISPLAY_VALUE.offset(), read_int(capacity) as u32);
            }
            0
        });
        self.native_function(Location::magic_writeValue, move |args| {
            let value = args[1] as i32;
            if args[2] != data || args[3] != u64::from(mp) || !(0..=read_int(capacity)).contains(&value) {
                return 0;
            }
            fake::write_u32(current, value as u32);
            fake::write_u32(component + lm::DISPLAY_VALUE.offset(), value as u32);
            1
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn accessory_uses_the_owned_lens_and_restores_the_worn_mask_at_both_ages() {
        use game_core::gear::{self, Slot::Accessory};
        let _one = super::super::super::ONE_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let mut world = World::new();
        world.set_map("test-field");
        world.set_link(true);
        world.set_mode(super::super::Mode::Play);
        let lens = "Armor_GlassTruth";
        assert!(world.set_flag("IsGet.Armor_GlassTruth", &FlagValue::Bool(true)));
        World::set_held("Item_Mask_Keaton", 1);
        for child in [true, false] {
            world.set_child(child);
            assert!(gear::apply(Accessory, Some("Armor_Child_Mask_Keaton")));
            assert!(gear::set_worn(Accessory, true));
            let mask = gear::assignment(Accessory).unwrap();
            World::set_held(lens, 0);
            assert_eq!(gear::eligible(Accessory, lens), Some(false));
            assert!(!gear::apply(Accessory, Some(lens)));
            assert_eq!(gear::assignment(Accessory).as_ref(), Some(&mask));
            World::set_held(lens, 1);
            assert_eq!(gear::eligible(Accessory, lens), Some(true));
            assert!(gear::apply(Accessory, Some(lens)));
            assert!(gear::set_worn(Accessory, true));
            assert_eq!(gear::wearing(Accessory), Some(Some(lens.to_owned())));
            assert!(gear::set_worn(Accessory, false));
            assert_eq!(gear::assignment(Accessory).unwrap().actor, lens);
            assert!(gear::apply(Accessory, None));
            assert!(gear::restore(&mask));
            assert_eq!(held("Item_Mask_Keaton"), 1);
            assert_eq!(held(lens), 1);
        }
    }

    #[test]
    fn accessory_distinguishes_unreadable_mask_unlocks_from_locked_masks() {
        use game_core::gear::{self, Slot::Accessory};
        let _one = super::super::super::ONE_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let mut world = World::new();
        world.set_map("test-field");
        world.set_link(true);
        world.set_mode(super::super::Mode::Play);
        let quest = "Step_SubEvent_MaskSalesman";
        let keaton = "Armor_Child_Mask_Keaton";
        let skull = "Armor_Child_Mask_Skull";

        assert_eq!(gear::eligible(Accessory, keaton), None);
        assert!(world.set_flag("IsGet.Armor_Child_Mask_Skull", &FlagValue::Bool(false)));
        assert_eq!(gear::eligible(Accessory, skull), None);
        assert!(world.set_flag("IsGet.Armor_Child_Mask_Skull", &FlagValue::Bool(true)));
        assert_eq!(gear::eligible(Accessory, skull), Some(true));
        assert!(gear::apply(Accessory, Some(skull)));

        assert!(world.set_flag(quest, &FlagValue::Enum(hash(b"Ready"))));
        assert_eq!(gear::eligible(Accessory, keaton), None);
        assert!(!gear::apply(Accessory, Some(keaton)));
        assert_eq!(gear::assignment(Accessory).unwrap().actor, skull);
        assert!(world.set_flag(quest, &FlagValue::Enum(hash(b"Step01_Hint"))));
        assert_eq!(gear::eligible(Accessory, keaton), Some(true));
        assert!(world.set_flag("IsGet.Armor_Child_Mask_Keaton", &FlagValue::Bool(false)));
        assert!(world.set_flag(quest, &FlagValue::Enum(hash(b"Ready"))));
        assert_eq!(gear::eligible(Accessory, keaton), Some(false));
        assert!(world.set_flag(quest, &FlagValue::Enum(hash(b"UnknownStep"))));
        assert_eq!(gear::eligible(Accessory, keaton), None);
    }

    #[test]
    fn mask_shop_steps_unlock_only_loans_already_taken_until_the_last_payment() {
        use game_core::gear::{self, Slot::Accessory};
        let _one = super::super::super::ONE_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let mut world = World::new();
        world.set_map("test-field");
        world.set_link(true);
        world.set_mode(super::super::Mode::Play);
        world.set_child(true);
        let masks = ["Keaton", "Skull", "Spooky", "Bunny", "Goron", "Zora", "Gerudo", "Truth"];
        let actors = masks.map(|mask| format!("Armor_Child_Mask_{mask}"));
        // Isolate the shop step. A carried mask or an acquisition flag would qualify on its own.
        for (mask, actor) in masks.iter().zip(&actors) {
            assert_eq!(held(actor), 0);
            assert_eq!(held(&format!("Item_Mask_{mask}")), 0);
            assert!(world.set_flag(&format!("IsGet.{actor}"), &FlagValue::Bool(false)));
        }
        let quest = "Step_SubEvent_MaskSalesman";
        for (step, unlocked) in [
            ("NotReady", 0),
            ("Ready", 0),
            ("UntilRentMaskOfKeaton", 0),
            ("Step01_Hint", 1),
            ("Step01", 1),
            ("Step02", 1),
            ("UntilRentMaskOfSkull", 1),
            ("Step03_Hint", 2),
            ("Step03", 2),
            ("Step04", 2),
            ("UntilRentMaskOfSpooky", 2),
            ("Step05_Hint", 3),
            ("Step05", 3),
            ("Step06", 3),
            ("UntilRentMaskOfBunny", 3),
            ("Step07_Hint", 4),
            ("Step07", 4),
            ("Step08", 4),
            ("Complete", 8),
        ] {
            assert!(world.set_flag(quest, &FlagValue::Enum(hash(step.as_bytes()))));
            for (index, actor) in actors.iter().enumerate() {
                assert_eq!(gear::eligible(Accessory, actor), Some(index < unlocked), "{step}: {actor}");
            }
        }
    }

    #[test]
    fn accessory_assignment_leaves_the_mask_loan_and_shop_progress_alone() {
        use game_core::gear::{self, Slot::Accessory};
        let _one = super::super::super::ONE_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let mut world = World::new();
        world.set_map("test-field");
        world.set_link(true);
        world.set_mode(super::super::Mode::Play);
        world.set_child(true);
        let quest = "Step_SubEvent_MaskSalesman";
        let keaton = "Armor_Child_Mask_Keaton";
        let skull = "Armor_Child_Mask_Skull";
        let truth = "Armor_Child_Mask_Truth";
        assert!(world.set_flag(quest, &FlagValue::Enum(hash(b"Ready"))));
        for mask in ["Keaton", "Spooky", "Truth"] {
            assert!(world.set_flag(&format!("IsGet.Armor_Child_Mask_{mask}"), &FlagValue::Bool(false)));
        }
        World::set_held(skull, 1);
        assert!(gear::apply(Accessory, Some(skull)));
        assert!(gear::set_worn(Accessory, true));
        let loan = gear::assignment(Accessory).unwrap();
        assert_eq!(gear::eligible(Accessory, keaton), Some(false));
        assert!(world.set_flag("IsGet.Armor_Child_Mask_Keaton", &FlagValue::Bool(true)));
        assert_eq!(gear::eligible(Accessory, keaton), Some(true));
        assert!(gear::apply(Accessory, Some(keaton)));
        assert!(gear::set_worn(Accessory, true));
        assert!(gear::restore(&loan));
        assert!(world.set_flag("IsGet.Armor_Child_Mask_Keaton", &FlagValue::Bool(false)));
        let step = FlagValue::Enum(hash(b"Step03_Hint"));
        assert!(world.set_flag(quest, &step));
        assert_eq!(gear::eligible(Accessory, "Armor_Child_Mask_Spooky"), Some(false));
        assert!(gear::apply(Accessory, Some(keaton)));
        assert_eq!(world.flag(quest), Some(step));
        assert_eq!(world.flag("IsGet.Armor_Child_Mask_Keaton"), Some(FlagValue::Bool(false)));
        assert!(world.set_flag(quest, &FlagValue::Enum(hash(b"Step08"))));
        assert!(!gear::apply(Accessory, Some(truth)), "the last payment is still outstanding");
        assert_eq!(gear::assignment(Accessory).unwrap().actor, keaton);
        let complete = FlagValue::Enum(hash(b"Complete"));
        assert!(world.set_flag(quest, &complete));
        for mask in ["Keaton", "Skull", "Spooky", "Bunny", "Goron", "Zora", "Gerudo", "Truth"] {
            let actor = format!("Armor_Child_Mask_{mask}");
            assert!(gear::apply(Accessory, Some(&actor)));
            assert!(gear::set_worn(Accessory, true));
            assert_eq!(held(&actor), i32::from(actor == skull));
            assert_eq!(held(&format!("Item_Mask_{mask}")), 0);
        }
        assert_eq!(world.flag(quest), Some(complete));
        assert_eq!(held(skull), 1);
        assert!(!gear::apply(Accessory, Some("Armor_Child_Mask_Unknown")));
        assert!(!gear::apply(Accessory, Some("Armor_GlassTruth")));
        assert!(gear::restore(&loan));
    }

    #[test]
    fn boots_keep_their_down_assignment_when_returning_to_normal() {
        use game_core::gear::{self, Slot};
        let _one = super::super::super::ONE_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let mut world = World::new();
        world.set_map("test-field");
        world.set_link(true);
        world.set_mode(super::super::Mode::Play);
        let boots = Slot::Boots;
        let iron = "Armor_Adult_HeavyBoot";
        let hover = "Armor_Adult_HoverBoot";
        world.set_child(false);
        assert_eq!(gear::is_worn(boots), Some(false));
        assert_eq!(gear::eligible(boots, iron), Some(false));
        World::set_held(iron, 1);
        World::set_held(hover, 1);
        world.set_child(true);
        assert_eq!(gear::eligible(boots, iron), Some(false));
        assert!(!gear::apply(boots, Some(iron)));
        world.set_child(false);
        assert!(gear::apply(boots, Some(iron)));
        assert!(gear::set_worn(boots, true));
        let wearing_iron = gear::assignment(boots).unwrap();
        assert_eq!(gear::is_worn(boots), Some(true));
        assert_eq!(gear::is_worn(Slot::Accessory), Some(false));
        assert!(gear::set_worn(boots, false));
        assert_eq!(gear::assignment(boots).unwrap().actor, iron);
        assert_eq!(gear::is_worn(boots), Some(false));
        assert!(gear::apply(boots, Some(hover)));
        assert!(gear::set_worn(boots, true));
        assert!(gear::restore(&wearing_iron));
        assert_eq!(gear::assignment(boots), Some(wearing_iron));
    }

    #[test]
    fn native_shortcut_undo_restores_a_registered_custom_item_and_preserves_a_later_native_pick() {
        use game_core::{equipment, quick_select};
        let _one = super::super::super::ONE_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let mut world = World::new();
        world.set_map("test-field");
        world.set_child(true);
        world.set_link(true);
        world.set_mode(super::super::Mode::Play);
        World::set_held("Item_DinFire", 1);
        World::set_held("Item_NayruLove", 1);
        World::set_held("Item_TestShortcut", 1);
        let owner = "test/custom-shortcut";
        assert!(equipment::register(owner, "Item_TestShortcut"));
        assert!(quick_select::select("Item_DinFire"));
        assert!(equipment::select_for_test(owner, Some("Item_TestShortcut")));
        let previous = quick_select::selection().unwrap();

        assert!(quick_select::select("Item_NayruLove"));
        assert!(!equipment::custom_selected());
        assert!(quick_select::restore(&previous));
        assert!(equipment::selected(owner, "Item_TestShortcut"));

        assert!(quick_select::select("Item_NayruLove"));
        equipment::drop_owner(owner);
        assert!(!quick_select::restore(&previous));
        assert_eq!(quick_select::selected("Item_NayruLove"), Some(true));
    }

    #[test]
    fn native_hud_sites_filter_only_the_wheel_and_override_only_full_acquired_magic() {
        let _one = super::super::super::ONE_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let mut world = World::new();
        let wanted = ["items.quickSelectFilter", "items.quickSelectGroupedFilter", "magic.fullHighlight"];
        for callback in game_core::engine::callbacks().into_iter().filter(|cb| wanted.contains(&cb.site)) {
            game_sites::chain::install_engine(game_sites::SiteId::by_name(callback.site).unwrap(), callback.handler);
        }

        let frame = world.alloc(16);
        let mut ctx = Ctx::zeroed();
        ctx.x[1] = world.actor_wrapper("Item_DinFire");
        ctx.x[29] = frame;
        ctx.x[0] = 1;
        assert!(game_core::quick_select::set_hidden("test/hud-one", "Item_DinFire", true));
        assert!(game_core::quick_select::set_hidden("test/hud-two", "Item_DinFire", true));
        assert_eq!(site("items.quickSelectFilter", &mut ctx), 0, "another list still sees the entry");
        assert_eq!(ctx.x[0], 1);
        fake::write_u64(frame + li::FRAME_RETURN_ADDRESS.offset(), Location::items_shortcutWheelOpen.addr() + 0x120);
        assert_eq!(site("items.quickSelectFilter", &mut ctx), 1);
        assert_eq!(ctx.x[0], 0);
        game_core::quick_select::drop_owner("test/hud-one");
        assert_eq!(site("items.quickSelectGroupedFilter", &mut ctx), 1, "the second owner still hides it");
        game_core::quick_select::drop_owner("test/hud-two");
        assert_eq!(site("items.quickSelectGroupedFilter", &mut ctx), 0, "last owner gone");

        let widget = world.alloc(lm::WIDGET_CAPACITY.offset() + 4);
        ctx.x[19] = widget;
        game_core::magic::highlight("test/hud-one", true);
        for (current, capacity, expected) in [(0, 0, 3), (120, 240, 3), (240, 240, 2)] {
            fake::write_u32(widget + lm::WIDGET_CURRENT.offset(), current);
            fake::write_u32(widget + lm::WIDGET_CAPACITY.offset(), capacity);
            ctx.x[23] = 3;
            assert_eq!(site("magic.fullHighlight", &mut ctx), 0);
            assert_eq!(ctx.x[23], expected);
        }
        game_core::magic::highlight("test/hud-one", false);
        ctx.x[23] = 3;
        assert_eq!(site("magic.fullHighlight", &mut ctx), 0);
        assert_eq!(ctx.x[23], 3, "the native highlight control is untouched after release");
    }
}
