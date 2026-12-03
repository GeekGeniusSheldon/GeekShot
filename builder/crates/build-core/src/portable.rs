//! Whether a start belongs to a portable Longshot Launcher, and that launcher's data folder. What the builder and the
//! game write for a portable launcher goes there, never in the player's own folders (`%APPDATA%`, `%LOCALAPPDATA%`,
//! `$XDG_DATA_HOME`): the game's user folder (crate::user_folder), and on Windows the sandbox's record and crash dumps
//! (crate::sandbox_windows). Its caches, shader store and NFC tags the launcher names itself.

use std::ffi::OsString;
use std::path::{Path, PathBuf};

/// The portable launcher's data folder, as the launcher names it to every builder command (a player may keep the data
/// outside the launcher's own folder, where no marker says it is portable). From the real environment only
/// (crate::env_own): it moves the sandbox's record.
pub const DATA_VAR: &str = "LONGSHOT_PORTABLE_DATA";

/// Whether `data` is a portable launcher's data folder by what is on the disk: `Longshot/data` beside a
/// `Longshot/.portable` marker, or an earlier layout's.
#[must_use]
pub fn marked(data: &Path) -> bool {
    let regular = |p: PathBuf| p.symlink_metadata().is_ok_and(|m| m.is_file());
    let Some(name) = data.file_name() else { return false };
    if name == "data"
        && data.parent().is_some_and(|c| c.file_name().is_some_and(|n| n == "Longshot") && regular(c.join(".portable")))
    {
        return true;
    }
    (name == "Longshot" && regular(data.join(".portable")))
        || (cfg!(windows)
            && name == "LongshotLauncher-data"
            && data.parent().is_some_and(|p| regular(p.join("portable"))))
        || (cfg!(target_os = "linux")
            && data.extension().is_some_and(|ext| ext == "home")
            && regular(data.with_extension("")))
}

/// The data folder of the portable launcher `program` (the builder's or the game's) is started for: [`DATA_VAR`]'s
/// whole path, else the one whose `versions/` the program is in. `None`: not a portable launcher's.
#[must_use]
pub fn data_of(get: &dyn Fn(&str) -> Option<OsString>, program: &Path) -> Option<PathBuf> {
    if let Some(named) = get(DATA_VAR).map(PathBuf::from).filter(|p| p.is_absolute()) {
        return Some(named);
    }
    program
        .ancestors()
        .filter(|p| p.file_name().is_some_and(|n| n == "versions"))
        .filter_map(Path::parent)
        .find(|data| marked(data))
        .map(Path::to_path_buf)
}

/// [`data_of`] this process: its environment and its own program.
#[must_use]
pub fn own_data() -> Option<PathBuf> {
    data_of(&|k| std::env::var_os(k), &std::env::current_exe().unwrap_or_default())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn named_or_marked() {
        let t = std::env::temp_dir().join(format!("longshot-portable-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&t);
        let data = t.join("Longshot/data");
        let program = data.join("versions/v1/builds/default/bin/longshot-game");
        std::fs::create_dir_all(program.parent().unwrap()).unwrap();
        let none = |_: &str| None;
        assert_eq!(data_of(&none, &program), None, "no marker: an installed launcher's");
        std::fs::write(t.join("Longshot/.portable"), "").unwrap();
        assert_eq!(data_of(&none, &program), Some(data.clone()));
        assert_eq!(data_of(&none, &t.join("elsewhere/longshot-builder")), None);
        let named = t.join("moved-data");
        let get = |k: &str| (k == DATA_VAR).then(|| named.clone().into_os_string());
        assert_eq!(data_of(&get, &program), Some(named.clone()), "the launcher's word first");
        let relative = |k: &str| (k == DATA_VAR).then(|| OsString::from("data"));
        assert_eq!(data_of(&relative, &program), Some(data), "a relative path names nothing");
        let _ = std::fs::remove_dir_all(&t);
    }
}
