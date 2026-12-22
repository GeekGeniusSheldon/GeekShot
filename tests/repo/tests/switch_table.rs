//! The switch table (gpu/vk/switches.def, switches.h) against the source: every RX_, HOS_ and LONGSHOT_ name the
//! source reads has a row, every row is read somewhere, a removed name (GONE) is read nowhere, and a SETTING row and its
//! system mod's setting name each other. A read is a whole literal "RX_..." in code under gpu/, host/ or game/ (not a
//! comment), the like in the game's Rust (outside tests and the fake host), a -DNAME="RX_..." the builder hands a C
//! file, or a row's name in the builder's code that gives the game its environment. Then switches.h compiled alone:
//! find() on the sorted table and report() on made-up environments. Also the two switches removed before the table
//! (RX_SOFT_WRITE_WATCH, LONGSHOT_OCCLUSION_OFF) stay unread anywhere, with their defaults kept.
use regex::Regex;
use repo_checks::{Failures, read, read_lossy, root, walk};
use std::collections::{BTreeMap, BTreeSet};
use std::process::Command;

const KINDS: [&str; 6] = ["diag", "tune", "kill", "attempt", "hw", "player"];
const TYPES: [&str; 5] = ["bool", "int", "float", "string", "enum"];
/// (literals that start a family of switches and are matched against the environment's names, not read themselves:
/// the program cache's stamp in gpu/vk/vk_shader.cpp hashes every set switch that begins with one, and
/// build_core::env_own's OWN_PREFIX names those only the real environment sets)
const PREFIXES: [&str; 9] = [
    "LONGSHOT_SANDBOX_",
    "RX_VK_FOLLOW",
    "RX_VK_GP_",
    "RX_VK_MARKERS",
    "RX_VK_MESH",
    "RX_VK_MMA",
    "RX_VK_NAN",
    "RX_VK_NATIVE",
    "RX_VK_NETWORK",
];
const SKIP_DIRS: [&str; 4] = ["third_party", "tests", "build-linux", "build-windows"];

type Found = BTreeMap<String, Vec<String>>;

struct Table {
    rows: Vec<(String, String, String, String, String)>,
    gone: Vec<String>,
    settings: Vec<(String, String, String)>,
    bad: Vec<String>,
}

fn table() -> Table {
    let row = Regex::new(
        r#"^SW\(((?:RX|HOS|LONGSHOT)_[A-Z0-9_]+), (\w+), (\w+), "((?:[^"\\]|\\.)*)", "((?:[^"\\]|\\.)*)"\)$"#,
    )
    .unwrap();
    let setting =
        Regex::new(r#"^SETTING\(((?:RX|HOS|LONGSHOT)_[A-Z0-9_]+), "(system/[a-z0-9-]+):([a-z0-9_:]+)"\)$"#).unwrap();
    let gone = Regex::new(r#"^GONE\(((?:RX|HOS|LONGSHOT)_[A-Z0-9_]+), "(\d{4}-\d{2}-\d{2})", "((?:[^"\\]|\\.)*)"\)$"#)
        .unwrap();
    let mut t = Table { rows: vec![], gone: vec![], settings: vec![], bad: vec![] };
    for (n, line) in read("gpu/vk/switches.def").lines().enumerate() {
        let line = line.trim();
        if line.is_empty() || line.starts_with("//") {
            continue;
        }
        if let Some(m) = row.captures(line) {
            t.rows.push((m[1].into(), m[2].into(), m[3].into(), m[4].into(), m[5].into()));
        } else if let Some(m) = gone.captures(line) {
            t.gone.push(m[1].into());
        } else if let Some(m) = setting.captures(line) {
            t.settings.push((m[1].into(), m[2].into(), m[3].into()));
        } else {
            t.bad.push(format!(
                "switches.def:{} is neither SW(name, kind, type, \"unset\", \"summary\"), GONE(name, \"date\", \"became\") nor SETTING(name, \"mod:key\")",
                n + 1
            ));
        }
    }
    t
}

/// {switch name: [(mod id, key)]} of the system mods' settings that a switch sets (a setting's "switch").
fn switch_settings() -> BTreeMap<String, Vec<(String, String)>> {
    let id = Regex::new(r#"(?m)^id = "([^"]+)""#).unwrap();
    let sw = Regex::new(r#"(?m)^switch = "([^"]+)""#).unwrap();
    let mut found: BTreeMap<String, Vec<(String, String)>> = BTreeMap::new();
    for toml in walk("game/mods", &["mod.toml"], &[]).into_iter().filter(|p| p.matches('/').count() == 3) {
        let text = read(&toml);
        let mid = id.captures(&text).unwrap_or_else(|| panic!("{toml}: no id"))[1].to_owned();
        for block in text.split("[[settings]]").skip(1) {
            if let Some(s) = sw.captures(block) {
                let key = id.captures(block).unwrap_or_else(|| panic!("{toml}: a setting with no id"))[1].to_owned();
                found.entry(s[1].to_owned()).or_default().push((mid.clone(), key));
            }
        }
    }
    found
}

/// The line up to a // comment that is not inside a string.
fn code_of(line: &str) -> &str {
    let b = line.as_bytes();
    let mut quoted = false;
    for i in 0..b.len() {
        if b[i] == b'"' && (i == 0 || b[i - 1] != b'\\') {
            quoted = !quoted;
        } else if !quoted && b[i..].starts_with(b"//") {
            return &line[..i];
        }
    }
    line
}

fn literal() -> Regex {
    Regex::new(r#""((?:RX|HOS|LONGSHOT)_[A-Z0-9_]+)""#).unwrap()
}

/// Rust lines of a file up to its column-0 `#[cfg(test)]` over a `mod`, as (1-based number, line).
fn rust_lines(text: &str) -> Vec<(usize, &str)> {
    let lines: Vec<&str> = text.lines().collect();
    let mut out = Vec::new();
    for (i, line) in lines.iter().enumerate() {
        if line.starts_with("#[cfg(test)]") && lines.get(i + 1).is_some_and(|l| l.starts_with("mod ")) {
            break;
        }
        out.push((i + 1, *line));
    }
    out
}

/// {name: ["file:line"]} of the whole "RX_...", "HOS_..." and "LONGSHOT_..." literals in code.
fn literals() -> Found {
    let lit = literal();
    let mut found = Found::new();
    let mut add = |name: &str, at: String| found.entry(name.to_owned()).or_default().push(at);
    for base in ["gpu", "host", "game"] {
        for path in walk(base, &[".c", ".cpp", ".h", ".inc"], &SKIP_DIRS) {
            for (n, line) in read_lossy(&path).lines().enumerate() {
                if !line.contains("\"RX_") && !line.contains("\"HOS_") && !line.contains("\"LONGSHOT_") {
                    continue;
                }
                let t = line.trim_start();
                if t.starts_with("//") || t.starts_with('*') || t.starts_with("/*") {
                    continue;
                }
                for m in lit.captures_iter(code_of(line)) {
                    add(&m[1], format!("{path}:{}", n + 1));
                }
            }
        }
    }
    // (the game's Rust: a whole literal in code, not in a comment and not in a test module; the schema crate, the site
    // tables' reader and build scripts hold names as data, not reads)
    for path in walk("game", &[".rs"], &SKIP_DIRS) {
        let name = path.rsplit('/').next().unwrap();
        if name == "build.rs"
            || name == "tests.rs"
            || path.starts_with("game/crates/schema/")
            || path.starts_with("game/crates/site-table/")
            || path.starts_with("game/tools/")
        {
            continue;
        }
        let text = read_lossy(&path);
        let all: Vec<&str> = text.lines().collect();
        for (n, line) in rust_lines(&text) {
            if line.trim_start().starts_with("//") {
                continue;
            }
            // (a line host-sys's fake feature alone compiles, the tests' stand-in for the host)
            if n >= 2 && all[n - 2].trim() == "#[cfg(feature = \"fake\")]" {
                continue;
            }
            for m in lit.captures_iter(code_of(line)) {
                add(&m[1], format!("{path}:{n}"));
            }
        }
    }
    // (a name the build hands a C file as a macro is read there: -DPGO_ENV="RX_VK_PGO_FILE")
    let define = Regex::new(r#"-D[A-Z0-9_]+=\\"((?:RX|HOS|LONGSHOT)_[A-Z0-9_]+)\\""#).unwrap();
    for path in walk("builder/crates/build-compile/src", &[".rs"], &[]) {
        for (n, line) in read(&path).lines().enumerate() {
            for m in define.captures_iter(line.split("//").next().unwrap()) {
                add(&m[1], format!("{path}:{}", n + 1));
            }
        }
    }
    found
}

/// The same literals in the builder's code that hands the game its environment (build-core, build-driver), outside
/// its tests: a read of a row's switch, never a name that needs a row.
fn builder_literals() -> Found {
    let lit = literal();
    let mut found = Found::new();
    for krate in ["build-core", "build-driver"] {
        for path in walk(&format!("builder/crates/{krate}/src"), &[".rs"], &["tests"]) {
            if path.ends_with("/tests.rs") {
                continue;
            }
            let text = read_lossy(&path);
            for (n, line) in rust_lines(&text) {
                if line.trim_start().starts_with("//") {
                    continue;
                }
                for m in lit.captures_iter(code_of(line)) {
                    found.entry(m[1].to_owned()).or_default().push(format!("{path}:{n}"));
                }
            }
        }
    }
    found
}

fn first4(v: &[String]) -> String {
    v.iter().take(4).cloned().collect::<Vec<_>>().join(", ")
}

#[test]
fn the_switch_table_and_the_source_agree() {
    let t = table();
    let mut f = Failures::default();
    for b in &t.bad {
        f.add(b.clone());
    }
    let names: Vec<&String> = t.rows.iter().map(|r| &r.0).collect();
    if let Some(at) = (1..names.len()).find(|&i| names[i - 1] > names[i]) {
        f.add(format!("switches.def is not sorted by name: {} comes after {}", names[at], names[at - 1]));
    }
    let twice = |v: &[&String]| -> BTreeSet<String> {
        v.iter().filter(|n| v.iter().filter(|m| m == n).count() > 1).map(|n| (*n).clone()).collect()
    };
    for n in twice(&names) {
        f.add(format!("{n} has two rows"));
    }
    for (name, kind, typ, unset, summary) in &t.rows {
        f.check(KINDS.contains(&kind.as_str()), || format!("{name}: kind {kind} is none of {}", KINDS.join(", ")));
        f.check(TYPES.contains(&typ.as_str()), || format!("{name}: type {typ} is none of {}", TYPES.join(", ")));
        f.check(!unset.trim().is_empty() && !summary.trim().is_empty(), || {
            format!("{name}: what it does unset and what setting it does must both be said")
        });
    }
    let name_set: BTreeSet<&String> = names.iter().copied().collect();
    let gone: BTreeSet<&String> = t.gone.iter().collect();
    for g in &t.gone {
        f.check(!name_set.contains(g), || format!("{g} is both a switch and a removed one"));
    }
    // (a switch that sets a setting: its row and its setting's "switch" name each other, one setting each, and nothing
    // reads it where it is used: the game reads it for the setting)
    let set_rows: BTreeMap<&String, (String, String)> =
        t.settings.iter().map(|s| (&s.0, (s.1.clone(), s.2.clone()))).collect();
    let set_names: Vec<&String> = t.settings.iter().map(|s| &s.0).collect();
    let declared = switch_settings();
    for n in twice(&set_names) {
        f.add(format!("{n} has two SETTING rows"));
    }
    for (name, (mid, key)) in &set_rows {
        f.check(!name_set.contains(name) && !gone.contains(name), || {
            format!("{name} is a SETTING row and a switch or a removed one")
        });
        let want = vec![(mid.clone(), key.clone())];
        f.check(declared.get(*name) == Some(&want), || {
            format!(
                "SETTING({name}, \"{mid}:{key}\"): the system mods' settings with \"switch = \\\"{name}\\\"\" are {:?}",
                declared.get(*name)
            )
        });
    }
    for (name, d) in &declared {
        f.check(set_rows.contains_key(name), || {
            format!("{name} sets {d:?} (its \"switch\") and has no SETTING row in switches.def")
        });
    }
    let gone_v: Vec<&String> = t.gone.iter().collect();
    for n in twice(&gone_v) {
        f.add(format!("{n} is removed twice (two GONE rows)"));
    }
    let read_ = literals();
    for (name, at) in &read_ {
        if PREFIXES.contains(&name.as_str()) {
            continue;
        }
        if gone.contains(name) {
            f.add(format!("{name} was removed (GONE) and is still read: {}", first4(at)));
        } else if set_rows.contains_key(name) {
            f.add(format!("{name} sets a setting (SETTING) and is still read: {}: read the setting", first4(at)));
        } else if !name_set.contains(name) {
            f.add(format!("{name} is read ({}) and has no row in gpu/vk/switches.def", first4(at)));
        }
    }
    let by_builder = builder_literals();
    for name in &names {
        f.check(read_.contains_key(*name) || by_builder.contains_key(*name), || {
            format!("{name} has a row and nothing reads it: delete the row, or make it GONE(...) if players set it")
        });
    }
    for p in PREFIXES {
        f.check(read_.contains_key(p) || by_builder.contains_key(p), || {
            format!("the test's PREFIXES names {p}, which the source no longer has")
        });
        f.check(!name_set.contains(&p.to_owned()), || {
            format!("{p} is in the test's PREFIXES and has a row: it is one or the other")
        });
    }
    let main_cpp = read("gpu/vk/vk_main.cpp");
    let start = main_cpp.find("int start(void* hwnd) {").expect("vk_main.cpp's start()");
    f.check(main_cpp[start..].contains("switches::report(env,"), || {
        "vk_main.cpp's start() does not say which switches the run has set (switches::report)".into()
    });
    f.assert_none("the switch table and the source disagree");
    println!(
        "ok: {} switches, {} setting a setting, {} removed, {} names read",
        t.rows.len(),
        set_rows.len(),
        t.gone.len(),
        read_.len()
    );
}

const FIXTURE: &str = r##"
#include <cstdio>
#include <string>
#include <vector>
#include "switches.h"
using namespace mkwvk::switches;
static int bad;
static void need(bool ok, const char* what) { if (!ok) bad++, std::printf("FAIL: %s\n", what); }
static std::vector<std::string> run(std::vector<const char*> env, int* n_set) {
    env.push_back(nullptr);
    std::vector<std::string> lines;
    *n_set = report(env.data(), [&](const char* line) { lines.push_back(line); });
    return lines;
}
int main() {
    for (size_t i = 0; i < row_count; i++) need(find(rows[i].name) == &rows[i], rows[i].name);
    need(!find("RX_VK_NO_SUCH_SWITCH") && !find("") && !find("RX_"), "a name the table lacks is found");
    need(ours("RX_VK_X", 7) && !ours("RX_", 3) && ours("HOS_X", 5) && !ours("HOS_", 4) && !ours("LONGSHOT_X", 10) && !ours("PATH", 4), "ours()");
    need(listed_family("LONGSHOT_X", 10) && listed_family("HOS_X", 5) && !listed_family("PATH", 4), "listed_family()");
    int n_set = -1;
    auto lines = run({"PATH=/usr/bin", "LONGSHOT_NOT_THE_GAMES=1", "RXVK=1", "HOSTNAME=pc"}, &n_set);
    need(lines.size() == 1 && lines[0] == "vk: switches set: none" && n_set == 0, "nothing set");
    const std::string first = rows[0].name, kind = kind_name(rows[0].kind);
    const std::string a = first + "=1", b = "RX_VK_NO_SUCH_SWITCH=1", c = first + "=" + std::string(60, 'x');
    lines = run({"PATH=/usr/bin", a.c_str(), b.c_str()}, &n_set);
    need(n_set == 1 && lines.size() == 1, "a switch and a stranger: one line (the stranger is the builder's to say)");
    need(lines.size() == 1 && lines[0] == "vk: switches set (1): " + first + "=1 (" + kind + ")", "the set line");
    lines = run({c.c_str()}, &n_set);
    need(lines.size() == 1 && lines[0] == "vk: switches set (1): " + first + "=" + std::string(45, 'x') + "... (" + kind + ")",
         "a long value is cut at 48");
    const std::string d = first + "=/home/someone/out.csv", w = first + "=C:\\Users\\someone\\out.csv";
    lines = run({d.c_str()}, &n_set);
    need(lines.size() == 1 && lines[0] == "vk: switches set (1): " + first + "=<a path> (" + kind + ")", "a path is not said");
    lines = run({w.c_str()}, &n_set);
    need(lines.size() == 1 && lines[0] == "vk: switches set (1): " + first + "=<a path> (" + kind + ")", "a Windows path is not said");
    if (settings[0].name) {
        const std::string s = std::string(settings[0].name) + "=1";
        lines = run({s.c_str()}, &n_set);
        need(n_set == 1 && lines.size() == 1 && lines[0] == "vk: switches set (1): " + s + " (sets " + settings[0].setting + ")",
             "a switch that sets a setting");
        need(find_setting(settings[0].name) == &settings[0] && !find_setting("RX_VK_NO_SUCH_SWITCH"), "find_setting()");
    }
    if (gone[0].name) {
        const std::string g = std::string(gone[0].name) + "=1";
        lines = run({g.c_str()}, &n_set);
        need(n_set == 0 && lines.size() == 1 && lines[0] == "vk: switches set: none",
             "a removed switch is not counted as set, nor said here (the builder says it)");
    }
    std::printf("%zu rows\n", row_count);
    return bad ? 1 : 0;
}
"##;

/// The C++ compiler the fixture is built with: `CXX`, else the first of g++ and clang++ (clang++ first on Windows, whose
/// toolchain is clang only) that `exists`, else g++ (the test then says it skipped).
fn pick_cxx(env: Option<String>, windows: bool, exists: impl Fn(&str) -> bool) -> String {
    let order = if windows { ["clang++", "g++"] } else { ["g++", "clang++"] };
    env.unwrap_or_else(|| order.into_iter().find(|c| exists(c)).unwrap_or("g++").into())
}

fn launches(cxx: &str) -> bool {
    Command::new(cxx).arg("--version").output().is_ok()
}

#[test]
fn cxx_is_one_the_machine_has() {
    let only = |name: &'static str| move |c: &str| c == name;
    let pick =
        |env: Option<&str>, windows, exists: &dyn Fn(&str) -> bool| pick_cxx(env.map(String::from), windows, exists);
    assert_eq!(pick(Some("mine"), true, &only("clang++")), "mine", "CXX wins");
    assert_eq!(pick(None, true, &only("clang++")), "clang++", "clang-only Windows");
    assert_eq!(pick(None, false, &only("clang++")), "clang++", "clang-only Linux");
    assert_eq!(pick(None, false, &|_| true), "g++", "g++ first off Windows");
    assert_eq!(pick(None, true, &|_| true), "clang++", "clang++ first on Windows");
    assert_eq!(pick(None, false, &|_| false), "g++", "none: g++, the skip names it");
}

#[test]
fn switches_h_finds_and_reports() {
    let cxx = pick_cxx(std::env::var("CXX").ok(), cfg!(windows), launches);
    let dir = std::path::Path::new(env!("CARGO_TARGET_TMPDIR")).join("switch-table");
    std::fs::create_dir_all(&dir).unwrap();
    let (cpp, exe) = (dir.join("fixture.cpp"), dir.join(if cfg!(windows) { "fixture.exe" } else { "fixture" }));
    std::fs::write(&cpp, FIXTURE).unwrap();
    let compiled = match Command::new(&cxx)
        .args(["-std=c++20", "-O1", "-Wall", "-Werror"])
        .arg(format!("-I{}", root().join("gpu/vk").display()))
        .arg(&cpp)
        .arg("-o")
        .arg(&exe)
        .output()
    {
        Ok(o) => o,
        Err(e) => {
            eprintln!("skipped: no C++ compiler {cxx}: {e}");
            return;
        }
    };
    assert!(
        compiled.status.success(),
        "switches.h does not compile alone:\n{}{}",
        String::from_utf8_lossy(&compiled.stdout),
        String::from_utf8_lossy(&compiled.stderr)
    );
    let run = Command::new(&exe).output().expect("the fixture");
    print!("{}", String::from_utf8_lossy(&run.stdout));
    assert!(run.status.success(), "switches.h's find() or report():\n{}", String::from_utf8_lossy(&run.stdout));
}

/// (tests/test_switches_removed.py) RX_SOFT_WRITE_WATCH (=0 built with Windows' write watch instead of the soft one)
/// and LONGSHOT_OCCLUSION_OFF (=1 skipped the game's occlusion queries) were removed before the table had GONE rows, so
/// they have none: nothing in the tree's code, scripts or docs names them, and their defaults stay (the soft write
/// watch always built in, the guest window never write-watched).
#[test]
fn the_switches_removed_before_the_table_stay_gone() {
    const ROOTS: [&str; 11] = [
        "host",
        "game",
        "gpu",
        "builder/crates",
        "builder/rt",
        "scripts",
        "docs",
        ".forgejo",
        "README.md",
        "CONTRIBUTING.md",
        "AGENTS.md",
    ];
    const SKIP: [&str; 7] = ["third_party", "build", "gen", "work", "target", "node_modules", "__pycache__"];
    const EXTS: [&str; 10] = [".py", ".c", ".h", ".cpp", ".rs", ".md", ".yml", ".sh", ".ps1", ".cs"];
    let mut f = Failures::default();
    let mut files = Vec::new();
    for top in ROOTS {
        files.extend(walk(top, &EXTS, &SKIP));
    }
    assert!(files.len() > 1000, "only {} files read", files.len());
    for path in files {
        let text = read_lossy(&path);
        for switch in ["RX_SOFT_WRITE_WATCH", "LONGSHOT_OCCLUSION_OFF", "hos_occlusion_off"] {
            f.check(!text.contains(switch), || format!("{path}: {switch}"));
        }
    }
    // (the lift's a64_config.h always sets A64_WRITE_TRACK 1: lift's tests/config_h.rs)
    f.check(!read("host/hos_main.c").contains("MEM_WRITE_WATCH"), || "host/hos_main.c: MEM_WRITE_WATCH".into());
    f.assert_none("a switch removed before the table is named again");
}
