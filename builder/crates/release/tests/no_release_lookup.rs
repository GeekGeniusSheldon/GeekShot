//! The builder does not update itself (docs/dev/reference/releases.md): the Longshot Launcher reads Longshot's signed
//! releases and installs and updates each version's longshot-builder. Nothing in it or the game asks a server for a
//! release: no GitHub link, no release lookup, no game update check (host/hos_update.c is gone), none of the old
//! self-update's hooks, and no standalone builder beside longshot-builder.
use regex::Regex;
use std::path::{Path, PathBuf};

fn root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..")
}

/// (the code that used to ask GitHub for a release or install a newer builder, and must not now)
const SOURCES: [&str; 4] = [
    "host/hos_main.c",
    "game/crates/longshot-game/src/lib.rs",
    "builder/crates/longshot-builder/src/main.rs",
    "builder/crates/build-driver/src/sources.rs",
];

#[test]
fn no_builder_looks_for_a_release() {
    for rel in SOURCES {
        let text = std::fs::read_to_string(root().join(rel)).unwrap_or_else(|e| panic!("{rel}: {e}"));
        for pattern in [
            r"api\.github\.com",
            r#"github\.com/[^/\s"]+/(Longshot|Hookshot)/releases"#,
            r"releases/latest",
            r"NotRexed[/]Longshot",
            r"hos_update_check",
            r"LONGSHOT_LATEST_TAG",
            r"LONGSHOT_LINUX_LIST",
            r"latest_tag",
            r"update.builder",
            r"--fetched",
            r"run_latest_setup",
        ] {
            assert!(!Regex::new(pattern).unwrap().is_match(&text), "{rel}: {pattern}");
        }
    }
    assert!(!root().join("host/hos_update.c").exists(), "the game's own update check is back");
}

#[test]
fn the_standalone_builders_are_gone() {
    // (a release ships longshot-builder alone: no AppImage, no Windows builder or setup; recomplauncher.json stays,
    // longshot-builder's own, for RecompLauncher's release zip)
    for gone in [
        "builder/LongshotBuilder",
        "builder/setup",
        "builder/linux",
        "scripts/linux/appimage.sh",
        "scripts/builder_package.py",
    ] {
        assert!(!root().join(gone).exists(), "{gone}");
    }
}
