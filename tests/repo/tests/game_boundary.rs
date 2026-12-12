//! The line between the generic Switch emulation (host/, gpu/) and the game (game/), in the source:
//! - host/ and gpu/ include nothing of game/ but game/game.h;
//! - game/ includes nothing of host/ or gpu/ but host/game_host.h and the lift's runtime (a <...> header Linux finds in
//!   host/posix is the system's; the script crate's vendored C may include from third_party/, never host/ or gpu/);
//! - no file of host/ or gpu/ names a symbol after the game's title's initials, outside comments and strings;
//! - a host symbol game/ declares for itself is given by host/game_host.h too (no side door);
//! - the data every lifted store or replace site touches (a64_dirty, a64_gpu_pages, hos_site_callee) is defined by
//!   builder/rt/a64_rt.c alone.
//!
//! Includes are followed as the build finds them (build-compile's plan). Then each crossing is planted, one at a time,
//! and must be seen: a check that passes everything is no check.
use regex::{Captures, Regex};
use repo_checks::{read_lossy, root, walk};
use std::collections::BTreeSet;

const SOURCES: [&str; 9] = [".c", ".cc", ".cpp", ".h", ".hh", ".hpp", ".inc", ".inl", ".def"];
/// (third-party code the renderer compiles: not Longshot's, and none of it is the game's)
const NOT_OURS: [&str; 3] = ["gpu/vk/eden/", "gpu/vk/sirit/", "third_party/"];
const GAME_FOR_THE_HOST: &str = "game/game.h";
const HOST_FOR_THE_GAME: &str = "host/game_host.h";
/// (gen/rt: the lift's runtime headers, builder/rt in the repository)
const RUNTIME: [&str; 2] = ["a64.h", "a64_config.h"];
/// (the Win32 API's headers on Linux: host/posix stands in for the system's; a <...> include found there is the system's)
const POSIX: &str = "host/posix/";
/// (a game crate's build script's own -I, to vendored code: game/crates/script/build.rs's QuickJS-ng)
const VENDORED: (&str, &str) = ("game/crates/script/", "third_party/quickjs-ng");
const MODULE_DATA: [&str; 3] = ["a64_dirty", "a64_gpu_pages", "hos_site_callee"];
const LIFT_RUNTIME: &str = "builder/rt/a64_rt.c";

/// (the -I folders, as the plan gives them: the host's and the game's, the renderer's)
fn include_dirs(top: &str) -> &'static [&'static str] {
    match top {
        "host" | "game" => &["host/posix", "host"],
        "gpu" => &["host/posix", "gpu/vk"],
        _ => &[],
    }
}

struct Res {
    include: Regex,
    declared: Regex,
    defined: Regex,
    titled: Regex,
    module_data: Regex,
    comments: Regex,
    host_names: Regex,
    rest_names: Regex,
}

fn res() -> Res {
    Res {
        include: Regex::new(r#"(?m)^[ \t]*#[ \t]*include[ \t]*(["<])([^">\n]+)[">]"#).unwrap(),
        // (a file-level declaration of a function or variable of the host's: an extern, or a prototype; Python's
        // (?!return|else|static|typedef) after the indent is first_word_ok's)
        declared: Regex::new(
            r"\A[ \t]*(?:extern[ \t]+)?(?:[A-Za-z_]\w*[ \t\*]+)+\**((?:hos|rx)_\w+)[ \t]*(?:\([^;{]*\)|\[[^\]]*\])?[ \t]*((?:,[ \t]*\**[ \t]*(?:hos|rx)_\w+[ \t]*)*);",
        )
        .unwrap(),
        // (and a definition there; Python's (?!static|extern|typedef) at column 0 is first_word_ok's)
        defined: Regex::new(
            r"\A(?:[A-Za-z_]\w*[ \t\*]+)+\**((?:hos|rx)_\w+)[ \t]*(?:\([^;]*?\)\s*\{|(?:\[[^\]]*\])?[ \t]*(?:=[^;]*)?[;,])",
        )
        .unwrap(),
        // (the title's initials, spelled o{2}t so this file does not name them)
        titled: Regex::new(r"\b(?:hos_)?o{2}t_\w+").unwrap(),
        module_data: Regex::new(&format!(
            r"(?m)^[ \t]*(?:(?:_Thread_local|thread_local|static|volatile|__thread)[ \t]+)*(?:uint8_t|uint64_t|unsigned char|unsigned long long)[ \t]+({})\b[ \t]*(?:\[[^\]]*\])?[ \t]*[;=]",
            MODULE_DATA.join("|")
        ))
        .unwrap(),
        comments: Regex::new(r"(?s)/\*.*?\*/|//[^\n]*").unwrap(),
        host_names: Regex::new(r"\b(?:hos|rx)_\w+\b").unwrap(),
        rest_names: Regex::new(r"(?:^|,)\s*\**\s*((?:hos|rx)_\w+)").unwrap(),
    }
}

/// Python's re.finditer of a ^-anchored multiline pattern with a negative lookahead on the line's first word: `re` is
/// \A-anchored and tried at each line start whose first word (after `indent`) is not one of `not_first`.
fn line_matches<'t>(re: &Regex, text: &'t str, indent: bool, not_first: &[&str]) -> Vec<(usize, Captures<'t>)> {
    let mut out = Vec::new();
    let mut p = 0;
    while p <= text.len() {
        let line = &text[p..];
        let word_at = if indent { line.len() - line.trim_start_matches([' ', '\t']).len() } else { 0 };
        let word: String = line[word_at..].chars().take_while(|c| c.is_alphanumeric() || *c == '_').collect();
        let mut next = p;
        if !not_first.contains(&word.as_str())
            && let Some(c) = re.captures(line)
        {
            next = p + c.get(0).unwrap().end();
            out.push((p, c));
        }
        match text[next..].find('\n') {
            Some(i) => p = next + i + 1,
            None => break,
        }
    }
    out
}

/// The C or C++ text without its comments and its string and character literals (lines kept).
fn strip(text: &str) -> String {
    let b = text.as_bytes();
    let (mut out, mut i, n) = (Vec::with_capacity(b.len()), 0, b.len());
    while i < n {
        let c = b[i];
        if b[i..].starts_with(b"/*") {
            let j = b[i + 2..].windows(2).position(|w| w == b"*/").map_or(n, |p| i + 2 + p + 2);
            out.extend(vec![b'\n'; b[i..j].iter().filter(|&&x| x == b'\n').count()]);
            i = j;
        } else if b[i..].starts_with(b"//") {
            i = b[i..].iter().position(|&x| x == b'\n').map_or(n, |p| i + p);
        } else if c == b'"' || c == b'\'' {
            let mut j = i + 1;
            while j < n && b[j] != c && b[j] != b'\n' {
                j += if b[j] == b'\\' { 2 } else { 1 };
            }
            out.extend([c, c]);
            i = j + 1;
        } else {
            out.push(c);
            i += 1;
        }
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// The text without its comments (lines kept; strings left, an include's among them).
fn comments_out(r: &Res, text: &str) -> String {
    r.comments.replace_all(text, |m: &Captures| "\n".repeat(m[0].matches('\n').count())).into_owned()
}

/// (quote, name) of each include outside the comments.
fn includes(r: &Res, text: &str) -> Vec<(String, String)> {
    r.include.captures_iter(&comments_out(r, text)).map(|m| (m[1].to_owned(), m[2].to_owned())).collect()
}

/// os.path.normpath of a /-path.
fn normpath(p: &str) -> String {
    let mut parts: Vec<&str> = Vec::new();
    for c in p.split('/') {
        match c {
            "" | "." => {}
            ".." if parts.last().is_some_and(|l| *l != "..") => {
                parts.pop();
            }
            _ => parts.push(c),
        }
    }
    parts.join("/")
}

fn parent(rel: &str) -> &str {
    rel.rsplit_once('/').map_or("", |(d, _)| d)
}

/// Where #include "inc" (or <inc>) of the file rel is found, as a path from the root, or None (a system or generated
/// header).
fn resolve(rel: &str, inc: &str, quote: &str) -> Option<String> {
    let here = parent(rel);
    let top = rel.split('/').next().unwrap();
    let mut bases: Vec<&str> = Vec::new();
    if quote == "\"" {
        bases.push(here);
    }
    bases.extend(include_dirs(top));
    if rel.starts_with(VENDORED.0) {
        bases.push(VENDORED.1);
    }
    for base in bases {
        let cand = normpath(&format!("{base}/{inc}"));
        if root().join(&cand).is_file() {
            return Some(cand);
        }
    }
    if quote != "\"" {
        return None;
    }
    // (a path spelled into another top folder, there or not: where it points)
    let spelled = normpath(&format!("{here}/{inc}"));
    let to = spelled.split('/').next().unwrap();
    (["host", "game", "gpu"].contains(&to) && to != top).then_some(spelled)
}

fn files(top: &str) -> Vec<String> {
    walk(top, &SOURCES, &[])
        .into_iter()
        .filter(|rel| {
            !NOT_OURS.iter().any(|n| rel.starts_with(n)) && !rel.contains("/third_party/") && !rel.contains("/tests/")
        }) // (checks may cut either side)
        .collect()
}

#[derive(Default)]
struct Seen {
    files: usize,
    includes: usize,
}

/// Every crossing of the line in the tree (read(rel) gives a file's text).
fn problems(r: &Res, read: &dyn Fn(&str) -> String, seen: &mut Seen) -> Vec<String> {
    let mut out = Vec::new();
    for top in ["host", "gpu"] {
        for rel in files(top) {
            let text = read(&rel);
            seen.files += 1;
            for (quote, inc) in includes(r, &text) {
                seen.includes += 1;
                if let Some(to) = resolve(&rel, &inc, &quote)
                    && to.starts_with("game/")
                    && to != GAME_FOR_THE_HOST
                {
                    out.push(format!(
                        "{rel} includes {to}: the host and the renderer reach the game through game/game.h"
                    ));
                }
            }
            let names: BTreeSet<String> = r.titled.find_iter(&strip(&text)).map(|m| m.as_str().to_owned()).collect();
            for name in names {
                out.push(format!("{rel} names {name}: a generic file names the game's hooks by game/game.h's names"));
            }
        }
    }
    // (what host/game_host.h declares, with the headers of host/ and gpu/ it includes, followed; what host/ defines)
    let (mut given, mut todo) = (String::new(), vec![HOST_FOR_THE_GAME.to_owned()]);
    let mut done: BTreeSet<String> = todo.iter().cloned().collect();
    while let Some(h) = todo.pop() {
        let text = comments_out(r, &read(&h));
        for (quote, inc) in includes(r, &text) {
            if let Some(to) = resolve(&h, &inc, &quote)
                && (to.starts_with("host/") || to.starts_with("gpu/"))
                && !done.contains(&to)
                && root().join(&to).is_file()
            {
                done.insert(to.clone());
                todo.push(to);
            }
        }
        given += &text;
    }
    let given_names: BTreeSet<&str> = r.host_names.find_iter(&given).map(|m| m.as_str()).collect();
    let mut host_defined = BTreeSet::new();
    for rel in files("host") {
        if !(rel.ends_with(".c") || rel.ends_with(".cc") || rel.ends_with(".cpp")) {
            continue;
        }
        let text = comments_out(r, &read(&rel));
        for (p, m) in line_matches(&r.defined, &text, false, &["static", "extern", "typedef"]) {
            host_defined.insert(m[1].to_owned());
            let whole = m.get(0).unwrap();
            if whole.as_str().ends_with(',') {
                // (the others a definition of several names gives: a, *b, c[2] = ...)
                let end = p + whole.end();
                let rest = &text[end..text[end..].find(';').map_or(text.len(), |i| end + i)];
                host_defined.extend(r.rest_names.captures_iter(rest).map(|c| c[1].to_owned()));
            }
        }
    }
    for rel in files("game") {
        seen.files += 1;
        let text = read(&rel);
        let clean = comments_out(r, &text);
        for (_, m) in line_matches(&r.declared, &clean, true, &["return", "else", "static", "typedef"]) {
            let mut names = vec![m[1].to_owned()];
            names.extend(r.host_names.find_iter(&m[2]).map(|x| x.as_str().to_owned()));
            for name in names {
                if host_defined.contains(&name) && !given_names.contains(name.as_str()) {
                    out.push(format!(
                        "{rel} declares {name}, the host's, which host/game_host.h does not give: a side door"
                    ));
                }
            }
        }
        for (quote, inc) in includes(r, &text) {
            seen.includes += 1;
            match resolve(&rel, &inc, &quote) {
                None => {
                    if quote == "\"" && !RUNTIME.contains(&inc.as_str()) {
                        out.push(format!("{rel} includes \"{inc}\", which is neither the game's nor host/game_host.h"));
                    }
                }
                Some(to) => {
                    if !to.starts_with("game/")
                        && to != HOST_FOR_THE_GAME
                        && !(quote == "<" && to.starts_with(POSIX))
                        && !(to.starts_with("third_party/") && rel.starts_with(VENDORED.0))
                    {
                        out.push(format!("{rel} includes {to}: the game reaches the host through host/game_host.h"));
                    }
                }
            }
        }
    }
    // (the game module's data: defined by the lift runtime, by nothing of host/, gpu/ or game/)
    for top in ["host", "gpu", "game"] {
        for rel in files(top) {
            for m in r.module_data.captures_iter(&strip(&read(&rel))) {
                out.push(format!("{rel} defines {}, the game module's: builder/rt/a64_rt.c defines it", &m[1]));
            }
        }
    }
    let runtime: BTreeSet<String> =
        r.module_data.captures_iter(&strip(&read(LIFT_RUNTIME))).map(|m| m[1].to_owned()).collect();
    for name in MODULE_DATA {
        if !runtime.contains(name) {
            out.push(format!("{LIFT_RUNTIME} does not define {name}: the game module holds it"));
        }
    }
    out
}

fn disk(rel: &str) -> String {
    read_lossy(rel)
}

#[test]
fn the_game_s_line_holds() {
    let r = res();
    let mut seen = Seen::default();
    let found = problems(&r, &disk, &mut seen);
    assert!(
        seen.files >= 100 && seen.includes >= 500,
        "only {} files and {} includes read: the check reads the wrong tree",
        seen.files,
        seen.includes
    );
    assert!(found.is_empty(), "the game's line is crossed:\n  {}", found.join("\n  "));
}

#[test]
fn each_crossing_planted_is_seen() {
    let r = res();
    let planted = [
        ("host/nn_hid.c", "#include \"../game/phases.h\"\n".to_owned(), "a game header's include"),
        ("host/nn_hid.c", format!("int {}_planted(void);\n", concat!("o", "ot")), "a name after the title"),
        (
            "gpu/vk/settings/display.cpp",
            "#include \"../../game/phases.h\"\n".into(),
            "a game header through the renderer's -I gpu/vk",
        ),
        (
            "game/crates/script/shim/qjs_shim.c",
            "#include <control.h>\n".into(),
            "a host header through -I host, with <...>",
        ),
        (
            "game/crates/script/shim/qjs_shim.c",
            "void hos_restart_ask(void);\n".into(),
            "a host symbol host/game_host.h does not give",
        ),
        (
            "host/mark_bitmap.c",
            "uint8_t a64_gpu_pages[A64_DIRTY_PAGES / 8];\n".into(),
            "the GPU page bitmap defined by the host",
        ),
        (
            "host/game_call.c",
            "_Thread_local uint64_t hos_site_callee;\n".into(),
            "the replace sites' callee defined by the host",
        ),
    ];
    let given: String =
        ["host/game_host.h", "host/hos.h", "host/romfs.h"].iter().map(|h| comments_out(&r, &disk(h))).collect();
    assert!(
        !Regex::new(r"\bhos_restart_ask\b").unwrap().is_match(&given),
        "the planted side door, hos_restart_ask, is given by host/game_host.h now: plant another"
    );
    for (at, line, what) in &planted {
        let read = |rel: &str| if rel == *at { format!("{line}{}", disk(rel)) } else { disk(rel) };
        let found = problems(&r, &read, &mut Seen::default());
        assert!(found.iter().any(|p| p.starts_with(at)), "{what} planted in {at} is not seen");
    }
    // (and the vendored code's folder lets nothing of the host through: a host header planted in the script crate's shim)
    let shim = "game/crates/script/shim/qjs_shim.c";
    let read = |rel: &str| if rel == shim { format!("#include \"hos.h\"\n{}", disk(rel)) } else { disk(rel) };
    let found = problems(&r, &read, &mut Seen::default());
    assert!(
        found.iter().any(|p| p.starts_with(&format!("{shim} includes host/hos.h"))),
        "host/hos.h's include planted in {shim} is not seen"
    );
}
