//! The Quality preset row says what its presets set (game/mods/graphics/mod.toml against
//! game/crates/longshot-game/src/engine_rules.rs): each tier's hint names the Render resolution it asks for, and the
//! 92% ceiling DLSS, FSR 4 and XeSS get on Balanced/High/Ultra; the help says Auto (this PC) picks the Upscaler too
//! and presets set Render resolution, replacing a chosen DLAA or native AA. Every translation names the same shares.
mod common;
use regex::Regex;
use serde_json::Value;
use std::collections::BTreeSet;

const RULES: &str = "game/crates/longshot-game/src/engine_rules.rs";

/// The integers of the rules' constant `name`, row by row for a table of rows (one row for a list).
fn table(source: &str, name: &str) -> Vec<Vec<i64>> {
    let body = &Regex::new(&format!(r"(?s)const {name}: [^=]*= (.*?);\n"))
        .unwrap()
        .captures(source)
        .unwrap_or_else(|| panic!("{name}"))[1];
    let body = Regex::new(r"//[^\n]*").unwrap().replace_all(body, "");
    let rows: Vec<Vec<i64>> = Regex::new(r"\[([\d\s,]+)\]")
        .unwrap()
        .captures_iter(&body)
        .map(|m| m[1].split(',').filter(|v| !v.trim().is_empty()).map(|v| v.trim().parse().unwrap()).collect())
        .collect();
    if body.matches('[').count() > 1 { rows } else { vec![rows[0].clone()] }
}

fn row() -> Value {
    common::rows("graphics")["quality_preset"].clone()
}

/// A Render resolution twelfth as a percentage (rounded, as `scale_twelfth::percent_of_twelfth`).
fn percent(twelfth: i64) -> i64 {
    if (4..=12).contains(&twelfth) { (twelfth * 100 + 6) / 12 } else { 0 }
}

/// {tier: (the share it asks for, the one a slider with no such stop gets)}
fn shares() -> Vec<(usize, (i64, i64))> {
    let source = common::read(RULES);
    // (the slider of DLSS, FSR 4 and XeSS: DLSS's manual stops in game/upscalers.toml)
    let spec = common::read("game/upscalers.toml");
    let dlss_block = &Regex::new(r#"(?s)\[\[upscaler\]\]\s*id = "dlss".*?(?:\n\[\[upscaler\]\]|\z)"#)
        .unwrap()
        .find(&spec)
        .expect("dlss in upscalers.toml")
        .as_str();
    let has_native_aa = dlss_block.contains("native_aa_label");
    let manual = &Regex::new(r#"(?s)manual_twelfths = \[([\d\s,]+)\]"#)
        .unwrap()
        .captures(dlss_block)
        .expect("dlss manual_twelfths")[1];
    let slider: Vec<i64> =
        manual.split(',').filter(|v| !v.trim().is_empty()).map(|v| percent(v.trim().parse().unwrap())).collect();
    // Matches `engine_rules::preset_resolution_for`: Balanced/High/Ultra cap 12 -> 11 (92%) on Native AA engines.
    let caps_preset_to_92 = source.contains("target == 12 && spec_for(running).native_aa_label.is_some()");
    table(&source, "PRESETS")
        .iter()
        .enumerate()
        .map(|(i, r)| {
            let asked = percent(r[0]);
            let capped = if caps_preset_to_92 && has_native_aa && r[0] == 12 { 11 } else { r[0] };
            let target = percent(capped);
            // (Python's min: the first of the nearest)
            let slid = *slider.iter().min_by_key(|s| (*s - target).abs()).unwrap();
            (i + 1, (asked, slid))
        })
        .collect()
}

/// The numbers before a % in a text (not "Sharpness N%").
fn percents(text: &str) -> BTreeSet<String> {
    Regex::new(r"\b(\d+)%")
        .unwrap()
        .captures_iter(text)
        .filter(|m| !text[..m.get(0).unwrap().start()].ends_with("Sharpness "))
        .map(|m| m[1].to_owned())
        .collect()
}

/// The numbers a "%" (or " %") follows, in order.
fn shares_in(text: &str) -> Vec<String> {
    Regex::new(r"(\d+)\s?%").unwrap().captures_iter(text).map(|m| m[1].to_owned()).collect()
}

fn s(v: &Value) -> &str {
    v.as_str().expect("a text")
}

#[test]
fn each_hint_names_the_shares_its_preset_sets() {
    let row = row();
    for (tier, (asked, slid)) in shares() {
        let hint = s(&row["hints"][tier]);
        let want: BTreeSet<String> = [asked.to_string(), slid.to_string()].into_iter().collect();
        assert_eq!(percents(hint), want, "{}: {hint}", row["options"][tier]);
        if slid != asked {
            for name in ["DLSS", "FSR 4", "XeSS"] {
                assert!(hint.contains(name), "{}: {name}", row["options"][tier]);
            }
        }
    }
}

#[test]
fn the_help_says_auto_picks_the_upscaler() {
    let row = row();
    assert!(common::read(RULES).contains(r#"vec![("dlss", auto.upscaler)]"#), "Auto sets the Upscaler");
    let help = s(&row["help"]);
    assert!(help.contains(&format!("except that {} picks", s(&row["options"][6]))), "{help}");
    assert!(!help.contains("Upscaler and Frame generation stay yours"));
}

#[test]
fn the_help_says_presets_replace_native_aa() {
    // Native AA is {engine, 12}; `preset_resolution_for` caps Balanced/High/Ultra 12 -> 11 on DLSS/FSR 4/XeSS,
    // so choosing a preset replaces a chosen DLAA or native AA with that tier's Render resolution.
    assert!(
        common::read(RULES).contains("target == 12 && spec_for(running).native_aa_label.is_some()"),
        "preset_resolution_for caps Balanced/High/Ultra to 92% on Native AA engines"
    );
    let row = row();
    let help = s(&row["help"]);
    assert!(help.contains("DLAA"));
    assert!(help.contains("92%"));
    assert!(help.contains("replacing a chosen DLAA"), "{help}");
    assert!(!help.contains("keep a chosen DLAA"), "{help}");
    for (lang, t) in common::strings("game/mods/menu/strings", false) {
        assert!(t.get(help).is_some_and(|x| x.contains("DLAA") && x.contains("92")), "{lang}");
    }
}

#[test]
fn every_translation_names_the_upscaler_as_its_row_does() {
    let row = row();
    for (lang, t) in common::strings("game/mods/menu/strings", false) {
        assert!(t.get(s(&row["help"])).is_some_and(|h| h.contains(&t["Upscaler"])), "{lang}");
    }
}

#[test]
fn every_translation_names_the_same_shares() {
    let row = row();
    let tables = common::strings("game/mods/menu/strings", false);
    assert!(!tables.is_empty());
    let mut texts = vec![s(&row["help"])];
    texts.extend(row["hints"].as_array().unwrap().iter().map(s));
    for (lang, t) in &tables {
        for text in &texts {
            let tx =
                t.get(*text).filter(|x| !x.is_empty()).unwrap_or_else(|| panic!("{lang}: no translation of {text:?}"));
            assert_eq!(shares_in(tx), shares_in(text), "{lang}: {text:?}");
        }
        assert!(
            t[s(&row["help"])].contains(&t[s(&row["options"][6])]),
            "{lang}: the help names Auto (this PC) as its row"
        );
    }
}
