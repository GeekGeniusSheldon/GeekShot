//! Text rules that must stay text (an include, a switch read, a doc anchor): every `wiring.toml` beside the checks.
//!
//! ```toml
//! [[rule]]
//! file = "gpu/vk/vk_draw.cpp"
//! has = ["exact text"]   # and/or lacks = ["..."]
//! why = "what breaks without it"
//! ```
use repo_checks::{Failures, read, root, tracked};
use serde::Deserialize;

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Rule {
    file: String,
    #[serde(default)]
    has: Vec<String>,
    #[serde(default)]
    lacks: Vec<String>,
    why: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Wiring {
    #[serde(default)]
    rule: Vec<Rule>,
}

#[test]
fn every_wiring_rule_holds() {
    let mut f = Failures::default();
    let mut rules = 0;
    for w in tracked().iter().filter(|p| p.ends_with("wiring.toml")) {
        let parsed: Wiring = toml::from_str(&read(w)).unwrap_or_else(|e| panic!("{w}: {e}"));
        for r in parsed.rule {
            rules += 1;
            f.check(!r.why.trim().is_empty(), || format!("{w}: a rule for {} has no why", r.file));
            f.check(!r.has.is_empty() || !r.lacks.is_empty(), || format!("{w}: a rule for {} checks nothing", r.file));
            let Ok(text) = std::fs::read_to_string(root().join(&r.file)) else {
                f.add(format!("{w}: {} does not exist ({})", r.file, r.why));
                continue;
            };
            for n in &r.has {
                f.check(text.contains(n.as_str()), || format!("{w}: {} lacks {n:?} ({})", r.file, r.why));
            }
            for n in &r.lacks {
                f.check(!text.contains(n.as_str()), || format!("{w}: {} has {n:?} ({})", r.file, r.why));
            }
        }
    }
    println!("{rules} wiring rules");
    assert!(rules > 0, "no wiring.toml rule was found: every rule would pass on nothing");
    f.assert_none("wiring.toml rules broken");
}
