//! The Insert menu's About page lists every third-party part Longshot ships (game/mods/menu/src/credits.ts): one entry
//! for each folder of third_party/ but doctest's and Tracy's (neither ships), each licence word found in that
//! folder's PROVENANCE.md, so a part added or a licence changed cannot leave the page behind. (Here, not in the menu's
//! own tests: the mods' test harness reads no file outside the mod.)
use regex::Regex;
use repo_checks::{read, read_lossy, root};

const LEFT_OUT: [&str; 2] = ["doctest", "tracy"]; // (the checks alone use doctest; developer builds alone Tracy)

/// (a credit's licence words as the PROVENANCE files may write them)
fn spellings(part: &str) -> Option<&'static [&'static str]> {
    Some(match part {
        "BSD-3-Clause" => &["BSD"],
        "GPL-2.0" => &["GPLv2", "GPL"],
        "GPL-2.0-or-later" | "GPL-3.0-or-later" => &["GPL"],
        "zlib" => &["zlib"],
        "SIL Open Font License 1.1" => &["Open Font License"],
        "CC0" => &["CC0"],
        "MIT" => &["MIT"],
        "Apache-2.0" => &["Apache"],
        "Public domain" => &["public domain", "Public domain"],
        _ => return None,
    })
}

#[test]
fn every_third_party_part_is_credited_with_its_licence() {
    let src = read("game/mods/menu/src/credits.ts");
    let entry =
        Regex::new(r#"\{ folder: "([^"]+)", name: "[^"]+", licence: "([^"]+)", url: "https?://[^"]+" \}"#).unwrap();
    let credits: Vec<(String, String)> =
        entry.captures_iter(&src).map(|m| (m[1].to_owned(), m[2].to_owned())).collect();
    let mut folders: Vec<String> = std::fs::read_dir(root().join("third_party"))
        .unwrap()
        .flatten()
        .filter(|e| e.path().join("PROVENANCE.md").is_file())
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .collect();
    folders.sort();
    let mut failures = Vec::new();
    let mut listed: Vec<&String> = credits.iter().map(|(f, _)| f).collect();
    listed.sort();
    let mut want: Vec<&String> = folders.iter().filter(|f| !LEFT_OUT.contains(&f.as_str())).collect();
    want.dedup();
    if listed != want {
        failures.push(format!("credits.ts lists {listed:?}; third_party has {folders:?} (but {LEFT_OUT:?})"));
    }
    // (a part a credit names apart, "JsonCpp MIT": its licence the last word, its name in the PROVENANCE.md)
    let split = Regex::new(r",? and |, | OR |; ").unwrap();
    for (folder, licence) in &credits {
        let text = read_lossy(&format!("third_party/{folder}/PROVENANCE.md")).to_lowercase();
        for part in split.split(licence) {
            // (a part a credit names apart: what it names must be in the PROVENANCE.md too)
            let part = match part.rsplit_once(' ') {
                Some((who, last)) if spellings(part).is_none() && spellings(last).is_some() => {
                    if !text.contains(&who.to_lowercase()) {
                        failures.push(format!("{folder}: its PROVENANCE.md does not name {who}"));
                    }
                    last
                }
                _ => part,
            };
            match spellings(part) {
                None => failures.push(format!("{folder}: {part:?} is no licence this check knows (add its spellings)")),
                Some(words) if !words.iter().any(|w| text.contains(&w.to_lowercase())) => {
                    failures.push(format!("{folder}: its PROVENANCE.md does not say {part}"))
                }
                _ => {}
            }
        }
    }
    assert!(failures.is_empty(), "{}", failures.join("; "));
}
