//! `play --benchmark`: the game's built-in benchmark asked for (build_driver::play::BENCHMARK_VAR), and its result read
//! from the start's own stderr (the lines the builder's relay kept, [`TAG`]) once the game ends. The game writes one `[benchmark] benchmark: result <json>` line on its stderr
//! when done (then exits 0), or `[benchmark] benchmark: stopped: <why>` (then exits 3; api/src/services/benchmark.rs):
//! a whole line of the log, nothing before it.

use std::io::Write;
use std::path::{Path, PathBuf};

use serde_json::Value;

/// The start of every line of the benchmark's record: the lines the relay keeps of a benchmark start.
pub const TAG: &[u8] = b"[benchmark] benchmark: ";
/// The start of the result line; the line's rest is the result's JSON.
const RESULT: &str = "[benchmark] benchmark: result ";
/// The start of the stopped line; the line's rest is why.
const STOPPED: &str = "[benchmark] benchmark: stopped: ";
/// The most passes `--passes` takes.
const MAX_PASSES: u32 = 10;

/// The presets: a name (`--preset`, the request file's and the game's `LONGSHOT_BENCHMARK_PRESET`) and its output size.
/// A preset sets, for its start alone ([`preset_entries`]), that size and the rest fixed: no upscaler, no dynamic
/// resolution, 100% render resolution, no frame generation (and every run's: V-Sync off, uncapped).
const PRESETS: [(&str, &str); 4] =
    [("720p", "1280x720"), ("1080p", "1920x1080"), ("1440p", "2560x1440"), ("4k", "3840x2160")];

/// A preset's LONGSHOT_SET entries (system/graphics's mod.toml; a choice by its index in its `options`, or its codec's
/// value for `dlss`/`resolution`): the output size through `output_res` (the host reads its line, a size as `WxH`,
/// host/nn_applet.c; `custom_output_size` is the menu's text box alone), `dlss` "off-no-upscaling" ("Off (no upscaling)"),
/// and the legacy `resolution` ID 1 for 100% (decoded by `Codec::Resolution`). V-Sync and the cap: [`EVERY_RUN`].
fn preset_entries(size: &str) -> Vec<String> {
    [
        format!("output_res={size}"),
        "dlss=off-no-upscaling".into(),
        "dynamic_resolution=0".into(),
        "resolution=1".into(),
        "frame_generation=0".into(),
    ]
    .into_iter()
    .map(|e| format!("system/graphics:{e}"))
    .collect()
}

/// The preset named `name` (any case): its name as the game takes it.
fn preset(name: &str) -> Option<&'static str> {
    PRESETS.iter().find(|(n, _)| n.eq_ignore_ascii_case(name)).map(|(n, _)| *n)
}

/// Every benchmark run's own settings, presets or not (a choice by its index in its `options`, which LONGSHOT_SET's
/// decoding turns into its line's value, `first` plus it): Skip title's Skip opening (game/mods/skip-title), V-Sync 2
/// "Off" and Frame rate cap 8 "Uncapped": a cap or V-Sync would measure the cap, not the PC. Autosave
/// off (the run's saves are thrown away, and "Saving" mid-run is noise), and the FPS counter on 5 "Dev", so the run
/// shows its numbers and the version, GPU and driver it ran on. The mouse camera 2 "Off": a run takes no input. Skip
/// cinematics on: a story cutscene a run walks into (a first visit's) is skipped, as no area measures one. The
/// Fast-forward keybind empty, no key and no chord (game/mods/gameplay): a held one would speed the run's game time. The game
/// holds these over every other override of a benchmark start, preset or not (run_set.rs `benchmark_every_run`, kept
/// in step).
const EVERY_RUN: [&str; 8] = [
    "system/skip-title:skip_opening=1",
    "system/graphics:vsync=2",
    "system/graphics:frame_rate_cap=8",
    "system/developer:autosave:=0",
    "system/fps-counter:fps_counter=5",
    "system/controls:mouse_camera=2",
    "system/developer:skip_cinematics=1",
    "system/gameplay:fast_forward_trigger=",
];

/// The game's variables for a benchmark start: who asked (`cli`, `menu`), its passes and preset, and its LONGSHOT_SET
/// (`set`'s entries, then every run's and the preset's, which win: the last of a key holds).
pub fn vars(
    who: &str,
    passes: u32,
    preset: Option<&str>,
    set: Option<&std::ffi::OsStr>,
) -> Vec<(&'static str, String)> {
    use build_driver::play::{BENCHMARK_PASSES_VAR, BENCHMARK_PRESET_VAR, BENCHMARK_VAR, SET_VAR};
    let mut out = vec![
        (BENCHMARK_VAR, who.to_string()),
        (BENCHMARK_PASSES_VAR, passes.to_string()),
        (BENCHMARK_PRESET_VAR, preset.unwrap_or_default().to_string()),
    ];
    let mut entries: Vec<String> =
        set.map(|s| s.to_string_lossy().into_owned()).filter(|s| !s.is_empty()).into_iter().collect();
    // (every run: the opening skipped, which no area measures; uncapped, V-Sync off)
    entries.extend(EVERY_RUN.iter().map(|e| (*e).to_owned()));
    if let Some(size) = preset.and_then(|p| PRESETS.iter().find(|(n, _)| *n == p)).map(|(_, s)| *s) {
        entries.extend(preset_entries(size));
    }
    out.push((SET_VAR, entries.join(",")));
    out
}

/// The menu's request file in the profile's saves (`<profile>/saves/save/.benchmark-request.json`).
pub fn request_path(profile: &Path) -> PathBuf {
    build_driver::play::saves(profile).join("save").join(".benchmark-request.json")
}

/// A request file's passes and preset: a field missing or bad, its default (1 pass, the player's settings).
fn request(text: &str) -> (u32, Option<&'static str>) {
    let v: Value = serde_json::from_str(text).unwrap_or(Value::Null);
    let passes = v
        .get("passes")
        .and_then(Value::as_u64)
        .and_then(|n| u32::try_from(n).ok())
        .filter(|n| (1..=MAX_PASSES).contains(n))
        .unwrap_or(1);
    (passes, v.get("preset").and_then(Value::as_str).and_then(preset))
}

/// The menu's benchmark request for this start, when the game left one: the file deleted first (a crash in the
/// benchmark never starts it again), then `cmd` given the benchmark's variables (`menu`).
pub fn menu_start(cmd: &mut std::process::Command, profile: &Path) {
    let path = request_path(profile);
    let Ok(text) = std::fs::read_to_string(&path) else { return };
    if let Err(e) = std::fs::remove_file(&path) {
        crate::output::log(format!("the benchmark request could not be removed ({e}): not run"));
        return;
    }
    let (passes, preset) = request(&text);
    crate::output::log(format!(
        "the menu asked for the benchmark: {passes} pass(es), preset {}",
        preset.unwrap_or("none")
    ));
    let set = cmd
        .get_envs()
        .find(|(k, _)| *k == build_driver::play::SET_VAR)
        .map(|(_, v)| v.map(std::ffi::OsStr::to_os_string))
        .unwrap_or_else(|| std::env::var_os(build_driver::play::SET_VAR));
    for (k, v) in vars("menu", passes, preset, set.as_deref()) {
        cmd.env(k, v);
    }
}

/// The menu's request thrown away, at the start `play --benchmark` runs its own: the command line's options win, and
/// the request never starts a second run at a later start.
pub fn discard_request(profile: &Path) {
    let path = request_path(profile);
    if path.exists() {
        match std::fs::remove_file(&path) {
            Ok(()) => crate::output::log("the menu's benchmark request left out: --benchmark's options run"),
            Err(e) => crate::output::log(format!("the menu's benchmark request could not be removed ({e})")),
        }
    }
}

/// The benchmark's switches for one start of `cmd`, the builder's alone: none inherited (the real environment's would
/// start one at every start, restarts included; a file's are refused, build_core::game_env), then `--benchmark`'s
/// (`cli`, taken: its first start alone, the menu's request thrown away), else the menu's request's ([`menu_start`]).
/// None for a `--prepare-shaders` start (`prepare`), which plays nothing. True when this start runs `--benchmark`'s.
pub fn arm(
    cmd: &mut std::process::Command,
    cli: &mut Option<Vec<(&'static str, String)>>,
    profile: &Path,
    prepare: bool,
) -> bool {
    for name in build_core::game_env::BENCHMARK_NAMES {
        cmd.env_remove(name);
    }
    if prepare {
        return false;
    }
    if let Some(vars) = cli.take() {
        discard_request(profile);
        for (k, v) in vars {
            cmd.env(k, v);
        }
        return true;
    }
    menu_start(cmd, profile);
    false
}

/// A play's `--benchmark` and its options.
#[derive(Debug, PartialEq, Eq)]
pub struct Benchmark {
    /// The passes over the areas, 1 to [`MAX_PASSES`].
    pub passes: u32,
    /// `--preset`: none for the player's own settings.
    pub preset: Option<&'static str>,
    /// `--benchmark-out`: where the result's JSON is written.
    pub out: Option<PathBuf>,
}

/// `--benchmark`, `--passes N`, `--preset P` and `--benchmark-out FILE` taken out of `args` before a `--`: none when
/// `--benchmark` was not given. A usage error's text when `--passes` is no number from 1 to 10, the preset is none of
/// the presets, the options come without `--benchmark`, or one of them has no value (at the end, or another option
/// after it: `--benchmark-out --profile x` names no file).
pub fn take_args(args: &mut Vec<String>) -> Result<Option<Benchmark>, String> {
    let end = args.iter().position(|a| a == "--").unwrap_or(args.len());
    for (i, a) in args[..end].iter().enumerate() {
        if ["--passes", "--preset", "--benchmark-out"].contains(&a.as_str())
            && args[..end].get(i + 1).is_none_or(|v| v.starts_with("--"))
        {
            return Err(format!("{a} needs a value after it."));
        }
    }
    let on = crate::after::take_flag_before_dashes(args, "--benchmark");
    let passes = crate::after::take_values_before_dashes(args, "--passes");
    let presets = crate::after::take_values_before_dashes(args, "--preset");
    let out = crate::after::take_values_before_dashes(args, "--benchmark-out");
    if !on {
        if !passes.is_empty() || !presets.is_empty() || !out.is_empty() {
            return Err("--passes, --preset and --benchmark-out go with --benchmark.".into());
        }
        return Ok(None);
    }
    let passes = match passes.last() {
        None => 1,
        Some(n) => match n.parse::<u32>() {
            Ok(n) if (1..=MAX_PASSES).contains(&n) => n,
            _ => return Err(format!("--passes takes a number from 1 to {MAX_PASSES}, not {n:?}.")),
        },
    };
    let preset = match presets.last() {
        None => None,
        Some(p) => Some(preset(p).ok_or_else(|| format!("--preset takes 720p, 1080p, 1440p or 4k, not {p:?}."))?),
    };
    if out.last().is_some_and(String::is_empty) {
        return Err("--benchmark-out needs a file.".into());
    }
    Ok(Some(Benchmark { passes, preset, out: out.last().map(PathBuf::from) }))
}

/// What a run's log says of its benchmark: its last result or stopped line.
#[derive(Debug, PartialEq)]
pub enum Outcome {
    /// The result line's result.
    Result(Value),
    /// The stopped line's reason.
    Stopped(String),
    /// Neither line.
    Missing,
}

/// A result as the game makes it (api/src/benchmark.rs's `result`): an object with its `format`, its `areas` and its
/// `total`. Another line that merely starts the same (a mod's own text) is none.
fn result_of(json: &str) -> Option<Value> {
    let v: Value = serde_json::from_str(json).ok()?;
    let ok = v.get("format").is_some_and(Value::is_u64)
        && v.get("areas").is_some_and(Value::is_array)
        && v.get("total").is_some_and(Value::is_object);
    ok.then_some(v)
}

/// The log's last result or stopped line: the game's own record alone, a whole line, and a result only when it is one.
pub fn find(log: &str) -> Outcome {
    let mut last = Outcome::Missing;
    for line in log.lines() {
        let line = line.trim_end();
        if let Some(json) = line.strip_prefix(RESULT) {
            if let Some(v) = result_of(json) {
                last = Outcome::Result(v);
            }
        } else if let Some(why) = line.strip_prefix(STOPPED) {
            last = Outcome::Stopped(why.trim().to_string());
        }
    }
    last
}

/// The result as the results window shows it: a line each of what it ran on (one with nothing to say left out), then a
/// row per area and the total (`All`); a missing number as `-`.
pub fn table(result: &Value) -> String {
    let text = |key: &str| result.get(key).and_then(Value::as_str).filter(|s| !s.is_empty()).map(str::to_string);
    let total = result.get("total");
    let whole = |v: Option<&Value>, key: &str| {
        v.and_then(|v| v.get(key)).and_then(Value::as_f64).map_or("-".to_string(), |n| format!("{n:.0}"))
    };
    let passes = match result.get("passes").and_then(Value::as_u64) {
        Some(1) => "1 pass".to_string(),
        Some(n) => format!("{n} passes"),
        None => "- passes".to_string(),
    };
    let gpu = text("gpu").map(|g| text("driver").map_or(g.clone(), |d| format!("{g} (driver {d})")));
    let drawn = [text("render"), text("upscale"), text("frameGeneration").map(|f| format!("frame generation: {f}"))]
        .into_iter()
        .flatten()
        .collect::<Vec<_>>()
        .join(", ");
    let preset = text("preset").map_or("your own".to_string(), |p| format!("preset {p}"));
    // (what was asked, on one line: a preset's name alone says it all (its size, no upscaler, uncapped, V-Sync off); your
    //  own, its size and upscaler, then every run's)
    // (a preset changed by a launch option or a setting of the player's says what changed it)
    let changed: Vec<&str> = result
        .get("changed")
        .and_then(Value::as_array)
        .map(|c| c.iter().filter_map(Value::as_str).collect())
        .unwrap_or_default();
    let settings = if text("preset").is_some() {
        if changed.is_empty() { preset } else { format!("{preset}, changed: {}", changed.join(", ")) }
    } else {
        let changed = if changed.is_empty() { String::new() } else { format!("changed: {}", changed.join(", ")) };
        [preset, drawn, "uncapped, V-Sync off".to_string(), changed]
            .into_iter()
            .filter(|p| !p.is_empty())
            .collect::<Vec<_>>()
            .join(", ")
    };
    let details = [
        ("Benchmark", text("benchmark").map(|b| format!("v{b}"))),
        // (the version, and the system it ran on after it: "v4.1.0 (Linux)")
        (
            "Longshot",
            text("version").map(|v| {
                let v = v.strip_prefix("Longshot ").map_or(v.clone(), str::to_string);
                text("os").map_or(v.clone(), |os| format!("{v} ({os})"))
            }),
        ),
        ("GPU", gpu),
        ("CPU", text("cpu")),
        ("Settings", Some(settings)),
        ("Measured", Some(format!("{passes}, {} frames over {} s", whole(total, "frames"), whole(total, "seconds")))),
    ];
    let mut out = String::from("Longshot benchmark results\n");
    for (label, value) in details {
        if let Some(value) = value {
            out += &format!("  {label:<10} {value}\n");
        }
    }
    out += "\n";
    let mut rows = Vec::new();
    for area in result.get("areas").and_then(Value::as_array).into_iter().flatten() {
        rows.push((area.get("name").and_then(Value::as_str).unwrap_or("-").to_string(), area));
    }
    let width = rows.iter().map(|(name, _)| name.chars().count()).chain([3, 26]).max().unwrap_or(26);
    out += &format!(
        "{:<width$}  {:>7}  {:>6}  {:>8}  {:>6}  {:>6}  {:>7}  {:>9}  {:>10}\n",
        "Area", "Avg FPS", "1% low", "0.1% low", "p99 ms", "Max ms", "Hitches", "Still FPS", "Moving FPS"
    );
    let row = |name: &str, v: Option<&Value>| {
        let num = |v: Option<&Value>, key: &str| {
            v.and_then(|v| v.get(key)).and_then(Value::as_f64).map_or("-".to_string(), |n| format!("{n:.1}"))
        };
        // (a still or moving rate: `-` where the area had none of those frames, as a route has no still part)
        let rate = |v: Option<&Value>| {
            v.and_then(|v| v.get("fps"))
                .and_then(Value::as_f64)
                .filter(|n| *n > 0.0)
                .map_or("-".to_string(), |n| format!("{n:.1}"))
        };
        let hitches =
            v.and_then(|v| v.get("hitches")).and_then(Value::as_u64).map_or("-".to_string(), |n| n.to_string());
        format!(
            "{name:<width$}  {:>7}  {:>6}  {:>8}  {:>6}  {:>6}  {:>7}  {:>9}  {:>10}\n",
            num(v, "fps"),
            num(v, "low1"),
            num(v, "low01"),
            num(v, "p99Ms"),
            num(v, "maxMs"),
            hitches,
            rate(v.and_then(|v| v.get("idle"))),
            rate(v.and_then(|v| v.get("moving"))),
        )
    };
    for (name, area) in &rows {
        out += &row(name, Some(area));
    }
    out += &row("All", total);
    out
}

/// The benchmark's start, once it ended: its log file (none when it had none), its own record's lines and its exit
/// status.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Ran {
    /// The start's log file (said where to look; never read: another start of the folder may have turned it over).
    pub log: Option<PathBuf>,
    /// The lines starting [`TAG`] the relay kept of this start's stderr (none: no relay).
    pub lines: Option<String>,
    /// Its exit status.
    pub status: i32,
}

/// After the game ended: the benchmark's start's own lines said in play's output format (`format`, on `out`: a
/// `benchmark_result` event for `--output json`, else the table), the JSON written to `--benchmark-out`, and play's
/// exit code: 0 for a result from a start that exited 0, else 1 (stopped, no result, no log, a failed exit, or no
/// benchmark start at all: `ran` none). Why not, on stderr.
pub fn report(
    b: &Benchmark,
    ran: Option<&Ran>,
    format: build_core::report::Format,
    mut out: Box<dyn Write + Send>,
) -> i32 {
    let log = ran.and_then(|r| r.log.as_deref());
    let shown = log.map_or("none".to_string(), |p| p.display().to_string());
    let value = match ran.and_then(|r| r.lines.as_deref()).map_or(Outcome::Missing, find) {
        Outcome::Result(v) => v,
        Outcome::Stopped(why) => {
            eprintln!("The benchmark stopped: {why}");
            return 1;
        }
        Outcome::Missing => {
            eprintln!("The benchmark did not finish: no result in the game's log ({shown}).");
            return 1;
        }
    };
    // (a result, then a failed end (a crash on the way out): the run is not trusted)
    if let Some(r) = ran.filter(|r| r.status != 0) {
        eprintln!("The benchmark did not finish: the game exited with {} after its result ({shown}).", r.status);
        return 1;
    }
    if let Some(file) = &b.out {
        let pretty = serde_json::to_string_pretty(&value).unwrap_or_default();
        if let Err(e) = std::fs::write(file, pretty + "\n") {
            eprintln!("The result's JSON could not be written to {} ({e}).", file.display());
            return 1;
        }
    }
    let file = b.out.as_ref().map(|f| f.display().to_string());
    if format == build_core::report::Format::Json {
        build_core::report::Reporter::to(format, out)
            .send(build_core::report::Event::BenchmarkResult { result: value, file });
    } else {
        let mut text = table(&value);
        if let Some(file) = file {
            text += &format!("The result's JSON is in {file}.\n");
        }
        let _ = out.write_all(text.as_bytes()).and_then(|()| out.flush());
    }
    0
}

#[cfg(test)]
mod tests {
    use super::*;

    fn words(s: &str) -> Vec<String> {
        s.split_whitespace().map(String::from).collect()
    }

    #[test]
    fn args_taken_before_dashes() {
        let mut a = words("--benchmark --passes 3 --preset 1080P --benchmark-out r.json --profile x -- --passes 9");
        let b = take_args(&mut a).unwrap().unwrap();
        assert_eq!(b, Benchmark { passes: 3, preset: Some("1080p"), out: Some("r.json".into()) });
        assert_eq!(a, words("--profile x -- --passes 9"));
        let mut a = words("--benchmark");
        assert_eq!(take_args(&mut a).unwrap(), Some(Benchmark { passes: 1, preset: None, out: None }));
        assert_eq!(take_args(&mut words("--profile x")).unwrap(), None);
    }

    #[test]
    fn bad_args_are_usage_errors() {
        for bad in [
            "--benchmark --passes 0",
            "--benchmark --passes 11",
            "--benchmark --passes x",
            "--passes 2",
            "--benchmark-out f",
            "--benchmark --preset 8k",
            "--preset 4k",
        ] {
            assert!(take_args(&mut words(bad)).is_err(), "{bad}");
        }
        // (a value-taking option with no value: at the end, before another option or before `--`; never the next
        // option taken as its value)
        for flag in ["--passes", "--preset", "--benchmark-out"] {
            for bad in [
                format!("--benchmark {flag}"),
                format!("--benchmark {flag} --profile x"),
                format!("--benchmark {flag} --benchmark"),
                format!("--benchmark {flag} -- x"),
            ] {
                let mut a = words(&bad);
                let e = take_args(&mut a).unwrap_err();
                assert!(e.contains(flag), "{bad}: {e}");
            }
        }
    }

    #[test]
    fn a_preset_sets_its_settings_over_the_players() {
        let v = vars("cli", 2, Some("4k"), Some(std::ffi::OsStr::new("system/graphics:vsync=1,a/b:c=d")));
        let get = |k: &str| v.iter().find(|(n, _)| *n == k).map(|(_, v)| v.clone());
        assert_eq!(get("LONGSHOT_BENCHMARK").as_deref(), Some("cli"));
        assert_eq!(get("LONGSHOT_BENCHMARK_PASSES").as_deref(), Some("2"));
        assert_eq!(get("LONGSHOT_BENCHMARK_PRESET").as_deref(), Some("4k"));
        let (set, bad) = api::settings::run_entries::parse(&get("LONGSHOT_SET").unwrap());
        assert!(bad.is_empty(), "{bad:?}");
        let at = |k: &str| set.get(&("system/graphics".to_string(), k.to_string())).cloned();
        assert_eq!(at("vsync").as_deref(), Some("2"), "the preset's wins");
        assert_eq!(at("output_res").as_deref(), Some("3840x2160"));
        assert_eq!(set.get(&("a/b".to_string(), "c".to_string())).map(String::as_str), Some("d"), "the player's kept");
        assert_eq!(
            set.get(&("system/skip-title".to_string(), "skip_opening".to_string())).map(String::as_str),
            Some("1")
        );
        let none = vars("menu", 1, None, None);
        let set = none.iter().find(|(k, _)| *k == "LONGSHOT_SET").map(|(_, v)| v.clone()).unwrap();
        let (set, _) = api::settings::run_entries::parse(&set);
        let at = |k: &str| set.get(&("system/graphics".to_string(), k.to_string())).cloned();
        assert_eq!(
            (at("vsync").as_deref(), at("frame_rate_cap").as_deref()),
            (Some("2"), Some("8")),
            "uncapped, always"
        );
        assert_eq!(at("output_res"), None, "no preset: the player's size");
        assert!(none.contains(&("LONGSHOT_BENCHMARK_PRESET", String::new())));
    }

    #[test]
    fn a_request_file_is_read_with_defaults() {
        assert_eq!(request(r#"{"format":1,"passes":3,"preset":"1440p"}"#), (3, Some("1440p")));
        assert_eq!(request(r#"{"passes":99,"preset":"8k"}"#), (1, None));
        assert_eq!(request("not json"), (1, None));
    }

    #[test]
    fn a_menu_request_is_taken_once() {
        let dir = std::env::temp_dir().join(format!("longshot-bench-req-{}", std::process::id()));
        let path = request_path(&dir);
        std::fs::create_dir_all(path.parent().unwrap()).unwrap();
        std::fs::write(&path, r#"{"format":1,"passes":2,"preset":"720p"}"#).unwrap();
        let mut c = std::process::Command::new("x");
        menu_start(&mut c, &dir);
        assert!(!path.exists(), "deleted");
        let env: Vec<_> = c.get_envs().map(|(k, v)| (k.to_os_string(), v.map(|v| v.to_os_string()))).collect();
        assert!(env.contains(&("LONGSHOT_BENCHMARK".into(), Some("menu".into()))));
        assert!(env.contains(&("LONGSHOT_BENCHMARK_PRESET".into(), Some("720p".into()))));
        let mut d = std::process::Command::new("x");
        menu_start(&mut d, &dir);
        assert_eq!(d.get_envs().count(), 0, "once");
        let _ = std::fs::remove_dir_all(&dir);
    }

    const GOOD: &str = r#"{"format":1,"passes":1,"areas":[{"name":"Market","fps":60.0}],"total":{"fps":60.0}}"#;

    #[test]
    fn only_the_game_s_own_record_is_a_result() {
        let good: Value = serde_json::from_str(GOOD).unwrap();
        let log = format!("[benchmark] benchmark: stopped: early\n[benchmark] benchmark: result {GOOD}\nother\n");
        assert_eq!(find(&log), Outcome::Result(good.clone()));
        let log =
            format!("[benchmark] benchmark: result {GOOD}\n[benchmark] benchmark: stopped: The window was closed.\r\n");
        assert_eq!(find(&log), Outcome::Stopped("The window was closed.".into()));
        // (a mod's line, the record not at the line's start, or a result that is not one: the real one kept)
        for fake in [
            r#"[mod] benchmark: result {"format":1,"areas":[],"total":{}}"#,
            r#"x [benchmark] benchmark: result {"format":1,"areas":[],"total":{}}"#,
            "[benchmark] benchmark: result {}",
            r#"[benchmark] benchmark: result {"format":1,"areas":{},"total":{}}"#,
            r#"[benchmark] benchmark: result {"format":1,"areas":[]}"#,
            "[benchmark] benchmark: result [1]",
            "[benchmark] benchmark: result not json",
        ] {
            let log = format!("[benchmark] benchmark: result {GOOD}\n{fake}\n");
            assert_eq!(find(&log), Outcome::Result(good.clone()), "{fake}");
        }
        assert_eq!(find("benchmark: stopped: no tag\n"), Outcome::Missing);
        assert_eq!(find("nothing here\n"), Outcome::Missing);
    }

    /// A writer the test reads back.
    #[derive(Clone, Default)]
    struct Shared(std::sync::Arc<std::sync::Mutex<Vec<u8>>>);

    impl Write for Shared {
        fn write(&mut self, b: &[u8]) -> std::io::Result<usize> {
            self.0.lock().unwrap().extend_from_slice(b);
            Ok(b.len())
        }
        fn flush(&mut self) -> std::io::Result<()> {
            Ok(())
        }
    }

    impl Shared {
        fn text(&self) -> String {
            String::from_utf8(self.0.lock().unwrap().clone()).unwrap()
        }
    }

    fn scratch(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("longshot-bench-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        dir
    }

    /// The game's stderr through the same relay play's tee uses (redacted, into a capped log), then reported: the
    /// result, a stopped run (exit 3, no score), a result whose start then failed, and no benchmark start at all.
    #[test]
    fn a_child_s_result_goes_through_the_relay_and_the_report() {
        use build_core::report::Format;
        let dir = scratch("relay");
        let relayed = |name: &str, stderr: &str| {
            let log = dir.join(name);
            let file = std::fs::File::create(&log).unwrap();
            let capped = build_core::game_log::Capped::new(file, &dir, 1 << 20, 1 << 20);
            let who = crash::redact::Who::here();
            let kept = build_core::game_log::relay_keeping(
                stderr.as_bytes(),
                Some(capped),
                None::<std::io::Sink>,
                &|l| who.redact_bytes(l),
                TAG,
            );
            Some(kept.text())
        };
        let game = format!("[hos host] starting\n[benchmark] benchmark: result {GOOD}\n[hos host] bye\n");
        let ok = relayed("ok.log", &game);
        // (another profile's start of the same folder turned the shared log over since: its file is never read)
        let shared = dir.join("longshot_log.txt");
        std::fs::write(&shared, "[benchmark] benchmark: stopped: another run\n").unwrap();
        let b = Benchmark { passes: 1, preset: None, out: Some(dir.join("r.json")) };
        // (--output json: one event line on stdout, nothing else)
        let out = Shared::default();
        let ran = Ran { log: Some(shared.clone()), lines: ok.clone(), status: 0 };
        assert_eq!(report(&b, Some(&ran), Format::Json, Box::new(out.clone())), 0);
        let lines: Vec<Value> = out.text().lines().map(|l| serde_json::from_str(l).unwrap()).collect();
        assert_eq!(lines.len(), 1, "{}", out.text());
        assert_eq!(lines[0]["type"], "benchmark_result");
        assert_eq!(lines[0]["result"]["areas"][0]["name"], "Market");
        assert_eq!(lines[0]["file"], dir.join("r.json").display().to_string());
        let written: Value = serde_json::from_str(&std::fs::read_to_string(dir.join("r.json")).unwrap()).unwrap();
        assert_eq!(written["total"]["fps"], 60.0);
        // (text: the table, and where the JSON is)
        let out = Shared::default();
        assert_eq!(report(&b, Some(&ran), Format::Text, Box::new(out.clone())), 0);
        assert!(out.text().starts_with("Longshot benchmark results\n"), "{}", out.text());
        assert!(out.text().ends_with(&format!("The result's JSON is in {}.\n", dir.join("r.json").display())));
        // (stopped, a failed exit after a result, no start: 1, and nothing on stdout)
        let stopped = relayed("stopped.log", "[benchmark] benchmark: stopped: Link fell out\n");
        let b = Benchmark { passes: 1, preset: None, out: None };
        for (ran, format) in [
            (Some(Ran { log: None, lines: stopped, status: 3 }), Format::Json),
            (Some(Ran { log: None, lines: ok.clone(), status: 1 }), Format::Text),
            (Some(Ran { log: None, lines: ok, status: 139 }), Format::Json),
            (Some(Ran { log: Some(shared.clone()), lines: None, status: 0 }), Format::Text),
            (None, Format::Json),
        ] {
            let out = Shared::default();
            assert_eq!(report(&b, ran.as_ref(), format, Box::new(out.clone())), 1, "{ran:?}");
            assert_eq!(out.text(), "", "{ran:?}");
        }
        let _ = std::fs::remove_dir_all(&dir);
    }

    fn envs(c: &std::process::Command) -> Vec<(String, Option<String>)> {
        c.get_envs()
            .map(|(k, v)| (k.to_string_lossy().into_owned(), v.map(|v| v.to_string_lossy().into_owned())))
            .collect()
    }

    /// `--benchmark`'s switches at its first start alone: a restart, and an inherited LONGSHOT_BENCHMARK, never start
    /// another.
    #[test]
    fn a_restart_never_runs_the_benchmark_again() {
        let dir = scratch("restart");
        let mut cli = Some(vars("cli", 2, None, None));
        let mut first = std::process::Command::new("x");
        first.env("LONGSHOT_BENCHMARK", "cli");
        assert!(!arm(&mut first, &mut cli, &dir, true), "a --prepare-shaders start runs none");
        assert!(envs(&first).contains(&("LONGSHOT_BENCHMARK".into(), None)));
        assert!(arm(&mut first, &mut cli, &dir, false));
        assert!(envs(&first).contains(&("LONGSHOT_BENCHMARK".into(), Some("cli".into()))));
        let mut again = std::process::Command::new("x");
        again.env("LONGSHOT_BENCHMARK", "cli").env("LONGSHOT_BENCHMARK_PASSES", "2");
        assert!(!arm(&mut again, &mut cli, &dir, false));
        let e = envs(&again);
        for name in build_core::game_env::BENCHMARK_NAMES {
            assert!(e.contains(&(name.into(), None)), "{name} removed: {e:?}");
        }
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// A menu request left over and `--benchmark`: the command line's options, once; the request thrown away.
    #[test]
    fn the_command_line_wins_over_a_menu_request() {
        let dir = scratch("both");
        let path = request_path(&dir);
        std::fs::create_dir_all(path.parent().unwrap()).unwrap();
        std::fs::write(&path, r#"{"format":1,"passes":5,"preset":"720p"}"#).unwrap();
        let mut cli = Some(vars("cli", 2, Some("4k"), None));
        let mut c = std::process::Command::new("x");
        assert!(arm(&mut c, &mut cli, &dir, false));
        let e = envs(&c);
        assert!(e.contains(&("LONGSHOT_BENCHMARK".into(), Some("cli".into()))), "{e:?}");
        assert!(e.contains(&("LONGSHOT_BENCHMARK_PASSES".into(), Some("2".into()))));
        assert!(e.contains(&("LONGSHOT_BENCHMARK_PRESET".into(), Some("4k".into()))));
        assert!(!path.exists(), "the request thrown away");
        let mut d = std::process::Command::new("x");
        assert!(!arm(&mut d, &mut cli, &dir, false));
        assert!(envs(&d).iter().all(|(_, v)| v.is_none()), "once: {:?}", envs(&d));
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// Each choice every run and a preset set means the option it names once LONGSHOT_SET is decoded: the index in its
    /// mod.toml's `options` (the line's value is its `first` plus it: the cap's -2 is no part of the index).
    #[test]
    fn every_choice_set_is_the_option_meant() {
        let mods = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../game/mods");
        let meant = [
            ("system/graphics", "frame_rate_cap", "Uncapped"),
            ("system/graphics", "vsync", "Off"),
            ("system/graphics", "dlss", "Off (no upscaling)"),
            ("system/graphics", "frame_generation", "Off"),
            ("system/fps-counter", "fps_counter", "Dev"),
            ("system/controls", "mouse_camera", "Off"),
        ];
        let v = vars("cli", 1, Some("1080p"), None);
        let set = v.iter().find(|(k, _)| *k == "LONGSHOT_SET").map(|(_, v)| v.clone()).unwrap();
        let (set, bad) = api::settings::run_entries::parse(&set);
        assert!(bad.is_empty(), "{bad:?}");
        for (id, key, label) in meant {
            let folder = id.strip_prefix("system/").unwrap();
            let text = std::fs::read(mods.join(folder).join("mod.toml")).unwrap();
            let m = api::manifest::parse_toml(&text, api::manifest::Reader::System).unwrap();
            let s = m.settings.iter().find(|s| s.id == key).unwrap_or_else(|| panic!("{id}:{key}"));
            let api::manifest::setting::SettingType::Choice { options } = &s.kind else { panic!("{key}: a choice") };
            let raw = &set[&(id.to_string(), key.to_string())];
            let got = match s.native.codec {
                api::settings::Codec::Upscaler => {
                    let (u, _) = host_sys::upscaler_legacy_codec::parse_upscaler_override(raw)
                        .unwrap_or_else(|e| panic!("{id}:{key}={raw}: {e}"));
                    options.get(usize::from(u as u8)).map(String::as_str)
                }
                api::settings::Codec::Resolution => {
                    let twelfth = host_sys::upscaler_legacy_codec::parse_resolution_override(raw)
                        .unwrap_or_else(|e| panic!("{id}:{key}={raw}: {e}"));
                    usize::try_from(i64::from(twelfth) - s.native.first)
                        .ok()
                        .and_then(|n| options.get(n).map(String::as_str))
                }
                _ => {
                    let n: usize = raw.parse().unwrap();
                    options.get(n).map(String::as_str)
                }
            };
            assert_eq!(got, Some(label), "{id}:{key}={raw}");
        }
        // Resolution overrides use the legacy wire ID, not the index in the graphics manifest.
        assert_eq!(set.get(&("system/graphics".to_owned(), "resolution".to_owned())).map(String::as_str), Some("1"));
        // (the Fast-forward keybind: none, its key's and its chord's)
        assert_eq!(set[&("system/gameplay".to_owned(), "fast_forward_trigger".to_owned())], "");
        // F17: sanity-check production resolution codec on legacy ID 5 (58% = 7/12, not 33%).
        assert_eq!(host_sys::upscaler_legacy_codec::parse_resolution_override("5"), Ok(7));
        // (the toggles: on or off as meant)
        for (id, key, on) in [
            ("system/skip-title", "skip_opening", "1"),
            ("system/developer", "autosave:", "0"),
            ("system/developer", "skip_cinematics", "1"),
            ("system/graphics", "dynamic_resolution", "0"),
        ] {
            assert_eq!(set.get(&(id.to_string(), key.to_string())).map(String::as_str), Some(on), "{id}:{key}");
        }
    }

    #[test]
    fn table_rows_and_missing_fields() {
        let v: Value = serde_json::from_str(
            r#"{"format":1,"benchmark":"0.1","version":"v3.3.0","os":"Linux","gpu":"NVIDIA GeForce RTX 3090","driver":"580.1",
               "cpu":"AMD Ryzen 9 7900X","render":"1920x1080","upscale":"DLSS Quality","frameGeneration":null,"passes":1,
               "areas":[{"name":"Market","fps":61.24,"low1":48,"low01":40.1,"p99Ms":19.8,"maxMs":44,"hitches":0,
                         "idle":{"fps":62.0},"moving":{"fps":60.0}},
                        {"name":"Hyrule Field (Market side)","fps":90.0}],
               "total":{"frames":9000,"seconds":80,"fps":70.0,"low1":45.0,"low01":39.0,"p99Ms":21.0,"maxMs":44.0,
                        "hitches":2,"idle":{"fps":72.0},"moving":{"fps":66.0}}}"#,
        )
        .unwrap();
        let t = table(&v);
        let lines: Vec<&str> = t.lines().collect();
        assert_eq!(
            lines[..8],
            [
                "Longshot benchmark results",
                "  Benchmark  v0.1",
                "  Longshot   v3.3.0 (Linux)",
                "  GPU        NVIDIA GeForce RTX 3090 (driver 580.1)",
                "  CPU        AMD Ryzen 9 7900X",
                "  Settings   your own, 1920x1080, DLSS Quality, uncapped, V-Sync off",
                "  Measured   1 pass, 9000 frames over 80 s",
                "",
            ]
        );
        assert_eq!(
            lines[8],
            "Area                        Avg FPS  1% low  0.1% low  p99 ms  Max ms  Hitches  Still FPS  Moving FPS"
        );
        assert_eq!(
            lines[9],
            "Market                         61.2    48.0      40.1    19.8    44.0        0       62.0        60.0"
        );
        assert_eq!(
            lines[10],
            "Hyrule Field (Market side)     90.0       -         -       -       -        -          -           -"
        );
        assert_eq!(
            lines[11],
            "All                            70.0    45.0      39.0    21.0    44.0        2       72.0        66.0"
        );
        let changed = table(&serde_json::json!({"preset":"1080p","changed":["system/crt:crt_filter=1"]}));
        assert!(changed.contains("  Settings   preset 1080p, changed: system/crt:crt_filter=1\n"), "{changed}");
        let empty = table(&serde_json::json!({}));
        assert!(
            empty.starts_with(
                "Longshot benchmark results\n  Settings   your own, uncapped, V-Sync off\n  Measured   - passes, - frames over - s\n"
            ),
            "{empty}"
        );
    }
}
