//! Save my pipeline list: the zip a player attaches to the "Submit your pipelines" issue (#14), so that the pipelines
//! their play built go into the list the next release builds before the game ([`crate::pipelines`]).
//!
//! The zip holds two files and nothing else: the game folder's `longshot_pipeline_states.bin` (in its `cache/`;
//! checked first, as a list someone sent is: whole, of a format this build reads, holding pipelines) and
//! `longshot_pipeline_report.txt`, the issue's template filled in from the game folder: the version, the OS, the GPU
//! and its driver (the game's last log), the output and render resolution, the upscaler, frame generation and HDR
//! (`settings.toml`: the one the log names, a profile's, else the game folder's; an older `longshot_options.ini` too) and the mods in its
//! mods folder. Where the player played is left for them to fill in. Nothing is uploaded.
//!
//! The game's Insert menu does the same (`game/crates/longshot-game/src/pipeline_share.rs`); this is the builders'.

use crate::pipelines;
use build_base::{Error, IoContext, Result, fsx};
use std::collections::BTreeMap;
use std::io::Write;
use std::path::{Path, PathBuf};

/// The issue the zip goes to.
pub const ISSUE_URL: &str = "https://git.magicbean.dev/MagicBeanDev/Longshot/issues/14";
/// The list, in the shader cache folder (the game folder's `cache/`, or the shared one: gpu/vk/vk_paths.h cache_path).
pub const LIST: &str = "longshot_pipeline_states.bin";
/// The report, in the zip.
pub const REPORT: &str = "longshot_pipeline_report.txt";
/// The issue's template, its lines in its order (longshot-game's `pipeline_share.rs` writes the same).
pub const FIELDS: [&str; 8] = [
    "Longshot version",
    "OS, GPU and driver",
    "Output resolution",
    "Upscaler + render resolution",
    "Frame generation / HDR",
    "Mods or texture packs",
    "Where you played (areas, dungeons, age, night/rain, ...)",
    "Pipelines",
];
const UPSCALERS_TOML: &str = include_str!("../../../../game/upscalers.toml");
const LEGACY_RES_TO_TWELFTH: [u32; 10] = [0, 12, 9, 8, 6, 7, 4, 5, 10, 11];
const FRAMEGEN: [&str; 9] = ["Off", "Auto", "2x", "3x", "4x", "5x", "6x", "7x", "8x"];
const HDR: [&str; 3] = ["Off", "Expanded", "Native (the game's)"];
const OUTPUTS: [(u32, u32); 6] = [(2048, 1152), (2560, 1440), (3840, 2160), (1920, 1080), (5120, 1440), (5120, 2880)];
const HANDHELD: (u32, u32) = (1536, 864);

#[derive(serde::Deserialize)]
struct UpscalersFile {
    upscaler: Vec<UpscalerEntry>,
}

#[derive(serde::Deserialize)]
struct UpscalerEntry {
    label: String,
    mode_naming: String,
    temporal: bool,
    legacy_ini_id: i64,
    legacy_toml_name: String,
    #[serde(default)]
    legacy_native_aa_ini_id: Option<i64>,
    #[serde(default)]
    legacy_native_aa_toml_name: Option<String>,
    #[serde(default)]
    native_aa_label: Option<String>,
}

fn upscaler_entries() -> Vec<UpscalerEntry> {
    toml::from_str::<UpscalersFile>(UPSCALERS_TOML).expect("bundled game/upscalers.toml must parse").upscaler
}

/// Why there is nothing to share, said to the player as it is.
fn share_error(text: String) -> Error {
    Error::player("pipelines_not_shared", text)
}

/// The list's bytes as read, once, and its records: checked as a list someone sent is (whole records), so the zip
/// holds exactly what was checked.
pub fn read_list(path: &Path) -> Result<(Vec<u8>, Vec<Vec<u8>>)> {
    let data = std::fs::read(path).map_err(|_| {
        share_error(format!(
            "No pipeline list yet: {LIST} is not in the game folder. The game writes it as you play: play a while, then save it again."
        ))
    })?;
    // (no more than a list someone sent may be: an xz the game folder holds could unpack to any size)
    let body = pipelines::unpack(&data, LIST, Some(pipelines::SENT_MOST))
        .map_err(|e| share_error(format!("{LIST} cannot be shared: {e}.")))?;
    let recs: Vec<Vec<u8>> = match pipelines::parse(&body, LIST, true) {
        Ok(r) => r.into_iter().map(<[u8]>::to_vec).collect(),
        Err(e) => {
            let why = e.to_string().replace(&format!("{LIST}: "), "");
            let why = if why.starts_with("not a pipeline state list") {
                "it is not a pipeline state list this build reads".to_string()
            } else if why.starts_with("cut short") {
                format!("{why}. Delete it, play again, then save it again")
            } else {
                why
            };
            return Err(share_error(format!("{LIST} cannot be shared: {}.", why.trim_end_matches('.'))));
        }
    };
    if recs.is_empty() {
        return Err(share_error(format!("{LIST} holds no pipelines yet. Play a while, then save it again.")));
    }
    Ok((data, recs))
}

/// The settings file the game played with: the one its log names, else the game folder's.
fn options_file(folder: &Path, log: &[String]) -> PathBuf {
    for line in log.iter().rev() {
        if let Some(i) = line.find("options: the settings file is ") {
            let rest = line[i + "options: the settings file is ".len()..].trim_end();
            if rest.ends_with("settings.toml") || rest.ends_with("longshot_options.ini") {
                return PathBuf::from(rest);
            }
        }
    }
    folder.join("settings.toml")
}

/// The built-in mods' manifests whose settings the share reads: settings.toml keeps a choice by its label's name
/// (game/crates/longshot-game/src/settings_file.rs `name_of`), their lists give each its number back.
const MANIFESTS: [&str; 2] =
    [include_str!("../../../../game/mods/graphics/mod.toml"), include_str!("../../../../game/mods/hdr/mod.toml")];

/// A choice's label as settings.toml names it (settings_file.rs `name_of`).
fn name_of(label: &str) -> String {
    let mut out = String::new();
    for c in label.chars() {
        if c.is_alphanumeric() {
            out.extend(c.to_lowercase());
        } else if !out.is_empty() && !out.ends_with('-') {
            out.push('-');
        }
    }
    out.trim_end_matches('-').to_owned()
}

/// Setting `key`'s choice `name` as its line's number (its `first` plus its place), from [`MANIFESTS`] or
/// `game/upscalers.toml` for `dlss` (which recognizes all 11 historical TOML names).
fn choice_number(key: &str, name: &str) -> Option<i64> {
    if key == "dlss" {
        let slug = name_of(name);
        if slug == "games-own" {
            return Some(0);
        }
        for entry in upscaler_entries() {
            if entry.legacy_toml_name == slug {
                return Some(entry.legacy_ini_id);
            }
            if entry.legacy_native_aa_toml_name.as_deref() == Some(slug.as_str()) {
                return entry.legacy_native_aa_ini_id;
            }
        }
        return None;
    }
    for m in MANIFESTS {
        let Ok(t) = m.parse::<toml::Table>() else { continue };
        let Some(settings) = t.get("settings").and_then(toml::Value::as_array) else { continue };
        for s in settings {
            if s.get("id").and_then(toml::Value::as_str) != Some(key) {
                continue;
            }
            let first = s.get("first").and_then(toml::Value::as_integer).unwrap_or(0);
            let options = s.get("options").and_then(toml::Value::as_array)?;
            // (an option is a label, or a table: its label, and the value it stands for when it gives one)
            let label = |o: &toml::Value| o.as_str().or_else(|| o.get("label")?.as_str()).map(str::to_owned);
            let i = options.iter().position(|o| label(o).is_some_and(|o| name_of(&o) == name))?;
            if let Some(v) = options[i].get("value").and_then(toml::Value::as_integer) {
                return Some(v);
            }
            return Some(first + i64::try_from(i).ok()?);
        }
    }
    None
}

/// settings.toml's values as the game's lines (`key` = its text: a choice's number, a toggle's 1 or 0), `None` for a
/// file that is not TOML (an older longshot_options.ini).
fn toml_lines(text: &str) -> Option<BTreeMap<String, String>> {
    let t = text.parse::<toml::Table>().ok()?;
    // (settings.toml holds tables alone: an older file's key=value lines read as TOML too, as bare values)
    if !t.values().all(toml::Value::is_table) {
        return None;
    }
    let mut out = BTreeMap::new();
    for table in t.values().filter_map(toml::Value::as_table) {
        for (k, v) in table {
            let text = match v {
                toml::Value::Boolean(b) => i64::from(*b).to_string(),
                toml::Value::Integer(n) => n.to_string(),
                toml::Value::String(s) => choice_number(k, s).map_or_else(|| s.clone(), |n| n.to_string()),
                _ => continue,
            };
            out.insert(k.clone(), text);
        }
    }
    Some(out)
}

fn read_ini(folder: &Path, log: &[String]) -> BTreeMap<String, String> {
    let mut out = BTreeMap::new();
    if let Ok(bytes) = std::fs::read(options_file(folder, log)) {
        if let Some(lines) = toml_lines(&String::from_utf8_lossy(&bytes)) {
            return lines;
        }
        for line in String::from_utf8_lossy(&bytes).lines() {
            if let Some((k, v)) = line.trim().split_once('=')
                && !k.trim().is_empty()
            {
                out.insert(k.trim().to_string(), v.trim().to_string());
            }
        }
    }
    out
}

fn int(values: &BTreeMap<String, String>, key: &str) -> i64 {
    values.get(key).and_then(|v| v.parse().ok()).unwrap_or(0)
}

/// The game's output as the options set it: (width, height, words).
fn output_size(values: &BTreeMap<String, String>) -> (u32, u32, &'static str) {
    if int(values, "handheld_profile") != 0 {
        return (HANDHELD.0, HANDHELD.1, "Handheld profile");
    }
    let own = |(w, h): (u32, u32)| (w, h, if (w, h) == OUTPUTS[0] { "the game's own" } else { "" });
    let text = values.get("output_res").map_or("", String::as_str).trim_start();
    let digits = |s: &str| s.chars().take_while(char::is_ascii_digit).collect::<String>();
    let w = digits(text);
    if !w.is_empty() {
        let rest = text[w.len()..].trim_start();
        if let Some(rest) = rest.strip_prefix(['x', 'X']) {
            let h = digits(rest.trim_start());
            if let (Ok(w), Ok(h)) = (w.parse::<u64>(), h.parse::<u64>()) {
                let (w, h) = (w & !7, h & !7);
                if w >= 640 && h >= 360 && w * h <= 5120 * 2880 && 4 * w >= 5 * h && 9 * w <= 48 * h {
                    return own((w as u32, h as u32));
                }
                return own(OUTPUTS[0]);
            }
        }
    }
    let v = int(values, "output_res");
    own(if (0..OUTPUTS.len() as i64).contains(&v) { OUTPUTS[v as usize] } else { OUTPUTS[0] })
}

fn output_text(values: &BTreeMap<String, String>) -> String {
    let (w, h, words) = output_size(values);
    let mut extra: Vec<&str> = if words.is_empty() { vec![] } else { vec![words] };
    if int(values, "ultrawide") != 0 && words != "Handheld profile" {
        extra.push("Ultrawide on");
    }
    if extra.is_empty() { format!("{w}x{h}") } else { format!("{w}x{h} ({})", extra.join(", ")) }
}

fn parse_resolution_twelfth(raw: Option<&str>) -> u32 {
    let Some(t) = raw.map(str::trim) else { return 0 };
    if let Ok(n) = t.parse::<i64>() {
        return usize::try_from(n).ok().and_then(|i| LEGACY_RES_TO_TWELFTH.get(i).copied()).unwrap_or(0);
    }
    match t.to_ascii_lowercase().as_str() {
        "auto" => 0,
        "33%" => 4,
        "42%" => 5,
        "50%" => 6,
        "58%" => 7,
        "67%" => 8,
        "75%" => 9,
        "83%" => 10,
        "92%" => 11,
        "100%" => 12,
        _ => 0,
    }
}

fn upscaler_text(values: &BTreeMap<String, String>) -> String {
    let entries = upscaler_entries();
    let up = int(values, "dlss");
    let (entry, is_legacy_aa) = entries
        .iter()
        .find_map(|e| {
            if e.legacy_ini_id == up {
                Some((e, false))
            } else if e.legacy_native_aa_ini_id == Some(up) {
                Some((e, true))
            } else {
                None
            }
        })
        .unwrap_or((&entries[0], false));
    let twelfth = parse_resolution_twelfth(values.get("resolution").map(String::as_str));
    if is_legacy_aa || (twelfth == 12 && entry.native_aa_label.is_some()) {
        let native_name = if let Some(aa_slug) = entry.legacy_native_aa_toml_name.as_deref() {
            match aa_slug {
                "nvidia-dlaa" => "NVIDIA DLAA",
                "amd-fsr-4-native-aa" => "AMD FSR 4 Native AA",
                "intel-xess-native-aa" => "Intel XeSS Native AA",
                _ => entry.native_aa_label.as_deref().unwrap_or(&entry.label),
            }
        } else {
            entry.label.as_str()
        };
        return format!("{native_name}, Native");
    }
    if twelfth == 0 {
        return format!("{}, Auto (dynamic)", entry.label);
    }
    let p = (twelfth * 100 + 6) / 12;
    let (w, h, _) = output_size(values);
    let size = format!("{}x{}", (w * twelfth).div_ceil(12), (h * twelfth).div_ceil(12));
    let mode = match (entry.mode_naming.as_str(), entry.temporal, p) {
        ("xess", _, 92 | 83) => Some("Ultra Quality Plus"),
        ("xess", _, 75 | 67) => Some("Ultra Quality"),
        ("xess", _, 58 | 50) => Some("Balanced"),
        ("xess", _, 42 | 33) => Some("Ultra Performance"),
        ("standard", true, 67) => Some("Quality"),
        ("standard", true, 58) => Some("Balanced"),
        ("standard", true, 50) => Some("Performance"),
        ("standard", true, 33) => Some("Ultra Performance"),
        _ => None,
    };
    format!("{}, {}{p}% ({size})", entry.label, mode.map(|m| format!("{m} ")).unwrap_or_default())
}

fn pick<'a>(list: &[&'a str], v: i64) -> &'a str {
    if (0..list.len() as i64).contains(&v) { list[v as usize] } else { "Off" }
}

fn framegen_hdr_text(values: &BTreeMap<String, String>) -> String {
    format!("{} / {}", pick(&FRAMEGEN, int(values, "frame_generation")), pick(&HDR, int(values, "hdr")))
}

/// The mods the game loads from the game folder's mods folder, by the emulators' layout (the rule of the old `game/mods.c`;
/// the game's loader, `api::loader`, also takes folders with a `mod.toml` and packages): a folder holding `romfs` or
/// `exefs`, up to four folders deep, those whose names start with `-` or `_` left out (off).
pub fn find_mods(folder: &Path) -> Vec<String> {
    fn walk(d: &Path, name: &str, depth: usize, found: &mut Vec<String>) {
        if depth > 0 && (d.join("romfs").is_dir() || d.join("exefs").is_dir()) {
            found.push(name.to_string());
            return;
        }
        if depth >= 4 {
            return;
        }
        let Ok(entries) = std::fs::read_dir(d) else { return };
        let mut names: Vec<String> =
            entries.filter_map(|e| e.ok()).map(|e| e.file_name().to_string_lossy().into_owned()).collect();
        names.sort_by_key(|n| n.to_lowercase());
        for e in names {
            if e.starts_with(['.', '-', '_']) || !d.join(&e).is_dir() {
                continue;
            }
            walk(&d.join(&e), &if name.is_empty() { e.clone() } else { format!("{name}/{e}") }, depth + 1, found);
        }
    }
    let mut found = Vec::new();
    walk(&folder.join("mods"), "", 0, &mut found);
    found.sort_by_key(|n| n.to_lowercase());
    found
}

fn log_lines(folder: &Path) -> Vec<String> {
    for d in [build_core::game_layout::diagnostics(folder).join("logs"), folder.to_path_buf(), folder.join("bin")] {
        if let Ok(mut f) = std::fs::File::open(d.join("longshot_log.txt")) {
            let mut buf = Vec::new();
            let _ = std::io::Read::read_to_end(&mut std::io::Read::take(&mut f, 4 << 20), &mut buf);
            return String::from_utf8_lossy(&buf).lines().map(str::to_string).collect();
        }
    }
    Vec::new()
}

/// The version the game's last run said (its log's first lines), else `longshot_version.txt`'s.
fn version_text(folder: &Path, log: &[String]) -> String {
    for line in log.iter().take(5) {
        if let Some(i) = line.find("longshot ")
            && (i == 0 || !line.as_bytes()[i - 1].is_ascii_alphanumeric())
        {
            let rest = &line[i + 9..];
            let word: String = rest.chars().take_while(|c| !c.is_whitespace()).collect();
            if word.is_empty() {
                continue;
            }
            let after = &rest[word.len()..];
            if let Some(src) = after.strip_prefix(" (source ")
                && let Some(end) = src.find(')')
                && src[..end].chars().all(|c| c.is_ascii_hexdigit())
                && end > 0
            {
                return format!("{word} (source {})", &src[..end]);
            }
            return word;
        }
    }
    std::fs::read_to_string(folder.join("longshot_version.txt"))
        .ok()
        .and_then(|t| t.lines().find_map(|l| l.strip_prefix("version=").map(|v| v.trim().to_string())))
        .unwrap_or_default()
}

/// A Vulkan driver version as its vendor numbers it (`name`: the GPU's or its driver's, which says the vendor).
pub fn driver_number(name: &str, v: u64) -> String {
    let n = name.to_lowercase();
    if n.contains("nvidia") {
        format!("{}.{}.{}", v >> 22, v >> 14 & 0xFF, v >> 6 & 0xFF)
    } else if n.contains("intel") && cfg!(windows) {
        format!("{}.{}", v >> 14, v & 0x3FFF)
    } else {
        format!("{}.{}.{}", v >> 22, v >> 12 & 0x3FF, v & 0xFFF)
    }
}

/// The GPU the game's last run used and its driver, from its log.
fn gpu_text(log: &[String]) -> String {
    let (mut gpu, mut number, mut driver) = (String::new(), None, String::new());
    for line in log {
        if let Some(i) = line.find("vk: ")
            && let Some(j) = line[i..].find(", Vulkan ")
        {
            let rest = &line[i + j + 9..];
            if let Some(k) = rest.find(", driver ")
                && let Some(end) = rest[k + 9..].find("; mesh shaders")
            {
                let raw = &rest[k + 9..k + 9 + end];
                let parsed =
                    raw.strip_prefix("0x").map_or_else(|| raw.parse().ok(), |h| u64::from_str_radix(h, 16).ok());
                if let Some(n) = parsed {
                    gpu = line[i + 4..i + j].to_string();
                    number = Some(n);
                }
            }
        }
        if let Some(i) = line.find("vk: driver: ") {
            driver = line[i + 12..].trim().to_string();
        }
    }
    if gpu.is_empty() {
        return String::new();
    }
    if driver.is_empty()
        && let Some(n) = number
    {
        driver = driver_number(&gpu, n);
    }
    if driver.is_empty() { gpu } else { format!("{gpu}, driver {driver}") }
}

fn os_text() -> String {
    if cfg!(windows) {
        return "Windows".into();
    }
    let pretty = ["/etc/os-release", "/usr/lib/os-release"].iter().find_map(|p| {
        std::fs::read_to_string(p)
            .ok()?
            .lines()
            .find_map(|l| l.strip_prefix("PRETTY_NAME=").map(|v| v.trim().trim_matches('"').to_string()))
    });
    let kernel =
        std::fs::read_to_string("/proc/sys/kernel/osrelease").map(|s| s.trim().to_string()).unwrap_or_default();
    match pretty {
        Some(p) => format!("Linux ({p}, kernel {kernel})"),
        None => format!("Linux (kernel {kernel})"),
    }
}

/// The Pipelines line: the count and the list's version, and how many are compute programs.
fn pipelines_text(recs: &[Vec<u8>]) -> String {
    let computes = recs.iter().filter(|r| pipelines::kind(r) == pipelines::COMPUTE).count();
    let version = if recs.first().is_some_and(|r| r.len() == pipelines::SIZE2) { "version 2" } else { "version 1" };
    let more = if computes > 0 { format!(", {computes} of them compute programs") } else { String::new() };
    format!("{} ({version}{more})", recs.len())
}

/// The issue's template, filled in: `- <field>: <value>` a line.
pub fn template(values: &[String]) -> String {
    FIELDS
        .iter()
        .zip(values)
        .map(|(k, v)| if v.is_empty() { format!("- {k}:\n") } else { format!("- {k}: {v}\n") })
        .collect()
}

/// The template's values, in [`FIELDS`]' order (empty for one to fill in).
pub fn details(folder: &Path, recs: &[Vec<u8>]) -> Vec<String> {
    let log = log_lines(folder);
    let values = read_ini(folder, &log);
    let gpu = gpu_text(&log);
    let mods = find_mods(folder);
    vec![
        version_text(folder, &log),
        format!("{}; {}", os_text(), if gpu.is_empty() { "(GPU and driver: fill in)".into() } else { gpu }),
        output_text(&values),
        upscaler_text(&values),
        framegen_hdr_text(&values),
        if mods.is_empty() { "none".into() } else { mods.join(", ") },
        String::new(),
        pipelines_text(recs),
    ]
}

/// Today's date (UTC), `YYYY-MM-DD`.
fn today() -> String {
    let days =
        std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_secs() / 86400) as i64;
    // (the civil date of a day number: Howard Hinnant's days_from_civil, inverted)
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = yoe + era * 400 + i64::from(m <= 2);
    format!("{y:04}-{m:02}-{d:02}")
}

/// Where a browser's file picker opens: the Downloads folder (on Linux the one `user-dirs.dirs` names), else home.
pub fn downloads_dir() -> PathBuf {
    let home =
        std::env::var_os(if cfg!(windows) { "USERPROFILE" } else { "HOME" }).map(PathBuf::from).unwrap_or_default();
    if !cfg!(windows) {
        let conf = std::env::var_os("XDG_CONFIG_HOME")
            .map_or_else(|| home.join(".config"), PathBuf::from)
            .join("user-dirs.dirs");
        if let Ok(text) = std::fs::read_to_string(conf) {
            for line in text.lines() {
                if let Some(v) = line.trim().strip_prefix("XDG_DOWNLOAD_DIR=") {
                    let d = PathBuf::from(v.trim().trim_matches('"').replace("$HOME", &home.to_string_lossy()));
                    if d.is_absolute() && d != home && d.is_dir() {
                        return d;
                    }
                }
            }
        }
    }
    let d = home.join("Downloads");
    if d.is_dir() { d } else { home }
}

/// The game folder's pipeline list: in its `cache/`, or loose in the folder from a build before `cache/`.
pub fn list_path(folder: &Path) -> PathBuf {
    let cached = folder.join("cache").join(LIST);
    if cached.is_file() { cached } else { folder.join(LIST) }
}

/// A zip of `files` (name, bytes), deflated.
fn zip(files: &[(&str, &[u8])]) -> Result<Vec<u8>> {
    let mut out = Vec::new();
    let mut central = Vec::new();
    for (name, data) in files {
        let mut e = flate2::write::DeflateEncoder::new(Vec::new(), flate2::Compression::default());
        e.write_all(data).map_err(|err| Error::format(REPORT, err.to_string()))?;
        let packed = e.finish().map_err(|err| Error::format(REPORT, err.to_string()))?;
        let crc = crc32fast::hash(data);
        let at = out.len() as u32;
        let head = |sig: u32, central: bool| {
            let mut h = sig.to_le_bytes().to_vec();
            if central {
                h.extend(20u16.to_le_bytes()); // (made by)
            }
            for v in [20u16, 0, 8, 0, 0x21] {
                h.extend(v.to_le_bytes()); // (version needed, flags, deflate, time, date: 1980-01-01)
            }
            h.extend(crc.to_le_bytes());
            h.extend((packed.len() as u32).to_le_bytes());
            h.extend((data.len() as u32).to_le_bytes());
            h.extend((name.len() as u16).to_le_bytes());
            h.extend(0u16.to_le_bytes());
            if central {
                h.extend([0u8; 6]); // (comment, disk, internal attributes)
                h.extend(0u32.to_le_bytes());
                h.extend(at.to_le_bytes());
            }
            h.extend(name.as_bytes());
            h
        };
        out.extend(head(0x0403_4B50, false));
        out.extend(&packed);
        central.extend(head(0x0201_4B50, true));
    }
    let (cd_at, cd_len) = (out.len() as u32, central.len() as u32);
    out.extend(central);
    out.extend(0x0605_4B50u32.to_le_bytes());
    out.extend([0u8; 4]);
    for _ in 0..2 {
        out.extend((files.len() as u16).to_le_bytes());
    }
    out.extend(cd_len.to_le_bytes());
    out.extend(cd_at.to_le_bytes());
    out.extend(0u16.to_le_bytes());
    Ok(out)
}

/// What [`make_zip`] made.
#[derive(Debug)]
pub struct Shared {
    /// The zip.
    pub zip: PathBuf,
    /// The filled template, to paste into the issue.
    pub template: String,
    /// The pipelines in it.
    pub pipelines: usize,
}

/// The zip for the issue, `longshot-pipelines-<date>.zip` in `out_dir` (default: the Downloads folder), from the game
/// folder `folder`. A player error when the list is missing or not one to share (nothing written then).
pub fn make_zip(folder: &Path, out_dir: Option<&Path>) -> Result<Shared> {
    make_zip_in(folder, None, out_dir)
}

/// [`make_zip`], the list read from the shader cache folder `cache` when it has one (the shared one play's game keeps
/// its caches in), else from the game folder ([`list_path`]).
pub fn make_zip_in(folder: &Path, cache: Option<&Path>, out_dir: Option<&Path>) -> Result<Shared> {
    let list = cache.map(|c| c.join(LIST)).filter(|l| l.is_file()).unwrap_or_else(|| list_path(folder));
    let (data, recs) = read_list(&list)?;
    let text = template(&details(folder, &recs));
    let note = format!(
        "Attach this zip to a comment on {ISSUE_URL} and paste the lines below into it, with where you played filled in.\n\
         The zip holds only {LIST} (shader hashes, formats and draw state, and the hashes of the compute programs your \
         play ran: no game code, game data or personal info) and this text.\n"
    );
    let report = format!("{note}\n{text}");
    let dir = out_dir.map_or_else(downloads_dir, Path::to_path_buf);
    std::fs::create_dir_all(&dir).at(&dir)?;
    let out = dir.join(format!("longshot-pipelines-{}.zip", today()));
    fsx::write_atomic(&out, &zip(&[(LIST, &data), (REPORT, report.as_bytes())])?)?;
    Ok(Shared { zip: out, template: text, pipelines: recs.len() })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn ini(pairs: &[(&str, &str)]) -> BTreeMap<String, String> {
        pairs.iter().map(|(k, v)| (k.to_string(), v.to_string())).collect()
    }

    #[test]
    fn settings_toml_reads_as_the_games_lines() {
        let v = toml_lines(
            "# x\n[\"system/graphics\"]\ndlss = \"nvidia-dlaa\"\nultrawide = true\noutput_res = \"2560x1440\"\n\
             [\"system/hdr\"]\nhdr = 2\n",
        )
        .expect("TOML");
        assert_eq!(upscaler_text(&v), "NVIDIA DLAA, Native");
        assert_eq!(output_text(&v), "2560x1440 (Ultrawide on)");
        assert!(toml_lines("dlss=1\nultrawide=0\n").is_none(), "an older file's lines");
    }

    #[test]
    fn the_settings_as_the_menu_names_them() {
        assert_eq!(output_text(&ini(&[])), "2048x1152 (the game's own)");
        assert_eq!(output_text(&ini(&[("output_res", "2560x1440"), ("ultrawide", "1")])), "2560x1440 (Ultrawide on)");
        assert_eq!(output_text(&ini(&[("handheld_profile", "1")])), "1536x864 (Handheld profile)");
        assert_eq!(
            upscaler_text(&ini(&[("dlss", "1"), ("resolution", "3"), ("output_res", "2")])),
            "NVIDIA DLSS, Quality 67% (2560x1440)"
        );
        assert_eq!(upscaler_text(&ini(&[("dlss", "2")])), "NVIDIA DLAA, Native");
        assert_eq!(upscaler_text(&ini(&[("dlss", "8")])), "Intel XeSS Native AA, Native");
        let xess_toml = toml_lines("[\"system/graphics\"]\ndlss = \"intel-xess-native-aa\"\n").expect("TOML");
        assert_eq!(upscaler_text(&xess_toml), "Intel XeSS Native AA, Native");
        let pct_toml = toml_lines(
            "[\"system/graphics\"]\ndlss = \"nvidia-dlss\"\nresolution = \"67%\"\noutput_res = \"3840x2160\"\n",
        )
        .expect("TOML");
        assert_eq!(upscaler_text(&pct_toml), "NVIDIA DLSS, Quality 67% (2560x1440)");
        let native_pct_toml =
            toml_lines("[\"system/graphics\"]\ndlss = \"nvidia-dlss\"\nresolution = \"100%\"\n").expect("TOML");
        assert_eq!(upscaler_text(&native_pct_toml), "NVIDIA DLAA, Native");
        assert_eq!(upscaler_text(&ini(&[])), "Game's own, Auto (dynamic)");
        assert_eq!(framegen_hdr_text(&ini(&[("frame_generation", "2"), ("hdr", "9")])), "2x / Off");
    }

    #[test]
    fn the_log_s_gpu_and_version() {
        let log: Vec<String> = [
            "longshot v3.1.0 (source 1a2b3c) starting",
            "vk: NVIDIA GeForce RTX 3090, Vulkan 1.3, driver 0x9b0a0000; mesh shaders on",
        ]
        .iter()
        .map(|s| s.to_string())
        .collect();
        assert_eq!(version_text(Path::new("/nowhere"), &log), "v3.1.0 (source 1a2b3c)");
        assert_eq!(gpu_text(&log), "NVIDIA GeForce RTX 3090, driver 620.40.0");
        assert_eq!(template(&["a".into(), String::new()]), "- Longshot version: a\n- OS, GPU and driver:\n");
    }

    #[test]
    fn upscaler_tables_match_host_sys() {
        let legacy: Vec<u32> =
            host_sys::upscaler_legacy_codec::LEGACY_RESOLUTION_TO_TWELFTH.iter().map(|&t| u32::from(t)).collect();
        assert_eq!(LEGACY_RES_TO_TWELFTH.as_slice(), legacy.as_slice());
        let entries = upscaler_entries();
        assert_eq!(entries.len(), host_sys::upscaler_spec::UPSCALER_SPECS.len());
        for (entry, spec) in entries.iter().zip(host_sys::upscaler_spec::UPSCALER_SPECS.iter()) {
            assert_eq!(entry.label, spec.label);
            assert_eq!(entry.legacy_ini_id, i64::from(spec.legacy_ini_id));
            assert_eq!(entry.legacy_toml_name, spec.legacy_toml_name);
            assert_eq!(entry.legacy_native_aa_ini_id, spec.legacy_native_aa_ini_id.map(i64::from));
            assert_eq!(entry.legacy_native_aa_toml_name.as_deref(), spec.legacy_native_aa_toml_name);
            assert_eq!(entry.native_aa_label.as_deref(), spec.native_aa_label);
        }
    }

    #[test]
    fn a_zip_of_the_list_and_the_report() {
        let d = std::env::temp_dir().join(format!("build-assets-share-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(d.join("cache")).unwrap();
        assert!(matches!(make_zip(&d, Some(&d)), Err(Error::Player { code: "pipelines_not_shared", .. })));
        let (list, _) = pipelines::pack(vec![pipelines::compute_record(9)]);
        std::fs::write(d.join("cache").join(LIST), &list).unwrap();
        let s = make_zip(&d, Some(&d)).unwrap();
        assert_eq!(s.pipelines, 1);
        assert!(s.template.contains("- Pipelines: 1 (version 2, 1 of them compute programs)"));
        let z = std::fs::read(&s.zip).unwrap();
        assert!(z.starts_with(b"PK\x03\x04"));
        assert_eq!(&z[z.len() - 22..z.len() - 18], b"PK\x05\x06");
        // (each central record where the one before ends, the last one at the end record)
        let mut at = u32::from_le_bytes(z[z.len() - 6..z.len() - 2].try_into().unwrap()) as usize;
        for _ in 0..2 {
            assert_eq!(&z[at..at + 4], b"PK\x01\x02");
            let name = u16::from_le_bytes([z[at + 28], z[at + 29]]) as usize;
            at += 46 + name;
        }
        assert_eq!(at, z.len() - 22);
        assert_eq!(today().len(), 10);
        std::fs::remove_dir_all(&d).unwrap();
    }
}
