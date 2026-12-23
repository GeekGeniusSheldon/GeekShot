//! Which locations the writer moves between their slots and the context, and where.
//!
//! The guest state lives in the context (`Ctx`) between functions, and in a slot per location (an `alloca`, which LLVM
//! makes a register) inside one. The two are synced where the state leaves the function or goes to the host (a call,
//! an SVC, a return, a tail call, a trap, an indirect jump), and where it comes back (the entry, after a call or SVC).
//! Syncing every location at each such point is correct but costs a load or a store per location, at every call. Two
//! dataflow passes find the ones that matter:
//!
//! - **dirty** (forwards, may): the slots that may hold a value the context does not, written since the last sync.
//!   Only those are spilled; a call leaves none dirty (it spilled them, and its own writes are in the context).
//! - **read** (backwards, may): the slots whose value is read before they are written: by a [`Op::Get`], or by a
//!   later spill (a dirty slot). Only those are reloaded, at the entry (of a split function's piece: what any of its
//!   entry blocks reads) and after a call.
//!
//! A fast path's helper ([`Op::Checked`]) is a pure function of its arguments, not a call of guest code: it neither
//! exposes nor changes the state, so it syncs nothing.
//!
//! A spill reads only slots that are dirty, and a dirty slot was written, or reloaded because a later spill reads
//! it: no spill reads a slot that holds nothing.
//!
//! A guest call (BL, BLR) keeps the calling convention's callee-saved registers, X19 to X29 and SP (after a call only
//! X0 to X18 and X30 are reloaded): their slots still hold their values after the call,
//! so they are not reloaded; one that is read after the call must hold its value before it instead. An SVC keeps
//! nothing (the host may write any register), nor does a host call with the context (a hook's callback, an entry
//! hook). `Options::callee_saved` off syncs every location at a call.
//!
//! With the program's [`Summaries`], a direct call of a function that has one spills a dirty slot only when the callee
//! (or code it runs) may read the location's value from the context ([`Summary::reads`], and [`always`]'s: a hook's
//! callback reads the registers its site names, [`mir::HostArg::Reads`]), or when
//! the caller may read it after the call (a [`Op::Get`], a later point that exposes the state, a way out): a value no
//! one reads is not stored. The callee's writes are as before: what the caller reads after it is reloaded.
//!
//! With them, a return stores a dirty slot only when a caller may read it ([`Summary::returns`]), and an indirect call
//! only what the calling convention passes ([`passed`]) or the caller may read after it. AAPCS64 leaves X9 to X17, the
//! flags and V16 to V31 to neither side of a call: they are no argument and no result. That is trusted only where the
//! other side is not known (an indirect call's callee, an indirect caller), but for an import stub's jump to what a mod
//! put in its slot, which is handed X16 and X17 ([`mir::Function::hands_on_ip`]), those of its direct caller too where
//! it only jumps on. A direct caller that does read one after its call (a callee with a convention of its own) is seen,
//! and so is a function that reads one its caller left, which may be there to save it and give it back (a TLS
//! descriptor's resolver): its return stores that one too.
//!
//! With them too, X19 to X28 and V8 to V15 ([`own`]) stay in their function's slots over a guest call, which finds in
//! the context whatever the last store left there, and leaves anything. A function's save of one to its stack, and
//! what it loads back at its end, are read by no one: they are left out ([`saves`]). That holds for code that gives
//! them back by a plain return or a jump to a function. The others find them whole: one that reads one for anything
//! else (setjmp), or that jumps on to a function that does, is passed it by its direct callers; the host and an SVC
//! get those the function has a value of ([`held`]); a jump out of a function that writes one it never saved
//! (longjmp) stores it, and a direct caller of a function that writes one and does not load it back from where it
//! saved it ([`slots`]) reads it after the call, which one that leaves by an indirect jump stores again once what it
//! goes to has returned ([`after_jump`]). A host function in a guest function's place leaves the context's as it found
//! them, as a guest function gives them back: where a function jumps on to one, its callers read from the context
//! what a function before the jump changed. A guest exception's way back reads the saved ones, but the lift has no code
//! of a landing pad to go to. A trap's report shows what the context holds.

use mir::{BlockId, Dest, Function, Loc, Op, Term, Value};
use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet, VecDeque};

/// What a guest function may read of the state its caller hands it, on any way through it and the code it runs: the
/// locations it may read from the context before writing them ([`summarize_all`]).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Summary {
    /// The locations, as [`Loc::bit`]s.
    pub reads: u128,
    /// What may be read after it returns, before it is written again: by a direct caller, by the callers a caller
    /// returns to in turn, or by an indirect caller ([`returned`]).
    pub returns: u128,
    /// Those of [`own`]'s it does not give back: it, or a function it calls, writes them, and it does not load them back
    /// from where it saved them on its stack (longjmp, which jumps on with another function's).
    pub changes: u128,
    /// Of a [`Shape::cut`] function: the others say every location, and the code it jumps on to may be the rest of it.
    pub cut: bool,
}

impl Summary {
    /// A [`Shape::cut`] function's.
    fn cut() -> Summary {
        Summary { reads: every(), returns: every(), changes: own(), cut: true }
    }
}

/// The program's summaries, by function entry.
pub type Summaries = HashMap<u64, Summary>;

/// Every location's bit.
pub fn every() -> u128 {
    Loc::all().fold(0, |acc, l| acc | l.bit())
}

/// What a function gives back as it found it: X19 to X28, and V8 to V15 (of those the calling convention keeps the low
/// half, and the upper is no one's after a call). Its caller keeps their values in its own slots over the call, so with
/// the summaries the context holds none of them for a callee, which finds there what the last store left, nor for the
/// caller after it.
pub fn own() -> u128 {
    (19..=28).map(Loc::X).chain((8..=15).map(Loc::V)).fold(0, |acc, l| acc | l.bit())
}

/// What code not known here may read of the state it is given: every location but those the calling convention passes
/// nothing in (X9 to X17, the flags, V16 to V31) and those a callee only gives back ([`own`]).
pub fn passed() -> u128 {
    let scratch = (9..=17).map(Loc::X).chain((16..=31).map(Loc::V));
    let flags = [mir::Flag::N, mir::Flag::Z, mir::Flag::C, mir::Flag::V].map(Loc::Flag);
    scratch.chain(flags).fold(every() & !own(), |acc, l| acc & !l.bit())
}

/// What neither side of a call passes the other: X9 to X17, the flags and V16 to V31.
fn scratch() -> u128 {
    every() & !passed() & !own()
}

/// What `f`'s indirect jumps hand on to the code they go to besides what the calling convention passes
/// ([`mir::Function::hands_on_ip`]): X16 and X17, or nothing.
fn handed_on(f: &Function) -> u128 {
    if f.hands_on_ip { Loc::X(16).bit() | Loc::X(17).bit() } else { 0 }
}

/// V16 to V31: a function whose own code reads them all may be there to save the registers ([`summarize_all`]).
fn high_vectors() -> u128 {
    (16..=31).fold(0, |acc, n| acc | Loc::V(n).bit())
}

/// What code not known here may read after a function it called returns: as [`passed`], and X8 (the address a result is
/// written to) is not given back.
pub fn returned() -> u128 {
    passed() & !Loc::X(8).bit()
}

/// Spilled at a summarized call when dirty, whatever the callee reads: SP, the link register (a poll's `HOS_CHAIN`
/// record reads it), the thread and the float control and status registers.
pub fn always() -> u128 {
    [Loc::Sp, Loc::X(30), Loc::Tpidr, Loc::TpidrRo, Loc::Fpcr, Loc::Fpsr].iter().fold(0, |acc, l| acc | l.bit())
}

/// A function's code as [`summarize_all`] reads it, small enough to keep for every function of a program while their
/// summaries are worked out together: each block's reads, writes and calls, backwards, and its ways out.
#[derive(Clone, Debug, Default)]
pub struct Shape {
    blocks: Vec<(Vec<Item>, Vec<Out>)>,
    starts: Vec<usize>,
    /// The locations whose value it uses for more than to keep it in a place of its frame and load it back.
    used: u128,
    /// Its summary says every location ([`Shape::cut`]).
    cut: bool,
}

/// A stretch of a block, backwards: reads and writes between two calls (what is read before it is `read`, or what is
/// read after it and not `written`), a direct call, or a point where the state goes to code not known here.
#[derive(Clone, Copy, Debug)]
enum Item {
    Stretch {
        read: u128,
        written: u128,
        /// Those of [`own`]'s it only saves to its stack ([`slots`]): no read, but after a call that does not give them
        /// back.
        kept: u128,
        /// Those of `written` it loads back from there last, and those it reads after it did: the caller's, which it
        /// saved.
        back: u128,
        needed: u128,
    },
    Call(u64),
    Unknown,
    /// A host call with the context: as `Unknown`, and it reads these too ([`mir::HostArg::Reads`]).
    Host(u128),
    /// An indirect call ([`indirect`]).
    Indirect {
        read: u128,
        gone: u128,
    },
    /// A setjmp owner's call, which hands it [`own`]'s too.
    Owner(u64),
}

/// A way out of a block: to a block, a tail call, a return, or one to code not known here.
#[derive(Clone, Copy, Debug)]
enum Out {
    Block(usize),
    Tail(u64),
    Return,
    /// An indirect jump, to code that finds [`own`]'s as they are then, and that it hands these on to ([`handed_on`]).
    Jump(u128),
    Unknown,
}

/// The values of block `b` with a use other than as the value one of these stores writes. (A value is of its block
/// alone, so that its uses are found backwards.)
fn used(f: &Function, b: &mir::Block, store: impl Fn(Value) -> bool) -> BTreeSet<Value> {
    let mut values: BTreeSet<Value> = b.term.clone().iter_mut().filter_map(|t| t.operand_mut().copied()).collect();
    for &v in b.insts.iter().rev() {
        match f.inst(v).op {
            Op::Store { addr, .. } if store(v) => _ = values.insert(addr),
            ref op if !op.is_pure() || values.contains(&v) => values.extend(op.operands()),
            _ => {}
        }
    }
    values
}

impl Shape {
    /// `f`'s shape. `starts`: the compiler's tables have a function that starts at its entry. Such a one that only stores
    /// one of [`own`]'s to its stack saves it, to give it back, and does not read it.
    pub fn of(f: &Function, starts: bool) -> Shape {
        let out = |e: &mir::Edge| match e.to {
            Dest::Block(b) => Out::Block(b.0 as usize),
            Dest::Tail(t) => Out::Tail(t),
            _ => Out::Unknown,
        };
        let slots = slots(f);
        // (one whose own code reads all of V16 to V31 may save the registers: the places it keeps any of them in, and
        // one of X9 to X17, as it keeps its own)
        let locs = |v: &Value| if let Op::Get(l) = f.inst(*v).op { l.bit() } else { 0 };
        let gets = f.blocks().flat_map(|(_, b)| &b.insts).fold(0, |acc, v| acc | locs(v));
        let saver = gets & high_vectors() == high_vectors();
        let wide = if saver { slots_of(f, own() | scratch()) } else { HashSet::new() };
        let blocks = f
            .blocks()
            .map(|(_, b)| {
                let mut items = Vec::new();
                let (mut read, mut written, mut kept, mut back, mut needed) = (0u128, 0u128, 0u128, 0u128, 0u128);
                let mut open = false;
                let read_own = used(f, b, |v| slots.contains(&v));
                for &v in b.insts.iter().rev() {
                    match f.inst(v).op {
                        Op::Get(l) if l.bit() & own() != 0 && !read_own.contains(&v) => {
                            (kept, open) = (kept | l.bit(), true);
                            read |= if starts { 0 } else { l.bit() };
                        }
                        Op::Get(l) => (read, open) = (read | l.bit(), true),
                        Op::Set(l, x) => {
                            if slots.contains(&whole(f, x)) || wide.contains(&whole(f, x)) {
                                needed |= read & l.bit();
                                back |= l.bit() & !written;
                            }
                            (read, written, open) = (read & !l.bit(), written | l.bit(), true);
                            kept &= !l.bit();
                        }
                        ref op if op.exposes_state() => {
                            if open {
                                items.push(Item::Stretch { read, written, kept, back, needed });
                                (read, written, kept, back, needed, open) = (0, 0, 0, 0, 0, false);
                            }
                            items.push(match *op {
                                Op::Call { target } => Item::Call(target),
                                Op::CallIndirect { .. } => {
                                    let (read, gone) = indirect(f, b, v);
                                    Item::Indirect { read, gone }
                                }
                                Op::SetjmpCall { target, .. } => Item::Owner(target),
                                Op::HostCall { ref args, .. } => Item::Host(args.iter().fold(0, |acc, a| match a {
                                    mir::HostArg::Reads(l) => acc | l.bit(),
                                    _ => acc,
                                })),
                                _ => Item::Unknown,
                            });
                        }
                        _ => {}
                    }
                }
                if open {
                    items.push(Item::Stretch { read, written, kept, back, needed });
                }
                let outs = match b.term.as_ref().expect("a verified function") {
                    Term::Return => vec![Out::Return],
                    Term::Jump(e) => vec![out(e)],
                    Term::Branch { then, otherwise, .. } => vec![out(then), out(otherwise)],
                    Term::Switch { cases, .. } => cases.iter().map(|(_, e)| out(e)).chain([Out::Unknown]).collect(),
                    Term::IndirectJump(_) => vec![Out::Jump(handed_on(f))],
                    Term::Trap { .. } => vec![Out::Unknown],
                };
                (items, outs)
            })
            .collect();
        let entries = std::iter::once(f.start).chain(f.entries.iter().copied()).map(|b| b.0 as usize).collect();
        // (what it does more with than keep it in a place of its frame and load it back from there: a store to guest
        // memory is there for other code to load, and so is one to a place whose address it gives away, or that it
        // loads into something else)
        let used = f.blocks().flat_map(|(_, b)| used(f, b, |v| wide.contains(&v))).fold(0, |acc, v| acc | locs(&v));
        Shape { blocks, starts: entries, used, cut: false }
    }

    /// This one, of a function another entry cuts in two, where code not known here jumps from one part to the other
    /// with what the first left in any register: each may read any and change any ([`summarize_all`]).
    pub fn cut(mut self) -> Shape {
        self.cut = true;
        self
    }

    /// Whether it jumps to code not known here (a BR with no table).
    pub fn jumps(&self) -> bool {
        self.blocks.iter().any(|(_, outs)| outs.iter().any(|o| matches!(o, Out::Jump(_))))
    }

    /// This code or `other`: what a call of a function runs that has a wrapper, or a version for each state of the
    /// mods' switches.
    pub fn or(mut self, other: Shape) -> Shape {
        let n = self.blocks.len();
        let moved = |o| if let Out::Block(b) = o { Out::Block(b + n) } else { o };
        self.starts.extend(other.starts.iter().map(|b| b + n));
        self.used |= other.used;
        self.cut |= other.cut;
        let blocks = other.blocks.into_iter();
        self.blocks.extend(blocks.map(|(items, outs)| (items, outs.into_iter().map(moved).collect())));
        self
    }

    /// The functions it calls directly or by a tail call.
    pub fn callees(&self) -> impl Iterator<Item = u64> + '_ {
        self.blocks.iter().flat_map(|(items, outs)| {
            let calls =
                items.iter().filter_map(|i| if let Item::Call(t) | Item::Owner(t) = i { Some(*t) } else { None });
            calls.chain(outs.iter().filter_map(|o| if let Out::Tail(t) = o { Some(*t) } else { None }))
        })
    }

    /// What may be read at each block's start before it is written, given the callees' summaries, where code not known
    /// here reads `unknown`, a save to the stack `saves` (of what it stores) and `returns` may be read after a return.
    /// `after` hears, for each direct call and tail call, what may be read after it returns (the last time it is called
    /// for one, all of it). With them, those it reads after it loaded back what it saved of its caller's.
    fn read_in(
        &self,
        sums: &Summaries,
        (unknown, saves): (u128, u128),
        returns: u128,
        mut after: impl FnMut(u64, u128),
    ) -> (Vec<u128>, u128) {
        let all = every();
        let of = |t: u64| sums.get(&t).map_or(all, |s| s.reads);
        let (mut read_in, mut saved) = (vec![0u128; self.blocks.len()], 0);
        let mut changed = true;
        while changed {
            changed = false;
            for (b, (items, outs)) in self.blocks.iter().enumerate().rev() {
                let mut r = outs.iter().fold(0, |acc, o| {
                    acc | match *o {
                        Out::Block(s) => read_in[s],
                        Out::Tail(t) => {
                            after(t, returns);
                            of(t) | returns
                        }
                        Out::Return => returns,
                        Out::Jump(handed) => unknown | handed | returns,
                        Out::Unknown => unknown | returns,
                    }
                });
                for item in items {
                    r = match *item {
                        Item::Stretch { read, written, kept, back, needed } => {
                            saved |= needed | (r & back);
                            read | (kept & saves) | (r & !written)
                        }
                        Item::Call(t) => {
                            after(t, r & !over(&Op::Call { target: t }, sums));
                            r | of(t)
                        }
                        Item::Unknown => r | unknown,
                        Item::Host(read) => r | unknown | read,
                        Item::Indirect { read, gone } => (r & !gone) | (unknown & read),
                        Item::Owner(t) => {
                            after(t, r);
                            r | unknown | own() | of(t)
                        }
                    };
                }
                if r != read_in[b] {
                    read_in[b] = r;
                    changed = true;
                }
            }
        }
        (read_in, saved)
    }

    /// What its summary says it reads, given its callees' (`sums`): what it may read from the context before writing it, on
    /// any way through it. A direct call or tail call reads what its callee's summary says (every location without one);
    /// any other point where the state leaves for code not known here (an indirect call or jump, an SVC, a host call with
    /// the context, a setjmp, a trap, a jump to no instruction) reads what a caller may pass it ([`passed`]): what the
    /// function itself wrote before, it stores there. An indirect jump that hands X16 and X17 on reads them too
    /// ([`handed_on`]), and a host call the registers its callback is declared to read. A return reads nothing: what the
    /// caller reads after it, the caller's own sync takes care of.
    pub fn reads(&self, sums: &Summaries) -> u128 {
        let (read_in, saved) = self.read_in(sums, (passed(), 0), 0, |_, _| {});
        self.starts.iter().fold(saved, |acc, &b| acc | read_in[b])
    }

    /// Those of [`own`]'s that hold something else than it found where it returns or jumps on, given its callees' (`of`);
    /// `None` if it never does, as far as they are known.
    fn changes(&self, of: impl Fn(u64) -> Option<u128>) -> Option<u128> {
        // (which do at each block's start: forwards)
        let mut at: Vec<Option<u128>> = vec![None; self.blocks.len()];
        let (mut work, mut changes, mut saved) = (self.starts.clone(), None, 0);
        self.starts.iter().for_each(|&b| at[b] = Some(0));
        'blocks: while let Some(b) = work.pop() {
            let (items, outs) = &self.blocks[b];
            let mut other = at[b].expect("a block on the way");
            for item in items.iter().rev() {
                match *item {
                    Item::Stretch { written, kept, back, .. } => {
                        // (what it saves is not what it found)
                        saved |= other & kept;
                        other = (other | (written & own())) & !back;
                    }
                    Item::Call(t) | Item::Owner(t) => match of(t) {
                        Some(more) => other |= more,
                        None => continue 'blocks,
                    },
                    Item::Unknown | Item::Host(_) | Item::Indirect { .. } => {}
                }
            }
            for out in outs {
                match *out {
                    Out::Block(s) if at[s].is_none_or(|was| other & !was != 0) => {
                        at[s] = Some(at[s].unwrap_or(0) | other);
                        work.push(s);
                    }
                    Out::Tail(t) => changes = of(t).map(|more| changes.unwrap_or(0) | other | more).or(changes),
                    Out::Return | Out::Jump(_) => changes = Some(changes.unwrap_or(0) | other),
                    Out::Block(_) | Out::Unknown => {}
                }
            }
        }
        changes.map(|c| c | saved)
    }

    /// This shape with no read of its own code but those in `mask`.
    fn reading(mut self, mask: u128) -> Shape {
        for item in self.blocks.iter_mut().flat_map(|(items, _)| items) {
            if let Item::Stretch { read, .. } = item {
                *read &= mask;
            }
        }
        self
    }

    /// For each function it calls directly or by a tail call, what may be read after it returns ([`Summary::returns`]),
    /// `returns` being what may be read after this one does.
    pub fn after_calls(&self, sums: &Summaries, returns: u128) -> BTreeMap<u64, u128> {
        let mut read = BTreeMap::new();
        let _ = self.read_in(sums, (passed(), own()), returns, |t, r| *read.entry(t).or_default() |= r);
        read
    }
}

/// The summaries of the functions with a shape, worked out together: each one's reads made again from its callees'
/// until none changes (from nothing read: a call cycle reads what some way through it does), then what may be read
/// after each returns, from its callers'. A function they call that has no shape is code not known here (one of the
/// SDK's the host has in the game's place): it reads what a caller may pass it ([`passed`]), and what `host` says it
/// looks at of its caller's [`own`] (`None`: it never returns). A function whose own code reads all of V16 to V31 first
/// saves the registers, to give them back: its callers pass it none of the scratch ones it only keeps in a place of its
/// frame and loads back from there (as [`slots`] of its own), and one that wants such a one back reads it after the
/// call. One it reads again after it loaded it back, or that code it jumps on to reads, it is passed. One that is
/// [`Shape::cut`] may read every location and gives none back: each is stored before it is called and where it leaves,
/// a caller reads again after it what it wants of its own, and what it calls leaves it every one.
pub fn summarize_all(shapes: &BTreeMap<u64, Shape>, host: &BTreeMap<u64, Option<u128>>) -> Summaries {
    let (cut, shapes): (BTreeMap<u64, &Shape>, BTreeMap<u64, &Shape>) =
        shapes.iter().map(|(&e, sh)| (e, sh)).partition(|(_, sh)| sh.cut);
    let mut callers: BTreeMap<u64, BTreeSet<u64>> = BTreeMap::new();
    for (&e, sh) in &shapes {
        for t in sh.callees() {
            callers.entry(t).or_default().insert(e);
        }
    }
    let looks_at = |t: u64| host.get(&t).copied().flatten().unwrap_or(0);
    let unknown = |t: u64| Summary { reads: passed() | looks_at(t), returns: every(), ..Summary::default() };
    let called = shapes.values().chain(cut.values()).flat_map(|sh| sh.callees());
    let mut sums: Summaries = called.map(|t| (t, unknown(t))).collect();
    sums.extend(shapes.keys().map(|&e| (e, Summary::default())));
    sums.extend(cut.keys().map(|&e| (e, Summary::cut())));
    // (each callee with a shape reads nothing yet: what is read is read by the function's own code)
    let saves = |sh: &Shape| sh.reads(&sums) & high_vectors() == high_vectors();
    let savers: BTreeMap<u64, Shape> = shapes
        .iter()
        .filter(|(_, sh)| saves(sh))
        .map(|(&e, &sh)| (e, sh.clone().reading(passed() | own() | sh.used)))
        .collect();
    settle(&shapes, |e| {
        let reads = savers.get(&e).unwrap_or(shapes[&e]).reads(&sums);
        let changed = reads != sums[&e].reads;
        sums.get_mut(&e).expect("a shape's").reads = reads;
        if changed { callers.get(&e).into_iter().flatten().copied().collect() } else { Vec::new() }
    });
    // (none of them returns yet: what comes after a call of one that never does, as of an abort, does not run)
    let mut changes: BTreeMap<u64, u128> = BTreeMap::new();
    settle(&shapes, |e| {
        let host = |t| if cut.contains_key(&t) { Some(own()) } else { (host.get(&t) != Some(&None)).then_some(0) };
        let of = |t: u64| if shapes.contains_key(&t) { changes.get(&t).copied() } else { host(t) };
        let now = shapes[&e].changes(of);
        if now == changes.get(&e).copied() {
            return Vec::new();
        }
        changes.extend(now.map(|c| (e, c)));
        callers.get(&e).into_iter().flatten().copied().collect()
    });
    for (e, c) in changes {
        sums.get_mut(&e).expect("a shape's").changes = c;
    }
    for (e, s) in sums.iter_mut().filter(|(e, _)| shapes.contains_key(e)) {
        s.returns = if savers.contains_key(e) { every() } else { returned() | (s.reads & !passed() & !own()) };
    }
    for t in cut.values().flat_map(|sh| sh.callees()) {
        if let Some(s) = sums.get_mut(&t) {
            s.returns = every();
        }
    }
    settle(&shapes, |e| {
        let after = shapes[&e].after_calls(&sums, sums[&e].returns);
        let mut again = Vec::new();
        for (t, read) in after {
            if let Some(s) = sums.get_mut(&t).filter(|s| read & !s.returns != 0) {
                s.returns |= read;
                again.push(t);
            }
        }
        again
    });
    sums
}

/// `step` for each function, and again for each one it names, until it names none.
fn settle(shapes: &BTreeMap<u64, &Shape>, mut step: impl FnMut(u64) -> Vec<u64>) {
    let mut work: VecDeque<u64> = shapes.keys().copied().collect();
    let mut queued: BTreeSet<u64> = shapes.keys().copied().collect();
    while let Some(e) = work.pop_front() {
        queued.remove(&e);
        for t in step(e) {
            if queued.insert(t) {
                work.push_back(t);
            }
        }
    }
}

/// Follow bitcasts and lane zero when they carry the entire low 64 bits of a D-register save.
fn carries_low_half(f: &Function, v: Value) -> Option<Value> {
    match f.inst(v).op {
        Op::Bitcast(_, x) => Some(x),
        Op::Extract(x, 0) if f.ty(v)?.bits() >= 64 => Some(x),
        Op::Insert(_, 0, x) if f.ty(x)?.bits() >= 64 => Some(x),
        _ => None,
    }
}

fn whole(f: &Function, mut v: Value) -> Value {
    while let Some(x) = carries_low_half(f, v) {
        v = x;
    }
    v
}

/// The values of `f` that are at a constant from the SP it starts with, with that constant: through SP and the frame
/// pointer, which a call gives back. And whether two ways bring one of the two to a block differently: the register may
/// hold an address of the frame there that is followed no further.
fn in_frame(f: &Function) -> (HashMap<Value, i64>, bool) {
    let (mut at, mut lost): (HashMap<Value, i64>, bool) = (HashMap::new(), false);
    let succs = f.succs();
    // (SP's and the frame pointer's at each block's start)
    let mut starts: Vec<Option<[Option<i64>; 2]>> = vec![None; f.block_count()];
    starts[f.start.0 as usize] = Some([Some(0), None]);
    let mut work = vec![f.start.0 as usize];
    while let Some(b) = work.pop() {
        let mut now = starts[b].expect("a block on the way");
        for &v in &f.block(BlockId(b as u32)).insts {
            let constant = |k| if let Op::Const { value, .. } = f.inst(k).op { Some(value as i64) } else { None };
            let is = match f.inst(v).op {
                Op::Get(Loc::Sp) => now[0],
                Op::Get(Loc::X(29)) => now[1],
                Op::Bin(mir::BinOp::Add, a, k) => at.get(&a).zip(constant(k)).map(|(a, k)| a.wrapping_add(k)),
                Op::Bin(mir::BinOp::Sub, a, k) => at.get(&a).zip(constant(k)).map(|(a, k)| a.wrapping_sub(k)),
                _ => None,
            };
            match f.inst(v).op {
                Op::Set(Loc::Sp, x) => now[0] = at.get(&x).copied(),
                Op::Set(Loc::X(29), x) => now[1] = at.get(&x).copied(),
                _ => {}
            }
            match is {
                Some(k) => _ = at.insert(v, k),
                None => _ = at.remove(&v),
            }
        }
        for &s in &succs[b] {
            let met = starts[s].map_or(now, |was| [0, 1].map(|i| was[i].filter(|_| was[i] == now[i])));
            lost |= starts[s].is_some_and(|was| was != now);
            if starts[s] != Some(met) {
                starts[s] = Some(met);
                work.push(s);
            }
        }
    }
    (at, lost)
}

/// The eight bytes of `f`'s frame (by `at`, [`in_frame`]'s) whose address goes somewhere other code may load from: into
/// a register, to memory, or into any operation but a load or a store through it and the sum that makes another
/// address of the frame. A callee given such an address may read what is stored there.
fn escaped(f: &Function, at: &HashMap<Value, i64>) -> HashSet<i64> {
    let mut out = HashSet::new();
    let mut escape = |x: Value| _ = at.get(&x).map(|k| out.insert(k.div_euclid(8)));
    for (_, b) in f.blocks() {
        for &v in &b.insts {
            match f.inst(v).op {
                Op::Load { .. } | Op::Mark { .. } | Op::Set(Loc::Sp | Loc::X(29), _) => {}
                Op::Store { value, .. } => escape(value),
                Op::Bin(mir::BinOp::Add | mir::BinOp::Sub, ..) if at.contains_key(&v) => {}
                ref op => op.operands().into_iter().for_each(&mut escape),
            }
        }
        if let Some(Term::IndirectJump(x) | Term::Switch { value: x, .. }) = b.term {
            escape(x);
        }
    }
    out
}

/// The stores to `f`'s stack of one of `found` as `f` found it, which nothing wrote before, nor a call or the host
/// (`changes`), each with its location; and the `Set`s of one that such a store is not on every way to.
fn as_found(f: &Function, found: u128, changes: impl Fn(&Op) -> u128) -> (BTreeMap<Value, Loc>, HashSet<Value>) {
    let (mut stores, mut unsaved) = (BTreeMap::new(), HashSet::new());
    // (what may have been written at each block's start, and what may not have been saved: forwards)
    let succs = f.succs();
    let mut starts = vec![(0u128, 0u128); f.block_count()];
    starts[f.start.0 as usize].1 = found;
    let mut work: Vec<usize> = (0..f.block_count()).collect();
    while let Some(b) = work.pop() {
        let (mut w, mut not) = starts[b];
        let mut gets = BTreeMap::new();
        for &v in &f.block(BlockId(b as u32)).insts {
            match f.inst(v).op {
                Op::Set(l, _) => {
                    w |= l.bit();
                    if not & l.bit() != 0 {
                        unsaved.insert(v);
                    }
                }
                Op::Get(l) if found & !w & l.bit() != 0 => _ = gets.insert(v, l),
                Op::Store { value, space: mir::Space::Stack, .. } => match gets.get(&whole(f, value)) {
                    Some(&l) => {
                        stores.insert(v, l);
                        not &= !l.bit();
                    }
                    None => _ = stores.remove(&v),
                },
                ref op if op.exposes_state() => w |= changes(op),
                _ => {}
            }
        }
        for &s in &succs[b] {
            let (more, less) = starts[s];
            if (w & !more, not & !less) != (0, 0) {
                starts[s] = (more | w, less | not);
                work.push(s);
            }
        }
    }
    (stores, unsaved)
}

/// The stores that save one of [`own`]'s to `f`'s frame, and the loads that give it back: those of a place there that
/// is stored to only with the one `f` found, on every way to a load, and loaded from only into it. (A function reaches
/// such a place at a constant from SP or the frame pointer alone: a place whose address it puts anywhere else
/// ([`escaped`]) is none, and a function where two ways bring SP or the frame pointer to a block differently
/// ([`in_frame`]), or with a callback whose site names the frame pointer, has none.)
///
/// Code that is handed the address of another place of the frame (a local's, an array's) is trusted to stay in what it
/// was given: an index that leaves its array, or a callee that looks past its argument, is not followed. A store there
/// changes nothing for the lifted function's caller, which keeps its register whatever the function loads back; a load
/// there finds what the stack held before in place of the caller's register. This is tested, not proven: a local build
/// kept a marker in every left-out save place and reported where lifted code loaded one (in a load of four bytes or
/// more) or where a function did not find its own at its load back. On a scripted walk through 63 of the game's places
/// no function missed its marker. The one load it reported was the game's random-number generator reading its own
/// state: most likely a number it had made itself, which the check cannot tell from a read of a left-out save. A
/// planted function that reads or writes past its array is reported. The other choice, every save kept in a function
/// that gives any address of its frame away, was measured and not taken (docs/dev/reference/builder.md, `summaries`).
/// `LONGSHOT_SLIM=marks,slow,sync` builds with every save kept.
fn slots(f: &Function) -> HashSet<Value> {
    slots_of(f, own())
}

/// As [`slots`], of the locations of `found`.
fn slots_of(f: &Function, found: u128) -> HashSet<Value> {
    let (saves, unsaved) = as_found(f, found, |_| 0);
    if saves.is_empty() {
        return HashSet::new();
    }
    // (what each value goes to whole: one of `own`'s alone, or something else too)
    let mut into: HashMap<Value, Option<Loc>> = HashMap::new();
    for (_, b) in f.blocks() {
        let mut goes = |x: Value, l: Option<Loc>| {
            into.entry(whole(f, x)).and_modify(|was| *was = was.filter(|_| *was == l)).or_insert(l);
        };
        for &v in &b.insts {
            match f.inst(v).op {
                Op::Set(l, x) if l.bit() & found != 0 => goes(x, (!unsaved.contains(&v)).then_some(l)),
                _ if carries_low_half(f, v).is_some() => {
                    // whole() follows the inserted D lane. The upper half still reads the base.
                    if let Op::Insert(base, ..) = f.inst(v).op {
                        goes(base, None);
                    }
                }
                ref op => op.operands().into_iter().for_each(|x| goes(x, None)),
            }
        }
        b.term.clone().iter_mut().filter_map(|t| t.operand_mut()).for_each(|x| goes(*x, None));
    }
    let (at, lost) = in_frame(f);
    // (a callback that its site hands the frame pointer may load from any place of the frame)
    let fp = mir::HostArg::Reads(Loc::X(29));
    let handed = |v: &Value| matches!(&f.inst(*v).op, Op::HostCall { args, .. } if args.contains(&fp));
    if lost || f.blocks().flat_map(|(_, b)| &b.insts).any(handed) {
        return HashSet::new();
    }
    // (what each eight bytes of the frame are: a whole register's place, or something else too)
    let mut places: HashMap<i64, Option<(Loc, i64, i64)>> = HashMap::new();
    let mut accesses = Vec::new();
    for &v in f.blocks().flat_map(|(_, b)| &b.insts) {
        let bytes = |ty: mir::Type| i64::from(ty.bits() / 8);
        let (addr, bytes, l) = match f.inst(v).op {
            Op::Load { ty, addr, .. } => (addr, bytes(ty), into.get(&v).copied().flatten()),
            Op::Store { addr, value, .. } => (addr, f.ty(value).map_or(16, bytes), saves.get(&v).copied()),
            Op::Set(..) | Op::Mark { .. } => continue,
            // (an exclusive or an atomic: 16 bytes at most)
            ref op if !op.is_pure() => match op.operands().into_iter().find(|x| at.contains_key(x)) {
                Some(addr) => (addr, 16, None),
                None => continue,
            },
            _ => continue,
        };
        // (from the SP it starts with up is its caller's frame: the caller's registers, where a piece of the caller's
        // code that the compiler cut out of it saves them)
        let Some(&from) = at.get(&addr).filter(|&&from| from < 0) else { continue };
        let place = l.filter(|_| bytes >= 8).map(|l| (l, from, bytes));
        for eight in from.div_euclid(8)..=(from + bytes - 1).div_euclid(8) {
            places.entry(eight).and_modify(|was| *was = was.filter(|_| *was == place)).or_insert(place);
        }
        accesses.extend(place.map(|p| (v, p)));
    }
    for eight in escaped(f, &at) {
        places.insert(eight, None);
    }
    let whole_place = |&(_, from, bytes): &(Loc, i64, i64), p| {
        (from.div_euclid(8)..=(from + bytes - 1).div_euclid(8)).all(|eight| places[&eight] == Some(p))
    };
    accesses.retain(|(_, p)| whole_place(p, *p));
    // (one place for each)
    let mut saved: HashMap<Loc, Option<(Loc, i64, i64)>> = HashMap::new();
    for (_, p) in accesses.iter().filter(|(v, _)| saves.contains_key(v)) {
        saved.entry(p.0).and_modify(|was| *was = was.filter(|was| was == p)).or_insert(Some(*p));
    }
    accesses.retain(|(_, p)| saved.get(&p.0) == Some(&Some(*p)));
    // (one it never loads back, where it goes on to a caller or to another function, is no save: an argument on the
    // stack. One that never does loads none back: there the calling convention, which passes none of these, is trusted)
    let ends = f.blocks().any(|(_, b)| match b.term.as_ref().expect("a verified function") {
        Term::Return | Term::IndirectJump(_) => true,
        t => t.edges().iter().any(|e| matches!(e.to, Dest::Tail(_))),
    });
    let back: HashSet<Loc> = accesses.iter().filter(|(v, _)| !saves.contains_key(v)).map(|(_, p)| p.0).collect();
    accesses.into_iter().filter(|(_, p)| !ends || back.contains(&p.0)).map(|(v, _)| v).collect()
}

/// The stores the writer leaves out: each saves one of [`own`]'s to `f`'s stack as `f` found it, where no caller passes
/// it one, nor reads it after `f` (which gives it back, then, on every way out; but a caller may read it after a
/// function that jumps on to `f`). What it would save is what some function left in the context, and no one reads what
/// is loaded back.
pub(crate) fn saves(f: &Function, sums: &Summaries) -> BTreeSet<Value> {
    // (a piece of a split function finds what another piece wrote)
    let Some(sum) = sums.get(&f.entry).filter(|_| f.pieces.is_none()) else { return BTreeSet::new() };
    // (a store whose place's address goes elsewhere is none of [`slots`]', so its value is read: not one of these)
    as_found(f, own() & !sum.reads & !sum.changes & !sum.returns, |op| !over(op, sums)).0.into_keys().collect()
}

/// What is read where block `b`'s state leaves `f` ([`Sync::exit`]), given the program's summaries.
fn leaves(f: &Function, b: usize, sums: &Summaries) -> u128 {
    let returns = sums.get(&f.entry).map_or(u128::MAX, |s| s.returns);
    let term = f.block(BlockId(b as u32)).term.as_ref().expect("a verified function");
    let left = match term {
        Term::Return => returns,
        Term::Jump(_) | Term::Branch { .. } => 0,
        // (a switch's value that no case names: a jump to code not known here)
        Term::Switch { .. } => passed() | returns,
        Term::IndirectJump(_) => {
            passed() | handed_on(f) | returns | sums.get(&f.entry).map_or(u128::MAX, |s| s.changes)
        }
        Term::Trap { .. } => !own(),
    };
    term.edges().iter().fold(left, |acc, e| {
        acc | match e.to {
            Dest::Block(_) => 0,
            Dest::Tail(t) => sums.get(&t).map_or(u128::MAX, |s| s.reads | always() | returns),
            _ => u128::MAX,
        }
    })
}

/// Those of [`own`]'s that a caller reads after `f`, where block `b` goes on to code not known here: that gives them
/// back, but leaves anything in their places in the context. (After one that is [`Shape::cut`], that code may be the
/// rest of `f`, which leaves there what the caller had, and `f` its own.)
fn after_jump(f: &Function, b: usize, sums: Option<&Summaries>) -> u128 {
    match f.block(BlockId(b as u32)).term {
        Some(Term::IndirectJump(_) | Term::Switch { .. }) => {
            sums.map_or(0, |m| own() & m.get(&f.entry).map_or(u128::MAX, |s| if s.cut { 0 } else { s.returns }))
        }
        _ => 0,
    }
}

/// What is spilled before and reloaded after each call or SVC.
pub(crate) type Around = HashMap<Value, (Vec<Loc>, Vec<Loc>)>;

/// Where the writer syncs which locations.
pub(crate) struct Sync {
    /// Reloaded at the entry.
    pub entry: Vec<Loc>,
    /// Spilled before each call or SVC, and reloaded after it.
    pub around: Around,
    /// Spilled where each block's state leaves the function (its exits and its edges' tail calls and traps).
    pub exit: Vec<Vec<Loc>>,
    /// Stored once the code that each block's indirect jump goes to has returned ([`after_jump`]).
    pub after: Vec<Vec<Loc>>,
    /// Spilled on the way from one block to another (the first's and the second's index).
    pub edges: HashMap<(usize, usize), Vec<Loc>>,
}

/// The locations stored on the ways into each block that wrote them ([`crate::Slim::sync`]), by block: those that are
/// dirty on some ways in and clean on others, and on every way on from the block are exposed before they are written
/// again. Each way stores no more than it did at that later point, and one that had not written the location need
/// neither load nor store it. (A loop stores no more either: a way around that writes the location again before it is
/// exposed is a way on from the block that does.)
///
/// Between two points that expose the state the context holds whichever value was stored last, with this and without:
/// what reads it there (a poll's `HOS_CHAIN` record of the link register) may read a newer one with it.
fn joins(f: &Function, succs: &[Vec<usize>], preds: &[Vec<usize>], live: Option<&Live>) -> Vec<u128> {
    let nb = f.block_count();
    let block = |b: usize| f.block(BlockId(b as u32));
    // (exposed before written, on every way on: backwards, must)
    let exposed_through = |b: usize, mut e: u128| -> u128 {
        let mut l = live.map_or(u128::MAX, |lv| lv.out(b));
        for &v in block(b).insts.iter().rev() {
            match f.inst(v).op {
                Op::Set(loc, _) => e &= !loc.bit(),
                // (a summarized call exposes what it spills, what its callee reads and what may be read after it
                // (`sync`'s mask); a location it leaves goes on to the next point)
                ref op if op.exposes_state() => {
                    e = match live.map(|lv| (lv.read_by(b, v), over(op, lv.sums))) {
                        Some(((Some(read), gone), over)) => read | ((e | l) & !over & !gone),
                        _ => u128::MAX,
                    };
                }
                _ => {}
            }
            if let Some(lv) = live {
                l = lv.step(b, v, l);
            }
        }
        e
    };
    let mut exposed = vec![u128::MAX; nb];
    let mut changed = true;
    while changed {
        changed = false;
        for b in (0..nb).rev() {
            // (a way out exposes what is read there; an end with no way on at all is one)
            let left = live.filter(|lv| lv.exits[b]).map_or(u128::MAX, |lv| lv.leaves(b));
            let out = succs[b].iter().fold(left, |acc, &s| acc & exposed[s]);
            let e = exposed_through(b, out);
            if e != exposed[b] {
                exposed[b] = e;
                changed = true;
            }
        }
    }
    let dirty_through = |b: usize, d: u128| -> u128 {
        block(b).insts.iter().fold(d, |d, &v| match f.inst(v).op {
            Op::Set(loc, _) => d | loc.bit(),
            ref op if op.exposes_state() => live.map_or(0, |lv| over(op, lv.sums)),
            _ => d,
        })
    };
    let entry = |b: usize| b == f.start.0 as usize || f.entries.iter().any(|e| e.0 as usize == b);
    let mut at = vec![0u128; nb];
    loop {
        let mut out = vec![0u128; nb];
        let mut changed = true;
        while changed {
            changed = false;
            for b in 0..nb {
                let din = preds[b].iter().fold(0, |acc, &p| acc | out[p]) & !at[b];
                let d = dirty_through(b, din);
                if d != out[b] {
                    out[b] = d;
                    changed = true;
                }
            }
        }
        // (a block made clean may make a way into the next one clean)
        let mut grew = false;
        for b in 0..nb {
            let any = preds[b].iter().fold(0, |acc, &p| acc | out[p]);
            let all = if entry(b) { 0 } else { preds[b].iter().fold(u128::MAX, |acc, &p| acc & out[p]) };
            // (and only what may still be read there: a way on that never leaves, an endless loop, reads nothing)
            let more = any & !all & exposed[b] & live.map_or(u128::MAX, |lv| lv.live_in[b]) & !at[b];
            if more != 0 {
                at[b] |= more;
                grew = true;
            }
        }
        if !grew {
            return at;
        }
    }
}

pub(crate) fn sync(f: &Function, callee_saved: bool, at_joins: bool, sums: Option<&Summaries>) -> Sync {
    let nb = f.block_count();
    let block = |b: usize| f.block(BlockId(b as u32));
    let term = |b: usize| block(b).term.as_ref().expect("a verified function");
    let succs = f.succs();
    let mut preds = vec![Vec::new(); nb];
    for (b, ss) in succs.iter().enumerate() {
        for &s in ss {
            preds[s].push(b);
        }
    }
    let exits: Vec<bool> = (0..nb).map(|b| term(b).exposes_state()).collect();
    let start = f.start.0 as usize;

    // (live, backwards, may: the locations whose value may be read on some way on, from a slot or from the context.
    // Only with the summaries: without them every call spills every dirty slot, as before)
    let live = sums.map(|sums| Live::new(f, sums, &succs, &exits));
    let joined = if at_joins { joins(f, &succs, &preds, live.as_ref()) } else { vec![0u128; nb] };

    // dirty, forwards
    // (one instruction's effect on the dirty set: after a call none is, the callee wrote the context)
    // (with the summaries a guest call leaves none of [`own`]'s there)
    let own = sums.map_or(0, |sums| held(f, sums));
    let dirty_step = |v: Value, d: u128| -> u128 {
        match f.inst(v).op {
            Op::Set(loc, _) => d | loc.bit(),
            ref op if op.exposes_state() => sums.map_or(0, |sums| own & over(op, sums)),
            _ => d,
        }
    };
    let dirty_through = |b: usize, d: u128| -> u128 { block(b).insts.iter().fold(d, |d, &v| dirty_step(v, d)) };
    let mut dirty_in = vec![0u128; nb];
    let mut dirty_out = vec![0u128; nb];
    let mut changed = true;
    while changed {
        changed = false;
        for b in 0..nb {
            // (the entry adds nothing dirty: its slots were just reloaded; a loop back to it does)
            let din = preds[b].iter().fold(0, |acc, &p| acc | dirty_out[p]) & !joined[b];
            let dout = dirty_through(b, din);
            if din != dirty_in[b] || dout != dirty_out[b] {
                dirty_in[b] = din;
                dirty_out[b] = dout;
                changed = true;
            }
        }
    }

    // (what each way out stores: the dirty slots someone may read there)
    let exit_of = |b: usize| dirty_out[b] & live.as_ref().map_or(u128::MAX, |lv| lv.leaves(b));

    // read, backwards
    let read_out = |b: usize, read_in: &[u128]| -> u128 {
        // (a way on that stores a dirty slot reads it)
        let mut r = succs[b].iter().fold(0, |acc, &s| acc | read_in[s] | (dirty_out[b] & joined[s]));
        if exits[b] {
            r |= exit_of(b) | after_jump(f, b, sums);
        }
        r
    };
    // (the dirty set before each instruction of a block, for the calls' spills)
    let dirty_before = |b: usize| -> Vec<u128> {
        let mut d = dirty_in[b];
        let mut out = Vec::with_capacity(block(b).insts.len());
        for &v in &block(b).insts {
            out.push(d);
            d = dirty_step(v, d);
        }
        out
    };
    let dirty_at: Vec<Vec<u128>> = (0..nb).map(dirty_before).collect();
    // (what a guest call gives back as it was)
    let kept = if callee_saved { (19..=29).fold(Loc::Sp.bit(), |acc, n| acc | Loc::X(n).bit()) } else { 0 };
    let read_through = |b: usize, mut r: u128, around: Option<&mut Around>| -> u128 {
        let mut around = around;
        let mut l = live.as_ref().map_or(u128::MAX, |lv| lv.out(b));
        for (i, &v) in block(b).insts.iter().enumerate().rev() {
            match f.inst(v).op {
                Op::Get(loc) => r |= loc.bit(),
                Op::Set(loc, _) => r &= !loc.bit(),
                ref op if op.exposes_state() => {
                    // (a call reads everything and may write everything but what it keeps: the dirty slots spilled
                    // before it, the slots read after it reloaded. A summarized one reads only what its callee may:
                    // a dirty slot that neither it nor anything after it reads is not stored)
                    let (keeps, over) = (keeps(op, kept, sums), sums.map_or(0, |sums| over(op, sums)));
                    let (read, gone) = live.as_ref().map_or((None, 0), |lv| lv.read_by(b, v));
                    let spill = dirty_at[b][i] & read.map_or(u128::MAX, |t| t | (l & !over & !gone));
                    // (a slot whose location holds no value after it may keep the old one)
                    if let Some(a) = around.as_deref_mut() {
                        a.insert(v, (Loc::from_bits(spill), Loc::from_bits(r & !keeps & !gone)));
                    }
                    r = spill | (r & keeps);
                }
                _ => {}
            }
            if let Some(lv) = &live {
                l = lv.step(b, v, l);
            }
        }
        r
    };
    let mut read_in = vec![0u128; nb];
    let mut changed = true;
    while changed {
        changed = false;
        for b in (0..nb).rev() {
            let r = read_through(b, read_out(b, &read_in), None);
            if r != read_in[b] {
                read_in[b] = r;
                changed = true;
            }
        }
    }

    let mut around = HashMap::new();
    for b in 0..nb {
        read_through(b, read_out(b, &read_in), Some(&mut around));
    }
    // (a piece of a split function may be entered at any of its entries: what any of them reads)
    let entry = f.entries.iter().fold(read_in[start], |acc, b| acc | read_in[b.0 as usize]);
    let mut edges = HashMap::new();
    for b in 0..nb {
        for &p in &preds[b] {
            if dirty_out[p] & joined[b] != 0 {
                edges.insert((p, b), Loc::from_bits(dirty_out[p] & joined[b]));
            }
        }
    }
    let exit = (0..nb).map(|b| Loc::from_bits(exit_of(b))).collect();
    let after = (0..nb).map(|b| Loc::from_bits(after_jump(f, b, sums))).collect();
    let s = Sync { entry: Loc::from_bits(entry), around, exit, after, edges };
    // (LONGSHOT_SYNC_CHECK=1: the check in a release build too, on every function the lift writes)
    static CHECK: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    if cfg!(debug_assertions) || *CHECK.get_or_init(|| std::env::var("LONGSHOT_SYNC_CHECK").is_ok_and(|v| v == "1")) {
        assert_eq!(check(f, &s, callee_saved, sums), Ok(()));
    }
    s
}

/// Those of [`own`]'s that `f` holds a value of: what its code names, what its callers pass it, and what they read after
/// it (all of them in a piece of a split function, which another piece may have given any). The others are its caller's:
/// it finds no value of them, and has none for the host.
fn held(f: &Function, sums: &Summaries) -> u128 {
    if f.pieces.is_some() {
        return own();
    }
    let named = |acc, &v: &Value| match f.inst(v).op {
        Op::Get(l) | Op::Set(l, _) => acc | l.bit(),
        _ => acc,
    };
    let passed = sums.get(&f.entry).map_or(u128::MAX, |s| s.reads | s.returns);
    own() & f.blocks().flat_map(|(_, b)| &b.insts).fold(passed, named)
}

/// Those of [`own`]'s that a guest call `op` gives back: all, but for a direct callee's [`Summary::changes`].
fn over(op: &Op, sums: &Summaries) -> u128 {
    match op {
        Op::Call { target } | Op::SetjmpCall { target, .. } => own() & !sums.get(target).map_or(0, |s| s.changes),
        Op::CallIndirect { .. } => own(),
        _ => 0,
    }
}

/// What the callee of the indirect call `call` of block `b` may read, and what holds no value once it returns. It is
/// passed what the calling convention says, but for X8 where that is the register the call goes through: then it holds
/// the callee's address, and not the one of a result. Neither X8 nor the scratch registers come back. But a TLS
/// descriptor's resolver gives all of them back, so a call through X1 (its call's, always) may be one.
fn indirect(f: &Function, b: &mir::Block, call: Value) -> (u128, u128) {
    let Op::CallIndirect { target, .. } = f.inst(call).op else { unreachable!("an indirect call") };
    let (mut x1, mut x8) = (None, None);
    for &v in b.insts.iter().take_while(|&&v| v != call) {
        match f.inst(v).op {
            Op::Get(Loc::X(1)) => x1 = Some(v),
            Op::Set(Loc::X(1), x) => x1 = Some(x),
            Op::Get(Loc::X(8)) => x8 = Some(v),
            Op::Set(Loc::X(8), x) => x8 = Some(x),
            _ => {}
        }
    }
    let result = Loc::X(8).bit();
    let read = if x8 == Some(target) { passed() & !result } else { passed() };
    (read, if x1 == Some(target) { 0 } else { scratch() | result })
}

/// The slots that hold their values after `op`: those a guest call keeps without the summaries (`kept`), and with them
/// what it gives back ([`over`]; a setjmp owner's call does on both its ways).
fn keeps(op: &Op, kept: u128, sums: Option<&Summaries>) -> u128 {
    let kept = if op.keeps_callee_saved() { kept } else { 0 };
    sums.map_or(kept, |sums| (kept & !own()) | over(op, sums))
}

/// Which locations' values may still be read, before each block's end (backwards, may).
struct Live<'a> {
    f: &'a Function,
    sums: &'a Summaries,
    live_in: Vec<u128>,
    succs: &'a [Vec<usize>],
    exits: &'a [bool],
}

impl<'a> Live<'a> {
    fn new(f: &'a Function, sums: &'a Summaries, succs: &'a [Vec<usize>], exits: &'a [bool]) -> Live<'a> {
        let mut l = Live { f, sums, live_in: vec![0; f.block_count()], succs, exits };
        let mut changed = true;
        while changed {
            changed = false;
            for b in (0..f.block_count()).rev() {
                let mut x = l.out(b);
                for &v in f.block(BlockId(b as u32)).insts.iter().rev() {
                    x = l.step(b, v, x);
                }
                if x != l.live_in[b] {
                    l.live_in[b] = x;
                    changed = true;
                }
            }
        }
        l
    }

    /// What a summarized call reads: its callee's summary and [`always`], an indirect call's what it passes (None:
    /// another call, which reads everything). And what holds no value after it.
    fn read_by(&self, b: usize, call: Value) -> (Option<u128>, u128) {
        match self.f.inst(call).op {
            Op::Call { target } => (self.sums.get(&target).map(|s| s.reads | always()), 0),
            Op::CallIndirect { .. } => {
                let (read, gone) = indirect(self.f, self.f.block(BlockId(b as u32)), call);
                (Some(read), gone)
            }
            _ => (None, 0),
        }
    }

    /// What is read where block `b`'s state leaves the function.
    fn leaves(&self, b: usize) -> u128 {
        leaves(self.f, b, self.sums)
    }

    /// Live at block `b`'s end.
    fn out(&self, b: usize) -> u128 {
        let left = if self.exits[b] { self.leaves(b) } else { 0 };
        self.succs[b].iter().fold(left, |acc, &s| acc | self.live_in[s])
    }

    /// Live before `op`, given what is live after it.
    fn step(&self, b: usize, v: Value, l: u128) -> u128 {
        match self.f.inst(v).op {
            Op::Get(loc) => l | loc.bit(),
            Op::Set(loc, _) => l & !loc.bit(),
            ref op if op.exposes_state() => match self.read_by(b, v) {
                (None, _) => u128::MAX,
                (Some(read), gone) => read | (l & !gone),
            },
            _ => l,
        }
    }
}

/// Checks `sync`'s answer against `f` on its own, way by way: at every instruction, whether each location's slot and
/// its place in the context hold the state's value there on every way to it. Each [`Op::Get`] and each spill must find
/// its slot holding it, each point that exposes the state what is read there in the context ([`leaves`], a callee's
/// summary), and each reload the context. With the summaries also which locations hold a value at all: after a call
/// those its callee's summary does not give back ([`Summary::returns`]) hold none until they are written, so nothing
/// may read them (a slot of one may still be reloaded and stored again, where ways with and without a value meet). It
/// shares nothing with the passes above but their result.
pub(crate) fn check(f: &Function, s: &Sync, callee_saved: bool, sums: Option<&Summaries>) -> Result<(), String> {
    const ALL: u128 = u128::MAX;
    let bits = |locs: &[Loc]| locs.iter().fold(0u128, |acc, l| acc | l.bit());
    let every = Loc::all().fold(0, |acc, l| acc | l.bit());
    let (nb, succs) = (f.block_count(), f.succs());
    // (what is whole wherever the host may look: not what it holds no value of)
    let every = every & !sums.map_or(0, |sums| own() & !held(f, sums));
    let kept = if callee_saved { (19..=29).fold(Loc::Sp.bit(), |acc, n| acc | Loc::X(n).bit()) } else { 0 };
    // (the slots and the context's places that hold the state, and the locations with a value, at each block's start:
    // met over the ways in)
    let mut at: Vec<(u128, u128, u128)> = vec![(ALL, ALL, ALL); nb];
    let entry = (bits(&s.entry), ALL, ALL);
    for b in f.entries.iter().copied().chain([f.start]) {
        at[b.0 as usize] = entry;
    }
    let mut seen = vec![false; nb];
    let mut work: Vec<usize> = f.entries.iter().copied().chain([f.start]).map(|b| b.0 as usize).collect();
    while let Some(b) = work.pop() {
        seen[b] = true;
        let (mut slot, mut ctx, mut known) = at[b];
        let fail = |what: String, miss: u128| Err(format!("{:x} b{b}: {what}: {:?}", f.entry, Loc::from_bits(miss)));
        let block = f.block(BlockId(b as u32));
        for &v in &block.insts {
            match f.inst(v).op {
                Op::Get(l) if slot & l.bit() == 0 => return fail(format!("%{} reads a stale slot", v.0), l.bit()),
                Op::Get(l) if known & l.bit() == 0 => {
                    return fail(format!("%{} reads what no callee gave back", v.0), l.bit());
                }
                Op::Set(l, _) => {
                    slot |= l.bit();
                    ctx &= !l.bit();
                    known |= l.bit();
                }
                ref op if op.exposes_state() => {
                    let (spill, reload) = s.around.get(&v).ok_or_else(|| format!("{:x}: {v:?} not synced", f.entry))?;
                    if bits(spill) & !slot != 0 {
                        return fail(format!("%{} stores a stale slot", v.0), bits(spill) & !slot);
                    }
                    ctx |= bits(spill);
                    // (a summarized call reads only what its callee's summary says, and [`always`]'s)
                    let callee = if let (Some(m), Op::Call { target }) = (sums, op) { m.get(target) } else { None };
                    let (read, gone) = match op {
                        Op::CallIndirect { .. } if sums.is_some() => indirect(f, block, v),
                        _ => (callee.map_or(every, |x| (x.reads | always()) & every), 0),
                    };
                    if read & !ctx != 0 {
                        return fail(format!("%{} exposes a stale context", v.0), read & !ctx);
                    }
                    // (the callee leaves anything in the places of what it gives back)
                    let over = sums.map_or(0, |sums| over(op, sums));
                    // (what is reloaded after it must have been whole before it: the callee may not write it)
                    let stale = bits(reload) & (!ctx | over);
                    if stale != 0 {
                        return fail(format!("%{} reloads a stale context", v.0), stale);
                    }
                    if let Some(x) = callee {
                        if read & !known != 0 {
                            return fail(format!("%{} reads what no callee gave back", v.0), read & !known);
                        }
                        known &= x.returns | keeps(op, kept, sums);
                    }
                    // (what holds no value after it: anything does for one)
                    slot = bits(reload) | (slot & keeps(op, kept, sums)) | gone;
                    ctx = (ctx & !over) | gone;
                    known |= gone;
                }
                _ => {}
            }
        }
        let term = block.term.as_ref().expect("a verified function");
        if term.exposes_state() {
            let spill = bits(&s.exit[b]);
            if spill & !slot != 0 {
                return fail("its way out stores a stale slot".into(), spill & !slot);
            }
            // (and what it stores after a jump, its own slots' too, is all a caller reads of what the code there may leave)
            let after = bits(&s.after[b]);
            let stale = (after & !slot) | (after_jump(f, b, sums) & !after);
            if stale != 0 {
                return fail("after its jump a caller reads a stale context".into(), stale);
            }
            let read = every & sums.map_or(ALL, |m| leaves(f, b, m));
            if read & !(ctx | spill) != 0 {
                return fail("its way out exposes a stale context".into(), read & !(ctx | spill));
            }
            // (another piece of a split function may read any location that has a value)
            let piece = term.edges().iter().any(|e| matches!(e.to, Dest::Piece { .. }));
            if piece && every & known & !(ctx | spill) != 0 {
                return fail("its way to another piece exposes a stale context".into(), every & known & !(ctx | spill));
            }
            // (a trap, or a jump to code not known here, shows every location, whatever it holds; so does the way to
            // another piece, which has no summary: the whole function's says what is given back)
            let of = |e: u64| sums.and_then(|m| m.get(&e));
            let back = returned() | of(f.entry).map_or(0, |x| x.returns);
            let asked = match term {
                Term::Trap { .. } => 0,
                Term::Jump(_) | Term::Branch { .. } => term.edges().iter().fold(0, |acc, e| match e.to {
                    Dest::Tail(t) => acc | of(t).map_or(0, |x| x.reads | back),
                    _ => acc,
                }),
                _ => back,
            };
            let read = read & asked;
            if read & !known != 0 {
                return fail("its way out exposes what no callee gave back".into(), read & !known);
            }
        }
        for &to in &succs[b] {
            let spill = s.edges.get(&(b, to)).map_or(0, |l| bits(l));
            if spill & !slot != 0 {
                return fail(format!("the way to b{to} stores a stale slot"), spill & !slot);
            }
            let next = (at[to].0 & slot, at[to].1 & (ctx | spill), at[to].2 & known);
            if next != at[to] || !seen[to] {
                at[to] = next;
                work.push(to);
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests;
