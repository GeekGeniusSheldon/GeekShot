//! An index of the game's code, and the queries over it.
//!
//! An index is a folder of its own: the [facts](crate::facts)' files and `index.json`, what they are of
//! (`{"re_index": 1, "notice", "build", "image", "image_sha256", "counts"}`). [`make`] writes one under a root folder,
//! as a new `<root>/<main's build id, its first 16 digits>-<generation>`, whole (into a folder of its own first, then
//! moved in place), never changed after, and names it in `<root>/current` (replaced at once); [`Index::current`] opens
//! that one, [`Index::open`] any.
//!
//! A query reads only the files it needs, as it needs them, and answers plain data ([`Answer`]): rows of `key = value`
//! a line, a record (`fn`), or lines (`dis`), as JSON or text. The queries are `scripts/re.py`'s, with the same
//! meanings and keys (docs/dev/reference/reverse-engineering.md):
//!
//! | Query | What it answers |
//! |---|---|
//! | [`Index::function_info`] (`fn F`) | F's size, module, runs, callers' count, its calls (a vcall with its slot), the strings it uses, the tables it is in |
//! | [`Index::calls`] (`callers F`, `callees F`, `--depth N`) | the call graph around F, breadth first (`bl` and tail calls; F's own `blr`s as `vcall slot N`) |
//! | [`Index::xrefs`] (`xrefs ADDR`) | every call to ADDR, every `adrp` pair and literal load or store of it, every data word that holds it |
//! | [`Index::strings`] (`strings TEXT [--regex]`) | the strings the code makes the address of that hold TEXT, and the functions that do |
//! | [`Index::constants`] (`const VALUE`) | the functions with that constant: a `mov`/`movk` sequence, an immediate, a datum the code loads |
//! | [`Index::vtable`] (`vtable ADDR`) | the function pointers from ADDR on in its run, by slot |
//! | [`Index::vslot`] (`vslot F`) | the tables F is in and at which slot, with how many virtual calls use that slot |
//! | [`Index::disassembly`] (`dis F`) | F's instructions, each branch's target named, each string's address with its text |
//!
//! F is `f_80123450`, `0x80123450`, `80123450` or an export's name ([`Index::function`]); an address is hex, with or
//! without `0x` ([`address`]); a constant decimal or `0x` hex, and negative ([`number`]).

use crate::facts;
use cfg::plan::Plan;
use image::Image;
use serde_json::{Map, Value, json};
use std::cell::OnceCell;
use std::collections::{BTreeSet, HashMap, HashSet};
use std::path::{Path, PathBuf};

/// The index's format (`index.json`'s `re_index`): an index of another is made again.
pub const FORMAT: u64 = 1;
/// The index's own file.
pub const META: &str = "index.json";
/// The file under the root that names the index made last.
pub const CURRENT: &str = "current";
/// The mark of an index being removed ([`make`]): a query that finds it once it holds the index leaves it.
const GONE: &str = "gone";
/// What an index says of itself (its `index.json`'s `notice`).
pub const NOTICE: &str = "made on this PC from the player's own game (its code's addresses, names and strings): keep \
                          it and everything printed from it on this PC; never put it in a mod, a package, a \
                          repository, an issue or a chat";
/// The most strings `strings` lists.
pub const MOST_STRINGS: usize = 500;

/// A failure: what went wrong, for a person.
pub type Result<T> = std::result::Result<T, String>;

/// The SHA-256 of an image folder's `image.json` and `image.bin`, one after the other (hex): what an index's facts
/// are of (`scripts/function_map` checks it too).
pub fn image_digest(dir: &Path) -> Result<String> {
    use sha2::{Digest, Sha256};
    let mut h = Sha256::new();
    for name in ["image.json", "image.bin"] {
        let p = dir.join(name);
        let mut f = std::fs::File::open(&p).map_err(|e| format!("{}: {e}", p.display()))?;
        std::io::copy(&mut f, &mut h).map_err(|e| format!("{}: {e}", p.display()))?;
    }
    Ok(h.finalize().iter().map(|b| format!("{b:02x}")).collect())
}

/// main's build id, in lower case (`unknown` for an image without one).
pub fn build_id(image: &Image) -> String {
    image
        .module("main")
        .map(|m| m.build_id.to_ascii_lowercase())
        .filter(|b| !b.is_empty())
        .unwrap_or_else(|| "unknown".into())
}

/// An index [`make`] wrote.
#[derive(Debug)]
pub struct Made {
    /// Its folder.
    pub dir: PathBuf,
    /// main's build id.
    pub build: String,
    /// Its files' lines.
    pub counts: facts::Counts,
}

/// The index of the image in `image_dir`: its discovery, as the lift has it, and its facts, under `root` ([`make`]).
pub fn make_from(image_dir: &Path, root: &Path) -> Result<Made> {
    let digest = image_digest(image_dir)?;
    let (image, plan) = facts::discovered(image_dir)?;
    if image_digest(image_dir)? != digest {
        return Err(format!("{}: the image changed while it was read (a build?): index again", image_dir.display()));
    }
    make(&image, &plan, image_dir, &digest, root)
}

/// The start of an index's folder name for build `build`: its first 16 hex digits, or `unknown` when it has none (an
/// image's `image.json` is not trusted to name a folder).
fn build_prefix(build: &str) -> String {
    let head: String = build.chars().take(16).collect();
    if !head.is_empty() && head.chars().all(|c| c.is_ascii_hexdigit()) {
        head.to_ascii_lowercase()
    } else {
        "unknown".into()
    }
}

/// Whether `name` is an index's folder name as [`make`] gives one (`<build prefix>-<generation>`, hex): what `current`
/// may name.
fn index_name(name: &str) -> bool {
    let hex = |s: &str| !s.is_empty() && s.chars().all(|c| matches!(c, '0'..='9' | 'a'..='f'));
    match name.split_once('-') {
        Some((build, generation)) => {
            (build == "unknown" || (hex(build) && build.len() <= 16)) && hex(generation) && generation.len() <= 32
        }
        None => false,
    }
}

/// The index of `image` and its discovery `plan` (the image read from `image_dir`, whose [`image_digest`] is
/// `digest`), written whole as a new folder `<root>/<build prefix>-<generation>` and then named in `<root>/current`
/// (replaced at once). An index folder is never changed once written: a query that opened one reads it to its end,
/// and the same build's older ones are removed but for those a query holds open ([`Index::open`]).
pub fn make(image: &Image, plan: &Plan, image_dir: &Path, digest: &str, root: &Path) -> Result<Made> {
    let build = build_id(image);
    let prefix = build_prefix(&build);
    let stamp = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_nanos());
    // (the time, the process and its count of indexes made: one name each, however many are made at once)
    static MADE: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(0);
    let n = MADE.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
    let name = format!("{prefix}-{stamp:x}{:x}{n:x}", std::process::id());
    let dest = root.join(&name);
    let part = root.join(format!(".part-{name}"));
    let io = |p: &Path, e: std::io::Error| format!("{}: {e}", p.display());
    let written = (|| {
        let counts = facts::write(image, plan, &part).map_err(|e| io(&part, e))?;
        let image_dir = std::path::absolute(image_dir).unwrap_or_else(|_| image_dir.to_path_buf());
        let meta = json!({
            "re_index": FORMAT, "notice": NOTICE, "build": build, "image": image_dir.to_string_lossy(),
            "image_sha256": digest, "counts": counts_json(&counts),
        });
        std::fs::write(part.join(META), format!("{meta:#}\n")).map_err(|e| io(&part.join(META), e))?;
        Ok(counts)
    })();
    let counts = match written {
        Ok(c) => c,
        Err(e) => {
            let _ = std::fs::remove_dir_all(&part);
            return Err(e);
        }
    };
    // (one index made at a time from here: its folder put in place, which one is current, and what goes, decided under
    // the root's lock, so two made at once never remove the one the other put in place or named current)
    let lock_file = root.join(".lock");
    let lock = std::fs::File::create(&lock_file).and_then(|f| f.lock().map(|()| f));
    let lock = match lock.and_then(|l| std::fs::rename(&part, &dest).map(|()| l)) {
        Ok(l) => l,
        Err(e) => {
            let _ = std::fs::remove_dir_all(&part);
            return Err(io(&dest, e));
        }
    };
    // (current replaced by a rename: a query reads the old name or the new one, never half of one)
    let next = root.join(format!(".{CURRENT}-{name}"));
    std::fs::write(&next, &name).map_err(|e| io(&next, e))?;
    std::fs::rename(&next, root.join(CURRENT)).map_err(|e| io(&root.join(CURRENT), e))?;
    // (the same build's older indexes go, but for one a query holds open: [`Index::open`] holds its index.json
    // shared, so the exclusive try fails and that one is kept, for a later index to remove)
    for entry in std::fs::read_dir(root).into_iter().flatten().flatten() {
        let old = entry.file_name().to_string_lossy().into_owned();
        let same_build = old.strip_prefix(&prefix).is_some_and(|rest| rest.starts_with('-'));
        if !same_build || !index_name(&old) || old == name {
            continue;
        }
        // (under the root's lock, which `Index::current` takes shared while it reads `current` and takes its hold: no
        // query can start holding this one meanwhile, and one holding it already makes the exclusive try fail. Marked
        // gone too, for `Index::open` called on the folder directly; the hold is let go before the removal, which
        // Windows needs to delete the file)
        let gone = std::fs::File::open(entry.path().join(META))
            .is_ok_and(|f| f.try_lock().is_ok() && std::fs::write(entry.path().join(GONE), b"").is_ok());
        if gone {
            let _ = std::fs::remove_dir_all(entry.path());
        }
    }
    drop(lock);
    Ok(Made { dir: dest, build, counts })
}

/// The counts as `index.json` and `mod re index` say them.
pub fn counts_json(c: &facts::Counts) -> Value {
    json!({
        "functions": c.functions, "calls": c.calls, "refs": c.refs, "consts": c.consts, "strings": c.strings,
        "pointers": c.pointers, "symbols": c.symbols,
    })
}

/// An address or a slot: hex, with or without `0x` (or `f_`), as every answer prints them.
pub fn address(text: &str) -> Result<u64> {
    let t = text.trim().to_ascii_lowercase();
    let t = t.strip_prefix("0x").or_else(|| t.strip_prefix("f_")).unwrap_or(&t);
    u64::from_str_radix(t, 16).map_err(|_| format!("{text}: not a hex address"))
}

/// A constant: decimal, or hex with `0x`; either negative with one `-`; at most 64 bits.
pub fn number(text: &str) -> Result<i128> {
    let bad = || format!("{text}: not a number of 64 bits (decimal, or hex with 0x; negative with -)");
    let t = text.trim().to_ascii_lowercase();
    let (neg, t) = match t.strip_prefix('-') {
        Some(rest) => (true, rest),
        None => (false, t.as_str()),
    };
    let (digits, radix) = match t.strip_prefix("0x") {
        Some(h) => (h, 16),
        None => (t, 10),
    };
    if digits.is_empty() || !digits.chars().all(|c| c.is_digit(radix)) {
        return Err(bad());
    }
    let magnitude = u64::from_str_radix(digits, radix).map_err(|_| bad())?;
    Ok(if neg { -i128::from(magnitude) } else { i128::from(magnitude) })
}

/// A row of an answer: its keys and values, in order (a `null` is left out of the text).
pub type Row = Vec<(&'static str, Value)>;

/// A record's field.
#[derive(Debug, Clone, PartialEq)]
pub enum Field {
    /// A value.
    Value(Value),
    /// A list of rows.
    Rows(Vec<Row>),
}

/// A query's answer.
#[derive(Debug, Clone, PartialEq)]
pub enum Answer {
    /// Rows, one a line.
    Rows(Vec<Row>),
    /// A record: `key: value` lines, a list's rows under its key.
    Record(Vec<(&'static str, Field)>),
    /// Lines of text.
    Lines(Vec<String>),
}

fn row_json(row: &Row) -> Value {
    Value::Object(row.iter().map(|(k, v)| ((*k).to_owned(), v.clone())).collect::<Map<_, _>>())
}

/// A value as the text shows it: a string as it is unless it is empty, has a quote or a control character, or starts
/// or ends with a space (then as JSON), a list in brackets.
fn shown(v: &Value) -> String {
    match v {
        Value::String(s) if s.is_empty() || s.trim() != s || s.chars().any(|c| c == '"' || c.is_control()) => {
            v.to_string()
        }
        Value::String(s) => s.clone(),
        Value::Array(items) => format!("[{}]", items.iter().map(shown).collect::<Vec<_>>().join(", ")),
        other => other.to_string(),
    }
}

/// A row as `key=value` pairs; a string's `text` always as JSON, so where it ends is plain.
fn row_text(row: &Row, sep: &str) -> String {
    row.iter()
        .filter(|(_, v)| !v.is_null())
        .map(|(k, v)| if *k == "text" { format!("{k}={v}") } else { format!("{k}={}", shown(v)) })
        .collect::<Vec<_>>()
        .join(sep)
}

impl Answer {
    /// As one JSON value: rows an array of objects, a record an object, lines an array of strings.
    pub fn json(&self) -> Value {
        match self {
            Answer::Rows(rows) => Value::Array(rows.iter().map(row_json).collect()),
            Answer::Record(fields) => Value::Object(
                fields
                    .iter()
                    .map(|(k, f)| {
                        let v = match f {
                            Field::Value(v) => v.clone(),
                            Field::Rows(rows) => Value::Array(rows.iter().map(row_json).collect()),
                        };
                        ((*k).to_owned(), v)
                    })
                    .collect(),
            ),
            Answer::Lines(lines) => Value::Array(lines.iter().map(|l| Value::String(l.clone())).collect()),
        }
    }

    /// As lines for a person: a row `key=value  key=value`, a record `key: value` with a list's rows indented under
    /// it; `(none)` for no rows.
    pub fn text(&self) -> Vec<String> {
        match self {
            Answer::Rows(rows) if rows.is_empty() => vec!["(none)".into()],
            Answer::Rows(rows) => rows.iter().map(|r| row_text(r, "  ")).collect(),
            Answer::Record(fields) => {
                let mut out = Vec::new();
                for (k, f) in fields {
                    match f {
                        Field::Value(v) if v.is_null() => {}
                        Field::Value(v) => out.push(format!("{k}: {}", shown(v))),
                        Field::Rows(rows) => {
                            out.push(format!("{k}:"));
                            out.extend(rows.iter().map(|r| format!("  {}", row_text(r, " "))));
                        }
                    }
                }
                out
            }
            Answer::Lines(lines) => lines.clone(),
        }
    }
}

// ---- the files, read as they are needed --------------------------------------------------------------------------

struct Function {
    entry: u64,
    insns: u64,
    labels: u64,
    module: String,
    runs_text: String,
    runs: Vec<(u64, u64)>,
}

struct Call {
    caller: u64,
    pc: u64,
    kind: &'static str,
    target: u64,
    slot: u64,
}

struct Calls {
    list: Vec<Call>,
    by_caller: Vec<u32>,
    by_target: Vec<u32>,
}

struct Ref {
    f: u64,
    pc: u64,
    kind: &'static str,
    target: u64,
}

struct Pointer {
    addr: u64,
    f: u64,
    table: u64,
    slot: u64,
}

struct Symbols {
    names: HashMap<u64, String>,
    by_name: HashMap<String, u64>,
}

/// The rows of `list` in the order of `key` (stable: a key's rows in the file's order).
fn order_by<T>(list: &[T], key: impl Fn(&T) -> u64) -> Vec<u32> {
    let mut idx: Vec<u32> = (0..list.len() as u32).collect();
    idx.sort_by_key(|&i| key(&list[i as usize]));
    idx
}

/// The rows of `idx` (in the order of `key`) whose key is `k`.
fn equal<'a, T>(list: &'a [T], idx: &'a [u32], key: impl Fn(&T) -> u64, k: u64) -> impl Iterator<Item = &'a T> {
    let lo = idx.partition_point(|&i| key(&list[i as usize]) < k);
    let hi = idx.partition_point(|&i| key(&list[i as usize]) <= k);
    idx[lo..hi].iter().map(move |&i| &list[i as usize])
}

impl Calls {
    fn from(&self, f: u64) -> impl Iterator<Item = &Call> {
        equal(&self.list, &self.by_caller, |c| c.caller, f)
    }
    fn to(&self, t: u64) -> impl Iterator<Item = &Call> {
        equal(&self.list, &self.by_target, |c| c.target, t)
    }
}

fn cols<const N: usize>(line: &str) -> Option<[&str; N]> {
    let mut it = line.split('\t');
    let mut out = [""; N];
    for c in &mut out {
        *c = it.next()?;
    }
    Some(out)
}

fn hex(s: &str) -> Option<u64> {
    u64::from_str_radix(s, 16).ok()
}

fn call_kind(s: &str) -> Option<&'static str> {
    ["bl", "tail", "vcall", "icall"].into_iter().find(|k| *k == s)
}

fn ref_kind(s: &str) -> Option<&'static str> {
    ["addr", "load", "store"].into_iter().find(|k| *k == s)
}

fn lazy<T>(cell: &OnceCell<T>, load: impl FnOnce() -> Result<T>) -> Result<&T> {
    if let Some(v) = cell.get() {
        return Ok(v);
    }
    let v = load()?;
    Ok(cell.get_or_init(|| v))
}

/// An index: its folder and what `index.json` says, its files read as the queries need them.
pub struct Index {
    dir: PathBuf,
    meta: Value,
    /// Its `index.json`, held shared while the index is open, so [`make`] never removes it under a query.
    _held: Option<std::fs::File>,
    functions: OnceCell<Vec<Function>>,
    calls: OnceCell<Calls>,
    refs: OnceCell<Vec<Ref>>,
    strings: OnceCell<Vec<(u64, String)>>,
    pointers: OnceCell<Vec<Pointer>>,
    symbols: OnceCell<Symbols>,
}

impl std::fmt::Debug for Index {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Index").field("dir", &self.dir).finish_non_exhaustive()
    }
}

impl Index {
    /// The index in `dir`: the facts' files, with or without `index.json` (a folder `longshot-builder dev facts`
    /// wrote has none: what it is of is not known, and `dis` needs it).
    pub fn open(dir: &Path) -> Result<Index> {
        if !dir.join("functions.tsv").is_file() {
            return Err(format!("{}: no index there", dir.display()));
        }
        let meta_file = dir.join(META);
        let (meta, held) = match std::fs::File::open(&meta_file) {
            Ok(mut f) => {
                f.lock_shared().map_err(|e| format!("{}: {e}", meta_file.display()))?;
                let mut text = String::new();
                std::io::Read::read_to_string(&mut f, &mut text)
                    .map_err(|e| format!("{}: {e}", meta_file.display()))?;
                let meta = serde_json::from_str::<Value>(&text).map_err(|e| format!("{}: {e}", meta_file.display()))?;
                (meta, Some(f))
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => (Value::Null, None),
            Err(e) => return Err(format!("{}: {e}", meta_file.display())),
        };
        if !meta.is_null() && meta["re_index"].as_u64() != Some(FORMAT) {
            return Err(format!("{}: an index of another format: index again", dir.display()));
        }
        if !dir.join("functions.tsv").is_file() || dir.join(GONE).exists() {
            // (removed, or marked to be, by a newer index between the look above and the hold)
            return Err(format!("{}: no index there", dir.display()));
        }
        Ok(Index {
            dir: dir.to_path_buf(),
            meta,
            _held: held,
            functions: OnceCell::new(),
            calls: OnceCell::new(),
            refs: OnceCell::new(),
            strings: OnceCell::new(),
            pointers: OnceCell::new(),
            symbols: OnceCell::new(),
        })
    }

    /// The index `<root>/current` names: the one made last.
    pub fn current(root: &Path) -> Result<Index> {
        let current = root.join(CURRENT);
        // (`current` read and the index it names held under the root's lock, shared: [`make`] puts an index in place,
        // renames `current` and removes the old ones under it, exclusive, so it either finishes removing one before
        // this reads `current`, or finds this one's hold on the index and keeps it)
        let lock_file = root.join(".lock");
        // (opened to read: a shared lock needs no more, and a cache mounted read-only is still read. With none there
        // (deleted, or a root no `make` has finished in), one is made, so a `make` starting now waits for this query;
        // where none can be made, no `make` can run either: it makes the same file first)
        let root_lock = match std::fs::File::open(&lock_file) {
            Ok(f) => Some(f),
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                std::fs::OpenOptions::new().write(true).create(true).truncate(false).open(&lock_file).ok()
            }
            Err(e) => return Err(format!("{}: {e}", lock_file.display())),
        };
        if let Some(f) = &root_lock {
            f.lock_shared().map_err(|e| format!("{}: {e}", lock_file.display()))?;
        }
        let name = std::fs::read_to_string(&current).map_err(|_| "no index yet".to_string())?;
        let name = name.trim();
        if !index_name(name) {
            return Err(format!("{}: not an index's name", current.display()));
        }
        let index = Index::open(&root.join(name));
        drop(root_lock);
        index
    }

    /// Its folder.
    pub fn dir(&self) -> &Path {
        &self.dir
    }

    /// What its `index.json` says (`null` without one).
    pub fn meta(&self) -> &Value {
        &self.meta
    }

    fn read(&self, file: &str) -> Result<String> {
        let p = self.dir.join(format!("{file}.tsv"));
        std::fs::read_to_string(&p).map_err(|e| format!("{}: {e}", p.display()))
    }

    fn parse<T>(&self, file: &str, mut row: impl FnMut(&str) -> Option<T>) -> Result<Vec<T>> {
        let text = self.read(file)?;
        let mut out = Vec::new();
        for (n, line) in text.lines().enumerate() {
            match row(line) {
                Some(r) => out.push(r),
                None => {
                    return Err(format!("{file}.tsv, line {}: not the facts' format: index again", n + 1));
                }
            }
        }
        Ok(out)
    }

    fn functions(&self) -> Result<&[Function]> {
        lazy(&self.functions, || {
            let mut fs = self.parse("functions", |l| {
                let [e, insns, labels, module, runs] = cols(l)?;
                let mut parsed = Vec::new();
                for r in runs.split(',').filter(|r| !r.is_empty()) {
                    let (a, b) = r.split_once('-')?;
                    parsed.push((hex(a)?, hex(b)?));
                }
                Some(Function {
                    entry: hex(e)?,
                    insns: insns.parse().ok()?,
                    labels: labels.parse().ok()?,
                    module: module.to_owned(),
                    runs_text: runs.to_owned(),
                    runs: parsed,
                })
            })?;
            fs.sort_by_key(|f| f.entry);
            Ok(fs)
        })
        .map(Vec::as_slice)
    }

    fn calls_table(&self) -> Result<&Calls> {
        lazy(&self.calls, || {
            let list = self.parse("calls", |l| {
                let [c, pc, kind, t, slot] = cols(l)?;
                Some(Call { caller: hex(c)?, pc: hex(pc)?, kind: call_kind(kind)?, target: hex(t)?, slot: hex(slot)? })
            })?;
            let by_caller = order_by(&list, |c| c.caller);
            let by_target = order_by(&list, |c| c.target);
            Ok(Calls { list, by_caller, by_target })
        })
    }

    fn refs(&self) -> Result<&[Ref]> {
        lazy(&self.refs, || {
            self.parse("refs", |l| {
                let [f, pc, kind, t] = cols(l)?;
                Some(Ref { f: hex(f)?, pc: hex(pc)?, kind: ref_kind(kind)?, target: hex(t)? })
            })
        })
        .map(Vec::as_slice)
    }

    fn strings_table(&self) -> Result<&[(u64, String)]> {
        lazy(&self.strings, || {
            let mut s = self.parse("strings", |l| {
                let [a, text] = cols(l)?;
                Some((hex(a)?, serde_json::from_str::<String>(text).ok()?))
            })?;
            s.sort_by_key(|(a, _)| *a);
            Ok(s)
        })
        .map(Vec::as_slice)
    }

    fn pointers(&self) -> Result<&[Pointer]> {
        lazy(&self.pointers, || {
            let mut p = self.parse("pointers", |l| {
                let [a, f, t, s] = cols(l)?;
                Some(Pointer { addr: hex(a)?, f: hex(f)?, table: hex(t)?, slot: hex(s)? })
            })?;
            p.sort_by_key(|p| p.addr);
            Ok(p)
        })
        .map(Vec::as_slice)
    }

    fn symbols(&self) -> Result<&Symbols> {
        lazy(&self.symbols, || {
            let list = self.parse("symbols", |l| {
                let [a, name] = cols(l)?;
                Some((hex(a)?, name.to_owned()))
            })?;
            let mut s = Symbols { names: HashMap::new(), by_name: HashMap::new() };
            for (a, name) in list {
                s.by_name.entry(name.clone()).or_insert(a);
                s.names.entry(a).or_insert(name);
            }
            Ok(s)
        })
    }

    /// A function's or a datum's name: its export's (the first), else `f_<addr>`.
    pub fn name(&self, addr: u64) -> Result<String> {
        Ok(named(self.symbols()?, addr))
    }

    fn string_at(&self, addr: u64) -> Result<Option<&str>> {
        let s = self.strings_table()?;
        Ok(s.binary_search_by_key(&addr, |(a, _)| *a).ok().map(|i| s[i].1.as_str()))
    }

    fn function_at(&self, entry: u64) -> Result<Option<&Function>> {
        let fs = self.functions()?;
        Ok(fs.binary_search_by_key(&entry, |f| f.entry).ok().map(|i| &fs[i]))
    }

    /// The function whose code holds `pc` (of the eight that start nearest before it), if any.
    pub fn holder(&self, pc: u64) -> Result<Option<u64>> {
        let fs = self.functions()?;
        let end = fs.partition_point(|f| f.entry <= pc);
        Ok(fs[end.saturating_sub(8)..end]
            .iter()
            .rev()
            .find(|f| f.runs.iter().any(|&(lo, hi)| (lo..hi).contains(&pc)))
            .map(|f| f.entry))
    }

    /// The entry `text` names: an export's name, `f_<hex>`, `0x<hex>` or bare hex (an export of that name first),
    /// which must be a function's entry.
    pub fn function(&self, text: &str) -> Result<u64> {
        let t = text.trim();
        let symbols = self.symbols()?;
        // (as re.py: an export's name first, unless it starts as an address does; then the address; then an export
        // whose name only looks like one, `f_main`)
        let numeric = || {
            let digits = t.strip_prefix("f_").or_else(|| t.strip_prefix("0x")).unwrap_or(t);
            let ok = (1..=16).contains(&digits.len()) && digits.chars().all(|c| c.is_ascii_hexdigit());
            if ok { hex(digits) } else { None }
        };
        let looks_numeric = t.starts_with("f_") || t.starts_with("0x");
        let a = if looks_numeric { None } else { symbols.by_name.get(t).copied() }
            .or_else(numeric)
            .or_else(|| symbols.by_name.get(t).copied())
            .ok_or_else(|| format!("{t}: no function or export of that name"))?;
        if self.function_at(a)?.is_some() {
            return Ok(a);
        }
        match self.holder(a)? {
            Some(e) => Err(format!("{t}: not an entry; it is inside f_{e:08x}")),
            None => Err(format!("{t}: no function of the lift starts there")),
        }
    }

    // ---- the queries ---------------------------------------------------------------------------------------------

    /// `fn F`: the function at entry `f` ([`Index::function`] finds it).
    pub fn function_info(&self, f: u64) -> Result<Answer> {
        let func = self.function_at(f)?.ok_or_else(|| format!("f_{f:08x}: no function of the lift starts there"))?;
        let calls = self.calls_table()?;
        let sy = self.symbols()?;
        let callers = calls.to(f).count();
        let mut own: Vec<&Call> = calls.from(f).collect();
        own.sort_by_key(|c| c.pc);
        let call_rows = own
            .iter()
            .map(|c| {
                vec![
                    ("kind", json!(c.kind)),
                    ("target", if c.target == 0 { Value::Null } else { json!(named(sy, c.target)) }),
                    ("slot", if c.kind == "vcall" { json!(format!("{:x}", c.slot)) } else { Value::Null }),
                ]
            })
            .collect();
        let mut seen = HashSet::new();
        let mut string_rows = Vec::new();
        let mut own_refs: Vec<&Ref> = self.refs()?.iter().filter(|r| r.f == f).collect();
        own_refs.sort_by_key(|r| r.pc);
        for r in own_refs {
            if let Some(text) = self.string_at(r.target)?
                && seen.insert(r.target)
            {
                string_rows.push(vec![("addr", json!(format!("{:x}", r.target))), ("text", json!(text))]);
            }
        }
        let tables = self
            .pointers()?
            .iter()
            .filter(|p| p.f == f)
            .map(|p| vec![("table", json!(format!("{:x}", p.table))), ("slot", json!(format!("{:x}", p.slot)))])
            .collect();
        Ok(Answer::Record(vec![
            ("function", Field::Value(json!(named(sy, f)))),
            ("entry", Field::Value(json!(format!("{f:x}")))),
            ("instructions", Field::Value(json!(func.insns))),
            ("labels", Field::Value(json!(func.labels))),
            ("module", Field::Value(json!(func.module))),
            ("runs", Field::Value(json!(func.runs_text))),
            ("callers", Field::Value(json!(callers))),
            ("calls", Field::Rows(call_rows)),
            ("strings", Field::Rows(string_rows)),
            ("in_tables", Field::Rows(tables)),
        ]))
    }

    /// `callers F` (`up`) or `callees F`, to `depth` calls away, breadth first: `bl` and tail calls; for callees, F's
    /// own virtual calls too (`vcall slot N`: their targets are not known from the code).
    pub fn calls(&self, f: u64, up: bool, depth: usize) -> Result<Answer> {
        let calls = self.calls_table()?;
        let sy = self.symbols()?;
        let followed = |c: &&Call| c.kind == "bl" || c.kind == "tail";
        let mut seen = HashSet::from([f]);
        let mut todo = std::collections::VecDeque::from([(f, 0usize)]);
        let mut out = Vec::new();
        while let Some((g, d)) = todo.pop_front() {
            if d >= depth {
                continue;
            }
            let edges: Vec<(u64, u64, &str)> = if up {
                calls.to(g).filter(followed).map(|c| (c.caller, c.pc, c.kind)).collect()
            } else {
                calls.from(g).filter(followed).map(|c| (c.target, c.pc, c.kind)).collect()
            };
            for (h, pc, kind) in edges {
                out.push(vec![
                    ("depth", json!(d + 1)),
                    ("function", json!(named(sy, h))),
                    ("from", json!(named(sy, g))),
                    ("pc", json!(format!("{pc:x}"))),
                    ("kind", json!(kind)),
                ]);
                if seen.insert(h) {
                    todo.push_back((h, d + 1));
                }
            }
        }
        if !up && depth >= 1 {
            for c in calls.from(f).filter(|c| c.kind == "vcall") {
                out.push(vec![
                    ("depth", json!(1)),
                    ("function", Value::Null),
                    ("from", json!(named(sy, f))),
                    ("pc", json!(format!("{:x}", c.pc))),
                    ("kind", json!(format!("vcall slot {:x}", c.slot))),
                ]);
            }
        }
        Ok(Answer::Rows(out))
    }

    /// `xrefs ADDR`: every call to `a`, every reference the code makes to it, every data word that holds it.
    pub fn xrefs(&self, a: u64) -> Result<Answer> {
        let sy = self.symbols()?;
        let mut out: Vec<Row> = Vec::new();
        for c in self.calls_table()?.to(a) {
            out.push(vec![
                ("kind", json!(c.kind)),
                ("function", json!(named(sy, c.caller))),
                ("pc", json!(format!("{:x}", c.pc))),
            ]);
        }
        for r in self.refs()?.iter().filter(|r| r.target == a) {
            out.push(vec![
                ("kind", json!(r.kind)),
                ("function", json!(named(sy, r.f))),
                ("pc", json!(format!("{:x}", r.pc))),
            ]);
        }
        for p in self.pointers()?.iter().filter(|p| p.f == a) {
            out.push(vec![
                ("kind", json!("pointer")),
                ("addr", json!(format!("{:x}", p.addr))),
                ("table", json!(format!("{:x}", p.table))),
                ("slot", json!(format!("{:x}", p.slot))),
            ]);
        }
        Ok(Answer::Rows(out))
    }

    /// `strings TEXT [--regex]`: the strings that hold `text` (or match it, a regular expression: Rust's `regex`), at
    /// most [`MOST_STRINGS`], each with the functions that make its address.
    pub fn strings(&self, text: &str, regex: bool) -> Result<Answer> {
        let rx = if regex { Some(regex::Regex::new(text).map_err(|e| format!("{text}: {e}"))?) } else { None };
        let found: Vec<&(u64, String)> = self
            .strings_table()?
            .iter()
            .filter(|(_, s)| match &rx {
                Some(rx) => rx.is_match(s),
                None => s.contains(text),
            })
            .take(MOST_STRINGS)
            .collect();
        let sy = self.symbols()?;
        let wanted: HashSet<u64> = found.iter().map(|(a, _)| *a).collect();
        let mut users: HashMap<u64, BTreeSet<String>> = HashMap::new();
        for r in self.refs()?.iter().filter(|r| wanted.contains(&r.target)) {
            users.entry(r.target).or_default().insert(named(sy, r.f));
        }
        Ok(Answer::Rows(
            found
                .into_iter()
                .map(|(a, s)| {
                    let fns: Vec<String> = users.remove(a).map(|u| u.into_iter().collect()).unwrap_or_default();
                    vec![("addr", json!(format!("{a:x}"))), ("text", json!(s)), ("functions", json!(fns))]
                })
                .collect(),
        ))
    }

    /// `const VALUE`: the functions with the constant `text` ([`number`]) as 64 bits and as 32 (so a negative one is
    /// found as a `w` register's too).
    pub fn constants(&self, text: &str) -> Result<Answer> {
        let v = number(text)?;
        #[allow(clippy::cast_sign_loss, clippy::cast_possible_truncation)]
        let full = (v as u128 & u128::from(u64::MAX)) as u64;
        let mut values = vec![full, full & 0xffff_ffff];
        values.sort_unstable();
        values.dedup();
        let sy = self.symbols()?;
        // (consts.tsv is the largest file: read a line at a time, nothing kept but the matches; every line checked, so a
        // damaged index is said, never an empty answer)
        let path = self.dir.join("consts.tsv");
        let file = std::fs::File::open(&path).map_err(|e| format!("{}: {e}", path.display()))?;
        let mut found: Vec<Vec<Row>> = vec![Vec::new(); values.len()];
        for (n, line) in std::io::BufRead::lines(std::io::BufReader::new(file)).enumerate() {
            let line = line.map_err(|e| format!("{}: {e}", path.display()))?;
            let row = cols(&line).and_then(|[f, pc, kind, value]| {
                Some((
                    hex(f)?,
                    hex(pc)?,
                    ["mov", "imm", "fimm", "data4", "data8"].into_iter().find(|k| *k == kind)?,
                    hex(value)?,
                ))
            });
            let Some((f, pc, kind, value)) = row else {
                return Err(format!("consts.tsv, line {}: not the facts' format: index again", n + 1));
            };
            let Some(i) = values.iter().position(|&w| w == value) else { continue };
            found[i].push(vec![
                ("function", json!(named(sy, f))),
                ("pc", json!(format!("{pc:x}"))),
                ("kind", json!(kind)),
                ("bits", json!(format!("{:x}", values[i]))),
                ("as", json!(v.to_string())),
            ]);
        }
        Ok(Answer::Rows(found.into_iter().flatten().collect()))
    }

    /// `vtable ADDR`: the function pointers of the run of them `a` is in, from `a` on, each with its slot (its byte
    /// offset from the run's start).
    pub fn vtable(&self, a: u64) -> Result<Answer> {
        let ptrs = self.pointers()?;
        let sy = self.symbols()?;
        let at = ptrs.binary_search_by_key(&a, |p| p.addr).map_err(|_| format!("{a:x}: no function pointer there"))?;
        let table = ptrs[at].table;
        Ok(Answer::Rows(
            ptrs[at..]
                .iter()
                .take_while(|p| p.table == table)
                .map(|p| {
                    vec![
                        ("slot", json!(format!("{:x}", p.slot))),
                        ("addr", json!(format!("{:x}", p.addr))),
                        ("function", json!(named(sy, p.f))),
                    ]
                })
                .collect(),
        ))
    }

    /// `vslot F`: the tables `f` is in, at which slot, and how many virtual calls go through that slot.
    pub fn vslot(&self, f: u64) -> Result<Answer> {
        let calls = self.calls_table()?;
        let mut out = Vec::new();
        for p in self.pointers()?.iter().filter(|p| p.f == f) {
            let n = calls.list.iter().filter(|c| c.kind == "vcall" && c.slot == p.slot).count();
            out.push(vec![
                ("table", json!(format!("{:x}", p.table))),
                ("slot", json!(format!("{:x}", p.slot))),
                ("vcalls_of_slot", json!(n)),
            ]);
        }
        Ok(Answer::Rows(out))
    }

    /// `dis F`: `f`'s instructions from the image the index names (refused when the image is no longer the one the
    /// index was made of), each branch's target named, each address the code makes with its string.
    pub fn disassembly(&self, f: u64) -> Result<Answer> {
        let func = self.function_at(f)?.ok_or_else(|| format!("f_{f:08x}: no function of the lift starts there"))?;
        let dir = self.meta["image"].as_str().ok_or("the index names no image: make it with mod re index")?;
        let want = self.meta["image_sha256"].as_str().ok_or("the index names no image's digest: index again")?;
        let image = verified_image(Path::new(dir), want)?;
        let sy = self.symbols()?;
        let mut at_pc: HashMap<u64, Vec<&Ref>> = HashMap::new();
        for r in self.refs()?.iter().filter(|r| r.f == f) {
            at_pc.entry(r.pc).or_default().push(r);
        }
        let mut out = Vec::new();
        for &(lo, hi) in &func.runs {
            for line in facts::disasm(&image, lo, hi).lines() {
                let mut line = line.to_owned();
                if let Some(t) = line.rsplit_once("-> ").and_then(|(_, t)| hex(t)) {
                    line.push_str(&format!(" <{}>", named(sy, t)));
                }
                let pc = line.split(' ').next().and_then(hex);
                for r in pc.and_then(|pc| at_pc.get(&pc)).into_iter().flatten() {
                    line.push_str(&format!("  ; {:x}", r.target));
                    if let Some(s) = self.string_at(r.target)? {
                        line.push_str(&format!(" {}", json!(s)));
                    }
                }
                out.push(line);
            }
        }
        Ok(Answer::Lines(out))
    }
}

/// `image.json` as the image's loader reads it (image's lib.rs `Meta`): what [`verified_image`] makes an image of.
#[derive(serde::Deserialize)]
struct ImageMeta {
    base: u64,
    end: u64,
    modules: Vec<ModuleMeta>,
    #[serde(default)]
    hooks: Vec<image::Hook>,
    #[serde(default)]
    exports: std::collections::BTreeMap<String, u64>,
}

#[derive(serde::Deserialize)]
struct ModuleMeta {
    #[serde(flatten)]
    module: image::Module,
    #[serde(default)]
    init: u64,
}

/// The image in `dir`, when it is the one whose [`image_digest`] is `want`: `image.json` and `image.bin` read once,
/// their digest checked, and the image made of those same bytes (as `Image::load` makes it), so the bytes decoded are
/// the bytes checked.
fn verified_image(dir: &Path, want: &str) -> Result<Image> {
    use sha2::{Digest, Sha256};
    let read = |name: &str| {
        let p = dir.join(name);
        std::fs::read(&p).map_err(|e| format!("{}: {e}", p.display()))
    };
    let (json_bytes, bin) = (read("image.json")?, read("image.bin")?);
    let mut h = Sha256::new();
    h.update(&json_bytes);
    h.update(&bin);
    let got: String = h.finalize().iter().map(|b| format!("{b:02x}")).collect();
    if got != want {
        return Err(format!(
            "{}: not the image the index was made of (another build of the game since?): index again",
            dir.display()
        ));
    }
    let bad = |e: String| format!("{}: {e}", dir.display());
    let meta: ImageMeta = serde_json::from_slice(&json_bytes).map_err(|e| bad(format!("image.json: {e}")))?;
    if meta.end.checked_sub(meta.base) != Some(bin.len() as u64) {
        return Err(bad("image.bin is not the size image.json says".into()));
    }
    let mut modules = meta.modules;
    modules.sort_by_key(|m| m.module.base);
    let inits = modules.iter().map(|m| m.init).collect();
    let modules = modules.into_iter().map(|m| m.module).collect();
    let image = Image::new(meta.base, bin, modules).map_err(|e| bad(e.to_string()))?;
    Ok(image.with_tables(meta.hooks, meta.exports, inits))
}

fn named(s: &Symbols, addr: u64) -> String {
    s.names.get(&addr).cloned().unwrap_or_else(|| format!("f_{addr:08x}"))
}

#[cfg(test)]
mod tests;
