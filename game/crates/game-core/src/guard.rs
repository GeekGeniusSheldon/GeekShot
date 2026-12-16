//! `actors.guarded`: the hits an actor blocked, noted on the game's threads at the game's guard function
//! (`actors.guard`), taken at the acquire phase.
//!
//! The site is at the entry of the function the game hands a blocked hit to the defender's life component with: x0 the
//! guard record inside the life component, x1 the hit. It only reads: the guard type (the reaction the block gives the
//! defender) before the function changes it, whether the defender's Nayru's Love took it, and who dealt the hit (the
//! hit's link to what hit, and that actor's owner, read as the damage's write reads its attacker:
//! [`rules::link_source`], with copies that never fault, since the attacker may have been released since). The site
//! has a callback
//! only while a mod watches ([`watch`] sets and clears its owner), so with none the game's hits cost the site's flag
//! load and nothing more.
//!
//! The notes are a note ring (`note_ring`) that drops the newest: a slot is never written again before the taker has read it, so
//! a writer held up across a wrap cannot overwrite a newer note, and a note that finds the ring full is dropped
//! ([`lost`] counts it). No lock and no wait on either side.

use core::sync::atomic::{AtomicBool, AtomicI32, AtomicU32, AtomicU64, Ordering};

use game_sites::{Handler, MainThread, SiteCx, SiteId, chain};

use crate::layout::guard as layout;
use crate::note_ring::{Full, NoteCell, NoteRing};
use crate::rules::{self, Reads, SourceKind};

/// One block as the site saw it.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Guard {
    /// The defender's life component.
    pub target: u64,
    /// The reaction the block gives the defender: the hit's guard type ([`reaction_name`]).
    pub guard_type: u32,
    /// The defender's Nayru's Love took the hit.
    pub nayrus_love: bool,
    /// What dealt the hit, as the hit's link names it at the block (0: none, or unread).
    pub source: u64,
    /// Its owner: who shot or wielded it, else itself (0: none, or unknown).
    pub owner: u64,
    /// The source's serial, so delivery names this actor and not a later one at its address (0 with it).
    pub source_serial: u32,
    /// The owner's serial (0 with it).
    pub owner_serial: u32,
    /// Who dealt it ([`rules::blow_kind`]): Link, another, or `None` when its source or owner cannot be read.
    pub from: Option<SourceKind>,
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

/// The block at the guard function's entry: the record's life component, the hit's guard fields and who dealt it (its
/// source unread is 0 and `from` `None`, the block still told), `None` when the hit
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
    // (who dealt it: the hit's link to what hit, read now, while the game still holds the hit)
    // (copies: the attacker and its creator may be gone and their pages given back; the hit itself the game holds)
    // (one resolution of the link decides both who dealt it and whether the game named no one: empty, an id all ones or
    // no handle, is `other`; stale or unreadable is unknown)
    let link = hit.checked_add(layout::HIT_SOURCE_AT)?;
    let state = rules::link_state(link, Reads::Copied);
    let s = rules::source_of(state, Reads::Copied);
    let from = rules::blow_kind(&s, state == rules::Linked::Empty);
    Some(Guard {
        target,
        guard_type,
        nayrus_love: flags & layout::NAYRUS_LOVE != 0,
        source: s.source,
        owner: s.owner,
        source_serial: s.source_serial,
        owner_serial: s.owner_serial,
        from,
    })
}

/// One block's fields, as a slot of the ring holds them.
struct Note {
    target: AtomicU64,
    guard_type: AtomicU32,
    nayrus_love: AtomicBool,
    source: AtomicU64,
    owner: AtomicU64,
    source_serial: AtomicU32,
    owner_serial: AtomicU32,
    from: AtomicI32,
}

impl NoteCell for Note {
    type Note = Guard;

    #[allow(clippy::declare_interior_mutable_const, reason = "only copied into a ring's slots")]
    const EMPTY: Self = Note {
        target: AtomicU64::new(0),
        guard_type: AtomicU32::new(0),
        nayrus_love: AtomicBool::new(false),
        source: AtomicU64::new(0),
        owner: AtomicU64::new(0),
        source_serial: AtomicU32::new(0),
        owner_serial: AtomicU32::new(0),
        from: AtomicI32::new(-1),
    };

    fn store(&self, g: &Guard) {
        let r = Ordering::Relaxed;
        self.target.store(g.target, r);
        self.guard_type.store(g.guard_type, r);
        self.nayrus_love.store(g.nayrus_love, r);
        self.source.store(g.source, r);
        self.owner.store(g.owner, r);
        self.source_serial.store(g.source_serial, r);
        self.owner_serial.store(g.owner_serial, r);
        self.from.store(SourceKind::code(g.from), r);
    }

    fn load(&self) -> Guard {
        let r = Ordering::Relaxed;
        Guard {
            target: self.target.load(r),
            guard_type: self.guard_type.load(r),
            nayrus_love: self.nayrus_love.load(r),
            source: self.source.load(r),
            owner: self.owner.load(r),
            source_serial: self.source_serial.load(r),
            owner_serial: self.owner_serial.load(r),
            from: SourceKind::from_code(self.from.load(r)),
        }
    }
}

static NOTES: NoteRing<Note> = NoteRing::new(Full::DropNewest);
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
        NOTES.skip_all();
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
    NOTES.lost()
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
        let blow = Guard { target: life, guard_type: 3, from: Some(SourceKind::Other), ..Guard::default() };
        assert_eq!(shield, Some(blow), "a shield's block (its link zeroed: no attacker named)");
        fake::write(hit + layout::HIT_GUARD_FLAGS.offset(), &[layout::NAYRUS_LOVE]);
        assert_eq!(read(life + layout::RECORD_IN_LIFE, hit).map(|g| g.nayrus_love), Some(true), "Nayru's Love's");
        // (who dealt it, the block told either way: a link with no handle or an id all ones names no attacker,
        // `other`; one set but stale or unreadable is unknown)
        use crate::layout::rules as lr;
        let at = |g: Option<Guard>| g.map(|g| (g.source, g.owner, g.from));
        let link = hit + layout::HIT_SOURCE_AT;
        assert_eq!(at(shield), Some((0, 0, Some(SourceKind::Other))), "a zeroed link: no handle, no attacker");
        fake::write_u32(link + lr::LINK_ID.offset(), u32::MAX);
        assert_eq!(at(read(life + layout::RECORD_IN_LIFE, hit)), Some((0, 0, Some(SourceKind::Other))), "id all ones");
        fake::write_u32(link + lr::LINK_ID.offset(), 5);
        fake::write_u64(link + lr::LINK_HANDLE.offset(), 0x2000_0000);
        assert_eq!(at(read(life + layout::RECORD_IN_LIFE, hit)), Some((0, 0, None)), "a handle that can't be read");
        let handle = hit + 0x80;
        fake::write_u64(link + lr::LINK_HANDLE.offset(), handle);
        fake::write_u32(handle + lr::HANDLE_ID.offset(), 6);
        assert_eq!(at(read(life + layout::RECORD_IN_LIFE, hit)), Some((0, 0, None)), "a stale link: another's handle");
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

    /// The note writer `w` sends as its `i`th: every field different from every other note's and from each other
    /// (distinct source and owner addresses, distinct non-zero serials), so a lost or crossed field shows.
    fn note_of(w: u64, i: u64) -> Guard {
        let n = w * 1000 + i;
        Guard {
            target: n,
            guard_type: u32::try_from(n).unwrap_or(0),
            nayrus_love: i.is_multiple_of(2),
            source: 0x1_0000_0000 + n,
            owner: 0x2_0000_0000 + n,
            source_serial: u32::try_from(10_000 + n).unwrap_or(0),
            owner_serial: u32::try_from(20_000 + n).unwrap_or(0),
            from: if i.is_multiple_of(3) {
                None
            } else if i % 3 == 1 {
                Some(SourceKind::Player)
            } else {
                Some(SourceKind::Other)
            },
        }
    }

    /// Writers on many threads at once: each note is taken once and whole, every field as its writer wrote it.
    #[test]
    fn many_writers_at_once_lose_nothing_that_fits_and_mix_no_fields() {
        static RING_T: NoteRing<Note> = NoteRing::new(Full::DropNewest);
        let threads: Vec<_> = (0..4u64)
            .map(|w| {
                std::thread::spawn(move || {
                    for i in 0..50u64 {
                        RING_T.note(&note_of(w, i));
                    }
                })
            })
            .collect();
        for t in threads {
            t.join().expect("a writer");
        }
        let got = RING_T.take(usize::MAX);
        assert_eq!(got.len(), 200, "200 notes fit in 256");
        for g in &got {
            assert_eq!(*g, note_of(g.target / 1000, g.target % 1000), "note {} as written", g.target);
        }
        let mut targets: Vec<u64> = got.iter().map(|g| g.target).collect();
        targets.sort_unstable();
        targets.dedup();
        assert_eq!(targets.len(), 200, "each once");
    }
}
