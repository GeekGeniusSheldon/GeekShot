//! The Insert menu's translations, game/mods/menu/strings/<lang>.json, against the sources that say each English text:
//! every table's text is still the menu's (the renderer's settings modules, the mods' declarations and Rust, the
//! settings host and the game's crates, the menu mod's own TypeScript), the Menu language row's list (gpu/vk/vk_lang.cpp
//! kLangs) has a table for each language but English, and the rows the menu mod's translations.test.ts checks in
//! every table are texts the sources say. (What each table holds alone: game/mods/menu/test/translations.test.ts.)
use regex::Regex;
use repo_checks::{read, root};
use std::collections::{BTreeMap, BTreeSet};

const STRINGS: &str = "game/mods/menu/strings";
/// (vk_stats.cpp, vk_startup.cpp ... the renderer's settings' shared files: tests/support/menu_sources.h's)
const SHARED: [&str; 9] = [
    "settings/settings.cpp",
    "settings/caps.cpp",
    "settings/actions.cpp",
    "settings/tick.cpp",
    "settings/bug_report.cpp",
    "vk_stats.cpp",
    "vk_startup.cpp",
    "vk_drs.cpp",
    "vk_auto.cpp",
];
/// (these status strings reach the ReShade menu from the renderer at run time)
const RESHADE_STATUS: [&str; 7] = [
    "Waiting for the gameplay scene",
    "Preparing ReShade preset",
    "Ready for linear HDR gameplay",
    "Ready for SDR gameplay",
    "Use Expanded HDR for imported SDR presets.",
    "This preset requires active Native HDR",
    "Could not read the ReShade preset",
];

/// The C string literals of a source, adjacent ones joined, escapes as written.
fn c_strings(text: &str) -> Vec<String> {
    let text = Regex::new(r"//[^\n]*").unwrap().replace_all(text, "");
    let text = Regex::new(r#""\s*\n\s*""#).unwrap().replace_all(&text, "");
    Regex::new(r#""((?:[^"\\\n]|\\.)*)""#).unwrap().captures_iter(&text).map(|m| m[1].to_owned()).collect()
}

/// A text as a C string literal's body writes it (the menu's sources are read as such).
fn c_escaped(text: &str) -> String {
    text.replace('\\', "\\\\").replace('"', "\\\"").replace('\n', "\\n").replace('\t', "\\t")
}

/// Every text in a declaration, however deep, as a C string literal's body writes it.
fn strings_in(v: &toml::Value, out: &mut BTreeSet<String>) {
    match v {
        toml::Value::String(s) if !s.is_empty() => {
            out.insert(c_escaped(s));
        }
        toml::Value::Array(a) => a.iter().for_each(|x| strings_in(x, out)),
        toml::Value::Table(t) => t.values().for_each(|x| strings_in(x, out)),
        _ => {}
    }
}

/// The files of a folder (not below) whose names end with `ext`, sorted.
fn glob(dir: &str, ext: &str) -> Vec<String> {
    let mut out: Vec<String> = std::fs::read_dir(root().join(dir))
        .map(|d| {
            d.flatten()
                .filter(|e| e.path().is_file())
                .map(|e| e.file_name().to_string_lossy().into_owned())
                .filter(|n| n.ends_with(ext))
                .map(|n| format!("{dir}/{n}"))
                .collect()
        })
        .unwrap_or_default();
    out.sort();
    out
}

/// {code: {english: translation}}, as the sources write them (escaped).
fn tables() -> BTreeMap<String, BTreeMap<String, String>> {
    glob(STRINGS, ".json")
        .into_iter()
        .map(|p| {
            let table: BTreeMap<String, String> =
                serde_json::from_str(&read(&p)).unwrap_or_else(|e| panic!("{p}: {e}"));
            let code = p.rsplit('/').next().unwrap().trim_end_matches(".json").to_owned();
            (code, table.into_iter().map(|(en, tx)| (c_escaped(&en), c_escaped(&tx))).collect())
        })
        .collect()
}

/// Every text the menu's sources say (escaped as C writes it).
fn menu() -> BTreeSet<String> {
    let mut menu = BTreeSet::new();
    let unbreak = Regex::new(r"\\\n\s*").unwrap();
    // (vk_menu.cpp's texts and its modules', gpu/vk/settings/: #1633, with the game's texts for the renderer's reasons)
    let mut sources: Vec<String> = SHARED.iter().map(|s| format!("gpu/vk/{s}")).collect();
    sources.push("gpu/vk/settings/module.h".into());
    sources.push("game/crates/api/src/services/renderer_reasons.rs".into());
    sources.extend(glob("gpu/vk/settings", ".cpp").into_iter().filter(|p| !SHARED.iter().any(|s| p.ends_with(s))));
    let text: Vec<String> = sources.iter().map(|p| read(p).trim_start_matches('\u{feff}').to_owned()).collect();
    menu.extend(c_strings(&text.join("\n")));
    // (the system mods' settings, which the menu system mod draws and translates as its own, as game/mods/*/src writes
    // them, a Rust string's line breaks joined)
    let mods: Vec<String> = std::fs::read_dir(root().join("game/mods"))
        .unwrap()
        .flatten()
        .filter(|e| e.path().is_dir())
        .map(|e| format!("game/mods/{}", e.file_name().to_string_lossy()))
        .collect::<BTreeSet<_>>()
        .into_iter()
        .collect();
    for m in &mods {
        for p in glob(&format!("{m}/src"), ".rs") {
            menu.extend(c_strings(&unbreak.replace_all(&read(&p), "")));
        }
    }
    // (and a built-in mod's rows as its manifest declares them: a Rust mod's every setting, a script mod's but the
    // hidden ones: one with no place is on the mod's own page, as i18n_complete.rs counts them)
    for m in &mods {
        if !root().join(m).join("mod.toml").is_file() {
            continue;
        }
        let manifest: toml::Value =
            toml::from_str(read(&format!("{m}/mod.toml")).trim_start_matches('\u{feff}')).expect(m);
        let rust = root().join(m).join("Cargo.toml").is_file();
        for s in manifest.get("settings").and_then(|s| s.as_array()).into_iter().flatten() {
            if rust || s.get("place").is_some() || s.get("hidden").and_then(|h| h.as_bool()) != Some(true) {
                strings_in(s, &mut menu);
            }
        }
    }
    // (the lines settings-host words for the renderer's rows and state, the game's own rows' texts, the Controls grid's
    // key names)
    for dir in [
        "game/crates/api/src/services",
        "game/crates/api/src/settings",
        "game/crates/host-sys/src",
        "game/crates/ui/src",
        "game/crates/key-names/src",
        "game/crates/longshot-game/src",
    ] {
        for p in glob(dir, ".rs") {
            menu.extend(c_strings(&unbreak.replace_all(&read(&p), "")));
        }
    }
    // (the menu system mod's own words; a text split across literals joined with +, read as one)
    let plus = Regex::new(r#""\s*\+\s*""#).unwrap();
    for p in glob("game/mods/menu/src", ".ts").into_iter().chain(glob("game/mods/menu/src", ".tsx")) {
        menu.extend(c_strings(&plus.replace_all(&read(&p), "")));
    }
    // (a text of paragraphs: each a text of its own)
    let parts: Vec<String> = menu
        .iter()
        .filter(|t| t.contains(r"\n\n"))
        .flat_map(|t| t.split(r"\n\n").map(str::to_owned).collect::<Vec<_>>())
        .collect();
    menu.extend(parts);
    // (the names of Longshot's own ReShade presets, which the preset row shows and translates)
    let name = Regex::new(r"(?m)^LongshotName=(.+)$").unwrap();
    for p in glob("game/mods/reshade-presets/reshade/presets", ".ini") {
        menu.extend(name.captures_iter(&read(&p)).map(|m| m[1].trim_end_matches('\r').to_owned()));
    }
    let runtime: BTreeSet<String> = ["fx_runtime.cpp", "fx_preset.cpp"]
        .iter()
        .flat_map(|n| c_strings(&read(&format!("gpu/vk/reshade/{n}"))))
        .collect();
    menu.extend(RESHADE_STATUS.iter().filter(|t| runtime.contains(**t)).map(|t| (*t).to_owned()));
    menu
}

#[test]
fn every_language_has_its_table() {
    let src = read("gpu/vk/vk_lang.cpp");
    let block = &src[src.find("constexpr Lang kLangs[] = {").expect("kLangs")..];
    let block = &block[..block.find("};").unwrap()];
    let langs: Vec<(String, String)> = Regex::new(r#"\{"([\w-]+)", "((?:[^"\\]|\\.)*)"\}"#)
        .unwrap()
        .captures_iter(block)
        .map(|m| (m[1].to_owned(), m[2].to_owned()))
        .collect();
    assert_eq!(langs[0], ("en".to_owned(), "English".to_owned()));
    let codes: Vec<&String> = langs.iter().map(|(c, _)| c).collect();
    assert_eq!(codes.len(), codes.iter().collect::<BTreeSet<_>>().len(), "a language listed twice");
    let mut listed: Vec<&String> = codes[1..].to_vec();
    listed.sort();
    let tables = tables();
    assert_eq!(
        listed,
        tables.keys().collect::<Vec<_>>(),
        "a language with no strings file, or a file no language reads"
    );
}

#[test]
fn every_text_is_the_menu_s() {
    let menu = menu();
    let tables = tables();
    let stale: BTreeSet<&String> = tables.values().flat_map(|t| t.keys()).filter(|en| !menu.contains(*en)).collect();
    assert!(stale.is_empty(), "texts no source says (renamed? then translate them again):\n{stale:#?}");
}

#[test]
fn the_rows_translations_test_ts_checks_are_the_sources() {
    let menu = menu();
    let texts = [
        "Those of the first controller, from its type and name. XInput alone uses Xbox icons. With no controller, it shows the keyboard's.",
        "ReShade preset",
        "User preset file",
        "Rescan ReShade presets",
        "Choose a preset",
        "Warm",
        "Cool",
        "User",
        "HDR Vibrance",
        "Depth View",
        "Depth Haze",
        "Native HDR supports built-in and LinearHDR presets. Use Expanded HDR for imported SDR presets.",
        "Copy INI files to reshade/presets and FX and FXH files to reshade/shaders, then rescan.",
        "Speaker layout",
        "5.1 when the selected/default output has 5.1 or more speakers at startup, else stereo.",
        "Output device",
        "Where the game plays sound. Changes apply without restarting the game.",
        "Where the game plays sound. A change briefly restarts only the audio stream.",
        "Overridden by HOS_AUDIO_DEVICE",
        "Selected output",
        "Default",
        " (not connected)",
        "Microphone gain",
        "Test microphone",
        "Adjust capture for Longshot only; system volume is unchanged. Use the microphone test to see live levels while adjusting gain. Changes apply to new samples.",
        "Start or stop microphone capture. No playback or audio files. You can adjust Microphone gain while testing. Leaving Audio, closing the menu or selecting Off stops the test; the game can still use the mic.",
        r"Shows microphone signal strength, not note recognition.\n\n- First percentage: incoming peak before gain.\n- Second percentage: peak after Microphone gain, also shown by the bar.\n\nAt 100% gain they match. Increasing gain also raises noise and can clip the signal.",
        "Testing: %d%% -> %d%%",
        "Test stopped",
        "Microphone unavailable",
        "Waiting for samples",
        "Clipping",
        "Default fallback",
        " (Default fallback)",
        "Microphone Off",
        "Stop test",
        "Start test",
        "Unavailable",
        "Custom output size",
        "An Output resolution of your own, typed as width x height: your monitor's size, such as 3440x1440, 2560x1080 or 2560x1600. Each side is rounded down to a multiple of 8; a size the Output resolution offers is chosen there. Empty: none. Docked only. Applies after a restart.",
        "Type the width, an x, then the height: 3440x1440.",
        "Not a size the game can draw: at least 640x360, at most 7680x2160's pixels, from 5:4 to 48:9 in shape.",
        "None",
        "Cancel",
        "After a restart, NVIDIA Streamline makes DLSS FG's frames and shows them at even times. Until then, NVIDIA's NGX makes them.",
        "NVIDIA Streamline runs until the game restarts, and no other maker can run beside it: until then no frames are made. This choice applies after a restart.",
        "NVIDIA DLSS Frame Generation through NVIDIA Streamline: made from the Upscaler's depth and motion, and shown at even times.",
        "With this Upscaler NVIDIA's NGX makes these frames, without NVIDIA Streamline's even pacing: choose NVIDIA DLSS or DLAA for it.",
        "Frame generation (Streamline)",
        "Who makes the frames at 2x and up. NVIDIA DLSS Frame Generation needs a temporal Upscaler (DLSS, DLAA or FSR) for the scene's depth and motion. Changes at once, or after a restart where NVIDIA Streamline makes the frames. Where Streamline could make them, a restart brings it in.",
        "NVIDIA Streamline keeps Reflex on: Off is On here.",
        "NVIDIA Streamline keeps Reflex on: Off is On here. With this menu closed and V-Sync On or Auto, the frames shown stay just under the display's refresh (116 FPS at 120 Hz).",
        "Through NVIDIA Streamline. With this menu closed and V-Sync On or Auto, the frames shown stay just under the display's refresh (116 FPS at 120 Hz).",
        "Through NVIDIA Streamline: the driver paces the frames for less latency.",
        "Through NVIDIA Streamline, the GPU's clocks kept up. With this menu closed and V-Sync On or Auto, the frames shown stay just under the display's refresh (116 FPS at 120 Hz).",
        "Through NVIDIA Streamline: the driver paces the frames for less latency, and the GPU's clocks are kept up.",
        "Colour vision",
        "Protan (red-green)",
        "Deutan (red-green)",
        "Tritan (blue-yellow)",
        "Recolours the picture for red-green or blue-yellow colour vision deficiency. Changes apply immediately.",
    ];
    let missing: Vec<&str> = texts.iter().copied().chain(RESHADE_STATUS).filter(|t| !menu.contains(*t)).collect();
    assert!(
        missing.is_empty(),
        "texts no source says (the menu's translations.test.ts checks them in every table): {missing:#?}"
    );
}

#[test]
fn the_sprint_help_is_translated() {
    let menu = menu();
    let tables = tables();
    for prefix in ["Toggle for Sprint: On,", "With Sprint On, press", "Left stick press", "Right stick press"] {
        let texts: Vec<&String> = menu.iter().filter(|t| t.starts_with(prefix) && !t.contains(r"\n\n")).collect();
        assert_eq!(texts.len(), 1, "{prefix}: {texts:?}");
        for (lang, table) in &tables {
            let t = table.get(texts[0]).unwrap_or_else(|| panic!("{lang}: no translation of {:?}", texts[0]));
            assert_ne!(t, texts[0], "{lang}: {:?} is left in English", texts[0]);
        }
    }
}
