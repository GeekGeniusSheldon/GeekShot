use super::*;

fn schema() -> Schema {
    Schema::native()
}

fn lines(text: &str) -> OptionsDoc {
    OptionsDoc::parse(text)
}

#[test]
fn choices_are_named_by_their_labels() {
    assert_eq!(name_of("Auto (this PC)"), "auto-this-pc");
    assert_eq!(name_of("Per frame"), "per-frame");
    assert_eq!(name_of("2x"), "2x");
    assert_eq!(name_of("  -- "), "");
}

#[test]
fn only_what_differs_from_the_defaults_is_written_under_its_mod() {
    let s = schema();
    let doc = lines("options_version=9\ngame_speed=0\nvsync=0\npad_a=1,2\nmemory_budget=3\nfrom_a_mod=hello\n");
    let text = write(&doc, &s, &BTreeMap::from([("from_a_mod".to_owned(), "someone/mod".to_owned())]));
    let t: Table = text.parse().expect("TOML");
    assert_eq!(t["system/gameplay"]["game_speed"].as_str(), Some("per-frame"), "{text}");
    assert!(!text.contains("vsync"), "at its default: no line\n{text}");
    assert!(!text.contains("options_version"), "{text}");
    assert_eq!(t[LINES]["pad_a"].as_str(), Some("1,2"));
    assert_eq!(t["system/graphics"]["memory_budget"].as_str(), Some("balanced"), "a hidden setting, under its mod");
    assert_eq!(t["someone/mod"]["from_a_mod"].as_str(), Some("hello"));
    assert!(text.starts_with('#'), "its header");
}

#[test]
fn a_file_written_reads_back_as_the_same_lines() {
    let s = schema();
    let doc = lines("game_speed=0\nmenu_size=3\noutput_res=2560x1440\ntoggle_sprint=1\npad_a=1,2\nx=y z\n");
    let text = write(&doc, &s, &BTreeMap::new());
    let back = read(&text, &s).expect("read");
    assert!(back.dropped.is_empty(), "{:?}", back.dropped);
    for k in ["game_speed", "menu_size", "output_res", "pad_a", "x"] {
        assert_eq!(back.doc.value_text(k), doc.value_text(k), "{k}\n{text}");
    }
    assert_eq!(write(&back.doc, &s, &back.owners), text, "written again: the same bytes");
}

#[test]
fn a_value_that_is_none_of_its_settings_is_left_out_and_an_unknown_one_kept() {
    let s = schema();
    let r = read(
        "[\"system/gameplay\"]\ngame_speed = \"warp\"\n[\"system/graphics\"]\nvsync = true\n\
         [\"someone/else\"]\nthing = 5\n",
        &s,
    )
    .expect("TOML");
    assert_eq!(r.doc.value_text("game_speed"), None, "its default");
    assert!(r.dropped.iter().any(|d| d.contains("warp")), "{:?}", r.dropped);
    assert_eq!(r.doc.value_text("thing"), Some("5"), "kept for its mod");
    assert_eq!(r.owners["thing"], "someone/else");
    assert!(read("this is = not [toml", &s).is_err());
}

#[test]
fn a_renamed_settings_old_value_is_read_once_under_its_id_now() {
    let decls = crate::registry::NATIVE_MODS.iter().flat_map(|m| {
        m.manifest().settings.iter().map(move |d| {
            let mut d = d.clone();
            if d.key == "game_speed" {
                d.renamed_from = vec!["old_speed".to_owned()];
            }
            (m.manifest().id.to_string(), d)
        })
    });
    let s = Schema::of(decls);
    let r = read("[\"system/gameplay\"]\nold_speed = \"per-frame\"\n", &s).expect("TOML");
    assert_eq!(r.doc.value_text("game_speed"), Some("0"), "the old id's value, as its own");
    assert_eq!(r.doc.value_text("old_speed"), None, "{:?}", r.doc.keys());
    let text = write(&r.doc, &s, &r.owners);
    assert!(text.contains("game_speed = \"per-frame\"") && !text.contains("old_speed"), "under its id alone\n{text}");
    let both =
        read("[\"system/gameplay\"]\nold_speed = \"per-frame\"\ngame_speed = \"real-time\"\n", &s).expect("TOML");
    assert_eq!(both.doc.value_text("game_speed"), Some("1"), "its id's value over the old one's");
    let other = read("[\"someone/else\"]\nold_speed = 3\n", &s).expect("TOML");
    assert_eq!(other.doc.value_text("game_speed"), None, "another mod's key of that name is its own");
}

#[test]
fn a_stick_dead_zone_saved_as_a_choice_is_read_once_as_its_percent() {
    let s = schema();
    // (the choice's name in settings.toml, as the six options were named, and its index in an older file)
    for (old, percent) in [("\"default-24\"", "24"), ("\"5\"", "5"), ("\"30\"", "30"), ("3", "15")] {
        let r = read(&format!("[\"system/controls\"]\nstick_dead_zone = {old}\n"), &s).expect("TOML");
        assert_eq!(r.doc.value_text("stick_dead_zone_percent"), Some(percent), "{old}: {:?}", r.dropped);
        assert_eq!(r.doc.value_text("stick_dead_zone"), None, "read once, under its id now");
    }
    // (an old choice that was none of the six, a name or an index past the list: the default, said, never a percent)
    for bad in ["6", "\"huge\"", "-1"] {
        let r = read(&format!("[\"system/controls\"]\nstick_dead_zone = {bad}\n"), &s).expect("TOML");
        assert_eq!(r.doc.value_text("stick_dead_zone_percent"), None, "{bad}: the default");
        assert!(r.dropped.iter().any(|d| d.contains("old choices")), "{bad}: {:?}", r.dropped);
    }
    let both =
        read("[\"system/controls\"]\nstick_dead_zone = \"5\"\nstick_dead_zone_percent = 37\n", &s).expect("TOML");
    assert_eq!(both.doc.value_text("stick_dead_zone_percent"), Some("37"), "its id's value over the old one's");
    let any = read("[\"system/controls\"]\nstick_dead_zone_percent = 41\n", &s).expect("TOML");
    assert_eq!(any.doc.value_text("stick_dead_zone_percent"), Some("41"), "any percent in its range: Custom");
}

#[test]
fn a_run_set_with_the_old_choices_key_still_applies_as_the_slider() {
    let s = schema();
    let mut bad = Vec::new();
    let (cli, _) = crate::run_set::parse("system/controls:stick_dead_zone=2,system/graphics:drs_target=\"60\"");
    let o = overrides(&s, &cli, &[], &BTreeMap::new(), &mut bad);
    assert!(bad.is_empty(), "{bad:?}");
    assert!(o.contains(&("stick_dead_zone_percent".to_owned(), "10".to_owned())), "index 2 was 10%: {o:?}");
    assert!(o.contains(&("drs_target_fps".to_owned(), "60".to_owned())), "the quoted name 60 was 60 FPS: {o:?}");
    let (named, _) = crate::run_set::parse("system/controls:stick_dead_zone=\"30\"");
    assert!(
        overrides(&s, &named, &[], &BTreeMap::new(), &mut bad)
            .contains(&("stick_dead_zone_percent".to_owned(), "30".to_owned())),
        "the quoted name 30 is 30%, not place 30"
    );
    // (a quoted one with no name like it is a place: "2" is the third; "5" is the name of 5%)
    let (place, _) = crate::run_set::parse("system/controls:stick_dead_zone=\"2\",system/graphics:drs_target=\"6\"");
    let mut place_bad = Vec::new();
    let o = overrides(&s, &place, &[], &BTreeMap::new(), &mut place_bad);
    assert!(
        o.contains(&("stick_dead_zone_percent".to_owned(), "10".to_owned())) && place_bad.is_empty(),
        "{o:?} {place_bad:?}"
    );
    let (name, _) = crate::run_set::parse("system/controls:stick_dead_zone=\"5\"");
    assert!(
        overrides(&s, &name, &[], &BTreeMap::new(), &mut place_bad)
            .contains(&("stick_dead_zone_percent".to_owned(), "5".to_owned()))
    );
    // (a bare number is a place: 30 is past the six, never the name)
    let (bare, _) = crate::run_set::parse("system/controls:stick_dead_zone=30");
    let mut bare_bad = Vec::new();
    assert!(overrides(&s, &bare, &[], &BTreeMap::new(), &mut bare_bad).is_empty() && !bare_bad.is_empty());
    let (past, _) = crate::run_set::parse("system/controls:stick_dead_zone=6");
    let mut bad = Vec::new();
    assert!(overrides(&s, &past, &[], &BTreeMap::new(), &mut bad).is_empty());
    assert!(bad.iter().any(|b| b.contains("old choices")), "{bad:?}");
}

#[test]
fn the_quality_presets_rows_are_a_layer_under_the_file() {
    let s = schema();
    let doc = lines("quality_preset=2\nsharpness=30\nframe_pacing=1\nmemory_budget=2\n");
    let text = write(&doc, &s, &BTreeMap::new());
    assert!(!text.contains("sharpness") && !text.contains("memory_budget"), "the preset's own: no line\n{text}");
    let back = read(&text, &s).expect("read");
    assert_eq!(back.doc.value_text("sharpness"), Some("30"), "the preset's, read back");
    let custom = write(&lines("quality_preset=2\nsharpness=45\n"), &s, &BTreeMap::new());
    assert!(custom.contains("sharpness = 45"), "the player's own over the preset's\n{custom}");
    let back_default = write(&lines("quality_preset=2\nsharpness=0\n"), &s, &BTreeMap::new());
    assert!(back_default.contains("sharpness = 0"), "explicit default kept over preset fill\n{back_default}");
    let reloaded = read(&back_default, &s).expect("read");
    assert_eq!(reloaded.doc.value_text("sharpness"), Some("0"), "explicit default survives reload over preset fill");
}

#[test]
fn the_runs_settings_are_read_as_the_files_and_the_highest_wins() {
    let s = schema();
    let mut bad = Vec::new();
    let (cli, _) = crate::run_set::parse("system/gameplay:game_speed=per-frame");
    let (env, _) = crate::run_set::parse("system/gameplay:game_speed=1,system/graphics:vsync=on,someone/x:y=2");
    let (wrong, _) = crate::run_set::parse("system/graphics:vsync=sideways");
    let o = overrides(&s, &cli, &[], &env, &mut bad);
    assert!(o.contains(&("game_speed".to_owned(), "0".to_owned())), "--set over LONGSHOT_SET: {o:?}");
    assert!(o.contains(&("vsync".to_owned(), "1".to_owned())), "{o:?}");
    assert!(bad.is_empty(), "a script mod's: the service's alone {bad:?}");
    assert!(overrides(&s, &wrong, &[], &BTreeMap::new(), &mut bad).is_empty());
    assert_eq!(bad.len(), 1, "{bad:?}");
    let listed = list(&s);
    assert!(listed.contains("system/gameplay:game_speed = \"real-time\""), "{listed}");
}

#[test]
fn a_settings_file_naming_a_preset_overrides_only_its_own_lines() {
    let s = schema();
    let dir = std::env::temp_dir().join(format!("longshot-settings-preset-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let f = dir.join("run.toml");
    let text = write(&lines("quality_preset=2\n"), &s, &BTreeMap::new());
    std::fs::write(&f, text).unwrap();
    let mut bad = Vec::new();
    let o = overrides(&s, &BTreeMap::new(), &[f.display().to_string()], &BTreeMap::new(), &mut bad);
    let _ = std::fs::remove_dir_all(&dir);
    assert!(o.iter().any(|(l, _)| l == "quality_preset"), "{o:?}");
    assert!(!o.iter().any(|(l, _)| l == "sharpness"), "the preset's lines stay the player's: {o:?}");
}

#[test]
fn a_choice_index_or_a_slider_value_out_of_range_is_left_out() {
    let s = schema();
    let mut bad = Vec::new();
    let (past, _) = crate::run_set::parse("system/gameplay:game_speed=99,system/gameplay:game_speed=-1");
    assert!(overrides(&s, &past, &[], &BTreeMap::new(), &mut bad).is_empty(), "past its choices");
    assert_eq!(bad.len(), 1, "{bad:?}");
    let (sharp, _) = crate::run_set::parse("system/graphics:sharpness=100000");
    assert!(overrides(&s, &sharp, &[], &BTreeMap::new(), &mut bad).is_empty(), "past the slider's end");
    assert_eq!(bad.len(), 2, "{bad:?}");
}

#[test]
fn the_game_language_is_kept_by_its_code_under_the_interface_mod() {
    // (#2794: the player's choice of the game's language, game_language=<code>, which the host reads at the start and the
    // launcher writes too: the code as it is, never a number)
    let s = schema();
    let doc = lines("game_language=pt-BR\n");
    let text = write(&doc, &s, &BTreeMap::new());
    let t: Table = text.parse().expect("TOML");
    assert_eq!(t["system/interface"]["game_language"].as_str(), Some("pt-BR"), "{text}");
    let back = read(&text, &s).expect("read");
    assert_eq!(back.doc.value_text("game_language"), Some("pt-BR"));
    assert!(
        !lines("game_language=ja\ncompile_shaders=most\n").has_options(),
        "the launcher's line alone: a first start"
    );
}

#[test]
fn a_choice_whose_list_goes_on_with_the_pcs_is_kept() {
    // (the Menu language and the like: their own options are the list's start alone, so a choice past them was left out
    // at every start)
    let s = schema();
    let others = [("microphone", 3), ("gpu_device", 1), ("reshade_user_pick", 2), ("nfc_tag", 4)];
    for (key, n) in (1..=32).map(|n| ("menu_language", n)).chain(others) {
        let text = write(&lines(&format!("{key}={n}\n")), &s, &BTreeMap::new());
        let back = read(&text, &s).expect("read");
        assert!(back.dropped.is_empty(), "{key}: {:?}", back.dropped);
        assert_eq!(back.doc.value_text(key), Some(n.to_string().as_str()), "{key}");
    }
    // (below its first one it is still none of its choices)
    let back = read("[\"system/interface\"]\nmenu_language = -1\n", &s).expect("read");
    assert_eq!(back.doc.value_text("menu_language"), None);
    assert_eq!(back.dropped.len(), 1, "{:?}", back.dropped);
}

#[test]
fn an_aspect_ratio_saved_as_an_older_builds_shape_reads_as_the_monitors_shape() {
    // (older builds offered a list of shapes, saved as 2 and up: the host draws each as the monitor's shape, value 1)
    let s = schema();
    for (saved, read_as) in [("0", "0"), ("1", "1"), ("2", "1"), ("4", "1"), ("9", "1")] {
        let back = read(&format!("[\"system/graphics\"]\nultrawide = {saved}\n"), &s).expect("read");
        assert!(back.dropped.is_empty(), "ultrawide = {saved}: {:?}", back.dropped);
        assert_eq!(back.doc.value_text("ultrawide"), Some(read_as), "ultrawide = {saved}");
    }
    // (kept as a number, not by its choices' names)
    let text = write(&lines("ultrawide=0\n"), &s, &BTreeMap::new());
    let t: Table = text.parse().expect("TOML");
    assert_eq!(t["system/graphics"]["ultrawide"].as_integer(), Some(0), "{text}");
}

#[test]
fn a_game_language_kept_as_its_rows_number_is_read_as_its_code() {
    // (what nightlies 1007 to 1022 wrote for the Game language row: 6 Italian, 16 the last, 0 Auto)
    let s = schema();
    let of = |v: &str| {
        let r = read(&format!("[\"system/interface\"]\ngame_language = {v}\n"), &s).expect("read");
        r.doc.value_text("game_language").map(str::to_owned)
    };
    for (v, code) in [("6", "it"), ("1", "en-US"), ("16", "zh-Hant"), ("\"6\"", "it"), ("\"it\"", "it")] {
        assert_eq!(of(v).as_deref(), Some(code), "{v}");
    }
    for (i, code) in options_store::GAME_LANGUAGES.iter().enumerate() {
        assert_eq!(of(&(i + 1).to_string()).as_deref(), Some(*code), "each of the game's languages");
    }
    for v in ["0", "17", "-1", "-9223372036854775808"] {
        assert_eq!(of(v), None, "{v}: no language");
    }
    assert_eq!(of("\"en-US-x-retold\"").as_deref(), Some("en-US-x-retold"), "a mod's language as it is");
    let r = read("[\"system/interface\"]\ngame_language = 6\n", &s).expect("read");
    assert!(write(&r.doc, &s, &BTreeMap::new()).contains("game_language = \"it\""), "written as its code from then on");
    // (Auto chosen: no line, so the next build puts its own language there)
    assert!(!write(&lines("game_language=\n"), &s, &BTreeMap::new()).contains("game_language"));
}

#[test]
fn the_menu_theme_is_named_and_a_mods_theme_not_there_is_kept() {
    // (a built-in one by its name, as before; a mod's by its key, which reads as Modern dark while its mod is off but
    // stays in the file)
    let s = schema();
    for (line, named) in [("1", "classic"), ("2", "modern-blue"), ("me/night:midnight", "me/night:midnight")] {
        let text = write(&lines(&format!("menu_theme={line}\n")), &s, &BTreeMap::new());
        let t: Table = text.parse().expect("TOML");
        assert_eq!(t["system/interface"]["menu_theme"].as_str(), Some(named), "{text}");
        let back = read(&text, &s).expect("read");
        assert_eq!(back.doc.value_text("menu_theme"), Some(line), "{text}");
    }
    assert!(!write(&lines("menu_theme=0\n"), &s, &BTreeMap::new()).contains("menu_theme"), "the default");
    let decls = crate::options_store::area_decls();
    let mut doc = lines("menu_theme=me/gone:theme\n");
    let values = crate::options_store::read_values(&doc, &decls);
    assert_eq!(values["menu_theme"], crate::options_store::Saved::Int(0));
    crate::options_store::write_values(&mut doc, &decls, &values);
    assert_eq!(doc.value_text("menu_theme"), Some("me/gone:theme"));
}

#[test]
fn resolution_reads_percent_strings_and_round_trips_legacy_ids() {
    let s = schema();
    let r = read("[\"system/graphics\"]\nresolution = \"67%\"\n", &s).expect("TOML");
    assert!(r.dropped.is_empty(), "{:?}", r.dropped);
    assert_eq!(r.doc.value_text("resolution"), Some("8"), "67% decodes to canonical 8/12");
    let written = write(&r.doc, &s, &BTreeMap::new());
    let t: Table = written.parse().expect("TOML");
    assert_eq!(t["system/graphics"]["resolution"].as_integer(), Some(3), "writes legacy disk id 3\n{written}");

    let mut bad = Vec::new();
    let (cli_pct, _) = crate::run_set::parse("system/graphics:resolution=67%");
    let o_pct = overrides(&s, &cli_pct, &[], &BTreeMap::new(), &mut bad);
    assert!(bad.is_empty(), "{bad:?}");
    assert_eq!(o_pct, vec![("resolution".to_owned(), "8".to_owned())]);

    let (cli_legacy, _) = crate::run_set::parse("system/graphics:resolution=3");
    let o_legacy = overrides(&s, &cli_legacy, &[], &BTreeMap::new(), &mut bad);
    assert!(bad.is_empty(), "{bad:?}");
    assert_eq!(o_legacy, vec![("resolution".to_owned(), "8".to_owned())]);

    // Exhaustive 0..=9 legacy TOML round-trip -> canonical twelfth -> legacy TOML.
    for legacy in 1..host_sys::upscaler_legacy_codec::LEGACY_RES_COUNT as i64 {
        let twelfth = host_sys::upscaler_legacy_codec::twelfth_from_legacy_resolution(legacy);
        let toml_in = format!("[\"system/graphics\"]\nresolution = {legacy}\n");
        let parsed = read(&toml_in, &s).expect("TOML");
        assert!(parsed.dropped.is_empty(), "{legacy}: {:?}", parsed.dropped);
        assert_eq!(parsed.doc.value_text("resolution"), Some(twelfth.to_string().as_str()));
        let toml_out = write(&parsed.doc, &s, &BTreeMap::new());
        let tbl: Table = toml_out.parse().expect("TOML");
        assert_eq!(tbl["system/graphics"]["resolution"].as_integer(), Some(legacy), "round-trip {legacy}");
    }
    // Auto (0) is default and omitted when written back without a preset overriding it.
    let auto = read("[\"system/graphics\"]\nresolution = \"auto\"\n", &s).expect("TOML");
    assert_eq!(auto.doc.value_text("resolution"), Some("0"));
    assert!(!write(&auto.doc, &s, &BTreeMap::new()).contains("resolution"));

    // With a preset that fills a fixed scale (Balanced -> 100%), an explicit Auto (0) must survive save + reload.
    let preset_auto =
        read("[\"system/graphics\"]\nquality_preset = \"balanced-8gb\"\nresolution = \"auto\"\nsharpness = 45\n", &s)
            .expect("TOML");
    assert!(preset_auto.dropped.is_empty(), "{:?}", preset_auto.dropped);
    assert_eq!(preset_auto.doc.value_text("resolution"), Some("0"));
    let saved = write(&preset_auto.doc, &s, &BTreeMap::new());
    let tbl: Table = saved.parse().expect("TOML");
    assert_eq!(tbl["system/graphics"]["resolution"].as_integer(), Some(0), "explicit auto kept under preset: {saved}");
    let reloaded = read(&saved, &s).expect("TOML");
    assert_eq!(reloaded.doc.value_text("resolution"), Some("0"), "reloaded resolution stays Dynamic (0)");
}

#[test]
fn upscaler_coupled_native_aa_round_trips_toml_overrides_and_presets() {
    let s = schema();

    // 1. Legacy Native AA TOML name + stale resolution -> canonical (engine, 12).
    for (name, engine) in [("nvidia-dlaa", "1"), ("amd-fsr-4-native-aa", "3"), ("intel-xess-native-aa", "4")] {
        let toml_in = format!("[\"system/graphics\"]\ndlss = \"{name}\"\nresolution = 3\n");
        let parsed = read(&toml_in, &s).expect("TOML");
        assert!(parsed.dropped.is_empty(), "{name}: {:?}", parsed.dropped);
        assert_eq!(parsed.doc.value_text("dlss"), Some(engine), "{name} engine");
        assert_eq!(parsed.doc.value_text("resolution"), Some("12"), "{name} forces 12/12");

        // Writing back emits the legacy Native AA name (coupled serialization).
        let toml_out = write(&parsed.doc, &s, &BTreeMap::new());
        let tbl: Table = toml_out.parse().expect("TOML");
        assert_eq!(tbl["system/graphics"]["dlss"].as_str(), Some(name), "{toml_out}");
    }

    // 2. Under Balanced preset (quality_preset = 2), selecting (Dlss, 12) must still emit dlss = "nvidia-dlaa".
    let balanced_dlaa = lines("quality_preset=2\ndlss=1\nresolution=12\n");
    let balanced_toml = write(&balanced_dlaa, &s, &BTreeMap::new());
    let tbl: Table = balanced_toml.parse().expect("TOML");
    assert_eq!(tbl["system/graphics"]["dlss"].as_str(), Some("nvidia-dlaa"), "{balanced_toml}");

    // 3. Mutating resolution away from 12 in-memory never traps the user in Native AA.
    let mut doc = lines("dlss=1\nresolution=12\n");
    doc.set("resolution", "8");
    let scaled_toml = write(&doc, &s, &BTreeMap::new());
    let scaled_tbl: Table = scaled_toml.parse().expect("TOML");
    assert_eq!(scaled_tbl["system/graphics"]["dlss"].as_str(), Some("nvidia-dlss"), "{scaled_toml}");
    assert_eq!(scaled_tbl["system/graphics"]["resolution"].as_integer(), Some(3), "{scaled_toml}");

    // 4. --set legacy numeric id 6 (Off) maps to dense runtime Off = 7, and legacy 5 (DLAA) sets (1, 12) unless explicit resolution wins.
    let mut bad = Vec::new();
    let (cli_off, _) = crate::run_set::parse("system/graphics:dlss=6");
    let o_off = overrides(&s, &cli_off, &[], &BTreeMap::new(), &mut bad);
    assert!(bad.is_empty(), "{bad:?}");
    assert_eq!(o_off, vec![("dlss".to_owned(), "7".to_owned())]);

    let (cli_dlaa, _) = crate::run_set::parse("system/graphics:dlss=2");
    let o_dlaa = overrides(&s, &cli_dlaa, &[], &BTreeMap::new(), &mut bad);
    assert!(bad.is_empty(), "{bad:?}");
    assert!(o_dlaa.contains(&("dlss".to_owned(), "1".to_owned())), "{o_dlaa:?}");
    assert!(o_dlaa.contains(&("resolution".to_owned(), "12".to_owned())), "{o_dlaa:?}");

    let (cli_fsr4_aa, _) = crate::run_set::parse("system/graphics:dlss=5");
    let o_fsr4_aa = overrides(&s, &cli_fsr4_aa, &[], &BTreeMap::new(), &mut bad);
    assert!(bad.is_empty(), "{bad:?}");
    assert!(o_fsr4_aa.contains(&("dlss".to_owned(), "3".to_owned())), "{o_fsr4_aa:?}");
    assert!(o_fsr4_aa.contains(&("resolution".to_owned(), "12".to_owned())), "{o_fsr4_aa:?}");

    let (cli_dlaa_res, _) = crate::run_set::parse("system/graphics:dlss=nvidia-dlaa,system/graphics:resolution=67%");
    let o_dlaa_res = overrides(&s, &cli_dlaa_res, &[], &BTreeMap::new(), &mut bad);
    assert!(bad.is_empty(), "{bad:?}");
    assert!(o_dlaa_res.contains(&("dlss".to_owned(), "1".to_owned())), "{o_dlaa_res:?}");
    assert!(o_dlaa_res.contains(&("resolution".to_owned(), "8".to_owned())), "{o_dlaa_res:?}");

    // F4: Lower-priority Native AA override (LONGSHOT_SET or --settings file) must NOT emit implied resolution=12
    // when a higher-priority --set overrides dlss.
    let (env_dlaa, _) = crate::run_set::parse("system/graphics:dlss=nvidia-dlaa");
    let o_cli_wins = overrides(&s, &cli_off, &[], &env_dlaa, &mut bad);
    assert!(bad.is_empty(), "{bad:?}");
    assert_eq!(o_cli_wins, vec![("dlss".to_owned(), "7".to_owned())], "losing env Native AA must not force 100%");

    let tmp_settings = std::env::temp_dir().join(format!("longshot-f4-override-{}.toml", std::process::id()));
    std::fs::write(&tmp_settings, "[\"system/graphics\"]\ndlss = \"nvidia-dlaa\"\n").expect("tmp settings");
    let files = vec![tmp_settings.to_string_lossy().into_owned()];
    let o_file_loses = overrides(&s, &cli_off, &files, &BTreeMap::new(), &mut bad);
    let _ = std::fs::remove_file(&tmp_settings);
    assert!(bad.is_empty(), "{bad:?}");
    assert_eq!(
        o_file_loses,
        vec![("dlss".to_owned(), "7".to_owned())],
        "losing --settings Native AA must not force 100%"
    );

    // F15: Last-occurrence rule for shadowed tables: an earlier nvidia-dlaa shadowed by a later nvidia-dlss
    // must not force 100%, while a later nvidia-dlaa must.
    let shadowed_off =
        read("[lines]\ndlss = \"nvidia-dlaa\"\n\n[\"system/graphics\"]\ndlss = \"nvidia-dlss\"\nresolution = 3\n", &s)
            .expect("TOML");
    assert!(!shadowed_off.forced_native_aa);
    assert_eq!(shadowed_off.doc.value_text("dlss"), Some("1"));
    assert_eq!(shadowed_off.doc.value_text("resolution"), Some("8"));

    let shadowed_on =
        read("[lines]\ndlss = \"nvidia-dlss\"\nresolution = 3\n\n[\"system/graphics\"]\ndlss = \"nvidia-dlaa\"\n", &s)
            .expect("TOML");
    assert!(shadowed_on.forced_native_aa);
    assert_eq!(shadowed_on.doc.value_text("dlss"), Some("1"));
    assert_eq!(shadowed_on.doc.value_text("resolution"), Some("12"));
}

#[test]
fn gpu_performance_default_and_run_values() {
    let s = schema();
    let id = "system/renderer-settings";
    let key = "gpu_clock";
    let (_, owner) = s.find(id, key).expect("GPU performance");
    let d = owner.decl.as_ref().expect("native setting");
    let names = choice_names(d).unwrap();
    assert_eq!(d.default, api::settings::decl::SettingValue::Int(2));
    assert_eq!(names[2], "balanced");
    assert_eq!(d.native.not_pickable, [0, 3, 4]);
    assert_eq!(&d.native.shown_order[..3], &[2, 5, 1]);
    for old in ["0", "3", "4", "auto"] {
        let mut bad = Vec::new();
        assert_eq!(one_value(&s, id, key, old, &mut bad), vec![(key.to_owned(), "2".to_owned())], "{bad:?}");
    }
    assert_eq!(names[d.native.shown_order[1] as usize], "maximum-performance");
    for (switch, value) in [("maximum", "5"), ("0", "1"), ("peak", "2")] {
        let raw = api::settings::decl::switch_value(d, switch).unwrap();
        let mut bad = Vec::new();
        assert_eq!(one_value(&s, id, key, &raw, &mut bad), vec![(key.to_owned(), value.to_owned())], "{bad:?}");
    }
    for (old, value) in [("off", "1"), ("peak", "2"), ("standard", "2"), ("adaptive", "2")] {
        assert_eq!(decode(d, &Value::String(old.into())).unwrap(), value);
    }
}
