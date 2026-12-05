//! A mod's BL hook may call other functions and use B to get back to the instruction after its caller's BL. The lift
//! would follow that B into the caller's epilogue and then run the epilogue again after the C call. Write RET where
//! that call is the only way into the patched routine. The image is the files the build takes (a mod off that is no
//! switch is left out), and the proof must hold whenever a file owning the RET is used: another file may be switched
//! off, or refused by the read stage even if it belongs to the same mod. Each file that supplies the branch owns a
//! RET where the proof holds for it, so two mods with the same hook, each behind its own switch, both return.

use crate::le::{i32_at, le32, u64_at};
use crate::nso::{DT_FINI, DT_INIT, Nso, RelocKind};
use crate::patches::PatchFile;
use a64::{Flow, Insn};
use build_core::Result;
use std::collections::{BTreeMap, BTreeSet, HashMap, HashSet};
use std::ops::Range;

const RET: u32 = 0xd65f_03c0;
const WALK_LIMIT: usize = 4096;

/// One file's bytes of an instruction. A switch takes them together.
#[derive(Default)]
struct Edit {
    file: usize,
    mask: u32,
    bits: u32,
}

impl Edit {
    fn apply(&self, word: u32) -> u32 {
        (word & !self.mask) | self.bits
    }
}

struct Code<'a> {
    main: &'a Nso,
    range: Range<u64>,
    edits: BTreeMap<u64, Vec<Edit>>,
    all: HashMap<u64, u32>,
}

impl<'a> Code<'a> {
    fn new(main: &'a Nso, files: &[PatchFile]) -> Self {
        let end = main.segments[1].offset.min(main.image.len() as u64) & !3;
        let range = main.segments[0].offset..end;
        let mut edits = BTreeMap::<u64, Vec<Edit>>::new();
        for (i, file) in files.iter().enumerate().filter(|(_, f)| f.takes()) {
            for &(off, byte) in file.writes.iter().take_while(|w| w.0 < end) {
                if off < range.start {
                    continue;
                }
                let at = edits.entry(off & !3).or_default();
                if at.last().is_none_or(|e| e.file != i) {
                    at.push(Edit { file: i, ..Edit::default() });
                }
                let e = at.last_mut().unwrap();
                let shift = 8 * (off % 4);
                e.mask |= 0xff << shift;
                e.bits |= u32::from(byte) << shift;
            }
        }
        let all = edits
            .iter()
            .map(|(&pc, es)| (pc, es.iter().fold(le32(&main.image, pc as usize), |w, e| e.apply(w))))
            .collect();
        Self { main, range, edits, all }
    }

    fn word(&self, pc: u64) -> u32 {
        self.all.get(&pc).copied().unwrap_or_else(|| le32(&self.main.image, pc as usize))
    }

    fn owner(&self, pc: u64) -> Option<usize> {
        self.edits.get(&pc)?.last().map(|e| e.file)
    }

    /// The files that can own a return at `pc`: its last writer, and each earlier file that writes the branch by itself
    /// with only whole words written after it, so its RET is never mixed with a later file's bytes.
    fn writers(&self, pc: u64) -> Vec<usize> {
        let Some(es) = self.edits.get(&pc) else { return Vec::new() };
        let (game, word) = (le32(&self.main.image, pc as usize), self.word(pc));
        let from = es.iter().rposition(|e| e.mask != u32::MAX).unwrap_or(0);
        let mut out: Vec<usize> = es[from..].iter().filter(|e| e.apply(game) == word).map(|e| e.file).collect();
        if let Some(last) = es.last().filter(|e| !out.contains(&e.file)) {
            out.push(last.file);
        }
        out
    }

    /// Only words that can differ while the return's file is present. Treat every other file as independently
    /// optional. This also covers a word assembled from parts of several files with only some of those files on.
    fn alternatives(&self, owner: usize) -> Option<Alternatives> {
        let mut out = Alternatives::new();
        for (&pc, es) in &self.edits {
            if es.len() == 1 && es[0].file == owner {
                continue;
            }
            let mut words = vec![le32(&self.main.image, pc as usize)];
            for e in es {
                let start = if e.file == owner {
                    0
                } else {
                    let n = words.len();
                    words.extend_from_within(..);
                    n
                };
                for w in &mut words[start..] {
                    *w = e.apply(*w);
                }
                words.sort_unstable();
                words.dedup();
                // Bound a word assembled by many overlapping files. Leave the branch when the proof gets this large.
                if words.len() > 256 {
                    return None;
                }
            }
            if words.len() > 1 {
                out.insert(pc, words);
            }
        }
        Some(out)
    }
}

type Alternatives = HashMap<u64, Vec<u32>>;

fn flow(word: u32) -> Flow {
    // An instruction the decoder doesn't know could fall through on the console.
    a64::decode(word).map_or(Flow::Next, |i| i.flow())
}

fn falls_through(f: Flow) -> bool {
    !matches!(f, Flow::Jump { .. } | Flow::JumpReg | Flow::Return | Flow::Trap)
}

struct Hook {
    call: u64,
    target: u64,
    body: HashSet<u64>,
    exits: BTreeMap<u64, Flow>,
}

impl Hook {
    fn walk(code: &Code, call: u64, target: u64) -> Option<Self> {
        let back = call + 4;
        let mut hook = Self { call, target, body: HashSet::new(), exits: BTreeMap::new() };
        let mut todo = vec![target];
        while let Some(pc) = todo.pop() {
            if pc == back || !hook.body.insert(pc) {
                continue;
            }
            if !code.range.contains(&pc) || hook.body.len() > WALK_LIMIT {
                return None;
            }
            let f = flow(code.word(pc));
            if let Flow::Jump { offset } | Flow::CondJump { offset } = f {
                let to = pc.wrapping_add_signed(offset);
                if to == back {
                    hook.exits.insert(pc, f);
                } else {
                    todo.push(to);
                }
            }
            if f == Flow::JumpReg {
                hook.exits.insert(pc, f);
            }
            if falls_through(f) {
                todo.push(pc + 4);
            }
        }
        // (an indirect jump alone is an ordinary trampoline, as code-module mods hook the game: it jumps on to the
        // module, which returns to the caller itself, or tail calls the function the BL called. It is a way back only
        // when the patches hold a branch to the instruction after the call that only the register can reach)
        let branch_back = |pc: u64| match flow(code.word(pc)) {
            Flow::Jump { offset } | Flow::CondJump { offset } => pc.wrapping_add_signed(offset) == back,
            _ => false,
        };
        let way_back = hook.exits.values().any(|&f| f != Flow::JumpReg) || code.edits.keys().any(|&pc| branch_back(pc));
        (!hook.exits.is_empty() && way_back).then_some(hook)
    }

    fn entered(&self, refs: &Refs) -> bool {
        !self.body.is_disjoint(&refs.addresses)
            || refs.branches.iter().any(|&(src, dst, call)| {
                self.body.contains(&dst)
                    && if call { (src, dst) != (self.call, self.target) } else { !self.body.contains(&src) }
            })
    }

    fn falls_in(&self, view: &View<'_>) -> bool {
        self.body.iter().any(|&pc| {
            pc >= view.code.range.start + 4
                && !self.body.contains(&(pc - 4))
                && view.words(pc - 4).any(|w| falls_through(flow(w)))
        })
    }
}

/// References into the candidate routines only. Most of main never needs to be kept or scanned a second time.
#[derive(Default)]
struct Refs {
    addresses: HashSet<u64>,
    branches: Vec<(u64, u64, bool)>,
}

struct View<'a> {
    code: &'a Code<'a>,
    alternatives: &'a Alternatives,
}

impl View<'_> {
    fn words(&self, pc: u64) -> impl Iterator<Item = u32> + '_ {
        let variants = self.alternatives.get(&pc);
        variants.into_iter().flatten().copied().chain(variants.is_none().then(|| self.code.word(pc)))
    }

    /// The lift pairs ADRP with ADD on its register in the next four instructions. Include pairs where the two
    /// instructions come from different files and meet only with some files off.
    fn page_offsets(&self, pc: u64, rd: a64::Reg) -> impl Iterator<Item = u64> + '_ {
        (pc + 4..(pc + 20).min(self.code.range.end)).step_by(4).flat_map(|at| self.words(at)).filter_map(move |w| {
            match a64::decode(w)? {
                Insn::AddSubImm { sf: true, sub: false, setflags: false, rn, imm12, shift12, .. } if rn == rd => {
                    Some(u64::from(imm12) << if shift12 { 12 } else { 0 })
                }
                _ => None,
            }
        })
    }

    fn refs(&self, pcs: impl Iterator<Item = u64>, body: &HashSet<u64>) -> Refs {
        let mut refs = Refs::default();
        for pc in pcs {
            for w in self.words(pc) {
                let Some(i) = a64::decode(w) else { continue };
                if let Insn::Adr { page, rd, .. } = i {
                    let t = i.adr_target(pc).unwrap();
                    if page {
                        let addresses = self.page_offsets(pc, rd).map(|off| t.wrapping_add(off));
                        refs.addresses.extend(addresses.filter(|p| body.contains(p)));
                    } else if body.contains(&t) {
                        refs.addresses.insert(t);
                    }
                } else {
                    let f = i.flow();
                    if let Flow::Jump { offset } | Flow::CondJump { offset } | Flow::Call { offset } = f {
                        let dst = pc.wrapping_add_signed(offset);
                        if body.contains(&dst) {
                            refs.branches.push((pc, dst, matches!(f, Flow::Call { .. })));
                        }
                    }
                }
            }
        }
        refs
    }
}

/// Main's known entries before relocation, in module offsets. A patch of the tables identifying unwind starts or
/// initializers could change them after collection, so with such a write the entries alone cannot prove a return.
fn module_entries(main: &Nso, files: &[PatchFile], body: &HashSet<u64>) -> Result<(HashSet<u64>, bool)> {
    let mut starts: HashSet<_> = main.eh_funcs.iter().copied().filter(|pc| body.contains(pc)).collect();
    let mut enter = |pc| {
        if body.contains(&pc) {
            starts.insert(pc);
        }
    };
    enter(main.segments[0].offset);
    for tag in [DT_INIT, DT_FINI] {
        enter(main.dyn_value(tag));
    }
    let mut definitions = HashMap::new();
    for s in main.symbols.iter().filter(|s| s.defined) {
        if s.is_function() {
            enter(s.value);
        }
        if !s.name.is_empty() {
            definitions.entry(s.name.as_str()).or_insert(s.value);
        }
    }
    for r in &main.relocs {
        match r.kind {
            RelocKind::Relative => enter(r.addend as u64),
            RelocKind::Abs64 | RelocKind::GlobDat | RelocKind::JumpSlot => {
                if let Some(value) = main.symbol_of(r).and_then(|s| definitions.get(s.name.as_str())) {
                    enter(value.wrapping_add_signed(r.addend));
                }
            }
            RelocKind::Other(_) => {}
        }
    }
    let mut tables = vec![4..8, main.mod0..main.mod0 + 28];
    let eh = |at| main.mod0.checked_add_signed(i32_at(&main.image, main.mod0 + at)?);
    if let (Some(start), Some(end)) = (eh(16), eh(20)) {
        tables.push(start..end);
    }
    let slots = main.init_array_offsets()?;
    if let (Some(&first), Some(&last)) = (slots.first(), slots.last()) {
        tables.push(first..last + 8);
    }
    for slot in slots {
        if let Some(pc) = u64_at(&main.image, slot) {
            enter(pc);
            // An absolute initializer's load address is not known here. Modules load on page boundaries.
            if pc >= main.image.len() as u64 {
                for &p in body.iter().filter(|&&p| p % 4096 == pc % 4096) {
                    enter(p);
                }
            }
        }
    }
    let changed = files
        .iter()
        .filter(|f| f.takes())
        .flat_map(|f| &f.writes)
        .any(|&(off, b)| tables.iter().any(|r| r.contains(&off)) && main.image[off as usize] != b);
    Ok((starts, changed))
}

/// The RET file present and every other file optional. A missing part of a same-mod hook may trap in an empty cave.
/// Any other change to the routine, or any new way in, needs the original B. The B itself must be the same in
/// every state where the RET will be written.
fn state_reason(
    h: &Hook,
    exit: u64,
    file: usize,
    files: &[PatchFile],
    view: &View<'_>,
    refs: &Refs,
) -> Option<&'static str> {
    let code = view.code;
    // (the RET file's mod writes the call and the routine; whether another file there can change them is the
    // alternatives' check below)
    let same_mod = |pc| {
        let es = code.edits.get(&pc);
        es.is_some_and(|es| es.iter().any(|e| files[e.file].mod_name == files[file].mod_name))
    };
    if !same_mod(h.call) || h.body.iter().any(|&pc| !same_mod(pc)) {
        return Some("the call or its routine depends on another patch mod");
    }
    if h.entered(refs) || h.falls_in(view) {
        return Some("another patch file can hide a second entry into its routine");
    }
    if h.body.iter().any(|&pc| view.words(pc).any(|w| w != code.word(pc) && (pc == exit || flow(w) != Flow::Trap))) {
        return Some("another patch file can change the instructions on its way back");
    }
    None
}

/// Write each safe return into the files that write its branch ([`Code::writers`]), after the switches are planned
/// and before the image, switch table and lift take those bytes.
pub(crate) fn make_returns(main: &Nso, files: &mut [PatchFile], log: &mut dyn FnMut(String)) -> Result<()> {
    let code = Code::new(main, files);
    let hooks: Vec<_> = code
        .edits
        .keys()
        .filter_map(|&call| {
            let Flow::Call { offset } = flow(code.word(call)) else { return None };
            let target = call.wrapping_add_signed(offset);
            code.owner(target)?;
            Hook::walk(&code, call, target)
        })
        .collect();
    if hooks.is_empty() {
        return Ok(());
    }
    let body = hooks.iter().flat_map(|h| h.body.iter().copied()).collect();
    let all = Alternatives::new();
    let full = View { code: &code, alternatives: &all };
    let mut refs = full.refs(code.range.clone().step_by(4), &body);
    let (entries, tables_changed) = module_entries(main, files, &body)?;
    refs.addresses.extend(entries);
    // A relocation in the code can change either the hook itself or an instruction scanned for ways into it.
    let relocated_code =
        main.relocs.iter().any(|r| r.offset < code.range.end && r.offset.saturating_add(8) > code.range.start);
    let mut by_file = BTreeMap::<usize, Vec<_>>::new();
    for h in &hooks {
        let why = if h.body.iter().any(|&pc| code.owner(pc).is_none()) {
            Some("its routine runs the game's code")
        } else if h.entered(&refs) || h.falls_in(&full) || h.body.contains(&h.call) {
            Some("its routine is entered from elsewhere too")
        } else if h.exits.values().any(|&f| f == Flow::JumpReg) {
            Some("its routine has an indirect jump")
        } else if tables_changed {
            Some("a patch changes the tables that identify function entries")
        } else if relocated_code {
            Some("the dynamic linker changes code after the patches are applied")
        } else {
            None
        };
        for (&at, &f) in &h.exits {
            let owners = match f {
                Flow::Jump { .. } if code.edits.contains_key(&at) => code.writers(at),
                _ => vec![code.owner(at).unwrap_or_else(|| code.owner(h.call).unwrap())],
            };
            for owner in owners {
                by_file.entry(owner).or_default().push((h, at, f, why));
            }
        }
    }
    for (owner, exits) in by_file {
        let variants = code.alternatives(owner);
        let other = View { code: &code, alternatives: variants.as_ref().unwrap_or(&all) };
        let changed: BTreeSet<_> = other
            .alternatives
            .keys()
            .flat_map(|&pc| (pc.saturating_sub(16).max(code.range.start)..=pc).step_by(4))
            .collect();
        let extra = other.refs(changed.into_iter(), &body);
        for (h, at, f, why) in exits {
            let reason = match f {
                Flow::CondJump { .. } => Some("the way back is conditional"),
                Flow::JumpReg => Some("its routine has an indirect jump"),
                _ if variants.is_none() => why.or(Some("too many overlapping writes to check every switch state")),
                _ => why.or_else(|| state_reason(h, at, owner, files, &other, &extra)),
            };
            let file = &mut files[owner];
            let call = h.call;
            let line = if let Some(reason) = reason {
                let branch = if f == Flow::JumpReg {
                    format!("the hook called at main+{call:X} reaches main+{at:X}")
                } else {
                    format!("the branch at main+{at:X} goes back to the call at main+{call:X}")
                };
                format!("{branch} and {reason}: left as it is, it may not run as on the console")
            } else {
                let start = file.writes.partition_point(|&(o, _)| o < at);
                let end = file.writes.partition_point(|&(o, _)| o < at + 4);
                file.writes.splice(start..end, (at..at + 4).zip(RET.to_le_bytes()));
                format!("the branch at main+{at:X} back to the call at main+{call:X} made a return")
            };
            log(format!("exefs: {}/exefs/{}: {line}", file.mod_name, file.file));
            if !file.note.is_empty() {
                file.note.push_str("; ");
            }
            file.note.push_str(&line);
        }
    }
    Ok(())
}
