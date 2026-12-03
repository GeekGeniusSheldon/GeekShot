//! The ReShade FX presets installed: those of every mod's `reshade/` folder, Longshot's own among them
//! (`system/reshade-presets`). The game fills the list at its start, before the options file is read, and again when a
//! mod that has presets is switched or its `reshade/` folder changes (the loader's `take_reshade_changed`); the Insert
//! menu's row, the options file's `reshade_preset=` line and the renderer all take it from here.
//!
//! A preset's id is `<mod id>:<file name without .ini>`. The line holds an id, `off`, or `user` (the player's own file,
//! the User preset file row). The row's value, which the renderer reads, is the place in the list: 0 Off, 1 User, then
//! the presets in their order.

use std::borrow::Cow;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, PoisonError, RwLock};

/// Longshot's own presets' mod.
pub const SYSTEM_MOD: &str = "system/reshade-presets";
/// The row's value of "User".
pub const USER: i64 = 1;
/// The row's value of the first preset.
pub const FIRST: i64 = 2;
/// A mod's files under `reshade/`, at most.
pub const FILES_MAX: usize = 256;
/// One of those files' size, at most.
pub const FILE_BYTES_MAX: usize = 16 * 1024 * 1024;
/// Their sizes' sum, at most.
pub const MOD_BYTES_MAX: usize = 64 * 1024 * 1024;

/// The names the setting had before presets were files, by the number its line held: a player's file keeps its choice.
const OLD: [(&str, &str); 27] = [
    ("off", "Off"),
    ("warm", "Warm"),
    ("cool", "Cool"),
    ("user", "User"),
    ("hdr-vibrance", "HDR Vibrance"),
    ("depth-view", "Depth View"),
    ("depth-haze", "Depth Haze"),
    ("serfrost", "Serfrost (Recommended)"),
    ("serfrost-dim", "Serfrost (Dim Display)"),
    ("serfrost-bright", "Serfrost (Bright Display)"),
    ("bruz", "Bruz"),
    ("t3nka-neutral", "t3nka Neutral+"),
    ("jamie", "Jamie"),
    ("contrasty", "Contrasty"),
    ("complaining-gamer", "The Complaining Gamer"),
    ("filmic", "Filmic"),
    ("cellhunter", "CellHunter"),
    ("viskclarity", "ViskClarity"),
    ("sotw-warmer", "Survival of the Wild (Warmer)"),
    ("sotw-colder", "Survival of the Wild (Colder)"),
    ("godots-mexican", "Godot's Mexican"),
    ("hexaaes-clear", "Hexaae's Clear"),
    ("maranbr", "MaranBr (Little More Intense)"),
    ("yemaowuxin-bright", "YeMaoWuXin (Bright Colors)"),
    ("yemaowuxin-vivid", "YeMaoWuXin (Vivid and Clear)"),
    ("cobalt", "Cobalt (Saturated & Bright)"),
    ("clarity-base", "Clarity Base"),
];

/// A file of a mod's `reshade/` folder: its path there (`/` between parts) and its bytes.
pub type File = (String, Cow<'static, [u8]>);

/// One mod's `reshade/` folder.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Pack {
    /// The mod's id.
    pub mod_id: String,
    /// Its files.
    pub files: Vec<File>,
}

/// One preset of the list.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Preset {
    /// `<mod id>:<file name without .ini>`.
    pub id: String,
    /// What the menu shows: the INI's `LongshotName`, else the file's name; a name another preset has already carries
    /// its mod's id.
    pub name: String,
    /// Its pack's place in [`Installed::packs`].
    pub pack: usize,
    /// Its INI's path in the pack (`presets/<name>.ini`).
    pub file: String,
}

/// The packs and their presets, in the list's order.
#[derive(Debug, Default)]
pub struct Installed {
    /// The mods' folders, Longshot's own first.
    pub packs: Vec<Pack>,
    /// The presets in the list's order.
    pub presets: Vec<Preset>,
}

/// A key of the INI's global section (before its first `[section]`).
fn global<'a>(ini: &'a str, key: &str) -> Option<&'a str> {
    ini.trim_start_matches('\u{feff}')
        .lines()
        .map(str::trim)
        .take_while(|l| !l.starts_with('['))
        .filter_map(|l| l.split_once('='))
        .find(|(k, _)| k.trim() == key)
        .map(|(_, v)| v.trim())
        .filter(|v| !v.is_empty())
}

/// The list made of `packs`, in their order (Longshot's own first, then the mods in load order): each pack's presets by
/// `LongshotOrder` (1000 with none), then by file name.
#[must_use]
pub fn list(packs: Vec<Pack>) -> Installed {
    let mut presets: Vec<Preset> = Vec::new();
    for (at, pack) in packs.iter().enumerate() {
        let mut own: Vec<(i64, &str, Preset)> = Vec::new();
        for (file, bytes) in &pack.files {
            let Some(stem) = file.strip_prefix("presets/").and_then(|f| f.strip_suffix(".ini")) else { continue };
            if stem.is_empty() || stem.contains('/') {
                continue;
            }
            let text = String::from_utf8_lossy(bytes);
            let order = global(&text, "LongshotOrder").and_then(|o| o.parse().ok()).unwrap_or(1000);
            let name: String = global(&text, "LongshotName").unwrap_or(stem).chars().take(64).collect();
            let id = format!("{}:{stem}", pack.mod_id);
            own.push((order, file, Preset { id, name, pack: at, file: file.clone() }));
        }
        own.sort_by(|a, b| (a.0, a.1).cmp(&(b.0, b.1)));
        for (_, _, mut preset) in own {
            if matches!(preset.name.as_str(), "Off" | "User") || presets.iter().any(|p| p.name == preset.name) {
                preset.name = format!("{} ({})", preset.name, pack.mod_id);
            }
            presets.push(preset);
        }
    }
    Installed { packs, presets }
}

static INSTALLED: RwLock<Option<Arc<Installed>>> = RwLock::new(None);
static GENERATION: AtomicU64 = AtomicU64::new(0);

/// The game's list set: `true` when its packs differ from the list's now, whose [`generation`] then moved on.
pub fn publish(installed: Installed) -> bool {
    let mut now = INSTALLED.write().unwrap_or_else(PoisonError::into_inner);
    if now.as_ref().is_some_and(|n| n.packs == installed.packs) {
        return false;
    }
    *now = Some(Arc::new(installed));
    GENERATION.fetch_add(1, Ordering::Release);
    true
}

/// A number that moves on with each list published: 0 before the first.
#[must_use]
pub fn generation() -> u64 {
    GENERATION.load(Ordering::Acquire)
}

/// The list now (empty before [`publish`], and in tools that start no game).
#[must_use]
pub fn installed() -> Arc<Installed> {
    INSTALLED.read().unwrap_or_else(PoisonError::into_inner).clone().unwrap_or_default()
}

/// A line's text as the setting keeps it: `off`, `user` or a preset's id. A number is one the setting had before
/// presets were files, as are the names the settings file wrote for them; anything else is kept as it is (a preset of a
/// mod that is not installed now).
#[must_use]
pub fn canonical(text: &str) -> String {
    let t = text.trim();
    let system = |i: usize| match OLD[i].0 {
        w @ ("off" | "user") => w.to_owned(),
        stem => format!("{SYSTEM_MOD}:{stem}"),
    };
    if t.is_empty() {
        return "off".to_owned();
    }
    if let Ok(n) = t.parse::<i64>() {
        return usize::try_from(n).ok().filter(|&n| n < OLD.len()).map_or_else(|| "off".to_owned(), system);
    }
    let named = crate::settings::choice_name(t);
    match OLD.iter().position(|(_, label)| crate::settings::choice_name(label) == named) {
        Some(i) if !t.contains(':') => system(i),
        _ => t.to_owned(),
    }
}

impl Installed {
    /// The row's value for a canonical text, `None` for a preset not installed. A name the menu shows is taken too
    /// (`--set`).
    #[must_use]
    pub fn value_of(&self, text: &str) -> Option<i64> {
        match text {
            "off" => Some(0),
            "user" => Some(USER),
            _ => self
                .presets
                .iter()
                .position(|p| p.id == text)
                .or_else(|| self.presets.iter().position(|p| p.name == text))
                .and_then(|i| i64::try_from(i).ok())
                .map(|i| i + FIRST),
        }
    }

    /// The text the line keeps for a row's value, `None` past the list.
    #[must_use]
    pub fn text_of(&self, value: i64) -> Option<String> {
        match value {
            0 => Some("off".to_owned()),
            USER => Some("user".to_owned()),
            _ => usize::try_from(value - FIRST).ok().and_then(|i| self.presets.get(i)).map(|p| p.id.clone()),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pack(mod_id: &str, files: &[(&str, &str)]) -> Pack {
        let files = files.iter().map(|(f, t)| ((*f).to_owned(), Cow::Owned(t.as_bytes().to_vec()))).collect();
        Pack { mod_id: mod_id.to_owned(), files }
    }

    #[test]
    fn presets_are_listed_by_pack_then_order_and_chosen_by_id() {
        let l = list(vec![
            pack(
                SYSTEM_MOD,
                &[
                    ("presets/cool.ini", "LongshotOrder=20\nLongshotName=Cool\n"),
                    ("presets/warm.ini", "LongshotName=Warm\nLongshotOrder=10\n"),
                ],
            ),
            pack("a/b", &[("presets/warm.ini", "LongshotName=Warm\n"), ("shaders/x.fx", "")]),
        ]);
        let names: Vec<&str> = l.presets.iter().map(|p| p.name.as_str()).collect();
        assert_eq!(names, ["Warm", "Cool", "Warm (a/b)"]);
        assert_eq!(l.value_of("a/b:warm"), Some(4));
        assert_eq!(l.text_of(2).as_deref(), Some("system/reshade-presets:warm"));
        assert_eq!((l.value_of("off"), l.value_of("user"), l.value_of("gone/mod:x")), (Some(0), Some(1), None));
        assert_eq!(l.text_of(5), None);
    }

    #[test]
    fn a_choice_saved_before_presets_were_files_is_kept() {
        for (old, now) in [("0", "off"), ("3", "user"), ("1", "system/reshade-presets:warm")] {
            assert_eq!(canonical(old), now);
        }
        assert_eq!(canonical("7"), "system/reshade-presets:serfrost");
        assert_eq!(canonical("26"), "system/reshade-presets:clarity-base");
        assert_eq!(canonical("serfrost-recommended"), "system/reshade-presets:serfrost");
        assert_eq!(canonical("User"), "user");
        assert_eq!(canonical("a/b:warm"), "a/b:warm");
    }
}
