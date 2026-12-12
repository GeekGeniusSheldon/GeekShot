//! The Debug tab's inventory items, the cheats system mod's data (game/mods/cheats/debug.json): its pouch names are
//! travel.rs INVENTORY_ITEMS in its order (an edit's action names an item by its place), no two items share a label or a
//! pouch name, INVENTORY_PROBES names no spelling twice, and the Hookshot and the Longshot are two items, each with its
//! own row (the project's rename once made the Hookshot's row a second Longshot, so the tab could not give it).
use game_core::travel::{INVENTORY_ITEMS, INVENTORY_PROBES};
use std::collections::BTreeMap;

fn twice<'a>(names: impl IntoIterator<Item = &'a str>) -> Vec<&'a str> {
    let mut count: BTreeMap<&str, usize> = BTreeMap::new();
    for n in names {
        *count.entry(n).or_default() += 1;
    }
    count.into_iter().filter(|(_, c)| *c > 1).map(|(n, _)| n).collect()
}

#[test]
fn the_debug_tab_s_items_are_the_game_side_s_list() {
    let path = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../mods/cheats/debug.json");
    let data: serde_json::Value =
        serde_json::from_slice(&std::fs::read(&path).expect("debug.json")).expect("debug.json's JSON");
    let items: Vec<[&str; 3]> = data["items"]
        .as_array()
        .expect("items")
        .iter()
        .flat_map(|s| s["items"].as_array().expect("a section's items"))
        .map(|i| [0, 1, 2].map(|k| i[k].as_str().expect("an item's label, pouch name and kind")))
        .collect();
    let pouches: Vec<&str> = items.iter().map(|i| i[1]).collect();
    assert_eq!(pouches, INVENTORY_ITEMS, "debug.json's pouch names are not travel.rs INVENTORY_ITEMS in its order");
    assert_eq!(twice(items.iter().map(|i| i[0])), Vec::<&str>::new(), "a label twice");
    assert_eq!(twice(pouches.iter().copied()), Vec::<&str>::new(), "a pouch name twice");
    assert_eq!(twice(INVENTORY_PROBES.iter().copied()), Vec::<&str>::new(), "a probe twice");
    for name in ["Item_Hookshot", "Item_Longshot"] {
        assert!(pouches.contains(&name), "no row gives {name}");
    }
    assert!(items.iter().all(|i| matches!(i[2], "have" | "amount")), "an item's kind is neither have nor amount");
}
