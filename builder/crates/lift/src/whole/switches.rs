//! The mods' switches in the whole lift: which functions their code changes, and each one's other versions
//! ([`crate::switch`]).
//!
//! The read stage builds every switched mod's patches into the image, as with every switch on, and writes the switches'
//! table (`exefs_switch.txt`: game-files' `switches`): for every byte a switch writes, the game's own byte and each
//! switch's, in the list's order. Here:
//!
//! - a switch changes functions that hold its instructions or read its bytes in a jump table ([`plan`]);
//! - each other state of a function's switches is a view of the image (the bytes of the switches off as the game has
//!   them, or as an earlier switch on writes them), and the function is walked again over it with the plan's entries
//!   (`cfg`'s [`cfg::Discovery::walk_again`]). A walk that meets words of a further switch makes that switch one of the
//!   function's too, and its states are walked;
//! - a call in a version of a place that is no entry would stop the guest there: such places are entries
//!   ([`entries`] before discovery, [`Planned::missing`] after each walk). The build fixes mods whose versions
//!   still have unresolved transfers and constructs the image again, unless the profile's own state is a version
//!   that goes where no code is ([`build_core::NoCode`]): then it stops.
//!
//! The lift's key holds the switches' numbers and bytes ([`Switches::key_text`]). Names identify mods in diagnostics.

use crate::switch::{self, Version};
use std::collections::{BTreeMap, BTreeSet};

/// The most switches that change one function. Each doubles its versions, including a switch that writes a table.
/// The code-switch cap is also eight, but mods that write only data can share a function's table.
pub const PER_FUNCTION_MAX: usize = 8;

/// One byte the switches write: its offset from main's base, the game's own byte, and each switch's byte, in the
/// list's order (the last one on wins).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Place {
    /// Its offset from main's base.
    pub offset: u64,
    /// The game's own byte.
    pub game: u8,
    /// (switch, byte), in the list's order.
    pub writers: Vec<(u8, u8)>,
}

impl Place {
    /// The byte with only the switches `on` says on: the last of theirs, else the game's.
    fn byte(&self, on: impl Fn(u8) -> bool) -> u8 {
        self.writers.iter().rev().find(|(k, _)| on(*k)).map_or(self.game, |&(_, b)| b)
    }
}

/// The switches' table as the lift reads it.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Switches {
    /// The mod names by switch number, for reporting a switch that needs a build.
    pub mods: Vec<String>,
    /// The bytes they write, by offset.
    pub places: Vec<Place>,
}

impl Switches {
    /// The read stage's table (`switch <n> <mod>`, then `write <hex offset> <hex byte> <game, always or n>`,
    /// tab-separated; `#` comments), or why not. A byte built in for good (`always`) is the image's: no switch's.
    pub fn parse(text: &str) -> Result<Switches, String> {
        let mut s = Switches::default();
        let mut at: BTreeMap<u64, Place> = BTreeMap::new();
        for (n, line) in text.lines().enumerate() {
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let bad = || format!("exefs_switch.txt line {}: {line:?}", n + 1);
            let f: Vec<&str> = line.split('\t').collect();
            match f[..] {
                ["switch", k, name] => {
                    if k.parse::<usize>().ok() != Some(s.mods.len()) || s.mods.len() > 253 {
                        return Err(bad());
                    }
                    s.mods.push(name.to_owned());
                }
                ["write", off, byte, set] => {
                    let off = u64::from_str_radix(off, 16).map_err(|_| bad())?;
                    let byte = u8::from_str_radix(byte, 16).map_err(|_| bad())?;
                    let p = at.entry(off).or_insert_with(|| Place { offset: off, ..Place::default() });
                    match set {
                        "game" => p.game = byte,
                        "always" => {}
                        k => {
                            let k = k.parse::<u8>().ok().filter(|&k| usize::from(k) < s.mods.len()).ok_or_else(bad)?;
                            p.writers.push((k, byte));
                        }
                    }
                }
                _ => return Err(bad()),
            }
        }
        s.places = at.into_values().filter(|p| !p.writers.is_empty()).collect();
        Ok(s)
    }

    /// What of the table the lift's output is made of: the switches' numbers and bytes (no mod's name).
    pub fn key_text(&self) -> String {
        let mut t = format!("switches {}", self.mods.len());
        for p in &self.places {
            t.push_str(&format!(" {:x}:{:02x}", p.offset, p.game));
            for (k, b) in &p.writers {
                t.push_str(&format!(",{k}={b:02x}"));
            }
        }
        t
    }

    /// Whether there is nothing to switch.
    pub fn is_empty(&self) -> bool {
        self.places.is_empty()
    }
}

/// The places of `s` in main of `image`, by address, and the code words they are in with the switches writing each.
struct Layout<'s> {
    places: Vec<(u64, &'s Place)>,
    words: BTreeMap<u64, BTreeSet<u8>>,
}

impl<'s> Layout<'s> {
    fn new(image: &image::Image, s: &'s Switches) -> Layout<'s> {
        let base = image.module("main").map_or(image.base(), |m| m.base);
        let places: Vec<(u64, &Place)> = s.places.iter().map(|p| (base.wrapping_add(p.offset), p)).collect();
        let mut words: BTreeMap<u64, BTreeSet<u8>> = BTreeMap::new();
        for &(addr, p) in &places {
            let w = addr & !3;
            if image.in_code(w) {
                words.entry(w).or_default().extend(p.writers.iter().map(|&(k, _)| k));
            }
        }
        Layout { places, words }
    }

    /// Switches that write a function's instructions or the table entries one of its BRs reads.
    fn touching(&self, f: &cfg::plan::Function, reads: &BTreeMap<u64, Vec<std::ops::Range<u64>>>) -> BTreeSet<u8> {
        let mut out = BTreeSet::new();
        for r in &f.runs {
            for (_, ks) in self.words.range(r.clone()) {
                out.extend(ks.iter().copied());
            }
            for table in reads.range(r.clone()).flat_map(|(_, ranges)| ranges) {
                let first = self.places.partition_point(|(addr, _)| *addr < table.start);
                for (_, place) in self.places[first..].iter().take_while(|(addr, _)| *addr < table.end) {
                    out.extend(place.writers.iter().map(|&(k, _)| k));
                }
            }
        }
        out
    }

    /// `view` set to the state with the switches of `off` off and the others on.
    fn set(&self, view: &mut image::Image, off: &BTreeSet<u8>) {
        for &(addr, p) in &self.places {
            view.set_byte(addr, p.byte(|k| !off.contains(&k)));
        }
    }
}

/// `image` with every switch off: the game's own bytes wherever a switch writes. The lift's image has every switch on
/// (the read stage builds the mods' patches in), but a guest profile recorded without the mods counts the game's own
/// code: a switched function is also looked up in it by this view's hash (whole::profile_hashes).
pub fn game_view(image: &image::Image, s: &Switches) -> image::Image {
    let mut view = image.clone();
    let base = image.module("main").map_or(image.base(), |m| m.base);
    for p in &s.places {
        view.set_byte(base.wrapping_add(p.offset), p.game);
    }
    view
}

/// Code addresses taken by the unpatched image, and calls in changed words with all switches or one switch off.
pub fn entries(image: &image::Image, s: &Switches) -> Result<BTreeSet<u64>, cfg::entries::Error> {
    let l = Layout::new(image, s);
    let mut out = BTreeSet::new();
    // (the switches that write code: a switch of data alone changes no call)
    let switches: BTreeSet<u8> = l.words.values().flatten().copied().collect();
    if switches.is_empty() {
        return Ok(out);
    }
    let mut view = game_view(image, s);
    out.extend(cfg::entries::module_address_refs(&view, &cfg::entries::modules(&view)?));
    let states = std::iter::once(switches.clone()).chain(switches.iter().map(|&k| BTreeSet::from([k])));
    for off in states {
        l.set(&mut view, &off);
        for &w in l.words.keys() {
            if let Some(cfg::Kind::Bl(t)) = view.word(w).map(|x| cfg::Kind::of(x, w))
                && image.in_code(t)
            {
                out.insert(t);
            }
        }
    }
    Ok(out)
}

/// A function the switches change: its switches, in the order of its states' bits, and its other versions.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Switched {
    /// Its switches' numbers.
    pub switches: Vec<u8>,
    /// A version for each state but every switch on, by state.
    pub versions: Vec<Version>,
}

impl Switched {
    /// The states of its versions, in order.
    pub fn states(&self) -> Vec<u32> {
        self.versions.iter().map(|v| v.state).collect()
    }
}

/// What [`plan`] found.
#[derive(Clone, Debug, Default)]
pub struct Planned {
    /// The functions the switches change, by entry.
    pub functions: BTreeMap<u64, Switched>,
    /// Transfers with no destination in the plan, as (function, version state, target).
    pub missing: Vec<(u64, u32, u64)>,
}

impl Planned {
    /// After discovery can add no more entries, the implicated mods must take a build to switch: built in as the
    /// profile has them, their code is lifted as any mod's without a switch is. Each of a function's switches is
    /// fixed with it, so built in, the function is the version of the profile's state: one that goes where no code is,
    /// unlike the game's own (state 0), would keep that ([`build_core::NoCode`]; a call into code is an entry then).
    pub(super) fn fix_switches(&self, image: &image::Image, s: &Switches) -> build_core::Error {
        let name = |k: u8| s.mods[usize::from(k)].clone();
        let mut mods = BTreeSet::new();
        let mut no_code: Vec<build_core::NoCode> = Vec::new();
        for &(e, state, target) in &self.missing {
            let switches = &self.functions[&e].switches;
            mods.extend(switches.iter().map(|&k| name(k)));
            if image.in_code(target) || self.missing.contains(&(e, 0, target)) {
                continue;
            }
            let on = switches.iter().enumerate().map(|(i, &k)| (name(k), state & (1 << i) != 0)).collect();
            let t = build_core::NoCode { entry: e, target, mods: on };
            if !no_code.contains(&t) {
                no_code.push(t);
            }
        }
        let (entry, state, target) = self.missing[0];
        let detail = format!(
            "f_{entry:08x}, state {state}: {target:#x} is no function. Mods that need a build to switch: {}",
            mods.iter().cloned().collect::<Vec<_>>().join(", ")
        );
        build_core::Error::PatchSwitch { mods, no_code, detail }
    }
}

/// The functions of `plan` that the switches `s` change, and each one's versions (`eh_starts`: the discovery's unwind
/// starts, for the jump tables' search), or why not (more than [`PER_FUNCTION_MAX`] switches change one function).
pub fn plan(image: &image::Image, plan: &cfg::plan::Plan, eh_starts: &[u64], s: &Switches) -> Result<Planned, String> {
    let l = Layout::new(image, s);
    let mut out = Planned::default();
    if l.places.is_empty() {
        return Ok(out);
    }
    // (each function's switches, grown until its versions' walks meet no further one)
    let mut of: BTreeMap<u64, BTreeSet<u8>> = plan
        .functions
        .iter()
        .filter(|(e, _)| !plan.plt.contains_key(e))
        .map(|(&e, f)| (e, l.touching(f, &plan.table_reads)))
        .filter(|(_, ks)| !ks.is_empty())
        .collect();
    if of.is_empty() {
        return Ok(out);
    }
    let mut view = image.clone();
    let mut walked: BTreeMap<(u64, BTreeSet<u8>), cfg::Rewalked> = BTreeMap::new();
    loop {
        if let Some((e, ks)) = of.iter().find(|(_, ks)| ks.len() > PER_FUNCTION_MAX) {
            return Err(format!(
                "{} of the mods' switches change f_{e:08x}, past the {PER_FUNCTION_MAX} one function may have",
                ks.len()
            ));
        }
        // (each state not walked yet, as the switches off in it; every function to walk in it)
        let mut todo: BTreeMap<BTreeSet<u8>, Vec<u64>> = BTreeMap::new();
        for (&e, ks) in &of {
            let ks: Vec<u8> = ks.iter().copied().collect();
            for state in 0..switch::all_on(ks.len()) {
                let off: BTreeSet<u8> = (0..ks.len()).filter(|i| state & (1 << i) == 0).map(|i| ks[i]).collect();
                if !walked.contains_key(&(e, off.clone())) {
                    todo.entry(off).or_default().push(e);
                }
            }
        }
        if todo.is_empty() {
            break;
        }
        let mut grew = false;
        for (off, es) in todo {
            l.set(&mut view, &off);
            let mut d = cfg::Discovery::over(&view, plan, eh_starts.to_vec());
            for (e, w) in d.walk_again(&es) {
                let more = l.touching(&w.function, d.table_reads());
                let ks = of.get_mut(&e).expect("a function walked is a switched one");
                if !more.is_subset(ks) {
                    ks.extend(more);
                    grew = true;
                }
                walked.insert((e, off.clone()), w);
            }
        }
        if !grew {
            break;
        }
    }
    // (the versions: each state's walk, its words where they are not the image's)
    for (e, ks) in of {
        let switches: Vec<u8> = ks.iter().copied().collect();
        let own = &plan.functions[&e];
        for pc in own.pcs() {
            let target = match cfg::Kind::of(image.word(pc).unwrap_or(0), pc) {
                cfg::Kind::Bl(t) => plan.callee(t),
                cfg::Kind::B(t) | cfg::Kind::BCond(t) | cfg::Kind::Cbz(t) | cfg::Kind::Tbz(t) if !own.contains(t) => t,
                _ => continue,
            };
            if !plan.entries.contains(&target) {
                out.missing.push((e, switch::all_on(switches.len()), target));
            }
        }
        let mut versions = Vec::new();
        for state in 0..switch::all_on(switches.len()) {
            let off: BTreeSet<u8> =
                (0..switches.len()).filter(|i| state & (1 << i) == 0).map(|i| switches[i]).collect();
            let w = walked.remove(&(e, off.clone())).expect("every state walked");
            for &t in w.calls.iter().chain(&w.outside) {
                if !plan.entries.contains(&plan.callee(t)) {
                    out.missing.push((e, state, t));
                }
            }
            let words = l
                .words
                .keys()
                .copied()
                .filter(|&pc| w.function.contains(pc))
                .filter_map(|pc| {
                    let word = |on: &dyn Fn(u8) -> bool| -> Option<u32> {
                        let mut b = [0u8; 4];
                        for (i, x) in b.iter_mut().enumerate() {
                            let a = pc + i as u64;
                            *x = match l.places.binary_search_by_key(&a, |p| p.0) {
                                Ok(j) => l.places[j].1.byte(on),
                                Err(_) => image.read(a, 1)?[0],
                            };
                        }
                        Some(u32::from_le_bytes(b))
                    };
                    let there = image.word(pc)?;
                    let here = word(&|k| !off.contains(&k))?;
                    (here != there).then_some((pc, here))
                })
                .collect();
            versions.push(Version { entry: e, state, function: w.function, jump_tables: w.jump_tables, words });
        }
        out.functions.insert(e, Switched { switches, versions });
    }
    Ok(out)
}
