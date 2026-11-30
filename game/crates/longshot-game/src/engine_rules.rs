//! What the engine's settings do to each other, the game's now that it owns them: the Quality preset's
//! tables and Auto (this PC), the Render resolution held to the Upscaler's stops, and the run's environment switches
//! over the saved values. Each was the renderer's (`gpu/vk/menu/preset.cpp` `apply_preset` and `apply_auto`,
//! `gpu/vk/upscaler_rows.h` `snap_render`, `gpu/vk/vk_menu.cpp` `menu_init`'s `env_override`s); the tests below hold
//! the tables to the C they came from.
//!
//! Values here are the options file's (a choice's `first` plus its index), as [`crate::options_store`] reads them.

/// The Upscaler row's values (`upscaler_rows.h`): the game's own network, DLSS, DLAA, FSR 3.1, FSR 4, its native AA, Off,
/// XeSS and its Native AA.
pub mod up {
    /// The game's own network.
    pub const GAME: i64 = 0;
    /// NVIDIA DLSS.
    pub const DLSS: i64 = 1;
    /// NVIDIA DLAA.
    pub const DLAA: i64 = 2;
    /// AMD FSR 3.1.
    pub const FSR3: i64 = 3;
    /// AMD FSR 4.
    pub const FSR4: i64 = 4;
    /// AMD FSR 4's native AA.
    pub const FSR4_AA: i64 = 5;
    /// No upscaler.
    pub const OFF: i64 = 6;
    /// Intel XeSS.
    pub const XESS: i64 = 7;
    /// Intel XeSS's Native AA.
    pub const XESS_AA: i64 = 8;
    /// How many.
    pub const COUNT: i64 = 9;
}

/// The Render resolution's values' shares of the output in percent (`kPercent`): 0 Auto, then 100, 75, 67, 50, 58, 33,
/// 42, 83 and 92.
pub const PERCENT: [i64; 10] = [0, 100, 75, 67, 50, 58, 33, 42, 83, 92];
/// The game's own network's Render resolution steps (`kGameSteps`).
pub const GAME_STEPS: [i64; 5] = [0, 1, 2, 3, 4];
/// DLSS's, FSR 4's and XeSS's modes (`kDlssSteps`).
pub const DLSS_STEPS: [i64; 5] = [0, 3, 5, 4, 6];
/// FSR 3.1's (`kFsr3Steps`).
pub const FSR3_STEPS: [i64; 9] = [0, 1, 9, 8, 2, 3, 5, 4, 6];
/// Off's (`kOffSteps`).
pub const OFF_STEPS: [i64; 6] = [0, 1, 2, 3, 4, 6];
/// The slider of the engines with a Native (`kSlider`): 92 % down to 33 %.
pub const SLIDER: [i64; 7] = [9, 8, 2, 3, 5, 4, 6];

fn percent(v: i64) -> i64 {
    usize::try_from(v).ok().and_then(|i| PERCENT.get(i).copied()).unwrap_or(0)
}

fn full_scale(u: i64) -> bool {
    matches!(u, up::DLAA | up::FSR4_AA | up::XESS_AA)
}

fn scales_by_mode(u: i64) -> bool {
    matches!(u, up::DLSS | up::FSR3 | up::FSR4 | up::XESS)
}

fn engine(u: i64) -> i64 {
    match u {
        up::DLAA => up::DLSS,
        up::FSR4_AA => up::FSR4,
        up::XESS_AA => up::XESS,
        u => u,
    }
}

fn has_native(engine: i64) -> bool {
    matches!(engine, up::DLSS | up::FSR4 | up::XESS)
}

fn steps(u: i64) -> &'static [i64] {
    if u == up::FSR3 {
        &FSR3_STEPS
    } else if scales_by_mode(u) {
        &DLSS_STEPS
    } else if u == up::OFF {
        &OFF_STEPS
    } else {
        &GAME_STEPS
    }
}

/// `snap`: `v` as one of the upscaler's steps, itself when it is one, else the nearest in size (the larger on a tie);
/// Auto stays Auto, and a full-size upscaler leaves `v` as it is.
fn snap(u: i64, v: i64) -> i64 {
    if full_scale(u) || percent(v) == 0 {
        return if percent(v) == 0 { 0 } else { v };
    }
    let (mut best, mut best_d) = (v, i64::MAX);
    for &s in steps(u) {
        if s == v {
            return v;
        }
        if percent(s) == 0 {
            continue;
        }
        let d = (percent(s) - percent(v)).abs();
        if d < best_d || (d == best_d && percent(s) > percent(best)) {
            (best, best_d) = (s, d);
        }
    }
    best
}

/// `slider_snap`: `v` as one of [`SLIDER`]'s stops, the nearest by size (the first on a tie); Auto stays.
fn slider_snap(v: i64) -> i64 {
    if percent(v) == 0 {
        return 0;
    }
    let (mut best, mut best_d) = (SLIDER[0], i64::MAX);
    for &s in &SLIDER {
        let d = (percent(s) - percent(v)).abs();
        if d < best_d {
            (best, best_d) = (s, d);
        }
    }
    best
}

/// `snap_render`: the Render resolution `v` on the stops the upscaler `u` takes.
#[must_use]
pub fn snap_render(u: i64, v: i64) -> i64 {
    if has_native(engine(u)) { slider_snap(v) } else { snap(u, v) }
}

/// A Render resolution stop that is the engine's Native (full scale), not a percentage (`kNativeStop`).
pub const NATIVE_STOP: i64 = -1;
/// The Render resolution Dynamic resolution's Off falls back to with none remembered: Quality, 67 %.
pub const QUALITY: i64 = 3;

/// The engine's full-scale Native (`native_of`): DLAA, FSR 4's AA, XeSS's AA; `None` for one with none.
fn native_of(engine: i64) -> Option<i64> {
    match engine {
        up::DLSS => Some(up::DLAA),
        up::FSR4 => Some(up::FSR4_AA),
        up::XESS => Some(up::XESS_AA),
        _ => None,
    }
}

/// Whether a Render resolution value is a fixed stop (a percentage), not Auto.
#[must_use]
pub fn fixed_stop(v: i64) -> bool {
    percent(v) != 0
}

/// `dynamic_resolution_on`: Dynamic resolution as its row shows it, from the Upscaler and the Render resolution: on
/// for Auto (0) where the upscaler does not run at full scale.
#[must_use]
pub fn dynamic_resolution_on(u: i64, res: i64) -> bool {
    !full_scale(u) && percent(res) == 0
}

/// `toggle_dynamic_resolution`: Dynamic resolution turned on or off, as `(resolution, upscaler)` lines, keeping the
/// last fixed stop in `last_fixed` across the toggles (Quality 67 % with none; Native when it left one). On: Auto (0),
/// and a full-scale upscaler goes to its engine. Off: the last fixed stop on the engine's steps, or its Native again.
#[must_use]
pub fn toggle_dynamic_resolution(u: i64, res: i64, enable: bool, last_fixed: &mut i64) -> (i64, i64) {
    let e = engine(u);
    if enable {
        if full_scale(u) && native_of(e).is_some() {
            *last_fixed = NATIVE_STOP;
        } else if percent(res) != 0 {
            *last_fixed = res;
        }
        return (0, e);
    }
    if *last_fixed == NATIVE_STOP
        && let Some(native) = native_of(e)
    {
        return (res, native);
    }
    let pick = if percent(*last_fixed) != 0 { *last_fixed } else { QUALITY };
    let snapped = snap_render(e, pick);
    (if percent(snapped) != 0 { snapped } else { QUALITY }, e)
}

/// The capability that lets an Upscaler value run (`LsCapabilities.has`), `None` for those that always run.
fn upscaler_cap(u: i64) -> Option<&'static str> {
    Some(match u {
        up::DLSS => "dlss",
        up::DLAA => "dlaa",
        up::FSR3 => "fsr3",
        up::FSR4 => "fsr4",
        up::FSR4_AA => "fsr4Aa",
        up::XESS => "xess",
        up::XESS_AA => "xessAa",
        _ => return None,
    })
}

/// The upscaler that runs for the Upscaler row's `u` on this PC: `u` when it can run here (`has` the capability's), else
/// the game's own, as the renderer falls back.
#[must_use]
pub fn running_upscaler(u: i64, has: impl Fn(&str) -> bool) -> i64 {
    if !(0..up::COUNT).contains(&u) {
        return up::GAME;
    }
    match upscaler_cap(u) {
        Some(cap) if !has(cap) => up::GAME,
        _ => u,
    }
}

/// The Quality preset's tiers' rows (`apply_preset`'s switch), Minimum to Ultra: Render resolution, Window scaling
/// filter, Sharpness, Frame pacing, Game speed and Profile.
pub const PRESETS: [[i64; 6]; 5] = [
    [4, 2, 30, 1, 1, 1], // Minimum (4GB VRAM / iGPU)
    [2, 2, 30, 1, 1, 1], // Low (6GB VRAM)
    [1, 1, 30, 1, 1, 0], // Balanced (8GB VRAM)
    [1, 2, 40, 1, 1, 0], // High (12GB VRAM)
    [1, 2, 50, 1, 1, 0], // Ultra (16GB+ VRAM)
];
/// The keys of [`PRESETS`]' columns.
pub const PRESET_KEYS: [&str; 6] =
    ["resolution", "upscaling", "sharpness", "frame_pacing", "game_speed", "handheld_profile"];
/// The Quality preset's Auto (this PC).
pub const AUTO_PRESET: i64 = 6;

/// What Auto (this PC) chose for this PC (the renderer's `auto_choice`, from `LsCapabilities`): its tier (0 none yet),
/// Upscaler and Render resolution (0 the tier's).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct AutoChoice {
    /// 1 Minimum to 5 Ultra, 0 not known.
    pub tier: i64,
    /// Its Upscaler row value.
    pub upscaler: i64,
    /// Its Render resolution row value, 0 the tier's.
    pub resolution: i64,
}

/// The lines a Quality preset `p` sets (`apply_preset`, `apply_auto`), given the Upscaler row's value now and whether
/// an upscaler runs here. Custom (0) sets `memory_budget` alone; Auto (6) with no choice yet sets nothing. The preset
/// itself is not among them (the caller set it); the Shadow resolution's Auto is [`SHADOW_RESOLUTION`]'s.
#[must_use]
pub fn preset_lines(p: i64, dlss: i64, has: impl Fn(&str) -> bool, auto: AutoChoice) -> Vec<(&'static str, i64)> {
    if p == AUTO_PRESET {
        if auto.tier < 1 || auto.tier > 5 {
            return Vec::new();
        }
        // (the Upscaler first: the tier's Render resolution is snapped to it)
        let mut out = vec![("dlss", auto.upscaler)];
        out.extend(preset_lines(auto.tier, auto.upscaler, &has as &dyn Fn(&str) -> bool, AutoChoice::default()));
        let set = |out: &mut Vec<(&'static str, i64)>, k: &'static str, v: i64| {
            if let Some(l) = out.iter_mut().find(|l| l.0 == k) {
                l.1 = v;
            } else {
                out.push((k, v));
            }
        };
        if auto.tier == 1 {
            set(&mut out, "upscaling", 0);
            set(&mut out, "sharpness", 0);
        }
        set(&mut out, "handheld_profile", 0);
        if auto.resolution != 0 {
            set(&mut out, "resolution", snap_render(running_upscaler(auto.upscaler, &has), auto.resolution));
        }
        return out;
    }
    let mut out = Vec::new();
    if let Some(row) = usize::try_from(p - 1).ok().and_then(|i| PRESETS.get(i)) {
        out.extend(PRESET_KEYS.iter().zip(row).map(|(k, v)| (*k, *v)));
        let res = snap_render(running_upscaler(dlss, &has), row[0]);
        out[0].1 = res;
    }
    out.push(("memory_budget", p.clamp(0, 5)));
    out
}

/// The shadows system mod's setting a tier sets to its Auto (0): `(mod's key, value)`.
pub const SHADOW_RESOLUTION: (&str, i32) = ("shadow_resolution", 0);

#[cfg(test)]
mod tests {
    #[test]
    fn dynamic_resolution_toggles_as_the_renderers_row_did() {
        let mut last = QUALITY;
        // (on from a fixed stop: Auto, the stop kept; off again: the stop back)
        assert_eq!(toggle_dynamic_resolution(up::DLSS, 5, true, &mut last), (0, up::DLSS));
        assert_eq!(last, 5);
        assert!(dynamic_resolution_on(up::DLSS, 0) && !dynamic_resolution_on(up::DLSS, 5));
        assert_eq!(toggle_dynamic_resolution(up::DLSS, 0, false, &mut last), (5, up::DLSS));
        // (on from DLAA: its engine, Native kept; off: DLAA again)
        assert_eq!(toggle_dynamic_resolution(up::DLAA, 0, true, &mut last), (0, up::DLSS));
        assert_eq!(last, NATIVE_STOP);
        assert_eq!(toggle_dynamic_resolution(up::DLSS, 0, false, &mut last), (0, up::DLAA));
        assert!(!dynamic_resolution_on(up::DLAA, 0), "a full-scale upscaler is never dynamic");
        // (none remembered: Quality)
        let mut none = 0;
        assert_eq!(toggle_dynamic_resolution(up::DLSS, 0, false, &mut none), (QUALITY, up::DLSS));
    }

    use super::*;

    fn repo_file(rel: &str) -> String {
        let path = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..").join(rel);
        std::fs::read_to_string(&path).unwrap_or_else(|e| panic!("{}: {e}", path.display()))
    }

    /// The numbers of `constexpr int <name>[] = {...};` in a C++ file.
    fn c_array(src: &str, name: &str) -> Vec<i64> {
        let at = src.find(&format!("constexpr int {name}[] = {{")).unwrap_or_else(|| panic!("{name} not found"));
        let body = &src[at..];
        let open = body.find('{').unwrap_or(0) + 1;
        let close = body.find('}').unwrap_or(0);
        body[open..close].split(',').map(|n| n.trim().parse().unwrap_or_else(|_| panic!("{name}: {n}"))).collect()
    }

    #[test]
    fn the_render_resolution_tables_are_the_renderers() {
        let src = repo_file("gpu/vk/upscaler_rows.h");
        assert_eq!(c_array(&src, "kPercent"), PERCENT);
        assert_eq!(c_array(&src, "kGameSteps"), GAME_STEPS);
        assert_eq!(c_array(&src, "kDlssSteps"), DLSS_STEPS);
        assert_eq!(c_array(&src, "kFsr3Steps"), FSR3_STEPS);
        assert_eq!(c_array(&src, "kOffSteps"), OFF_STEPS);
        assert_eq!(c_array(&src, "kSlider"), SLIDER);
        assert!(src.contains(
            "enum { GAME = 0, DLSS = 1, DLAA = 2, FSR3 = 3, FSR4 = 4, FSR4_AA = 5, OFF = 6, XESS = 7, XESS_AA = 8, kUpscalers = 9 };"
        ));
    }

    #[test]
    fn the_presets_tables_are_the_renderers() {
        let src = repo_file("gpu/vk/menu/preset.cpp");
        let names = ["resolution", "upscale", "sharpness", "pace", "realtime", "handheld"];
        for (tier, row) in PRESETS.iter().enumerate() {
            let case = format!("case {}:", tier + 1);
            let at = src.find(&case).unwrap_or_else(|| panic!("{case}"));
            let body = &src[at..at + src[at..].find("break;").unwrap_or(0)];
            for (name, want) in names.iter().zip(row) {
                let pat = format!("opts.{name} = ");
                let p = body.find(&pat).unwrap_or_else(|| panic!("{case} {name}")) + pat.len();
                let got: i64 = body[p..].split(';').next().unwrap_or("").trim().parse().unwrap_or(-1);
                assert_eq!(got, *want, "{case} opts.{name}");
            }
        }
        assert!(src.contains("opts.budget = p;"), "memory_budget is the tier");
        assert!(src.contains("if (c.tier == 1) opts.upscale = 0, opts.sharpness = 0;"));
        assert!(src.contains("opts.handheld = 0;"));
        assert!(src.contains("menu_game_set(\"shadow_resolution\", 0)"));
    }

    #[test]
    fn a_preset_snaps_its_resolution_to_the_upscaler() {
        let all = |_: &str| true;
        let none = |_: &str| false;
        // (Minimum's 50 % is on DLSS's slider; Balanced's 100 % is not: its nearest stop, 92 %)
        assert_eq!(preset_lines(1, up::DLSS, all, AutoChoice::default())[0], ("resolution", 4));
        assert_eq!(preset_lines(3, up::DLSS, all, AutoChoice::default())[0], ("resolution", 9));
        assert_eq!(preset_lines(3, up::GAME, all, AutoChoice::default())[0], ("resolution", 1));
        assert_eq!(preset_lines(3, up::DLSS, none, AutoChoice::default())[0], ("resolution", 1), "DLSS not here");
        assert_eq!(preset_lines(0, 0, all, AutoChoice::default()), [("memory_budget", 0)]);
        let a = preset_lines(AUTO_PRESET, 0, all, AutoChoice { tier: 1, upscaler: up::DLSS, resolution: 6 });
        assert!(
            a.contains(&("dlss", up::DLSS)) && a.contains(&("upscaling", 0)) && a.contains(&("handheld_profile", 0))
        );
        assert!(a.contains(&("resolution", 6)) && a.contains(&("memory_budget", 1)));
        assert!(preset_lines(AUTO_PRESET, 0, all, AutoChoice::default()).is_empty(), "no choice yet");
        assert_eq!(a[0], ("dlss", up::DLSS), "Auto's Upscaler first: the tier's Render resolution is snapped to it");
        for p in 0..=AUTO_PRESET {
            let auto = AutoChoice { tier: 3, upscaler: up::DLSS, resolution: 0 };
            assert!(
                preset_lines(p, 0, all, auto).iter().all(|l| l.0 != "output_res"),
                "{p}: no preset sets the Output resolution (read at the start, before the card is known)"
            );
        }
    }

    /// The settings a Quality preset sets (its columns, the Shadow resolution's Auto, the memory budget and the preset
    /// itself) turn the preset to Custom when they change, and every other saved setting is presetExempt and leaves it:
    /// but the Upscaler, which moves Render resolution to its own steps, so the preset's resolution may not hold.
    #[test]
    fn a_setting_no_preset_sets_leaves_the_preset_alone() {
        use api::settings::{SettingDecl, Store};
        let set: Vec<&str> =
            PRESET_KEYS.iter().copied().chain([SHADOW_RESOLUTION.0, "memory_budget", "quality_preset"]).collect();
        let decls: Vec<SettingDecl> =
            crate::options_store::area_decls().into_iter().filter(|d| d.store == Store::Options).collect();
        assert!(decls.len() >= 30, "{} saved settings", decls.len());
        for d in &decls {
            let wanted = !set.contains(&&*d.key) && d.key != "dlss";
            assert_eq!(d.preset_exempt, wanted, "{}: presetExempt", d.key);
        }
    }

    /// Frame generation, its multiplier, who makes the frames and the Game frame rate cap are no preset's: presetExempt,
    /// at once (no restart), and set by no preset's lines.
    #[test]
    fn presets_leave_frame_generation_and_the_frame_rate_cap() {
        let decls = crate::options_store::area_decls();
        for key in ["frame_generation", "frame_generation_multiplier", "frame_generation_by", "frame_rate_cap"] {
            let d = decls.iter().find(|d| d.key == key).unwrap_or_else(|| panic!("{key} declared"));
            assert!(d.preset_exempt && !d.restart, "{key}: a row a preset leaves alone, at once");
            for p in 0..=5 {
                assert!(
                    preset_lines(p, 0, |_| true, AutoChoice::default()).iter().all(|l| l.0 != key),
                    "{p} sets {key}"
                );
            }
            let auto = AutoChoice { tier: 3, upscaler: 1, resolution: 2 };
            assert!(preset_lines(AUTO_PRESET, 1, |_| true, auto).iter().all(|l| l.0 != key), "Auto sets {key}");
        }
        assert_eq!(decls.iter().find(|d| d.key == "frame_rate_cap").map(|d| &*d.label), Some("Game frame rate cap"));
    }
}
