//! Which of a player's `longshot_env.txt` lines the game takes (host/hos_main.c `env_line_allowed`, ported one for
//! one): the game's own switches, and no path. A switch whose value is a path (a file, a folder, a store) is the real
//! environment's or the builder's alone: the plan grants what such a path names, so a shared file must not choose it
//! (`LONGSHOT_SHADER_STORE=...` was the game folder, written: Windows' `GetFullPathNameW` drops a name's trailing dots).

/// The sandbox's own switches: from the real environment only ([`crate::env_own::own`]).
pub fn sandbox_own(name: &str) -> bool {
    crate::env_own::own(name)
}

/// A line of the game's file of switches the game takes, so the one the builder's confinement makes rules from, on
/// both OSes: `HOS_ENV_FILE`'s file (`any`) gives every name but the sandbox's own, a player's longshot_env.txt only
/// what [`line_allowed`] takes (no path).
pub fn taken_from_file(name: &str, value: &str, any: bool) -> bool {
    if any { !sandbox_own(name) } else { line_allowed(name, value) }
}

/// A player's longshot_env.txt line the game takes (host/hos_main.c `env_line_allowed`).
pub fn line_allowed(name: &str, value: &str) -> bool {
    let ours = ["RX_", "HOS_", "LONGSHOT_", "EDEN_", "NVN_", "SDL_"].iter().any(|p| name.starts_with(p));
    if !ours
        || matches!(name, "HOS_ENV_FILE" | "SDL_DYNAMIC_API" | "HOS_CONTROL" | "HOS_CONTROL_PEER_SID")
        || sandbox_own(name)
    {
        return false;
    }
    if name.starts_with("SDL_") && (name.contains("_LIB") || name.contains("GL_DRIVER")) {
        return false;
    }
    if !name.bytes().all(|c| c.is_ascii_uppercase() || c.is_ascii_digit() || c == b'_') {
        return false;
    }
    // (RX_VK_DLSS_DIR too: a player's file naming C:\Users\p\Documents had it read by the container, and DLLs
    // loaded from it; the builder's own %LOCALAPPDATA%\Longshot\ngx needs no switch)
    if crate::env_own::names_path(name) {
        return false;
    }
    let v = value.as_bytes();
    let drive = v.len() >= 2 && v[0].is_ascii_alphabetic() && v[1] == b':';
    // (nor a value Windows reads as a folder: one ending in a dot or a space is the name without them, `...` the
    // current folder)
    !value.contains(['/', '\\']) && !drive && !value.starts_with('~') && !value.ends_with(['.', ' '])
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A player's file names no folder the plan would grant: not the shader store, whatever its value, nor a value
    /// Windows makes the current folder (the game folder).
    #[test]
    fn a_player_s_file_names_no_path() {
        for v in ["...", ".", "..", ". ", ".. ", "x.", "x ", "shaders", "x. .", "C:x"] {
            assert!(!line_allowed("LONGSHOT_SHADER_STORE", v), "LONGSHOT_SHADER_STORE={v:?}");
            assert!(!line_allowed("LONGSHOT_MOD_STORE", v), "LONGSHOT_MOD_STORE={v:?}");
            assert!(!line_allowed("LONGSHOT_NFC_DIR", v), "LONGSHOT_NFC_DIR={v:?}");
        }
        for n in ["HOS_T_STORE", "HOS_T_PATH", "HOS_T_ROOT", "HOS_T_HOME", "HOS_T_DIRS", "HOS_MOD_TESTS_OUT"] {
            assert!(!line_allowed(n, "x"), "{n}");
        }
        for v in ["...", ".", "..", ". ", ".. ", "x.", "x "] {
            assert!(!line_allowed("HOS_T_SWITCH", v), "a switch's value {v:?}: Windows reads it as a folder");
        }
        assert!(line_allowed("HOS_T_SWITCH", "1") && line_allowed("RX_VK_SKIP_CODE", "2c56,ab"), "plain switches");
        assert!(line_allowed("HOS_T_SWITCH", "0.5"), "a number");
        for v in [r"C:\Users\p\Documents", r"D:\ngx", "ngx", r"\\server\share"] {
            assert!(!line_allowed("RX_VK_DLSS_DIR", v), "RX_VK_DLSS_DIR={v:?}: the environment's alone");
        }
    }
}
