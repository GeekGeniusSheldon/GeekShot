//! `mod installed`, `resolve`, `build-state` and `settings` over a fixture: a profile whose mods show each case (a mod
//! that loads with its settings, one whose dependency is at a version it does not take, one whose `mod.toml` is
//! refused, one whose code waits for its warning, an emulator mod with ExeFS patches), and a version folder whose
//! last build applied one patch of two.

use serde_json::{Value, json};

use crate::OutputMode;
use crate::testing::{FakeBuilder, Scratch};

/// The fixture: the profile and the version folder, in one scratch folder.
fn fixture(name: &str) -> (Scratch, FakeBuilder) {
    let s = Scratch::new(name);
    s.write(
        "profile/mods/good/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/good", "name": "Good", "version": "1.2.0", "author": "Me", "license": "MIT",
            "dependencies": ["me/lib >= 2.0.0", "? me/opt"],
            "settings": [
              {"id": "speed", "type": "slider", "label": "Speed", "min": 1, "max": 9, "default": 3,
               "defaultText": "3 (normal)", "place": {"tab": "gameplay", "order": 5}, "presetExempt": true},
              {"id": "zoom", "type": "toggle", "label": "Zoom", "store": "options"},
              {"id": "lap", "type": "toggle", "label": "Lap", "scope": "save"},
              {"id": "mode", "type": "choice", "label": "Mode", "options": ["Calm", "Wild"]},
              {"id": "dash", "type": "toggle", "label": "Dash", "store": "run"}]}"#,
        ),
    );
    s.write(
        "profile/mods/lib/mod.toml",
        crate::testing::toml_of(r#"{"id": "me/lib", "name": "Lib", "version": "1.0.0"}"#),
    );
    s.write(
        "profile/mods/bad/mod.toml",
        crate::testing::toml_of(r#"{"id": "me/bad", "name": "Bad", "version": "one"}"#),
    );
    s.write(
        "profile/mods/code/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/code", "name": "Code", "version": "1.0.0", "permissions": ["memory.read"]}"#,
        ),
    );
    s.write("profile/mods/code/sites.toml", "[site]\n");
    s.write("profile/mods/old/exefs/a.ips", b"PATCHaEOF");
    s.write("profile/mods/old/exefs/b.ips", b"PATCHbEOF");
    s.write("profile/mods/old/romfs/a.bin", "a");
    s.write("profile/mods/old/romfs/d/b.bin", "b");
    s.write("profile/mods/old/cheats/0123456789abcdef.txt", "[One]\n04000000 0 0\n\n[Two]\n04000000 0 1\n");
    s.write("profile/mods/-skip/romfs/a.bin", "a");
    s.write("version/builds/default/longshot_mods.txt", "off old\n");
    s.write(
        "profile/profile.json",
        r#"{"v": 1, "game": "game.nup", "mods": [
             {"id": "me/good", "path": "mods/good", "on": true},
             {"id": "me/lib", "path": "mods/lib", "on": true},
             {"id": "local/bad", "path": "mods/bad", "on": true},
             {"id": "me/code", "path": "mods/code", "on": false},
             {"id": "local/old", "path": "mods/old", "on": true}]}"#,
    );
    let a = format!("{:08x}", api::loader::fnv32(b"PATCHaEOF"));
    s.write(
        "version/builds/default/exefs_patches.txt",
        format!("# mod\tfile\tfnv\tkind\tnote\nlocal/old\ta.ips\t{a}\tcode\t\n"),
    );
    let mut b = FakeBuilder::new(name);
    b.profile_dir = Some(s.path().join("profile"));
    b.version_dir = Some(s.path().join("version"));
    b.output = OutputMode::Json;
    (s, b)
}

/// A command's JSON document's result, the command having succeeded.
fn result(b: &FakeBuilder, args: &[&str]) -> Value {
    let (r, text) = b.run(args);
    assert!(r.is_ok(), "{args:?}: {text}");
    let doc: Value = serde_json::from_str(text.trim()).expect("one JSON document");
    assert_eq!(doc["ok"], true);
    doc["result"].clone()
}

fn by_id<'a>(mods: &'a Value, id: &str) -> &'a Value {
    mods["mods"].as_array().unwrap().iter().find(|m| m["id"] == id).unwrap_or_else(|| panic!("{id} in {mods}"))
}

/// A launcher's steps for an emulator mod's code, on what `installed` says alone: a warning to show, the permissions
/// listed, 64 hex digits to name to `allow --yes`, and nothing left to ask after.
#[test]
fn a_launcher_accepts_an_emulator_mods_code_from_what_installed_says() {
    let (_s, b) = fixture("state-plain-allow");
    let row = by_id(&result(&b, &["installed"]), "local/old").clone();
    assert_eq!((row["kind"].as_str(), row["trust"]["asks"].as_bool()), (Some("files"), Some(true)), "{row}");
    assert!(row["warning"].as_str().is_some_and(|w| !w.is_empty()), "{row}");
    assert!(row["trust"]["unsafe"]["required"].is_array(), "{row}");
    let hash = row["sha256"].as_str().expect("a hash to name");
    assert!(hash.len() == 64 && hash.bytes().all(|c| c.is_ascii_hexdigit()), "{hash}");
    let _ = result(&b, &["allow", "local/old", "--yes", "--sha256", hash]);
    let row = by_id(&result(&b, &["installed"]), "local/old").clone();
    assert_eq!(row["trust"]["asks"], false, "{row}");
}

#[test]
fn installed_shows_every_mod_as_the_game_reads_it() {
    let (_s, b) = fixture("state-installed");
    let r = result(&b, &["installed"]);
    assert_eq!(r["format"], 1);
    assert_eq!(r["game"]["stamp"], Value::Null, "no code mod is taken");
    assert_eq!(r["game"]["built"], true, "builds/default, the default build, is there");
    assert!(r["game"]["folder"].as_str().is_some_and(|f| f.ends_with("default")));
    let good = by_id(&r, "me/good");
    assert_eq!(good["kind"], "manual");
    assert_eq!(good["on"], true);
    assert_eq!(good["path"], "mods/good");
    let m = &good["manifest"];
    assert_eq!(
        (m["name"].as_str(), m["author"].as_str(), m["licence"].as_str()),
        (Some("Good"), Some("Me"), Some("MIT"))
    );
    assert_eq!(m["dependencies"][0], json!({"kind": "required", "id": "me/lib", "range": ">= 2.0.0"}));
    assert_eq!(m["switch"]["enabled"], "player");
    assert_eq!(good["state"], "not-loaded", "its dependency loads at a version it does not take");
    assert_eq!(good["manifest_problem"], Value::Null);

    let bad = by_id(&r, "local/bad");
    assert_eq!(bad["state"], "broken");
    assert_eq!(bad["manifest"], Value::Null);
    assert_eq!(bad["manifest_problem"]["field"], "version");

    let code = by_id(&r, "me/code");
    assert!(code["code_hash"].as_str().is_some_and(|h| !h.is_empty()));
    assert_eq!(code["trust"]["accepted"], false);
    assert_eq!(code["trust"]["asks"], true);
    assert_eq!(code["trust"]["unsafe"]["missing"], json!(["memory.read"]));
    assert!(code["warning"].as_str().is_some_and(|w| w.contains("brings code of its own")), "{code}");
    assert_eq!(code["build"]["code"], "asks");

    let old = by_id(&r, "local/old");
    assert_eq!(old["kind"], "files");
    assert_eq!(old["build"]["exefs"]["files"], 2);
    assert_eq!(old["build"]["exefs"]["built"], 1);
    assert_eq!(old["build"]["exefs"]["waiting"], 1);
    assert_eq!(old["build"]["needs_build"], true);
    assert_eq!(
        old["content"],
        json!({"romfs_files": 2, "romfs_more": false, "cheats": 2, "exefs_patches": 2, "modules": 0})
    );
    assert_eq!(old["in_profile"], true);
    assert_eq!(r["skipped"], json!([{"path": "mods/-skip", "why": "its name starts with -: left out"}]));
    assert_eq!(r["list"]["state"], "profile");
    assert_eq!(r["list"]["old_lists"], json!(["longshot_mods.txt"]));

    // (the built-in mods are there too, Longshot's own, with the full manifest of their mod.toml)
    let natives: Vec<&Value> = r["mods"].as_array().unwrap().iter().filter(|m| m["native"] == true).collect();
    assert!(!natives.is_empty());
    for n in natives {
        assert_eq!(n["kind"], "system");
        assert_eq!(n["manifest"]["switch"]["system"], true, "{n}");
        assert_eq!(n["trust"]["accepted"], true);
        assert_eq!(n["in_profile"], false, "the fixture's profile.json names no system mod");
    }
}

/// A built profile lists Longshot's script built-in mods too (Progress, Menu, FPS counter...), as the game reads them:
/// from the program, with no `system_mods/` in the game folder. Each once, with its manifest, neither `missing` nor
/// `not-built`: a launcher's Mods page shows what `installed` lists. (The fixture has mods of the player's, so every
/// one of the table's is read, `mod-inspector`'s "with-mods" too.)
#[test]
fn installed_on_a_built_profile_lists_the_script_built_in_mods() {
    let (_s, b) = fixture("state-installed-script-systems");
    let r = result(&b, &["installed"]);
    assert_eq!(r["game"]["built"], true, "builds/default is there");
    let mods = r["mods"].as_array().unwrap();
    let table = api::system::table();
    assert!(table.mods.iter().any(|e| e.name.as_ref() == "progress"), "the player's report: Progress");
    for e in table.mods.iter() {
        let id = format!("system/{}", e.name);
        let rows: Vec<&Value> = mods.iter().filter(|m| m["id"] == id.as_str()).collect();
        assert_eq!(rows.len(), 1, "{id} is listed once, not {} times", rows.len());
        let m = rows[0];
        assert_eq!(
            (m["kind"].as_str(), m["system"].as_bool(), m["native"].as_bool()),
            (Some("system"), Some(true), Some(false)),
            "{m}"
        );
        assert_eq!(m["manifest"]["id"], id.as_str(), "its mod.toml, read from the program: {m}");
        assert!(m["version"].is_string(), "{m}");
        assert!(!matches!(m["state"].as_str(), Some("missing" | "not-built" | "broken")), "{m}");
        assert_eq!(m["required"], e.required, "{m}");
        assert_eq!(m["in_profile"], false, "the fixture's profile.json names no system mod");
    }
}

#[test]
fn installed_says_an_observe_only_mod_asks_nothing_and_has_no_warning() {
    let (s, b) = fixture("state-observe");
    s.write(
        "profile/mods/watch/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/watch", "name": "Watch", "version": "1.0.0", "permissions": ["hooks.observe"]}"#,
        ),
    );
    s.write("profile/mods/watch/sites.toml", "format = 1\n[[site]]\nsite = \"player.lifeHit\"\n");
    s.write(
        "profile/mods/change/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/change", "name": "Change", "version": "1.0.0", "permissions": ["hooks.change"]}"#,
        ),
    );
    s.write("profile/mods/change/sites.toml", "format = 1\n[[site]]\nsite = \"player.lifeHit\"\n");
    let r = result(&b, &["installed"]);
    let watch = by_id(&r, "me/watch");
    assert_eq!(
        (&watch["trust"]["accepted"], &watch["trust"]["asks"], &watch["trust"]["observe_only"]),
        (&json!(true), &json!(false), &json!(true)),
        "{watch}"
    );
    assert_eq!(watch["warning"], Value::Null, "no warning: {watch}");
    assert_ne!(watch["build"]["code"], "asks");
    let change = by_id(&r, "me/change");
    assert_eq!((&change["trust"]["asks"], &change["trust"]["observe_only"]), (&json!(true), &json!(false)));
    assert!(change["warning"].as_str().is_some_and(|w| w.contains("changes the game's code")), "{change}");
    // (its sites are in the stamp the next start would want built, with no acceptance)
    assert!(r["game"]["stamp"].is_string(), "{}", r["game"]);
}

#[test]
fn installed_writes_nothing() {
    let (s, b) = fixture("state-ro");
    let before = std::fs::read(s.path().join("profile/profile.json")).unwrap();
    let _ = result(&b, &["installed"]);
    let _ = result(&b, &["resolve"]);
    let _ = result(&b, &["build-state"]);
    assert_eq!(std::fs::read(s.path().join("profile/profile.json")).unwrap(), before);
    assert!(!s.path().join("profile/settings").exists());
    assert!(!s.path().join("version/builds/default/modcache").exists());
}

#[test]
fn resolve_says_what_loads_and_why_not() {
    let (_s, b) = fixture("state-resolve");
    let r = result(&b, &["resolve"]);
    assert_eq!(r["format"], 1);
    let order: Vec<&str> = r["order"].as_array().unwrap().iter().filter_map(Value::as_str).collect();
    assert!(order.contains(&"me/lib") && !order.contains(&"me/good"), "{order:?}");
    let off = r["off"].as_array().unwrap();
    let good = off.iter().find(|o| o["id"] == "me/good").expect("me/good is off");
    assert_eq!(good["reason"], "dependency-version");
    assert_eq!(good["other"], "me/lib");
    assert!(good["text"].as_str().is_some_and(|t| !t.is_empty()));
    let bad = off.iter().find(|o| o["id"] == "local/bad").expect("local/bad is off");
    assert_eq!(bad["reason"], "broken");
    assert!(!off.iter().any(|o| o["id"] == "me/code"), "a mod that is off is not among them");
    assert_eq!(
        r["needs"]["me/good"],
        json!([
            {"dep": {"kind": "required", "id": "me/lib", "range": ">= 2.0.0"}, "state": "wrong-version", "have": "1.0.0"},
            {"dep": {"kind": "optional", "id": "me/opt", "range": "*"}, "state": "missing", "have": null},
        ])
    );
}

#[test]
fn build_state_lists_the_patches_built_and_waiting() {
    let (_s, b) = fixture("state-build");
    let r = result(&b, &["build-state"]);
    assert_eq!(r["format"], 1);
    let old = by_id(&r, "local/old");
    assert_eq!((old["exefs"]["built"].as_u64(), old["exefs"]["waiting"].as_u64()), (Some(1), Some(1)));
    assert_eq!(old["on"], true);
    let code = by_id(&r, "me/code");
    assert_eq!(code["code"], "asks");
    assert!(r["rebuild"].is_array());
}

#[test]
fn settings_are_shown_and_changed_as_the_mods_tab_does() {
    let (s, b) = fixture("state-settings");
    let user = s.path().join("user").to_string_lossy().into_owned();
    let r = result(&b, &["settings", "me/good", "--user", &user]);
    assert_eq!(r["format"], 1);
    assert_eq!(r["version"], "1.2.0");
    let speed = &r["settings"][0];
    assert_eq!((speed["id"].as_str(), speed["store"].as_str()), (Some("speed"), Some("profile")));
    assert_eq!(speed["value"], 3);
    assert_eq!(speed["is_default"], true);
    assert_eq!(speed["defaultText"], "3 (normal)");
    assert_eq!(speed["place"]["tab"], "gameplay");
    assert_eq!(r["settings"][2]["editable"], false, "a save's setting is the game's");

    let r = result(&b, &["settings", "me/good", "--user", &user, "--set", "speed=7", "--set", "zoom=true"]);
    assert_eq!(r["changed"], json!(["speed", "zoom"]));
    assert_eq!(r["settings"][0]["value"], 7);
    assert_eq!(r["settings"][1]["value"], true);
    let file: toml::Table =
        std::fs::read_to_string(s.path().join("profile/settings/settings.toml")).unwrap().parse().unwrap();
    assert_eq!(
        file["me/good"]["zoom"].as_integer(),
        Some(1),
        "an options setting is its line, under its mod, in settings.toml"
    );
    let store = std::fs::read_dir(s.path().join("user/modstore/profile")).unwrap().next().unwrap().unwrap().path();
    let text = std::fs::read_to_string(store.join("me~good+settings.json")).unwrap();
    assert!(text.contains("\"speed\":7"), "{text}");

    let r = result(&b, &["settings", "me/good", "--user", &user, "--reset", "speed"]);
    assert_eq!(r["settings"][0]["value"], 3);
    assert_eq!(r["settings"][0]["is_default"], true);
    assert_eq!(r["settings"][1]["value"], true, "only the key named");

    // (a choice: its value is the option's index, its text the option's label; --set takes the index)
    assert_eq!((r["settings"][3]["value"].as_u64(), r["settings"][3]["text"].as_str()), (Some(0), Some("Calm")));
    let r = result(&b, &["settings", "me/good", "--user", &user, "--set", "mode=1"]);
    assert_eq!((r["settings"][3]["value"].as_u64(), r["settings"][3]["text"].as_str()), (Some(1), Some("Wild")));
    let (e, _) = b.run(&["settings", "me/good", "--user", &user, "--set", "mode=Wild"]);
    assert!(e.is_err(), "an option's label is not its value");

    // (--reset with no key: every setting it changes back, a save's and a run's left to the game, not a refusal)
    let r = result(&b, &["settings", "me/good", "--user", &user, "--reset"]);
    assert_eq!(r["settings"][1]["value"], false, "{r}");
    assert_eq!(r["settings"][3]["value"], 0, "{r}");
    let changed = r["changed"].as_array().unwrap();
    assert!(
        changed.contains(&json!("zoom")) && !changed.contains(&json!("lap")) && !changed.contains(&json!("dash")),
        "{r}"
    );
}

#[test]
fn making_a_pack_from_a_profile_takes_member_settings_without_their_other_data() {
    let (s, b) = fixture("state-pack-copy");
    let user = s.path().join("user");
    let p = s.path().join("profile");
    let stage = s.path().join("stage");
    let user_path = user.to_str().unwrap();
    result(&b, &["settings", "me/good", "--user", user_path, "--set", "speed=7"]);
    s.write("user/modstore/global/me~good+settings.json", "global");
    s.write("user/modstore/global/me~good.json", "private");
    s.write("user/modstore/global/me~other+settings.json", "other");
    super::pack_settings::copy_from(&user, &p, &stage, ["me/good".to_owned()].into_iter()).unwrap();
    assert!(stage.join("modstore/profile/default/me~good+settings.json").exists());
    assert!(stage.join("modstore/global/me~good+settings.json").exists());
    assert!(!stage.join("modstore/global/me~good.json").exists());
    assert!(!stage.join("modstore/global/me~other+settings.json").exists());
}

#[test]
fn pack_settings_keep_overrides_private_and_reset_to_the_current_release() {
    let (s, mut b) = fixture("state-pack");
    let pack = s.path().join("profile/modpacks/local.test");
    s.write("profile/modpacks/local.test/modpack.json", r#"{"v":1}"#);
    std::fs::rename(s.path().join("profile/mods"), pack.join("mods")).unwrap();
    std::fs::copy(s.path().join("profile/profile.json"), pack.join("profile.json")).unwrap();
    b.profile_dir = Some(pack.clone());
    let parent = "[\"me/good\"]\nzoom = false\n";
    s.write("profile/settings/settings.toml", parent);
    let release = "profile/modpacks/local.test/release/settings.toml";
    s.write(release, "[\"me/good\"]\nspeed=6\nzoom=true\nmode=\"Wild\"\n[lines]\nzoom=false\n");
    let user = s.path().join("user").to_string_lossy().into_owned();
    let settings = |args: &[&str]| {
        let mut all = vec!["settings", "me/good", "--user", user.as_str()];
        all.extend_from_slice(args);
        result(&b, &all)["settings"].clone()
    };
    let rows = settings(&[]);
    assert_eq!(rows[0]["value"], 6);
    assert_eq!(rows[1]["value"], true);
    assert_eq!(rows[3]["value"], 1);
    assert!(!pack.join("settings/settings.toml").exists(), "a preset is not a saved override");
    settings(&["--set", "speed=7", "--set", "zoom=false"]);
    let private = pack.join("settings/settings.toml");
    let file: toml::Table = std::fs::read_to_string(&private).unwrap().parse().unwrap();
    assert_eq!(file["me/good"]["zoom"].as_bool(), Some(false));
    assert!(pack.join("modstore/profile/default/me~good+settings.json").exists());
    let m = api::manifest::parse_toml(
        &std::fs::read(pack.join("mods/good/mod.toml")).unwrap(),
        api::manifest::Reader::Player,
    )
    .unwrap();
    let export = super::pack_presets(&pack, &[m], file).unwrap();
    assert_eq!(export["me/good"]["speed"].as_integer(), Some(7), "explicit export includes scoped settings");
    assert!(export["me/good"].get("zoom").is_none(), "export omits defaults");
    s.write(release, "[\"me/good\"]\nspeed=8\nzoom=true\nmode=12\n");
    let rows = settings(&[]);
    assert_eq!(rows[0]["value"], 7);
    assert_eq!(rows[1]["value"], false);
    assert_eq!(rows[3]["value"], 0, "an invalid preset falls through to the mod default");
    let rows = settings(&["--reset", "speed", "zoom"]);
    assert_eq!(rows[0]["value"], 8);
    assert_eq!(rows[1]["value"], true);
    assert!(!std::fs::read_to_string(private).unwrap().contains("zoom"));
    assert_eq!(std::fs::read_to_string(s.path().join("profile/settings/settings.toml")).unwrap(), parent);
    assert!(!s.path().join("user/modstore").exists());
}

/// A launcher shows a slider's value as the game's row does, so the settings give its `displayScale` beside its
/// unscaled `min`, `max` and `step`, and its `text` shows the value scaled.
#[test]
fn settings_give_a_slider_s_display_scale() {
    let (s, b) = fixture("state-settings-scaled");
    s.write(
        "profile/mods/scaled/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/scaled", "name": "Scaled", "version": "1.0.0",
            "settings": [{"id": "rate", "type": "slider", "label": "Rate", "min": 5, "max": 40, "default": 15,
                          "unit": "x", "displayScale": 0.1}]}"#,
        ),
    );
    let user = s.path().join("user").to_string_lossy().into_owned();
    let r = result(&b, &["settings", "me/scaled", "--user", &user]);
    let rate = &r["settings"][0];
    assert_eq!(rate["displayScale"].as_f64(), Some(0.1));
    assert_eq!((rate["min"].as_f64(), rate["max"].as_f64(), rate["step"].as_f64()), (Some(5.0), Some(40.0), Some(1.0)));
    assert_eq!((rate["value"].as_f64(), rate["text"].as_str()), (Some(15.0), Some("1.5x")));
    let r = result(&b, &["settings", "me/scaled", "--user", &user, "--set", "rate=20"]);
    assert_eq!((r["settings"][0]["value"].as_f64(), r["settings"][0]["text"].as_str()), (Some(20.0), Some("2.0x")));
    let r = result(&b, &["settings", "me/good", "--user", &user]);
    assert_eq!(r["settings"][0].get("displayScale"), Some(&Value::Null), "a slider with none: null");
}

/// A launcher lays a mod's page out from `mod settings`: each setting's `group` (a tab), `developer` (a developer's or a
/// test's row) and `experimental` (a badge), `null` and `false` when it has none.
#[test]
fn settings_give_a_rows_layout() {
    let (s, b) = fixture("state-settings-layout");
    s.write(
        "profile/mods/laid/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/laid", "name": "Laid out", "version": "1.0.0",
            "settings": [{"id": "doors", "type": "toggle", "label": "Doors", "group": "World", "experimental": true},
                         {"id": "plan", "type": "number", "label": "Plan", "group": "World", "developer": true},
                         {"id": "fast", "type": "toggle", "label": "Fast"}]}"#,
        ),
    );
    let user = s.path().join("user").to_string_lossy().into_owned();
    let r = result(&b, &["settings", "me/laid", "--user", &user]);
    let rows = &r["settings"];
    let layout = |i: usize| (rows[i]["group"].clone(), rows[i]["developer"].clone(), rows[i]["experimental"].clone());
    assert_eq!(layout(0), (Value::from("World"), Value::from(false), Value::from(true)));
    assert_eq!(layout(1), (Value::from("World"), Value::from(true), Value::from(false)));
    assert_eq!(layout(2), (Value::Null, Value::from(false), Value::from(false)));
    assert_eq!((rows[2]["heading"].clone(), rows[2]["readOnly"].clone()), (Value::Null, Value::from(false)));
}

/// A row's `heading` and `readOnly` reach a launcher; a read-only row is no row the player edits: `editable` false, and
/// a `--set` of it refused (the mod writes it).
#[test]
fn settings_give_a_rows_heading_and_refuse_a_read_only_rows_change() {
    let (s, b) = fixture("state-settings-read-only");
    s.write(
        "profile/mods/laid/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/laid", "name": "Laid out", "version": "1.0.0",
            "settings": [{"id": "paste", "type": "text", "label": "Paste", "group": "Seed", "heading": "Share"},
                         {"id": "before", "type": "text", "label": "Before", "group": "Seed", "heading": "Share",
                          "readOnly": true}]}"#,
        ),
    );
    let user = s.path().join("user").to_string_lossy().into_owned();
    let r = result(&b, &["settings", "me/laid", "--user", &user]);
    let rows = &r["settings"];
    assert_eq!((rows[0]["heading"].clone(), rows[0]["readOnly"].clone()), (Value::from("Share"), Value::from(false)));
    assert_eq!((rows[1]["readOnly"].clone(), rows[1]["editable"].clone()), (Value::from(true), Value::from(false)));
    assert_eq!(rows[0]["editable"], Value::from(true));
    let (r, text) = b.run(&["settings", "me/laid", "--user", &user, "--set", "before=x"]);
    assert!(r.is_err(), "{text}");
    let doc: Value = serde_json::from_str(text.trim()).unwrap();
    assert_eq!(doc["error"]["code"], "refused", "{text}");
}

/// A launcher shows what a preset fills in: `mod settings` gives each row's `presetValues` (the preset setting and the
/// value under each of its options by label), `null` for a row with none.
#[test]
fn settings_give_a_rows_preset_values() {
    let (s, b) = fixture("state-settings-presets");
    s.write(
        "profile/mods/preset/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/preset", "name": "Preset", "version": "1.0.0",
            "settings": [{"id": "preset", "type": "choice", "label": "Preset", "options": ["Custom", "Beginner"]},
                         {"id": "doors", "type": "toggle", "label": "Doors",
                          "presetValues": {"setting": "preset", "values": {"Beginner": true}}}]}"#,
        ),
    );
    let user = s.path().join("user").to_string_lossy().into_owned();
    let r = result(&b, &["settings", "me/preset", "--user", &user]);
    let rows = &r["settings"];
    assert_eq!(rows[0]["presetValues"], Value::Null);
    assert_eq!(rows[1]["presetValues"]["setting"], "preset");
    assert!(rows[1]["presetValues"].get("why").is_none(), "no reason: nothing is locked");
    assert_eq!(rows[0]["presetChanged"], Value::from(false));
    assert_eq!(rows[1]["presetValues"]["values"]["Beginner"], Value::from(true));
}

/// A preset's `--set` fills its rows in, as the game's Mods tab does; every row stays editable, a row changed after
/// makes the preset's row `presetChanged`, and Custom brings the player's own values back.
#[test]
fn settings_fill_in_a_presets_rows_and_bring_customs_back() {
    let (s, b) = fixture("state-settings-preset-fill");
    s.write(
        "profile/mods/preset/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/preset", "name": "Preset", "version": "1.0.0",
            "settings": [{"id": "preset", "type": "choice", "label": "Preset", "options": ["Custom", "Beginner"]},
                         {"id": "doors", "type": "toggle", "label": "Doors",
                          "presetValues": {"setting": "preset", "values": {"Beginner": true}}}]}"#,
        ),
    );
    let user = s.path().join("user").to_string_lossy().into_owned();
    let set = |what: &str| result(&b, &["settings", "me/preset", "--user", &user, "--set", what]);
    let doors = |r: &Value| (r["settings"][1]["value"].clone(), r["settings"][1]["editable"].clone());
    let changed = |r: &Value| r["settings"][0]["presetChanged"].clone();
    set("doors=false");
    let r = set("preset=1");
    assert_eq!(doors(&r), (Value::from(true), Value::from(true)), "Beginner's value, still editable");
    assert_eq!(changed(&r), Value::from(false));
    let r = set("doors=false");
    assert_eq!(doors(&r), (Value::from(false), Value::from(true)), "the player's change taken");
    assert_eq!(changed(&r), Value::from(true), "Beginner (changed)");
    let r = set("preset=1");
    assert_eq!((doors(&r).0, changed(&r)), (Value::from(true), Value::from(false)), "Beginner again: its values");
    set("doors=true");
    let r = set("preset=0");
    assert_eq!(doors(&r).0, Value::from(false), "Custom: the player's own value from before Beginner");
}

/// The mod with an options-file preset (Custom, Beginner) setting `hearts` (Beginner: 10).
fn options_preset_mod(s: &Scratch) {
    s.write(
        "profile/mods/preset/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/preset", "name": "Preset", "version": "1.0.0",
            "settings": [{"id": "preset", "type": "choice", "label": "Preset", "options": ["Custom", "Beginner"],
                          "store": "options"},
                         {"id": "hearts", "type": "slider", "label": "Hearts", "min": 1, "max": 20, "store": "options",
                          "presetValues": {"setting": "preset", "values": {"Beginner": 10}}}]}"#,
        ),
    );
}

/// The options file `mod settings` writes: the one holding `key`.
fn options_file_with(dir: &std::path::Path, key: &str) -> std::path::PathBuf {
    let mut todo = vec![dir.to_path_buf()];
    while let Some(d) = todo.pop() {
        for e in std::fs::read_dir(&d).unwrap().flatten() {
            let p = e.path();
            if p.is_dir() {
                todo.push(p);
            } else if p.file_name().is_some_and(|n| n == "settings.toml")
                && std::fs::read_to_string(&p).is_ok_and(|t| t.contains(key))
            {
                return p;
            }
        }
    }
    panic!("no settings.toml holds {key}")
}

/// Custom's values of rows kept in the options file are kept there too, beside them, written with them: the mod's
/// settings store (another file) is not needed, and one that cannot be written loses none of them.
#[test]
fn settings_keep_customs_values_of_the_options_file_in_it() {
    let (s, b) = fixture("state-settings-preset-in-options");
    options_preset_mod(&s);
    let user = s.path().join("user").to_string_lossy().into_owned();
    let set = |what: &str| b.run(&["settings", "me/preset", "--user", &user, "--set", what]).0;
    let hearts = || result(&b, &["settings", "me/preset", "--user", &user])["settings"][1]["value"].clone();
    set("hearts=5").unwrap();
    s.write("user/modstore", "a file, where the folder goes");
    set("preset=1").unwrap();
    assert_eq!(hearts(), 10);
    set("preset=0").unwrap();
    assert_eq!(hearts(), 5, "Custom's own");
}

/// A reset of every key whose options file cannot be written leaves Custom's values with the preset and the rows that
/// stay on the disk: the next Custom still brings them back.
#[test]
fn settings_a_reset_that_cannot_be_written_keeps_customs_values() {
    let (s, b) = fixture("state-settings-preset-reset-unwritten");
    options_preset_mod(&s);
    let user = s.path().join("user").to_string_lossy().into_owned();
    let run = |args: &[&str]| {
        let mut all = vec!["settings", "me/preset", "--user", user.as_str()];
        all.extend_from_slice(args);
        b.run(&all).0
    };
    run(&["--set", "hearts=5"]).unwrap();
    run(&["--set", "preset=1"]).unwrap();
    let file = options_file_with(s.path(), "hearts");
    let mut perms = std::fs::metadata(&file).unwrap().permissions();
    perms.set_readonly(true);
    std::fs::set_permissions(&file, perms.clone()).unwrap();
    // (as root a read-only file still takes a write: nothing to check then)
    let held = std::fs::OpenOptions::new().write(true).open(&file).is_err();
    if held {
        assert!(run(&["--reset"]).is_err(), "said to the launcher");
    }
    #[allow(clippy::permissions_set_readonly_false, reason = "the test's own file, writable again")]
    perms.set_readonly(false);
    std::fs::set_permissions(&file, perms).unwrap();
    run(&["--set", "preset=0"]).unwrap();
    let r = result(&b, &["settings", "me/preset", "--user", &user]);
    assert_eq!(r["settings"][1]["value"], 5, "Custom's own: {r}");
}

/// A reset of every key leaves every row at its default whatever order the manifest declares the preset and its rows
/// in (the preset is reset first: its own reset puts Custom's values back), and forgets Custom's values.
#[test]
fn settings_reset_every_key_to_its_default_whatever_the_presets_place() {
    for (n, preset_first) in [(0, true), (1, false)] {
        let (s, b) = fixture(&format!("state-settings-preset-reset-{n}"));
        let preset = r#"{"id": "preset", "type": "choice", "label": "Preset", "options": ["Custom", "Beginner"]}"#;
        let doors = r#"{"id": "doors", "type": "toggle", "label": "Doors",
                       "presetValues": {"setting": "preset", "values": {"Beginner": false}}}"#;
        let list = if preset_first { format!("{preset}, {doors}") } else { format!("{doors}, {preset}") };
        s.write(
            "profile/mods/preset/mod.toml",
            crate::testing::toml_of(&format!(
                r#"{{"id": "me/preset", "name": "Preset", "version": "1.0.0", "settings": [{list}]}}"#
            )),
        );
        let user = s.path().join("user").to_string_lossy().into_owned();
        let run = |args: &[&str]| {
            let mut all = vec!["settings", "me/preset", "--user", user.as_str()];
            all.extend_from_slice(args);
            result(&b, &all)
        };
        run(&["--set", "doors=true"]);
        run(&["--set", "preset=1"]);
        let r = run(&["--reset"]);
        let value = |r: &Value, id: &str| {
            let row = r["settings"].as_array().unwrap().iter().find(|s| s["id"] == id).unwrap().clone();
            (row["value"].clone(), row["is_default"].clone())
        };
        assert_eq!(value(&r, "doors"), (Value::from(false), Value::from(true)), "preset first: {preset_first}");
        assert_eq!(value(&r, "preset"), (Value::from(0), Value::from(true)), "preset first: {preset_first}");
    }
    // (Custom's values forgotten: under a preset that is the default, Custom chosen after the reset has none to bring)
    let (s, b) = fixture("state-settings-preset-reset-forgets");
    s.write(
        "profile/mods/preset/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/preset", "name": "Preset", "version": "1.0.0",
            "settings": [{"id": "preset", "type": "choice", "label": "Preset", "options": ["Custom", "Beginner"],
                          "default": 1},
                         {"id": "doors", "type": "toggle", "label": "Doors",
                          "presetValues": {"setting": "preset", "values": {"Beginner": false}}}]}"#,
        ),
    );
    let user = s.path().join("user").to_string_lossy().into_owned();
    let run = |args: &[&str]| {
        let mut all = vec!["settings", "me/preset", "--user", user.as_str()];
        all.extend_from_slice(args);
        result(&b, &all)
    };
    run(&["--set", "preset=0"]);
    run(&["--set", "doors=true"]);
    run(&["--set", "preset=1"]);
    run(&["--reset"]);
    let r = run(&["--set", "preset=0"]);
    assert_eq!(r["settings"][1]["value"], Value::from(false), "nothing remembered from before the reset");
}

/// A read-only row's stored value (the mod's own, written while it was an ordinary row here) is the mod's to change: a
/// named `--reset` of it is refused, and a bare `--reset` puts back the ordinary rows and leaves it.
#[test]
fn settings_reset_leaves_a_read_only_rows_value_and_refuse_to_reset_it_by_name() {
    let (s, b) = fixture("state-settings-read-only-reset");
    let manifest = |read_only: bool| {
        crate::testing::toml_of(&format!(
            r#"{{"id": "me/laid", "name": "Laid out", "version": "1.0.0",
            "settings": [{{"id": "seed", "type": "text", "label": "Seed", "default": "", "readOnly": {read_only}}},
                         {{"id": "note", "type": "text", "label": "Note", "default": ""}}]}}"#
        ))
    };
    let user = s.path().join("user").to_string_lossy().into_owned();
    s.write("profile/mods/laid/mod.toml", manifest(false));
    for kv in ["seed=abc", "note=hi"] {
        let _ = result(&b, &["settings", "me/laid", "--user", &user, "--set", kv]);
    }
    s.write("profile/mods/laid/mod.toml", manifest(true));
    let (r, text) = b.run(&["settings", "me/laid", "--user", &user, "--reset", "seed"]);
    assert!(r.is_err(), "{text}");
    let doc: Value = serde_json::from_str(text.trim()).unwrap();
    assert_eq!(doc["error"]["code"], "refused", "{text}");
    let r = result(&b, &["settings", "me/laid", "--user", &user, "--reset"]);
    let rows = &r["settings"];
    assert_eq!((rows[0]["value"].as_str(), rows[0]["is_default"].as_bool()), (Some("abc"), Some(false)), "{r}");
    assert_eq!((rows[1]["value"].as_str(), rows[1]["is_default"].as_bool()), (Some(""), Some(true)), "{r}");
    let changed = r["changed"].as_array().unwrap();
    assert!(changed.contains(&json!("note")) && !changed.contains(&json!("seed")), "{r}");
}

#[test]
fn settings_refuse_what_the_game_would_not_take() {
    let (s, b) = fixture("state-settings-refused");
    let user = s.path().join("user").to_string_lossy().into_owned();
    let code = |args: &[&str]| {
        let mut all = vec!["settings", "me/good", "--user", user.as_str()];
        all.extend_from_slice(args);
        let (r, text) = b.run(&all);
        let doc: Value = serde_json::from_str(text.trim()).unwrap();
        assert!(r.is_err(), "{text}");
        doc["error"]["code"].as_str().unwrap().to_owned()
    };
    assert_eq!(code(&["--set", "speed=99"]), "bad_args");
    assert_eq!(code(&["--set", "nope=1"]), "not_found");
    assert_eq!(code(&["--set", "lap=true"]), "refused");
    let (r, _) = b.run(&["settings", "me/nope"]);
    assert!(r.is_err());
    assert!(!s.path().join("profile/settings").exists(), "a refusal writes nothing");
}

#[test]
fn settings_refuse_while_the_game_runs_for_the_profile() {
    let (s, b) = fixture("state-settings-running");
    let user = s.path().join("user").to_string_lossy().into_owned();
    let profile = s.path().join("profile");
    let _held = build_base::lock::ProfileLock::take(&profile).unwrap().expect("held");
    // (a lock this process holds reads as held to a second open of it on Linux and Windows alike: flock is per file
    // description)
    if build_base::lock::ProfileLock::held(&profile) {
        let (r, text) = b.run(&["settings", "me/good", "--user", &user, "--set", "speed=5"]);
        assert!(r.is_err(), "{text}");
        assert!(text.contains("game_running"), "{text}");
    }
    let _ = result(&b, &["settings", "me/good", "--user", &user]);
}

#[test]
fn the_user_folder_is_the_games() {
    let env = |pairs: &'static [(&'static str, &'static str)]| {
        move |k: &str| pairs.iter().find(|(n, _)| *n == k).map(|(_, v)| (*v).to_owned())
    };
    if cfg!(windows) {
        assert_eq!(super::user_dir(env(&[("APPDATA", r"C:\A")])), Some(std::path::PathBuf::from(r"C:\A\Longshot")));
    } else {
        assert_eq!(super::user_dir(env(&[("XDG_DATA_HOME", "/x"), ("HOME", "/h")])), Some("/x/longshot".into()));
        assert_eq!(super::user_dir(env(&[("HOME", "/h")])), Some("/h/.local/share/longshot".into()));
        assert_eq!(super::user_dir(env(&[])), None);
    }
}

#[test]
fn resolve_previews_switches_and_writes_nothing() {
    let (s, b) = fixture("state-resolve-preview");
    s.write(
        "profile/mods/lib2/mod.toml",
        crate::testing::toml_of(r#"{"id": "me/lib2", "name": "Lib2", "version": "2.1.0"}"#),
    );
    s.write(
        "profile/mods/needer/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/needer", "name": "Needer", "version": "1.0.0", "dependencies": ["me/lib2 >= 2.0.0"]}"#,
        ),
    );
    let before = std::fs::read(s.path().join("profile/profile.json")).unwrap();
    // (me/needer and me/lib2 are not in the list: off; switched on together, both load, lib2 first)
    let r = result(&b, &["resolve", "--on", "me/needer", "--on", "me/lib2", "--off", "me/lib"]);
    assert_eq!(
        r["switched"],
        json!([{"id": "me/needer", "on": true}, {"id": "me/lib2", "on": true}, {"id": "me/lib", "on": false}])
    );
    let order: Vec<&str> = r["order"].as_array().unwrap().iter().filter_map(Value::as_str).collect();
    let (lib2, needer) = (order.iter().position(|i| *i == "me/lib2"), order.iter().position(|i| *i == "me/needer"));
    assert!(lib2.is_some() && needer.is_some() && lib2 < needer, "{order:?}");
    assert!(!order.contains(&"me/lib"), "switched off: {order:?}");
    let good = r["off"].as_array().unwrap().iter().find(|o| o["id"] == "me/good").expect("me/good is off");
    assert_eq!(good["reason"], "dependency-disabled", "its dependency, switched off");
    assert_eq!(r["needs"]["me/needer"][0]["state"], "loads");
    // (needer alone: its dependency is off)
    let r = result(&b, &["resolve", "--on", "me/needer"]);
    assert_eq!(r["needs"]["me/needer"][0]["state"], "off");
    assert_eq!(std::fs::read(s.path().join("profile/profile.json")).unwrap(), before, "nothing written");
    let (e, _) = b.run(&["resolve", "--on", "me/x", "--off", "me/x"]);
    assert!(matches!(e, Err(crate::Error::Usage(_))));
}

#[test]
fn the_installed_operation_is_the_same_document() {
    let (_s, b) = fixture("state-installed-op");
    let cli = result(&b, &["installed"]);
    let op = b.with(|cx| crate::cmd::install::perform(cx, crate::ops::Op::Installed(Default::default()))).unwrap();
    assert_eq!(op["format"], 1);
    assert_eq!(op["mods"], cli["mods"]);
}

/// A profile not set up yet: its `profile.json` names no game files, and the version folder has no build.
fn not_set_up(name: &str) -> (Scratch, FakeBuilder) {
    let s = Scratch::new(name);
    s.write("profile/profile.json", r#"{"v": 1, "name": "Test", "mods": []}"#);
    s.write("profile/mods/local~demo/romfs/a.txt", "x");
    std::fs::create_dir_all(s.path().join("version")).unwrap();
    let mut b = FakeBuilder::new(name);
    b.profile_dir = Some(s.path().join("profile"));
    b.version_dir = Some(s.path().join("version"));
    b.output = OutputMode::Json;
    (s, b)
}

#[test]
fn installed_on_a_profile_with_no_game_lists_the_built_in_mods_as_not_built() {
    let (_s, b) = not_set_up("state-no-game");
    let r = result(&b, &["installed"]);
    assert_eq!(r["format"], 1);
    assert_eq!(r["game"], Value::Null, "the profile names no game files");
    let system: Vec<&Value> = r["mods"].as_array().unwrap().iter().filter(|m| m["system"] == true).collect();
    for e in api::system::table().mods.iter() {
        let id = format!("system/{}", e.name);
        assert!(system.iter().any(|m| m["id"] == id.as_str()), "{id} is listed from the build's table");
    }
    for (name, _, _) in api::system::native_ok() {
        let id = format!("system/{name}");
        assert!(system.iter().any(|m| m["id"] == id.as_str() && m["native"] == true), "{id}");
    }
    assert!(!system.is_empty());
    for m in system {
        assert_eq!(m["kind"], "system");
        assert_eq!(m["state"], "not-built", "{m}");
        assert!(m["why"].as_str().is_some_and(|w| w.starts_with("not built yet")), "{m}");
        assert_eq!(m["load_order"], Value::Null);
        assert_eq!(m["in_profile"], false);
    }
    assert_eq!(by_id(&r, "local/local~demo")["kind"], "files");
}

#[test]
fn resolve_on_a_profile_with_no_game_answers_for_its_mods() {
    let (_s, b) = not_set_up("state-no-game-resolve");
    let r = result(&b, &["resolve"]);
    assert_eq!(r["game"], Value::Null);
    assert!(r["order"].is_array() && r["off"].is_array() && r["needs"].is_object(), "{r}");
    let r = result(&b, &["resolve", "--on", "local/local~demo"]);
    assert_eq!(r["switched"], json!([{"id": "local/local~demo", "on": true}]));
}

#[test]
fn build_state_on_a_profile_with_no_game_says_so() {
    let (_s, b) = not_set_up("state-no-game-build");
    let (e, text) = b.run(&["build-state"]);
    assert!(matches!(&e, Err(crate::Error::Op(o)) if o.code == "no_game"), "{e:?}");
    let doc: Value = serde_json::from_str(text.trim()).expect("one JSON document");
    assert_eq!(doc["ok"], false);
    assert_eq!(doc["error"]["code"], "no_game", "{doc}");
    assert!(doc["error"]["text"].as_str().is_some_and(|t| t.contains("names no game files")), "{doc}");
}

#[test]
fn the_other_read_only_commands_need_no_game() {
    let (_s, b) = not_set_up("state-no-game-other");
    for args in [&["source", "list"][..], &["tags"], &["emulators"]] {
        let _ = result(&b, args);
    }
}

#[test]
fn languages_lists_the_games_then_those_the_mods_on_add() {
    let s = Scratch::new("state-languages");
    s.write(
        "profile/mods/retold/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/retold", "name": "Retold", "version": "1.0.0", "gameLanguages": [
              {"id": "en-US-x-retold", "name": "English (Retold)", "base": "en-US"}]}"#,
        ),
    );
    s.write(
        "profile/mods/off/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/off", "name": "Off", "version": "1.0.0", "gameLanguages": [
              {"id": "sv", "name": "Svenska", "base": "en-GB"}]}"#,
        ),
    );
    s.write(
        "profile/profile.json",
        r#"{"v": 1, "game": "game.nup", "mods": [
             {"id": "me/retold", "path": "mods/retold", "on": true},
             {"id": "me/off", "path": "mods/off", "on": false}]}"#,
    );
    s.write("profile/settings/settings.toml", "[\"system/interface\"]\ngame_language = \"en-US-x-retold\"\n");
    let mut b = FakeBuilder::new("state-languages");
    b.profile_dir = Some(s.path().join("profile"));
    b.version_dir = Some(s.path().join("version"));
    b.output = OutputMode::Json;
    let r = result(&b, &["languages"]);
    assert_eq!(r["format"], 1);
    let langs = r["languages"].as_array().unwrap();
    assert_eq!(langs.len(), 17, "{r}");
    assert_eq!(langs[0], json!({"id": "en-US", "name": "English (US)", "base": "en-US", "mod": null}));
    assert_eq!(
        langs[16],
        json!({"id": "en-US-x-retold", "name": "English (Retold)", "base": "en-US", "mod": "me/retold"})
    );
    assert_eq!(r["chosen"], "en-US-x-retold");
    assert!(r["left_out"].as_array().unwrap().is_empty());
    s.write("profile/modpacks/local.test/modpack.json", r#"{"v":1}"#);
    s.write("profile/modpacks/local.test/profile.json", r#"{"v":1,"mods":[]}"#);
    s.write("profile/modpacks/local.test/settings/settings.toml", "[\"system/interface\"]\ngame_language=\"it\"\n");
    b.profile_dir = Some(s.path().join("profile/modpacks/local.test"));
    assert_eq!(result(&b, &["languages"])["chosen"], "en-US-x-retold", "the parent's language");
}

#[test]
fn a_game_language_a_mod_adds_is_read_and_set_by_the_settings_command() {
    let s = Scratch::new("state-settings-language");
    s.write(
        "profile/mods/retold/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/retold", "name": "Retold", "version": "1.0.0", "gameLanguages": [
              {"id": "en-US-x-retold", "name": "English (Retold)", "base": "en-US"}]}"#,
        ),
    );
    s.write(
        "profile/profile.json",
        r#"{"v": 1, "game": "game.nup", "mods": [{"id": "me/retold", "path": "mods/retold", "on": true}]}"#,
    );
    let file =
        s.write("profile/settings/settings.toml", "[\"system/interface\"]\ngame_language = \"en-US-x-retold\"\n");
    let user = s.path().join("user").to_string_lossy().into_owned();
    let mut b = FakeBuilder::new("state-settings-language");
    b.profile_dir = Some(s.path().join("profile"));
    b.version_dir = Some(s.path().join("version"));
    b.output = OutputMode::Json;
    let row = |r: &Value| {
        let all = r["settings"].as_array().unwrap();
        let x = all.iter().find(|x| x["id"] == "game_language").unwrap();
        (x["value"].as_i64().unwrap(), x["text"].as_str().unwrap().to_owned())
    };
    let line = || {
        let t: toml::Table = std::fs::read_to_string(&file).unwrap().parse().unwrap();
        t["system/interface"]["game_language"].as_str().map(str::to_owned)
    };
    let cmd = ["settings", "system/interface", "--user", user.as_str()];
    assert_eq!(row(&result(&b, &cmd)), (17, "English (Retold)".to_owned()), "after the game's 16, by its name");
    for (n, code, name) in [(6, "it", "Italiano"), (17, "en-US-x-retold", "English (Retold)")] {
        let set = format!("game_language={n}");
        let r = result(&b, &[&cmd[..], &["--set", &set]].concat());
        assert_eq!(row(&r), (n, name.to_owned()));
        assert_eq!(line().as_deref(), Some(code));
    }
    // (past the languages: refused, nothing changed)
    let (e, _) = b.run(&[&cmd[..], &["--set", "game_language=18"]].concat());
    assert!(e.is_err());
    assert_eq!(line().as_deref(), Some("en-US-x-retold"));
    let r = result(&b, &[&cmd[..], &["--reset", "game_language"]].concat());
    assert_eq!(row(&r), (0, "Auto".to_owned()));
}

/// A local mod's listing (icon, images, long description) comes as absolute paths of the files in its folder, each
/// judged as `mod check` judges it: a file it lacks, a picture that is not one, and (on Unix) a file reached through a
/// link are left out; a mod with none says `null` and `[]`.
#[test]
fn installed_gives_a_mods_listing_as_its_files() {
    let (s, b) = fixture("state-listing");
    s.write(
        "profile/mods/lib/mod.toml",
        crate::testing::toml_of(
            r#"{"id": "me/lib", "name": "Lib", "version": "1.0.0", "icon": "media/icon.png",
                "images": ["media/gone.png", "media/cover.png", "media/text.png", "media/linked.png"],
                "longDescription": "DESCRIPTION.md"}"#,
        ),
    );
    let icon = png(256, 256);
    let cover = png(1920, 1080);
    s.write("profile/mods/lib/media/icon.png", &icon);
    s.write("profile/mods/lib/media/cover.png", &cover);
    s.write("profile/mods/lib/media/text.png", "not a picture");
    s.write("profile/mods/lib/DESCRIPTION.md", "# Lib\n");
    #[cfg(unix)]
    {
        let outside = s.write("outside.png", png(64, 64));
        std::os::unix::fs::symlink(outside, s.path().join("profile/mods/lib/media/linked.png")).unwrap();
    }
    let r = result(&b, &["installed"]);
    let lib = by_id(&r, "me/lib");
    let path = |v: &Value| std::path::PathBuf::from(v.as_str().unwrap_or_else(|| panic!("a path: {lib}")));
    assert!(path(&lib["icon"]).is_absolute());
    assert_eq!(std::fs::read(path(&lib["icon"])).unwrap(), icon);
    assert_eq!(lib["images"].as_array().map(Vec::len), Some(1), "{lib}");
    assert_eq!(std::fs::read(path(&lib["images"][0])).unwrap(), cover);
    assert_eq!(std::fs::read_to_string(path(&lib["long_description"])).unwrap(), "# Lib\n");
    let good = by_id(&r, "me/good");
    assert_eq!((&good["icon"], &good["images"], &good["long_description"]), (&Value::Null, &json!([]), &Value::Null));
}

/// A PNG's whole header, of this size: what a listing's picture is judged by.
fn png(w: u32, h: u32) -> Vec<u8> {
    let mut b = b"\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR".to_vec();
    b.extend_from_slice(&w.to_be_bytes());
    b.extend_from_slice(&h.to_be_bytes());
    b.extend_from_slice(&[8, 6, 0, 0, 0, 0, 0, 0, 0]);
    b
}
