//! The flag name list (game/modapi/flag-names.tsv, Modding API spec 9.2; `mod data` reads it) stays one a mod can read:
//! four columns a line, names sorted and each once, no two names of one hash (the game's MurmurHash3 of a flag's name:
//! two names of one hash are a collision), no number of the game's files in a name (a placement's id), a kind and a
//! category of the documented sets, every category explained in docs/modding/flag-names.md and every flag it names in
//! the list.
use game_core::flags::hash;
use regex::Regex;
use std::collections::{BTreeMap, BTreeSet};
use std::path::Path;

/// (what the game keeps: its GameDataList's kinds, lower case)
const KINDS: [&str; 25] = [
    "bool",
    "int",
    "uint",
    "enum",
    "boolexp",
    "string",
    "float",
    "struct",
    "intarray",
    "uintarray",
    "floatarray",
    "boolarray",
    "enumarray",
    "vector3",
    "uint64",
    "uint64array",
    "int64",
    "int64array",
    "string16",
    "string32",
    "string64array",
    "wstring16",
    "wstring16array",
    "binary",
    "binaryarray",
];

fn read(rel: &str) -> String {
    let path = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..").join(rel);
    String::from_utf8(std::fs::read(&path).unwrap_or_else(|e| panic!("{rel}: {e}"))).expect("UTF-8")
}

fn rows() -> (Vec<String>, Vec<Vec<String>>) {
    let text = read("game/modapi/flag-names.tsv");
    let lines: Vec<&str> = text.split('\n').filter(|l| !l.is_empty() && !l.starts_with('#')).collect();
    let split = |l: &str| l.split('\t').map(str::to_owned).collect::<Vec<_>>();
    (split(lines[0]), lines[1..].iter().map(|l| split(l)).collect())
}

fn doc() -> String {
    read("docs/modding/flag-names.md")
}

#[test]
fn the_hash_is_the_game_s() {
    // (the Voice Language option's hash, as issue #125 gives it)
    assert_eq!(hash(b""), 0);
    assert_eq!(hash(b"OptionData.VoiceLanguage"), 0xA2DC_DC9D);
}

#[test]
fn each_line_is_a_name_a_kind_a_category_and_a_meaning() {
    let (header, body) = rows();
    assert_eq!(header, ["name", "kind", "category", "meaning"]);
    assert!(body.len() > 10000);
    let categories: BTreeSet<String> =
        Regex::new(r"(?m)^\| `(\w+)` \|").unwrap().captures_iter(&doc()).map(|m| m[1].to_owned()).collect();
    assert!(!categories.is_empty(), "the doc's table of categories");
    let game_number = Regex::new(r"[0-9]{9,}").unwrap();
    for r in &body {
        assert_eq!(r.len(), 4, "{r:?}");
        let (name, kind, category, meaning) = (&r[0], &r[1], &r[2], &r[3]);
        assert!(!name.is_empty() && name.bytes().all(|b| (0x21..=0x7e).contains(&b)), "{name}");
        // (a placement's id, or another number of the game's files: a mod makes such a name at run time)
        assert!(!game_number.is_match(name), "{name}");
        assert!(KINDS.contains(&kind.as_str()), "{name}");
        assert!(categories.contains(category), "{name}");
        assert!(!meaning.contains('\r'), "{name}");
    }
}

#[test]
fn every_flag_the_doc_names_is_in_the_list() {
    let names: BTreeSet<String> = rows().1.into_iter().map(|r| r[0].clone()).collect();
    let doc = doc();
    let mut cited: BTreeSet<String> = Regex::new(r"`([A-Z][\w.]*)`")
        .unwrap()
        .captures_iter(&doc)
        .map(|m| m[1].to_owned())
        .filter(|m| m.contains('_') || m.contains('.'))
        .collect();
    // (and the strings of its examples; one ending in "." is a prefix a mod completes)
    cited.extend(
        Regex::new(r#""([A-Z]\w*[._][\w.]*)""#)
            .unwrap()
            .captures_iter(&doc)
            .map(|m| m[1].to_owned())
            .filter(|m| !m.ends_with('.')),
    );
    assert!(cited.len() > 30);
    let missing: Vec<&String> = cited.difference(&names).collect();
    assert!(missing.is_empty(), "{missing:?}");
}

#[test]
fn names_are_sorted_once_and_no_two_share_a_hash() {
    let names: Vec<String> = rows().1.into_iter().map(|r| r[0].clone()).collect();
    let mut sorted = names.clone();
    sorted.sort();
    sorted.dedup();
    assert_eq!(names, sorted, "names sorted, each once");
    let mut seen: BTreeMap<u32, &str> = BTreeMap::new();
    for n in &names {
        if let Some(other) = seen.insert(hash(n.as_bytes()), n) {
            panic!("{n} and {other} hash alike: one is a collision");
        }
    }
}
