//! A checked manifest as JSON, the one shape every tool shows it in (`Longshot.exe mod installed`'s `manifest`, `mod
//! settings`' settings): what the game's reader made of `mod.toml` ([`super::parse`]), every default filled in and
//! every field in one form, so a launcher reads it and never parses `mod.toml` itself.
//!
//! The shape is versioned by [`FORMAT`]; keys are only ever added within a format. Its fields are listed in
//! `docs/modding/tools.md` ("The results a launcher reads").

use serde_json::{Value as J, json};

use super::setting::{SettingSpec, SettingType};
use super::{Dep, DepKind, DepOp, ManifestError, ModManifest, Multiplayer, Runtime, SaveFlagKind, Saves};
use crate::settings::Store;

/// The shape's version: 1.
pub const FORMAT: u32 = 1;

/// A dependency's kind as the shape names it.
#[must_use]
pub fn dep_kind(k: DepKind) -> &'static str {
    match k {
        DepKind::Required => "required",
        DepKind::Optional => "optional",
        DepKind::Hidden => "hidden",
        DepKind::Incompatible => "incompatible",
        DepKind::Unordered => "unordered",
    }
}

/// A dependency's range as `mod.toml` writes it: `>= 1.2.0`, or `*` for any version.
#[must_use]
pub fn range(d: &Dep) -> String {
    let op = match d.op {
        DepOp::Any => return "*".into(),
        DepOp::Lt => "<",
        DepOp::Le => "<=",
        DepOp::Eq => "=",
        DepOp::Ge => ">=",
        DepOp::Gt => ">",
    };
    format!("{op} {}", d.version)
}

/// A dependency: `{kind, id, range}`.
#[must_use]
pub fn dep(d: &Dep) -> J {
    json!({"kind": dep_kind(d.kind), "id": d.id, "range": range(d)})
}

/// Where a setting's value is kept, as `mod.toml`'s `"store"` or `"scope"` names it.
#[must_use]
pub fn store_name(s: Store) -> &'static str {
    match s {
        Store::Options => "options",
        Store::Run => "run",
        Store::Global => "global",
        Store::Profile => "profile",
        Store::Save => "save",
    }
}

/// One declared setting, in the one-setting format: `{id, type, label, help, default, store, scope, restart, place,
/// presetExempt, shownIf, lockedBy, presetValues, hints, defaultText, secret, group, developer, experimental, heading,
/// readOnly}` and its type's own fields (a choice's `options`; a slider's or a number's `min`, `max`, `step`, `unit`,
/// unscaled, and `displayScale`, `null` for none; a text's `maxLength`). `default` is its canonical value; `place` is
/// `{tab, section, after, before, order}` or `null` (the mod's own page alone); `presetValues` is `{setting,
/// values: {<option's label>: <value>}}` or `null`; `group` its launcher tab's name and `heading` its heading in that
/// tab, or `null`.
#[must_use]
pub fn setting(s: &SettingSpec) -> J {
    let place = s.place.as_ref().map(|p| {
        json!({
            "tab": p.tab, "section": p.heading, "after": p.after, "before": p.before, "order": p.order,
        })
    });
    let mut o = json!({
        "id": s.id,
        "type": s.kind.name(),
        "label": s.label,
        "help": s.help,
        "default": s.default,
        "store": store_name(s.store),
        "scope": s.scope.name(),
        "restart": s.restart,
        "place": place,
        "presetExempt": s.preset_exempt,
        "shownIf": s.shown_if,
        "lockedBy": s.locked_by.as_ref().map(|l| json!({"setting": l.setting, "why": l.why, "value": l.value})),
        "presetValues": s.preset_values.as_ref().map(|p| {
            let values: serde_json::Map<String, J> = p.values.iter().cloned().collect();
            json!({"setting": p.setting, "values": values})
        }),
        "hints": s.hints,
        "defaultText": s.default_text,
        "secret": s.secret(),
        "group": s.layout.group,
        "developer": s.layout.developer,
        "experimental": s.layout.experimental,
        "heading": s.layout.heading,
        "readOnly": s.layout.read_only,
    });
    if !s.renamed_from.is_empty() {
        o["renamedFrom"] = json!(s.renamed_from);
    }
    match &s.kind {
        SettingType::Choice { options } => o["options"] = json!(options),
        SettingType::Slider { min, max, step, unit } => {
            o["min"] = json!(min);
            o["max"] = json!(max);
            o["step"] = json!(step);
            o["unit"] = json!(unit);
            o["displayScale"] = json!(s.display_scale);
        }
        SettingType::Number { min, max, step, unit } => {
            o["min"] = json!(min);
            o["max"] = json!(max);
            o["step"] = json!(step);
            o["unit"] = json!(unit);
            o["displayScale"] = json!(s.display_scale);
        }
        SettingType::Text { max_length, .. } => o["maxLength"] = json!(max_length),
        SettingType::Binding { pad, toggle } => {
            o["pad"] = json!(pad);
            o["toggle"] = json!(toggle);
        }
        SettingType::Toggle | SettingType::Keybind | SettingType::Color | SettingType::Button => {}
    }
    o
}

/// The manifest as JSON (format [`FORMAT`]): `{id, name, version, author, licence, runtime, entry, content, api,
/// builds, permissions: {required, optional}, net, ipc, exports, dependencies: [{kind, id, range}], minNightly, requires, claims,
/// reads, replaces, multiplayer, saves, saveFlags: [{id, kind, default, min, max, shared}], defaultLanguage,
/// gameLanguages: [{id, name, base}], sites, settings, switch}`.
///
/// `switch` is how the player switches it: `{system, enabled, required}`, `enabled` `"always"` (a system
/// mod that loads with no mod of the player's too), `"with-mods"` (a system mod that loads beside one) or `"player"`
/// (a player's mod: off until the player switches it on); `required`: the player cannot switch it off.
#[must_use]
pub fn to_json(m: &ModManifest) -> J {
    let switch = match &m.system {
        Some(s) => json!({
            "system": true, "enabled": if s.always { "always" } else { "with-mods" }, "required": s.required,
        }),
        None => json!({"system": false, "enabled": "player", "required": false}),
    };
    let flags: Vec<J> = m
        .save_flags
        .iter()
        .map(|f| {
            let kind = match f.kind {
                SaveFlagKind::Switch => "switch",
                SaveFlagKind::Counter => "counter",
            };
            json!({"id": f.id, "kind": kind, "default": f.default, "min": f.min, "max": f.max, "shared": f.shared})
        })
        .collect();
    let mut out = json!({
        "id": m.id,
        "name": m.name,
        "version": m.version.to_string(),
        "author": m.author,
        "description": m.description,
        "sourceCode": m.source_code,
        "icon": m.icon,
        "images": m.images,
        "longDescription": m.long_description,
        "licence": m.license,
        "runtime": m.runtime.map(|r| match r { Runtime::Js => "js" }),
        "entry": m.entry,
        "content": m.content,
        "api": m.api.map(|(a, b)| format!("{a}.{b}")),
        "builds": m.builds,
        "permissions": {"required": names(&m.permissions), "optional": names(&m.optional_permissions)},
        "net": m.net,
        "ipc": m.ipc,
        "exports": m.exports,
        "dependencies": m.dependencies.iter().map(dep).collect::<Vec<J>>(),
        "minNightly": m.min_nightly,
        "requires": m.requires,
        "claims": m.claims,
        "reads": m.reads,
        "replaces": m.replaces,
        "multiplayer": match m.multiplayer {
            Multiplayer::Local => "local",
            Multiplayer::All => "all",
            Multiplayer::Host => "host",
        },
        "saves": match m.saves {
            Saves::Shared => "shared",
            Saves::Separate => "separate",
        },
        "order": if m.loads_last { "last" } else { "normal" },
        "saveFlags": flags,
        "defaultLanguage": m.default_language,
        "gameLanguages": m.game_languages.iter().map(|l| json!({"id": l.id, "name": l.name, "base": l.base})).collect::<Vec<J>>(),
        "sites": m.sites,
        "settings": m.settings.iter().map(setting).collect::<Vec<J>>(),
        "switch": switch,
    });
    // (said when there are some, so the answers about every other mod stay as they were)
    if !m.themes.is_empty() {
        out["themes"] = json!(m.themes);
    }
    if let Some(n) = m.save_flags_max {
        out["saveFlagsMax"] = json!(n);
    }
    out
}

/// Why a manifest is refused: `{field, text}`, `field` the top-level key at fault (`""` the file itself).
#[must_use]
pub fn problem(e: &ManifestError) -> J {
    json!({"field": e.field, "text": e.message})
}

/// Permissions' names, in order.
fn names(list: &[super::ManifestPermission]) -> Vec<String> {
    list.iter().map(ToString::to_string).collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::manifest::{Reader, parse};

    #[test]
    fn every_field_is_there_with_its_defaults() {
        let m = parse(
            br#"{"id": "me/a", "name": "A", "version": "1.2.0", "api": "0.1", "runtime": "js", "entry": "main.js",
                "permissions": ["storage"], "optionalPermissions": ["audio"],
                "dependencies": ["me/b >= 1.0.0", "? me/c", "! me/d"],
                "settings": [{"id": "speed", "type": "slider", "label": "Speed", "min": 1, "max": 9, "default": 3,
                              "place": {"tab": "gameplay", "after": "fov", "order": 5}, "presetExempt": true,
                              "defaultText": "3 (normal)"},
                             {"id": "mode", "type": "choice", "label": "Mode", "options": ["a", "b"],
                              "hints": ["first", "second"], "shownIf": "speed", "scope": "global"}]}"#,
            Reader::Player,
        )
        .unwrap();
        let j = to_json(&m);
        assert_eq!(j["id"], "me/a");
        assert_eq!(j["version"], "1.2.0");
        assert_eq!(j["api"], "0.1");
        assert_eq!(j["runtime"], "js");
        assert_eq!(j["builds"], json!(["*"]));
        assert_eq!(j["permissions"], json!({"required": ["storage"], "optional": ["audio"]}));
        assert_eq!(
            j["dependencies"],
            json!([
                {"kind": "required", "id": "me/b", "range": ">= 1.0.0"},
                {"kind": "optional", "id": "me/c", "range": "*"},
                {"kind": "incompatible", "id": "me/d", "range": "*"},
            ])
        );
        assert_eq!(j["multiplayer"], "local");
        assert_eq!(j["switch"], json!({"system": false, "enabled": "player", "required": false}));
        let s = &j["settings"][0];
        assert_eq!(s["type"], "slider");
        assert_eq!(s["store"], "profile");
        assert_eq!(s["place"], json!({"tab": "gameplay", "section": "", "after": "fov", "before": null, "order": 5}));
        assert_eq!(s["presetExempt"], true);
        assert_eq!(s["defaultText"], "3 (normal)");
        assert_eq!((s["min"].as_f64(), s["max"].as_f64(), s["step"].as_f64()), (Some(1.0), Some(9.0), Some(1.0)));
        let c = &j["settings"][1];
        assert_eq!(c["options"], json!(["a", "b"]));
        assert_eq!(c["hints"], json!(["first", "second"]));
        assert_eq!(c["shownIf"], "speed");
        assert_eq!(c["store"], "global");
        assert_eq!(c["place"], J::Null);
        assert_eq!(j["reads"], json!([]));
    }

    /// A launcher shows a slider's or a number's value as the game's row does: the value kept times its `displayScale`,
    /// so it needs the scale beside `min`, `max` and `step` (which stay unscaled), and `null` when there is none.
    #[test]
    fn a_number_gives_its_display_scale() {
        let m = parse(
            br#"{"id": "me/a", "name": "A", "version": "1.0.0", "api": "0.1", "runtime": "js", "entry": "main.js",
                "settings": [{"id": "rate", "type": "slider", "label": "Rate", "min": 5, "max": 40, "default": 10,
                              "unit": "x", "displayScale": 0.1},
                             {"id": "count", "type": "number", "label": "Count", "default": 2, "displayScale": 10},
                             {"id": "plain", "type": "slider", "label": "Plain", "min": 0, "max": 9, "default": 3}]}"#,
            Reader::Player,
        )
        .unwrap();
        let j = to_json(&m);
        let s = &j["settings"];
        assert_eq!(s[0]["displayScale"].as_f64(), Some(0.1));
        assert_eq!((s[0]["min"].as_f64(), s[0]["max"].as_f64()), (Some(5.0), Some(40.0)));
        assert_eq!(s[1]["displayScale"].as_f64(), Some(10.0));
        assert_eq!(s[2]["displayScale"], J::Null);
        assert!(s[2].as_object().unwrap().contains_key("displayScale"));
    }

    /// A launcher lays a mod's settings page out by each row's `group`, `developer` and `experimental`: given for every
    /// setting, `null` and `false` for a row without them.
    #[test]
    fn a_setting_gives_its_layout() {
        let m = parse(
            br#"{"id": "me/a", "name": "A", "version": "1.0.0", "api": "0.1", "runtime": "js", "entry": "main.js",
                "settings": [{"id": "doors", "type": "toggle", "label": "Doors", "group": "World",
                              "experimental": true},
                             {"id": "plan", "type": "number", "label": "Plan", "group": "World", "developer": true},
                             {"id": "plain", "type": "toggle", "label": "Plain"}]}"#,
            Reader::Player,
        )
        .unwrap();
        let j = to_json(&m);
        let s = &j["settings"];
        assert_eq!(
            (&s[0]["group"], &s[0]["developer"], &s[0]["experimental"]),
            (&json!("World"), &json!(false), &json!(true))
        );
        assert_eq!(
            (&s[1]["group"], &s[1]["developer"], &s[1]["experimental"]),
            (&json!("World"), &json!(true), &json!(false))
        );
        assert_eq!(
            (&s[2]["group"], &s[2]["developer"], &s[2]["experimental"]),
            (&J::Null, &json!(false), &json!(false))
        );
        assert!(s[2].as_object().unwrap().contains_key("group"), "said, as null");
        assert_eq!((&s[2]["heading"], &s[2]["readOnly"]), (&J::Null, &json!(false)), "said, as null and false");
    }

    /// A launcher fills in the rows a preset sets: `presetValues` gives the preset setting and each option's value by
    /// the option's label; `null` for a row with none.
    #[test]
    fn a_setting_gives_its_preset_values() {
        let m = parse(
            br#"{"id": "me/a", "name": "A", "version": "1.0.0", "api": "0.1", "runtime": "js", "entry": "main.js",
                "settings": [{"id": "preset", "type": "choice", "label": "Preset",
                              "options": ["Custom", "Beginner", "Standard"]},
                             {"id": "doors", "type": "toggle", "label": "Doors",
                              "presetValues": {"setting": "preset", "values": {"Beginner": true, "Standard": false}}},
                             {"id": "speed", "type": "slider", "label": "Speed", "min": 1, "max": 9,
                              "presetValues": {"setting": "preset", "values": {"Beginner": 3}}}]}"#,
            Reader::Player,
        )
        .unwrap();
        let j = to_json(&m);
        let s = &j["settings"];
        assert_eq!(s[0]["presetValues"], J::Null);
        assert_eq!(s[1]["presetValues"], json!({"setting": "preset", "values": {"Beginner": true, "Standard": false}}));
        assert_eq!(s[2]["presetValues"]["values"]["Beginner"].as_f64(), Some(3.0));
    }

    #[test]
    fn the_settings_it_reads_are_listed() {
        let m = parse(
            br#"{"id": "me/a", "name": "A", "version": "1.0.0", "api": "0.1", "runtime": "js", "entry": "main.js",
                "permissions": ["settings.read"], "reads": ["system/cheats:debug_tools"]}"#,
            Reader::Player,
        )
        .unwrap();
        let j = to_json(&m);
        assert_eq!(j["reads"], json!(["system/cheats:debug_tools"]));
        assert_eq!(j["permissions"]["required"], json!(["settings.read"]));
    }

    #[test]
    fn a_system_mods_switch_rules() {
        let m = parse(
            br#"{"id": "system/x", "name": "X", "version": "1.0.0",
                "system": {"enabled": "always", "required": true}}"#,
            Reader::System,
        )
        .unwrap();
        assert_eq!(to_json(&m)["switch"], json!({"system": true, "enabled": "always", "required": true}));
    }

    #[test]
    fn a_refusal_names_its_field() {
        let e = parse(br#"{"id": "me/a", "name": "A", "version": "one"}"#, Reader::Player).unwrap_err();
        assert_eq!(problem(&e)["field"], "version");
        let e = parse(b"[]", Reader::Player).unwrap_err();
        assert_eq!(problem(&e)["field"], "");
    }
}
