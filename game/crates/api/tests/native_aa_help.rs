//! The Insert menu says how to get the upscalers' anti-aliasing at full size (game/mods/graphics/mod.toml): DLAA and the
//! native AA modes are Render resolution's 100%, a row hidden while Dynamic resolution is on. The Upscaler row's help,
//! always shown, names the way there (both rows by their labels, and the share), in every translation's own labels.
mod common;
use serde_json::{Value, json};

fn rows() -> (Value, Value, Value) {
    let r = common::rows("graphics");
    (r["dlss"].clone(), r["dynamic_resolution"].clone(), r["resolution"].clone())
}

#[test]
fn the_share_is_hidden_while_dynamic_resolution_is_on() {
    let (_, _, share) = rows();
    assert_eq!(share["shownIf"], "dynamic_resolution");
    assert_eq!(share["shownIn"], json!([0]));
    assert!(share["options"].as_array().unwrap().contains(&json!("100%")));
}

#[test]
fn the_upscaler_help_names_the_way_to_full_size() {
    let (upscaler, dynamic, share) = rows();
    let text = upscaler["help"].as_str().unwrap();
    for part in ["anti-aliasing", "DLAA", dynamic["label"].as_str().unwrap(), share["label"].as_str().unwrap(), "100%"]
    {
        assert!(text.contains(part), "{part}");
    }
}

#[test]
fn every_translation_names_it_in_its_own_words() {
    let (upscaler, dynamic, share) = rows();
    let tables = common::strings("game/mods/menu/strings", false);
    assert!(!tables.is_empty());
    for (lang, table) in tables {
        let text = table.get(upscaler["help"].as_str().unwrap()).filter(|t| !t.is_empty());
        let text = text.unwrap_or_else(|| panic!("{lang}: the help has no translation"));
        for part in
            ["DLAA", &table[dynamic["label"].as_str().unwrap()], &table[share["label"].as_str().unwrap()], "100%"]
        {
            assert!(text.contains(part), "{lang}: {part}");
        }
    }
}
