//! builder/tools/Dockerfile is the Linux build environment the build tools are made in (builder/tools/make.sh); the
//! Check tools workflow is kept by hand to match it (same system, packages and PPA), and the sysroot needs GCC 13's
//! libstdc++ (C++20 <format>) from the toolchain PPA, whose source is rewritten to ppa.launchpad.net (main's #2373).
use regex::Regex;
use repo_checks::{read, root, tracked};
use std::collections::BTreeSet;

const DOCKERFILE: &str = "builder/tools/Dockerfile";
const TOOLS_WORKFLOW: &str = ".forgejo/workflows/tools-check.yml";

fn joined(text: &str) -> String {
    text.replace("\\\n", " ")
}

/// Every package an apt-get install names, with the commands' line continuations joined.
fn installs(text: &str) -> BTreeSet<String> {
    let re = Regex::new(r"apt-get install([^&;\n]*)").unwrap();
    re.captures_iter(&joined(text))
        .flat_map(|m| m[1].split_whitespace().filter(|a| !a.starts_with('-')).map(str::to_owned).collect::<Vec<_>>())
        .collect()
}

/// Repository operands, not add-apt-repository's -y/--no-update flags.
fn ppas(text: &str) -> BTreeSet<String> {
    let re = Regex::new(r"add-apt-repository\s+(?:-\S+\s+)*(\S+)").unwrap();
    re.captures_iter(&joined(text)).map(|m| m[1].to_owned()).collect()
}

#[test]
fn packages() {
    let i = installs(&read(DOCKERFILE));
    assert!(i.contains("g++-13") && i.contains("libstdc++-13-dev"), "the Dockerfile has no GCC 13 for the sysroot");
}

#[test]
fn the_check_tools_workflow_is_the_image() {
    let (wf, docker) = (read(TOOLS_WORKFLOW), read(DOCKERFILE));
    let container = Regex::new(r"(?m)^\s*container:\s*(\S+)").unwrap();
    assert_eq!(&container.captures(&wf).expect("container:")[1], "ubuntu:22.04");
    let (a, b) = (installs(&wf), installs(&docker));
    let diff: Vec<&String> = a.symmetric_difference(&b).collect();
    assert!(diff.is_empty(), "{diff:?}");
    assert_eq!(ppas(&wf), ppas(&docker));
}

#[test]
fn ppa_options() {
    let ppa = "ppa:example/testing";
    for flags in ["", "-y ", "--no-update ", "-y --no-update ", "--no-update -y "] {
        let got = ppas(&format!("timeout 180s add-apt-repository {flags}{ppa} && apt-get update"));
        assert_eq!(got, BTreeSet::from([ppa.to_owned()]), "{flags}");
    }
    assert_eq!(ppas(&format!("add-apt-repository -y \\\n --no-update {ppa}")), BTreeSet::from([ppa.to_owned()]));
    assert!(ppas("apt-get update").is_empty());
}

#[test]
fn the_dockerfile_s_ppa() {
    assert_eq!(
        ppas(&read(DOCKERFILE)),
        BTreeSet::from(["ppa:ubuntu-toolchain-r/test".to_owned()]),
        "the Dockerfile's toolchain PPA (GCC 13)"
    );
}

#[test]
fn ppa_from_launchpad_net() {
    // (ppa.launchpadcontent.net, add-apt-repository's choice, answered 503 for hours and every build that added it failed)
    let rewrite =
        "sed -i 's|https://ppa\\.launchpadcontent\\.net/|http://ppa.launchpad.net/|g' /etc/apt/sources.list.d/*.list";
    let adder = Regex::new(r"add-apt-repository\s+(?:-\S+\s+)*ppa:ubuntu-toolchain-r/test").unwrap();
    let mut files = vec![DOCKERFILE.to_owned()];
    files.extend(tracked().into_iter().filter(|f| {
        f.starts_with(".forgejo/workflows/") && f.ends_with(".yml") && !f[".forgejo/workflows/".len()..].contains('/')
    }));
    let mut adders = 0;
    for f in &files {
        if !root().join(f).exists() {
            continue;
        }
        let text = joined(&read(f));
        for m in adder.find_iter(&text) {
            adders += 1;
            let after = &text[m.end()..];
            let at = after.find(rewrite).unwrap_or_else(|| panic!("{f}: the PPA's source is not rewritten"));
            let update = after.find("apt-get update").unwrap_or_else(|| panic!("{f}: no apt-get update after the PPA"));
            assert!(at < update, "{f}: rewritten after the update");
        }
    }
    assert!(adders >= 2, "the Dockerfile's and the Check tools workflow's PPA were not found");
}
