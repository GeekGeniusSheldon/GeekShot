//! The game's particle effects by name: the mod API's `gfx.particles.replace` and `gfx.particles.hide`. What was read
//! of the game: docs/dev/reference/particles.md.
//!
//! **Where the game names an effect**: most of the game's particle effects are played through its effect links (xlink's
//! ELink database), an asset call each naming the effect by its asset's name. Each time one plays, the links' event
//! reads that name's text from the database's name table, and then: an empty name or `@Blank` (the links' own "no
//! effect") plays nothing; with any other, the effect the links' table gives the asset plays. The site `particles.name`
//! is an inline table rule (`particle_name`) right after the read: [`site_name`] answers the text the game goes on
//! with, the game's own, a replacement's, or an empty text ([`HIDDEN`]) for a hidden effect. The name alone only decides
//! whether anything plays: the effect made is the pair the links' table gives the asset, so a replaced one's pair is
//! answered at the site `particles.id` ([`site_id`], the module `ids`). Every name is read at every play, so a change
//! holds from the next play of an effect; a looping one already playing goes on until it ends.
//!
//! **The table**: the mods' rules, published whole by the main thread ([`publish`]) when they change, read on whatever
//! thread plays the effect. The replacements' texts (and the empty one) are kept in guest memory for the session
//! ([`intern`]), so the address the game reads is always one that lives.
//!
//! **The cost**: with no rule, the site's one load of the table pointer and a branch. With rules, at each effect played:
//! the table's reader count and the call, the name's first byte against the bytes the rules begin with (most names end
//! there), then the name read in whole words (no kernel copy), one hash and look-up of the exact names, and the
//! patterns in turn, each a compare of a few bytes for a name it does not take.
//!
//! **How many play at once** (`content.particleLimit`, the module `limit`): the game's settings file raised by a patch,
//! and the effect links' own list with it, once at the game's start. The memory of the effects that end never runs past
//! the game's list of it, with or without a mod (the module `ended`).

use std::collections::HashMap;
use std::sync::Mutex;
use std::sync::atomic::{AtomicU32, Ordering};

use game_sites::{MainCell, MainThread};

use crate::actors::publish_rule;
use crate::lock;
use crate::mem;

mod ended;
mod ids;
mod limit;
pub(crate) use ended::on_ended;
pub use ids::{RETRY_TICKS, site_id, tick, unplayed};
pub use limit::{LIMIT_MOST, LIMIT_OWN, LIMIT_SITES, limit_available, limit_patches};
pub(crate) use limit::{on_links, on_list, on_list_full, on_list_start};

/// The longest name, in bytes (a pattern's too), without its NUL.
pub const NAME_MAX: usize = 63;
/// The distinct replacement names kept for the session, beside [`HIDDEN`]'s (nothing frees one).
pub const NAMES_MAX: usize = 512;
/// The pool's slots: [`HIDDEN`]'s, the first, and the names'.
const SLOTS: usize = NAMES_MAX + 1;
/// The rules a table holds, every mod's together.
pub const RULES_MAX: usize = 1024;
/// The `*` a pattern may hold.
pub const STARS_MAX: usize = 8;
/// The text a hidden effect is given: empty, which the links take as no effect at all (the same path as their own
/// `@Blank`, without its compare).
pub const HIDDEN: &str = "";

const TABLE: &str = "particles.name";
/// Each kept name's room: its text and the NUL, 16-byte aligned.
const SLOT: u64 = 64;
const _: () = assert!(SLOTS as u64 * SLOT == site_table::table::PARTICLE_POOL_BYTES, "the pool particles.id tests");

/// The links' own "no effect": never a rule's, as an empty name is not (a pattern that takes it would play an effect
/// where the game plays none; given as a replacement it would hide one).
const BLANK: &[u8] = b"@Blank";

/// Whether the game plays nothing for `name` as it does for `@Blank`: it compares those bytes alone, whatever follows.
#[must_use]
pub fn is_blank(name: &[u8]) -> bool {
    name.starts_with(BLANK)
}

/// The sites of a rule: the name read, and the effect played for a replacement's.
pub const SITES: &[&str] = &[TABLE, "particles.id"];

/// Whether this build places both sites: `gfx.particles`. With one alone a rule would be taken and not kept.
#[must_use]
pub fn available() -> bool {
    SITES.iter().all(|s| game_sites::placed(s))
}

/// Whether `s` is a name the game could give an effect: 1 to [`NAME_MAX`] bytes of printable ASCII, no `*`, and not one
/// it plays nothing for ([`is_blank`]).
#[must_use]
pub fn name_ok(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= NAME_MAX
        && s.bytes().all(|b| (0x21..=0x7e).contains(&b) && b != b'*')
        && !is_blank(s.as_bytes())
}

/// Whether `s` names effects to match: a name, or one with `*`s (each any run of bytes, none too), at most
/// [`STARS_MAX`] of them and not only `*`s.
#[must_use]
pub fn pattern_ok(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= NAME_MAX
        && s.bytes().all(|b| (0x21..=0x7e).contains(&b))
        && s.bytes().filter(|&b| b == b'*').count() <= STARS_MAX
        && s.bytes().any(|b| b != b'*')
}

// ---- the names kept ----

/// The replacement names kept for the session, each [`SLOT`] bytes of guest memory: its text and a NUL, as the game reads
/// an asset's name. [`HIDDEN`]'s is the first from the start, so a hide never finds the pool full.
struct Pool {
    base: u64,
    names: Vec<String>,
}

static POOL: Mutex<Pool> = Mutex::new(Pool { base: 0, names: Vec::new() });

/// Why a name is not kept.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum NameError {
    /// Not a name ([`name_ok`]).
    Invalid,
    /// [`NAMES_MAX`] others are kept already.
    Full,
    /// The system region has no room.
    NoMemory,
}

/// The address of `name`'s text kept in guest memory for the session, NUL-ended: the same name again is the same
/// address. Nothing frees one, so a table retired late never names freed memory.
pub fn intern(_main: &MainThread, name: &str) -> Result<u64, NameError> {
    if !name_ok(name) && name != HIDDEN {
        return Err(NameError::Invalid);
    }
    let mut p = lock(&POOL);
    if let Some(i) = p.names.iter().position(|n| n == name) {
        let at = p.base + i as u64 * SLOT;
        if holds(at, name) {
            return Ok(at);
        }
        // (the memory under the pool is not what it wrote: a stand-in host's, reset between tests. Never in a game)
        p.base = 0;
        p.names.clear();
    }
    if p.base == 0 {
        let base = host_sys::mem::sys_alloc(SLOTS as u64 * SLOT, 16).ok_or(NameError::NoMemory)?;
        if !mem::write_bytes(base, 0, &[0u8; SLOT as usize]) {
            return Err(NameError::NoMemory);
        }
        p.base = base;
        p.names.push(HIDDEN.to_owned());
        ids::pool_at(base);
        if name == HIDDEN {
            return Ok(base);
        }
    }
    if p.names.len() >= SLOTS {
        return Err(NameError::Full);
    }
    let at = p.base + p.names.len() as u64 * SLOT;
    let mut text = [0u8; SLOT as usize];
    text[..name.len()].copy_from_slice(name.as_bytes());
    if !mem::write_bytes(at, 0, &text) {
        return Err(NameError::NoMemory);
    }
    ids::kept(p.names.len(), name);
    p.names.push(name.to_owned());
    Ok(at)
}

/// Whether the text at `at` is `name`, NUL-ended.
fn holds(at: u64, name: &str) -> bool {
    let mut b = [0u8; SLOT as usize];
    mem::read_bytes(at, 0, &mut b) && &b[..name.len()] == name.as_bytes() && b[name.len()] == 0
}

// ---- the table ----

/// One rule as the main thread publishes it: the effects it takes (a name, or a pattern with `*`), and the address of the
/// text they are given (an [`intern`]ed name, [`HIDDEN`]'s to hide them).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct NameRule {
    /// The effects it takes.
    pub from: String,
    /// The text they are given, in guest memory.
    pub to: u64,
}

/// What the site gave while rules stood, since the start.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct Counts {
    /// Effects given another effect's name.
    pub replaced: u32,
    /// Effects hidden.
    pub hidden: u32,
}

/// The counts, on a cache line of their own: the job threads that play effects add to them only when a rule takes a
/// name (an effect played that no rule takes adds nothing), and no other hot value shares their line.
#[repr(align(128))]
struct SiteCounts {
    replaced: AtomicU32,
    hidden: AtomicU32,
}

static COUNTS: SiteCounts = SiteCounts { replaced: AtomicU32::new(0), hidden: AtomicU32::new(0) };

/// A name's hash, for the exact names (the map compares the names themselves too): 8 bytes at a time, multiply and
/// rotate (FxHash's step), then a full mix. Not keyed: the names are the game's and the mods'.
#[derive(Default)]
struct NameHasher(u64);

/// FxHash's multiplier.
const FX: u64 = 0x517c_c1b7_2722_0a95;

impl core::hash::Hasher for NameHasher {
    fn write(&mut self, bytes: &[u8]) {
        let mut h = self.0;
        let (words, rest) = bytes.as_chunks::<8>();
        for w in words {
            h = (h.rotate_left(5) ^ u64::from_le_bytes(*w)).wrapping_mul(FX);
        }
        if !rest.is_empty() {
            let mut w = [0u8; 8];
            w[..rest.len()].copy_from_slice(rest);
            h = (h.rotate_left(5) ^ u64::from_le_bytes(w) ^ (rest.len() as u64) << 56).wrapping_mul(FX);
        }
        self.0 = h;
    }

    fn write_usize(&mut self, n: usize) {
        self.0 = (self.0.rotate_left(5) ^ n as u64).wrapping_mul(FX);
    }

    fn finish(&self) -> u64 {
        // (murmur3's finalizer)
        let mut h = self.0;
        h ^= h >> 33;
        h = h.wrapping_mul(0xff51_afd7_ed55_8ccd);
        h ^= h >> 33;
        h = h.wrapping_mul(0xc4ce_b9fe_1a85_ec53);
        h ^ (h >> 33)
    }
}

type NameHash = core::hash::BuildHasherDefault<NameHasher>;

/// A pattern taken apart once: its text before the first `*` and after the last, the pieces between (each found in
/// order, the leftmost each time, which is all a `*` between pieces needs), and the fewest bytes it matches. Linear in
/// the name, where the usual matcher with backtracking is not.
struct Pattern {
    prefix: Box<[u8]>,
    suffix: Box<[u8]>,
    middle: Vec<Box<[u8]>>,
    min: usize,
}

impl Pattern {
    fn new(pattern: &[u8]) -> Self {
        let parts: Vec<&[u8]> = pattern.split(|&b| b == b'*').collect();
        let (prefix, suffix) = (parts[0], parts[parts.len() - 1]);
        let middle: Vec<Box<[u8]>> =
            parts[1..parts.len().saturating_sub(1)].iter().filter(|p| !p.is_empty()).map(|p| (*p).into()).collect();
        let min = prefix.len() + suffix.len() + middle.iter().map(|m| m.len()).sum::<usize>();
        Self { prefix: prefix.into(), suffix: suffix.into(), middle, min }
    }

    fn matches(&self, name: &[u8]) -> bool {
        if name.len() < self.min || !name.starts_with(&self.prefix) || !name.ends_with(&self.suffix) {
            return false;
        }
        let mut rest = &name[self.prefix.len()..name.len() - self.suffix.len()];
        for m in &self.middle {
            match rest.windows(m.len()).position(|w| w == &**m) {
                Some(i) => rest = &rest[i + m.len()..],
                None => return false,
            }
        }
        true
    }
}

/// Whether `pattern` (its `*` any run of bytes, none too) matches all of `name`. A pattern with no `*` is the name.
#[must_use]
pub fn matches(pattern: &[u8], name: &[u8]) -> bool {
    if pattern.contains(&b'*') { Pattern::new(pattern).matches(name) } else { pattern == name }
}

/// The table "particles.name" publishes, built whole by the main thread and never changed after: the rules in rank order,
/// 0 the one that wins. It remembers no answers: a mod's few patterns are matched in less time than a memo's slot is
/// brought into the cache (docs/dev/reference/particles.md has the times).
pub struct NameTable {
    /// Each byte a name a rule could take begins with, one bit each (a pattern that begins with `*`: all of them).
    first: [u64; 4],
    /// The exact names, each its best rank and text.
    exact: HashMap<Box<[u8]>, (usize, u64), NameHash>,
    /// The patterns in rank order, each with its rank and text.
    patterns: Vec<(Pattern, usize, u64)>,
    hidden: u64,
    counts: &'static SiteCounts,
}

impl NameTable {
    /// The table of `rules`, first the one that wins; `hidden` is [`HIDDEN`]'s address, for the counts.
    #[must_use]
    pub fn new(rules: &[NameRule], hidden: u64) -> Self {
        let mut first = [0u64; 4];
        let mut set = |b: u8| first[usize::from(b >> 6)] |= 1 << (b & 63);
        let mut exact = HashMap::with_hasher(NameHash::default());
        let mut patterns = Vec::new();
        for (rank, r) in rules.iter().enumerate().take(RULES_MAX) {
            let from = r.from.as_bytes();
            let Some(&b0) = from.first() else { continue };
            if from.contains(&b'*') {
                let p = Pattern::new(from);
                match p.prefix.first() {
                    Some(&b) => set(b),
                    None => (0..=255u8).for_each(&mut set),
                }
                patterns.push((p, rank, r.to));
            } else {
                set(b0);
                exact.entry(from.into()).or_insert((rank, r.to));
            }
        }
        Self { first, exact, patterns, hidden, counts: &COUNTS }
    }

    /// Whether a rule could take a name beginning with `b`.
    fn may_take(&self, b: u8) -> bool {
        self.first[usize::from(b >> 6)] & (1 << (b & 63)) != 0
    }

    /// The text address a played effect of this name is given: the best-ranked rule that takes it, if any. The exact
    /// name's rank, then the patterns in rank order until one beats it.
    #[must_use]
    pub fn lookup(&self, name: &[u8]) -> Option<u64> {
        if !name.first().is_some_and(|&b| self.may_take(b)) {
            return None;
        }
        let mut best = self.exact.get(name).copied();
        for (p, rank, to) in &self.patterns {
            if best.is_some_and(|(r, _)| r < *rank) {
                break;
            }
            if p.matches(name) {
                best = Some((*rank, *to));
                break;
            }
        }
        best.map(|(_, to)| to)
    }
}

/// The room [`read_name`] fills: a name's [`NAME_MAX`] bytes (its NUL is not copied).
const NAME_LEN_MAX: usize = NAME_MAX;

/// The NUL-ended text at `name` copied into `out`, its length: `None` when it is empty, longer than [`NAME_MAX`], or
/// not all in the guest window. Read in aligned 8-byte words, which never cross a page, up to the word holding the NUL:
/// the bytes the game's own name tests read next, on pages they touch, so a plain read (no kernel copy:
/// `mem::copy_bytes` is `ReadProcessMemory` on Windows, a call into the kernel for every effect played) is safe. The
/// links' name table is a resource the game keeps, not memory it gives back while its names are read.
fn read_name(name: u64, out: &mut [u8; NAME_LEN_MAX]) -> Option<usize> {
    let skip = (name & 7) as usize;
    let mut word = name - skip as u64;
    let mut have = 0usize;
    // (the first word's bytes before the name are read and dropped)
    let mut from = skip;
    loop {
        // (mem::read_bytes: the window and the null page checked, then a plain read, byte by byte and volatile, as
        //  the game's threads may write the memory meanwhile)
        let mut w = [0u8; 8];
        if !mem::read_bytes(word, 0, &mut w) {
            return None;
        }
        for &c in &w[from..] {
            if c == 0 {
                return (have > 0).then_some(have);
            }
            if have == NAME_MAX {
                return None;
            }
            out[have] = c;
            have += 1;
        }
        from = 0;
        word += 8;
    }
}

/// The site particles.name (`hos_particle_name`, the inline C's call, on whatever thread plays the effect): `name` the
/// asset's name the links' event just read. The text the game goes on with: a rule's (a replacement's, or [`HIDDEN`]'s
/// empty text for a hidden effect), else the game's own. The first byte alone rules out most names (no rule begins
/// with it); otherwise the name is read once, at most [`NAME_MAX`] bytes and its NUL, and one longer, unreadable or
/// empty is the game's, and so is one the game plays nothing for ([`is_blank`]).
#[must_use]
pub fn site_name(table: &NameTable, name: u64) -> u64 {
    // (the first byte, as the game reads it next)
    let mut b0 = [0u8; 1];
    if !mem::read_bytes(name, 0, &mut b0) || !table.may_take(b0[0]) {
        return name;
    }
    let mut b = [0u8; NAME_LEN_MAX];
    let Some(n) = read_name(name, &mut b) else { return name };
    let Some(to) = table.lookup(&b[..n]) else { return name };
    if is_blank(&b[..n]) {
        return name;
    }
    let k = table.counts;
    if to == table.hidden {
        k.hidden.fetch_add(1, Ordering::Relaxed);
    } else {
        k.replaced.fetch_add(1, Ordering::Relaxed);
    }
    to
}

/// What the site gave while rules stood, since the start. Any thread.
#[must_use]
pub fn counts() -> Counts {
    Counts { replaced: COUNTS.replaced.load(Ordering::Relaxed), hidden: COUNTS.hidden.load(Ordering::Relaxed) }
}

/// The rules published last, to publish nothing when a frame's are the same, and [`HIDDEN`]'s address once kept.
struct Published {
    last: Vec<NameRule>,
    up: bool,
    hidden: u64,
}

static PUBLISHED: MainCell<Published> = MainCell::new(Published { last: Vec::new(), up: false, hidden: 0 });

/// The mods' rules from now (the main thread, once a frame after the mods' update, when they changed): first the one
/// that wins, each `to` an address [`intern`] gave. None: the table taken back (the site one load again). Nothing
/// published when they are the ones published already. How many are up.
pub fn publish(main: &MainThread, rules: &[NameRule]) -> usize {
    if !available() {
        return 0;
    }
    let rules = &rules[..rules.len().min(RULES_MAX)];
    let mut p = PUBLISHED.borrow(main);
    if rules == p.last.as_slice() && (!rules.is_empty()) == p.up {
        return rules.len();
    }
    if rules.is_empty() {
        if p.up && !publish_rule::<NameTable>(TABLE, None) {
            return 0;
        }
        p.up = false;
        p.last.clear();
        log_counts(0);
        return 0;
    }
    // (kept once; asked again only on a stand-in host whose memory was reset under the pool)
    if p.hidden == 0 || !holds(p.hidden, HIDDEN) {
        let Ok(hidden) = intern(main, HIDDEN) else { return 0 };
        p.hidden = hidden;
    }
    if !publish_rule(TABLE, Some(Box::new(NameTable::new(rules, p.hidden)))) {
        return 0;
    }
    p.last = rules.to_vec();
    p.up = true;
    log_counts(rules.len());
    rules.len()
}

/// No name kept and no rule up, for a fake game's new world (the feature `fake`), whose memory holds no pool yet: what a
/// game's start has.
#[cfg(feature = "fake")]
pub fn fake_reset(main: &MainThread) {
    publish_rule::<NameTable>(TABLE, None);
    *PUBLISHED.borrow(main) = Published { last: Vec::new(), up: false, hidden: 0 };
    let mut p = lock(&POOL);
    p.base = 0;
    p.names.clear();
}

/// The log's line as the rules change: how many are up, and what the site gave so far.
fn log_counts(up: usize) {
    let c = counts();
    host_sys::log::info(&format!(
        "particles: {up} rules up (effects given so far while rules stood: replaced {}, hidden {})",
        c.replaced, c.hidden
    ));
}

#[cfg(test)]
mod tests;
