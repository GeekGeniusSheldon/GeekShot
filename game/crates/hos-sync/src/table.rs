//! The objects and their lookup by guest address.
//!
//! An object is never given back to the heap: it lives in a chunk of 1024 that stays for the run, and its number
//! (chunk and place) names it. So a number kept anywhere (the cache, a guest `MutexType`) always names an object's
//! memory, and is checked by the object's identity word: the address and the kind in one atomic, 0 while the object is
//! dead. A finalized object stays its address's (the same address initialized again takes it as it is: an object on a
//! stack, every frame) and goes to another address only 30 s later, and not while a thread still sleeps on it or a
//! condition variable's waiter is still in it: such an object is not made again either, and its address initialized
//! again gets another one, so a sleeper stays counted where it sleeps. A condition variable's waiters are woken when
//! it dies ([`Table::bury`]): on host/nn_os_sync.c the address keeps its object, whose next signal brings them out,
//! and here nothing would signal the old one again. What is kept for that is one record an object, however often its
//! address is finalized. Past the numbered objects (4M of them) one is made alone, with no number, and found through
//! the table.

use std::cell::Cell;
use std::collections::{BTreeMap, VecDeque};
use std::sync::atomic::Ordering::{Acquire, Relaxed, Release, SeqCst};
use std::sync::atomic::{AtomicBool, AtomicI32, AtomicU8, AtomicU32, AtomicU64};
use std::sync::{Condvar, Mutex, MutexGuard, OnceLock, PoisonError, RwLock};
use std::time::{Duration, Instant};

/// The kinds, numbered as host/nn_os_sync.c's `K_*` (its queue, 5, and the rest are its own).
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
#[repr(u8)]
pub(crate) enum Kind {
    Mutex = 1,
    Cond = 2,
    Event = 3,
    Sema = 4,
    RwLock = 6,
}

impl Kind {
    pub(crate) fn of(n: u32) -> Option<Kind> {
        [Kind::Mutex, Kind::Cond, Kind::Event, Kind::Sema, Kind::RwLock].into_iter().find(|k| *k as u32 == n)
    }
}

/// A condition variable's handoff (host/nn_os_sync.c, `cv_enter` to `cv_reserve`), under the object's lock: its
/// generation, its waiters, the mutex they wait with, and the mutexes its signals reserved, each with the generation
/// its signal was made at. A mutex is kept as the object itself, as the C keeps a pointer (an object's memory stays
/// for the run): one made past the numbered ones, with no number, is handed to the waiter a signal wakes like any other.
#[derive(Default)]
pub(crate) struct Slow {
    pub(crate) generation: u64,
    pub(crate) waiters_in: u32,
    pub(crate) mixed: bool,
    pub(crate) mutex: Option<&'static Obj>,
    pub(crate) owed: usize,
    pub(crate) owed_mutex: [Option<&'static Obj>; 8],
    pub(crate) owed_generation: [u64; 8],
}

/// One guest object. What a call that does not block reads comes first, in one cache line.
#[repr(C, align(64))]
pub(crate) struct Obj {
    /// The address and the kind ([`ident`]), 0 while dead: written last when the object is made, first when it dies.
    ident: AtomicU64,
    /// Mutex, reader/writer lock: the thread that holds it (for writing), 0 for none.
    pub(crate) owner: AtomicU64,
    /// Event: signaled. Semaphore: its count. Reader/writer lock: its readers, and the sign bit while a writer holds
    /// it.
    pub(crate) state: AtomicI32,
    /// Mutex, reader/writer lock: how many times the owner holds it (the owner's alone).
    pub(crate) count: AtomicU32,
    /// Threads asleep on it, or about to be: a release wakes only then.
    pub(crate) waiters: AtomicU32,
    /// Mutex: condition variable waiters a signal woke that it is owed to.
    pub(crate) reserved: AtomicI32,
    /// Condition variable: waiters counted in before they take its lock, which a signal reads without it. Each
    /// counts itself out, and nothing else writes it: not cleared when the memory is made an object again.
    pub(crate) cv_waiting: AtomicU32,
    /// Semaphore: its maximum, 0 for none.
    pub(crate) limit: AtomicI32,
    /// Event: a wait that finds it signaled clears it.
    pub(crate) auto_clear: AtomicBool,
    /// (the table's lock held) A grave names it: one at most, however often its address is finalized.
    graved: AtomicBool,
    kind: AtomicU8,
    /// (the table's lock held) How many times this memory was made an object: a grave made before the last tells
    /// by it.
    life: AtomicU32,
    pub(crate) spin_misses: AtomicU32,
    pub(crate) spin_waits: AtomicU32,
    id: u32,
    key: AtomicU64,
    pub(crate) lk: Mutex<Slow>,
    pub(crate) cv: Condvar,
}

impl Obj {
    fn new(id: u32) -> Obj {
        Obj {
            ident: AtomicU64::new(0),
            owner: AtomicU64::new(0),
            state: AtomicI32::new(0),
            count: AtomicU32::new(0),
            waiters: AtomicU32::new(0),
            reserved: AtomicI32::new(0),
            cv_waiting: AtomicU32::new(0),
            limit: AtomicI32::new(0),
            auto_clear: AtomicBool::new(false),
            graved: AtomicBool::new(false),
            kind: AtomicU8::new(0),
            life: AtomicU32::new(0),
            spin_misses: AtomicU32::new(0),
            spin_waits: AtomicU32::new(0),
            id,
            key: AtomicU64::new(0),
            lk: Mutex::new(Slow::default()),
            cv: Condvar::new(),
        }
    }

    /// Its number; 0 for one made past the numbered ones ([`Table::spare`]), which no cache entry or guest word names.
    #[cfg(test)]
    pub(crate) fn id(&self) -> u32 {
        self.id
    }

    /// The guest address it is, or was last.
    pub(crate) fn key(&self) -> u64 {
        self.key.load(Relaxed)
    }

    /// (the table's lock held) Whether a thread sleeps on it, or a condition variable's waiter is in it.
    fn slept_on(&self) -> bool {
        self.waiters.load(SeqCst) > 0 || self.cv_waiting.load(SeqCst) > 0
    }

    /// Whether it is `key`'s live object of `kind`. A condition variable's waiter asks with the object's lock held
    /// ([`crate::prim::cv_wait`]): one that died, or was made again, since the waiter looked it up is not waited on,
    /// nor one whose memory went to another address meanwhile (the address is written with that lock held: `remake`).
    pub(crate) fn is(&self, key: u64, kind: Kind) -> bool {
        self.kind.load(SeqCst) == kind as u8 && self.key() == key
    }

    /// (the table's lock held: [`Table::make`]) This memory as `key`'s new object of `kind`: dead while its state is
    /// cleared, the identity last. `false`, and nothing changed, when a thread sleeps on it or a condition variable's
    /// waiter is in it. That waiter counts itself in before it takes the object's lock, which is held here from the
    /// look at the count to the new identity: one that comes meanwhile waits for the lock, is counted still
    /// (`cv_waiting` is never cleared) and finds the new object, so the handoff's state is never cleared under a waiter.
    /// A sleeper on any other kind counts itself in (`waiters`) with that lock held and sleeps, so both counts are
    /// looked at again with it: one that took the lock between the first look and this one is seen asleep.
    /// The lock and the condition variable stay as they are. `waiters` is not cleared: it is 0 but for a thread that
    /// comes for the lock after this has it, which counts itself out again.
    fn remake(&self, key: u64, kind: Kind) -> bool {
        if self.slept_on() {
            return false;
        }
        #[cfg(test)]
        testing::at_remake_lock(self);
        let mut slow = lock(&self.lk);
        if self.slept_on() {
            return false;
        }
        self.ident.store(0, Release);
        self.kind.store(0, Relaxed);
        self.life.fetch_add(1, Relaxed);
        *slow = Slow::default();
        self.owner.store(0, Relaxed);
        self.state.store(0, Relaxed);
        self.count.store(0, Relaxed);
        self.reserved.store(0, Relaxed);
        self.limit.store(0, Relaxed);
        self.auto_clear.store(false, Relaxed);
        self.spin_misses.store(0, Relaxed);
        self.spin_waits.store(0, Relaxed);
        self.key.store(key, Relaxed);
        self.kind.store(kind as u8, Relaxed);
        self.ident.store(ident(key, kind), Release);
        true
    }
}

/// A lock taken whatever a panic left of it (the game aborts on one; the tests go on).
pub(crate) fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(PoisonError::into_inner)
}

/// An address and a kind as one word: the kind over an address under 2^60 (the Switch's are under 2^39). 0, which no
/// live object has, for a larger one: such an object is found through the table alone.
fn ident(key: u64, kind: Kind) -> u64 {
    if key >> 60 == 0 { key | (kind as u64) << 60 } else { 0 }
}

// ---- the objects' memory -------------------------------------------------------------------------------------------
const CHUNK_BITS: u32 = 10;
const CHUNK: usize = 1 << CHUNK_BITS;
/// (4M objects, as host/nn_os_sync.c numbers at most)
const CHUNKS: usize = 4096;
static SLAB: [OnceLock<Box<[Obj]>>; CHUNKS] = [const { OnceLock::new() }; CHUNKS];

/// The object a number names; `None` for 0 and for a number no object has yet.
pub(crate) fn slot(id: u32) -> Option<&'static Obj> {
    if id == 0 {
        return None;
    }
    SLAB.get((id >> CHUNK_BITS) as usize)?.get().map(|chunk| &chunk[id as usize & (CHUNK - 1)])
}

// ---- the table: every address that has an object, live or dead -------------------------------------------------------
/// A dead object's wait before another address may take its memory.
const GRAVE_AGE: Duration = Duration::from_secs(30);

/// The most graves one call of [`Table::reclaim`] looks at: a scene's worth of objects finalized at once comes due at
/// once, 30 s on, and whoever makes or finalizes an object then holds the table's lock for 64 of them, not for all.
/// Every make of a new address and every finalize looks, so the graves go down faster than they are dug.
const RECLAIM_MOST: usize = 64;

struct Grave {
    o: &'static Obj,
    life: u32,
    at: Instant,
}

struct Table {
    by_key: BTreeMap<u64, &'static Obj>,
    /// Numbers given so far.
    made: u32,
    /// Objects no address has.
    free: Vec<&'static Obj>,
    /// The finalized ones, oldest first: one an object at most ([`Obj::graved`]), so no longer than the objects made.
    graves: VecDeque<Grave>,
}

static TABLE: RwLock<Table> =
    RwLock::new(Table { by_key: BTreeMap::new(), made: 0, free: Vec::new(), graves: VecDeque::new() });

impl Table {
    fn at(&self, key: u64) -> Option<&'static Obj> {
        self.by_key.get(&key).copied()
    }

    fn live(&self, key: u64, kind: Kind) -> Option<&'static Obj> {
        self.at(key).filter(|o| o.kind.load(Relaxed) == kind as u8)
    }

    /// `key`'s object made (again) as `kind`: in the memory the address has, its own tombstone or an object of
    /// another kind the game dropped without a word, else in a spare's or new memory. The memory the address has is
    /// left to a thread that still sleeps on it (a misuse: finalized or initialized again under its waiter): dead, in
    /// its grave until that thread is out ([`Table::reclaim`]), its counts as they are, and the address gets another.
    fn make(&mut self, key: u64, kind: Kind) -> &'static Obj {
        let held = self.at(key);
        if let Some(o) = held
            && o.remake(key, kind)
        {
            return o;
        }
        let now = Instant::now();
        if let Some(old) = held {
            self.bury(old, now);
        }
        self.reclaim(now);
        loop {
            let o = self.spare();
            if o.remake(key, kind) {
                self.by_key.insert(key, o);
                return o;
            }
            // (a spare a thread came to since it was given back: left to that thread, in a grave again)
            self.bury(o, now);
        }
    }

    /// `o` dead, with a grave when it has none (and the run gives dead objects away at all). A condition variable's
    /// waiters are woken, as by a broadcast that reserves nothing: its address has no object now, or gets another
    /// ([`Table::make`]), so no signal would reach them again (an untimed wait would never end). Each comes out as
    /// from any wake, counts itself out and takes the mutex a signal made before reserved for it; the game looks at
    /// its condition and waits again, at the address's new object. The kind first, then the count (both sequentially
    /// consistent, as the waiter's count and its look at the kind, [`crate::prim::cv_wait`]): a waiter not counted
    /// yet sees the object dead and does not wait.
    fn bury(&mut self, o: &'static Obj, now: Instant) {
        o.ident.store(0, Release);
        o.kind.store(0, SeqCst);
        if o.cv_waiting.load(SeqCst) > 0 {
            lock(&o.lk).generation += 1;
            o.cv.notify_all();
        }
        if !crate::config(crate::KEEP_DEAD) && !o.graved.swap(true, Relaxed) {
            self.graves.push_back(Grave { o, life: o.life.load(Relaxed), at: now });
        }
    }

    /// An object no address has: a spare, else the next number's, else, every number given (4M objects and no spare: a
    /// long run that keeps its dead ones, `HOS_KEEP_DEAD_OBJECTS`), one made alone with no number, as host/nn_os_sync.c
    /// makes it (obj_new_locked). That one is never freed either, and is a spare like the others once it is finalized.
    fn spare(&mut self) -> &'static Obj {
        if let Some(o) = self.free.pop() {
            return o;
        }
        let id = self.made + 1;
        let chunk = (id >> CHUNK_BITS) as usize;
        if chunk >= CHUNKS {
            return Box::leak(Box::new(Obj::new(0)));
        }
        SLAB[chunk].get_or_init(|| (0..CHUNK).map(|i| Obj::new((chunk << CHUNK_BITS | i) as u32)).collect());
        self.made = id;
        slot(id).expect("the chunk was just made")
    }

    /// Whether the oldest grave's wait is over at `now`.
    fn due(&self, now: Instant) -> bool {
        self.graves.front().is_some_and(|g| now.saturating_duration_since(g.at) > GRAVE_AGE)
    }

    /// The objects finalized over 30 s before `now` and not made again since given to the spares, their addresses
    /// forgotten: [`RECLAIM_MOST`] graves a call, the rest at the next. One made again and alive has no grave until its
    /// next finalize; one made again and finalized again since is looked at again 30 s on, and so is one a thread
    /// still sleeps on (`waiters`: a wait on an event, a semaphore, a mutex or a reader/writer lock that was finalized
    /// under it) or a condition variable's waiter is still in (misuses both): given to another address, its sleeper
    /// would take a wake-up meant for the new object's. An address is forgotten only while it is still that object's
    /// (one left to its sleeper has given its address to another: [`Table::make`]).
    fn reclaim(&mut self, now: Instant) {
        for _ in 0..RECLAIM_MOST {
            if !self.due(now) {
                break;
            }
            let Some(g) = self.graves.pop_front() else { break };
            let o = g.o;
            if o.kind.load(Relaxed) != 0 {
                o.graved.store(false, Relaxed);
                continue;
            }
            let life = o.life.load(Relaxed);
            if life != g.life || o.slept_on() {
                self.graves.push_back(Grave { o, life, at: now });
                continue;
            }
            o.graved.store(false, Relaxed);
            let key = o.key();
            if self.by_key.get(&key).is_some_and(|at| std::ptr::eq(*at, o)) {
                self.by_key.remove(&key);
            }
            self.free.push(o);
        }
    }
}

fn table() -> std::sync::RwLockWriteGuard<'static, Table> {
    TABLE.write().unwrap_or_else(PoisonError::into_inner)
}

/// `key`'s object of `kind`, made on first use (nn::os has static initializers).
pub(crate) fn obj(key: u64, kind: Kind) -> &'static Obj {
    let want = ident(key, kind);
    if want != 0
        && let Some(o) = cache_find(key, want)
    {
        return o;
    }
    let o = lookup(key, kind);
    if want != 0 {
        cache_put(key, o.id);
    }
    o
}

fn lookup(key: u64, kind: Kind) -> &'static Obj {
    if let Some(o) = TABLE.read().unwrap_or_else(PoisonError::into_inner).live(key, kind) {
        return o;
    }
    let (o, made) = {
        let mut t = table();
        match t.live(key, kind) {
            Some(o) => (o, false),
            None => (t.make(key, kind), true),
        }
    };
    if made {
        crate::hooks::made(key); // (the table's lock let go: the host takes its own)
    }
    o
}

/// `key` initialized: its object as new, whatever was there, on the host's side too ([`crate::hooks::made`], the
/// table's lock let go).
pub(crate) fn fresh(key: u64, kind: Kind) -> &'static Obj {
    let o = table().make(key, kind);
    crate::hooks::made(key);
    if ident(key, kind) != 0 {
        cache_put(key, o.id);
    }
    o
}

/// `key` finalized: its object dead, of whatever kind. The graves whose wait is over are given to the spares here
/// too (a game that only finalizes and initializes the addresses it has makes no new one), and the object gets a
/// grave only when it has none: an address finalized every frame keeps one record, not one a frame.
pub(crate) fn kill(key: u64) {
    kill_at(key, Instant::now());
}

fn kill_at(key: u64, now: Instant) {
    let mut t = table();
    let Some(o) = t.at(key).filter(|o| o.kind.load(Relaxed) != 0) else { return };
    t.bury(o, now);
    t.reclaim(now);
}

/// A mutex by the number kept in its guest `MutexType`, in `HOS_MUTEX_GUEST_ID`'s order (host/nn_os_sync.c,
/// obj_by_word). The word is the host's to read and write, never this crate's (guest memory, which the host's other
/// threads copy as bytes): `hint` is the number the host read in it just before the call, and `word` its address, null
/// when the host could not reach it, given back to the host with the number to store. Unless `cache_first` (=2), the
/// object `hint` names while it is still that address's mutex, and only then the lookup; with it (=1), the cache,
/// `hint` where the cache misses, then the table. A lookup `hint` did not answer first has the host store the object's
/// number where `hint` differs from it and mark the word's page ([`crate::hooks::store_word`]), at once: before the
/// caller waits for the mutex. An object with no number leaves the word as it is, as the C.
pub(crate) fn mutex(key: u64, word: *mut u32, hint: u32, cache_first: bool) -> &'static Obj {
    let want = ident(key, Kind::Mutex);
    if word.is_null() || want == 0 {
        return obj(key, Kind::Mutex);
    }
    let named = || slot(hint).filter(|o| o.ident.load(Acquire) == want);
    let o = if cache_first {
        cache_find(key, want).unwrap_or_else(|| {
            let o = named().unwrap_or_else(|| lookup(key, Kind::Mutex));
            cache_put(key, o.id);
            o
        })
    } else if let Some(o) = named() {
        return o;
    } else {
        obj(key, Kind::Mutex)
    };
    if o.id != 0 && hint != o.id {
        crate::hooks::store_word(word, o.id);
    }
    o
}

// ---- the cache: one for every thread, read without a lock ------------------------------------------------------------
const SETS: usize = 1024;
const WAYS: usize = 8;

/// One cache line: eight entries, each a tag (the hash's low half, never 0) over an object's number; 0 is empty.
#[repr(align(64))]
struct Set([AtomicU64; WAYS]);

static CACHE: [Set; SETS] = [const { Set([const { AtomicU64::new(0) }; WAYS]) }; SETS];

thread_local! {
    /// The way a full set gives up next: the calling thread's own turn (one count for every thread is a line every
    /// core that evicts writes).
    static VICTIM: Cell<u32> = const { Cell::new(0) };
}

/// An address's set and tag (murmur3's finalizer: every address bit reaches both; a multiply and a shift sends an
/// array of objects, a power-of-two stride, to few sets).
fn place(key: u64) -> (&'static Set, u32) {
    let mut h = key >> 3;
    h ^= h >> 33;
    h = h.wrapping_mul(0xff51_afd7_ed55_8ccd);
    h ^= h >> 33;
    h = h.wrapping_mul(0xc4ce_b9fe_1a85_ec53);
    h ^= h >> 33;
    (&CACHE[(h >> 54) as usize], h as u32 | 1)
}

fn cache_find(key: u64, want: u64) -> Option<&'static Obj> {
    let (set, tag) = place(key);
    set.0.iter().find_map(|e| {
        let e = e.load(Relaxed);
        if (e >> 32) as u32 != tag {
            return None;
        }
        slot(e as u32).filter(|o| o.ident.load(Acquire) == want)
    })
}

/// (a miss) The entry of `key`'s tag replaced, else an empty one filled, else one of the eight in turn. An entry that
/// is the same already (an address initialized again, every frame, keeps its object) is not stored again: the store
/// would take the set's line from every core that reads it. An object with no number has no entry.
fn cache_put(key: u64, id: u32) {
    if id == 0 {
        return;
    }
    let (set, tag) = place(key);
    let way = set.0.iter().position(|e| {
        let e = e.load(Relaxed);
        e == 0 || (e >> 32) as u32 == tag
    });
    let way = way.unwrap_or_else(|| VICTIM.replace(VICTIM.get().wrapping_add(1)) as usize % WAYS);
    let entry = u64::from(tag) << 32 | u64::from(id);
    if set.0[way].load(Relaxed) != entry {
        set.0[way].store(entry, Relaxed);
    }
}

#[cfg(test)]
pub(crate) mod testing {
    use super::*;

    thread_local! {
        /// What the calling thread's next [`Obj::remake`] runs between its look without the object's lock and the
        /// lock, once: a thread that comes to sleep on the object just then.
        static AT_REMAKE_LOCK: Cell<Option<fn(&Obj)>> = const { Cell::new(None) };
    }

    pub(crate) fn before_remake_locks(f: fn(&Obj)) {
        AT_REMAKE_LOCK.set(Some(f));
    }

    pub(super) fn at_remake_lock(o: &Obj) {
        if let Some(f) = AT_REMAKE_LOCK.take() {
            f(o);
        }
    }

    /// Whether `key`'s object of `kind` is found without the table.
    pub(crate) fn cached(key: u64, kind: Kind) -> bool {
        cache_find(key, ident(key, kind)).is_some()
    }

    /// (after a step made at a later time than now) The graves that step dated later than now are dated now, so the
    /// graves stay oldest first, as the game's clock keeps them, and a later test's are not held up behind them.
    fn settle(t: &mut Table) {
        let now = Instant::now();
        for g in t.graves.iter_mut().filter(|g| g.at > now) {
            g.at = now;
        }
    }

    /// Every grave whose wait is over at `now`, however many: [`Table::reclaim`] until none is due (one it keeps is
    /// dated `now`).
    fn reclaim_all(t: &mut Table, now: Instant) {
        while t.due(now) {
            t.reclaim(now);
        }
    }

    /// The graves as they are `after` from now.
    pub(crate) fn reclaim_after(after: Duration) {
        let mut t = table();
        reclaim_all(&mut t, Instant::now() + after);
        settle(&mut t);
    }

    /// One look at the graves, as a make or a finalize has it, `after` from now: [`RECLAIM_MOST`] of them at most.
    pub(crate) fn reclaim_once_after(after: Duration) {
        let mut t = table();
        t.reclaim(Instant::now() + after);
        settle(&mut t);
    }

    /// How many addresses the table holds, live or dead.
    pub(crate) fn addresses_in(range: std::ops::Range<u64>) -> usize {
        table().by_key.range(range).count()
    }

    pub(crate) fn dead(o: &Obj) -> bool {
        o.ident.load(Relaxed) == 0
    }

    /// `key` finalized `after` from now, every grave due by then looked at (the finalize's own look is of
    /// [`RECLAIM_MOST`], and the other tests' graves are in the same line).
    pub(crate) fn kill_after(key: u64, after: Duration) {
        let now = Instant::now() + after;
        kill_at(key, now);
        let mut t = table();
        reclaim_all(&mut t, now);
        settle(&mut t);
    }

    /// How many graves name one of `ids`.
    pub(crate) fn graves_of(ids: &[u32]) -> usize {
        table().graves.iter().filter(|g| ids.contains(&g.o.id)).count()
    }

    /// The new address `key` made as when every number is given and there is no spare: the object [`Table::spare`]
    /// makes alone, with no number. (The table's lock is held throughout: no other test sees its count, its spares
    /// or its graves put aside.)
    pub(crate) fn make_past_the_numbers(key: u64, kind: Kind) -> &'static Obj {
        let mut t = table();
        assert!(t.at(key).is_none(), "{key:#x} has an object already");
        let (made, free, graves) = (t.made, std::mem::take(&mut t.free), std::mem::take(&mut t.graves));
        t.made = (CHUNKS << CHUNK_BITS) as u32 - 1;
        let o = t.make(key, kind);
        (t.made, t.free, t.graves) = (made, free, graves);
        o
    }

    /// The graves as they are `after` from now, and then, with nothing let in between, the new address `key` made
    /// in the spare `id`: `false` when `id` is no spare (it was not given back), and `key` is then not made.
    pub(crate) fn reclaim_then_reuse(after: Duration, id: u32, key: u64, kind: Kind) -> bool {
        let mut t = table();
        reclaim_all(&mut t, Instant::now() + after);
        settle(&mut t);
        let Some(at) = t.free.iter().position(|spare| spare.id == id) else { return false };
        let top = t.free.len() - 1;
        t.free.swap(at, top);
        assert!(t.at(key).is_none(), "{key:#x} has an object already");
        t.make(key, kind).id == id
    }

    /// `key` out of the cache, as when other addresses pushed it out.
    pub(crate) fn uncache(key: u64) {
        let (set, tag) = place(key);
        for e in &set.0 {
            if (e.load(Relaxed) >> 32) as u32 == tag {
                e.store(0, Relaxed);
            }
        }
    }
}
