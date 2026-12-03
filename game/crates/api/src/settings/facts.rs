//! The facts a row's data reads ([`super::when`]): the names its `hintWhen`, `textWhen`, `lockedWhen`, `hideWhen`,
//! `valueFrom` and `restartWhen` may use, and what each is now. One table: [`name_value`] gives a name's value,
//! [`COMPUTED`] the computed facts with the names each reads (so a row's dependencies follow from its data).
//!
//! - `value`: the row's own value (as the options file holds it: a choice's `first` plus its index).
//! - `<key>`: another setting's value, by its key (a preset's row with none: its Default).
//! - `status.<field>`: the renderer's status ([`STATUS`]); 0 with no renderer.
//! - `caps`: 1 once the renderer gave its capabilities; `caps.<capability>`: 1 when this PC has it (`CAP_NAMES`).
//! - `env.<NAME>`: 1 when the environment variable is set.
//! - `start.laptopApplied`, `start.dynamicResolution`: the start's; `start.known`: 1 once the start's values came.
//! - `gyro`: the motion controls' gyroscope (2 one found, 1 the pad has none, 0 no controller).
//! - `missing`: the row's chosen device is not connected (a device list's row).
//! - `render.w`, `render.h`: the 3D's size the renderer draws at Render resolution value `value` (0 at Auto).
//! - the computed facts of [`COMPUTED`].

use host_sys::settings_link::{LsCapabilities, LsRendererStatus, c_text};
use serde_json::{Value as J, json};

use super::when::{Names, Val};
use super::{dlss5, sim_turf};

/// The renderer's status fields a row may read, by name.
pub const STATUS: &[&str] = &[
    "vibration",
    "pipelineList",
    "fgMaker",
    "fgUnavailable",
    "fgSkip",
    "fgMost",
    "fgBits",
    "fgRunning",
    "fgThrough",
    "dlssWhy",
    "hdrSdrWhy",
    "nfcScan",
    "nfcScanName",
    "rowBits",
    "dlssEnvPreset",
    "micTesting",
];

/// The computed facts: each a value worked out from others, with the names it reads (its row's dependencies).
/// `"dlss5_*"` stands for every row of DLSS 5's preset, `"sim_turf_*"` for every row of the turf's.
pub const COMPUTED: &[(&str, &[&str])] = &[
    // (Frame generation as it runs: while a change of it waits for a restart (the replay's queue's priority follows
    // it), the start's; else the row's)
    ("fg.running", &["status.fgBits", "status.fgRunning", "frame_generation"]),
    // (RX_VK_DLSS_PRESET's letter, a string)
    ("dlss.envPresetLetter", &["status.dlssEnvPreset"]),
    // (the Aspect ratio's listed shape against 16:9: 1 the monitor's own, 2 wider, 3 narrower, 4 16:9, 0 none)
    ("aspect.compare", &["value"]),
    // (the Output resolution's listed size: 1 Custom, 2 the screen's own, 3 the reduced one, 4 larger than the
    // screen, 5 smaller, 0 none)
    ("output.compare", &["value"]),
    // (DLSS 5's preset by its rows: 0 Default, 1 Custom)
    ("dlss5.preset", &["dlss5_*"]),
    // (why DLSS 5's preset waits: no Custom set kept; "" not)
    ("dlss5.noCustom", &["dlss5_*", "dlss5_custom"]),
    // (the turf's preset by its rows, sim_turf::CUSTOM for none)
    ("simTurf.preset", &["sim_turf_*"]),
    // (the 3D's width and height at Render resolution value `value` under the Upscaler now, at the picture shown:
    // the renderer's own size (LsRendererStatus.render_size), 0 at Auto or a value past the row)
    ("render.w", &["value", "status.renderSize"]),
    ("render.h", &["value", "status.renderSize"]),
    // (a text: the row's own line with why DLSS, FSR 4 and XeSS are not offered, each after it)
    ("upscalers.whyLine", &["value"]),
];

/// The names `name` stands for when the dependencies are worked out: a computed fact's inputs (its wildcards
/// expanded), else itself.
#[must_use]
pub fn inputs(name: &str) -> Vec<String> {
    let Some((_, ins)) = COMPUTED.iter().find(|(n, _)| *n == name) else { return vec![name.to_owned()] };
    ins.iter()
        .flat_map(|i| match *i {
            "dlss5_*" => dlss5::ROWS.iter().map(|r| r.key.to_owned()).collect::<Vec<_>>(),
            "sim_turf_*" => sim_turf::ROWS.iter().map(|k| (*k).to_owned()).collect(),
            i => vec![i.to_owned()],
        })
        .collect()
}

/// Whether `name` is a fact this table knows (else it is read as a setting's key).
#[must_use]
pub fn known(name: &str) -> bool {
    name == "value"
        || name == "caps"
        || name == "gyro"
        || name == "missing"
        || name == "start.laptopApplied"
        || name == "start.dynamicResolution"
        || name == "start.known"
        || name.strip_prefix("status.").is_some_and(|f| STATUS.contains(&f))
        || name.strip_prefix("caps.").is_some_and(|c| host_sys::settings_link::CAP_NAMES.contains(&c))
        || name.strip_prefix("env.").is_some_and(|e| !e.is_empty())
        || COMPUTED.iter().any(|(n, _)| *n == name)
}

/// What one row's facts are read from.
pub struct Ctx<'a> {
    /// The row's value.
    pub value: i64,
    /// The renderer's status.
    pub status: Option<&'a LsRendererStatus>,
    /// This PC's capabilities.
    pub caps: Option<&'a LsCapabilities>,
    /// Set up for a weak laptop applied this run.
    pub laptop: bool,
    /// Dynamic resolution's run value.
    pub dynamic_resolution: Option<bool>,
    /// The gyroscope's state.
    pub gyro: i32,
    /// The row's chosen device is not connected.
    pub missing: bool,
    /// The row's own line before its rules (for `upscalers.whyLine`).
    pub hint: J,
    /// Another setting's value by its key (as the options file holds it).
    pub setting: &'a dyn Fn(&str) -> Option<i64>,
    /// Another setting's text by its key (a text row's).
    pub setting_text: &'a dyn Fn(&str) -> Option<String>,
}

/// A status field's value by name.
fn status_field(s: &LsRendererStatus, f: &str) -> Option<Val> {
    let i = |v: i64| Some(Val::Int(v));
    match f {
        "vibration" => i(s.vibration.into()),
        "pipelineList" => i(s.pipeline_list.into()),
        "fgMaker" => i(s.fg_maker.into()),
        "fgUnavailable" => i(s.fg_unavailable.into()),
        "fgSkip" => i(s.fg_skip.into()),
        "fgMost" => i(s.fg_most.into()),
        "fgBits" => i(s.fg_bits.into()),
        "fgRunning" => i(s.fg_running.into()),
        "fgThrough" => i(s.fg_through.into()),
        "dlssWhy" => i(s.dlss_why.into()),
        "hdrSdrWhy" => i(s.hdr_sdr_why.into()),
        "nfcScan" => i(s.nfc_scan.into()),
        "nfcScanName" => Some(Val::Str(c_text(&s.nfc_scan_name))),
        "rowBits" => i(s.row_bits.into()),
        "dlssEnvPreset" => i(s.dlss_env_preset.into()),
        "micTesting" => i((s.mic_state & 1).into()),
        _ => None,
    }
}

/// The Aspect ratio's shape `shape` (`"21:9"`, `own` the monitor's) against 16:9 ([`COMPUTED`]'s `aspect.compare`).
#[must_use]
pub fn aspect_compare(shape: &str, own: bool) -> i64 {
    if own {
        return 1;
    }
    let Some((w, h)) = shape.split_once(':') else { return 0 };
    let (Ok(w), Ok(h)) = (w.trim().parse::<f64>(), h.trim().parse::<f64>()) else { return 0 };
    if h <= 0.0 {
        return 0;
    }
    let (r, game) = (w / h, 16.0 / 9.0);
    if r > game * 1.01 {
        2
    } else if r < game * 0.99 {
        3
    } else {
        4
    }
}

/// An Output resolution's listed size against the screen's (`native`) ([`COMPUTED`]'s `output.compare`).
#[must_use]
pub fn output_compare(z: &host_sys::settings_link::LsSize, native: Option<&host_sys::settings_link::LsSize>) -> i64 {
    if z.custom != 0 {
        return 1;
    }
    if z.native != 0 {
        return 2;
    }
    if z.reduced != 0 {
        return 3;
    }
    let Some(n) = native else { return 0 };
    let (pw, ph) = if z.picture_w != 0 { (z.picture_w, z.picture_h) } else { (z.w, z.h) };
    if u32::from(pw) * u32::from(ph) > u32::from(n.w) * u32::from(n.h) { 4 } else { 5 }
}

impl Ctx<'_> {
    fn computed(&self, name: &str) -> Option<Val> {
        let get = |k: &str| (self.setting)(k);
        Some(match name {
            "fg.running" => {
                let bits = self.status.map_or(0, |s| s.fg_bits);
                Val::Int(if bits & host_sys::settings_link::FG_WAITS_RESTART != 0 {
                    i64::from(self.status.map_or(0, |s| s.fg_running))
                } else {
                    get("frame_generation").unwrap_or(0)
                })
            }
            "dlss.envPresetLetter" => {
                Val::Str(self.status.map(|s| char::from(s.dlss_env_preset).to_string()).unwrap_or_default())
            }
            "aspect.compare" => {
                let shape = self
                    .caps
                    .and_then(|c| usize::try_from(self.value - 2).ok().and_then(|i| c.aspects().get(i).cloned()));
                Val::Int(shape.map_or(0, |(s, own)| aspect_compare(&s, own)))
            }
            "output.compare" => Val::Int(self.caps.map_or(0, |c| {
                let sizes = c.sizes();
                let native = sizes.iter().find(|z| z.native != 0);
                usize::try_from(self.value - 1).ok().and_then(|i| sizes.get(i)).map_or(0, |z| output_compare(z, native))
            })),
            "dlss5.preset" => Val::Int(dlss5::preset_of(&dlss5::values(get))),
            "dlss5.noCustom" => {
                let custom = (self.setting_text)(dlss5::CUSTOM).unwrap_or_default();
                Val::Str(dlss5::no_custom(&dlss5::values(get), &custom).unwrap_or("").to_owned())
            }
            "simTurf.preset" => Val::Int(sim_turf::preset_of(&sim_turf::values(get))),
            "render.w" | "render.h" => {
                let axis = usize::from(name == "render.h");
                let size =
                    usize::try_from(self.value).ok().and_then(|v| self.status.and_then(|s| s.render_size.get(v)));
                Val::Int(size.map_or(0, |z| i64::from(z[axis])))
            }
            _ => return None,
        })
    }
}

impl Names for Ctx<'_> {
    fn get(&self, name: &str) -> Option<Val> {
        if name == "value" {
            return Some(Val::Int(self.value));
        }
        if let Some(f) = name.strip_prefix("status.") {
            return self.status.and_then(|s| status_field(s, f));
        }
        if name == "caps" {
            return Some(Val::Int(i64::from(self.caps.is_some())));
        }
        if let Some(c) = name.strip_prefix("caps.") {
            return Some(Val::Int(i64::from(self.caps.is_some_and(|caps| caps.has(c)))));
        }
        if let Some(e) = name.strip_prefix("env.") {
            return Some(Val::Int(i64::from(std::env::var_os(e).is_some())));
        }
        match name {
            "start.laptopApplied" => Some(Val::Int(i64::from(self.laptop))),
            "start.dynamicResolution" => self.dynamic_resolution.map(|d| Val::Int(i64::from(d))),
            "start.known" => Some(Val::Int(i64::from(self.dynamic_resolution.is_some()))),
            "gyro" => Some(Val::Int(i64::from(self.gyro))),
            "missing" => Some(Val::Int(i64::from(self.missing))),
            n if COMPUTED.iter().any(|(c, _)| *c == n) => self.computed(n),
            // (a preset's row with no value reads as its Default, as the presets read it)
            key => (self.setting)(key).or_else(|| preset_default(key)).map(Val::Int),
        }
    }

    fn text(&self, name: &str) -> Option<J> {
        match name {
            // (the game's own network: why DLSS, FSR 4 and XeSS are not offered, each after its own line)
            "upscalers.whyLine" => Some(self.caps.map_or_else(
                || self.hint.clone(),
                |c| {
                    c.upscaler_why().iter().filter(|w| !w.is_empty()).fold(
                        self.hint.clone(),
                        |line, why| json!({ "key": "%s %s", "vars": [line, { "key": why, "vars": [] }] }),
                    )
                },
            )),
            _ => None,
        }
    }
}

/// The Default of a row a preset sets (DLSS 5's, the turf's), for a row with no value.
fn preset_default(key: &str) -> Option<i64> {
    dlss5::ROWS
        .iter()
        .find(|r| r.key == key)
        .map(|r| r.default)
        .or_else(|| sim_turf::ROWS.iter().position(|k| *k == key).map(|i| sim_turf::DEFAULTS[i]))
}
