//! The undo journal: every change a mod made outside itself, so turning it off undoes what it did (game/DESIGN.md,
//! "The undo journal"; docs/modding/scripting.md, "Undoing a mod's changes").
//!
//! Two kinds of entry, for every mod, system mods included:
//!
//! - **Writes to the game's saved state** ([`Write`]): a flag with its value before and after, an item given or
//!   taken, the game's memory (up to [`WRITE_BYTES`] a write) with its bytes before and after, and a placement's flag
//!   that a despawn's respawn asked. They follow the game's saves: a save asked marks what was made so far, that save
//!   written makes it saved, and a save loaded drops what was not saved (the state it describes is gone). A saved
//!   entry stays, to be counted: the Mods tab says how many of a mod's changes are in a save and are not undone.
//!   Undoing puts back a mod's unsaved writes, newest first, each only where the game still holds what the mod wrote
//!   (a value the game or another mod changed since is left, and counted), at the next frame's writes. Items need
//!   play (the pouch): out of play, their undo waits for it. The game's count shows an item's change only from its
//!   next update, so an item write counts what that update shows moved ([`Journal::write_item`]), and an item's undo
//!   is counted put back once the next update shows it (an older write of the same item waits for that).
//! - **Live effects** ([`Live`]): what a call set up and what its undo takes down entirely (a site handler, a rule, a
//!   setting row, a post-process pass, a claim, a camera override, a pause, a timer, a spawned actor). Turning the mod
//!   off undoes them all at once, newest first. A mod that takes one down itself (`rule.remove()`) ends its entry.
//!
//! Writes are bounded, [`WRITES_MAX`] every mod's together: past it the oldest are forgotten, and the mods whose
//! writes went are marked, so their count says "at least". Everything runs on the main thread; the counts the Mods
//! tab's thread reads are published under a lock ([`Journal::counts`]).

use std::collections::{BTreeMap, BTreeSet, VecDeque};
use std::sync::{Arc, Mutex};

use game_sites::MainThread;

use crate::call::ModId;

/// Writes kept, every mod's together.
pub const WRITES_MAX: usize = 4096;
/// A memory write's bytes kept for its undo; a larger one is counted, not undone.
pub const WRITE_BYTES: usize = 4096;

/// A flag's kind, as the journal writes it back.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FlagKind {
    /// A Bool flag (0 or 1).
    Bool,
    /// An Int flag.
    Int,
}

/// One write to the game's saved state.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Write {
    /// A flag, by its hash.
    Flag {
        /// The flag's hash (`game_flag_hash` of its name).
        hash: u32,
        /// Its kind.
        kind: FlagKind,
        /// Its name, for the log.
        name: String,
        /// Its value before the mod's write.
        before: i64,
        /// The value the mod wrote.
        after: i64,
    },
    /// A confirmed change made through one of the game's native operations.
    Native(NativeWrite),
    /// Items given to Link.
    ItemGiven {
        /// The item's name.
        item: String,
        /// How many.
        count: u32,
    },
    /// Items taken from Link.
    ItemTaken {
        /// The item's name.
        item: String,
        /// How many.
        count: u32,
    },
    /// The game's memory.
    Memory {
        /// The guest address.
        addr: u64,
        /// The bytes before.
        was: Vec<u8>,
        /// The bytes the mod wrote.
        now: Vec<u8>,
    },
    /// A placement's Bool64bitKey flag (a despawn's respawn), by the placement's 64-bit id.
    Placement {
        /// The placement's id.
        id: u64,
        /// Its flag before.
        before: bool,
        /// The value asked.
        after: bool,
    },
}

/// The values before and after a native operation.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct NativeChange<T> {
    /// The state the game reported before the call.
    pub before: T,
    /// The state the game confirmed after the call.
    pub after: T,
}

impl<T: PartialEq + Clone> NativeChange<T> {
    fn extend(&mut self, next: &Self) -> bool {
        if self.after != next.before {
            // The game changed it between mod calls. The earlier change no longer owns this value.
            self.before.clone_from(&next.before);
        }
        self.after.clone_from(&next.after);
        self.before == self.after
    }

    fn inherit(&mut self, previous: Self) -> bool {
        if previous.after != self.before {
            return false;
        }
        self.before = previous.before;
        true
    }
}

/// One native target for an undo.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum NativeWrite {
    /// An equipped actor and, for an accessory, whether it is worn.
    Equipment(NativeChange<game_core::gear::Assignment>),
    /// The active Quick Select assignment.
    Shortcut(NativeChange<game_core::quick_select::Selection>),
    /// The live meter, including its capacity so a later upgrade takes precedence.
    Magic(NativeChange<game_core::magic::Meter>),
}

impl NativeWrite {
    fn unchanged(&self) -> bool {
        match self {
            Self::Equipment(c) => c.before == c.after,
            Self::Shortcut(c) => c.before == c.after,
            Self::Magic(c) => c.before == c.after,
        }
    }

    fn same_target(&self, other: &Self) -> bool {
        match (self, other) {
            (Self::Equipment(a), Self::Equipment(b)) => a.after.age == b.after.age && a.after.slot == b.after.slot,
            (Self::Shortcut(a), Self::Shortcut(b)) => a.after.age == b.after.age,
            (Self::Magic(_), Self::Magic(_)) => true,
            _ => false,
        }
    }

    fn extend(&mut self, next: &Self) -> bool {
        match (self, next) {
            (Self::Equipment(a), Self::Equipment(b)) => a.extend(b),
            (Self::Shortcut(a), Self::Shortcut(b)) => a.extend(b),
            (Self::Magic(a), Self::Magic(b)) => a.extend(b),
            _ => false,
        }
    }

    fn inherit(&mut self, previous: Self) -> bool {
        match (self, previous) {
            (Self::Equipment(a), Self::Equipment(b)) => a.inherit(b),
            (Self::Shortcut(a), Self::Shortcut(b)) => a.inherit(b),
            (Self::Magic(a), Self::Magic(b)) => a.inherit(b),
            _ => false,
        }
    }
}

/// What the journal needs of the game to undo a write: the game's half, the services' over `game-core` (the tests' a
/// scripted game).
pub trait UndoGame {
    /// A flag's value now, `None` when the game has none.
    fn flag_value(&mut self, hash: u32, kind: FlagKind) -> Option<i64>;
    /// Whether a flag can be put back now with what the game keeps beside it: `false` makes its undo wait for a later
    /// frame (Link's magic: his record, which the flag mirrors, is not there while he is not).
    fn flag_ready(&mut self, _hash: u32) -> bool {
        true
    }
    /// Writes a flag: `true` when the game took it.
    fn flag_write(&mut self, hash: u32, kind: FlagKind, value: i64) -> bool;
    /// Put back a native change only if its confirmed value still matches.
    fn undo_native(&mut self, _write: &NativeWrite) -> Undone {
        Undone::Left
    }
    /// Whether the pouch can be read and changed now (in play).
    fn items_ready(&mut self) -> bool;
    /// Whether the pouch's count can be read now (in play or in an event, not loading).
    fn items_readable(&mut self) -> bool {
        self.items_ready()
    }
    /// How many of an item Link holds, as the game's count shows it (a change asked shows from its next update).
    fn items_held(&mut self, item: &str) -> u32;
    /// Takes items.
    fn items_take(&mut self, item: &str, count: u32) -> Ask;
    /// Gives items.
    fn items_give(&mut self, item: &str, count: u32) -> Ask;
    /// A placement's flag now, `None` when the game has none.
    fn placement_value(&mut self, id: u64) -> Option<bool>;
    /// Writes a placement's flag through the game's own setter: `true` when asked.
    fn placement_write(&mut self, id: u64, value: bool) -> bool;
    /// The game's bytes now, `None` when the range is not readable.
    fn memory_read(&mut self, addr: u64, len: usize) -> Option<Vec<u8>>;
    /// Writes the game's bytes: `true` when written.
    fn memory_write(&mut self, addr: u64, bytes: &[u8]) -> bool;
}

/// What the game said to an item's give or take an undo asked.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Ask {
    /// Asked: what it moved shows from the game's next update, where the undo reads it.
    Asked,
    /// Not now (no guest thread, the pouch's own add under way): asked again at a later frame.
    NotNow,
    /// Refused: the game takes no such item, or a give found no room for it.
    No,
}

/// An item write whose change the game's count did not show yet: the pouch's (and a song's or a dungeon item's flag)
/// shows a change from the game's next update.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct ItemCheck {
    /// The item's count as the game showed it when the change was asked.
    shown: u32,
    /// A frame's pass went by since it was asked, and the game's update with it: its count shows the change now.
    armed: bool,
    /// The change is its undo's (asked by [`Journal::frame`]), not the mod's.
    undo: bool,
}

/// How an undo of one write went.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Undone {
    /// Put back.
    Yes,
    /// Left: the game no longer holds what the mod wrote.
    Left,
    /// Not now (items out of play): tried again at the next frame.
    Later,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum SaveState {
    Made,
    Asked,
    Saved,
}

#[derive(Debug, Clone)]
struct WriteEntry {
    id: ModId,
    write: Write,
    state: SaveState,
    frame: u64,
    /// Its undo was asked (its mod stopped): the next frames put it back, and a write made since (the mod started
    /// again) is never merged into it.
    undoing: bool,
    /// The save slot it was written to, once saved.
    slot: Option<i32>,
    /// An item write's change not shown yet by the game's count: its own (settled at the next frame's pass), or its
    /// undo's (counted at the next).
    check: Option<ItemCheck>,
    /// The items service's tag of the grant that gave it (0 none): an undo that takes it back hands it to
    /// [`Journal::grants_undone`].
    grant: u32,
    /// Frames its undo waited for another mod's writes of the item to settle, or for the game to take it
    /// ([`SETTLING_WAIT`] at most).
    waited: u8,
    /// Its undo was asked while a save asked before it might still come: that save holds what the write made.
    held: bool,
    /// The save asked that marked it ([`Journal::save_asked`]'s number; 0 none): a save written holds it only when
    /// that save's own snapshot is that one or later ([`Journal::saved_at`]).
    asked: u32,
}

/// The frames an item's undo waits for other mods' writes of the item to settle, or for a game that answers "not now",
/// then is left as the game has it (a mod that writes it every frame would hold it up for ever; asked in the same
/// update as such a write, the undo and the write would each count what that update moved).
const SETTLING_WAIT: u8 = 30;

/// A live effect's undo: given the services (to take its part down) on the main thread.
pub type LiveUndo = Box<dyn FnOnce(&crate::services::Services, &MainThread) + Send>;

/// A live effect, by its key: a service ends it with [`Journal::live_done`] when the mod takes it down itself. The
/// default key is no effect's (the journal's keys start at 1).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord, Default)]
pub struct LiveKey(u64);

/// A live effect.
pub struct Live {
    /// What it is, for the log and the inspector (`"rule rules.damageTaken"`).
    pub what: String,
    /// Its undo.
    pub undo: LiveUndo,
}

/// What the Mods tab shows of a mod's writes.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Counts {
    /// Writes not saved yet: what turning it off undoes.
    pub unsaved: usize,
    /// Writes in a save: not undone.
    pub saved: usize,
    /// Some were forgotten (a full journal, or a write too large to keep): the counts are "at least".
    pub partial: bool,
    /// Its last stop's undo: writes put back so far.
    pub undone: usize,
    /// Its last stop's undo: writes left as the game has them now (changed since by the game or another mod).
    pub left: usize,
}

/// The journal: every mod's writes and live effects.
#[derive(Default)]
pub struct Journal {
    writes: VecDeque<WriteEntry>,
    /// Each mod's counts, kept as the writes change (what [`Journal::counts`] publishes).
    counts: BTreeMap<ModId, Counts>,
    live: BTreeMap<LiveKey, (ModId, Live)>,
    next_live: u64,
    lost: BTreeSet<ModId>,
    undo_asked: Vec<ModId>,
    /// Each mod's last stop's undo, as far as it went: (undone, left), for the Mods tab's page.
    stops: BTreeMap<ModId, (usize, usize)>,
    frame: u64,
    told_full: bool,
    published: Arc<Mutex<BTreeMap<ModId, Counts>>>,
    /// Item writes wait to be settled ([`Journal::write_item`]).
    settling: bool,
    /// The grants' tags whose gives an undo took back since [`Journal::grants_undone`] was last asked.
    grants_back: Vec<u32>,
    /// The grants' tags whose gives an undo took back while a save asked before it may still come, however late (the
    /// game captures its save at the request): the save holds the item. Dropped once a save is written; queued again
    /// at the next save asked, which captures the pouch without it ([`Journal::save_asked`]).
    grants_held: Vec<(u32, u32)>,
    /// The saves asked so far ([`Journal::save_asked`]): each one's snapshot is its number.
    saves_asked: u32,
}

/// What [`Journal::frame`] did for one mod, for the caller's log line.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct UndoReport {
    /// The mod.
    pub id: ModId,
    /// Writes put back.
    pub undone: usize,
    /// Writes left as the game has them now.
    pub left: usize,
    /// Writes that wait for play.
    pub waiting: usize,
}

impl Journal {
    /// An empty journal.
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    /// A mod's flag writes kept, (before, after) in order (the tests).
    #[cfg(test)]
    pub(crate) fn flag_writes(&self, id: &ModId) -> Vec<(i64, i64)> {
        self.writes
            .iter()
            .filter(|e| e.id == *id)
            .filter_map(|e| match &e.write {
                Write::Flag { before, after, .. } => Some((*before, *after)),
                _ => None,
            })
            .collect()
    }

    /// The counts the Mods tab reads, from any thread.
    #[must_use]
    pub fn counts(&self) -> Arc<Mutex<BTreeMap<ModId, Counts>>> {
        Arc::clone(&self.published)
    }

    /// A write a mod's call made, as it was made. A write that changed nothing is not kept; a memory write past
    /// [`WRITE_BYTES`] is counted as forgotten.
    pub fn write(&mut self, _main: &MainThread, id: &ModId, write: Write) {
        self.put(id, write, None, 0);
    }

    /// An item given or taken through the game (`write` an [`Write::ItemGiven`] or [`Write::ItemTaken`], its count
    /// what the action is known to have moved at most), its item's count `shown` as the game showed it at the action:
    /// the game's count shows the change only from its next update, so the next frame's pass settles the count to
    /// what that update shows moved (none: dropped). `grant`: the items service's tag of the grant that gave it, 0
    /// none.
    pub fn write_item(&mut self, _main: &MainThread, id: &ModId, write: Write, shown: u32, grant: u32) {
        let check = matches!(write, Write::ItemGiven { .. } | Write::ItemTaken { .. }).then_some(ItemCheck {
            shown,
            armed: false,
            undo: false,
        });
        self.settling |= check.is_some();
        self.put(id, write, check, grant);
    }

    /// The grants' tags whose gives an undo took back since the last call: the items service queues them again.
    pub fn grants_undone(&mut self) -> Vec<u32> {
        std::mem::take(&mut self.grants_back)
    }

    fn put(&mut self, id: &ModId, mut write: Write, check: Option<ItemCheck>, grant: u32) {
        // (the mod started again, a hot reload, before its old instance's undo was made: what the new instance writes
        // stands. The old entries of the place it writes are no undo any more; the new entry keeps their first
        // "before", so stopping the new instance puts back what the game had before either)
        self.supersede(id, &mut write);
        let nothing = match &write {
            Write::Flag { before, after, .. } => before == after,
            Write::Native(write) => write.unchanged(),
            Write::ItemGiven { count, .. } | Write::ItemTaken { count, .. } => *count == 0,
            Write::Memory { was, now, .. } => was.is_empty() || was == now,
            Write::Placement { id, before, after } => *id == 0 || before == after,
        };
        if nothing {
            return;
        }
        if let Write::Memory { was, .. } = &write
            && was.len() > WRITE_BYTES
        {
            self.lost.insert(id.clone());
            self.publish();
            return;
        }
        // (the same mod writing the same place again before a save took it: one entry, its first "before" kept, so
        // a flag or a cheat's bytes written every frame do not fill the journal; back to where it started, nothing to
        // undo. Only while no other mod wrote that place since: merged past another mod's entry, the first "before"
        // would undo that mod's live change, so a new entry is pushed instead)
        if let Some(at) = self
            .writes
            .iter()
            .rposition(|e| e.id == *id && e.state == SaveState::Made && !e.undoing && same_kind(&e.write, &write))
            && !self.writes.iter().skip(at + 1).any(|e| {
                overlaps(&e.write, &write)
                    && (e.id != *id || matches!(write, Write::Native(_)) && !same_kind(&e.write, &write))
            })
        {
            let e = &mut self.writes[at];
            e.frame = self.frame;
            let back = match (&mut e.write, &write) {
                (Write::Native(kept), Write::Native(next)) => kept.extend(next),
                (Write::Flag { before, after: kept, .. }, Write::Flag { after, .. }) => {
                    *kept = *after;
                    *before == *after
                }
                (Write::Memory { was, now: kept, .. }, Write::Memory { now, .. }) => {
                    kept.clone_from(now);
                    was == kept
                }
                _ => false,
            };
            if back {
                self.writes.remove(at);
                self.change(id, -1, 0);
                self.publish();
            }
            return;
        }
        // (an item's write makes room once its count is settled, [`Journal::settle`]: one that moved nothing, a rupee,
        // forgets none)
        if check.is_none() && self.writes.len() >= WRITES_MAX {
            self.forget_over(WRITES_MAX - 1 + self.counting());
        }
        self.writes.push_back(WriteEntry {
            id: id.clone(),
            write,
            state: SaveState::Made,
            frame: self.frame,
            undoing: false,
            slot: None,
            check,
            grant,
            waited: 0,
            held: false,
            asked: 0,
        });
        self.change(id, 1, 0);
        self.publish();
    }

    /// The mod's entries waiting for their undo (its old instance's) of the place `write` writes, taken out: `write`'s
    /// "before" becomes the oldest of theirs for the same flag or bytes.
    fn supersede(&mut self, id: &ModId, write: &mut Write) {
        if matches!(write, Write::Native(_)) {
            self.supersede_native(id, write);
            return;
        }
        let mut i = 0;
        let mut gone = false;
        while i < self.writes.len() {
            let e = &self.writes[i];
            if e.id != *id || !e.undoing || e.state == SaveState::Saved || !overlaps(&e.write, write) {
                i += 1;
                continue;
            }
            let Some(old) = self.writes.remove(i) else { break };
            match (old.write, &mut *write) {
                (Write::Flag { hash: a, before: first, .. }, Write::Flag { hash: b, before, .. }) if a == *b => {
                    *before = first;
                }
                (Write::Memory { addr: a, was: first, .. }, Write::Memory { addr: b, was, .. })
                    if a == *b && first.len() == was.len() =>
                {
                    *was = first;
                }
                _ => {}
            }
            gone = true;
        }
        if gone {
            self.recount();
        }
    }

    fn supersede_native(&mut self, id: &ModId, write: &mut Write) {
        let mut gone = false;
        let mut contiguous = true;
        for i in (0..self.writes.len()).rev() {
            let entry = &self.writes[i];
            if !overlaps(&entry.write, write) {
                continue;
            }
            if entry.id != *id || !entry.undoing || entry.state == SaveState::Saved {
                // Older undo requests must still be dropped, but another write sets the baseline.
                contiguous = false;
                continue;
            }
            if let Some(previous) = self.writes.remove(i) {
                contiguous = contiguous
                    && match (previous.write, &mut *write) {
                        (Write::Native(previous), Write::Native(next)) => next.inherit(previous),
                        _ => false,
                    };
                gone = true;
            }
        }
        if gone {
            self.recount();
        }
    }

    /// A live effect a mod's call set up: its key, for [`Journal::live_done`].
    pub fn live(&mut self, main: &MainThread, id: &ModId, live: Live) -> LiveKey {
        let key = self.live_key();
        self.live_at(main, id, key, live);
        key
    }

    /// The key of the live effect set up next, for a service to keep with its handle before
    /// [`Journal::live_at`] holds the effect under it.
    pub fn live_key(&mut self) -> LiveKey {
        self.next_live += 1;
        LiveKey(self.next_live)
    }

    /// A live effect a mod's call set up, under a key of [`Journal::live_key`].
    pub fn live_at(&mut self, _main: &MainThread, id: &ModId, key: LiveKey, live: Live) {
        self.live.insert(key, (id.clone(), live));
    }

    /// The mod took a live effect down itself: its entry ends, and its undo is handed back (the caller runs it if it
    /// has not taken the effect down already).
    pub fn live_done(&mut self, key: LiveKey) -> Option<Live> {
        self.live.remove(&key).map(|(_, l)| l)
    }

    /// The live effects of a mod, newest first, taken out of the journal: what turning it off runs.
    pub fn take_live(&mut self, id: &ModId) -> Vec<Live> {
        let keys: Vec<LiveKey> = self.live.iter().rev().filter(|(_, (m, _))| m == id).map(|(k, _)| *k).collect();
        keys.into_iter().filter_map(|k| self.live.remove(&k).map(|(_, l)| l)).collect()
    }

    /// A save was asked: what was made so far is marked. Not a memory write: the game's memory is not its save, so a
    /// save does not make a mod's raw bytes lasting; they stay undoable until the mod stops (or a load or a new
    /// playthrough drops them, when their addresses can no longer be trusted).
    /// The grants an undo took back while an earlier save might still come are queued again: that save never came, and
    /// this one captures the pouch without their items. Returns the save's number, its snapshot's: a save written
    /// holds what was marked up to it ([`Journal::saved_at`]).
    pub fn save_asked(&mut self) -> u32 {
        self.save_asked_keeping(&[])
    }

    /// [`Journal::save_asked`], `closed` the saves asked whose files closed and are still to commit: the grants held
    /// for one of them stay held, as it holds their items ([`Journal::saved_at`] drops them when it commits).
    pub fn save_asked_keeping(&mut self, closed: &[u32]) -> u32 {
        let (kept, back): (Vec<_>, Vec<_>) = self.grants_held.drain(..).partition(|(_, n)| closed.contains(n));
        self.grants_held = kept;
        self.grants_back.extend(back.into_iter().map(|(tag, _)| tag));
        self.saves_asked += 1;
        let n = self.saves_asked;
        for e in &mut self.writes {
            // (an undo in flight stays held for a save whose file closed: its grant goes to `grants_held` as it
            // settles, as one settled before this request)
            e.held = e.held && closed.contains(&e.asked);
            if e.state == SaveState::Made && !matches!(e.write, Write::Memory { .. }) {
                e.state = SaveState::Asked;
                e.asked = n;
            }
        }
        n
    }

    /// The latest save asked was written, to a slot ([`Journal::saved_at`] of it).
    pub fn saved(&mut self, slot: i32) {
        self.saved_at(slot, self.saves_asked);
    }

    /// A save written to a slot whose snapshot is save asked `n`'s: what was marked up to it is saved there; what a
    /// later save asked marked is not in it (an earlier save's commit after a later request), and waits for its own.
    /// An entry saved while its undo was asked is no longer undone, so it no longer counts as undoing; but an item's
    /// undo the game already took (its count not shown yet) finishes, counted at the next frame (its grant queued
    /// again: the save may lack the item).
    pub fn saved_at(&mut self, slot: i32, n: u32) {
        for e in &mut self.writes {
            if e.state != SaveState::Asked || e.asked > n {
                continue;
            }
            if !e.check.is_some_and(|c| c.undo) {
                e.state = SaveState::Saved;
                e.slot = Some(slot);
                e.undoing = false;
            } else if e.held {
                // (its undo in flight: the save holds the item, its grant is not given again)
                e.grant = 0;
            }
        }
        self.grants_held.retain(|&(_, asked)| asked > n);
        self.recount();
    }

    /// A save was loaded from a slot: every write not saved describes a state now gone, and is dropped, and so is
    /// every write saved to another slot (that slot's state is not the game's now).
    pub fn loaded(&mut self, slot: i32) {
        self.writes.retain(|e| e.state == SaveState::Saved && e.slot == Some(slot));
        self.grants_held.clear();
        self.undo_asked.clear();
        self.lost.clear();
        self.stops.clear();
        self.recount();
    }

    /// The game's playthrough is gone without a load (a new game made, or back to the title screen): no write
    /// describes the state now, saved or not, so all are dropped and none will be undone (an item's reversal would
    /// otherwise apply to the next game played).
    pub fn playthrough_gone(&mut self) {
        self.writes.clear();
        self.grants_held.clear();
        self.undo_asked.clear();
        self.lost.clear();
        self.stops.clear();
        self.recount();
    }

    /// Asks for the mod's unsaved writes to be put back at the next frame's writes: `true` when it has some. Only
    /// those made so far: the mod started again before items could be put back (out of play) keeps what it writes
    /// from then on.
    pub fn undo(&mut self, id: &ModId) -> bool {
        // (a new stop: its own summary from here)
        self.stops.remove(id);
        if self.count(id).unsaved == 0 {
            self.publish();
            return false;
        }
        for e in self.writes.iter_mut().filter(|e| &e.id == id && e.state != SaveState::Saved) {
            e.undoing = true;
        }
        if !self.undo_asked.contains(id) {
            self.undo_asked.push(id.clone());
        }
        true
    }

    /// The mod's counts now.
    #[must_use]
    pub fn count(&self, id: &ModId) -> Counts {
        let c = self.counts.get(id).copied().unwrap_or_default();
        let (undone, left) = self.stops.get(id).copied().unwrap_or_default();
        Counts { partial: self.lost.contains(id), undone, left, ..c }
    }

    /// At the frame's writes (after the mods' own): the undos asked made. Returns what each did, for the log.
    pub fn frame(&mut self, _main: &MainThread, frame: u64, game: &mut dyn UndoGame) -> Vec<UndoReport> {
        self.frame = frame;
        self.settle(game);
        if self.undo_asked.is_empty() {
            return Vec::new();
        }
        let mut reports = Vec::new();
        let mut keep_asking = Vec::new();
        let mut gone = vec![false; self.writes.len()];
        let mut busy = Busy {
            items: Vec::new(),
            settling: self
                .writes
                .iter()
                .filter(|e| e.check.is_some_and(|c| !c.undo))
                .filter_map(|e| match &e.write {
                    Write::ItemGiven { item, .. } | Write::ItemTaken { item, .. } => Some(item.clone()),
                    _ => None,
                })
                .collect(),
            pending: [false; 2],
        };
        let asked = std::mem::take(&mut self.undo_asked);
        let mut all: Vec<UndoReport> =
            asked.iter().map(|id| UndoReport { id: id.clone(), undone: 0, left: 0, waiting: 0 }).collect();
        // (newest first, every stopped mod's together: a flag written twice goes back to its first value, and one
        // item's writes by several mods are put back in the reverse of their order)
        for (i, e) in self.writes.iter_mut().enumerate().rev() {
            if e.state == SaveState::Saved || !e.undoing {
                continue;
            }
            let Some(r) = all.iter_mut().find(|r| r.id == e.id) else { continue };
            match undo_one(e, game, &mut busy) {
                Undone::Later => r.waiting += 1,
                Undone::Yes => {
                    r.undone += 1;
                    gone[i] = true;
                    if e.grant != 0 && matches!(e.write, Write::ItemGiven { .. }) {
                        if e.held { self.grants_held.push((e.grant, e.asked)) } else { self.grants_back.push(e.grant) }
                    }
                }
                Undone::Left => {
                    r.left += 1;
                    gone[i] = true;
                }
            }
        }
        for r in all {
            if r.waiting > 0 {
                keep_asking.push(r.id.clone());
            }
            let stop = self.stops.entry(r.id.clone()).or_default();
            *stop = (stop.0 + r.undone, stop.1 + r.left);
            if r.undone > 0 || r.left > 0 {
                host_sys::log::info(&format!(
                    "mods: {}'s changes undone: {}, left as the game has them now: {}{}",
                    r.id,
                    r.undone,
                    r.left,
                    if r.waiting > 0 { " (native changes and items wait for play)" } else { "" }
                ));
            }
            reports.push(r);
        }
        self.undo_asked = keep_asking;
        let mut i = 0;
        self.writes.retain(|_| {
            let keep = !gone[i];
            i += 1;
            keep
        });
        self.recount();
        reports
    }

    /// The item writes asked before the game's last update settled ([`Journal::write_item`]): each counts what that
    /// update's count shows moved, at most what it said (a pouch with less room adds fewer; two takes of one item
    /// before the update read the same count), and one that moved none is dropped (a rupee goes to the wallet, whose
    /// count is no pouch content's). Several of one item before one update share what it moved in their order: the
    /// takes what they said, as far as the count held before allows (each read it), the gives the rest of what the
    /// count shows moved.
    /// While the count cannot be read (out of play, loading) they wait for it. A full journal forgets its oldest writes
    /// for those kept only then ([`WRITES_MAX`]).
    fn settle(&mut self, game: &mut dyn UndoGame) {
        if !self.settling {
            return;
        }
        // (the count can be read in an event, which changes no write of a mod's: read at the next frame, it is not
        // counted over what the event adds later)
        let ready = game.items_readable();
        let mut wait = false;
        let mut groups: Vec<(String, Vec<usize>)> = Vec::new();
        for (i, e) in self.writes.iter_mut().enumerate() {
            let Some(c) = &mut e.check else { continue };
            if c.undo {
                continue;
            }
            if !c.armed || !ready {
                c.armed = true;
                wait = true;
                continue;
            }
            let (Write::ItemGiven { item, .. } | Write::ItemTaken { item, .. }) = &e.write else { continue };
            match groups.iter_mut().find(|g| g.0 == *item) {
                Some(g) => g.1.push(i),
                None => groups.push((item.clone(), vec![i])),
            }
        }
        self.settling = wait;
        let mut gone = false;
        for (item, at) in groups {
            let now = i64::from(game.items_held(&item));
            let shown = self.writes[at[0]].check.map_or(0, |c| i64::from(c.shown));
            let given = |e: &WriteEntry| matches!(e.write, Write::ItemGiven { .. });
            let said = |gave: bool| -> i64 {
                at.iter()
                    .map(|&i| &self.writes[i])
                    .filter(|e| given(e) == gave)
                    .map(|e| match &e.write {
                        Write::ItemGiven { count, .. } | Write::ItemTaken { count, .. } => i64::from(*count),
                        _ => 0,
                    })
                    .sum()
            };
            // (what the update moved, the gives' less the takes': the takes what they said, as far as the count held
            // before allows (a pickup in the same update changes none of what they took); the gives the rest, what they
            // said at most)
            let (gives, takes, net) = (said(true), said(false), now - shown);
            let took = takes.min(shown.max(0));
            let mut moved = [took, (net + took).clamp(0, gives)];
            for i in at {
                let e = &mut self.writes[i];
                e.check = None;
                let gave = given(e);
                let (Write::ItemGiven { count, .. } | Write::ItemTaken { count, .. }) = &mut e.write else { continue };
                let said = *count;
                let left = &mut moved[usize::from(gave)];
                let c = i64::from(said).min(*left);
                *left -= c;
                *count = u32::try_from(c).unwrap_or(said);
                // (a take's count settled is always logged, `items.remove` having logged what it asked)
                if *count < said {
                    host_sys::log::info(&format!(
                        "mods: {}: {} {} {item}, not {said}: what the game's count shows moved (the undo journal keeps that)",
                        e.id,
                        if gave { "gave" } else { "took" },
                        *count
                    ));
                } else if !gave {
                    host_sys::log::info(&format!(
                        "mods: {}: took {} {item}: what the game's count shows moved",
                        e.id, *count
                    ));
                }
                gone |= *count == 0;
            }
        }
        if gone {
            self.writes
                .retain(|e| !matches!(e.write, Write::ItemGiven { count: 0, .. } | Write::ItemTaken { count: 0, .. }));
            self.recount();
        }
        if self.writes.len() > WRITES_MAX && self.forget_over(WRITES_MAX + self.counting()) {
            self.publish();
        }
    }

    /// The item writes whose count, or whose undo's, is still to be read: kept past [`WRITES_MAX`] until it is.
    fn counting(&self) -> usize {
        self.writes.iter().filter(|e| e.check.is_some()).count()
    }

    /// The oldest writes forgotten while there are more than `keep` (their mods marked partial), but none whose count
    /// is still to be read: `true` when some were.
    fn forget_over(&mut self, keep: usize) -> bool {
        let mut any = false;
        while self.writes.len() > keep {
            let Some(at) = self.writes.iter().position(|e| e.check.is_none()) else { break };
            let Some(old) = self.writes.remove(at) else { break };
            any = true;
            if old.state == SaveState::Saved {
                self.change(&old.id, 0, -1);
            } else {
                self.change(&old.id, -1, 0);
            }
            if !self.told_full {
                self.told_full = true;
                host_sys::log::info(&format!(
                    "mods: the undo journal is full ({WRITES_MAX} changes): the oldest are forgotten"
                ));
            }
            self.lost.insert(old.id);
        }
        any
    }

    /// The counts made again from the writes (after a save, a load or an undo, which change many at once), and
    /// published.
    fn recount(&mut self) {
        let mut all: BTreeMap<ModId, Counts> = BTreeMap::new();
        for e in &self.writes {
            let c = all.entry(e.id.clone()).or_default();
            if e.state == SaveState::Saved {
                c.saved += 1;
            } else {
                c.unsaved += 1;
            }
        }
        self.counts = all;
        self.publish();
    }

    /// A mod's counts moved by one write (a write each frame changes one count, not a recount of every write).
    fn change(&mut self, id: &ModId, unsaved: isize, saved: isize) {
        let c = self.counts.entry(id.clone()).or_default();
        c.unsaved = c.unsaved.saturating_add_signed(unsaved);
        c.saved = c.saved.saturating_add_signed(saved);
        if c.unsaved == 0 && c.saved == 0 {
            self.counts.remove(id);
        }
    }

    /// The counts, with the mods whose writes went marked, for the Mods tab's thread.
    fn publish(&self) {
        let mut all = self.counts.clone();
        for id in &self.lost {
            all.entry(id.clone()).or_default().partial = true;
        }
        for (id, &(undone, left)) in &self.stops {
            let c = all.entry(id.clone()).or_default();
            (c.undone, c.left) = (undone, left);
        }
        *self.published.lock().unwrap_or_else(std::sync::PoisonError::into_inner) = all;
    }

    /// The frame a write was made in, newest first, for the inspector (`frame` of each of the mod's writes).
    #[must_use]
    pub fn frames(&self, id: &ModId) -> Vec<u64> {
        self.writes.iter().rev().filter(|e| &e.id == id).map(|e| e.frame).collect()
    }
}

/// Whether a new write merges into an entry: the same flag, or the same bytes (address and length).
fn same_kind(kept: &Write, new: &Write) -> bool {
    match (kept, new) {
        (Write::Native(a), Write::Native(b)) => a.same_target(b),
        (Write::Flag { hash: a, .. }, Write::Flag { hash: b, .. }) => a == b,
        (Write::Memory { addr: a, was: w, .. }, Write::Memory { addr: b, was: v, .. }) => a == b && w.len() == v.len(),
        _ => false,
    }
}

/// Whether an entry wrote any of the place a new flag or memory write writes.
fn overlaps(other: &Write, new: &Write) -> bool {
    match (other, new) {
        (Write::Native(a), Write::Native(b)) => a.same_target(b),
        (Write::Flag { hash, .. }, Write::Native(NativeWrite::Magic(_)))
        | (Write::Native(NativeWrite::Magic(_)), Write::Flag { hash, .. }) => {
            *hash == game_core::flags::hash(b"PlayerStatus.MP")
        }
        (Write::Flag { hash: a, .. }, Write::Flag { hash: b, .. }) => a == b,
        (Write::Memory { addr: a, was: w, .. }, Write::Memory { addr: b, was: v, .. }) => {
            let (a_end, b_end) = (a.saturating_add(w.len() as u64), b.saturating_add(v.len() as u64));
            *a < b_end && *b < a_end
        }
        _ => false,
    }
}

/// What an undo pass's item undos change or wait on, every mod's (the game's count shows a change from its next update).
struct Busy {
    /// Items another undo of which waits for the next frame: one an undo of this pass asked or waits on.
    items: Vec<String>,
    /// Items a write of this frame changed (its count settles at the next frame): an undo of one waits, up to
    /// [`SETTLING_WAIT`] frames.
    settling: Vec<String>,
    /// Whether a newer item undo that gives back (`[1]`) or takes back (`[0]`) is asked in this frame or waits. A give
    /// back waits for every newer one (a bag given back before its contents, which need it); a take back only for
    /// newer gives back (a bag's contents given back before the bag is taken), so takes back go together, whatever
    /// their items (a bag and its contents taken in one frame leave the count at none either way).
    pending: [bool; 2],
}

/// An item's write undone, over frames: its own change settled first ([`Journal::settle`]); then, unless another write
/// of the item changes it in this frame or a newer undo it must follow is not done yet (`busy`), its undo asked; then,
/// at the next frame, counted put back when the game's count shows it all, else left.
fn undo_item(e: &mut WriteEntry, game: &mut dyn UndoGame, busy: &mut Busy) -> Undone {
    let (item, count, give) = match &e.write {
        Write::ItemGiven { item, count } => (item.clone(), *count, false),
        Write::ItemTaken { item, count } => (item.clone(), *count, true),
        _ => return Undone::Left,
    };
    let way = usize::from(give);
    if !game.items_ready() {
        busy.pending[way] = true;
        busy.items.push(item);
        return Undone::Later;
    }
    // (an undo asked at the last frame is read first: the count shows the last update, not this frame's changes)
    if let Some(c) = e.check.take_if(|c| c.undo) {
        // (asked at the last frame: what the count shows moved since. A take back takes what it asked, which was held,
        // whatever else the update moved: a pickup in it would make the count show less)
        let moved = if give { game.items_held(&item).saturating_sub(c.shown) } else { count };
        if moved >= count {
            return Undone::Yes;
        }
        host_sys::log::info(&format!(
            "mods: {}: undo: {moved} of {count} {item} {}: the rest is left as the game has it",
            e.id,
            if give { "given back" } else { "taken back" }
        ));
        return Undone::Left;
    }
    let settling = busy.settling.contains(&item);
    if settling && e.waited >= SETTLING_WAIT {
        host_sys::log::info(&format!(
            "mods: {}: undo: {count} {item} left as the game has it: another mod's writes of it went on for {SETTLING_WAIT} frames",
            e.id
        ));
        return Undone::Left;
    }
    if busy.items.contains(&item) || busy.pending[1] || (give && busy.pending[0]) || e.check.is_some() || settling {
        if settling {
            e.waited += 1;
        }
        busy.pending[way] = true;
        busy.items.push(item);
        return Undone::Later;
    }
    let held = game.items_held(&item);
    let asked = if give {
        game.items_give(&item, count)
    } else if held < count {
        // (fewer than it gave: used or lost since; left as it is)
        return Undone::Left;
    } else {
        game.items_take(&item, count)
    };
    busy.items.push(item.clone());
    match asked {
        Ask::Asked => {
            busy.pending[way] = true;
            // (a save asked before the undo holds what the write made: a grant's give taken back is not given again
            // while that save may come, which a load of it would have twice)
            e.held = e.state == SaveState::Asked;
            e.check = Some(ItemCheck { shown: held, armed: true, undo: true });
            Undone::Later
        }
        Ask::NotNow => {
            if e.waited >= SETTLING_WAIT {
                host_sys::log::info(&format!(
                    "mods: {}: undo: {count} {item} left as the game has it: the game would not take it for {SETTLING_WAIT} frames",
                    e.id
                ));
                return Undone::Left;
            }
            e.waited += 1;
            busy.pending[way] = true;
            Undone::Later
        }
        Ask::No => Undone::Left,
    }
}

fn undo_one(e: &mut WriteEntry, game: &mut dyn UndoGame, busy: &mut Busy) -> Undone {
    let ok = |b: bool| if b { Undone::Yes } else { Undone::Left };
    match &e.write {
        Write::Flag { hash, kind, before, after, .. } => {
            if game.flag_value(*hash, *kind) != Some(*after) {
                return Undone::Left;
            }
            if !game.flag_ready(*hash) {
                return Undone::Later;
            }
            ok(game.flag_write(*hash, *kind, *before))
        }
        Write::Native(write) => game.undo_native(write),
        Write::ItemGiven { .. } | Write::ItemTaken { .. } => undo_item(e, game, busy),
        Write::Placement { id, before, after } => {
            if game.placement_value(*id) != Some(*after) {
                return Undone::Left;
            }
            ok(game.placement_write(*id, *before))
        }
        Write::Memory { addr, was, now } => {
            if game.memory_read(*addr, now.len()).as_deref() != Some(now.as_slice()) {
                return Undone::Left;
            }
            ok(game.memory_write(*addr, was))
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::HashMap;

    #[derive(Default)]
    struct Game {
        flags: HashMap<u32, i64>,
        /// The pouch's counts as the game shows them.
        pouch: HashMap<String, u32>,
        /// A give or a take shows from the game's next update ([`Game::update`]), as the game's pouch does; else at
        /// once.
        delayed: bool,
        /// The changes asked, waiting for that update.
        queued: Vec<(String, i64)>,
        /// Each item's room, when it has a bound: a give adds what fits.
        room: HashMap<String, u32>,
        /// The next gives and takes answered "not now".
        not_now: u32,
        /// Items held in a bag (bombs in the bomb bag): no room without it, and none left when it is taken.
        bags: HashMap<String, String>,
        /// The bags held as the update in progress found them: a bag given in that update makes no room in it.
        bags_shown: Option<Vec<String>>,
        in_play: bool,
        /// An event plays: the pouch's count can be read, not changed.
        in_event: bool,
        /// Flags whose undo must wait (Link's magic while his record is not there).
        not_ready: Vec<u32>,
        meter: Option<game_core::magic::Meter>,
    }

    impl UndoGame for Game {
        fn flag_value(&mut self, hash: u32, _: FlagKind) -> Option<i64> {
            self.flags.get(&hash).copied()
        }
        fn flag_ready(&mut self, hash: u32) -> bool {
            !self.not_ready.contains(&hash)
        }
        fn flag_write(&mut self, hash: u32, _: FlagKind, value: i64) -> bool {
            self.flags.insert(hash, value);
            true
        }
        fn undo_native(&mut self, write: &NativeWrite) -> Undone {
            if !self.in_play {
                return Undone::Later;
            }
            if let NativeWrite::Magic(change) = write
                && self.meter == Some(change.after)
            {
                self.meter = Some(change.before);
                Undone::Yes
            } else {
                Undone::Left
            }
        }
        fn items_ready(&mut self) -> bool {
            self.in_play && !self.in_event
        }
        fn items_readable(&mut self) -> bool {
            self.in_play
        }
        fn items_held(&mut self, item: &str) -> u32 {
            self.pouch.get(item).copied().unwrap_or(0)
        }
        fn items_take(&mut self, item: &str, count: u32) -> Ask {
            self.ask(item, -i64::from(count))
        }
        fn items_give(&mut self, item: &str, count: u32) -> Ask {
            self.ask(item, i64::from(count))
        }
        fn placement_value(&mut self, _: u64) -> Option<bool> {
            None
        }
        fn placement_write(&mut self, _: u64, _: bool) -> bool {
            false
        }
        fn memory_read(&mut self, _: u64, _: usize) -> Option<Vec<u8>> {
            None
        }
        fn memory_write(&mut self, _: u64, _: &[u8]) -> bool {
            false
        }
    }

    impl Game {
        /// A pouch that shows its changes at its next update.
        fn delayed() -> Self {
            Self { delayed: true, in_play: true, ..Self::default() }
        }

        /// A give or a take asked: the game's action takes it whatever the pouch has (it finishes either way).
        fn ask(&mut self, item: &str, delta: i64) -> Ask {
            if self.not_now > 0 {
                self.not_now -= 1;
                return Ask::NotNow;
            }
            if self.delayed {
                self.queued.push((item.to_owned(), delta));
            } else {
                self.apply(item, delta);
            }
            Ask::Asked
        }

        /// What a change does to the pouch: a take what he has, down to none; a give what fits.
        fn apply(&mut self, item: &str, delta: i64) {
            let no_bag = self.bags.get(item).is_some_and(|bag| match &self.bags_shown {
                Some(shown) => !shown.contains(bag),
                None => self.held(bag) == 0,
            });
            let room = if no_bag { 0 } else { self.room.get(item).copied().unwrap_or(u32::MAX) };
            let n = self.pouch.entry(item.to_owned()).or_default();
            let now = (i64::from(*n) + delta).clamp(0, i64::from(room.max(*n)));
            *n = u32::try_from(now).unwrap_or(0);
            if *n == 0 {
                for (held, bag) in &self.bags {
                    if bag == item {
                        self.pouch.insert(held.clone(), 0);
                    }
                }
            }
        }

        /// The game's update: the changes asked show.
        fn update(&mut self) {
            self.bags_shown = Some(self.bags.values().filter(|b| self.held(b) > 0).cloned().collect());
            for (item, delta) in std::mem::take(&mut self.queued) {
                self.apply(&item, delta);
            }
            self.bags_shown = None;
        }

        fn held(&self, item: &str) -> u32 {
            self.pouch.get(item).copied().unwrap_or(0)
        }
    }

    /// One frame: the journal's pass, then the game's update.
    fn step(j: &mut Journal, g: &mut Game, frame: u64) -> Vec<UndoReport> {
        let r = j.frame(&MainThread::for_tests(), frame, g);
        g.update();
        r
    }

    fn given(item: &str, count: u32) -> Write {
        Write::ItemGiven { item: item.into(), count }
    }

    fn taken(item: &str, count: u32) -> Write {
        Write::ItemTaken { item: item.into(), count }
    }

    /// A mod's item write as the items service makes it, on a delayed pouch: the change asked of the game (shown at
    /// its next update), the journal told what the action said (a take: what was held, at most what was asked, as
    /// `items::take`) and the count the game showed.
    fn item(j: &mut Journal, g: &mut Game, id: &ModId, mut w: Write, grant: u32) {
        let gives = matches!(w, Write::ItemGiven { .. });
        let (Write::ItemGiven { item, count } | Write::ItemTaken { item, count }) = &mut w else { unreachable!() };
        let shown = g.held(item);
        let _ = g.ask(item, if gives { i64::from(*count) } else { -i64::from(*count) });
        if !gives {
            *count = (*count).min(shown);
        }
        j.write_item(&MainThread::for_tests(), id, w, shown, grant);
    }

    /// Frames until the mod's undo is done (or 8 frames): the stop's summary, (undone, left).
    fn stop(j: &mut Journal, g: &mut Game, id: &ModId) -> (usize, usize) {
        assert!(j.undo(id));
        for frame in 100..108 {
            let r = step(j, g, frame);
            if r.iter().all(|r| r.waiting == 0) {
                break;
            }
        }
        let c = j.count(id);
        (c.undone, c.left)
    }

    /// L3: a grant of a Boomerang to an empty pouch, then its remove, both unsaved: the stop gives the Boomerang back
    /// (undoing the remove) and takes it again (undoing the grant). The give back shows only at the game's next update,
    /// so the grant's undo waits for it instead of reading the pouch empty and leaving the Boomerang there.
    #[test]
    fn a_stop_after_a_grant_and_its_remove_leaves_the_pouch_as_it_was() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::delayed();
        item(&mut j, &mut g, &a, given("Item_Boomerang", 1), 0);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        item(&mut j, &mut g, &a, taken("Item_Boomerang", 1), 0);
        step(&mut j, &mut g, 3);
        step(&mut j, &mut g, 4);
        assert_eq!(g.held("Item_Boomerang"), 0);
        assert_eq!(stop(&mut j, &mut g, &a), (2, 0), "both put back");
        assert_eq!(g.held("Item_Boomerang"), 0, "no Boomerang he never had");
        // (the same in one frame, the grant and the remove before the update: the remove read none held and says it
        // took none, and the update shows the grant moved none: nothing to put back, the pouch as it was)
        item(&mut j, &mut g, &a, given("Item_Bomb", 2), 0);
        item(&mut j, &mut g, &a, taken("Item_Bomb", 2), 0);
        step(&mut j, &mut g, 5);
        step(&mut j, &mut g, 6);
        assert!(!j.undo(&a));
        assert_eq!(g.held("Item_Bomb"), 0);
    }

    /// Frames until every undo asked is done (or 8 frames).
    fn settle_all(j: &mut Journal, g: &mut Game, from: u64) {
        for frame in from..from + 8 {
            let r = step(j, g, frame);
            if r.iter().all(|r| r.waiting == 0) && j.undo_asked.is_empty() {
                break;
            }
        }
    }

    /// Two mods' undos of one item in one pass: the second waits for the first's to show, then reads the count again.
    /// Each gave 3 bombs, the player used 3: one grant's are taken back, the other's are left (not both counted undone
    /// on the same 3 bombs, with both grants queued again).
    #[test]
    fn two_mods_undos_of_one_item_in_one_frame_count_what_each_put_back() {
        host_sys::fake::reset();
        let (a, b) = (ModId::new("a/mod"), ModId::new("b/mod"));
        let mut j = Journal::new();
        let mut g = Game::delayed();
        item(&mut j, &mut g, &a, given("Item_Bomb", 3), 1);
        item(&mut j, &mut g, &b, given("Item_Bomb", 3), 2);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        g.pouch.insert("Item_Bomb".into(), 3);
        assert!(j.undo(&a) && j.undo(&b));
        settle_all(&mut j, &mut g, 3);
        let (ca, cb) = (j.count(&a), j.count(&b));
        assert_eq!((ca.undone + cb.undone, ca.left + cb.left), (1, 1), "one taken back, one left");
        assert_eq!(g.held("Item_Bomb"), 0);
        assert_eq!(j.grants_undone().len(), 1, "only the grant taken back is queued again");
    }

    /// An undo that waited for play, asked in the frame another mod takes the same item: it waits for that take to
    /// show, so neither reads the other's change (the take kept, the undo counted as given back).
    #[test]
    fn an_undo_waits_for_another_write_of_its_item_in_the_same_frame() {
        host_sys::fake::reset();
        let (a, b) = (ModId::new("a/mod"), ModId::new("b/mod"));
        let mut j = Journal::new();
        let mut g = Game::delayed();
        g.pouch.insert("Item_Arrow".into(), 10);
        item(&mut j, &mut g, &a, taken("Item_Arrow", 5), 0);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        g.in_play = false;
        assert!(j.undo(&a));
        step(&mut j, &mut g, 3);
        g.in_play = true;
        item(&mut j, &mut g, &b, taken("Item_Arrow", 5), 0);
        settle_all(&mut j, &mut g, 4);
        assert_eq!((j.count(&a).undone, j.count(&a).left), (1, 0), "a's 5 given back");
        assert_eq!(g.held("Item_Arrow"), 5);
        assert_eq!(stop(&mut j, &mut g, &b), (1, 0), "b's take was kept, and is given back");
        assert_eq!(g.held("Item_Arrow"), 10);
    }

    /// A bag's contents go back before the bag: the stop of a mod that gave the bomb bag (and the 20 bombs it holds),
    /// took a bomb and gave 5 (1 fit) gives the bomb back while the bag is there, then takes the bag. Undos that all
    /// take back (or all give back) go in one frame, whatever their items.
    #[test]
    fn a_stop_gives_a_bags_contents_back_before_it_takes_the_bag() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::delayed();
        g.bags.insert("Item_Bomb".into(), "Item_BombBag_Small".into());
        g.room.insert("Item_Bomb".into(), 20);
        item(&mut j, &mut g, &a, given("Item_BombBag_Small", 1), 1);
        step(&mut j, &mut g, 1);
        g.pouch.insert("Item_Bomb".into(), 20);
        step(&mut j, &mut g, 2);
        item(&mut j, &mut g, &a, taken("Item_Bomb", 1), 0);
        step(&mut j, &mut g, 3);
        step(&mut j, &mut g, 4);
        item(&mut j, &mut g, &a, given("Item_Bomb", 5), 2);
        step(&mut j, &mut g, 5);
        step(&mut j, &mut g, 6);
        assert_eq!((g.held("Item_BombBag_Small"), g.held("Item_Bomb")), (1, 20));
        assert_eq!(stop(&mut j, &mut g, &a), (3, 0), "all three put back");
        assert_eq!((g.held("Item_BombBag_Small"), g.held("Item_Bomb")), (0, 0));
        // (grants of three items: all taken back at once, counted at the next frame)
        for (k, name) in ["Item_Boomerang", "Item_Slingshot", "Item_Hookshot"].into_iter().enumerate() {
            item(&mut j, &mut g, &a, given(name, 1), 10 + k as u32);
        }
        step(&mut j, &mut g, 7);
        step(&mut j, &mut g, 8);
        assert!(j.undo(&a));
        step(&mut j, &mut g, 20);
        let r = step(&mut j, &mut g, 21);
        assert_eq!((r[0].undone, r[0].waiting), (3, 0), "done at the second frame");
    }

    /// A bag and its contents both given back: the bag first, the contents at the next frame, once the bag shows (a
    /// give with no bag adds nothing). A mod took 10 of 20 bombs, then the bomb bag.
    #[test]
    fn a_stop_gives_the_bag_back_before_its_contents() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::delayed();
        g.bags.insert("Item_Bomb".into(), "Item_BombBag_Small".into());
        g.pouch.insert("Item_BombBag_Small".into(), 1);
        g.pouch.insert("Item_Bomb".into(), 20);
        item(&mut j, &mut g, &a, taken("Item_Bomb", 10), 0);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        item(&mut j, &mut g, &a, taken("Item_BombBag_Small", 1), 0);
        step(&mut j, &mut g, 3);
        step(&mut j, &mut g, 4);
        assert_eq!((g.held("Item_BombBag_Small"), g.held("Item_Bomb")), (0, 0));
        assert_eq!(stop(&mut j, &mut g, &a), (2, 0), "the bag and its 10 bombs given back");
        assert_eq!((g.held("Item_BombBag_Small"), g.held("Item_Bomb")), (1, 10));
    }

    /// A save the game asked for and wrote while an item's undo is in flight (asked, not yet shown by the count) leaves
    /// that undo to finish: it is counted at the next frame and its grant's tag handed back, the save holding the
    /// reversal or not. A save asked and never written (a map's load holds it back) holds no undo up.
    #[test]
    fn a_save_while_an_items_undo_is_in_flight_leaves_it_to_finish() {
        host_sys::fake::reset();
        let (a, b) = (ModId::new("a/mod"), ModId::new("b/mod"));
        let mut j = Journal::new();
        let mut g = Game::delayed();
        item(&mut j, &mut g, &a, given("Item_Boomerang", 1), 7);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        assert!(j.undo(&a));
        step(&mut j, &mut g, 3);
        // (the next frame's save, asked and written at once, before the journal's pass)
        j.save_asked();
        j.saved(1);
        settle_all(&mut j, &mut g, 4);
        assert_eq!(g.held("Item_Boomerang"), 0, "taken back");
        assert_eq!((j.count(&a).undone, j.count(&a).saved), (1, 0));
        assert_eq!(j.grants_undone(), vec![7], "its grant queued again");
        // (a save asked, never written)
        g.pouch.insert("Item_Arrow".into(), 5);
        item(&mut j, &mut g, &b, taken("Item_Arrow", 3), 0);
        step(&mut j, &mut g, 20);
        step(&mut j, &mut g, 21);
        j.save_asked();
        assert_eq!(stop(&mut j, &mut g, &b), (1, 0), "given back, the save not written");
        assert_eq!(g.held("Item_Arrow"), 5);
    }

    /// F4: a running mod that gives an item every frame holds a stopped mod's undo of it up only so long, and then the
    /// undo is left as the game has it, not asked: asked in the same update as the other's give, both would count what
    /// that update moved.
    #[test]
    fn an_undo_held_up_by_a_mod_writing_its_item_every_frame_is_left_after_a_while() {
        host_sys::fake::reset();
        let (a, b) = (ModId::new("a/mod"), ModId::new("b/mod"));
        let mut j = Journal::new();
        let mut g = Game::delayed();
        g.pouch.insert("Item_Arrow".into(), 10);
        item(&mut j, &mut g, &a, taken("Item_Arrow", 5), 0);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        assert!(j.undo(&a));
        for frame in 3..60 {
            item(&mut j, &mut g, &b, given("Item_Arrow", 1), 0);
            step(&mut j, &mut g, frame);
        }
        assert_eq!((j.count(&a).undone, j.count(&a).left), (0, 1), "left, never asked beside b's gives");
        assert!(j.undo_asked.is_empty());
        assert_eq!(g.held("Item_Arrow"), 5 + 57, "b's 57 gives, none of a's 5 given back");
    }

    /// F1: a remove and a grant of one item before one update: the update's count shows what both moved together. The
    /// take moved what it said (what was held, at most what was asked) and the grant the rest, so a stop puts back
    /// just that: 20 bombs with room for 20, 1 taken, 5 given, 1 of which fit.
    #[test]
    fn a_take_and_a_give_of_one_item_before_one_update_count_what_each_moved() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::delayed();
        g.room.insert("Item_Bomb".into(), 20);
        g.pouch.insert("Item_Bomb".into(), 20);
        item(&mut j, &mut g, &a, taken("Item_Bomb", 1), 0);
        item(&mut j, &mut g, &a, given("Item_Bomb", 5), 0);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        assert_eq!(g.held("Item_Bomb"), 20);
        assert_eq!(stop(&mut j, &mut g, &a), (2, 0));
        assert_eq!(g.held("Item_Bomb"), 20, "the 1 given taken back, the 1 taken given back");
    }

    /// F5: mods stopped together have one item's writes undone newest first across them: a's grant, older than b's
    /// remove of part of it, is taken back only once b's remove is given back.
    #[test]
    fn mods_stopped_together_undo_one_items_writes_newest_first_across_them() {
        host_sys::fake::reset();
        let (a, b) = (ModId::new("a/mod"), ModId::new("b/mod"));
        let mut j = Journal::new();
        let mut g = Game::delayed();
        item(&mut j, &mut g, &a, given("Item_Arrow", 10), 0);
        step(&mut j, &mut g, 1);
        item(&mut j, &mut g, &b, taken("Item_Arrow", 5), 0);
        step(&mut j, &mut g, 2);
        step(&mut j, &mut g, 3);
        assert_eq!(g.held("Item_Arrow"), 5);
        assert!(j.undo(&a));
        assert!(j.undo(&b));
        for frame in 4..12 {
            step(&mut j, &mut g, frame);
        }
        assert_eq!(g.held("Item_Arrow"), 0, "b's 5 given back, then a's 10 taken back");
        assert_eq!((j.count(&a).undone, j.count(&a).left), (1, 0));
        assert_eq!((j.count(&b).undone, j.count(&b).left), (1, 0));
    }

    /// F2: a save asked before a stopped mod's undo of a grant's give holds the item: the grant is not queued again,
    /// which a load of that save would give a second time. (One asked after the undo holds what the undo left, and the
    /// grant is queued again: `a_save_while_an_items_undo_is_in_flight_leaves_it_to_finish`.)
    #[test]
    fn a_grant_undone_after_a_save_was_asked_is_not_queued_again() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::delayed();
        item(&mut j, &mut g, &a, given("Item_Boomerang", 1), 7);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        j.save_asked();
        assert_eq!(stop(&mut j, &mut g, &a), (1, 0), "taken back");
        assert_eq!(g.held("Item_Boomerang"), 0);
        j.saved(1);
        assert!(j.grants_undone().is_empty(), "the save holds it: not given again");
    }

    /// A save asked before a grant's undo holds the item for as long as it may come, however late (the game captures its
    /// save at the request): the grant is not queued again while it may, nor once it is written. The next save asked
    /// captures the pouch without the item: a grant still held then (its save never came) is queued again.
    #[test]
    fn a_grant_held_by_a_save_is_queued_again_only_at_the_next_save_asked() {
        host_sys::fake::reset();
        let (a, b) = (ModId::new("a/mod"), ModId::new("b/mod"));
        let mut j = Journal::new();
        let mut g = Game::delayed();
        item(&mut j, &mut g, &a, given("Item_Boomerang", 1), 7);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        j.save_asked();
        assert_eq!(stop(&mut j, &mut g, &a), (1, 0));
        assert!(j.grants_undone().is_empty(), "held while the save may come");
        // (it never came: the next save is asked)
        j.save_asked();
        assert_eq!(j.grants_undone(), vec![7], "the next save lacks it: given again");
        // (written, however late: the save holds it)
        item(&mut j, &mut g, &b, given("Item_Hookshot", 1), 8);
        step(&mut j, &mut g, 10);
        step(&mut j, &mut g, 11);
        j.save_asked();
        assert_eq!(stop(&mut j, &mut g, &b), (1, 0));
        j.saved(1);
        j.save_asked();
        assert!(j.grants_undone().is_empty());
    }

    /// An undo the game answers "not now" frame after frame is left after a while, and holds no other undo up for ever.
    #[test]
    fn an_undo_the_game_never_takes_is_left_after_a_while() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::delayed();
        g.pouch.insert("Item_Arrow".into(), 5);
        item(&mut j, &mut g, &a, taken("Item_Arrow", 3), 0);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        g.not_now = 1000;
        assert!(j.undo(&a));
        for frame in 3..60 {
            step(&mut j, &mut g, frame);
        }
        assert_eq!((j.count(&a).undone, j.count(&a).left), (0, 1));
        assert!(j.undo_asked.is_empty());
    }

    /// A take in the update the game adds the item (a pickup) counts what it took, what it said as far as the count
    /// held before allowed, not the update's sum of both; a stop gives that back.
    #[test]
    fn a_take_in_the_update_of_a_pickup_counts_what_it_took() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::delayed();
        g.pouch.insert("Item_Arrow".into(), 10);
        item(&mut j, &mut g, &a, taken("Item_Arrow", 5), 0);
        // (the pickup, in the same update)
        g.queued.push(("Item_Arrow".into(), 10));
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        assert_eq!(g.held("Item_Arrow"), 15);
        assert_eq!(stop(&mut j, &mut g, &a), (1, 0));
        assert_eq!(g.held("Item_Arrow"), 20, "the 5 taken given back");
    }

    /// A take back in the update the player picks the item up counts as done (it takes what it asked, which was held),
    /// and its grant is queued again.
    #[test]
    fn a_take_back_in_the_update_of_a_pickup_counts_as_done() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let main = MainThread::for_tests();
        let mut j = Journal::new();
        let mut g = Game::delayed();
        item(&mut j, &mut g, &a, given("Item_Arrow", 10), 7);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        assert!(j.undo(&a));
        let _ = j.frame(&main, 3, &mut g);
        g.queued.push(("Item_Arrow".into(), 5));
        g.update();
        settle_all(&mut j, &mut g, 4);
        assert_eq!(g.held("Item_Arrow"), 5);
        assert_eq!((j.count(&a).undone, j.count(&a).left), (1, 0));
        assert_eq!(j.grants_undone(), vec![7]);
    }

    /// F15: a save whose file closed holds the item; a request after it, before its commit, does not queue the grant
    /// its undo took back again (a load of that save would have the item twice), and its commit drops it.
    #[test]
    fn a_grant_held_by_a_closed_save_stays_held_past_a_newer_request() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::delayed();
        item(&mut j, &mut g, &a, given("Item_Boomerang", 1), 7);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        let first = j.save_asked_keeping(&[]); // (A: its file closes)
        assert_eq!(stop(&mut j, &mut g, &a), (1, 0), "taken back, held for A");
        j.save_asked_keeping(&[first]); // (B, before A's commit)
        assert!(j.grants_undone().is_empty(), "A may still commit: held");
        j.saved_at(1, first);
        assert!(j.grants_undone().is_empty(), "A holds the item: not given again");

        // (the same with B asked while the undo's take back waits for the pouch's next update)
        host_sys::fake::reset();
        let mut j = Journal::new();
        let mut g = Game::delayed();
        item(&mut j, &mut g, &a, given("Item_Boomerang", 1), 7);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        let first = j.save_asked_keeping(&[]); // (A: its file closes)
        assert!(j.undo(&a));
        assert!(step(&mut j, &mut g, 100).iter().any(|r| r.waiting > 0), "the take back waits for the count");
        j.save_asked_keeping(&[first]); // (B, before the count and A's commit)
        for frame in 101..108 {
            step(&mut j, &mut g, frame);
        }
        assert_eq!(j.count(&a).undone, 1, "taken back");
        assert!(j.grants_undone().is_empty(), "A may still commit: held");
        j.saved_at(1, first);
        assert!(j.grants_undone().is_empty(), "A holds the item: not given again");
        j.save_asked_keeping(&[]);
        assert!(j.grants_undone().is_empty(), "nor at the next save asked");
    }

    /// A full journal forgets no item write whose count it still waits for: an undo in flight is counted, its grant
    /// queued again.
    #[test]
    fn a_full_journal_forgets_no_undo_in_flight() {
        host_sys::fake::reset();
        let (a, b) = (ModId::new("a/mod"), ModId::new("b/mod"));
        let main = MainThread::for_tests();
        let mut j = Journal::new();
        let mut g = Game::delayed();
        item(&mut j, &mut g, &a, given("Item_Arrow", 1), 7);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        for h in 0..u32::try_from(WRITES_MAX - 1).unwrap() {
            j.write(&main, &b, flag(h + 1, 0, 1));
        }
        assert!(j.undo(&a));
        step(&mut j, &mut g, 3);
        j.write(&main, &b, flag(u32::try_from(WRITES_MAX).unwrap() + 1, 0, 1));
        settle_all(&mut j, &mut g, 4);
        assert_eq!((j.count(&a).undone, j.count(&a).left), (1, 0));
        assert_eq!(j.grants_undone(), vec![7]);
    }

    /// F6: an event that starts in the update a grant's give shows in does not hold its count back: the count is read
    /// at the next frame (it can be read in an event, though not changed), so what the event adds later (a bigger
    /// quiver, filled) is not counted the grant's.
    #[test]
    fn a_grants_count_is_read_in_an_event_not_after_it() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::delayed();
        g.room.insert("Item_Arrow".into(), 30);
        g.pouch.insert("Item_Arrow".into(), 28);
        item(&mut j, &mut g, &a, given("Item_Arrow", 5), 0);
        step(&mut j, &mut g, 1);
        assert_eq!(g.held("Item_Arrow"), 30, "2 of the 5 fit");
        g.in_event = true;
        step(&mut j, &mut g, 2);
        // (the event: a bigger quiver, filled)
        g.room.insert("Item_Arrow".into(), 40);
        g.pouch.insert("Item_Arrow".into(), 40);
        step(&mut j, &mut g, 3);
        g.in_event = false;
        assert_eq!(stop(&mut j, &mut g, &a), (1, 0));
        assert_eq!(g.held("Item_Arrow"), 38, "the grant's 2 taken back");
    }

    /// F8: a give the game's update shows moved nothing (a rupee, which goes to the wallet) makes a full journal forget
    /// none of its writes: the oldest is forgotten only for a change the count shows.
    #[test]
    fn a_give_that_moved_nothing_forgets_no_write_of_a_full_journal() {
        host_sys::fake::reset();
        let (a, b) = (ModId::new("a/mod"), ModId::new("b/mod"));
        let main = MainThread::for_tests();
        let mut j = Journal::new();
        let mut g = Game::delayed();
        for h in 0..u32::try_from(WRITES_MAX).unwrap() {
            j.write(&main, &a, flag(h + 1, 0, 1));
        }
        let shown = g.held("Item_Rupee");
        j.write_item(&main, &b, given("Item_Rupee", 5), shown, 0);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        assert!(!j.count(&a).partial, "none of a's writes forgotten");
        assert_eq!((j.count(&a).unsaved, j.count(&b).unsaved), (WRITES_MAX, 0));
        // (a give the count shows: the oldest write makes room for it)
        item(&mut j, &mut g, &b, given("Item_Arrow", 1), 0);
        step(&mut j, &mut g, 3);
        step(&mut j, &mut g, 4);
        assert!(j.count(&a).partial);
        assert_eq!((j.count(&a).unsaved, j.count(&b).unsaved), (WRITES_MAX - 1, 1));
    }

    /// L4: an undo counts as put back only what the game's count then shows: a give back the pouch has no room for is
    /// left, not undone; one the game cannot take now waits and is asked again.
    #[test]
    fn an_undo_counts_what_the_pouch_shows_it_put_back() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::delayed();
        g.pouch.insert("Item_Boomerang".into(), 1);
        item(&mut j, &mut g, &a, taken("Item_Boomerang", 1), 0);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        // (no room for it now: the action finishes and adds nothing)
        g.room.insert("Item_Boomerang".into(), 0);
        assert_eq!(stop(&mut j, &mut g, &a), (0, 1), "left: nothing was put back");
        assert_eq!(g.held("Item_Boomerang"), 0);
        g.room.clear();
        g.pouch.insert("Item_Arrow".into(), 5);
        item(&mut j, &mut g, &a, taken("Item_Arrow", 3), 0);
        step(&mut j, &mut g, 3);
        step(&mut j, &mut g, 4);
        g.not_now = 2;
        assert_eq!(stop(&mut j, &mut g, &a), (1, 0), "asked again until the game could");
        assert_eq!(g.held("Item_Arrow"), 5);
    }

    /// An item write counts what the game's next update shows it moved, at most what the action said: a grant of five
    /// bombs with room for one counts one, a rupee (the wallet's, no pouch count) none, and two removes of one
    /// Boomerang before the update (each read the count as 1) one between them. A gift's item (another than the one
    /// asked) is the one counted and undone.
    #[test]
    fn an_item_write_counts_what_the_pouchs_next_update_shows() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::delayed();
        g.pouch.insert("Item_Bomb".into(), 19);
        g.room.insert("Item_Bomb".into(), 20);
        item(&mut j, &mut g, &a, given("Item_Bomb", 5), 0);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        assert_eq!(g.held("Item_Bomb"), 20);
        assert_eq!(stop(&mut j, &mut g, &a), (1, 0));
        assert_eq!(g.held("Item_Bomb"), 19, "the one bomb that fit taken back, not five");
        // (a rupee: the wallet's, the pouch's count never moves)
        j.write_item(&MainThread::for_tests(), &a, given("Obj_Rupee_Red", 1), 0, 0);
        step(&mut j, &mut g, 3);
        step(&mut j, &mut g, 4);
        assert_eq!(j.count(&a).unsaved, 0, "nothing an undo could take back");
        // (two removes of the one Boomerang before the update)
        g.pouch.insert("Item_Boomerang".into(), 1);
        item(&mut j, &mut g, &a, taken("Item_Boomerang", 1), 0);
        item(&mut j, &mut g, &a, taken("Item_Boomerang", 1), 0);
        step(&mut j, &mut g, 5);
        step(&mut j, &mut g, 6);
        assert_eq!(j.count(&a).unsaved, 1, "one Boomerang taken");
        assert_eq!(stop(&mut j, &mut g, &a), (1, 0));
        assert_eq!(g.held("Item_Boomerang"), 1, "one given back, not two");
        // (a gift: the Boomerang asked, the bombs added in its place: the items service writes the bombs' give, as
        // give_of says them (game-core's a_give_a_gift_changed_is_the_gifts_item))
        g.pouch.insert("Item_Bomb".into(), 3);
        g.room.clear();
        item(&mut j, &mut g, &a, given("Item_Bomb", 5), 0);
        step(&mut j, &mut g, 7);
        step(&mut j, &mut g, 8);
        assert_eq!(stop(&mut j, &mut g, &a), (1, 0));
        assert_eq!((g.held("Item_Bomb"), g.held("Item_Boomerang")), (3, 1), "the gift's bombs taken back");
    }

    /// L5: the undo that takes back a grant's give hands its tag to the items service, which queues it again.
    #[test]
    fn an_undo_that_takes_back_a_grant_tells_its_tag() {
        host_sys::fake::reset();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::delayed();
        item(&mut j, &mut g, &a, given("Item_Boomerang", 1), 7);
        item(&mut j, &mut g, &a, given("Item_Bomb", 1), 0);
        step(&mut j, &mut g, 1);
        step(&mut j, &mut g, 2);
        assert!(j.grants_undone().is_empty());
        assert_eq!(stop(&mut j, &mut g, &a), (2, 0));
        assert_eq!(j.grants_undone(), [7], "the keyed grant's tag, once");
        assert!(j.grants_undone().is_empty());
    }

    fn flag(hash: u32, before: i64, after: i64) -> Write {
        Write::Flag { hash, kind: FlagKind::Int, name: "f".into(), before, after }
    }

    #[test]
    fn undo_puts_back_newest_first_where_the_game_still_holds_the_mods_value() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let (a, b) = (ModId::new("a/mod"), ModId::new("b/mod"));
        let mut j = Journal::new();
        let mut g = Game::default();
        j.write(&main, &a, flag(1, 0, 5));
        j.write(&main, &a, flag(1, 5, 7));
        j.write(&main, &a, flag(2, 0, 3));
        g.flags.insert(1, 7);
        g.flags.insert(2, 9); // (changed by the game since)
        j.write(&main, &b, flag(3, 0, 1));
        assert_eq!(j.count(&a).unsaved, 2, "flag 1's two writes are one entry");
        assert!(j.undo(&a));
        let r = j.frame(&main, 10, &mut g);
        assert_eq!(r[0].undone, 1);
        assert_eq!(r[0].left, 1);
        assert_eq!(g.flags[&1], 0, "back to its first value");
        assert_eq!(g.flags[&2], 9, "left as the game has it");
        assert_eq!(j.count(&a).unsaved, 0);
        assert_eq!(j.count(&b).unsaved, 1, "another mod's are kept");
    }

    #[test]
    fn a_write_made_again_to_the_same_bytes_is_one_entry() {
        let main = MainThread::for_tests();
        let a = ModId::new("system/cheats");
        let mut j = Journal::new();
        for v in 1..=200u8 {
            j.write(&main, &a, Write::Memory { addr: 0x1000, was: vec![v - 1], now: vec![v] });
        }
        assert_eq!(j.count(&a).unsaved, 1, "one entry for the 200 writes");
        j.write(&main, &a, Write::Memory { addr: 0x1001, was: vec![0], now: vec![1] });
        assert_eq!(j.count(&a).unsaved, 2, "another address is another entry");
    }

    #[test]
    fn a_flag_written_every_frame_is_one_entry_and_leaves_the_others() {
        let main = MainThread::for_tests();
        let (a, b) = (ModId::new("a/mod"), ModId::new("b/mod"));
        let mut j = Journal::new();
        j.write(&main, &b, flag(9, 0, 1));
        for v in 1..=2 * WRITES_MAX as i64 {
            j.write(&main, &a, flag(1, v - 1, v));
        }
        assert_eq!(j.count(&a).unsaved, 1, "one entry for every write of flag 1");
        assert_eq!(
            j.count(&b),
            Counts { unsaved: 1, saved: 0, partial: false, ..Counts::default() },
            "another mod's entry is kept"
        );
        j.write(&main, &a, flag(1, 2 * WRITES_MAX as i64, 0));
        assert_eq!(j.count(&a).unsaved, 0, "back to its first value: nothing to undo");
        // (a save between: a new entry from there)
        j.write(&main, &a, flag(1, 0, 1));
        j.save_asked();
        j.saved(0);
        j.write(&main, &a, flag(1, 1, 2));
        assert_eq!(j.count(&a), Counts { unsaved: 1, saved: 1, partial: false, ..Counts::default() });
        assert_eq!(j.counts().lock().unwrap()[&a].unsaved, 1, "published");
    }

    #[test]
    fn a_hot_reloads_new_write_stands_over_the_old_instances_waiting_undo() {
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::default();
        j.write(&main, &a, flag(1, 0, 4));
        g.flags.insert(1, 4);
        assert!(j.undo(&a), "the old instance stopped");
        // (the new instance writes the same value before the undo is made)
        j.write(&main, &a, flag(1, 4, 4));
        j.frame(&main, 1, &mut g);
        assert_eq!(g.flags[&1], 4, "the new write stands");
        assert_eq!(j.count(&a).unsaved, 1, "and is the new instance's to undo");
        assert!(j.undo(&a));
        j.frame(&main, 2, &mut g);
        assert_eq!(g.flags[&1], 0, "stopping it puts back what the game had before either");
    }

    #[test]
    fn another_mods_native_write_blocks_inheritance_but_the_old_undo_cannot_overwrite_a_restart() {
        use game_core::magic::Meter;

        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let b = ModId::new("b/mod");
        let mut journal = Journal::new();
        let meter = |current| Meter { current, capacity: 240 };
        let change = |before, after| {
            Write::Native(NativeWrite::Magic(NativeChange { before: meter(before), after: meter(after) }))
        };
        let mut game = Game { meter: Some(meter(80)), ..Game::default() };

        journal.write(&main, &a, change(40, 80));
        assert!(journal.undo(&a));
        assert_eq!(journal.frame(&main, 1, &mut game)[0].waiting, 1);

        game.in_play = true;
        journal.write(&main, &b, change(80, 120));
        journal.write(&main, &a, change(120, 80));
        journal.frame(&main, 2, &mut game);
        assert_eq!(game.meter, Some(meter(80)), "the restarted mod still owns its confirmed value");
        assert!(journal.undo(&a));
        journal.frame(&main, 3, &mut game);
        assert_eq!(game.meter, Some(meter(120)), "the other mod's value is restored");
    }

    #[test]
    fn memory_writes_are_not_made_lasting_by_a_save() {
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        j.write(&main, &a, Write::Memory { addr: 0x1000, was: vec![0], now: vec![1] });
        j.write(&main, &a, flag(1, 0, 1));
        j.save_asked();
        j.saved(0);
        assert_eq!(j.count(&a), Counts { unsaved: 1, saved: 1, ..Counts::default() }, "the bytes stay undoable");
        j.loaded(0);
        assert_eq!(j.count(&a), Counts { unsaved: 0, saved: 1, ..Counts::default() }, "a load drops them");
    }

    #[test]
    fn a_new_game_or_the_title_drops_every_write() {
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        j.write(&main, &a, Write::ItemGiven { item: "Bomb".into(), count: 2 });
        j.write(&main, &a, flag(1, 0, 1));
        j.playthrough_gone();
        assert_eq!(j.count(&a), Counts::default());
        assert!(!j.undo(&a), "nothing of the old playthrough is undone in the next");
    }

    #[test]
    fn an_undo_waiting_for_play_leaves_what_the_mod_writes_after_it_starts_again() {
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::default();
        g.pouch.insert("Bomb".into(), 5);
        j.write(&main, &a, Write::ItemGiven { item: "Bomb".into(), count: 2 });
        j.write(&main, &a, flag(1, 0, 4));
        g.flags.insert(1, 4);
        assert!(j.undo(&a));
        assert_eq!(j.frame(&main, 1, &mut g)[0].waiting, 1);
        assert_eq!(g.flags[&1], 0, "the flag put back at once");
        // (the mod started again, out of play: it writes the flag again, and another)
        j.write(&main, &a, flag(1, 0, 6));
        j.write(&main, &a, flag(2, 0, 1));
        g.flags.insert(1, 6);
        g.flags.insert(2, 1);
        g.in_play = true;
        let r = j.frame(&main, 2, &mut g);
        assert_eq!((r[0].undone, r[0].left, r[0].waiting), (0, 0, 1), "the bombs asked");
        assert_eq!(g.pouch["Bomb"], 3);
        let r = j.frame(&main, 3, &mut g);
        assert_eq!((r[0].undone, r[0].left, r[0].waiting), (1, 0, 0), "only the bombs, once the count shows them");
        assert_eq!((g.flags[&1], g.flags[&2]), (6, 1), "the new run's writes are kept");
        assert_eq!(j.count(&a).unsaved, 2);
    }

    #[test]
    fn saves_keep_what_was_saved_and_a_load_drops_the_rest() {
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        j.write(&main, &a, flag(1, 0, 1));
        j.save_asked();
        j.write(&main, &a, flag(2, 0, 1));
        j.saved(0);
        assert_eq!(j.count(&a), Counts { unsaved: 1, saved: 1, partial: false, ..Counts::default() });
        j.loaded(0);
        assert_eq!(j.count(&a), Counts { unsaved: 0, saved: 1, partial: false, ..Counts::default() });
    }

    /// A stop after a save undoes only what came after it, the saved write left as the game has it; after a load, the
    /// writes the load dropped are never undone; the stop's summary counts what was put back and what was left.
    #[test]
    fn a_stop_undoes_only_the_writes_not_saved_and_none_a_load_dropped() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::default();
        j.write(&main, &a, flag(1, 0, 1));
        g.flags.insert(1, 1);
        j.save_asked();
        j.saved(0);
        j.write(&main, &a, flag(2, 0, 4));
        g.flags.insert(2, 4);
        j.write(&main, &a, flag(3, 0, 6));
        g.flags.insert(3, 8); // (changed by the game since)
        assert!(j.undo(&a));
        let r = j.frame(&main, 1, &mut g);
        assert_eq!((r[0].undone, r[0].left), (1, 1));
        assert_eq!((g.flags[&1], g.flags[&2], g.flags[&3]), (1, 0, 8), "the saved one and the changed one stay");
        let c = j.count(&a);
        assert_eq!((c.undone, c.left, c.saved, c.unsaved), (1, 1, 1, 0), "the page's summary");
        // (a load: what it dropped is not the game's any more, and a later stop puts nothing back)
        j.write(&main, &a, flag(4, 0, 2));
        g.flags.insert(4, 2);
        j.loaded(0);
        assert!(!j.undo(&a), "nothing left to undo");
        assert!(j.frame(&main, 2, &mut g).is_empty());
        assert_eq!(g.flags[&4], 2);
        assert_eq!(j.count(&a), Counts { saved: 1, ..Counts::default() }, "a new stop: its own summary");
    }

    #[test]
    fn a_flag_not_ready_waits_and_is_put_back_once_it_is() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::default();
        j.write(&main, &a, flag(7, 480, 120));
        g.flags.insert(7, 120);
        g.not_ready.push(7);
        assert!(j.undo(&a));
        // (Link's magic with his record not there: neither undone nor dropped, the flag untouched)
        for frame in 1..=3 {
            let r = j.frame(&main, frame, &mut g);
            assert_eq!((r[0].undone, r[0].left, r[0].waiting), (0, 0, 1), "frame {frame}");
        }
        assert_eq!(g.flags[&7], 120);
        assert_eq!(j.count(&a).unsaved, 1, "kept");
        g.not_ready.clear();
        let r = j.frame(&main, 4, &mut g);
        assert_eq!((r[0].undone, r[0].left, r[0].waiting), (1, 0, 0));
        assert_eq!(g.flags[&7], 480);
        assert_eq!(j.count(&a).unsaved, 0);
    }

    #[test]
    fn items_wait_for_play() {
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mut g = Game::default();
        g.pouch.insert("Bomb".into(), 5);
        j.write(&main, &a, Write::ItemGiven { item: "Bomb".into(), count: 2 });
        j.undo(&a);
        assert_eq!(j.frame(&main, 1, &mut g)[0].waiting, 1);
        g.in_play = true;
        assert_eq!(j.frame(&main, 2, &mut g)[0].waiting, 1, "asked");
        assert_eq!(g.pouch["Bomb"], 3);
        assert_eq!(j.frame(&main, 3, &mut g)[0].undone, 1, "counted once the count shows it");
    }

    #[test]
    fn a_full_journal_forgets_the_oldest_and_says_at_least() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        for i in 0..=WRITES_MAX as u32 {
            j.write(&main, &a, flag(i, 0, 1));
        }
        let c = j.count(&a);
        assert_eq!(c.unsaved, WRITES_MAX);
        assert!(c.partial);
    }

    #[test]
    fn live_effects_come_back_newest_first_and_done_ones_leave() {
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        let mk = |w: &str| Live { what: w.into(), undo: Box::new(|_, _| {}) };
        j.live(&main, &a, mk("one"));
        let two = j.live(&main, &a, mk("two"));
        j.live(&main, &a, mk("three"));
        assert!(j.live_done(two).is_some());
        let order: Vec<_> = j.take_live(&a).into_iter().map(|l| l.what).collect();
        assert_eq!(order, ["three", "one"]);
        assert!(j.take_live(&a).is_empty());
    }

    /// A writes X 0→1, B 1→2, A 2→3: A's second write is a new entry, so stopping A puts back only its own last
    /// write (3→2), and B's change stays B's to undo.
    #[test]
    fn a_write_is_not_merged_past_another_mods_write_of_the_same_place() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let (a, b) = (ModId::new("a/mod"), ModId::new("b/mod"));
        let mut j = Journal::new();
        let mut g = Game::default();
        j.write(&main, &a, flag(1, 0, 1));
        j.write(&main, &b, flag(1, 1, 2));
        j.write(&main, &a, flag(1, 2, 3));
        g.flags.insert(1, 3);
        assert_eq!(j.count(&a).unsaved, 2, "a new entry past B's");
        assert!(j.undo(&a));
        let r = j.frame(&main, 1, &mut g);
        assert_eq!((r[0].undone, r[0].left), (1, 1));
        assert_eq!(g.flags[&1], 2, "B's live change kept");
        assert!(j.undo(&b));
        let r = j.frame(&main, 2, &mut g);
        assert_eq!((r[0].undone, r[0].left), (1, 0), "B's change is B's to undo");
        assert_eq!(g.flags[&1], 1);
        // (memory: the same rule, over overlapping bytes)
        j.write(&main, &a, Write::Memory { addr: 0x10, was: vec![0, 0], now: vec![1, 1] });
        j.write(&main, &b, Write::Memory { addr: 0x11, was: vec![1], now: vec![2] });
        j.write(&main, &a, Write::Memory { addr: 0x10, was: vec![1, 2], now: vec![3, 3] });
        assert_eq!(j.count(&a).unsaved, 2);
    }

    #[test]
    fn a_memory_write_back_to_its_first_bytes_is_dropped() {
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        j.write(&main, &a, Write::Memory { addr: 0x10, was: vec![0], now: vec![1] });
        j.write(&main, &a, Write::Memory { addr: 0x10, was: vec![1], now: vec![0] });
        assert_eq!(j.count(&a), Counts::default());
    }

    #[test]
    fn a_load_keeps_only_the_loaded_slots_saved_writes() {
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        j.write(&main, &a, flag(1, 0, 1));
        j.save_asked();
        j.saved(0);
        j.write(&main, &a, flag(2, 0, 1));
        j.save_asked();
        j.saved(1);
        assert_eq!(j.count(&a).saved, 2);
        j.loaded(1);
        assert_eq!(j.count(&a), Counts { saved: 1, ..Counts::default() });
    }

    #[test]
    fn a_write_saved_while_undoing_is_not_undoing_any_more() {
        let main = MainThread::for_tests();
        let a = ModId::new("a/mod");
        let mut j = Journal::new();
        j.write(&main, &a, Write::ItemGiven { item: "Bomb".into(), count: 1 });
        j.save_asked();
        assert!(j.undo(&a));
        j.saved(0);
        assert!(j.writes.iter().all(|e| !e.undoing));
    }

    impl Journal {
        pub(crate) fn overlap_regression_hold_undone(&mut self, ask: impl FnOnce(&mut Journal)) {
            let a = ModId::new("me/mod");
            let mut g = Game::delayed();
            item(self, &mut g, &a, given("Item_Bomb", 1), 7);
            step(self, &mut g, 1);
            step(self, &mut g, 2);
            assert_eq!(g.held("Item_Bomb"), 1);
            ask(self);
            assert_eq!(stop(self, &mut g, &a), (1, 0));
            assert_eq!(g.held("Item_Bomb"), 0, "the delayed game undid the grant");
            assert!(self.grants_undone().is_empty(), "the grant still waits for that first request");
        }
    }
}
