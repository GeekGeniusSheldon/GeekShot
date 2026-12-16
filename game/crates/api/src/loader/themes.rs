//! The mods' Menu themes (their manifests' `themes`, docs/modding/themes.md): each loading mod's theme files read and
//! the list published ([`crate::themes`]) at the start, and again while the game runs when a file or the mods that
//! give them change. A mod switched, added or taken out is read at that frame. The files are looked at every
//! [`LOOK_NS`] with hot reload's watch on: a folder mod's, and the
//! system mods' read from `HOS_SYSTEM_MODS_DIR`'s sources. A file that cannot be read as a theme is said in the log and
//! keeps the values it gave before.

use std::path::PathBuf;

use game_ui::theme::{self, FILE_MAX, Parsed, SUFFIX};

use super::{Loader, log, warn};
use crate::disk::EntryKind;
use crate::themes::{self, MAX, ModTheme, OWNER, Themes};

/// How often the theme files are looked at while the game runs.
const LOOK_NS: i64 = 400_000_000;

/// What the loader remembers of the themes.
#[derive(Debug, Default)]
pub(super) struct Seen {
    /// The files looked at, each (mod, path in its folder, folder, its size and time, or its bytes' where the disk
    /// keeps none).
    files: Vec<(String, String, PathBuf, u64)>,
    looked_ns: i64,
    published: bool,
}

/// FNV-1a over `bytes`.
fn hash(bytes: &[u8]) -> u64 {
    content::fnv::hash(bytes)
}

impl Loader {
    /// Each loading mod's theme files, in the list's order, with what tells whether one changed.
    fn theme_files(&mut self) -> Vec<(String, String, PathBuf, u64)> {
        let mut out = Vec::new();
        for i in 0..self.rows.len() {
            if !self.row_loads(&self.rows[i]) {
                continue;
            }
            let Some(m) = self.row_manifest(&self.rows[i]) else { continue };
            if m.themes.is_empty() {
                continue;
            }
            let id = self.rows[i].id.clone();
            let Some(root) = self.files_root(i) else { continue };
            for rel in &m.themes {
                let path = root.join(rel);
                let disk = &self.cfg.disk;
                let sig = match disk.meta(&path) {
                    Some((len, time)) => len.wrapping_mul(0x9E37_79B9_7F4A_7C15) ^ time,
                    // (no size and time: a file compiled in, or one not there)
                    None if disk.kind(&path) != Some(EntryKind::File) => 0,
                    None => disk.read_inside(&root, rel, FILE_MAX).map_or(1, |b| hash(&b)),
                };
                out.push((id.clone(), rel.clone(), root.clone(), sig));
            }
        }
        out
    }

    /// The themes of the loading mods read and published: at `game_init`, before the settings are opened.
    pub fn publish_themes(&mut self) {
        let files = self.theme_files();
        self.read_themes(files);
    }

    fn read_themes(&mut self, files: Vec<(String, String, PathBuf, u64)>) {
        let before = themes::now();
        let first = !self.themes_seen.published;
        let mut next = Themes::default();
        for (id, rel, root, _) in &files {
            let name = rel.rsplit('/').next().unwrap_or(rel);
            let theme_id = name.strip_suffix(SUFFIX).unwrap_or(name);
            let built_in = (id == OWNER).then(|| theme::BUILTIN_IDS.iter().position(|b| *b == theme_id)).flatten();
            let key = format!("{id}:{theme_id}");
            let parsed = self
                .cfg
                .disk
                .read_inside(root, rel, FILE_MAX)
                .map_err(|e| e.to_string())
                .and_then(|b| String::from_utf8(b).map_err(|_| "it is not UTF-8".to_owned()))
                .and_then(|text| theme::parse(&text));
            let parsed = match parsed {
                Ok(p) => Some(p),
                Err(why) => {
                    warn(&format!("mods: {id}: its theme {rel} is not read: {why}"));
                    // (what it gave before stays while it is being edited)
                    match built_in {
                        Some(b) => Some(Parsed { name: String::new(), theme: before.builtins[b].clone() }),
                        None => before
                            .added
                            .iter()
                            .find(|a| a.key == key)
                            .map(|a| Parsed { name: a.name.clone(), theme: a.theme.clone() }),
                    }
                }
            };
            let Some(p) = parsed else { continue };
            if let Some(b) = built_in {
                next.builtins[b] = p.theme;
            } else if next.added.len() >= MAX {
                warn(&format!("mods: {id}: its theme {rel} is left out: the mods give more than {MAX} themes"));
            } else {
                next.added.push(ModTheme { key, name: p.name, theme: p.theme });
            }
        }
        let added: Vec<String> = next.added.iter().map(|a| a.key.clone()).collect();
        if themes::publish(next) && !first {
            log("mods: the Menu themes changed");
        }
        if first && !added.is_empty() {
            log(&format!("mods: Menu themes: {}", added.join(", ")));
        }
        self.themes_seen.files = files;
        self.themes_seen.published = true;
    }

    /// The themes read again when the mods that give them are others than at the last read (one switched, added or
    /// taken out): whether the list changed. A file saved is [`Self::themes_frame`]'s.
    pub(super) fn themes_switched(&mut self) -> bool {
        if !self.themes_seen.published {
            return false;
        }
        let files = self.theme_files();
        let source = |f: &(String, String, PathBuf, u64)| (f.0.clone(), f.1.clone(), f.2.clone());
        if files.iter().map(source).eq(self.themes_seen.files.iter().map(source)) {
            return false;
        }
        let was = themes::generation();
        self.read_themes(files);
        themes::generation() != was
    }

    /// The themes' step at a frame's end, hot reload's watch on: whether the list changed.
    pub(super) fn themes_frame(&mut self, now_ns: i64) -> bool {
        if !self.themes_seen.published || now_ns.saturating_sub(self.themes_seen.looked_ns) < LOOK_NS {
            return false;
        }
        self.themes_seen.looked_ns = now_ns;
        let files = self.theme_files();
        if files == self.themes_seen.files {
            return false;
        }
        let was = themes::generation();
        self.read_themes(files);
        themes::generation() != was
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn the_hash_stays_fnv_1a() {
        assert_eq!(super::hash(b"abc"), 0xe71f_a219_0541_574b);
    }
}
