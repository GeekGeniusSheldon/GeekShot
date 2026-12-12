//! The Check tools workflow (tools-check.yml; docs/dev/reference/releases.md, "Bumping a tool"): it runs by hand, on a
//! check runner, with no secret, makes each tool twice and uploads nothing to the store; and no workflow here holds the
//! packages token or asks for the release runners' label. (The archives and CI images are made, checked and pushed by
//! MagicBeanAdmin/Release, with their checks there.)
use regex::Regex;
use repo_checks::{read, tracked};

fn check() -> String {
    read(".forgejo/workflows/tools-check.yml")
}

#[test]
fn by_hand_on_a_check_runner() {
    let c = check();
    assert!(Regex::new(r"(?m)^on:\n  workflow_dispatch:\n").unwrap().is_match(&c));
    assert!(!Regex::new(r"(?m)^  (push|pull_request|pull_request_target|schedule):").unwrap().is_match(&c));
    let runs: Vec<&str> =
        Regex::new(r"(?m)^    runs-on: (.*)$").unwrap().captures_iter(&c).map(|m| m.get(1).unwrap().as_str()).collect();
    assert_eq!(runs, ["ci"]);
    for gone in ["secrets.", "enable-openid-connect", "forgejo.token", "RELEASE_TOKEN"] {
        assert!(!c.contains(gone), "{gone}");
    }
}

#[test]
fn each_tool_is_made_twice() {
    let c = check();
    assert!(c.contains("builder/tools/make.sh --out made --check"));
    // (the input reaches the script through env, never pasted into it)
    assert!(!Regex::new(r"run:[^\n]*\$\{\{ *inputs").unwrap().is_match(&c));
    assert!(c.contains("WANTED: ${{ inputs.tools }}"));
}

#[test]
fn node_for_the_actions_is_pinned() {
    // (the Node a job in ubuntu:22.04 installs for its actions: a version and its SHA-256)
    let c = check();
    let pins: std::collections::BTreeSet<&str> = Regex::new(r"NODE_(?:VER|SHA256): (\S+)")
        .unwrap()
        .captures_iter(&c)
        .map(|m| m.get(1).unwrap().as_str())
        .collect();
    assert_eq!(pins.len(), 2, "{pins:?}");
}

#[test]
fn no_workflow_publishes_packages() {
    let release = Regex::new(r"(?m)^\s*runs-on:.*\brelease\b").unwrap();
    let workflows: Vec<String> = tracked()
        .into_iter()
        .filter(|f| f.starts_with(".forgejo/workflows/") && f.ends_with(".yml") && !f[19..].contains('/'))
        .collect();
    assert!(!workflows.is_empty());
    for w in workflows {
        let text = read(&w);
        assert!(!text.contains("PACKAGES_TOKEN"), "{w}");
        assert!(!release.is_match(&text), "{w}");
    }
}
