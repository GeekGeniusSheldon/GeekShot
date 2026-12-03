//! The GPU drivers' shader caches of the game's own (Linux): the builder names them in the game's environment before
//! it starts the game, so the drivers inside the sandbox write under `$XDG_CACHE_HOME/longshot/` (`mesa/`, `nvidia/`)
//! and never the shared `~/.cache/mesa_shader_cache` or `~/.cache/nvidia`, which the compositor's and the browsers'
//! drivers read too (a game taken over could plant an entry there for them). A folder the player or Steam named
//! (`MESA_SHADER_CACHE_DIR`, `MESA_GLSL_CACHE_DIR`, `__GL_SHADER_DISK_CACHE_PATH`) is kept. A portable launcher's
//! (crate::portable) are in `driver-cache/` of its cache instead. The builder's fence grants
//! whichever folder the variables name (build_core::sandbox_linux rules, when it is narrow). Windows: the AppContainer's own folder (nothing here).

use std::ffi::OsString;
use std::path::{Path, PathBuf};

/// The variables to set for a game started with `get`'s environment: (name, folder) for each cache the player named
/// none of, under the cache home (`XDG_CACHE_HOME` when it is a whole path, else `HOME/.cache`). NVIDIA's only when
/// `nvidia` (its driver is loaded: `/dev/nvidiactl`). `portable`: a portable launcher's folder for them, in place of
/// the cache home's `longshot/`.
#[must_use]
pub fn plan(
    get: impl Fn(&str) -> Option<OsString>,
    nvidia: bool,
    portable: Option<&Path>,
) -> Vec<(&'static str, PathBuf)> {
    let set = |k: &str| get(k).is_some_and(|v| !v.is_empty());
    let home = get("XDG_CACHE_HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .or_else(|| get("HOME").map(PathBuf::from).filter(|p| p.is_absolute()).map(|h| h.join(".cache")));
    let own = portable.map(Path::to_path_buf).or_else(|| home.map(|h| h.join("longshot")));
    let Some(own) = own else { return Vec::new() };
    let mut out = Vec::new();
    if !set("MESA_SHADER_CACHE_DIR") && !set("MESA_GLSL_CACHE_DIR") {
        out.push(("MESA_SHADER_CACHE_DIR", own.join("mesa")));
    }
    if nvidia && !set("__GL_SHADER_DISK_CACHE_PATH") {
        out.push(("__GL_SHADER_DISK_CACHE_PATH", own.join("nvidia")));
    }
    out
}

/// [`plan`] for this process's environment applied to `cmd` (Linux; nothing elsewhere): each folder made, its
/// variable set when it could be.
pub fn apply(cmd: &mut std::process::Command) {
    if !cfg!(target_os = "linux") {
        return;
    }
    // (the launcher's cache, as it names it; a builder started directly in a portable copy: the data folder)
    let portable = crate::portable::own_data().map(|data| {
        let cache = std::env::var_os("LONGSHOT_CACHE").map(PathBuf::from).filter(|p| p.is_absolute());
        cache.unwrap_or(data).join("driver-cache")
    });
    for (name, dir) in plan(|k| std::env::var_os(k), Path::new("/dev/nvidiactl").exists(), portable.as_deref()) {
        if std::fs::create_dir_all(&dir).is_ok() {
            cmd.env(name, &dir);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn env<'a>(vars: &'a [(&str, &str)]) -> impl Fn(&str) -> Option<OsString> + 'a {
        move |k| vars.iter().find(|(n, _)| *n == k).map(|(_, v)| OsString::from(v))
    }

    #[test]
    fn the_caches_are_longshots_own_unless_one_is_named() {
        // (whole paths where the check runs: /h, or C:/h on Windows, where a path from / alone is not whole)
        let root = if cfg!(windows) { "C:" } else { "" };
        let (h, c) = (format!("{root}/h"), format!("{root}/c"));
        let p = plan(env(&[("HOME", &h)]), true, None);
        assert_eq!(
            p,
            vec![
                ("MESA_SHADER_CACHE_DIR", PathBuf::from(format!("{h}/.cache/longshot/mesa"))),
                ("__GL_SHADER_DISK_CACHE_PATH", PathBuf::from(format!("{h}/.cache/longshot/nvidia"))),
            ]
        );
        assert_eq!(
            plan(env(&[("HOME", &h), ("XDG_CACHE_HOME", &c)]), false, None)[0].1,
            PathBuf::from(format!("{c}/longshot/mesa"))
        );
        assert_eq!(
            plan(env(&[("HOME", &h), ("XDG_CACHE_HOME", "rel")]), false, None)[0].1,
            PathBuf::from(format!("{h}/.cache/longshot/mesa"))
        );
        assert!(
            plan(
                env(&[("HOME", &h), ("MESA_GLSL_CACHE_DIR", "/m"), ("__GL_SHADER_DISK_CACHE_PATH", "/n")]),
                true,
                None
            )
            .is_empty()
        );
        assert_eq!(plan(env(&[("HOME", &h)]), false, None).len(), 1, "no NVIDIA driver: none of its");
        assert!(plan(env(&[]), true, None).is_empty(), "no home: none");
        let portable = PathBuf::from(format!("{c}/driver-cache"));
        assert_eq!(
            plan(env(&[("HOME", &h)]), false, Some(&portable))[0].1,
            portable.join("mesa"),
            "a portable launcher's"
        );
    }
}
