//! Every host function the lifted game names itself, a wrap site's wrapper (`wrapper = "..."` in game/sites/sites.toml
//! and the built-in mods' game/mods/<name>/sites.toml), is defined in host/, game/ or gpu/vk/: in C or C++, or in the
//! game side's Rust as an exported `extern "C" fn`. #2617 took hos_disable_camera_centering out of host/mouse_native.c
//! while the patch still called it, and every build of main failed at the link, which no source check saw. (The sites'
//! callbacks are slots, found at run time: build.rs makes those symbols.)
use regex::Regex;
use std::path::{Path, PathBuf};

fn root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..")
}

fn walk(dir: &Path, out: &mut Vec<PathBuf>) {
    for e in std::fs::read_dir(dir).into_iter().flatten().flatten() {
        let p = e.path();
        if p.is_dir() {
            // (a check's own definitions under tests/ are no wrapper the game has; and CI's rust job takes a change
            // there for none of this crate's, scripts/ci_rust_affected.py)
            if e.file_name() != "target" && e.file_name() != "tests" {
                walk(&p, out);
            }
        } else {
            out.push(p);
        }
    }
}

#[test]
fn every_wrap_site_s_wrapper_is_defined() {
    let mut tables = vec![root().join("game/sites/sites.toml")];
    let mut mods: Vec<PathBuf> = std::fs::read_dir(root().join("game/mods"))
        .unwrap()
        .flatten()
        .map(|e| e.path().join("sites.toml"))
        .filter(|p| p.is_file())
        .collect();
    mods.sort();
    tables.extend(mods);
    let mut names = std::collections::BTreeSet::new();
    for t in &tables {
        let value: toml::Value =
            toml::from_str(&std::fs::read_to_string(t).unwrap()).unwrap_or_else(|e| panic!("{}: {e}", t.display()));
        for row in value.get("site").and_then(|s| s.as_array()).into_iter().flatten() {
            if let Some(w) = row.get("wrapper").and_then(|w| w.as_str()) {
                names.insert(w.to_owned());
            }
        }
    }
    assert!(
        !names.is_empty(),
        "no wrap site's wrapper in the site tables (hud.screenUpdate's hos_gameplay_hud_screen)"
    );
    let (mut c, mut rust) = (String::new(), String::new());
    for d in ["host", "game", "gpu/vk"] {
        let mut files = Vec::new();
        walk(&root().join(d), &mut files);
        for p in files {
            let ext = p.extension().and_then(|e| e.to_str()).unwrap_or("");
            let text = || String::from_utf8_lossy(&std::fs::read(&p).unwrap()).into_owned();
            if ext == "c" || ext == "cpp" {
                c += &text();
                c.push('\n');
            } else if ext == "rs" && d == "game" {
                rust += &text();
                rust.push('\n');
            }
        }
    }
    // (a definition: the name, its parameter list, then a body's brace, at the start of a line; or a Rust function
    // exported unmangled under that name, its body's brace after its parameters and return type)
    let missing: Vec<&String> = names
        .iter()
        .filter(|n| {
            let c_def = Regex::new(&format!(r"(?m)^[\w \*]*\b{n}\s*\([^;{{]*\)\s*\{{")).unwrap();
            let rust_def = Regex::new(&format!(
                r#"(?m)^#\[(?:unsafe\()?no_mangle\)?\]\s*(?:#\[[^\n]*\]\s*)*pub (?:unsafe )?extern "C" fn {n}\s*\([^;{{]*\)[^;{{]*\{{"#
            ))
            .unwrap();
            !c_def.is_match(&c) && !rust_def.is_match(&rust)
        })
        .collect();
    assert!(missing.is_empty(), "a wrap site's wrapper defined nowhere in host/, game/ or gpu/vk/: {missing:?}");
}
