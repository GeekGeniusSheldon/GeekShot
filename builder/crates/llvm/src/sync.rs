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
//! (or code it runs) may read the location's value from the context ([`Summary::reads`], and [`always`]'s), or when
//! the caller may read it after the call (a [`Op::Get`], a later point that exposes the state, a way out): a value no
//! one reads is not stored. The callee's writes are as before: what the caller reads after it is reloaded.

use mir::{BlockId, Dest, Function, Loc, Op, Term, Value};
use std::collections::HashMap;

/// What a guest function may read of the state its caller hands it, on any way through it and the code it runs: the
/// locations it may read from the context before writing them ([`summarize`]).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Summary {
    /// The locations, as [`Loc::bit`]s.
    pub reads: u128,
}

/// The program's summaries, by function entry.
pub type Summaries = HashMap<u64, Summary>;

/// Every location's bit.
pub fn every() -> u128 {
    Loc::all().fold(0, |acc, l| acc | l.bit())
}

/// Spilled at a summarized call when dirty, whatever the callee reads: SP, the link register (a poll's `HOS_CHAIN`
/// record reads it), the thread and the float control and status registers.
pub fn always() -> u128 {
    [Loc::Sp, Loc::X(30), Loc::Tpidr, Loc::TpidrRo, Loc::Fpcr, Loc::Fpsr].iter().fold(0, |acc, l| acc | l.bit())
}

/// `f`'s summary, given its callees' (`sums`): what it may read from the context before writing it, on any way through
/// it. A direct call or tail call reads what its callee's summary says (every location without one); any other point
/// where the state leaves for code not known here (an indirect call or jump, an SVC, a host call with the context, a
/// setjmp, a trap, a jump to no instruction) reads everything. A return reads nothing: what the caller reads after it,
/// the caller's own sync takes care of.
pub fn summarize(f: &Function, sums: &Summaries) -> Summary {
    Shape::of(f).summary(sums)
}

/// A function's code as [`summarize`] reads it, small enough to keep for every function of a program while their
/// summaries are worked out together: each block's reads, writes and calls, backwards, and its ways out.
#[derive(Clone, Debug, Default)]
pub struct Shape {
    blocks: Vec<(Vec<Item>, Vec<Out>)>,
    starts: Vec<usize>,
}

/// A stretch of a block, backwards: reads and writes between two calls (what is read before it is `read`, or what is
/// read after it and not `written`), a direct call, or a point that reads everything.
#[derive(Clone, Copy, Debug)]
enum Item {
    Stretch { read: u128, written: u128 },
    Call(u64),
    All,
}

/// A way out of a block: to a block, a tail call, or one that reads everything.
#[derive(Clone, Copy, Debug)]
enum Out {
    Block(usize),
    Tail(u64),
    All,
}

impl Shape {
    /// `f`'s shape.
    pub fn of(f: &Function) -> Shape {
        let out = |e: &mir::Edge| match e.to {
            Dest::Block(b) => Out::Block(b.0 as usize),
            Dest::Tail(t) => Out::Tail(t),
            _ => Out::All,
        };
        let blocks = f
            .blocks()
            .map(|(_, b)| {
                let mut items = Vec::new();
                let (mut read, mut written, mut open) = (0u128, 0u128, false);
                for &v in b.insts.iter().rev() {
                    match f.inst(v).op {
                        Op::Get(l) => (read, written, open) = (read | l.bit(), written & !l.bit(), true),
                        Op::Set(l, _) => (read, written, open) = (read & !l.bit(), written | l.bit(), true),
                        ref op if op.exposes_state() => {
                            if open {
                                items.push(Item::Stretch { read, written });
                                (read, written, open) = (0, 0, false);
                            }
                            items.push(match *op {
                                Op::Call { target } => Item::Call(target),
                                _ => Item::All,
                            });
                        }
                        _ => {}
                    }
                }
                if open {
                    items.push(Item::Stretch { read, written });
                }
                let outs = match b.term.as_ref().expect("a verified function") {
                    Term::Return => Vec::new(),
                    Term::Jump(e) => vec![out(e)],
                    Term::Branch { then, otherwise, .. } => vec![out(then), out(otherwise)],
                    Term::Switch { .. } | Term::IndirectJump(_) | Term::Trap { .. } => vec![Out::All],
                };
                (items, outs)
            })
            .collect();
        let starts = std::iter::once(f.start).chain(f.entries.iter().copied()).map(|b| b.0 as usize).collect();
        Shape { blocks, starts }
    }

    /// The functions it calls directly or by a tail call.
    pub fn callees(&self) -> impl Iterator<Item = u64> + '_ {
        self.blocks.iter().flat_map(|(items, outs)| {
            let calls = items.iter().filter_map(|i| if let Item::Call(t) = i { Some(*t) } else { None });
            calls.chain(outs.iter().filter_map(|o| if let Out::Tail(t) = o { Some(*t) } else { None }))
        })
    }

    /// Its summary, given its callees' ([`summarize`]).
    pub fn summary(&self, sums: &Summaries) -> Summary {
        let all = every();
        let of = |t: u64| sums.get(&t).map_or(all, |s| s.reads);
        let mut read_in = vec![0u128; self.blocks.len()];
        let mut changed = true;
        while changed {
            changed = false;
            for (b, (items, outs)) in self.blocks.iter().enumerate().rev() {
                let mut r = outs.iter().fold(0, |acc, o| {
                    acc | match *o {
                        Out::Block(s) => read_in[s],
                        Out::Tail(t) => of(t),
                        Out::All => all,
                    }
                });
                for item in items {
                    r = match *item {
                        Item::Stretch { read, written } => read | (r & !written),
                        Item::Call(t) => r | of(t),
                        Item::All => all,
                    };
                }
                if r != read_in[b] {
                    read_in[b] = r;
                    changed = true;
                }
            }
        }
        Summary { reads: self.starts.iter().fold(0, |acc, &b| acc | read_in[b]) & all }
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
                    e = live.and_then(|lv| lv.read_by(op)).map_or(u128::MAX, |t| e | t | l);
                }
                _ => {}
            }
            if let Some(lv) = live {
                l = lv.step(&f.inst(v).op, l);
            }
        }
        e
    };
    let mut exposed = vec![u128::MAX; nb];
    let mut changed = true;
    while changed {
        changed = false;
        for b in (0..nb).rev() {
            // (a way out exposes everything; an end with no way on at all is one)
            let out = succs[b].iter().fold(u128::MAX, |acc, &s| acc & exposed[s]);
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
            ref op if op.exposes_state() => 0,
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
    let live = sums.map(|_| Live::new(f, sums, &succs, &exits));
    let joined = if at_joins { joins(f, &succs, &preds, live.as_ref()) } else { vec![0u128; nb] };

    // dirty, forwards
    // (one instruction's effect on the dirty set: after a call none is, the callee wrote the context)
    let dirty_step = |v: Value, d: u128| -> u128 {
        match f.inst(v).op {
            Op::Set(loc, _) => d | loc.bit(),
            ref op if op.exposes_state() => 0,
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

    // read, backwards
    let read_out = |b: usize, read_in: &[u128]| -> u128 {
        // (a way on that stores a dirty slot reads it)
        let mut r = succs[b].iter().fold(0, |acc, &s| acc | read_in[s] | (dirty_out[b] & joined[s]));
        if exits[b] {
            r |= dirty_out[b];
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
    let kept = if callee_saved { (19..=29).map(|n| Loc::X(n).bit()).fold(Loc::Sp.bit(), |acc, b| acc | b) } else { 0 };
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
                    let keeps = if op.keeps_callee_saved() { kept } else { 0 };
                    let spill =
                        dirty_at[b][i] & live.as_ref().and_then(|lv| lv.read_by(op)).map_or(u128::MAX, |t| t | l);
                    if let Some(a) = around.as_deref_mut() {
                        a.insert(v, (Loc::from_bits(spill), Loc::from_bits(r & !keeps)));
                    }
                    r = spill | (r & keeps);
                }
                _ => {}
            }
            if let Some(lv) = &live {
                l = lv.step(&f.inst(v).op, l);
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
    let exit = (0..nb).map(|b| Loc::from_bits(dirty_out[b])).collect();
    let s = Sync { entry: Loc::from_bits(entry), around, exit, edges };
    // (LONGSHOT_SYNC_CHECK=1: the check in a release build too, on every function the lift writes)
    static CHECK: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    if cfg!(debug_assertions) || *CHECK.get_or_init(|| std::env::var("LONGSHOT_SYNC_CHECK").is_ok_and(|v| v == "1")) {
        assert_eq!(check(f, &s, callee_saved, sums), Ok(()));
    }
    s
}

/// Which locations' values may still be read, before each block's end (backwards, may).
struct Live<'a> {
    sums: Option<&'a Summaries>,
    live_in: Vec<u128>,
    succs: &'a [Vec<usize>],
    exits: &'a [bool],
}

impl<'a> Live<'a> {
    fn new(f: &'a Function, sums: Option<&'a Summaries>, succs: &'a [Vec<usize>], exits: &'a [bool]) -> Live<'a> {
        let mut l = Live { sums, live_in: vec![0; f.block_count()], succs, exits };
        let mut changed = true;
        while changed {
            changed = false;
            for b in (0..f.block_count()).rev() {
                let mut x = l.out(b);
                for &v in f.block(BlockId(b as u32)).insts.iter().rev() {
                    x = l.step(&f.inst(v).op, x);
                }
                if x != l.live_in[b] {
                    l.live_in[b] = x;
                    changed = true;
                }
            }
        }
        l
    }

    /// What a summarized call reads: its callee's summary and [`always`] (None: not a summarized call).
    fn read_by(&self, op: &Op) -> Option<u128> {
        match op {
            Op::Call { target } => self.sums?.get(target).map(|s| s.reads | always()),
            _ => None,
        }
    }

    /// Live at block `b`'s end: everything at a way out.
    fn out(&self, b: usize) -> u128 {
        if self.exits[b] { u128::MAX } else { self.succs[b].iter().fold(0, |acc, &s| acc | self.live_in[s]) }
    }

    /// Live before `op`, given what is live after it.
    fn step(&self, op: &Op, l: u128) -> u128 {
        match *op {
            Op::Get(loc) => l | loc.bit(),
            Op::Set(loc, _) => l & !loc.bit(),
            ref op if op.exposes_state() => self.read_by(op).map_or(u128::MAX, |t| t | l),
            _ => l,
        }
    }
}

/// Checks `sync`'s answer against `f` on its own, way by way: at every instruction, whether each location's slot and
/// its place in the context hold the state's value there on every way to it. Each [`Op::Get`] and each spill must find
/// its slot holding it, each point that exposes the state all of the context, and each reload the context. It shares
/// nothing with the passes above but their result.
pub(crate) fn check(f: &Function, s: &Sync, callee_saved: bool, sums: Option<&Summaries>) -> Result<(), String> {
    const ALL: u128 = u128::MAX;
    let bits = |locs: &[Loc]| locs.iter().fold(0u128, |acc, l| acc | l.bit());
    let every = Loc::all().fold(0, |acc, l| acc | l.bit());
    let (nb, succs) = (f.block_count(), f.succs());
    let kept = if callee_saved { (19..=29).map(|n| Loc::X(n).bit()).fold(Loc::Sp.bit(), |acc, b| acc | b) } else { 0 };
    // (the slots and the context's places that hold the state, at each block's start: met over the ways in)
    let mut at: Vec<(u128, u128)> = vec![(ALL, ALL); nb];
    let entry = (bits(&s.entry), ALL);
    for b in f.entries.iter().copied().chain([f.start]) {
        at[b.0 as usize] = entry;
    }
    let mut seen = vec![false; nb];
    let mut work: Vec<usize> = f.entries.iter().copied().chain([f.start]).map(|b| b.0 as usize).collect();
    while let Some(b) = work.pop() {
        seen[b] = true;
        let (mut slot, mut ctx) = at[b];
        let fail = |what: String, miss: u128| Err(format!("{:x} b{b}: {what}: {:?}", f.entry, Loc::from_bits(miss)));
        let block = f.block(BlockId(b as u32));
        for &v in &block.insts {
            match f.inst(v).op {
                Op::Get(l) if slot & l.bit() == 0 => return fail(format!("%{} reads a stale slot", v.0), l.bit()),
                Op::Set(l, _) => {
                    slot |= l.bit();
                    ctx &= !l.bit();
                }
                ref op if op.exposes_state() => {
                    let (spill, reload) = s.around.get(&v).ok_or_else(|| format!("{:x}: {v:?} not synced", f.entry))?;
                    if bits(spill) & !slot != 0 {
                        return fail(format!("%{} stores a stale slot", v.0), bits(spill) & !slot);
                    }
                    ctx |= bits(spill);
                    // (a summarized call reads only what its callee's summary says, and [`always`]'s)
                    let read = match (sums, op) {
                        (Some(m), Op::Call { target }) => m.get(target).map_or(every, |x| (x.reads | always()) & every),
                        _ => every,
                    };
                    if read & !ctx != 0 {
                        return fail(format!("%{} exposes a stale context", v.0), read & !ctx);
                    }
                    // (what is reloaded after it must have been whole before it: the callee may not write it)
                    if bits(reload) & !ctx != 0 {
                        return fail(format!("%{} reloads a stale context", v.0), bits(reload) & !ctx);
                    }
                    slot = bits(reload) | if op.keeps_callee_saved() { slot & kept } else { 0 };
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
            if every & !(ctx | spill) != 0 {
                return fail("its way out exposes a stale context".into(), every & !(ctx | spill));
            }
        }
        for &to in &succs[b] {
            let spill = s.edges.get(&(b, to)).map_or(0, |l| bits(l));
            if spill & !slot != 0 {
                return fail(format!("the way to b{to} stores a stale slot"), spill & !slot);
            }
            let next = (at[to].0 & slot, at[to].1 & (ctx | spill));
            if next != at[to] || !seen[to] {
                at[to] = next;
                work.push(to);
            }
        }
    }
    Ok(())
}
