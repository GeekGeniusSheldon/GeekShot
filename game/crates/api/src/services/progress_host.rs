//! `longshot/progress-host`: the Progress and Collectibles pages' data and edits, for the system mod that draws them
//! (`system/debug-progress`, TypeScript). Data only: the mod draws everything. Its permission, `progress.host`, is a system
//! mod's alone (docs/dev/reference/debug-progress.md).
//!
//! **The catalog** (what the pages list: [`debug_progress::Catalog`]) is made from the player's own RomFS by
//! [`debug_progress::extract`], once per game version and language: the first ask starts it on a thread of its own (about a
//! second: some 2,700 files read on [`READERS`] threads), which keeps it in the game folder's `cache/debug-progress/`, keyed by
//! what those files hold (a mod's file of the same size is another) and the catalog's version; a later start's first ask
//! reads them again for the key alone, on that thread, and takes the catalog from there. Nothing is read or listed
//! before the first ask. The fake game makes it at the call from the files a test serves, and keeps no cache.
//!
//! **Values** are read from the game's flags as `game.flags` reads them; a Bool64 (a placement's: a chest of the one
//! model with no switch, a Gold Skulltula, a piece of heart) from the save's sorted list. A Gold Skulltula has two there,
//! which the game sets together: either set is it taken, and a change writes both. A change asked counts as made while its
//! edit waits, then until the game has taken it (it takes a switch, a chapter's step and a count at its next update), or
//! for [`PENDING_NS`] at most; a save loaded ends it.
//!
//! **Changes** are edits (`game_core::edits`): a row's flag, or a whole part's flags, with what each switch stands for
//! (`debug_progress::plan::gifts_of`: an item, an amount, a Gold Skulltula's token, a piece of heart, a dungeon's small key,
//! map, compass or boss key) given as it is set and taken back as it is cleared, all made together at Link's next update
//! through the game's own setters (a Bool64 in place: the game has no setter for that kind), on the inventory as it is
//! then, or none of it; what came of each is read back at the next look, a refused one's values no longer shown as
//! made (`values().refused` says why; `values().missed` how many of a made one's changes the game did not take). With
//! `gifts` false only the flags are changed, nothing given or taken. An edit is of the save it was asked of: those waiting
//! are dropped as a map or a save loads (the pause menu's load fills the game's data in place, so nothing else tells it).
//! A change is planned on the values shown, those of the edits waiting among them, so it goes with the edits it was planned
//! on: one of them not made, it is not made either.

use std::cell::RefCell;
use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Condvar, Mutex, PoisonError, mpsc};

use debug_progress::extract::Files;
use debug_progress::{Catalog, Change, Gift, Kind};
use game_core::edits::{self, Given, Outcome, Target, Write};
use game_core::flags::{FlagKind, GameData};
use serde_json::{Value as J, json};

use game_sites::MainThread;

use crate::bindings::{GameMode, Permission, ProgressHostApi, ProgressHostChanged};
use crate::call::{CallCx, ModId};
use crate::error::{ApiError, ApiResult};
use crate::script::ScriptHost;
use crate::value::{Json, ToValue};

use super::Services;

/// A file's decoded bytes, at most (the largest a catalog reads, the GameDataList, is 1.4 MB; a text archive 3 MB).
const FILE_MAX: usize = 64 << 20;
/// The threads that read the RomFS's files at once.
const READERS: usize = 8;
/// The files read past the one given next, at most (each held until those before it are given).
const AHEAD: usize = READERS * 4;
/// How long a change made counts as made when the game has not taken it (ns).
const PENDING_NS: i64 = 30_000_000_000;

/// A catalog made, with its answer for the script.
struct Ready {
    catalog: Catalog,
    json: Json,
}

/// What making a catalog came to.
#[derive(Clone)]
enum Made {
    Ready(Arc<Ready>),
    Failed(Arc<str>),
}

/// The real game's catalog, by the game's language it was made for (the files do not change under a running game).
static KEPT: Mutex<Option<(String, Made)>> = Mutex::new(None);
/// A thread is making one.
static READING: AtomicBool = AtomicBool::new(false);
thread_local! {
    /// The fake game's catalog, by its key (the fake RomFS is the test thread's).
    static FAKE_KEPT: RefCell<Option<(String, Made)>> = const { RefCell::new(None) };
}

/// FNV-1a over `bytes`, onto `h`.
fn fnv(h: &mut u64, bytes: &[u8]) {
    for &b in bytes {
        *h = (*h ^ u64::from(b)).wrapping_mul(0x0100_0000_01b3);
    }
}

/// What a kept catalog must have been made from: every file the extract reads with `archive`, by path and contents (a
/// mod's of the same size is another), and the Inventory editor's items. Read on [`READERS`] threads.
fn source_key(archive: Option<&str>) -> String {
    const START: u64 = 0xcbf2_9ce4_8422_2325;
    let rels = debug_progress::extract::sources(&RomFiles, archive);
    let mut h = START;
    for item in game_core::travel::INVENTORY_ITEMS {
        fnv(&mut h, item.as_bytes());
        fnv(&mut h, &[0]);
    }
    // (each file's own number on the thread that reads it, as the file is kept: not decoded)
    let one = |rel: &str| {
        let mut h = START;
        fnv(&mut h, rel.as_bytes());
        if let Some(b) = host_sys::romfs::read(rel, FILE_MAX) {
            fnv(&mut h, &[1]);
            fnv(&mut h, &b);
        }
        Some(h.to_le_bytes().to_vec())
    };
    read_in_order(&rels, &one, !host_sys::FAKE, &mut |_, b| fnv(&mut h, b));
    format!("progress catalog {} {} files {h:016x}", debug_progress::catalog::VERSION, rels.len())
}

/// The last file of `dir` ending `tail` whose name begins `stem` (`"<stem>.Product.<n>..."`): the highest version.
fn last_of(dir: &str, stem: &str, tail: &str) -> Option<String> {
    host_sys::romfs::list(dir)?
        .into_iter()
        .filter(|e| {
            !e.is_dir
                && e.name.len() < 100
                && e.name.ends_with(tail)
                && e.name.strip_prefix(stem).is_some_and(|rest| rest.starts_with(".Product."))
        })
        .map(|e| e.name)
        .max()
        .map(|n| format!("{dir}/{n}"))
}

/// The player's RomFS, as the extract reads it.
struct RomFiles;

impl Files for RomFiles {
    fn list(&self, dir: &str) -> Vec<(String, bool)> {
        host_sys::romfs::list(dir).unwrap_or_default().into_iter().map(|e| (e.name, e.is_dir)).collect()
    }

    fn read(&self, rel: &str) -> Option<Vec<u8>> {
        if rel.ends_with(".zs") {
            host_sys::romfs::read_zs(rel, FILE_MAX)
        } else {
            host_sys::romfs::read(rel, FILE_MAX)
        }
    }

    /// Read on [`READERS`] threads (the host's RomFS index serves any thread), given in their order: [`read_in_order`].
    fn read_each(&self, rels: &[String], each: &mut dyn FnMut(usize, &[u8])) {
        read_in_order(rels, &|r: &str| self.read(r), !host_sys::FAKE, each);
    }
}

/// Each of `rels` read by `read` (on [`READERS`] threads when `threaded`) and given to `each` in their order. A reader
/// waits rather than read more than [`AHEAD`] files past the one given next, so a slow file holds at most that many read
/// ahead (the game's maps are up to a few MB each).
fn read_in_order(
    rels: &[String],
    read: &(dyn Fn(&str) -> Option<Vec<u8>> + Sync),
    threaded: bool,
    each: &mut dyn FnMut(usize, &[u8]),
) {
    let sequential = |each: &mut dyn FnMut(usize, &[u8])| {
        for (i, r) in rels.iter().enumerate() {
            if let Some(b) = read(r) {
                each(i, &b);
            }
        }
    };
    if !threaded || rels.len() < 2 {
        return sequential(each);
    }
    let next = AtomicUsize::new(0);
    // (the index given next, and its signal: a reader of one too far ahead waits on it)
    let given_to = (Mutex::new(0usize), Condvar::new());
    let wait_turn = |i: usize| {
        let (m, cv) = &given_to;
        let mut g = m.lock().unwrap_or_else(PoisonError::into_inner);
        while i >= g.saturating_add(AHEAD) {
            g = cv.wait(g).unwrap_or_else(PoisonError::into_inner);
        }
    };
    let (tx, rx) = mpsc::sync_channel::<(usize, Option<Vec<u8>>)>(AHEAD);
    let given = std::thread::scope(|s| {
        let mut readers = 0;
        for n in 0..READERS {
            let (tx, next, wait_turn) = (tx.clone(), &next, &wait_turn);
            let spawned = std::thread::Builder::new().name(format!("progress-read-{n}")).spawn_scoped(s, move || {
                loop {
                    let i = next.fetch_add(1, Ordering::Relaxed);
                    let Some(r) = rels.get(i) else { break };
                    wait_turn(i);
                    if tx.send((i, read(r))).is_err() {
                        break;
                    }
                }
            });
            readers += usize::from(spawned.is_ok());
        }
        drop(tx);
        if readers == 0 {
            return false;
        }
        // (each in its order: the ones read ahead held until those before them are in; on the way out, a panic in
        // `each` included, every reader let go)
        struct Release<'a>(&'a (Mutex<usize>, Condvar));
        impl Drop for Release<'_> {
            fn drop(&mut self) {
                *self.0.0.lock().unwrap_or_else(PoisonError::into_inner) = usize::MAX;
                self.0.1.notify_all();
            }
        }
        let _release = Release(&given_to);
        let mut held: BTreeMap<usize, Option<Vec<u8>>> = BTreeMap::new();
        let mut want = 0;
        for (i, b) in rx {
            held.insert(i, b);
            let was = want;
            while let Some(b) = held.remove(&want) {
                if let Some(b) = b {
                    each(want, &b);
                }
                want += 1;
            }
            if want != was {
                *given_to.0.lock().unwrap_or_else(PoisonError::into_inner) = want;
                given_to.1.notify_all();
            }
        }
        true
    });
    if !given {
        sequential(each);
    }
}

/// The cache file of a language's catalog.
fn cache_file(code: &str) -> Option<PathBuf> {
    let safe = code.chars().all(|c| c.is_ascii_alphanumeric()) && !code.is_empty();
    host_sys::paths::dir(host_sys::paths::Dir::Cache)
        .map(|d| d.join("debug-progress").join(format!("catalog-{}.json", if safe { code } else { "none" })))
}

/// A cached catalog of `key`: its first line the key, the rest the catalog's JSON.
fn read_cache(file: &PathBuf, key: &str) -> Option<Catalog> {
    let text = std::fs::read_to_string(file).ok()?;
    let (first, rest) = text.split_once('\n')?;
    (first == key).then(|| Catalog::from_json(rest)).flatten()
}

/// `cat` kept in `file` under `key`: written to a part of its own first (this process's and this write's: two games, or
/// two threads, never write one part), then renamed over the file whole.
fn write_cache(file: &PathBuf, key: &str, cat: &Catalog) {
    static WRITES: AtomicUsize = AtomicUsize::new(0);
    let n = WRITES.fetch_add(1, Ordering::Relaxed);
    let tmp = file.with_extension(format!("json.{}-{n}.part", std::process::id()));
    let written = file.parent().is_some_and(|d| std::fs::create_dir_all(d).is_ok())
        && std::fs::write(&tmp, format!("{key}\n{}", cat.to_json())).is_ok()
        && std::fs::rename(&tmp, file).is_ok();
    if !written {
        let _ = std::fs::remove_file(&tmp);
        host_sys::log::warn(&format!("progress: the catalog could not be kept in {}", file.display()));
    }
}

/// A flag's kind as one letter of the script's `flags.kind`.
fn kind_letter(k: Kind) -> char {
    match k {
        Kind::Bool => 'b',
        Kind::Int => 'i',
        Kind::Enum => 'e',
        Kind::Bool64 => 'B',
    }
}

/// The catalog as the script reads it, in one call within a callback's budget: the flags as columns (their names, their
/// kinds as one string, their homes), not an object each (3,000 objects cost the call some 12 ms); what sets each and
/// where else it is used left to [`ProgressHostApi::uses`]; a chest's gifts as whether it has any; the flags' keys (a
/// placement's 64-bit id is past a script's numbers) and what only the plans need left out; a prize's gifts as the
/// items it gives (an upgrade's sizes, smallest first), for its row's help.
fn script_json(cat: &Catalog) -> ApiResult<Json> {
    let mut v =
        serde_json::to_value(cat).map_err(|e| ApiError::host(format!("the catalog could not be written: {e}")))?;
    if let Some(o) = v.as_object_mut() {
        for k in ["version", "language", "depends", "stones"] {
            o.remove(k);
        }
        let names: Vec<&str> = cat.flags.iter().map(|f| f.name.as_str()).collect();
        let kinds: String = cat.flags.iter().map(|f| kind_letter(f.kind)).collect();
        let homes: Vec<i64> = cat.flags.iter().map(|f| f.home.map_or(-1, |h| h as i64)).collect();
        o.insert("flags".into(), json!({ "name": names, "kind": kinds, "home": homes }));
        if let Some(J::Array(chests)) = o.get_mut("chests") {
            for c in chests.iter_mut().filter_map(J::as_object_mut) {
                c.remove("key");
                if c.remove("gives").is_some() {
                    c.insert("gives".into(), J::Bool(true));
                }
            }
        }
        let prizes = cat
            .prizes
            .iter()
            .map(|p| {
                let mut items = Vec::new();
                let mut upgrade = false;
                for g in &p.gives {
                    match g {
                        Gift::Have { item } | Gift::Count { item, .. } => items.push(item.clone()),
                        Gift::Upgrade { items: sizes } => {
                            items.extend(sizes.iter().cloned());
                            upgrade = true;
                        }
                        Gift::HeartPiece | Gift::Dungeon { .. } => {}
                    }
                }
                let mut o = json!({ "flag": p.flag, "items": items });
                if upgrade {
                    o["upgrade"] = J::Bool(true);
                }
                o
            })
            .collect();
        o.insert("prizes".into(), J::Array(prizes));
    }
    Json::tree(v)
}

/// The most flags one `uses` call takes.
const USES_MAX: usize = 4096;

/// The catalog for the game's language `lang`, and its key: the cache's when it was made from the same files, else made
/// from the RomFS (and kept). `kept`: one made before, taken when its key is this one's.
fn make(lang: &str, kept: Option<&(String, Made)>) -> (String, Made) {
    let code = content::read::archive_code(lang).unwrap_or("USen");
    let archive = last_of("Mals", code, ".sarc.zs");
    let t0 = host_sys::time::now_ns();
    let ms = || (host_sys::time::now_ns() - t0) / 1_000_000;
    let key = source_key(archive.as_deref());
    if let Some((k, m)) = kept
        && *k == key
    {
        return (key, m.clone());
    }
    let read = ms();
    let file = if host_sys::FAKE { None } else { cache_file(code) };
    let cached = file.as_ref().and_then(|f| read_cache(f, &key));
    let catalog = match cached {
        Some(c) => {
            host_sys::log::info(&format!("progress: the catalog kept from before, its files read in {read} ms"));
            c
        }
        None => {
            match debug_progress::extract::extract(&RomFiles, archive.as_deref(), game_core::travel::INVENTORY_ITEMS) {
                Ok((c, notes)) => {
                    for n in notes {
                        host_sys::log::info(&format!("progress: {n}"));
                    }
                    host_sys::log::info(&format!(
                        "progress: the catalog made from the game's files in {} ms ({read} of them to tell the files apart)",
                        ms()
                    ));
                    if let Some(f) = &file {
                        write_cache(f, &key, &c);
                    }
                    c
                }
                Err(e) => {
                    host_sys::log::warn(&format!("progress: no catalog: {e}"));
                    return (key, Made::Failed(Arc::from(format!("The game's files could not be read: {e}."))));
                }
            }
        }
    };
    let made = match script_json(&catalog) {
        Ok(json) => Made::Ready(Arc::new(Ready { catalog, json })),
        Err(e) => Made::Failed(Arc::from(e.to_string())),
    };
    (key, made)
}

/// What an ask finds.
enum Lookup {
    Ready(Arc<Ready>),
    Reading,
    Failed(Arc<str>),
}

/// The catalog now; with `start`, the first ask (or the first after the language changed) starts making it. Without, it
/// is only looked up: `Reading` while it is being made, `Failed` with no words when nobody asked for it yet (no file is
/// listed or read: the pages' script asks so as the game starts).
fn lookup(start: bool) -> Lookup {
    let as_lookup = |m: &Made| match m {
        Made::Ready(r) => Lookup::Ready(Arc::clone(r)),
        Made::Failed(w) => Lookup::Failed(Arc::clone(w)),
    };
    let none = || Lookup::Failed(Arc::from(""));
    if host_sys::FAKE {
        return FAKE_KEPT.with(|kept| {
            let mut kept = kept.borrow_mut();
            if start {
                // (a test may change its files between two asks: looked at each time)
                *kept = Some(make(&host_sys::info::game_language(), kept.as_ref()));
            }
            kept.as_ref().map_or_else(none, |(_, m)| as_lookup(m))
        });
    }
    let lang = host_sys::info::game_language();
    if let Some((l, m)) = KEPT.lock().unwrap_or_else(PoisonError::into_inner).as_ref()
        && *l == lang
    {
        return as_lookup(m);
    }
    if !start {
        return if READING.load(Ordering::Acquire) { Lookup::Reading } else { none() };
    }
    if READING.swap(true, Ordering::AcqRel) {
        return Lookup::Reading;
    }
    let spawned = std::thread::Builder::new().name("progress-catalog".into()).spawn(move || {
        let (_, m) = make(&lang, None);
        *KEPT.lock().unwrap_or_else(PoisonError::into_inner) = Some((lang, m));
        READING.store(false, Ordering::Release);
    });
    if spawned.is_err() {
        READING.store(false, Ordering::Release);
        return Lookup::Failed(Arc::from("The game could not start reading its files."));
    }
    Lookup::Reading
}

/// Frames between two looks of the step (four times a second at 60 fps).
const STEP_FRAMES: u32 = 15;

/// What the service keeps between calls: the changes not taken yet and the edits they are in, what `changed` last told,
/// and the pages that watch.
#[derive(Default)]
pub(crate) struct ProgressHostService {
    /// Each change asked: its value, when (ns) and its edit (`game_core::edits`), until the game has taken it (or
    /// refused it).
    pending: HashMap<usize, (i64, i64, u64)>,
    /// The game's data the changes were asked of.
    data: Option<GameData>,
    /// Each edit not made yet: the flags it writes.
    edits: HashMap<u64, Vec<usize>>,
    /// Why the last edit asked was not made, until the next is asked.
    refused: Option<String>,
    /// How many changes of the edits made the game did not take, until the next is asked.
    missed: u32,
    /// The pages each mod shows (`watch`): a mod stopped shows none ([`Services::progress_host_gone`]).
    watching: HashMap<ModId, u32>,
    /// The frames since the step last looked.
    frames: u32,
    /// The state, the values, and the edits waiting and refused the holders were last told of (or read themselves).
    told: Option<(Told, Vec<Option<i64>>, EditsTold)>,
}

/// What an edit gives (else takes back), and the flag that stands for it, by its index in the catalog.
type Gives = (Gift, bool, Option<usize>);

/// The edits waiting, why the last one was refused and what was missed, as `changed` compares them.
type EditsTold = (usize, Option<String>, u32);

/// What `state()` says, as `changed` compares it.
#[derive(Debug, Clone, PartialEq, Eq)]
struct Told {
    ready: bool,
    reading: bool,
    failed: bool,
    play: bool,
    tools: bool,
}

impl ProgressHostService {
    /// The game's data now; another save's changes no longer shown as made (its edits stay known until what came of
    /// them is read: why one was not made is still to be told).
    fn data(&mut self) -> Option<GameData> {
        let d = GameData::current();
        if d != self.data {
            self.pending.clear();
            self.data = d;
        }
        d
    }

    /// A map or a save is loading, or no save is played: the edits waiting, of the save played till now, dropped, and
    /// no change shown as made any more. (The pause menu's load fills the game's data where it is: its address does not
    /// tell the new save from the old.)
    fn leave_save(&mut self) {
        if edits::waiting() > 0 || edits::tidying() {
            edits::drop_all(edits::LOADED);
        }
        self.pending.clear();
    }

    /// What came of the edits made or refused since the last look: a refused one's changes no longer shown as made.
    fn absorb(&mut self) {
        for (id, outcome) in edits::take_outcomes() {
            let Some(flags) = self.edits.remove(&id) else { continue };
            let missed = match outcome {
                Outcome::Applied { missed: 0 } => continue,
                Outcome::Applied { missed } => {
                    host_sys::log::info(&format!(
                        "progress: edit {id} made, {missed} of its changes not taken by the game"
                    ));
                    missed
                }
                Outcome::Refused(why) => {
                    self.refused = Some(why);
                    0
                }
            };
            self.missed = self.missed.saturating_add(missed);
            // (its flags as the game has them: one of them may be what was not made)
            for f in flags {
                if self.pending.get(&f).is_some_and(|p| p.2 == id) {
                    self.pending.remove(&f);
                }
            }
        }
    }

    /// The edits waiting and the last refusal, as the holders are told them.
    fn edits_told(&self) -> EditsTold {
        (edits::waiting(), self.refused.clone(), self.missed)
    }

    /// Each listed flag's value as read (an Enum's: its value's hash), the changes not taken yet over it. The Bool64
    /// list is read once for all of them.
    fn values(&mut self, cat: &Catalog, playing: bool) -> Vec<Option<i64>> {
        let data = self.data();
        self.absorb();
        let (Some(mgr), true) = (data, playing) else {
            self.pending.clear();
            return vec![None; cat.flags.len()];
        };
        let table = if cat.flags.iter().any(|f| f.kind == Kind::Bool64) { mgr.bool64_all() } else { None };
        let now = host_sys::time::now_ns();
        let mut out = Vec::with_capacity(cat.flags.len());
        for (i, f) in cat.flags.iter().enumerate() {
            #[allow(clippy::cast_possible_truncation, reason = "a hash's 32 bits: the catalog's keys of those kinds")]
            let h = f.key as u32;
            let read = match f.kind {
                Kind::Bool => mgr.bool(h).map(i64::from),
                Kind::Int => mgr.number(FlagKind::Int, h),
                Kind::Enum => mgr.number(FlagKind::Enum, h),
                Kind::Bool64 => table.as_ref().and_then(|t| {
                    let twin = f.twin.and_then(|k| t.get(&k)).copied().unwrap_or(false);
                    t.get(&f.key).map(|&v| i64::from(v || twin))
                }),
            };
            let v = match self.pending.get(&i) {
                // (its edit still waiting: what was asked last, whatever the game has now. An earlier edit of this flag may
                // be between the two, and a pick compared with the game's value would be taken for made)
                Some(&(v, _, id)) if self.edits.contains_key(&id) => Some(v),
                Some(&(v, at, _)) if read != Some(v) && now - at < PENDING_NS => Some(v),
                Some(_) => {
                    self.pending.remove(&i);
                    read
                }
                None => read,
            };
            out.push(v);
        }
        out
    }

    /// An edit asked: `flags` to their values (an Enum's: its value's hash) and `gifts` given (or taken back), made
    /// together at Link's next update ([`game_core::edits`]), unless one of the edits `after` is not (with gifts: one of
    /// those waiting on a switch they were planned on); the flags shown as asked until then. Whether it was asked.
    fn ask(&mut self, cat: &Catalog, flags: &[(usize, i64)], gifts: &[Gives], mut after: Vec<u64>) -> bool {
        let Some(data) = self.data() else { return false };
        let mut writes = Vec::with_capacity(flags.len());
        // (each flag's writes, by its index: a Gold Skulltula has two)
        let mut of: HashMap<usize, Vec<Target>> = HashMap::new();
        for &(i, raw) in flags {
            let Some(w) = write_of(cat, i, raw) else { return false };
            let first = writes.len();
            writes.push(w);
            if let (Kind::Bool64, Some(key)) = (cat.flags[i].kind, cat.flags[i].twin) {
                writes.push(Write::Bool64 { key, on: raw != 0 });
            }
            of.insert(i, writes[first..].iter().map(Write::target).collect());
        }
        let switches = |i: &Option<usize>| i.and_then(|i| of.get(&i)).cloned().unwrap_or_default();
        // (the switches as this change leaves them: how many of an upgrade's prizes are ticked)
        let now = if gifts.is_empty() { Vec::new() } else { self.values(cat, true) };
        // (the switches its gifts were planned on, as the edits waiting leave them: what another switch still gives, how
        // many of an upgrade's prizes are ticked)
        let read = RefCell::new(BTreeSet::new());
        let left = |i: usize| match flags.iter().rfind(|&&(f, _)| f == i) {
            Some(&(_, raw)) => Some(raw),
            None => {
                read.borrow_mut().insert(i);
                now.get(i).copied().flatten()
            }
        };
        // (each with what goes with it, for the same switch)
        let made = gifts.iter().filter(|(g, give, _)| *give || !debug_progress::plan::stays(cat, g, &left));
        let given = made.flat_map(|(g, give, i)| {
            let own = std::iter::once(edit_gift(cat, g, *give, &left));
            let of = switches(i);
            own.chain(beside(cat, g, *give, &left)).map(move |gift| Given { gift, of: of.clone() })
        });
        let given = given.collect();
        // (an edit waiting on one of those not made, this one is not made either: the last of each flag's, which goes
        // with the flag's earlier ones)
        for i in read.take() {
            let waits = self.pending.get(&i).map(|p| p.2).filter(|id| self.edits.contains_key(id));
            if let Some(id) = waits.filter(|id| !after.contains(id)) {
                after.push(id);
            }
        }
        let Some(id) = edits::queue(data, writes, given, after) else { return false };
        let at = host_sys::time::now_ns();
        for &(i, raw) in flags {
            self.pending.insert(i, (raw, at, id));
        }
        self.edits.insert(id, flags.iter().map(|&(i, _)| i).collect());
        (self.refused, self.missed) = (None, 0);
        true
    }

    /// Flag `i` asked to `raw`; with `gifts`, a switch that turns gives what it stands for as it is set and takes it
    /// back as it is cleared, with the switch in one edit: as a whole part's plan does. Whether it was asked (or is so
    /// already), and how many gifts with it.
    fn ask_row(&mut self, cat: &Catalog, i: usize, raw: i64, gifts: bool) -> (bool, usize) {
        let now = self.values(cat, true).get(i).copied().flatten();
        if now == Some(raw) {
            return (true, 0);
        }
        let turns = gifts && now.is_none_or(|n| (n != 0) != (raw != 0));
        let given: Vec<Gives> = if turns {
            debug_progress::plan::gifts_of(cat, i).into_iter().map(|g| (g, raw != 0, Some(i))).collect()
        } else {
            Vec::new()
        };
        // (the flag's value is an edit's that still waits: this one goes with it)
        let after = self.pending.get(&i).map(|p| p.2).filter(|id| self.edits.contains_key(id));
        (self.ask(cat, &[(i, raw)], &given, after.into_iter().collect()), given.len())
    }

    /// Group `g` asked done or not done, with what its changes give and take back when `gifts`. How many changes that
    /// is, and whether they were asked.
    fn ask_part(&mut self, cat: &Catalog, g: usize, done: bool, gifts: bool) -> (usize, bool) {
        let now = self.values(cat, true);
        let get = |i: usize| now.get(i).copied().flatten();
        let mut flags = Vec::new();
        let mut given = Vec::new();
        for c in debug_progress::plan::plan(cat, g, done, &get) {
            match c {
                Change::Flag { flag, value } => flags.push((flag, value)),
                Change::Gift { gift, give, of } if gifts => given.push((gift, give, of)),
                Change::Gift { .. } => {}
            }
        }
        let n = flags.len() + given.len();
        // (planned on the part's every flag and its state: on every edit that waits)
        let after = self.edits.keys().copied().collect();
        (n, n > 0 && self.ask(cat, &flags, &given, after))
    }
}

/// Flag `i`'s write to `raw` (an Enum's: its value's hash), `None` when it is no value of its kind.
fn write_of(cat: &Catalog, i: usize, raw: i64) -> Option<Write> {
    let f = cat.flags.get(i)?;
    #[allow(clippy::cast_possible_truncation, reason = "a hash's 32 bits: the catalog's keys of those kinds")]
    let hash = f.key as u32;
    Some(match f.kind {
        Kind::Bool => Write::Bool { hash, on: raw != 0 },
        Kind::Enum => Write::Enum { hash, value: u32::try_from(raw).ok()? },
        Kind::Int => Write::IntTo { hash, value: i32::try_from(raw).ok()? },
        Kind::Bool64 => Write::Bool64 { key: f.key, on: raw != 0 },
    })
}

/// What goes with gift `g` given (else taken back) beside what it names, as an edit makes it, by the switches' `values`.
fn beside(cat: &Catalog, g: &Gift, give: bool, values: &dyn debug_progress::plan::Values) -> Option<edits::Gift> {
    use debug_progress::plan::Beside;
    Some(match debug_progress::plan::beside(cat, g, give, values)? {
        Beside::Needs(item) => edits::Gift::Have { item: item.to_owned(), have: true },
        Beside::Last { sizes, with } => {
            edits::Gift::Last { sizes: sizes.iter().map(|&s| s.to_owned()).collect(), with: with.map(str::to_owned) }
        }
    })
}

/// Gift `g` given (else taken back), as an edit makes it: a bottle counted (one more, or one taken back), an amount or
/// an upgrade's step signed, an item with the upgrade that comes with it at the size the switches (`values`) say.
fn edit_gift(cat: &Catalog, g: &Gift, give: bool, values: &dyn debug_progress::plan::Values) -> edits::Gift {
    let sign = if give { 1 } else { -1 };
    match g {
        Gift::Have { item } if item == debug_progress::plan::BOTTLE => {
            edits::Gift::Count { item: item.clone(), delta: sign }
        }
        Gift::Have { item } => match debug_progress::plan::line_of(cat, item, values) {
            Some((sizes, size)) => edits::Gift::Line {
                item: item.clone(),
                sizes: sizes.iter().map(|&s| s.to_owned()).collect(),
                size: if give { size } else { 0 },
            },
            None => edits::Gift::Have { item: item.clone(), have: give },
        },
        Gift::Count { item, n } => edits::Gift::Count { item: item.clone(), delta: sign * n },
        Gift::Upgrade { items } => edits::Gift::Upgrade { sizes: items.clone(), steps: sign },
        Gift::HeartPiece => edits::Gift::HeartPieces(sign),
        Gift::Dungeon { item } => edits::Gift::Dungeon { item: item.clone(), delta: sign },
    }
}

impl Services {
    /// A save is played: a change can be made.
    fn progress_playing(&self) -> bool {
        matches!(self.game_mode(), GameMode::Play | GameMode::Paused)
    }

    /// Mod `id` stopped: it shows no page (a script started again counts its own anew).
    pub(super) fn progress_host_gone(&mut self, id: &ModId) {
        self.progress_host.get_mut().watching.remove(id);
    }

    /// The acquire phase's look (frame.rs): while a holder of `progress.host` runs, one of its pages watches
    /// (`watch`) and the Insert menu is open, every [`STEP_FRAMES`] frames with the Debug tools on (and once as they
    /// are turned off, to tell it): the catalog started (its first look), the state, the values and the edits read,
    /// and `changed` fired when any moved since the holders were last told or read them. Nothing otherwise.
    ///
    /// Before that, whatever is open: Link's heart gauge told when an edit changed his hearts, and the edits waiting
    /// dropped as a map or a save loads ([`ProgressHostService::leave_save`]).
    pub(crate) fn progress_host_step(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost) {
        if edits::take_hearts() {
            super::writes::hud_hearts_refresh();
        }
        if (edits::waiting() > 0 || edits::tidying() || !self.progress_host.get_mut().pending.is_empty())
            && matches!(self.game_mode(), GameMode::Loading | GameMode::Title)
        {
            self.progress_host.get_mut().leave_save();
        }
        if !host_sys::settings_link::menu_open() {
            return;
        }
        let tools = game_core::debug::tools_on();
        {
            let st = self.progress_host.get_mut();
            // (the tools off: looked at only until the holders were told so)
            if st.watching.is_empty() || (!tools && st.told.as_ref().is_some_and(|(t, _, _)| !t.tools)) {
                return;
            }
            st.frames += 1;
            if st.frames < STEP_FRAMES && st.told.is_some() {
                return;
            }
            st.frames = 0;
        }
        if !self.held_by_any_p(Permission::ProgressHost) {
            self.progress_host.get_mut().watching.clear();
            return;
        }
        let play = self.progress_playing();
        // (the catalog started only while the tools are on: a player who never turns them on never pays for it)
        let found = lookup(tools);
        let told = told_of(&found, play);
        let st = self.progress_host.get_mut();
        let values = match &found {
            Lookup::Ready(r) => st.values(&r.catalog, play),
            _ => Vec::new(),
        };
        let edits_told = st.edits_told();
        if st.told.as_ref().is_some_and(|(t, v, e)| *t == told && *v == values && *e == edits_told) {
            return;
        }
        st.told = Some((told.clone(), values, edits_told));
        if let Some(n) = super::event_number("progressHost.changed") {
            scripts.fire(main, self, n, &ProgressHostChanged { ready: told.ready, play }.to_value(), None);
        }
    }

    /// The catalog, or an `ArgumentError` naming `op` while there is none.
    fn progress_ready(op: &str) -> ApiResult<Arc<Ready>> {
        match lookup(true) {
            Lookup::Ready(r) => Ok(r),
            _ => Err(ApiError::argument(format!("progressHost.{op}: the catalog is not ready (state().ready)"))),
        }
    }
}

/// What `state()` says of a lookup.
fn told_of(found: &Lookup, play: bool) -> Told {
    let (ready, reading, failed) = match found {
        Lookup::Ready(_) => (true, false, false),
        Lookup::Reading => (false, true, false),
        Lookup::Failed(w) => (false, false, !w.is_empty()),
    };
    Told { ready, reading, failed, play, tools: game_core::debug::tools_on() }
}

impl ProgressHostApi for Services {
    fn state(&self, _cx: &mut CallCx<'_>) -> ApiResult<Json> {
        let found = lookup(false);
        let t = told_of(&found, self.progress_playing());
        let why = match &found {
            Lookup::Failed(w) if !w.is_empty() => Some(w.to_string()),
            _ => None,
        };
        Json::from_value(&json!({
            "ready": t.ready,
            "reading": t.reading,
            "why": why,
            "play": t.play,
            "tools": t.tools,
        }))
    }

    fn catalog(&self, _cx: &mut CallCx<'_>) -> ApiResult<Json> {
        Ok(match lookup(true) {
            Lookup::Ready(r) => r.json.clone(),
            _ => Json::null(),
        })
    }

    fn values(&self, _cx: &mut CallCx<'_>) -> ApiResult<Json> {
        let Lookup::Ready(r) = lookup(true) else { return Ok(Json::null()) };
        let cat = &r.catalog;
        let play = self.progress_playing();
        let (raw, (waiting, refused, missed)) = {
            let mut st = self.progress_host.borrow_mut();
            let raw = st.values(cat, play);
            let e = st.edits_told();
            // (what the holder read is what the step compares with: a change it made is not told back to it)
            st.told = Some((told_of(&Lookup::Ready(Arc::clone(&r)), play), raw.clone(), e.clone()));
            (raw, e)
        };
        let get = |i: usize| raw.get(i).copied().flatten();
        let flags: Vec<J> = cat
            .flags
            .iter()
            .enumerate()
            .map(|(i, f)| match (get(i), f.chapter) {
                (None, _) => J::Null,
                (Some(v), Some(c)) => cat.step_of(c, v).map_or(J::Null, |s| json!(s)),
                (Some(v), None) => json!(v),
            })
            .collect();
        let groups: Vec<i64> = (0..cat.groups.len())
            .map(|g| debug_progress::plan::state(cat, g, &get).map_or(-1, |s| i64::from(s.number())))
            .collect();
        Json::tree(
            json!({ "flags": flags, "groups": groups, "waiting": waiting, "refused": refused, "missed": missed }),
        )
    }

    fn uses(&self, _cx: &mut CallCx<'_>, flags: &Json) -> ApiResult<Json> {
        let r = Self::progress_ready("uses")?;
        let cat = &r.catalog;
        let list = match flags.to_value()? {
            J::Array(a) if a.len() <= USES_MAX => a,
            J::Array(a) => {
                return Err(ApiError::argument(format!("progressHost.uses: {} flags, at most {USES_MAX}", a.len())));
            }
            _ => return Err(ApiError::argument("progressHost.uses: a list of flags")),
        };
        let out = list
            .iter()
            .map(|v| {
                let f = v.as_u64().and_then(|i| cat.flags.get(usize::try_from(i).ok()?)).ok_or_else(|| {
                    ApiError::argument(format!(
                        "progressHost.uses: no flag {v} (the catalog lists {})",
                        cat.flags.len()
                    ))
                })?;
                Ok(json!({ "by": f.by, "also": f.also }))
            })
            .collect::<ApiResult<Vec<J>>>()?;
        Json::tree(J::Array(out))
    }

    fn set(&self, _cx: &mut CallCx<'_>, flag: i64, value: i64, gifts: bool) -> ApiResult<bool> {
        let r = Self::progress_ready("set")?;
        let cat = &r.catalog;
        let i = usize::try_from(flag).ok().filter(|&i| i < cat.flags.len()).ok_or_else(|| {
            ApiError::argument(format!("progressHost.set: no flag {flag} (the catalog lists {})", cat.flags.len()))
        })?;
        let f = &cat.flags[i];
        let raw = match (f.kind, f.chapter) {
            (_, Some(c)) => {
                let steps = &cat.chapters[c].steps;
                let s = usize::try_from(value).ok().and_then(|s| steps.get(s)).ok_or_else(|| {
                    ApiError::argument(format!(
                        "progressHost.set: chapter {c} has no step {value} ({} steps)",
                        steps.len()
                    ))
                })?;
                i64::from(s.hash)
            }
            (Kind::Bool | Kind::Bool64, None) if (0..=1).contains(&value) => value,
            (Kind::Int, None) if i32::try_from(value).is_ok() => value,
            _ => {
                return Err(ApiError::argument(format!(
                    "progressHost.set: {value} is no value of flag {flag} (a switch's 0 or 1, a count of 32 bits)"
                )));
            }
        };
        if !self.progress_playing() || !game_core::debug::tools_on() {
            return Ok(false);
        }
        let (asked, gifts) = self.progress_host.borrow_mut().ask_row(cat, i, raw, gifts);
        host_sys::log::info(&format!(
            "progress: {} to {value}{}: {}",
            if f.name.is_empty() { "a placement" } else { &f.name },
            if gifts == 0 { String::new() } else { format!(" with {gifts} gifts") },
            if asked { "asked" } else { "not asked (too many waiting)" },
        ));
        Ok(asked)
    }

    fn group(&self, _cx: &mut CallCx<'_>, group: i64, done: bool, gifts: bool) -> ApiResult<i64> {
        let r = Self::progress_ready("group")?;
        let cat = &r.catalog;
        let g = usize::try_from(group).ok().filter(|&g| g < cat.groups.len()).ok_or_else(|| {
            ApiError::argument(format!("progressHost.group: no group {group} (the catalog lists {})", cat.groups.len()))
        })?;
        if !self.progress_playing() {
            return Ok(-1);
        }
        if !game_core::debug::tools_on() {
            return Ok(0);
        }
        let (n, asked) = self.progress_host.borrow_mut().ask_part(cat, g, done, gifts);
        host_sys::log::info(&format!(
            "progress: {} {}: {n} changes {}",
            cat.groups[g].key,
            if done { "done" } else { "not done" },
            if asked || n == 0 { "asked" } else { "not asked (too many waiting)" },
        ));
        Ok(if asked { i64::try_from(n).unwrap_or(i64::MAX) } else { 0 })
    }

    fn watch(&self, cx: &mut CallCx<'_>, shown: bool) -> ApiResult<()> {
        let mut st = self.progress_host.borrow_mut();
        let n = st.watching.get(cx.mod_id).copied().unwrap_or(0);
        let n = if shown { n.saturating_add(1) } else { n.saturating_sub(1) };
        if n == 0 {
            st.watching.remove(cx.mod_id);
        } else {
            st.watching.insert(cx.mod_id.clone(), n);
        }
        if shown {
            // (told at the step's next look, not a quarter of a second later)
            st.told = None;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use debug_progress::{Chest, Flag};

    fn catalog() -> Catalog {
        Catalog {
            version: debug_progress::catalog::VERSION,
            flags: vec![
                Flag {
                    key: 0xdead_beef,
                    kind: Kind::Bool,
                    name: "IsTreasureBoxOpen.7".into(),
                    home: Some(0),
                    by: "ActorLogicTreasureBox".into(),
                    also: vec![1],
                    ..Flag::default()
                },
                Flag { key: 0x1234_5678_9abc_def0, kind: Kind::Bool64, ..Flag::default() },
            ],
            places: vec!["A_Level_Room_1".into(), "Dm_A_0010".into()],
            chests: vec![Chest {
                flag: 0,
                item: "Item_Range_Bow".into(),
                area: "A".into(),
                map: String::new(),
                at: String::new(),
                key: Some("Weapon_Range_Bow".into()),
                matters: true,
                gives: vec![Gift::Have { item: "Weapon_Range_Bow".into() }],
            }],
            ..Catalog::default()
        }
    }

    #[test]
    fn the_script_gets_no_keys_past_its_numbers() {
        let j = script_json(&catalog()).expect("written");
        let t = j.as_tree().expect("a tree");
        assert_eq!(t["flags"], json!({ "name": ["IsTreasureBoxOpen.7", ""], "kind": "bB", "home": [0, -1] }), "{t}");
        assert!(t["chests"][0].get("key").is_none());
        assert_eq!(t["chests"][0]["item"], "Item_Range_Bow");
        assert_eq!(t["chests"][0]["gives"], true, "whether it gives, not what");
        for gone in ["version", "language", "depends", "stones"] {
            assert!(t.get(gone).is_none(), "{gone}");
        }
        assert_eq!(t["prizes"], json!([]), "none: an empty list");
    }

    #[test]
    fn a_prize_is_given_to_the_script_as_the_items_it_gives() {
        let mut cat = catalog();
        cat.prizes = vec![
            debug_progress::Prize { flag: 0, gives: vec![Gift::Have { item: "Item_Scale_Silver".into() }] },
            debug_progress::Prize { flag: 1, gives: vec![Gift::Upgrade { items: vec!["Q_1".into(), "Q_2".into()] }] },
        ];
        let j = script_json(&cat).expect("written");
        let t = j.as_tree().expect("a tree");
        assert_eq!(
            t["prizes"],
            json!([{ "flag": 0, "items": ["Item_Scale_Silver"] }, { "flag": 1, "items": ["Q_1", "Q_2"], "upgrade": true }])
        );
        assert_eq!(debug_progress::plan::gifts_of(&cat, 1), cat.prizes[1].gives, "ticked, its row gives its prize");
    }

    #[test]
    fn a_gift_is_made_as_an_edit_signed_a_bottle_counted() {
        let (none, unread) = (Catalog::default(), |_: usize| None);
        let bottle = Gift::Have { item: debug_progress::plan::BOTTLE.into() };
        assert_eq!(
            edit_gift(&none, &bottle, false, &unread),
            edits::Gift::Count { item: debug_progress::plan::BOTTLE.into(), delta: -1 },
            "a bottle taken back is one bottle, not every one"
        );
        let key = Gift::Dungeon { item: "Item_Dungeon_SmallKey_ForestTemple".into() };
        assert_eq!(
            edit_gift(&none, &key, true, &unread),
            edits::Gift::Dungeon { item: "Item_Dungeon_SmallKey_ForestTemple".into(), delta: 1 },
            "a small key through the game's own (the count ever got too)"
        );
        let ammo = Gift::Count { item: "Item_Arrow_Normal".into(), n: 10 };
        assert_eq!(
            edit_gift(&none, &ammo, false, &unread),
            edits::Gift::Count { item: "Item_Arrow_Normal".into(), delta: -10 }
        );
    }

    #[test]
    fn a_chest_that_gives_nothing_says_so_by_leaving_gives_out() {
        let mut cat = catalog();
        cat.chests[0].gives.clear();
        let j = script_json(&cat).expect("written");
        assert!(j.as_tree().expect("a tree")["chests"][0].get("gives").is_none());
    }

    #[test]
    fn a_cached_catalog_is_read_back_only_for_its_own_files() {
        let dir = std::env::temp_dir().join(format!("progress-cache-{}", std::process::id()));
        let file = dir.join("debug-progress").join("catalog-USen.json");
        let key = "progress catalog 1 GameData/GameDataList.Product.100.byml.zs 10 Mals/USen.Product.100.sarc.zs 20";
        write_cache(&file, key, &catalog());
        assert_eq!(read_cache(&file, key), Some(catalog()));
        assert_eq!(read_cache(&file, &key.replace(" 20", " 21")), None, "another archive: made again");
        let left: Vec<_> =
            std::fs::read_dir(file.parent().unwrap()).unwrap().flatten().map(|e| e.file_name()).collect();
        assert_eq!(left, [std::ffi::OsString::from("catalog-USen.json")], "no part left");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn files_read_on_threads_come_in_order_and_a_slow_one_holds_few_ahead() {
        let rels: Vec<String> = (0..300).map(|i| format!("f{i}")).collect();
        let (started, given, most) = (AtomicUsize::new(0), AtomicUsize::new(0), AtomicUsize::new(0));
        let read = |r: &str| {
            let i: usize = r[1..].parse().unwrap();
            let ahead = started.fetch_add(1, Ordering::SeqCst) - given.load(Ordering::SeqCst);
            most.fetch_max(ahead, Ordering::SeqCst);
            if i == 0 {
                std::thread::sleep(std::time::Duration::from_millis(100));
            }
            // (one not read: skipped, its turn passed)
            (i != 7).then(|| i.to_le_bytes().to_vec())
        };
        let mut order = Vec::new();
        read_in_order(&rels, &read, true, &mut |i, b| {
            assert_eq!(b, i.to_le_bytes());
            order.push(i);
            given.fetch_add(1, Ordering::SeqCst);
        });
        let want: Vec<usize> = (0..300).filter(|&i| i != 7).collect();
        assert_eq!(order, want);
        let most = most.load(Ordering::SeqCst);
        assert!(most <= AHEAD + READERS, "{most} read ahead of the first, slow one");
    }

    #[test]
    fn what_a_file_holds_is_in_the_key_not_only_its_size() {
        use host_sys::fake::put_romfs;
        host_sys::fake::reset();
        put_romfs("Banc/Forest/Forest_Dynamic.bcett.byml.zs", b"map");
        put_romfs("Event/EventFlow/Dm.bfevfl.zs", b"flow");
        let key = || source_key(None);
        let first = key();
        assert!(
            first.starts_with(&format!("progress catalog {} 2 files ", debug_progress::catalog::VERSION)),
            "{first}"
        );
        assert_eq!(key(), first, "the same files: the same key");
        put_romfs("Banc/Forest/Forest_Dynamic.bcett.byml.zs", b"mod");
        let map = key();
        assert_ne!(map, first, "a mod's map of the same size");
        put_romfs("Event/EventFlow/Sub/Dm2.bfevfl.zs", b"flow");
        let flow = key();
        assert_ne!(flow, map, "a flow added, a folder down");
        put_romfs("Other/Unread.bin", b"x");
        assert_eq!(key(), flow, "a file the extract does not read: no change");
        put_romfs("Mals/USen.Product.100.sarc.zs", b"words");
        assert_ne!(source_key(Some("Mals/USen.Product.100.sarc.zs")), flow, "the words' archive");
    }

    #[test]
    fn a_look_without_an_ask_reads_nothing_and_starts_nothing() {
        host_sys::fake::reset();
        FAKE_KEPT.with(|k| *k.borrow_mut() = None);
        assert!(matches!(lookup(false), Lookup::Failed(w) if w.is_empty()), "nobody asked yet: no words");
        assert!(matches!(lookup(true), Lookup::Failed(w) if w.contains("GameDataList")), "no such file here: said");
        assert!(matches!(lookup(false), Lookup::Failed(w) if !w.is_empty()), "and kept");
    }

    /// Held by each test that plays a save: the edits waiting and their outcomes are the process's, and [`save`] drops
    /// them, so two such tests side by side would see each other's.
    static QUEUE: Mutex<()> = Mutex::new(());

    /// A save whose Bool64 list is `entries`, sorted by key (no other flag, no loading flag).
    fn save(entries: &[(u64, bool)]) -> GameData {
        use game_core::layout::flags as layout;
        use host_sys::fake;
        const MGR: u64 = 0x8000_0000;
        const LIST: u64 = 0x8002_0000;
        const HOLDER: u64 = 0x8001_0000;
        fake::reset();
        edits::drop_all("a test's end");
        edits::take_outcomes();
        for at in [MGR, HOLDER, LIST] {
            fake::map(at, 0x2000);
        }
        fake::write_u64(HOLDER, HOLDER + 0x100);
        fake::write_u64(HOLDER + 0x100, MGR);
        game_core::locations::fake::set(game_core::locations::Location::flags_manager, HOLDER);
        fake::write_u32(MGR + layout::BOOL64_AT, entries.len() as u32);
        fake::write_u64(MGR + layout::BOOL64_AT + 8, LIST);
        for (i, &(key, on)) in entries.iter().enumerate() {
            let at = LIST + i as u64 * layout::BOOL64_STRIDE;
            fake::write_u64(at, key);
            fake::write(at + layout::BOOL64_VALUE, &[u8::from(on)]);
        }
        GameData::current().expect("a save")
    }

    /// A part of flag 0, with `rewards`.
    fn part(rewards: &[&str]) -> debug_progress::Group {
        debug_progress::Group {
            key: "part".into(),
            label: "Part".into(),
            name: String::new(),
            side: false,
            steps: vec![],
            flags: vec![0],
            chests: vec![],
            opens: vec![],
            rewards: rewards.iter().map(|&r| r.into()).collect(),
            shown: vec![],
        }
    }

    /// A catalog of one Gold Skulltula at 0x100, its other entry at 0x102.
    fn skulltula() -> Catalog {
        Catalog {
            flags: vec![Flag { key: 0x100, kind: Kind::Bool64, twin: Some(0x102), ..Flag::default() }],
            ..Catalog::default()
        }
    }

    #[test]
    fn a_gold_skulltula_is_taken_with_either_of_its_two_entries() {
        let _one = QUEUE.lock().unwrap_or_else(PoisonError::into_inner);
        let cat = skulltula();
        for (a, b, taken) in [(false, false, 0), (true, false, 1), (false, true, 1), (true, true, 1)] {
            save(&[(0x100, a), (0x102, b)]);
            assert_eq!(ProgressHostService::default().values(&cat, true), [Some(taken)], "{a} {b}");
        }
        save(&[(0x50, true)]);
        assert_eq!(ProgressHostService::default().values(&cat, true), [None], "not in this save");
    }

    #[test]
    fn the_last_pick_of_a_flag_holds_while_its_edit_waits() {
        let _one = QUEUE.lock().unwrap_or_else(PoisonError::into_inner);
        // (ticked, unticked before the first edit is made: the game has the second's value all along, and a third pick
        // must not be taken for made)
        let cat = skulltula();
        save(&[(0x100, false), (0x102, false)]);
        let mut svc = ProgressHostService::default();
        assert!(svc.ask(&cat, &[(0, 1)], &[], vec![]));
        assert_eq!(svc.values(&cat, true), [Some(1)]);
        assert!(svc.ask(&cat, &[(0, 0)], &[], vec![]));
        assert_eq!(svc.values(&cat, true), [Some(0)]);
        // (the first edit made: the game says taken, the second still waits)
        let first = *svc.edits.keys().min().unwrap();
        svc.edits.remove(&first);
        host_sys::fake::write(0x8002_0000 + game_core::layout::flags::BOOL64_VALUE, &[1]);
        assert_eq!(svc.values(&cat, true), [Some(0)], "what was asked last, not what the game has for now");
        assert!(svc.ask(&cat, &[(0, 1)], &[], vec![]), "so ticking it again asks a third");
        assert_eq!(svc.edits.len(), 2);
        assert_eq!(svc.values(&cat, true), [Some(1)]);
        edits::drop_all("a test's end");
    }

    #[test]
    fn a_change_picked_back_before_it_is_refused_is_not_made_either() {
        let _one = QUEUE.lock().unwrap_or_else(PoisonError::into_inner);
        let mut cat = skulltula();
        cat.prizes = vec![debug_progress::Prize { flag: 0, gives: vec![Gift::HeartPiece] }];
        cat.groups = vec![part(&[])];
        // (no inventory here, so the first is refused. The one that picks it back has no gift, so alone it would be made)
        for whole in [false, true] {
            save(&[(0x100, false), (0x102, false)]);
            let mut svc = ProgressHostService::default();
            assert_eq!(svc.ask_row(&cat, 0, 1, true), (true, 1));
            assert!(if whole { svc.ask_part(&cat, 0, false, false).1 } else { svc.ask_row(&cat, 0, 0, false).0 });
            assert_eq!(svc.values(&cat, true), [Some(0)]);
            edits::make_next();
            svc.values(&cat, true);
            let first = svc.edits_told().1.expect("refused");
            edits::make_next();
            assert_eq!(svc.values(&cat, true), [Some(0)], "as the save has it");
            let second = svc.edits_told().1.expect("refused with it");
            assert_eq!(second, format!("a change it follows was not made: {first}"), "a whole part: {whole}");
            // (the next one asked follows neither)
            assert!(svc.ask_row(&cat, 0, 1, false).0);
            edits::make_next();
            assert_eq!((svc.values(&cat, true), svc.edits_told()), (vec![Some(1)], (0, None, 0)));
        }
    }

    #[test]
    fn a_gift_planned_on_an_edit_that_is_refused_is_not_made_either() {
        let _one = QUEUE.lock().unwrap_or_else(PoisonError::into_inner);
        let mut cat = catalog();
        // (two chests of one shield: the first open, the second not)
        for (f, key) in cat.flags.iter_mut().zip([0x100, 0x102]) {
            *f = Flag { key, kind: Kind::Bool64, ..Flag::default() };
        }
        cat.chests[0].gives = vec![Gift::Have { item: "Weapon_Shield_Deku".into() }];
        cat.chests.push(Chest { flag: 1, ..cat.chests[0].clone() });
        save(&[(0x100, true), (0x102, false)]);
        let mut svc = ProgressHostService::default();
        // (the second opened, with its shield: refused, as no inventory is here. Then the first closed: its shield stays
        // with the second open as asked, so it takes none, and alone it would be made)
        assert_eq!(svc.ask_row(&cat, 1, 1, true), (true, 1));
        assert!(svc.ask_row(&cat, 0, 0, true).0);
        assert_eq!(edits::queued()[1].1.len(), 0, "the shield stays with the second chest");
        edits::make_next();
        svc.values(&cat, true);
        let first = svc.edits_told().1.expect("refused");
        edits::make_next();
        assert_eq!(svc.values(&cat, true), [Some(1), Some(0)], "as the save has it");
        let second = svc.edits_told().1.expect("refused with it");
        assert_eq!(second, format!("a change it follows was not made: {first}"));
        edits::drop_all("a test's end");
    }

    #[test]
    fn a_gift_waits_only_on_the_edits_of_the_switches_it_was_planned_on() {
        let _one = QUEUE.lock().unwrap_or_else(PoisonError::into_inner);
        let mut cat = catalog();
        cat.flags.push(Flag::default());
        // (two chests of one shield, both open, and between them a chest of a bow, shut: listed before the second
        // shield's, its switch is looked at first)
        for (f, key) in cat.flags.iter_mut().zip([0x100, 0x102, 0x104]) {
            *f = Flag { key, kind: Kind::Bool64, ..Flag::default() };
        }
        cat.chests[0].gives = vec![Gift::Have { item: "Weapon_Shield_Deku".into() }];
        cat.chests.push(Chest {
            flag: 2,
            gives: vec![Gift::Have { item: "Weapon_Range_Bow".into() }],
            ..cat.chests[0].clone()
        });
        cat.chests.push(Chest { flag: 1, ..cat.chests[0].clone() });
        save(&[(0x100, true), (0x102, true), (0x104, false)]);
        let mut svc = ProgressHostService::default();
        // (the bow's opened: refused, as no inventory is here. Then the first shield's closed: its shield stays with the
        // second, planned on no switch the bow's edit changes, so it is made all the same)
        assert_eq!(svc.ask_row(&cat, 2, 1, true), (true, 1));
        assert!(svc.ask_row(&cat, 0, 0, true).0);
        assert_eq!(edits::queued()[1].1.len(), 0, "the shield stays with the second chest");
        edits::make_next();
        svc.values(&cat, true);
        let bow = svc.edits_told().1.expect("the bow's refused");
        edits::make_next();
        assert_eq!(svc.values(&cat, true), [Some(0), Some(1), Some(0)]);
        assert_eq!(svc.edits_told().1, Some(bow), "the shield's made: the reason still the bow's");
        edits::drop_all("a test's end");
    }

    #[test]
    fn a_load_drops_the_edits_waiting_and_says_why() {
        let _one = QUEUE.lock().unwrap_or_else(PoisonError::into_inner);
        let cat = skulltula();
        save(&[(0x100, false), (0x102, false)]);
        let mut svc = ProgressHostService::default();
        svc.values(&cat, true);
        assert!(svc.ask(&cat, &[(0, 1)], &[], vec![]));
        svc.leave_save();
        assert_eq!(edits::waiting(), 0);
        // (another save's data by then: its own values, and the reason still told)
        svc.data = None;
        assert_eq!(svc.values(&cat, true), [Some(0)]);
        assert_eq!(svc.edits_told(), (0, Some(edits::LOADED.to_owned()), 0));
        assert!(svc.edits.is_empty());
        assert!(svc.ask(&cat, &[(0, 1)], &[], vec![]));
        assert_eq!(svc.edits_told().1, None, "until the next is asked");
        edits::drop_all("a test's end");
    }

    #[test]
    fn a_rows_change_writes_both_of_a_skulltulas_entries_and_gives_its_token_unless_told_not_to() {
        let _one = QUEUE.lock().unwrap_or_else(PoisonError::into_inner);
        let mut cat = skulltula();
        cat.areas = vec![debug_progress::Area {
            folder: "A".into(),
            name: "A".into(),
            chests: vec![],
            placed: vec![debug_progress::Placed {
                flag: 0,
                kind: debug_progress::Collectible::Skulltula,
                map: "A".into(),
                at: String::new(),
            }],
        }];
        let both = |on| vec![Write::Bool64 { key: 0x100, on }, Write::Bool64 { key: 0x102, on }];
        // (the token with both entries: neither is written when the game does not take it)
        let of = || both(true).iter().map(Write::target).collect();
        let token =
            |delta| vec![Given { gift: edits::Gift::Count { item: "Item_Token_Gold".into(), delta }, of: of() }];
        for (was, raw, gifts, want) in [
            (false, 1, true, (both(true), token(1))),
            (true, 0, true, (both(false), token(-1))),
            (false, 1, false, (both(true), vec![])),
            (true, 0, false, (both(false), vec![])),
        ] {
            save(&[(0x100, was), (0x102, was)]);
            let mut svc = ProgressHostService::default();
            assert_eq!(svc.ask_row(&cat, 0, raw, gifts), (true, want.1.len()));
            assert_eq!(edits::queued(), [want], "{was} to {raw}, gifts {gifts}");
            assert_eq!(svc.ask_row(&cat, 0, raw, gifts), (true, 0), "as asked already: nothing more");
            assert_eq!(edits::waiting(), 1);
        }
        edits::drop_all("a test's end");
    }

    #[test]
    fn a_bows_chest_gives_and_takes_the_quivers_its_prizes_say() {
        let _one = QUEUE.lock().unwrap_or_else(PoisonError::into_inner);
        // (the chest at 0x100, a quiver's prize at 0x102)
        let (mut cat, quivers) =
            (catalog(), debug_progress::groups::QUIVERS.iter().map(|&s| s.to_owned()).collect::<Vec<_>>());
        for (f, key) in cat.flags.iter_mut().zip([0x100, 0x102]) {
            *f = Flag { key, kind: Kind::Bool64, ..Flag::default() };
        }
        cat.prizes = vec![debug_progress::Prize { flag: 1, gives: vec![Gift::Upgrade { items: quivers.clone() }] }];
        for (chest, prize, raw, size) in [(false, false, 1, 1), (false, true, 1, 2), (true, true, 0, 0)] {
            save(&[(0x100, chest), (0x102, prize)]);
            let mut svc = ProgressHostService::default();
            assert_eq!(svc.ask_row(&cat, 0, raw, true), (true, 1));
            let gift = edits::Gift::Line { item: "Weapon_Range_Bow".into(), sizes: quivers.clone(), size };
            assert_eq!(edits::queued()[0].1[0].gift, gift, "chest {chest}, prize {prize}");
        }
        // (the prize ticked first and still waiting counts too)
        save(&[(0x100, false), (0x102, false)]);
        let mut svc = ProgressHostService::default();
        svc.ask_row(&cat, 1, 1, true);
        svc.ask_row(&cat, 0, 1, true);
        assert!(matches!(edits::queued()[1].1[0].gift, edits::Gift::Line { size: 2, .. }));
        edits::drop_all("a test's end");
    }

    #[test]
    fn a_bundle_of_bombs_brings_the_bracelet_and_its_last_takes_it() {
        use debug_progress::groups::{BOMB_BAGS, NEEDS};
        let _one = QUEUE.lock().unwrap_or_else(PoisonError::into_inner);
        let mut cat = catalog();
        cat.flags[0] = Flag { key: 0x100, kind: Kind::Bool64, ..Flag::default() };
        cat.chests[0].gives = vec![Gift::Count { item: "Item_Bomb".into(), n: 5 }];
        let bracelet = NEEDS[0].item;
        let count = |delta| edits::Gift::Count { item: "Item_Bomb".into(), delta };
        // (the catalogue here has no such chapter: what the story gave is not known, so it is left)
        let last = edits::Gift::Last { sizes: BOMB_BAGS.iter().map(|&s| s.to_owned()).collect(), with: None };
        let have = edits::Gift::Have { item: bracelet.to_owned(), have: true };
        for (was, raw, want) in [(false, 1, [count(5), have]), (true, 0, [count(-5), last])] {
            save(&[(0x100, was)]);
            let mut svc = ProgressHostService::default();
            assert_eq!(svc.ask_row(&cat, 0, raw, true), (true, 1));
            let queued = edits::queued();
            assert_eq!(queued[0].1.iter().map(|g| g.gift.clone()).collect::<Vec<_>>(), want);
            assert!(queued[0].1.iter().all(|g| g.of.len() == 1), "each for the chest's own switch");
        }
        edits::drop_all("a test's end");
    }

    #[test]
    fn what_another_switch_still_gives_is_not_taken() {
        let _one = QUEUE.lock().unwrap_or_else(PoisonError::into_inner);
        let mut cat = catalog();
        // (two chests of one shield)
        for (f, key) in cat.flags.iter_mut().zip([0x100, 0x102]) {
            *f = Flag { key, kind: Kind::Bool64, ..Flag::default() };
        }
        let shield = Gift::Have { item: "Weapon_Shield_Deku".into() };
        cat.chests[0].gives = vec![shield];
        cat.chests.push(Chest { flag: 1, ..cat.chests[0].clone() });
        for (other, gifts) in [(true, 0), (false, 1)] {
            save(&[(0x100, true), (0x102, other)]);
            let mut svc = ProgressHostService::default();
            svc.ask_row(&cat, 0, 0, true);
            assert_eq!(edits::queued()[0].1.len(), gifts, "the other open: {other}");
            edits::drop_all("a test's end");
        }
    }

    /// The names of the bags are written in both crates: each upgrade that comes with an item is one the inventory's
    /// ammunition goes by, in its order, and its item is one the editor gives.
    #[test]
    fn what_comes_with_an_item_is_what_holds_the_inventorys_ammunition() {
        use game_core::travel;
        for (item, sizes) in debug_progress::groups::LINES {
            assert!(travel::INVENTORY_ITEMS.contains(item), "{item}");
            let bags = travel::bags_of(item)
                .or_else(|| travel::AMMO_BAGS.iter().map(|(_, bags)| bags).find(|bags| bags.contains(item)));
            assert_eq!(bags.map(|b| &b[..]), Some(*sizes), "{item}");
        }
        for (ammo, bags) in travel::AMMO_BAGS {
            let of: Vec<_> = debug_progress::groups::HOLDS.iter().filter(|(_, a)| a.contains(ammo)).collect();
            assert!(matches!(of[..], [(sizes, _)] if *sizes == &bags[..]), "{ammo}");
        }
        for n in debug_progress::groups::NEEDS {
            assert!(travel::INVENTORY_ITEMS.contains(&n.item), "{}", n.item);
        }
    }

    #[test]
    fn every_parts_rewards_are_items_the_inventory_editor_gives() {
        for g in debug_progress::groups::GROUPS {
            for r in g.rewards {
                assert!(game_core::travel::INVENTORY_ITEMS.contains(r), "{}: {r}", g.key);
            }
        }
    }

    #[test]
    fn a_parts_change_gives_what_it_stands_for_unless_told_not_to() {
        let _one = QUEUE.lock().unwrap_or_else(PoisonError::into_inner);
        let mut cat = skulltula();
        cat.groups = vec![part(&["Item_Hookshot"])];
        for (gifts, want) in
            [(true, vec![edits::Gift::Have { item: "Item_Hookshot".into(), have: true }.into()]), (false, vec![])]
        {
            save(&[(0x100, false), (0x102, false)]);
            let mut svc = ProgressHostService::default();
            assert_eq!(svc.ask_part(&cat, 0, true, gifts), (1 + want.len(), true));
            let q = edits::queued();
            assert_eq!(q.len(), 1, "one edit");
            assert_eq!((q[0].0.len(), &q[0].1), (2, &want), "gifts {gifts}");
        }
        edits::drop_all("a test's end");
    }
}
