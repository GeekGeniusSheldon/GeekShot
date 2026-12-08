//! Copies of the game on this PC, for the setup's list: the Longshot Launcher's search (its src/game/discover.rs), the
//! same places and depth. A .nup or .nx file, or a dump folder (a `romfs/` and an `exefs/main`), at the top of each place
//! or one folder down: the user's Downloads, Desktop, Documents and home; on Linux the mounted drives under `/mnt/`,
//! `/run/media/` and `/media/`; on Windows each drive's root. Newest first.

use std::collections::{HashMap, HashSet};
use std::fs;
use std::path::{Path, PathBuf};
use std::time::SystemTime;

/// The places searched, on this PC.
fn places() -> Vec<PathBuf> {
    let mut roots = Vec::new();
    if let Some(user) = std::env::var_os(if cfg!(windows) { "USERPROFILE" } else { "HOME" }).map(PathBuf::from) {
        roots.extend(["Downloads", "Desktop", "Documents", ""].map(|n| user.join(n)));
    }
    #[cfg(unix)]
    if let Ok(mounts) = fs::read_to_string("/proc/mounts") {
        roots.extend(
            mounts
                .lines()
                .filter_map(|l| l.split_whitespace().nth(1))
                .filter(|p| ["/mnt/", "/run/media/", "/media/"].iter().any(|pre| p.starts_with(pre)))
                .map(|p| PathBuf::from(mount_path(p))),
        );
    }
    #[cfg(windows)]
    for c in b'C'..=b'Z' {
        let p = PathBuf::from(format!("{}:\\", c as char));
        if p.is_dir() {
            roots.push(p);
        }
    }
    roots
}

/// A mount point as /proc/mounts writes it, its escapes undone: a space, a tab, a newline and a backslash are written
/// as `\040`, `\011`, `\012` and `\134` (three octal digits).
pub fn mount_path(field: &str) -> String {
    let b = field.as_bytes();
    let mut out = Vec::with_capacity(b.len());
    let mut i = 0;
    while i < b.len() {
        let code = (b[i] == b'\\' && i + 3 < b.len() && b[i + 1..i + 4].iter().all(|c| (b'0'..=b'7').contains(c)))
            .then(|| b[i + 1..i + 4].iter().fold(0u16, |n, c| n * 8 + u16::from(c - b'0')))
            .and_then(|n| u8::try_from(n).ok());
        if let Some(c) = code {
            out.push(c);
            i += 4;
        } else {
            out.push(b[i]);
            i += 1;
        }
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// The copies found on this PC, newest first.
pub fn game_copies() -> Vec<PathBuf> {
    scan(&places())
}

/// The copies in `roots`: at the top of each, or one folder down (none hidden, no system folder), newest first; a path
/// that is not Unicode left out (the profile could not name it).
pub fn scan(roots: &[PathBuf]) -> Vec<PathBuf> {
    let mut found = HashMap::new();
    let mut seen = HashSet::new();
    for root in roots {
        let mut dirs = vec![root.clone()];
        if let Ok(list) = fs::read_dir(root) {
            dirs.extend(
                list.flatten()
                    .filter(|e| e.file_type().is_ok_and(|t| t.is_dir()))
                    .filter(|e| {
                        let n = e.file_name().to_string_lossy().to_ascii_lowercase();
                        !n.starts_with('.') && !n.starts_with('$') && !n.starts_with("program") && n != "windows"
                    })
                    .take(200)
                    .map(|e| e.path()),
            );
        }
        for dir in dirs {
            if !seen.insert(dir.clone()) {
                continue;
            }
            if dir.join("romfs").is_dir() && dir.join("exefs/main").is_file() {
                found.insert(dir.clone(), modified(&dir));
            }
            let Ok(entries) = fs::read_dir(&dir) else { continue };
            for e in entries.flatten().filter(|e| e.file_type().is_ok_and(|t| t.is_file())) {
                let p = e.path();
                if p.extension().is_some_and(|x| x.eq_ignore_ascii_case("nx") || x.eq_ignore_ascii_case("nup")) {
                    found.insert(p.clone(), modified(&p));
                }
            }
        }
    }
    let mut found: Vec<_> = found.into_iter().collect();
    found.sort_by(|a, b| b.1.cmp(&a.1).then_with(|| a.0.cmp(&b.0)));
    found.into_iter().map(|(p, _)| p).filter(|p| p.to_str().is_some()).collect()
}

fn modified(p: &Path) -> Option<SystemTime> {
    p.metadata().and_then(|m| m.modified()).ok()
}

/// A copy's name as the list shows it: its file's or folder's name.
pub fn name(path: &Path) -> String {
    path.file_name().map_or_else(|| path.display().to_string(), |n| n.to_string_lossy().into_owned())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_mount_point_s_escapes_are_undone() {
        assert_eq!(mount_path("/run/media/ann/My\\040Games"), "/run/media/ann/My Games");
        assert_eq!(mount_path("/mnt/back\\134slash\\011tab"), "/mnt/back\\slash\ttab");
        assert_eq!(mount_path("/mnt/plain"), "/mnt/plain");
        assert_eq!(mount_path("/mnt/end\\04"), "/mnt/end\\04", "not three digits: kept");
    }

    #[test]
    fn only_the_top_and_one_level_of_each_place_and_dump_folders() {
        let dir = std::env::temp_dir().join(format!("ui-discover-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(dir.join("d/deep")).unwrap();
        fs::create_dir_all(dir.join("dump/romfs")).unwrap();
        fs::create_dir_all(dir.join("dump/exefs")).unwrap();
        fs::create_dir_all(dir.join(".hidden")).unwrap();
        for p in ["a.nup", "d/b.NX", "d/deep/c.nup", "dump/exefs/main", ".hidden/e.nup", "f.txt"] {
            fs::write(dir.join(p), []).unwrap();
        }
        let mut paths = scan(std::slice::from_ref(&dir));
        paths.sort();
        assert_eq!(paths, [dir.join("a.nup"), dir.join("d/b.NX"), dir.join("dump")]);
        fs::remove_dir_all(&dir).unwrap();
    }
}
