//! The Debug tab's tools that act: Mark position, Return to mark, Time of day, Teleport, Switch age and the inventory's
//! rows. Each is one of the mod's settings (`mod.toml`), drawn by the menu as any mod's rows: a button acts when pressed
//! ([`action_of`]), and a choice it picks from says on what (the hour, the place).
//!
//! **The inventory** is a row a thing ([`InventoryRow`], keys `inv_*`), on a page a category: a toggle for a thing Link
//! has or not, a slider for a count, a choice for a thing that comes in tiers (None, Quiver, Big Quiver, Biggest
//! Quiver). The mod keeps each row at what the game says Link holds, and a player's change makes the game's edits
//! ([`InventoryRow::actions`]).
//!
//! **Its data** is the mod's own `debug.json`: `rows`, each inventory row's pouch names (a tiered row's lowest first);
//! `items`, every pouch name by section with its label and its kind (`have`: Link has it or not; `amount`: a count), in
//! the order of `game_core::travel::INVENTORY_ITEMS`, as an edit names an item by its place; and the teleport list's
//! sections over `game_core::travel::DESTINATIONS`, which `mod.toml`'s headings repeat (the tests check all agree).

use std::sync::OnceLock;

use game_core::debug::{
    AGE_ACTION, HOUR_ACTION, INVENTORY_ACTION, INVENTORY_RELOCK, INVENTORY_UNLOCK, TELEPORT_ACTION,
};
use game_core::travel::Inventory;

/// Mark position's key.
pub const MARK_POSITION: &str = "mark_position";
/// Return to mark's key.
pub const RETURN_TO_MARK: &str = "return_to_mark";
/// The hour's key: the choice Time of day picks from, kept at the world clock's hour.
pub const CLOCK_HOUR: &str = "clock_hour";
/// Time of day's key: the button that sets the clock to the hour picked.
pub const SET_TIME: &str = "set_time";
/// Teleport to's key.
pub const TELEPORT_TO: &str = "teleport_to";
/// Teleport's key.
pub const TELEPORT: &str = "teleport";
/// Switch age's key.
pub const SWITCH_AGE: &str = "switch_age";
/// Every inventory row's key starts so.
pub const INVENTORY_PREFIX: &str = "inv_";
/// The Rupees row's key.
pub const RUPEES: &str = "inv_rupees";

/// Every key of this module's rows but the inventory's.
pub const KEYS: [&str; 7] = [MARK_POSITION, RETURN_TO_MARK, CLOCK_HOUR, SET_TIME, TELEPORT_TO, TELEPORT, SWITCH_AGE];

/// The most of an item a count's row sets, but the rupees' ([`RUPEE_MOST`]).
pub const AMOUNT_MOST: i32 = 999;
/// The most rupees the Inventory's rupee row sets: the Giant's Wallet's 1000, this release's biggest wallet (#3475).
pub const RUPEE_MOST: i32 = 1000;

/// The action a button's press makes, given the choices beside it (`choice(key)`: a choice's index now), `None` for a
/// key that is no button of this module's.
#[must_use]
pub fn action_of(key: &str, mut choice: impl FnMut(&str) -> i64) -> Option<i32> {
    fn index(v: i64, len: usize) -> i32 {
        let most = i64::try_from(len.saturating_sub(1)).unwrap_or(0);
        i32::try_from(v.clamp(0, most)).unwrap_or(0)
    }
    Some(match key {
        MARK_POSITION => 2,
        RETURN_TO_MARK => 3,
        SET_TIME => HOUR_ACTION + index(choice(CLOCK_HOUR), 24),
        // (the menu's choice in its own order, the action by the destination's number: numbers never move)
        TELEPORT => {
            let i = index(choice(TELEPORT_TO), game_core::travel::MENU_ORDER.len());
            TELEPORT_ACTION + i32::try_from(game_core::travel::menu_destination(i as usize).unwrap_or(0)).unwrap_or(0)
        }
        SWITCH_AGE => AGE_ACTION,
        _ => return None,
    })
}

/// The actions that set item `item` (an index of [`game_core::travel::INVENTORY_ITEMS`]) from `have` to `want`, at most
/// `most` (the wallet cap for rupees, up to [`RUPEE_MOST`], or [`AMOUNT_MOST`] for other counts): one unlock or
/// relock for an item Link has or not (each the one wanted, so that an earlier edit that gave or took it meanwhile is
/// not undone), else steps of at most 63 (the game side's `op - 64`). Empty when nothing changes.
#[must_use]
pub fn inventory_actions(item: usize, amount: bool, have: i32, want: i32, most: i32) -> Vec<i32> {
    let Ok(base) = i32::try_from(item).map(|i| INVENTORY_ACTION + i * 256) else { return Vec::new() };
    if !amount {
        return if (have > 0) == (want > 0) {
            Vec::new()
        } else {
            let op = if want > 0 { INVENTORY_UNLOCK } else { INVENTORY_RELOCK };
            vec![base + i32::try_from(op).unwrap_or(0)]
        };
    }
    let mut out = Vec::new();
    let mut delta = want.clamp(0, most) - have.max(0);
    while delta != 0 {
        let d = delta.clamp(-63, 63);
        out.push(base + 64 + d);
        delta -= d;
    }
    out
}

/// An inventory item of `debug.json`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Item {
    /// Its section's name.
    pub section: String,
    /// Its label in the menu.
    pub label: String,
    /// Its pouch name.
    pub pouch: String,
    /// A count, not a thing Link has or not.
    pub amount: bool,
}

/// A teleport section of `debug.json`: its name and its first destination.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TeleportSection {
    /// Its name.
    pub name: String,
    /// Its first place in [`game_core::travel::DESTINATIONS`].
    pub first: usize,
}

/// An inventory row: its setting's key and the items it stands for, as places in [`DebugData::items`]. One item is a
/// thing Link has or not, or a count (its [`Item::amount`]); more are its tiers, lowest first.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct InventoryRow {
    /// Its setting's key.
    pub key: String,
    /// Its items.
    pub items: Vec<usize>,
}

impl InventoryRow {
    /// The row's value for what Link holds (`counts`, a count an item, `None` not known): 1 or 0 for a thing he has or
    /// not, the count (at most `most`), or the highest tier he holds (0 none). `None` while none of its items is known.
    #[must_use]
    pub fn value(&self, data: &DebugData, counts: &[Option<i32>], most: i64) -> Option<i64> {
        let held = |i: usize| counts.get(i).copied().flatten();
        if self.items.iter().all(|&i| held(i).is_none()) {
            return None;
        }
        Some(match self.items.as_slice() {
            &[one] if data.items.get(one).is_some_and(|it| it.amount) => {
                i64::from(held(one).unwrap_or(0)).clamp(0, most.max(0))
            }
            &[one] => i64::from(held(one).unwrap_or(0) > 0),
            tiers => {
                let top = tiers.iter().rposition(|&i| held(i).unwrap_or(0) > 0);
                top.and_then(|t| i64::try_from(t + 1).ok()).unwrap_or(0)
            }
        })
    }

    /// The game's edits that make the row's value `want`, in the order they are made. A tiered row takes away every tier
    /// above the one wanted (every tier for none) and gives the wanted one when Link has it not; the tiers below stay as
    /// they are.
    #[must_use]
    pub fn actions(&self, data: &DebugData, inventory: &Inventory, want: i64) -> Vec<i32> {
        let held = |i: usize| inventory.counts.get(i).copied().flatten();
        if self.key == RUPEES {
            let &[one] = self.items.as_slice() else { return Vec::new() };
            let Some((have, cap)) = held(one).zip(inventory.rupee_cap.filter(|&cap| cap > 0)) else {
                return Vec::new();
            };
            let most = cap.min(RUPEE_MOST);
            let want = i32::try_from(want.clamp(0, i64::from(most))).unwrap_or(0);
            let mut out = Vec::new();
            if have > cap {
                // The live clamp brings an overfull balance to the cap on the first decrement.
                out.extend(inventory_actions(one, true, cap + 1, cap, cap));
            }
            out.extend(inventory_actions(one, true, have.min(cap), want, most));
            return out;
        }
        let most = AMOUNT_MOST;
        let want = i32::try_from(want.clamp(0, i64::from(most))).unwrap_or(0);
        match self.items.as_slice() {
            &[one] => {
                let amount = data.items.get(one).is_some_and(|it| it.amount);
                held(one).map_or_else(Vec::new, |have| inventory_actions(one, amount, have, want, most))
            }
            tiers => {
                let want = usize::try_from(want).unwrap_or(0).min(tiers.len());
                let mut out = Vec::new();
                for &i in tiers.iter().skip(want).rev() {
                    if held(i).unwrap_or(0) > 0 {
                        out.extend(inventory_actions(i, false, 1, 0, most));
                    }
                }
                if let Some(&i) = want.checked_sub(1).and_then(|w| tiers.get(w))
                    && held(i) == Some(0)
                {
                    out.extend(inventory_actions(i, false, 0, 1, most));
                }
                out
            }
        }
    }
}

/// `debug.json`, read.
#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct DebugData {
    /// Every item, in order.
    pub items: Vec<Item>,
    /// The inventory's rows.
    pub rows: Vec<InventoryRow>,
    /// The teleport list's sections.
    pub teleport_sections: Vec<TeleportSection>,
}

/// `debug.json` as the mod's folder holds it.
pub const DEBUG_JSON: &str = include_str!("../debug.json");

/// Reads `debug.json`'s text: `None` when it is not the file's shape.
#[must_use]
pub fn parse(text: &str) -> Option<DebugData> {
    let v: serde_json::Value = serde_json::from_str(text).ok()?;
    let mut data = DebugData::default();
    for s in v.get("items")?.as_array()? {
        let section = s.get("section")?.as_str()?;
        for i in s.get("items")?.as_array()? {
            let [label, pouch, kind] = i.as_array()?.as_slice() else { return None };
            let kind = kind.as_str()?;
            if kind != "have" && kind != "amount" {
                return None;
            }
            data.items.push(Item {
                section: section.to_owned(),
                label: label.as_str()?.to_owned(),
                pouch: pouch.as_str()?.to_owned(),
                amount: kind == "amount",
            });
        }
    }
    for (key, pouches) in v.get("rows")?.as_object()? {
        let items = pouches
            .as_array()?
            .iter()
            .map(|p| p.as_str().and_then(|p| data.items.iter().position(|i| i.pouch == p)))
            .collect::<Option<Vec<usize>>>()?;
        if items.is_empty() {
            return None;
        }
        data.rows.push(InventoryRow { key: key.clone(), items });
    }
    for s in v.get("teleportSections")?.as_array()? {
        data.teleport_sections.push(TeleportSection {
            name: s.get("name")?.as_str()?.to_owned(),
            first: usize::try_from(s.get("first")?.as_u64()?).ok()?,
        });
    }
    Some(data)
}

/// The mod's `debug.json`, read once (empty when it could not be: the build's tests read it).
pub fn data() -> &'static DebugData {
    static DATA: OnceLock<DebugData> = OnceLock::new();
    DATA.get_or_init(|| parse(DEBUG_JSON).unwrap_or_default())
}

#[cfg(test)]
mod tests {
    use super::*;
    use api::settings::SettingKind;

    fn kind(key: &str) -> SettingKind {
        let m = crate::manifest();
        m.settings.iter().find(|d| d.key == key).map(|d| d.kind.clone()).unwrap_or_else(|| panic!("{key} is declared"))
    }

    fn choices(key: &str) -> Vec<String> {
        let SettingKind::Choice { choices, .. } = kind(key) else { panic!("{key} is a choice") };
        choices.iter().map(|c| (*c).to_owned()).collect()
    }

    fn row<'a>(d: &'a DebugData, key: &str) -> &'a InventoryRow {
        d.rows.iter().find(|r| r.key == key).unwrap_or_else(|| panic!("{key} is a row"))
    }

    #[test]
    fn the_data_is_the_games_lists_in_order() {
        let d = parse(DEBUG_JSON).expect("debug.json reads");
        let pouches: Vec<&str> = d.items.iter().map(|i| i.pouch.as_str()).collect();
        assert_eq!(pouches, game_core::travel::INVENTORY_ITEMS, "an edit names an item by its place");
        let places: Vec<String> =
            game_core::travel::MENU_ORDER.iter().map(|&i| game_core::travel::DESTINATIONS[i].name.to_owned()).collect();
        assert_eq!(choices(TELEPORT_TO), places, "the teleport list is the destinations in the menu's order");
        assert!(d.teleport_sections.iter().all(|s| s.first < places.len()));
        let m = crate::manifest();
        let headings = m.settings.iter().find(|s| s.key == TELEPORT_TO).map(|s| s.native.headings.clone());
        let want: Vec<(String, i64)> =
            d.teleport_sections.iter().map(|s| (s.name.clone(), i64::try_from(s.first).unwrap_or(-1))).collect();
        assert_eq!(headings, Some(want), "Teleport's page is headed as debug.json's sections");
        let mut seen = std::collections::BTreeSet::new();
        assert!(d.items.iter().all(|i| seen.insert(i.label.clone())), "no two items share a label");
    }

    #[test]
    fn every_item_has_one_row_of_its_kind() {
        let d = parse(DEBUG_JSON).expect("debug.json reads");
        let mut used: Vec<usize> = d.rows.iter().flat_map(|r| r.items.iter().copied()).collect();
        used.sort_unstable();
        assert_eq!(used, (0..d.items.len()).collect::<Vec<_>>(), "each item in one row");
        let declared: std::collections::BTreeSet<String> = crate::manifest()
            .settings
            .iter()
            .filter(|s| s.key.starts_with(INVENTORY_PREFIX))
            .map(|s| s.key.to_string())
            .collect();
        let rows: std::collections::BTreeSet<String> = d.rows.iter().map(|r| r.key.clone()).collect();
        assert_eq!(declared, rows, "a setting a row");
        for r in &d.rows {
            let labels: Vec<&str> = r.items.iter().map(|&i| d.items[i].label.as_str()).collect();
            match kind(&r.key) {
                SettingKind::Toggle => assert!(r.items.len() == 1 && !d.items[r.items[0]].amount, "{}", r.key),
                SettingKind::Slider { lo, hi, step } => {
                    assert!(r.items.len() == 1 && d.items[r.items[0]].amount, "{}", r.key);
                    let most = if d.items[r.items[0]].pouch == game_core::travel::RUPEE_ITEM {
                        assert_eq!(r.key, RUPEES);
                        RUPEE_MOST
                    } else {
                        AMOUNT_MOST
                    };
                    assert!(lo == 0 && step == 1 && hi <= i64::from(most), "{}", r.key);
                }
                SettingKind::Choice { .. } => {
                    assert!(r.items.len() > 1, "{}", r.key);
                    assert_eq!(choices(&r.key)[0], "None");
                    assert_eq!(choices(&r.key)[1..], labels, "{}'s choices are its tiers' labels", r.key);
                }
                other => panic!("{}: {other:?}", r.key),
            }
        }
    }

    #[test]
    fn the_buttons_make_the_old_panels_actions() {
        let at = |k: &str| match k {
            CLOCK_HOUR => 7,
            TELEPORT_TO => 4,
            _ => 0,
        };
        assert_eq!(action_of(MARK_POSITION, at), Some(2));
        assert_eq!(action_of(RETURN_TO_MARK, at), Some(3));
        assert_eq!(action_of(SET_TIME, at), Some(107));
        assert_eq!(action_of(TELEPORT, at), Some(1004));
        assert_eq!(action_of(SWITCH_AGE, at), Some(999));
        assert_eq!(action_of(CLOCK_HOUR, at), None, "a choice acts on nothing");
        assert_eq!(action_of(SET_TIME, |_| 99), Some(123), "clamped to the hours");
    }

    #[test]
    fn an_amount_is_set_in_the_games_steps() {
        assert_eq!(inventory_actions(2, true, 5, 5, AMOUNT_MOST), Vec::<i32>::new());
        assert_eq!(inventory_actions(2, true, 0, 100, AMOUNT_MOST), vec![3000 + 512 + 64 + 63, 3000 + 512 + 64 + 37]);
        assert_eq!(inventory_actions(2, true, 10, 4, AMOUNT_MOST), vec![3000 + 512 + 64 - 6]);
        assert_eq!(inventory_actions(0, false, 0, 1, AMOUNT_MOST), vec![3000 + 201], "an unlock");
        assert_eq!(inventory_actions(0, false, 1, 3, AMOUNT_MOST), Vec::<i32>::new(), "had it, has it");
        assert_eq!(inventory_actions(0, false, 1, 0, AMOUNT_MOST), vec![3000 + 202], "a relock");
    }

    #[test]
    fn a_tiered_row_reads_the_highest_tier_and_sets_the_one_wanted() {
        let d = parse(DEBUG_JSON).expect("debug.json reads");
        let quiver = row(&d, "inv_quiver");
        let [small, medium, large] = quiver.items[..] else { panic!("three quivers") };
        let code = |i: usize, op: i32| 3000 + 256 * i32::try_from(i).unwrap_or(0) + op;
        let (unlock, relock) = (|i: usize| code(i, 201), |i: usize| code(i, 202));
        let mut counts = vec![Some(0); d.items.len()];
        assert_eq!(quiver.value(&d, &counts, 3), Some(0));
        counts[small] = Some(1);
        counts[large] = Some(1);
        assert_eq!(quiver.value(&d, &counts, 3), Some(3), "the highest held");
        let mut inventory = Inventory { counts, ..Inventory::default() };
        assert_eq!(quiver.actions(&d, &inventory, 2), vec![relock(large), unlock(medium)], "above taken, wanted given");
        assert_eq!(quiver.actions(&d, &inventory, 0), vec![relock(large), relock(small)], "none: every tier taken");
        assert_eq!(quiver.actions(&d, &inventory, 3), Vec::<i32>::new());
        assert_eq!(quiver.value(&d, &[], 3), None, "no save: not known");
        assert_eq!(quiver.actions(&d, &Inventory::default(), 2), Vec::<i32>::new(), "no save: nothing");
        let bombs = row(&d, "inv_bombs");
        inventory.counts[bombs.items[0]] = Some(70);
        assert_eq!(bombs.value(&d, &inventory.counts, 40), Some(40), "a count past the row's most reads as its most");
        assert_eq!(row(&d, "inv_bow").value(&d, &inventory.counts, 1), Some(0));
    }

    #[test]
    fn rupee_actions_stop_at_the_sampled_wallet_cap() {
        let d = data();
        let rupees = row(d, RUPEES);
        let item = rupees.items[0];
        let delta_code = |delta| INVENTORY_ACTION + 256 * i32::try_from(item).unwrap() + 64 + delta;
        let mut inventory =
            Inventory { counts: vec![None; d.items.len()], rupee_cap: Some(500), ..Inventory::default() };
        assert!(rupees.actions(d, &inventory, 1000).is_empty(), "unknown balance");
        inventory.counts[item] = Some(500);
        assert!(rupees.actions(d, &inventory, 1000).is_empty(), "full wallet");
        inventory.counts[item] = Some(480);
        assert_eq!(rupees.actions(d, &inventory, 1000), vec![delta_code(20)], "Adult's Wallet");
        inventory.counts[item] = Some(980);
        assert_eq!(
            rupees.actions(d, &inventory, 480),
            vec![delta_code(-1), delta_code(-20)],
            "the first decrement clamps an overfull balance"
        );
        inventory.rupee_cap = Some(1000);
        assert_eq!(rupees.actions(d, &inventory, 1000), vec![delta_code(20)], "Giant's Wallet");
        inventory.rupee_cap = None;
        assert!(rupees.actions(d, &inventory, 1000).is_empty(), "unknown wallet cap");
    }
}
