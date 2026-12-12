//! Anchors from code to the docs that hold its rules (`// doc: docs/dev/reference/architecture.md#rules-from-mkw`):
//! every anchor in our own code (host/, game/, gpu/, scripts/; not eden, sirit or third_party) names a file under docs/
//! that exists and, after #, a heading in it (GitHub's anchor for it). The functions that enforce a documented rule
//! keep theirs (REQUIRED): an agent reading one sees where its rule is written before it "simplifies" it away.
use regex::Regex;
use repo_checks::{read, read_lossy, root, walk};
use std::collections::{BTreeMap, BTreeSet};

const DIRS: [&str; 4] = ["host", "game", "gpu", "scripts"];
const SKIP: [&str; 7] = ["eden", "sirit", "third_party", "__pycache__", "node_modules", "bin", "obj"];
const EXTS: [&str; 12] = [".c", ".cc", ".cpp", ".h", ".hpp", ".py", ".cs", ".sh", ".comp", ".frag", ".vert", ".glsl"];
const RULES: &str = "docs/dev/reference/architecture.md#rules-from-mkw";
const FG_RULES: &str = "docs/dev/reference/architecture.md#frame-generations-presents";
/// (the functions behind architecture.md's rules, each with the anchor kept just above it: file, the line the
/// function's comment or definition starts with, the anchor's target)
const REQUIRED: [(&str, &str, &str); 12] = [
    ("gpu/vk/vk_replay.cpp", "/// A submit on the replay thread: replayed as far", RULES),
    ("gpu/vk/vk_memory.cpp", "// (and the game's pools up to capture_pool_mb", RULES),
    ("gpu/vk/vk_replay.cpp", "void register_texture_queued(", RULES),
    ("gpu/vk/vk_replay.cpp", "// (the GPU's time as the game measures it", RULES),
    ("gpu/vk/vk_draw.cpp", "/// A clear after draws of the open pass", RULES),
    ("gpu/vk/vk_draw.cpp", "/// A draw that samples a target this pass already wrote", RULES),
    (
        "gpu/vk/vk_framegen.cpp",
        "/// (longshot) Whether display_main shows a fixed multiplier's set at its times",
        FG_RULES,
    ),
    ("gpu/vk/vk_framegen.cpp", "/// (longshot) The GPU's delay that a fixed multiplier's sets are shown at", FG_RULES),
    ("gpu/vk/vk_framegen.cpp", "/// Present ahead (display_main): a set's copies go to the GPU together", FG_RULES),
    ("gpu/vk/vk_replay.cpp", "/// (longshot) The frame slots present_image uses while frame generation runs", FG_RULES),
    ("gpu/vk/vk_main.cpp", "// (longshot) A fixed frame generation multiplier's set is presented ahead", FG_RULES),
    ("gpu/vk/vk_paint.cpp", "// (in a window, what a present's copy used is let go this many presents later", FG_RULES),
];

fn anchor() -> Regex {
    // (Python's lookahead (?=[\s)]|$) is a following group here: the target and fragment are what is captured)
    Regex::new(r"(?://|#)\s*doc: (\S+?)(?:#([^\s)]+))?(?:[\s)]|$)").unwrap()
}

/// GitHub's anchor for a Markdown heading: lower case, the punctuation left out (not - or _), spaces as -.
fn slug(heading: &str) -> String {
    heading
        .trim()
        .to_lowercase()
        .chars()
        .filter(|c| c.is_alphanumeric() || *c == '_' || *c == '-' || *c == ' ')
        .collect::<String>()
        .replace(' ', "-")
}

/// Every heading's anchor in a Markdown file (a repeated one gets -1, -2 ...); fenced code is not headings.
fn anchors_of(doc: &str) -> BTreeSet<String> {
    let heading = Regex::new(r"^#{1,6}\s+(.*?)\s*#*\s*$").unwrap();
    let (mut seen, mut out, mut fence) = (BTreeMap::<String, usize>::new(), BTreeSet::new(), false);
    for line in read(doc).lines() {
        if line.trim_start().starts_with("```") {
            fence = !fence;
        }
        if fence {
            continue;
        }
        if let Some(m) = heading.captures(line) {
            let s = slug(&m[1]);
            let n = seen.entry(s.clone()).or_default();
            out.insert(if *n == 0 { s.clone() } else { format!("{s}-{n}") });
            *n += 1;
        }
    }
    out
}

/// anchors: (where, target file, fragment); the ones that do not resolve, as messages.
fn check(anchors: &[(String, String, Option<String>)]) -> Vec<String> {
    let (mut bad, mut cache) = (Vec::new(), BTreeMap::<String, BTreeSet<String>>::new());
    for (at, target, frag) in anchors {
        if !target.starts_with("docs/") || !root().join(target).is_file() {
            bad.push(format!("{at}: {target} is not a file under docs/"));
            continue;
        }
        if let Some(frag) = frag {
            let heads = cache.entry(target.clone()).or_insert_with(|| anchors_of(target));
            if !heads.contains(frag) {
                bad.push(format!("{at}: {target} has no heading #{frag}"));
            }
        }
    }
    bad
}

fn one(target: &str, frag: Option<&str>) -> Vec<(String, String, Option<String>)> {
    vec![("x".into(), target.into(), frag.map(Into::into))]
}

#[test]
fn the_anchor_rule() {
    assert_eq!(slug("Rules from MKW"), "rules-from-mkw");
    assert_eq!(slug("Frame generation's presents"), "frame-generations-presents");
    assert_eq!(slug("4. The lessons from MKW, as rules here"), "4-the-lessons-from-mkw-as-rules-here");
    assert_eq!(slug("Graphics pipeline `state` (A/B)"), "graphics-pipeline-state-ab");
    assert_eq!(slug("rx_vk_occ_queries and RX_VK_PACE"), "rx_vk_occ_queries-and-rx_vk_pace");
    let m = anchor().captures("// doc: docs/a.md#b-c (rule 1)").unwrap();
    assert_eq!((&m[1], m.get(2).map(|g| g.as_str())), ("docs/a.md", Some("b-c")));
    let m = anchor().captures("# doc: docs/a.md").unwrap();
    assert_eq!((&m[1], m.get(2).map(|g| g.as_str())), ("docs/a.md", None));
    assert!(!check(&one("docs/dev/reference/architecture.md", Some("no-such-heading"))).is_empty());
    assert!(!check(&one("docs/none.md", None)).is_empty());
    assert!(check(&one("docs/dev/reference/architecture.md", Some("rules-from-mkw"))).is_empty());
    assert!(!check(&one("assets/none.md", None)).is_empty());
    assert!(check(&one("docs/modding/ui.md", Some("free-drawing-canvas"))).is_empty());
    assert!(
        !check(&one("assets/modding/docs/ui-channel.md", Some("canvas"))).is_empty(),
        "the modding docs' old place"
    );
}

#[test]
fn every_anchor_resolves_and_the_rules_keep_theirs() {
    let re = anchor();
    let mut found = Vec::new();
    for top in DIRS {
        for f in walk(top, &EXTS, &SKIP) {
            for (n, line) in read_lossy(&f).lines().enumerate() {
                for m in re.captures_iter(line) {
                    found.push((format!("{f}:{}", n + 1), m[1].to_owned(), m.get(2).map(|g| g.as_str().to_owned())));
                }
            }
        }
    }
    let mut bad = check(&found);
    for (path, marker, target) in REQUIRED {
        let text = read(path);
        let lines: Vec<&str> = text.lines().collect();
        let at: Vec<usize> = (0..lines.len()).filter(|&i| lines[i].trim_start().starts_with(marker)).collect();
        if at.len() != 1 {
            bad.push(format!(
                "{path}: {marker:?} is not there once (found {}): the anchor's place moved, update REQUIRED",
                at.len()
            ));
        } else if at[0] == 0 || !lines[at[0] - 1].contains(&format!("doc: {target}")) {
            bad.push(format!("{path}:{}: no doc: {target} just above {marker:?}", at[0]));
        }
    }
    assert!(bad.is_empty(), "doc anchors:\n  {}", bad.join("\n  "));
    println!("doc anchors: {}, each resolves; the {} rules' functions keep theirs", found.len(), REQUIRED.len());
}
