//! `longshot_options.ini` read and written by the game as one document of lines, and the values of the area mods'
//! settings (`game/mods/<area>`, [`api::settings::AREA_MODS`]) in it, each by its declaration's [`Codec`].
//!
//! The file reads the same as the renderer's did, so a player's file keeps its meaning and its keys
//! (`game/crates/api/tests/settings_keys.rs`'s FROZEN):
//!
//! - **Lines kept in place.** A document is the file's lines in order; a value set changes its own line in place, a
//!   new one goes at the end, and every line the game does not know (a mod's not loaded, the controls' `pad_` and
//!   `key_` lines, a hand-written comment) is kept as it is. A file read and written back unchanged is the same bytes.
//! - **Values as the renderer read them.** A number is read as C's `atoi` reads it (leading blanks, a sign, the digits
//!   up to the first other byte; none is 0), then held to the setting's range, as `gpu/vk/settings/` `settings_init` did.
//! - **The old files' moves** ([`migrate`]): what changed in a file of a lower `options_version`.
//!
//! The game owns the file : `crate::settings_now` reads it at the start, keeps it as one document and
//! writes it back; the renderer reads its lines from there and hands its own back.

use std::collections::BTreeMap;

use api::settings::{Codec, SettingDecl, SettingKind, Store};
use host_sys::settings_abi::LsSettings;

/// The `options_version` the renderer writes (`gpu/vk/settings/` `save`): a file of a lower one is moved by [`migrate`].
pub const OPTIONS_VERSION: i64 = 10;

/// One line of the file.
#[derive(Debug, Clone, PartialEq, Eq)]
enum Line {
    /// `key=text`.
    Pair { key: String, text: String },
    /// Any other line, as it is (blank, no `=`, `=` first).
    Other(String),
}

/// The options file's lines, in order.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct OptionsDoc {
    lines: Vec<Line>,
    /// The file ended with a line's end (each line written back ends with one; a last line without keeps none).
    last_open: bool,
}

impl OptionsDoc {
    /// A file's text split into its lines: `key=text`, the key before the first `=` and not empty, `\r` dropped from a
    /// line's end and kept nowhere else.
    #[must_use]
    pub fn parse(text: &str) -> Self {
        let mut lines = Vec::new();
        let last_open = !text.is_empty() && !text.ends_with('\n');
        for raw in text.split_inclusive('\n') {
            let line = raw.trim_end_matches('\n').trim_end_matches('\r');
            match line.split_once('=') {
                Some((key, text)) if !key.is_empty() => {
                    lines.push(Line::Pair { key: key.to_owned(), text: text.to_owned() });
                }
                _ => lines.push(Line::Other(line.to_owned())),
            }
        }
        Self { lines, last_open }
    }

    /// The file's text: each line and its end (`\n`), the last without one when the file read had none.
    #[must_use]
    pub fn render(&self) -> String {
        let mut out = String::new();
        for (i, l) in self.lines.iter().enumerate() {
            match l {
                Line::Pair { key, text } => {
                    out.push_str(key);
                    out.push('=');
                    out.push_str(text);
                }
                Line::Other(t) => out.push_str(t),
            }
            if !(self.last_open && i + 1 == self.lines.len()) {
                out.push('\n');
            }
        }
        out
    }

    /// The text of `key`'s first line, `None` when none.
    #[must_use]
    pub fn get(&self, key: &str) -> Option<&str> {
        self.lines.iter().find_map(|l| match l {
            Line::Pair { key: k, text } if k == key => Some(text.as_str()),
            _ => None,
        })
    }

    /// `key`'s line set in place, or a new line at the end. Of a key with more lines than one, its last: the one the
    /// next start reads ([`OptionsDoc::value_text`]), so the change is not lost to an old line read after it; the
    /// others are left as they are.
    pub fn set(&mut self, key: &str, text: &str) {
        for l in self.lines.iter_mut().rev() {
            if let Line::Pair { key: k, text: t } = l
                && k == key
            {
                text.clone_into(t);
                return;
            }
        }
        if self.last_open {
            // (the file's last line had no end: it gets one before the new line)
            self.last_open = false;
        }
        self.lines.push(Line::Pair { key: key.to_owned(), text: text.to_owned() });
    }

    /// Remove every line for `key`, including older lines shadowed by its last one.
    pub(crate) fn remove(&mut self, key: &str) -> bool {
        let before = self.lines.len();
        self.lines.retain(|line| !matches!(line, Line::Pair { key: name, .. } if name == key));
        self.lines.len() != before
    }

    /// The text the renderer's reader took for `key`: its last line's (each line read in turn set the row again).
    #[must_use]
    pub fn value_text(&self, key: &str) -> Option<&str> {
        self.lines.iter().rev().find_map(|l| match l {
            Line::Pair { key: k, text } if k == key => Some(text.as_str()),
            _ => None,
        })
    }

    /// Every key with a line, in the file's order, each once.
    #[must_use]
    pub fn keys(&self) -> Vec<&str> {
        let mut out: Vec<&str> = Vec::new();
        for l in &self.lines {
            if let Line::Pair { key, .. } = l
                && !out.contains(&key.as_str())
            {
                out.push(key);
            }
        }
        out
    }

    /// Whether the file has a setting's line: any `key=` but the builder's `compile_shaders=` and the launcher's
    /// `game_language=` (a folder whose file holds only them is a first start, as the renderer's `has_options` said;
    /// the launcher's Game language can write its line into a profile before the game ever started with it, #2794).
    #[must_use]
    pub fn has_options(&self) -> bool {
        self.lines
            .iter()
            .any(|l| matches!(l, Line::Pair { key, .. } if key != "compile_shaders" && key != GAME_LANGUAGE_LINE))
    }
}

/// C's `atoi`: leading blanks, a sign, then the digits up to the first other byte (none: 0), held to `i32` as the
/// renderer's `int` was (a longer number wraps in C; here it stops at the ends).
#[must_use]
pub fn atoi(text: &str) -> i64 {
    let t = text.trim_start_matches([' ', '\t', '\n', '\r', '\x0b', '\x0c']);
    let (neg, digits) = match t.as_bytes().first() {
        Some(b'-') => (true, &t[1..]),
        Some(b'+') => (false, &t[1..]),
        _ => (false, t),
    };
    let mut n: i64 = 0;
    for b in digits.bytes().take_while(u8::is_ascii_digit) {
        n = n.saturating_mul(10).saturating_add(i64::from(b - b'0'));
    }
    let n = if neg { -n } else { n };
    n.clamp(i64::from(i32::MIN), i64::from(i32::MAX))
}

/// A setting's value as the file holds it, by its codec.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Saved {
    /// A whole number, as the line holds it (a choice's `first` plus its index).
    Int(i64),
    /// A size, `WxH` (`0x0`: the game's own).
    Size(u32, u32),
    /// A choice of a device and the device it names: its line's number (`microphone=`, `gpu_device=`; 0 for those
    /// with none) and its id (`audio_output_device_id=`, `fullscreen_monitor_id=`, `microphone_device=`,
    /// `gpu_device_id=`), empty for none.
    Device(i64, String),
    /// A keybind (a menu shortcut): its key's code (0 none) and its controller chord's names (`binds::chord`, joined
    /// with `+` as [`binds::chord::normal`] orders them; empty: none). Its line is the key's name, then `+` and the chord
    /// when it has one (`compact_menu_key=RShift`, `menu_shortcut=Insert+home`, `fast_forward_trigger=+zl+zr`; empty:
    /// neither), its fields the key's code and the chord's inputs.
    Key(u16, String),
    /// The ReShade preset: its place in the list of presets installed (`api::reshade`; 0 Off, also one not installed)
    /// and its line's id.
    Preset(i64, String),
}

/// The game's languages in the Game language row's order after its Auto (`gpu/vk/vk_lang.cpp` `kGameLangs`,
/// `host/nn_applet.c` `languages`): the [`Codec::Language`] value `k` is the `k - 1`-th, 0 none chosen; after them
/// the game languages the mods add (`api::game_languages`).
pub const GAME_LANGUAGES: [&str; 16] = api::game_languages::STOCK;

/// The line the player's game language is kept in (#2794): `game_language=<code>` (`pt-BR`), the player's choice, which
/// the host reads at the start (`host/nn_applet.c`) and the launcher's Game language writes for the profile too.
pub const GAME_LANGUAGE_LINE: &str = "game_language";

/// A `game_language=` line's language as the [`Codec::Language`] value: its code's place in [`GAME_LANGUAGES`] plus
/// one, any case (`PT-br`), then the game languages the mods on add (17 the first), 0 for none or a code neither has.
#[must_use]
pub fn language_value(text: &str) -> i64 {
    api::game_languages::row_value(text)
}

/// The lines a device's codec keeps its id and its name in: (id's key, name's key or `None`).
#[must_use]
pub fn device_lines(codec: Codec) -> Option<(&'static str, Option<&'static str>)> {
    match codec {
        Codec::Device => Some(("audio_output_device_id", Some("audio_output_device_name"))),
        Codec::Monitor => Some(("fullscreen_monitor_id", Some("fullscreen_monitor_name"))),
        Codec::Mic => Some(("microphone_device", None)),
        Codec::Gpu => Some(("gpu_device_id", None)),
        _ => None,
    }
}

/// A whole number setting's range as the file holds it, `None` for no end (a choice that goes on with a list).
fn range(d: &SettingDecl) -> (Option<i64>, Option<i64>) {
    let first = d.native.first;
    match &d.kind {
        SettingKind::Toggle | SettingKind::Binding { .. } => (Some(0), Some(1)),
        SettingKind::Choice { choices, .. } => {
            let last = first.saturating_add(i64::try_from(choices.len()).unwrap_or(i64::MAX)).saturating_sub(1);
            (Some(first), if d.native.choices_from.is_some() { None } else { Some(last) })
        }
        SettingKind::Slider { lo, hi, .. } => (Some(*lo), Some(*hi)),
        _ => (None, None),
    }
}

/// The value a setting starts with, as the file holds it.
fn default_saved(d: &SettingDecl) -> Saved {
    if let api::settings::SettingValue::Keybind { key, pad } = &d.default {
        let pad = pad.as_deref().and_then(chord_text).unwrap_or_default();
        return Saved::Key(key.as_deref().and_then(key_names::vk).unwrap_or(0), pad);
    }
    let v = match d.default {
        api::settings::SettingValue::Bool(b) => i64::from(b),
        api::settings::SettingValue::Int(i) => d.native.saved(i),
        _ => 0,
    };
    match d.native.codec {
        Codec::Size => Saved::Size(0, 0),
        Codec::Preset => Saved::Preset(0, "off".to_owned()),
        Codec::Resolution => Saved::Int(i64::from(host_sys::scale_twelfth::TWELFTH_DYNAMIC)),
        Codec::Device | Codec::Monitor | Codec::Mic | Codec::Gpu => Saved::Device(v, String::new()),
        _ => Saved::Int(v),
    }
}

/// Translate legacy `.ini` `(dlss=0..10, resolution=0..9)` into canonical dense engines (`0..=7`) and monotonic
/// twelfths (`0` or `4..=12`) in place. Called strictly once on legacy `.ini` ingestion (`DocOptions::from_text`).
pub fn canonicalize_legacy_ini(doc: &mut OptionsDoc) {
    let raw_dlss = doc.value_text("dlss").map(atoi);
    let raw_res = doc.value_text("resolution").map(atoi);
    if let Some(d) = raw_dlss {
        let (engine, is_aa) = host_sys::upscaler_legacy_codec::decode_legacy_upscaler(d);
        doc.set("dlss", &(engine as u8).to_string());
        if is_aa {
            doc.set("resolution", &host_sys::scale_twelfth::MAX_TWELFTH.to_string());
            return;
        }
    }
    if let Some(r) = raw_res {
        let twelfth = host_sys::upscaler_legacy_codec::twelfth_from_legacy_resolution(r);
        doc.set("resolution", &twelfth.to_string());
    }
}

/// `WxH` read (`3840x2160`; anything else is the game's own, `0x0`).
#[must_use]
pub fn parse_size(text: &str) -> (u32, u32) {
    let t = text.trim();
    let Some((w, h)) = t.split_once(['x', 'X']) else { return (0, 0) };
    match (w.trim().parse::<u32>(), h.trim().parse::<u32>()) {
        (Ok(w), Ok(h)) if w > 0 && h > 0 => (w, h),
        _ => (0, 0),
    }
}

/// A slider that was a choice (`legacyChoice`): its old line's option, as the number it meant, put under the slider's own
/// line before anything reads the file, and the old line taken out, so the value is the same for the menu, the host's
/// snapshot and the file written next. A file that has the slider's own line keeps it; an old option the choice had
/// none of (an index past its list) is left out, the default.
pub fn migrate_legacy_pairs(pairs: &mut BTreeMap<String, String>, decls: &[SettingDecl]) {
    for d in decls {
        let Some((old, was)) = d.native.legacy_choice.as_ref() else { continue };
        let Some(text) = pairs.remove(old.as_str()) else { continue };
        if pairs.contains_key(d.key.as_ref()) {
            continue;
        }
        if let Some(&(_, value)) = usize::try_from(atoi(&text)).ok().and_then(|i| was.get(i)) {
            pairs.insert(d.key.to_string(), value.to_string());
        }
    }
}

/// [`migrate_legacy_pairs`] over a document's lines.
pub fn migrate_legacy_choices(doc: &mut OptionsDoc, decls: &[SettingDecl]) -> bool {
    let mut moved = false;
    for d in decls {
        let Some((old, was)) = d.native.legacy_choice.as_ref() else { continue };
        let Some(text) = doc.value_text(old).map(str::to_owned) else { continue };
        doc.remove(old);
        moved = true;
        if doc.value_text(d.key.as_ref()).is_some() {
            continue;
        }
        let at = usize::try_from(atoi(&text)).ok();
        if let Some(&(_, value)) = at.and_then(|i| was.get(i)) {
            doc.set(d.key.as_ref(), &value.to_string());
        }
    }
    moved
}

/// The area mods' settings that the options file keeps, as the file holds them now: each read by its codec, a
/// missing line its default.
#[must_use]
pub fn read_values(doc: &OptionsDoc, decls: &[SettingDecl]) -> BTreeMap<String, Saved> {
    let mut out = BTreeMap::new();
    for d in decls {
        // (a text's line is kept as it is: no number of it)
        if d.store != Store::Options
            || matches!(d.native.codec, Codec::View | Codec::OutputText)
            || matches!(d.kind, SettingKind::Text { .. })
        {
            continue;
        }
        let line = line_key(d);
        let (key, line) = (d.key.as_ref(), line.as_ref());
        let mut v = default_saved(d);
        match (&mut v, d.native.codec) {
            (Saved::Size(w, h), _) => {
                if let Some(t) = doc.value_text(key) {
                    (*w, *h) = parse_size(t);
                }
            }
            (Saved::Device(n, id), codec) => {
                if codec.has_line()
                    && let Some(t) = doc.value_text(key)
                {
                    *n = held(d, atoi(t));
                }
                if let Some((id_key, _)) = device_lines(codec)
                    && let Some(t) = doc.value_text(id_key)
                {
                    t.trim_end().clone_into(id);
                }
            }
            (Saved::Preset(n, id), _) => {
                if let Some(t) = doc.value_text(line) {
                    *id = api::reshade::canonical(t);
                    *n = api::reshade::installed().value_of(id).unwrap_or(0);
                }
            }
            (Saved::Int(n), Codec::Language) => {
                *n = doc.value_text(GAME_LANGUAGE_LINE).map_or(0, language_value);
            }
            // (the Menu theme: a built-in one's number or a mod's key; a theme not there reads as Modern dark)
            (Saved::Int(n), Codec::Theme) => {
                if let Some(t) = doc.value_text(line) {
                    *n = api::themes::value_of(t);
                }
            }
            (Saved::Int(n), Codec::Resolution) => {
                if let Some(t) = doc.value_text(line) {
                    let v = atoi(t);
                    *n = if host_sys::scale_twelfth::is_valid_twelfth(v) { v } else { 0 };
                }
            }
            (Saved::Int(n), _) => {
                if let Some(t) = doc.value_text(line) {
                    *n = held(d, atoi(t));
                }
            }
            (Saved::Key(vk, pad), _) => {
                if let Some(t) = doc.value_text(line) {
                    (*vk, *pad) = keybind_of(t);
                }
            }
        }
        out.insert(key.to_owned(), v);
    }
    out
}

/// The line a setting's value is kept in: its key, or a binding's `toggle_<name>`.
fn line_key(d: &SettingDecl) -> std::borrow::Cow<'_, str> {
    d.native.codec.binding_line(&d.key).map_or(std::borrow::Cow::Borrowed(d.key.as_ref()), std::borrow::Cow::Owned)
}

/// A number held to the setting's range, as the renderer's reader held it.
fn held(d: &SettingDecl, n: i64) -> i64 {
    // (a slider's preset is held whole though it lies off the slider's range: Dynamic res. target's Auto, 0)
    if d.native.presets.iter().any(|p| p.value == n) {
        return n;
    }
    let (lo, hi) = range(d);
    let n = lo.map_or(n, |lo| n.max(lo));
    hi.map_or(n, |hi| n.min(hi))
}

/// The values written into the document: each setting's line (and a device's id line) set to its value, in place.
/// A value the file holds already leaves its line as it is, and a default with no line makes none, so a file read
/// and written back unchanged is the same bytes.
pub fn write_values(doc: &mut OptionsDoc, decls: &[SettingDecl], values: &BTreeMap<String, Saved>) {
    for d in decls {
        let Some(v) = values.get(d.key.as_ref()) else { continue };
        let line = line_key(d);
        let key = line.as_ref();
        if doc.value_text(key).is_none() && *v == default_saved(d) {
            continue;
        }
        let line = match v {
            // (the game's language by its code; none chosen, 0, leaves a line there as it is)
            Saved::Int(n) if d.native.codec == Codec::Language => api::game_languages::row_code(*n),
            // (a mod's theme that is not there reads as 0: its line stays, for when it is back)
            Saved::Int(0) if d.native.codec == Codec::Theme => {
                let gone = |t: &str| api::themes::is_key(t) && api::themes::value_of(t) == 0;
                (!doc.value_text(key).is_some_and(gone)).then(|| "0".to_owned())
            }
            Saved::Int(n) if d.native.codec == Codec::Theme => api::themes::line_of(*n),
            Saved::Int(n) => Some(n.to_string()),
            Saved::Size(w, h) => Some(format!("{w}x{h}")),
            Saved::Device(n, _) => d.native.codec.has_line().then(|| n.to_string()),
            // (a line that reads as the same keybind is kept as it is: `RShift+L` is not written again as `RShift+l`)
            Saved::Key(vk, pad) => {
                let same = doc.value_text(key).is_some_and(|t| keybind_of(t) == (*vk, pad.clone()));
                (!same).then(|| keybind_line(*vk, pad))
            }
            // (the id, never the place: a preset not installed now keeps its line)
            Saved::Preset(_, id) => Some(id.clone()),
        };
        if let Some(line) = line
            && doc.value_text(key) != Some(line.as_str())
        {
            doc.set(key, &line);
        }
        if let (Saved::Device(_, id), Some((id_key, _))) = (v, device_lines(d.native.codec))
            && !id.is_empty()
            && doc.value_text(id_key) != Some(id.as_str())
        {
            doc.set(id_key, id);
        }
    }
}

/// What the renderer's `settings_init` changed in a file an older Longshot wrote (`options_version` below
/// [`OPTIONS_VERSION`]), on the values read from it. `aspect`: the shape the host started the game at (its
/// `aspect_ratio`), for version 6's move; `None` with `HOS_ASPECT` set or no host.
pub fn migrate(doc: &OptionsDoc, values: &mut BTreeMap<String, Saved>, aspect: Option<f32>) {
    let version = doc.value_text("options_version").map(atoi);
    let has = |k: &str| doc.value_text(k).is_some();
    let int = |values: &BTreeMap<String, Saved>, k: &str| match values.get(k) {
        Some(Saved::Int(n)) => Some(*n),
        _ => None,
    };
    let mut set = |values: &mut BTreeMap<String, Saved>, k: &str, n: i64| {
        if let Some(Saved::Int(v)) = values.get_mut(k) {
            *v = n;
        }
    };
    // (the Resolution row from the old Dynamic resolution toggle's line)
    if !has("resolution")
        && let Some(t) = doc.value_text("dynamic_resolution")
    {
        set(values, "resolution", if atoi(t) != 0 { 0 } else { 12 });
    }
    // (Menu size's old 0, Auto: Medium)
    if doc.value_text("menu_size").is_some_and(|t| atoi(t) == 0) {
        set(values, "menu_size", 2);
    }
    // (Rumble strength's Off from before the Vibration row: Vibration Off, at the strength it had by default. The file's
    // own number: the value read is held to the row's 25 already)
    if !has("vibration") && doc.value_text("rumble_strength").is_some_and(|t| atoi(t) <= 0) {
        set(values, "vibration", 2);
        set(values, "rumble_strength", 100);
    }
    // (a hand-edited Rumble strength onto the arrows' steps of 25: the nearest, as rumble_step did)
    if let Some(r) = int(values, "rumble_strength") {
        set(values, "rumble_strength", ((r + 12).div_euclid(25) * 25).clamp(25, 200));
    }
    // (9: Frame generation Off, Auto or Fixed, the Fixed multiplier its own line: 2x to 8x were Frame generation's 2 to 8)
    if version.is_none_or(|v| v < 9)
        && let Some(fg) = doc.value_text("frame_generation").map(atoi).filter(|f| *f >= 2)
    {
        values.insert("frame_generation_multiplier".to_owned(), Saved::Int(fg.clamp(2, 8)));
        set(values, "frame_generation", 2);
    }
    // (a file from before memory_budget: the mip trimming of its preset, Minimum to Ultra; Auto's is its tier's, the
    // game's once the card is known)
    if !has("memory_budget")
        && let Some(p) = int(values, "quality_preset").filter(|p| (1..=5).contains(p))
    {
        set(values, "memory_budget", p);
    }
    // (7: Sprint's Toggle on by default; a file from before wrote toggle_sprint=0, the held default then)
    if doc.has_options() && version.is_none_or(|v| v < 7) && doc.value_text("toggle_sprint") != Some("1") {
        values.insert("bind_sprint".to_owned(), Saved::Int(1));
    }
    // (the NFC tag row: the renderer's menu saved the folder's first tag as 0; the row lists None first since the settings
    // went into settings.toml, which no file read here is)
    if has("nfc_tag")
        && let Some(n) = int(values, "nfc_tag")
    {
        set(values, "nfc_tag", n + 1);
    }
    // (9: the Compact menu key is a key's name, no longer a choice's number)
    if version.is_none_or(|v| v < 9)
        && let Some(vk) = doc.value_text("compact_menu_key").and_then(old_compact_menu_key).and_then(key_names::vk)
    {
        values.insert("compact_menu_key".to_owned(), Saved::Key(vk, String::new()));
    }
    let Some(version) = version else {
        // (no options_version at all: a file from before version 2, whose Game speed was the old default)
        if doc.has_options() {
            set(values, "game_speed", 1);
            move_old(values, 0, aspect, &mut set);
        }
        return;
    };
    move_old(values, version, aspect, &mut set);
}

/// The key an older file's `compact_menu_key` chose, by its name. Before 4.0 the row was a choice, 0 Right Shift and 1
/// Right Ctrl; read as a key's name, as the line is now, they are the digit keys (#3747). The number is read as the
/// choice was: [`atoi`], held to the two. A line that starts with none is no old choice.
#[must_use]
pub fn old_compact_menu_key(text: &str) -> Option<&'static str> {
    let t = text.trim_start();
    t.starts_with(|c: char| c.is_ascii_digit() || c == '-' || c == '+')
        .then(|| if atoi(t) <= 0 { "RShift" } else { "RCtrl" })
}

/// A keybind's line read: its key's code (a name that is none: no key; the wheel's, which an engine's key read held
/// never is, none too) and its chord's names (one that is no chord: none). The chord follows the `+` that ends the
/// key's name (`Insert+home`, `+zl`, `F3`, `Num++l`: `key_names::split_keybind`).
#[must_use]
pub fn keybind_of(text: &str) -> (u16, String) {
    let (k, p) = key_names::split_keybind(text);
    let vk = key_names::vk(k.trim()).filter(|&v| !key_names::press_only(v)).unwrap_or(0);
    (vk, p.and_then(chord_text).unwrap_or_default())
}

/// A keybind's line: its key's name, then `+` and its chord when it has one; empty for neither.
#[must_use]
pub fn keybind_line(vk: u16, pad: &str) -> String {
    let key = key_names::name(vk).unwrap_or_default();
    if pad.is_empty() { key } else { format!("{key}+{pad}") }
}

/// A chord's names as a keybind keeps them (`binds::chord::normal`, joined with `+`), `None` for one that is no chord.
fn chord_text(text: &str) -> Option<String> {
    binds::chord::normal(text).map(|names| names.join("+"))
}

/// The menu shortcuts' old choices (before `OPTIONS_VERSION` 10, Longshot 4.x), each row's options in order: the Menu
/// shortcut, the Controller menu button (retired: its button is the Open menu keybind's chord now), the Command palette
/// key and the Fast-forward trigger. Each is a keybind now (`menu_shortcut`, `command_palette_key`,
/// `fast_forward_trigger`), and the Menu shortcut's Esc is a toggle of its own, `menu_esc`.
pub const OLD_SHORTCUTS: [(&str, &[&str]); 4] = [
    ("menu_shortcut", &["Insert or F1", "F1 only", "Insert, F1 or Esc"]),
    ("controller_menu_button", &["None", "Home", "Back left (GL)", "Back right (GR)", "Touchpad"]),
    ("command_palette_key", &["None", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9"]),
    ("fast_forward_trigger", &["Off", "ZL", "ZR", "ZL + ZR", "F3"]),
];

/// What an older file's menu shortcuts chose, each row's option by its place in [`OLD_SHORTCUTS`] (`None`: the file had
/// no line for it).
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct OldShortcuts {
    /// The Menu shortcut: 0 Insert or F1, 1 F1 only, 2 Insert, F1 or Esc.
    pub menu: Option<usize>,
    /// The Controller menu button: 0 None, 1 Home, 2 GL, 3 GR, 4 the touchpad.
    pub button: Option<usize>,
    /// The Command palette key: 0 None, 1 to 8 F2 to F9.
    pub palette: Option<usize>,
    /// The Fast-forward trigger: 0 Off, 1 ZL, 2 ZR, 3 ZL + ZR, 4 F3.
    pub fast_forward: Option<usize>,
}

impl OldShortcuts {
    fn slot(&mut self, key: &str) -> Option<(&mut Option<usize>, usize)> {
        let n = OLD_SHORTCUTS.iter().find(|(k, _)| *k == key)?.1.len();
        let slot = match key {
            "menu_shortcut" => &mut self.menu,
            "controller_menu_button" => &mut self.button,
            "command_palette_key" => &mut self.palette,
            _ => &mut self.fast_forward,
        };
        Some((slot, n))
    }

    /// An older options file's lines (`version`: its `options_version`, below 10 or none), each a choice's number held
    /// to its options as the row read it (a Menu shortcut of 0 from before version 5 is Esc too, as that version moved
    /// it). A file of version 10 or later has none.
    #[must_use]
    pub fn of_lines(doc: &OptionsDoc, version: Option<i64>) -> Self {
        let mut old = Self::default();
        if version.is_some_and(|v| v >= 10) {
            return old;
        }
        for (key, _) in OLD_SHORTCUTS {
            if let Some(t) = doc.value_text(key) {
                old.take(key, Some(atoi(t)), None);
            }
        }
        if version.is_none_or(|v| v < 5) && old.menu == Some(0) {
            old.menu = Some(2);
        }
        old
    }

    /// One value of the profile's file (`settings.toml`) for `key`: an old choice when it is a number (`number`), or
    /// one of the row's options by its name, as the file wrote it (`name`; any case), but for a name that is its
    /// keybind's line already (`F4`, `F3`: read as it is). True: taken, the line is not a keybind's own. The Controller
    /// menu button's line is always taken (a name it had none of: its default, Home).
    pub fn take(&mut self, key: &str, number: Option<i64>, name: Option<&str>) -> bool {
        let options = OLD_SHORTCUTS.iter().find(|(k, _)| *k == key).map(|(_, o)| *o);
        let button = key == "controller_menu_button";
        let Some((_, n)) = self.slot(key) else { return false };
        let last = i64::try_from(n - 1).unwrap_or(0);
        let at = match (number, name) {
            (Some(v), _) => usize::try_from(v.clamp(0, last)).ok(),
            (None, Some(t)) => options.and_then(|o| o.iter().position(|x| x.eq_ignore_ascii_case(t.trim()))),
            (None, None) => None,
        };
        if let (None, Some(t), Some(i)) = (number, name, at)
            && Self::line_of(key, i).is_some_and(|l| l == t.trim())
        {
            return false;
        }
        let Some((slot, _)) = self.slot(key) else { return false };
        match at {
            Some(i) => *slot = Some(i),
            None if button => *slot = Some(1),
            None => return false,
        }
        true
    }

    /// The keybinds' lines the choices were, written into `doc` (and `menu_esc`'s from the Menu shortcut), and the
    /// retired Controller menu button's line taken out: true when one changed. Insert (or none for F1 only) and the
    /// controller's button, Home where the file had none; F2 to F9 for the palette; ZL, ZR, both or F3.
    pub fn apply(&self, doc: &mut OptionsDoc) -> bool {
        let mut moved = doc.remove("controller_menu_button");
        if self.menu.is_some() || self.button.is_some() {
            let menu = self.menu.unwrap_or(2);
            let pad = ["", "home", "gl", "gr", "touchpad"][self.button.unwrap_or(1).min(4)];
            doc.set("menu_shortcut", &keybind_line(if menu == 1 { 0 } else { vk::INSERT }, pad));
            if self.menu.is_some() {
                doc.set("menu_esc", if menu == 2 { "1" } else { "0" });
            }
            moved = true;
        }
        for (key, choice) in [("command_palette_key", self.palette), ("fast_forward_trigger", self.fast_forward)] {
            if let Some(line) = choice.and_then(|i| Self::line_of(key, i)) {
                doc.set(key, &line);
                moved = true;
            }
        }
        moved
    }

    /// The keybind's line the old choice `i` of the Command palette key or the Fast-forward trigger was (`None` for
    /// another row): F2 to F9; ZL, ZR, both or F3; empty for None and Off.
    fn line_of(key: &str, i: usize) -> Option<String> {
        Some(match (key, i) {
            ("command_palette_key", 1..=8) => keybind_line(vk::F1 + u16::try_from(i).unwrap_or(0), ""),
            ("fast_forward_trigger", 1) => keybind_line(0, "zl"),
            ("fast_forward_trigger", 2) => keybind_line(0, "zr"),
            ("fast_forward_trigger", 3) => keybind_line(0, "zl+zr"),
            ("fast_forward_trigger", 4) => keybind_line(vk::F1 + 2, ""),
            ("command_palette_key" | "fast_forward_trigger", _) => String::new(),
            _ => return None,
        })
    }
}

/// Windows' virtual-key codes the old shortcuts named.
mod vk {
    /// Insert.
    pub const INSERT: u16 = 0x2D;
    /// F1 (F2 to F9 follow it).
    pub const F1: u16 = 0x70;
}

/// The moves of an older file's controls' lines (`options_version` below 3 and 8), in the
/// document, before the bindings table reads them. Before 3 the mouse's buttons were no bindings, and `key_y` and
/// `key_zl` written without them pressed Y and ZL by themselves: each goes into its control's empty second slot when no
/// other control has it. Before 8 Plus was Tab and Enter, and Enter is what controller software sends for a pad's A
/// (#1992): that old default pair is Tab alone. A pair the player chose is kept.
pub fn migrate_controls(doc: &mut OptionsDoc) {
    const VK_LBUTTON: i64 = 1;
    const VK_RBUTTON: i64 = 2;
    const VK_TAB: i64 = 9;
    const VK_RETURN: i64 = 13;
    let version = doc.value_text("options_version").map_or(0, atoi);
    let keys = |doc: &OptionsDoc, k: &str| {
        doc.value_text(k).map(|t| {
            let mut it = t.split(',');
            (it.next().map_or(0, atoi), it.next().map_or(0, atoi))
        })
    };
    let names: Vec<String> = doc.keys().into_iter().filter(|k| k.starts_with("key_")).map(str::to_owned).collect();
    if version < 3 && !names.is_empty() {
        for (control, code) in [("key_y", VK_LBUTTON), ("key_zl", VK_RBUTTON)] {
            // (a control with no line has its default: Y's left button, ZL's right one, so it is taken)
            let Some((first, second)) = keys(doc, control) else { continue };
            let taken = names.iter().any(|n| keys(doc, n).is_some_and(|(a, b)| a == code || b == code));
            if !taken && second == 0 {
                doc.set(control, &format!("{first},{code}"));
            }
        }
    }
    if version < 8 && keys(doc, "key_plus") == Some((VK_TAB, VK_RETURN)) {
        doc.set("key_plus", &format!("{VK_TAB},0"));
    }
}

/// Versions 4 to 6's moves.
fn move_old(
    values: &mut BTreeMap<String, Saved>,
    version: i64,
    aspect: Option<f32>,
    set: &mut impl FnMut(&mut BTreeMap<String, Saved>, &str, i64),
) {
    if version < 4 {
        set(values, "descriptor_reuse", 1);
    }
    if version < 6
        && matches!(values.get("ultrawide"), Some(Saved::Int(0)))
        && aspect.is_some_and(|a| a > 1.0 && a < 16.0 / 9.0 * 0.99)
    {
        set(values, "ultrawide", 1);
    }
}

/// The snapshot of the values: each natively read setting's field (`host_sys::settings_abi`), as the file holds it. A
/// keybind's chord is the controller's own inputs, its `a`, `b`, `x` and `y` where the game's faces are (`faces`, the
/// bindings' now: `binds::Table::faces`).
#[must_use]
pub fn snapshot(values: &BTreeMap<String, Saved>, generation: u64, faces: binds::chord::Faces) -> LsSettings {
    /// A shortcut's chord as the snapshot's one mask of inputs held together: its own, and of a face the game has on
    /// two inputs, the first by position (the host reads a plain mask; a face's other input is a mod action's only).
    fn shortcut_mask(c: &binds::chord::Chord) -> u32 {
        c.any.iter().filter(|&&m| m != 0).fold(c.all, |all, m| all | m.isolate_lowest_one())
    }
    let mut s = LsSettings::new(generation);
    for (key, v) in values {
        match v {
            Saved::Int(n) => {
                s.set_int(key, i32::try_from(*n).unwrap_or(0));
            }
            Saved::Size(w, h) => {
                s.set_size(key, i32::try_from(*w).unwrap_or(0), i32::try_from(*h).unwrap_or(0));
            }
            Saved::Preset(n, _) => {
                s.set_int(key, i32::try_from(*n).unwrap_or(0));
            }
            Saved::Device(n, id) => {
                s.set_int(key, i32::try_from(*n).unwrap_or(0));
                s.set_id(key, id);
            }
            Saved::Key(vk, pad) => {
                s.set_int(key, i32::from(*vk));
                s.set_pad(key, binds::chord::parse(pad, faces).map_or(0, |c| shortcut_mask(&c)));
            }
        }
    }
    s
}

/// The settings the game owns for the renderer and the host, from the registry: every one of the area mods', and every
/// other built-in native mod's that a native side reads (`"abi"`, a field of the snapshot: `system/hdr`'s HDR values).
#[must_use]
pub fn area_decls() -> Vec<SettingDecl> {
    crate::registry::NATIVE_MODS
        .iter()
        .flat_map(|m| {
            let area = api::settings::AREA_MODS.contains(&&*m.manifest().id);
            m.manifest().settings.iter().filter(move |d| area || !d.native.abi.is_empty()).cloned()
        })
        .collect()
}

/// The owner of each of [`area_decls`]' settings that is not an area mod's, by key: an optional mod, whose settings
/// read their declared defaults in the snapshot while it is switched off.
#[must_use]
pub fn optional_owners() -> BTreeMap<String, String> {
    crate::registry::NATIVE_MODS
        .iter()
        .filter(|m| !api::settings::AREA_MODS.contains(&&*m.manifest().id))
        .flat_map(|m| {
            let id = m.manifest().id.to_string();
            m.manifest()
                .settings
                .iter()
                .filter(|d| !d.native.abi.is_empty())
                .map(move |d| (d.key.to_string(), id.clone()))
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A device's id reaches the host whole (a monitor's key can take 511 bytes), or not at all: never cut into an id
    /// the host cannot find again, which would lose the player's choice at the next start.
    #[test]
    fn device_ids_whole_or_left_empty() {
        let id_of = |field: &[u8]| std::ffi::CStr::from_bytes_until_nul(field).unwrap().to_str().unwrap().to_owned();
        let long = format!("\\\\?\\DISPLAY#{}", "é".repeat(150));
        assert!(long.len() > 127 && long.len() < host_sys::settings_abi::ID_BYTES);
        let too_long = "x".repeat(host_sys::settings_abi::ID_BYTES);
        let values = BTreeMap::from([
            ("fullscreen_monitor".to_owned(), Saved::Device(2, long.clone())),
            ("output_device".to_owned(), Saved::Device(1, too_long)),
        ]);
        let s = snapshot(&values, 1, binds::chord::NINTENDO_FACES);
        assert_eq!(id_of(&s.fullscreen_monitor_id), long);
        assert_eq!(id_of(&s.output_device_id), "");
    }

    /// A player's file of every FROZEN key the area mods keep (odd ones included), and lines the game does not know.
    const FILE: &str = "fps_counter=2\r\nautosave:=0\namd_anti-lag_2=1\nwrite-backs_line=0\noutput_res=3840x2160\n\
        # a comment\npad_a=1,2\nkey_a=65,0\ntoggle_a=0\nmemory_budget=3\noptions_version=8\nfrom_a_mod=hello\n\
        microphone=2\nmicrophone_device=USB Mic\ngpu_device=1\ngpu_device_id=10de:2204\nmenu_size=3\n\
        frame_rate_cap=-1\n\nlast_line_without_end=1";

    #[test]
    fn a_file_read_and_written_back_is_the_same_bytes() {
        let doc = OptionsDoc::parse(FILE);
        let mut out = doc.clone();
        let decls = area_decls();
        let values = read_values(&doc, &decls);
        write_values(&mut out, &decls, &values);
        assert_eq!(out.render(), FILE.replace('\r', ""), "only the \\r of a line's end is dropped");
        assert_eq!(OptionsDoc::parse("a=1\n").render(), "a=1\n");
        assert_eq!(OptionsDoc::parse("").render(), "");
    }

    #[test]
    fn values_are_read_by_their_codecs_and_held_to_their_ranges() {
        let doc = OptionsDoc::parse(FILE);
        let v = read_values(&doc, &area_decls());
        assert!(!v.contains_key("fps_counter"), "a script system mod's line (system/fps-counter's): kept as it is");
        assert_eq!(v["autosave:"], Saved::Int(0));
        assert_eq!(v["amd_anti-lag_2"], Saved::Int(1));
        assert_eq!(v["output_res"], Saved::Size(3840, 2160));
        assert_eq!(v["microphone"], Saved::Device(2, "USB Mic".into()));
        assert_eq!(v["gpu_device"], Saved::Device(1, "10de:2204".into()));
        assert_eq!(v["menu_size"], Saved::Int(3), "its first is 1: 1 to 3 as the file holds it");
        assert_eq!(v["frame_rate_cap"], Saved::Int(-1), "30, after 45's -2, its first");
        assert_eq!(v["vsync"], Saved::Int(0), "no line: its default");
        assert_eq!(v["menu_shortcut"], Saved::Key(0x2D, "home".into()), "its default, Insert and Home");
        assert_eq!(v["menu_esc"], Saved::Int(1), "its default: Esc opens the menu too");
        assert!(!v.contains_key("dynamic_resolution"), "views");
        assert_eq!(v["game_language"], Saved::Int(0), "no line: none chosen, the build's language");
        let held = read_values(&OptionsDoc::parse("menu_size=9\nvsync=-4\nsharpness=1000\n"), &area_decls());
        assert_eq!(
            (&held["menu_size"], &held["vsync"], &held["sharpness"]),
            (&Saved::Int(3), &Saved::Int(0), &Saved::Int(100))
        );
    }

    #[test]
    fn the_game_language_is_read_and_written_by_its_code() {
        // (#2794: game_language=<code>, the host's at the next start: the value its place in the game's languages plus one)
        let decls = area_decls();
        let v = read_values(&OptionsDoc::parse("game_language=PT-br\n"), &decls);
        assert_eq!(v["game_language"], Saved::Int(9), "pt-BR, any case");
        assert_eq!(read_values(&OptionsDoc::parse("game_language=xx\n"), &decls)["game_language"], Saved::Int(0));
        let mut doc = OptionsDoc::parse("vsync=1\n");
        let mut values = read_values(&doc, &decls);
        values.insert("game_language".into(), Saved::Int(13));
        write_values(&mut doc, &decls, &values);
        assert_eq!(doc.value_text("game_language"), Some("ja"));
        values.insert("game_language".into(), Saved::Int(0));
        write_values(&mut doc, &decls, &values);
        assert_eq!(doc.value_text("game_language"), Some("ja"), "none chosen leaves the line as it is");
    }

    #[test]
    fn atoi_reads_as_c_does() {
        assert_eq!((atoi("12"), atoi(" -3x"), atoi("+7"), atoi("abc"), atoi("")), (12, -3, 7, 0, 0));
        assert_eq!(atoi("99999999999"), i64::from(i32::MAX));
        assert_eq!(parse_size("2560x1440"), (2560, 1440));
        assert_eq!(parse_size("junk"), (0, 0));
    }

    #[test]
    fn a_value_changed_moves_its_own_line_and_a_new_one_goes_last() {
        let decls = area_decls();
        let mut doc = OptionsDoc::parse("vsync=0\npad_a=1\n");
        let mut v = read_values(&doc, &decls);
        v.insert("vsync".into(), Saved::Int(2));
        v.insert("gpu_device".into(), Saved::Device(2, "1002:73bf".into()));
        write_values(&mut doc, &decls, &v);
        let text = doc.render();
        assert!(text.starts_with("vsync=2\npad_a=1\n"), "{text}");
        assert!(text.contains("gpu_device=2\n") && text.contains("gpu_device_id=1002:73bf\n"), "{text}");
    }

    #[test]
    fn an_older_files_16_9_moves_on_a_screen_narrower_than_16_9_alone() {
        let ultrawide = |text: &str, aspect: Option<f32>| {
            let doc = OptionsDoc::parse(text);
            let mut v = read_values(&doc, &area_decls());
            migrate(&doc, &mut v, aspect);
            v["ultrawide"].clone()
        };
        let (old, wide, kept) = ("options_version=5\nultrawide=0\n", Saved::Int(1), Saved::Int(0));
        assert_eq!(ultrawide(old, Some(1.6)), wide, "16:10, the Steam Deck");
        assert_eq!(ultrawide(old, Some(4.0 / 3.0)), wide, "4:3");
        assert_eq!(ultrawide(old, Some(16.0 / 9.0)), kept, "16:9: nothing to move");
        assert_eq!(ultrawide(old, Some(1366.0 / 768.0)), kept, "16:9 within 1%");
        assert_eq!(ultrawide(old, Some(2.39)), kept, "an ultrawide keeps its 16:9");
        assert_eq!(ultrawide(old, Some(0.56)), kept, "taller than wide");
        assert_eq!(ultrawide(old, None), kept, "HOS_ASPECT, or no host: the switch's shape, not the move's");
        assert_eq!(ultrawide("ultrawide=0\n", Some(1.6)), wide, "no options_version: older still");
        assert_eq!(ultrawide("options_version=6\nultrawide=0\n", Some(1.6)), kept, "from 6 on: chosen");
        assert_eq!(ultrawide("options_version=5\nultrawide=1\n", Some(2.39)), wide, "the monitor's shape saved: kept");
    }

    #[test]
    fn migrate_controls_moves_an_older_files_controls() {
        let moved = |text: &str| {
            let mut doc = OptionsDoc::parse(text);
            migrate_controls(&mut doc);
            doc.render()
        };
        // (before version 3: Y and ZL get the mouse's buttons when no control has them and their second is free)
        assert_eq!(moved("key_y=89,0\nkey_zl=81,0\n"), "key_y=89,1\nkey_zl=81,2\n");
        assert_eq!(moved("key_y=89,0\nkey_a=1,0\n"), "key_y=89,0\nkey_a=1,0\n", "the left button taken: Y kept");
        assert_eq!(moved("options_version=3\nkey_y=89,0\n"), "options_version=3\nkey_y=89,0\n", "from 3 on: chosen");
        // (before version 8: Plus's Tab and Enter, Steam Input's Desktop layout's A, becomes Tab alone, #1992)
        assert_eq!(moved("options_version=7\nkey_plus=9,13\n"), "options_version=7\nkey_plus=9,0\n");
        assert_eq!(moved("options_version=8\nkey_plus=9,13\n"), "options_version=8\nkey_plus=9,13\n", "chosen");
        assert_eq!(moved("options_version=7\nkey_plus=13,0\n"), "options_version=7\nkey_plus=13,0\n", "Enter alone");
    }

    #[test]
    fn a_change_to_a_key_of_two_lines_is_the_one_read_at_the_next_start() {
        let decls = area_decls();
        let mut doc = OptionsDoc::parse("menu_size=1\nvsync=0\nmenu_size=2\n");
        let mut v = read_values(&doc, &decls);
        assert_eq!(v["menu_size"], Saved::Int(2), "the last line, as the renderer's reader read it");
        v.insert("menu_size".into(), Saved::Int(3));
        write_values(&mut doc, &decls, &v);
        assert_eq!(doc.render(), "menu_size=1\nvsync=0\nmenu_size=3\n", "the line read, not the old one");
        assert_eq!(read_values(&doc, &decls)["menu_size"], Saved::Int(3), "the next start reads the change");
        let mut one = OptionsDoc::parse("a=1\n");
        one.set("a", "2");
        one.set("b", "3");
        assert_eq!(one.render(), "a=2\nb=3\n");
    }

    #[test]
    fn an_older_files_values_move_as_the_renderer_moved_them() {
        let mut doc = OptionsDoc::parse(
            "options_version=3\nmenu_shortcut=0\nultrawide=0\ndescriptor_reuse=0\nrumble_strength=60\n",
        );
        OldShortcuts::of_lines(&doc.clone(), Some(3)).apply(&mut doc);
        let mut v = read_values(&doc, &area_decls());
        migrate(&doc, &mut v, Some(1.5));
        assert_eq!(v["descriptor_reuse"], Saved::Int(1), "4: on by default");
        assert_eq!(v["menu_esc"], Saved::Int(1), "5: Esc too");
        assert_eq!(v["ultrawide"], Saved::Int(1), "6: a screen narrower than 16:9");
        assert_eq!(v["rumble_strength"], Saved::Int(50), "the arrows' steps");
        let none = OptionsDoc::parse("game_speed=0\n");
        let mut v = read_values(&none, &area_decls());
        migrate(&none, &mut v, None);
        assert_eq!(v["game_speed"], Saved::Int(1), "before version 2: Real time");
        let mut now = OptionsDoc::parse("options_version=8\nmenu_shortcut=0\ngame_speed=0\n");
        OldShortcuts::of_lines(&now.clone(), Some(8)).apply(&mut now);
        let mut v = read_values(&now, &area_decls());
        migrate(&now, &mut v, Some(1.5));
        assert_eq!((&v["menu_esc"], &v["game_speed"]), (&Saved::Int(0), &Saved::Int(0)), "chosen: kept");
    }

    #[test]
    fn an_older_files_nfc_tag_keeps_its_tag_past_the_rows_none() {
        // (the old menu's 0 was the folder's first tag; the row lists None first now)
        let doc = OptionsDoc::parse("options_version=9\nnfc_tag=1\n");
        let mut v = read_values(&doc, &area_decls());
        migrate(&doc, &mut v, None);
        assert_eq!(v["nfc_tag"], Saved::Int(2), "the second tag, the row's third entry");
        let doc = OptionsDoc::parse("options_version=9\nvsync=0\n");
        let mut v = read_values(&doc, &area_decls());
        migrate(&doc, &mut v, None);
        assert_eq!(v["nfc_tag"], Saved::Int(0), "none saved: None");
    }

    #[test]
    fn an_older_files_fixed_frame_generation_is_fixed_at_its_multiplier() {
        let moved = |text: &str| {
            let doc = OptionsDoc::parse(text);
            let mut v = read_values(&doc, &area_decls());
            migrate(&doc, &mut v, None);
            (v["frame_generation"].clone(), v["frame_generation_multiplier"].clone())
        };
        assert_eq!(moved("options_version=8\nframe_generation=5\n"), (Saved::Int(2), Saved::Int(5)), "5x: Fixed at 5x");
        assert_eq!(moved("options_version=8\nframe_generation=1\n"), (Saved::Int(1), Saved::Int(2)), "Auto: kept");
        let now = "options_version=9\nframe_generation=2\nframe_generation_multiplier=4\n";
        assert_eq!(moved(now), (Saved::Int(2), Saved::Int(4)), "a current file: as it is");
    }

    #[test]
    fn rumble_strengths_off_from_before_the_vibration_row_is_vibration_off() {
        let migrated = |text: &str| {
            let doc = OptionsDoc::parse(text);
            let mut v = read_values(&doc, &area_decls());
            migrate(&doc, &mut v, None);
            (v["vibration"].clone(), v["rumble_strength"].clone())
        };
        let off = Saved::Int(2);
        assert_eq!(
            migrated("options_version=8\nrumble_strength=0\n"),
            (off.clone(), Saved::Int(100)),
            "Off: Vibration Off"
        );
        assert_eq!(migrated("options_version=8\nrumble_strength=-5\n"), (off, Saved::Int(100)));
        let auto = match migrated("options_version=8\n").0 {
            Saved::Int(n) => n,
            other => panic!("{other:?}"),
        };
        assert_ne!(auto, 2, "no line: Vibration's default, not Off");
        assert_eq!(
            migrated("vibration=1\nrumble_strength=0\noptions_version=8\n"),
            (Saved::Int(1), Saved::Int(25)),
            "after the row: its lowest"
        );
        // (the arrows' steps of 25 and the row's ends, 25% and 200%)
        for (file, want) in [("10", 25), ("37", 25), ("38", 50), ("199", 200), ("900", 200), ("125", 125)] {
            let text = format!("vibration=0\nrumble_strength={file}\noptions_version=8\n");
            assert_eq!(migrated(&text).1, Saved::Int(want), "{file}");
        }
    }

    #[test]
    fn the_snapshot_holds_each_value_as_the_file_does() {
        let v = read_values(&OptionsDoc::parse(FILE), &area_decls());
        let s = snapshot(&v, 7, binds::chord::NINTENDO_FACES);
        assert_eq!((s.layout, s.generation), (host_sys::settings_abi::LAYOUT, 7));
        assert_eq!((s.menu_shortcut, s.menu_shortcut_pad), (0x2D, 1 << 5), "Insert and Home, by their defaults");
        assert_eq!((s.output_res_w, s.output_res_h), (3840, 2160));
        assert_eq!((s.autosave, s.amd_anti_lag_2, s.menu_size), (0, 1, 3));
        assert_eq!(&s.microphone_id[..8], b"USB Mic\0");
        assert_eq!(s.int("frame_rate_cap"), Some(-1));
    }

    /// The menu shortcuts' old choices (Longshot 4.x) read as the keybinds they were, from an older options file (a
    /// number each) and from the profile's file (a number, or the option's name), and none of a current file's lines
    /// taken for one.
    #[test]
    fn the_menu_shortcuts_old_choices_are_the_keybinds_they_were() {
        let moved = |text: &str| {
            let mut doc = OptionsDoc::parse(text);
            let version = doc.value_text("options_version").map(atoi);
            OldShortcuts::of_lines(&doc.clone(), version).apply(&mut doc);
            let v = read_values(&doc, &area_decls());
            let key = |k: &str| match &v[k] {
                Saved::Key(vk, pad) => keybind_line(*vk, pad),
                other => panic!("{k}: {other:?}"),
            };
            (key("menu_shortcut"), v["menu_esc"].clone(), key("command_palette_key"), key("fast_forward_trigger"), doc)
        };
        let (menu, esc, palette, ff, doc) = moved("options_version=9\nmenu_shortcut=1\ncontroller_menu_button=3\n");
        assert_eq!((menu.as_str(), esc, palette.as_str(), ff.as_str()), ("+gr", Saved::Int(0), "", ""), "F1 only, GR");
        assert_eq!(doc.value_text("controller_menu_button"), None, "the retired row's line taken out");
        let (menu, esc, ..) = moved("options_version=9\nmenu_shortcut=0\ncontroller_menu_button=0\n");
        assert_eq!((menu.as_str(), esc), ("Insert", Saved::Int(0)), "Insert or F1, no button");
        let (menu, esc, ..) = moved("options_version=9\ncontroller_menu_button=4\n");
        assert_eq!((menu.as_str(), esc), ("Insert+touchpad", Saved::Int(1)), "the touchpad, the shortcut's default");
        let (menu, esc, ..) = moved("options_version=9\nmenu_shortcut=7\ncontroller_menu_button=-2\n");
        assert_eq!((menu.as_str(), esc), ("Insert", Saved::Int(1)), "held to the rows' ends, as they were read");
        for (n, want) in [(0, ""), (1, "F2"), (8, "F9"), (12, "F9")] {
            let (_, _, palette, ..) = moved(&format!("options_version=9\ncommand_palette_key={n}\n"));
            assert_eq!(palette, want, "palette {n}");
        }
        for (n, want) in [(0, ""), (1, "+zl"), (2, "+zr"), (3, "+zl+zr"), (4, "F3")] {
            let (.., ff, _) = moved(&format!("options_version=9\nfast_forward_trigger={n}\n"));
            assert_eq!(ff, want, "fast-forward {n}");
        }
        // (a current file's lines are the keybinds' own: the digit key 2 is a key, not an old choice)
        let (menu, esc, palette, ff, _) = moved(
            "options_version=10\nmenu_shortcut=2+minus+rs\nmenu_esc=0\ncommand_palette_key=1\nfast_forward_trigger=F3+zl\n",
        );
        assert_eq!((menu.as_str(), esc, palette.as_str(), ff.as_str()), ("2+minus+rs", Saved::Int(0), "1", "F3+zl"));
        // (the profile's file: the options' names as it wrote them, or a number)
        let mut old = OldShortcuts::default();
        assert!(old.take("menu_shortcut", None, Some("Insert, F1 or Esc")));
        assert!(old.take("controller_menu_button", None, Some("Back left (GL)")));
        assert!(old.take("command_palette_key", Some(4), None));
        assert!(!old.take("command_palette_key", None, Some("F5")), "F5: the keybind's line already");
        assert!(!old.take("fast_forward_trigger", None, Some("F3")));
        assert!(old.take("fast_forward_trigger", None, Some("zl + zr")), "any case");
        assert!(old.take("fast_forward_trigger", Some(3), None));
        assert!(!old.take("command_palette_key", None, Some("F5+l")), "a keybind's own line");
        assert!(!old.take("fast_forward_trigger", None, Some("+zl")));
        assert!(!old.take("compact_menu_key", Some(1), None), "not one of the old choices (#3747 has its own)");
        let mut doc = OptionsDoc::default();
        assert!(old.apply(&mut doc));
        assert_eq!(
            doc.render(),
            "menu_shortcut=Insert+gl\nmenu_esc=1\ncommand_palette_key=F5\nfast_forward_trigger=+zl+zr\n"
        );
        let mut unknown = OldShortcuts::default();
        assert!(unknown.take("controller_menu_button", None, Some("Steam button")), "taken, as Home");
        assert_eq!(unknown.button, Some(1));
        assert!(!OldShortcuts::default().apply(&mut OptionsDoc::parse("a=1\n")), "nothing to move");
    }

    /// A keybind's chord is kept with its key: read, written back the same, and in the snapshot as the controller's
    /// own inputs, its face letters where the game's faces are.
    #[test]
    fn a_keybinds_chord_is_kept_and_in_the_snapshot() {
        let decls = area_decls();
        let doc = OptionsDoc::parse("compact_menu_key=RShift+L\nmenu_shortcut=+Minus+RS\nfast_forward_trigger=F3+a\n");
        let v = read_values(&doc, &decls);
        assert_eq!(v["compact_menu_key"], Saved::Key(0xA1, "l".into()));
        assert_eq!(v["menu_shortcut"], Saved::Key(0, "minus+rs".into()));
        let mut out = doc.clone();
        write_values(&mut out, &decls, &v);
        assert_eq!(out.render(), doc.render(), "a line that reads the same is not written again");
        let s = snapshot(&v, 1, binds::chord::NINTENDO_FACES);
        assert_eq!((s.compact_menu_key, s.compact_menu_key_pad), (0xA1, 1 << 9));
        assert_eq!((s.menu_shortcut, s.menu_shortcut_pad), (0, 1 << 4 | 1 << 8));
        assert_eq!((s.fast_forward_trigger, s.fast_forward_trigger_pad), (0x72, 1 << 1), "a: the game's A, east");
        let xbox = [1, 1 << 1, 1 << 3, 1 << 2];
        assert_eq!(snapshot(&v, 2, xbox).fast_forward_trigger_pad, 1, "a: the game's A on the bottom button");
        let none = read_values(&OptionsDoc::parse("menu_shortcut=\ncompact_menu_key=Nope+q\n"), &decls);
        assert_eq!(none["menu_shortcut"], Saved::Key(0, String::new()), "an empty line: neither");
        assert_eq!(none["compact_menu_key"], Saved::Key(0, String::new()), "no key's name, no chord's");
        let wheel = read_values(
            &OptionsDoc::parse(
                "menu_shortcut=WheelUp+l
",
            ),
            &decls,
        );
        assert_eq!(wheel["menu_shortcut"], Saved::Key(0, "l".into()), "the wheel is no engine key's: its chord kept");
    }

    /// Num+'s name ends in the `+` a chord follows: the key is read whole, alone or with a chord, and written back.
    #[test]
    fn num_plus_is_a_keybinds_key_alone_or_with_a_chord() {
        let decls = area_decls();
        let doc = OptionsDoc::parse(
            "compact_menu_key=Num+
menu_shortcut=Num++l
",
        );
        let v = read_values(&doc, &decls);
        assert_eq!(v["compact_menu_key"], Saved::Key(0x6B, String::new()));
        assert_eq!(v["menu_shortcut"], Saved::Key(0x6B, "l".into()));
        assert_eq!((keybind_line(0x6B, ""), keybind_line(0x6B, "l")), ("Num+".to_owned(), "Num++l".to_owned()));
        let mut out = doc.clone();
        write_values(&mut out, &decls, &v);
        assert_eq!(out.render(), doc.render());
        let s = snapshot(&v, 1, binds::chord::NINTENDO_FACES);
        assert_eq!((s.compact_menu_key, s.menu_shortcut, s.menu_shortcut_pad), (0x6B, 0x6B, 1 << 9));
    }
}
