//! The environment variables only the real environment may set: the sandbox's switches and what the builder hands
//! the game (its pipes, its notes, its fds). Never from a player's `longshot_env.txt`, nor from the file `HOS_ENV_FILE`
//! names (which a confined run may be able to write): a run must not be able to turn the next run's sandbox off, or
//! hand it another builder's pipes, through a file (docs/dev/reference/sandbox.md).
//!
//! And the switches whose value is a path ([`names_path`]): a player's file sets none of them, since the Windows
//! plan grants what such a path names (crate::env_line, host/hos_main.c `env_line_allowed`).
//!
//! One list for the builder's Linux and Windows confinement ([`own`]) and the game's C (`host/env_own.h`, written
//! from [`OWN`], [`PATH_TAILS`] and [`PATH_BY_NAME`] by [`c_header`]; a test checks the two match).

/// The names, each whole.
pub const OWN: [&str; 13] = [
    "HOS_SANDBOX",
    "LONGSHOT_BUILDER_PIPES",
    "LONGSHOT_PADS_FD",
    "LONGSHOT_CRASH_BY_BUILDER",
    "LONGSHOT_CRASH_DUMP",
    "LONGSHOT_SANDBOX_NOTE",
    "LONGSHOT_SANDBOX_USER",
    "LONGSHOT_NUP_HANDLE",
    "LONGSHOT_SANDBOX_NEEDS",
    "LONGSHOT_SANDBOX_BY_BUILDER",
    "LONGSHOT_SANDBOX_PRIVATE",
    "LONGSHOT_LOG_PATH",
    "LONGSHOT_CONTROL_BY_BUILDER",
];

/// And every name that starts with this.
pub const OWN_PREFIX: &str = "LONGSHOT_SANDBOX_";

/// The name endings of a switch whose value is a path.
pub const PATH_TAILS: [&str; 7] = ["_FILE", "_DIR", "_DIRS", "_PATH", "_STORE", "_ROOT", "_HOME"];

/// The switches whose value is a file or a folder under a name that does not say so, or that press buttons and
/// menu keys on a timer (a shared file erased a save from the file select).
pub const PATH_BY_NAME: [&str; 32] = [
    "HOS_AUDIO_DUMP",
    "HOS_AUDIO_WB_DUMP",
    "HOS_SHADER_DUMP",
    "HOS_FS_OVERLAY",
    "HOS_INPUT_LIVE",
    "HOS_INPUT_SCRIPT",
    "HOS_SAMPLE_ALL",
    "HOS_SLOW_FRAMES",
    "HOS_CHAIN",
    "HOS_WATCH",
    "HOS_CRASH_TEST",
    "HOS_MOD_TESTS_OUT",
    "HOS_PRESENT_TRACE",
    "LONGSHOT_BUILDER_HOME",
    "LONGSHOT_BUILDER_CHANNEL",
    "LONGSHOT_DEV_MODS",
    "LONGSHOT_PROFILE",
    "LONGSHOT_SHADER_CACHE",
    "LONGSHOT_SHADER_STORE",
    "LONGSHOT_MOD_STORE",
    "RX_VK_SHOTS",
    "RX_VK_SHOT_GO",
    "RX_VK_FRAMELOG",
    "RX_VK_FRAME_LOG",
    "RX_VK_HANG_DUMP",
    "RX_VK_DUMP",
    "RX_VK_DUMP_SPV",
    "RX_VK_DUMP_MESH_SPV",
    "RX_VK_DUMP_STAGES",
    "RX_VK_DUMP_FAILED",
    "RX_VK_IR",
    "RX_VK_MENU_SCRIPT",
];

/// Whether `name` is a switch whose value is a path: one ending in a [`PATH_TAILS`] (and longer than it), or one of
/// [`PATH_BY_NAME`].
#[must_use]
pub fn names_path(name: &str) -> bool {
    PATH_TAILS.iter().any(|t| name.len() > t.len() && name.ends_with(t)) || PATH_BY_NAME.contains(&name)
}

/// Whether `name` is one only the real environment may set.
#[must_use]
pub fn own(name: &str) -> bool {
    OWN.contains(&name) || name.starts_with(OWN_PREFIX)
}

/// `host/env_own.h`'s text, as [`OWN`] and [`OWN_PREFIX`] make it.
#[must_use]
pub fn c_header() -> String {
    let mut s = String::from(
        "/* SPDX-License-Identifier: GPL-3.0-or-later */\n\
         /* (longshot) The environment variables only the real environment may set (host/hos_main.c env_sandbox_own), and\n   \
         the switches whose value is a path, which a player's longshot_env.txt never sets (env_line_allowed).\n   \
         Written from builder/crates/build-core/src/env_own.rs (build_core::env_own::c_header): change the list there, then\n   \
         copy c_header()'s text here; its test fails while the two differ. */\n\
         #pragma once\n\n",
    );
    s.push_str(&format!("#define HOS_ENV_OWN_PREFIX \"{OWN_PREFIX}\"\n"));
    s.push_str("static const char *const hos_env_own[] = {\n");
    for n in OWN {
        s.push_str(&format!("    \"{n}\",\n"));
    }
    s.push_str("    0,\n};\n");
    for (c, list) in [("hos_env_path_tails", &PATH_TAILS[..]), ("hos_env_path_by_name", &PATH_BY_NAME[..])] {
        s.push_str(&format!("static const char *const {c}[] = {{\n"));
        for n in list {
            s.push_str(&format!("    \"{n}\",\n"));
        }
        s.push_str("    0,\n};\n");
    }
    s
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_game_s_c_has_the_same_list() {
        let header = include_str!("../../../../host/env_own.h");
        assert_eq!(
            header,
            c_header(),
            "host/env_own.h differs from build_core::env_own: write c_header()'s text there"
        );
    }

    #[test]
    fn the_names() {
        assert!(own("HOS_SANDBOX") && own("LONGSHOT_SANDBOX_ANYTHING") && own("LONGSHOT_PADS_FD"));
        assert!(!own("HOS_CONTROL") && !own("RX_VK_NOOPT") && !own("LONGSHOT_PROFILE"));
        assert!(names_path("RX_VK_DLSS_DIR") && names_path("HOS_PRESENT_TRACE") && names_path("LONGSHOT_SHADER_STORE"));
        assert!(!names_path("_DIR") && !names_path("RX_VK_NOOPT"));
    }
}
