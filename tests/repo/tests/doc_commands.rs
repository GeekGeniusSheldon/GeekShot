//! The commands the docs show are commands the programs have: every `longshot-builder <command>`, `Longshot.exe
//! <command>`, `... mod <command>` and `... dev <command>` in a code span or fenced block of the docs and READMEs names
//! one the code dispatches, and no doc tells a modder to run the game exe's old `longshot mod <command>`. The known
//! commands are listed here from the code, and each is checked to still be a string its dispatcher matches.
use regex::Regex;
use repo_checks::{read, tracked};
use std::collections::BTreeSet;

const BUILDER: &str = "builder/crates/longshot-builder/src";

fn commands() -> Vec<(String, Vec<&'static str>)> {
    vec![
        (
            format!("{BUILDER}/main.rs"),
            vec![
                "build",
                "check",
                "perf-report",
                "verify",
                "steam-art",
                "doctor",
                "from-source",
                "panic-test",
                "dev",
                "diagnostics",
                "fetch",
                "info",
                "mod",
                "modpack",
                "fits",
                "version-info",
                "help",
                "extract-romfs",
                "game",
                "sandbox-revoke",
                "runtimes",
            ],
        ),
        (format!("{BUILDER}/play.rs"), vec!["play"]),
    ]
}

fn dev_commands() -> Vec<(String, Vec<&'static str>)> {
    vec![
        // (the build's stages: main.rs's DEV_COMMANDS, taken only after `dev`)
        (
            format!("{BUILDER}/main.rs"),
            vec!["build", "runtime", "image", "index", "compile", "prepare", "share", "sources", "stamps", "storage"],
        ),
        (
            format!("{BUILDER}/dev/mod.rs"),
            vec!["discover", "sites", "site-hooks", "lift", "words", "profile", "decode", "facts", "disasm", "tools"],
        ),
    ]
}

fn mod_commands() -> Vec<(String, Vec<&'static str>)> {
    vec![
        (
            "game/crates/modtool/src/lib.rs".into(),
            vec![
                "help",
                "init",
                "types",
                "schema",
                "permissions",
                "check",
                "format",
                "test",
                "run",
                "dev",
                "where",
                "doctor",
                "allow",
                "vendor",
                "pack",
                "shaders",
                "anim",
                "mesh",
                "skeleton",
                "shapes",
                "sites",
                "data",
                "re",
                "serve",
                "source",
                "show",
                "install",
                "update",
                "remove",
                "search",
                "details",
                "installed",
                "resolve",
                "build-state",
                "settings",
                "pin",
                "tags",
                "enable",
                "order",
                "disable",
                "unpin",
                "beta",
                "add",
                "import",
                "emulators",
                "gc",
                "asset",
            ],
        ),
        (
            "game/crates/modtool/src/cmd/live.rs".into(),
            vec![
                "status", "log", "reload", "restart", "relaunch", "eval", "shot", "press", "stick", "sequence",
                "release", "wait", "teleport", "age", "option", "saves", "slots", "watch", "mem", "quit", "raw",
            ],
        ),
    ]
}

/// (a program named in a sentence of a README's file tree, not run)
const PROSE: [&str; 3] = ["or", "with", "the"];

fn names(table: &[(String, Vec<&'static str>)]) -> BTreeSet<&'static str> {
    table.iter().flat_map(|(_, l)| l.iter().copied()).collect()
}

/// The docs and READMEs: docs/**/*.md, README.md, builder/**/README.md, game/**/README*.
fn doc_files() -> Vec<String> {
    tracked()
        .into_iter()
        .filter(|p| !p.split('/').any(|c| c == "node_modules"))
        .filter(|p| {
            (p.starts_with("docs/") && p.ends_with(".md"))
                || p == "README.md"
                || (p.starts_with("builder/") && p.ends_with("/README.md"))
                || (p.starts_with("game/") && p.rsplit('/').next().unwrap().starts_with("README"))
        })
        .collect()
}

/// (line number, text) of each fenced line and each inline code span.
fn code(text: &str) -> Vec<(usize, String)> {
    let span = Regex::new(r"`([^`]+)`").unwrap();
    let (mut out, mut fence) = (Vec::new(), false);
    for (n, line) in text.lines().enumerate() {
        if line.trim_start().starts_with("```") {
            fence = !fence;
        } else if fence {
            out.push((n + 1, line.to_owned()));
        } else {
            out.extend(span.captures_iter(line).map(|m| (n + 1, m[1].to_owned())));
        }
    }
    out
}

#[test]
fn listed_commands_are_dispatched() {
    for table in [commands(), dev_commands(), mod_commands()] {
        for (file, listed) in table {
            let source = read(&file);
            let gone: Vec<&str> = listed.into_iter().filter(|n| !source.contains(&format!("\"{n}\""))).collect();
            assert!(
                gone.is_empty(),
                "{file} no longer matches these commands: update this list and the docs: {gone:?}"
            );
        }
    }
}

#[test]
fn docs_name_real_commands() {
    // (a program at the start of a code span or a code line, maybe after a path or `$ `, then the builder's own flags
    // that may come before `mod`, then its command and the word after it)
    let program = Regex::new(
        r"^\s*(?:\$\s*)?(?:\S*[/\\])?(longshot-builder|Longshot\.exe|Longshot\.x86_64)(?:\s+--(?:profile|output|cache)[ =]\S+)*\s+([a-z][a-z0-9-]*)(?:\s+([a-z][a-z0-9-]*))?",
    )
    .unwrap();
    let old_mod = Regex::new(r"\blongshot mod [a-z]").unwrap();
    let (builder, dev, mods) = (names(&commands()), names(&dev_commands()), names(&mod_commands()));
    let (mut bad, mut seen) = (Vec::new(), 0);
    for doc in doc_files() {
        for (n, span) in code(&read(&doc)) {
            let at = format!("{doc}:{n}: {}", span.trim());
            if old_mod.is_match(&span) {
                bad.push(format!("{at} (the game exe has no mod tools: Longshot.exe mod)"));
            }
            let Some(m) = program.captures(&span) else { continue };
            if PROSE.contains(&&m[2]) {
                continue;
            }
            seen += 1;
            let (command, sub) = (&m[2], m.get(3).map(|s| s.as_str()));
            if !builder.contains(command) {
                bad.push(format!("{at} (no command {command})"));
            } else if command == "mod" && sub.is_some_and(|s| !mods.contains(s)) {
                bad.push(format!("{at} (no mod command {})", sub.unwrap()));
            } else if command == "dev" && sub.is_some_and(|s| !dev.contains(s)) {
                bad.push(format!("{at} (no dev command {})", sub.unwrap()));
            }
        }
    }
    assert!(seen > 100, "the docs' commands were not found: the pattern no longer matches them");
    assert!(bad.is_empty(), "docs name commands the programs do not have:\n{}", bad.join("\n"));
}
