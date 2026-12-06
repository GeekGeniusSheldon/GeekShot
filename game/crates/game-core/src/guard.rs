//! `actors.guarded`: the hits an actor blocked, noted on the game's threads at the game's guard function
//! (`actors.guard`), taken at the acquire phase.
//!
//! The site is at the entry of the function the game hands a blocked hit to the defender's life component with: x0 the
//! guard record inside the life component, x1 the hit. It only reads: the guard type (the reaction the block gives the
//! defender) before the function changes it, and whether the defender's Nayru's Love took it. The site has a callback
//! only while a mod watches ([`watch`] sets and clears its owner), so with none the game's hits cost the site's flag
//! load and nothing more.
//!
//! The notes are a bounded queue with one sequence a slot (as a bounded multi-producer queue keeps them): a slot is
//! free for ticket `t` when its sequence is `t`; a writer takes the ticket with a compare-and-swap on the head only then,
//! writes, and publishes `t + 1`; the taker reads the slot at sequence `t + 1` and frees it for `t + RING`. A slot is
//! never written again before the taker has read it, so a writer held up across a wrap cannot overwrite a newer note.
//! A note that finds the queue full is dropped ([`lost`] counts it). No lock and no wait on either side.

use core::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering};

use game_sites::{Handler, MainThread, SiteCx, SiteId, chain};

use crate::layout::guard as layout;

/// One block as the site saw it.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Guard {
    /// The defender's life component.
    pub target: u64,
    /// The reaction the block gives the defender: the hit's guard type ([`reaction_name`]).
    pub guard_type: u32,
    /// The defender's Nayru's Love took the hit.
    pub nayrus_love: bool,
}

/// A guard type's name in the API (`GuardReaction`), `None` for one no run has seen in a block.
#[must_use]
pub fn reaction_name(value: u32) -> Option<&'static str> {
    layout::REACTIONS.iter().find(|(v, _)| *v == value).map(|(_, n)| *n)
}

/// The guard type an API name stands for (`GuardReaction`'s names).
#[must_use]
pub fn reaction_value(name: &str) -> Option<u32> {
    layout::REACTIONS.iter().find(|(_, n)| *n == name).map(|(v, _)| *v)
}

/// The block at the guard function's entry: the record's life component and the hit's guard fields, `None` when the hit
/// was not blocked (the function also takes a hit that landed) or a field cannot be read (bounded reads). Pure but for
/// the reads.
#[must_use]
pub fn read(record: u64, hit: u64) -> Option<Guard> {
    let target = record.checked_sub(layout::RECORD_IN_LIFE).filter(|&t| t != 0)?;
    if layout::HIT_GUARDED.read(hit)? == 0 {
        return None;
    }
    let guard_type = layout::HIT_GUARD_TYPE.read(hit)?;
    let flags = layout::HIT_GUARD_FLAGS.read(hit)?;
    Some(Guard { target, guard_type, nayrus_love: flags & layout::NAYRUS_LOVE != 0 })
}

const RING: u64 = 256;

struct Slot {
    seq: AtomicU64,
    target: AtomicU64,
    guard_type: AtomicU32,
    nayrus_love: AtomicBool,
}

/// The notes: written by any thread, taken by one (the main thread's acquire phase; a test's own).
struct Ring {
    slots: [Slot; RING as usize],
    /// The next ticket a writer takes.
    head: AtomicU64,
    /// The next ticket the taker reads: the taker's alone.
    tail: AtomicU64,
    /// Notes dropped on a full queue.
    lost: AtomicU32,
}

/// A slot a writer holds: its ticket taken, its note not published yet.
struct Claim<'r> {
    ring: &'r Ring,
    ticket: u64,
}

impl Ring {
    const fn new() -> Self {
        let mut slots = [const {
            Slot {
                seq: AtomicU64::new(0),
                target: AtomicU64::new(0),
                guard_type: AtomicU32::new(0),
                nayrus_love: AtomicBool::new(false),
            }
        }; RING as usize];
        let mut i = 0;
        while i < RING as usize {
            slots[i].seq = AtomicU64::new(i as u64);
            i += 1;
        }
        Self { slots, head: AtomicU64::new(0), tail: AtomicU64::new(0), lost: AtomicU32::new(0) }
    }

    fn slot(&self, ticket: u64) -> &Slot {
        &self.slots[(ticket % RING) as usize]
    }

    /// Takes the next free slot (any thread), `None` when the queue is full (the note counted lost).
    fn claim(&self) -> Option<Claim<'_>> {
        let mut t = self.head.load(Ordering::Relaxed);
        loop {
            let seq = self.slot(t).seq.load(Ordering::Acquire);
            if seq == t {
                match self.head.compare_exchange_weak(t, t + 1, Ordering::Relaxed, Ordering::Relaxed) {
                    Ok(_) => return Some(Claim { ring: self, ticket: t }),
                    Err(now) => t = now,
                }
            } else if seq < t {
                // (the slot still holds the note of ticket t - RING: the taker has not read it)
                self.lost.fetch_add(1, Ordering::Relaxed);
                return None;
            } else {
                t = self.head.load(Ordering::Relaxed);
            }
        }
    }

    fn note(&self, g: &Guard) {
        if let Some(c) = self.claim() {
            c.publish(g);
        }
    }

    /// The notes published since the last take, in ticket order, at most `cap`; stops at a slot whose writer has not
    /// published yet (it is read at a later take). The taker's side.
    fn take(&self, cap: usize) -> Vec<Guard> {
        let mut out = Vec::new();
        let mut t = self.tail.load(Ordering::Relaxed);
        while out.len() < cap {
            let s = self.slot(t);
            if s.seq.load(Ordering::Acquire) != t + 1 {
                break;
            }
            let r = Ordering::Relaxed;
            out.push(Guard {
                target: s.target.load(r),
                guard_type: s.guard_type.load(r),
                nayrus_love: s.nayrus_love.load(r),
            });
            s.seq.store(t + RING, Ordering::Release);
            t += 1;
        }
        self.tail.store(t, Ordering::Relaxed);
        out
    }
}

impl Claim<'_> {
    fn publish(self, g: &Guard) {
        let s = self.ring.slot(self.ticket);
        let r = Ordering::Relaxed;
        s.target.store(g.target, r);
        s.guard_type.store(g.guard_type, r);
        s.nayrus_love.store(g.nayrus_love, r);
        s.seq.store(self.ticket + 1, Ordering::Release);
    }
}

static NOTES: Ring = Ring::new();
/// A mod watches: the site has its callback and notes.
static WATCHING: AtomicBool = AtomicBool::new(false);

/// Note one block (any thread).
pub fn note(g: Guard) {
    NOTES.note(&g);
}

/// The site's reading (worker threads): note the block while a mod watches. Reads only.
pub fn site(record: u64, hit: u64) {
    if !WATCHING.load(Ordering::Relaxed) {
        return;
    }
    if let Some(g) = read(record, hit) {
        note(g);
    }
}

/// `actors.guard`'s callback while a mod watches: x0 the guard record, x1 the hit.
fn on_guard(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    site(g.x(layout::RECORD_REG), g.x(layout::HIT_REG));
    0
}

/// The guard watch on or off: on, the site gets its callback and notes each block from then (what was noted before is
/// dropped); off, the site has none again. Main thread.
pub fn watch(main: &MainThread, on: bool) {
    let _ = main;
    if on == WATCHING.load(Ordering::Relaxed) {
        return;
    }
    if on {
        while !NOTES.take(RING as usize).is_empty() {}
        WATCHING.store(true, Ordering::Release);
    }
    // (a build without the site: no blocks are told)
    if let Some(site) = SiteId::by_name("actors.guard") {
        let _ = chain::set_owner(site, on.then_some(Handler::Fn(on_guard)));
    }
    if !on {
        WATCHING.store(false, Ordering::Release);
    }
}

/// Whether the guard watch is on.
#[must_use]
pub fn watching() -> bool {
    WATCHING.load(Ordering::Relaxed)
}

/// The blocks noted since the last take, in order, at most `cap` (the rest at the next take). Past 256 between two
/// takes the newest are dropped ([`lost`] counts them). Main thread, the acquire phase.
#[must_use]
pub fn take(main: &MainThread, cap: usize) -> Vec<Guard> {
    let _ = main;
    NOTES.take(cap)
}

/// Blocks lost since the start.
#[must_use]
pub fn lost(main: &MainThread) -> u32 {
    let _ = main;
    NOTES.lost.load(Ordering::Relaxed)
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::fake;

    #[test]
    fn a_block_is_read_from_the_hit_before_the_game_changes_it() {
        fake::reset();
        let life = 0x1000_2000;
        let hit = 0x1000_4000;
        fake::map(hit, 0x100);
        fake::write_u32(hit + layout::HIT_GUARD_TYPE.offset(), 3);
        fake::write_u32(hit + layout::HIT_GUARDED.offset(), 2);
        fake::write(hit + layout::HIT_GUARD_FLAGS.offset(), &[0]);
        let shield = read(life + layout::RECORD_IN_LIFE, hit);
        assert_eq!(shield, Some(Guard { target: life, guard_type: 3, nayrus_love: false }), "a shield's block");
        fake::write(hit + layout::HIT_GUARD_FLAGS.offset(), &[layout::NAYRUS_LOVE]);
        assert_eq!(read(life + layout::RECORD_IN_LIFE, hit).map(|g| g.nayrus_love), Some(true), "Nayru's Love's");
        fake::write_u32(hit + layout::HIT_GUARD_TYPE.offset(), 9);
        assert_eq!(read(life + layout::RECORD_IN_LIFE, hit).map(|g| g.guard_type), Some(9), "the value at the entry");
        assert_eq!(read(0x10, hit), None, "no life component under the record");
        fake::write_u32(hit + layout::HIT_GUARDED.offset(), 0);
        fake::write_u32(hit + layout::HIT_GUARD_TYPE.offset(), 0);
        assert_eq!(read(life + layout::RECORD_IN_LIFE, hit), None, "a hit that landed: the game takes it here too");
        assert_eq!(reaction_name(3), Some("held"));
        assert_eq!(reaction_name(5), Some("knockedBack"));
        assert_eq!(reaction_name(0), None, "a value no block was seen with");
        assert_eq!(reaction_value("staggered"), Some(4));
        assert_eq!(reaction_value("guard"), None);
    }

    fn block(n: u64) -> Guard {
        Guard { target: n, guard_type: 3, nayrus_love: false }
    }

    /// A writer that took its slot and was held up while the others went on past a whole ring: the others cannot reuse
    /// its slot (the queue fills and drops the newest), it publishes its own note whole, and the taker gets every kept
    /// note once, in order.
    #[test]
    fn a_writer_held_up_across_a_wrap_keeps_its_slot_and_its_note() {
        let ring = Ring::new();
        let held = ring.claim().expect("an empty queue has room");
        for n in 1..=RING + 44 {
            ring.note(&block(n));
        }
        assert_eq!(ring.lost.load(Ordering::Relaxed), 45, "past the held slot and 255 others: dropped");
        assert!(ring.take(usize::MAX).is_empty(), "the held slot is first: nothing is read past it");
        held.publish(&block(0));
        let got: Vec<u64> = ring.take(usize::MAX).iter().map(|g| g.target).collect();
        assert_eq!(got, (0..RING).collect::<Vec<_>>(), "the held note, then the 255 kept, each once and whole");
        // (the slots are free again: a whole ring more goes through)
        for n in 0..RING {
            ring.note(&block(1000 + n));
        }
        let again: Vec<u64> = ring.take(10).iter().map(|g| g.target).collect();
        assert_eq!(again, (1000..1010).collect::<Vec<_>>(), "at most cap, in order");
        assert_eq!(ring.take(usize::MAX).len(), RING as usize - 10, "the rest at the next take");
        assert_eq!(ring.lost.load(Ordering::Relaxed), 45);
    }

    /// Writers on many threads at once: each note is taken once and whole (its target and its guard type agree).
    #[test]
    fn many_writers_at_once_lose_nothing_that_fits_and_mix_no_fields() {
        static RING_T: Ring = Ring::new();
        let threads: Vec<_> = (0..4u64)
            .map(|w| {
                std::thread::spawn(move || {
                    for i in 0..50u64 {
                        let n = w * 1000 + i;
                        RING_T.note(&Guard { target: n, guard_type: u32::try_from(n).unwrap_or(0), nayrus_love: true });
                    }
                })
            })
            .collect();
        for t in threads {
            t.join().expect("a writer");
        }
        let got = RING_T.take(usize::MAX);
        assert_eq!(got.len(), 200, "200 notes fit in 256");
        assert!(got.iter().all(|g| u64::from(g.guard_type) == g.target && g.nayrus_love), "no note mixed");
        let mut targets: Vec<u64> = got.iter().map(|g| g.target).collect();
        targets.sort_unstable();
        targets.dedup();
        assert_eq!(targets.len(), 200, "each once");
    }
}
