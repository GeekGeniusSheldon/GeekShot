//! The Menu themes: the built-in three and the ones mods add (a mod's `themes`, docs/modding/themes.md), and how the
//! Menu theme setting keeps a choice of one.
//!
//! The setting's value is a theme's place in the list: 0 Modern dark, 1 Classic, 2 Modern blue, as players' files hold
//! them, then the mods' in the mod list's order. A mod's theme is not kept by its place, which moves with the mods that
//! are on, but by its key, `<mod id>:<theme id>` ([`line_of`], [`value_of`]); a key no mod on gives reads as Modern
//! dark and stays in the file.
//!
//! The loader publishes the list ([`publish`]) at the start and again when a theme file or the mods that give them
//! change (`loader::themes`); the UI thread, the settings service's choices and the renderer's snapshot follow
//! [`generation`].

use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, PoisonError, RwLock};

use game_ui::theme::{BUILTIN_IDS, Theme};

/// The mod whose `modern-dark`, `classic` and `modern-blue` themes are the built-in three.
pub const OWNER: &str = "system/menu";
/// The built-in themes, first in the list.
pub const BUILTIN: usize = 3;
/// Themes mods add in all, at most (the setting's Choice takes 64 options).
pub const MAX: usize = 32;

/// A theme a mod adds.
#[derive(Debug, Clone, PartialEq)]
pub struct ModTheme {
    /// `<mod id>:<theme id>`: what the settings file keeps.
    pub key: String,
    /// Its name on the Menu theme setting.
    pub name: String,
    /// Its values.
    pub theme: Theme,
}

/// The themes of a run.
#[derive(Debug, Clone, PartialEq)]
pub struct Themes {
    /// The built-in three, as the menu system mod's files give them now.
    pub builtins: [Theme; BUILTIN],
    /// The mods', in the mod list's order.
    pub added: Vec<ModTheme>,
}

impl Default for Themes {
    fn default() -> Self {
        Self { builtins: [Theme::modern_dark(), Theme::classic(), Theme::modern_blue()], added: Vec::new() }
    }
}

static NOW: RwLock<Option<Arc<Themes>>> = RwLock::new(None);
static GENERATION: AtomicU64 = AtomicU64::new(0);

/// The themes now: the compiled-in built-ins until the loader publishes.
#[must_use]
pub fn now() -> Arc<Themes> {
    NOW.read().unwrap_or_else(PoisonError::into_inner).clone().unwrap_or_default()
}

/// One more each time the list changes; 0 before it first differs from the compiled-in one.
#[must_use]
pub fn generation() -> u64 {
    GENERATION.load(Ordering::Acquire)
}

/// The list from now. Whether it differs from the one before.
pub fn publish(themes: Themes) -> bool {
    let mut at = NOW.write().unwrap_or_else(PoisonError::into_inner);
    if at.as_deref().map_or_else(|| themes == Themes::default(), |was| *was == themes) {
        return false;
    }
    *at = Some(Arc::new(themes));
    GENERATION.fetch_add(1, Ordering::AcqRel);
    true
}

/// Every theme in the setting's order, as the UI takes them.
#[must_use]
pub fn list() -> Arc<[Theme]> {
    let t = now();
    t.builtins.iter().cloned().chain(t.added.iter().map(|a| a.theme.clone())).collect()
}

/// The setting's theme of value `n`; Modern dark past the list.
#[must_use]
pub fn get(n: i64) -> Theme {
    let t = now();
    let i = usize::try_from(n).unwrap_or(0);
    t.builtins.get(i).or_else(|| t.added.get(i - BUILTIN).map(|a| &a.theme)).unwrap_or(&t.builtins[0]).clone()
}

/// The mods' themes' names, in the setting's order after the built-in three's.
#[must_use]
pub fn added_names() -> Vec<String> {
    now().added.iter().map(|a| a.name.clone()).collect()
}

/// The setting's value of a `menu_theme=` line: a built-in theme's number, a mod's theme by its key; 0 (Modern dark)
/// for anything else, a key no mod on gives too.
#[must_use]
pub fn value_of(line: &str) -> i64 {
    let line = line.trim();
    if let Ok(n) = line.parse::<usize>() {
        return if n < BUILTIN { i64::try_from(n).unwrap_or(0) } else { 0 };
    }
    now().added.iter().position(|a| a.key == line).map_or(0, |i| i64::try_from(BUILTIN + i).unwrap_or(0))
}

/// The `menu_theme=` line of the setting's value `n`: a built-in theme's number, a mod's theme's key; `None` past the
/// list.
#[must_use]
pub fn line_of(n: i64) -> Option<String> {
    let i = usize::try_from(n).ok()?;
    if i < BUILTIN {
        return Some(n.to_string());
    }
    now().added.get(i - BUILTIN).map(|a| a.key.clone())
}

/// Whether `line` names a mod's theme (there or not): never to be written over with the default it reads as.
#[must_use]
pub fn is_key(line: &str) -> bool {
    line.contains(':')
}

/// A line as `settings.toml` writes it: a built-in theme by its name (`classic`), any other as it is.
#[must_use]
pub fn file_value(line: &str) -> String {
    let n = line.trim().parse::<usize>().ok();
    n.and_then(|n| BUILTIN_IDS.get(n)).map_or_else(|| line.to_owned(), |id| (*id).to_owned())
}

/// `settings.toml`'s text for the setting as its line, or why it is no theme.
///
/// # Errors
///
/// It is neither a built-in theme's name nor a mod's theme's key.
pub fn line_from_file(value: &str) -> Result<String, String> {
    let name = crate::settings::choice_name(value);
    if let Some(i) = BUILTIN_IDS.iter().position(|id| *id == name) {
        return Ok(i.to_string());
    }
    if is_key(value) {
        return Ok(value.to_owned());
    }
    Err(format!("\"{value}\" is not a theme ({}, or a mod's \"<mod>:<theme>\")", BUILTIN_IDS.join(", ")))
}

#[cfg(test)]
pub(crate) static TEST_LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_built_in_theme_is_kept_by_its_number_and_a_mods_by_its_key() {
        let _g = TEST_LOCK.lock().unwrap_or_else(PoisonError::into_inner);
        let mine = ModTheme { key: "me/night:midnight".into(), name: "Midnight".into(), theme: Theme::classic() };
        let was = generation();
        assert!(publish(Themes { added: vec![mine], ..Themes::default() }));
        assert!(!publish((*now()).clone()), "the same list: no new generation");
        assert_eq!(generation(), was + 1);
        assert_eq!(list().len(), 4);
        for n in 0..3 {
            assert_eq!(line_of(n), Some(n.to_string()), "players' files keep their numbers");
            assert_eq!(value_of(&n.to_string()), n);
        }
        assert_eq!(line_of(3).as_deref(), Some("me/night:midnight"));
        assert_eq!(value_of("me/night:midnight"), 3);
        assert_eq!(value_of("me/gone:theme"), 0, "a theme not there: Modern dark");
        assert_eq!(value_of("7"), 0);
        assert_eq!(line_of(4), None);
        assert!(get(3).same_values(&Theme::classic()) && get(9).same_values(&Theme::modern_dark()));
        assert_eq!(file_value("1"), "classic");
        assert_eq!(file_value("me/night:midnight"), "me/night:midnight");
        assert_eq!(line_from_file("Modern blue").as_deref(), Ok("2"));
        assert_eq!(line_from_file("modern-dark").as_deref(), Ok("0"));
        assert_eq!(line_from_file("me/gone:theme").as_deref(), Ok("me/gone:theme"));
        assert!(line_from_file("neon").is_err());
        publish(Themes::default());
    }
}
