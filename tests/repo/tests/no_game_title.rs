//! No file of the tree names the game's title: docs, comments, identifiers, log lines, tests and strings say "the
//! game", and no path carries it. The title's words are spelled in pieces here so this file does not name them. The
//! exceptions are the few places that must name it, each with its reason (ALLOWED_FILES, allowed_spans).
use regex::Regex;
use repo_checks::{root, tracked};

const O: &str = concat!("Ocar", "ina");
const Z: &str = concat!("Zel", "da");

/// Whole files that name it, and why.
const ALLOWED_FILES: [(&str, &str); 12] = [
    ("README.md", "the trademark notice names the game's owner's marks"),
    ("website/src/lib/public-copy.ts", "the website's scrubber: it finds the title in forge text to replace it"),
    ("website/tests/public-copy.test.ts", "the scrubber's tests feed it the title"),
    ("website/tests/publication.test.ts", "the site check's test feeds it the title, to see it rejected"),
    ("builder/crates/game-files/src/title.rs", "the game's own name by title id, for the window's title"),
    ("game/mods/cheats/mod.toml", "the cheats' item and song names, as the game shows them to the player"),
    ("game/mods/cheats/debug.json", "the Debug tools' item and song names, as the game shows them to the player"),
    ("docs/user/images/guide/manifest.json", "the guide shots' sources: each file's path and hash at a past revision"),
    (
        "game/crates/progress/data/catalogue.tsv",
        "the Progress catalogue's tests and effects read and write the game's own flags, by the names the game gives them",
    ),
    (
        "game/crates/progress/strings/en.json",
        "the Progress lines' texts: the game's characters and items, as the game shows them to the player",
    ),
    ("game/crates/progress/strings/fr.json", "the same texts in French"),
    (
        "game/modapi/flag-names.tsv",
        "the game's own flag names (some name the princess), and a save editor's repository in its credits",
    ),
];

const SKIP_DIRS: [&str; 9] =
    [".git", ".jj", "third_party", "node_modules", "target", "work", ".venv", "dist", "__pycache__"];

/// Spans allowed anywhere: names that are not ours to change.
fn allowed_spans() -> Regex {
    let z = Z.to_lowercase();
    Regex::new(
        &[
            r"o{2}t-save-backups".to_owned(), // (the old save script's backup folder, on players' disks)
            r"o{2}t-recomp".to_owned(),       // (an upstream project's name)
            r"O{2}T-SW2SE".to_owned(),        // (a save editor's repository, credited for flag names)
            r"o{2}t-gather-fix".to_owned(),   // (a contributor's fork's branch)
            format!(r"{z}-o{{2}}t-oz"),       // (RenoDX's mod for the game: its folder in RenoDX's repository)
            format!(r"{z}-totk"),             // (another port's folder, TOTKPort)
            format!(r"{z}o{{2}}tr"),          // (a reviewer's handle)
            r"EvilO{2}T".to_owned(),          // (a contributor's handle)
            format!(r"NV_USen_Custom_{Z}\w*"), // (the game's voice files' names)
            format!(r"Item_\w*{Z}\w*"),       // (the game's item keys)
            format!(r"{z}sLullaby"),          // (the song's name in the Mod API)
            format!(r"{Z}'s Lullaby"),        // (that song as the game names it)
            format!(r"{Z} \(Outfits\)"),      // (a mod's own name, in a contributed pipeline list's settings)
            r"GONE\((?:HOS|RX_VK)_O{2}T\w*".to_owned(), // (switches gone: kept so a player who still sets one is told)
            r"`HOS_O{2}T_[A-Z_*]*`".to_owned(), // (those switches in switches.md's list of the gone ones)
        ]
        .join("|"),
    )
    .unwrap()
}

struct Title {
    words: Regex,
    initials: Regex,
    allowed: Regex,
}

impl Title {
    fn new() -> Title {
        Title {
            words: Regex::new(&format!(r"(?i:{O}\s+of\s+time)|(?i:{Z})")).unwrap(),
            initials: Regex::new(r"o{2}t|O{2}T|O[o]t|O[o]T").unwrap(),
            allowed: allowed_spans(),
        }
    }

    /// "file:line: text" of each naming of the title in `text` (the initials as a word or an identifier's part: no
    /// letter or digit before, no lower-case letter or digit after).
    fn hits(&self, rel: &str, text: &str) -> Vec<String> {
        let text = self.allowed.replace_all(text, "");
        let b = text.as_bytes();
        let mut at: Vec<(usize, &str)> = self.words.find_iter(&text).map(|m| (m.start(), m.as_str())).collect();
        for m in self.initials.find_iter(&text) {
            let before = m.start().checked_sub(1).map(|i| b[i]);
            let after = b.get(m.end()).copied();
            if !before.is_some_and(|c| c.is_ascii_alphanumeric())
                && !after.is_some_and(|c| c.is_ascii_lowercase() || c.is_ascii_digit())
            {
                at.push((m.start(), m.as_str()));
            }
        }
        at.sort();
        at.into_iter().map(|(i, s)| format!("{rel}:{}: {s}", text[..i].matches('\n').count() + 1)).collect()
    }
}

#[test]
fn pattern() {
    let t = Title::new();
    let named = [
        format!("{O} of Time"),
        format!("{O}  of  time"),
        Z.to_owned(),
        Z.to_uppercase(),
        concat!("o", "ot_state").into(),
        concat!("hos_", "o", "ot_x").into(),
        concat!("HOS_", "O", "OT_X").into(),
        concat!("O", "otGame").into(),
        concat!("O", "oT's").into(),
        concat!("crates/", "o", "ot/src").into(),
        concat!("control: o", "ot").into(),
    ];
    for text in named {
        assert!(!t.hits("x", &text).is_empty(), "{text}");
    }
    for text in [
        "root",
        "boot_save",
        "foot",
        "Hookshot",
        "shoot",
        "Boot",
        "BOOT_X",
        "ocarina",
        "the game",
        concat!("EvilO", "OT"),
        concat!("o", "ot-save-backups"),
    ] {
        assert!(t.hits("x", text).is_empty(), "{text}");
    }
}

#[test]
fn no_file_names_the_title() {
    let t = Title::new();
    let files: Vec<String> = tracked().into_iter().filter(|f| !f.split('/').any(|c| SKIP_DIRS.contains(&c))).collect();
    assert!(files.len() > 1000);
    let mut found = Vec::new();
    for rel in &files {
        found.extend(t.hits(rel, rel));
        if ALLOWED_FILES.iter().any(|(f, _)| f == rel) {
            continue;
        }
        let Ok(text) = std::fs::read_to_string(root().join(rel)) else { continue };
        if rel == "game/mods/menu/strings/zh-Hans.json" {
            let mut text = text;
            for name in [format!("{O} of Time"), format!("{Z}'s Letter"), format!("{Z}'s Lullaby")] {
                let key = format!("\"{name}\":");
                text = text.replace(&key, "\"\":");
            }
            found.extend(t.hits(rel, &text));
        } else {
            found.extend(t.hits(rel, &text));
        }
    }
    assert!(
        found.is_empty(),
        "say \"the game\" (or name the game's things neutrally), or add an exception with its reason:\n{}",
        found.join("\n")
    );
}

#[test]
fn allowed_files_exist() {
    let missing: Vec<&str> = ALLOWED_FILES.iter().map(|(f, _)| *f).filter(|f| !root().join(f).is_file()).collect();
    assert!(missing.is_empty(), "{missing:?}");
}
