//! The mods copied into a profile's `mods/` by hand written into its `profile.json`, so that a switch of one can be
//! kept (the builder's `set_mods` and `mod enable` take only a mod the list names) and one copied in later starts off.
//!
//! The first time, every mod found keeps what it did until then (an emulator mod on, a manifest mod off): nothing in a
//! profile says for sure whether it was played, and a mod that was on must not turn off. The list then holds
//! `"mods_recorded"` (`api::loader::list::RECORDED`), which every writer of `profile.json` keeps; a mod found after
//! that is written down off. Each mod written down off is marked `"copied"`.

use std::path::{Path, PathBuf};

use crate::cx::{BuilderCx, OutputMode, PlayRequest};
use crate::profile::{self, Result};

/// The mods of the profile at `dir` that its list does not name written into it, as the game's loader finds them
/// (`cache` the builder's, for its mod store). Their ids. A profile whose list cannot be read is left as it is.
///
/// # Errors
/// The profile cannot be read, locked or written.
pub fn record_mods(dir: &Path, cache: &Path) -> Result<Vec<String>> {
    if !dir.is_dir() {
        return Ok(Vec::new());
    }
    let play = |_: PlayRequest| std::process::ExitCode::FAILURE;
    let no = |_: &crate::cx::Confirmation| false;
    let cx = BuilderCx {
        profile_dir: Some(dir.to_path_buf()),
        game_input: None,
        version_dir: None,
        builds_dir: None,
        release: None,
        cache_dir: cache.to_path_buf(),
        output: OutputMode::Text,
        play: &play,
        confirm: &no,
    };
    let mods: PathBuf = dir.join(profile_mods::MODS);
    profile::edit(dir, |p| {
        // (read under the lock: the loader's own reading of the folders and the list)
        let state = crate::mods_state::read_with(&cx, cx.profile_dir.clone(), &[]);
        let mut done = Vec::new();
        for r in state.loader.rows() {
            if r.system || r.dev || p.entry(&r.id).is_some() {
                continue;
            }
            let Ok(rel) = r.path.strip_prefix(&mods) else { continue };
            let path = rel.to_str().filter(|n| !n.is_empty() && !n.contains(['/', '\\']));
            let path = path.map(|n| format!("{}/{n}", profile_mods::MODS));
            // (the loader's own switch of a mod the list does not name: what it did until the first writing, off after)
            p.write_down(&r.id, path, r.enabled);
            done.push(r.id.clone());
        }
        p.set_recorded();
        Ok(done)
    })
}

#[cfg(test)]
mod tests;
