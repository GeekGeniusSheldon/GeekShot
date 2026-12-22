//! `LONGSHOT_SET`: any mod's setting set for one run, from the environment (`longshot-builder play --set id:key=value`
//! passes it): `LONGSHOT_SET="system/cheats:debug_tools=1,system/skip-title:skip_opening=on"`. Each entry is a mod's id,
//! `:`, a setting's key, `=` and a value written as the options file writes it (a toggle `1`/`0` or `true`/`false`, a
//! choice's index, a number, a text; `\,` is a comma in a value). The value holds for the run alone: it is never written
//! to the options file or the mod's storage, and the setting reads it over the player's
//! (`api::settings::Settings`'s run value). One the setting does not take is said in the log and the player's value used;
//! a malformed entry is said once and left out. Replaces the switches that each set one setting
//! (`HOS_GAME_CHEATS`, `HOS_GAME_PROTECT_HEARTS`, `HOS_SKIP_OPENING`, `HOS_DISCORD_APP_ID`).

use std::collections::BTreeMap;
use std::sync::OnceLock;

/// The switch's name.
pub const SWITCH: &str = "LONGSHOT_SET";

/// The entries of a `LONGSHOT_SET` value ([`api::settings::run_entries`]: the builder reads them by the same rule).
pub use api::settings::run_entries::parse;

/// The run's settings from the environment, read once (each said in the log): `LONGSHOT_SET`'s entries over the
/// switches' ([`switches`]). A benchmark preset's run's own ([`benchmark_final`]) are over these and the command line's.
#[must_use]
pub fn env() -> BTreeMap<(String, String), String> {
    static SET: OnceLock<BTreeMap<(String, String), String>> = OnceLock::new();
    SET.get_or_init(|| {
        let mut all = switches(host_sys::paths::switch);
        if let Some(text) = host_sys::paths::switch(SWITCH) {
            all.extend(said(SWITCH, parse(&text)));
        }
        all
    })
    .clone()
}

/// A benchmark run's own settings, read once: every run's ([`benchmark_every_run`]: uncapped, V-Sync off, no
/// fast-forward, ...) in every benchmark run, preset or not; in a preset's run the Graphics and Display tabs' defaults
/// ([`benchmark_standard`]) under `LONGSHOT_SET` (the builder's: the preset's size, no upscaler) too. They hold over
/// every other override of the run (a switch, the game's `--set` or `--settings`): each one they beat is said in the
/// log ([`benchmark_conflicts`]). Empty in any other run.
#[must_use]
pub fn benchmark_final() -> BTreeMap<(String, String), String> {
    static SET: OnceLock<BTreeMap<(String, String), String>> = OnceLock::new();
    SET.get_or_init(|| {
        let Some(run) = api::benchmark::run_of(host_sys::paths::switch) else { return BTreeMap::new() };
        let mut all = benchmark_standard(host_sys::paths::switch);
        if !all.is_empty()
            && let Some(text) = host_sys::paths::switch(SWITCH)
        {
            let set = parse(&text).0;
            for name in benchmark_set_conflicts(run.preset.as_deref(), &all, &set) {
                host_sys::log::warn(&format!("benchmark: LONGSHOT_SET sets {name}, not the preset's standard value"));
                api::benchmark::mark_conflict(&name);
            }
            all.extend(set);
        }
        // (last: no entry of the run, the builder's LONGSHOT_SET included, makes a benchmark capped, synced or fast)
        all.extend(benchmark_every_run());
        all
    })
    .clone()
}

/// The settings every benchmark run holds, preset or not (`longshot-builder`'s benchmark.rs `EVERY_RUN`, kept in
/// step): a cap, V-Sync or fast-forward would measure them, not the PC.
#[must_use]
pub fn benchmark_every_run() -> BTreeMap<(String, String), String> {
    [
        ("system/skip-title", "skip_opening", "1"),
        ("system/graphics", "vsync", "2"),
        ("system/graphics", "frame_rate_cap", "8"),
        ("system/developer", "autosave:", "0"),
        ("system/fps-counter", "fps_counter", "5"),
        ("system/controls", "mouse_camera", "2"),
        ("system/developer", "skip_cinematics", "1"),
        // (the Fast-forward keybind: no key and no chord)
        ("system/gameplay", "fast_forward_trigger", ""),
    ]
    .into_iter()
    .map(|(id, key, v)| ((id.to_owned(), key.to_owned()), v.to_owned()))
    .collect()
}

/// The output size of benchmark preset `preset` (the builder's `output_res`, `longshot-builder`'s benchmark.rs).
fn preset_size(preset: &str) -> Option<&'static str> {
    [("720p", "1280x720"), ("1080p", "1920x1080"), ("1440p", "2560x1440"), ("4k", "3840x2160")]
        .into_iter()
        .find(|(n, _)| *n == preset)
        .map(|(_, s)| s)
}

/// The builder's own `LONGSHOT_SET` entries in a run of benchmark preset `preset` (`longshot-builder`'s benchmark.rs:
/// `EVERY_RUN` and the preset's), as (id, key) and value.
fn benchmark_builder_own(preset: &str) -> BTreeMap<(String, String), String> {
    let mut own = benchmark_every_run();
    let mut preset_own: Vec<(&str, &str, String)> = vec![
        ("system/graphics", "dlss", "off-no-upscaling".into()),
        ("system/graphics", "dynamic_resolution", "0".into()),
        ("system/graphics", "resolution", "1".into()),
        ("system/graphics", "frame_generation", "0".into()),
    ];
    if let Some(size) = preset_size(preset) {
        preset_own.push(("system/graphics", "output_res", size.into()));
    }
    own.extend(preset_own.into_iter().map(|(id, key, v)| ((id.to_owned(), key.to_owned()), v)));
    own
}

/// The `LONGSHOT_SET` entries of a run of benchmark preset `preset` that are not its standard value (the builder's
/// own, else the tabs' default in `standard`): each as `id:key=value`. They hold (the player asked for them), but the
/// run is no clean run of the preset. None with no preset.
#[must_use]
pub fn benchmark_set_conflicts(
    preset: Option<&str>,
    standard: &BTreeMap<(String, String), String>,
    set: &BTreeMap<(String, String), String>,
) -> Vec<String> {
    let Some(preset) = preset else { return Vec::new() };
    let own = benchmark_builder_own(preset);
    set.iter()
        .filter(|(k, v)| own.get(*k).or_else(|| standard.get(*k)).is_some_and(|want| want != *v))
        .map(|((id, key), v)| format!("{id}:{key}={v}"))
        .collect()
}

/// Says in the log, and marks on the run ([`api::benchmark::mark_conflict`]), each of `over`'s settings (from `from`:
/// a switch, `--set`, `--settings`) that a benchmark preset's own `held` set otherwise: the preset's value holds.
pub fn benchmark_conflicts(
    from: &str,
    over: &BTreeMap<(String, String), String>,
    held: &BTreeMap<(String, String), String>,
) {
    for ((id, key), value) in over {
        if let Some(v) = held.get(&(id.clone(), key.clone()))
            && v != value
        {
            host_sys::log::warn(&format!(
                "benchmark: {from} sets {id}'s {key} to {value}: the benchmark's {v} holds for this run"
            ));
            api::benchmark::mark_conflict(&format!("{id}:{key}={value} ({from}, not used)"));
        }
    }
}

/// The launch options a benchmark run cannot hold its settings over (the host reads them itself), said in the log and
/// marked on the run (`benchmark.run()`'s `conflicts`): its numbers are not a clean run's. `read`: a switch's value.
pub fn benchmark_launch_conflicts(read: impl Fn(&str) -> Option<String>) -> Vec<String> {
    let mut out = Vec::new();
    if api::benchmark::run_of(&read).is_none() {
        return out;
    }
    // (present at all, as the host takes it: host/nn_vi.c reads an empty or unknown value as its 60)
    if let Some(v) = read("HOS_FPS_MAX") {
        out.push(if v.trim().is_empty() {
            "HOS_FPS_MAX (empty: 60)".to_owned()
        } else {
            format!("HOS_FPS_MAX={}", v.trim())
        });
    }
    for why in &out {
        host_sys::log::warn(&format!("benchmark: {why} caps the frame rate over the benchmark's uncapped run"));
        api::benchmark::mark_conflict(why);
    }
    // (host/nn_vi.c reads it itself, over the Resolution setting: a preset's 100% or the player's own)
    if let Some(v) = read("HOS_RES_SCALE") {
        let why = format!("HOS_RES_SCALE={}", v.trim());
        host_sys::log::warn(&format!("benchmark: {why} sets the render scale over the benchmark's settings"));
        api::benchmark::mark_conflict(&why);
        out.push(why);
    }
    out
}

/// The Graphics and Display tabs' rows a benchmark preset's run leaves to the player: the screen and the device it runs
/// on, the HUD's placement, the benchmark's own rows. `quality_preset` is set to Custom, never its default (Auto (this PC)
/// picks per PC).
const NOT_STANDARD: [&str; 10] = [
    "fullscreen",
    "fullscreen_monitor",
    "fullscreen_mode",
    "gpu_device",
    "headset",
    "custom_output_size",
    "output_res",
    "ultrawide",
    "ultrawide_menus",
    "fill_title_screen",
];

/// Benchmark presets hold Display, Graphics and View Distance & Vegetation at their defaults,
/// except that the distance preset is pinned to Original. Include the fog cap independently of area profiles.
const STANDARD_TABS: [&str; 3] = ["graphics", "display", "sim_turf_settings"];

/// A benchmark preset's run (#2501: `LONGSHOT_BENCHMARK` and a `LONGSHOT_BENCHMARK_PRESET`): every setting on the
/// Graphics and Display tabs at its default (native and script system mods'), so two PCs' runs of one preset draw the
/// same; Quality preset Custom. Below `LONGSHOT_SET`, which holds the preset's own rows (its size, no upscaler) and every
/// run's; over the switches and the command line ([`benchmark_final`]). Empty in any other run. `read`: a switch's value.
#[must_use]
pub fn benchmark_standard(read: impl Fn(&str) -> Option<String>) -> BTreeMap<(String, String), String> {
    let mut set = BTreeMap::new();
    // (the run as the game arms it: a benchmark start, a preset it knows)
    let Some(preset) = api::benchmark::run_of(&read).and_then(|r| r.preset) else { return set };
    for (id, decls) in system_settings() {
        set.extend(standard_values(&id, &decls));
    }
    host_sys::log::info(&format!(
        "benchmark: preset {preset}: the Graphics and Display tabs' {} settings at their defaults for this run (Quality preset Custom)",
        set.len()
    ));
    set
}

/// Every system mod's setting declarations, by mod id: the native mods' ([`crate::registry::NATIVE_MODS`]) and the
/// script system mods' (`runtime = "js"`, their `mod.toml` as the build embedded it, [`api::system_disk::built`]).
fn system_settings() -> Vec<(String, Vec<api::settings::decl::SettingDecl>)> {
    let mut all: Vec<(String, Vec<api::settings::decl::SettingDecl>)> = crate::registry::NATIVE_MODS
        .iter()
        .map(|m| (m.manifest().id.to_string(), m.manifest().settings.to_vec()))
        .collect();
    for (name, files) in api::system_disk::built() {
        let Some((_, text)) = files.iter().find(|(p, _)| *p == "mod.toml") else { continue };
        match api::manifest::parse_toml(text, api::manifest::Reader::System) {
            Ok(man) if !all.iter().any(|(id, _)| *id == man.id) => {
                all.push((man.id.clone(), man.settings.iter().map(api::settings::decl::decl_of).collect()));
            }
            Ok(_) => {}
            Err(e) => host_sys::log::warn(&format!("benchmark: system mod {name}'s mod.toml not read ({e:?})")),
        }
    }
    all
}

/// The Graphics and Display tabs' settings of mod `id` a preset holds at their defaults, as options-file lines.
fn standard_values(id: &str, decls: &[api::settings::decl::SettingDecl]) -> BTreeMap<(String, String), String> {
    use api::settings::decl::SettingValue;
    let mut set = BTreeMap::new();
    for d in decls {
        let key = d.key.as_ref();
        if (!STANDARD_TABS.contains(&d.section.tab.as_ref()) && key != "fog_resolution_limit")
            || d.native.hidden
            || NOT_STANDARD.contains(&key)
            || key.starts_with("hud_")
            || key.contains("benchmark")
        {
            continue;
        }
        let value = match &d.default {
            _ if key == "view_distance_preset" => "2".to_owned(),
            _ if key == "quality_preset" => "0".to_owned(),
            _ if d.native.codec == api::settings::Codec::Resolution => "0".to_owned(),
            SettingValue::Bool(b) => u8::from(*b).to_string(),
            SettingValue::Int(n) => n.to_string(),
            SettingValue::Number(n) => n.to_string(),
            SettingValue::Text(t) => t.clone(),
            SettingValue::Keybind { .. } | SettingValue::None => continue,
        };
        set.insert((id.to_owned(), key.to_owned()), value);
    }
    set
}

/// The settings the environment's switches set (a system mod's setting's `"switch"`, `gpu/vk/switches.def`'s
/// `SETTING` rows): one in the game's environment (the builder resolves `longshot_env.txt` into it) sets its setting for the run, as `LONGSHOT_SET`
/// would. Each said in the log, a value its setting does not take too (and left out). `read`: a switch's value.
#[must_use]
pub fn switches(read: impl Fn(&str) -> Option<String>) -> BTreeMap<(String, String), String> {
    let mut set = BTreeMap::new();
    if read("RX_VK_TEST_AGENT").is_some_and(|agent| !agent.trim().is_empty()) {
        // Options-file indices: Dev and Bottom left in system/fps-counter.
        for (key, value) in [("fps_counter", "5"), ("fps_counter_position", "3")] {
            set.insert(("system/fps-counter".into(), key.into()), value.into());
        }
        // A copied checkpoint is named by the run profile. An agent label
        // alone must not make the game pick the player's most recent save.
        if read("HOS_START_SLOT").is_some_and(|slot| slot.parse::<u32>().is_ok()) {
            set.insert(("system/skip-title".into(), "skip_title_screen".into()), "1".into());
        }
    }
    for m in &crate::registry::NATIVE_MODS {
        let id = m.manifest().id.to_string();
        for d in m.manifest().settings.iter() {
            let Some(name) = d.native.switch.as_deref() else { continue };
            let Some(text) = read(name) else { continue };
            match api::settings::decl::switch_value(d, &text) {
                Ok(v) => {
                    host_sys::log::info(&format!("{name}={text}: {id}'s {} is {v} for this run", d.key));
                    set.insert((id.clone(), d.key.to_string()), v);
                }
                Err(why) => host_sys::log::warn(&format!("{name}={text}: {why}, so {id}'s {} is left as it is", d.key)),
            }
        }
    }
    set
}

/// The game's command line's `--set` entries (`crate::modtool::run_settings`), the same form, read once.
#[must_use]
pub fn cli() -> BTreeMap<(String, String), String> {
    static SET: OnceLock<BTreeMap<(String, String), String>> = OnceLock::new();
    SET.get_or_init(|| {
        let mut all = BTreeMap::new();
        for s in crate::modtool::run_settings().0 {
            all.extend(said("--set", parse(&s)));
        }
        all
    })
    .clone()
}

fn said(
    from: &str,
    (set, bad): (BTreeMap<(String, String), String>, Vec<String>),
) -> BTreeMap<(String, String), String> {
    for why in bad {
        host_sys::log::warn(&format!("{from}: {why}: left out"));
    }
    for ((id, key), value) in &set {
        host_sys::log::info(&format!("{from}: {id}'s {key} is {value} for this run"));
    }
    set
}

fn entries() -> &'static BTreeMap<(String, String), String> {
    static SET: OnceLock<BTreeMap<(String, String), String>> = OnceLock::new();
    // (the command line's over the environment's; a benchmark preset's own over both, each it beats said)
    SET.get_or_init(|| {
        let (env, cli, held) = (env(), cli(), benchmark_final());
        benchmark_conflicts("a switch", &env, &held);
        benchmark_conflicts("--set", &cli, &held);
        let mut all = env;
        all.extend(cli);
        all.extend(held);
        all
    })
}

/// The run's value of mod `id`'s setting `key`, as an options-file line, when the game's `--set` or `LONGSHOT_SET`
/// names it.
#[must_use]
pub fn get(id: &str, key: &str) -> Option<String> {
    entries().get(&(id.to_owned(), key.to_owned())).cloned()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_switch_sets_its_setting_for_the_run() {
        let mut names = std::collections::BTreeSet::new();
        for d in crate::registry::NATIVE_MODS.iter().flat_map(|m| m.manifest().settings.iter()) {
            if let Some(n) = &d.native.switch {
                assert!(names.insert(n.clone()), "{n} sets two settings");
            }
        }
        // (each switch alone, with a value its setting takes: that setting, and only it, set for the run)
        for d in crate::registry::NATIVE_MODS.iter().flat_map(|m| m.manifest().settings.iter()) {
            let Some(name) = d.native.switch.clone() else { continue };
            let tries = ["1", "0", "2", "on"]
                .into_iter()
                .map(str::to_owned)
                .chain(d.native.switch_values.iter().flat_map(|v| v.split('|').map(str::to_owned)));
            let Some(text) = tries.into_iter().find(|t| api::settings::decl::switch_value(d, t).is_ok()) else {
                panic!("{name}: no value of 1, 0, 2, on or its switchValues sets {}", d.key);
            };
            let got = switches(|n| (n == name).then(|| text.clone()));
            assert_eq!(got.len(), 1, "{name}={text} alone set: {got:?}");
            assert_eq!(got.keys().next().map(|(_, k)| k.as_str()), Some(&*d.key), "{name} sets its own setting");
        }
        assert!(switches(|_| None).is_empty(), "no switch, nothing set");
    }

    #[test]
    fn an_agent_autoloads_only_when_the_run_has_a_start_slot() {
        let skip = ("system/skip-title".to_owned(), "skip_title_screen".to_owned());
        let hud = ("system/fps-counter".to_owned(), "fps_counter".to_owned());
        let corner = ("system/fps-counter".to_owned(), "fps_counter_position".to_owned());
        let for_run = |agent: Option<&str>, slot: Option<&str>| {
            switches(|name| match name {
                "RX_VK_TEST_AGENT" => agent.map(str::to_owned),
                "HOS_START_SLOT" => slot.map(str::to_owned),
                _ => None,
            })
        };
        let ready = for_run(Some("renderer"), Some("0"));
        assert_eq!(ready.get(&skip).map(String::as_str), Some("1"));
        assert_eq!(ready.get(&hud).map(String::as_str), Some("5"));
        assert_eq!(ready.get(&corner).map(String::as_str), Some("3"));
        for missing in [None, Some(""), Some("unavailable")] {
            assert!(!for_run(Some("renderer"), missing).contains_key(&skip));
        }
        for ordinary in [None, Some(""), Some(" ")] {
            assert!(for_run(ordinary, Some("0")).is_empty());
        }
    }

    #[test]
    fn a_switch_value_is_its_settings_line() {
        use api::settings::decl::{SettingDecl, switch_value};
        let find = |pred: &dyn Fn(&SettingDecl) -> bool| {
            crate::registry::NATIVE_MODS.iter().flat_map(|m| m.manifest().settings.iter()).find(|d| pred(d)).cloned()
        };
        if let Some(d) = find(&|d| matches!(d.kind, api::settings::decl::SettingKind::Toggle)) {
            assert_eq!(switch_value(&d, "0").as_deref(), Ok("0"));
            assert_eq!(switch_value(&d, "off").as_deref(), Ok("0"));
            assert_eq!(switch_value(&d, "1").as_deref(), Ok("1"));
        }
        let auto_off_on = |d: &SettingDecl| {
            matches!(&d.kind, api::settings::decl::SettingKind::Choice { choices, .. }
                if choices.len() == 3 && choices[0] == "Auto" && choices[1] == "Off" && choices[2] == "On")
                && d.native.switch_values.is_empty()
        };
        if let Some(d) = find(&auto_off_on) {
            assert_eq!(switch_value(&d, "0"), Ok(d.native.saved(1).to_string()), "a switch's 0: Off");
            assert_eq!(switch_value(&d, "1"), Ok(d.native.saved(2).to_string()), "a switch's 1: On");
        }
        // (a scaled one: RX_VK_UPLOAD_BUDGET_MS=12 is 12000 us, stored n + 1; a fraction in percent)
        if let Some(d) = find(&|d| d.key == "upload_budget_us") {
            assert_eq!(switch_value(&d, "12").as_deref(), Ok("12001"));
            assert_eq!(switch_value(&d, "0.5").as_deref(), Ok("501"));
            assert_eq!(switch_value(&d, "0").as_deref(), Ok("1"), "the switch's 0, no deferral, is no Auto");
        }
        if let Some(d) = find(&|d| d.key == "reactive_max_pct") {
            assert_eq!(switch_value(&d, "0.9").as_deref(), Ok("91"));
        }
        if let Some(d) = find(&|d| d.key == "target_reuse_memory") {
            assert_eq!(switch_value(&d, "0"), Ok(d.native.saved(1).to_string()), "the switch's 0 is New, not Auto");
        }
        if let Some(d) = find(&|d| d.native.switch_add == 1) {
            assert_eq!(switch_value(&d, "0").as_deref(), Ok("1"), "a switch's 0 is the setting's 1 (0 is Auto)");
            assert!(switch_value(&d, "x").is_err(), "no number");
        }
    }

    #[test]
    fn the_old_intel_serial_switch_sets_the_intel_shader_compiles_row() {
        // (#3423: a Launcher or longshot_env.txt that still sets RX_VK_NO_INTEL_SERIAL: =1 side by side, =0 one at a time)
        let key = ("system/developer".to_owned(), "intel_shader_compiles".to_owned());
        let d = crate::registry::NATIVE_MODS
            .iter()
            .flat_map(|m| m.manifest().settings.iter())
            .find(|d| d.key == "intel_shader_compiles")
            .expect("the row");
        let run = |text: &'static str| switches(|n| (n == "RX_VK_NO_INTEL_SERIAL").then(|| text.to_owned()));
        assert_eq!(run("1").get(&key), Some(&d.native.saved(1).to_string()), "=1: Side by side");
        assert_eq!(run("0").get(&key), Some(&d.native.saved(2).to_string()), "=0: One at a time");
        for on in ["on", "ON", "true", "yes"] {
            assert_eq!(run(on).get(&key), Some(&d.native.saved(1).to_string()), "={on}: Side by side");
        }
        for other in ["2", "maybe", "serial"] {
            assert_eq!(
                run(other).get(&key),
                Some(&d.native.saved(1).to_string()),
                "={other}: any other value is Side by side, as before"
            );
        }
        assert_eq!(run("").get(&key), Some(&d.native.saved(2).to_string()), "empty: One at a time, as before");
        for side in ["<empty>", "\n0", "\r0", "<EMPTY>"] {
            assert_eq!(
                run(side).get(&key),
                Some(&d.native.saved(1).to_string()),
                "={side:?}: Side by side, as the old parser read it"
            );
        }
        for off in [" 0", "\t0 \r\n", "off", "false", "no"] {
            assert_eq!(run(off).get(&key), Some(&d.native.saved(2).to_string()), "={off}: One at a time");
        }
    }

    #[test]
    fn other_choice_switches_keep_trimming_all_white_space() {
        // (#3423 review: only the Intel alias reads as the old parser did; RX_VK_GPU_CLOCK="\n0" is still Off)
        let d = crate::registry::NATIVE_MODS
            .iter()
            .flat_map(|m| m.manifest().settings.iter())
            .find(|d| d.key == "gpu_clock")
            .expect("the row");
        for off in ["0", "\n0", " 0\r\n", "\t0"] {
            assert_eq!(api::settings::decl::switch_value(d, off), Ok("1".to_owned()), "={off:?}: System managed");
        }
    }

    #[test]
    fn a_benchmark_preset_fixes_the_graphics_tab() {
        let vars = |from: &'static str, preset: &'static str| {
            move |k: &str| match k {
                api::benchmark::FROM_VAR => Some(from.to_owned()),
                api::benchmark::PRESET_VAR => Some(preset.to_owned()),
                _ => None,
            }
        };
        assert!(benchmark_standard(vars("cli", "")).is_empty(), "the player's own settings");
        assert!(benchmark_standard(vars("", "1080p")).is_empty(), "no benchmark");
        assert!(benchmark_standard(vars("0", "1080p")).is_empty(), "not a benchmark start");
        assert!(benchmark_standard(vars("cli", "8k")).is_empty(), "no such preset");
        let set = benchmark_standard(vars("menu", "1080p"));
        let get = |id: &str, key: &str| set.get(&(id.to_owned(), key.to_owned())).cloned();
        assert_eq!(get("system/graphics", "quality_preset").as_deref(), Some("0"));
        assert_eq!(get("system/graphics", "resolution").as_deref(), Some("0"), "resolution defaults to Dynamic (0)");
        assert!(get("system/graphics", "anisotropic_filtering").is_some());
        assert_eq!(get("system/grass", "grass_distance").as_deref(), Some("4"));
        for key in ["view_distance_preset", "fog_resolution_limit", "bloom_resolution"] {
            assert_eq!(get("system/detail", key).as_deref(), Some("2"), "{key} must use Original");
        }
        assert_eq!(get("system/detail", "depth_of_field").as_deref(), Some("1"));
        assert!(get("system/shadows", "shadow_resolution").is_some());
        assert!(get("system/graphics", "fullscreen").is_none(), "the player's screen");
        assert!(get("system/widescreen", "hud_health_x").is_none(), "the HUD's placement");
        assert!(get("system/benchmark", "benchmark_preset").is_none());
        // (a script system mod's Display-tab row: its default too)
        assert_eq!(get("system/crt", "crt_filter").as_deref(), Some("0"), "system/crt's CRT filter at Off");
    }

    #[test]
    fn a_players_entry_off_the_presets_standard_is_a_conflict() {
        let k = |id: &str, key: &str| (id.to_owned(), key.to_owned());
        let standard: BTreeMap<_, _> =
            [(k("system/crt", "crt_filter"), "0".to_owned()), (k("system/graphics", "hdr"), "0".to_owned())].into();
        let builder = "system/skip-title:skip_opening=1,system/graphics:vsync=2,system/graphics:frame_rate_cap=8,\
            system/developer:autosave:=0,system/fps-counter:fps_counter=5,system/controls:mouse_camera=2,\
            system/developer:skip_cinematics=1,system/graphics:output_res=1920x1080,system/graphics:dlss=off-no-upscaling,\
            system/graphics:dynamic_resolution=0,system/graphics:resolution=1,system/graphics:frame_generation=0";
        let (set, bad) = parse(builder);
        assert!(bad.is_empty(), "{bad:?}");
        assert!(benchmark_set_conflicts(Some("1080p"), &standard, &set).is_empty(), "the builder's own: clean");
        let (set, _) =
            parse(&format!("system/crt:crt_filter=1,system/graphics:hdr=0,system/cheats:debug_tools=1,{builder}"));
        assert_eq!(benchmark_set_conflicts(Some("1080p"), &standard, &set), vec!["system/crt:crt_filter=1"]);
        let (set, _) = parse("system/graphics:output_res=1920x1080,system/graphics:vsync=0");
        assert_eq!(
            benchmark_set_conflicts(Some("4k"), &standard, &set),
            vec!["system/graphics:output_res=1920x1080", "system/graphics:vsync=0"]
        );
        assert!(benchmark_set_conflicts(None, &standard, &set).is_empty(), "the player's own settings: no preset");
    }

    #[test]
    fn hos_fps_max_is_a_conflict_by_its_name() {
        let read = |n: &str| match n {
            api::benchmark::FROM_VAR => Some("cli".to_owned()),
            "HOS_FPS_MAX" => Some(" 60 ".to_owned()),
            _ => None,
        };
        assert_eq!(benchmark_launch_conflicts(read), vec!["HOS_FPS_MAX=60"]);
        let blank = |k: &str| match k {
            "LONGSHOT_BENCHMARK" => Some("cli".to_owned()),
            "HOS_FPS_MAX" => Some(String::new()),
            _ => None,
        };
        assert_eq!(benchmark_launch_conflicts(blank), vec!["HOS_FPS_MAX (empty: 60)"], "an empty one caps too");
        let scaled = |k: &str| match k {
            api::benchmark::FROM_VAR => Some("menu".to_owned()),
            api::benchmark::PRESET_VAR => Some("1080p".to_owned()),
            "HOS_RES_SCALE" => Some("0.5".to_owned()),
            _ => None,
        };
        assert_eq!(benchmark_launch_conflicts(scaled), vec!["HOS_RES_SCALE=0.5"], "a halved render scale is said");
        let plain = |k: &str| (k == "HOS_RES_SCALE").then(|| "0.5".to_owned());
        assert!(benchmark_launch_conflicts(plain).is_empty(), "no benchmark, no conflict");
    }

    #[test]
    fn every_benchmark_run_holds_uncapped_without_fast_forward() {
        let all = benchmark_every_run();
        let get = |id: &str, key: &str| all.get(&(id.to_owned(), key.to_owned())).map(String::as_str);
        assert_eq!(get("system/graphics", "vsync"), Some("2"), "V-Sync Off");
        assert_eq!(get("system/graphics", "frame_rate_cap"), Some("8"), "Uncapped");
        assert_eq!(get("system/gameplay", "fast_forward_trigger"), Some(""), "no fast-forward key or chord");
        // (a player's --set of V-Sync in a run with no preset is beaten, not forwarded: the result says so)
        let (cli, _) = parse("system/graphics:vsync=1,system/gameplay:fast_forward_trigger=F3");
        let beaten: Vec<_> = cli.iter().filter(|(k, v)| all.get(*k).is_some_and(|w| w != *v)).collect();
        assert_eq!(beaten.len(), 2);
        // (every key exists in its mod: the builder's EVERY_RUN and this table name the same settings)
        let decls = system_settings();
        for (id, key) in all.keys() {
            assert!(
                decls.iter().any(|(m, d)| m == id
                    && d.iter().any(|d| d.key.as_ref() == key.trim_end_matches(':') || d.key.as_ref() == key.as_str())),
                "{id}:{key} is no setting"
            );
        }
    }

    #[test]
    fn entries_name_a_mod_a_key_and_a_value() {
        let (set, bad) = parse("system/cheats:debug_tools=1, system/discord:appId=123 ,local/a-b:text=x\\,y,,");
        assert!(bad.is_empty(), "{bad:?}");
        assert_eq!(set.get(&("system/cheats".into(), "debug_tools".into())).map(String::as_str), Some("1"));
        assert_eq!(set.get(&("system/discord".into(), "appId".into())).map(String::as_str), Some("123"));
        assert_eq!(set.get(&("local/a-b".into(), "text".into())).map(String::as_str), Some("x,y"), "\\, is a comma");
        assert_eq!(set.len(), 3);
        // (an options key may end in ':', as Autosave's does: the mod's id ends at the first)
        let (set, bad) = parse("system/developer:autosave:=0");
        assert!(bad.is_empty(), "{bad:?}");
        assert_eq!(set.get(&("system/developer".into(), "autosave:".into())).map(String::as_str), Some("0"));
    }

    #[test]
    fn a_malformed_entry_is_said_and_left_out() {
        let (set, bad) =
            parse("debug_tools=1,system/cheats:heart_protection,nomod:key=1,system/cheats:=1,system/x:y=2");
        assert_eq!(set.len(), 1, "{set:?}");
        assert!(set.contains_key(&("system/x".into(), "y".into())));
        assert_eq!(bad.len(), 4, "{bad:?}");
        assert!(bad[0].contains("no ':'"), "{bad:?}");
        assert!(bad[1].contains("no '='"), "{bad:?}");
    }
}
