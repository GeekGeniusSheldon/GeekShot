use std::path::PathBuf;

/// One of the game's folders.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Dir {
    /// The RomFS folder the game is served from, when it is a folder (a developer's unpacked dump).
    Romfs,
    /// The user folder (`--user`: the player's settings; the saves too, unless a launcher profile keeps them).
    User,
    /// The folder the saves are kept in (`save/<uid>/slot_NN/`, `save-work/`): a launcher profile's `saves/`,
    /// else the user folder.
    Saves,
    /// The game folder.
    Game,
    /// The active mod pack's or profile's manual mods.
    Mods,
    /// The game folder's `cache/`.
    Cache,
    /// The installed system mods (`system_mods/` in the game folder).
    SystemMods,
}

/// The folder, or `None` when this run has none.
#[must_use]
pub fn dir(which: Dir) -> Option<PathBuf> {
    #[cfg(not(feature = "fake"))]
    {
        match which {
            // SAFETY: the host's strings, set once before any game thread and never freed.
            Dir::Romfs => crate::host_str(unsafe { crate::ffi::hos_romfs_dir }).map(PathBuf::from),
            // SAFETY: as for Romfs.
            Dir::User => crate::host_str(unsafe { crate::ffi::hos_user_dir }).map(PathBuf::from),
            // SAFETY: a value call; the host's string, chosen once before any game thread and never freed.
            Dir::Saves => crate::host_str(unsafe { crate::ffi::hos_saves_root() }).map(PathBuf::from),
            // SAFETY: the host's string for the run, worked out once.
            Dir::Game => {
                crate::host_str(unsafe { crate::ffi::hos_game_folder() }).filter(|g| !g.is_empty()).map(PathBuf::from)
            }
            Dir::Mods => mod_profile().map(|p| p.join("mods")),
            Dir::Cache => dir(Dir::Game).map(|g| g.join("cache")),
            Dir::SystemMods => dir(Dir::Game).map(|g| g.join("system_mods")),
        }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::dir(which)
    }
}

/// The active mod pack. The builder supplies an absolute path only for a pack start.
#[must_use]
pub fn modpack() -> Option<PathBuf> {
    switch("LONGSHOT_MODPACK").filter(|p| !p.is_empty()).map(PathBuf::from)
}

/// The profile that owns the list, manual mods and trust for this start.
#[must_use]
pub fn mod_profile() -> Option<PathBuf> {
    modpack().or_else(|| switch("LONGSHOT_PROFILE").filter(|p| !p.is_empty()).map(PathBuf::from))
}

/// A mod's save profile's folder keeps the run's saves from now on (`hos_saves_profile`): [`Dir::Saves`] is it.
/// `game_init` only, before the guest's first instruction. The host ends the start when the folder cannot be used
/// (never the player's own saves instead); a path that is not UTF-8 is refused the same way.
pub fn saves_profile(folder: &std::path::Path) {
    let f = crate::c_string(folder.to_str().unwrap_or(""));
    // SAFETY: a NUL-terminated string the host copies; it returns only when the folder is the saves' now.
    unsafe { crate::host::hos_saves_profile(f.as_ptr()) }
}

/// The player's settings file (a launcher profile's `settings.ini`, `LONGSHOT_PROFILE`, as host/options_path.c chose
/// it), `None` when none was chosen.
#[must_use]
pub fn options_file() -> Option<PathBuf> {
    // SAFETY: a value call; the host's string is chosen once at the start of main and never freed.
    crate::host_str(unsafe { crate::host::hos_options_file() }).filter(|p| !p.is_empty()).map(PathBuf::from)
}

/// A switch's value under the A/B within a run (`HOS_AB`): `normal` (the switch as read) unless the A/B names this
/// switch and its side 1 runs now. One relaxed load when no A/B runs. `name` is the switch's name, a literal: the
/// host keeps it by its address.
#[must_use]
pub fn ab_value(name: &'static core::ffi::CStr, normal: i32) -> i32 {
    // SAFETY: an atomic read of the host's int (hos_ab_value's own load).
    let side = unsafe { crate::host::hos_ab_side_now.load(core::sync::atomic::Ordering::Relaxed) };
    if side < 0 {
        return normal;
    }
    // SAFETY: name is a NUL-terminated string that lives for the whole run.
    unsafe { crate::host::hos_ab_value_at(name.as_ptr(), normal, side) }
}

/// The main screen's shape (`hos_screen_ratio`, width over height), which the host sets before it first reads the
/// game's settings; `None` when it has none or `HOS_ASPECT` chose the picture's (a debugging switch: no screen's shape).
#[must_use]
pub fn screen_aspect() -> Option<f32> {
    if switch("HOS_ASPECT").is_some() {
        return None;
    }
    #[cfg(not(feature = "fake"))]
    // SAFETY: a float the host sets once, before the settings are first read, and never after.
    let a = unsafe { core::ptr::read_volatile(&raw const crate::ffi::hos_screen_ratio) };
    #[cfg(feature = "fake")]
    let a = switch("LONGSHOT_FAKE_ASPECT").and_then(|t| t.parse::<f32>().ok()).unwrap_or(0.0);
    (a > 0.0).then_some(a)
}

/// An environment switch's value (`gpu/vk/switches.def`), `None` when it is not set.
#[must_use]
pub fn switch(name: &str) -> Option<String> {
    let name = crate::c_string(name);
    // SAFETY: a NUL-terminated name; the host returns null or the C library's string, copied at once.
    crate::host_str(unsafe { crate::host::hos_switch(name.as_ptr()) })
}

/// Whether a switch's value says off, by the switches' one rule (`env_value_off`, gpu/vk/compat/longshot_env.h): empty,
/// `0`, `false`, `off` or `no`, any case, the spaces and tabs around it (and line ends after it) not counted.
#[must_use]
pub fn switch_value_off(v: &str) -> bool {
    let t = v.trim_start_matches([' ', '\t']).trim_end_matches([' ', '\t', '\r', '\n']);
    t.is_empty() || ["0", "false", "off", "no"].iter().any(|w| t.eq_ignore_ascii_case(w))
}

/// Whether a switch is on: set to a value that does not say off (`env_on`).
#[must_use]
pub fn switch_on(name: &str) -> bool {
    switch_on_or(name, false)
}

/// `default` while a switch is unset, else on unless its value says off (`env_on_or`).
#[must_use]
pub fn switch_on_or(name: &str, default: bool) -> bool {
    switch(name).map_or(default, |v| !switch_value_off(&v))
}

#[cfg(test)]
mod tests {
    use super::switch_value_off;

    #[test]
    fn a_switch_value_says_off_as_the_c_reads_it() {
        for v in ["", "  ", "0", "false", "OFF", "No", " no\r\n", "\tFalse ", " 0 "] {
            assert!(switch_value_off(v), "{v:?}");
        }
        for v in ["1", "on", "yes", "2", "00", "nope", "off2", "\n0", "o ff"] {
            assert!(!switch_value_off(v), "{v:?}");
        }
    }
}
