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

/// The entries of a `LONGSHOT_SET` value, by (mod id, key), and the entries it could not read, each with why.
#[must_use]
pub fn parse(text: &str) -> (BTreeMap<(String, String), String>, Vec<String>) {
    let mut set = BTreeMap::new();
    let mut bad = Vec::new();
    for entry in split(text) {
        let entry = entry.trim();
        if entry.is_empty() {
            continue;
        }
        let Some((target, value)) = entry.split_once('=') else {
            bad.push(format!("\"{entry}\": no '=' (id:key=value)"));
            continue;
        };
        let Some((id, key)) = target.trim().rsplit_once(':') else {
            bad.push(format!("\"{entry}\": no ':' between the mod's id and the setting's key (id:key=value)"));
            continue;
        };
        let (id, key) = (id.trim(), key.trim());
        if !api::manifest::id_valid(id) || key.is_empty() {
            bad.push(format!("\"{entry}\": \"{id}\" is no mod's id, or the key is empty"));
            continue;
        }
        set.insert((id.to_owned(), key.to_owned()), value.trim().to_owned());
    }
    (set, bad)
}

/// `text` split at its commas, `\,` kept as a comma of a value.
fn split(text: &str) -> Vec<String> {
    let mut out = vec![String::new()];
    let mut chars = text.chars().peekable();
    while let Some(c) = chars.next() {
        match c {
            '\\' if chars.peek() == Some(&',') => {
                chars.next();
                if let Some(last) = out.last_mut() {
                    last.push(',');
                }
            }
            ',' => out.push(String::new()),
            c => {
                if let Some(last) = out.last_mut() {
                    last.push(c);
                }
            }
        }
    }
    out
}

/// `LONGSHOT_SET`'s entries, read once (each said in the log).
#[must_use]
pub fn env() -> BTreeMap<(String, String), String> {
    static SET: OnceLock<BTreeMap<(String, String), String>> = OnceLock::new();
    SET.get_or_init(|| {
        let Some(text) = host_sys::paths::switch(SWITCH) else { return BTreeMap::new() };
        said(SWITCH, parse(&text))
    })
    .clone()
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
    // (the command line's over the environment's)
    SET.get_or_init(|| {
        let mut all = env();
        all.extend(cli());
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
    fn entries_name_a_mod_a_key_and_a_value() {
        let (set, bad) = parse("system/cheats:debug_tools=1, system/discord:appId=123 ,local/a-b:text=x\\,y,,");
        assert!(bad.is_empty(), "{bad:?}");
        assert_eq!(set.get(&("system/cheats".into(), "debug_tools".into())).map(String::as_str), Some("1"));
        assert_eq!(set.get(&("system/discord".into(), "appId".into())).map(String::as_str), Some("123"));
        assert_eq!(set.get(&("local/a-b".into(), "text".into())).map(String::as_str), Some("x,y"), "\\, is a comma");
        assert_eq!(set.len(), 3);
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
