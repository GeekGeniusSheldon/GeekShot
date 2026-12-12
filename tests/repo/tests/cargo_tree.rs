//! Two rules on the workspace's dependency graph, asked of `cargo tree` (skipped when the crates are not in cargo's cache):
//! - no build script depends on host-sys: it declares the C host's `hos_*` functions, which only the game's own link
//!   resolves, and on Windows a build script's link stops on them (LNK2019, then LNK1120; what stopped longshot-game's
//!   build script when `content` became one of its build-dependencies);
//! - the game's Rust (longshot-rs) never builds with the mod tools' features: host-sys's, game-sites' and game-core's
//!   `fake` host, serde_json's `preserve_order`, or modtool itself.
use repo_checks::root;
use std::collections::{BTreeMap, BTreeSet};
use std::process::Command;

/// cargo's output for `args`, None when the crates are not in its cache (offline).
fn cargo(args: &[&str]) -> Option<String> {
    let cargo = std::env::var("CARGO").unwrap_or_else(|_| "cargo".into());
    let out = Command::new(cargo).args(args).current_dir(root()).output().expect("cargo");
    let err = String::from_utf8_lossy(&out.stderr);
    if !out.status.success() && err.contains("offline") {
        return None;
    }
    assert!(out.status.success(), "cargo {args:?}: {err}");
    Some(String::from_utf8(out.stdout).expect("cargo's output"))
}

#[test]
fn no_build_script_reaches_host_sys() {
    // (every target's dependencies when cargo's cache has them all, so a Windows-only build-dependency shows on Linux
    // too; else this PC's target's)
    let base = [
        "tree",
        "--workspace",
        "--invert",
        "host-sys",
        "--edges",
        "normal,build",
        "--locked",
        "--offline",
        "--charset",
        "utf8",
        "--format",
        "{p}",
    ];
    let all: Vec<&str> = base.iter().copied().chain(["--target", "all"]).collect();
    let Some(out) = cargo(&all).or_else(|| cargo(&base)) else {
        eprintln!("skipped: the crates are not in cargo's cache (run cargo fetch)");
        return;
    };
    let lines: Vec<&str> = out.lines().collect();
    assert!(lines.first().is_some_and(|l| l.starts_with("host-sys ")), "{}", &out[..out.len().min(500)]);
    // (inverted, a crate's dependents are listed under it: the crates under a [build-dependencies] header, at its
    // column, are crates whose build scripts depend on the crate above the header)
    let mut scripts = Vec::new();
    for (i, line) in lines.iter().enumerate() {
        if line.trim_matches([' ', '│']) != "[build-dependencies]" {
            continue;
        }
        let col: Vec<char> = line.chars().collect();
        let at = col.iter().position(|&c| c == '[').unwrap();
        for below in &lines[i + 1..] {
            let chars: Vec<char> = below.chars().collect();
            match chars.get(at) {
                Some('├' | '└') => {
                    let rest: String = chars[at..].iter().collect();
                    let name = rest.trim_start_matches(['├', '└', '─', ' ']).split(' ').next().unwrap_or("");
                    scripts.push(name.to_owned());
                }
                Some('│') => {}
                _ => break,
            }
        }
    }
    assert!(
        scripts.is_empty(),
        "these crates' build scripts depend on host-sys, which a build script cannot link on Windows: {}",
        scripts.join(", ")
    );
}

#[test]
fn the_game_has_no_fake_host_and_no_preserve_order() {
    let Some(out) =
        cargo(&["tree", "-p", "longshot-rs", "--locked", "--offline", "--prefix", "none", "--format", "{p} [{f}]"])
    else {
        eprintln!("skipped: the crates are not in cargo's cache (run cargo fetch)");
        return;
    };
    let mut crates: BTreeMap<String, BTreeSet<String>> = BTreeMap::new();
    for line in out.lines() {
        let (name, rest) = line.split_once(' ').unwrap_or((line, ""));
        let features = crates.entry(name.to_owned()).or_default();
        if let (Some(a), Some(b)) = (rest.rfind('['), rest.rfind(']')) {
            features.extend(rest[a + 1..b].split(',').filter(|f| !f.is_empty()).map(str::to_owned));
        }
    }
    for name in ["host-sys", "game-sites", "game-core"] {
        assert!(crates.contains_key(name), "{name} is not in the game's tree");
        assert!(!crates[name].contains("fake"), "{name} has its fake host in the game's build");
    }
    assert!(
        !crates.get("serde_json").is_some_and(|f| f.contains("preserve_order")),
        "serde_json's preserve_order is in the game"
    );
    assert!(!crates.contains_key("modtool"), "the game depends on modtool");
}
