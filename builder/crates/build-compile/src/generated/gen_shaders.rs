//! The tree's compiled shaders (`scripts/shaders.py all`): the renderer's SPIR-V headers (`gpu/vk/shaders/*_spv.h`,
//! `gpu/vk/host_shaders/*_spv.h`) and the built-in mods' screen effects (`gen/shaders/mods`). Nothing compiled is
//! checked in, so a tree is built only with them made from its sources as they are now: `gen/shaders/STAMP` names each
//! input with its SHA-256 and each output (`out  <path>`), after a first line naming glslang, and a tree whose `STAMP`
//! is missing, names an input that changed or an output that is gone is refused, with the command that makes them. A
//! release's pack carries them; a player's PC compiles none.

use build_core::{Error, Result};
use sha2::Digest;
use std::path::Path;

/// The generated shaders' folder in a tree.
pub const DIR: &str = "gen/shaders";

/// What makes them, said in the refusal.
const MAKE: &str = "make them with `mise run shaders` (python -I -B scripts/shaders.py all)";

/// `Ok` when `root`'s generated shaders are made from its sources as they are now (`STAMP`), else why not.
pub fn check(root: &Path) -> Result<()> {
    let stamp = root.join(DIR).join("STAMP");
    let text = std::fs::read_to_string(&stamp).map_err(|_| {
        Error::player(
            "shaders_not_generated",
            format!("{} is missing: the tree's shaders are not compiled: {MAKE}", stamp.display()),
        )
    })?;
    match stale(root, &text) {
        None => Ok(()),
        Some(rel) => Err(Error::player(
            "shaders_out_of_date",
            format!("{rel} changed since the tree's shaders were compiled ({}): {MAKE}", stamp.display()),
        )),
    }
}

/// The first input `stamp` names that no longer has its SHA-256 under `root` (or is gone), or `None`.
fn stale(root: &Path, stamp: &str) -> Option<String> {
    for line in stamp.lines().skip(1) {
        let Some((digest, rel)) = line.split_once("  ") else {
            return Some(format!("STAMP's line {line:.80}"));
        };
        let file = rel.split('/').fold(root.to_path_buf(), |p, part| p.join(part));
        if digest == "out" {
            if !file.is_file() {
                return Some(rel.to_string());
            }
            continue;
        }
        let now = std::fs::read(file).map(|b| hex(&sha2::Sha256::digest(&b)));
        if now.ok().as_deref() != Some(digest) {
            return Some(rel.to_string());
        }
    }
    None
}

fn hex(bytes: &[u8]) -> String {
    use std::fmt::Write as _;
    bytes.iter().fold(String::with_capacity(bytes.len() * 2), |mut s, b| {
        let _ = write!(s, "{b:02x}");
        s
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    fn scratch(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("gen-shaders-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(d.join(DIR)).unwrap();
        d
    }

    #[test]
    fn a_stamp_whose_inputs_are_unchanged_passes_and_one_changed_or_missing_is_refused() {
        let d = scratch("stamp");
        std::fs::create_dir_all(d.join("gpu/vk/shaders")).unwrap();
        std::fs::write(d.join("gpu/vk/shaders/a.comp"), b"void main() {}\n").unwrap();
        let digest = hex(&sha2::Sha256::digest(b"void main() {}\n"));
        let stamp = d.join(DIR).join("STAMP");
        assert!(check(&d).is_err(), "no STAMP");
        std::fs::write(
            &stamp,
            format!("glslang 16.6.0\n{digest}  gpu/vk/shaders/a.comp\nout  gpu/vk/shaders/a_spv.h\n"),
        )
        .unwrap();
        assert!(check(&d).unwrap_err().to_string().contains("a_spv.h"), "an output gone");
        std::fs::write(d.join("gpu/vk/shaders/a_spv.h"), b"x").unwrap();
        check(&d).unwrap();
        std::fs::write(d.join("gpu/vk/shaders/a.comp"), b"void main() { }\n").unwrap();
        let e = check(&d).unwrap_err().to_string();
        assert!(e.contains("gpu/vk/shaders/a.comp") && e.contains("mise run shaders"), "{e}");
        std::fs::remove_file(d.join("gpu/vk/shaders/a.comp")).unwrap();
        assert!(check(&d).is_err(), "an input gone");
        let _ = std::fs::remove_dir_all(&d);
    }
}
