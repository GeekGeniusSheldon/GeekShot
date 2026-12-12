//! Every crate of the Cargo workspace (the root Cargo.toml's members) has a README.md beside its Cargo.toml: what it
//! is, what it owns, its main types or entry points, who uses it and how to test it (as `mod check` asks of each
//! built-in mod, game/crates/modtool's check_built_in).
use repo_checks::{read, root};

fn members() -> Vec<String> {
    let manifest: toml::Value = toml::from_str(&read("Cargo.toml")).expect("Cargo.toml");
    let members = manifest["workspace"]["members"].as_array().expect("workspace.members");
    let mut out: Vec<String> = members
        .iter()
        .map(|m| m.as_str().expect("a member is a path").to_owned())
        .filter(|m| {
            assert!(!m.contains('*'), "{m}: a glob member; this check reads paths");
            root().join(m).join("Cargo.toml").is_file()
        })
        .collect();
    out.sort();
    out
}

#[test]
fn members_found() {
    assert!(members().len() > 10);
}

#[test]
fn every_crate_has_a_readme() {
    let missing: Vec<String> = members().into_iter().filter(|m| !root().join(m).join("README.md").is_file()).collect();
    assert!(
        missing.is_empty(),
        "a crate lacks its README.md: what it is, owns, its main types, who uses it, its tests: {missing:?}"
    );
}
