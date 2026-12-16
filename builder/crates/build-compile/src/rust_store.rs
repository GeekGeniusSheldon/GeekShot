//! The game's Rust in the object store: `liblongshot_rs.a` by a key of every input it is built from, and one shared
//! cargo build for the PC (docs/dev/reference/build.md, "The game's Rust in the store").
//!
//! ```text
//! <store>/rust/libs/<key>/<library>     a built library, by its key ([`Inputs::key`]); `.used` its last use
//! <store>/rust/work/<tl>/src/           the one copy of the Rust's sources cargo builds ([`sync`])
//! <store>/rust/work/<tl>/target/        cargo's one target folder for it
//! <store>/rust/work/<tl>.lock           held while a build syncs `src/` and runs cargo
//! ```
//!
//! The key hashes every file the library is built from ([`gather`]: the crates longshot-rs needs, the workspace's
//! Cargo.toml and Cargo.lock, and what their build scripts and `include_*!` read), the toolchain (`rustc -vV`, `cargo
//! -V`), the target, the C compilers cargo is given and the variables that change a Rust build. It names no folder:
//! two checkouts (two jj workspaces, two commits) whose Rust is the same have one key, and the second links the first's
//! library without running cargo at all.
//!
//! On a miss, cargo builds from `src/`, the same folder for every checkout (`<tl>`: one for each toolchain and
//! Cargo.lock): its files are copied in when their bytes changed, so an unchanged file keeps its time and cargo builds
//! again only the crates that changed (and their dependents); the ~190 crates from crates.io compile once for
//! the PC. No other checkout's target folder holds a stale build script's output, as a target folder shared between
//! checkouts did. `--remap-path-prefix` names `src/` `/longshot` in what it builds.
//!
//! The store's Rust is kept to [`DEFAULT_MB`] (`LONGSHOT_RUST_STORE_MB`): after each cargo build, the least recently
//! used libraries and target folders go until it fits (never the one just used). It is apart from the cache's budget
//! (build_driver::storage): one warm target folder would be most of its 12 GB, and it would let it go each build.

use build_core::{Error, IoContext, Result};
use std::collections::{BTreeMap, BTreeSet};
use std::ffi::OsString;
use std::fs;
use std::path::{Path, PathBuf};
use std::time::SystemTime;

/// The size the store's Rust is kept to when `LONGSHOT_RUST_STORE_MB` names none: 30 GB (a warm target folder for
/// Linux and one for Windows, and a few hundred libraries).
pub const DEFAULT_MB: u64 = 30 * 1024;

/// The key's format: a new one makes every key and every work folder's name new. v2: v1's [`sync`] copied a file with
/// its source's time on Windows, so a work folder could keep crates from earlier sources and a library be stored under
/// sources it lacked. A builder with that copy still syncs v1's folders, and in one shared with this one it would leave
/// such crates again: the names stay apart. Keep them apart while builders with v1's copy are in use.
const FORMAT: &str = "longshot-rs store v2";

/// What the library's build reads besides the crates (theirs: [`closure`]), from the tree's root: the folders and files
/// the game's build scripts and `include_*!` name. A file missing from it fails cargo's build, never a wrong library.
const EXTRA: &[&str] = &[
    // (game/modapi, game/sites, game/strings, the mods' folders: api's, game-sites' and longshot-game's build scripts)
    "game",
    // (script's build compiles QuickJS)
    "third_party/quickjs-ng",
    // (game/crates/renhdrum's sources)
    "third_party/renhdrum/src",
    "third_party/fonts",
    "third_party/oxc-runtime",
    "docs/modding/template",
    "assets/longshot.png",
    // (the game UI's marks are resized at build time; its display face is embedded directly)
    "assets/branding/longshot-hero.png",
    "assets/branding/longshot-standalone.png",
    "builder/crates/ui/fonts/LongshotDisplay-Black.ttf",
    "tests/mod_vectors",
    // (build-core's build script reads the switch table: a build dependency of the game's)
    "gpu/vk/switches.def",
    // (api's build script makes the shaders current (gen-shaders, with the glslang tools.lock pins); it writes nothing
    // when gen/shaders/STAMP is: STAMP's files, [`stamp_files`])
    "tools.lock",
    "gen/shaders",
];

/// Folders never walked: version control's, cargo's and npm's output.
const SKIP: &[&str] = &[".git", ".jj", "target", "node_modules"];

/// The variables whose value changes what cargo builds, past the C compilers ([`crate::rust::cc_env`]).
fn affects(name: &str) -> bool {
    matches!(
        name,
        "RUSTFLAGS"
            | "CARGO_ENCODED_RUSTFLAGS"
            | "CARGO_BUILD_RUSTFLAGS"
            | "LONGSHOT_GLSLANG"
            | "LONGSHOT_REQUIRE_SHADERS"
    ) || name.starts_with("CARGO_PROFILE_")
        // (but CARGO_TARGET_DIR, each checkout's own and replaced by the store's: it changes no output)
        || (name.starts_with("CARGO_TARGET_") && name != "CARGO_TARGET_DIR")
}

/// The Rust's inputs, from one tree.
#[derive(Clone, Debug)]
pub struct Inputs {
    /// (path from the root, `/`-separated) to (the file, its SHA-256), sorted.
    pub files: BTreeMap<String, (PathBuf, String)>,
    /// The workspace's Cargo.toml as cargo is given it: its members only the crates the library needs.
    pub manifest: String,
    /// Each of those crates' Cargo.toml as cargo is given it (by its path from the root): without its dev
    /// dependencies ([`without_dev`]). Its SHA-256 in [`Inputs::files`] is this text's.
    pub members: BTreeMap<String, String>,
}

impl Inputs {
    /// The key of a build of these inputs with `toolchain` (`rustc -vV` and `cargo -V`'s words) for `triple`, with the
    /// C compilers `cc` and the variables `env` (`affects`'s).
    pub fn key(&self, toolchain: &str, triple: &str, cc: &[(String, OsString)], env: &[(String, String)]) -> String {
        build_base::key::sha256_hex(self.key_text(toolchain, triple, cc, env).as_bytes())
    }

    /// What [`Inputs::key`] hashes, a line each (`<name>\t<value>`): kept beside the library (`key.txt`), so two keys
    /// that should be one can be told apart with a diff.
    pub fn key_text(
        &self,
        toolchain: &str,
        triple: &str,
        cc: &[(String, OsString)],
        env: &[(String, String)],
    ) -> String {
        let mut t = String::new();
        let mut line = |a: &str, b: &str| t.push_str(&format!("{a}\t{}\n", b.replace('\n', "\\n")));
        line(FORMAT, toolchain);
        line("target", triple);
        line("profile", "game");
        let mut cc: Vec<(String, String)> = cc.iter().map(|(k, v)| (k.clone(), v.to_string_lossy().into())).collect();
        cc.sort();
        for (k, v) in cc.iter().chain(env) {
            line(k, v);
        }
        line("Cargo.toml", &build_base::key::sha256_hex(self.manifest.as_bytes()));
        for (rel, (_, sha)) in &self.files {
            line(rel, sha);
        }
        t
    }
}

/// The variables of `get` (the environment) that change a Rust build, sorted.
pub fn affecting_env(vars: impl Iterator<Item = (String, String)>) -> Vec<(String, String)> {
    let mut v: Vec<(String, String)> = vars.filter(|(k, _)| affects(k)).collect();
    v.sort();
    v
}

fn sha256_file(p: &Path) -> Result<String> {
    Ok(build_base::key::sha256_file(p).at(p)?.0)
}

/// The tree's Rust inputs ([`EXTRA`], the crates longshot-rs needs, Cargo.lock, the files gen/shaders/STAMP names).
pub fn gather(root: &Path) -> Result<Inputs> {
    let manifest_path = root.join("Cargo.toml");
    let text = fs::read_to_string(&manifest_path).at(&manifest_path)?;
    let mut ws: toml::Table = text.parse().map_err(|e| Error::format("the workspace's Cargo.toml", format!("{e}")))?;
    let crates = closure(root, &ws)?;
    let mut rels: BTreeSet<String> = BTreeSet::new();
    for c in &crates {
        walk(root, c, &mut rels);
    }
    for e in EXTRA {
        walk(root, e, &mut rels);
    }
    rels.extend(stamp_files(root));
    rels.insert("Cargo.lock".into());
    rels.remove("Cargo.toml");
    let members: BTreeSet<String> = crates.iter().map(|c| format!("{c}/Cargo.toml")).collect();
    let (mut files, mut texts) = (BTreeMap::new(), BTreeMap::new());
    let lock_path = root.join("Cargo.lock");
    for rel in rels {
        let p = rel.split('/').fold(root.to_path_buf(), |p, part| p.join(part));
        if !p.is_file() {
            continue;
        }
        let sha = if members.contains(&rel) {
            let text = without_dev(&fs::read_to_string(&p).at(&p)?, &p)?;
            let sha = build_base::key::sha256_hex(text.as_bytes());
            texts.insert(rel.clone(), text);
            sha
        } else {
            sha256_file(&p)?
        };
        files.insert(rel, (p, sha));
    }
    // (the lock keyed by what it locks for the library: a crate only a test or another program takes changes no build)
    if let Ok(text) = fs::read_to_string(&lock_path)
        && let Some(locked) = locked(&text, &ws, &texts)
    {
        files.insert("Cargo.lock".into(), (lock_path, build_base::key::sha256_hex(locked.as_bytes())));
    }
    Ok(Inputs { files, manifest: trimmed_manifest(&mut ws, &crates), members: texts })
}

/// What `lock` (Cargo.lock) locks for the crates of `members` (their manifests as cargo is given them, without dev
/// dependencies): each package they reach, a line each, sorted. `None` when it cannot be told (a lock or a manifest
/// not as cargo writes them, a crate the lock lacks): the whole file is the key then.
fn locked(lock: &str, ws: &toml::Table, members: &BTreeMap<String, String>) -> Option<String> {
    let lock: toml::Table = lock.parse().ok()?;
    let packages = lock.get("package")?.as_array()?;
    let field = |i: usize, k: &str| packages[i].get(k).and_then(|v| v.as_str());
    let deps = |i: usize| -> Vec<&str> {
        packages[i]
            .get("dependencies")
            .and_then(|d| d.as_array())
            .into_iter()
            .flatten()
            .filter_map(|d| d.as_str())
            .collect()
    };
    // (a lock's dependency: `name`, `name version` or `name version (source)`, as much as tells it apart)
    let found = |dep: &str| {
        let mut w = dep.splitn(3, ' ');
        let (name, version) = (w.next(), w.next());
        let source = w.next().map(|s| s.trim_matches(['(', ')']));
        (0..packages.len()).find(|&i| {
            field(i, "name") == name
                && version.is_none_or(|v| field(i, "version") == Some(v))
                && source.is_none_or(|s| field(i, "source").is_some_and(|f| f.split('#').next() == s.split('#').next()))
        })
    };
    let shared = ws.get("workspace").and_then(|w| w.get("dependencies"));
    let mut reached: BTreeMap<usize, Vec<&str>> = BTreeMap::new();
    let mut todo: Vec<&str> = Vec::new();
    for text in members.values() {
        let t: toml::Table = text.parse().ok()?;
        let name = t.get("package")?.get("name")?.as_str()?;
        let i = (0..packages.len()).find(|&i| field(i, "name") == Some(name) && field(i, "source").is_none())?;
        // (each dependency's package and the version its manifest asks for)
        let mut takes: Vec<(String, Option<String>)> = Vec::new();
        let targets =
            t.get("target").and_then(|v| v.as_table()).into_iter().flatten().filter_map(|(_, c)| c.as_table());
        for table in std::iter::once(&t).chain(targets) {
            for k in ["dependencies", "build-dependencies"] {
                for (dep, v) in table.get(k).and_then(|v| v.as_table()).into_iter().flatten() {
                    let of_ws = v.get("workspace").and_then(|w| w.as_bool()) == Some(true);
                    let v = if of_ws { shared.and_then(|s| s.get(dep)).unwrap_or(v) } else { v };
                    let asked = v.as_str().or_else(|| v.get("version").and_then(|r| r.as_str()));
                    let package = v.get("package").and_then(|p| p.as_str()).unwrap_or(dep);
                    takes.push((package.to_owned(), asked.map(str::to_owned)));
                }
            }
        }
        // (the lock gives a version beside a name only where it locks several of that name: one may be a test's)
        let taken = |d: &&str| {
            let mut w = d.split(' ');
            let (name, version) = (w.next().unwrap_or(""), w.next());
            takes.iter().any(|(n, asked)| {
                n == name && asked.as_deref().zip(version).is_none_or(|(asked, version)| may_lock(asked, version))
            })
        };
        let kept: Vec<&str> = deps(i).into_iter().filter(taken).collect();
        todo.extend(&kept);
        reached.insert(i, kept);
    }
    while let Some(dep) = todo.pop() {
        let i = found(dep)?;
        if let std::collections::btree_map::Entry::Vacant(e) = reached.entry(i) {
            let all = deps(i);
            todo.extend(&all);
            e.insert(all);
        }
    }
    // (each dependency as the package it is, not as the lock writes it: cargo adds its version and source only while
    // another package of that name is locked, a test's too)
    let package = |i: usize| ["name", "version", "source"].map(|k| field(i, k).unwrap_or("")).join(" ");
    let mut lines = Vec::new();
    for (&i, deps) in &reached {
        let mut deps: Vec<String> = deps.iter().map(|d| found(d).map(package)).collect::<Option<_>>()?;
        deps.sort();
        lines.push(format!("{} {} [{}]\n", package(i), field(i, "checksum").unwrap_or(""), deps.join(", ")));
    }
    lines.sort();
    Some(lines.concat())
}

/// Whether cargo may lock `version` for a manifest that asks for `asked`: of a plain requirement (`1.2`, `^0.8`,
/// `=1.2.3`), the same numbers up to the first that is not 0; `true` for any other, which is not read here (a package
/// too many in the key costs a build, one too few would serve an old library).
fn may_lock(asked: &str, version: &str) -> bool {
    let plain = asked.trim().trim_start_matches(['^', '=']).trim();
    let numbers: Option<Vec<u64>> =
        plain.split(['-', '+']).next().unwrap_or("").split('.').map(|n| n.parse().ok()).collect();
    let Some(numbers) = numbers else { return true };
    let mut has = version.split(['.', '-', '+']).map(|n| n.parse::<u64>().ok());
    for n in numbers {
        if has.next().flatten() != Some(n) {
            return false;
        }
        if n != 0 {
            break;
        }
    }
    true
}

/// A crate's Cargo.toml without its dev dependencies (`[dev-dependencies]`, and each target's): the library's build
/// neither builds them nor takes their features (resolver 2), and with them gone cargo resolves without their crates,
/// which then neither key the library nor are copied ([`closure`]). The lock's versions of the rest stay.
fn without_dev(text: &str, path: &Path) -> Result<String> {
    let mut t: toml::Table = text.parse().map_err(|e| Error::format(path.display().to_string(), format!("{e}")))?;
    t.remove("dev-dependencies");
    if let Some(toml::Value::Table(targets)) = t.get_mut("target") {
        for (_, cfg) in targets.iter_mut() {
            if let toml::Value::Table(cfg) = cfg {
                cfg.remove("dev-dependencies");
            }
        }
    }
    toml::to_string(&t).map_err(|e| Error::format(path.display().to_string(), format!("{e}")))
}

/// The workspace's Cargo.toml with only `crates` its members, and only their path dependencies among its own (the
/// rest are not copied: cargo would refuse a member or a path that is not there).
fn trimmed_manifest(ws: &mut toml::Table, crates: &BTreeSet<String>) -> String {
    if let Some(toml::Value::Table(w)) = ws.get_mut("workspace") {
        if let Some(toml::Value::Array(m)) = w.get_mut("members") {
            m.retain(|v| v.as_str().is_some_and(|s| crates.contains(s.trim_end_matches('/'))));
        }
        w.remove("default-members");
        if let Some(toml::Value::Table(deps)) = w.get_mut("dependencies") {
            deps.retain(|_, v| match v.get("path").and_then(|p| p.as_str()) {
                Some(p) => crates.contains(&normal(p)),
                None => true,
            });
        }
    }
    toml::to_string(ws).unwrap_or_default()
}

/// A `/`-separated path with its `.` and `..` folded (`a/b/../c` is `a/c`).
fn normal(p: &str) -> String {
    let mut out: Vec<&str> = Vec::new();
    for part in p.split(['/', '\\']) {
        match part {
            "" | "." => {}
            ".." => {
                out.pop();
            }
            _ => out.push(part),
        }
    }
    out.join("/")
}

/// The crates (their folders from the root) longshot-rs is built from: it and its path dependencies and build
/// dependencies, each one's in turn; not a test's, which the manifests cargo is given leave out ([`without_dev`]). Read
/// from the manifests, so no cargo runs.
pub fn closure(root: &Path, ws: &toml::Table) -> Result<BTreeSet<String>> {
    let ws_paths: BTreeMap<String, String> = ws
        .get("workspace")
        .and_then(|w| w.get("dependencies"))
        .and_then(|d| d.as_table())
        .map(|d| {
            d.iter()
                .filter_map(|(k, v)| v.get("path").and_then(|p| p.as_str()).map(|p| (k.clone(), normal(p))))
                .collect()
        })
        .unwrap_or_default();
    let mut seen = BTreeSet::new();
    let mut todo = vec!["longshot-rs".to_string()];
    while let Some(dir) = todo.pop() {
        if !seen.insert(dir.clone()) {
            continue;
        }
        let path = root.join(&dir).join("Cargo.toml");
        let text = fs::read_to_string(&path).at(&path)?;
        let t: toml::Table = text.parse().map_err(|e| Error::format(path.display().to_string(), format!("{e}")))?;
        let mut tables: Vec<&toml::Table> = Vec::new();
        for k in ["dependencies", "build-dependencies"] {
            tables.extend(t.get(k).and_then(|v| v.as_table()));
        }
        for (_, cfg) in t.get("target").and_then(|v| v.as_table()).into_iter().flatten() {
            for k in ["dependencies", "build-dependencies"] {
                tables.extend(cfg.get(k).and_then(|v| v.as_table()));
            }
        }
        for deps in tables {
            for (name, v) in deps {
                let dep = if v.get("workspace").and_then(|w| w.as_bool()) == Some(true) {
                    ws_paths.get(name).cloned()
                } else {
                    v.get("path").and_then(|p| p.as_str()).map(|p| normal(&format!("{dir}/{p}")))
                };
                if let Some(d) = dep.filter(|d| root.join(d).join("Cargo.toml").is_file()) {
                    todo.push(d);
                }
            }
        }
    }
    Ok(seen)
}

/// Every file under `rel` (a file or a folder, from `root`), but [`SKIP`]'s folders, into `out`.
fn walk(root: &Path, rel: &str, out: &mut BTreeSet<String>) {
    let p = rel.split('/').fold(root.to_path_buf(), |p, part| p.join(part));
    let Ok(m) = fs::symlink_metadata(&p) else { return };
    if m.is_file() {
        out.insert(rel.to_string());
        return;
    }
    if !m.is_dir() {
        return;
    }
    for e in fs::read_dir(&p).into_iter().flatten().flatten() {
        let name = e.file_name().to_string_lossy().into_owned();
        if SKIP.contains(&name.as_str()) {
            continue;
        }
        walk(root, &format!("{rel}/{name}"), out);
    }
}

/// The files gen/shaders/STAMP names (its inputs, `<sha256>  <path>`, and outputs, `out  <path>`): with them api's
/// build script finds the shaders current and compiles none. Without a STAMP, the shaders' own folders.
fn stamp_files(root: &Path) -> Vec<String> {
    let Ok(text) = fs::read_to_string(root.join("gen/shaders/STAMP")) else {
        let mut v = BTreeSet::new();
        walk(root, "gpu/vk/shaders", &mut v);
        walk(root, "gpu/vk/host_shaders", &mut v);
        return v.into_iter().collect();
    };
    text.lines()
        .filter_map(|l| l.split_once("  ").map(|(_, p)| p.trim().to_string()))
        .filter(|p| build_base::fsx::relative_ok(p))
        .collect()
}

/// The toolchain's words for the key: `rustc -vV` (the `rustc` beside `cargo`, else `RUSTC`'s or the PATH's) and
/// `cargo -V`, run in `cwd` (rustup picks its toolchain by the folder, as it does for the build).
pub fn toolchain(cargo: &Path, cwd: &Path) -> Result<String> {
    let exe = if cfg!(windows) { ".exe" } else { "" };
    let beside = cargo.parent().map(|d| d.join(format!("rustc{exe}"))).filter(|p| p.is_file());
    let rustc = std::env::var_os("RUSTC").map(PathBuf::from).or(beside).unwrap_or_else(|| PathBuf::from("rustc"));
    let run = |p: &Path, arg: &str| -> Result<String> {
        let out = std::process::Command::new(p).arg(arg).current_dir(cwd).output().at(p)?;
        if !out.status.success() {
            return Err(Error::tool(
                format!("{} {arg}", p.display()),
                String::from_utf8_lossy(&out.stderr).into_owned(),
            ));
        }
        Ok(String::from_utf8_lossy(&out.stdout).into_owned())
    };
    Ok(format!("{}{}", run(&rustc, "-vV")?, run(cargo, "-V")?))
}

/// The store's Rust: its folder (`<store>/rust`) and its size cap.
#[derive(Clone, Debug)]
pub struct RustStore {
    /// `<store>/rust`.
    pub dir: PathBuf,
    /// The bytes it is kept to.
    pub cap: u64,
}

impl RustStore {
    /// The Rust of the object store at `store_root` (crate::store::Store::root), kept to `mb` MB (else [`DEFAULT_MB`]).
    pub fn new(store_root: &Path, mb: Option<u64>) -> RustStore {
        RustStore { dir: store_root.join("rust"), cap: mb.unwrap_or(DEFAULT_MB).saturating_mul(1 << 20) }
    }

    /// The folder of the library of `key`.
    pub fn lib_dir(&self, key: &str) -> PathBuf {
        self.dir.join("libs").join(key)
    }

    /// The shared build's folder for toolchain-and-lock `tl`.
    pub fn work(&self, tl: &str) -> PathBuf {
        self.dir.join("work").join(tl)
    }

    /// The library of `key` named `file` put in from `built`: in a folder of its own beside its place, renamed in
    /// whole (another build that made it first wins: the same library).
    pub fn put(&self, key: &str, file: &str, built: &Path, key_text: &str) -> Result<PathBuf> {
        let dir = self.lib_dir(key);
        if !dir.join(file).is_file() {
            let tmp = build_base::fsx::temporary(&dir);
            fs::create_dir_all(&tmp).at(&tmp)?;
            fs::copy(built, tmp.join(file)).at(built)?;
            fs::write(tmp.join("key.txt"), key_text).at(&tmp)?;
            if build_base::fsx::rename(&tmp, &dir).is_err() {
                let _ = build_base::fsx::remove_tree(&tmp);
            }
        }
        mark(&dir);
        Ok(dir.join(file))
    }

    /// The parts over the cap removed, least recently used first, never `keep` (the work folder just used) nor the
    /// library `keep_lib`: what went, (path, bytes).
    pub fn evict(&self, keep: &Path, keep_lib: &Path) -> Vec<(PathBuf, u64)> {
        let mut parts: Vec<(SystemTime, PathBuf, u64)> = Vec::new();
        for kind in ["libs", "work"] {
            for e in fs::read_dir(self.dir.join(kind)).into_iter().flatten().flatten() {
                let p = e.path();
                if !p.is_dir() {
                    continue;
                }
                parts.push((used(&p), p.clone(), bytes(&p)));
            }
        }
        let mut total: u64 = parts.iter().map(|p| p.2).sum();
        parts.sort();
        let mut gone = Vec::new();
        for (_, p, b) in parts {
            if total <= self.cap {
                break;
            }
            if p == keep || p == keep_lib {
                continue;
            }
            // (a work folder another build holds now stays)
            if p.parent().is_some_and(|d| d.ends_with("work")) && held(&p.with_extension("lock")) {
                continue;
            }
            if build_base::fsx::remove_tree(&p).is_ok() {
                total -= b;
                gone.push((p, b));
            }
        }
        gone
    }
}

/// The mark of a folder's last use.
const USED: &str = ".used";

/// `dir`'s use marked now.
pub fn mark(dir: &Path) {
    if let Ok(f) = fs::File::options().create(true).truncate(true).write(true).open(dir.join(USED)) {
        let _ = f.set_modified(SystemTime::now());
    }
}

fn used(dir: &Path) -> SystemTime {
    fs::metadata(dir.join(USED))
        .or_else(|_| fs::metadata(dir))
        .and_then(|m| m.modified())
        .unwrap_or(SystemTime::UNIX_EPOCH)
}

fn bytes(p: &Path) -> u64 {
    let Ok(m) = fs::symlink_metadata(p) else { return 0 };
    if !m.is_dir() {
        return m.len();
    }
    fs::read_dir(p).into_iter().flatten().flatten().map(|e| bytes(&e.path())).sum()
}

fn held(lock: &Path) -> bool {
    fs::File::open(lock).is_ok_and(|f| matches!(f.try_lock(), Err(fs::TryLockError::WouldBlock)))
}

/// The lock of a shared build's work folder, held while it lives.
pub struct WorkLock(#[allow(dead_code)] fs::File);

impl WorkLock {
    /// The lock of `work` taken, waiting for another build that holds it.
    pub fn take(work: &Path) -> Result<WorkLock> {
        let path = work.with_extension("lock");
        if let Some(d) = path.parent() {
            fs::create_dir_all(d).at(d)?;
        }
        let f = fs::File::options().create(true).truncate(false).write(true).open(&path).at(&path)?;
        f.lock().at(&path)?;
        Ok(WorkLock(f))
    }
}

/// The record in `src/` of what [`sync`] put there: `<sha256> <size> <mtime ns> <path>` a line.
const SYNCED: &str = ".longshot-synced";

/// `src` made the inputs' copy: each file written in, with the time of the sync, when its bytes are not the ones
/// there (an unchanged file keeps its time, so cargo builds it again only when it changed), the workspace's Cargo.toml
/// as cargo is given it, and what an earlier sync put there and these inputs have not, removed. What the build wrote
/// there (a lock cargo trimmed, its own outputs) is left, but a file of the inputs it changed is put back. How many
/// files were copied.
pub fn sync(inputs: &Inputs, src: &Path) -> Result<usize> {
    fs::create_dir_all(src).at(src)?;
    let record = src.join(SYNCED);
    let had: BTreeMap<String, (String, u64, u128)> = fs::read_to_string(&record)
        .unwrap_or_default()
        .lines()
        .filter_map(|l| {
            let mut it = l.splitn(4, ' ');
            let (sha, size, t, rel) = (it.next()?, it.next()?, it.next()?, it.next()?);
            Some((rel.to_string(), (sha.to_string(), size.parse().ok()?, t.parse().ok()?)))
        })
        .collect();
    let manifest_sha = build_base::key::sha256_hex(inputs.manifest.as_bytes());
    let mut want: Vec<(&str, &str, Option<&Path>)> =
        inputs.files.iter().map(|(rel, (p, sha))| (rel.as_str(), sha.as_str(), Some(p.as_path()))).collect();
    want.push(("Cargo.toml", manifest_sha.as_str(), None));
    let mut copied = 0;
    let mut now = String::new();
    for (rel, sha, from) in want {
        let to = rel.split('/').fold(src.to_path_buf(), |p, part| p.join(part));
        let same = had.get(rel).is_some_and(|(s, size, t)| s == sha && stat(&to) == Some((*size, *t)));
        if !same {
            // (written, not fs::copy'd: a copy keeps its source's time on Windows, and a change made before the last
            // build here, another checkout's, would look older than it to cargo, which would keep the previous sources'
            // crate. write_replace removes its temporary file when the write or the rename fails)
            match (inputs.members.get(rel), from) {
                (Some(text), _) => build_base::fsx::write_replace(&to, text.as_bytes())?,
                (None, Some(f)) => build_base::fsx::write_replace(&to, &fs::read(f).at(f)?)?,
                (None, None) => build_base::fsx::write_replace(&to, inputs.manifest.as_bytes())?,
            }
            copied += 1;
        }
        let (size, t) = stat(&to).unwrap_or((0, 0));
        now.push_str(&format!("{sha} {size} {t} {rel}\n"));
    }
    for rel in had.keys() {
        if rel != "Cargo.toml" && !inputs.files.contains_key(rel) {
            let _ = fs::remove_file(rel.split('/').fold(src.to_path_buf(), |p, part| p.join(part)));
        }
    }
    build_base::fsx::write_replace(&record, now.as_bytes())?;
    Ok(copied)
}

fn stat(p: &Path) -> Option<(u64, u128)> {
    let m = fs::metadata(p).ok()?;
    let t = m.modified().ok()?.duration_since(SystemTime::UNIX_EPOCH).ok()?.as_nanos();
    Some((m.len(), t))
}

/// The name of a shared build's work folder: the toolchain's and the hash of what Cargo.lock locks for the library.
pub fn work_name(toolchain: &str, inputs: &Inputs) -> String {
    let lock = inputs.files.get("Cargo.lock").map(|(_, s)| s.as_str()).unwrap_or("");
    build_base::key::sha256_hex(format!("{FORMAT}\n{toolchain}\n{lock}").as_bytes())[..16].to_string()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn write(root: &Path, rel: &str, text: &str) {
        let p = root.join(rel);
        fs::create_dir_all(p.parent().unwrap()).unwrap();
        fs::write(p, text).unwrap();
    }

    /// A tree like the workspace: longshot-rs over a game crate over a builder crate, and a builder crate it does not
    /// need (its member and path dependency left out of the manifest cargo is given).
    fn tree(name: &str) -> PathBuf {
        let d = crate::testdir(name);
        write(
            &d,
            "Cargo.toml",
            "[workspace]\nmembers = [\"builder/crates/lift\", \"builder/crates/core\", \"game/crates/g\", \
             \"longshot-rs\"]\n[workspace.dependencies]\ng = { path = \"game/crates/g\" }\n\
             core = { path = \"builder/crates/core\" }\nlift = { path = \"builder/crates/lift\" }\nserde = \"1\"\n",
        );
        write(&d, "Cargo.lock", "lock\n");
        write(&d, "longshot-rs/Cargo.toml", "[package]\nname = \"longshot-rs\"\n[dependencies]\ng.workspace = true\n");
        write(&d, "longshot-rs/src/lib.rs", "");
        write(
            &d,
            "game/crates/g/Cargo.toml",
            "[package]\nname = \"g\"\n[build-dependencies]\ncore = { path = \"../../../builder/crates/core\" }\n\
             [dev-dependencies]\nlift.workspace = true\n[target.'cfg(unix)'.dev-dependencies]\nlift.workspace = true\n",
        );
        write(&d, "game/crates/g/src/lib.rs", "pub fn g() {}");
        write(&d, "game/crates/g/target/junk", "x");
        write(&d, "builder/crates/core/Cargo.toml", "[package]\nname = \"core\"\n");
        write(&d, "builder/crates/core/src/lib.rs", "");
        write(&d, "builder/crates/lift/Cargo.toml", "[package]\nname = \"lift\"\n");
        write(&d, "builder/crates/lift/src/lib.rs", "");
        write(&d, "gen/shaders/STAMP", "glslang 16\nabc  gpu/vk/shaders/a.vert\nout  gpu/vk/shaders/a_spv.h\n");
        write(&d, "gpu/vk/shaders/a.vert", "v");
        write(&d, "gpu/vk/shaders/a_spv.h", "h");
        write(&d, "gpu/vk/shaders/other.c", "not the Rust's");
        write(&d, "gpu/vk/switches.def", "SW(A, keep, bool, \"x\", \"y\")\n");
        d
    }

    #[test]
    fn the_inputs_are_the_crates_it_needs_and_what_their_builds_read() {
        let d = tree("rust-store-inputs");
        let i = gather(&d).unwrap();
        let names: Vec<&str> = i.files.keys().map(String::as_str).collect();
        assert!(names.contains(&"builder/crates/core/src/lib.rs"), "a build dependency's crate: {names:?}");
        assert!(names.contains(&"gpu/vk/shaders/a_spv.h") && names.contains(&"gpu/vk/shaders/a.vert"), "STAMP's");
        assert!(
            names.contains(&"gpu/vk/switches.def"),
            "the switch table, build-core's build script's (in the key too)"
        );
        assert!(
            !names.iter().any(|n| n.contains("lift") || n.contains("target") || n.ends_with("other.c")),
            "{names:?}"
        );
        assert!(names.contains(&"Cargo.lock") && !names.contains(&"Cargo.toml"));
        assert!(i.manifest.contains("builder/crates/core") && !i.manifest.contains("lift"), "{}", i.manifest);
        assert!(i.manifest.contains("serde"), "a registry dependency stays");
        let g = &i.members["game/crates/g/Cargo.toml"];
        assert!(g.contains("core") && !g.contains("dev-dependencies") && !g.contains("lift"), "{g}");
    }

    /// A test's dependency neither keys the library nor is copied: cargo is given the manifests without them.
    #[test]
    fn a_dev_dependency_is_no_input() {
        let (a, b) = (tree("rust-store-dev-a"), tree("rust-store-dev-b"));
        let key = |d: &Path| gather(d).unwrap().key("rustc 1", "t", &[], &[]);
        let g = fs::read_to_string(b.join("game/crates/g/Cargo.toml")).unwrap();
        write(&b, "game/crates/g/Cargo.toml", &g.replacen("lift.workspace = true\n", "", 1));
        assert_eq!(key(&a), key(&b), "a dev dependency dropped: the same key");
        write(&b, "builder/crates/lift/src/lib.rs", "pub fn changed() {}");
        assert_eq!(key(&a), key(&b), "a dev dependency's source changed: the same key");
        let src = b.join("store/src");
        sync(&gather(&b).unwrap(), &src).unwrap();
        let copied = fs::read_to_string(src.join("game/crates/g/Cargo.toml")).unwrap();
        assert!(!copied.contains("dev-dependencies") && !src.join("builder/crates/lift").exists(), "{copied}");
        write(
            &b,
            "game/crates/g/Cargo.toml",
            &g.replace("[build-dependencies]\n", "[dependencies]\nlift.workspace = true\n[build-dependencies]\n"),
        );
        assert_ne!(key(&a), key(&b), "a dependency added: a new key");
    }

    /// The lock keys the library by the packages it reaches: one only a test's crate takes, or only another of the
    /// workspace's crates, changes neither the key nor the shared build's folder; one it is built from changes both.
    #[test]
    fn a_locked_package_only_a_test_takes_is_no_input() {
        let d = tree("rust-store-lock");
        let g = fs::read_to_string(d.join("game/crates/g/Cargo.toml")).unwrap();
        write(
            &d,
            "game/crates/g/Cargo.toml",
            &format!(
                "{g}proptest = \"1\"\nrand = \"0.9\"\n[dependencies]\nrand = \"0.8.5\"\nserde.workspace = true\nother = {{ package = \"renamed\", version = \"1\" }}\n"
            ),
        );
        let lock_with = |proptest: &str, itoa: &str, renamed: &str, rand: &[&str]| {
            // (as cargo writes them: the version beside the name only with two of it locked)
            let edges: Vec<String> = match rand {
                [_] => vec!["\"rand\"".into()],
                _ => rand.iter().map(|v| format!("\"rand {v}\"")).collect(),
            };
            let g = format!("\"core\", \"lift\", \"proptest\", {}, \"renamed\", \"serde\"", edges.join(", "));
            let crates_io = "source = \"registry+https://github.com/rust-lang/crates.io-index\"\n";
            let mut t = String::from("version = 4\n");
            let locked = [
                ("longshot-rs", "0.0.0", "\"g\""),
                ("g", "0.0.0", g.as_str()),
                ("core", "0.0.0", ""),
                ("lift", "0.0.0", "\"proptest\""),
                ("proptest", proptest, ""),
                ("renamed", renamed, ""),
                ("serde", "1.0.0", "\"itoa 1.0.1\""),
                ("itoa", itoa, ""),
            ];
            for (name, version, deps) in locked.into_iter().chain(rand.iter().map(|v| ("rand", *v, ""))) {
                let own = matches!(name, "longshot-rs" | "g" | "core" | "lift");
                let deps = deps.replace("itoa 1.0.1", &format!("itoa {itoa}"));
                t += &format!(
                    "[[package]]\nname = \"{name}\"\nversion = \"{version}\"\n{}dependencies = [{deps}]\n",
                    if own { "" } else { crates_io }
                );
            }
            write(&d, "Cargo.lock", &t);
            let i = gather(&d).unwrap();
            (i.key("rustc 1", "t", &[], &[]), work_name("rustc 1", &i))
        };
        let lock = |proptest, itoa, renamed| lock_with(proptest, itoa, renamed, &["0.8.5", "0.9.1"]);
        let was = lock("1.0.0", "1.0.1", "1.0.0");
        let rand = |versions: &[&str]| lock_with("1.0.0", "1.0.1", "1.0.0", versions);
        assert_eq!(was, rand(&["0.8.5", "0.9.4"]), "a test's version of a crate the library takes in another");
        assert_eq!(was, rand(&["0.8.5"]), "that version of a test's gone, and the edges written without one");
        assert_eq!(was, lock("1.9.0", "1.0.1", "1.0.0"), "a test's crate in another version");
        for (changed, what) in [
            (lock("1.0.0", "1.0.2", "1.0.0"), "a dependency's"),
            (lock("1.0.0", "1.0.1", "1.1.0"), "a renamed one"),
            (rand(&["0.8.6", "0.9.1"]), "the library's own version of it"),
        ] {
            assert!(was.0 != changed.0 && was.1 != changed.1, "{what}");
        }
    }

    #[test]
    fn a_requirement_not_read_here_may_lock_any_version() {
        for (asked, version) in
            [("1", "1.9.0"), ("0.8.5", "0.8.6"), ("^0.8", "0.8.0"), ("=1.2.3", "1.2.3"), ("0", "0.4.1")]
        {
            assert!(may_lock(asked, version), "{asked}: {version}");
        }
        for (asked, version) in [("1", "2.0.0"), ("0.8", "0.9.1"), ("0.0.3", "0.0.4"), ("0.8", "1.8.0")] {
            assert!(!may_lock(asked, version), "{asked}: {version}");
        }
        for asked in ["*", ">=1, <3", "~1.2", "1.*", ""] {
            assert!(may_lock(asked, "2.0.0"), "{asked:?}");
        }
    }

    #[test]
    fn the_key_names_no_folder_and_changes_with_any_input() {
        let (a, b) = (tree("rust-store-key-a"), tree("rust-store-key-b"));
        let key = |d: &Path| gather(d).unwrap().key("rustc 1", "x86_64-unknown-linux-gnu", &[], &[]);
        assert_eq!(key(&a), key(&b), "two checkouts of the same Rust: one key");
        write(&b, "game/crates/g/src/lib.rs", "pub fn g() { }");
        assert_ne!(key(&a), key(&b), "a source changed");
        let i = gather(&a).unwrap();
        assert_ne!(i.key("rustc 1", "t", &[], &[]), i.key("rustc 2", "t", &[], &[]), "the toolchain");
        let env = vec![("RUSTFLAGS".to_string(), "-Ctarget-cpu=native".to_string())];
        assert_ne!(i.key("rustc 1", "t", &[], &[]), i.key("rustc 1", "t", &[], &env), "the flags");
        let vars = [("PATH", "x"), ("RUSTFLAGS", "y"), ("CARGO_TARGET_DIR", "/a checkout's")];
        assert_eq!(affecting_env(vars.iter().map(|(k, v)| (k.to_string(), v.to_string()))).len(), 1);
    }

    #[test]
    fn a_sync_copies_only_what_changed_and_removes_what_went() {
        let d = tree("rust-store-sync");
        let src = d.join("store/src");
        assert!(sync(&gather(&d).unwrap(), &src).unwrap() > 5);
        assert!(src.join("Cargo.toml").is_file() && src.join("game/crates/g/src/lib.rs").is_file());
        assert_eq!(sync(&gather(&d).unwrap(), &src).unwrap(), 0, "nothing changed: nothing copied");
        write(&d, "game/crates/g/src/lib.rs", "pub fn g() { }");
        fs::remove_file(d.join("gpu/vk/shaders/a.vert")).unwrap();
        write(&d, "gen/shaders/STAMP", "glslang 16\nout  gpu/vk/shaders/a_spv.h\n");
        // (what the build changed in src/ is put back)
        fs::write(src.join("Cargo.lock"), "trimmed").unwrap();
        assert_eq!(sync(&gather(&d).unwrap(), &src).unwrap(), 3);
        assert_eq!(fs::read_to_string(src.join("game/crates/g/src/lib.rs")).unwrap(), "pub fn g() { }");
        assert_eq!(fs::read_to_string(src.join("Cargo.lock")).unwrap(), "lock\n");
        assert!(!src.join("gpu/vk/shaders/a.vert").exists(), "an input gone from the tree goes from src/");
    }

    #[test]
    fn a_file_copied_in_is_newer_than_the_last_build_there() {
        // (cargo builds a crate again only when a source is newer than its last build. A checkout's change made
        // before the last build in src/ (another checkout's) kept its own older time through the copy on Windows, so
        // cargo kept the previous sources' crate, and the library was stored under the new sources' key without it)
        let d = tree("rust-store-sync-time");
        let src = d.join("store/src");
        sync(&gather(&d).unwrap(), &src).unwrap();
        // (the last build there, safely after the source's time and before the sync's time)
        let marker = fs::File::create(d.join("store/built")).unwrap();
        let last_build = SystemTime::UNIX_EPOCH + std::time::Duration::from_secs(1_650_000_000);
        marker.set_modified(last_build).unwrap();
        let built = fs::metadata(d.join("store/built")).unwrap().modified().unwrap();
        let lib = "game/crates/g/src/lib.rs";
        write(&d, lib, "pub fn g() { }");
        let made = SystemTime::UNIX_EPOCH + std::time::Duration::from_secs(1_600_000_000);
        fs::File::options().write(true).open(d.join(lib)).unwrap().set_modified(made).unwrap();
        assert_eq!(sync(&gather(&d).unwrap(), &src).unwrap(), 1);
        let t = fs::metadata(src.join(lib)).unwrap().modified().unwrap();
        assert!(t > built, "the copy in src/ is not newer than the last build there (its source's time): {t:?}");
        assert_eq!(sync(&gather(&d).unwrap(), &src).unwrap(), 0, "and the next sync takes it as unchanged");
    }

    #[test]
    fn the_least_recently_used_go_first_until_it_fits() {
        let d = crate::testdir("rust-store-evict");
        let s = RustStore { dir: d.clone(), cap: 250 };
        for (kind, name) in [("libs", "old"), ("libs", "new"), ("work", "w")] {
            let p = d.join(kind).join(name);
            fs::create_dir_all(&p).unwrap();
            fs::write(p.join("f"), vec![0u8; 100]).unwrap();
        }
        let t = |s: u64| SystemTime::UNIX_EPOCH + std::time::Duration::from_secs(s);
        for (name, at) in [("libs/old", 1), ("work/w", 2), ("libs/new", 3)] {
            fs::File::create(d.join(name).join(USED)).unwrap().set_modified(t(at)).unwrap();
        }
        let gone = s.evict(&d.join("work/w"), &d.join("libs/new"));
        assert_eq!(gone.len(), 1);
        assert_eq!(gone[0].0, d.join("libs/old"));
        assert!(d.join("work/w").is_dir() && d.join("libs/new").is_dir());
    }
}
