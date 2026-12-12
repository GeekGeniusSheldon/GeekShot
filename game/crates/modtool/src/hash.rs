//! A mod's content hash: the one hash that says which mod's files these are, wherever they came from (a git commit,
//! a release file, a folder).
//!
//! It is the tree hash of the mod's shipped files ([`crate::files`]; `mods_stamp::tree_hash`, the same hash as a
//! system mod's): SHA-256 over `"<path>\n<the file's SHA-256>\n"` for each file in the order of the paths' bytes.
//! A repo's release carries it as `sha256`, the store keeps a mod under it, and git's SHA-1 is never what is trusted.

use std::path::Path;

use crate::error::{Error, Result};
use crate::files;

/// The content hash of the files given (path in the mod with `/`, bytes).
#[must_use]
pub fn of_files<'a>(files: impl IntoIterator<Item = (&'a str, &'a [u8])>) -> String {
    mods_stamp::tree_hash(files)
}

/// The content hash of the mod at `dir` (its shipped files), each file read in parts: a large imported mod is never
/// held in memory.
pub fn of_dir(dir: &Path) -> Result<String> {
    let shipped = files::shipped(dir)?;
    let mut digests = Vec::with_capacity(shipped.len());
    // (one buffer for every file: a mod may have 500,000)
    let mut buf = vec![0u8; 1 << 16];
    for f in &shipped {
        digests.push(of_file(&f.path, &mut buf)?.0);
    }
    Ok(mods_stamp::tree_hash_of_digests(shipped.iter().map(|f| f.rel.as_str()).zip(digests.iter().map(String::as_str))))
}

/// A file's SHA-256 (lower-case hex) and its bytes, read in parts (`buf` the reads').
pub(crate) fn of_file(path: &Path, buf: &mut [u8]) -> Result<(String, u64)> {
    of_file_watched(path, buf, &|| false)
}

/// [`of_file`], given up between its parts when `cancelled` (an error: the caller tells the cancel by its flag).
pub(crate) fn of_file_watched(path: &Path, buf: &mut [u8], cancelled: &dyn Fn() -> bool) -> Result<(String, u64)> {
    use content::archive::Digest as _;
    use std::io::Read as _;
    let mut file = std::fs::File::open(path).map_err(|e| Error::io(path, e))?;
    let mut h = content::archive::Sha256::new();
    let mut size = 0u64;
    loop {
        if cancelled() {
            return Err(Error::io(path, std::io::Error::other("cancelled")));
        }
        match file.read(buf) {
            Ok(0) => break,
            Ok(n) => {
                h.update(&buf[..n]);
                size += n as u64;
            }
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => {}
            Err(e) => return Err(Error::io(path, e)),
        }
    }
    Ok((format!("{:x}", h.finalize()), size))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_order_given_does_not_matter_and_it_is_the_system_mods_hash() {
        let a = of_files([("mod.toml", &b"api = \"0.1\"\n"[..]), ("src/main.ts", &b"x"[..])]);
        let b = of_files([("src/main.ts", &b"x"[..]), ("mod.toml", &b"api = \"0.1\"\n"[..])]);
        assert_eq!(a, b);
        let list =
            format!("mod.toml\n{}\nsrc/main.ts\n{}\n", mods_stamp::hex(&mods_stamp::sha256(b"api = \"0.1\"\n")), {
                mods_stamp::hex(&mods_stamp::sha256(b"x"))
            });
        assert_eq!(a, mods_stamp::hex(&mods_stamp::sha256(list.as_bytes())));
    }

    /// A case's files: path, bytes.
    type Files<'a> = &'a [(&'a str, &'a [u8])];

    /// `vectors/stamp.json`, from the crate's folder.
    const VECTORS: &str = "vectors/stamp.json";

    /// What ships and the content hash, for ports of them (the mods index's checker): paths and whether each ships,
    /// and sets of files (path, bytes in hex) with the content hash of those that ship.
    fn vectors() -> serde_json::Value {
        let ships: Vec<serde_json::Value> = [
            // (files.rs's what_ships)
            "mod.toml",
            "src/main.ts",
            "mod.d.ts",
            "vendor/a@1.0.0/index.js",
            "assets/x.png",
            "README.md",
            "test/a.test.ts",
            "src/a.test.ts",
            "src/env.d.ts",
            ".git/config",
            "src/.hidden",
            "node_modules/a/index.js",
            "package.json",
            "tsconfig.json",
            "tsconfig.build.json",
            "x.tsbuildinfo",
            "old.LSMOD",
            "link.skeleton.gltf",
            "effects/tone.glsl.spv",
            "types/longshot.d.ts",
            "AGENTS.md",
            "data/tsconfig.x.json",
            // (mod asset's copies of the game's files: never, at the root; an asset patch ships)
            "extracted-assets/UI/x.bntx",
            "extracted-assets/.original/UI/x.bntx",
            "sub/extracted-assets/x.bin",
            "romfs/UI/x.bntx.zs.lspatch",
            // (tests and declarations: only under src/, at any depth there)
            "src/ui/panel.test.tsx",
            "src/a.test.mjs",
            "src/a.tests.ts",
            "src/test.ts",
            "src/test/helper.ts",
            "lib/a.test.ts",
            "src/types.d.mts",
            "lib/x.d.ts",
            "tests/x.ts",
            "sub/test/x.ts",
            // (the project files: tsconfig.*.json only at the root, matched as written)
            "tsconfig.x.json",
            "sub/tsconfig.x.json",
            "Tsconfig.json",
            "tsconfig.json5",
            "sub/x.tsbuildinfo",
            // (packages and compiled effects, in any case, anywhere)
            "pack.lsmod",
            "sub/Pack.LsMod",
            "shaders/x.glsl.spv",
            "shaders/x.GLSL.SPV",
            "shaders/x.glsl",
            "shaders/x.spv",
            // (node_modules and dot names at any depth; the other left-out names only at the root)
            "assets/node_modules/a.js",
            "a/b/node_modules/c/d.js",
            "node_modules",
            "assets/.DS_Store",
            ".gitignore",
            "docs/AGENTS.md",
            "sub/types/x.ts",
            "sub/package.json",
            "mise.toml",
            "longshot-lock.json",
            "mod.json",
        ]
        .iter()
        .map(|p| serde_json::json!({"path": p, "ships": crate::files::ships(p)}))
        .collect();
        let cases: &[(&str, Files<'_>)] = &[
            ("a small mod", &[("mod.toml", b"id = \"a/b\"\nversion = \"1.0.0\"\n"), ("src/main.ts", b"export {};\n")]),
            (
                "byte order: upper case before lower, '-' before '/', UTF-8 after ASCII",
                &[
                    ("z.txt", b"z"),
                    ("\u{e9}.txt", b"e"),
                    ("a/b", b"1"),
                    ("a-b", b"2"),
                    ("a.txt", b"a"),
                    ("B.txt", b"B"),
                    ("A/x", b"x"),
                    ("mod.toml", b"api = \"0.1\"\n"),
                ],
            ),
            (
                "files that do not ship are left out of the hash",
                &[
                    ("mod.toml", b"api = \"0.1\"\n"),
                    ("src/main.ts", b"x"),
                    ("src/main.test.ts", b"t"),
                    ("src/env.d.ts", b"d"),
                    ("tsconfig.json", b"{}"),
                    ("tsconfig.build.json", b"{}"),
                    ("data/tsconfig.x.json", b"{}"),
                    ("node_modules/a/index.js", b"n"),
                    ("assets/node_modules/b.js", b"n"),
                    (".git/config", b"g"),
                    ("old.lsmod", b"p"),
                    ("effects/tone.glsl", b"void main() {}\n"),
                    ("effects/tone.glsl.spv", b"\x03\x02\x23\x07"),
                    ("package.json", b"{}"),
                    ("test/a.ts", b"t"),
                    ("vendor/a@1.0.0/index.js", b"v"),
                ],
            ),
            ("binary and empty files", &[("mod.toml", b""), ("assets/blob.bin", b"\x00\xff\n\r\x80")]),
            ("nothing ships", &[("package.json", b"{}"), ("node_modules/x.js", b"x")]),
        ];
        let hashes: Vec<serde_json::Value> = cases
            .iter()
            .map(|(name, files)| {
                // (in the order given, not sorted, where serde_json keeps keys' order: the workspace turns it on)
                let hexed: serde_json::Map<String, serde_json::Value> =
                    files.iter().map(|(p, b)| ((*p).to_owned(), mods_stamp::hex(b).into())).collect();
                let sha256 = of_files(files.iter().filter(|(p, _)| crate::files::ships(p)).map(|(p, b)| (*p, *b)));
                serde_json::json!({"name": name, "files": hexed, "sha256": sha256})
            })
            .collect();
        serde_json::json!({
            "source": "game/crates/modtool/src/hash.rs (the_stamp_vectors_are_current): files::ships, and hash::of_files \
                over the files that ship; LONGSHOT_WRITE_VECTORS=1 cargo test -p modtool writes this file again",
            "ships": ships,
            "hashes": hashes,
        })
    }

    #[test]
    fn the_stamp_vectors_are_current() {
        let path = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join(VECTORS);
        let want = vectors();
        if std::env::var_os("LONGSHOT_WRITE_VECTORS").is_some_and(|v| v == "1") {
            let mut text = serde_json::to_string_pretty(&want).expect("JSON");
            text.push('\n');
            std::fs::write(&path, text).expect("vectors written");
            return;
        }
        let have: serde_json::Value =
            std::fs::read(&path).ok().and_then(|b| serde_json::from_slice(&b).ok()).unwrap_or(serde_json::Value::Null);
        assert!(
            have == want,
            "game/crates/modtool/{VECTORS} is stale (or missing): the code's ships() or content hash changed. \
             Write it again with `LONGSHOT_WRITE_VECTORS=1 cargo test -p modtool the_stamp_vectors` and commit it; \
             its ports (the mods index's checker) must match the new file."
        );
    }
}
