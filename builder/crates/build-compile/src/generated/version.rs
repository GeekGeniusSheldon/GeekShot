//! Which Longshot a build is: the release it came from and a fingerprint of its sources, given to
//! `host/version.c` and `gpu/vk/vk_version.cpp` alone (two one-line files: a new version compiles them and nothing
//! else). The game prints it first in its log and in the Insert menu, so a report says what was run.
//!
//! The release: `LONGSHOT_VERSION`, else a `VERSION` or `version.txt` file at the root (a release's tools have no
//! history), else `git describe` of version tags in a checkout. The fingerprint hashes the game's sources and the
//! builder's own (`host/`, `gpu/`, `builder/crates/`: the new builder's lifter changes the game's code as much as `host/`
//! does), line ends aside, so even an "unknown" build can be traced to the tree it came from.

use std::path::Path;
use std::process::Command;

/// The folders the fingerprint covers, under the root.
const SOURCES: [&str; 3] = ["host", "gpu", "builder/crates"];
/// The files it covers in them: what an `#include` can name, the shaders, the builder's Rust.
const EXTS: [&str; 16] =
    ["c", "cc", "cpp", "h", "hpp", "inc", "inl", "def", "py", "glsl", "comp", "vert", "frag", "spv", "rs", "toml"];

/// The release's name.
pub fn release(root: &Path, env: Option<&str>) -> String {
    if let Some(v) = env.map(str::trim).filter(|v| !v.is_empty()) {
        return v.to_string();
    }
    for file in ["VERSION", "version.txt"] {
        if let Ok(t) = std::fs::read_to_string(root.join(file))
            && let Some(l) = t.lines().next().map(str::trim).filter(|l| !l.is_empty())
        {
            return l.to_string();
        }
    }
    if root.join(".git").exists() {
        let out = Command::new("git")
            .arg("-C")
            .arg(root)
            .args(["describe", "--tags", "--always", "--dirty", "--match", "v[0-9]*"])
            .output();
        if let Some(o) = out.ok().filter(|o| o.status.success()) {
            let name = String::from_utf8_lossy(&o.stdout).trim().to_string();
            if !name.is_empty() {
                return name;
            }
        }
    }
    "unknown".to_string()
}

/// The sources' fingerprint: 8 hex digits.
pub fn fingerprint(root: &Path) -> String {
    let mut h = sha1_smol::Sha1::new();
    for top in SOURCES {
        let base = root.join(top);
        let Ok(files) = build_base::fsx::files_under(&base) else { continue };
        for rel in files {
            let skip = rel.components().any(|c| matches!(c.as_os_str().to_str(), Some("__pycache__" | "target")));
            let ext = rel.extension().and_then(|e| e.to_str()).unwrap_or("");
            if skip || !EXTS.contains(&ext) {
                continue;
            }
            let Ok(data) = std::fs::read(base.join(&rel)) else { continue };
            let name = format!("{top}/{}", rel.to_string_lossy().replace('\\', "/"));
            h.update(name.as_bytes());
            h.update(b"\0");
            h.update(&crlf_to_lf(&data));
            h.update(b"\0");
        }
    }
    h.digest().to_string()[..8].to_string()
}

/// Windows line ends as Unix ones.
pub fn crlf_to_lf(data: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(data.len());
    let mut i = 0;
    while i < data.len() {
        if data[i] == b'\r' && data.get(i + 1) == Some(&b'\n') {
            i += 1;
            continue;
        }
        out.push(data[i]);
        i += 1;
    }
    out
}

/// `<release> (source <fingerprint>)`, safe as a C string literal on any command line (80 characters at most).
pub fn describe(root: &Path, env: Option<&str>) -> String {
    let text = format!("{} (source {})", release(root, env), fingerprint(root));
    text.chars().map(|c| if c.is_ascii_alphanumeric() || " ._+()/-".contains(c) { c } else { '_' }).take(80).collect()
}

/// The renderer interface's version, `MKWVK_API_VERSION` (`gpu/vk/vk_api.h`): the first 32 bits of the SHA-256 of
/// [`api_headers`]' paths and texts, line ends aside (0, the value without the builder, made 1). Given only to the two
/// files that compare it, `host/rx_backend.c` and `gpu/vk/vk_main.cpp`, which include those headers and so compile
/// again when one changes anyway. A hash, not a number written in the header: two changes to the interface never
/// conflict on it. `scripts/replay_bench.py`'s `api_define` is the same.
pub fn api_define(root: &Path) -> std::io::Result<String> {
    use sha2::Digest as _;
    let mut h = sha2::Sha256::new();
    for rel in api_headers(root)? {
        h.update(rel.as_bytes());
        h.update(b"\0");
        h.update(crlf_to_lf(&std::fs::read(root.join(&rel))?));
        h.update(b"\0");
    }
    let d = h.finalize();
    let v = u32::from_be_bytes([d[0], d[1], d[2], d[3]]).max(1);
    Ok(format!("-DMKWVK_API_VERSION=0x{v:08x}u"))
}

/// The interface's headers: `gpu/vk/vk_api.h` and every header of the tree it reaches by `#include "..."` (each beside
/// the file that names it), as paths from the root with `/`, sorted. A change to a type the interface shares
/// (`game/settings_caps.h`'s `LsRendererStatus`) is a new version too.
pub fn api_headers(root: &Path) -> std::io::Result<Vec<String>> {
    let mut seen = std::collections::BTreeSet::new();
    let mut todo = vec!["gpu/vk/vk_api.h".to_owned()];
    while let Some(rel) = todo.pop() {
        if !seen.insert(rel.clone()) {
            continue;
        }
        let text = String::from_utf8_lossy(&std::fs::read(root.join(&rel))?).into_owned();
        let dir = rel.rsplit_once('/').map_or("", |(d, _)| d);
        for line in text.lines() {
            let Some(name) = line.trim_start().strip_prefix("#include \"").and_then(|r| r.split_once('"')).map(|r| r.0)
            else {
                continue;
            };
            let mut parts: Vec<&str> = if dir.is_empty() { vec![] } else { dir.split('/').collect() };
            for part in name.split('/') {
                match part {
                    ".." => {
                        parts.pop();
                    }
                    "." | "" => {}
                    p => parts.push(p),
                }
            }
            let next = parts.join("/");
            if root.join(&next).is_file() {
                todo.push(next);
            }
        }
    }
    Ok(seen.into_iter().collect())
}

/// The define the two version files are compiled with.
pub fn define(description: &str) -> String {
    format!("-DLONGSHOT_VERSION=\"{description}\"")
}

/// The build stamp's define for `host/version.c` (`LONGSHOT_BUILD_STAMP`): the stamp with what a C string or the
/// channel's JSON can't hold as it is (quotes, backslashes, control characters) left out.
pub fn stamp_define(stamp: &str) -> String {
    let clean: String = stamp.chars().filter(|c| !matches!(c, '"' | '\\') && !c.is_control()).collect();
    format!("-DLONGSHOT_BUILD_STAMP=\"{clean}\"")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_description_is_safe_on_a_command_line() {
        let d = crate::testdir("version");
        std::fs::create_dir_all(d.join("host")).unwrap();
        std::fs::write(d.join("host/a.c"), "int a;\r\n").unwrap();
        let one = fingerprint(&d);
        std::fs::write(d.join("host/a.c"), "int a;\n").unwrap();
        assert_eq!(fingerprint(&d), one, "line ends aside");
        let text = describe(&d, Some("v1.2 \"x\""));
        assert_eq!(text, format!("v1.2 _x_ (source {one})"));
        assert_eq!(define("v"), "-DLONGSHOT_VERSION=\"v\"");
    }

    #[test]
    fn the_api_version_is_the_headers_hash_line_ends_aside() {
        let d = crate::testdir("api_version");
        std::fs::create_dir_all(d.join("gpu/vk")).unwrap();
        std::fs::create_dir_all(d.join("game")).unwrap();
        // (the header's own form: the builder's define, else 0u)
        std::fs::write(
            d.join("gpu/vk/vk_api.h"),
            "#include \"../../game/caps.h\"\r\n#include <stdint.h>\r\n#ifndef MKWVK_API_VERSION\r\n#define MKWVK_API_VERSION 0u\r\n#endif\r\n",
        )
        .unwrap();
        std::fs::write(d.join("game/caps.h"), "typedef struct Caps { int a; } Caps;\n").unwrap();
        assert_eq!(api_headers(&d).unwrap(), ["game/caps.h", "gpu/vk/vk_api.h"]);
        let one = api_define(&d).unwrap();
        // (scripts/replay_bench.py's api_define makes the same: tests/py/test_replay_bench.py has these files')
        assert_eq!(one, "-DMKWVK_API_VERSION=0xc8d7ce39u");
        std::fs::write(
            d.join("gpu/vk/vk_api.h"),
            "#include \"../../game/caps.h\"\n#include <stdint.h>\n#ifndef MKWVK_API_VERSION\n#define MKWVK_API_VERSION 0u\n#endif\n",
        )
        .unwrap();
        assert_eq!(api_define(&d).unwrap(), one, "line ends aside");
        std::fs::write(d.join("game/caps.h"), "typedef struct Caps { int a, b; } Caps;\n").unwrap();
        assert_ne!(api_define(&d).unwrap(), one, "a change to an included header is a new version");
    }
}
