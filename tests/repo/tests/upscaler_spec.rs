//! The declarative upscaler spec (`game/upscalers.toml`) and the tables generated from it (`schema-gen`): the legacy ids mean
//! what the renderer's enum, the graphics mod's Upscaler row and the menu name them, and no stop array is kept by hand.
use repo_checks::{Failures, read};

fn toml_of(rel: &str) -> toml::Value {
    toml::from_str(&read(rel)).unwrap_or_else(|e| panic!("{rel}: {e}"))
}

#[test]
fn the_spec_pins_each_legacy_id_and_native_aa_id() {
    let spec = toml_of("game/upscalers.toml");
    let all = spec["upscaler"].as_array().expect("[[upscaler]] entries");
    let got: Vec<(&str, i64, Option<i64>)> = all
        .iter()
        .map(|u| {
            let native = u.get("legacy_native_aa_ini_id").map(|n| n.as_integer().unwrap());
            (u["id"].as_str().unwrap(), u["legacy_ini_id"].as_integer().unwrap(), native)
        })
        .collect();
    let want = [
        ("game", 0, None),
        ("dlss", 1, Some(2)),
        ("fsr3", 3, None),
        ("fsr4", 4, Some(5)),
        ("xess", 7, Some(8)),
        ("sgsr2", 9, None),
        ("mako", 10, None),
        ("off", 6, None),
    ];
    assert_eq!(got.len(), want.len(), "game/upscalers.toml declares the 8 engines");
    for w in want {
        assert!(
            got.contains(&w),
            "game/upscalers.toml: {} is no longer legacy id {} / Native AA {:?}: {got:?}",
            w.0,
            w.1,
            w.2
        );
    }
}

fn ints_of(v: &toml::Value) -> Vec<i64> {
    v.as_array().expect("integer array").iter().map(|x| x.as_integer().expect("integer")).collect()
}

fn mask_of(twelfths: &[i64]) -> u16 {
    twelfths.iter().fold(0u16, |acc, &t| acc | (1u16 << t))
}

#[test]
fn the_spec_pins_twelfth_masks_and_bounds_for_all_engines() {
    let spec = toml_of("game/upscalers.toml");
    let all = spec["upscaler"].as_array().expect("[[upscaler]] entries");
    let rs = read("game/crates/host-sys/src/upscaler_spec.rs");
    let h = read("gpu/vk/upscaler_spec.h");
    let ts = read("game/mods/menu/src/upscaler_spec.ts");

    struct Want<'a> {
        id: &'a str,
        supported: &'a [i64],
        manual: &'a [i64],
        auto_tune: &'a [i64],
        drs_min: i64,
        auto_tune_max: i64,
    }

    let want = [
        Want {
            id: "game",
            supported: &[6, 7, 8, 9, 10, 11, 12],
            manual: &[6, 8, 9, 10, 12],
            auto_tune: &[6, 8, 9, 12],
            drs_min: 6,
            auto_tune_max: 12,
        },
        Want {
            id: "dlss",
            supported: &[4, 6, 7, 8, 9, 10, 11, 12],
            manual: &[4, 6, 7, 8, 9, 10, 11, 12],
            auto_tune: &[4, 6, 7, 8],
            drs_min: 4,
            auto_tune_max: 8,
        },
        Want {
            id: "fsr3",
            supported: &[4, 5, 6, 7, 8, 9, 10, 11, 12],
            manual: &[4, 6, 7, 8, 9, 10, 11, 12],
            auto_tune: &[4, 6, 7, 8, 9, 10, 11, 12],
            drs_min: 4,
            auto_tune_max: 8,
        },
        Want {
            id: "fsr4",
            supported: &[4, 5, 6, 7, 8, 9, 10, 11, 12],
            manual: &[4, 6, 7, 8, 9, 10, 11, 12],
            auto_tune: &[4, 6, 7, 8],
            drs_min: 4,
            auto_tune_max: 8,
        },
        Want {
            id: "xess",
            supported: &[4, 5, 6, 7, 8, 9, 10, 11, 12],
            manual: &[4, 6, 7, 8, 9, 10, 11, 12],
            auto_tune: &[4, 6, 7, 8],
            drs_min: 4,
            auto_tune_max: 8,
        },
        Want {
            id: "sgsr2",
            supported: &[4, 5, 6, 7, 8, 9, 10, 11, 12],
            manual: &[4, 6, 7, 8, 9, 10, 11, 12],
            auto_tune: &[4, 6, 7, 8, 9, 10, 11, 12],
            drs_min: 4,
            auto_tune_max: 8,
        },
        Want {
            id: "mako",
            supported: &[4, 5, 6, 7, 8, 9, 10, 11, 12],
            manual: &[4, 6, 7, 8, 9, 10, 11, 12],
            auto_tune: &[4, 6, 7, 8, 9, 10, 11, 12],
            drs_min: 4,
            auto_tune_max: 12,
        },
        Want {
            id: "off",
            supported: &[4, 5, 6, 7, 8, 9, 10, 11, 12],
            manual: &[4, 6, 7, 8, 9, 10, 11, 12],
            auto_tune: &[4, 6, 7, 8, 9, 10, 11, 12],
            drs_min: 4,
            auto_tune_max: 12,
        },
    ];

    assert_eq!(all.len(), want.len());
    for w in want {
        let u = all.iter().find(|x| x["id"].as_str() == Some(w.id)).expect(w.id);
        let supported = ints_of(&u["supported_twelfths"]);
        let manual = ints_of(&u["manual_twelfths"]);
        let auto_tune = ints_of(&u["auto_tune_twelfths"]);
        let auto_tune_max = u["auto_tune_max_twelfth"].as_integer().unwrap();
        assert_eq!(supported, w.supported, "{}: supported_twelfths", w.id);
        assert_eq!(manual, w.manual, "{}: manual_twelfths", w.id);
        assert_eq!(auto_tune, w.auto_tune, "{}: auto_tune_twelfths", w.id);
        assert_eq!(supported[0], w.drs_min, "{}: drs_min_twelfth (supported_twelfths[0])", w.id);
        assert_eq!(auto_tune_max, w.auto_tune_max, "{}: auto_tune_max_twelfth", w.id);

        let sup_hex = format!("0x{:04x}", mask_of(w.supported));
        let man_hex = format!("0x{:04x}", mask_of(w.manual));
        let auto_hex = format!("0x{:04x}", mask_of(w.auto_tune));
        let rs_re = regex::Regex::new(&format!(
            r#"id:\s*"{id}"[\s\S]*?supported_twelfths:\s*{sup_hex},\s*manual_twelfths:\s*{man_hex},\s*auto_tune_twelfths:\s*{auto_hex},\s*drs_min_twelfth:\s*{drs_min},\s*auto_tune_max_twelfth:\s*{max},"#,
            id = w.id,
            drs_min = w.drs_min,
            max = w.auto_tune_max,
        ))
        .unwrap();
        assert!(rs_re.is_match(&rs), "upscaler_spec.rs mismatch for {}", w.id);

        let h_re = regex::Regex::new(&format!(
            r#"\{{ "{id}"[^}}]*?{sup_hex}u,\s*{man_hex}u,\s*{auto_hex}u,\s*{drs_min}u,\s*{max}u,"#,
            id = w.id,
            drs_min = w.drs_min,
            max = w.auto_tune_max,
        ))
        .unwrap();
        assert!(h_re.is_match(&h), "upscaler_spec.h mismatch for {}", w.id);

        let ts_re = regex::Regex::new(&format!(
            r#"id:\s*"{id}"[^}}]*?supportedTwelfths:\s*{sup_hex},\s*manualTwelfths:\s*{man_hex},\s*autoTuneTwelfths:\s*{auto_hex},\s*drsMinTwelfth:\s*{drs_min},\s*autoTuneMaxTwelfth:\s*{max},"#,
            id = w.id,
            drs_min = w.drs_min,
            max = w.auto_tune_max,
        ))
        .unwrap();
        assert!(ts_re.is_match(&ts), "upscaler_spec.ts mismatch for {}", w.id);
    }
}

#[test]
fn scale_twelfth_header_and_rust_share_constants_and_formulas() {
    let rs = read("game/crates/host-sys/src/scale_twelfth.rs");
    let h = read("gpu/vk/scale_twelfth.h");
    let view = read("game/mods/menu/src/view.ts");
    let mut bad = Failures::default();

    for (name, rs_tok, h_tok) in [
        ("dynamic", "TWELFTH_DYNAMIC: u8 = 0", "kTwelfthDynamic      = 0"),
        ("min", "MIN_TWELFTH: u8 = 4", "kMinTwelfth          = 4"),
        ("max", "MAX_TWELFTH: u8 = 12", "kMaxTwelfth          = 12"),
        ("default_fixed", "DEFAULT_FIXED_TWELFTH: u8 = 8", "kDefaultFixedTwelfth = 8"),
    ] {
        bad.check(rs.contains(rs_tok), || format!("scale_twelfth.rs missing {name}: {rs_tok}"));
        bad.check(h.contains(h_tok), || format!("scale_twelfth.h missing {name}: {h_tok}"));
    }

    bad.check(rs.contains("(twelfth * 100 + 6) / 12"), || "scale_twelfth.rs percent formula changed".into());
    bad.check(h.contains("(twelfth * 100 + 6) / 12"), || "scale_twelfth.h percent formula changed".into());
    bad.check(view.contains("Math.floor((twelfth * 100 + 6) / 12)"), || "view.ts percent formula changed".into());
    bad.check(rs.contains("(twelfth * 10_000 + 6) / 12"), || "scale_twelfth.rs scale_ten_thousandths changed".into());
    bad.check(h.contains("(twelfth * 10000 + 6) / 12"), || "scale_twelfth.h scale_ten_thousandths changed".into());
    bad.check(rs.contains("(ow * k).div_ceil(12)") && rs.contains("(oh * k).div_ceil(12)"), || {
        "scale_twelfth.rs size_of_twelfth ceil formula changed".into()
    });
    bad.check(
        h.contains("(ow * (uint32_t)twelfth + 11u) / 12u") && h.contains("(oh * (uint32_t)twelfth + 11u) / 12u"),
        || "scale_twelfth.h size_of_twelfth ceil formula changed".into(),
    );
    bad.check(rs.contains("if option >= 0 && option <= 5 { (option + MIN_TWELFTH as i64) as u8 } else { 6 }"), || {
        "scale_twelfth.rs drs_min_twelfth_from_option changed".into()
    });
    bad.check(
        h.contains("(option >= 0 && option <= 5) ? (ScaleTwelfth)(option + kMinTwelfth) : (ScaleTwelfth)6"),
        || "scale_twelfth.h drs_min_twelfth_from_option changed".into(),
    );

    bad.assert_none("scale_twelfth parity");
}

#[test]
fn the_renderer_enum_and_the_graphics_row_use_the_same_ids() {
    let rows = read("gpu/vk/upscaler_rows.h");
    let enums = [
        ("GAME", "Game"),
        ("DLSS", "Dlss"),
        ("FSR3", "Fsr3"),
        ("FSR4", "Fsr4"),
        ("XESS", "Xess"),
        ("SGSR2", "Sgsr2"),
        ("MAKO", "Mako"),
        ("OFF", "Off"),
    ];
    for (name, variant) in enums {
        let re = regex::Regex::new(&format!(r"\b{name}\s*=\s*static_cast<int>\(upscaler_spec::Upscaler::{variant}\)"))
            .unwrap();
        assert!(
            re.is_match(&rows),
            "gpu/vk/upscaler_rows.h: {name} must derive from upscaler_spec::Upscaler::{variant}"
        );
    }
    assert!(
        rows.contains("kUpscalers = static_cast<int>(upscaler_spec::kUpscalerCount)"),
        "gpu/vk/upscaler_rows.h must derive kUpscalers from upscaler_spec::kUpscalerCount",
    );
    let graphics = toml_of("game/mods/graphics/mod.toml");
    let dlss = graphics["settings"].as_array().unwrap().iter().find(|s| s["id"].as_str() == Some("dlss")).unwrap();
    let labels: Vec<&str> = dlss["options"]
        .as_array()
        .unwrap()
        .iter()
        .map(|o| o.as_str().or_else(|| o["label"].as_str()).unwrap())
        .collect();
    let want = [
        "Game's own",
        "NVIDIA DLSS",
        "AMD FSR 3.1",
        "AMD FSR 4",
        "Intel XeSS",
        "Snapdragon GSR 2",
        "MAKO Scaler",
        "Off (no upscaling)",
    ];
    assert_eq!(labels, want, "game/mods/graphics/mod.toml: the Upscaler row's options, by dense engine id 0..=7");
}

#[test]
fn the_generated_tables_exist_and_are_registered() {
    let mut bad = Failures::default();
    let generated =
        ["gpu/vk/upscaler_spec.h", "game/crates/host-sys/src/upscaler_spec.rs", "game/mods/menu/src/upscaler_spec.ts"];
    let paths = read("game/crates/schema/src/paths.rs");
    for rel in generated.iter().chain(&["game/upscalers.toml"]) {
        bad.check(paths.contains(&format!("\"{rel}\"")), || {
            format!("game/crates/schema/src/paths.rs does not register {rel}")
        });
    }
    for rel in generated {
        bad.check(read(rel).contains("Generated by game/tools/schema-gen from game/upscalers.toml"), || {
            format!("{rel} lacks the schema-gen header")
        });
    }
    let auto = read("gpu/vk/auto_settings.h");
    bad.check(auto.contains("#include \"upscaler_spec.h\""), || {
        "gpu/vk/auto_settings.h does not include upscaler_spec.h".into()
    });
    bad.check(
        !regex::Regex::new(r"enum\s*\{\s*GAME\s*=\s*0\s*,\s*DLSS\s*=\s*1\s*,\s*FSR4\s*=\s*4\s*\}")
            .unwrap()
            .is_match(&auto),
        || "gpu/vk/auto_settings.h hand-defines enum { GAME = 0, DLSS = 1, FSR4 = 4 }".into(),
    );
    bad.assert_none("the upscaler tables");
}

#[test]
fn no_stop_array_is_kept_by_hand() {
    let mut bad = Failures::default();
    let banned: [(&str, &[&str]); 3] = [
        (
            "gpu/vk/upscaler_rows.h",
            &["kGameSteps", "kGameTuneSteps", "kDlssSteps", "kFsr3Steps", "kSlider", "slider_snap", "scales_by_mode"],
        ),
        (
            "game/crates/longshot-game/src/engine_rules.rs",
            &["GAME_STEPS", "GAME_TUNE_STEPS", "DLSS_STEPS", "FSR3_STEPS", "SLIDER", "slider_snap", "scales_by_mode"],
        ),
        ("game/mods/menu/src/view.ts", &["GAME_STOPS", "FSR3_STOPS", "SLIDER_STOPS", "SLIDER_DESC"]),
    ];
    for (rel, tokens) in banned {
        let text = read(rel);
        for t in tokens {
            let re = regex::Regex::new(&format!(r"\b{}\b", regex::escape(t))).unwrap();
            bad.check(!re.is_match(&text), || {
                format!("{rel} still holds the stop table {t}: read game/upscalers.toml's")
            });
        }
    }
    bad.assert_none("hand-kept stop arrays");
}

#[test]
fn snap_twelfth_matches_main_percent_distance_and_toml_names_match_labels() {
    let spec = toml_of("game/upscalers.toml");
    let all = spec["upscaler"].as_array().expect("[[upscaler]] entries");
    let rs = read("game/crates/host-sys/src/upscaler_spec.rs");
    let h = read("gpu/vk/upscaler_spec.h");
    let ts = read("game/mods/menu/src/upscaler_spec.ts");

    assert!(h.contains("scale_twelfth::percent_of_twelfth(twelfth)"), "upscaler_spec.h must snap by percent distance");
    assert!(rs.contains("percent_of_twelfth(twelfth)"), "upscaler_spec.rs must snap by percent distance");
    assert!(ts.contains("percentOfTwelfth(twelfth)"), "upscaler_spec.ts must snap by percent distance");

    let pct = |t: i64| -> i64 { (t * 100 + 6) / 12 };
    let snap = |stops: &[i64], twelfth: i64| -> i64 {
        if stops.contains(&twelfth) {
            return twelfth;
        }
        let target = pct(twelfth);
        let mut best = 0;
        let mut best_d = i64::MAX;
        for &t in stops {
            let d = (pct(t) - target).abs();
            if d < best_d || (d == best_d && t > best) {
                best = t;
                best_d = d;
            }
        }
        best
    };

    // Pin main's exact rounded-percent snapping across every twelfth 4..=12 for all 8 engines.
    for u in all {
        let id = u["id"].as_str().unwrap();
        let manual = ints_of(&u["manual_twelfths"]);
        let want: [i64; 9] = match id {
            // Game's own manual stops [6, 8, 9, 10, 12]: 7 (58%) -> 6 (50%, dist 8 vs 9), 10 (83%) stays 10, 11 (92%) -> 12 (100%).
            "game" => [6, 6, 6, 6, 8, 9, 10, 12, 12],
            // DLSS / FSR 4 / XeSS manual stops [4, 6, 7, 8, 9, 10, 11, 12]: 5 (42%) -> 6 (50%), 12 (100%) stays 12 (Native AA).
            "dlss" | "fsr4" | "xess" => [4, 6, 6, 7, 8, 9, 10, 11, 12],
            // FSR 3.1 / GSR 2 / MAKO / Off manual stops [4, 6, 7, 8, 9, 10, 11, 12]: 5 (42%) -> 6 (50%).
            "fsr3" | "sgsr2" | "mako" | "off" => [4, 6, 6, 7, 8, 9, 10, 11, 12],
            other => panic!("unexpected upscaler id {other}"),
        };
        for (idx, t) in (4..=12).enumerate() {
            assert_eq!(snap(&manual, t), want[idx], "{id}: snap({t}) must match main");
        }

        // Verify legacy_toml_name matches choice_name(label) (decl.rs:634) for every engine.
        let label = u["label"].as_str().unwrap();
        let mut slug = String::new();
        for c in label.chars() {
            if c.is_alphanumeric() {
                slug.extend(c.to_lowercase());
            } else if !slug.is_empty() && !slug.ends_with('-') {
                slug.push('-');
            }
        }
        let expected_slug = slug.trim_end_matches('-');
        assert_eq!(
            u["legacy_toml_name"].as_str().unwrap(),
            expected_slug,
            "{id}: legacy_toml_name must match choice_name({label:?})"
        );
    }
}

#[test]
fn all_resolution_lists_are_strictly_ascending_numerically() {
    let spec = toml_of("game/upscalers.toml");
    for u in spec["upscaler"].as_array().expect("[[upscaler]] entries") {
        let id = u["id"].as_str().unwrap();
        for field in ["supported_twelfths", "manual_twelfths", "auto_tune_twelfths"] {
            let vals = ints_of(&u[field]);
            assert!(!vals.is_empty(), "{id}.{field} must not be empty");
            for pair in vals.windows(2) {
                assert!(pair[0] < pair[1], "{id}.{field} must be strictly ascending: {vals:?}");
            }
        }
    }

    let graphics = toml_of("game/mods/graphics/mod.toml");
    let settings = graphics["settings"].as_array().expect("[[settings]]");

    let res = settings.iter().find(|s| s["id"].as_str() == Some("resolution")).expect("resolution");
    let res_opts: Vec<&str> = res["options"].as_array().unwrap().iter().map(|o| o.as_str().unwrap()).collect();
    assert_eq!(res_opts, ["33%", "42%", "50%", "58%", "67%", "75%", "83%", "92%", "100%"]);
    let res_pcts: Vec<u32> = res_opts.iter().map(|s| s.trim_end_matches('%').parse().unwrap()).collect();
    for pair in res_pcts.windows(2) {
        assert!(pair[0] < pair[1], "Render resolution options must be strictly ascending: {res_opts:?}");
    }

    let drs_min = settings.iter().find(|s| s["id"].as_str() == Some("drs_min_scale")).expect("drs_min_scale");
    let drs_opts: Vec<&str> =
        drs_min["options"].as_array().unwrap().iter().map(|o| o["label"].as_str().unwrap()).collect();
    assert_eq!(drs_opts, ["33%", "42%", "50% (default)", "58%", "67%", "75%"]);
    let drs_pcts: Vec<u32> = drs_opts.iter().map(|s| s.split('%').next().unwrap().parse().unwrap()).collect();
    for pair in drs_pcts.windows(2) {
        assert!(pair[0] < pair[1], "Dynamic res. min. options must be strictly ascending: {drs_opts:?}");
    }
}
