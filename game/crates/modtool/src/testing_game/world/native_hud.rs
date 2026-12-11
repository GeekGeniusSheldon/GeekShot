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

const SLOTS: [&str; 4] =
    ["PlayerStatus.EquipWeapon", "PlayerStatus.EquipShield", "PlayerStatus.EquipArmor", "PlayerStatus.EquipHeadArmor"];
const WORN: &str = "PlayerStatus.IsActiveHeadArmor";
const MP: &str = "PlayerStatus.MP";
const CAPACITY: &str = "PlayerStatus.MPMax";

fn read_int(addr: u64) -> i32 {
    game_core::mem::read(addr, 0).unwrap_or_default()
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
        let wrapper = self.alloc(8 + 64);
        fake::write_u64(wrapper, wrapper + 8);
        fake::write(wrapper + 8, name.as_bytes());
        wrapper
    }

    fn shortcut_list(&mut self, names: &[&str]) -> (u64, Vec<u64>) {
        let entries = self.alloc(names.len() as u64 * 8);
        let header = self.alloc(li::SHORTCUT_GROUPS.offset() + 8);
        fake::write_u32(header + li::SHORTCUT_GROUP_COUNT.offset(), names.len() as u32);
        fake::write_u64(header + li::SHORTCUT_GROUPS.offset(), entries);
        let list = names
            .iter()
            .enumerate()
            .map(|(i, name)| {
                let wrapper = self.actor_wrapper(name);
                fake::write_u64(entries + i as u64 * 8, wrapper);
                wrapper
            })
            .collect();
        (header, list)
    }

    pub(super) fn make_native_hud(&mut self, pouch: u64, state: u64, manager: u64) {
        self.make_shortcuts(state);
        self.make_equipment(pouch);
        self.make_magic(manager);
    }

    fn make_shortcuts(&mut self, state: u64) {
        let (items, usable) = self.shortcut_list(&ITEMS.iter().map(|row| row.0).collect::<Vec<_>>());
        let (gear, equipment) = self.shortcut_list(&GEAR.iter().map(|row| row.0).collect::<Vec<_>>());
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
        let worn = self.native_flag(WORN, FlagKind::Bool, FlagValue::Bool(false));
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
            u64::from(args[0] == pouch && args[1] == 9 && game_core::mem::read::<u8>(worn, 0) == Some(1))
        });
        self.native_function(Location::items_equipByName, move |args| {
            let name = mem_text(read_u64(args[1]));
            if let Some((_, slot, _)) = GEAR.iter().find(|row| row.0 == name) {
                let mut value = [0; 64];
                value[..name.len()].copy_from_slice(name.as_bytes());
                fake::write(names[*slot], &value);
                if *slot == 3 {
                    fake::write(worn, &[0]);
                }
            }
            0
        });
        self.native_function(Location::items_clearEquipment, move |args| {
            let name = mem_text(read_u64(args[1]));
            if let Some((_, slot, _)) = GEAR.iter().find(|row| row.0 == name) {
                fake::write(names[*slot], &[0; 64]);
                if *slot == 3 {
                    fake::write(worn, &[0]);
                }
            }
            0
        });
        self.function(Location::items_equipmentChanged);
        self.native_function(Location::items_setAccessoryWorn, move |args| {
            if args[1] == 9 && !mem_text(names[3]).is_empty() {
                fake::write(worn, &[args[2] as u8]);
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
