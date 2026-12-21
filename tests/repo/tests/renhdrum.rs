//! RenHDrum built into the game: third_party/renhdrum's sources as upstream has them, compiled by game/crates/renhdrum
//! into longshot-rs over the game's own libopus, and linked (never loaded) by host/rumble_renhdrum.c.
use repo_checks::{read, root, tracked};

#[test]
fn the_source_is_upstream_s_with_no_dependency() {
    for f in ["Cargo.toml", "src/lib.rs", "src/ffi.rs", "include/renhdrum.h", "NOTICE", "LICENSE-MIT", "LICENSE-APACHE"]
    {
        assert!(root().join("third_party/renhdrum").join(f).is_file(), "{f}");
    }
    let note = read("third_party/renhdrum/PROVENANCE.md");
    assert!(note.contains("upstream: https://github.com/trzz1214/RenHDrum/archive/refs/tags/v0.8.0.tar.gz"));
    assert!(regex::Regex::new(r"\nupstream-sha256: [0-9a-f]{64}\n").unwrap().is_match(&note));
    for label in ["RENHDRUM_SPK_LABEL", "RENHDRUM_MOTOR_LABEL", "RENHDRUM_TRI_LABEL"] {
        assert!(note.contains(label), "{label}");
    }
    assert!(
        regex::Regex::new(r"(?m)^\[dependencies\]\n\s*(^\[|\z)")
            .unwrap()
            .is_match(&read("third_party/renhdrum/Cargo.toml")),
        "RenHDrum gained a dependency: add it to game/crates/renhdrum/Cargo.toml and review its licence"
    );
}

#[test]
fn the_game_builds_it_over_its_own_libopus() {
    let crate_toml = read("game/crates/renhdrum/Cargo.toml");
    let upstream = read("third_party/renhdrum/Cargo.toml");
    let version = regex::Regex::new(r#"(?m)^version = "([^"]+)""#).unwrap().captures(&upstream).unwrap()[1].to_string();
    for n in [
        "path = \"../../../third_party/renhdrum/src/lib.rs\"",
        "build = false",
        "test = false",
        &format!("version = \"{version}\""),
    ] {
        assert!(
            crate_toml.contains(n),
            "game/crates/renhdrum/Cargo.toml lacks {n} (upstream's build.rs would compile a second libopus)"
        );
    }
    assert!(read("longshot-rs/Cargo.toml").contains("renhdrum.workspace = true"));
    assert!(read("longshot-rs/src/lib.rs").contains("pub use renhdrum;"));
    assert!(
        read("builder/crates/build-compile/src/rust_store.rs").contains("\"third_party/renhdrum/src\""),
        "its sources rebuild the game's Rust"
    );
    assert!(read("third_party/opus/sources.txt").split_whitespace().any(|w| w == "src/opus_encoder.c"));
    assert!(read("third_party/renhdrum/build.rs").contains(r#".define("PACKAGE_VERSION", "\"1.5.2\"")"#));
    assert!(read("third_party/opus/PROVENANCE.md").contains("libopus 1.5.2"));
}

#[test]
fn the_host_calls_what_the_header_declares_and_the_crate_defines() {
    let header = read("third_party/renhdrum/include/renhdrum.h");
    assert!(header.contains("#define RENHDRUM_VERSION 0x000800"));
    let module = read("host/rumble_renhdrum.c");
    assert!(module.contains("#include \"../third_party/renhdrum/include/renhdrum.h\""));
    let bound: Vec<String> = regex::Regex::new(r"(?m)^\s*X\([^,]+, (\w+), \(")
        .unwrap()
        .captures_iter(&module)
        .map(|c| c[1].to_string())
        .collect();
    assert!(bound.len() > 40);
    let sources: String = tracked()
        .iter()
        .filter(|f| f.starts_with("third_party/renhdrum/src/") && f.ends_with(".rs"))
        .map(|f| read(f))
        .collect();
    for name in &bound {
        assert!(header.contains(&format!("renhdrum_{name}(")), "{name}: not declared");
        assert!(
            regex::Regex::new(&format!(r"\bfn renhdrum_{name}\b")).unwrap().is_match(&sources),
            "{name}: not defined"
        );
    }
    for word in ["LoadLibrary", "GetProcAddress", "dlopen"] {
        assert!(!module.contains(word), "RenHDrum is linked, never loaded");
    }
}
