//! The discovery itself: every entry walked in address order, the jump tables it missed tried again once every function's are known, the
//! PLT stubs, and the setjmp owners, whose calls' return addresses become entries of their own.
//!
//! A function is an entry and every instruction reachable from it without crossing another entry. The walks depend on
//! each other in one way: a jump table found by the predecessors' search ([`Discovery::reaching_constants`]) sees the
//! tables found so far in its function's unwind range. So the order is fixed: entries in address order, each
//! function's instructions in its walk's order, then what a table found later changes ([`Discovery::settle`]).

use crate::classify::{Kind, adrp};
use image::Image;
use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};
use std::rc::Rc;

/// The symbols whose callers own a setjmp.
const SETJMP_NAMES: [&str; 3] = ["__setjmp", "setjmp", "_setjmp"];

/// What a discovery starts from: the entries, the host's functions, the unwind starts and the symbol names.
#[derive(Clone, Debug, Default)]
pub struct Inputs {
    /// Every entry, the hooks' addresses included.
    pub entries: BTreeSet<u64>,
    /// The host's functions at guest addresses (HLE and stubs), by C name: not walked.
    pub hooks: BTreeMap<u64, String>,
    /// The `.eh_frame_hdr` function starts, sorted (repeats kept): a jump table's targets stay inside one range.
    pub eh_starts: Vec<u64>,
    /// The defined function symbols' names, by address (the first in module and table order).
    pub names: HashMap<u64, String>,
}

/// One walked function: its instructions (as runs), its labels, and its BLs in walk order.
#[derive(Clone, Debug)]
pub(crate) struct Walked {
    pub(crate) function: crate::plan::Function,
    /// (pc, target) of each BL, in the order the walk met them.
    pub(crate) calls: Vec<(u64, u64)>,
    outside: Vec<u64>,
}

/// A function walked again over another state of the image ([`Discovery::walk_again`]).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Rewalked {
    /// Its instructions and labels.
    pub function: crate::plan::Function,
    /// The jump tables of its BRs: a BR's address and the targets it may go to.
    pub jump_tables: BTreeMap<u64, Vec<u64>>,
    /// Its BLs' targets, in the order the walk met them.
    pub calls: Vec<u64>,
    /// Direct branches leaving both the body and the known entries.
    pub outside: Vec<u64>,
}

/// Counters of what the search found and missed (what `longshot-builder dev discover` prints; nothing depends on them).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Stats {
    /// Counts by name (jt_bounded, jt_no_table ...).
    pub counts: BTreeMap<&'static str, u64>,
}

impl Stats {
    pub(crate) fn bump(&mut self, name: &'static str) {
        *self.counts.entry(name).or_default() += 1;
    }
}

/// A function extent's predecessors: for each address, the instructions that may go to it.
pub(crate) type Preds = HashMap<u64, Vec<u64>>;

/// A discovery in progress, then done.
pub struct Discovery<'a> {
    pub(crate) image: &'a Image,
    pub(crate) entries: HashSet<u64>,
    pub(crate) entry_order: BTreeSet<u64>,
    hooks: BTreeMap<u64, String>,
    pub(crate) eh_starts: Vec<u64>,
    names: HashMap<u64, String>,
    funcs: BTreeMap<u64, Walked>,
    pub(crate) jt: HashMap<u64, Vec<u64>>,
    pub(crate) table_reads: BTreeMap<u64, Vec<std::ops::Range<u64>>>,
    /// The BRs whose table a walk found (the tables in `jt` may also be a plan's: [`Discovery::over`]).
    jt_found: HashSet<u64>,
    /// The BRs whose table was not found: (pc, register), in the order first missed, with their places.
    pub(crate) jt_missing: Vec<(u64, u32)>,
    pub(crate) jt_missing_at: HashMap<u64, usize>,
    pub(crate) preds: HashMap<u64, Rc<Preds>>,
    /// The BRs whose table was read up to a bound, with their registers.
    pub(crate) bounded: BTreeMap<u64, u32>,
    /// The targets of the BRs whose bound another table's edges raised ([`Discovery::settle`]).
    pub(crate) grown: HashMap<u64, Vec<u64>>,
    /// The branches from one function's code into another's, once a table asks for them.
    pub(crate) far: Option<Rc<Vec<(u64, u64)>>>,
    plt: BTreeMap<u64, crate::plan::Plt>,
    setjmp_owners: BTreeMap<u64, Vec<u64>>,
    /// The counters.
    pub stats: Stats,
}

impl<'a> Discovery<'a> {
    /// A discovery of `image` from `inputs`, not run yet.
    pub fn new(image: &'a Image, inputs: Inputs) -> Discovery<'a> {
        let eh_starts =
            if inputs.eh_starts.is_empty() { inputs.entries.iter().copied().collect() } else { inputs.eh_starts };
        Discovery {
            image,
            entries: inputs.entries.iter().copied().collect(),
            entry_order: inputs.entries,
            hooks: inputs.hooks,
            eh_starts,
            names: inputs.names,
            funcs: BTreeMap::new(),
            jt: HashMap::new(),
            table_reads: BTreeMap::new(),
            jt_found: HashSet::new(),
            jt_missing: Vec::new(),
            jt_missing_at: HashMap::new(),
            preds: HashMap::new(),
            bounded: BTreeMap::new(),
            grown: HashMap::new(),
            far: None,
            plt: BTreeMap::new(),
            setjmp_owners: BTreeMap::new(),
            stats: Stats::default(),
        }
    }

    /// The mods' code modules in the image.
    fn mods(&self) -> impl Iterator<Item = &'a image::Module> + use<'a> {
        self.image.modules().iter().filter(|m| crate::entries::is_mod_module(&m.name))
    }

    /// The discovery: every entry walked, the missed tables tried again, the PLT stubs and the setjmp owners.
    pub fn run(&mut self) {
        if self.mods().next().is_some() {
            // (every stub a function of its own, one that is only branched into too, not a part of each function that
            // branches there: it reads its slot, and takes the host setjmp of what it finds there, in one way)
            let code = self.image.code().iter().flat_map(|r| r.clone().step_by(4));
            let stubs: Vec<u64> = code.filter(|&pc| self.plt_target(pc).is_some()).collect();
            self.entries.extend(&stubs);
            self.entry_order.extend(stubs);
        }
        let order: Vec<u64> = self.entry_order.iter().copied().filter(|e| !self.hooks.contains_key(e)).collect();
        for e in order {
            let w = self.walk(e);
            self.funcs.insert(e, w);
        }
        let mut funcs = std::mem::take(&mut self.funcs);
        let second = self.settle(&mut funcs);
        self.funcs = funcs;
        self.stats.counts.insert("jt_second_pass", second);
        self.stats.counts.insert("jt_no_table", self.jt_missing.len() as u64);
        let stubs: Vec<(u64, crate::plan::Plt)> =
            self.funcs.keys().filter_map(|&e| Some((e, self.plt_target(e)?))).collect();
        self.plt.extend(stubs);
        self.find_setjmp_owners();
    }

    /// What the tables found in the walks change for the others, and the functions of `walked` that hold a changed one
    /// walked again, round by round until none changes. A table found through another switch's edges needs those first:
    /// the misses, a new walk's too, are tried again with every function's tables known (the predecessors made again, and
    /// not kept current here). And a bound holds for the ways in known when its table was read: the bounded ones are read
    /// again with all of them, their own cases' among them. How many that had been missed are found.
    fn settle(&mut self, walked: &mut BTreeMap<u64, Walked>) -> u64 {
        let mut retried = HashSet::new();
        loop {
            self.preds.clear();
            let mut changed = Vec::new();
            let missing = std::mem::take(&mut self.jt_missing);
            self.jt_missing_at.clear();
            for (pc, reg) in missing {
                let Some(targets) = self.jump_table(pc, reg) else { continue };
                // (a later walk may have found it since: the one that missed it has none of its cases. Once each, so
                // that there is a last round)
                if retried.insert(pc) {
                    self.jt_found.insert(pc);
                    self.jt.insert(pc, targets);
                    changed.push(pc);
                }
            }
            // (the counters are of the first reading)
            let stats = self.stats.clone();
            for (pc, reg) in self.bounded.clone() {
                let Some(targets) = self.jump_table(pc, reg) else { continue };
                // (a table that grew keeps what it had, so that there is a last round)
                if targets.iter().any(|t| !self.jt.get(&pc).is_some_and(|had| had.contains(t))) {
                    self.grown.insert(pc, targets.clone());
                    self.jt.insert(pc, targets);
                    changed.push(pc);
                }
            }
            self.stats = stats;
            if changed.is_empty() {
                return retried.len() as u64;
            }
            let holds = |w: &Walked| changed.iter().any(|&pc| w.function.contains(pc));
            let redo: Vec<u64> = walked.iter().filter(|(_, w)| holds(w)).map(|(e, _)| *e).collect();
            for e in redo {
                walked.insert(e, self.walk(e));
            }
        }
    }

    /// The function at `entry`: its walk.
    pub(crate) fn walk(&mut self, entry: u64) -> Walked {
        let mut body: HashSet<u64> = HashSet::new();
        let mut order: Vec<u64> = Vec::new();
        let mut labels = BTreeSet::new();
        let mut calls = Vec::new();
        let mut outside = Vec::new();
        let mut todo = vec![entry];
        while let Some(mut pc) = todo.pop() {
            while !body.contains(&pc) {
                if (pc != entry && self.entries.contains(&pc)) || !self.image.in_code(pc) {
                    break;
                }
                let w = self.image.word(pc).unwrap_or(0);
                let kind = Kind::of(w, pc);
                body.insert(pc);
                order.push(pc);
                match kind {
                    Kind::B(t) => {
                        self.visit(entry, t, &mut labels, &mut todo, &mut outside);
                        break;
                    }
                    Kind::BCond(t) | Kind::Cbz(t) | Kind::Tbz(t) => {
                        self.visit(entry, t, &mut labels, &mut todo, &mut outside)
                    }
                    Kind::Br(reg) => {
                        if let Some(targets) = self.jump_table(pc, u32::from(reg)) {
                            self.add_jt_edges(pc, &targets);
                            for &t in &targets {
                                self.visit(entry, t, &mut labels, &mut todo, &mut outside);
                            }
                            self.jt.insert(pc, targets);
                            self.jt_found.insert(pc);
                        }
                        break;
                    }
                    Kind::Ret | Kind::Trap => break,
                    Kind::Bl(t) => calls.push((pc, t)),
                    _ => {}
                }
                pc += 4;
            }
        }
        Walked { function: crate::plan::Function::from_pcs(order, labels), calls, outside }
    }

    /// A branch of the function at `entry` to `t`: a label to walk from, unless `t` is another entry or no code.
    fn visit(&self, entry: u64, t: u64, labels: &mut BTreeSet<u64>, todo: &mut Vec<u64>, outside: &mut Vec<u64>) {
        if t != entry && self.entries.contains(&t) {
            return;
        }
        if self.image.in_code(t) {
            labels.insert(t);
            todo.push(t);
        } else {
            outside.push(t);
        }
    }

    /// Keep a predecessor map current when a jump table of its extent is found.
    fn add_jt_edges(&mut self, br_pc: u64, targets: &[u64]) {
        let (lo, _) = self.function_extent(br_pc);
        if let Some(preds) = self.preds.get_mut(&lo) {
            let preds = Rc::make_mut(preds);
            for &t in targets {
                preds.entry(t).or_default().push(br_pc);
            }
        }
    }

    /// The unwind range `pc` is in: [the start at or below it, the next start). Below the
    /// first start it begins at 0; past the last it has no end.
    pub(crate) fn function_extent(&self, pc: u64) -> (u64, u64) {
        let i = self.eh_starts.partition_point(|&s| s <= pc);
        let lo = if i > 0 { self.eh_starts[i - 1] } else { 0 };
        let hi = self.eh_starts.get(i).copied().unwrap_or(u64::MAX);
        (lo, hi)
    }

    /// A PLT stub at `e` (adrp x16 / ldr x17, [x16, #off] / add x16, x16, #off / br x17): its target, read from the
    /// relocated GOT, when that target is an entry. One whose two offsets differ is none: it leaves X16 at another
    /// address than its slot's, where the lift of a stub puts the slot's.
    fn plt_target(&self, e: u64) -> Option<crate::plan::Plt> {
        let w = |k: u64| self.image.word(e + 4 * k);
        let (w0, w1, w2, w3) = (w(0)?, w(1)?, w(2)?, w(3)?);
        if w0 & 0x9f00_001f != 0x9000_0010
            || w1 & 0xffc0_03ff != 0xf940_0211
            || w2 & 0xffc0_03ff != 0x9100_0210
            || w3 != 0xd61f_0220
        {
            return None;
        }
        let (offset, added) = (u64::from((w1 >> 10) & 0xfff) * 8, u64::from((w2 >> 10) & 0xfff));
        if added != offset {
            return None;
        }
        let slot = adrp(w0, e)?.wrapping_add(offset);
        let target = self.image.u64(slot)?;
        self.entries.contains(&target).then_some(crate::plan::Plt { target, slot })
    }

    /// `t`, past up to four PLT stubs.
    fn callee(&self, mut t: u64) -> u64 {
        for _ in 0..4 {
            match self.plt.get(&t) {
                Some(stub) => t = stub.target,
                None => break,
            }
        }
        t
    }

    /// The functions that call `__setjmp`, with their calls' return addresses; each return address an entry, walked.
    fn find_setjmp_owners(&mut self) {
        let mut owners: Vec<(u64, Vec<u64>)> = Vec::new();
        for (&e, w) in &self.funcs {
            let rets: Vec<u64> = w
                .calls
                .iter()
                .filter(|(_, t)| self.names.get(&self.callee(*t)).is_some_and(|n| SETJMP_NAMES.contains(&n.as_str())))
                .map(|(pc, _)| pc + 4)
                .collect();
            if !rets.is_empty() {
                owners.push((e, rets));
            }
        }
        for (_, rets) in &owners {
            for &r in rets {
                if !self.funcs.contains_key(&r) {
                    self.entries.insert(r);
                    self.entry_order.insert(r);
                    let w = self.walk(r);
                    self.funcs.insert(r, w);
                }
            }
        }
        self.stats.counts.insert("setjmp_owners", owners.len() as u64);
        self.setjmp_owners = owners.into_iter().collect();
    }

    /// A discovery that only walks functions again over `image` (the same layout as the image `plan` was found in,
    /// with some code changed: another state of the mods' switches), knowing `plan`'s entries, host functions and jump
    /// tables, and the unwind starts `eh_starts` ([`Inputs::eh_starts`]).
    pub fn over(image: &'a Image, plan: &crate::plan::Plan, eh_starts: Vec<u64>) -> Discovery<'a> {
        let inputs =
            Inputs { entries: plan.entries.clone(), hooks: plan.hooks.clone(), eh_starts, ..Inputs::default() };
        let mut d = Discovery::new(image, inputs);
        d.jt = plan.jump_tables.iter().map(|(k, v)| (*k, v.clone())).collect();
        d
    }

    /// The functions at `entries` walked again ([`Discovery::over`]), each with the jump tables found at its BRs and
    /// its calls' targets; the tables missed tried once more as [`Discovery::run`] does. A BR whose table is not found
    /// has none (an indirect jump), whatever the plan had there.
    pub fn walk_again(&mut self, entries: &[u64]) -> BTreeMap<u64, Rewalked> {
        self.jt_found.clear();
        self.jt_missing.clear();
        self.jt_missing_at.clear();
        self.bounded.clear();
        self.grown.clear();
        let mut walked: BTreeMap<u64, Walked> = entries.iter().map(|&e| (e, self.walk(e))).collect();
        self.settle(&mut walked);
        let missed: HashSet<u64> = self.jt_missing.iter().map(|&(pc, _)| pc).collect();
        walked
            .into_iter()
            .map(|(e, w)| {
                let jump_tables = w
                    .function
                    .pcs()
                    .filter(|pc| self.jt_found.contains(pc) && !missed.contains(pc))
                    .filter_map(|pc| Some((pc, self.jt.get(&pc)?.clone())))
                    .collect();
                let calls = w.calls.iter().map(|&(_, t)| t).collect();
                (e, Rewalked { function: w.function, jump_tables, calls, outside: w.outside })
            })
            .collect()
    }

    /// The table bytes this discovery read at each BR, including tables newly reached by a version's walk.
    pub fn table_reads(&self) -> &BTreeMap<u64, Vec<std::ops::Range<u64>>> {
        &self.table_reads
    }

    /// What the discovery found, as a plan (its image and code ranges from `image_path`, the image's).
    pub fn plan(&self, image_path: &std::path::Path) -> crate::plan::Plan {
        crate::plan::Plan {
            image: image_path.to_path_buf(),
            base: self.image.base(),
            code: self.image.code().to_vec(),
            entries: self.entry_order.clone(),
            hooks: self.hooks.clone(),
            functions: self.funcs.iter().map(|(e, w)| (*e, w.function.clone())).collect(),
            jump_tables: self.jt.iter().map(|(k, v)| (*k, v.clone())).collect(),
            table_reads: self.table_reads.clone(),
            plt: self.plt.clone(),
            live_slots: self.mods().next().is_some(),
            mod_setjmp: self.setjmp_owners.keys().any(|e| self.mods().any(|m| (m.base..m.base + m.size).contains(e))),
            setjmp_owners: self.setjmp_owners.clone(),
            ..crate::plan::Plan::default()
        }
    }
}
