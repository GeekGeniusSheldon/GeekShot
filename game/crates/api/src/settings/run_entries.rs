//! The `<mod id>:<key>=<value>` entries a run's settings are given by (`LONGSHOT_SET`, `--set`): the game reads them
//! (longshot-game `run_set`), and the builder, to know what a run it started had of its own.

use std::collections::BTreeMap;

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
        // At the first ':': a mod's id has none, an options key may end in one (`autosave:`).
        let Some((id, key)) = target.trim().split_once(':') else {
            bad.push(format!("\"{entry}\": no ':' between the mod's id and the setting's key (id:key=value)"));
            continue;
        };
        let (id, key) = (id.trim(), key.trim());
        if !crate::manifest::id_valid(id) || key.is_empty() {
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
