//! The option ids still in use are each their own: the system mods' settings' old numbers (their legacyId,
//! game/mods/*/mod.toml, and the cheats mod's cheat_action command), which input recordings name them by, never shared
//! or renumbered; and the host's notices to the renderer (gpu/vk/vk_api.h's HOS_OPT_*), compiled as vk_api.h has them
//! into a switch with a case for each, so two ids of one value (an implicit increment too) do not compile. Each guard is
//! run once on a collision it must refuse.
mod common;
use regex::Regex;
use std::collections::BTreeMap;
use std::process::Command;

/// The legacy ids input recordings hold (setting key: number). A number never changes and is never given to another
/// setting; a new setting takes none.
const LEGACY: [(&str, i64); 17] = [
    ("system/text:text_speed", 5),
    ("system/text:text_size", 10),
    ("system/cheats:heart_protection", 32),
    ("system/cheats:no-clip_flight", 33),
    ("system/cheats:cheat_action", 34),
    ("system/cheats:free_camera", 35),
    ("system/cheats:movement_speed", 36),
    ("system/skip-title:skip_title_screen", 44),
    ("system/camera-centering:disable_camera_centering", 45),
    ("system/sprint-walk:walk_mode", 49),
    ("system/sprint-walk:walk_speed", 50),
    ("system/fov:field_of_view", 51),
    ("system/skip-title:skip_opening", 52),
    ("system/damage:damage_taken", 55),
    ("system/widescreen:hud_layout", 71),
    ("system/sprint-walk:sprint", 97),
    ("system/widescreen:ultrawide_menus", 102),
];

/// [(mod:setting, legacyId)] of every mod's manifest, and the cheats mod's cheat_action command.
fn legacy_ids() -> Vec<(String, i64)> {
    let mut out = Vec::new();
    for (_, m) in common::manifests() {
        for s in common::settings(&m) {
            if let Some(n) = s.get("legacyId") {
                out.push((
                    format!("{}:{}", m["id"].as_str().unwrap(), s["id"].as_str().unwrap()),
                    n.as_i64().expect("a number"),
                ));
            }
        }
    }
    // (the action is a command, not a setting: game/mods/cheats/src/command.rs CHEAT_ACTION takes settings.rs's number)
    let cheats = common::read("game/mods/cheats/src/settings.rs");
    let command = common::read("game/mods/cheats/src/command.rs");
    assert!(
        command.contains(r#"key: "cheat_action", legacy_id: crate::settings::legacy::ACTION"#),
        "cheat_action has no legacy id"
    );
    let n = &Regex::new(r"pub const ACTION: u16 = (\d+);").unwrap().captures(&cheats).expect("ACTION")[1];
    out.push(("system/cheats:cheat_action".into(), n.parse().unwrap()));
    out
}

/// What is wrong with `ids`: a number two settings share, a setting named twice, or one renumbered, added or gone.
fn legacy_problems(ids: &[(String, i64)]) -> Vec<String> {
    let mut problems = Vec::new();
    let mut by_number: BTreeMap<i64, Vec<&str>> = BTreeMap::new();
    for (key, n) in ids {
        by_number.entry(*n).or_default().push(key);
    }
    for (n, keys) in &by_number {
        if keys.len() > 1 {
            problems.push(format!("legacyId {n} is {}'s", keys.join(" and ")));
        }
    }
    let mut keys: BTreeMap<&str, usize> = BTreeMap::new();
    for (key, _) in ids {
        *keys.entry(key).or_default() += 1;
    }
    problems.extend(keys.iter().filter(|(_, c)| **c > 1).map(|(k, _)| format!("{k} has two legacyIds")));
    let have: BTreeMap<&str, i64> = ids.iter().map(|(k, n)| (k.as_str(), *n)).collect();
    let want: BTreeMap<&str, i64> = LEGACY.into_iter().collect();
    if have != want {
        problems.push(format!("the legacyIds are not the recordings' (LEGACY): {have:?}"));
    }
    problems
}

#[test]
fn legacy_ids_are_each_their_own() {
    let ids = legacy_ids();
    let problems = legacy_problems(&ids);
    assert!(problems.is_empty(), "{}", problems.join("\n"));
    // (the guard refuses a mod giving another setting a number in use, and a renumbered one)
    let mut taken = ids.clone();
    taken.push(("system/fov:field_of_view_2".into(), 49));
    assert!(
        legacy_problems(&taken).iter().any(|p| p.contains("legacyId 49 is")),
        "missed a legacyId two settings share"
    );
    let moved: Vec<(String, i64)> = ids.iter().map(|(k, n)| (k.clone(), if *n == 97 { 98 } else { *n })).collect();
    assert!(!legacy_problems(&moved).is_empty(), "missed a renumbered legacyId");
}

#[test]
fn hos_opt_ids_are_each_their_own() {
    let api = common::read("gpu/vk/vk_api.h");
    let api = Regex::new(r"(?s)/\*.*?\*/|//[^\n]*").unwrap().replace_all(&api, "");
    let declarations: Vec<&str> = Regex::new(r"enum\s*\{[^}]*\}\s*;")
        .unwrap()
        .find_iter(&api)
        .map(|m| m.as_str())
        .filter(|e| e.contains("HOS_OPT_"))
        .collect();
    let joined = declarations.join("\n");
    let names: Vec<&str> = Regex::new(r"\bHOS_OPT_\w+\b").unwrap().find_iter(&joined).map(|m| m.as_str()).collect();
    assert!(!names.is_empty(), "no option declarations found");
    assert_eq!(
        names.len(),
        names.iter().collect::<std::collections::BTreeSet<_>>().len(),
        "repeated option declaration"
    );
    for name in
        ["HOS_OPT_DLSS_JITTER_PHASES", "HOS_OPT_BACKGROUND_PAUSED", "HOS_OPT_GAME_PAUSED", "HOS_OPT_RESHADE_SPLIT"]
    {
        assert!(names.contains(&name), "{name} is not declared in gpu/vk/vk_api.h");
    }
    let mut source = format!("{joined}\nint option_id(int id) {{ switch (id) {{\n");
    for name in &names {
        source += &format!("case {name}: return 0;\n");
    }
    source += "default: return -1; } }\n";
    let cc = std::env::var("CC").unwrap_or_else(|_| "gcc".into());
    let dir = std::path::Path::new(env!("CARGO_TARGET_TMPDIR")).join("option-ids");
    std::fs::create_dir_all(&dir).unwrap();
    let compile = |text: &str| -> Option<bool> {
        std::fs::write(dir.join("ids.c"), text).unwrap();
        let out = Command::new(&cc)
            .args(["-std=c11", "-Wall", "-Wextra", "-Werror", "-c"])
            .arg(dir.join("ids.c"))
            .arg("-o")
            .arg(dir.join("ids.o"))
            .output()
            .ok()?;
        if !out.status.success() {
            eprintln!("{}", String::from_utf8_lossy(&out.stderr));
        }
        Some(out.status.success())
    };
    let Some(ok) = compile(&source) else {
        eprintln!("skipped: no C compiler {cc}");
        return;
    };
    assert!(ok, "the option ids do not compile as one switch: two share a value");
    // (the guard catches a collision with an explicit value and with an implicit one: DLSS's jitter's H and PHASES
    // follow W, 24)
    for collision in [24, 25, 26, 171, 172] {
        let broken = source.replace("HOS_OPT_RESHADE_SPLIT = 3996", &format!("HOS_OPT_RESHADE_SPLIT = {collision}"));
        assert_ne!(broken, source);
        assert_eq!(compile(&broken), Some(false), "missed an id collision at {collision}");
    }
}
