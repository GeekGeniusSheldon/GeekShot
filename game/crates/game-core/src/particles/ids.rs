//! A replaced effect's pair: what makes `replace` change the effect that plays. The links make an asset's effect from
//! the pair their own table gives the asset (the effect resource's number, and the emitter set's in it), not from its
//! name: a name only decides whether anything plays (an empty one or `@Blank`: nothing). So the site `particles.id`
//! (an inline `particle_id` rule, just before the make) hands [`site_id`] the pair and the name `particles.name`
//! answered, and only for a name in the pool of replacement names (the rule tests that inline: the game's own names
//! never call). [`site_id`] answers the replacement's pair, else the game's.
//!
//! **Finding a name's pair** as the game's own resolver does (its effect events' slot 24): the particle system's
//! registered effect resources, the lowest number first, each one's emitter sets' names, the first that is the name
//! exactly. On the thread that plays the effect, at a point where the game's own resolver call in the same function
//! reads the same. No lock was found that keeps a resource's load or unload out there (the particle system's own is
//! taken after, for the make), so one unloaded in that moment could be read as it goes: the names and their texts, which
//! an unload frees, are copied without faulting (`mem::copy_bytes`: a plain read of a page the game gave back would bring
//! it back on Windows), and a set found counts only while its resource's registration still stands. At worst, for that
//! one play, another effect is made, or none, as with a pair of the game's own whose number is given away before the make.
//!
//! **A registration's serial**: the system numbers each resource it registers, one higher every time, and keeps the
//! number in the resource's entry. It sets the entry's flag last, and clears it first as it unregisters one. So a number,
//! its serial and the flag are one registration, whose names never change.
//!
//! **Kept per replacement name**: the pair found with its registration's serial, checked at every play before it is used:
//! its resource still registered at that number, under that serial. A number is the resource table's slot, which an
//! area's unload gives to the next resource loaded: a pair kept without the check could make another resource's set. The
//! check reads the system's own arrays alone, which it keeps for the session: nothing an unload frees.
//! A pair the game lacks (its resource not loaded here) is looked for again once another resource was registered, or
//! after [`RETRY_TICKS`] frames (the serial goes up a little before the flag is set: a look in between finds nothing), and
//! each play it misses meanwhile is counted ([`unplayed`]): the game's own effect plays then.
//!
//! The layout read is build e0f3ccfa's, the only build `game/sites/sites.toml` places `particles.id` in.

use std::sync::atomic::{AtomicU32, AtomicU64, Ordering, fence};

use super::{NAME_MAX, SLOT, SLOTS};
use crate::mem;

/// The particle system's count of effect resource numbers (`u32`).
const SYS_COUNT: u64 = 1408;
/// The particle system's resource entries (a pointer to [`ENTRY_SIZE`]-byte entries).
const SYS_ENTRIES: u64 = 1648;
/// The particle system's map from a resource number to its entry's index (a pointer to `i32`s).
const SYS_MAP: u64 = 1672;
/// The serial the next resource registered is given (`u32`).
const SYS_SERIAL: u64 = 1808;
/// An entry's size.
const ENTRY_SIZE: u64 = 424;
/// An entry's emitter sets the make takes (`u32`): a set at or past it makes nothing.
const ENTRY_SETS: u64 = 24;
/// The serial the entry's resource was registered under (`u32`).
const ENTRY_SERIAL: u64 = 44;
/// An entry's flags (`u8`): bit 0 while the resource is registered.
const ENTRY_FLAGS: u64 = 48;
/// An entry's names (a pointer to `{ text pointer, length }`, 16 bytes each, one per emitter set).
const ENTRY_NAMES: u64 = 80;
/// An entry's count of names (`u32`).
const ENTRY_NAME_COUNT: u64 = 88;

/// The most resource numbers and names a resource looked through: past either, the memory is taken as no table.
const COUNT_MOST: u32 = 4096;
/// Names read at a time while looking through a resource.
const CHUNK: usize = 64;
/// Frames between two looks for a pair the game lacked, while no resource is registered.
pub const RETRY_TICKS: u32 = 30;

/// No pair kept (no pair is all ones: a resource's number is below [`COUNT_MOST`]).
const NONE: u64 = u64::MAX;

/// One replacement name's: its text (as the pool holds it), the pair found, when one was last looked for in vain, and
/// the plays missed. On 128 bytes of its own (the threads playing effects write `pair`, `tried` and `missed`).
#[repr(align(128))]
struct Kept {
    /// The text's length; 0 until it is kept (and for the empty text, which no pair has).
    len: AtomicU32,
    /// The text, 8 bytes to a word, little-endian.
    text: [AtomicU64; (SLOT / 8) as usize],
    /// The pair found and its registration's serial, `resource | set << 16 | serial << 32`, or [`NONE`].
    pair: AtomicU64,
    /// The last look that found none, `(its tick + 1) | the system's serial before it << 32` (0: none yet).
    tried: AtomicU64,
    /// Plays that could not take the replacement.
    missed: AtomicU32,
}

impl Kept {
    /// The text, into `out`; its length.
    fn text(&self, out: &mut [u8; SLOT as usize]) -> usize {
        let len = self.len.load(Ordering::Acquire) as usize;
        for (i, w) in self.text.iter().enumerate() {
            out[i * 8..i * 8 + 8].copy_from_slice(&w.load(Ordering::Relaxed).to_le_bytes());
        }
        len.min(NAME_MAX)
    }
}

static KEPT: [Kept; SLOTS] = [const {
    Kept {
        len: AtomicU32::new(0),
        text: [const { AtomicU64::new(0) }; (SLOT / 8) as usize],
        pair: AtomicU64::new(NONE),
        tried: AtomicU64::new(0),
        missed: AtomicU32::new(0),
    }
}; SLOTS];
/// The pool's address in guest memory, 0 until the first name.
static BASE: AtomicU64 = AtomicU64::new(0);
/// The frame's count ([`tick`]).
static TICK: AtomicU32 = AtomicU32::new(0);

/// The pool is (again) at `base`: everything kept of the names before is forgotten (a stand-in host's reset).
pub(super) fn pool_at(base: u64) {
    for k in &KEPT {
        k.len.store(0, Ordering::Relaxed);
        k.pair.store(NONE, Ordering::Relaxed);
        k.tried.store(0, Ordering::Relaxed);
        k.missed.store(0, Ordering::Relaxed);
    }
    BASE.store(base, Ordering::Release);
    if let Some(v) = game_sites::ValueId::by_name(site_table::table::PARTICLE_POOL_VALUE) {
        game_sites::rules::set_value(v, base);
    }
}

/// Name `i` of the pool is `name` (the main thread, before any table can give its address).
pub(super) fn kept(i: usize, name: &str) {
    let Some(k) = KEPT.get(i) else { return };
    let mut b = [0u8; SLOT as usize];
    b[..name.len()].copy_from_slice(name.as_bytes());
    for (w, c) in k.text.iter().zip(b.as_chunks::<8>().0) {
        w.store(u64::from_le_bytes(*c), Ordering::Relaxed);
    }
    k.pair.store(NONE, Ordering::Relaxed);
    k.tried.store(0, Ordering::Relaxed);
    k.len.store(name.len() as u32, Ordering::Release);
}

/// A frame went by (the main thread, once a frame while rules stand): pairs looked for in vain may be looked for again.
pub fn tick() {
    TICK.fetch_add(1, Ordering::Relaxed);
}

/// The plays, since the start, that could not take the replacement named at `to` (an address [`super::intern`] gave):
/// its effect was not loaded where it was played.
#[must_use]
pub fn unplayed(to: u64) -> u32 {
    slot(to).map_or(0, |i| KEPT[i].missed.load(Ordering::Relaxed))
}

/// The pool's index of the name at `name`, if it is one.
fn slot(name: u64) -> Option<usize> {
    let base = BASE.load(Ordering::Acquire);
    let off = name.checked_sub(base).filter(|_| base != 0)?;
    (off % SLOT == 0).then_some((off / SLOT) as usize).filter(|&i| i < SLOTS)
}

/// The site particles.id (`hos_particle_id`, the inline C's call, on the thread that plays the effect, only for a name
/// in the pool): `name` the text particles.name answered, `system` the particle system, `(resource, set)` the pair the
/// links gave the asset. The pair to make, `resource | set << 16`: the replacement's when the game has it, else the
/// game's own.
#[must_use]
pub fn site_id(name: u64, system: u64, resource: u32, set: u32) -> u32 {
    let own = (resource & 0xffff) | (set & 0xffff) << 16;
    let Some(i) = slot(name) else { return own };
    let k = &KEPT[i];
    if k.len.load(Ordering::Relaxed) == 0 {
        return own;
    }
    let kept = k.pair.load(Ordering::Relaxed);
    if kept != NONE && stands(system, kept) {
        return kept as u32;
    }
    // (read before the look: a resource registered during it, which it may have passed, ends the miss it keeps)
    let serial = mem::read::<u32>(system, SYS_SERIAL).unwrap_or(0);
    let now = TICK.load(Ordering::Relaxed);
    let tried = k.tried.load(Ordering::Relaxed);
    if tried != 0 && (tried >> 32) as u32 == serial && now.wrapping_sub((tried as u32).wrapping_sub(1)) < RETRY_TICKS {
        k.missed.fetch_add(1, Ordering::Relaxed);
        return own;
    }
    let mut text = [0u8; SLOT as usize];
    let len = k.text(&mut text);
    if let Some(found) = find(system, &text[..len]) {
        k.pair.store(found, Ordering::Relaxed);
        k.tried.store(0, Ordering::Relaxed);
        return found as u32;
    }
    // (the pair kept before is left: it stands no more, and one another thread just found is not lost)
    k.tried.store(u64::from(now.wrapping_add(1).max(1)) | u64::from(serial) << 32, Ordering::Relaxed);
    k.missed.fetch_add(1, Ordering::Relaxed);
    own
}

/// Resource number `n`'s entry while it is registered, and the serial it was registered under. Plain reads: the
/// system's own arrays.
fn entry(system: u64, n: u32) -> Option<(u64, u32)> {
    if n >= mem::read::<u32>(system, SYS_COUNT)?.min(COUNT_MOST) {
        return None;
    }
    let (entries, map) = (mem::read::<u64>(system, SYS_ENTRIES)?, mem::read::<u64>(system, SYS_MAP)?);
    if entries == 0 || map == 0 {
        return None;
    }
    let index = u64::try_from(mem::read::<i32>(map, 4 * u64::from(n))?).ok()?;
    let at = entries.checked_add(index * ENTRY_SIZE)?;
    // (the serial on both sides of the flag: the game clears the flag, writes a new serial, then sets the flag, so the
    //  same one twice around a set flag is one registration, whole)
    let serial = mem::read::<u32>(at, ENTRY_SERIAL)?;
    fence(Ordering::Acquire);
    if mem::read::<u8>(at, ENTRY_FLAGS)? & 1 == 0 {
        return None;
    }
    fence(Ordering::Acquire);
    (mem::read::<u32>(at, ENTRY_SERIAL)? == serial).then_some((at, serial))
}

/// Whether the registration `kept`'s pair was found in still stands: the pair makes the set it did then.
fn stands(system: u64, kept: u64) -> bool {
    entry(system, kept as u32 & 0xffff).is_some_and(|(_, serial)| serial == (kept >> 32) as u32)
}

/// Whether name record `rec` (`{ text pointer, length }`) is `text`.
fn is_named(rec: &[u8; 16], text: &[u8]) -> bool {
    let (p, l) = rec.split_at(8);
    if l != (text.len() as u64).to_le_bytes() {
        return false;
    }
    let mut at = [0u8; 8];
    at.copy_from_slice(p);
    let mut b = [0u8; NAME_MAX];
    let b = &mut b[..text.len()];
    mem::copy_bytes(u64::from_le_bytes(at), 0, b) && b == text
}

/// The first registered set named `text`, the lowest resource number first (the game's own resolver's order), as
/// [`Kept`]'s `pair`: its registration stood before its names were read and stands after.
fn find(system: u64, text: &[u8]) -> Option<u64> {
    let count = mem::read::<u32>(system, SYS_COUNT)?.min(COUNT_MOST);
    (0..count).find_map(|n| {
        let (at, serial) = entry(system, n)?;
        let set = find_set(at, text)?;
        fence(Ordering::Acquire);
        let pair = u64::from(n) | u64::from(set) << 16 | u64::from(serial) << 32;
        stands(system, pair).then_some(pair)
    })
}

/// The first of the entry at `at`'s sets named `text`, of those the make takes. The names are copied without faulting,
/// [`CHUNK`] records at a time: an unload frees them.
fn find_set(at: u64, text: &[u8]) -> Option<u32> {
    let names = mem::read::<u64>(at, ENTRY_NAMES)?;
    let usable = mem::read::<u32>(at, ENTRY_NAME_COUNT)?.min(mem::read::<u32>(at, ENTRY_SETS)?).min(COUNT_MOST);
    let mut recs = [0u8; CHUNK * 16];
    let mut first = 0u32;
    while first < usable {
        let k = (usable - first).min(CHUNK as u32);
        let buf = &mut recs[..k as usize * 16];
        if !mem::copy_bytes(names, 16 * u64::from(first), buf) {
            return None;
        }
        if let Some(j) = buf.as_chunks::<16>().0.iter().position(|r| is_named(r, text)) {
            return Some(first + j as u32);
        }
        first += k;
    }
    None
}

#[cfg(test)]
mod tests;
