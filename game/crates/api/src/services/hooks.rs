//! `longshot/hooks` (hooks.c): hook sites, in three tiers (a row of the game's own sites heard `hooks.observe`, changed
//! `hooks.change`; a site of the mod's own `hooks.unsafe`: [`Row::tier`]). A mod declares its sites in its `sites.toml`;
//! the build gives each built one a slot of game-sites' pool and says what it did in the game folder's
//! `mod_sites.txt` (a line a site: mod, hash, site, slot, thread, shape, at, can_return, rule, args, engine, note; a
//! line `*` for a mod left out whole). [`Services::sites_read`] reads it once at start.
//!
//! **Where a listener runs** (game/DESIGN.md, "Serial in-place listeners and engine rows"), kept by the one handler
//! every slot calls, on the thread that reached the site:
//!
//! - a **serial** site reached on the game's main thread, between two acquire phases: its listeners run there and
//!   then, inside the game's code, under the callback budget ([`Services::visit_now`], through the host's
//!   [`InPlace`](super::host::InPlace), which takes the main thread's token from `phase::in_place` and the runtime
//!   without waiting). An event gets a frozen record of the named arguments; a filter a sealed draft, whose fields are
//!   read back after it returns (a value of the wrong type is a fault, and nothing is written) and written back into
//!   the registers, and whose answer (`true` or `false`) is the site's for the forms that ask one. Reached while a
//!   script runs (a host call of a script's that reached the game's code), the visit is missed: counted and not told,
//!   so no listener answers it or changes its arguments;
//! - a **worker** site, or a serial one reached on any other thread: the visit is recorded (at most [`HOOKS_RING`] a
//!   frame, the rest counted) and told to the site's listeners at the next frame's hooks point, frozen, so no listener
//!   answers that hit or changes it. A worker site never answers (the build refuses `branch`, `allow` and
//!   `can_return` at a worker event site); a serial one reached elsewhere can be any form. Missed or recorded, the
//!   slot's rules still run on the thread that reached it (game-sites' `hos_modsite_call`) and may answer at a serial
//!   site; with no answer from them either, the site answers as the game's code would (0; 1 at an `allow`, its branch
//!   left to its own test);
//! - a **data rule** (`mul_f32`, `scale_f32`) has no listener: `setValue` stores the factor the slot's value holds,
//!   which the game's C reads on any thread; the mod's stop sets it back to 0 (off).
//!
//! Two mods' sites at one point share a slot: one chain, each row's listeners in turn, each filter seeing the
//! arguments as the one before left them and the answer so far. A row that hooks one of the game's own sites by name
//! (its engine column, `site = "items.pouchAdd"`) has no slot: its first listener adds a handler to that site's chain
//! (`chain::add`, at `chain::order::MOD` and the mod's load order), its last one gone removes it (its `Retired` guard
//! kept until the grace period). The handler keeps the same rules, and passes a serial filter's answer on to the next
//! mod's handler of that site (a thread's own note). Two mods that both answer in one chain, or a mod's answer used
//! over the game's own where they differ, are a clash: said once in the log, and each mod's Mods tab row names the
//! site and the other side ([`Services::sites_note`]). A row naming an outcome site, or a site this Longshot does not
//! have, is listed with that note and never hooked.

use std::cell::Cell;
use std::collections::{BTreeMap, BTreeSet};
use std::rc::Rc;
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::{Arc, Mutex, OnceLock, PoisonError};

use game_sites::chain::{self, Handler, HandlerHandle, Retired};
use game_sites::modsite::{self, Answer, Arg, ArgType, Visit};
use game_sites::phase::{self, Phase};
use game_sites::stats::{self, Counted};
use game_sites::{MainThread, SiteCx, SiteError, SiteId};
use game_sites::{program, snapshot};

use crate::bindings::{HooksApi, Permission, SiteInfo, SiteShape, SiteThread};
use crate::call::{CallCx, ModId, Promise};
use crate::error::{ApiError, ApiResult, ErrorClass};
use crate::script::{ScriptHost, SiteCode, SiteRuntime};
use crate::value::{CallbackId, Json, Value};

use super::Services;
use super::calls::{self, Function};
use super::host::InPlace;

/// Site lines kept from the list.
pub const HOOKS_ROWS: usize = 320;
/// The list's most bytes.
pub const HOOKS_LIST_MAX: usize = 1 << 20;
/// Visits recorded a frame.
pub const HOOKS_RING: usize = 256;
/// Listeners of one mod's site.
pub const HOOKS_LISTENERS: usize = 8;
/// Clashes between two mods' sites said in the log, at most (each once).
pub const HOOKS_CLASHES: usize = 64;
/// Mods with a clash noted for their Mods tab row, at most (each its first).
pub const HOOKS_NOTES: usize = 32;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Shape {
    Event,
    Filter,
    Data,
}

/// One site of the list.
#[derive(Debug, Clone)]
struct Row {
    owner: String,
    hash: String,
    name: String,
    slot: Option<u32>,
    engine: String,
    worker: bool,
    shape: Shape,
    /// Its form reads the answer (`can_return`, `branch`, `allow`).
    answers: bool,
    /// An `allow` site: its branch taken only on its own test and a non-zero answer, so unanswered it answers 1.
    allow: bool,
    /// (shared: a visit's listeners read them, and are told of it without a copy)
    args: Arc<[(Arg, String)]>,
    /// The same, as a rule at the site reads them (by name).
    rule_args: Vec<site_table::Arg>,
    /// Each argument's place in its slot's visit (two mods' sites sharing a slot read its registers together).
    arg_index: Arc<[usize]>,
    note: String,
    /// One of the game's sites that takes no mod's handler (an outcome site, or none of this Longshot's): never
    /// hooked, its note says why.
    refused: bool,
    place: usize,
    chain: usize,
    listeners: Vec<(ModId, CallbackId)>,
    /// (one of the game's sites) its handler there, while it has a listener.
    handle: Option<HandlerHandle>,
    /// (one of the game's sites) its handlers removed whose grace period is not over.
    retired: Vec<Retired>,
}

impl Row {
    fn built(&self) -> bool {
        (self.slot.is_some() || !self.engine.is_empty()) && !self.refused
    }

    /// Where its hits are counted: its slot, or the game's site it hooks.
    fn counted(&self) -> Option<Counted> {
        if !self.built() {
            return None;
        }
        match self.slot {
            Some(s) => Some(Counted::Slot(s as usize)),
            None => SiteId::by_name(&self.engine).map(|s| Counted::Site(s.index())),
        }
    }

    /// The hooks tier a listener of it needs (docs/dev/reference/hooks.md#permissions): one of the game's own sites
    /// heard as an event `hooks.observe`, changed by a filter `hooks.change`; a site of the mod's own `hooks.unsafe`.
    fn tier(&self) -> &'static str {
        match (self.engine.is_empty(), self.shape) {
            (false, Shape::Event) => "hooks.observe",
            (false, _) => "hooks.change",
            (true, _) => "hooks.unsafe",
        }
    }
}

/// What a visit's listeners need of a row, taken out of the list for the calls (each may change the list): its
/// arguments shared, not copied.
struct Told {
    i: usize,
    name: String,
    shape: Shape,
    answers: bool,
    args: Arc<[(Arg, String)]>,
    arg_index: Arc<[usize]>,
    listeners: Vec<(ModId, CallbackId)>,
}

impl Told {
    fn of(i: usize, r: &Row) -> Self {
        Told {
            i,
            name: r.name.clone(),
            shape: r.shape,
            answers: r.answers,
            args: Arc::clone(&r.args),
            arg_index: Arc::clone(&r.arg_index),
            listeners: r.listeners.clone(),
        }
    }
}

/// One visit told in place (a serial site reached on the main thread): the slot's argument values, and the answer
/// passed along its chain.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct HookVisit {
    /// The arguments' values as read from the registers; a filter's draft that came back whole is written here.
    pub visit: Visit,
    /// The answer so far (the site's, for the forms that ask one).
    pub answer: bool,
    /// The row whose listener gave that answer, `None` while none has.
    pub given: Option<usize>,
    /// A filter's draft came back whole: the values are written back into the registers.
    pub wrote: bool,
}

impl HookVisit {
    /// A visit with no answer given yet.
    #[must_use]
    pub fn new(visit: Visit) -> Self {
        HookVisit { visit, answer: false, given: None, wrote: false }
    }
}

/// What a hook on a game thread knows of a row: fixed once the list is read.
struct View {
    owner: String,
    name: String,
    engine: String,
    worker: bool,
    data: bool,
    answers: bool,
    args: Vec<Arg>,
}

impl View {
    fn site_name(&self) -> &str {
        if self.engine.is_empty() { &self.name } else { &self.engine }
    }
}

/// The rows as the hooks see them, and each slot's first row.
struct Table {
    views: Vec<View>,
    first: Vec<Option<usize>>,
}

#[derive(Default)]
struct Ring {
    visits: Vec<(Option<usize>, Visit)>,
    dropped: u32,
}

#[derive(Default)]
struct Clashes {
    /// The pairs said in the log: the mod whose answer was replaced, the one used, the site.
    said: BTreeSet<(String, String, String)>,
    /// Each mod's first clash, for its Mods tab row.
    notes: Vec<(String, String)>,
    /// The pairs of rows (lost, won) already handled: a clash met every visit is looked at once.
    seen: BTreeSet<(usize, Option<usize>)>,
}

/// What the hooks share with the main thread: any thread's.
#[derive(Default)]
struct Shared {
    table: OnceLock<Table>,
    in_place: OnceLock<Arc<dyn InPlace>>,
    ring: Mutex<Ring>,
    /// Serial visits made while a script ran (or nested in a listener's call): not told.
    missed: AtomicU32,
    clashes: Mutex<Clashes>,
}

impl Shared {
    /// A visit recorded for the next frame (`row`: one of the game's sites, that row's; `None`: the slot's rows).
    fn record(&self, row: Option<usize>, v: Visit) {
        let mut r = self.ring.lock().unwrap_or_else(PoisonError::into_inner);
        if r.visits.len() < HOOKS_RING {
            r.visits.push((row, v));
        } else {
            r.dropped = r.dropped.saturating_add(1);
        }
    }

    fn note(&self, id: &str, text: String) {
        let mut c = self.clashes.lock().unwrap_or_else(PoisonError::into_inner);
        if c.notes.len() < HOOKS_NOTES && !c.notes.iter().any(|(m, _)| m == id) {
            c.notes.push((id.to_owned(), text));
        }
    }

    /// Row `lost`'s answer replaced by row `won`'s (`None`: the game's own replaced by `lost`'s): said once a pair in
    /// the log, and noted for each mod's row. Two rows of one mod are no clash.
    fn clash(&self, lost: usize, won: Option<usize>) {
        let Some(t) = self.table.get() else { return };
        // (once a pair of rows, before any name is looked up or text made: the table never changes once set)
        {
            let mut c = self.clashes.lock().unwrap_or_else(PoisonError::into_inner);
            if c.seen.contains(&(lost, won)) {
                return;
            }
            if c.seen.len() < HOOKS_CLASHES * 16 {
                c.seen.insert((lost, won));
            }
        }
        let Some(l) = t.views.get(lost) else { return };
        let site = l.site_name();
        let Some(w) = won.and_then(|k| t.views.get(k)) else {
            if let Some(s) = SiteId::by_name(&l.engine) {
                chain::report_clash(s, &l.owner, "the game");
            }
            self.note(
                &l.owner,
                format!("Both {} and the game answer at the site {site}: {}'s answer is used", l.owner, l.owner),
            );
            return;
        };
        if w.owner == l.owner {
            return;
        }
        let wsite = w.site_name();
        if !l.engine.is_empty() && l.engine == w.engine {
            if let Some(s) = SiteId::by_name(&l.engine) {
                chain::report_clash(s, &w.owner, &l.owner);
            }
        } else {
            let first = {
                let mut c = self.clashes.lock().unwrap_or_else(PoisonError::into_inner);
                let key = (l.owner.clone(), w.owner.clone(), site.to_owned());
                let seen = c.said.contains(&key);
                if !seen && c.said.len() < HOOKS_CLASHES {
                    c.said.insert(key);
                }
                !seen
            };
            if first {
                host_sys::log::warn(&format!(
                    "mods: at one point, {}'s site {site} and {}'s site {wsite} both answer: {}'s answer is used (the later in \
                     load order)",
                    l.owner, w.owner, w.owner
                ));
            }
        }
        let said = |at: &str| {
            format!("Both {} and {} answer at the site {at}: {}'s answer is used", l.owner, w.owner, w.owner)
        };
        self.note(&l.owner, said(site));
        self.note(&w.owner, said(wsite));
    }
}

/// A thread's note of the answer so far at one of the game's sites, for the next mod's handler on it.
#[derive(Debug, Clone, Copy)]
struct Passing {
    site: Option<usize>,
    answer: bool,
    given: Option<usize>,
}

thread_local! {
    static PASSING: Cell<Passing> = const { Cell::new(Passing { site: None, answer: false, given: None }) };
}

/// The handler of every slot, on the thread that reached the site.
fn slot_visit(shared: &Shared, v: &mut Visit) -> Answer {
    let Some(t) = shared.table.get() else { return Answer::default() };
    let Some(&Some(first)) = t.first.get(v.slot as usize) else { return Answer::default() };
    let view = &t.views[first];
    if view.data {
        return Answer::default();
    }
    if !view.worker
        && phase::on_thread(Phase::Acquire)
        && let Some(ip) = shared.in_place.get()
    {
        let mut hv = HookVisit::new(*v);
        return match ip.visit(first, &mut hv) {
            Some(a) => {
                v.v = hv.visit.v;
                a
            }
            None => {
                shared.missed.fetch_add(1, Ordering::Relaxed);
                Answer::default()
            }
        };
    }
    shared.record(None, *v);
    Answer::default()
}

/// A mod's handler on one of the game's sites, on the thread that reached it: the row's listeners told (in place at
/// a serial site on the main thread, else at the next frame), then the rest of the chain. The site's answer is the
/// last a mod gave (the inner handlers' included), else the rest's.
fn engine_visit(shared: &Shared, row: usize, cx: &mut SiteCx<'_, '_>) -> i32 {
    let Some(view) = shared.table.get().and_then(|t| t.views.get(row)) else { return cx.next() };
    let mut v = Visit { slot: modsite::SLOTS as u32, nargs: view.args.len().min(modsite::ARGS), v: [0; modsite::ARGS] };
    for (i, a) in view.args.iter().enumerate().take(modsite::ARGS) {
        v.v[i] = a.read_from(cx.guest());
    }
    let ip = shared.in_place.get().filter(|_| !view.worker && phase::on_thread(Phase::Acquire));
    let Some(ip) = ip else {
        shared.record(Some(row), v);
        return cx.next();
    };
    let site = cx.site().index();
    let saved = PASSING.with(Cell::get);
    // (another mod's handler on this site is outside this one: its answer so far is passed in)
    let inner = saved.site == Some(site);
    let mut hv = HookVisit {
        visit: v,
        answer: inner && saved.answer,
        given: if inner { saved.given } else { None },
        wrote: false,
    };
    if ip.visit(row, &mut hv).is_none() {
        shared.missed.fetch_add(1, Ordering::Relaxed);
    }
    if hv.wrote {
        for (i, a) in view.args.iter().enumerate().take(modsite::ARGS) {
            a.write_to(cx.guest(), hv.visit.v[i]);
        }
    }
    PASSING.with(|p| p.set(Passing { site: Some(site), answer: hv.answer, given: hv.given }));
    let rest = cx.next();
    let after = PASSING.with(Cell::get);
    let out = if after.given.is_some() { i32::from(after.answer) } else { rest };
    // (the outermost mod's handler: a mod's answer used over the game's own, where they differ)
    if !inner
        && view.answers
        && let Some(by) = after.given
        && (rest != 0) != (out != 0)
    {
        shared.clash(by, None);
    }
    if !inner {
        PASSING.with(|p| p.set(saved));
    }
    out
}

/// The hooks service's state.
#[derive(Default)]
pub(crate) struct HooksService {
    rows: Vec<Row>,
    /// The list's functions to call ([`super::calls`]).
    functions: Vec<Function>,
    /// The functions called once (mod, name): each said in the log before its first call.
    called: BTreeSet<(ModId, String)>,
    read: bool,
    shared: Arc<Shared>,
    handler_set: bool,
    told_lost: i64,
    /// Each running mod's published snapshot, for a mod whose `mod.toml` declares one.
    snaps: BTreeMap<ModId, Snap>,
    /// Each running mod's rules (its `rules.toml`, or what its script set), checked.
    rules: BTreeMap<ModId, ModRules>,
    /// Each site's program of rules in its chain (by the site's index), every mod's in load order.
    programs: BTreeMap<usize, (HandlerHandle, Arc<program::Program>)>,
    /// Each slot's program of rules (the mods' own sites', run in the slot's call), every mod's in load order.
    slot_programs: BTreeMap<u32, Arc<program::Program>>,
    /// The hits and time of the sites the mods use, each frame.
    frames: stats::Frames,
    /// Each running mod's site runtime (its `src/sites.ts`) and its handlers in their sites' chains.
    handlers: BTreeMap<ModId, (Arc<dyn SiteRuntime>, Vec<HandlerHandle>)>,
}

/// The priority of a mod's handlers (its site runtime's) in a site's chain: inside the mods' listeners, outside the
/// rules, in load order.
const HANDLERS_PRIORITY: i32 = chain::order::MOD as i32 + 0x8000;

/// A running mod's rules, checked against their sites, and their captures by name.
#[derive(Default)]
struct ModRules {
    compiled: Vec<Arc<program::Compiled>>,
    captures: Vec<program::CaptureInfo>,
}

/// The priority of a site's rules in its chain: inside every mod's listener (events see the arguments as the game
/// passed them), outside the core.
const RULES_PRIORITY: i32 = chain::order::MOD as i32 + 0x1_0000;

/// A captured value as a script's number: a float's value, a whole number's (a pointer's low 53 bits).
fn capture_number(ty: site_table::ArgType, bits: u64) -> f64 {
    use site_table::ArgType as T;
    match ty {
        T::F32 => f64::from(f32::from_bits(bits as u32)),
        T::F64 => f64::from_bits(bits),
        T::I8 => f64::from(bits as u8 as i8),
        T::I16 => f64::from(bits as u16 as i16),
        T::I32 => f64::from(bits as u32 as i32),
        T::I64 => bits as i64 as f64,
        T::Ptr => (bits & ((1 << 53) - 1)) as f64,
        T::U8 | T::U16 | T::U32 | T::U64 | T::Bool => bits as f64,
    }
}

fn capture_record(info: &program::CaptureInfo, r: &game_sites::capture::Record) -> serde_json::Value {
    let values: Vec<f64> = info.types.iter().zip(r.values()).map(|(t, b)| capture_number(*t, *b)).collect();
    serde_json::json!({ "values": values, "text": String::from_utf8_lossy(r.text()) })
}

/// A running mod's snapshot: its cell, its layout and the words it published last (the next publish starts from
/// them, so a mod publishes only what changed).
struct Snap {
    id: snapshot::SnapshotId,
    /// The cell's claim: let go once the mod has stopped and no program reading it is left (each published program
    /// of the mod's rules holds it, and goes only once no hit runs it).
    hold: Arc<SnapHold>,
    layout: snapshot::Layout,
    words: Vec<u64>,
}

/// A snapshot cell's claim, released when the last holder lets go.
struct SnapHold(snapshot::SnapshotId);

impl Drop for SnapHold {
    fn drop(&mut self) {
        snapshot::release(self.0);
    }
}

/// One field of a `publish` set into a snapshot's words, as its type keeps it: `Err` with why the value is not one.
fn snap_set(f: &snapshot::Field, v: &serde_json::Value, words: &mut [u64]) -> Result<(), String> {
    let one = |v: &serde_json::Value| -> Result<u64, String> {
        match (f.ty, v) {
            (snapshot::SnapType::Bool, serde_json::Value::Bool(b)) => Ok(u64::from(*b)),
            (t, serde_json::Value::Number(n)) if t != snapshot::SnapType::Bool => {
                n.as_f64().and_then(|x| t.word(x)).ok_or_else(|| format!("{}: {n} is not a {} value", f.name, t.name()))
            }
            (t, _) => Err(format!("{}: a {} value", f.name, t.name())),
        }
    };
    let Some(slot) = words.get_mut(f.at..f.at + f.len) else { return Err(format!("{}: past the snapshot", f.name)) };
    if !f.table {
        slot[0] = one(v)?;
        return Ok(());
    }
    let serde_json::Value::Array(a) = v else {
        return Err(format!("{}: a table of {} {} values, as an array", f.name, f.len, f.ty.name()));
    };
    if a.len() > f.len {
        return Err(format!("{}: {} values, past the table's {}", f.name, a.len(), f.len));
    }
    for (w, x) in slot.iter_mut().zip(a) {
        *w = one(x)?;
    }
    Ok(())
}

impl HooksService {
    /// The list's functions to call.
    pub(super) fn functions(&self) -> &[Function] {
        &self.functions
    }

    /// Whether this is the first call a mod makes of a function.
    pub(super) fn first_call(&mut self, id: &ModId, name: &str) -> bool {
        self.called.insert((id.clone(), name.to_owned()))
    }

    /// The rows read, the table the hooks see made from them (once).
    fn install(&mut self, rows: Vec<Row>) {
        let mut first = vec![None; modsite::SLOTS];
        for (i, r) in rows.iter().enumerate() {
            if let Some(s) = r.slot.filter(|_| r.built()) {
                first[s as usize].get_or_insert(i);
            }
        }
        let views = rows
            .iter()
            .map(|r| View {
                owner: r.owner.clone(),
                name: r.name.clone(),
                engine: r.engine.clone(),
                worker: r.worker,
                data: r.shape == Shape::Data,
                answers: r.answers,
                args: r.args.iter().map(|(a, _)| *a).collect(),
            })
            .collect();
        let _ = self.shared.table.set(Table { views, first });
        self.rows = rows;
    }

    /// Row `i`'s handler added to its game site's chain, at `order` (the mods' place, then the load order).
    fn engine_hook(&mut self, i: usize, order: i32) -> ApiResult<()> {
        let r = &mut self.rows[i];
        if r.handle.is_some() {
            return Ok(());
        }
        let Some(site) = SiteId::by_name(&r.engine) else {
            return Err(ApiError::limit(format!("the game's site {} is not one of this Longshot's", r.engine)));
        };
        let shared = Arc::clone(&self.shared);
        let handler = Handler::Shared(Arc::new(move |cx: &mut SiteCx<'_, '_>| engine_visit(&shared, i, cx)));
        match chain::add(site, order, handler) {
            Ok(h) => {
                r.handle = Some(h);
                Ok(())
            }
            Err(e @ SiteError::Outcome(_)) => {
                // (never hooked: listed with the chain's note)
                r.refused = true;
                r.note = e.to_string();
                let name = r.name.clone();
                Err(Services::row_unknown(Some(&*r), &name))
            }
            Err(e) => Err(ApiError::limit(format!("the game's site {} takes no more handlers ({e})", r.engine))),
        }
    }

    /// Row `i`'s handler taken off its game site's chain (its guard kept until the grace period is over).
    fn engine_unhook(&mut self, i: usize) {
        let r = &mut self.rows[i];
        if let Some(h) = r.handle.take()
            && let Some(g) = chain::remove_retired(h)
        {
            r.retired.push(g);
        }
    }

    fn slot_listened(&self, slot: u32) -> bool {
        self.rows.iter().any(|r| r.slot == Some(slot) && !r.listeners.is_empty())
    }

    /// A row with no listener left: its slot off with its chain's last, its handler off its game site.
    fn row_idle(&mut self, i: usize) {
        if !self.rows[i].listeners.is_empty() {
            return;
        }
        if let Some(s) = self.rows[i].slot
            && !self.slot_listened(s)
        {
            modsite::enable(s, false);
        }
        self.engine_unhook(i);
    }
}

fn arg_type(t: &str) -> Option<ArgType> {
    Some(match t {
        "ptr" => ArgType::Ptr,
        "u64" => ArgType::U64,
        "i64" => ArgType::I64,
        "u32" => ArgType::U32,
        "i32" => ArgType::I32,
        "u16" => ArgType::U16,
        "i16" => ArgType::I16,
        "u8" => ArgType::U8,
        "i8" => ArgType::I8,
        "bool" => ArgType::Bool,
        "f32" => ArgType::F32,
        "f64" => ArgType::F64,
        _ => return None,
    })
}

/// `"x19:ptr:anim"`: its register, number, type and name; `None` when it is not one the build allows.
pub(super) fn parse_arg(s: &str) -> Option<(Arg, String)> {
    let mut it = s.split(':');
    let (reg, ty, name) = (it.next()?, it.next()?, it.next()?);
    if it.next().is_some() {
        return None;
    }
    let r = reg.as_bytes().first().copied().filter(u8::is_ascii)?;
    // (after an ASCII first byte: a slice at 1 is on a character's edge)
    let num = &reg[1..];
    if !b"xwsd".contains(&r) || num.is_empty() || num.len() > 2 || !num.bytes().all(|c| c.is_ascii_digit()) {
        return None;
    }
    let n: u8 = num.parse().ok()?;
    let allowed: &[&str] = match r {
        b'x' => &["ptr", "u64", "i64"],
        b'w' => &["u32", "i32", "u16", "i16", "u8", "i8", "bool"],
        b's' => &["f32"],
        _ => &["f64"],
    };
    if !allowed.contains(&ty) || n > if matches!(r, b'x' | b'w') { 30 } else { 31 } {
        return None;
    }
    if name.len() > site_table::LISTED_ARG_MAX
        || !name.starts_with(|c: char| c.is_ascii_lowercase())
        || !name.chars().all(|c| c.is_ascii_alphanumeric())
    {
        return None;
    }
    Some((Arg { reg: r, n, ty: arg_type(ty)? }, name.to_owned()))
}

/// One line of the list (tab-separated: 11 fields in format 1, 12 with the engine column in format 2).
fn parse_line(line: &str, format: u8) -> Option<Row> {
    let f: Vec<&str> = line.split('\t').collect();
    let want = if format >= 2 { 12 } else { 11 };
    if f.len() != want {
        return None;
    }
    let note = f[want - 1];
    let engine = if want == 12 { f[10] } else { "-" };
    if f[0].is_empty()
        || f[0].len() >= 160
        || f[1].len() >= 80
        || f[2].is_empty()
        || f[2].len() >= 64
        || engine.len() >= 64
    {
        return None;
    }
    let mut r = Row {
        owner: f[0].into(),
        hash: f[1].into(),
        name: f[2].into(),
        slot: None,
        engine: String::new(),
        worker: false,
        shape: Shape::Event,
        answers: false,
        allow: false,
        args: Arc::from([]),
        rule_args: Vec::new(),
        arg_index: Arc::from([]),
        note: note.into(),
        refused: false,
        place: 0,
        chain: 0,
        listeners: Vec::new(),
        handle: None,
        retired: Vec::new(),
    };
    if r.name == "*" {
        return Some(r);
    }
    if f[3] != "-" {
        let s: u32 = f[3].parse().ok()?;
        if s as usize >= modsite::SLOTS {
            return None;
        }
        r.slot = Some(s);
    }
    if engine != "-" {
        if r.slot.is_some() || engine.is_empty() {
            return None;
        }
        r.engine = engine.into();
    }
    r.worker = match f[4] {
        "serial" => false,
        "worker" => true,
        _ => return None,
    };
    r.shape = match f[5] {
        "event" => Shape::Event,
        "filter" => Shape::Filter,
        "data" => Shape::Data,
        _ => return None,
    };
    if !r.engine.is_empty() && r.shape == Shape::Data {
        return None;
    }
    r.answers = f[7] == "1" || f[6] == "branch" || f[6] == "allow";
    r.allow = f[6] == "allow";
    if (r.shape == Shape::Data) != (f[8] == "mul_f32" || f[8] == "scale_f32") || (r.shape != Shape::Data && f[8] != "-")
    {
        return None;
    }
    if r.worker && (r.shape == Shape::Filter || (r.shape == Shape::Event && r.answers)) {
        return None;
    }
    if f[9] != "-" {
        let mut args = Vec::new();
        for a in f[9].split(',') {
            if args.len() >= modsite::ARGS {
                return None;
            }
            args.push(parse_arg(a)?);
            r.rule_args.push(site_table::Arg::parse(a).ok()?);
        }
        r.args = args.into();
    }
    r.arg_index = (0..r.args.len()).collect();
    // (one of the game's sites: one this Longshot has, and not an outcome site, whose answer only its engine callback
    // gives; else listed with why and never hooked)
    if !r.engine.is_empty() {
        let why = match SiteId::by_name(&r.engine) {
            None => Some(format!("this Longshot has no hook site {}", r.engine)),
            Some(s) if s.is_outcome() => Some(SiteError::Outcome(s.name()).to_string()),
            Some(_) => None,
        };
        if let Some(why) = why {
            r.refused = true;
            r.note = why;
        }
    }
    Some(r)
}

/// The rows of a list, the slots' arguments joined (a row that cannot join its slot is left out).
fn read_list(text: &str) -> Option<(Vec<Row>, usize)> {
    let format = if text.starts_with("# mod_sites.txt 1:") {
        1
    } else if text.starts_with("# mod_sites.txt 2:") {
        2
    } else {
        return None;
    };
    let mut rows = Vec::new();
    let mut bad = 0;
    for line in text.lines().skip(1) {
        if line.is_empty() || line.starts_with('#') || calls::is_function_line(line) {
            continue;
        }
        match parse_line(line, format) {
            Some(r) if rows.len() < HOOKS_ROWS => rows.push(r),
            _ => bad += 1,
        }
    }
    let mut slot_args: Vec<Vec<Arg>> = vec![Vec::new(); modsite::SLOTS];
    let mut first: Vec<Option<usize>> = vec![None; modsite::SLOTS];
    for i in 0..rows.len() {
        let Some(s) = rows[i].slot.map(|s| s as usize) else { continue };
        let ok = (|| {
            if let Some(f) = first[s] {
                let (a, b) = (&rows[f], &rows[i]);
                if a.worker != b.worker
                    || a.answers != b.answers
                    || a.allow != b.allow
                    || a.shape == Shape::Data
                    || b.shape == Shape::Data
                {
                    return false;
                }
            }
            let mut idx = Vec::new();
            for (a, _) in rows[i].args.iter() {
                let gp = matches!(a.reg, b'x' | b'w');
                let k = slot_args[s].iter().position(|x| matches!(x.reg, b'x' | b'w') == gp && x.n == a.n);
                match k {
                    Some(k) if slot_args[s][k].reg != a.reg || slot_args[s][k].ty != a.ty => return false,
                    Some(k) => idx.push(k),
                    None if slot_args[s].len() >= modsite::ARGS => return false,
                    None => {
                        slot_args[s].push(*a);
                        idx.push(slot_args[s].len() - 1);
                    }
                }
            }
            rows[i].arg_index = idx.into();
            true
        })();
        if ok {
            first[s].get_or_insert(i);
        } else {
            rows[i].slot = None;
            rows[i].note = "the build's list gives its slot to a site of another form".into();
            bad += 1;
        }
    }
    for (s, args) in slot_args.iter().enumerate() {
        if let Some(f) = first[s] {
            let _ = modsite::define(s as u32, args);
            modsite::set_unanswered(s as u32, i32::from(rows[f].allow));
        }
    }
    // (the places in each chain: a slot's rows, or the rows of one of the game's sites, in the list's order)
    for i in 0..rows.len() {
        if !rows[i].built() || rows[i].place != 0 {
            continue;
        }
        let same =
            |a: &Row, b: &Row| b.built() && if a.slot.is_some() { a.slot == b.slot } else { a.engine == b.engine };
        let members: Vec<usize> = (i..rows.len()).filter(|&k| same(&rows[i], &rows[k])).collect();
        let chain = members.len();
        for (p, k) in members.into_iter().enumerate() {
            rows[k].place = p + 1;
            rows[k].chain = chain;
        }
    }
    Some((rows, bad))
}

/// A visit's argument as a script's value: a pointer a number, a 64-bit integer as text (a BigInt's digits), a float
/// a number, a bool a boolean.
pub(super) fn arg_value(ty: ArgType, v: u64) -> Value {
    match ty {
        ArgType::Ptr => Value::Int((v & ((1 << 53) - 1)) as i64),
        ArgType::U64 => Value::String(v.to_string()),
        ArgType::I64 => Value::String((v as i64).to_string()),
        ArgType::U32 | ArgType::U16 | ArgType::U8 => Value::Int(v as i64),
        ArgType::I32 | ArgType::I16 | ArgType::I8 => Value::Int(v as i64),
        ArgType::Bool => Value::Bool(v != 0),
        ArgType::F32 => Value::Number(f64::from(f32::from_bits(v as u32))),
        ArgType::F64 => Value::Number(f64::from_bits(v)),
    }
}

/// A row's named arguments of a visit, as a record.
fn args_record(args: &[(Arg, String)], arg_index: &[usize], v: &Visit) -> Value {
    Value::Record(
        args.iter()
            .zip(arg_index)
            .map(|((a, name), &k)| (name.clone(), arg_value(a.ty, v.v.get(k).copied().unwrap_or(0))))
            .collect(),
    )
}

/// A script's value back as its type's register bits: `None` when it is not of the type (a 64-bit integer is its
/// decimal text; a float finite; an integer whole and in its type's range).
pub(super) fn arg_bits(ty: ArgType, v: &Value) -> Option<u64> {
    let (lo, hi): (i64, i64) = match ty {
        ArgType::Bool => return if let Value::Bool(b) = v { Some(u64::from(*b)) } else { None },
        ArgType::U64 => return if let Value::String(s) = v { s.parse::<u64>().ok() } else { None },
        ArgType::I64 => return if let Value::String(s) = v { s.parse::<i64>().ok().map(|i| i as u64) } else { None },
        ArgType::F32 | ArgType::F64 => {
            let d = match v {
                Value::Int(i) => *i as f64,
                Value::Number(n) if n.is_finite() => *n,
                _ => return None,
            };
            return Some(if ty == ArgType::F64 { d.to_bits() } else { u64::from((d as f32).to_bits()) });
        }
        ArgType::Ptr => (0, (1 << 53) - 1),
        ArgType::U32 => (0, i64::from(u32::MAX)),
        ArgType::I32 => (i64::from(i32::MIN), i64::from(i32::MAX)),
        ArgType::U16 => (0, i64::from(u16::MAX)),
        ArgType::I16 => (i64::from(i16::MIN), i64::from(i16::MAX)),
        ArgType::U8 => (0, i64::from(u8::MAX)),
        ArgType::I8 => (i64::from(i8::MIN), i64::from(i8::MAX)),
    };
    let i = match v {
        Value::Int(i) => *i,
        Value::Number(n) if n.is_finite() && n.fract() == 0.0 && n.abs() < 9.3e18 => *n as i64,
        _ => return None,
    };
    (lo..=hi).contains(&i).then_some(i as u64)
}

/// A filter's draft read back over the visit's values: each of the row's arguments, of its type. Why not, naming the
/// field, when one is missing or of another type (then nothing is written back).
fn draft_back(args: &[(Arg, String)], arg_index: &[usize], draft: &Value, visit: &Visit) -> Result<Visit, String> {
    let Value::Record(fields) = draft else { return Err("its draft is not an object".into()) };
    let mut out = *visit;
    for ((a, name), &k) in args.iter().zip(arg_index) {
        let Some((_, v)) = fields.iter().find(|(n, _)| n == name) else {
            return Err(format!("its draft's {name} is missing"));
        };
        if k >= visit.nargs {
            continue;
        }
        out.v[k] = arg_bits(a.ty, v).ok_or_else(|| format!("its draft's {name} is not a {}", type_name(a.ty)))?;
    }
    Ok(out)
}

pub(super) fn type_name(ty: ArgType) -> &'static str {
    match ty {
        ArgType::Ptr => "pointer (a whole number from 0 to 2^53 - 1)",
        ArgType::U64 => "u64 (its decimal digits, as a string)",
        ArgType::I64 => "i64 (its decimal digits, as a string)",
        ArgType::U32 => "u32",
        ArgType::I32 => "i32",
        ArgType::U16 => "u16",
        ArgType::I16 => "i16",
        ArgType::U8 => "u8",
        ArgType::I8 => "i8",
        ArgType::Bool => "boolean",
        ArgType::F32 | ArgType::F64 => "finite number",
    }
}

impl Services {
    /// The build's list of the mods' sites and functions read (once; `mod_sites.txt` in the game folder): how many
    /// lines it kept.
    pub fn sites_read(&self, path: &std::path::Path) -> usize {
        let mut h = self.hooks.borrow_mut();
        if h.read {
            return h.rows.len() + h.functions.len();
        }
        h.read = true;
        let Ok(bytes) = self.disk.read(path, HOOKS_LIST_MAX) else { return 0 };
        let text = String::from_utf8_lossy(&bytes);
        let Some((rows, bad)) = read_list(&text) else {
            host_sys::log::warn(&format!(
                "mods: {} is not a list this Longshot reads: no mod's own sites are used",
                path.display()
            ));
            return 0;
        };
        let mut bad = bad;
        // (every function of the list, which its size bounds: one left out would fail its mod's calls after the
        // loader had started it)
        for line in text.lines().skip(1).filter(|l| calls::is_function_line(l)) {
            match calls::parse_function_line(line) {
                Some(f) => h.functions.push(f),
                None => bad += 1,
            }
        }
        if bad > 0 {
            host_sys::log::warn(&format!("mods: {}: {bad} line(s) left out (not the build's format)", path.display()));
        }
        h.install(rows);
        h.rows.len() + h.functions.len()
    }

    /// Whether a mod's sites are built for its code now (its code's hash): `Err` with why it waits.
    pub fn sites_built(&self, id: &str, hash: &str) -> Result<(), String> {
        let h = self.hooks.borrow();
        let mine: Vec<&Row> = h.rows.iter().filter(|r| r.owner == id).collect();
        let functions: Vec<&Function> = h.functions.iter().filter(|f| f.owner == id).collect();
        let none = mine.is_empty() && functions.is_empty();
        let old = mine.iter().any(|r| r.hash != hash) || functions.iter().any(|f| f.hash != hash);
        if let Some(left) = mine.iter().find(|r| r.name == "*")
            && !old
        {
            return Err(format!(
                "waits for a build: the last build left its sites out ({})",
                if left.note.is_empty() { "not taken" } else { &left.note }
            ));
        }
        if none || old {
            return Err(format!(
                "waits for a build: the game is not built with {} sites yet (Restart to apply in the Mods tab builds it)",
                if none { "its" } else { "its new" }
            ));
        }
        let missing = mine
            .iter()
            .find(|r| r.name != "*" && !r.built())
            .map(|r| &r.note)
            .or_else(|| functions.iter().find(|f| f.address.is_none()).map(|f| &f.note));
        if let Some(note) = missing {
            return Err(format!(
                "not available for your game version: {}",
                if note.is_empty() { "its sites were not found" } else { note }
            ));
        }
        Ok(())
    }

    /// A mod's first clash at its sites (two mods answering at one point, or its answer over the game's own), for
    /// its Mods tab row: "Both A and B answer at the site gate: B's answer is used".
    #[must_use]
    pub fn sites_note(&self, id: &str) -> Option<String> {
        let shared = Arc::clone(&self.hooks.borrow().shared);
        let c = shared.clashes.lock().unwrap_or_else(PoisonError::into_inner);
        c.notes.iter().find(|(m, _)| m == id).map(|(_, t)| t.clone())
    }

    fn hook_drop(&self, id: &ModId, site: &str, cb: CallbackId) {
        let mut h = self.hooks.borrow_mut();
        let Some(i) = h.rows.iter().position(|r| r.owner == id.as_str() && r.name == site) else { return };
        h.rows[i].listeners.retain(|(m, c)| !(m == id && *c == cb));
        h.row_idle(i);
    }

    /// A serial site's visit told in place, on the main thread between two phases (the token `phase::in_place`
    /// lent; the host's [`InPlace`] calls it): `row`'s listeners, and for a slot every row of its chain in turn, each
    /// filter seeing the arguments as the one before left them and the answer so far. The site's answer, and whether
    /// `visit`'s values are to be written back.
    pub fn visit_now(
        &mut self,
        main: &MainThread,
        scripts: &mut dyn ScriptHost,
        row: usize,
        visit: &mut HookVisit,
    ) -> Answer {
        let (chain, shared) = {
            let h = self.hooks.get_mut();
            let chain: Vec<Told> = match h.rows.get(row) {
                None => Vec::new(),
                Some(r) => match r.slot {
                    Some(s) => h
                        .rows
                        .iter()
                        .enumerate()
                        .filter(|(_, x)| x.slot == Some(s) && !x.listeners.is_empty())
                        .map(|(i, x)| Told::of(i, x))
                        .collect(),
                    None => vec![Told::of(row, r)],
                },
            };
            (chain, Arc::clone(&h.shared))
        };
        for r in &chain {
            let i = &r.i;
            let before = visit.given;
            let mut at = String::new();
            for (m, cb) in &r.listeners {
                if !self.runs(m) || !scripts.callback_live(m, *cb) {
                    continue;
                }
                if at.is_empty() {
                    at = format!("longshot/hooks listener of site {}", r.name);
                }
                let args = args_record(&r.args, &r.arg_index, &visit.visit);
                if r.shape != Shape::Filter {
                    let _ = scripts.call_kept(main, self, m, *cb, &[args, Value::Bool(visit.answer)], &at);
                    continue;
                }
                let Some((draft, answer)) = scripts.hook_filter(main, self, m, *cb, args, visit.answer, &at) else {
                    continue;
                };
                match draft_back(&r.args, &r.arg_index, &draft, &visit.visit) {
                    Ok(v) => {
                        visit.visit = v;
                        visit.wrote = true;
                        if r.answers
                            && let Some(a) = answer
                        {
                            visit.answer = a;
                            visit.given = Some(*i);
                        }
                    }
                    Err(why) => scripts.fault_mod(main, m, &at, &format!("{why}: nothing is written back")),
                }
            }
            if let (Some(b), Some(by)) = (before, visit.given)
                && b != by
            {
                shared.clash(b, Some(by));
            }
        }
        Answer { answer: i32::from(visit.answer), given: visit.given.is_some(), write_back: visit.wrote }
    }

    /// The visits recorded since the last frame told to their sites' listeners (after the actors' events).
    pub(crate) fn hooks_step(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost) {
        self.hooks_frame_stats();
        let shared = Arc::clone(&self.hooks.get_mut().shared);
        let (visits, lost) = {
            let mut ring = shared.ring.lock().unwrap_or_else(PoisonError::into_inner);
            (std::mem::take(&mut ring.visits), std::mem::take(&mut ring.dropped))
        };
        let missed = shared.missed.swap(0, Ordering::Relaxed);
        if missed > 0 {
            host_sys::log::debug(&format!(
                "mod runtime: the mods' serial sites were reached {missed} times while a script ran: not told"
            ));
        }
        self.hooks.get_mut().rows.iter_mut().for_each(|r| r.retired.retain(|g| !g.passed()));
        let any = self.hooks.get_mut().rows.iter().any(|r| !r.listeners.is_empty());
        if !any {
            return;
        }
        for (row, v) in visits {
            let rows: Vec<Told> = {
                let h = self.hooks.get_mut();
                match row {
                    Some(i) => h.rows.get(i).map(|r| Told::of(i, r)).into_iter().collect(),
                    None => h
                        .rows
                        .iter()
                        .enumerate()
                        .filter(|(_, r)| r.slot == Some(v.slot) && !r.listeners.is_empty())
                        .map(|(i, r)| Told::of(i, r))
                        .collect(),
                }
            };
            for r in rows {
                // (made once a row, and only when a listener of it is there to be told)
                let mut told: Option<(Value, String)> = None;
                for (m, cb) in &r.listeners {
                    if self.runs(m) && scripts.callback_live(m, *cb) {
                        let (args, at) = told.get_or_insert_with(|| {
                            (
                                args_record(&r.args, &r.arg_index, &v),
                                format!("longshot/hooks listener of site {}", r.name),
                            )
                        });
                        let _ = scripts.call_kept(main, self, m, *cb, &[args.clone(), Value::Bool(false)], at);
                    }
                }
            }
        }
        let now = host_sys::time::now_ns();
        let h = self.hooks.get_mut();
        if lost > 0 && now - h.told_lost > 10_000_000_000 {
            h.told_lost = now;
            host_sys::log::warn(&format!(
                "mod runtime: the mods' sites were reached more than {HOOKS_RING} times in a frame: {lost} visits were not told"
            ));
        }
        // (listeners whose subscription ended let go: their slots off, their handlers on the game's sites taken off)
        let ended: Vec<(ModId, String, CallbackId)> = h
            .rows
            .iter()
            .flat_map(|r| r.listeners.iter().map(move |(m, c)| (m.clone(), r.name.clone(), *c)))
            .filter(|(m, _, c)| !scripts.callback_live(m, *c))
            .collect();
        for (m, site, c) in ended {
            self.hook_drop(&m, &site, c);
        }
    }

    /// A starting mod's snapshot cell claimed, when its `mod.toml` declares a snapshot: zeros until it publishes.
    pub(crate) fn hooks_starting(&mut self, id: &ModId, m: &crate::manifest::ModManifest) {
        let h = self.hooks.get_mut();
        // (its cell let go once no program of its rules is left to read it)
        drop(h.snaps.remove(id));
        if m.snapshot.is_empty() {
            return;
        }
        match snapshot::claim(m.snapshot.words()) {
            Some(cell) => {
                let words = vec![0; m.snapshot.words()];
                h.snaps.insert(
                    id.clone(),
                    Snap { id: cell, hold: Arc::new(SnapHold(cell)), layout: m.snapshot.clone(), words },
                );
            }
            None => host_sys::log::warn(&format!(
                "mods: {id}: {} mods hold a snapshot already: its rules and handlers read none",
                snapshot::CELLS
            )),
        }
    }

    /// One frame of the sites' hits and time: the sites the mods' rows and rules use followed, each one's last frame
    /// measured, and a site over budget said once in the log while it stays over.
    fn hooks_frame_stats(&mut self) {
        let h = self.hooks.get_mut();
        let mut at: Vec<Counted> = h.rows.iter().filter_map(Row::counted).collect();
        at.extend(h.programs.keys().map(|&i| Counted::Site(i)));
        at.extend(h.handlers.values().flat_map(|(rt, _)| rt.sites()).map(|s| Counted::Site(s.index())));
        at.sort_unstable();
        at.dedup();
        h.frames.follow(at);
        let rows = &h.rows;
        h.frames.step(|c, f| {
            let name = match c {
                Counted::Site(i) => SiteId::all().nth(i).map_or_else(String::new, |s| s.name().to_owned()),
                Counted::Slot(s) => rows
                    .iter()
                    .filter(|r| r.slot == Some(s as u32))
                    .map(|r| format!("{}'s {}", r.owner, r.name))
                    .collect::<Vec<_>>()
                    .join(", "),
            };
            host_sys::log::warn(&format!(
                "mods: the site {name} has taken {} us a frame for {} frames, past its {} us budget ({} hits a frame)",
                f.ns / 1000,
                stats::OVER_FRAMES,
                stats::BUDGET_NS / 1000,
                f.hits
            ));
        });
    }

    /// Each site a running mod uses (its rows', then its rules' not among them) with its last frame's hits and time:
    /// `(name, the game's site it is at or "", its last frame)`.
    pub(crate) fn hooks_site_stats(&self, id: &ModId) -> Vec<(String, String, stats::Frame)> {
        let h = self.hooks.borrow();
        let mut out: Vec<(String, String, stats::Frame)> = h
            .rows
            .iter()
            .filter(|r| r.owner == id.as_str() && r.name != "*")
            .map(|r| (r.name.clone(), r.engine.clone(), r.counted().map(|c| h.frames.frame(c)).unwrap_or_default()))
            .collect();
        let mut used: Vec<SiteId> =
            h.rules.get(id).map(|r| r.compiled.iter().filter_map(|c| c.site()).collect()).unwrap_or_default();
        used.extend(h.handlers.get(id).map(|(rt, _)| rt.sites()).unwrap_or_default());
        {
            for s in used {
                if !out.iter().any(|(n, e, _)| n == s.name() || e == s.name()) {
                    out.push((s.name().to_owned(), s.name().to_owned(), h.frames.frame(Counted::Site(s.index()))));
                }
            }
        }
        out
    }

    /// A starting mod's rules: its `rules.toml` read (when its folder has one), checked against their sites and its
    /// snapshot, and put in their sites' chains. `Err` with what is wrong (the mod does not start).
    pub fn rules_start(&self, id: &ModId) -> Result<(), String> {
        let text = match self.mod_file(id, site_table::rules::FILE, site_table::rules::TEXT_BYTES) {
            Ok(b) => String::from_utf8(b).map_err(|_| format!("{}: not UTF-8 text", site_table::rules::FILE))?,
            Err(_) => return Ok(()),
        };
        self.rules_set(id, &text).map_err(|e| format!("{}: {e}", site_table::rules::FILE))
    }

    /// A mod's rules made `text`'s (empty: none), each checked against its site, its snapshot and the mod's grants,
    /// and every site's program made again. On a fault nothing changes.
    fn rules_set(&self, id: &ModId, text: &str) -> Result<(), String> {
        let defs = if text.trim().is_empty() { Vec::new() } else { site_table::rules::parse(text)? };
        let (layout, snap) = {
            let h = self.hooks.borrow();
            match h.snaps.get(id) {
                Some(s) => (s.layout.clone(), Some(s.id)),
                None => (snapshot::Layout::default(), None),
            }
        };
        let own = self.own_sites(id);
        let mut mine = ModRules::default();
        for (i, d) in defs.iter().enumerate() {
            let c = self
                .own_rule(id, d)
                .and_then(|alias| match alias {
                    Some(engine) => {
                        let d = site_table::rules::RuleDef { site: engine, ..d.clone() };
                        program::compile(id.as_str(), &d, &layout, snap)
                    }
                    None => program::compile_own(id.as_str(), d, &own, &layout, snap),
                })
                .map_err(|e| format!("rule {} (site {}): {e}", i + 1, d.site))?;
            let need = c.tier().permission();
            if !self.holds(id, need) {
                return Err(format!("rule {} (site {}) needs {need}, which the mod does not hold", i + 1, d.site));
            }
            if let site_table::rules::Action::Capture { name, .. } = &d.action {
                if mine.captures.iter().any(|x| &x.name == name) {
                    return Err(format!("rule {}: the capture {name} is named twice", i + 1));
                }
                if let Some(info) = c.capture(name) {
                    mine.captures.push(info);
                }
            }
            mine.compiled.push(Arc::new(c));
        }
        let before = {
            let mut h = self.hooks.borrow_mut();
            if mine.compiled.is_empty() { h.rules.remove(id) } else { h.rules.insert(id.clone(), mine) }
        };
        // (a publish that refuses builds no program and changes nothing: the mod's rules before are put back, so a
        // later publish never runs the refused ones)
        self.rules_publish().inspect_err(|_| {
            let mut h = self.hooks.borrow_mut();
            match before {
                Some(b) => {
                    h.rules.insert(id.clone(), b);
                }
                None => {
                    h.rules.remove(id);
                }
            }
        })
    }

    /// The mod's own sites a rule can name: its rows the build placed in a slot (not a data rule's), as `sites.toml`
    /// names them.
    fn own_sites(&self, id: &ModId) -> Vec<program::OwnSite> {
        let h = self.hooks.borrow();
        h.rows
            .iter()
            .filter(|r| r.owner == id.as_str() && r.built() && r.shape != Shape::Data)
            .filter_map(|r| {
                Some(program::OwnSite {
                    name: r.name.clone(),
                    slot: r.slot?,
                    args: r.rule_args.clone(),
                    serial: !r.worker,
                    answers: r.answers,
                })
            })
            .collect()
    }

    /// What a rule's site is among the mod's own `sites.toml` entries: `Ok(Some(engine))` for a row that hooks one
    /// of the game's sites by name (the rule is that site's), `Ok(None)` for a slot of its own or no row of its own
    /// (one of the game's sites), `Err` for a site the rule cannot have (not built, a data rule, a function).
    fn own_rule(&self, id: &ModId, d: &site_table::rules::RuleDef) -> Result<Option<String>, String> {
        let h = self.hooks.borrow();
        if let Some(r) = h.rows.iter().find(|r| r.owner == id.as_str() && r.name == d.site) {
            if !r.built() {
                return Err(format!(
                    "the game was not built with the mod's site {}: {}",
                    r.name,
                    if r.note.is_empty() { "it did not resolve" } else { &r.note }
                ));
            }
            if r.shape == Shape::Data {
                return Err(format!(
                    "the site {} is a data rule: its slot applies the value setValue sets, and takes no rules",
                    r.name
                ));
            }
            return Ok((!r.engine.is_empty()).then(|| r.engine.clone()));
        }
        if h.functions.iter().any(|f| f.owner == id.as_str() && f.name == d.site) {
            return Err(format!(
                "{} is a function of the mod's sites.toml (called with hooks.call), not a hook site",
                d.site
            ));
        }
        Ok(None)
    }

    /// A starting mod's handlers: its `src/sites.ts` read (when its folder has one), made a site runtime by the
    /// script host, and put in their sites' chains. A handler at the game's site needs `hooks.change`, at a site of
    /// the mod's own `hooks.unsafe`; fields are the handlers' only with `hooks.unsafe`. `Err` with what is wrong (the mod
    /// does not start).
    pub fn handlers_start(&self, id: &ModId, scripts: &mut dyn ScriptHost) -> Result<(), String> {
        const FILE: &str = "src/sites.ts";
        let Ok(bytes) = self.mod_file(id, FILE, 256 << 10) else { return Ok(()) };
        let source = String::from_utf8(bytes).map_err(|_| format!("{FILE}: not UTF-8 text"))?;
        let (layout, snap) = {
            let h = self.hooks.borrow();
            match h.snaps.get(id) {
                Some(s) => (s.layout.clone(), Some(s.id)),
                None => (snapshot::Layout::default(), None),
            }
        };
        let fields = self.holds_p(id, Permission::HooksUnsafe);
        let rt = scripts.site_runtime(SiteCode { id: id.clone(), source, layout, snap, fields })?;
        let sites = rt.sites();
        for s in &sites {
            let owner = s.owner();
            let own = !owner.is_empty() && owner != site_table::CORE;
            if own && owner != id.as_str() {
                rt.retire();
                return Err(format!(
                    "{FILE}: the site {} is {owner}'s: a mod uses the game's sites and its own",
                    s.name()
                ));
            }
            let need = if own { "hooks.unsafe" } else { "hooks.change" };
            if !self.holds(id, need) {
                rt.retire();
                return Err(format!(
                    "{FILE}: a handler at the site {} needs {need}, which the mod does not hold",
                    s.name()
                ));
            }
        }
        let load = self.load_order.borrow().iter().position(|m| m == id).unwrap_or(0x7fff).min(0x7fff);
        let mut handles = Vec::new();
        for s in sites {
            let r = Arc::clone(&rt);
            let handler = Handler::Shared(Arc::new(move |cx: &mut SiteCx<'_, '_>| {
                r.hit(s, cx);
                cx.next()
            }));
            match chain::add(s, HANDLERS_PRIORITY + load as i32, handler) {
                Ok(h) => handles.push(h),
                Err(e) => {
                    for h in handles {
                        chain::remove(h);
                    }
                    rt.retire();
                    return Err(format!("{FILE}: the site {} takes no handler: {e}", s.name()));
                }
            }
        }
        self.hooks.borrow_mut().handlers.insert(id.clone(), (rt, handles));
        Ok(())
    }

    /// Every site's program made again from the running mods' rules, in load order, and swapped into its chain (the
    /// one before retired once no hit runs it). A kept field that no rule keeps any more gets the game's value back.
    fn rules_publish(&self) -> Result<(), String> {
        let order = Rc::clone(&self.load_order.borrow());
        let mut h = self.hooks.borrow_mut();
        let mut by_site: BTreeMap<program::At, (Vec<Arc<program::Compiled>>, Vec<&ModId>)> = BTreeMap::new();
        let ranked = h.rules.iter().map(|(m, r)| (order.iter().position(|o| o == m).unwrap_or(usize::MAX), m, r));
        let mut ranked: Vec<_> = ranked.collect();
        ranked.sort_by_key(|(at, m, _)| (*at, (*m).clone()));
        for (_, m, r) in ranked {
            for c in &r.compiled {
                let (rules, mods) = by_site.entry(c.at()).or_default();
                rules.push(Arc::clone(c));
                if !mods.contains(&m) {
                    mods.push(m);
                }
            }
        }
        let mut programs = Vec::new();
        for (at, (rules, mods)) in by_site {
            let mut p = program::Program::new(at, rules)?;
            // (a hit still running it after its mod stopped reads that mod's cell, never another mod's that took it)
            for m in mods {
                if let Some(s) = h.snaps.get(m) {
                    p.hold(Arc::clone(&s.hold) as Arc<dyn Send + Sync>);
                }
            }
            programs.push(Arc::new(p));
        }
        // (a field a rule kept gets the game's value back when its keep table's last program goes: once no hit runs
        // that program, game_sites::program's Drop)
        for (_, (handle, _)) in std::mem::take(&mut h.programs) {
            chain::remove(handle);
        }
        let slots_before: Vec<u32> = std::mem::take(&mut h.slot_programs).into_keys().collect();
        for p in programs {
            match p.at() {
                program::At::Slot(k) => {
                    modsite::set_program(k, Some(Arc::clone(&p)));
                    h.slot_programs.insert(k, p);
                }
                program::At::Site(site) => {
                    let run = Arc::clone(&p);
                    let handler = Handler::Shared(Arc::new(move |cx: &mut SiteCx<'_, '_>| run.run(cx)));
                    match chain::add(site, RULES_PRIORITY, handler) {
                        Ok(handle) => {
                            h.programs.insert(site.index(), (handle, p));
                        }
                        Err(e) => host_sys::log::warn(&format!(
                            "mods: the rules at the site {} are not run: {e}",
                            site.name()
                        )),
                    }
                }
            }
        }
        for k in slots_before {
            if !h.slot_programs.contains_key(&k) {
                modsite::set_program(k, None);
            }
        }
        Ok(())
    }

    /// A stopped mod's listeners let go (its rows' slots off, their handlers taken off the game's sites), its data
    /// rules set back to off, its rules taken out of their sites (a field they kept given the game's value back), and
    /// its snapshot cell let go.
    pub(crate) fn hooks_gone(&self, id: &ModId) {
        // (its handlers off their chains, each let go once no hit runs it; its interpreters freed by their threads)
        if let Some((rt, handles)) = self.hooks.borrow_mut().handlers.remove(id) {
            for h in handles {
                chain::remove(h);
            }
            rt.retire();
        }
        let had_rules = self.hooks.borrow_mut().rules.remove(id).is_some();
        if had_rules && let Err(e) = self.rules_publish() {
            host_sys::log::warn(&format!("mods: the rules left at their sites are not run: {e}"));
        }
        let mut h = self.hooks.borrow_mut();
        // (its cell let go once no program of its rules is left to read it: a hit still running one reads its own)
        drop(h.snaps.remove(id));
        for i in 0..h.rows.len() {
            let r = &mut h.rows[i];
            let had = !r.listeners.is_empty();
            r.listeners.retain(|(m, _)| m != id);
            if r.owner == id.as_str()
                && r.shape == Shape::Data
                && let Some(s) = r.slot
            {
                modsite::set_value(s, 0.0);
            }
            if had {
                h.row_idle(i);
            }
        }
    }

    fn row_unknown(r: Option<&Row>, site: &str) -> ApiError {
        let m = match r {
            Some(r) if !r.built() => format!(
                "the game was not built with site {site:?}: {}",
                if r.note.is_empty() { "it did not resolve" } else { &r.note }
            ),
            _ => format!(
                "no site {:?} in this game's build of the mod's sites.toml",
                site.chars().take(64).collect::<String>()
            ),
        };
        ApiError::new(ErrorClass::UnknownName, m)
    }

    /// The slots' handler set, and the host's in-place visits taken (at the first listener).
    fn hooks_handler(&self, h: &mut HooksService) {
        if h.handler_set {
            return;
        }
        h.handler_set = true;
        if let Some(ip) = self.hosts().in_place {
            let _ = h.shared.in_place.set(ip);
        }
        let shared = Arc::clone(&h.shared);
        modsite::set_handler(Some(Arc::new(move |v: &mut Visit, _g: &mut guest::GuestCtx<'_>| slot_visit(&shared, v))));
    }
}

impl HooksApi for Services {
    fn listen(&self, cx: &mut CallCx<'_>, site: &str, r#fn: CallbackId) -> ApiResult<()> {
        let mut h = self.hooks.borrow_mut();
        let Some(i) = h.rows.iter().position(|r| r.owner == cx.mod_id.as_str() && r.name == site) else {
            return Err(Self::row_unknown(None, site));
        };
        let r = &h.rows[i];
        if !r.built() {
            return Err(Self::row_unknown(Some(r), site));
        }
        if !self.holds(cx.mod_id, r.tier()) {
            return Err(ApiError::permission(r.tier()));
        }
        if r.shape == Shape::Data {
            return Err(ApiError::argument(format!(
                "site {:?} is a data rule: it has no listener (setValue sets what it applies)",
                r.name
            )));
        }
        if r.listeners.len() >= HOOKS_LISTENERS {
            return Err(ApiError::limit(format!(
                "site {:?} has {HOOKS_LISTENERS} listeners already, as many as a site takes (off() one first)",
                r.name
            )));
        }
        self.hooks_handler(&mut h);
        if !h.rows[i].engine.is_empty() {
            let load = self.load_order.borrow().iter().position(|m| m == cx.mod_id).unwrap_or(0xffff).min(0xffff);
            h.engine_hook(i, chain::order::MOD as i32 + load as i32)?;
        }
        h.rows[i].listeners.push((cx.mod_id.clone(), r#fn));
        if let Some(s) = h.rows[i].slot {
            modsite::enable(s, true);
        }
        Ok(())
    }

    fn sites(&self, cx: &mut CallCx<'_>) -> ApiResult<Vec<SiteInfo>> {
        let stats = self.hooks_site_stats(cx.mod_id);
        let of = |name: &str| stats.iter().find(|(n, _, _)| n == name).map(|(_, _, f)| *f).unwrap_or_default();
        let h = self.hooks.borrow();
        let mut out: Vec<SiteInfo> = h
            .rows
            .iter()
            .filter(|r| r.owner == cx.mod_id.as_str() && r.name != "*")
            .map(|r| {
                let b = r.built();
                SiteInfo {
                    name: r.name.clone(),
                    thread: if r.worker { SiteThread::Worker } else { SiteThread::Serial },
                    shape: match r.shape {
                        Shape::Event => SiteShape::Event,
                        Shape::Filter => SiteShape::Filter,
                        Shape::Data => SiteShape::Data,
                    },
                    built: b,
                    why: if b { String::new() } else { r.note.clone() },
                    engine: r.engine.clone(),
                    place: if b { r.place as i64 } else { 0 },
                    chain: if b { r.chain as i64 } else { 0 },
                    hits: i64::try_from(of(&r.name).hits).unwrap_or(i64::MAX),
                    time_us: of(&r.name).ns as f64 / 1000.0,
                    over_budget: of(&r.name).over_budget(),
                }
            })
            .collect();
        // (the sites its rules use that are no row of its own)
        for (name, engine, f) in &stats {
            if out.iter().any(|s| &s.name == name) {
                continue;
            }
            let serial = SiteId::by_name(engine).and_then(SiteId::form).is_some_and(|f| f.serial);
            out.push(SiteInfo {
                name: name.clone(),
                thread: if serial { SiteThread::Serial } else { SiteThread::Worker },
                shape: SiteShape::Data,
                built: true,
                why: String::new(),
                engine: engine.clone(),
                place: 0,
                chain: 0,
                hits: i64::try_from(f.hits).unwrap_or(i64::MAX),
                time_us: f.ns as f64 / 1000.0,
                over_budget: f.over_budget(),
            });
        }
        Ok(out)
    }

    fn publish(&self, cx: &mut CallCx<'_>, values: &Json) -> ApiResult<()> {
        let v = values.to_value()?;
        let serde_json::Value::Object(o) = v else {
            return Err(ApiError::argument("the values: an object of the snapshot's names and their values"));
        };
        let mut h = self.hooks.borrow_mut();
        let Some(s) = h.snaps.get_mut(cx.mod_id) else {
            return Err(ApiError::argument("its manifest (mod.toml) declares no snapshot (snapshot: names and types)"));
        };
        let mut words = s.words.clone();
        for (name, v) in &o {
            let Some(f) = s.layout.field(name) else {
                return Err(ApiError::argument(format!(
                    "the snapshot has no field {:?}",
                    name.chars().take(40).collect::<String>()
                )));
            };
            snap_set(f, v, &mut words).map_err(ApiError::argument)?;
        }
        if words != s.words {
            snapshot::publish(s.id, words.clone().into_boxed_slice());
            s.words = words;
        }
        Ok(())
    }

    fn set_rules(&self, cx: &mut CallCx<'_>, text: &str) -> ApiResult<()> {
        self.rules_set(cx.mod_id, text).map_err(ApiError::argument)
    }

    fn captures(&self, cx: &mut CallCx<'_>, name: &str) -> ApiResult<Json> {
        let h = self.hooks.borrow();
        let info = h.rules.get(cx.mod_id).and_then(|r| r.captures.iter().find(|c| c.name == name));
        let Some(info) = info else {
            return Err(ApiError::new(
                ErrorClass::UnknownName,
                format!("the mod's rules have no capture {:?}", name.chars().take(40).collect::<String>()),
            ));
        };
        let taken = info.buffer.take();
        Json::from_value(&serde_json::json!({
            "count": taken.count,
            "dropped": taken.dropped,
            "last": taken.last.as_ref().map(|r| capture_record(info, r)),
            "records": taken.records.iter().map(|r| capture_record(info, r)).collect::<Vec<_>>(),
        }))
    }

    fn call(&self, cx: &mut CallCx<'_>, name: &str, args: &Json, promise: Promise) -> ApiResult<()> {
        self.call_enqueue(cx, name, args, promise)
    }

    fn set_value(&self, cx: &mut CallCx<'_>, site: &str, value: f64) -> ApiResult<()> {
        let h = self.hooks.borrow();
        let r = h.rows.iter().find(|r| r.owner == cx.mod_id.as_str() && r.name == site);
        let Some(r) = r.filter(|r| r.built()) else { return Err(Self::row_unknown(r, site)) };
        if r.shape != Shape::Data {
            return Err(ApiError::argument(format!(
                "site {:?} is not a data rule (its sites.toml gives it no rule): listen() to it instead",
                r.name
            )));
        }
        if !(value > -3.4e38 && value < 3.4e38) {
            return Err(ApiError::argument(format!("the factor is a finite number a float holds, not {value}")));
        }
        if let Some(s) = r.slot {
            modsite::set_value(s, value as f32);
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn arguments_read_as_the_build_allows() {
        assert!(parse_arg("x19:ptr:anim").is_some());
        assert!(parse_arg("w2:bool:on").is_some());
        assert!(parse_arg("x2:bool:on").is_none(), "a bool is a w register's");
        assert!(parse_arg("s31:f32:k").is_some());
        assert!(parse_arg("x31:u64:k").is_none());
        assert!(parse_arg("x1:u64:Big").is_none(), "names start lower case");
    }

    #[test]
    fn a_list_is_read_and_its_slots_chained() {
        let text = "# mod_sites.txt 2: test\n\
            a/x\tsha256:1\tone\t3\tworker\tevent\tafter\t0\t-\tx0:ptr:p\t-\t\n\
            b/y\tsha256:2\ttwo\t3\tworker\tevent\tafter\t0\t-\tx0:ptr:q,w1:u32:n\t-\t\n\
            b/y\tsha256:2\tthree\t-\tworker\tevent\tafter\t0\t-\t-\t-\tnot found\n\
            bad line\n";
        let (rows, bad) = read_list(text).unwrap();
        assert_eq!((rows.len(), bad), (3, 1));
        assert_eq!((rows[0].place, rows[0].chain, rows[1].place), (1, 2, 2));
        assert_eq!(*rows[1].arg_index, [0, 1]);
        assert!(!rows[2].built());
    }

    #[test]
    fn a_rows_answer_is_read_from_its_form_and_a_slot_takes_one_form() {
        let text = "# mod_sites.txt 2: test\n\
            a/x\tsha256:1\tgate\t5\tserial\tfilter\tbranch\t0\t-\tw0:u32:n\t-\t\n\
            b/y\tsha256:2\tlook\t5\tserial\tevent\tafter\t0\t-\tw0:u32:n\t-\t\n";
        let (rows, bad) = read_list(text).unwrap();
        assert!(rows[0].answers && !rows[1].answers);
        assert_eq!(bad, 1, "a row that does not answer cannot join a slot whose first row does");
        assert!(!rows[1].built());
    }

    #[test]
    fn a_filters_draft_is_read_back_at_each_arguments_type() {
        let args: Vec<(Arg, String)> = ["w0:u8:small", "x1:i64:big", "s0:f32:k", "w2:bool:on", "x3:ptr:p"]
            .iter()
            .map(|a| parse_arg(a).unwrap())
            .collect();
        let idx: Vec<usize> = (0..args.len()).collect();
        let visit = Visit { slot: 1, nargs: 5, v: [9, 0, 0, 0, 0, 0, 0, 0] };
        let draft = |small: Value, big: Value, k: Value, on: Value, p: Value| {
            Value::Record(vec![
                ("small".into(), small),
                ("big".into(), big),
                ("k".into(), k),
                ("on".into(), on),
                ("p".into(), p),
            ])
        };
        let ok = draft_back(
            &args,
            &idx,
            &draft(
                Value::Int(255),
                Value::String("-2".into()),
                Value::Number(1.5),
                Value::Bool(true),
                Value::Number(4096.0),
            ),
            &visit,
        )
        .unwrap();
        assert_eq!(ok.v[..5], [255, (-2i64) as u64, u64::from(1.5f32.to_bits()), 1, 4096]);
        let wrong = [
            draft(Value::Int(256), Value::String("1".into()), Value::Int(0), Value::Bool(false), Value::Int(0)),
            draft(Value::Int(1), Value::Int(1), Value::Int(0), Value::Bool(false), Value::Int(0)),
            draft(Value::Int(1), Value::String("1".into()), Value::Number(f64::NAN), Value::Bool(false), Value::Int(0)),
            draft(Value::Int(1), Value::String("1".into()), Value::Int(0), Value::Int(1), Value::Int(0)),
            draft(Value::Number(1.5), Value::String("1".into()), Value::Int(0), Value::Bool(false), Value::Int(0)),
            draft(Value::Int(1), Value::String("1".into()), Value::Int(0), Value::Bool(false), Value::Int(-1)),
            Value::Record(vec![("small".into(), Value::Int(1))]),
            Value::Null,
        ];
        for (k, d) in wrong.iter().enumerate() {
            assert!(draft_back(&args, &idx, d, &visit).is_err(), "draft {k} is refused");
        }
    }

    #[test]
    fn an_engine_row_is_hooked_by_its_first_listener_and_let_go_after_the_grace() {
        let text = "# mod_sites.txt 2: test\n\
            a/x\tsha256:1\tpouch\t-\tserial\tevent\tafter\t0\t-\tx0:ptr:item\titems.pouchAdded\t\n\
            a/x\tsha256:1\tsleep\t-\tworker\tevent\tafter\t0\t-\t-\tbarrier.sleepClaim\t\n\
            a/x\tsha256:1\tnone\t-\tserial\tevent\tafter\t0\t-\t-\tno.suchSite\t\n";
        let (rows, bad) = read_list(text).unwrap();
        assert_eq!(bad, 0);
        assert!(rows[0].built() && rows[0].chain == 1);
        assert!(
            !rows[1].built() && rows[1].note.contains("outcome"),
            "an outcome site is listed with the chain's note"
        );
        assert!(!rows[2].built() && rows[2].note.contains("no hook site"));
        let mut h = HooksService::default();
        h.install(rows);
        h.engine_hook(0, chain::order::MOD as i32).unwrap();
        assert!(h.rows[0].handle.is_some());
        h.engine_hook(0, chain::order::MOD as i32).unwrap();
        h.rows[0].listeners.push((ModId::new("a/x"), CallbackId(1)));
        h.row_idle(0);
        assert!(h.rows[0].handle.is_some(), "kept while it has a listener");
        h.rows[0].listeners.clear();
        h.row_idle(0);
        assert!(h.rows[0].handle.is_none());
        assert_eq!(h.rows[0].retired.len(), 1);
        game_sites::retire::reclaim();
        assert!(h.rows[0].retired[0].passed(), "no hook was in the chain");
    }

    struct Host(Arc<crate::call::Settlements>);

    impl crate::call::CallHost for Host {
        fn promise(&mut self) -> crate::call::Promise {
            self.0.promise(1)
        }
        fn call_now(&mut self, _cb: CallbackId) -> ApiResult<Value> {
            Err(ApiError::host("none"))
        }
        fn keep(&mut self, _cb: CallbackId) {}
        fn release(&mut self, _cb: CallbackId) {}
        fn charge(&mut self, bytes: usize) -> Option<crate::call::HeapCharge> {
            crate::call::HeapCharge::take(&crate::call::HeapCounter::new(1 << 20), bytes)
        }
        fn fault(&mut self, _at: &str, _what: &str) {}
    }

    /// Services with mod `a/x` started from its folder `mods/a` (its `mod.toml`'s snapshot and `permissions`).
    fn started(main: &MainThread, perms: &str, rules: &str) -> (Services, ModId) {
        host_sys::fake::reset();
        let disk = Arc::new(crate::disk::MemDisk::new());
        disk.put("mods/a/rules.toml", rules.as_bytes().to_vec());
        let mut s = Services::for_tests(disk);
        let id = ModId::new("a/x");
        let m = crate::manifest::parse(
            format!(
                r#"{{"id":"a/x","name":"X","version":"1.0.0","snapshot":{{"fov":"f32"}},"permissions":[{perms}]}}"#
            )
            .as_bytes(),
            crate::manifest::Reader::Player,
        )
        .unwrap();
        let grants = m.permissions.iter().cloned().collect::<crate::perms::Grants>();
        s.mod_starting(main, &id, &Arc::new(m), &grants, false);
        s.set_mod_root(&id, Some("mods/a".into()));
        (s, id)
    }

    const LENS: &str = "format = 1\n[[rule]]\nsite = \"camera.lens\"\nscale = \"angle\"\nby = \"snapshot.fov\"\n";

    #[test]
    fn a_mods_rules_run_at_their_site_with_its_snapshot_until_it_stops() {
        let main = MainThread::for_tests();
        let (mut s, id) = started(&main, "\"hooks.change\"", LENS);
        s.rules_start(&id).unwrap();
        let mut h = Host(Arc::default());
        let mut cx = CallCx::on_main(&main, &id, &mut h);
        HooksApi::publish(&s, &mut cx, &Json::parse("{\"fov\": 2}").unwrap()).unwrap();
        let lens = SiteId::by_name("camera.lens").unwrap();
        let hit = |angle: f32| {
            let mut raw = host_sys::Ctx::zeroed();
            raw.vreg[0] = [u64::from(angle.to_bits()), 0];
            chain::fake_hit(lens, &mut raw);
            f32::from_bits(raw.vreg[0][0] as u32)
        };
        assert_eq!(hit(30.0), 60.0);
        HooksApi::set_rules(&s, &mut cx, "").unwrap();
        assert_eq!(hit(30.0), 30.0, "no rules: the game's");
        HooksApi::set_rules(&s, &mut cx, LENS).unwrap();
        assert_eq!(hit(30.0), 60.0);
        let e = HooksApi::set_rules(
            &s,
            &mut cx,
            "format = 1\n[[rule]]\nsite = \"camera.lens\"\nset = \"camera\"\nby = 0\n",
        );
        assert!(e.unwrap_err().to_string().contains("hooks.unsafe"), "a pointer changed needs the unsafe tier");
        assert_eq!(hit(30.0), 60.0, "a refused text changes nothing");
        s.mod_stopped(&main, &id);
        assert_eq!(hit(30.0), 30.0, "stopped: its rules gone");
    }

    #[test]
    fn a_rule_past_the_mods_tier_stops_its_start() {
        let main = MainThread::for_tests();
        let (s, id) = started(&main, "\"hooks.observe\"", LENS);
        let e = s.rules_start(&id).unwrap_err();
        assert!(e.contains("rules.toml") && e.contains("hooks.change"), "{e}");
    }

    /// A mod's own sites in the build's list: a worker slot, a serial one that can return, one the build left out, a
    /// data rule, one hooking the game's site by name, and another mod's.
    const OWN_SITES: &str = "# mod_sites.txt 2: test\n\
        a/x\th\tlink.model\t41\tworker\tevent\tafter\t0\t-\tw1:u32:model\t-\t\n\
        a/x\th\tchest.open\t42\tserial\tevent\tentry\t1\t-\tw2:u32:item\t-\t\n\
        a/x\th\tgone\t-\tserial\tevent\tafter\t0\t-\t-\t-\tWaits for a build\n\
        a/x\th\tscale\t43\tserial\tdata\tafter\t0\tmul_f32\t-\t-\t\n\
        a/x\th\tpouch\t-\tserial\tevent\tafter\t0\t-\tw0:u32:added\titems.pouchAdded\t\n\
        b/y\th\ttheirs\t44\tworker\tevent\tafter\t0\t-\tw1:u32:model\t-\t\n\
        a/x\th\tshared\t45\tworker\tevent\tafter\t0\t-\tw1:u32:model\t-\t\n\
        b/y\th\tshared\t45\tworker\tevent\tafter\t0\t-\tw1:u32:model\t-\t\n";

    fn own_rules(main: &MainThread, perms: &str, rules: &str) -> (Services, ModId) {
        let (s, id) = started(main, perms, rules);
        let (rows, bad) = read_list(OWN_SITES).unwrap();
        assert_eq!(bad, 0);
        {
            let mut h = s.hooks.borrow_mut();
            h.install(rows);
            h.functions.push(calls::parse_function_line("a/x\th\tpoke\tcall\tf_80010000\t-\t-\t").unwrap());
        }
        (s, id)
    }

    #[test]
    fn a_rule_at_a_site_of_the_mods_own_runs_in_its_slot_until_it_stops() {
        let main = MainThread::for_tests();
        let rules = "format = 1\n[[rule]]\nsite = \"link.model\"\nwhen = { arg = \"model\", eq = 3 }\nset = \"model\"\nby = 7\n\
                     [[rule]]\nsite = \"chest.open\"\nwhen = { arg = \"item\", eq = 9 }\nanswer = 1\n";
        let (mut s, id) = own_rules(&main, "\"hooks.unsafe\"", rules);
        s.rules_start(&id).unwrap();
        assert!(modsite::fake_on(41) && modsite::fake_on(42), "on with rules and no listener");
        let mut c = host_sys::Ctx::zeroed();
        c.x[1] = 3;
        assert_eq!(modsite::fake_call(&mut c, 41), 0);
        assert_eq!(c.x[1], 7, "the rule changed it on the thread that reached the site");
        c.x[2] = 9;
        assert_eq!(modsite::fake_call(&mut c, 42), 1, "the rule's answer");
        assert!(s.hooks.borrow().shared.ring.lock().unwrap().visits.is_empty(), "no listener: nothing recorded");
        let mut h = Host(Arc::default());
        HooksApi::set_rules(&s, &mut CallCx::on_main(&main, &id, &mut h), "").unwrap();
        assert!(!modsite::fake_on(41) && !modsite::fake_on(42), "no rules, no listener: off");
        HooksApi::set_rules(&s, &mut CallCx::on_main(&main, &id, &mut h), rules).unwrap();
        assert!(modsite::fake_on(41));
        s.mod_stopped(&main, &id);
        assert!(!modsite::fake_on(41), "stopped: its rules gone");
        c.x[1] = 3;
        assert_eq!(modsite::fake_call(&mut c, 41), 0);
        assert_eq!(c.x[1], 3);
        game_sites::retire::reclaim();
    }

    #[test]
    fn rules_a_shared_slot_cannot_take_leave_the_mods_rules_as_they_were() {
        let main = MainThread::for_tests();
        let one = "format = 1\n[[rule]]\nsite = \"shared\"\nset = \"model\"\nby = 1\n";
        let (mut s, a) = own_rules(&main, "\"hooks.unsafe\"", one);
        s.rules_start(&a).unwrap();
        let b = ModId::new("b/y");
        let m = crate::manifest::parse(
            br#"{"id":"b/y","name":"Y","version":"1.0.0","permissions":["hooks.unsafe"]}"#,
            crate::manifest::Reader::Player,
        )
        .unwrap();
        let grants = m.permissions.iter().cloned().collect::<crate::perms::Grants>();
        s.mod_starting(&main, &b, &Arc::new(m), &grants, false);
        // (b's 64 and a's 1 at the one slot: 65, past what a site runs)
        let many: String = std::iter::once("format = 1\n".to_owned())
            .chain(
                (0..program::RULES_A_SITE).map(|_| "[[rule]]\nsite = \"shared\"\nset = \"model\"\nby = 2\n".to_owned()),
            )
            .collect();
        let mut h = Host(Arc::default());
        assert!(HooksApi::set_rules(&s, &mut CallCx::on_main(&main, &b, &mut h), &many).is_err(), "65 at one slot");
        assert!(!s.hooks.borrow().rules.contains_key(&b), "the refused rules are not kept");
        s.mod_stopped(&main, &a);
        assert!(s.hooks.borrow().slot_programs.is_empty(), "a's gone, and b's refused ones never run");
        s.mod_stopped(&main, &b);
        game_sites::retire::reclaim();
    }

    #[test]
    fn a_rule_at_a_site_of_the_mods_own_is_refused_where_it_cannot_run() {
        let main = MainThread::for_tests();
        let rule = |site: &str, action: &str| format!("format = 1\n[[rule]]\nsite = \"{site}\"\n{action}\n");
        let refused = |perms: &str, text: &str, want: &str| {
            let (s, id) = own_rules(&main, perms, text);
            let e = s.rules_start(&id).unwrap_err();
            assert!(e.contains(want), "{text}: {e}");
            assert!(s.hooks.borrow().slot_programs.is_empty(), "nothing published");
        };
        let model = rule("link.model", "set = \"model\"\nby = 7");
        refused("\"hooks.change\"", &model, "needs hooks.unsafe");
        refused("\"hooks.unsafe\"", &rule("link.model", "answer = 1"), "does not take an answer");
        refused("\"hooks.unsafe\"", &rule("gone", "answer = 1"), "Waits for a build");
        refused("\"hooks.unsafe\"", &rule("scale", "set = \"x\"\nby = 1"), "data rule");
        refused("\"hooks.unsafe\"", &rule("theirs", "set = \"model\"\nby = 7"), "no hook site theirs");
        refused("\"hooks.unsafe\"", &rule("poke", "answer = 1"), "function of the mod's sites.toml");
        // (a row hooking one of the game's sites by name: the rule is that site's, at its tier)
        let pouch = rule("pouch", "capture = { name = \"p\", kind = \"last\", values = [\"added\"] }");
        let (mut s, id) = own_rules(&main, "\"hooks.observe\"", &pouch);
        s.rules_start(&id).unwrap();
        let pouch_added = SiteId::by_name("items.pouchAdded").unwrap().index();
        assert!(s.hooks.borrow().programs.contains_key(&pouch_added), "the game's site's program");
        assert!(s.hooks.borrow().slot_programs.is_empty(), "no slot's");
        s.mod_stopped(&main, &id);
        game_sites::retire::reclaim();
    }

    #[test]
    fn a_publish_sets_each_field_at_its_type() {
        let l = snapshot::Layout::parse([("speed", "f32"), ("on", "bool"), ("t", "u32[3]")]).unwrap();
        let mut w = vec![0; l.words()];
        snap_set(l.field("speed").unwrap(), &serde_json::json!(2.5), &mut w).unwrap();
        snap_set(l.field("on").unwrap(), &serde_json::json!(true), &mut w).unwrap();
        snap_set(l.field("t").unwrap(), &serde_json::json!([1, 2]), &mut w).unwrap();
        assert_eq!(w, [u64::from(2.5f32.to_bits()), 1, 1, 2, 0]);
        assert!(snap_set(l.field("on").unwrap(), &serde_json::json!(1), &mut w).is_err(), "a bool is a bool");
        assert!(snap_set(l.field("t").unwrap(), &serde_json::json!([1, 2, 3, 4]), &mut w).is_err(), "past the table");
        assert!(snap_set(l.field("t").unwrap(), &serde_json::json!([-1]), &mut w).is_err(), "not a u32");
        assert!(snap_set(l.field("speed").unwrap(), &serde_json::json!([1]), &mut w).is_err(), "not a table");
    }

    #[test]
    fn each_row_needs_the_tier_of_what_it_reaches() {
        let text = "# mod_sites.txt 2: test\n\
            a/x\tsha256:1\tpouch\t-\tserial\tevent\tafter\t0\t-\tx0:ptr:item\titems.pouchAdded\t\n\
            a/x\tsha256:1\tgate\t-\tserial\tfilter\tafter\t0\t-\tx0:ptr:item\titems.pouchAdded\t\n\
            a/x\tsha256:1\town\t3\tserial\tevent\tafter\t0\t-\t-\t-\t\n";
        let (rows, bad) = read_list(text).unwrap();
        assert_eq!(bad, 0);
        let tiers: Vec<&str> = rows.iter().map(Row::tier).collect();
        assert_eq!(tiers, ["hooks.observe", "hooks.change", "hooks.unsafe"]);
    }

    /// The game's `InPlace` as a call meets it: the runtime is in use by the step making the call, so no visit is told.
    struct RuntimeInUse(AtomicU32);

    impl InPlace for RuntimeInUse {
        fn visit(&self, _row: usize, _visit: &mut HookVisit) -> Option<Answer> {
            self.0.fetch_add(1, Ordering::Relaxed);
            None
        }
    }

    /// The tests whose mod's call runs into a site: one at a time in one process (the slots' handler, their listened
    /// flags and the acquire phase's thread are the process's).
    static CALLS_INTO_A_SITE: Mutex<()> = Mutex::new(());

    #[test]
    fn a_serial_site_a_call_reaches_is_missed_and_changes_nothing() {
        let _one = CALLS_INTO_A_SITE.lock().unwrap_or_else(PoisonError::into_inner);
        let main = MainThread::for_tests();
        let (mut s, id) = started(&main, "\"hooks.unsafe\", \"hooks.call\"", "");
        let in_place = Arc::new(RuntimeInUse(AtomicU32::new(0)));
        s.set_hosts(crate::services::host::Hosts { in_place: Some(in_place.clone()), ..Default::default() });
        let (rows, bad) =
            read_list("# mod_sites.txt 2: test\na/x\th\tgate\t3\tserial\tfilter\tbranch\t0\t-\tw0:u32:n\t-\t\n")
                .unwrap();
        assert_eq!(bad, 0);
        {
            let mut h = s.hooks.borrow_mut();
            h.install(rows);
            h.functions.push(calls::parse_function_line("a/x\th\tpoke\tcall\tf_80010000\t-\t-\t").unwrap());
        }
        let mut host = Host(Arc::default());
        let mut cx = CallCx::on_main(&main, &id, &mut host);
        HooksApi::listen(&s, &mut cx, "gate", CallbackId(1)).unwrap();
        // (a guest thread for the call to be made on)
        host_sys::fake::map(0x7000_0000, 0x2000);
        host_sys::fake::set_own_sp(Some(0x7000_2000));
        // (the function the mod calls runs into the site it listens to)
        let answered = Arc::new(Mutex::new(None));
        let seen = Arc::clone(&answered);
        host_sys::fake::add_regs_function(0x8001_0000, move |_, _| {
            let mut c = host_sys::Ctx::zeroed();
            c.x[0] = 7;
            let answer = modsite::fake_call(&mut c, 3);
            *seen.lock().unwrap() = Some((answer, c.x[0]));
            host_sys::call::Returned::default()
        });
        // (the acquire phase's thread, as the call's is)
        let added = phase::add(Phase::Acquire, 0, Arc::new(|_: &MainThread, _| {}));
        phase::run(Phase::Acquire, 1);
        phase::remove(added);
        let promise = crate::call::CallHost::promise(&mut host);
        HooksApi::call(&s, &mut CallCx::on_main(&main, &id, &mut host), "poke", &Json::parse("{}").unwrap(), promise)
            .unwrap();
        s.memory_step(&main);
        assert_eq!(*answered.lock().unwrap(), Some((0, 7)), "the site answers 0, its argument as it was");
        assert_eq!(in_place.0.load(Ordering::Relaxed), 1);
        assert_eq!(s.hooks.borrow().shared.missed.load(Ordering::Relaxed), 1);
    }

    #[test]
    fn an_allow_site_a_call_reaches_is_missed_and_leaves_the_games_test() {
        let _one = CALLS_INTO_A_SITE.lock().unwrap_or_else(PoisonError::into_inner);
        let main = MainThread::for_tests();
        let (mut s, id) = started(&main, "\"hooks.unsafe\", \"hooks.call\"", "");
        let in_place = Arc::new(RuntimeInUse(AtomicU32::new(0)));
        s.set_hosts(crate::services::host::Hosts { in_place: Some(in_place.clone()), ..Default::default() });
        let (rows, bad) =
            read_list("# mod_sites.txt 2: test\na/x\th\tgate\t9\tserial\tfilter\tallow\t0\t-\tw0:u32:n\t-\t\n")
                .unwrap();
        assert_eq!(bad, 0);
        {
            let mut h = s.hooks.borrow_mut();
            h.install(rows);
            h.functions.push(calls::parse_function_line("a/x\th\tpoke\tcall\tf_80020000\t-\t-\t").unwrap());
        }
        let mut host = Host(Arc::default());
        let mut cx = CallCx::on_main(&main, &id, &mut host);
        HooksApi::listen(&s, &mut cx, "gate", CallbackId(1)).unwrap();
        host_sys::fake::map(0x7100_0000, 0x2000);
        host_sys::fake::set_own_sp(Some(0x7100_2000));
        // (the function the mod calls runs into the `allow` site it listens to)
        let answered = Arc::new(Mutex::new(None));
        let seen = Arc::clone(&answered);
        host_sys::fake::add_regs_function(0x8002_0000, move |_, _| {
            let mut c = host_sys::Ctx::zeroed();
            c.x[0] = 7;
            let answer = modsite::fake_call(&mut c, 9);
            *seen.lock().unwrap() = Some((answer, c.x[0]));
            host_sys::call::Returned::default()
        });
        let added = phase::add(Phase::Acquire, 0, Arc::new(|_: &MainThread, _| {}));
        phase::run(Phase::Acquire, 1);
        phase::remove(added);
        let promise = crate::call::CallHost::promise(&mut host);
        HooksApi::call(&s, &mut CallCx::on_main(&main, &id, &mut host), "poke", &Json::parse("{}").unwrap(), promise)
            .unwrap();
        s.memory_step(&main);
        assert_eq!(
            *answered.lock().unwrap(),
            Some((1, 7)),
            "no listener told: 1, the branch left to the game's own test, its argument as it was"
        );
        assert_eq!(in_place.0.load(Ordering::Relaxed), 1, "the visit reached the in-place path");
        assert_eq!(s.hooks.borrow().shared.missed.load(Ordering::Relaxed), 1);
        modsite::set_unanswered(9, 0);
    }

    #[test]
    fn every_function_of_the_list_is_kept() {
        let (s, _) = started(&MainThread::for_tests(), "", "");
        let list: String =
            (0..HOOKS_ROWS + 10).map(|i| format!("a/m{}\th\tf{i}\tcall\tf_80010000\t-\t-\t\n", i / 30)).collect();
        let path = std::path::Path::new("mod_sites.txt");
        assert!(s.disk.write_atomic(path, format!("# mod_sites.txt 2: test\n{list}").as_bytes()));
        assert_eq!(s.sites_read(path), HOOKS_ROWS + 10);
    }

    #[test]
    fn a_clash_is_noted_for_both_mods_once() {
        let text = "# mod_sites.txt 2: test\n\
            a/x\tsha256:1\tgate\t7\tserial\tfilter\tbranch\t0\t-\t-\t-\t\n\
            b/y\tsha256:2\tdoor\t7\tserial\tfilter\tbranch\t0\t-\t-\t-\t\n";
        let (rows, _) = read_list(text).unwrap();
        let mut h = HooksService::default();
        h.install(rows);
        h.shared.clash(0, Some(1));
        h.shared.clash(0, Some(1));
        let c = h.shared.clashes.lock().unwrap();
        assert_eq!(c.said.len(), 1);
        assert_eq!(c.notes.len(), 2);
        assert_eq!(c.notes[0].1, "Both a/x and b/y answer at the site gate: b/y's answer is used");
        assert_eq!(c.notes[1].1, "Both a/x and b/y answer at the site door: b/y's answer is used");
    }
}
