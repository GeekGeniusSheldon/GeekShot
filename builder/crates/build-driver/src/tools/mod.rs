//! The build tools a build compiles with: tools.lock's compiler, sysroot and libraries, which the builder carries in its
//! bundle, each unpacked at its line's dest (`<root>/tools/<name>`: `longshot-builder dev tools install`,
//! `longshot-packager tools install` for a release's bundle), and the stamps a launcher keys shader caches by
//! (`longshot-builder stamps`). The lock, its archives and their installer are the build-tools crate's; here are
//! Longshot's store ([`store`]) and the command line over all of it ([`cli`]).
//!
//! The compile reads them as the variables of the table below ([`TOOLS`]), set to the bundle's folders: a player's PC's
//! own `LONGSHOT_HEADERS`, `LONGSHOT_MINGW`, ... never stand in for the builder's tools. A developer chooses their own
//! with `LONGSHOT_OWN_TOOLS=1` (the variables, `EMSDK` and the PATH, as before: docs/dev/reference/build.md, "The build
//! tools"); a checkout without them installed (`mise run tools`) takes the variables too.

pub mod cli;
pub mod store;

pub use build_tools::{lock, pack};

use crate::env;
use build_core::{Error, Result};
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

/// Each tool's system, name, and the variable that names its folder to the compile (build-compile's options.rs): the
/// one table of them.
pub const TOOLS: [(&str, &str, &str); 11] = [
    ("linux-x64", "llvm", "LONGSHOT_LLVM"),
    ("linux-x64", "sysroot", "LONGSHOT_SYSROOT"),
    ("linux-x64", "headers", "LONGSHOT_HEADERS"),
    ("linux-x64", "ffmpeg", "LONGSHOT_FFMPEG"),
    ("linux-x64", "sdl", "LONGSHOT_SDL2"),
    ("linux-x64", "openxr", "LONGSHOT_OPENXR"),
    ("windows-x64", "llvm-mingw", "LONGSHOT_MINGW"),
    ("windows-x64", "headers", "LONGSHOT_HEADERS"),
    ("windows-x64", "ffmpeg", "LONGSHOT_FFMPEG"),
    ("windows-x64", "sdl", "LONGSHOT_SDL_DIR"),
    ("windows-x64", "openxr", "LONGSHOT_OPENXR"),
];

/// The tools whose archives the compiler stamp is of, as the stamp names them: what compiles the renderer and its
/// shader translator. (The headers under the name they had in the first tools.lock, `cpm`: Linux's archive is that one
/// still, so its stamp, and the shader caches kept by it, stay.)
pub fn compiler_tools(system: &str) -> &'static [(&'static str, &'static str)] {
    const HEADERS: (&str, &str) = ("headers", "cpm");
    if system == "windows-x64" {
        &[("llvm-mingw", "llvm-mingw"), HEADERS]
    } else {
        &[("llvm", "llvm"), ("sysroot", "sysroot"), HEADERS]
    }
}

/// Whether the tool in `root`'s tools/ is `system`'s, as two systems' have the same folders (`ffmpeg`, `sdl`, `openxr`): by the stamp
/// an install wrote beside it, the hash of that system's line of `root`'s tools.lock. A tree without one (a release's,
/// unpacked for its own system) is taken as it is.
fn of_system(root: &Path, name: &str, system: &str) -> bool {
    let Some(stamp) = build_tools::install::stamp_of(root, name) else { return true };
    let lock = lock::load(&root.join("tools.lock")).unwrap_or_default();
    // (another version's of this system is taken as before; another system's never is)
    !lock.iter().any(|t| t.name == name && t.system != system && t.hash() == stamp)
        || lock.iter().any(|t| t.name == name && t.system == system && t.hash() == stamp)
}

/// The system a build makes the game for: Windows on Windows or with `RX_TARGET=windows`, else Linux.
pub fn target_system(get: impl Fn(&str) -> Option<String>) -> &'static str {
    if cfg!(windows) || get("RX_TARGET").is_some_and(|t| t.eq_ignore_ascii_case("windows")) {
        "windows-x64"
    } else {
        "linux-x64"
    }
}

/// A build for macOS on the Mac itself (build-compile's `Settings::macos`): no tools.lock system is its.
fn native_macos(get: &impl Fn(&str) -> Option<String>) -> bool {
    cfg!(target_os = "macos") && !get("RX_TARGET").is_some_and(|t| t.eq_ignore_ascii_case("windows"))
}

/// The builder's tools, by the variable that names each.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ToolVars {
    /// The bundle's folders.
    pub folders: BTreeMap<String, PathBuf>,
    /// `LONGSHOT_OWN_TOOLS=1`: the environment's variables alone.
    pub own: bool,
}

impl ToolVars {
    /// The tools the tree at `root` carries for the build's system, at `<root>/tools/<name>`. A compiler for another
    /// PC (llvm-mingw's Windows programs, for a Windows game built on Linux) is not taken.
    pub fn of_tree(root: &Path) -> ToolVars {
        let own = build_compile::options::on(env("LONGSHOT_OWN_TOOLS").as_deref());
        let system = target_system(env);
        let mut folders = BTreeMap::new();
        // (a native macOS build has no tools in tools.lock: the Mac's own Xcode clang and SDK, Homebrew's libraries, by
        // the variables and the PATH. A checkout's Linux tools, installed for a Linux build, would hand the Darwin plan
        // an ELF compiler and a Linux sysroot for the Apple SDK)
        // (the headers are only headers, the same for every system: they stay)
        let mac = native_macos(&env);
        for (sys, name, var) in TOOLS {
            if mac && name != "headers" {
                continue;
            }
            let here = !(name == "llvm-mingw" && !cfg!(windows));
            let dir = root.join("tools").join(name);
            if sys == system && here && dir.is_dir() && of_system(root, name, system) {
                folders.insert(var.to_string(), dir);
            }
        }
        ToolVars { folders, own }
    }

    /// The value of variable `name` as the compile sees it: the bundle's tool, else (a developer's) the environment's.
    pub fn var(&self, name: &str) -> Option<String> {
        let tool = if self.own { None } else { self.folders.get(name) };
        tool.map(|p| p.display().to_string()).or_else(|| env(name))
    }

    /// The compile's switches: the environment's, the tools' folders over their variables.
    pub fn settings(&self) -> build_compile::Settings {
        build_compile::Settings::from_lookup(|n| self.var(n))
    }

    /// What the build log says of them.
    pub fn describe(&self) -> String {
        if self.own {
            return "the build tools: the developer's own (LONGSHOT_OWN_TOOLS)".into();
        }
        if self.folders.is_empty() {
            return "the build tools: none in the tree (tools/), the environment's variables and the PATH".into();
        }
        let names: Vec<String> =
            self.folders.values().map(|p| p.file_name().unwrap_or_default().to_string_lossy().into_owned()).collect();
        format!("the build tools: the builder's own ({})", names.join(", "))
    }
}

/// The compiler stamp: the SHA-256 of `<name> <sha256>\n` for each of [`compiler_tools`] in that order (two builders
/// with the same one compile the renderer and its shaders alike); `None` when the lock lacks one of them.
pub fn compiler_stamp(tools: &[lock::Tool], system: &str) -> Option<String> {
    use sha2::Digest;
    let mut text = String::new();
    for (tool, n) in compiler_tools(system) {
        text += &format!("{n} {}\n", lock::named(tools, tool, system).ok()?.hash());
    }
    Some(format!("{:x}", sha2::Sha256::digest(text.as_bytes())))
}

/// The two stamps of the tree at `root` (`longshot-builder stamps`): the compiler's ([`compiler_stamp`], of
/// `<root>/tools.lock`) and the shader translator's (the renderer's `LONGSHOT_SHADER_STAMP`, of `gpu/vk`'s sources).
pub fn stamps(root: &Path) -> Result<(String, String)> {
    let path = root.join("tools.lock");
    let lock = lock::load(&path).map_err(|e| Error::player("tools_incomplete", e))?;
    let system = target_system(env);
    let compiler = compiler_stamp(&lock, system).ok_or_else(|| {
        Error::player("tools_incomplete", format!("{} names no compiler for {system}.", path.display()))
    })?;
    let translator = build_compile::generated::shader_stamp::stamp(&root.join("gpu").join("vk"))?;
    Ok((compiler, translator))
}

/// Sources that define the HDR patch, encode its operations and pass it to the preparation renderer.
const HDR_CURVE_SOURCES: [&str; 5] = [
    "game/mods/hdr/src/lib.rs",
    "game/mods/hdr/src/psychov35.rs",
    "game/crates/api/src/services/curve.rs",
    "game/crates/api/src/services/gfx_programs.rs",
    "game/crates/longshot-game/src/programs.rs",
];

/// Use the game's source tree, which can differ from the one that built this builder.
pub(crate) fn hdr_curve_stamp(root: &Path) -> Option<String> {
    let mut key = build_base::key::Key::new();
    for file in HDR_CURVE_SOURCES {
        key.file(root, &root.join(file)).ok()?;
    }
    Some(key.hex())
}

/// The renderer's program cache format of the tree at `root` (`kProgramCacheFormat` in gpu/vk/vk_progcache.cpp): what,
/// beside the translator stamp, says whether a program cache is good for it (a cache of another format is not read).
/// `None` when the tree has no such line.
pub fn program_cache_format(root: &Path) -> Option<u32> {
    let text = std::fs::read_to_string(root.join("gpu/vk/vk_progcache.cpp")).ok()?;
    program_cache_format_in(&text)
}

/// [`program_cache_format`] of the source `text`.
fn program_cache_format_in(text: &str) -> Option<u32> {
    let rest = text.split("constexpr uint32_t kProgramCacheFormat = ").nth(1)?;
    rest.split(';').next()?.trim().parse().ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_hdr_stamp_follows_the_built_games_curve_definition() {
        let tree = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..");
        let root = crate::scratch("hdr-curve-stamp");
        for file in HDR_CURVE_SOURCES {
            let path = root.join(file);
            std::fs::create_dir_all(path.parent().unwrap()).unwrap();
            std::fs::copy(tree.join(file), path).unwrap();
        }
        let initial = hdr_curve_stamp(&root).unwrap();
        assert_eq!(initial, hdr_curve_stamp(&tree).unwrap());
        std::fs::write(root.join("game/mods/hdr/src/psychov35.rs"), b"changed curve").unwrap();
        assert_ne!(initial, hdr_curve_stamp(&root).unwrap());
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn the_program_cache_format_is_the_renderer_s_constant() {
        assert_eq!(
            program_cache_format_in("x\nconstexpr uint32_t kProgramCacheFormat = 3;\n// kProgramCacheFormat"),
            Some(3)
        );
        assert_eq!(program_cache_format_in("constexpr uint32_t kOther = 3;"), None);
        // (the tree's own: the renderer keeps one)
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..");
        assert!(program_cache_format(&root).is_some());
    }

    fn lock_of(c: char) -> Vec<lock::Tool> {
        let l = |n: &str, s: &str, x: char| store::tests::tool(n, "1", s, &x.to_string().repeat(64), 5).lines();
        let text = [
            "# a comment".to_string(),
            l("llvm", "linux-x64", 'a'),
            l("sysroot", "linux-x64", 'b'),
            l("headers", "linux-x64", c),
            l("headers", "windows-x64", 'd'),
        ];
        lock::parse(&text.join("\n")).unwrap()
    }

    /// The checkout's lock: each tool the table names is there, at `tools/<name>`, and nothing else is; every needed one.
    #[test]
    fn the_repository_s_lock_and_the_table_agree() {
        let lock = lock::load(&Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../tools.lock")).unwrap();
        for system in lock::SYSTEMS {
            assert_eq!(lock::missing(&lock, system), Vec::<&str>::new(), "{system}");
            let mut carried: Vec<_> =
                lock.iter().filter(|t| t.system == system && t.carried()).map(|t| t.name.as_str()).collect();
            let mut table: Vec<_> = TOOLS.iter().filter(|t| t.0 == system).map(|t| t.1).collect();
            carried.sort();
            table.sort();
            assert_eq!(carried, table, "{system}");
        }
        // (one headers archive for both, and Linux's stamp the one its shader caches are kept by)
        let headers = |s| lock::named(&lock, "headers", s).unwrap().hash();
        assert_eq!(headers("linux-x64"), headers("windows-x64"));
        assert_eq!(
            compiler_stamp(&lock, "linux-x64").as_deref(),
            Some("193ef47f252de19003f92ae9aac2f7014083f43d5ae8187668a67acfa7a47189"),
            "the compiler changed: players' shader caches are made again (say so in the pull request)"
        );
    }

    #[test]
    fn the_compiler_stamp_is_of_the_compiler_s_lines() {
        use sha2::Digest;
        let h = |c: char| c.to_string().repeat(64);
        let want =
            format!("{:x}", sha2::Sha256::digest(format!("llvm {}\nsysroot {}\ncpm {}\n", h('a'), h('b'), h('c'))));
        assert_eq!(compiler_stamp(&lock_of('c'), "linux-x64"), Some(want));
        assert_eq!(compiler_stamp(&lock_of('c'), "windows-x64"), None, "no llvm-mingw line");
        assert_ne!(compiler_stamp(&lock_of('e'), "linux-x64"), compiler_stamp(&lock_of('c'), "linux-x64"));
    }

    #[test]
    fn another_system_s_tool_of_the_same_folder_is_not_taken() {
        let d = crate::scratch("tools-system");
        let line = |s: &str, x: &str| store::tests::tool("ffmpeg", "1", s, &x.repeat(64), 5).lines();
        std::fs::write(d.join("tools.lock"), format!("{}\n{}\n", line("linux-x64", "a"), line("windows-x64", "b")))
            .unwrap();
        assert!(of_system(&d, "ffmpeg", "windows-x64"), "a release's tree has no stamps");
        std::fs::create_dir_all(d.join(".tools")).unwrap();
        std::fs::write(d.join(".tools/ffmpeg"), format!("{} tools/ffmpeg\n", "a".repeat(64))).unwrap();
        assert!(of_system(&d, "ffmpeg", "linux-x64") && !of_system(&d, "ffmpeg", "windows-x64"));
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn the_bundle_s_tools_win_over_the_pc_s_variables() {
        let v = ToolVars {
            folders: [("LONGSHOT_HEADERS".to_string(), PathBuf::from("/b/tools/headers"))].into(),
            own: false,
        };
        assert_eq!(v.var("LONGSHOT_HEADERS").as_deref(), Some("/b/tools/headers"));
        assert_eq!(v.settings().headers, Some(PathBuf::from("/b/tools/headers")));
        let own = ToolVars { own: true, ..v };
        assert_ne!(own.var("LONGSHOT_HEADERS").as_deref(), Some("/b/tools/headers"));
    }

    #[test]
    fn a_tree_s_tools_are_found_at_their_dests() {
        let d = crate::scratch("tools");
        for n in ["llvm", "sysroot", "headers"] {
            std::fs::create_dir_all(d.join("tools").join(n)).unwrap();
        }
        let v = ToolVars::of_tree(&d);
        if native_macos(&env) {
            assert!(v.folders.keys().all(|k| k == "LONGSHOT_HEADERS"), "a Linux tool for a native macOS build");
        } else if target_system(env) == "linux-x64" {
            assert_eq!(v.folders.get("LONGSHOT_LLVM"), Some(&d.join("tools/llvm")));
            assert_eq!(v.folders.get("LONGSHOT_HEADERS"), Some(&d.join("tools/headers")));
            assert!(!v.folders.contains_key("LONGSHOT_SDL_DIR"), "a Windows tool for a Linux build");
        }
        let _ = std::fs::remove_dir_all(&d);
    }
}
