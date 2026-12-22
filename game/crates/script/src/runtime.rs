//! One QuickJS-ng runtime per script mod (Modding API spec 7.3), with the budgets and faults of 7.5: what the limits are
//! is [`crate::limits`]. A mod's runtime lives on the game's main thread and is entered only at the acquire phase, one
//! callback at a time (spec 7.4); a worker's lives on a pool thread, entered by one thread at a time. The stack check is
//! anchored at each entry, so the thread a runtime was made on does not matter.
//!
//! [`ModState`] is a runtime's whole state, typed: there is no global table of mods. Its interior is cells, because the
//! interpreter calls back into it (the interrupt, a native function) while a call of the host's is under way; a
//! [`RefCell`] is never held across a call into the interpreter. Native functions reach it through a `Weak` they
//! capture, so nothing the interpreter holds keeps a runtime alive.
//!
//! [`Shared`] is what every runtime of one thread shares: the services and the main thread's token lent for the length
//! of one host call, the frame's number, the event rounds, the promises' serial.

use std::cell::{Cell, RefCell};
use std::path::PathBuf;
use std::rc::{Rc, Weak};
use std::sync::Arc;

use api::bindings::ApiServices;
use api::call::Settlements;
use api::services::Services;
use api::{Context as Place, ModId};
use game_sites::MainThread;
use host_sys::time::{now_ns, thread_user_ns};

/// Whether the OS's thread clock (`os_thread_cpu_ns`) is another clock than the host's `thread_cpu_ns`.
const OWN_OS_CLOCK: bool = !host_sys::time::OS_CLOCK_IS_THREAD_CLOCK;

use crate::budget::{
    Cost, Deadline, Deadlines, FaultWindow, History, Past, Slow, cost_line, cut, frame_average, gc_plan,
};
use crate::engine::{HeapCounter, HeapStats, RuntimeHost};
use crate::error::{EngineError, Fault, FaultKind};
use crate::limits::{
    DESCRIBE_NS, ENTRY_NS, HEAP_LIMIT, MOD_FRAME_FAULT_NS, MOD_FRAME_WARN_NS, OVERRUN_STOP_NS, REJECTIONS_KEPT,
    STRAY_POLLS, WALL_FACTOR, WALL_MIN_NS, WARN_EVERY_NS, wall_cap,
};
use crate::qjs::lend::LentRef;
use crate::qjs::{Context, Hooks, Job, JsResult, ModuleDef, PromiseState, Thrown, Val};
use crate::watchdog::{self, InterruptHandle, Watch};

/// A line of a mod's own log, a fault or a stop, as `longshot/mods` `inspect()`'s `logs()` keeps them: the hook the
/// inspector's service sets (`modinspect_log`).
pub type InspectLog = Box<dyn Fn(&ModId, host_sys::log::Level, &str)>;

/// Takes `claim` for mod `id` (an exclusive filter's): `Err` with the holder's id (or why there is no room).
pub(crate) fn claim_take(services: &Services, main: &MainThread, id: &ModId, claim: &str) -> Result<(), String> {
    services.claims.borrow_mut().take(main, id.as_str(), claim).map_err(|e| {
        // (a ClaimError's fields are the claim, then its holder; anything else says why)
        let [_, holder] = e.fields;
        holder.unwrap_or(e.message)
    })
}

/// Gives one take of `claim` back.
pub(crate) fn claim_release(services: &Services, main: &MainThread, id: &ModId, claim: &str) {
    services.claims.borrow_mut().release(main, id.as_str(), claim);
}

/// `on()` of a watched event (`filter_required`, by its path) with its filter: the service's own refusal, if any
/// (`game.flagChanged`, `game.flagsChanged`: a name too long, one this build lacks, one flag more than the game
/// watches). `watched`: every running mod's live subscription to a watched event with its filter, the one asked for
/// not among them. `Some`: the filter to keep in place of the one given (`game.flagChanged`'s flag named by its id, as
/// its game name; `game.flagsChanged`'s list, by game names, each once).
pub(crate) fn watch_refused(
    services: &Services,
    id: &ModId,
    event: &str,
    filter: &api::Value,
    watched: &[(ModId, Option<api::Value>)],
) -> api::ApiResult<Option<api::Value>> {
    match event {
        "game.flagChanged" => services.flag_watch_refused(id, filter, watched),
        "game.flagsChanged" => services.flags_watch_refused(id, filter, watched),
        _ => Ok(None),
    }
}

/// What every runtime of one thread shares.
pub(crate) struct Shared {
    /// The generated tables.
    pub tables: &'static crate::bind::tables::Tables,
    /// The native members the services give the host's JavaScript.
    pub natives: &'static [crate::natives::NativeSpec],
    /// The TypeScript compiler (its cache, the system mods' modules compiled ahead).
    pub ts: Arc<crate::ts::Compiler>,
    /// The API's services as the thunks reach them, lent for the length of one host call (`fire`, `settle`,
    /// `start`...): the game's set on the main thread, a worker's own on its pool thread.
    pub services: LentRef<dyn ApiServices>,
    /// The game's set of services itself, lent with them on the main thread only (none on a worker's thread): what
    /// the native members and the hooks reach.
    pub full: LentRef<Services>,
    /// The main thread's token, lent with them (none on a worker's thread).
    pub main: LentRef<MainThread>,
    /// The game frame `frame_begin` was last given: what the per-frame caches and a record's `frame` say.
    pub frame: Cell<u64>,
    /// Each round of an event's or a filter's subscribers has a number; one made during a round waits for the next.
    pub fire_round: Cell<u64>,
    /// The ids the API's promises are given (never 0).
    pub promise_serial: Cell<u64>,
    /// Where the API's promises are settled, from any thread.
    pub settlements: Arc<Settlements>,
    /// The inspector's log of faults and stops.
    pub inspect_log: RefCell<Option<InspectLog>>,
    /// The workers' pool (a mod's thread), or the one a worker's runtime belongs to.
    pub pool: RefCell<Option<Arc<crate::worker::Pool>>>,
    /// A worker's thread: which worker it is (its mod's runtime instance, its id).
    pub worker: Cell<Option<(u64, i32)>>,
    /// The mods' runtimes made on this thread (not the workers'), kept weakly: what a watched event's check counts
    /// across mods.
    mods: RefCell<Vec<Weak<ModState>>>,
}

impl Shared {
    /// A thread's shared state over these tables.
    pub fn new(
        tables: &'static crate::bind::tables::Tables,
        natives: &'static [crate::natives::NativeSpec],
        settlements: Arc<Settlements>,
    ) -> Rc<Self> {
        Rc::new(Self {
            tables,
            natives,
            ts: Arc::new(crate::ts::Compiler::for_game()),
            services: LentRef::default(),
            full: LentRef::default(),
            main: LentRef::default(),
            frame: Cell::new(0),
            fire_round: Cell::new(0),
            promise_serial: Cell::new(0),
            settlements,
            inspect_log: RefCell::new(None),
            pool: RefCell::new(None),
            worker: Cell::new(None),
            mods: RefCell::new(Vec::new()),
        })
    }

    /// The mods' runtimes of this thread that have not stopped (the ones ended let go of).
    pub fn mods(&self) -> Vec<Rc<ModState>> {
        let mut all = self.mods.borrow_mut();
        all.retain(|w| w.upgrade().is_some_and(|m| !m.stopped.get()));
        all.iter().filter_map(Weak::upgrade).collect()
    }
}

/// How the interrupt stopped the running code.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum Interrupt {
    /// Not stopped.
    No,
    /// Past its CPU budget (or cancelled, or code run with no deadline past its stray polls).
    Cpu,
    /// Past the wall clock's hard cap.
    Wall,
}

/// What a call of the mod's code did.
pub(crate) enum Called {
    /// It returned this value, without a fault.
    Returned(Val),
    /// The function itself threw this value (handed back, not a fault: another mod's export's caller rejects).
    Threw(Val),
    /// It faulted (counted), or it did not run (the mod stopped, its frame's budget spent).
    Faulted,
}

/// What the Mods tab and the mod inspector show of a running mod, made at each frame's end.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct ModStats {
    /// Its script's time in the last frame.
    pub frame_ns: i64,
    /// The same on the OS's thread CPU clock (`host_sys::time::os_thread_cpu_ns`), every call of its counted, a first UI
    /// flush's too: what `mod test`'s cost checks read, where the host's clocks are the fake game's. CPU, not the wall's:
    /// a busy PC's wait for a core is not in it.
    pub frame_os_cpu_ns: i64,
    /// A running average of it.
    pub frame_avg_ns: i64,
    /// The most.
    pub frame_max_ns: i64,
    /// Bytes of its heap in use.
    pub heap: usize,
    /// Live subscriptions (callbacks included).
    pub subs: usize,
    /// Faults since it started.
    pub faults: u32,
    /// Its last fault, "" none.
    pub last_error: String,
}

/// What `inspect()` reads of a mod's runtime beyond its stats.
#[derive(Debug, Clone, Default)]
pub struct InspectNumbers {
    /// Its last frames' script time.
    pub history: Vec<(i32, i64)>,
    /// Frames over the 2 ms warning since it started.
    pub warnings: u32,
    /// Collector runs since it started.
    pub gcs: u32,
    /// The collector's time in the last frame.
    pub gc_last_ns: i64,
    /// Where the time of its last fault for time went.
    pub last_cost: String,
    /// Its last frame over the warning.
    pub slow: Slow,
    /// CPU time its TypeScript took to compile, which no budget counts.
    pub ts_ns: i64,
}

/// The entry's or an eval's source, made by the host and compiled in place of a file of that name.
pub(crate) struct MadeSource {
    pub name: String,
    pub src: String,
}

/// One runtime's whole state.
pub(crate) struct ModState {
    /// A number no other runtime had (which mod a worker is of).
    pub instance: u64,
    pub id: ModId,
    pub label: String,
    pub root: PathBuf,
    pub place: Place,
    pub system: bool,
    pub shared: Rc<Shared>,
    pub watch: Arc<Watch>,
    me: RefCell<Weak<ModState>>,
    // ---- the running call
    deadlines: Cell<Deadlines>,
    stray_polls: Cell<u32>,
    pub budget_ns: Cell<i64>,
    pub interrupted: Cell<Interrupt>,
    pub depth: Cell<u32>,
    /// The call being made is not counted in the frame (a first UI flush): no frame cut, its time not the frame's.
    pub uncounted: Cell<bool>,
    pub ts_ns: Cell<i64>,
    /// The work no budget counts ([`ModState::deadline_push`]: a TypeScript or shader compile), all told: CPU and wall
    /// ns. A call's own leaves it out of its time.
    excused: Cell<(i64, i64)>,
    /// CPU the API's own code spent on this thread in this mod's calls, all told (`bind::run_thunk`): the budget's, and
    /// counted apart for the stats.
    api_cpu_ns: Cell<i64>,
    /// CPU the mod's script spent, all told, the API's calls left out: each call's own, nested calls apart.
    script_cpu_ns: Cell<i64>,
    /// When major page faults were last logged.
    paged_at: Cell<i64>,
    rejected: RefCell<Vec<(Val, Val)>>,
    rejected_more: Cell<u32>,
    // ---- faults and stops
    faults: RefCell<FaultWindow>,
    pub faults_total: Cell<u32>,
    slow_bucket: RefCell<crate::budget::SlowBucket>,
    pub frame_faulted: Cell<bool>,
    pub stopped: Cell<bool>,
    pub stop_why: RefCell<String>,
    /// Its faults stopped it: their count and the last one's place and reason (the reap's `Stop::faults`).
    pub stop_faults: RefCell<Option<api::script::FaultStop>>,
    pub last_error: RefCell<String>,
    pub last_fault: RefCell<String>,
    // ---- the frame's accounting
    pub frame_ns: Cell<i64>,
    /// When its running outermost call began, on [`thread_user_ns`]'s clock ([`ModState::frame_spent_ns`]).
    outer_t0: Cell<i64>,
    /// Its calls' time this frame on the OS's thread CPU clock ([`ModStats::frame_os_cpu_ns`]).
    pub frame_os_cpu_ns: Cell<i64>,
    warned_at: Cell<i64>,
    pub cost: RefCell<Cost>,
    gc_next: Cell<usize>,
    frame_max_ns: Cell<i64>,
    stats: RefCell<ModStats>,
    history: RefCell<History>,
    warnings_total: Cell<u32>,
    gcs_total: Cell<u32>,
    gc_last_ns: Cell<i64>,
    pub last_cost: RefCell<String>,
    slow: RefCell<Slow>,
    // ---- modules
    /// Sources the host made, compiled in place of a file of their name (the test runner's entry, an eval).
    pub made: RefCell<Vec<MadeSource>>,
    /// The entry module's namespace (what dependents call), once it ran.
    pub exports: RefCell<Option<Val>>,
    /// The prelude's `display()` (a value as `log` prints it) and `makeError()`.
    pub display: RefCell<Option<Val>>,
    pub make_error: RefCell<Option<Val>>,
    /// The adapter's state: the API's objects, subscriptions, promises, caches.
    pub bind: RefCell<crate::bind::BindState>,
    /// Its modules' source maps.
    pub srcmaps: RefCell<crate::sourcemap::SourceMaps>,
    /// A mod's test runner (`longshot/testing` is its module alone), and its state.
    pub tests: Cell<bool>,
    pub testing: RefCell<crate::testing::TestState>,
    /// The control bridge's last eval.
    pub eval: RefCell<crate::eval::EvalState>,
    // ---- calls between mods
    /// The mod whose call of an export runs now (`longshot/mods` `caller()`), for its synchronous part.
    pub caller: RefCell<Option<ModId>>,
    /// While another mod's call of an export runs here: that mod, whose fault a fault of the call is (out of time or
    /// memory, in the call or its answer's conversion).
    pub fault_to: RefCell<Option<Weak<ModState>>>,
    // (last: the context goes after every value above)
    pub cx: Context,
}

fn say_ms(ns: i64) -> f64 {
    ns as f64 / 1e6
}

impl ModState {
    /// A runtime for `host`, its heap `limit` bytes (`heap` given: its mod's counter), sharing `shared`. Its API, its
    /// prelude and its modules are set up by the adapter ([`crate::bind::setup`]).
    pub fn create(host: RuntimeHost, limit: usize, stack: usize, shared: Rc<Shared>) -> Result<Rc<Self>, EngineError> {
        let heap = host.heap.clone().unwrap_or_else(|| HeapCounter::new(if limit == 0 { HEAP_LIMIT } else { limit }));
        let cx = Context::new(heap, stack).ok_or(EngineError::NoMemory)?;
        let watch = watchdog::register(cx.poll_target());
        let state = Rc::new(Self {
            instance: crate::worker::next_instance(),
            id: host.id,
            label: host.label,
            root: host.root,
            place: host.context,
            system: host.system,
            shared,
            watch,
            me: RefCell::new(Weak::new()),
            deadlines: Cell::new(Deadlines::NONE),
            stray_polls: Cell::new(0),
            budget_ns: Cell::new(0),
            interrupted: Cell::new(Interrupt::No),
            depth: Cell::new(0),
            uncounted: Cell::new(false),
            ts_ns: Cell::new(0),
            excused: Cell::new((0, 0)),
            api_cpu_ns: Cell::new(0),
            script_cpu_ns: Cell::new(0),
            paged_at: Cell::new(0),
            rejected: RefCell::new(Vec::new()),
            rejected_more: Cell::new(0),
            faults: RefCell::new(FaultWindow::default()),
            faults_total: Cell::new(0),
            slow_bucket: RefCell::new(crate::budget::SlowBucket::default()),
            frame_faulted: Cell::new(false),
            stopped: Cell::new(false),
            stop_why: RefCell::new(String::new()),
            stop_faults: RefCell::new(None),
            last_error: RefCell::new(String::new()),
            last_fault: RefCell::new(String::new()),
            frame_ns: Cell::new(0),
            outer_t0: Cell::new(0),
            frame_os_cpu_ns: Cell::new(0),
            warned_at: Cell::new(0),
            cost: RefCell::new(Cost::default()),
            gc_next: Cell::new(0),
            frame_max_ns: Cell::new(0),
            stats: RefCell::new(ModStats::default()),
            history: RefCell::new(History::default()),
            warnings_total: Cell::new(0),
            gcs_total: Cell::new(0),
            gc_last_ns: Cell::new(0),
            last_cost: RefCell::new(String::new()),
            slow: RefCell::new(Slow::default()),
            made: RefCell::new(Vec::new()),
            exports: RefCell::new(None),
            display: RefCell::new(None),
            make_error: RefCell::new(None),
            bind: RefCell::new(crate::bind::BindState::default()),
            srcmaps: RefCell::new(crate::sourcemap::SourceMaps::default()),
            tests: Cell::new(false),
            testing: RefCell::new(crate::testing::TestState::default()),
            eval: RefCell::new(crate::eval::EvalState::default()),
            caller: RefCell::new(None),
            fault_to: RefCell::new(None),
            cx,
        });
        *state.me.borrow_mut() = Rc::downgrade(&state);
        let hooks: Weak<dyn Hooks> = Rc::downgrade(&state) as Weak<dyn Hooks>;
        state.cx.set_hooks(hooks);
        Ok(state)
    }

    /// Itself, weakly: what its native functions capture.
    pub fn weak(&self) -> Weak<ModState> {
        self.me.borrow().clone()
    }

    /// Whether it is a worker's.
    pub fn is_worker(&self) -> bool {
        self.place == Place::Worker
    }

    /// The handle another thread interrupts it with.
    pub fn interrupt_handle(&self) -> InterruptHandle {
        watchdog::handle(&self.watch)
    }

    /// Its heap's use.
    pub fn heap_stats(&self) -> HeapStats {
        HeapStats { used: self.cx.heap().used(), limit: self.cx.heap().limit() }
    }

    // ---- deadlines

    /// The interrupt's deadline set `budget_ns` of CPU time from now, and the wall clock's hard cap with it; the old
    /// pair given back, for [`ModState::deadline_restore`].
    pub fn deadline_in(&self, budget_ns: i64) -> Deadlines {
        self.deadline_in_at(budget_ns, thread_user_ns(), now_ns())
    }

    /// [`Self::deadline_in`] from clocks already read: `cpu` the thread's user time, `now` the wall's.
    fn deadline_in_at(&self, budget_ns: i64, cpu: i64, now: i64) -> Deadlines {
        self.stray_polls.set(0);
        let d = Deadline::cpu(budget_ns).from(cpu, now);
        let saved = self.deadlines.replace(d);
        self.watch.set_watch_at(d.watch_at(cpu, now));
        saved
    }

    /// The deadlines put back as they were.
    pub fn deadline_restore(&self, saved: Deadlines) {
        self.deadline_restore_at(saved, thread_user_ns(), now_ns());
    }

    /// [`Self::deadline_restore`] from clocks already read.
    fn deadline_restore_at(&self, saved: Deadlines, cpu: i64, now: i64) {
        self.deadlines.set(saved);
        self.watch.set_watch_at(saved.watch_at(cpu, now));
    }

    /// No call runs: no deadline, and nothing for the watchdog.
    pub fn deadline_off(&self) {
        self.deadlines.set(Deadlines::NONE);
        self.watch.set_watch_at(0);
    }

    fn past(&self) -> Past {
        self.deadlines.get().past(thread_user_ns(), now_ns())
    }

    /// The running call's deadlines moved on by a compile no budget counts: `cpu_ns` of CPU and `wall_ns` waited.
    pub fn deadline_push(&self, cpu_ns: i64, wall_ns: i64) {
        let (c, w) = self.excused.get();
        self.excused.set((c.saturating_add(cpu_ns.max(0)), w.saturating_add(wall_ns.max(0))));
        let d = self.deadlines.get();
        if d.set() {
            self.deadlines.set(Deadlines { cpu: d.cpu + cpu_ns, wall: d.wall + wall_ns });
            self.watch.add_watch_at(wall_ns);
        }
    }

    /// The CPU of the work no budget counts so far, all told ([`Self::deadline_push`]).
    pub fn excused_cpu_ns(&self) -> i64 {
        self.excused.get().0
    }

    /// The CPU the API's own code spent in this mod's calls so far, all told.
    pub fn api_cpu_ns(&self) -> i64 {
        self.api_cpu_ns.get()
    }

    /// An API call's own CPU on this thread (`ns`, its script callbacks left out), counted apart for the stats. It is
    /// the budget's too: it ran on the mod's thread, in the frame.
    pub fn api_cpu_spent(&self, ns: i64) {
        self.api_cpu_ns.set(self.api_cpu_ns.get().saturating_add(ns.max(0)));
    }

    /// The script's CPU so far, all told (an API call's own is its CPU less this and [`Self::api_cpu_ns`]'s growth).
    pub fn script_cpu_ns(&self) -> i64 {
        self.script_cpu_ns.get()
    }

    // ---- rejections

    fn drop_rejections(&self) {
        self.rejected.borrow_mut().clear();
        self.rejected_more.set(0);
    }

    /// The fault of the rejections since the call began, if any.
    fn rejection_fault(&self) -> Option<String> {
        let first = self.rejected.borrow().first().map(|(_, r)| r.clone());
        let more = self.rejected_more.get();
        match first {
            None if more > 0 => Some(format!("{more} promises were rejected and nothing handled them")),
            None => None,
            Some(reason) => {
                Some(format!("a promise was rejected and nothing handled it: {}", cut(&self.describe(&reason), 239)))
            }
        }
    }

    // ---- what went wrong, in words

    /// The exception as one line of text: its name, message and where (the stack's first frame, named by the
    /// module's source map when it has one).
    pub fn describe(&self, exc: &Val) -> String {
        match self.interrupted.get() {
            Interrupt::Wall => {
                return format!(
                    "interrupted: it ran past the wall clock's hang guard ({:.0} s; its CPU budget is {:.0} ms, and the \
                     guard {WALL_FACTOR} times that, at least {} s)",
                    say_ms(wall_cap(self.budget_ns.get())) / 1000.0,
                    say_ms(self.budget_ns.get()),
                    WALL_MIN_NS / 1_000_000_000
                );
            }
            Interrupt::Cpu => {
                return format!("interrupted: it ran past the {:.0} ms of CPU it may", say_ms(self.budget_ns.get()));
            }
            Interrupt::No => {}
        }
        if self.cx.heap_refused(false) {
            return format!("out of memory: its heap is at the {} MB a mod may use", self.cx.heap().limit() >> 20);
        }
        // (reading the exception can run the mod's code, getters and toString: under a short deadline of its own)
        let saved = self.deadline_in(DESCRIBE_NS);
        let cx = &self.cx;
        let mut out = String::new();
        if cx.is_error(exc) {
            let text = |name: &str| -> Option<String> {
                let v = cx.get(exc, name).ok()?;
                if !cx.is_string(&v) {
                    return None;
                }
                cx.to_string_lossy(&v).ok()
            };
            let n = text("name");
            let s = text("message");
            let st = text("stack");
            // the stack's first frame: "    at f (/main.js:3:9)"
            let at = st.as_deref().and_then(|st| st.find("at ").map(|i| &st[i..])).map(|a| {
                let line = a.split('\n').next().unwrap_or("");
                self.srcmaps
                    .borrow_mut()
                    .map_text(&self.root, &self.label, line, 480)
                    .unwrap_or_else(|| line.to_string())
            });
            out = format!(
                "{}: {}{}",
                n.as_deref().unwrap_or("Error"),
                s.as_deref().unwrap_or(""),
                at.map_or(String::new(), |a| format!(" ({a})"))
            );
        } else if let Some(display) = self.display.borrow().clone() {
            let shown = cx
                .call(&display, &cx.undefined(), std::slice::from_ref(exc))
                .ok()
                .filter(|t| cx.is_string(t))
                .and_then(|t| cx.to_string_lossy(&t).ok());
            out = format!("a thrown value: {}", shown.as_deref().unwrap_or("(it could not be shown)"));
        }
        cx.clear_exception();
        if out.is_empty() {
            out = "an exception that could not be shown".into();
        }
        self.deadline_restore(saved);
        // (the description's own deadline: the call was not interrupted, or the line above said so)
        self.interrupted.set(Interrupt::No);
        out
    }

    /// The pending exception taken and described.
    pub fn describe_pending(&self) -> String {
        let exc = self.cx.take_exception();
        self.describe(&exc)
    }

    // ---- jobs

    /// The queued jobs (promise reactions, module evaluation) run until none is left or the call is out of time:
    /// what went wrong when one threw.
    pub fn run_jobs(&self) -> Result<(), String> {
        loop {
            // (a job can be native work the interrupt never sees: the deadline is looked at between jobs too; what is
            // left stays queued for the mod's next callback)
            if self.deadlines.get().set() && self.cx.job_pending() {
                match self.past() {
                    Past::Wall => {
                        return Err("it ran past its hard cap on the wall clock with promise jobs still queued".into());
                    }
                    Past::Cpu => {
                        return Err(format!(
                            "it ran out of its {:.0} ms of CPU time with promise jobs still queued",
                            say_ms(self.budget_ns.get())
                        ));
                    }
                    Past::No => {}
                }
            }
            match self.cx.run_job() {
                Job::Ran => {}
                Job::None => return Ok(()),
                Job::Threw => return Err(self.describe_pending()),
            }
        }
    }

    // ---- calls

    /// `f()` of the mod's under `budget_ns`, then its jobs: `true` when it returned without a fault.
    pub fn call(&self, f: &Val, args: &[Val], at: &str, budget_ns: i64) -> bool {
        matches!(self.call_ex(f, &self.cx.undefined(), args, at, budget_ns, false), Called::Returned(_))
    }

    /// The CPU its script has run this frame so far, the running call's included: what the frame's warning counts
    /// (longshot/ui's render slice ends by it).
    pub fn frame_spent_ns(&self) -> i64 {
        let running =
            if self.depth.get() > 0 && !self.uncounted.get() { thread_user_ns() - self.outer_t0.get() } else { 0 };
        self.frame_ns.get() + running.max(0)
    }

    /// `f.call(this, ...args)` of the mod's under `budget_ns`, then the jobs it queued. A throw, an interrupt, an
    /// allocation refused, a promise rejected with nothing to handle it, or a run past the budget is a fault, counted
    /// (at most one a call); with `keep_throw`, the function's own throw is handed back instead
    /// ([`Called::Threw`]), but its jobs and budget are still looked at.
    pub fn call_ex(&self, f: &Val, this: &Val, args: &[Val], at: &str, mut budget_ns: i64, keep_throw: bool) -> Called {
        if self.stopped.get() {
            return Called::Faulted;
        }
        // (the frame's budget, kept during the frame: a mod's outermost call gets no more than what is left of its
        // frame fault budget, so the interrupt cuts the call that crosses it; once it is spent, the mod's callbacks are not run until
        // the next frame, with one fault for the frame. Not a worker's: its pool thread has budgets of its own)
        let mut frame_cut = false;
        if self.depth.get() == 0 && !self.is_worker() && !self.uncounted.get() {
            let left = MOD_FRAME_FAULT_NS - self.frame_ns.get();
            if left <= 0 {
                if !self.frame_faulted.get() {
                    let what = format!(
                        "its script ran {:.1} ms in one frame, over {} ms of CPU: its callbacks wait for the next frame",
                        say_ms(self.frame_ns.get()),
                        MOD_FRAME_FAULT_NS / 1_000_000
                    );
                    self.fault(FaultKind::Frame, at, &what);
                }
                return Called::Faulted;
            }
            if left < budget_ns {
                budget_ns = left;
                frame_cut = true;
            }
        }
        self.cx.update_stack_top();
        // (what the call costs is counted for the outermost call of the mod's only: a call inside one is in its time)
        let outer = self.depth.get() == 0;
        let before = outer.then(|| self.cost.borrow().clone());
        // (the thread's clocks, one read at the start and one at the end: user time, CPU time and page faults together,
        // one system call each on Linux where a read of each was one)
        let u0 = host_sys::time::thread_usage();
        let faults0 = if outer { u0.major_faults } else { None };
        let gc_auto0 = self.cx.gc_threshold();
        let saved_budget = self.budget_ns.get();
        let api0 = self.api_cpu_ns.get();
        let script0 = self.script_cpu_ns.get();
        // (the OS's own thread clock, for the frame's total: on Windows another clock than thread_cpu_ns's cycles; on
        // Linux and macOS the thread's CPU time as u0 reads it, so k0 and the end's read serve both)
        let real0 = if OWN_OS_CLOCK && outer { host_sys::time::os_thread_cpu_ns() } else { 0 };
        let t0 = u0.user_ns;
        if outer {
            self.outer_t0.set(t0);
        }
        let k0 = u0.cpu_ns;
        let excused0 = self.excused.get();
        let w0 = now_ns();
        let saved = self.deadline_in_at(budget_ns, t0, w0);
        let wall_cap = self.deadlines.get().wall - w0;
        self.budget_ns.set(budget_ns);
        self.interrupted.set(Interrupt::No);
        self.depth.set(self.depth.get() + 1);
        self.drop_rejections(); // (a rejection is the fault of the call it happened in)
        let mut what = String::new();
        let mut result = None;
        let mut thrown = None;
        let mut ok = match self.cx.call(f, this, args) {
            Ok(v) => {
                result = Some(v);
                true
            }
            Err(Thrown) => {
                let exc = self.cx.take_exception();
                // (the function's own throw, handed back: not when it was the interrupt or out of memory)
                if keep_throw && self.interrupted.get() == Interrupt::No && !self.cx.heap_refused(false) {
                    thrown = Some(exc);
                    true
                } else {
                    what = self.describe(&exc);
                    false
                }
            }
        };
        if ok
            && self.interrupted.get() == Interrupt::No
            && let Err(w) = self.run_jobs()
        {
            what = w;
            ok = false;
        }
        if ok && let Some(w) = self.rejection_fault() {
            what = w;
            ok = false;
        }
        self.drop_rejections();
        // (the thread's user time, the API's synchronous calls in it included: they ran on the mod's thread, in the frame.
        // What a service does off this thread is on no budget, nor is the kernel's time for this one (page faults,
        // zram): that is shown, never counted. The script's own, apart, for the API calls' accounting)
        let u1 = host_sys::time::thread_usage();
        let k1 = u1.cpu_ns;
        let kernel = (k1 - k0 - (u1.user_ns - t0)).max(0);
        // (a compile no budget counts, deadline_push's, left out: of the call's time, the frame's and its cost)
        let excused = self.excused.get();
        let took = (u1.user_ns - t0 - (excused.0 - excused0.0)).max(0);
        let own = (took - (self.api_cpu_ns.get() - api0) - (self.script_cpu_ns.get() - script0)).max(0);
        self.script_cpu_ns.set(self.script_cpu_ns.get().saturating_add(own));
        let w1 = now_ns();
        let wall = (w1 - w0 - (excused.1 - excused0.1)).max(0);
        self.depth.set(self.depth.get() - 1);
        let timed_out = self.interrupted.get() != Interrupt::No;
        self.deadline_restore_at(saved, u1.user_ns, w1);
        self.budget_ns.set(saved_budget);
        if outer {
            if !self.uncounted.get() {
                self.frame_ns.set(self.frame_ns.get() + took);
            }
            let real =
                if OWN_OS_CLOCK { (host_sys::time::os_thread_cpu_ns() - real0).max(0) } else { (k1 - k0).max(0) };
            self.frame_os_cpu_ns.set(self.frame_os_cpu_ns.get().saturating_add(real));
            let mut c = self.cost.borrow_mut();
            c.cpu_ns += took;
            c.sys_ns += kernel;
            c.wall_ns += wall;
            let paged = match (faults0, u1.major_faults) {
                (Some(a), Some(b)) if c.major_faults >= 0 => {
                    c.major_faults += b - a;
                    b - a
                }
                _ => {
                    c.major_faults = -1;
                    0
                }
            };
            // (the PC's paging, not the mod's doing: information, never a fault)
            let now = now_ns();
            if paged > 0 && now - self.paged_at.get() > WARN_EVERY_NS {
                self.paged_at.set(now);
                host_sys::log::info(&format!(
                    "script runtime: {}: {paged} major page faults in one call ({at}), {:.1} ms on the wall clock and \
                     {:.1} ms in the kernel for {:.1} ms of its user CPU: the PC is paging (not counted against the mod)",
                    self.label,
                    say_ms(wall),
                    say_ms(kernel),
                    say_ms(took)
                ));
            }
            if self.cx.gc_threshold() != gc_auto0 {
                c.auto_gcs += 1; // (QuickJS-ng ran its own, inside an allocation)
            }
        }
        let mut over = false;
        if ok && took > budget_ns {
            // (in native code, where the interrupt is not asked: counted when it returns)
            what = format!("it ran {:.1} ms of CPU, over the {:.0} ms a callback may", say_ms(took), say_ms(budget_ns));
            ok = false;
            over = true;
        } else if ok && wall > wall_cap {
            // (a wait in native code past the hard cap: a hang, whatever the CPU did)
            what = format!(
                "it ran {:.1} ms on the wall clock, over its {:.0} ms hard cap",
                say_ms(wall),
                say_ms(wall_cap)
            );
            ok = false;
            over = true;
        }
        if frame_cut && (over || timed_out) {
            // (cut by what was left of the frame's budget, not by the callback's own)
            what = format!(
                "its script ran {:.1} ms in one frame, over {} ms of CPU",
                say_ms(self.frame_ns.get() + if outer { 0 } else { took }),
                MOD_FRAME_FAULT_NS / 1_000_000
            );
        }
        if (over || timed_out) && outer {
            // (where the time went: only now, as it is told; kept for inspect()'s breakdown)
            let line = cut(&cost_line(&self.cost.borrow(), before.as_ref()), 399);
            *self.last_cost.borrow_mut() = line.clone();
            what = format!("{what} ({line})");
        }
        let refused = self.cx.heap_refused(true);
        self.interrupted.set(Interrupt::No);
        if !ok {
            // (held far past its budget, in one builtin or the API's own code, where no interrupt reaches: stopped at
            // once, as a freeze of seconds a callback would never make 3 faults in a minute)
            let held = (over || timed_out) && took > budget_ns + OVERRUN_STOP_NS;
            let kind = if timed_out {
                FaultKind::Interrupted
            } else if over {
                FaultKind::OverBudget
            } else if refused {
                FaultKind::OutOfMemory
            } else if what.starts_with("a promise") || what.contains("promises were rejected") {
                FaultKind::Rejection
            } else {
                FaultKind::Threw
            };
            self.fault(kind, at, &cut(&what, 639));
            if held {
                self.stop(&format!(
                    "stopped at once: one call ({at}) held the game for {:.0} ms of CPU, more than {} ms past its budget",
                    say_ms(took),
                    OVERRUN_STOP_NS / 1_000_000
                ));
            }
            return Called::Faulted;
        }
        match (thrown, result) {
            (Some(t), _) => Called::Threw(t),
            (None, Some(r)) => Called::Returned(r),
            (None, None) => Called::Returned(self.cx.undefined()),
        }
    }

    // ---- the entry

    /// The entry module (a path inside the mod's folder) run within the entry's budget (1 s), its imports with it:
    /// why not when it did not.
    pub fn run_entry(&self, entry: &str, budget_ns: i64) -> Result<(), String> {
        self.cx.update_stack_top();
        let t0 = thread_user_ns();
        let w0 = now_ns();
        let ts0 = self.ts_ns.get();
        self.deadline_in(budget_ns);
        self.budget_ns.set(budget_ns);
        self.interrupted.set(Interrupt::No);
        self.depth.set(self.depth.get() + 1);
        let name = format!("/{entry}");
        let mut why = String::new();
        let mut ok = true;
        let mut def = None;
        let mut promise = None;
        if name.len() >= 1024 {
            why = "the entry's path is too long".into();
            ok = false;
        } else {
            match crate::modules::compile_module(self, &name) {
                Ok(m) => {
                    def = self.cx.module_def(&m);
                    match self.cx.eval_function(m) {
                        Ok(p) => promise = Some(p),
                        Err(Thrown) => {
                            why = self.describe_pending();
                            ok = false;
                        }
                    }
                }
                Err(Thrown) => {
                    why = self.describe_pending();
                    ok = false;
                }
            }
        }
        if ok && let Err(w) = self.run_jobs() {
            why = w;
            ok = false;
        }
        if ok && let Some(p) = promise.as_ref().filter(|p| self.cx.promise_state(p) == PromiseState::Rejected) {
            let r = self.cx.promise_result(p);
            why = self.describe(&r);
            ok = false;
        }
        drop(promise);
        // its namespace: what another mod calls (its exports), read by name at each call
        if ok && let Some(d) = def {
            match self.cx.module_namespace(d) {
                Ok(ns) => *self.exports.borrow_mut() = Some(ns),
                Err(Thrown) => self.cx.clear_exception(),
            }
        }
        self.depth.set(self.depth.get() - 1);
        // (compiling aside: the TypeScript compiler's time is no budget's)
        // (compiling aside: the TypeScript compiler's time is no budget's)
        let took = thread_user_ns() - t0 - (self.ts_ns.get() - ts0);
        let wall = now_ns() - w0;
        self.deadline_off();
        if ok && took > budget_ns {
            why = format!(
                "its entry module ran {:.0} ms of CPU ({:.0} ms on the wall clock), over the {} ms it may",
                say_ms(took),
                say_ms(wall),
                budget_ns / 1_000_000
            );
            ok = false;
        }
        if ok && let Some(w) = self.rejection_fault() {
            why = w;
            ok = false;
        }
        self.drop_rejections();
        if self.cx.heap_refused(true) && !ok {
            why = format!("out of memory: its heap is at the {} MB a mod may use", self.cx.heap().limit() >> 20);
        }
        if ok { Ok(()) } else { Err(why) }
    }

    // ---- faults and stops

    /// A fault: logged and counted; the mod is stopped at 3 in a minute. While another mod's call of an export runs
    /// here, the fault is that caller's ("a call of another mod's export": the caller pays, spec 9.8).
    pub fn fault(&self, kind: FaultKind, at: &str, what: &str) {
        let to = self.fault_to.borrow().as_ref().and_then(Weak::upgrade);
        if let Some(caller) = to {
            caller.fault(kind, "a call of another mod's export", &format!("{} ({at}): {what}", self.label));
            return;
        }
        let now = now_ns();
        self.frame_faulted.set(true);
        self.faults_total.set(self.faults_total.get() + 1);
        let stop = self.faults.borrow_mut().push(now);
        *self.last_error.borrow_mut() = cut(&format!("{at}: {what}"), 199);
        let line = cut(&format!("fault in {at}: {what}"), 255);
        *self.last_fault.borrow_mut() = line.clone();
        self.inspect(host_sys::log::Level::Warn, &line);
        if self.system {
            // (a system mod ships with Longshot: its fault is Longshot's bug, said as one)
            host_sys::log::error(&format!(
                "script runtime: the built-in mod {} faulted, a bug in Longshot (please report it with this log): fault \
                 in {at}: {what}",
                self.label
            ));
        } else {
            host_sys::log::warn(&format!("script runtime: {}: fault in {at}: {what}", self.label));
        }
        let _ = kind;
        if stop {
            if !self.stopped.get() {
                *self.stop_faults.borrow_mut() = Some(api::script::FaultStop {
                    count: u32::try_from(crate::limits::FAULTS).unwrap_or(u32::MAX),
                    at: cut(at, 99),
                    what: cut(what, 255),
                });
            }
            self.stop(&format!(
                "stopped after {} faults in a minute; the last, in {at}: {what}",
                crate::limits::FAULTS
            ));
        }
    }

    /// Stopped for the session (once; logged): its subscriptions are no longer called; it is destroyed by the reap,
    /// outside its own callbacks.
    pub fn stop(&self, why: &str) {
        if self.stopped.get() {
            return;
        }
        *self.stop_why.borrow_mut() = cut(why, 255);
        self.stopped.set(true);
        self.inspect(host_sys::log::Level::Warn, &self.stop_why.borrow());
        if self.system {
            host_sys::log::error(&format!(
                "script runtime: the built-in mod {} stopped, a bug in Longshot (please report it with this log): {why}",
                self.label
            ));
        } else {
            host_sys::log::warn(&format!("script runtime: {} {why}", self.label));
        }
    }

    fn inspect(&self, level: host_sys::log::Level, line: &str) {
        if let Some(f) = self.shared.inspect_log.borrow().as_ref() {
            f(&self.id, level, line);
        }
    }

    // ---- the frame

    /// The frame begins: its budgets start again.
    pub fn frame_begin(&self) {
        self.frame_ns.set(0);
        self.frame_os_cpu_ns.set(0);
        self.frame_faulted.set(false);
        self.stray_polls.set(0);
        *self.cost.borrow_mut() = Cost::default();
    }

    /// The collector, run when the heap grew by half since the last run (at least 256 KB): timed, and told apart in
    /// the frame's cost. QuickJS-ng's own is moved up to a net. Its CPU time.
    fn frame_gc(&self) -> i64 {
        if self.is_worker() || self.depth.get() > 0 || self.stopped.get() {
            return 0;
        }
        if self.cx.heap().used() < self.gc_next.get() {
            return 0;
        }
        self.cx.update_stack_top();
        let real0 = host_sys::time::os_thread_cpu_ns();
        let c0 = thread_user_ns();
        let w0 = now_ns();
        self.cx.run_gc();
        let real = (host_sys::time::os_thread_cpu_ns() - real0).max(0);
        self.frame_os_cpu_ns.set(self.frame_os_cpu_ns.get().saturating_add(real));
        let cpu = thread_user_ns() - c0;
        let wall = now_ns() - w0;
        {
            let mut c = self.cost.borrow_mut();
            c.gc_ns += wall;
            c.gcs += 1;
            c.cpu_ns += cpu;
            c.wall_ns += wall;
        }
        self.gcs_total.set(self.gcs_total.get() + 1);
        let (next, net) = gc_plan(self.cx.heap().used(), self.cx.heap().limit());
        self.gc_next.set(next);
        self.cx.set_gc_threshold(net);
        cpu
    }

    /// The frame ends for this mod: the collector, its numbers, its frame's budget. Its time this frame (for the
    /// all-mods warning).
    pub fn frame_end(&self, now: i64, frame: u64) -> i64 {
        let gc = self.frame_gc();
        let spent = self.frame_ns.get() + gc;
        if spent > self.frame_max_ns.get() {
            self.frame_max_ns.set(spent);
        }
        {
            let mut s = self.stats.borrow_mut();
            s.frame_ns = spent;
            s.frame_os_cpu_ns = self.frame_os_cpu_ns.get();
            s.frame_avg_ns = frame_average(s.frame_avg_ns, spent);
            s.frame_max_ns = self.frame_max_ns.get();
            s.heap = self.cx.heap().used();
            s.subs = self.bind.borrow().live_subs();
            s.faults = self.faults_total.get();
            s.last_error.clone_from(&self.last_error.borrow());
        }
        self.history.borrow_mut().push(spent, now);
        if spent > MOD_FRAME_WARN_NS {
            // (a slow frame: where its time went, kept as numbers for inspect())
            self.warnings_total.set(self.warnings_total.get() + 1);
            let faulted = self.frame_faulted.get() || self.frame_ns.get() > MOD_FRAME_FAULT_NS;
            *self.slow.borrow_mut() = Slow::keep(&self.cost.borrow(), frame, faulted);
        }
        self.gc_last_ns.set(self.cost.borrow().gc_ns);
        if self.stopped.get() {
            return spent;
        }
        if self.slow_bucket.borrow_mut().record(spent, now) {
            host_sys::log::warn(&format!(
                "script runtime: {}: sustained slowdown detected (accumulated overrun >= {} ms)",
                self.label,
                crate::limits::SLOW_BUCKET_NS / 1_000_000
            ));
        }
        // (one slow moment is one fault: a callback that faulted for it already is not counted again for the frame)
        if self.frame_ns.get() > MOD_FRAME_FAULT_NS && !self.frame_faulted.get() {
            let cost = cut(&cost_line(&self.cost.borrow(), None), 399);
            self.last_cost.borrow_mut().clone_from(&cost);
            let what = format!(
                "its script ran {:.1} ms in one frame, over {} ms of CPU ({cost})",
                say_ms(self.frame_ns.get()),
                MOD_FRAME_FAULT_NS / 1_000_000
            );
            self.fault(FaultKind::Frame, "the frame", &what);
        } else if spent > MOD_FRAME_WARN_NS && now - self.warned_at.get() > WARN_EVERY_NS {
            self.warned_at.set(now);
            let cost = cost_line(&self.cost.borrow(), None);
            host_sys::log::warn(&format!(
                "script runtime: {}: its script ran {:.1} ms of CPU in one frame (more than {} ms is warned about, more \
                 than {} ms is a fault): {cost}",
                self.label,
                say_ms(spent),
                MOD_FRAME_WARN_NS / 1_000_000,
                MOD_FRAME_FAULT_NS / 1_000_000
            ));
        }
        spent
    }

    /// Its numbers as the last frame's end made them.
    pub fn stats(&self) -> ModStats {
        self.stats.borrow().clone()
    }

    /// What `inspect()` reads beyond its stats.
    pub fn inspect_numbers(&self) -> InspectNumbers {
        InspectNumbers {
            history: self.history.borrow().frames(),
            warnings: self.warnings_total.get(),
            gcs: self.gcs_total.get(),
            gc_last_ns: self.gc_last_ns.get(),
            last_cost: self.last_cost.borrow().clone(),
            slow: self.slow.borrow().clone(),
            ts_ns: self.ts_ns.get(),
        }
    }

    /// Every value of the script's the runtime holds outside its heap's objects given back to its context, which
    /// stays: the first half of its end.
    pub fn free_values(&self) {
        self.drop_rejections();
        self.exports.borrow_mut().take();
        self.display.borrow_mut().take();
        self.make_error.borrow_mut().take();
        self.eval.borrow_mut().clear();
        self.testing.borrow_mut().step.take();
        let old = std::mem::take(&mut *self.bind.borrow_mut());
        old.release(&self.shared);
    }

    /// Its end: its values given back, the watchdog told, its context freed with the last reference.
    pub fn destroy(&self) {
        if !self.is_worker() {
            // (its workers first: one in a turn is left to end on its own thread, charging the mod's heap counter)
            let pool = self.shared.pool.borrow().clone();
            if let Some(p) = pool {
                p.gone(self.instance);
            }
        }
        watchdog::unregister(&self.watch);
        self.free_values();
    }
}

impl Hooks for ModState {
    fn interrupt(&self) -> bool {
        if self.watch.cancelled() {
            // (a worker stopped by its mod, from the main thread)
            self.interrupted.set(Interrupt::Cpu);
            return true;
        }
        if !self.deadlines.get().set() {
            // (a mod's code with no deadline set: a path that forgot one. Failed closed, by the work done: a few polls
            // are a getter's, 100 (about 10^6 of its steps) a loop's)
            let n = self.stray_polls.get() + 1;
            self.stray_polls.set(n);
            if n <= STRAY_POLLS {
                return false;
            }
            self.interrupted.set(Interrupt::Cpu);
            return true;
        }
        match self.past() {
            Past::No => false,
            Past::Cpu => {
                self.interrupted.set(Interrupt::Cpu);
                true
            }
            Past::Wall => {
                self.interrupted.set(Interrupt::Wall);
                true
            }
        }
    }

    fn rejection(&self, cx: &Context, promise: &Val, reason: &Val, handled: bool) {
        let mut r = self.rejected.borrow_mut();
        if handled {
            // (a handler came after all: not a fault)
            if let Some(i) = r.iter().position(|(p, _)| cx.strict_eq(p, promise)) {
                r.remove(i);
            }
            return;
        }
        if r.len() >= REJECTIONS_KEPT {
            self.rejected_more.set(self.rejected_more.get() + 1);
            return;
        }
        r.push((promise.clone(), reason.clone()));
    }

    fn normalize(&self, _cx: &Context, base: &str, name: &str) -> JsResult<String> {
        crate::modules::normalize(self, base, name)
    }

    fn load(&self, _cx: &Context, name: &str, attributes: &Val) -> JsResult<ModuleDef> {
        crate::modules::load(self, name, attributes)
    }
}

/// QuickJS-ng as the [`Engine`](crate::engine::Engine): its runtimes share one thread's [`Shared`] state.
pub struct QuickJs {
    pub(crate) shared: Rc<Shared>,
}

impl QuickJs {
    /// The engine over the generated tables, with the services' native members.
    #[must_use]
    pub fn new(natives: &'static [crate::natives::NativeSpec]) -> Self {
        let shared = Shared::new(crate::bind::tables::tables(), natives, Arc::new(Settlements::default()));
        Self { shared }
    }
}

/// Makes a runtime on `shared`: its context, the API's objects and the prelude (under the entry's budget).
pub(crate) fn make(
    host: RuntimeHost,
    limits: &crate::engine::Limits,
    shared: &Rc<Shared>,
) -> Result<Rc<ModState>, EngineError> {
    let m = ModState::create(host, limits.heap, limits.stack, Rc::clone(shared))?;
    m.cx.update_stack_top();
    m.deadline_in(ENTRY_NS);
    let r = crate::bind::setup(&m);
    m.deadline_off();
    match r {
        Ok(()) => {
            if !m.is_worker() {
                shared.mods.borrow_mut().push(Rc::downgrade(&m));
            }
            Ok(m)
        }
        Err(e) => {
            m.destroy();
            Err(e)
        }
    }
}

impl crate::engine::Engine for QuickJs {
    type Runtime = QjsRuntime;

    fn create(&self, limits: &crate::engine::Limits, host: RuntimeHost) -> Result<QjsRuntime, EngineError> {
        make(host, limits, &self.shared).map(|state| QjsRuntime { state })
    }
}

/// One QuickJS-ng runtime, as the engine-neutral [`Runtime`](crate::engine::Runtime). Dropping it ends it.
pub struct QjsRuntime {
    pub(crate) state: Rc<ModState>,
}

impl Drop for QjsRuntime {
    fn drop(&mut self) {
        self.state.destroy();
    }
}

impl QjsRuntime {
    fn fault(&self, at: &str) -> Fault {
        let s = &self.state;
        if s.stopped.get() && s.last_error.borrow().is_empty() {
            return Fault::new(FaultKind::Stopped, at, s.stop_why.borrow().clone());
        }
        Fault::new(FaultKind::Threw, at, s.last_error.borrow().clone())
    }
}

impl crate::engine::Runtime for QjsRuntime {
    fn run_entry(&mut self, path: &str, deadline: Deadline) -> Result<(), Fault> {
        self.state.run_entry(path, deadline.budget_ns).map_err(|why| Fault::new(FaultKind::Entry, "its entry", why))
    }

    fn call(
        &mut self,
        callback: api::CallbackId,
        args: &[api::Value],
        deadline: Deadline,
    ) -> Result<api::Value, Fault> {
        let s = &self.state;
        let at = "a callback";
        let Some(f) = crate::bind::callback_fn(s, callback.0) else {
            return Err(Fault::new(FaultKind::Stopped, at, "the callback is gone"));
        };
        let mut js = Vec::with_capacity(args.len());
        for a in args {
            match crate::bind::values::to_js(s, a, false) {
                Ok(v) => js.push(v),
                Err(Thrown) => {
                    s.cx.clear_exception();
                    return Err(Fault::new(FaultKind::Host, at, "its arguments could not be made: out of memory"));
                }
            }
        }
        match s.call_ex(&f, &s.cx.undefined(), &js, at, deadline.budget_ns, false) {
            Called::Returned(v) => {
                // (its toJSON and getters are the mod's code: under a deadline of their own)
                let saved = s.deadline_in(DESCRIBE_NS);
                let conv = crate::bind::values::to_value(s, &v);
                s.deadline_restore(saved);
                let cut = s.interrupted.replace(Interrupt::No) != Interrupt::No;
                match conv {
                    Ok(crate::bind::values::Arg::Ok(v)) => Ok(v),
                    Ok(crate::bind::values::Arg::Refused(why)) => Err(Fault::new(FaultKind::Threw, at, why)),
                    Err(Thrown) if cut => {
                        s.cx.clear_exception();
                        Err(Fault::new(FaultKind::OverBudget, at, "its result's toJSON or getters ran out of time"))
                    }
                    Err(Thrown) => Err(Fault::new(FaultKind::Threw, at, s.describe_pending())),
                }
            }
            Called::Threw(_) | Called::Faulted => Err(self.fault(at)),
        }
    }

    fn heap(&self) -> HeapStats {
        self.state.heap_stats()
    }

    fn collect(&mut self) {
        self.state.cx.update_stack_top();
        self.state.cx.run_gc();
    }

    fn interrupt_handle(&self) -> InterruptHandle {
        self.state.interrupt_handle()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::engine::Limits;
    use crate::limits::CALLBACK_NS;

    fn runtime(dir: &std::path::Path) -> Rc<ModState> {
        let shared = Shared::new(
            crate::bind::tables::fake::tables(Vec::new(), Vec::new()),
            &[],
            Arc::new(Settlements::default()),
        );
        let host = RuntimeHost::for_mod(ModId::new("me/test"), dir.to_path_buf(), false);
        make(host, &Limits::default(), &shared).expect("a runtime")
    }

    fn with_entry(src: &str) -> (Rc<ModState>, Result<(), String>) {
        // (no file is read: the entry is a made source; the folder need not exist)
        let dir = std::path::PathBuf::from("/nonexistent/longshot-script-test");
        let m = runtime(&dir);
        m.made.borrow_mut().push(MadeSource { name: "/main.js".into(), src: src.into() });
        let r = m.run_entry("main.js", ENTRY_NS);
        (m, r)
    }

    /// Hits a bench times (`cargo test -p script --release -- --ignored hit_cost --nocapture`).
    const HITS: u32 = 200_000;

    fn per_hit(what: &str, mut f: impl FnMut(u32)) -> f64 {
        for i in 0..HITS / 10 {
            f(i); // (warm)
        }
        let t = std::time::Instant::now();
        for i in 0..HITS {
            f(i);
        }
        let ns = t.elapsed().as_nanos() as f64 / f64::from(HITS);
        println!("hit_cost: {what}: {ns:.0} ns a hit");
        ns
    }

    /// What a worker site's synchronous TypeScript handler costs a hit (mod-ownership.md, extension 4, option B):
    /// QuickJS-ng's call of a small handler over the text mod's site's arguments (game/mods/text), with their marshalling, bare and with
    /// the mod runtime's budgeted call around it. Game-free, timed: run through the queue, never in CI's plain tests.
    #[test]
    #[ignore = "a timing, run on its own: cargo test -p script --release -- --ignored hit_cost --nocapture"]
    fn hit_cost_of_a_script_handler() {
        let (m, r) = with_entry("");
        assert_eq!(r, Ok(()));
        // (the bare calls run with no deadline: the entry's would interrupt them once past)
        m.deadline_off();
        let cx = &m.cx;
        // (positional numbers in, a number out: the least a call can marshal)
        let pos = cx
            .eval_global("(function (anim, letters, time) { return letters === 0 ? time : time * 2; })", "b.js", true)
            .unwrap();
        per_hit("QuickJS call, 3 numbers in, 1 out (bare)", |i| {
            let args = [cx.float64(f64::from(0x8500_0000u32)), cx.uint32(i & 15), cx.float64(1.0 / 60.0)];
            let v = cx.call(&pos, &cx.undefined(), &args).unwrap();
            std::hint::black_box(cx.to_f64(&v).unwrap());
        });
        // (a draft record, as a serial filter gets one: made, handed in, its field read back)
        let rec = cx.eval_global("(function (a) { if (a.letters !== 0) a.time = a.time * 2; })", "b.js", true).unwrap();
        per_hit("QuickJS call, a draft record of 3 fields, 1 read back (bare)", |i| {
            let a = cx.new_object().unwrap();
            cx.define(&a, "anim", cx.float64(f64::from(0x8500_0000u32)), 7).unwrap();
            cx.define(&a, "letters", cx.uint32(i & 15), 7).unwrap();
            cx.define(&a, "time", cx.float64(1.0 / 60.0), 7).unwrap();
            cx.call(&rec, &cx.undefined(), std::slice::from_ref(&a)).unwrap();
            std::hint::black_box(cx.to_f64(&cx.get(&a, "time").unwrap()).unwrap());
        });
        // (Text size as a script: four guest reads through native calls, as a memory API would answer them)
        let read = cx
            .new_function("read", 2, |cx, _, a| {
                let base = cx.to_f64(&a[0])?;
                Ok(cx.float64(std::hint::black_box(base + 8.0)))
            })
            .unwrap();
        let make = cx
            .eval_global(
                "(function (read) { return function (anim, letters, time) { if (letters === 0) return time; \
                 const w = read(anim, 0x28); if (read(w, 0x08) === 0) return time; \
                 const x = read(w, 0x28), y = read(w, 0x38); return time * 2 + (x + y) * 0; }; })",
                "b.js",
                true,
            )
            .unwrap();
        let size = cx.call(&make, &cx.undefined(), &[read]).unwrap();
        // (budgeted: a native call is where the interrupt looks at the deadline, so a bare call would be cut)
        per_hit("ModState::call_ex, 3 numbers, 4 native reads (budgeted)", |i| {
            let args = [cx.float64(f64::from(0x8500_0000u32)), cx.uint32(1 + (i & 15)), cx.float64(1.0 / 60.0)];
            let v = m.call_ex(&size, &cx.undefined(), &args, "bench", 1_000_000, false);
            assert!(matches!(v, Called::Returned(_)), "the handler faulted: {:?}", m.last_error.borrow());
            m.frame_ns.set(0);
        });
        // (the mod runtime's own call: budget, deadline, the CPU and wall clocks, the jobs after)
        per_hit("ModState::call_ex, 3 numbers in (budgeted)", |i| {
            let args = [cx.float64(f64::from(0x8500_0000u32)), cx.uint32(i & 15), cx.float64(1.0 / 60.0)];
            std::hint::black_box(m.call_ex(&pos, &cx.undefined(), &args, "bench", 1_000_000, false));
            m.frame_ns.set(0); // (no frame budget in a bench)
        });
        m.destroy();
    }

    #[test]
    fn the_prelude_cuts_eval_and_makes_the_error_classes() {
        let (m, r) = with_entry(
            "import * as l from 'longshot';\n\
             if (typeof eval !== 'undefined') throw new Error('eval is there');\n\
             if (!(new l.ArgumentError('x', {}) instanceof l.LongshotError)) throw new Error('no classes');\n\
             let threw = false; try { Function('return 1'); } catch (e) { threw = true; }\n\
             if (!threw) throw new Error('Function makes code');\n\
             if (!Object.isFrozen(Array.prototype)) throw new Error('not frozen');\n",
        );
        assert_eq!(r, Ok(()), "{:?}", m.last_error.borrow());
        m.destroy();
    }

    /// The entry `src` runs to its end (its own checks throw on a wrong answer).
    fn entry_passes(src: &str) {
        let (m, r) = with_entry(src);
        let why = format!("{:?}", m.last_error.borrow());
        // (destroyed before the assert, so a failing test leaves no runtime with the watchdog)
        m.destroy();
        assert_eq!(r, Ok(()), "{why}");
    }

    // Most of Array.prototype's C walks a length with no step of the interpreter, so no budget stops it before it
    // returns: the prelude refuses a length past 2^22 (8,388,608 here: twice that) before the C starts. These check that
    // the length the C walks is one the prelude saw. (On main each walked 2^23 indices; with a length of 2^40, hours.)

    #[test]
    fn concat_refuses_a_spreadable_function_past_the_cap() {
        entry_passes(
            "const f = function () {};\n\
             Object.defineProperty(f, 'length', { value: 2 ** 23 });\n\
             f[Symbol.isConcatSpreadable] = true;\n\
             let e = null; try { [].concat(f); } catch (x) { e = x; }\n\
             if (!(e instanceof RangeError)) throw new Error('walked: ' + e);\n",
        );
    }

    #[test]
    fn concat_reads_is_concat_spreadable_once() {
        // (false to the first read, true to the next: an item not spread is one element)
        entry_passes(
            "let reads = 0;\n\
             const o = { length: 2 ** 23, get [Symbol.isConcatSpreadable]() { return reads++ > 0; } };\n\
             const r = [].concat(o);\n\
             if (r.length !== 1 || r[0] !== o || reads !== 1) throw new Error('length ' + r.length + ', ' + reads + ' reads');\n",
        );
    }

    #[test]
    fn concat_refuses_a_result_past_the_cap() {
        // (each item under the cap, the three together over it)
        entry_passes(
            "const a = []; a.length = 2 ** 21 + 1;\n\
             let e = null; try { [].concat(a, a, a); } catch (x) { e = x; }\n\
             if (!(e instanceof RangeError)) throw new Error('walked: ' + e);\n",
        );
    }

    #[test]
    fn concat_reads_a_length_when_it_walks_it() {
        // (the species' constructor runs before the items are walked, and lengthens one)
        entry_passes(
            "const b = [];\n\
             const a = [];\n\
             Object.defineProperty(a, 'constructor', { value: { [Symbol.species]: function () { b.length = 2 ** 23; return []; } } });\n\
             let e = null; try { a.concat(b); } catch (x) { e = x; }\n\
             if (!(e instanceof RangeError)) throw new Error('walked: ' + e);\n\
             const c = [], d = [];\n\
             Object.defineProperty(d, 0, { get() { c.length = 2 ** 23; return 1; } });\n\
             e = null; try { d.concat(c); } catch (x) { e = x; }\n\
             if (!(e instanceof RangeError)) throw new Error('an element\\'s getter: walked: ' + e);\n\
             const f = [1], g = [];\n\
             Object.defineProperty(g, 0, { get() { f.length = 2 ** 23; return 2; } });\n\
             const r = f.concat(g);\n\
             if (r.length !== 2 || r[1] !== 2) throw new Error('an item copied before a getter lengthened it: ' + r.length);\n",
        );
    }

    #[test]
    fn concat_resolves_the_species_in_the_engines_order() {
        // (a constructor that is a Proxy over a revoked Proxy is refused by the engine before the outer Proxy's species is read)
        entry_passes(
            "const { proxy, revoke } = Proxy.revocable(function () {}, {}); revoke();\n\
             let asked = 0;\n\
             const outer = new Proxy(proxy, { get(t, k) { asked++; return undefined; } });\n\
             const a = []; Object.defineProperty(a, 'constructor', { value: outer });\n\
             let e = null; try { a.concat([1]); } catch (x) { e = x; }\n\
             if (!(e instanceof TypeError) || asked !== 0) throw new Error('the order: ' + e + ', ' + asked);\n",
        );
    }

    #[test]
    fn concat_reads_no_prototype_of_a_species_constructor() {
        // (native concat reads neither a constructor Proxy's getPrototypeOf nor the prototype of a species Proxy)
        entry_passes(
            "const ctor = new Proxy(function () {}, { getPrototypeOf() { throw new Error('getPrototypeOf'); }, get(t, k) { if (k === Symbol.species) return undefined; return t[k]; } });\n\
             const a = [1]; Object.defineProperty(a, 'constructor', { value: ctor });\n\
             if (a.concat([2]).length !== 2) throw new Error('length');\n\
             const sp = new Proxy(function () {}, { get(t, k) { if (k === 'prototype') throw new Error('prototype'); return t[k]; }, construct() { return []; } });\n\
             const b = [1]; Object.defineProperty(b, 'constructor', { value: { [Symbol.species]: sp } });\n\
             if (b.concat([2]).length !== 2) throw new Error('species');\n",
        );
    }

    #[test]
    fn concat_sets_the_species_result_length_once_and_keeps_holes_across_chunks() {
        entry_passes(
            "let sets = 0;\n\
             const a = [1]; Object.defineProperty(a, 'constructor', { value: { [Symbol.species]: function (n) { return new Proxy([], { set(t, k, v) { if (k === 'length') sets++; t[k] = v; return true; } }); } } });\n\
             a.concat([2]);\n\
             if (sets !== 1) throw new Error('length written ' + sets + ' times');\n\
             const big = new Array(10000).fill(1);\n\
             Object.defineProperty(big, 0, { configurable: true, get() { big.length = 100; return 1; } });\n\
             const r = big.concat(['x']);\n\
             if (r.length !== 10001 || r[10000] !== 'x') throw new Error('moved: ' + r.length + ' ' + r[10000]);\n",
        );
    }

    #[test]
    fn concat_copies_long_arrays_as_it_copies_short_ones() {
        // (32 elements of a plain array or more are copied a chunk at a time by the engine's slice and push: holes,
        // undefined, getters, a last chunk shorter than the others, and lengths that move at and between chunks)
        entry_passes(
            "const is = (ok, what) => { if (!ok) throw new Error(what); };\n\
             const a = Array.from({ length: 10000 }, (_, i) => i), b = a.slice();\n\
             b[5] = undefined; delete b[4095]; delete b[4096]; delete b[9999]; b.length = 10000;\n\
             const r = a.concat('x', b, a);\n\
             is(r.length === 30001 && r[9999] === 9999 && r[10000] === 'x', 'the first and a value: ' + r.length);\n\
             is(r[10006] === undefined && 10006 in r, 'undefined kept');\n\
             is(!(14096 in r) && !(14097 in r) && !(20000 in r) && r[14098] === 4097, 'holes kept');\n\
             for (let i = 0; i < 10000; i++) is(r[20001 + i] === i, 'after a trailing hole: ' + i);\n\
             is(a.length === 10000 && b.length === 10000, 'the items as they were');\n\
             const reads = [];\n\
             const g = a.slice();\n\
             for (const k of [1, 4097]) Object.defineProperty(g, k, { get() { reads.push(k); if (k === 4097) g.length = 5000; return -k; } });\n\
             const s = [].concat(g, 'end');\n\
             is(reads.join() === '1,4097' && s[1] === -1 && s[4097] === -4097, 'each getter once: ' + reads);\n\
             is(s.length === 10001 && s[4999] === 4999 && !(5000 in s) && s[10000] === 'end', 'shortened as it is read: ' + s.length);\n\
             class Mine extends Array { static get [Symbol.species]() { throw new Error('an item\\'s species asked'); } }\n\
             const m = [].concat(Mine.from(a));\n\
             is(!(m instanceof Mine) && m.length === 10000 && m[9999] === 9999, 'an item of a subclass');\n",
        );
    }

    #[test]
    fn concat_chunks_ignore_a_constructor_an_element_getter_installs() {
        entry_passes(
            "let called = 0;\n\
             const big = new Array(10000).fill(1);\n\
             Object.defineProperty(big, 0, { configurable: true, get() {\n\
               Object.defineProperty(big, 'constructor', { configurable: true, value: { [Symbol.species]: function () { called++; return {}; } } });\n\
               return 1;\n\
             } });\n\
             const r = [].concat(big);\n\
             if (called !== 0) throw new Error('species called ' + called);\n\
             if (!Array.isArray(r) || r.length !== 10000 || r[9999] !== 1) throw new Error('result ' + r.length);\n",
        );
    }

    #[test]
    fn a_proxys_to_string_does_not_read_its_length() {
        entry_passes(
            "const p = new Proxy({ length: 2, join() { return 'joined'; } }, { get(o, k) { if (k === 'length') throw new Error('length read'); return o[k]; } });\n\
             if (Array.prototype.toString.call(p) !== 'joined') throw new Error('toString');\n",
        );
    }

    #[test]
    fn a_proxys_length_is_checked_at_each_read() {
        // (a trap that answers 0 to the first read, the real length after: join's C, which never asks the interrupt,
        // walked 2^23)
        entry_passes(
            "const t = []; t[2 ** 23 - 1] = 'x';\n\
             let reads = 0;\n\
             const p = new Proxy(t, { get(o, k) { return k === 'length' && reads++ === 0 ? 0 : o[k]; } });\n\
             const s = p.join('');\n\
             if (s !== '') throw new Error('walked ' + s.length);\n\
             let gets = 0;\n\
             const q = new Proxy({}, {\n\
               getOwnPropertyDescriptor(o, k) { return k === 'length' ? { value: 0, writable: true, enumerable: true, configurable: true } : undefined; },\n\
               get(o, k) { return k === 'length' ? (gets++, 2 ** 23) : undefined; },\n\
             });\n\
             for (const m of Object.getOwnPropertyNames(Array.prototype)) {\n\
               if (typeof Array.prototype[m] !== 'function' || ['constructor', 'values', 'keys', 'entries', 'flat', 'flatMap', 'concat', 'toString'].includes(m)) continue;\n\
               let e = null; try { Array.prototype[m].call(q, () => false, 0); } catch (x) { e = x; }\n\
               if (!(e instanceof RangeError)) throw new Error(m + ' walked: ' + e + ', ' + gets + ' reads');\n\
             }\n\
             let first = 0;\n\
             const r = new Proxy({}, { get(o, k) { return k === 'length' ? (first++ ? 2 ** 23 : 0) : undefined; } });\n\
             const polled = ['every', 'some', 'forEach', 'map', 'filter', 'reduce', 'reduceRight', 'find', 'findIndex', 'findLast', 'findLastIndex', 'includes', 'indexOf', 'lastIndexOf', 'toString'];\n\
             for (const m of Object.getOwnPropertyNames(Array.prototype)) {\n\
               if (typeof Array.prototype[m] !== 'function' || polled.includes(m) || ['constructor', 'values', 'keys', 'entries', 'flat', 'flatMap', 'concat'].includes(m)) continue;\n\
               first = 0;\n\
               let e = null; try { Array.prototype[m].call(r, () => 0, 0); } catch (x) { e = x; }\n\
               if (first > 1 && !(e instanceof RangeError)) throw new Error(m + ' walked a length it did not check: ' + e);\n\
             }\n",
        );
    }

    #[test]
    fn a_polled_method_over_a_proxy_is_cut_by_the_interrupt() {
        // (the methods that get a Proxy unwrapped rest on the engine's walk asking the interrupt: a length that answers 1
        // to the guard and 2^20 to the C is walked until the CPU budget cuts it, never to its end. For find, findIndex,
        // findLast and findLastIndex the callback runs at every index, holes included, so the interpreter's own check at
        // a call cuts them too: this pins the loop's for the others)
        for m in [
            "every",
            "some",
            "forEach",
            "map",
            "filter",
            "reduce",
            "reduceRight",
            "find",
            "findIndex",
            "findLast",
            "findLastIndex",
            "includes",
            "indexOf",
            "lastIndexOf",
        ] {
            let (md, r) = with_entry("");
            assert_eq!(r, Ok(()));
            let f = clock_fn(&md, || host_sys::fake::spend_user(100_000_000));
            let every = m == "every";
            let from = if m == "lastIndexOf" { "2 ** 33" } else { "0" };
            // (no JavaScript runs in the walk: the length is a getter on the target, read by the guard, then by the
            // engine, which finds the clock past the budget at its first poll. A walk no poll cut comes to its end, and
            // `walked` is set before anything else asks the interrupt)
            let src = format!(
                "(function (f) {{ let n = 0; const p = new Proxy({{ get length() {{ if (n++ === 1) f(); return n > 1 ? 2 ** 20 : 1; }} }}, {{}});\
                 globalThis.walked = false; Array.prototype.{m}.call(p, () => {every}, {from}); globalThis.walked = true; }})"
            );
            assert!(!call_with(&md, &src, f), "{m} was not cut");
            let e = md.last_error.borrow().clone();
            assert!(e.contains("past the 50 ms of CPU it may"), "{m}: {e}");
            assert!(md.cx.eval_global("if (walked) throw 1;", "t.js", false).is_ok(), "{m} walked to its end");
            md.destroy();
        }
    }

    #[test]
    fn a_long_string_as_an_array_is_refused() {
        // (a string's length is its array length: join's C walks it)
        entry_passes(
            "let e = null; try { Array.prototype.join.call('x'.repeat(2 ** 23)); } catch (x) { e = x; }\n\
             if (!(e instanceof RangeError)) throw new Error('walked: ' + e);\n",
        );
    }

    #[test]
    fn the_proxy_around_a_mods_answers_to_none_of_its_traps() {
        // (the language checks a trap's answer against the Proxy's target: around the mod's own Proxy, a fixed length of
        // 1.5 was refused, and the mod's descriptor trap asked after a write that had worked)
        entry_passes(
            "const t = { 0: 'a' }; Object.defineProperty(t, 'length', { value: 1.5 });\n\
             if (Array.prototype.join.call(new Proxy(t, {}), '-') !== 'a') throw new Error('a fixed length of 1.5');\n\
             const a = [0];\n\
             const p = new Proxy(a, {\n\
               set(o, k, v) { o[k] = v; return true; },\n\
               getOwnPropertyDescriptor(o, k) { if (k === '0') throw new Error('asked after the write'); return Reflect.getOwnPropertyDescriptor(o, k); },\n\
             });\n\
             Array.prototype.fill.call(p, 7, 0, 1);\n\
             if (a[0] !== 7) throw new Error('not written');\n\
             const odd = new Proxy([1], { has(o, k) { return k !== 'length' && k in o; }, deleteProperty(o, k) { return true; } });\n\
             Array.prototype.join.call(odd); Array.prototype.fill.call(odd, 0);\n\
             const s = Array.prototype.slice.call(new Proxy([1, 2, 3], {}), 1);\n\
             if (!Array.isArray(s) || s.join() !== '2,3') throw new Error('sliced: ' + s);\n\
             class Mine extends Array {}\n\
             if (!(Array.prototype.slice.call(new Proxy(Mine.from([1, 2]), {}), 1) instanceof Mine)) throw new Error('the species of a Proxy');\n\
             const notArray = new Proxy({ length: 1, 0: 1, constructor: { [Symbol.species]: Mine } }, {});\n\
             if (Array.prototype.slice.call(notArray, 0) instanceof Mine) throw new Error('a species for what is no array');\n\
             const h = [1, , ];\n\
             Array.prototype.reverse.call(new Proxy(h, {}));\n\
             if (0 in h || h[1] !== 1) throw new Error('a delete not passed on');\n",
        );
    }

    #[test]
    fn a_long_string_search_walks_the_length_it_read() {
        // (the search for a string past 4,096 characters, done here: a whole length, read once)
        entry_passes(
            "const needle = 'x'.repeat(5000);\n\
             const half = new Proxy({ 0: needle, get length() { return 1.5; } }, {});\n\
             if (Array.prototype.lastIndexOf.call(half, needle) !== 0) throw new Error('a length of 1.5');\n\
             if (Array.prototype.indexOf.call(half, needle) !== 0 || !Array.prototype.includes.call(half, needle)) throw new Error('not found');\n\
             let reads = 0;\n\
             const grows = new Proxy({ 0: needle, 2: needle, get length() { return reads++ ? 3 : 1; } }, {});\n\
             const i = Array.prototype.lastIndexOf.call(grows, needle);\n\
             if (i !== 0 || reads !== 1) throw new Error('found at ' + i + ' after ' + reads + ' reads');\n\
             let e = null; try { Array.prototype.indexOf.call({ length: 2 ** 23 }, needle); } catch (x) { e = x; }\n\
             if (!(e instanceof RangeError)) throw new Error('searched past the cap: ' + e);\n",
        );
    }

    #[test]
    fn concat_and_a_proxys_methods_keep_their_results() {
        // (what a mod's ordinary use gives, the same as the language's own)
        entry_passes(
            "const same = (a, b, what) => { if (JSON.stringify(a) !== JSON.stringify(b)) throw new Error(what + ': ' + JSON.stringify(a)); };\n\
             same([1, 2].concat([3], 4, [[5]], 'six'), [1, 2, 3, 4, [5], 'six'], 'arrays and values');\n\
             const holes = [1, , 3].concat([, 5]);\n\
             if (holes.length !== 5 || 1 in holes || 3 in holes) throw new Error('holes kept: ' + holes.length);\n\
             same([].concat({ length: 2, 0: 'a', 1: 'b', [Symbol.isConcatSpreadable]: true }), ['a', 'b'], 'a spreadable object');\n\
             const kept = [7, 8]; kept[Symbol.isConcatSpreadable] = false;\n\
             const r = [0].concat(kept);\n\
             if (r.length !== 2 || r[1] !== kept) throw new Error('an array made not spreadable');\n\
             const n = Array.prototype.concat.call(1, 2);\n\
             if (n.length !== 2 || typeof n[0] !== 'object' || n[1] !== 2) throw new Error('a primitive this');\n\
             class Mine extends Array {}\n\
             const m = Mine.from([1]).concat([2]);\n\
             if (!(m instanceof Mine) || m.length !== 2) throw new Error('the species');\n\
             if ([].concat.length !== 1 || [].concat.name !== 'concat') throw new Error('its length and name');\n\
             if ([].concat([1, ,]).length !== 2) throw new Error('a trailing hole');\n\
             let lr = 0;\n\
             const grows = { [Symbol.isConcatSpreadable]: true, get length() { return lr++ ? 2 ** 23 : 1; } };\n\
             if ([].concat(grows).length !== 1 || lr !== 1) throw new Error('a length read twice');\n\
             const odd = []; Object.defineProperty(odd, 'constructor', { value: { [Symbol.species]: 5 } });\n\
             let te = null; try { odd.concat(); } catch (x) { te = x; }\n\
             if (!(te instanceof TypeError)) throw new Error('a species that is no constructor: ' + te);\n\
             const p = new Proxy([3, 1, 2], {});\n\
             p.push(4);\n\
             if (p.sort() !== p || p.reverse() !== p || p.reverse() !== p) throw new Error('a Proxy given back as itself');\n\
             same([...p], [1, 2, 3, 4], 'a Proxy pushed and sorted');\n\
             if (p.indexOf(3) !== 2 || p.join('-') !== '1-2-3-4') throw new Error('a Proxy searched and joined');\n\
             for (const m of ['every', 'some', 'forEach', 'map', 'filter', 'find', 'findIndex', 'findLast', 'findLastIndex']) {\n\
               let given = true; p[m]((v, i, a) => { given = given && a === p; return m === 'every'; });\n\
               if (!given) throw new Error(m + ': a callback not given the Proxy itself');\n\
             }\n\
             for (const m of ['reduce', 'reduceRight']) {\n\
               let given = true; p[m]((acc, v, i, a) => { given = given && a === p; return acc; }, 0);\n\
               if (!given) throw new Error(m + ': a callback not given the Proxy itself');\n\
             }\n\
             if (p.toString() !== '1,2,3,4') throw new Error('a Proxy as text');\n\
             const seen = [];\n\
             const w = new Proxy([], { set(t, k, v, r) { seen.push(r === w); t[k] = v; return true; } });\n\
             w.push(1, 2); w.fill(0);\n\
             if (seen.length === 0 || seen.includes(false)) throw new Error('writes with the Proxy as their receiver');\n",
        );
    }

    /// The callback `src` (a function of one argument, the native `f`), called under the 50 ms callback budget.
    fn call_with(m: &Rc<ModState>, src: &str, f: Val) -> bool {
        let cb = m.cx.eval_global(src, "t.js", true).expect("the callback");
        m.call(&cb, &[f], "a test callback", CALLBACK_NS)
    }

    /// A native that moves the host's fake clocks (the tests' clock: nothing else moves it) by `step`.
    fn clock_fn(m: &Rc<ModState>, step: impl Fn() + 'static) -> Val {
        m.cx.new_function("clock", 0, move |cx, _, _| {
            step();
            Ok(cx.undefined())
        })
        .unwrap()
    }

    #[test]
    fn a_callback_past_its_cpu_budget_is_interrupted() {
        // (each call spends 10 ms of user time: the script's loop is cut at the next poll past 50 ms)
        let (m, r) = with_entry("");
        assert_eq!(r, Ok(()));
        let f = clock_fn(&m, || host_sys::fake::spend_user(10_000_000));
        assert!(!call_with(&m, "(function (f) { for (;;) f(); })", f));
        let e = m.last_error.borrow().clone();
        assert!(e.contains("past the 50 ms of CPU it may"), "{e}");
        m.destroy();
    }

    #[test]
    fn a_stall_on_the_wall_clock_never_faults_a_callback() {
        // (a page fault or a disk read: the thread waits off its core, 150 ms, three times the old 50 ms cap)
        let (m, r) = with_entry("");
        assert_eq!(r, Ok(()));
        let f = clock_fn(&m, || host_sys::fake::wait(150_000_000));
        assert!(call_with(&m, "(function (f) { f(); let n = 0; for (let i = 0; i < 1000; i++) n += i; })", f));
        assert_eq!(m.faults_total.get(), 0, "{}", m.last_error.borrow());
        m.destroy();
    }

    #[test]
    fn the_kernels_time_is_no_budgets() {
        // (41 major page faults and zram: 40 ms of the thread's CPU in the kernel, 1 ms of its own user time)
        let (m, r) = with_entry("");
        assert_eq!(r, Ok(()));
        let f = clock_fn(&m, || {
            host_sys::fake::spend_sys(40_000_000);
            host_sys::fake::spend_user(1_000_000);
        });
        assert!(call_with(&m, "(function (f) { f(); })", f));
        assert_eq!(m.faults_total.get(), 0, "{}", m.last_error.borrow());
        let c = m.cost.borrow().clone();
        assert_eq!((c.cpu_ns, c.sys_ns), (1_000_000, 40_000_000), "user time counted, the kernel's shown");
        m.destroy();
    }

    #[test]
    fn user_time_past_the_budget_faults_even_inside_a_native() {
        // (60 ms of user time in one native call, where no interrupt reaches: a fault when it returns)
        let (m, r) = with_entry("");
        assert_eq!(r, Ok(()));
        let f = clock_fn(&m, || host_sys::fake::spend_user(60_000_000));
        assert!(!call_with(&m, "(function (f) { f(); })", f));
        let e = m.last_error.borrow().clone();
        assert!(e.contains("it ran 60.0 ms of CPU, over the 50 ms a callback may"), "{e}");
        m.destroy();
    }

    #[test]
    fn the_wall_clock_guards_against_a_hang() {
        // (5 s and a little more pass on the wall clock with no CPU: the guard interrupts at the loop's next poll)
        let (m, r) = with_entry("");
        assert_eq!(r, Ok(()));
        let f = clock_fn(&m, || host_sys::fake::wait(5_000_000_001));
        assert!(!call_with(&m, "(function (f) { f(); for (;;) {} })", f));
        let e = m.last_error.borrow().clone();
        assert!(e.contains("the wall clock's hang guard (5 s"), "{e}");
        m.destroy();
    }

    #[test]
    fn the_apis_synchronous_cpu_is_the_budgets() {
        // (an API call that spends 60 ms of user time on the mod's thread, as a costly service would: the budget is 50 ms)
        let (m, r) = with_entry("");
        assert_eq!(r, Ok(()));
        let weak = Rc::downgrade(&m);
        let f = clock_fn(&m, move || {
            host_sys::fake::spend_user(60_000_000);
            if let Some(m) = weak.upgrade() {
                m.api_cpu_spent(60_000_000);
            }
        });
        assert!(!call_with(&m, "(function (f) { f(); })", f));
        let e = m.last_error.borrow().clone();
        assert!(e.contains("over the 50 ms a callback may"), "{e}");
        assert_eq!(m.api_cpu_ns(), 60_000_000, "counted apart for the stats");
        m.destroy();
    }

    /// Work no budget counts (`deadline_push`, `CallHost::uncounted`'s: `gfx.effect`'s first shader compile, 50-75 ms)
    /// is left out of the call's time, the frame's and the cost's: the call that made it does not fault (it did: the
    /// deadline moved on, but the time after the call still counted the compile).
    #[test]
    fn work_no_budget_counts_is_not_the_calls() {
        let (m, r) = with_entry("");
        assert_eq!(r, Ok(()));
        let weak = Rc::downgrade(&m);
        let f = clock_fn(&m, move || {
            host_sys::fake::spend_user(60_000_000);
            if let Some(m) = weak.upgrade() {
                m.deadline_push(60_000_000, 0);
            }
        });
        assert!(call_with(&m, "(function (f) { f(); })", f), "{}", m.last_error.borrow());
        assert_eq!(m.faults_total.get(), 0, "{}", m.last_error.borrow());
        assert!(m.frame_ns.get() < CALLBACK_NS && m.cost.borrow().cpu_ns < CALLBACK_NS, "not the frame's");
        // (the rest is counted: 60 ms of the call's own beside it still faults)
        let weak = Rc::downgrade(&m);
        let g = clock_fn(&m, move || {
            host_sys::fake::spend_user(120_000_000);
            if let Some(m) = weak.upgrade() {
                m.deadline_push(60_000_000, 0);
            }
        });
        assert!(!call_with(&m, "(function (f) { f(); })", g));
        assert!(m.last_error.borrow().contains("over the 50 ms a callback may"), "{}", m.last_error.borrow());
        m.destroy();
    }

    #[test]
    fn a_12ms_callback_completes_without_fault_under_50ms_budget() {
        let (m, r) = with_entry("");
        assert_eq!(r, Ok(()));
        m.frame_begin();
        let f = clock_fn(&m, || host_sys::fake::spend_user(12_000_000));
        assert!(call_with(&m, "(function (f) { f(); })", f), "{}", m.last_error.borrow());
        let spent = m.frame_end(host_sys::time::now_ns(), 1);
        assert_eq!(m.faults_total.get(), 0, "{}", m.last_error.borrow());
        assert!(spent >= 12_000_000, "recorded time: {spent}");
        assert!(m.frame_ns.get() >= 12_000_000, "callback time: {}", m.frame_ns.get());
        m.destroy();
    }

    #[test]
    fn work_off_the_mods_thread_is_no_budgets() {
        // (a service's work on another thread, as romfs.load's read or a worker: > CALLBACK_NS of CPU there (its own
        // fake clocks: they are the thread's), waited for here)
        let (m, r) = with_entry("");
        assert_eq!(r, Ok(()));
        let f = clock_fn(&m, || {
            std::thread::spawn(|| host_sys::fake::spend_user(CALLBACK_NS + 10_000_000))
                .join()
                .expect("the worker thread");
        });
        assert!(call_with(&m, "(function (f) { f(); })", f));
        assert_eq!(m.faults_total.get(), 0, "{}", m.last_error.borrow());
        assert_eq!(m.cost.borrow().cpu_ns, 0, "waiting mod thread charged CPU must be zero");
        m.destroy();
    }

    #[test]
    fn an_entry_that_throws_says_so() {
        let (m, r) = with_entry("throw new TypeError('no');");
        assert!(r.unwrap_err().starts_with("TypeError: no"));
        m.destroy();
    }

    #[test]
    fn an_unknown_module_and_a_reserved_one_are_refused() {
        let (m, r) = with_entry("import x from 'longshot/nope';");
        assert!(r.unwrap_err().contains("has no such module"));
        m.destroy();
        let (m, r) = with_entry("import x from 'longshot/later';");
        assert!(r.unwrap_err().contains("reserved for a later API version"));
        m.destroy();
        let (m, r) = with_entry("import x from 'lodash';");
        assert!(r.unwrap_err().contains("Bundle npm packages"));
        m.destroy();
    }

    #[test]
    fn an_unhandled_rejection_fails_the_entry() {
        let (m, r) = with_entry("Promise.reject(new Error('late'));");
        assert!(r.unwrap_err().starts_with("a promise was rejected and nothing handled it: Error: late"));
        m.destroy();
    }

    #[test]
    fn claims_are_taken_and_watches_refused_through_the_services() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let s = Services::for_tests(Arc::new(api::disk::MemDisk::new()));
        let (a, b) = (ModId::new("me/a"), ModId::new("me/b"));
        assert_eq!(claim_take(&s, &main, &a, "input.pad"), Ok(()));
        assert_eq!(claim_take(&s, &main, &b, "input.pad"), Err("me/a".to_string()));
        claim_release(&s, &main, &a, "input.pad");
        assert_eq!(claim_take(&s, &main, &b, "input.pad"), Ok(()));
        // (game.flagChanged is the service's to check; an event it does not watch is not)
        let empty = api::Value::Record(vec![("flag".into(), api::Value::String(String::new()))]);
        let r = watch_refused(&s, &a, "game.flagChanged", &empty, &[]);
        assert_eq!(r.map_err(|e| e.class), Err(api::ErrorClass::Argument));
        assert!(watch_refused(&s, &a, "game.mapLoaded", &empty, &[]).is_ok());
        // (a flag named by its id is kept as its game name, the mod's own or another's; a ":" naming none is refused)
        let named = |n: &str| api::Value::Record(vec![("flag".into(), api::Value::String(n.into()))]);
        let kept = |n: &str| watch_refused(&s, &a, "game.flagChanged", &named(n), &[]);
        let game_name = |n: &str| api::services::game::flag_name(&a, n).expect("a content flag").into_owned();
        assert_ne!(game_name(":Seen"), ":Seen");
        assert_eq!(kept(":Seen"), Ok(Some(named(&game_name(":Seen")))));
        assert_eq!(kept("other/mod:Seen"), Ok(Some(named(&game_name("other/mod:Seen")))));
        assert_eq!(kept("PlayerStatus.Life").ok().flatten(), None, "a game name: the filter as it is");
        assert_eq!(kept(":9Seen").map_err(|e| e.class), Err(api::ErrorClass::UnknownName));
    }

    #[test]
    fn a_flags_list_is_checked_kept_by_game_names_and_counted_with_single_flags() {
        host_sys::fake::reset();
        let s = Services::for_tests(Arc::new(api::disk::MemDisk::new()));
        let a = ModId::new("me/a");
        let s_ = |n: &str| api::Value::String(n.into());
        let list = |names: &[&str]| {
            api::Value::Record(vec![("flags".into(), api::Value::List(names.iter().map(|n| s_(n)).collect()))])
        };
        let refused = |f: &api::Value, watched: &[(ModId, Option<api::Value>)]| {
            watch_refused(&s, &a, "game.flagsChanged", f, watched).map_err(|e| e.class)
        };
        // (each name as flagChanged's: none, an empty one, one too long, one naming no content flag)
        assert_eq!(refused(&list(&[]), &[]), Err(api::ErrorClass::Argument));
        assert_eq!(refused(&list(&["A", ""]), &[]), Err(api::ErrorClass::Argument));
        assert_eq!(refused(&list(&["A", &"x".repeat(257)]), &[]), Err(api::ErrorClass::Argument));
        assert_eq!(refused(&list(&["A", ":9Seen"]), &[]), Err(api::ErrorClass::UnknownName));
        let many: Vec<String> = (0..=api::services::game::FLAGS_LIST).map(|i| format!("F{i}")).collect();
        let many: Vec<&str> = many.iter().map(String::as_str).collect();
        assert_eq!(refused(&list(&many), &[]), Err(api::ErrorClass::Argument), "one more than a list holds");
        // (kept: game names, each once, in the order given; the game's flags not made, every name taken)
        let kept = watch_refused(&s, &a, "game.flagsChanged", &list(&["B", ":Seen", "A", "B"]), &[]);
        let seen = api::services::game::flag_name(&a, ":Seen").expect("a content flag").into_owned();
        let Ok(Some(api::Value::Record(kept))) = kept else { panic!("a filter kept: {kept:?}") };
        let [(field, api::Value::Json(names))] = kept.as_slice() else { panic!("one field: {kept:?}") };
        assert_eq!(field, "flags");
        assert_eq!(names.as_tree(), Some(&serde_json::json!(["B", seen, "A"])));
        // (both events' flags counted together, a flag named twice once)
        let full: Vec<String> = (0..api::services::game::FLAGS_LIST).map(|i| format!("F{i}")).collect();
        let full: Vec<&str> = full.iter().map(String::as_str).collect();
        let watched = vec![(ModId::new("me/b"), Some(list(&full)))];
        // (me/b's list holds no room while me/b lacks state.read: the game does not watch it then)
        assert!(refused(&list(&["F0", "New"]), &watched).is_ok(), "a listener without state.read: no room held");
        s.perms.borrow_mut().started("me/b", api::perms::Grants::from_names(["state.read"]));
        assert!(refused(&list(&["F0", "F9"]), &watched).is_ok(), "already watched: adds nothing");
        assert_eq!(refused(&list(&["F0", "New"]), &watched), Err(api::ErrorClass::Limit));
        let one = |n: &str| api::Value::Record(vec![("flag".into(), s_(n))]);
        assert!(watch_refused(&s, &a, "game.flagChanged", &one("F3"), &watched).is_ok());
        assert_eq!(
            watch_refused(&s, &a, "game.flagChanged", &one("New"), &watched).map_err(|e| e.class),
            Err(api::ErrorClass::Limit),
            "a list's flags count for flagChanged too"
        );
        let singles: Vec<(ModId, Option<api::Value>)> =
            full[..full.len() - 1].iter().map(|n| (ModId::new("me/b"), Some(one(n)))).collect();
        assert!(refused(&list(&["New"]), &singles).is_ok(), "one left");
        assert_eq!(
            refused(&list(&["New", "Newer"]), &singles),
            Err(api::ErrorClass::Limit),
            "flagChanged's count for a list"
        );
    }

    #[test]
    fn a_fault_is_counted_and_three_in_a_minute_stop_the_mod() {
        let (m, r) = with_entry("globalThis.boom = () => { throw new Error('x'); };");
        assert_eq!(r, Ok(()));
        let g = m.cx.global();
        let f = m.cx.get(&g, "boom").unwrap();
        for _ in 0..3 {
            assert!(!m.call(&f, &[], "a test", crate::limits::CALLBACK_NS));
        }
        assert_eq!(m.faults_total.get(), 3);
        assert!(m.stopped.get());
        assert!(m.stop_why.borrow().starts_with("stopped after 3 faults in a minute"));
        let f = m.stop_faults.borrow().clone().expect("its faults as fields, for the reap");
        assert_eq!(f.count, 3);
        assert!(!f.at.is_empty() && !f.what.is_empty(), "{f:?}");
        m.destroy();
    }

    /// An eval let go of before it settled (the bridge dropped its job) holds nothing more, as a settled one; a later
    /// eval is not let go of by an earlier one's serial.
    #[test]
    fn an_eval_let_go_of_before_it_settles_holds_nothing() {
        let (m, r) = with_entry("");
        assert_eq!(r, Ok(()));
        let code = "export default await new Promise(() => {});";
        let first = crate::eval::start(&m, code).expect("started");
        assert_eq!(crate::eval::poll(&m, first, 1024), crate::eval::EvalPoll::Pending);
        crate::eval::let_go(&m, first);
        assert!(m.eval.borrow().is_clear(), "its promise let go of");
        let next = crate::eval::start(&m, code).expect("started");
        crate::eval::let_go(&m, first);
        assert_eq!(crate::eval::poll(&m, next, 1024), crate::eval::EvalPoll::Pending, "not the first's to free");
        m.destroy();
    }
}
