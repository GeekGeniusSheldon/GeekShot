//! `longshot/content` (content.c, content_read.c): the content stage's declarations, the names they gave, and
//! `content.read`, the game's data as the mods left it.
//!
//! **The stage.** A mod's content module runs once while the game starts, before the game opens its first file: the
//! loader drives it at `game_init` (`crate::loader::Loader::content_stage`, on services of the stage's own):
//! [`Services::content_begin`], the module run in the content context, [`Services::content_end`] (or
//! [`Services::content_abort`] when it fails). Its calls declare what the mod adds into a `content::plan::Content`; the
//! loader makes the outputs from it, and a later start with the same files takes the plan from the cache instead of
//! running the module ([`Services::content_added`]). Every mod's declarations are given to the runtime's services at
//! the first acquire phase (`Loader::start`, [`Services::content_added`]) and kept for the session, so
//! `items.grant("owner/name:id")`, `actors.list` and the others resolve a mod's own names
//! ([`Services::content_resolve`]), `longshot/behaviour` finds the components a new actor's scripts name
//! ([`Services::content_scripts`]), and the stage's declarations are features (`has()`) from then on. A saved flag is
//! declared only by a mod that holds `save.flags` (`allow_saved`).
//!
//! **Sync reads.** The content module's `read.placementsSync`, `rowSync`, `mapParamSync` and `mapPagesSync` check
//! their names as the entry's reads do and read at the call, through the [`StageReader`] the stage gives the running module
//! ([`Services::content_reads`]): in the game, the loader's ordered view (the game's files with the changes of the mods
//! above the module, `crate::loader::view`); in a mod's tests, the fake game's data.
//!
//! **Reads.** A call checks its names and queues the read; the reader thread ("lsmod-read", made at the first call)
//! reads through the host's [`ContentReader`] and settles the Promise, which the script sees at a later frame. At most
//! [`READ_QUEUE`] reads wait, every mod's together. A read whose answer the reader makes in parts (a map's placements)
//! settles in parts ([`PartSink`]): the thread waits while more than [`PART_WAIT_BYTES`] wait to be handed to the mods
//! (woken by each settle that took answers), and stops a read whose promise was let go.

use std::collections::{BTreeMap, BTreeSet};
use std::rc::Rc;
use std::sync::mpsc::{Sender, channel};
use std::sync::{Arc, Condvar, Mutex, PoisonError};
use std::time::Duration;

use crate::bindings::{ContentApi, ContentReadApi, PlacementsOptions, ReadTextOptions, resolve};
use crate::call::{CallCx, ModId, Promise, Settlements};
use crate::error::{ApiError, ApiResult};
use crate::value::Json;

use super::Services;
use super::host::{ContentReader, PART_WAIT_BYTES, PartSink, PartStop, ReadJob, StageReader};

/// Reads waiting, every mod's together.
pub const READ_QUEUE: usize = 64;
/// A row's key or a label, at most.
pub const LABEL_MAX: usize = 256;

/// A read for the reader thread: the job, its promise and what settles the promise with the answer.
type ReadRequest = (ReadJob, Promise, fn(Promise, Json));

/// The content service's state: the running stage's declarations, every mod's kept, the reader's queue.
#[derive(Default)]
pub(crate) struct ContentService {
    running: Option<(ModId, content::plan::Content)>,
    /// What the running module's sync reads read with.
    stage_reader: Option<Rc<dyn StageReader>>,
    added: BTreeMap<ModId, content::plan::Content>,
    /// The new actors and items the merged files left out, by their game names ([`Services::content_not_added`]).
    not_added: BTreeSet<String>,
    reader: Option<Sender<ReadRequest>>,
    waiting: Arc<Mutex<usize>>,
    /// Longshot's version and the game's build for `read.version`, when the host's are not this thread's to read (the
    /// fake game's workers: its host is a thread's); `None`, the host's.
    build: Option<(String, String)>,
    /// The game names of the mods' own items and actors by their ids, kept with `added` and shared with the mod's
    /// workers' services ([`Services::content_names`]), so `":Rupee7"` names the same in a worker.
    names: ContentNames,
}

/// The game names of the mods' own items and actors: by mod, by id. Shared between a mod's services and its workers'.
pub type ContentNames = Arc<std::sync::RwLock<BTreeMap<ModId, BTreeMap<String, String>>>>;

/// What a mod's services share with its workers' for `content.read` ([`Services::worker_share`]): the mods' items'
/// names by id, and the count of reads waiting (one queue's bound, and what the fake game's frame waits for).
#[derive(Clone)]
pub struct WorkerShare {
    names: ContentNames,
    waiting: Arc<Mutex<usize>>,
}

/// A mod's items' and actors' ids and game names, from its declarations.
fn names_of(c: &content::plan::Content) -> BTreeMap<String, String> {
    c.entries()
        .filter(|e| matches!(e.kind, content::plan::Kind::Item | content::plan::Kind::Actor))
        .map(|e| (e.id.to_owned(), e.name.to_owned()))
        .collect()
}

/// What the reader thread waits on while it sends parts: the promises let go, and a settle's wake.
#[derive(Default)]
struct PartGate {
    gone: Mutex<Vec<u64>>,
    wake: Condvar,
}

/// The promises let go that the gate remembers, at most (a read looks for its own while it runs).
const GONE_KEPT: usize = 1024;

impl PartGate {
    /// The gate told by `settlements` (its hooks set once a queue).
    fn hook(self: &Arc<Self>, settlements: &Arc<Settlements>, hooked: &mut Option<Arc<Settlements>>) {
        if hooked.as_ref().is_some_and(|h| Arc::ptr_eq(h, settlements)) {
            return;
        }
        let (on_gone, on_taken) = (Arc::clone(self), Arc::clone(self));
        settlements.set_hooks(
            Box::new(move |id| {
                let mut g = on_gone.gone.lock().unwrap_or_else(PoisonError::into_inner);
                if g.len() >= GONE_KEPT {
                    g.remove(0);
                }
                g.push(id);
                on_gone.wake.notify_all();
            }),
            Box::new(move || on_taken.wake.notify_all()),
        );
        *hooked = Some(Arc::clone(settlements));
    }

    /// A read over: its promise no longer looked for.
    fn done(&self, id: u64) {
        self.gone.lock().unwrap_or_else(PoisonError::into_inner).retain(|g| *g != id);
    }
}

/// A promise's answer in parts, as the reader sends them.
struct PromiseParts<'a> {
    promise: &'a Promise,
    gate: &'a PartGate,
}

impl PartSink for PromiseParts<'_> {
    fn part(&mut self, json: &str, last: bool) -> Result<(), PartStop> {
        let id = self.promise.id();
        let settlements = self.promise.settlements();
        let mut gone = self.gate.gone.lock().unwrap_or_else(PoisonError::into_inner);
        loop {
            if gone.contains(&id) {
                return Err(PartStop::Gone);
            }
            if settlements.pending_bytes() <= PART_WAIT_BYTES {
                break;
            }
            // (woken by a settle that took answers; the timeout only bounds a missed wake)
            gone = match self.gate.wake.wait_timeout(gone, Duration::from_millis(100)) {
                Ok((g, _)) => g,
                Err(p) => p.into_inner().0,
            };
        }
        drop(gone);
        let j = Json::parse(json)
            .map_err(|e| PartStop::Refused(format!("content.read: a part of the answer is no value: {}", e.message)))?;
        self.promise.part(j, last);
        Ok(())
    }
}

/// One read on the reader thread: in parts when the reader makes it so, else whole.
fn read_one(reader: &dyn ContentReader, gate: &PartGate, job: &ReadJob, promise: Promise, settle: fn(Promise, Json)) {
    let parted = reader.read_parts(job, &mut PromiseParts { promise: &promise, gate });
    gate.done(promise.id());
    match parted {
        Some(Ok(true)) => {}
        Some(Ok(false)) => settle(promise, Json::null()),
        Some(Err((class, why))) => promise.reject(ApiError::new(class, why)),
        None => match reader.read(job) {
            Ok(Some(text)) => match Json::parse(&text) {
                Ok(j) => settle(promise, j),
                Err(e) => {
                    promise.reject(ApiError::host(format!("content.read: the answer is no value: {}", e.message)))
                }
            },
            Ok(None) => settle(promise, Json::null()),
            Err((class, why)) => promise.reject(ApiError::new(class, why)),
        },
    }
}

fn word_ok(s: &str, max: usize, underscore: bool) -> bool {
    !s.is_empty() && s.len() <= max && s.bytes().all(|c| c.is_ascii_alphanumeric() || (underscore && c == b'_'))
}

impl Services {
    /// (the fake game, modtool's) Waits until the reader's thread has answered every read (at most `limit`), so that
    /// what it answered is settled at this frame, as the workers' turns are: a test's frames go by faster than the
    /// game's, and a read asked at one frame would otherwise come a number of frames later that the PC's load decides.
    /// `false` when a read still waits then (as `workers_settle`).
    pub fn content_reads_settle(&self, limit: Duration) -> bool {
        let waiting = Arc::clone(&self.content.borrow().waiting);
        let t0 = std::time::Instant::now();
        loop {
            if *waiting.lock().unwrap_or_else(PoisonError::into_inner) == 0 {
                return true;
            }
            if t0.elapsed() >= limit {
                return false;
            }
            std::thread::sleep(Duration::from_millis(1));
        }
    }

    /// The content stage of a mod begins: its module's declarations are kept until [`Services::content_end`].
    /// `allow_saved`: the mod holds `save.flags` (saved flags may be declared).
    pub fn content_begin(&self, id: &ModId, default_language: &str, allow_saved: bool) {
        let mut c = content::plan::Content::new(id.as_str(), default_language);
        c.allow_saved(allow_saved);
        self.content.borrow_mut().running = Some((id.clone(), c));
    }

    /// What the running content module's sync reads (`read.*Sync`) read with, until its stage ends; `None`: they are
    /// not available (NotAvailableError). Set after [`Services::content_begin`].
    pub fn content_reads(&self, reader: Option<Rc<dyn StageReader>>) {
        self.content.borrow_mut().stage_reader = reader;
    }

    /// Whether a content stage has begun this session (one runs now, or one ended): the stage's declarations are
    /// features from then on.
    #[must_use]
    pub fn content_staged(&self) -> bool {
        let s = self.content.borrow();
        s.running.is_some() || !s.added.is_empty()
    }

    /// The stage of the running mod ends: its declarations, for the loader to make the outputs of (they are kept for
    /// the session's names too).
    pub fn content_end(&self) -> Option<content::plan::Content> {
        let mut s = self.content.borrow_mut();
        s.stage_reader = None;
        let (id, c) = s.running.take()?;
        s.names.write().unwrap_or_else(PoisonError::into_inner).insert(id.clone(), names_of(&c));
        s.added.insert(id, c.clone());
        Some(c)
    }

    /// A mod's declarations kept for the session's names (one whose plan came from the cache, its module not run; and
    /// at the first acquire phase, every stage's for the runtime's services).
    pub fn content_added(&self, id: &ModId, c: content::plan::Content) {
        let mut s = self.content.borrow_mut();
        s.names.write().unwrap_or_else(PoisonError::into_inner).insert(id.clone(), names_of(&c));
        s.added.insert(id.clone(), c);
    }

    /// What a worker's services share with these ([`Services::for_worker`]): the mods' items' and actors' game names
    /// by id (`":id"` names the same in a worker), and the reads waiting (counted together).
    #[must_use]
    pub fn worker_share(&self) -> WorkerShare {
        let c = self.content.borrow();
        WorkerShare { names: Arc::clone(&c.names), waiting: Arc::clone(&c.waiting) }
    }

    /// The new actors and items the layers leave out now (`content::merge::Merged::not_added`), in the place of those
    /// before: declared, but with nothing of theirs in the game, so their names do not resolve.
    pub fn content_not_added(&self, names: BTreeSet<String>) {
        self.content.borrow_mut().not_added = names;
    }

    /// The game's hashes of the running mods' content flags bound to `to` (`content.flag`'s `bind`, such as
    /// `"ocarina.sung"`), by mod id, each mod's in its declarations' order.
    pub(crate) fn content_binds(&self, to: &str) -> Vec<u32> {
        let s = self.content.borrow();
        let running = self.running.borrow();
        s.added
            .iter()
            .filter(|(id, _)| running.contains_key(*id))
            .flat_map(|(_, c)| c.binds().filter(|(_, b)| *b == to).map(|(name, _)| super::game::flag_hash(name)))
            .collect()
    }

    /// The running stage ends with nothing kept: its module failed.
    pub fn content_abort(&self) {
        let mut s = self.content.borrow_mut();
        s.running = None;
        s.stage_reader = None;
    }

    /// A mod's declarations let go: its outputs could not be made, so nothing of its content is in the game.
    pub fn content_forget(&self, id: &ModId) {
        let mut s = self.content.borrow_mut();
        s.names.write().unwrap_or_else(PoisonError::into_inner).remove(id);
        s.added.remove(id);
    }

    /// The `[type, component]` pairs of a mod's content declarations (content.actor's `scripts`): each new actor's
    /// game name and a scripted component it names, in the declarations' order (`longshot/behaviour`'s `attached()`).
    #[must_use]
    pub fn content_scripts(&self, id: &ModId) -> Vec<(String, String)> {
        let s = self.content.borrow();
        let Some(c) = s.added.get(id) else { return Vec::new() };
        let mut out = Vec::new();
        for (i, e) in c.entries().enumerate() {
            if s.not_added.contains(e.name) {
                continue;
            }
            for k in 0.. {
                let Some(script) = c.script(i, k) else { break };
                out.push((e.name.to_owned(), script.to_owned()));
            }
        }
        out
    }

    /// A mod's own item or actor by its id (`"owner/name:id"`, `":id"` the caller's own, its tests' their mod's): its
    /// game name. `None` for one the merged files left out.
    #[must_use]
    pub fn content_resolve(&self, caller: &ModId, reference: &str) -> Option<String> {
        let (owner, id) = reference.split_once(':')?;
        if id.is_empty() {
            return None;
        }
        let owner = ModId::new(if owner.is_empty() { super::items::owner_of(caller) } else { owner });
        let s = self.content.borrow();
        let names = s.names.read().unwrap_or_else(PoisonError::into_inner);
        names.get(&owner)?.get(id).filter(|n| !s.not_added.contains(n.as_str())).cloned()
    }

    /// Whether a mod's content declared an item (content.item) of this game name: its pouch content is in the game this
    /// session. Not one the merged files left out (its mesh's model not made): the game cannot make it.
    #[must_use]
    pub(crate) fn content_item(&self, name: &str) -> bool {
        let s = self.content.borrow();
        !s.not_added.contains(name)
            && s.added.values().any(|c| c.entries().any(|e| e.kind == content::plan::Kind::Item && e.name == name))
    }

    /// Whether a mod's content declared an item or actor of this game name (`Obj_M37444242_Rupee7`): its content is in
    /// the game this session. Not one the merged files left out (its mesh's model not made): the game has no pack of it.
    #[must_use]
    pub(crate) fn content_declares(&self, name: &str) -> bool {
        let s = self.content.borrow();
        !s.not_added.contains(name)
            && s.added.values().any(|c| {
                c.entries()
                    .any(|e| matches!(e.kind, content::plan::Kind::Item | content::plan::Kind::Actor) && e.name == name)
            })
    }

    fn declare(&self, kind: &str, def: &str) -> ApiResult<String> {
        let mut s = self.content.borrow_mut();
        let Some((_, c)) = s.running.as_mut() else {
            return Err(ApiError::context(format!("content.{kind}(): the content stage is over")));
        };
        c.declare(kind, def.as_bytes()).map_err(|e| ApiError::argument(format!("content.{kind}(): {e}")))
    }

    fn read_enqueue(&self, job: ReadJob, promise: Promise, settle: fn(Promise, Json)) -> ApiResult<()> {
        let Some(reader) = self.hosts().reader.clone() else {
            return Err(ApiError::not_available("content.read (no reader of the game's data in this build)"));
        };
        let mut s = self.content.borrow_mut();
        {
            let mut w = s.waiting.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
            if *w >= READ_QUEUE {
                return Err(ApiError::limit(format!(
                    "{READ_QUEUE} reads wait already, every mod's together: ask again at a later frame"
                )));
            }
            *w += 1;
        }
        if s.reader.is_none() {
            let (tx, rx) = channel::<(ReadJob, Promise, fn(Promise, Json))>();
            let waiting = Arc::clone(&s.waiting);
            let made = std::thread::Builder::new().name("lsmod-read".into()).stack_size(1 << 20).spawn(move || {
                let gate = Arc::new(PartGate::default());
                let mut hooked = None;
                for (job, promise, settle) in rx {
                    gate.hook(promise.settlements(), &mut hooked);
                    read_one(reader.as_ref(), &gate, &job, promise, settle);
                    let mut w = waiting.lock().unwrap_or_else(PoisonError::into_inner);
                    *w = w.saturating_sub(1);
                }
            });
            if made.is_err() {
                give_back(&s.waiting); // (no thread to count it down)
                return Err(ApiError::host("the reader thread could not be started"));
            }
            s.reader = Some(tx);
        }
        if let Some(tx) = &s.reader
            && let Err(e) = tx.send((job, promise, settle))
        {
            give_back(&s.waiting); // (the read never reached the thread)
            (e.0).1.reject(ApiError::host("the reader thread is gone"));
        }
        Ok(())
    }

    fn named(&self, cx: &CallCx<'_>, s: &str) -> String {
        if s.contains(':') { self.content_resolve(cx.mod_id, s).unwrap_or_else(|| s.to_owned()) } else { s.to_owned() }
    }

    /// A sync read of the content module's, read at the call by the stage's reader.
    fn read_now(&self, job: &ReadJob) -> ApiResult<Json> {
        // (the reader taken out of the borrow: it may take long, and nothing it does reaches the services)
        let reader = self.content.borrow().stage_reader.clone();
        let Some(reader) = reader else {
            return Err(ApiError::not_available(
                "content.read's sync reads (no reader of the game's data in this run)",
            ));
        };
        // (kept as the reader's text, of any size: a map's placements reach 8 MiB as JSON, past what a value made from
        // text holds, and the reader keeps each answer within its own limit; never a tree, whose keys are sorted, so
        // the module's value is the async form's, key for key)
        match reader.read(job) {
            Ok(Some(text)) => Json::answer(&text)
                .map_err(|e| ApiError::host(format!("content.read: the answer is no value: {}", e.message))),
            Ok(None) => Ok(Json::null()),
            Err((class, why)) => Err(ApiError::new(class, why)),
        }
    }
}

/// A read of a service's own (`longshot/progress`' placements), counted among the reads waiting until it is dropped:
/// the fake game's frame waits for it as for a mod's ([`Services::content_reads_settle`]).
pub(crate) struct ReadHold(Arc<Mutex<usize>>);

impl Drop for ReadHold {
    fn drop(&mut self) {
        give_back(&self.0);
    }
}

impl Services {
    /// Made a worker's services (`longshot/worker`): `content.read` through `reader` (the game's, shared with its mod's),
    /// the mods' own items named by id and its reads counted as `share` says (its mod's services' [`Services::worker_share`]), under the
    /// permissions its mod held as it started the worker (`grants`, of those a worker's calls need). A
    /// worker's reads count in a queue of its own, and settle into its runtime at its next turn.
    pub fn for_worker(
        &mut self,
        id: &ModId,
        reader: Option<Arc<dyn super::host::ContentReader>>,
        share: WorkerShare,
        grants: &[crate::bindings::Permission],
    ) {
        self.set_hosts(super::host::Hosts { reader, ..super::host::Hosts::default() });
        let c = self.content.get_mut();
        c.build = None;
        c.names = share.names;
        c.waiting = share.waiting;
        self.perms.get_mut().started(id.as_str(), crate::perms::Grants::from_names(grants.iter().map(|p| p.name())));
    }

    /// Longshot's version and the game's build `read.version` names, in place of the host's: the fake game's workers,
    /// whose host's are their threads' own.
    pub fn set_read_build(&mut self, longshot: String, build: String) {
        self.content.get_mut().build = Some((longshot, build));
    }

    /// A read counted from now until the hold is dropped.
    pub(crate) fn content_read_hold(&self) -> ReadHold {
        let waiting = Arc::clone(&self.content.borrow().waiting);
        *waiting.lock().unwrap_or_else(PoisonError::into_inner) += 1;
        ReadHold(waiting)
    }
}

/// A read counted in `waiting` that will not reach the reader's thread: its count given back.
fn give_back(waiting: &Mutex<usize>) {
    let mut w = waiting.lock().unwrap_or_else(PoisonError::into_inner);
    *w = w.saturating_sub(1);
}

/// `content.read.version`'s token from what `read` answers from: the game's build, Longshot's version (its own data
/// with it), the game's language (as its text archive names it) and the mods' layers' fingerprint: 16 hex digits.
fn read_version(build: &str, longshot: &str, language: &str, layers: u64) -> String {
    let lang = content::read::archive_code(language).unwrap_or(language);
    let parts = [build.as_bytes(), longshot.as_bytes(), lang.as_bytes(), &layers.to_le_bytes()];
    let h = parts.iter().fold(content::fnv::SEED, |h, part| content::fnv::mix(content::fnv::mix(h, part), &[0xff]));
    format!("{h:016x}")
}

fn language(o: &ReadTextOptions) -> ApiResult<Option<String>> {
    match &o.language {
        None => Ok(None),
        Some(l) => content::read::archive_code(l).map(|c| Some(c.to_owned())).ok_or_else(|| {
            ApiError::argument(format!(
                "no text archive of the language {:?} in this game (an archive's code such as USen, or a language such as en-GB)",
                l.chars().take(40).collect::<String>()
            ))
        }),
    }
}

fn label_ok(what: &str, s: &str) -> ApiResult<()> {
    if s.is_empty() || s.len() > LABEL_MAX || s.contains('\0') {
        return Err(ApiError::argument(format!("{what} is 1 to {LABEL_MAX} bytes of text")));
    }
    Ok(())
}

impl Services {
    /// `row`'s read, its names checked (an id of a mod's own actor resolved).
    fn row_job(&self, cx: &CallCx<'_>, table: &str, key: &str) -> ApiResult<ReadJob> {
        if !word_ok(table, 64, false) {
            return Err(ApiError::argument("a table's name is 1 to 64 letters and digits, as ActorInfo"));
        }
        label_ok("a row's key", key)?;
        Ok(ReadJob::Row { table: table.to_owned(), key: self.named(cx, key) })
    }
}

/// `mapParam`'s read, its page checked.
fn map_param_job(page: &str) -> ApiResult<ReadJob> {
    if !word_ok(page, 63, true) {
        return Err(ApiError::argument(
            "a map page is a map's name, 1 to 63 letters, digits and _: KokiriForest_Child, InsideTheDekuTree",
        ));
    }
    Ok(ReadJob::MapParam { page: page.to_owned() })
}

/// `placements`' read, its map and filter checked.
fn placements_job(map: &str, options: &PlacementsOptions) -> ApiResult<ReadJob> {
    if !word_ok(map, 63, true) {
        return Err(ApiError::argument(
            "a map's name is 1 to 63 letters, digits and _, as state().map names it: KokiriForest_Child",
        ));
    }
    if options.param.as_deref().is_some_and(|p| !word_ok(p, 64, true)) {
        return Err(ApiError::argument("a parameter's key is 1 to 64 letters, digits and _, as Drop__DropActor"));
    }
    if options.actor.as_deref().is_some_and(|a| !word_ok(a, 63, true)) {
        return Err(ApiError::argument("an actor's name is 1 to 63 letters, digits and _, as Obj_TreasureBox"));
    }
    Ok(ReadJob::Placements {
        map: map.to_owned(),
        param: options.param.clone(),
        actor: options.actor.clone(),
        whole: false,
    })
}

impl ContentApi for Services {
    fn item(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("item", def.as_str())
    }
    fn actor(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("actor", def.as_str())
    }
    fn model(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("model", def.as_str())
    }
    fn model_of(&self, _cx: &mut CallCx<'_>, actor_or_model: &str) -> ApiResult<String> {
        // (a name of more than 63 bytes, or a character a name has not, is refused as one by the declaration)
        let name: String =
            actor_or_model.chars().take(64).map(|c| if c == '"' || c == '\\' || c < ' ' { '?' } else { c }).collect();
        let def = serde_json::json!({ "of": name }).to_string();
        self.declare("modelOf", &def)
    }
    fn prop(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("prop", def.as_str())
    }
    fn place(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("place", def.as_str())
    }
    fn change(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("change", def.as_str())
    }
    fn change_actor(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("changeActor", def.as_str())
    }
    fn text(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("text", def.as_str())
    }
    fn flag(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("flag", def.as_str())
    }
    fn tree(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("tree", def.as_str())
    }
    fn messages(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("messages", def.as_str())
    }
    fn sound(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("sound", def.as_str())
    }
    fn alias(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("alias", def.as_str())
    }
    fn path(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("path", def.as_str())
    }
    fn patrol(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("patrol", def.as_str())
    }
    fn schedule(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<String> {
        self.declare("schedule", def.as_str())
    }
    fn patch(&self, _cx: &mut CallCx<'_>, def: &Json) -> ApiResult<()> {
        self.declare("patch", def.as_str()).map(|_| ())
    }
    fn particle_limit(&self, _cx: &mut CallCx<'_>, count: i64) -> ApiResult<()> {
        let (own, most) = (game_core::particles::LIMIT_OWN, game_core::particles::LIMIT_MOST);
        let count = u32::try_from(count).ok().filter(|n| (own..=most).contains(n)).ok_or_else(|| {
            ApiError::argument(format!(
                "content.particleLimit(): count is {own} (the game's own) to {most}, not {count}"
            ))
        })?;
        if !game_core::particles::limit_available() {
            return Err(ApiError::not_available("content.particleLimit (this game build has no place for it)"));
        }
        if count == own {
            return Ok(()); // (the game's own already: no file made for it)
        }
        // (the game's lists of the effects playing follow the slots: the particles.list* sites and particles.links. Both
        // patches or neither: the slots alone would leave the effects' heap too small for them)
        let mut s = self.content.borrow_mut();
        let Some((_, c)) = s.running.as_mut() else {
            return Err(ApiError::context("content.particleLimit(): the content stage is over"));
        };
        c.declare_all("patch", &game_core::particles::limit_patches(count))
            .map_err(|e| ApiError::argument(format!("content.particleLimit(): {e}")))
    }
}

impl ContentReadApi for Services {
    fn version(&self, _cx: &mut CallCx<'_>) -> ApiResult<String> {
        // (the language a read with none reads in is the reader's: a worker's reader is its mod's)
        let language = self.hosts().reader.as_ref().map_or_else(host_sys::info::game_language, |r| r.language());
        let (longshot, build) = self
            .content
            .borrow()
            .build
            .clone()
            .unwrap_or_else(|| (host_sys::info::version(), host_sys::info::build_id()));
        Ok(read_version(&build, &longshot, &language, content::layers::LAYERS.fingerprint()))
    }

    fn row(&self, cx: &mut CallCx<'_>, table: &str, key: &str, promise: Promise) -> ApiResult<()> {
        let job = self.row_job(cx, table, key)?;
        self.read_enqueue(job, promise, resolve::content_read_row)
    }

    fn row_sync(&self, cx: &mut CallCx<'_>, table: &str, key: &str) -> ApiResult<Json> {
        self.read_now(&self.row_job(cx, table, key)?)
    }

    fn text(
        &self,
        _cx: &mut CallCx<'_>,
        file: &str,
        label: &str,
        options: &ReadTextOptions,
        promise: Promise,
    ) -> ApiResult<()> {
        let ok = !file.is_empty()
            && file.len() <= 128
            && file.bytes().all(|c| c.is_ascii_alphanumeric() || b"_-./".contains(&c));
        if !ok {
            return Err(ApiError::argument(
                "a message file is its path in the text archive, as ActorMsg/Enemy.msbt (letters, digits, _ - . and /)",
            ));
        }
        label_ok("a label", label)?;
        let job = ReadJob::Text {
            language: language(options)?,
            file: file.to_owned(),
            label: label.to_owned(),
            tags: options.tags == Some(true),
        };
        self.read_enqueue(job, promise, resolve::content_read_text)
    }

    fn actor_name(
        &self,
        cx: &mut CallCx<'_>,
        actor: &str,
        options: &ReadTextOptions,
        promise: Promise,
    ) -> ApiResult<()> {
        let actor = self.named(cx, actor);
        if actor.is_empty() || actor.len() > 63 || actor.contains('\0') {
            return Err(ApiError::argument("an actor's name is 1 to 63 bytes, as Enemy_Octorok"));
        }
        let job = ReadJob::ActorName { language: language(options)?, actor, tags: options.tags == Some(true) };
        self.read_enqueue(job, promise, resolve::content_read_actor_name)
    }

    fn item(&self, cx: &mut CallCx<'_>, actor: &str, options: &ReadTextOptions, promise: Promise) -> ApiResult<()> {
        let actor = self.named(cx, actor);
        if actor.is_empty() || actor.len() > 63 || actor.contains('\0') || actor.contains('/') {
            return Err(ApiError::argument("an item's actor is 1 to 63 bytes, as Obj_HeartPiece"));
        }
        let job = ReadJob::Item { language: language(options)?, actor };
        self.read_enqueue(job, promise, resolve::content_read_item)
    }

    fn map_name(&self, _cx: &mut CallCx<'_>, map: &str, options: &ReadTextOptions, promise: Promise) -> ApiResult<()> {
        if !word_ok(map, 63, true) {
            return Err(ApiError::argument(
                "a map's name is 1 to 63 letters, digits and _, as state().map names it: KokiriForest_Child",
            ));
        }
        let job =
            ReadJob::MapName { language: language(options)?, map: map.to_owned(), tags: options.tags == Some(true) };
        self.read_enqueue(job, promise, resolve::content_read_map_name)
    }

    fn map_frame(&self, _cx: &mut CallCx<'_>, map: &str, promise: Promise) -> ApiResult<()> {
        if !word_ok(map, 63, true) {
            return Err(ApiError::argument(
                "a map's name is 1 to 63 letters, digits and _, as state().map names it: KokiriForest_Child",
            ));
        }
        self.read_enqueue(ReadJob::MapFrame { map: map.to_owned() }, promise, resolve::content_read_map_frame)
    }

    fn map_param(&self, _cx: &mut CallCx<'_>, page: &str, promise: Promise) -> ApiResult<()> {
        self.read_enqueue(map_param_job(page)?, promise, resolve::content_read_map_param)
    }

    fn map_param_sync(&self, _cx: &mut CallCx<'_>, page: &str) -> ApiResult<Json> {
        self.read_now(&map_param_job(page)?)
    }

    fn map_pages(&self, _cx: &mut CallCx<'_>, promise: Promise) -> ApiResult<()> {
        self.read_enqueue(ReadJob::MapPages, promise, resolve::content_read_map_pages)
    }

    fn map_pages_sync(&self, _cx: &mut CallCx<'_>) -> ApiResult<Json> {
        self.read_now(&ReadJob::MapPages)
    }

    fn component(&self, cx: &mut CallCx<'_>, actor: &str, name: &str, promise: Promise) -> ApiResult<()> {
        let actor = self.named(cx, actor);
        if !word_ok(&actor, 63, true) {
            return Err(ApiError::argument("an actor's name is 1 to 63 letters, digits and _, as Enemy_Octorok"));
        }
        if !word_ok(name, 71, false) {
            return Err(ApiError::argument("a component is named by its reference, letters and digits: Life, DropRef"));
        }
        self.read_enqueue(ReadJob::Component { actor, name: name.to_owned() }, promise, resolve::content_read_component)
    }

    fn placements(
        &self,
        _cx: &mut CallCx<'_>,
        map: &str,
        options: &PlacementsOptions,
        promise: Promise,
    ) -> ApiResult<()> {
        self.read_enqueue(placements_job(map, options)?, promise, resolve::content_read_placements)
    }

    fn placements_sync(&self, _cx: &mut CallCx<'_>, map: &str, options: &PlacementsOptions) -> ApiResult<Json> {
        self.read_now(&placements_job(map, options)?)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_read_versions_token_stays_fnv_1a() {
        assert_eq!(read_version("0100aaaa", "1.2.3", "zz", 7), "6a9fb9161b3a2ad1");
    }
    use std::sync::mpsc::Receiver;

    use game_sites::MainThread;

    use super::super::host::Hosts;
    use crate::call::Settled;
    use crate::disk::MemDisk;
    use crate::value::Value;

    #[test]
    fn a_workers_services_name_the_mods_items_as_its_mods_do_and_count_its_reads_with_them() {
        host_sys::fake::reset();
        host_sys::fake::put_romfs(
            "RSDB/ActorInfo.Product.100.rstbl.byml.zs",
            &game_core::songs::fake::table(&["Obj_Rupee_Blue"]),
        );
        let main = Services::for_tests(Arc::new(MemDisk::new()));
        let me = ModId::new("me/items");
        // (the worker's services made before the mod's content is known, as a worker started early is)
        let mut worker = Services::for_tests(Arc::new(MemDisk::new()));
        worker.for_worker(&me, None, main.worker_share(), &[]);
        let mut c = content::plan::Content::new("me/items", "en");
        let rupee = c.declare("item", br#"{"id":"Rupee7","from":"Obj_Rupee_Blue"}"#).expect("an item");
        main.content_added(&me, c);
        assert_eq!(main.content_resolve(&me, ":Rupee7").as_deref(), Some(rupee.as_str()));
        assert_eq!(worker.content_resolve(&me, ":Rupee7").as_deref(), Some(rupee.as_str()), "the same in a worker");
        assert_eq!(worker.content_resolve(&me, ":Rupee8"), None);
        main.content_forget(&me);
        assert_eq!(worker.content_resolve(&me, ":Rupee7"), None, "let go with its mod's");
        let hold = worker.content_read_hold();
        assert!(!main.content_reads_settle(Duration::ZERO), "a worker's read waits in its mod's count");
        drop(hold);
        assert!(main.content_reads_settle(Duration::ZERO));
    }

    #[test]
    fn the_read_version_changes_with_what_read_answers_from() {
        let v = read_version("0100abcd", "1.2.0 (source 1f)", "en-US", 7);
        assert_eq!(v.len(), 16);
        assert_eq!(v, read_version("0100abcd", "1.2.0 (source 1f)", "USen", 7), "a language as its archive names it");
        for other in [
            read_version("0100abce", "1.2.0 (source 1f)", "en-US", 7),
            read_version("0100abcd", "1.2.1 (source 2a)", "en-US", 7),
            read_version("0100abcd", "1.2.0 (source 1f)", "fr-FR", 7),
            read_version("0100abcd", "1.2.0 (source 1f)", "en-US", 8),
        ] {
            assert_ne!(v, other);
        }
    }

    /// A reader whose every answer waits until the test lets it go (one message on `go` a read).
    struct HeldReader {
        go: Mutex<Receiver<()>>,
    }

    impl ContentReader for HeldReader {
        fn read(&self, _: &ReadJob) -> Result<Option<String>, (crate::error::ErrorClass, String)> {
            let _ = self.go.lock().unwrap_or_else(PoisonError::into_inner).recv();
            Ok(Some("\"held\"".into()))
        }
    }

    fn answered(p: Promise, j: Json) {
        p.resolve(Value::String(j.as_str().to_owned()));
    }

    /// The fake game's frame barrier (modtool's Session::frame): while the reader holds a read, the wait says so and
    /// nothing is settled; once the reader answers, the wait ends and the answer is there to take at once, whatever the
    /// PC's load. Without the wait the answer would come at a frame the reader's thread decides.
    #[test]
    fn a_frame_waits_for_a_held_read_and_takes_its_answer_at_once() {
        let services = Services::for_tests(Arc::new(MemDisk::new()));
        let (tx, rx) = channel();
        services.set_hosts(Hosts { reader: Some(Arc::new(HeldReader { go: Mutex::new(rx) })), ..Hosts::default() });
        let main = MainThread::for_tests();
        let settlements = Arc::new(Settlements::default());
        let job = ReadJob::Text { language: None, file: "ActorMsg/Enemy.msbt".into(), label: "x".into(), tags: false };
        services.read_enqueue(job, settlements.promise(7), answered).unwrap();

        assert!(!services.content_reads_settle(Duration::from_millis(50)), "the read is held: the wait says one waits");
        assert!(settlements.take(&main).is_empty(), "nothing is answered while the reader holds it");

        let go = std::thread::spawn(move || {
            std::thread::sleep(Duration::from_millis(100));
            tx.send(()).unwrap();
        });
        assert!(services.content_reads_settle(Duration::from_secs(5)), "the reader answered within the wait");
        let taken = settlements.take(&main);
        assert!(
            matches!(taken.as_slice(), [(7, Settled::Whole(Ok(Value::String(s))))] if s == "\"held\""),
            "the answer is there when the wait ends: {taken:?}"
        );
        go.join().unwrap();
        assert!(services.content_reads_settle(Duration::ZERO), "nothing waits after it");
    }

    #[test]
    fn names_are_words() {
        assert!(word_ok("ActorInfo", 64, false));
        assert!(!word_ok("Actor_Info", 64, false));
        assert!(word_ok("KokiriForest_Child", 63, true));
        assert!(!word_ok("", 63, true));
    }
}
