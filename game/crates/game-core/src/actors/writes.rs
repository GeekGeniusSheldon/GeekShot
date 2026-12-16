//! The mods' writes to actors: queued on the main thread, made by the site `actors.write` on the actor's own thread.
//!
//! A write is never made from the main thread: the actor's own update runs on the game's job threads through the
//! acquire phase, so a store from there would race it. The main thread queues the frame's writes ([`super::writes`],
//! after every mod's update) and publishes them as one table, `actors.writes` (a `[[table]]` of game/sites/sites.toml); the
//! inline site `actors.write`, at the entry of GameActor's per-frame method (the instruction `actors.update` records
//! at), looks the actor up in it and makes the write there ([`site_writes`]), on the thread about to update it, before
//! anything of that frame's update (the frame's hits are applied on top later in the same method). With no table
//! published the site costs one relaxed load.
//!
//! - life: the life component's life parameter, with a compare-and-swap (the game's own writes of it are
//!   compare-and-swaps), held to the maximum read then;
//! - position, rotation and velocity: the character controller's own methods, called on the actor's thread; an actor
//!   without a controller has its main rigid body's transform or velocity set instead;
//! - shown: the model controller's byte and its change bit, as OneShotSetModelVisible sets them;
//! - a hit: a one-shot internal hit registered with the life component, which the life apply later in the update
//!   makes (with the game's own death processing);
//! - Link's air peak (`player.resetAirPeak`): his life component's highest y since he stood, set to his y, before
//!   his update's own reading of it (a store from the main thread was undone by that update: it read the peak first
//!   and stored the greater of it and his y after the store). A write of its own, as a hit is: never merged with
//!   another field, so it never waits on one's success and never joins an entry a table published before it holds.
//! - a sound (`actors.playSound`): one of the actor's own sound events, by its index in the actor's table and the
//!   table's own pointer to its key's text, played by the game's play by name ([`crate::sounds::play`]), heard from
//!   the actor. A write of its own, as a hit is; checked again at the site against the live table.
//!
//! A write its actor's update has not taken within [`WRITE_FRAMES`] frames (the actor frozen, or gone) is dropped,
//! counted from the latest write that joined it.
//! Each is taken at most once, by one thread: a ticket per pending write, compare-and-swapped. A ticket is
//! `(epoch << 2) | state`: a site takes a waiting ticket of its own table's epoch, so a site still holding an older
//! table (whose epoch the ticket no longer has) never takes a write the main thread handed on or dropped, and two sites
//! never take one. A later write joins its actor's pending one (one entry an actor, as one write): a published one is
//! first taken back from its table, its waiting ticket compare-and-swapped as a site takes one, so that no site makes
//! that table's entry without the new field; one a site took first is its update's, and the later write gets its own.

use std::sync::atomic::{AtomicU32, AtomicU64, Ordering};

use guest::{GuestCtx, GuestPtr};

use super::{
    ActorList, Features, Handle, finite_within, floats, has_actor_vtable, is_rotation, layout, life_now, mem, ptr,
    ptr_at, put_floats,
};
use crate::call;
use crate::locations::Location;

/// Writes pending at once, every mod's together.
pub const WRITES_MAX: usize = 256;
/// Frames a write waits for its actor's update before it is dropped.
pub const WRITE_FRAMES: i32 = 3;
/// The data rule's table.
pub(crate) const TABLE: &str = "actors.writes";

/// Which fields a write sets (`GameActorWrite.what`'s bits, as the C numbered them).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct WriteKinds(u32);

impl WriteKinds {
    /// None.
    pub const NONE: Self = Self(0);
    /// The life.
    pub const LIFE: Self = Self(1 << 0);
    /// The position.
    pub const POS: Self = Self(1 << 1);
    /// The rotation.
    pub const ROT: Self = Self(1 << 2);
    /// The velocity.
    pub const VEL: Self = Self(1 << 3);
    /// Shown.
    pub const SHOWN: Self = Self(1 << 4);
    /// A hit: a separate, one-shot request, never merged with a setter or another hit.
    pub const DAMAGE: Self = Self(1 << 5);
    /// Link's air peak set to his y (`crate::player::reset_air_peak_of`): his, by his address only; a separate request
    /// as a hit is, never merged with a setter or another reset.
    pub const AIR_PEAK: Self = Self(1 << 6);
    /// The position set exactly (with POS): the actor's own direct set, no sweep, shown from its second update on.
    pub const EXACT: Self = Self(1 << 7);
    /// One of the actor's own sound events played (`crate::sounds::play`): a listed actor's, a separate request as a
    /// hit is, never merged with a setter or another sound.
    pub const SOUND: Self = Self(1 << 8);
    /// Every kind.
    pub const ALL: Self = Self(0x1ff);

    /// The bits.
    #[must_use]
    pub const fn bits(self) -> u32 {
        self.0
    }

    /// Whether every kind of `other` is here.
    #[must_use]
    pub const fn contains(self, other: Self) -> bool {
        self.0 & other.0 == other.0
    }

    /// Whether any kind of `other` is here.
    #[must_use]
    pub const fn intersects(self, other: Self) -> bool {
        self.0 & other.0 != 0
    }

    /// Whether none is.
    #[must_use]
    pub const fn is_empty(self) -> bool {
        self.0 == 0
    }
}

impl core::ops::BitOr for WriteKinds {
    type Output = Self;
    fn bitor(self, rhs: Self) -> Self {
        Self(self.0 | rhs.0)
    }
}

impl core::ops::BitOrAssign for WriteKinds {
    fn bitor_assign(&mut self, rhs: Self) {
        self.0 |= rhs.0;
    }
}

/// The actor a write is for.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WriteTarget {
    /// The actor of that handle in the list (a script's).
    Listed(Handle),
    /// The actor at this address: host code that holds it (Link's, from `crate::player`), checked a GameActor when
    /// queued and again at its site. Never a script's.
    Address(u64),
}

/// A scripted hit.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Hit {
    /// Quarter hearts, 1 to [`layout::DAMAGE_MAX`].
    pub amount: i32,
    /// The live actor declared as the hit's source.
    pub source: Handle,
}

/// One write to an actor: each field set or not.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ActorWrite {
    /// The actor.
    pub target: WriteTarget,
    /// Its life, quarter hearts, 1 to its maximum.
    pub life: Option<i32>,
    /// A hit: alone in its write (with any other field the write is refused), and for a listed actor only.
    pub damage: Option<Hit>,
    /// Its position, metres, finite.
    pub pos: Option<[f32; 3]>,
    /// Its rotation, by rows.
    pub rot: Option<[f32; 9]>,
    /// Its velocity, metres a second, finite.
    pub vel: Option<[f32; 3]>,
    /// Shown.
    pub shown: Option<bool>,
    /// Link's air peak set to his y: for his address only.
    pub air_peak: bool,
    /// The position set exactly: the actor's own direct set (no sweep, no collision, its velocity kept), shown from its
    /// second update on; with `pos` only.
    pub exact: bool,
    /// One of its sound events played: alone in its write, and for a listed actor only.
    pub sound: Option<crate::sounds::Key>,
    /// Who asked for a hit (0: no one in particular): [`WriteQueue::cancel_hits`] takes back only that one's.
    pub tag: u32,
}

impl ActorWrite {
    /// A write of nothing yet, to `target`.
    #[must_use]
    pub const fn new(target: WriteTarget) -> Self {
        Self {
            target,
            life: None,
            damage: None,
            pos: None,
            rot: None,
            vel: None,
            shown: None,
            air_peak: false,
            exact: false,
            sound: None,
            tag: 0,
        }
    }

    /// The fields it sets.
    #[must_use]
    pub fn kinds(&self) -> WriteKinds {
        let mut k = WriteKinds::NONE;
        let mut set = |on: bool, what| {
            if on {
                k |= what;
            }
        };
        set(self.life.is_some(), WriteKinds::LIFE);
        set(self.pos.is_some(), WriteKinds::POS);
        set(self.rot.is_some(), WriteKinds::ROT);
        set(self.vel.is_some(), WriteKinds::VEL);
        set(self.shown.is_some(), WriteKinds::SHOWN);
        set(self.damage.is_some(), WriteKinds::DAMAGE);
        set(self.air_peak, WriteKinds::AIR_PEAK);
        set(self.exact && self.pos.is_some(), WriteKinds::EXACT);
        set(self.sound.is_some(), WriteKinds::SOUND);
        k
    }
}

/// One pending write, as the site reads it: exactly the C's `WriteEntry`.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct WriteEntry {
    /// The actor.
    pub actor: u64,
    /// Its components when it was queued.
    pub components: u64,
    /// Its life component when it was queued.
    pub life: u64,
    /// A hit's declared source ...
    pub damage_source: u64,
    /// ... and its components.
    pub damage_source_components: u64,
    /// [`WriteKinds`]' bits.
    pub what: u32,
    /// Its ticket (an index of [`Tickets`]).
    pub ticket: u32,
    /// The life.
    pub value: i32,
    /// A hit.
    pub damage: i32,
    /// The position.
    pub pos: [f32; 3],
    /// The rotation.
    pub rot: [f32; 9],
    /// The velocity.
    pub vel: [f32; 3],
    /// Shown (0 or 1).
    pub shown: i32,
    /// A sound: the pointer to its key's text (the table's own) ...
    pub sound: u64,
    /// ... and its event's index in the table.
    pub sound_index: u32,
    /// (padding)
    pub pad: u32,
}

impl WriteEntry {
    /// An empty entry.
    pub const ZERO: Self = Self {
        actor: 0,
        components: 0,
        life: 0,
        damage_source: 0,
        damage_source_components: 0,
        what: 0,
        ticket: 0,
        value: 0,
        damage: 0,
        pos: [0.0; 3],
        rot: [0.0; 9],
        vel: [0.0; 3],
        shown: 0,
        sound: 0,
        sound_index: 0,
        pad: 0,
    };
}

const _: () = {
    use core::mem::{offset_of, size_of};
    assert!(size_of::<WriteEntry>() == 136);
    assert!(offset_of!(WriteEntry, damage_source) == 24);
    assert!(offset_of!(WriteEntry, what) == 40);
    assert!(offset_of!(WriteEntry, ticket) == 44);
    assert!(offset_of!(WriteEntry, value) == 48);
    assert!(offset_of!(WriteEntry, damage) == 52);
    assert!(offset_of!(WriteEntry, pos) == 56);
    assert!(offset_of!(WriteEntry, rot) == 68);
    assert!(offset_of!(WriteEntry, vel) == 104);
    assert!(offset_of!(WriteEntry, shown) == 116);
    assert!(offset_of!(WriteEntry, sound) == 120);
    assert!(offset_of!(WriteEntry, sound_index) == 128);
};

/// Each pending write's ticket: `(epoch << 2) | state`. Shared by the main thread and the sites.
#[derive(Debug)]
pub struct Tickets([AtomicU32; WRITES_MAX]);

impl Tickets {
    /// Every ticket 0.
    #[must_use]
    pub const fn new() -> Self {
        Self([const { AtomicU32::new(0) }; WRITES_MAX])
    }

    fn at(&self, i: usize) -> &AtomicU32 {
        &self.0[i]
    }
}

impl Default for Tickets {
    fn default() -> Self {
        Self::new()
    }
}

/// A ticket's states.
const T_WAITING: u32 = 0;
const T_TAKEN: u32 = 1;
const T_MADE: u32 = 2;
const T_DROPPED: u32 = 3;
const EPOCH_MASK: u32 = 0x3fff_ffff;

/// The one-shot requests, each in a slot of its own and never merged: a hit and Link's air peak reset.
const ONE_SHOT: WriteKinds =
    WriteKinds(WriteKinds::DAMAGE.bits() | WriteKinds::AIR_PEAK.bits() | WriteKinds::SOUND.bits());

/// The table the site reads: its header and entries exactly the C's `WriteTable { u32 n, epoch; WriteEntry e[]; }`
/// (sorted by actor, for the site's binary search), with room for every pending write, then the tickets (which only
/// the Rust side reads: the lifted C hands the table back to [`site_writes`] whole).
#[repr(C)]
#[derive(Debug)]
pub struct WriteTable {
    /// Entries in use.
    pub n: u32,
    /// The epoch its tickets were armed for.
    pub epoch: u32,
    /// The entries (the first `n`).
    pub e: [WriteEntry; WRITES_MAX],
    tickets: &'static Tickets,
}

const _: () = {
    use core::mem::offset_of;
    assert!(offset_of!(WriteTable, n) == 0);
    assert!(offset_of!(WriteTable, epoch) == 4);
    assert!(offset_of!(WriteTable, e) == 8);
};

impl WriteTable {
    /// The entries in use.
    #[must_use]
    pub fn entries(&self) -> &[WriteEntry] {
        &self.e[..(self.n as usize).min(WRITES_MAX)]
    }
}

#[derive(Debug, Clone, Copy)]
struct Pending {
    e: WriteEntry,
    used: bool,
    /// The tables it was in without being taken since its latest write (-1: new, not armed yet).
    age: i32,
    /// A hit's [`ActorWrite::tag`] (the main thread's only: the sites never see it).
    tag: u32,
    /// Taken back from the table that held it, for a later write to join (its ticket left dropped, so no site takes
    /// it): armed again in the next table, as a new one is.
    withdrawn: bool,
}

const FREE: Pending = Pending { e: WriteEntry::ZERO, used: false, age: 0, tag: 0, withdrawn: false };

/// Writes made and dropped since the start.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct WriteCounts {
    /// Made by their actors' updates.
    pub made: u32,
    /// Dropped: not taken in time, or not made (the actor another, or a field the game's way refused).
    pub dropped: u32,
}

/// The main thread's queue of writes (slot `i` holds ticket `i`).
pub(crate) struct WriteQueue {
    tickets: &'static Tickets,
    pending: [Pending; WRITES_MAX],
    npending: usize,
    published: bool,
    epoch: u32,
    counts: WriteCounts,
    told_drop: bool,
    /// The last tagged hit a site made (its tag and entry): registered with its actor's life component, it may not be
    /// applied yet (a pause between the two), and [`Self::cancel_hits`] takes it back from there.
    made_hit: Option<(u32, WriteEntry)>,
}

impl WriteQueue {
    pub(crate) const fn new(tickets: &'static Tickets) -> Self {
        Self {
            tickets,
            pending: [FREE; WRITES_MAX],
            npending: 0,
            published: false,
            epoch: 0,
            counts: WriteCounts { made: 0, dropped: 0 },
            told_drop: false,
            made_hit: None,
        }
    }

    pub(crate) fn counts(&self) -> WriteCounts {
        self.counts
    }

    /// Counts the write in slot `i` its site finished (made or dropped there), by its ticket's state; a tagged hit made
    /// is remembered.
    fn count_done(&mut self, i: usize, state: u32) {
        if state == T_DROPPED {
            self.counts.dropped += 1;
        } else {
            self.counts.made += 1;
            let p = &self.pending[i];
            if p.tag != 0 && p.e.what & WriteKinds::DAMAGE.bits() != 0 {
                self.made_hit = Some((p.tag, p.e));
            }
        }
    }

    fn free(&mut self, i: usize) {
        self.pending[i].used = false;
        self.npending -= 1;
    }

    /// The slots the next call can give new writes: free, or done and about to be reaped. A slot waiting for its
    /// actor, or held by a game thread in its update, is not.
    pub(crate) fn room(&self) -> usize {
        (0..WRITES_MAX)
            .filter(|&i| {
                let p = &self.pending[i];
                if !p.used {
                    return true;
                }
                if p.age < 0 || p.withdrawn {
                    return false; // (new last time, or taken back, not armed yet: it waits)
                }
                let s = self.tickets.at(i).load(Ordering::Acquire) & 3;
                s == T_MADE || s == T_DROPPED
            })
            .count()
    }

    /// Takes back the hits tagged `tag` (not 0) still waiting for their actor (not armed yet, or published and not
    /// taken), whatever the actor and wherever it is now: dropped with a compare-and-swap, so a site that loads its
    /// table late cannot take one after. The tag's hit a site made and the game has not applied yet (a pause between
    /// the two holds it) is refused when the game applies it ([`unregister_hit`]). A hit a game thread holds (taken)
    /// is in its update now, and is left to it; other tags' hits are left. The count taken back.
    pub(crate) fn cancel_hits(&mut self, tag: u32) -> usize {
        if tag == 0 {
            return 0;
        }
        let mut n = 0;
        // (made and not applied yet: its site registered it, and a pause holds it there. Only the newest tagged hit
        // made: the ones made since the last reap (one update's), else the last reaped. Made by another tag too, it is
        // not known whose the calculator holds, and none is taken back)
        let mut newest: Vec<(u32, WriteEntry)> = (0..WRITES_MAX)
            .filter(|&i| {
                let p = &self.pending[i];
                p.used
                    && p.tag != 0
                    && p.e.what & WriteKinds::DAMAGE.bits() != 0
                    && p.age >= 0
                    && self.tickets.at(i).load(Ordering::Acquire) & 3 == T_MADE
            })
            .map(|i| (self.pending[i].tag, self.pending[i].e))
            .collect();
        if newest.is_empty() {
            newest.extend(self.made_hit);
        }
        if let Some(&(_, e)) = newest.first()
            && newest.iter().all(|&(t, _)| t == tag)
            && unregister_hit(&e)
        {
            self.made_hit = None;
            n += 1;
        }
        for i in 0..WRITES_MAX {
            let p = &self.pending[i];
            if !p.used || p.tag != tag || p.e.what & WriteKinds::DAMAGE.bits() == 0 {
                continue;
            }
            if p.age < 0 {
                // (new: no table holds its ticket yet)
                self.free(i);
                n += 1;
                continue;
            }
            let ticket = self.tickets.at(i);
            let want = (self.epoch << 2) | T_WAITING;
            if ticket.compare_exchange(want, (self.epoch << 2) | T_DROPPED, Ordering::AcqRel, Ordering::Acquire).is_ok()
            {
                self.counts.dropped += 1;
                self.free(i);
                n += 1;
            }
        }
        n
    }

    /// Reaps what the last table's sites did: made, dropped by its site, being made, or still waiting (kept for a few
    /// frames, then dropped with a compare-and-swap, so that a site that loads it late cannot take it after).
    fn reap(&mut self) {
        for i in 0..WRITES_MAX {
            let p = &mut self.pending[i];
            if !p.used || p.age < 0 || p.withdrawn {
                continue; // (not armed yet: its table could not be made last time, or it was taken back for a write)
            }
            let ticket = self.tickets.at(i);
            let s = ticket.load(Ordering::Acquire);
            if s & 3 == T_TAKEN {
                continue; // (the worker still owns this ticket: never recycled under its game call)
            }
            if s >> 2 == self.epoch && s & 3 == T_WAITING {
                p.age += 1;
                if p.age < WRITE_FRAMES {
                    continue;
                }
                match ticket.compare_exchange(s, (self.epoch << 2) | T_DROPPED, Ordering::AcqRel, Ordering::Acquire) {
                    Ok(_) => {
                        if !self.told_drop {
                            self.told_drop = true;
                            host_sys::log::info(&format!(
                                "actors: a write was not taken by its actor within {WRITE_FRAMES} frames (frozen out \
                                 of range, or gone): dropped"
                            ));
                        }
                        self.counts.dropped += 1;
                    }
                    Err(now) if now & 3 == T_TAKEN => continue,
                    Err(now) => self.count_done(i, now & 3),
                }
            } else {
                self.count_done(i, s & 3);
            }
            self.free(i);
        }
    }

    /// The frame's writes queued and the pending ones published again: see [`super::writes`]. `publish` puts a table
    /// up (`None`: takes it back) and says whether it did.
    pub(crate) fn writes(
        &mut self,
        list: &ActorList,
        features: Features,
        w: &[ActorWrite],
        publish: &mut dyn FnMut(Option<Box<WriteTable>>) -> bool,
    ) -> usize {
        if w.is_empty() && self.npending == 0 {
            return 0;
        }
        self.reap();
        let queued = w.iter().filter(|w| self.queue(list, features, w)).count();
        if self.npending == 0 {
            self.unpublish(publish);
            return queued;
        }
        let was = self.epoch;
        self.epoch = (self.epoch + 1) & EPOCH_MASK;
        if self.epoch == 0 {
            self.epoch = 1;
        }
        let mut t =
            Box::new(WriteTable { n: 0, epoch: self.epoch, e: [WriteEntry::ZERO; WRITES_MAX], tickets: self.tickets });
        let mut n = 0;
        for i in 0..WRITES_MAX {
            if !self.pending[i].used {
                continue;
            }
            let ticket = self.tickets.at(i);
            if self.pending[i].age >= 0 && ticket.load(Ordering::Acquire) & 3 == T_TAKEN {
                continue;
            }
            if self.pending[i].age < 0 || self.pending[i].withdrawn {
                // (new, or taken back from its table: no site holds a table with this ticket in this epoch. Its frames
                // count from now: a write joined in this frame waits as long as a hit of this frame does, so the hit is
                // never made without it)
                let p = &mut self.pending[i];
                p.age = 0;
                p.withdrawn = false;
                ticket.store((self.epoch << 2) | T_WAITING, Ordering::Release);
            } else if let Err(now) = ticket.compare_exchange(
                (was << 2) | T_WAITING,
                (self.epoch << 2) | T_WAITING,
                Ordering::AcqRel,
                Ordering::Acquire,
            ) {
                // (handed on, unless a site took it since the look above)
                if now & 3 == T_TAKEN {
                    continue;
                }
                self.count_done(i, now & 3);
                self.free(i);
                continue;
            }
            t.e[n] = self.pending[i].e;
            n += 1;
        }
        // (an actor's setter before its hits and resets: [`take_writes`] leaves its hits when it cannot take a life)
        t.e[..n].sort_by_key(|e| (e.actor, WriteKinds(e.what).intersects(ONE_SHOT)));
        t.n = u32::try_from(n).expect("at most WRITES_MAX");
        if n == 0 {
            // (every one taken since the look above)
            self.unpublish(publish);
            return queued;
        }
        if publish(Some(t)) {
            self.published = true;
        }
        queued
    }

    fn unpublish(&mut self, publish: &mut dyn FnMut(Option<Box<WriteTable>>) -> bool) {
        if self.published {
            publish(None);
        }
        self.published = false;
    }

    /// One write resolved to its actor now (by its handle in the list, or the address host code holds: a GameActor
    /// there now) and merged into a pending write of the same actor (the later field wins), taken back first from a
    /// published table that holds it; one a site took is its update's, and the write gets its own: whether it was
    /// queued.
    fn queue(&mut self, list: &ActorList, features: Features, w: &ActorWrite) -> bool {
        let what = w.kinds();
        if what.is_empty() {
            return false;
        }
        let address = match w.target {
            WriteTarget::Listed(h) => list.find(h).map(|a| a.address),
            WriteTarget::Address(a) => (a != 0 && a & 7 == 0 && has_actor_vtable(a)).then_some(a),
        };
        let Some(address) = address else { return false };
        let Some(components) = ptr(address, layout::COMPONENTS) else { return false };
        // (a sound: alone, of a listed actor, a script's)
        if what.contains(WriteKinds::SOUND)
            && (what != WriteKinds::SOUND || !matches!(w.target, WriteTarget::Listed(_)) || w.sound.is_none())
        {
            return false;
        }
        // (Link's air peak: alone, by his address only, host code's that holds him)
        if what.contains(WriteKinds::AIR_PEAK)
            && (what != WriteKinds::AIR_PEAK || !matches!(w.target, WriteTarget::Address(_)))
        {
            return false;
        }
        let mut source = None;
        if let Some(hit) = w.damage {
            // (a hit alone, in range, of a listed actor that can take one, from a live listed source; or Link's own
            // defeat, `player.kill`: by his address, from himself, while his life is above 0)
            if what != WriteKinds::DAMAGE || !(1..=layout::DAMAGE_MAX).contains(&hit.amount) {
                return false;
            }
            match w.target {
                WriteTarget::Listed(h) => {
                    let Some(src) = list.find(hit.source) else { return false };
                    let Some(src_components) = ptr(src.address, layout::COMPONENTS) else { return false };
                    if !list.can_write(h, WriteKinds::DAMAGE, features) {
                        return false;
                    }
                    source = Some((src.address, src_components));
                }
                WriteTarget::Address(a) => {
                    if !link_can_fall(a, features) {
                        return false;
                    }
                    source = Some((address, components));
                }
            }
        }
        let life = ptr(components, layout::LIFE_COMPONENT).unwrap_or(0);
        // (a hit, an air peak reset and a sound each in a slot of its own, with its own ticket: never merged into
        //  another write, so none waits on another field's success. One a published table holds is taken back from it
        //  first: its waiting ticket compare-and-swapped to dropped, as a site takes one, so the actor's update never
        //  makes that table's entry without this field, until the next table is up, and the field is lost. A site that
        //  took it first wins: that one is its update's)
        let (tickets, epoch) = (self.tickets, self.epoch);
        let mergeable = |i: usize, p: &Pending| {
            p.used
                && !(WriteKinds(p.e.what) | what).intersects(ONE_SHOT)
                && p.e.actor == address
                && p.e.components == components
                && (p.age < 0
                    || p.withdrawn
                    || tickets
                        .at(i)
                        .compare_exchange(
                            (epoch << 2) | T_WAITING,
                            (epoch << 2) | T_DROPPED,
                            Ordering::AcqRel,
                            Ordering::Acquire,
                        )
                        .is_ok())
        };
        let slot = match (0..WRITES_MAX).find(|&i| mergeable(i, &self.pending[i])) {
            Some(i) => {
                let p = &mut self.pending[i];
                p.withdrawn = p.age >= 0;
                i
            }
            None => {
                // (WRITES_MAX pending: the API limits a frame's writes below it)
                let Some(i) = self.pending.iter().position(|p| !p.used) else { return false };
                self.pending[i] = Pending {
                    e: WriteEntry {
                        actor: address,
                        components,
                        life,
                        ticket: u32::try_from(i).expect("at most WRITES_MAX"),
                        ..WriteEntry::ZERO
                    },
                    used: true,
                    age: -1,
                    // (a hit is never merged: its slot is its own, and so is its tag)
                    tag: w.tag,
                    withdrawn: false,
                };
                self.npending += 1;
                i
            }
        };
        let e = &mut self.pending[slot].e;
        e.what |= what.bits();
        if w.pos.is_some() {
            // (how the position is set is the latest position write's: an ordinary move after an exact one is a move)
            e.what = (e.what & !WriteKinds::EXACT.bits()) | (what.bits() & WriteKinds::EXACT.bits());
        }
        if let Some(v) = w.life {
            e.value = v;
        }
        if let (Some(hit), Some((src, src_components))) = (w.damage, source) {
            e.damage = hit.amount;
            e.damage_source = src;
            e.damage_source_components = src_components;
        }
        if let Some(v) = w.pos {
            e.pos = v;
        }
        if let Some(v) = w.rot {
            e.rot = v;
        }
        if let Some(v) = w.vel {
            e.vel = v;
        }
        if let Some(v) = w.shown {
            e.shown = i32::from(v);
        }
        if let Some(k) = w.sound {
            e.sound = k.text;
            e.sound_index = k.index;
        }
        true
    }
}

impl ActorList {
    /// Whether the listed actor can take that write now (`game_actor_can_write`): it is in the list and a GameActor;
    /// for life (and a hit) it has a life component with a life above 0 and a maximum (a defeated actor is the
    /// game's), and it is not Link (his life is `player.set`'s, the game's own flag); for a sound a sound user, and not
    /// Link (his sounds are read, not played); for position and rotation a character controller, or a main rigid body
    /// and a rotation and position read this poll (the body's transform is set whole); for velocity a controller or a
    /// main rigid body; for shown a model controller.
    #[must_use]
    pub fn can_write(&self, handle: Handle, what: WriteKinds, features: Features) -> bool {
        let Some(a) = self.find(handle) else { return false };
        if what.is_empty()
            || !WriteKinds::ALL.contains(what)
            || what.contains(WriteKinds::AIR_PEAK)
            || !has_actor_vtable(a.address)
        {
            return false;
        }
        let lives = matches!((a.life, a.max_life), (Some(l), Some(m)) if l >= 1 && m >= 1) && a.type_name != "Player";
        if what.contains(WriteKinds::DAMAGE) && !(features.contains(Features::DAMAGE) && lives) {
            return false;
        }
        if what.contains(WriteKinds::LIFE) && !(features.contains(Features::WRITE_LIFE) && lives) {
            return false;
        }
        let controller = super::controller(a.address);
        let body = super::body(a.address);
        // (a rigid body's transform is set whole, the half not written from the body's own: only for an actor whose
        // rotation and position this poll read)
        let whole = a.pos.is_some() && a.rot.is_some() && super::has(Location::actors_bodySetTransform);
        if what.contains(WriteKinds::POS)
            && !(features.contains(Features::WRITE_POS) && (controller.is_some() || (body.is_some() && whole)))
        {
            return false;
        }
        if what.contains(WriteKinds::EXACT)
            && !(what.contains(WriteKinds::POS) && features.contains(Features::WRITE_POS_EXACT) && controller.is_some())
        {
            return false;
        }
        let turner = turner(a.address);
        if what.contains(WriteKinds::ROT)
            && !(features.contains(Features::WRITE_ROT)
                && (turner.is_some() || (controller.is_none() && body.is_some() && whole)))
        {
            return false;
        }
        let mover = super::controller_with(a.address, layout::CCT_SET_VELOCITY_SLOT, Location::actors_cctSetVelocity);
        let body_vel = controller.is_none() && body.is_some() && super::has(Location::actors_bodySetVelocity);
        let vel_ok = features.contains(Features::WRITE_VEL) && (mover.is_some() || body_vel);
        if what.contains(WriteKinds::VEL) && !vel_ok {
            return false;
        }
        if what.contains(WriteKinds::SHOWN)
            && !(features.contains(Features::WRITE_SHOWN) && super::model(a.address).is_some())
        {
            return false;
        }
        if what.contains(WriteKinds::SOUND)
            && !(features.contains(Features::SOUND)
                && a.type_name != "Player"
                && crate::sounds::user_of(a.address).is_some())
        {
            return false;
        }
        true
    }
}

// ---- the site: the actor entering its frame, while a table is published ----

/// The site `actors.write`'s work (`hos_actor_writes`, the inline C's call): the writes of the table for `actor`, each
/// taken by its ticket and made the game's own way on this thread. (`longshot-game` exports `hos_actor_writes` around
/// this, with the table the lifted code hands it.)
pub fn site_writes(g: &mut GuestCtx<'_>, table: &WriteTable, actor: u64) {
    take_writes(table, actor, |_| true, |e| make(g, e, actor));
}

/// The writes of the table for `actor` that `wanted` names, each taken by its ticket and handed to `make` (`false`:
/// dropped). The actor's setter comes first (the table's order): one that sets its life and this update cannot take
/// (taken back by the main thread for a later write to join it, handed on to a newer table, or made already) leaves
/// the actor's hits of this table, so a hit is made at or after the update that takes the life it was queued to lower,
/// never before (later when its ticket is handed on to the next table after the setter was taken here, within its own
/// three frames). A setter of other fields holds back no hit: they do not change what a hit does. Each hit still has
/// its own ticket: a hit is taken back alone. An air peak reset follows no setter: it is made at the update it
/// reaches, as it was asked for that one.
fn take_writes(
    table: &WriteTable,
    actor: u64,
    wanted: impl Fn(&WriteEntry) -> bool,
    mut make: impl FnMut(&WriteEntry) -> bool,
) {
    let entries = table.entries();
    let lo = entries.partition_point(|e| e.actor < actor);
    let mut life_left = false;
    for e in entries[lo..].iter().take_while(|e| e.actor == actor) {
        let what = WriteKinds(e.what);
        if !wanted(e) || (what.intersects(WriteKinds::DAMAGE) && life_left) {
            continue;
        }
        let Some(ticket) = table.tickets.0.get(e.ticket as usize) else { continue };
        let want = (table.epoch << 2) | T_WAITING;
        if ticket.compare_exchange(want, (table.epoch << 2) | T_TAKEN, Ordering::AcqRel, Ordering::Relaxed).is_err() {
            life_left |= what.contains(WriteKinds::LIFE);
            continue;
        }
        let ok = make(e);
        ticket.store((table.epoch << 2) | if ok { T_MADE } else { T_DROPPED }, Ordering::Release);
    }
}

/// The site `actors.write` as a fake game reaches it (the feature `fake`): the writes of the table for `actor` (with
/// `only`, just those of exactly those kinds: the others are left for an update that never takes them), each taken by
/// its ticket and handed to `made`, the fake game's own way of making it (`false`: dropped).
#[cfg(feature = "fake")]
pub fn fake_site_writes(
    table: &WriteTable,
    actor: u64,
    only: Option<WriteKinds>,
    made: &mut dyn FnMut(&WriteEntry) -> bool,
) {
    take_writes(
        table,
        actor,
        |e| only.is_none_or(|k| e.what == k.bits()),
        |e| has_actor_vtable(actor) && ptr(actor, layout::COMPONENTS) == Some(e.components) && made(e),
    );
}

/// One write made: when it is still the actor it was queued for (its class, and its components where they were:
/// another actor in a deleted one's memory has others), each field the game's own way; made when every field asked
/// for was.
fn make(g: &mut GuestCtx<'_>, e: &WriteEntry, actor: u64) -> bool {
    let what = WriteKinds(e.what);
    let mut ok = has_actor_vtable(actor) && ptr(actor, layout::COMPONENTS) == Some(e.components);
    if ok && what.contains(WriteKinds::LIFE) {
        ok = write_life(e);
    }
    if ok && what.contains(WriteKinds::POS) {
        ok = write_pos(g, e);
    }
    if ok && what.contains(WriteKinds::ROT) {
        ok = write_rot(g, e);
    }
    if ok && what.contains(WriteKinds::VEL) {
        ok = write_vel(g, e);
    }
    if ok && what.contains(WriteKinds::SHOWN) {
        ok = write_shown(e);
    }
    if ok && what.contains(WriteKinds::DAMAGE) {
        ok = write_damage(g, e);
    }
    if ok && what.contains(WriteKinds::AIR_PEAK) {
        ok = crate::player::reset_air_peak_of(actor);
    }
    if ok && what.contains(WriteKinds::SOUND) {
        ok = crate::sounds::play(g, actor, crate::sounds::Key { text: e.sound, index: e.sound_index });
    }
    ok
}

/// Whether `address` is Link now and can take his own defeat (`player.kill`): the hits and life read in this build, and
/// his life above 0 (a defeated Link is the game's).
fn link_can_fall(address: u64, features: Features) -> bool {
    features.contains(Features::DAMAGE | Features::LIFE)
        && crate::player::actor() == Some(address)
        && crate::actors::life_now(address).is_some_and(|l| l >= 1)
}

/// The life, held to the maximum now, with a compare-and-swap as the game's own writes of it.
fn write_life(e: &WriteEntry) -> bool {
    let Some(lc) = ptr(e.components, layout::LIFE_COMPONENT).filter(|&lc| lc == e.life) else { return false };
    let (Some(at), Some(maxp)) = (ptr(lc, layout::LIFE_CURRENT), ptr(lc, layout::LIFE_MAX)) else { return false };
    let Some(max) = layout::LIFE_PARAM_VALUE.read(maxp).filter(|&m| m >= 1) else { return false };
    let Some(addr) = layout::LIFE_PARAM_VALUE.addr(at) else { return false };
    let cell = GuestPtr::<u32>::new(addr);
    // (1 to the actor's most: 0 would be a defeat, the game's to make; the API refused it only when it knew the most)
    let v = e.value.clamp(1, max).cast_unsigned();
    let Ok(mut old) = cell.load_atomic() else { return false };
    while old != v {
        match cell.compare_exchange(old, v) {
            Ok(Ok(_)) => break,
            Ok(Err(now)) => old = now,
            Err(_) => return false,
        }
    }
    host_sys::mem::mark(addr, 4);
    true
}

/// Floats below the caller's stack (at most 16, the rest of 64 bytes zeroed), as game_call's callers put what a
/// function reads through a pointer: its address.
fn below_stack(g: &GuestCtx<'_>, v: &[f32]) -> Option<u64> {
    if v.len() > layout::BELOW_STACK_SIZE / 4 {
        return None;
    }
    let arg = g.sp().checked_sub(layout::BELOW_STACK)? & !0xf;
    let mut buf = [0u8; layout::BELOW_STACK_SIZE];
    put_floats(&mut buf, v);
    mem::write_bytes(arg, 0, &buf).then_some(arg)
}

/// A rigid body's transform, set whole through its setter (it takes the body's lock): rot and pos, a 3x4 by rows.
fn write_body(g: &mut GuestCtx<'_>, body: u64, rot: &[f32; 9], pos: &[f32; 3]) -> bool {
    let m = [rot[0], rot[1], rot[2], pos[0], rot[3], rot[4], rot[5], pos[1], rot[6], rot[7], rot[8], pos[2]];
    let Some(arg) = below_stack(g, &m) else { return false };
    call::actors::body_set_transform(g, body, arg).is_ok()
}

/// The body's own transform now (`layout::BODY_TRANSFORM`): its rotation and its position, each checked alone (a
/// write keeps one and replaces the other). Not the actor's copy (`layout::POS`, `layout::ROT`): it takes the body's
/// transform an update after the body does, so at the update after a write it still holds the one from before, and the
/// half a second write filled from it would put the first write's back.
fn body_transform(body: u64) -> Option<[f32; 12]> {
    floats(body, layout::BODY_TRANSFORM)
}

/// The rotation of a body's transform ([`body_transform`]), when it is one.
fn body_rot(m: &[f32; 12]) -> Option<[f32; 9]> {
    Some([m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10]]).filter(is_rotation)
}

/// The position of a body's transform ([`body_transform`]), when finite and within 1,000 km.
fn body_pos(m: &[f32; 12]) -> Option<[f32; 3]> {
    Some([m[3], m[7], m[11]]).filter(|p| finite_within(p, 1e6))
}

/// The actor's character controller when its class turns it with the game's method (OneShotCctChangeRotation's).
fn turner(actor: u64) -> Option<u64> {
    super::controller_with(actor, layout::CCT_CHANGE_ROTATION_SLOT, Location::actors_cctChangeRotation)
}

/// The controller moved by its own method, called on this thread (the Debug tab's flight calls it so); without one,
/// the main rigid body's transform with its own rotation now, or with the rotation of the same write (one call, made
/// by [`write_rot`]).
fn write_pos(g: &mut GuestCtx<'_>, e: &WriteEntry) -> bool {
    if WriteKinds(e.what).contains(WriteKinds::EXACT) {
        let Some(arg) = below_stack(g, &[e.pos[0], e.pos[1], e.pos[2], 0.0]) else { return false };
        return call::actors::set_position_direct(g, e.actor, arg).is_ok();
    }
    if let Some(c) = super::controller(e.actor) {
        let Some(arg) = below_stack(g, &[e.pos[0], e.pos[1], e.pos[2], 0.0]) else { return false };
        return call::actors::cct_change_position(g, c, arg).is_ok();
    }
    let Some(body) = super::body(e.actor) else { return false };
    if WriteKinds(e.what).contains(WriteKinds::ROT) && turner(e.actor).is_none() {
        return true; // (turned in the same write, through the body: write_rot sets both)
    }
    let Some(rot) = body_transform(body).as_ref().and_then(body_rot) else { return false };
    write_body(g, body, &rot, &e.pos)
}

/// The controller's rotation method (OneShotCctChangeRotation's); without a controller, the body's transform with its
/// own position now, or with the position of the same write.
fn write_rot(g: &mut GuestCtx<'_>, e: &WriteEntry) -> bool {
    if let Some(t) = turner(e.actor) {
        let Some(arg) = below_stack(g, &e.rot) else { return false };
        return call::actors::cct_change_rotation(g, t, arg).is_ok();
    }
    if super::controller(e.actor).is_some() {
        return false; // (a controller of another class: not set)
    }
    let Some(body) = super::body(e.actor) else { return false };
    let pos = if WriteKinds(e.what).contains(WriteKinds::POS) {
        e.pos // (moved in the same write: where it went, and nothing of the body's read)
    } else {
        let Some(now) = body_transform(body).as_ref().and_then(body_pos) else { return false };
        now
    };
    write_body(g, body, &e.rot, &pos)
}

/// The controller's velocity method (ExecutePhysicsCctSetLinearVelocityMps's), or the main rigid body's setter
/// (OneShotPhysicsRigidBodySetVelocityMps's) for an actor without a controller.
fn write_vel(g: &mut GuestCtx<'_>, e: &WriteEntry) -> bool {
    let v = [e.vel[0], e.vel[1], e.vel[2], 0.0];
    let mover = super::controller_with(e.actor, layout::CCT_SET_VELOCITY_SLOT, Location::actors_cctSetVelocity);
    if let Some(m) = mover {
        let Some(arg) = below_stack(g, &v) else { return false };
        return call::actors::cct_set_velocity(g, m, arg).is_ok();
    }
    if super::controller(e.actor).is_some() {
        return false;
    }
    let Some(body) = super::body(e.actor) else { return false };
    let Some(arg) = below_stack(g, &v) else { return false };
    call::actors::body_set_velocity(g, body, arg).is_ok()
}

/// Shown, as OneShotSetModelVisible sets it: the model controller's byte, and its change bit when it changed.
fn write_shown(e: &WriteEntry) -> bool {
    let Some(model) = super::model(e.actor) else { return false };
    let (Some(b), Some(d)) = (layout::MODEL_SHOWN.addr(model), layout::MODEL_DIRTY.addr(model)) else { return false };
    let (byte, dirty) = (GuestPtr::<u8>::new(b), GuestPtr::<u32>::new(d));
    // (both readable, the change word aligned, before anything is written)
    let (Ok(now), Ok(_)) = (byte.load_atomic(), dirty.load_atomic()) else { return false };
    let v = u8::from(e.shown != 0);
    if now == v {
        return true;
    }
    byte.store_atomic(v).is_ok() && dirty.fetch_or(layout::MODEL_DIRTY_SHOWN).is_ok()
}

/// A complete internal hit record, passed synchronously to the game's registrar: type 9 is the internal hit the life
/// component itself uses; attribute 1, credited to a player (flag 1, which also means the registrar needs no collision
/// context in x1). No guest pointer to this stack record escapes the call. The life apply later in this actor's update
/// makes the subtraction and the game's death processing.
fn write_damage(g: &mut GuestCtx<'_>, e: &WriteEntry) -> bool {
    if !(1..=layout::DAMAGE_MAX).contains(&e.damage) {
        return false;
    }
    let Some(arg) = g.sp().checked_sub(layout::BELOW_STACK).map(|a| a & !0xf) else { return false };
    let Some(lc) = ptr(e.components, layout::LIFE_COMPONENT).filter(|&lc| lc == e.life) else { return false };
    let life_vtable = Location::rules_lifeVtable.addr();
    let ok = e.damage_source != 0
        && has_actor_vtable(e.damage_source)
        && ptr(e.damage_source, layout::COMPONENTS) == Some(e.damage_source_components)
        && life_now(e.actor).is_some_and(|l| l >= 1)
        && life_vtable != 0
        && ptr_at(lc, layout::LIFE_VTABLE.offset()) == Some(life_vtable)
        && ptr(lc, layout::INTERNAL_DAMAGE_OWNER) == Some(e.actor)
        && mem::at(lc, layout::INTERNAL_DAMAGE, layout::INTERNAL_DAMAGE_SIZE).is_some();
    if !ok {
        return false;
    }
    let mut record = [0u8; layout::HIT_RECORD_SIZE];
    let mut put = |at: usize, v: u32| record[at..at + 4].copy_from_slice(&v.to_le_bytes());
    put(layout::HIT_RECORD_DAMAGE, e.damage.cast_unsigned());
    put(layout::HIT_RECORD_TYPE, layout::HIT_TYPE_INTERNAL);
    put(layout::HIT_RECORD_ATTRIBUTE, 1);
    put(layout::HIT_RECORD_FROM_PLAYER, 1);
    if !mem::write_bytes(arg, 0, &record) {
        return false;
    }
    call::actors::register_damage(g, lc + layout::INTERNAL_DAMAGE, arg).is_ok()
}

/// A stopped mod's hit the game holds (registered, not applied yet): the life component it is held in and its amount,
/// refused when the life apply makes it ([`refuse_held_hit`]). 0: none.
static HELD_LIFE: AtomicU64 = AtomicU64::new(0);
static HELD_HIT: AtomicU32 = AtomicU32::new(0);

/// A hit `e` made (registered with the life component's internal damage calculator) and not applied yet, taken back:
/// refused when the life apply makes it. Only while it is still the actor and the life component it was made on, and
/// the calculator still holds a hit of its amount (0 there once applied).
fn unregister_hit(e: &WriteEntry) -> bool {
    if !(1..=layout::DAMAGE_MAX).contains(&e.damage) || !has_actor_vtable(e.actor) {
        return false;
    }
    if ptr(e.actor, layout::COMPONENTS) != Some(e.components) {
        return false;
    }
    let Some(lc) = ptr(e.components, layout::LIFE_COMPONENT).filter(|&lc| lc == e.life) else { return false };
    let life_vtable = Location::rules_lifeVtable.addr();
    if life_vtable == 0
        || ptr_at(lc, layout::LIFE_VTABLE.offset()) != Some(life_vtable)
        || ptr(lc, layout::INTERNAL_DAMAGE_OWNER) != Some(e.actor)
    {
        return false;
    }
    let amount = e.damage.cast_unsigned();
    if layout::INTERNAL_DAMAGE_HIT.read(lc) != Some(amount) {
        return false;
    }
    HELD_HIT.store(amount, Ordering::Release);
    HELD_LIFE.store(lc, Ordering::Release);
    true
}

/// A held hit recorded as [`unregister_hit`] records one, for the life hit site's tests.
#[cfg(test)]
pub(crate) fn hold_hit_for_test(life: u64, hit: u32) {
    HELD_HIT.store(hit, Ordering::Release);
    HELD_LIFE.store(life, Ordering::Release);
}

/// At the damage's write of a life (`player.lifeHit`, on the actor's thread): whether this hit (`life` the life
/// component, `hit` the whole hit as the game made it) is the held one taken back. Once: it is spent. (A hit taken back
/// and never made, the actor gone, is refused at most once later on the same component, at a hit of the same amount:
/// another `player.kill`'s, which is made again.)
pub fn refuse_held_hit(life: u64, hit: u32) -> bool {
    life != 0
        && HELD_LIFE.load(Ordering::Acquire) == life
        && HELD_HIT.load(Ordering::Acquire) == hit
        && HELD_LIFE.compare_exchange(life, 0, Ordering::AcqRel, Ordering::Relaxed).is_ok()
}

#[cfg(test)]
mod tests {
    use super::super::testing::*;
    use super::super::{SeenSets, features};
    use super::*;
    use host_sys::fake;

    /// A list holding the actors 0.. given, polled once.
    fn listed(actors: &[u64]) -> ActorList {
        let seen = Box::new(SeenSets::new());
        for &k in actors {
            seen.record(actor(k));
        }
        let mut list = ActorList::new();
        list.poll(&seen, features(), 1);
        list
    }

    /// The tables a queue published, `None` for a take back.
    #[derive(Default)]
    struct Published(Vec<Option<Box<WriteTable>>>);

    impl Published {
        fn last(&self) -> &WriteTable {
            self.0.last().and_then(|t| t.as_deref()).expect("a table up")
        }
    }

    fn queue() -> WriteQueue {
        WriteQueue::new(Box::leak(Box::new(Tickets::new())))
    }

    fn life_write(id: u32, life: i32) -> ActorWrite {
        ActorWrite { life: Some(life), ..ActorWrite::new(WriteTarget::Listed(Handle { id, generation: 1 })) }
    }

    fn site(table: &WriteTable, actor: u64) {
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = MISC + 0xf_0000;
        site_writes(&mut GuestCtx::new(&mut raw), table, actor);
    }

    #[test]
    fn an_exact_position_is_its_own_kind_and_only_with_a_position() {
        let h = Handle { id: 1, generation: 1 };
        let exact = ActorWrite { pos: Some([1.0, 2.0, 3.0]), exact: true, ..ActorWrite::new(WriteTarget::Listed(h)) };
        assert_eq!(exact.kinds(), WriteKinds::POS | WriteKinds::EXACT);
        let alone = ActorWrite { exact: true, ..ActorWrite::new(WriteTarget::Listed(h)) };
        assert!(alone.kinds().is_empty(), "exact without a position is nothing");
        let moved = ActorWrite { pos: Some([1.0, 2.0, 3.0]), ..ActorWrite::new(WriteTarget::Listed(h)) };
        assert_eq!(moved.kinds(), WriteKinds::POS, "left out: the controller's move");
    }

    #[test]
    fn a_life_write_is_made_at_its_actors_update_held_to_the_maximum() {
        world();
        put_actor(0, 1);
        put_life(0, "Enemy_Keese", 2, 8);
        let list = listed(&[0]);
        assert!(list.can_write(Handle { id: 1, generation: 1 }, WriteKinds::LIFE, features()));
        let mut q = queue();
        let mut published = Published::default();
        assert_eq!(
            q.writes(&list, features(), &[life_write(1, 99)], &mut |t| {
                published.0.push(t);
                true
            }),
            1
        );
        let t = published.last();
        assert_eq!((t.n, t.epoch), (1, 1));
        assert_eq!(t.entries()[0].actor, actor(0));
        site(t, actor(1));
        assert_eq!(life_now(actor(0)), Some(2), "another actor's update takes nothing");
        site(t, actor(0));
        assert_eq!(life_now(actor(0)), Some(8), "held to the maximum");
        site(t, actor(0));
        // the next frame reaps it: made, nothing pending, the table taken back
        assert_eq!(
            q.writes(&list, features(), &[], &mut |t| {
                published.0.push(t);
                true
            }),
            0
        );
        assert_eq!(q.counts(), WriteCounts { made: 1, dropped: 0 });
        assert!(published.0.last().unwrap().is_none(), "taken back");
        assert_eq!(q.writes(&list, features(), &[], &mut |_| panic!("nothing to do")), 0);
    }

    #[test]
    fn link_is_never_written_and_a_defeated_actor_is_the_games() {
        world();
        put_actor(0, 1);
        put_life(0, "Player", 12, 12);
        put_actor(1, 2);
        put_life(1, "Enemy_Keese", 0, 4);
        let list = listed(&[0, 1]);
        assert!(!list.can_write(Handle { id: 1, generation: 1 }, WriteKinds::LIFE, features()));
        assert!(!list.can_write(Handle { id: 2, generation: 1 }, WriteKinds::LIFE, features()));
        assert!(!list.can_write(Handle { id: 2, generation: 1 }, WriteKinds::NONE, features()));
    }

    #[test]
    fn links_air_peak_is_set_to_his_y_at_his_update_and_only_by_his_address() {
        // (his life component: the life components' class, its internal damage calculator's actor him, a peak; his
        //  player object, its actor him: where his fall start is kept)
        let player = link_with_air_peak();
        let list = listed(&[0]);
        let h = Handle { id: 1, generation: 1 };
        assert!(!list.can_write(h, WriteKinds::AIR_PEAK, features()), "never a listed actor's");
        let mut q = queue();
        let mut published = Published::default();
        let by_handle = ActorWrite { air_peak: true, ..ActorWrite::new(WriteTarget::Listed(h)) };
        assert_eq!(q.writes(&list, features(), &[by_handle], &mut |_| true), 0, "not by a handle");
        let w = ActorWrite { air_peak: true, ..ActorWrite::new(WriteTarget::Address(actor(0))) };
        assert_eq!(
            q.writes(&list, features(), &[w], &mut |t| {
                published.0.push(t);
                true
            }),
            1
        );
        assert_eq!(peak_sampled(0), Some(9.0), "nothing before his update");
        site(published.last(), actor(0));
        assert_eq!(peak_sampled(0), Some(2.5), "his y, at his update");
        assert_eq!(host_sys::fake::read(player + 0x18d4, 4), 2.5f32.to_le_bytes(), "and his fall start");
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        assert_eq!(q.counts(), WriteCounts { made: 1, dropped: 0 });
        // (with another field in the same write: refused, a reset is a write of its own)
        let mixed =
            ActorWrite { air_peak: true, pos: Some([0.0; 3]), ..ActorWrite::new(WriteTarget::Address(actor(0))) };
        assert_eq!(q.writes(&list, features(), &[mixed], &mut |_| true), 0);
    }

    /// Link (actor 0) with a life component and a player object the air peak reset can write, his y 2.5, his peak 9.
    fn link_with_air_peak() -> u64 {
        use crate::locations::fake as locations;
        world();
        put_actor(0, 1);
        put_life(0, "Player", 12, 12);
        put_pos(0, [1.0, 2.5, 3.0]);
        let (lc, class) = (life(0), MISC + 0x8000);
        locations::set(Location::rules_lifeVtable, class);
        host_sys::fake::write_u64(lc, class);
        host_sys::fake::write_u64(lc + 0x1340, actor(0));
        host_sys::fake::write_u32(lc + 0x1898, 9.0f32.to_bits());
        let player = MISC + 0xa000;
        host_sys::fake::write_u64(components(0) + 0x358, player);
        host_sys::fake::write_u64(player + 24, actor(0));
        player
    }

    /// His air peak as his update's site samples it (`crate::player::seen`).
    fn peak_sampled(k: u64) -> Option<f32> {
        crate::player::seen(actor(k));
        crate::player::air_peak(actor(k))
    }

    /// Two position writes before the actor's update: how it is set is the latest's (exact then ordinary: a move;
    /// ordinary then exact: exact), and the position the latest's.
    #[test]
    fn the_latest_position_write_says_whether_it_is_exact() {
        link_with_air_peak();
        let list = listed(&[0]);
        let link = WriteTarget::Address(actor(0));
        let exact = ActorWrite { pos: Some([1.0, 2.0, 3.0]), exact: true, ..ActorWrite::new(link) };
        let moved = ActorWrite { pos: Some([4.0, 5.0, 6.0]), ..ActorWrite::new(link) };
        for (writes, want, pos) in [
            ([exact, moved], WriteKinds::POS, [4.0, 5.0, 6.0]),
            ([moved, exact], WriteKinds::POS | WriteKinds::EXACT, [1.0, 2.0, 3.0]),
        ] {
            let mut q = queue();
            let mut published = Published::default();
            assert_eq!(
                q.writes(&list, features(), &writes, &mut |t| {
                    published.0.push(t);
                    true
                }),
                2
            );
            let table = published.0[0].as_deref().unwrap();
            assert_eq!(table.n, 1, "merged into one write");
            let e = table.entries()[0];
            assert_eq!((WriteKinds(e.what), e.pos), (want, pos));
        }
    }

    /// A reset accepted while a move for Link is published, and his update takes the move from that table before the
    /// next frame hands the writes on: the reset is not in the taken entry, it has its own ticket, and the next table
    /// makes it. And a move that cannot be made (no controller here) leaves the reset made: they are separate writes.
    #[test]
    fn an_air_peak_reset_has_its_own_ticket_and_never_joins_a_published_write() {
        link_with_air_peak();
        let list = listed(&[0]);
        let mut q = queue();
        let mut published = Published::default();
        let link = WriteTarget::Address(actor(0));
        let pos = ActorWrite { pos: Some([4.0, 5.0, 6.0]), ..ActorWrite::new(link) };
        assert_eq!(
            q.writes(&list, features(), &[pos], &mut |t| {
                published.0.push(t);
                true
            }),
            1
        );
        // (the next frame's reset accepted, then the move taken from the table published before it)
        let reset = ActorWrite { air_peak: true, ..ActorWrite::new(link) };
        assert!(q.queue(&list, features(), &reset));
        let first = published.0[0].as_deref().unwrap();
        assert_eq!((first.n, WriteKinds(first.entries()[0].what)), (1, WriteKinds::POS), "the move alone");
        site(first, actor(0));
        assert_eq!(peak_sampled(0), Some(9.0), "the move's entry made no reset");
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        let t = published.last();
        assert_eq!((t.n, WriteKinds(t.entries()[0].what)), (1, WriteKinds::AIR_PEAK), "the reset, with its own ticket");
        site(t, actor(0));
        assert_eq!(peak_sampled(0), Some(2.5), "made at his next update");
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        assert_eq!(q.counts(), WriteCounts { made: 1, dropped: 1 }, "the reset made, the move not");
        // (queued in one frame, a move and a reset are two entries, each with its own ticket)
        assert_eq!(
            q.writes(&list, features(), &[pos, reset], &mut |t| {
                published.0.push(t);
                true
            }),
            2
        );
        let t = published.last();
        assert_eq!(t.n, 2, "two entries");
        assert_ne!(t.entries()[0].ticket, t.entries()[1].ticket);
        // (the next frame's move takes that move back from the table; his update reaching the table then still makes
        // the reset it was asked for: a reset follows no setter)
        host_sys::fake::write_u32(life(0) + 0x1898, 9.0f32.to_bits());
        let later = ActorWrite { pos: Some([7.0, 8.0, 9.0]), ..ActorWrite::new(link) };
        assert!(q.queue(&list, features(), &later));
        site(published.last(), actor(0));
        assert_eq!(peak_sampled(0), Some(2.5), "the reset made at that update");
    }

    #[test]
    fn a_write_not_taken_in_three_frames_is_dropped() {
        world();
        put_actor(0, 1);
        put_life(0, "Enemy_Keese", 2, 8);
        let list = listed(&[0]);
        let mut q = queue();
        let mut published = Published::default();
        q.writes(&list, features(), &[life_write(1, 4)], &mut |t| {
            published.0.push(t);
            true
        });
        let first_epoch = published.last().epoch;
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        assert_eq!(published.last().epoch, first_epoch + 1, "handed on in a new table");
        // a site still holding the first table takes nothing: its epoch is the ticket's no longer
        site(published.0[0].as_deref().unwrap(), actor(0));
        assert_eq!(life_now(actor(0)), Some(2));
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        assert_eq!(q.counts(), WriteCounts { made: 0, dropped: 1 });
        assert!(published.0.last().unwrap().is_none());
        assert_eq!(q.room(), WRITES_MAX);
    }

    #[test]
    fn writes_of_one_actor_merge_but_a_hit_stays_alone() {
        world();
        put_actor(0, 1);
        put_life(0, "Enemy_Keese", 2, 8);
        put_actor(1, 2);
        let list = listed(&[0, 1]);
        let mut q = queue();
        let mut published = Published::default();
        let h = Handle { id: 1, generation: 1 };
        let pos = ActorWrite { pos: Some([1.0, 2.0, 3.0]), ..ActorWrite::new(WriteTarget::Listed(h)) };
        let shown = ActorWrite { shown: Some(false), ..ActorWrite::new(WriteTarget::Listed(h)) };
        let three = [pos, life_write(1, 5), shown];
        assert_eq!(
            q.writes(&list, features(), &three, &mut |t| {
                published.0.push(t);
                true
            }),
            3
        );
        let t = published.last();
        assert_eq!(t.n, 1, "one entry");
        let e = t.entries()[0];
        assert_eq!(WriteKinds(e.what), WriteKinds::POS | WriteKinds::LIFE | WriteKinds::SHOWN);
        assert_eq!((e.value, e.pos, e.shown), (5, [1.0, 2.0, 3.0], 0));
        // a hit with another field, or by address, or from a source not listed, is refused
        let hit = Hit { amount: 2, source: Handle { id: 2, generation: 1 } };
        let with_life = ActorWrite { damage: Some(hit), life: Some(1), ..ActorWrite::new(WriteTarget::Listed(h)) };
        let by_address = ActorWrite { damage: Some(hit), ..ActorWrite::new(WriteTarget::Address(actor(0))) };
        let no_source = ActorWrite {
            damage: Some(Hit { amount: 2, source: Handle { id: 9, generation: 1 } }),
            ..ActorWrite::new(WriteTarget::Listed(h))
        };
        assert_eq!(q.writes(&list, features(), &[with_life, by_address, no_source], &mut |_| true), 0);
    }

    #[test]
    fn a_sound_is_a_listed_actors_write_of_its_own_played_at_its_update() {
        world();
        put_actor(0, 1);
        put_actor(1, 2);
        let keys = ["Attention_00".to_owned(), "Notice_00".to_owned()];
        assert!(crate::sounds::fake_user(components(0), MISC + 0x8_0000, &keys));
        let play = 0x8e30_0000;
        crate::locations::fake::set(Location::actors_soundPlay, play);
        let got = std::rc::Rc::new(std::cell::RefCell::new(Vec::new()));
        let g2 = got.clone();
        fake::add_function(play, move |args| {
            g2.borrow_mut().push((args[0], mem::read_ptr(args[1], 0), args[2]));
            host_sys::call::CallResult::default()
        });
        let list = listed(&[0, 1]);
        let handle = |k| {
            (1..=2)
                .map(|id| Handle { id, generation: 1 })
                .find(|&h| list.find(h).map(|a| a.address) == Some(actor(k)))
                .expect("listed")
        };
        let (h0, h1) = (handle(0), handle(1));
        assert!(list.can_write(h0, WriteKinds::SOUND, features()));
        assert!(!list.can_write(h1, WriteKinds::SOUND, features()), "no sound user");
        let key = crate::sounds::key(actor(0), "Notice_00").expect("its key");
        let sound = |h| ActorWrite { sound: Some(key), ..ActorWrite::new(WriteTarget::Listed(h)) };
        // (with another field, or by address, refused; two sounds and a setter of one actor: three entries)
        let with_life = ActorWrite { life: Some(1), ..sound(h0) };
        let by_address = ActorWrite { sound: Some(key), ..ActorWrite::new(WriteTarget::Address(actor(0))) };
        let mut q = queue();
        assert_eq!(q.writes(&list, features(), &[with_life, by_address], &mut |_| true), 0);
        let mut published = Published::default();
        let shown = ActorWrite { shown: Some(false), ..ActorWrite::new(WriteTarget::Listed(h0)) };
        assert_eq!(
            q.writes(&list, features(), &[sound(h0), shown, sound(h0)], &mut |t| {
                published.0.push(t);
                true
            }),
            3
        );
        let t = published.last();
        assert_eq!(t.n, 3, "each sound its own entry");
        let sounds: Vec<_> = t.entries().iter().filter(|e| e.what == WriteKinds::SOUND.bits()).collect();
        assert_eq!(sounds.len(), 2);
        assert!(sounds.iter().all(|e| (e.sound, e.sound_index) == (key.text, 1)));
        site(t, actor(0));
        let object = MISC + 0x8_0000;
        let want = (object, Some(key.text), crate::layout::sounds::PLAY_SOUND_MODE);
        assert_eq!(*got.borrow(), [want, want], "both played at the actor's update, with the table's own text");
        // (Link, with a sound user of his own: his sounds are read, never played)
        put_life(1, "Player", 12, 12);
        assert!(crate::sounds::fake_user(components(1), MISC + 0x9_0000, &keys));
        let list = listed(&[0, 1]);
        let link = (1..=2)
            .map(|id| Handle { id, generation: 1 })
            .find(|&h| list.find(h).map(|a| a.address) == Some(actor(1)))
            .expect("listed");
        assert_eq!(list.find(link).map(|a| a.type_name.as_str()), Some("Player"));
        assert!(!list.can_write(link, WriteKinds::SOUND, features()), "Link");
    }

    #[test]
    fn a_hit_waiting_is_taken_back_by_its_tag_only_but_not_one_being_made() {
        const ACTOR: u64 = 0x10_0000;
        const TAG: u32 = 7;
        let mut q = queue();
        q.epoch = 3;
        let put = |q: &mut WriteQueue, i: usize, what: WriteKinds, tag: u32, age: i32, state: u32| {
            q.pending[i] = Pending {
                e: WriteEntry { actor: ACTOR, what: what.bits(), ..WriteEntry::ZERO },
                used: true,
                age,
                tag,
                withdrawn: false,
            };
            q.npending += 1;
            q.tickets.at(i).store((q.epoch << 2) | state, Ordering::Release);
        };
        // the tag's hits: not armed yet, waiting in the published table, held by a game thread; another mod's hit on
        // the same actor, waiting; an untagged hit; and a write that is not a hit
        put(&mut q, 0, WriteKinds::DAMAGE, TAG, -1, T_WAITING);
        put(&mut q, 1, WriteKinds::DAMAGE, TAG, 0, T_WAITING);
        put(&mut q, 2, WriteKinds::DAMAGE, TAG, 1, T_TAKEN);
        put(&mut q, 3, WriteKinds::DAMAGE, TAG + 1, 0, T_WAITING);
        put(&mut q, 4, WriteKinds::DAMAGE, 0, 0, T_WAITING);
        put(&mut q, 5, WriteKinds::POS, 0, 0, T_WAITING);
        assert_eq!(q.cancel_hits(TAG), 2);
        assert!(!q.pending[0].used && !q.pending[1].used, "the tag's waiting hits are taken back");
        assert_eq!(
            q.tickets.at(1).load(Ordering::Acquire) & 3,
            T_DROPPED,
            "a site loading the table late cannot take it"
        );
        assert!(q.pending[2].used, "the hit being made is its update's");
        assert!(q.pending[3].used, "another tag's hit on the same actor stays");
        assert!(q.pending[4].used && q.pending[5].used, "an untagged hit and a write that is not a hit stay");
        assert_eq!((q.npending, q.counts().dropped), (4, 1));
        assert_eq!(q.cancel_hits(TAG), 0);
        assert_eq!(q.cancel_hits(0), 0, "no tag takes back nothing");
        assert_eq!(q.cancel_hits(TAG + 1), 1, "the other tag's, by its own tag");
    }

    #[test]
    fn a_hit_made_and_not_applied_yet_is_refused_when_applied_by_its_tag() {
        const TAG: u32 = 7;
        const HIT: i32 = 65535;
        world();
        put_actor(0, 1);
        put_life(0, "Player", 64, 64);
        let lc = life(0);
        let life_vtable = 0x8f00_1000;
        crate::locations::fake::set(Location::rules_lifeVtable, life_vtable);
        fake::write_u64(lc + layout::LIFE_VTABLE.offset(), life_vtable);
        fake::write_u64(lc + layout::INTERNAL_DAMAGE_OWNER.offset(), actor(0));
        let held = lc + layout::INTERNAL_DAMAGE_HIT.offset();
        let e = WriteEntry {
            actor: actor(0),
            components: components(0),
            life: lc,
            what: WriteKinds::DAMAGE.bits(),
            damage: HIT,
            ..WriteEntry::ZERO
        };
        let made = |q: &mut WriteQueue, i: usize, tag: u32| {
            q.pending[i] = Pending { e, used: true, age: 0, tag, withdrawn: false };
            q.npending += 1;
            q.tickets.at(i).store((q.epoch << 2) | T_MADE, Ordering::Release);
        };
        // made this update (not reaped yet) and held by a pause: another tag's stop leaves it, its own takes it back
        let mut q = queue();
        made(&mut q, 0, TAG);
        fake::write_u32(held, HIT.cast_unsigned());
        assert_eq!(q.cancel_hits(TAG + 1), 0);
        assert!(!refuse_held_hit(lc, HIT.cast_unsigned()), "nothing taken back");
        assert_eq!(q.cancel_hits(TAG), 1);
        // the life apply's write: another component's hit, or another amount, is the game's; this one is refused once
        assert!(!refuse_held_hit(life(1), HIT.cast_unsigned()));
        assert!(!refuse_held_hit(lc, 4));
        assert!(refuse_held_hit(lc, HIT.cast_unsigned()), "refused");
        assert!(!refuse_held_hit(lc, HIT.cast_unsigned()), "spent");
        // reaped already, still held: remembered as the last tagged hit made
        let mut q = queue();
        q.made_hit = Some((TAG, e));
        fake::write_u32(held, HIT.cast_unsigned());
        assert_eq!(q.cancel_hits(TAG), 1);
        assert!(refuse_held_hit(lc, HIT.cast_unsigned()));
        // applied already (0 there), or something else held: left
        fake::write_u32(held, 0);
        q.made_hit = Some((TAG, e));
        assert_eq!(q.cancel_hits(TAG), 0);
        fake::write_u32(held, 3);
        assert_eq!(q.cancel_hits(TAG), 0);
        assert!(!refuse_held_hit(lc, HIT.cast_unsigned()), "another hit is the game's");
        // another tag's hit made in the same update: which one the calculator holds is not known, so none is taken back
        let mut q = queue();
        made(&mut q, 0, TAG);
        made(&mut q, 1, TAG + 1);
        fake::write_u32(held, HIT.cast_unsigned());
        assert_eq!(q.cancel_hits(TAG), 0);
        assert!(!refuse_held_hit(lc, HIT.cast_unsigned()));
    }

    #[test]
    fn a_ticket_a_site_holds_is_never_recycled() {
        world();
        put_actor(0, 1);
        put_life(0, "Enemy_Keese", 2, 8);
        let list = listed(&[0]);
        let tickets: &'static Tickets = Box::leak(Box::new(Tickets::new()));
        let mut q = WriteQueue::new(tickets);
        let mut published = Published::default();
        q.writes(&list, features(), &[life_write(1, 4)], &mut |t| {
            published.0.push(t);
            true
        });
        let e = published.last().entries()[0];
        let epoch = published.last().epoch;
        // a site takes it and is still in its game call
        tickets.at(e.ticket as usize).store((epoch << 2) | T_TAKEN, Ordering::Release);
        assert_eq!(q.room(), WRITES_MAX - 1);
        for _ in 0..5 {
            q.writes(&list, features(), &[], &mut |t| {
                published.0.push(t);
                true
            });
        }
        assert_eq!(q.counts(), WriteCounts::default(), "neither made nor dropped while taken");
        assert_eq!(q.room(), WRITES_MAX - 1);
        // its write is not merged into either: a new one gets its own slot
        q.writes(&list, features(), &[life_write(1, 6)], &mut |t| {
            published.0.push(t);
            true
        });
        assert_eq!(published.last().n, 1, "the taken one is left out of the table, the new one in");
        assert_ne!(published.last().entries()[0].ticket, e.ticket);
        tickets.at(e.ticket as usize).store((epoch << 2) | T_MADE, Ordering::Release);
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        assert_eq!(q.counts().made, 1);
    }

    /// Actor 0, an Enemy_Keese with life 2 of 8 and a model shown, listed.
    fn keese_with_a_model() -> (ActorList, u64) {
        world();
        put_actor(0, 1);
        put_life(0, "Enemy_Keese", 2, 8);
        let model = MISC + 0x600;
        fake::write_u64(components(0) + layout::MODEL.offset(), model);
        fake::write(model + layout::MODEL_SHOWN.offset(), &[1]);
        (listed(&[0]), model)
    }

    /// The table published last, when one is up.
    fn up(published: &Published) -> Option<&WriteTable> {
        published.0.last().and_then(|t| t.as_deref())
    }

    #[test]
    fn a_write_accepted_while_its_actors_entry_is_published_is_made() {
        let (list, model) = keese_with_a_model();
        let h = Handle { id: 1, generation: 1 };
        let mut q = queue();
        let mut published = Published::default();
        // frame N: a life write, published and waiting for its actor
        q.writes(&list, features(), &[life_write(1, 4)], &mut |t| {
            published.0.push(t);
            true
        });
        // frame N+1: a hide of the same actor accepted (the API answered true) ...
        let hide = ActorWrite { shown: Some(false), ..ActorWrite::new(WriteTarget::Listed(h)) };
        assert!(q.queue(&list, features(), &hide));
        // ... and, before the frame's table is up, the actor's update reaches frame N's table
        site(published.0[0].as_deref().unwrap(), actor(0));
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        if let Some(t) = up(&published) {
            site(t, actor(0));
        }
        assert_eq!(layout::MODEL_SHOWN.read(model), Some(0), "hidden");
        assert_eq!(life_now(actor(0)), Some(4), "and its life written");
        assert_eq!(q.counts().dropped, 0);
    }

    #[test]
    fn a_later_frames_write_takes_the_waiting_one_back_from_its_table_and_joins_it() {
        let (list, model) = keese_with_a_model();
        let h = Handle { id: 1, generation: 1 };
        let mut q = queue();
        let mut published = Published::default();
        // frame N: life 4, published and waiting
        q.writes(&list, features(), &[life_write(1, 4)], &mut |t| {
            published.0.push(t);
            true
        });
        let first = published.last().entries()[0].ticket;
        // frame N+1: life 6 and a hide, each joining it; the actor's update reaching frame N's table at any point
        // after (before the frame's table is up, or between its tickets' hand-ons) makes nothing of it
        let hide = ActorWrite { shown: Some(false), ..ActorWrite::new(WriteTarget::Listed(h)) };
        assert!(q.queue(&list, features(), &life_write(1, 6)));
        assert!(q.queue(&list, features(), &hide));
        assert_eq!(q.room(), WRITES_MAX - 1, "one write: taken back, not a free slot");
        site(published.0[0].as_deref().unwrap(), actor(0));
        assert_eq!(life_now(actor(0)), Some(2), "frame N's entry is not made without the later fields");
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        site(published.0[0].as_deref().unwrap(), actor(0));
        let t = published.last();
        assert_eq!(t.n, 1, "one entry for the actor");
        let e = t.entries()[0];
        assert_eq!((WriteKinds(e.what), e.value, e.ticket), (WriteKinds::LIFE | WriteKinds::SHOWN, 6, first));
        site(t, actor(0));
        assert_eq!(life_now(actor(0)), Some(6), "the later life");
        assert_eq!(layout::MODEL_SHOWN.read(model), Some(0));
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        assert_eq!(q.counts(), WriteCounts { made: 1, dropped: 0 });
    }

    /// Hits the game's registrar recorded, not applied yet.
    type Registered = std::rc::Rc<std::cell::RefCell<Vec<i32>>>;

    /// Actor 0 a Keese, life 2 of 8, with a model; actor 1 a hit's source; the game's registrar recording each hit.
    fn keese_taking_hits() -> (ActorList, u64, Registered) {
        world();
        put_actor(0, 1);
        put_life(0, "Enemy_Keese", 2, 8);
        put_actor(1, 2);
        let model = MISC + 0x600;
        fake::write_u64(components(0) + layout::MODEL.offset(), model);
        fake::write(model + layout::MODEL_SHOWN.offset(), &[1]);
        let lc = life(0);
        let life_vtable = 0x8f00_1000;
        crate::locations::fake::set(Location::rules_lifeVtable, life_vtable);
        fake::write_u64(lc + layout::LIFE_VTABLE.offset(), life_vtable);
        fake::write_u64(lc + layout::INTERNAL_DAMAGE_OWNER.offset(), actor(0));
        let registrar = 0x8e40_0000;
        crate::locations::fake::set(Location::actors_registerDamage, registrar);
        let hits = std::rc::Rc::new(std::cell::RefCell::new(Vec::new()));
        let h2 = hits.clone();
        fake::add_function(registrar, move |args| {
            let at = args[2] + layout::HIT_RECORD_DAMAGE as u64;
            h2.borrow_mut().push(i32::from_le_bytes(fake::read(at, 4).try_into().unwrap()));
            host_sys::call::CallResult::default()
        });
        (listed(&[0, 1]), model, hits)
    }

    /// The life apply later in actor 0's update: the hits registered, subtracted.
    fn apply_hits(hits: &Registered) {
        for hit in hits.borrow_mut().drain(..) {
            set_life(0, life_now(actor(0)).unwrap() - hit);
        }
    }

    #[test]
    fn a_hit_queued_with_a_life_waits_with_it_when_the_life_is_taken_back_for_a_later_write() {
        let (list, model, hits) = keese_taking_hits();
        let apply = || apply_hits(&hits);
        let handle = |k| list.by_address(actor(k), 0).expect("listed").handle;
        let w = || ActorWrite::new(WriteTarget::Listed(handle(0)));
        let hit = Hit { amount: 1, source: handle(1) };
        let mut q = queue();
        let mut published = Published::default();
        // frame N: a hit of 1 and life 6 (the hit in the lower slot), published and waiting
        let frame_n = [ActorWrite { damage: Some(hit), ..w() }, ActorWrite { life: Some(6), ..w() }];
        assert_eq!(
            q.writes(&list, features(), &frame_n, &mut |t| {
                published.0.push(t);
                true
            }),
            2
        );
        // frame N+1: a hide joins the life, taken back from frame N's table; the actor's update reaches that table then
        assert!(q.queue(&list, features(), &ActorWrite { shown: Some(false), ..w() }));
        site(published.0[0].as_deref().unwrap(), actor(0));
        apply();
        assert_eq!(life_now(actor(0)), Some(2), "the hit waits with the life it was queued after");
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        site(published.last(), actor(0));
        apply();
        assert_eq!(life_now(actor(0)), Some(5), "6, then the hit");
        assert_eq!(layout::MODEL_SHOWN.read(model), Some(0));
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        assert_eq!(q.counts(), WriteCounts { made: 2, dropped: 0 });
    }

    #[test]
    fn only_a_life_taken_back_holds_back_a_hit_of_its_frame() {
        for life_too in [false, true] {
            let (list, model, hits) = keese_taking_hits();
            let handle = |k| list.by_address(actor(k), 0).expect("listed").handle;
            let w = || ActorWrite::new(WriteTarget::Listed(handle(0)));
            let hit = Hit { amount: 1, source: handle(1) };
            let mut q = queue();
            let mut published = Published::default();
            // frame N: a hide (and life 6, or not) and a hit of 1, published and waiting
            let setter = ActorWrite { shown: Some(false), life: life_too.then_some(6), ..w() };
            let frame_n = [setter, ActorWrite { damage: Some(hit), ..w() }];
            q.writes(&list, features(), &frame_n, &mut |t| {
                published.0.push(t);
                true
            });
            // frame N+1: a show takes the setter back; the actor's update reaches frame N's table then
            assert!(q.queue(&list, features(), &ActorWrite { shown: Some(true), ..w() }));
            site(published.0[0].as_deref().unwrap(), actor(0));
            apply_hits(&hits);
            if life_too {
                assert_eq!(life_now(actor(0)), Some(2), "the hit waits with the life it was queued after");
            } else {
                assert_eq!(life_now(actor(0)), Some(1), "a hide alone holds back no hit: made at this update");
            }
            q.writes(&list, features(), &[], &mut |t| {
                published.0.push(t);
                true
            });
            site(published.last(), actor(0));
            apply_hits(&hits);
            assert_eq!(life_now(actor(0)), Some(if life_too { 5 } else { 1 }), "life too: {life_too}");
            assert_eq!(layout::MODEL_SHOWN.read(model), Some(1), "shown again");
        }
    }

    #[test]
    fn a_life_joining_an_old_waiting_write_waits_as_long_as_its_hit() {
        let (list, model, hits) = keese_taking_hits();
        let handle = |k| list.by_address(actor(k), 0).expect("listed").handle;
        let w = || ActorWrite::new(WriteTarget::Listed(handle(0)));
        let mut q = queue();
        let mut published = Published::default();
        let mut frame = |q: &mut WriteQueue, w: &[ActorWrite]| {
            q.writes(&list, features(), w, &mut |t| {
                published.0.push(t);
                true
            })
        };
        // frame N: a hide, its actor not updated (frozen out of range) for the frames after
        frame(&mut q, &[ActorWrite { shown: Some(false), ..w() }]);
        for _ in 1..WRITE_FRAMES - 1 {
            frame(&mut q, &[]);
        }
        // frame N+2, the hide near its drop: life 6 joins it, and a hit of 1 in the same frame
        let hit = Hit { amount: 1, source: handle(1) };
        assert_eq!(frame(&mut q, &[ActorWrite { life: Some(6), ..w() }, ActorWrite { damage: Some(hit), ..w() }]), 2);
        // the next frame, and the actor's update
        frame(&mut q, &[]);
        site(published.0.last().unwrap().as_deref().expect("its writes still waiting"), actor(0));
        apply_hits(&hits);
        assert_eq!(life_now(actor(0)), Some(5), "the life written, then the hit: never the hit alone");
        assert_eq!(layout::MODEL_SHOWN.read(model), Some(0));
    }

    #[test]
    fn a_write_after_its_actors_update_took_the_published_one_gets_its_own() {
        let (list, _) = keese_with_a_model();
        let mut q = queue();
        let mut published = Published::default();
        q.writes(&list, features(), &[life_write(1, 4)], &mut |t| {
            published.0.push(t);
            true
        });
        let first = published.last().entries()[0].ticket;
        // the actor's update took it first (made, and not reaped yet when the later write comes): it is its update's,
        // and the later write is a write of its own
        site(published.last(), actor(0));
        assert_eq!(life_now(actor(0)), Some(4));
        assert!(q.queue(&list, features(), &life_write(1, 6)));
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        let t = published.last();
        assert_eq!(t.n, 1);
        assert_ne!(t.entries()[0].ticket, first, "on its own ticket");
        site(t, actor(0));
        assert_eq!(life_now(actor(0)), Some(6));
        q.writes(&list, features(), &[], &mut |t| {
            published.0.push(t);
            true
        });
        assert_eq!(q.counts(), WriteCounts { made: 2, dropped: 0 });
    }

    /// A position written in one frame and a rotation in the next (or the other way round), both published before
    /// the actor's next update: they merge into one pending entry, whose single call to the body's setter carries
    /// the whole transform, the new rotation and the new position together.
    #[test]
    fn a_position_and_a_rotation_published_before_one_update_set_a_bodys_transform_whole() {
        const P0: [f32; 3] = [1.0, 2.0, 3.0];
        const R0: [f32; 9] = [1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0];
        const P1: [f32; 3] = [4.0, 5.0, 6.0];
        const R1: [f32; 9] = [0.0, 0.0, 1.0, 0.0, 1.0, 0.0, -1.0, 0.0, 0.0];
        for rotation_first in [false, true] {
            // an actor with a main rigid body and no character controller; its frame copy P0/R0, which the setter
            // leaves as it is
            world();
            put_actor(0, 1);
            put_pos(0, P0);
            let mut r = [0u8; 36];
            put_floats(&mut r, &R0);
            fake::write(actor(0) + layout::ROT.offset(), &r);
            let (phys, bodies, body) = (MISC + 0x100, MISC + 0x200, MISC + 0x300);
            fake::write_u64(components(0) + layout::PHYSICS.offset(), phys);
            fake::write_u64(phys + layout::PHYSICS_BODIES.offset(), bodies);
            fake::write_u64(bodies + layout::BODIES_MAIN.offset(), body);
            let setter = 0x8e30_0000;
            crate::locations::fake::set(Location::actors_bodySetTransform, setter);
            let got = std::rc::Rc::new(std::cell::RefCell::new(Vec::new()));
            let g2 = got.clone();
            fake::add_function(setter, move |args| {
                g2.borrow_mut().push((args[0], fake::read(args[1], 48)));
                host_sys::call::CallResult::default()
            });
            let list = listed(&[0]);
            let h = Handle { id: 1, generation: 1 };
            let pos = ActorWrite { pos: Some(P1), ..ActorWrite::new(WriteTarget::Listed(h)) };
            let rot = ActorWrite { rot: Some(R1), ..ActorWrite::new(WriteTarget::Listed(h)) };
            let (n, n1) = if rotation_first { (rot, pos) } else { (pos, rot) };
            let mut q = queue();
            let mut published = Published::default();
            // frame N's write and frame N+1's, neither taken before the actor's next update
            for w in [n, n1] {
                q.writes(&list, features(), &[w], &mut |t| {
                    published.0.push(t);
                    true
                });
            }
            site(published.last(), actor(0));
            let mut want = [0u8; 48];
            put_floats(
                &mut want,
                &[R1[0], R1[1], R1[2], P1[0], R1[3], R1[4], R1[5], P1[1], R1[6], R1[7], R1[8], P1[2]],
            );
            let calls = got.borrow();
            assert_eq!(calls.last(), Some(&(body, want.to_vec())), "rotation first: {rotation_first}");
            q.writes(&list, features(), &[], &mut |t| {
                published.0.push(t);
                true
            });
            assert_eq!(q.counts(), WriteCounts { made: 1, dropped: 0 });
        }
    }

    #[test]
    fn actors_written_every_frame_and_not_updated_keep_one_slot_each() {
        // two mods' 64 actors each, written every frame, frozen: their writes wait in 128 slots, and the rest stays
        // room for other actors' writes and hits (what the API's admission reads)
        const N: u64 = 128;
        world();
        for k in 0..N {
            put_actor(k, u32::try_from(k).unwrap() + 1);
        }
        let list = listed(&(0..N).collect::<Vec<_>>());
        let frame: Vec<ActorWrite> = (0..N)
            .map(|k| {
                let h = list.by_address(actor(k), 0).expect("listed").handle;
                ActorWrite { pos: Some([1.0, 0.0, 0.0]), ..ActorWrite::new(WriteTarget::Listed(h)) }
            })
            .collect();
        let mut q = queue();
        for _ in 0..2 * WRITE_FRAMES {
            assert_eq!(q.writes(&list, features(), &frame, &mut |_| true), frame.len());
            assert_eq!(q.room(), WRITES_MAX - frame.len());
        }
    }

    #[test]
    fn a_position_write_calls_the_controllers_method_with_the_vector_below_the_stack() {
        world();
        put_actor(0, 1);
        let (phys, a, b, cct, vt) = (MISC + 0x100, MISC + 0x200, MISC + 0x300, MISC + 0x400, MISC + 0x500);
        fake::write_u64(components(0) + layout::PHYSICS.offset(), phys);
        fake::write_u64(phys + 0x20, a);
        fake::write_u64(a + 0x10, b);
        fake::write_u64(b + 0x08, cct);
        fake::write_u64(cct, vt);
        let method = 0x8e20_0000;
        crate::locations::fake::set(Location::actors_cctChangePosition, method);
        fake::write_u64(vt + layout::CCT_CHANGE_POSITION_SLOT, method);
        let got = std::rc::Rc::new(std::cell::RefCell::new(Vec::new()));
        let g2 = got.clone();
        fake::add_function(method, move |args| {
            g2.borrow_mut().push((args[0], fake::read(args[1], 16)));
            host_sys::call::CallResult::default()
        });
        let list = listed(&[0]);
        assert!(list.can_write(Handle { id: 1, generation: 1 }, WriteKinds::POS, features()));
        let mut q = queue();
        let mut published = Published::default();
        let w = ActorWrite {
            pos: Some([1.0, 2.0, 3.0]),
            ..ActorWrite::new(WriteTarget::Listed(Handle { id: 1, generation: 1 }))
        };
        q.writes(&list, features(), &[w], &mut |t| {
            published.0.push(t);
            true
        });
        site(published.last(), actor(0));
        let mut want = [0u8; 16];
        put_floats(&mut want, &[1.0, 2.0, 3.0, 0.0]);
        assert_eq!(*got.borrow(), [(cct, want.to_vec())]);
    }

    /// Actor 0 with a main rigid body and no controller, its frame copy at the origin facing +z, and the body's
    /// transform setter faked: the 3x4s it was handed, by rows. As in the game, the body takes one at the physics step
    /// after the update that set it ([`frame_of`]), and the actor's frame copy keeps the old one an update longer.
    fn body_actor() -> std::rc::Rc<std::cell::RefCell<Vec<[f32; 12]>>> {
        world();
        put_actor(0, 1);
        put_pos(0, [0.0, 0.0, 0.0]);
        let ident = [1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0];
        let mut b = [0u8; 36];
        put_floats(&mut b, &ident);
        fake::write(actor(0) + layout::ROT.offset(), &b);
        let (phys, bodies, body) = (MISC + 0x100, MISC + 0x200, BODY);
        fake::write_u64(components(0) + layout::PHYSICS.offset(), phys);
        fake::write_u64(phys + layout::PHYSICS_BODIES.offset(), bodies);
        fake::write_u64(bodies + layout::BODIES_MAIN.offset(), body);
        let mut m = [0u8; 48];
        put_floats(&mut m, &[1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0]);
        fake::write(body + layout::BODY_TRANSFORM.offset(), &m);
        // (the features of a build with the writes: a controller's methods named, though this actor has none)
        for (at, f) in
            [(Location::actors_cctChangePosition, 0x8e20_0000), (Location::actors_cctChangeRotation, 0x8e20_1000)]
        {
            crate::locations::fake::set(at, f);
            fake::add_function(f, |_| panic!("a controller's method called for an actor without one"));
        }
        let setter = 0x8e20_2000;
        crate::locations::fake::set(Location::actors_bodySetTransform, setter);
        let got = std::rc::Rc::new(std::cell::RefCell::new(Vec::new()));
        let g2 = got.clone();
        fake::add_function(setter, move |args| {
            assert_eq!(args[0], body);
            let raw = fake::read(args[1], 48);
            let mut m = [0f32; 12];
            for (i, v) in m.iter_mut().enumerate() {
                *v = f32::from_le_bytes(raw[4 * i..4 * i + 4].try_into().unwrap());
            }
            g2.borrow_mut().push(m);
            host_sys::call::CallResult::default()
        });
        got
    }

    /// [`body_actor`]'s rigid body.
    const BODY: u64 = MISC + 0x1000;

    /// One frame: the physics step (the body takes the last transform its setter was handed), then `w` queued against
    /// the list and published, and the actor's update reaches the site.
    fn frame_of(q: &mut WriteQueue, list: &ActorList, set: &std::cell::RefCell<Vec<[f32; 12]>>, w: ActorWrite) {
        if let Some(m) = set.borrow().last() {
            let mut b = [0u8; 48];
            put_floats(&mut b, m);
            fake::write(BODY + layout::BODY_TRANSFORM.offset(), &b);
        }
        let mut published = Published::default();
        q.writes(list, features(), &[w], &mut |t| {
            published.0.push(t);
            true
        });
        site(published.last(), actor(0));
    }

    #[test]
    fn a_position_and_a_rotation_of_consecutive_frames_set_a_bodys_transform_whole() {
        let h = Handle { id: 1, generation: 1 };
        let pos = |p| ActorWrite { pos: Some(p), ..ActorWrite::new(WriteTarget::Listed(h)) };
        let turned = ActorWrite {
            rot: Some([0.0, 0.0, 1.0, 0.0, 1.0, 0.0, -1.0, 0.0, 0.0]), // (yaw 90)
            ..ActorWrite::new(WriteTarget::Listed(h))
        };
        // the position, then the rotation the next frame: the rotation's transform keeps the position written
        let got = body_actor();
        let list = listed(&[0]);
        assert!(list.can_write(h, WriteKinds::POS | WriteKinds::ROT, features()));
        let mut q = queue();
        frame_of(&mut q, &list, &got, pos([0.5, 0.0, 0.0]));
        frame_of(&mut q, &list, &got, turned);
        let calls = got.borrow().clone();
        assert_eq!(calls.len(), 2);
        assert_eq!(calls[1], [0.0, 0.0, 1.0, 0.5, 0.0, 1.0, 0.0, 0.0, -1.0, 0.0, 0.0, 0.0], "the position kept");
        // the rotation, then the position the next frame: the position's transform keeps the rotation written
        let got = body_actor();
        let list = listed(&[0]);
        let mut q = queue();
        frame_of(&mut q, &list, &got, turned);
        frame_of(&mut q, &list, &got, pos([0.0, 0.0, 0.5]));
        let calls = got.borrow().clone();
        assert_eq!(calls.len(), 2);
        assert_eq!(calls[1], [0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0, -1.0, 0.0, 0.0, 0.5], "the rotation kept");
    }

    /// The body's own transform put as given (by rows).
    fn put_body(m: [f32; 12]) {
        let mut b = [0u8; 48];
        put_floats(&mut b, &m);
        fake::write(BODY + layout::BODY_TRANSFORM.offset(), &b);
    }

    #[test]
    fn a_bodys_write_checks_only_the_half_it_keeps_and_sets_both_halves_in_one_call() {
        let h = Handle { id: 1, generation: 1 };
        let target = WriteTarget::Listed(h);
        let yaw90 = [0.0, 0.0, 1.0, 0.0, 1.0, 0.0, -1.0, 0.0, 0.0];
        let (nan, torn) = (f32::NAN, [2.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0]);
        // position and rotation in one write: one call with both, the body's transform unread (not a rotation here)
        let got = body_actor();
        let list = listed(&[0]);
        put_body([2.0, 0.0, 0.0, nan, 0.0, 1.0, 0.0, nan, 0.0, 0.0, 1.0, nan]);
        let both = ActorWrite { pos: Some([0.5, 0.0, 0.0]), rot: Some(yaw90), ..ActorWrite::new(target) };
        frame_of(&mut queue(), &list, &std::cell::RefCell::new(Vec::new()), both);
        assert_eq!(*got.borrow(), [[0.0, 0.0, 1.0, 0.5, 0.0, 1.0, 0.0, 0.0, -1.0, 0.0, 0.0, 0.0]], "one call");
        // a position alone: the body's position may be anything (it is replaced), its rotation is kept
        let got = body_actor();
        let list = listed(&[0]);
        put_body([0.0, 0.0, 1.0, nan, 0.0, 1.0, 0.0, 2e7, -1.0, 0.0, 0.0, 0.0]);
        let pos = ActorWrite { pos: Some([0.5, 0.0, 0.0]), ..ActorWrite::new(target) };
        frame_of(&mut queue(), &list, &std::cell::RefCell::new(Vec::new()), pos);
        assert_eq!(*got.borrow(), [[0.0, 0.0, 1.0, 0.5, 0.0, 1.0, 0.0, 0.0, -1.0, 0.0, 0.0, 0.0]]);
        // a rotation alone: the body's rotation may be anything, its position is kept
        let got = body_actor();
        let list = listed(&[0]);
        put_body([torn[0], torn[1], torn[2], 1.0, torn[3], torn[4], torn[5], 2.0, torn[6], torn[7], torn[8], 3.0]);
        let rot = ActorWrite { rot: Some(yaw90), ..ActorWrite::new(target) };
        frame_of(&mut queue(), &list, &std::cell::RefCell::new(Vec::new()), rot);
        assert_eq!(*got.borrow(), [[0.0, 0.0, 1.0, 1.0, 0.0, 1.0, 0.0, 2.0, -1.0, 0.0, 0.0, 3.0]]);
        // the half kept not a rotation, or not a position: refused, nothing set
        let got = body_actor();
        let list = listed(&[0]);
        put_body([torn[0], torn[1], torn[2], 0.0, torn[3], torn[4], torn[5], 0.0, torn[6], torn[7], torn[8], 0.0]);
        frame_of(&mut queue(), &list, &std::cell::RefCell::new(Vec::new()), pos);
        put_body([0.0, 0.0, 1.0, nan, 0.0, 1.0, 0.0, 0.0, -1.0, 0.0, 0.0, 0.0]);
        frame_of(&mut queue(), &list, &std::cell::RefCell::new(Vec::new()), rot);
        assert!(got.borrow().is_empty(), "refused");
    }
}
