//! A ring of notes the game's threads write and one thread takes (the hits, plays and blocks the sites saw, taken at
//! the acquire phase). No lock and no wait on either side.
//!
//! A writer takes a ticket and writes its note in the ticket's slot as a sequence lock: the slot's sequence odd while
//! it is written, 2 * (its ticket + 1) once whole. The taker reads a slot's sequence, its note, its sequence again: the
//! same and the ticket's, the note is whole; older, not written yet (read at a later take); newer, written over by a
//! note a ring later (lost, counted).
//!
//! When more notes come between two takes than the ring holds, [`Full`] says which are lost: the oldest (a writer never
//! fails, and a note a whole half ring behind the newest that is still not whole, a writer held up that long, is
//! counted lost and passed, so one slow writer never holds the others' notes back; a writer whose slot is still held by
//! one a ring before it loses its own note, so no slot ever has two writers), or the newest (a writer finds the
//! ring full and drops its own; a slot is never written again before the taker has read it, so a writer held up
//! across a wrap cannot write over a newer note, and the taker waits for it).

use core::sync::atomic::{AtomicU32, AtomicU64, Ordering, fence};

/// Notes one ring holds between two takes.
pub const RING: u64 = 256;

/// A note's fields as atomics: what a slot holds, so the taker's reads race a writer's only as the sequence allows.
pub(crate) trait NoteCell: Sync + 'static {
    /// The note.
    type Note;
    /// An empty cell.
    #[allow(clippy::declare_interior_mutable_const, reason = "only copied into a ring's slots")]
    const EMPTY: Self;
    /// Writes the note's fields (relaxed: the sequence orders them).
    fn store(&self, n: &Self::Note);
    /// Reads them back (relaxed).
    fn load(&self) -> Self::Note;
}

/// Which notes are lost when more come between two takes than the ring holds.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum Full {
    /// The oldest: a writer writes over the note a ring before its own, and fails only where that one is still being
    /// written; a writer held up for half a ring is passed.
    DropOldest,
    /// The newest: a writer that finds the ring full drops its own note; the taker waits for one held up.
    DropNewest,
}

struct Slot<C> {
    seq: AtomicU64,
    /// One past the last ticket whose writer found the slot held by another and left its note out (0: none).
    left_out: AtomicU64,
    cell: C,
}

/// The ring: written by any thread, taken by one at a time.
pub(crate) struct NoteRing<C> {
    slots: [Slot<C>; RING as usize],
    /// The next ticket a writer takes.
    head: AtomicU64,
    /// The next ticket the taker reads (written by the taker alone; read by writers that drop the newest).
    tail: AtomicU64,
    /// Notes lost since the start.
    lost: AtomicU32,
    full: Full,
}

/// A slot a writer holds: its ticket taken, its note not whole yet.
pub(crate) struct Claim<'r, C> {
    slot: &'r Slot<C>,
    ticket: u64,
}

impl<C: NoteCell> NoteRing<C> {
    /// An empty ring.
    pub(crate) const fn new(full: Full) -> Self {
        Self {
            slots: [const { Slot { seq: AtomicU64::new(0), left_out: AtomicU64::new(0), cell: C::EMPTY } };
                RING as usize],
            head: AtomicU64::new(0),
            tail: AtomicU64::new(0),
            lost: AtomicU32::new(0),
            full,
        }
    }

    /// Takes the next ticket and its slot (any thread), the slot this writer's alone until it publishes: `None` when the
    /// ring is full and drops the newest (the note counted lost), or where the oldest are lost and the slot is still
    /// held by a writer a ring before, or was taken by one a ring later (the taker counts it lost).
    pub(crate) fn claim(&self) -> Option<Claim<'_, C>> {
        let t = match self.full {
            Full::DropOldest => self.head.fetch_add(1, Ordering::Relaxed),
            Full::DropNewest => {
                let mut t = self.head.load(Ordering::Relaxed);
                loop {
                    // (acquire: the taker's reads of the slot a ring back come before this writer's stores to it. A
                    // stale t below the tail fails the exchange below and is loaded again)
                    if t.saturating_sub(self.tail.load(Ordering::Acquire)) >= RING {
                        self.lost.fetch_add(1, Ordering::Relaxed);
                        return None;
                    }
                    match self.head.compare_exchange_weak(t, t + 1, Ordering::Relaxed, Ordering::Relaxed) {
                        Ok(_) => break t,
                        Err(now) => t = now,
                    }
                }
            }
        };
        let slot = &self.slots[(t % RING) as usize];
        let mut seq = slot.seq.load(Ordering::Relaxed);
        loop {
            // (odd: another writer's, not whole yet, whose stores would mix with this one's)
            if seq % 2 == 1 || seq > 2 * t {
                slot.left_out.fetch_max(t + 1, Ordering::Release);
                return None;
            }
            // (acquire: the stores of the slot's last writer come before this one's)
            match slot.seq.compare_exchange_weak(seq, 2 * t + 1, Ordering::Acquire, Ordering::Relaxed) {
                Ok(_) => break,
                Err(now) => seq = now,
            }
        }
        fence(Ordering::Release);
        Some(Claim { slot, ticket: t })
    }

    /// Notes one (any thread).
    pub(crate) fn note(&self, n: &C::Note) {
        if let Some(c) = self.claim() {
            c.publish(n);
        }
    }

    /// The notes written since the last take, in ticket order, at most `cap` (the rest at the next take). The taker's
    /// side: one thread at a time.
    pub(crate) fn take(&self, cap: usize) -> Vec<C::Note> {
        let mut out = Vec::new();
        let mut lost = 0u64;
        let head = self.head.load(Ordering::Acquire);
        let mut t = self.tail.load(Ordering::Relaxed);
        if head - t > RING {
            // (more than the ring holds since the last take: the oldest are gone)
            lost += head - t - RING;
            t = head - RING;
        }
        while t < head && out.len() < cap {
            let s = &self.slots[(t % RING) as usize];
            let whole = 2 * t + 2;
            let s1 = s.seq.load(Ordering::Acquire);
            if s1 < whole {
                if s.left_out.load(Ordering::Acquire) > t {
                    // (its writer found the slot held and went on: nothing to wait for)
                    t += 1;
                    lost += 1;
                    continue;
                }
                // (being written, or not yet: the next take reads it; where the oldest may be written over, one a whole
                // half ring behind is a writer that never finished, or a note written over by one a ring later: lost)
                if self.full == Full::DropOldest && head - t > RING / 2 {
                    t += 1;
                    lost += 1;
                    continue;
                }
                break;
            }
            let n = s.cell.load();
            fence(Ordering::Acquire);
            let s2 = s.seq.load(Ordering::Relaxed);
            t += 1;
            if s1 != whole || s2 != s1 {
                // (written over by a later note)
                lost += 1;
                continue;
            }
            out.push(n);
        }
        // (release: a writer that drops the newest sees these reads done before it writes the slots again)
        self.tail.store(t, Ordering::Release);
        if lost > 0 {
            self.lost.fetch_add(lost as u32, Ordering::Relaxed);
        }
        out
    }

    /// Drops every note written so far, unread (the taker's side): a watch that starts takes nothing from before.
    pub(crate) fn skip_all(&self) {
        match self.full {
            // (a slot a writer still holds is passed too: the oldest may be written over anyway)
            Full::DropOldest => self.tail.store(self.head.load(Ordering::Acquire), Ordering::Release),
            // (read and dropped, as a take reads them: a slot a writer still holds is not given to another)
            Full::DropNewest => while !self.take(RING as usize).is_empty() {},
        }
    }

    /// Notes lost since the start.
    pub(crate) fn lost(&self) -> u32 {
        self.lost.load(Ordering::Relaxed)
    }
}

impl<C: NoteCell> Claim<'_, C> {
    /// Writes the note and makes it whole.
    pub(crate) fn publish(self, n: &C::Note) {
        self.slot.cell.store(n);
        self.slot.seq.store(2 * self.ticket + 2, Ordering::Release);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    struct Cell(AtomicU64);

    impl NoteCell for Cell {
        type Note = u64;
        #[allow(clippy::declare_interior_mutable_const, reason = "only copied into a ring's slots")]
        const EMPTY: Self = Cell(AtomicU64::new(0));
        fn store(&self, n: &u64) {
            self.0.store(*n, Ordering::Relaxed);
        }
        fn load(&self) -> u64 {
            self.0.load(Ordering::Relaxed)
        }
    }

    #[test]
    fn past_a_ring_the_oldest_are_lost() {
        let ring = NoteRing::<Cell>::new(Full::DropOldest);
        for n in 0..300 {
            ring.note(&n);
        }
        let got = ring.take(usize::MAX);
        assert_eq!(got.first(), Some(&44), "the 44 oldest written over");
        assert_eq!(got.len(), RING as usize);
        assert_eq!(ring.lost(), 44);
        assert!(ring.take(usize::MAX).is_empty());
    }

    #[test]
    fn past_a_ring_the_newest_are_lost() {
        let ring = NoteRing::<Cell>::new(Full::DropNewest);
        for n in 0..300 {
            ring.note(&n);
        }
        let got = ring.take(10);
        assert_eq!(got, (0..10).collect::<Vec<_>>(), "the oldest kept, in order");
        assert_eq!(ring.lost(), 44);
        assert_eq!(ring.take(usize::MAX).len(), RING as usize - 10, "the rest at the next take");
        // (the slots are free again: a whole ring more goes through)
        for n in 0..RING {
            ring.note(&n);
        }
        assert_eq!(ring.take(usize::MAX).len(), RING as usize);
        assert_eq!(ring.lost(), 44);
    }

    /// A writer that took its slot and was held up, where the oldest are lost: the taker waits for it while it is
    /// recent, and counts it lost once half a ring of notes has come after it, so the others' notes are not held back.
    #[test]
    fn a_writer_held_up_holds_back_the_take_only_for_half_a_ring() {
        let ring = NoteRing::<Cell>::new(Full::DropOldest);
        ring.note(&1);
        let held = ring.claim().expect("room");
        for n in 0..10 {
            ring.note(&(100 + n));
        }
        assert_eq!(ring.take(usize::MAX), [1], "stops at the note being written");
        for n in 10..200 {
            ring.note(&(100 + n));
        }
        let got = ring.take(usize::MAX);
        assert_eq!(got.len(), 200, "the held note passed, every later one read");
        assert_eq!(got[0], 100);
        assert_eq!(ring.lost(), 1, "the held note counted lost");
        held.publish(&2);
        assert!(ring.take(usize::MAX).is_empty(), "a note passed is not read late");
    }

    /// A writer held up across a whole ring, where the oldest are lost: the writer a ring later finds the slot held and
    /// leaves its note out, so the late one's stores mix with no other note; the notes after it are not held back, and
    /// the slot serves again once the late writer is done.
    #[test]
    fn a_writer_held_up_past_a_ring_shares_its_slot_with_no_one() {
        let ring = NoteRing::<Cell>::new(Full::DropOldest);
        let held = ring.claim().expect("an empty ring");
        for n in 1..RING {
            ring.note(&n);
        }
        assert!(ring.claim().is_none(), "the slot a ring later is still the held writer's");
        for n in 1..=3 {
            ring.note(&(RING + n));
        }
        let want: Vec<u64> = (4..RING).chain(RING + 1..=RING + 3).collect();
        assert_eq!(ring.take(usize::MAX), want, "the note left out passed at once, the rest whole");
        assert_eq!(ring.lost(), 5, "the held one, three written over and the one left out");
        held.publish(&0);
        assert!(ring.take(usize::MAX).is_empty(), "the late note is not read");
        for n in 0..RING {
            ring.note(&n);
        }
        assert_eq!(ring.take(usize::MAX), (0..RING).collect::<Vec<_>>(), "every slot serves again");
        assert_eq!(ring.lost(), 5);
    }

    /// A writer that took its slot and was held up while the others went on past a whole ring, where the newest are
    /// lost: the others cannot reuse its slot (the ring fills and drops the newest), it publishes its own note whole,
    /// and the taker gets every kept note once, in order.
    #[test]
    fn a_writer_held_up_across_a_wrap_keeps_its_slot_and_its_note() {
        let ring = NoteRing::<Cell>::new(Full::DropNewest);
        let held = ring.claim().expect("an empty ring has room");
        for n in 1..=RING + 44 {
            ring.note(&n);
        }
        assert_eq!(ring.lost(), 45, "past the held slot and 255 others: dropped");
        assert!(ring.take(usize::MAX).is_empty(), "the held slot is first: nothing is read past it");
        held.publish(&0);
        assert_eq!(ring.take(usize::MAX), (0..RING).collect::<Vec<_>>(), "the held note, then the 255 kept");
        assert_eq!(ring.lost(), 45);
    }

    #[test]
    fn a_skip_drops_what_was_written() {
        let ring = NoteRing::<Cell>::new(Full::DropNewest);
        for n in 0..5 {
            ring.note(&n);
        }
        ring.skip_all();
        ring.note(&9);
        assert_eq!(ring.take(usize::MAX), [9]);
        assert_eq!(ring.lost(), 0);
    }
}
