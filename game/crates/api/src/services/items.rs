//! `longshot/items` (items.c): the item service's events, and the mods' grants with their queue kept on the PC.
//!
//! **Events.** The game-core item watch runs for active item event listeners or mods that can grant items. After
//! `update`, each check fires `items.checked`, each add `items.granted`, in the order the game made them.
//!
//! **Grants.** `grant(item, { count, key })` queues (mod, item, count, key) in one of three states: queued (waits; one
//! grant a frame is given when the game can take one and its mod runs), given (the game took it since its last save: a
//! save loaded puts it back to queued, and so does the game's next start) and saved (the game saved after it was
//! given: a grant with a key is kept so for ever, so the key stays known; one without is dropped then). A grant the game
//! takes nothing of (its action finishes, nothing added) waits for room, unless the game has no pouch content of its
//! name (no `PouchActorInfo` row as the mods' layers serve it, and no running mod's content item): it is dropped then
//! ([`Services::pouch_content`]).
//!
//! **Save slots.** Each grant belongs to the save slot whose playthrough was loaded when it was made (storage's
//! `slot()`: the slot last loaded or saved), and is given only while that slot's playthrough is the one played: a
//! multiworld's items follow the save they were sent to. A grant made with no slot's playthrough loaded (the title
//! screen, a new game not saved yet) belongs to none: it is given in whatever is played, and takes the slot the game next
//! loads or saves. A queued one whose key its mod has in that slot already is dropped then (`known`); a given or saved
//! one takes the slot, and the other row of its key there goes. Keys are known per mod and slot. `pending()` counts the
//! grants the current slot would be given. After a save is loaded, nothing is given until storage has seen which slot
//! it was (or [`RELOAD_WAIT_FRAMES`] passed), so an old slot's grant is not given into the new one.
//!
//! Storage tells what became of each slot ([`crate::storage::SlotChange`]): a slot deleted, or a new playthrough in it
//! (a new game made there, or a new game saved over it), drops its saved grants and hands its queued and given ones to
//! no slot; the played playthrough saved into another slot copies its saved and given grants there (its given ones are
//! queued again in the slot it came from, whose file does not have them), and its queued ones stay with that slot.
//!
//! **Save trees.** Slots are numbered within one tree of saves, and each launcher profile, and each save profile of a
//! mod's own, has a tree of its own: so the queue is one file per tree ([`journal_path`]), and a grant made in one
//! profile's slot 4 is never given in another's slot 4. A run with neither keeps the user folder's file, as before; no
//! other run reads that one, which held every profile's grants (an older Longshot's): its grants of no slot would be
//! given in whatever is played.
//!
//! The queue is one file of its tree, `longshot_mod_items.txt`, written whole at a frame's end when it
//! changed: one line a grant, `<q|g|s> <slot> <count> <mod id> <item> <key>`, the slot `-` for none, `*` for every slot
//! and the key %-escaped and `-` for none. A line of five fields (an older file's, with no slot) reads as belonging to
//! none, and a saved one with a key as known in every slot (`*`), so nothing granted before is granted twice in any slot.
//!
//! **A mod's tests** call as `tests:<id>` and hold their mod's grants: their grants and `pending()` are their mod's
//! ([`owner_of`]), given while it runs, its keys theirs; a Promise of theirs is the runner's. A grant their setup API
//! made (`game.give`, with the runner's own `items.grant`) is given while its run goes on, though the mod lacks
//! `items.grant`; the mod's others are not. A grant a test made is kept for that test run only: never in the file (a
//! test run's grant, given or never saved, is not given again in a later game's play), and dropped when the run ends (a
//! second run in the same game finds none of its keys known). A test's row makes none of the mod's own grants `known`,
//! as it goes when the run ends; one given whose add is reported after the run ended is kept by its tag (`unreported`)
//! through the poll that reports it, or for a while when none comes.

use std::collections::{HashMap, HashSet};
use std::path::PathBuf;
use std::sync::{Arc, Mutex, PoisonError};

use game_sites::MainThread;

use crate::bindings::{
    EquipmentChangedEvent, EquipmentSlot, EventId, GameMode, GrantOptions, GrantResult, ItemCheckedEvent,
    ItemChecksReset, ItemGrantedEvent, ItemReason, ItemsApi, Permission, RemoveOptions,
};
use crate::call::{CallCx, ModId, Promise};
use crate::error::{ApiError, ApiResult, ErrorClass};
use crate::journal::Write;
use crate::script::ScriptHost;
use crate::storage::ItemSave;
use crate::value::ToValue;

use super::Services;

/// Grants kept at most.
pub const GRANTS_MAX: usize = 65_536;
/// The longest key, in bytes.
pub const KEY_MAX: usize = 200;
/// Distinct grant keys one mod keeps at most, across all slots.
pub const KEYED_PER_MOD: usize = 16_384;
/// Frames after a give in which a reload only the flags tell of leaves it given (giving can read as a load).
pub const GIVEN_GRACE_FRAMES: i64 = 600;
/// Frames a grant waits after a full pouch took nothing of it.
pub const FULL_RETRY_FRAMES: i64 = 300;
/// Frames a grant the game took nothing of waits while whether the game has pouch content of its name is read.
pub const POUCH_ASK_FRAMES: i64 = 10;
/// Answers of whether the game has pouch content of a name, kept at most: past them, the answers read are let go (the
/// reads still running kept) and a name is asked again on its next try.
pub const POUCH_ASKED_MAX: usize = 1024;
/// Names whose pouch content is read at once, at most: another name's grant waits [`POUCH_ASK_FRAMES`] for a turn.
pub const POUCH_READS_MAX: usize = 8;
/// The table of the game's pouch contents (`RSDB/PouchActorInfo`), one row an item.
const POUCH_TABLE: &str = "PouchActorInfo";
/// The queue's file's name, in its save tree's folder ([`journal_path`]).
pub const JOURNAL_NAME: &str = "longshot_mod_items.txt";
/// The file's most bytes read.
pub const JOURNAL_MAX: usize = GRANTS_MAX * 820;
/// Frames giving waits after a save was loaded for storage to see which slot it was.
pub const RELOAD_WAIT_FRAMES: i64 = 30;
/// Frames the adds of a given grant a test run's end took out of the queue are waited for: one the game never reports
/// (a song known already) is let go then.
pub const UNREPORTED_FRAMES: i64 = 600;
/// The slot of a saved grant with a key known in every slot (an older file's, from before grants had a slot).
pub const EVERY_SLOT: i32 = -1;
/// Grants a save dropped kept by tag, for an add reported after the save.
const RECENT: usize = 64;
/// Pickup windows waiting to be shown, at most (the game shows one at a time); more are not shown.
pub const SHOWS_MAX: usize = 16;
/// Frames a pickup window waits for its turn before it is let go (it would show long after the item came).
pub const SHOW_WAIT_FRAMES: i64 = 1800;
/// Frames the game must have been in play, out of a load and an event, while windows wait (counted again from the
/// first one queued, so no count from before a load is carried into its arrival) before a pickup window is asked: a map's
/// arrival reads as play for a few frames between its load and its arrival event, and a request taken then stopped the
/// window until the next save load (seen in the game, 2026-12-08).
pub const SHOW_SETTLE_FRAMES: i64 = 60;
/// Frames of settled play the pickup window may look busy with none of its fields changing before it is taken as
/// stuck and asked anyway: a window left in a map change keeps its fields as they were (a request waiting, or its
/// timers part way) and does not run until a request comes; one that runs changes them every frame.
pub const SHOW_STUCK_FRAMES: i64 = 30;

/// A pickup window to show, for a grant given with `show` (not kept in the file: a grant given again after a restart,
/// or after a save is loaded, shows none).
#[derive(Debug, Clone, PartialEq, Eq)]
struct Show {
    owner: String,
    item: String,
    /// The frame its grant was given.
    at: i64,
    /// Its grant's tag when given: the window goes when that grant goes back to queued.
    tag: u32,
}

/// A grant's state.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GrantState {
    /// Waits to be given.
    Queued,
    /// Given since the last save.
    Given,
    /// In a save.
    Saved,
}

impl GrantState {
    fn char(self) -> char {
        match self {
            GrantState::Queued => 'q',
            GrantState::Given => 'g',
            GrantState::Saved => 's',
        }
    }
}

/// One grant.
#[derive(Debug)]
pub struct Grant {
    /// The mod's id.
    pub owner: String,
    /// Its key ("" none).
    pub key: String,
    /// The item's name.
    pub item: String,
    /// How many.
    pub count: i32,
    /// Its state.
    pub state: GrantState,
    /// The save slot it belongs to (`None`: none yet).
    pub slot: Option<i32>,
    tag: u32,
    retry: i64,
    given_at: i64,
    told_full: bool,
    /// Made by a mod's tests: kept for this session only, not written to the file.
    from_tests: bool,
    /// Made by a test runner's setup (`game.give`), its run: given while that runner is, though the mod lacks
    /// `items.grant` ([`crate::perms::Perms::setup_runs`]).
    setup_run: Option<u64>,
    /// Given, and the game's add of it reported (its `items.granted` fired).
    reported: bool,
    /// The game's pickup window shows it once given (`GrantOptions.show`; not kept in the file).
    show: bool,
    promise: Option<Promise>,
    /// The runtime whose Promise it is (a mod's tests' grant is the mod's, its Promise the runner's): let go when that
    /// one stops.
    promise_of: String,
}

impl Grant {
    fn new(owner: &str, item: &str, count: i32, key: &str, state: GrantState) -> Self {
        Self {
            owner: owner.into(),
            key: key.into(),
            item: item.into(),
            count,
            state,
            slot: None,
            tag: 0,
            retry: 0,
            given_at: 0,
            told_full: false,
            from_tests: false,
            setup_run: None,
            reported: false,
            show: false,
            promise: None,
            promise_of: String::new(),
        }
    }

    fn settle(&mut self, r: GrantResult) {
        if let Some(p) = self.promise.take() {
            crate::bindings::resolve::items_grant(p, r);
        }
    }
}

/// A key %-escaped: `[A-Za-z0-9._~:/]` as they are, every other byte `%XX`; `-` for none.
#[must_use]
pub fn key_escape(key: &str) -> String {
    if key.is_empty() {
        return "-".into();
    }
    let mut out = String::new();
    for b in key.bytes() {
        if b.is_ascii_alphanumeric() || b"._~:/".contains(&b) {
            out.push(char::from(b));
        } else {
            out.push_str(&format!("%{b:02X}"));
        }
    }
    out
}

/// An escaped key back; `None` when it is not one [`key_escape`] writes.
#[must_use]
pub fn key_unescape(s: &str) -> Option<String> {
    if s == "-" {
        return Some(String::new());
    }
    let b = s.as_bytes();
    let mut out = Vec::new();
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'%' {
            let hex = std::str::from_utf8(b.get(i + 1..i + 3)?).ok()?;
            out.push(u8::from_str_radix(hex, 16).ok()?);
            i += 3;
        } else {
            out.push(b[i]);
            i += 1;
        }
    }
    let k = String::from_utf8(out).ok()?;
    (!k.is_empty() && k.len() <= KEY_MAX).then_some(k)
}

/// One line of the file as a grant; `None` when it is not one the file holds. A given grant reads as queued (a new
/// start begins from a save, which does not have it).
#[must_use]
pub fn parse_line(line: &str) -> Option<Grant> {
    let n = line.split_ascii_whitespace().count();
    let mut parts = line.split_ascii_whitespace();
    let st = parts.next()?;
    let slot = match n {
        5 => None,
        6 => match parts.next()? {
            "-" => None,
            "*" => Some(EVERY_SLOT),
            v => Some(v.parse::<i32>().ok().filter(|s| (0..crate::storage::SLOTS).contains(s))?),
        },
        _ => return None,
    };
    let count: i32 = parts.next()?.parse().ok()?;
    let owner = parts.next()?;
    let item = parts.next()?;
    let key = key_unescape(parts.next()?)?;
    if parts.next().is_some() || !(1..=999).contains(&count) || owner.len() > 127 || !game_core::items::name_ok(item) {
        return None;
    }
    let state = match st {
        "q" | "g" => GrantState::Queued,
        "s" => GrantState::Saved,
        _ => return None,
    };
    let mut g = Grant::new(owner, item, count, &key, state);
    g.slot = slot;
    if n == 5 && state == GrantState::Saved && !key.is_empty() {
        g.slot = Some(EVERY_SLOT);
    }
    // (only a saved grant with a key is known everywhere)
    if g.slot == Some(EVERY_SLOT) && (state != GrantState::Saved || key.is_empty()) {
        return None;
    }
    Some(g)
}

/// The queue as the file's text: every grant but those a mod's tests made (this session's only).
#[must_use]
pub fn format(grants: &[Grant]) -> String {
    let mut out =
        String::from("# Longshot: the grants of script mods (items.grant). Written by the game: do not edit.\n");
    for g in grants.iter().filter(|g| !g.from_tests) {
        let slot = match g.slot {
            None => "-".to_owned(),
            Some(EVERY_SLOT) => "*".to_owned(),
            Some(s) => s.to_string(),
        };
        out.push_str(&format!("{} {slot} {} {} {} {}\n", g.state.char(), g.count, g.owner, g.item, key_escape(&g.key)));
    }
    out
}

/// The items service's state.
#[derive(Default)]
pub(crate) struct ItemsService {
    grants: Vec<Grant>,
    read: bool,
    frozen: bool,
    dirty: bool,
    next_tag: u32,
    recent: Vec<(u32, String)>,
    /// The given grants a test run's end took out of the queue whose adds the game has yet to report: each its tag,
    /// owner, key ("": none) and the frame it was kept at, so its `items.granted` still names them. Kept through the
    /// poll that reports it (every add of its tag there), or for [`UNREPORTED_FRAMES`] when none comes.
    unreported: Vec<(u32, String, String, i64)>,
    frames: i64,
    /// Storage's save serial at the last step.
    last_serial: u32,
    checks_reset: bool,
    /// After a reload storage had not yet seen: its serial then and the frame giving waits until.
    hold: Option<(u32, i64)>,
    /// Pickup windows to show, oldest first.
    shows: Vec<Show>,
    /// Said that the pickup windows waiting were the most kept.
    told_shows_full: bool,
    /// Frames in a row the game has been in play, out of a load and an event ([`SHOW_SETTLE_FRAMES`]).
    settled: i64,
    /// The pickup window as last read while windows waited, and for how many frames in a row it read so
    /// ([`SHOW_STUCK_FRAMES`]).
    window_seen: Option<game_core::items::Window>,
    window_same: i64,
    /// For each name a give took nothing of, whether the game has pouch content of it ([`Services::pouch_content`]),
    /// as asked under one revision of what the reader serves; shared with the threads that read.
    pouch_rows: Arc<Mutex<HashMap<String, PouchAsk>>>,
    /// The last ask's id ([`PouchAsk::id`]).
    pouch_asks: u64,
    /// What Link wore at the last read, by slot ([`EQUIPMENT_SLOTS`]' order): `None` a slot not read since no mod
    /// listened to `items.equipmentChanged` (or the title), `Some(None)` nothing worn there ([`worn_changes`]).
    worn_seen: [Option<Option<String>>; 5],
    pub(crate) path: Option<PathBuf>,
}

/// The API's equipment slots, in `game_core::gear::Slot::ALL`'s order.
const EQUIPMENT_SLOTS: [EquipmentSlot; 5] = [
    EquipmentSlot::Weapon,
    EquipmentSlot::Shield,
    EquipmentSlot::Tunic,
    EquipmentSlot::Accessory,
    EquipmentSlot::Boots,
];

/// What changed in what Link wears: each slot as read `now` (`None`: not read now, kept as it was) against `seen`, the
/// last read, which it becomes. A slot with no last read takes this one with no change told (the first read after a
/// mod starts to listen, or after the title). The changes as (the slot's index, what he wears now, what he wore).
fn worn_changes(
    seen: &mut [Option<Option<String>>; 5],
    now: [Option<Option<String>>; 5],
) -> Vec<(usize, Option<String>, Option<String>)> {
    let mut out = Vec::new();
    for (i, (last, read)) in seen.iter_mut().zip(now).enumerate() {
        let Some(read) = read else { continue };
        if let Some(was) = last.replace(read.clone())
            && was != read
        {
            out.push((i, read, was));
        }
    }
    out
}

/// One name's ask of whether the game has pouch content of it ([`Services::pouch_content`]).
#[derive(Debug)]
struct PouchAsk {
    /// What the reader served when it was asked: the tables the mods' layers made live (`Layers::published`) and the
    /// reader's own revision (`ContentReader::revision`). An answer is kept only when both were the same before and
    /// after its read, and used only while they still are: otherwise the name is asked again.
    rev: (u64, u64),
    /// Which ask it is: a read that finishes after its name was asked again leaves the newer ask's entry be.
    id: u64,
    /// `None` while its row is read, then whether `PouchActorInfo`, as served, has one.
    has: Option<bool>,
}

/// What a reader serves now, as [`PouchAsk::rev`] keeps it.
fn served_now(reader: &dyn crate::services::host::ContentReader) -> (u64, u64) {
    (content::layers::LAYERS.published(), reader.revision())
}

/// Whether the game has pouch content of a name, as far as is known ([`Services::pouch_content`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Pouch {
    /// It has (or it cannot be told: a grant of it waits for room, as before).
    Has,
    /// It has none: a grant of it is dropped.
    None,
    /// Its row is being read.
    Asking,
}

fn reason(r: game_core::items::Reason) -> ItemReason {
    use game_core::items::Reason as R;
    match r {
        R::PickedUp => ItemReason::PickedUp,
        R::Bought => ItemReason::Bought,
        R::Sold => ItemReason::Sold,
        R::Borrowed => ItemReason::Borrowed,
        R::Used => ItemReason::Used,
        R::PutBack => ItemReason::PutBack,
        R::Broke => ItemReason::Broke,
        R::Event => ItemReason::Event,
        R::Script => ItemReason::Script,
        R::Sequence => ItemReason::Sequence,
        R::MuseumTrade => ItemReason::MuseumTrade,
        R::MuseumReturn => ItemReason::MuseumReturn,
        R::Learned => ItemReason::Learned,
        _ => ItemReason::Unknown,
    }
}

/// The game's number of an item reason, as the pouch's add gives it; `None` for one it never gives.
pub(crate) fn reason_game_value(r: ItemReason) -> Option<u32> {
    use game_core::items::Reason as R;
    let o = match r {
        ItemReason::PickedUp => R::PickedUp,
        ItemReason::Bought => R::Bought,
        ItemReason::Sold => R::Sold,
        ItemReason::Borrowed => R::Borrowed,
        ItemReason::Used => R::Used,
        ItemReason::PutBack => R::PutBack,
        ItemReason::Broke => R::Broke,
        ItemReason::Event => R::Event,
        ItemReason::Script => R::Script,
        ItemReason::Sequence => R::Sequence,
        ItemReason::MuseumTrade => R::MuseumTrade,
        ItemReason::MuseumReturn => R::MuseumReturn,
        ItemReason::Learned | ItemReason::Unknown => return None,
    };
    game_core::items::reason_value(o)
}

/// What a poll saw, gathered so the events fire with no borrow held.
#[derive(Default)]
struct Seen {
    /// The events observed by the native poll, in order.
    out: Vec<ItemEvent>,
    reloaded: Vec<bool>,
    checks_reset: bool,
    saved: usize,
}

enum ItemEvent {
    Check(ItemCheckedEvent),
    Grant { event: ItemGrantedEvent, tag: u32, observed_at: u64 },
}

impl game_core::items::Sink for Seen {
    fn checked(&mut self, c: &game_core::items::Check) {
        let id = format!("{:016x}", c.id);
        let map = if c.map.is_ascii() { c.map.clone() } else { String::new() };
        let ev = ItemCheckedEvent { location: format!("{map}/{id}"), map, id, resets: c.resets };
        self.out.push(ItemEvent::Check(ev));
    }
    fn checks_reset(&mut self) {
        self.checks_reset = true;
    }
    fn granted(&mut self, g: &game_core::items::Grant) {
        // (the mod and key are filled from the queue by tag, below)
        let ev = ItemGrantedEvent {
            item: g.item.clone(),
            count: i64::from(g.count),
            reason: reason(g.reason),
            r#mod: None,
            key: None,
            current_save: false,
            pending_playthrough_id: None,
        };
        self.out.push(ItemEvent::Grant { event: ev, tag: g.tag, observed_at: g.observed_at });
    }
    fn reloaded(&mut self, certain: bool) {
        self.reloaded.push(certain);
    }
    fn saved(&mut self) {
        self.saved += 1;
    }
}

/// The queue's file of a run whose mods' stores are at `storage_root` (`<user>/modstore`), its per-save stores at
/// `save_root` when it keeps its saves in a launcher profile (`<saves>/modstore`), played in a mod's own save profile
/// `save_profile` (its folder's name, `api::profiles`): one file per tree of saves, as grants are kept per slot
/// ([module](self)). A mod's save profile's is in `.profiles/<it>/` of the run's per-save store (as its slots' data,
/// `StorageConfig::save_profile`), a launcher profile's (`launcher_profile`, `LONGSHOT_PROFILE`) in its per-save
/// store, `storage_root` when its saves folder is the user folder (no `save_root` then), and a run with neither keeps
/// the user folder's, as before. `None`: `storage_root` has no parent (kept for this session only).
pub(crate) fn journal_path(
    storage_root: &std::path::Path,
    save_root: Option<&std::path::Path>,
    save_profile: Option<&str>,
    launcher_profile: bool,
) -> Option<PathBuf> {
    let store = match (save_root, save_profile) {
        (None, None) if !launcher_profile => return storage_root.parent().map(|user| user.join(JOURNAL_NAME)),
        (root, None) => root.unwrap_or(storage_root).to_path_buf(),
        (root, Some(p)) => root.unwrap_or(storage_root).join(crate::profiles::DIR).join(p),
    };
    Some(store.join(JOURNAL_NAME))
}

impl ItemsService {
    /// The service, its queue kept in the file at `path` (`None`: this session only).
    pub(crate) fn with_path(path: Option<PathBuf>) -> Self {
        Self { path, ..Self::default() }
    }

    fn load(&mut self, disk: &dyn crate::disk::Disk) {
        if self.read {
            return;
        }
        self.read = true;
        let Some(path) = self.path.clone() else {
            host_sys::log::warn("items: no user folder: the mods' grants are kept for this session only");
            return;
        };
        let Ok(bytes) = disk.read(&path, JOURNAL_MAX + 1) else { return };
        if bytes.len() > JOURNAL_MAX {
            self.frozen = true;
            host_sys::log::error(&format!(
                "items: {JOURNAL_NAME} is larger than {JOURNAL_MAX} bytes: the rest of it is not read, and it is not written this session"
            ));
        }
        let text = String::from_utf8_lossy(&bytes[..bytes.len().min(JOURNAL_MAX)]).into_owned();
        let (mut n, mut bad) = (0, 0);
        for line in text.lines() {
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            match parse_line(line) {
                Some(g) if self.grants.len() < GRANTS_MAX => {
                    self.grants.push(g);
                    n += 1;
                }
                _ => bad += 1,
            }
        }
        let line = format!(
            "items: {n} grant(s) of the mods read from {JOURNAL_NAME}{}",
            if bad > 0 { " (some lines were not grants: skipped)" } else { "" }
        );
        if bad > 0 { host_sys::log::warn(&line) } else { host_sys::log::info(&line) }
    }

    fn write(&mut self, disk: &dyn crate::disk::Disk) {
        self.dirty = false;
        let Some(path) = &self.path else { return };
        if self.frozen {
            return;
        }
        let text = format(&self.grants);
        // (a save tree's folder made when it is not there yet: a mod's save profile's in the per-save store; then one
        // write, as a failed one can take its whole retry time, at a frame's end)
        if let Some(dir) = path.parent().filter(|d| disk.kind(d).is_none()) {
            disk.make_dirs(dir);
        }
        if !disk.write_atomic(path, text.as_bytes()) {
            host_sys::log::error(&format!("items: {JOURNAL_NAME} could not be written: the mods' grants may be lost"));
        }
    }

    fn remove(&mut self, i: usize) {
        let mut g = self.grants.remove(i);
        g.settle(GrantResult::Given);
    }

    /// The grants that belong to no slot given to `slot`, the playthrough now played. A queued one whose key its mod
    /// has in that slot already is dropped (`known`); a given or saved one takes the slot, and the other row of its
    /// key there is dropped instead, unless the one bound is a test's and that row the mod's own: the mod's row stays
    /// (it alone goes in the file) beside the test's until the test run ends.
    fn bind(&mut self, slot: i32) {
        let mut i = self.grants.len();
        while i > 0 {
            i -= 1;
            if i >= self.grants.len() || self.grants[i].slot.is_some() {
                continue;
            }
            self.dirty = true;
            let g = &self.grants[i];
            // (a test's row makes no grant of the mod's own known: it goes when the run ends, and is never in the file)
            let same = |o: &Grant| {
                !g.key.is_empty() && o.owner == g.owner && o.key == g.key && (g.from_tests || !o.from_tests)
            };
            if g.state == GrantState::Queued {
                if self.grants.iter().any(|o| same(o) && knows(o.slot, Some(slot))) {
                    let mut g = self.grants.remove(i);
                    g.settle(GrantResult::Known);
                } else {
                    self.grants[i].slot = Some(slot);
                }
                continue;
            }
            let (owner, key, test) = (g.owner.clone(), g.key.clone(), g.from_tests);
            self.grants[i].slot = Some(slot);
            if key.is_empty() {
                continue;
            }
            let mut j = self.grants.len();
            while j > 0 {
                j -= 1;
                let o = &self.grants[j];
                if j != i && o.slot == Some(slot) && o.owner == owner && o.key == key && (o.from_tests || !test) {
                    let mut o = self.grants.remove(j);
                    o.settle(GrantResult::Known);
                    if j < i {
                        i -= 1;
                    }
                }
            }
        }
    }

    /// What became of a slot's playthrough (storage's notes) followed by its grants.
    fn slot_changed(&mut self, c: crate::storage::SlotChange) {
        use crate::storage::SlotChange as C;
        let fresh = |it: &mut Self, s: i32| {
            let before = it.grants.len();
            it.grants.retain(|g| !(g.slot == Some(s) && g.state == GrantState::Saved));
            let mut moved = 0;
            for g in it.grants.iter_mut().filter(|g| g.slot == Some(s)) {
                g.slot = None;
                moved += 1;
            }
            if before != it.grants.len() || moved > 0 {
                it.dirty = true;
            }
        };
        match c {
            C::Gone(s) | C::New(s) => fresh(self, s),
            C::Copied { from, to } => {
                fresh(self, to);
                let mut copies = Vec::new();
                for g in self.grants.iter_mut().filter(|g| g.slot == Some(from)) {
                    let keep = match g.state {
                        GrantState::Saved => !g.key.is_empty(),
                        GrantState::Given => true,
                        GrantState::Queued => false,
                    };
                    if !keep {
                        continue;
                    }
                    let mut n = Grant::new(&g.owner, &g.item, g.count, &g.key, g.state);
                    (n.slot, n.from_tests, n.setup_run) = (Some(to), g.from_tests, g.setup_run);
                    if g.state == GrantState::Given {
                        // (the playthrough saved as `to` has it; `from`'s file does not)
                        (n.tag, n.given_at, n.reported, n.promise) = (g.tag, g.given_at, g.reported, g.promise.take());
                        n.promise_of.clone_from(&g.promise_of);
                        (g.state, g.tag) = (GrantState::Queued, 0);
                    }
                    copies.push(n);
                }
                let room = GRANTS_MAX.saturating_sub(self.grants.len());
                if copies.len() > room {
                    host_sys::log::warn(
                        "items: the grants' queue is full: some grants were not copied to the slot saved into",
                    );
                }
                self.dirty |= !copies.is_empty();
                self.grants.extend(copies.into_iter().take(room));
            }
        }
    }

    /// A save was loaded (`certain`: seen loaded, not guessed from its flags): the grants given since the last save
    /// wait to be given again, all of them, or when not certain only those given [`GIVEN_GRACE_FRAMES`] ago or more.
    /// The pickup windows go with them: all of them for a load seen (they were for the play before it, and the
    /// window's watch starts again), and for a guess only those whose grants went back. Runs before the frame's grant
    /// is given, so a window a mod asks for in the loaded play is kept. Returns how many went back and how many
    /// stayed given.
    fn given_back(&mut self, certain: bool) -> (usize, usize) {
        let (mut back, mut kept) = (0, 0);
        let mut gone = Vec::new();
        for g in self.grants.iter_mut().filter(|g| g.state == GrantState::Given) {
            if !certain && self.frames - g.given_at < GIVEN_GRACE_FRAMES {
                kept += 1;
            } else {
                g.state = GrantState::Queued;
                gone.push(g.tag);
                back += 1;
            }
        }
        if certain {
            self.shows.clear();
            self.unsettle();
        } else {
            self.shows.retain(|s| !gone.contains(&s.tag));
        }
        (back, kept)
    }

    /// Grant `i` taken by the game at `frames`: given, and its window queued when it asked for one and `window` (this
    /// build can show one, and the item has a picture). `show` is used up either way, so a grant given again (a save
    /// loaded, a playthrough saved into another slot, no room in the queue) never shows a second window.
    fn taken(&mut self, i: usize, frames: i64, window: bool) {
        let g = &mut self.grants[i];
        (g.state, g.given_at, g.reported) = (GrantState::Given, frames, false);
        if !std::mem::take(&mut g.show) || !window {
            return;
        }
        let (owner, item, count, tag) = (g.owner.clone(), g.item.clone(), g.count, g.tag);
        if self.shows.len() < SHOWS_MAX {
            self.shows.push(Show { owner, item, at: frames, tag });
        } else if !self.told_shows_full {
            self.told_shows_full = true;
            host_sys::log::info(&format!(
                "items: {SHOWS_MAX} pickup windows wait, the most kept: {count} {item} from {owner} shows none"
            ));
        }
    }

    /// The keyed grants whose gives a stopped mod's undo took back (their tags, [`crate::journal::Journal::grants_undone`]):
    /// queued again, given at the mod's next start. A save after the undo keeps none of them as saved, so a key is never
    /// known in a save that lacks its item; nor does one written while the undo was in flight (it marked the grant
    /// saved). A grant with no key is not: its mod grants it again when it wants it.
    pub(crate) fn undone(&mut self, tags: &[u32]) {
        for g in self.grants.iter_mut().filter(|g| {
            matches!(g.state, GrantState::Given | GrantState::Saved)
                && !g.key.is_empty()
                && g.tag != 0
                && tags.contains(&g.tag)
        }) {
            (g.state, g.tag, g.reported) = (GrantState::Queued, 0, false);
            self.dirty = true;
        }
    }

    /// The window's watch let go: the settled frames counted again from 0, the window's last reading forgotten.
    fn unsettle(&mut self) {
        (self.settled, self.window_seen, self.window_same) = (0, None, 0);
    }

    /// A runtime stopped (a mod): its windows go, its grants still queued will show none (given at its next start, long
    /// after it asked), and the Promises it holds go (a test's grant of the mod's keeps the runner's).
    fn stopped(&mut self, owner: &str) {
        self.shows.retain(|s| s.owner != owner);
        // (one pass: show by the row's owner, the Promise by whose it is; a test's grant is the mod's, its Promise the
        // runner's, let go when the run ends)
        for g in &mut self.grants {
            if g.owner == owner {
                g.show = false;
            }
            if g.promise_of == owner {
                g.promise = None;
            }
        }
    }

    /// Whether giving may go on this frame: not while a save loaded (`reloaded`) is one storage has not yet seen
    /// (its save `serial` the same as at the last step), up to [`RELOAD_WAIT_FRAMES`].
    fn may_give(&mut self, serial: u32, reloaded: bool) -> bool {
        if reloaded && serial == self.last_serial {
            self.hold = Some((serial, self.frames + RELOAD_WAIT_FRAMES));
        }
        self.last_serial = serial;
        match self.hold {
            Some((s, until)) if s == serial && self.frames < until => false,
            Some(_) => {
                self.hold = None;
                true
            }
            None => true,
        }
    }
}

/// Whether a grant's key, kept in `kept`, is known in `slot`: the same slot, or every slot.
fn knows(kept: Option<i32>, slot: Option<i32>) -> bool {
    kept == slot || kept == Some(EVERY_SLOT)
}

/// Whose grants the frame may give: the running mods that hold `items.grant`, and the grants of a running test
/// runner's setup (its mod, its run).
struct Granting<'a> {
    mods: &'a [ModId],
    setup: &'a [(ModId, u64)],
}

impl Granting<'_> {
    fn may_give(&self, g: &Grant) -> bool {
        self.mods.iter().any(|m| m.as_str() == g.owner)
            || g.setup_run.is_some_and(|run| self.setup.iter().any(|(m, r)| *r == run && m.as_str() == g.owner))
    }
}

/// The mod whose grants a caller's are: a mod's tests (`tests:<id>`) grant as their mod, which is the one that runs (a
/// grant queued for `tests:<id>` would wait for ever).
fn owner_of(id: &ModId) -> &str {
    id.as_str().strip_prefix("tests:").unwrap_or(id.as_str())
}

/// Whether a grant of `slot` is given while `now` is played: its own slot's playthrough, or it belongs to none.
#[must_use]
pub fn for_slot(slot: Option<i32>, now: Option<i32>) -> bool {
    slot.is_none() || slot == now
}

impl Services {
    /// An item a mod's content declared, by its id (`"owner/name:id"`, `":id"` the mod's own, its tests' their mod's),
    /// as its game name; any other text as it is.
    fn item_name(&self, id: &ModId, item: &str) -> String {
        if item.contains(':')
            && let Some(n) = self.content_resolve(&ModId::new(owner_of(id)), item)
        {
            return n;
        }
        item.to_owned()
    }

    fn items_listened(&self, scripts: &dyn ScriptHost) -> bool {
        // (a listener counts when its mod may be told: one whose items.read was taken back keeps no watch going)
        self.held_by_any_p(Permission::ItemsRead)
            && [EventId::ItemsChecked, EventId::ItemsChecksReset, EventId::ItemsGranted]
                .into_iter()
                .any(|ev| self.heard(scripts, ev, Permission::ItemsRead))
    }

    /// Apply changes in subscriptions made later in the frame, before the next game update.
    pub(crate) fn items_sync_watch(&self, main: &MainThread, scripts: &dyn ScriptHost) {
        // (and only where this build has the items' sites: else nothing to compare, every frame, for nothing)
        let f = game_core::items::features();
        let has = f.checked || f.granted || f.give || f.held;
        let watch = has
            && (self.held_by_any_p(Permission::ItemsGrant)
                || self.items_listened(scripts)
                || !self.setup_grants().is_empty());
        game_core::items::watch(main, watch);
    }

    /// A mod whose tests run: their setup API holds items.grant for its calls alone, and the grants it made
    /// (`game.give`) are given while the mod runs, though it lacks items.grant; its other grants are not. No runner
    /// in play.
    fn setup_grants(&self) -> Vec<(ModId, u64)> {
        self.perms
            .borrow()
            .setup_runs(Permission::ItemsGrant)
            .filter(|(of, _)| self.runs_id(of))
            .map(|(of, run)| (ModId::new(of), run))
            .collect()
    }

    /// Placement baselines reset at most once per item poll, after its individual events have been delivered.
    pub(crate) fn items_checks_reset(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost) {
        if std::mem::take(&mut self.items.get_mut().checks_reset) && scripts.listened(EventId::ItemsChecksReset as u16)
        {
            let ev = ItemChecksReset { frame: self.frame_no() };
            scripts.fire(main, self, EventId::ItemsChecksReset as u16, &ev.to_value(), None);
        }
    }

    /// The items' frame, after `update`: the service's events, then one grant given; the file written when it
    /// changed.
    pub(crate) fn items_step(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost) {
        // (no list made while no running mod may grant: the frame's usual case)
        self.items_sync_watch(main, scripts);
        let grant_ids: Vec<ModId> = if self.held_by_any_p(Permission::ItemsGrant) {
            self.running_ids().into_iter().filter(|id| self.holds_p(id, Permission::ItemsGrant)).collect()
        } else {
            Vec::new()
        };
        let setup = self.setup_grants();
        let granting = Granting { mods: &grant_ids, setup: &setup };
        let grant = !grant_ids.is_empty() || !setup.is_empty();
        let disk = std::sync::Arc::clone(&self.disk);
        self.items.get_mut().frames += 1;
        // (what became of the slots: followed whether or not a mod grants now, as the file holds their grants)
        let changes = self.storage.get_mut().take_slot_changes(main);
        if !changes.is_empty() {
            let it = self.items.get_mut();
            it.load(disk.as_ref());
            for c in changes {
                it.slot_changed(c);
            }
        }
        // (a window whose mod no longer grants goes before anything is given or shown this frame, also when no mod
        // watches the items any more: a permission taken back holds from the frame it is)
        self.items.get_mut().shows.retain(|s| grant_ids.iter().any(|m| m.as_str() == s.owner));
        let f = game_core::items::features();
        let watch = game_core::items::watching();
        if watch {
            if grant {
                let now = self.storage.get_mut().slot(main);
                let it = self.items.get_mut();
                it.load(disk.as_ref());
                if let Some(slot) = now
                    && it.grants.iter().any(|g| g.slot.is_none())
                {
                    it.bind(slot);
                }
            }
            let mut seen = Seen::default();
            game_core::items::poll(main, &mut seen);
            let reloaded = !seen.reloaded.is_empty();
            self.items.get_mut().checks_reset = seen.checks_reset;
            self.items_apply(seen, main, scripts);
            let serial = self.storage.get_mut().save_serial();
            if self.items.get_mut().may_give(serial, reloaded) && grant && f.give {
                let now = self.storage.get_mut().slot(main);
                self.give_one(main, &granting, now, f.show);
            }
            if f.show {
                self.show_one(main);
            }
        }
        // (no window can be asked for: the settling starts again with the next window queued, so a count from before
        // a map's load is never carried into its arrival)
        if !(watch && f.show) {
            self.items.get_mut().unsettle();
        }
        let it = self.items.get_mut();
        if it.dirty {
            it.write(disk.as_ref());
        }
    }

    /// `items.equipmentChanged`: what Link wears read each frame while a mod that may be told listens (in any mode but
    /// the title: a save loaded from it is no change), each slot that changed told once ([`worn_changes`]). While none
    /// listens nothing is read, and the next listener's first frame takes what he wears then with nothing told.
    pub(crate) fn equipment_step(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost) {
        let ev = EventId::ItemsEquipmentChanged;
        if !self.heard(&*scripts, ev, Permission::ItemsRead)
            || !game_core::gear::available()
            || self.game_mode() == GameMode::Title
        {
            self.items.get_mut().worn_seen = Default::default();
            return;
        }
        let now = game_core::gear::Slot::ALL.map(game_core::gear::wearing);
        for (i, item, was) in worn_changes(&mut self.items.get_mut().worn_seen, now) {
            let change = EquipmentChangedEvent { slot: EQUIPMENT_SLOTS[i], item, was };
            scripts.fire(main, self, ev as u16, &change.to_value(), None);
        }
    }

    fn items_apply(&mut self, seen: Seen, main: &MainThread, scripts: &mut dyn ScriptHost) {
        // (the tags of a run's ended grants reported in this poll: kept for all their adds here, let go after; those
        // waited for too long let go first, as the poll may be the first in a while: none watched the items. Nothing
        // scanned while the list is empty, a frame's usual case)
        let mut late = Vec::new();
        let it = self.items.get_mut();
        if !it.unreported.is_empty() {
            let frames = it.frames;
            it.unreported.retain(|(_, _, _, at)| frames - at < UNREPORTED_FRAMES);
        }
        for event in seen.out {
            match event {
                ItemEvent::Check(check) => {
                    scripts.fire(main, self, EventId::ItemsChecked as u16, &check.to_value(), None);
                }
                ItemEvent::Grant { mut event, tag, observed_at } => {
                    let save = self.storage.get_mut().item_save(observed_at);
                    match save {
                        ItemSave::Previous => (),
                        ItemSave::Current => event.current_save = true,
                        ItemSave::PendingLoad(id) => event.pending_playthrough_id = Some(id.to_string()),
                    }
                    let it = self.items.get_mut();
                    let mine = (tag != 0).then(|| it.grants.iter().position(|g| g.tag == tag)).flatten();
                    (event.r#mod, event.key) = match mine {
                        Some(i) => (
                            Some(it.grants[i].owner.clone()),
                            (!it.grants[i].key.is_empty()).then(|| it.grants[i].key.clone()),
                        ),
                        None => match it.unreported.iter().find(|(t, _, _, _)| tag != 0 && *t == tag) {
                            Some((_, m, k, _)) => {
                                late.push(tag);
                                (Some(m.clone()), (!k.is_empty()).then(|| k.clone()))
                            }
                            None => {
                                (it.recent.iter().find(|(t, _)| tag != 0 && *t == tag).map(|(_, m)| m.clone()), None)
                            }
                        },
                    };
                    if let Some(i) = mine {
                        it.grants[i].reported = true;
                    }
                    scripts.fire(main, self, EventId::ItemsGranted as u16, &event.to_value(), None);
                    // (after granted's listeners: both seen at this frame)
                    if let Some(i) = mine
                        && let Some(g) = self.items.get_mut().grants.get_mut(i)
                    {
                        g.settle(GrantResult::Given);
                    }
                }
            }
        }
        let it = self.items.get_mut();
        if !late.is_empty() {
            it.unreported.retain(|(t, _, _, _)| !late.contains(t));
        }
        for certain in seen.reloaded {
            let (back, kept) = it.given_back(certain);
            if kept > 0 {
                host_sys::log::info(
                    "items: the flags changed as a load changes them, with no save loaded, just after a grant was given: the grants given since stay given",
                );
            }
            if back > 0 {
                host_sys::log::info(&format!(
                    "items: a save was loaded: {back} grant(s) of the mods given since the last save will be given again"
                ));
                it.dirty = true;
            }
        }
        for _ in 0..seen.saved {
            let mut i = it.grants.len();
            while i > 0 {
                i -= 1;
                if it.grants[i].state != GrantState::Given {
                    continue;
                }
                it.dirty = true;
                if it.grants[i].key.is_empty() {
                    if it.grants[i].tag != 0 {
                        if it.recent.len() == RECENT {
                            it.recent.remove(0);
                        }
                        let (t, o) = (it.grants[i].tag, it.grants[i].owner.clone());
                        it.recent.push((t, o));
                    }
                    it.remove(i);
                } else {
                    it.grants[i].state = GrantState::Saved;
                }
            }
        }
    }

    /// Shows the oldest pickup window waiting, when the window is free (or stuck: [`SHOW_STUCK_FRAMES`]) and the game
    /// has been in play for [`SHOW_SETTLE_FRAMES`] in a row while windows wait (counted from the first one queued). A map's load lets go of the windows waiting, and so does a wait of
    /// [`SHOW_WAIT_FRAMES`]; the others wait their turn. (A window whose mod no longer grants goes in `items_step`.)
    fn show_one(&mut self, main: &MainThread) {
        let it = self.items.get_mut();
        // (nothing waits: no read of the game's state, and the settling starts when a window is queued)
        if it.shows.is_empty() {
            it.unsettle();
            return;
        }
        let frames = it.frames;
        // (a map loads: the windows not shown yet were for the map left, as the game's own window for a pickup cut off
        // by a loading zone is not shown after)
        // (one read of the game's state a frame, for the load and for the settling)
        let state = game_core::state::read();
        let loading =
            state.as_ref().is_some_and(|s| s.mode == game_core::state::Mode::Loading || s.loading == Some(true));
        if loading {
            it.shows.clear();
        }
        it.shows.retain(|s| frames - s.at <= SHOW_WAIT_FRAMES);
        if it.shows.len() < SHOWS_MAX {
            it.told_shows_full = false;
        }
        it.settled =
            if state.as_ref().is_some_and(game_core::items::ready_in) { it.settled.saturating_add(1) } else { 0 };
        if it.shows.is_empty() || it.settled < SHOW_SETTLE_FRAMES {
            it.window_seen = None;
            return;
        }
        let Some(w) = game_core::items::window_now(main) else {
            it.window_seen = None;
            return;
        };
        if it.window_seen == Some(w) {
            it.window_same = it.window_same.saturating_add(1);
        } else {
            it.window_seen = Some(w);
            it.window_same = 0;
        }
        let stuck = !w.free() && it.window_same >= SHOW_STUCK_FRAMES;
        if !w.free() && !stuck {
            return;
        }
        // (read at this frame and free or stuck: asked without a second look-up)
        match game_core::items::show(main, &it.shows[0].item, true) {
            Ok(true) | Err(_) => {
                it.shows.remove(0);
                it.window_seen = None;
            }
            Ok(false) => (),
        }
    }

    /// Gives the first grant that may be given now; `show`: this build can show the pickup window.
    fn give_one(&mut self, main: &MainThread, granting: &Granting<'_>, now: Option<i32>, show: bool) {
        let it = self.items.get_mut();
        let frames = it.frames;
        let Some(i) = it.grants.iter().position(|g| {
            g.state == GrantState::Queued && g.retry <= frames && for_slot(g.slot, now) && granting.may_give(g)
        }) else {
            return;
        };
        if !game_core::items::ready() {
            return;
        }
        it.next_tag = it.next_tag.wrapping_add(1).max(1);
        let tag = it.next_tag;
        let g = &mut it.grants[i];
        g.tag = tag;
        let took_none = match game_core::items::give(main, &g.item, g.count, tag) {
            Err(game_core::items::GiveError::NotNow) => None,
            Ok(game_core::items::Given::Full { no_room }) => Some(no_room),
            Ok(game_core::items::Given::Taken(moved)) => {
                // (a window for what the game took: none for a song or a dungeon item, flags the window has no
                // picture for. Not by what moved: a rupee goes to the wallet, so its pouch count never moves, and a
                // pouch with no room is `Full`, not here)
                let window = show && game_core::items::shows(&moved.item);
                let owner = ModId::new(g.owner.as_str());
                it.taken(i, frames, window);
                it.dirty = true;
                // (the item the game added, a gift's in place of the one asked, and what its next update shows it
                // added, not what the grant asked: a song known already adds none, a pouch with room for fewer adds
                // fewer, so a stop takes back only that. One no undo can take back is not kept: a bottle (its slots),
                // an item whose count is not known)
                if let Some(shown) = moved.shown.and_then(|n| u32::try_from(n).ok())
                    && game_core::items::undoable(&moved.item)
                {
                    let w = Write::ItemGiven { item: moved.item, count: moved.count.unsigned_abs() };
                    self.journal.get_mut().write_item(main, &owner, w, shown, tag);
                }
                None
            }
            Err(game_core::items::GiveError::Refused) => {
                host_sys::log::warn(&format!(
                    "items: the game would not take {} {} from {}: the grant is dropped",
                    g.count, g.item, g.owner
                ));
                g.settle(GrantResult::Dropped);
                it.remove(i);
                it.dirty = true;
                None
            }
        };
        if let Some(no_room) = took_none {
            self.took_none(i, no_room);
        }
    }

    /// The grant `i` the game took nothing of (`Given::Full`): `no_room`, ammunition at the most Link can hold (the
    /// grant's own, or a gift's in its place), its action not run, which waits and is tried again with no table asked
    /// (the game's most of it was read: the game has it); `None`, an action that finished with no add of the give's
    /// reached, the game's answer for a name it has no pouch content of (a fake game's add never reached, `setNoRoom`,
    /// too). The table tells those apart: one it has (or one not told yet: [`Services::pouch_content`]) waits and is
    /// tried again; one it has not is dropped, with a line in the log.
    fn took_none(&mut self, i: usize, no_room: Option<String>) {
        let (item, pouch) = match no_room {
            Some(item) => (item, Pouch::Has),
            None => {
                let item = self.items.get_mut().grants[i].item.clone();
                let pouch = self.pouch_content(&item);
                (item, pouch)
            }
        };
        let it = self.items.get_mut();
        let frames = it.frames;
        let g = &mut it.grants[i];
        g.tag = 0;
        // (given once there is room, maybe long after: its window was for the moment it was asked)
        g.show = false;
        match pouch {
            Pouch::Has => {
                g.retry = frames + FULL_RETRY_FRAMES;
                if !g.told_full {
                    g.told_full = true;
                    // (a gift's in its place: its item named, the bag with no room)
                    let what = if item == g.item.as_str() {
                        format!("{} {}", g.count, g.item)
                    } else {
                        format!("{item} (given for {} {})", g.count, g.item)
                    };
                    host_sys::log::info(&format!(
                        "items: no room for {what} from {}: the grant waits and is tried again",
                        g.owner
                    ));
                }
            }
            // (tried again once its row is read)
            Pouch::Asking => g.retry = frames + POUCH_ASK_FRAMES,
            Pouch::None => {
                host_sys::log::warn(&format!(
                    "items: the game has no pouch content named {}: the grant of {} from {} is dropped",
                    g.item, g.count, g.owner
                ));
                g.settle(GrantResult::Dropped);
                it.remove(i);
                it.dirty = true;
            }
        }
    }

    /// Whether the game has pouch content named `name`, for a give it took nothing of: a running mod's content item
    /// has; any other name has when `PouchActorInfo`, as the mods' layers serve it, has its row (`content.read`'s
    /// reader, `ContentReader::has_row`). The row is read on a thread of its own (counted with the reads waiting, so
    /// the fake game's frame waits for it), at most [`POUCH_READS_MAX`] names at once: `Asking` until it is read. Its
    /// answer is kept only when the reader served the same before and after its read, as when asked (the tables the
    /// layers made live, `Layers::published`, and the reader's revision), and used only while it still does: after a
    /// dev mode's reload of a mod's files, or a test's new data, the name is asked again. `Has` when
    /// it cannot be told (no reader, the table not read, no thread), so such a grant waits as one for a full pouch.
    fn pouch_content(&self, name: &str) -> Pouch {
        if self.content_item(name) {
            return Pouch::Has;
        }
        let Some(reader) = self.hosts().reader else { return Pouch::Has };
        let served = || served_now(&*reader);
        let mut rev = served();
        let (rows, id) = {
            let mut it = self.items.borrow_mut();
            it.pouch_asks += 1;
            (Arc::clone(&it.pouch_rows), it.pouch_asks)
        };
        let mut asked = rows.lock().unwrap_or_else(PoisonError::into_inner);
        match asked.get(name) {
            Some(a) if a.rev == rev => match a.has {
                Some(true) => return Pouch::Has,
                // (dropped only on the answer of what is served still: one served since, as a reload publishes on
                // a thread of its own, asks again, of what is served now)
                Some(false) => {
                    let now = served();
                    if now == rev {
                        return Pouch::None;
                    }
                    rev = now;
                }
                None => return Pouch::Asking,
            },
            _ => (),
        }
        if asked.len() >= POUCH_ASKED_MAX {
            // (the answers read go, and the asks of another revision; this revision's reads running stay)
            asked.retain(|_, a| a.has.is_none() && a.rev == rev);
        }
        if asked.values().filter(|a| a.has.is_none() && a.rev == rev).count() >= POUCH_READS_MAX {
            return Pouch::Asking;
        }
        // (an ask of this name before, of another revision, is replaced: its read's answer is let go)
        asked.insert(name.to_owned(), PouchAsk { rev, id, has: None });
        drop(asked);
        let (theirs, key, hold) = (Arc::clone(&rows), name.to_owned(), self.content_read_hold());
        let made = std::thread::Builder::new().name("lsmod-pouch".into()).stack_size(1 << 20).spawn(move || {
            // (no row in the table read: none; a row, or not known: has)
            // (a read that panicked: not told, so it waits as for a full pouch, and its slot is free again)
            let before = served_now(&*reader);
            let row = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| reader.has_row(POUCH_TABLE, &key)));
            let has = row.map_or(true, |row| row != Some(false));
            // (what was served the same before and after the read, and the ask's: the answer is of it. Else a table
            // came, maybe went, while it read: asked again)
            let one = before == rev && served_now(&*reader) == rev;
            let mut asked = theirs.lock().unwrap_or_else(PoisonError::into_inner);
            if asked.get(&key).is_some_and(|a| a.id == id) {
                if one {
                    asked.entry(key).and_modify(|a| a.has = Some(has));
                } else {
                    asked.remove(&key);
                }
            }
            drop(asked);
            drop(hold);
        });
        if made.is_err() {
            // (no thread: not told; asked again at its next try)
            let mut asked = rows.lock().unwrap_or_else(PoisonError::into_inner);
            if asked.get(name).is_some_and(|a| a.id == id) {
                asked.remove(name);
            }
            return Pouch::Has;
        }
        Pouch::Asking
    }

    /// A mod's grants as the queue keeps them, in order: each its item, count, key ("" none), state's letter (q
    /// queued, g given, s saved) and save slot. For a fake game's `game.grants` (`Longshot.exe mod test`).
    pub fn grants_of(&self, id: &str) -> Vec<(String, i32, String, char, Option<i32>)> {
        let items = self.items.borrow();
        let mine = items.grants.iter().filter(|g| g.owner == id);
        mine.map(|g| (g.item.clone(), g.count, g.key.clone(), g.state.char(), g.slot)).collect()
    }

    /// A stopped mod's Promises let go and its pickup windows dropped; its grants wait for its next start, and show
    /// none then. A mod's tests ended (`tests:<id>`): the grants they made go, kept for that run only, so the next run
    /// in this game finds none of their keys known; one given whose add the game has yet to report is kept by its tag,
    /// so its `items.granted` still names the mod and key.
    pub(crate) fn items_gone(&self, id: &ModId) {
        let mut it = self.items.borrow_mut();
        if id.as_str().starts_with("tests:") {
            let owner = owner_of(id);
            let (gone, kept): (Vec<_>, Vec<_>) =
                std::mem::take(&mut it.grants).into_iter().partition(|g| g.from_tests && g.owner == owner);
            it.grants = kept;
            for g in gone.iter().filter(|g| g.state == GrantState::Given && g.tag != 0 && !g.reported) {
                if it.unreported.len() < GRANTS_MAX {
                    let at = it.frames;
                    it.unreported.push((g.tag, g.owner.clone(), g.key.clone(), at));
                }
            }
            return;
        }
        it.stopped(id.as_str());
    }
}

fn not_an_item(item: &str) -> ApiError {
    let shown: String = item.chars().take(64).collect();
    ApiError::new(
        ErrorClass::UnknownName,
        format!("{shown:?} is not an item's name (the game's actor names: letters, digits and _, as Item_Bomb)"),
    )
}

impl Services {
    fn change_native_gear(
        &self,
        cx: &CallCx<'_>,
        slot: game_core::gear::Slot,
        change: impl FnOnce() -> bool,
    ) -> ApiResult<bool> {
        use crate::journal::{NativeChange, NativeWrite};
        let main = cx.main()?;
        let Some(before) = game_core::gear::assignment(slot) else { return Ok(false) };
        let accepted = change();
        let Some(after) = game_core::gear::assignment(slot).filter(|after| after.age == before.age) else {
            return Ok(false);
        };
        if accepted || before != after {
            self.journal.borrow_mut().write(
                main,
                cx.mod_id,
                Write::Native(NativeWrite::Equipment(NativeChange { before, after })),
            );
        }
        Ok(accepted)
    }

    fn own_usable_name(&self, owner: &ModId, item: &str) -> ApiResult<String> {
        let (prefix, _) = item.split_once(':').ok_or_else(|| not_an_item(item))?;
        if !prefix.is_empty() && prefix != owner.as_str() {
            return Err(not_an_item(item));
        }
        self.content_resolve(owner, item)
            .filter(|n| n.starts_with("Item_") && game_core::items::name_ok(n) && n.len() < 64)
            .ok_or_else(|| not_an_item(item))
    }
}

fn native_slot(slot: EquipmentSlot) -> game_core::gear::Slot {
    use game_core::gear::Slot;
    match slot {
        EquipmentSlot::Weapon => Slot::Weapon,
        EquipmentSlot::Shield => Slot::Shield,
        EquipmentSlot::Tunic => Slot::Tunic,
        EquipmentSlot::Accessory => Slot::Accessory,
        EquipmentSlot::Boots => Slot::Boots,
    }
}

impl ItemsApi for Services {
    fn equipment_eligible(&self, cx: &mut CallCx<'_>, slot: EquipmentSlot, item: &str) -> ApiResult<Option<bool>> {
        let _ = cx.main()?;
        let name = self.item_name(cx.mod_id, item);
        if !game_core::items::name_ok(&name) {
            return Err(not_an_item(&name));
        }
        Ok(game_core::gear::eligible(native_slot(slot), &name))
    }

    fn set_equipment(&self, cx: &mut CallCx<'_>, slot: EquipmentSlot, item: &str) -> ApiResult<bool> {
        let _ = cx.main()?;
        let name = self.item_name(cx.mod_id, item);
        if !game_core::items::name_ok(&name) {
            return Err(not_an_item(&name));
        }
        let slot = native_slot(slot);
        self.change_native_gear(cx, slot, || game_core::gear::apply(slot, Some(&name)))
    }

    fn clear_equipment(&self, cx: &mut CallCx<'_>, slot: EquipmentSlot) -> ApiResult<bool> {
        let slot = native_slot(slot);
        self.change_native_gear(cx, slot, || game_core::gear::apply(slot, None))
    }

    fn equipment_worn(&self, cx: &mut CallCx<'_>, slot: EquipmentSlot) -> ApiResult<Option<bool>> {
        let _ = cx.main()?;
        Ok(game_core::gear::is_worn(native_slot(slot)))
    }

    fn set_equipment_worn(&self, cx: &mut CallCx<'_>, slot: EquipmentSlot, worn: bool) -> ApiResult<bool> {
        let slot = native_slot(slot);
        self.change_native_gear(cx, slot, || game_core::gear::set_worn(slot, worn))
    }

    fn set_accessory_worn(&self, cx: &mut CallCx<'_>, worn: bool) -> ApiResult<bool> {
        self.set_equipment_worn(cx, EquipmentSlot::Accessory, worn)
    }

    fn native_item_eligible(&self, cx: &mut CallCx<'_>, item: &str) -> ApiResult<Option<bool>> {
        let _ = cx.main()?;
        let name = self.item_name(cx.mod_id, item);
        if !game_core::items::name_ok(&name) {
            return Err(not_an_item(&name));
        }
        Ok(game_core::quick_select::eligible(&name))
    }

    fn select_native_item(&self, cx: &mut CallCx<'_>, item: &str) -> ApiResult<bool> {
        let _ = cx.main()?;
        let name = self.item_name(cx.mod_id, item);
        if !game_core::items::name_ok(&name) {
            return Err(not_an_item(&name));
        }
        use crate::journal::{NativeChange, NativeWrite};
        let main = cx.main()?;
        let Some(before) = game_core::quick_select::selection() else { return Ok(false) };
        let accepted = game_core::quick_select::select(&name);
        let Some(after) = game_core::quick_select::selection().filter(|after| after.age == before.age) else {
            return Ok(false);
        };
        if accepted || before != after {
            self.journal.borrow_mut().write(
                main,
                cx.mod_id,
                Write::Native(NativeWrite::Shortcut(NativeChange { before, after })),
            );
        }
        Ok(accepted)
    }

    fn native_item_selected(&self, cx: &mut CallCx<'_>, item: &str) -> ApiResult<Option<bool>> {
        let _ = cx.main()?;
        let name = self.item_name(cx.mod_id, item);
        if !game_core::items::name_ok(&name) {
            return Err(not_an_item(&name));
        }
        Ok(game_core::quick_select::selected(&name))
    }

    fn set_quick_select_hidden(&self, cx: &mut CallCx<'_>, item: &str, hidden: bool) -> ApiResult<()> {
        let name = self.item_name(cx.mod_id, item);
        if !game_core::items::name_ok(&name) {
            return Err(not_an_item(&name));
        }
        if !game_core::quick_select::set_hidden(cx.mod_id.as_str(), &name, hidden) {
            return Err(ApiError::limit("a mod may hide up to 128 Quick Select entries"));
        }
        Ok(())
    }

    fn register_usable(&self, cx: &mut CallCx<'_>, item: &str) -> ApiResult<()> {
        let name = self.own_usable_name(cx.mod_id, item)?;
        if game_core::equipment::register(cx.mod_id.as_str(), &name) {
            Ok(())
        } else {
            Err(ApiError::limit("usable item sites unavailable or registration full"))
        }
    }

    fn is_selected(&self, cx: &mut CallCx<'_>, item: &str) -> ApiResult<bool> {
        Ok(game_core::equipment::selected(cx.mod_id.as_str(), &self.own_usable_name(cx.mod_id, item)?))
    }

    fn set_usable_count(&self, cx: &mut CallCx<'_>, item: &str, count: i64) -> ApiResult<()> {
        if !(-1..=99).contains(&count) {
            return Err(ApiError::argument("count must be -1 through 99"));
        }
        let name = self.own_usable_name(cx.mod_id, item)?;
        if game_core::equipment::set_count(cx.mod_id.as_str(), &name, count as i32) {
            Ok(())
        } else {
            Err(not_an_item(item))
        }
    }

    fn grant(&self, cx: &mut CallCx<'_>, item: &str, options: &GrantOptions, promise: Promise) -> ApiResult<()> {
        let name = self.item_name(cx.mod_id, item);
        if !game_core::items::name_ok(&name) {
            return Err(not_an_item(&name));
        }
        let count = options.count.unwrap_or(1);
        if !(1..=999).contains(&count) {
            return Err(ApiError::argument(format!("count: 1 to 999, not {count}")));
        }
        let key = options.key.clone().unwrap_or_default();
        if (options.key.is_some() && key.is_empty()) || key.len() > KEY_MAX || key.contains('\0') {
            return Err(ApiError::argument(format!(
                "key: 1 to {KEY_MAX} bytes, without a NUL (leave it out for none)"
            )));
        }
        let slot = self.storage.borrow().slot(cx.main()?);
        let mut it = self.items.borrow_mut();
        it.load(self.disk.as_ref());
        let owner = owner_of(cx.mod_id);
        let test = owner != cx.mod_id.as_str();
        if !key.is_empty() {
            // (a test's row makes none of the mod's own grants known: as in `bind`)
            let known = |g: &Grant| g.owner == owner && g.key == key && knows(g.slot, slot) && (test || !g.from_tests);
            if it.grants.iter().any(known) {
                crate::bindings::resolve::items_grant(promise, GrantResult::Known);
                return Ok(());
            }
            if it.grants.len() >= KEYED_PER_MOD {
                let keys: HashSet<_> = it
                    .grants
                    .iter()
                    .filter_map(|g| (g.owner == owner && !g.key.is_empty()).then_some(g.key.as_str()))
                    .collect();
                if keys.len() >= KEYED_PER_MOD && !keys.contains(key.as_str()) {
                    host_sys::log::warn(&format!(
                        "items: {owner} has {KEYED_PER_MOD} distinct grant keys, the most a mod keeps: more are refused"
                    ));
                    return Err(ApiError::limit(format!(
                        "the mod has {KEYED_PER_MOD} distinct grant keys, the most it may keep"
                    )));
                }
            }
        }
        if it.grants.len() >= GRANTS_MAX {
            return Err(ApiError::limit(format!("the grants' queue is full ({GRANTS_MAX})")));
        }
        let mut g = Grant::new(owner, &name, i32::try_from(count).unwrap_or(1), &key, GrantState::Queued);
        g.slot = slot;
        g.from_tests = test;
        g.show = options.show.unwrap_or(false);
        g.setup_run = self.perms.borrow().setup_run(cx.mod_id.as_str());
        g.promise = Some(promise);
        cx.mod_id.as_str().clone_into(&mut g.promise_of);
        it.grants.push(g);
        it.dirty = true;
        Ok(())
    }

    fn pending(&self, cx: &mut CallCx<'_>) -> ApiResult<i64> {
        let now = self.storage.borrow().slot(cx.main()?);
        let mut it = self.items.borrow_mut();
        it.load(self.disk.as_ref());
        let owner = owner_of(cx.mod_id);
        let mine = |g: &&Grant| g.state == GrantState::Queued && g.owner == owner && for_slot(g.slot, now);
        Ok(it.grants.iter().filter(mine).count() as i64)
    }

    fn held(&self, cx: &mut CallCx<'_>, item: &str) -> ApiResult<Option<i64>> {
        let name = self.item_name(cx.mod_id, item);
        if !game_core::items::name_ok(&name) {
            return Err(not_an_item(&name));
        }
        Ok(game_core::items::held(&name).map(i64::from))
    }

    fn remove(&self, cx: &mut CallCx<'_>, item: &str, options: &RemoveOptions) -> ApiResult<bool> {
        let main = cx.main()?;
        let name = self.item_name(cx.mod_id, item);
        if !game_core::items::name_ok(&name) {
            return Err(not_an_item(&name));
        }
        let count = options.count.unwrap_or(1);
        if !(1..=999).contains(&count) {
            return Err(ApiError::argument(format!("a remove's count is 1 to 999, not {count}")));
        }
        // (out of play, in an event, loading: nothing taken, false)
        if !game_core::items::ready() {
            return Ok(false);
        }
        let n = i32::try_from(count).unwrap_or(1);
        match game_core::items::take(main, &name, n) {
            Ok(moved) => {
                // (asked: what it took shows at the game's next update, the journal's count, logged when it is less)
                host_sys::log::info(&format!(
                    "items: {} takes {} {name} (asked {count}; the game's next update shows what it took)",
                    cx.mod_id, moved.count
                ));
                // (what was taken, not what was asked, as the game's next update shows it: a stop gives back only
                // that; none taken, nothing kept)
                if let Some(shown) = moved.shown.and_then(|n| u32::try_from(n).ok()) {
                    let w = Write::ItemTaken { item: moved.item, count: moved.count.unsigned_abs() };
                    self.journal.borrow_mut().write_item(main, cx.mod_id, w, shown, 0);
                }
                Ok(true)
            }
            Err(game_core::items::GiveError::NotNow) => Ok(false),
            Err(game_core::items::GiveError::Refused) => Err(ApiError::new(
                ErrorClass::UnknownName,
                format!("the game takes no {name:?} (no pouch content of that name, or this build cannot)"),
            )),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::call::{CallHost, Context, HeapCharge, HeapCounter, Settlements};
    use crate::value::{CallbackId, Value};

    struct Host(std::sync::Arc<Settlements>);

    impl CallHost for Host {
        fn promise(&mut self) -> Promise {
            self.0.promise(1)
        }
        fn call_now(&mut self, _cb: CallbackId) -> ApiResult<Value> {
            Err(ApiError::host("none"))
        }
        fn keep(&mut self, _cb: CallbackId) {}
        fn release(&mut self, _cb: CallbackId) {}
        fn charge(&mut self, bytes: usize) -> Option<HeapCharge> {
            HeapCharge::take(&HeapCounter::new(1 << 20), bytes)
        }
        fn fault(&mut self, _at: &str, _what: &str) {}
    }

    #[test]
    fn keys_escape_and_come_back() {
        let k = "quest 1/a b%";
        let e = key_escape(k);
        assert_eq!(e, "quest%201/a%20b%25");
        assert_eq!(key_unescape(&e).as_deref(), Some(k));
        assert_eq!(key_escape(""), "-");
        assert_eq!(key_unescape("-").as_deref(), Some(""));
        assert!(key_unescape("%zz").is_none());
    }

    /// Each launcher profile's run keeps its mods' grants with its own saves (the Willow Woods team's report): a grant
    /// made in one profile's slot 4 is not pending in another profile's slot 4, nor in a mod's own save profile; and no
    /// profile's run reads the user folder's file, whose grants of no slot (an older Longshot's, every profile's)
    /// would be given in whatever it plays. A run with no profile reads that one, as before.
    #[test]
    fn each_launcher_profile_keeps_its_grants_and_reads_none_of_the_user_folders() {
        use crate::disk::{Disk, MemDisk};
        use crate::services::ServicesConfig;
        use crate::storage::Note;
        use std::path::Path;
        use std::sync::Arc;

        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        for d in ["/u/modstore", "/p/one/saves/modstore", "/p/two/saves/modstore"] {
            assert!(disk.make_dirs(Path::new(d)));
        }
        // (the user folder's file from before: one grant of no slot, one of slot 4)
        let old = b"q - 1 me/mod Item_Bow -\nq 4 1 me/mod Item_Boomerang -\n";
        assert!(disk.write_atomic(Path::new("/u/longshot_mod_items.txt"), old));
        // (a run over user folder `user`, its saves in `saves` when not the user folder, `launcher` when it plays a
        // launcher profile)
        let run_in = |user: &str, saves: Option<&str>, profile: Option<&str>, launcher: bool| {
            let mut s = Services::new(ServicesConfig {
                disk: Arc::clone(&disk) as Arc<dyn Disk>,
                storage_root: Path::new(user).join("modstore"),
                save_storage_root: saves.map(|s| Path::new(s).join("modstore")),
                save_profile: profile.map(str::to_owned),
                launcher_profile: launcher,
                mods_list: None,
                save_user: Box::new(|| Some("0001".into())),
                options: Arc::new(crate::settings::options::MemOptions::default()),
                setting_switch: Box::new(|_, _| None),
            });
            // (slot 4's playthrough loaded)
            let storage = s.storage.get_mut();
            storage.watch(&main);
            storage.notes().note(Note::Read(4));
            storage.frame(&main, 0, None, s.journal.get_mut());
            s
        };
        let run = |saves: Option<&str>, profile: Option<&str>| run_in("/u", saves, profile, saves.is_some());
        let id = ModId::new("me/mod");
        let mut h = Host(Arc::default());
        let mut cx = CallCx::on_main(&main, &id, &mut h);
        let pending = |s: &Services, cx: &mut CallCx<'_>| ItemsApi::pending(s, cx).unwrap();

        let one = run(Some("/p/one/saves"), None);
        assert_eq!(pending(&one, &mut cx), 0, "profile one's run read the user folder's grants");
        let p = cx.host.promise();
        ItemsApi::grant(&one, &mut cx, "Item_Bomb", &GrantOptions { count: None, key: None, show: None }, p).unwrap();
        assert_eq!(pending(&one, &mut cx), 1);
        one.items.borrow_mut().write(disk.as_ref());

        let two = run(Some("/p/two/saves"), None);
        assert_eq!(pending(&two, &mut cx), 0, "profile two's slot 4 has profile one's grant");
        let rando = run(Some("/p/one/saves"), Some("a~rando@seed-1"));
        assert_eq!(pending(&rando, &mut cx), 0, "a mod's own save profile has its launcher profile's grant");
        assert_eq!(pending(&run(Some("/p/one/saves"), None), &mut cx), 1, "profile one's grant is kept for it");
        let none = run(None, None);
        assert_eq!(pending(&none, &mut cx), 2, "a run with no profile reads the user folder's file, as before");
        assert_eq!(disk.read(Path::new("/u/longshot_mod_items.txt"), 1 << 16).ok().as_deref(), Some(&old[..]));

        // (a launcher profile whose saves folder is its user folder too, `--user <profile>/saves`: no per-save store
        // apart, and still the profile's queue, in that folder's modstore/, which a confined game writes; never the
        // file beside it, a user folder's from before)
        let three = Path::new("/p/three/saves");
        assert!(disk.make_dirs(&three.join("modstore")));
        assert!(disk.write_atomic(&three.join("longshot_mod_items.txt"), old));
        let own = run_in("/p/three/saves", None, None, true);
        assert_eq!(pending(&own, &mut cx), 0, "a profile's run over its own saves folder read the file beside it");
        let p = cx.host.promise();
        ItemsApi::grant(&own, &mut cx, "Item_Bomb", &GrantOptions { count: None, key: None, show: None }, p).unwrap();
        own.items.borrow_mut().write(disk.as_ref());
        let queue =
            disk.read(&three.join("modstore").join(JOURNAL_NAME), 1 << 16).expect("the queue in saves/modstore/");
        assert!(String::from_utf8_lossy(&queue).contains("q 4 1 me/mod Item_Bomb -"), "{queue:?}");
        assert_eq!(disk.read(&three.join(JOURNAL_NAME), 1 << 16).ok().as_deref(), Some(&old[..]));
    }

    /// A flush writes the queue once: its save tree's folder made first when it is not there yet (a mod's save
    /// profile's, the first time), and a write that fails under a folder that is there is not tried again at once (a
    /// failed replacement can take its whole retry time, at a frame's end).
    #[test]
    fn a_flush_makes_a_missing_folder_first_and_writes_once() {
        use crate::disk::{Disk, DiskError, EditLock, Entry, EntryKind, MemDisk};
        use std::path::Path;
        use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};

        struct Counting {
            mem: MemDisk,
            writes: AtomicUsize,
            fail: AtomicBool,
        }
        impl Disk for Counting {
            fn read(&self, path: &Path, limit: usize) -> Result<Vec<u8>, DiskError> {
                self.mem.read(path, limit)
            }
            fn read_inside(&self, root: &Path, rel: &str, limit: usize) -> Result<Vec<u8>, DiskError> {
                self.mem.read_inside(root, rel, limit)
            }
            fn list(&self, dir: &Path) -> Option<Vec<Entry>> {
                self.mem.list(dir)
            }
            fn kind(&self, path: &Path) -> Option<EntryKind> {
                self.mem.kind(path)
            }
            fn write_atomic(&self, path: &Path, data: &[u8]) -> bool {
                self.writes.fetch_add(1, Ordering::SeqCst);
                !self.fail.load(Ordering::SeqCst) && self.mem.write_atomic(path, data)
            }
            fn write_in_place(&self, path: &Path, data: &[u8]) -> bool {
                self.mem.write_in_place(path, data)
            }
            fn rename(&self, from: &Path, to: &Path) -> bool {
                self.mem.rename(from, to)
            }
            fn remove_file(&self, path: &Path) -> bool {
                self.mem.remove_file(path)
            }
            fn remove_dir(&self, path: &Path) -> bool {
                self.mem.remove_dir(path)
            }
            fn make_dirs(&self, path: &Path) -> bool {
                self.mem.make_dirs(path)
            }
            fn edit_lock(&self, profile: &Path) -> Option<EditLock> {
                self.mem.edit_lock(profile)
            }
        }

        host_sys::fake::reset();
        let disk = Counting { mem: MemDisk::new(), writes: AtomicUsize::new(0), fail: AtomicBool::new(false) };
        assert!(disk.make_dirs(Path::new("/p/one/saves/modstore")));
        let path =
            journal_path(Path::new("/u/modstore"), Some(Path::new("/p/one/saves/modstore")), Some("a~b@c"), true)
                .unwrap();
        assert_eq!(path, Path::new("/p/one/saves/modstore/.profiles/a~b@c").join(JOURNAL_NAME));
        let mut items = ItemsService::with_path(Some(path.clone()));
        items.write(&disk);
        assert_eq!(disk.writes.load(Ordering::SeqCst), 1, "the folder made first, then one write");
        assert!(disk.read(&path, 1 << 16).is_ok(), "the save profile's queue in its folder");

        disk.fail.store(true, Ordering::SeqCst);
        items.write(&disk);
        assert_eq!(disk.writes.load(Ordering::SeqCst), 2, "a failed write under its folder is tried once a flush");
    }

    #[test]
    fn a_line_reads_back_and_a_given_grant_is_queued_again() {
        let g = parse_line("g 3 me/mod Item_Bomb k1").unwrap();
        assert_eq!(g.state, GrantState::Queued);
        assert_eq!((g.count, g.owner.as_str(), g.item.as_str(), g.key.as_str()), (3, "me/mod", "Item_Bomb", "k1"));
        assert!(parse_line("x 3 me/mod Item_Bomb -").is_none());
        assert!(parse_line("q 1000 me/mod Item_Bomb -").is_none());
        let text = format(&[g]);
        assert!(text.lines().nth(1).is_some_and(|l| l == "q - 3 me/mod Item_Bomb k1"));
    }

    #[test]
    fn a_grants_slot_is_kept_in_its_line_and_gives_it_only_in_that_slot() {
        let g = parse_line("q 2 1 me/mod Item_Bomb -").unwrap();
        assert_eq!((g.slot, g.count), (Some(2), 1));
        assert!(format(&[g]).lines().nth(1).is_some_and(|l| l == "q 2 1 me/mod Item_Bomb -"));
        assert!(parse_line("q - 1 me/mod Item_Bomb -").unwrap().slot.is_none());
        assert!(parse_line("q x 1 me/mod Item_Bomb -").is_none());
        assert!(parse_line("q 100 1 me/mod Item_Bomb -").is_none(), "a slot out of range");
        assert!(for_slot(Some(1), Some(1)) && for_slot(None, Some(1)) && for_slot(None, None));
        assert!(!for_slot(Some(1), Some(0)) && !for_slot(Some(1), None));
    }

    #[test]
    fn a_grant_of_no_slot_takes_the_next_one_and_a_known_key_there_drops_it() {
        let mut it = ItemsService::default();
        let mut kept = Grant::new("me/mod", "Item_Bomb", 1, "k", GrantState::Saved);
        kept.slot = Some(0);
        it.grants.push(kept);
        it.grants.push(Grant::new("me/mod", "Item_Bomb", 1, "k", GrantState::Queued));
        it.grants.push(Grant::new("me/mod", "Item_Arrow", 1, "k2", GrantState::Queued));
        it.grants.push(Grant::new("me/mod", "Item_Arrow", 1, "", GrantState::Queued));
        it.bind(0);
        let got: Vec<_> = it.grants.iter().map(|g| (g.item.as_str(), g.key.as_str(), g.slot)).collect();
        assert_eq!(got, [("Item_Bomb", "k", Some(0)), ("Item_Arrow", "k2", Some(0)), ("Item_Arrow", "", Some(0))]);
        assert!(it.dirty);
    }

    fn rows(it: &ItemsService) -> Vec<(&str, char, Option<i32>)> {
        it.grants.iter().map(|g| (g.key.as_str(), g.state.char(), g.slot)).collect()
    }

    fn keyed(key: &str, state: GrantState, slot: Option<i32>) -> Grant {
        let mut g = Grant::new("me/mod", "Item_Bomb", 1, key, state);
        g.slot = slot;
        g
    }

    #[test]
    fn a_given_or_saved_grant_of_no_slot_takes_it_and_the_other_row_goes() {
        let mut it = ItemsService::default();
        it.grants.push(keyed("a", GrantState::Queued, Some(0)));
        it.grants.push(keyed("b", GrantState::Saved, Some(0)));
        it.grants.push(keyed("a", GrantState::Given, None));
        it.grants.push(keyed("b", GrantState::Saved, None));
        it.bind(0);
        assert_eq!(rows(&it), [("a", 'g', Some(0)), ("b", 's', Some(0))], "the given one kept, not dropped as known");
    }

    #[test]
    fn a_slot_deleted_or_made_anew_forgets_its_keys_and_hands_on_its_waiting_grants() {
        use crate::storage::SlotChange as C;
        for c in [C::Gone(1), C::New(1)] {
            let mut it = ItemsService::default();
            it.grants.push(keyed("old", GrantState::Saved, Some(1)));
            it.grants.push(keyed("q", GrantState::Queued, Some(1)));
            it.grants.push(keyed("g", GrantState::Given, Some(1)));
            it.grants.push(keyed("other", GrantState::Saved, Some(2)));
            it.grants.push(keyed("all", GrantState::Saved, Some(EVERY_SLOT)));
            it.slot_changed(c);
            assert_eq!(
                rows(&it),
                [("q", 'q', None), ("g", 'g', None), ("other", 's', Some(2)), ("all", 's', Some(EVERY_SLOT))]
            );
            // (the new playthrough is loaded: the old key sent again is given, not `known`)
            it.grants.push(keyed("old", GrantState::Queued, None));
            it.bind(1);
            assert!(it.grants.iter().any(|g| g.key == "old" && g.state == GrantState::Queued && g.slot == Some(1)));
        }
    }

    #[test]
    fn a_playthrough_saved_into_another_slot_takes_its_keys_there() {
        let mut it = ItemsService::default();
        it.grants.push(keyed("s", GrantState::Saved, Some(1)));
        it.grants.push(keyed("g", GrantState::Given, Some(1)));
        it.grants.push(keyed("q", GrantState::Queued, Some(1)));
        it.grants.push(keyed("was", GrantState::Saved, Some(2)));
        it.slot_changed(crate::storage::SlotChange::Copied { from: 1, to: 2 });
        assert_eq!(
            rows(&it),
            [("s", 's', Some(1)), ("g", 'q', Some(1)), ("q", 'q', Some(1)), ("s", 's', Some(2)), ("g", 'g', Some(2))]
        );
    }

    #[test]
    fn rotating_through_fresh_slots_leaves_room_for_new_grant_keys() {
        use crate::storage::Note;
        const SAVED_KEYS: usize = 3_000;

        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        let storage = s.storage.get_mut();
        storage.watch(&main);
        let notes = storage.notes();
        notes.note(Note::Read(0));
        for slot in 1..=5 {
            notes.note(Note::Request);
            notes.note(Note::Created(slot));
            notes.note(Note::Staged(slot));
            notes.note(Note::Written(slot));
        }
        storage.frame(&main, 0, None, s.journal.get_mut());

        let it = s.items.get_mut();
        it.grants.extend((0..SAVED_KEYS).map(|i| keyed(&format!("k{i}"), GrantState::Saved, Some(0))));
        for change in storage.take_slot_changes(&main) {
            it.slot_changed(change);
        }
        for slot in 0..=5 {
            assert_eq!(it.grants.iter().filter(|g| g.slot == Some(slot)).count(), SAVED_KEYS);
        }

        let id = ModId::new("me/mod");
        let mut h = Host(std::sync::Arc::default());
        let mut cx = CallCx::on_main(&main, &id, &mut h);
        let mut grant = |key: &str| {
            let opts = GrantOptions { count: None, key: Some(key.into()), show: None };
            let p = cx.host.promise();
            ItemsApi::grant(&s, &mut cx, "Item_Bomb", &opts, p)
        };
        grant("new").unwrap();
        let mut it = s.items.borrow_mut();
        let added = it.grants.last().unwrap();
        assert_eq!((added.key.as_str(), added.state, added.slot), ("new", GrantState::Queued, Some(5)));
        it.grants.extend((SAVED_KEYS..KEYED_PER_MOD - 1).map(|i| keyed(&format!("k{i}"), GrantState::Saved, Some(0))));
        drop(it);

        let other_slots_key = format!("k{SAVED_KEYS}");
        grant(&other_slots_key).unwrap(); // (known in slot 0 only: slot 5 can queue it at the limit)
        let it = s.items.borrow();
        let added = it.grants.last().unwrap();
        assert_eq!(
            (added.key.as_str(), added.state, added.slot),
            (other_slots_key.as_str(), GrantState::Queued, Some(5))
        );
        drop(it);
        assert_eq!(grant("over-the-limit").unwrap_err().class, ErrorClass::Limit);
    }

    /// A grant a mod's tests made is the mod's this session, and never in the file: reopened (a later game, the test run
    /// quit with no save), only the mod's own grants are there to be given again, a copy to another slot's too.
    #[test]
    fn a_grant_a_mods_tests_make_is_not_kept_for_a_later_game() {
        let disk: std::sync::Arc<dyn crate::disk::Disk> = std::sync::Arc::new(crate::disk::MemDisk::new());
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::clone(&disk));
        let path = PathBuf::from(JOURNAL_NAME);
        s.items.get_mut().path = Some(path.clone());
        let mut h = Host(std::sync::Arc::default());
        for (caller, key) in [("tests:me/mod", "test"), ("me/mod", "mod")] {
            let id = ModId::new(caller);
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            let opts = GrantOptions { count: None, key: Some(key.into()), show: None };
            ItemsApi::grant(&s, &mut cx, "Item_Bomb", &opts, p).unwrap();
        }
        let it = s.items.get_mut();
        let mine: Vec<_> = it.grants.iter().map(|g| (g.owner.as_str(), g.key.as_str())).collect();
        assert_eq!(mine, [("me/mod", "test"), ("me/mod", "mod")], "both the mod's this session");
        for g in &mut it.grants {
            (g.state, g.slot) = (GrantState::Given, Some(1));
        }
        it.slot_changed(crate::storage::SlotChange::Copied { from: 1, to: 2 });
        assert_eq!(it.grants.len(), 4);
        it.write(disk.as_ref());
        let mut again = ItemsService::with_path(Some(path));
        again.load(disk.as_ref());
        let kept: Vec<_> = again.grants.iter().map(|g| (g.owner.as_str(), g.key.as_str(), g.slot)).collect();
        assert_eq!(
            kept,
            [("me/mod", "mod", Some(1)), ("me/mod", "mod", Some(2))],
            "the test's grant is not given again"
        );
    }

    /// What the mods were told: each event's payload.
    #[derive(Default)]
    struct Told(Vec<Value>);

    impl ScriptHost for Told {
        fn start(
            &mut self,
            _: &MainThread,
            _: &mut Services,
            _: &crate::script::ScriptMod,
        ) -> Result<(), crate::script::StartError> {
            Ok(())
        }
        fn frame_begin(&mut self, _: &MainThread, _: u64) {}
        fn fire(&mut self, _: &MainThread, _: &mut Services, _: u16, v: &Value, _: Option<&ModId>) {
            self.0.push(v.clone());
        }
        fn settle(&mut self, _: &MainThread, _: &mut Services) {}
        fn frame_end(&mut self, _: &MainThread) {}
        fn stop(&mut self, _: &MainThread, _: &ModId, _: &str) {}
        fn reap(&mut self, _: &MainThread) -> Vec<(ModId, crate::script::Stop)> {
            Vec::new()
        }
        fn fire_handle(&mut self, _: &MainThread, _: &mut Services, _: u16, _: crate::value::Handle, _: &Value) {}
    }

    /// A test's grant given, its test run ended before the game reported the add: the `items.granted` the mod still
    /// running hears names the mod and the key.
    #[test]
    fn a_test_grant_given_as_its_run_ends_is_still_named_when_reported() {
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        let mut h = Host(std::sync::Arc::default());
        {
            let id = ModId::new("tests:me/mod");
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            let opts = GrantOptions { count: None, key: Some("k".into()), show: None };
            ItemsApi::grant(&s, &mut cx, "Item_Bomb", &opts, p).unwrap();
        }
        let g = &mut s.items.get_mut().grants[0];
        (g.state, g.tag) = (GrantState::Given, 7);
        s.mod_stopped(&main, &ModId::new("tests:me/mod"));
        assert!(s.items.get_mut().grants.is_empty(), "the run's grant left the queue");
        let seen = Seen { out: vec![added(7)], ..Seen::default() };
        let mut told = Told::default();
        s.items_apply(seen, &main, &mut told);
        let v = &told.0[0];
        assert_eq!(v.field("mod"), Some(&Value::String("me/mod".into())));
        assert_eq!(v.field("key"), Some(&Value::String("k".into())));
    }

    /// L5: a mod turned off before a save, its keyed grant's give taken back by the undo (the journal hands the grant's
    /// tag on): the grant is queued again, so a save after it keeps no row of it as saved (its key would be known in a
    /// save without the item, and never given again), and the mod's next start gives it.
    #[test]
    fn a_grant_an_undo_took_back_is_queued_again_and_a_save_does_not_keep_it() {
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        let mut h = Host(std::sync::Arc::default());
        let id = ModId::new("me/mod");
        {
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            let opts = GrantOptions { count: None, key: Some("k".into()), show: None };
            ItemsApi::grant(&s, &mut cx, "Item_Boomerang", &opts, p).unwrap();
        }
        {
            // (and one with no key: its mod grants it again when it wants it, so it is not queued again)
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            let opts = GrantOptions { count: None, key: None, show: None };
            ItemsApi::grant(&s, &mut cx, "Item_Bomb", &opts, p).unwrap();
        }
        {
            // (and one with a key the save marked saved while its undo was in flight)
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            let opts = GrantOptions { count: None, key: Some("k2".into()), show: None };
            ItemsApi::grant(&s, &mut cx, "Item_Hookshot", &opts, p).unwrap();
        }
        let grants = &mut s.items.get_mut().grants;
        (grants[0].state, grants[0].tag) = (GrantState::Given, 7);
        (grants[1].state, grants[1].tag) = (GrantState::Given, 8);
        (grants[2].state, grants[2].tag) = (GrantState::Saved, 9);
        s.mod_stopped(&main, &id);
        s.items.get_mut().undone(&[7, 8, 9]);
        s.items_apply(Seen { saved: 1, ..Seen::default() }, &main, &mut Told::default());
        let rows = s.grants_of("me/mod");
        let keyed: Vec<_> = rows.iter().filter(|r| r.0 == "Item_Boomerang").collect();
        assert_eq!(keyed.len(), 1);
        assert_eq!((keyed[0].2.as_str(), keyed[0].3), ("k", 'q'), "queued again");
        assert!(!rows.iter().any(|r| r.0 == "Item_Bomb" && r.3 == 'q'), "the grant with no key is not queued again");
        let saved: Vec<_> = rows.iter().filter(|r| r.0 == "Item_Hookshot").collect();
        assert_eq!((saved.len(), saved[0].3), (1, 'q'), "the saved one queued again");
    }

    /// The game's report of the add a grant of `tag` made, as a poll gives it (the mod and key not yet filled).
    fn added(tag: u32) -> ItemEvent {
        let event = ItemGrantedEvent {
            item: "Item_Bomb".into(),
            count: 1,
            reason: ItemReason::Script,
            r#mod: None,
            key: None,
            current_save: false,
            pending_playthrough_id: None,
        };
        ItemEvent::Grant { event, tag, observed_at: 0 }
    }

    /// A test's grant given out of the queue's order (it waited on a full pouch while 64 later ones were given and
    /// reported), its run ended before its own add was reported: its `items.granted` still names the mod and key.
    #[test]
    fn a_test_grant_reported_after_many_others_still_names_its_mod_at_the_runs_end() {
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        let mut h = Host(std::sync::Arc::default());
        let id = ModId::new("tests:me/mod");
        for n in 0..=RECENT {
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            let opts = GrantOptions { count: None, key: Some(format!("k{n}")), show: None };
            ItemsApi::grant(&s, &mut cx, "Item_Bomb", &opts, p).unwrap();
        }
        for (n, g) in s.items.get_mut().grants.iter_mut().enumerate() {
            (g.state, g.tag) = (GrantState::Given, u32::try_from(n).unwrap() + 1);
        }
        let mut told = Told::default();
        let later = (2..=u32::try_from(RECENT).unwrap() + 1).map(added).collect();
        s.items_apply(Seen { out: later, ..Seen::default() }, &main, &mut told);
        s.mod_stopped(&main, &id);
        s.items_apply(Seen { out: vec![added(1)], ..Seen::default() }, &main, &mut told);
        let v = told.0.last().unwrap();
        assert_eq!(v.field("mod"), Some(&Value::String("me/mod".into())));
        assert_eq!(v.field("key"), Some(&Value::String("k0".into())));
    }

    /// A test's grant that made two adds of one tag (a quiver and its arrows), its run ended before the poll: both
    /// adds, reported in one poll, name the mod and key.
    #[test]
    fn a_test_grants_two_adds_reported_after_its_run_both_name_its_mod() {
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        let mut h = Host(std::sync::Arc::default());
        let id = ModId::new("tests:me/mod");
        {
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            let opts = GrantOptions { count: None, key: Some("k".into()), show: None };
            ItemsApi::grant(&s, &mut cx, "Item_Bomb", &opts, p).unwrap();
        }
        let g = &mut s.items.get_mut().grants[0];
        (g.state, g.tag) = (GrantState::Given, 7);
        s.mod_stopped(&main, &id);
        let mut told = Told::default();
        s.items_apply(Seen { out: vec![added(7), added(7)], ..Seen::default() }, &main, &mut told);
        assert!(s.items.get_mut().unreported.is_empty(), "let go once its adds are reported");
        for v in &told.0 {
            assert_eq!(v.field("mod"), Some(&Value::String("me/mod".into())));
            assert_eq!(v.field("key"), Some(&Value::String("k".into())));
        }
        assert_eq!(told.0.len(), 2);
    }

    /// A test's grant given whose add the game never reports (a song known already): its run ended, it is not kept
    /// for ever, so the list leaves room for later runs' grants.
    #[test]
    fn a_test_grant_never_reported_is_let_go_after_a_while() {
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        let mut h = Host(std::sync::Arc::default());
        let id = ModId::new("tests:me/mod");
        {
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            ItemsApi::grant(&s, &mut cx, "Item_Bomb", &GrantOptions::default(), p).unwrap();
        }
        let g = &mut s.items.get_mut().grants[0];
        (g.state, g.tag) = (GrantState::Given, 7);
        s.mod_stopped(&main, &id);
        assert_eq!(s.items.get_mut().unreported.len(), 1, "kept for a report to come");
        let mut told = Told::default();
        s.items.get_mut().frames += 100_000;
        s.items_apply(Seen::default(), &main, &mut told);
        assert!(s.items.get_mut().unreported.is_empty(), "let go long after");
    }

    /// A test's grant kept for its report, then no poll for longer than the wait (no mod watched the items): the
    /// first poll after names no mod for its tag, as for any add reported that late.
    #[test]
    fn a_test_grant_kept_too_long_names_no_mod_at_the_next_poll() {
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        let mut h = Host(std::sync::Arc::default());
        let id = ModId::new("tests:me/mod");
        {
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            let opts = GrantOptions { count: None, key: Some("k".into()), show: None };
            ItemsApi::grant(&s, &mut cx, "Item_Bomb", &opts, p).unwrap();
        }
        let g = &mut s.items.get_mut().grants[0];
        (g.state, g.tag) = (GrantState::Given, 7);
        s.mod_stopped(&main, &id);
        s.items.get_mut().frames += 100_000;
        let mut told = Told::default();
        s.items_apply(Seen { out: vec![added(7)], ..Seen::default() }, &main, &mut told);
        assert_eq!(told.0[0].field("mod"), Some(&Value::Null), "let go before the poll's adds are named");
        assert!(s.items.get_mut().unreported.is_empty());
    }

    /// The mod's own grant of no slot, bound to a slot where only a test's row has its key: queued there, not
    /// `known` (the test's row goes when its run ends, and never goes in the file).
    #[test]
    fn a_mods_own_grant_bound_is_not_known_by_a_tests_row() {
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        let mut h = Host(std::sync::Arc::default());
        for (caller, key) in [("tests:me/mod", "t"), ("me/mod", "k")] {
            let id = ModId::new(caller);
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            let opts = GrantOptions { count: None, key: Some(key.into()), show: None };
            ItemsApi::grant(&s, &mut cx, "Item_Bomb", &opts, p).unwrap();
        }
        let it = s.items.get_mut();
        // (the test's grant given in slot 1's play: its key the same as the mod's)
        (it.grants[0].state, it.grants[0].slot, it.grants[0].key) = (GrantState::Given, Some(1), "k".into());
        it.bind(1);
        let mine: Vec<_> = it.grants.iter().filter(|g| !g.from_tests).map(|g| (g.state, g.slot)).collect();
        assert_eq!(mine, [(GrantState::Queued, Some(1))], "the mod's grant waits in slot 1");
    }

    /// The mod's own grant made while a test's row has its key: queued, not `known`.
    #[test]
    fn a_mods_own_grant_is_not_known_by_a_tests_row() {
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        let mut h = Host(std::sync::Arc::default());
        for caller in ["tests:me/mod", "me/mod"] {
            let id = ModId::new(caller);
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            let opts = GrantOptions { count: None, key: Some("k".into()), show: None };
            ItemsApi::grant(&s, &mut cx, "Item_Bomb", &opts, p).unwrap();
        }
        let rows: Vec<_> = s.items.get_mut().grants.iter().map(|g| g.from_tests).collect();
        assert_eq!(rows, [true, false], "the mod's grant queued beside the test's");
    }

    /// A test's grant, given with no slot yet, bound to a slot where the mod's own grant has its key: the mod's row
    /// stays, so the file still knows the key there.
    #[test]
    fn a_test_grant_bound_beside_the_mods_own_leaves_its_row_in_the_file() {
        let disk: std::sync::Arc<dyn crate::disk::Disk> = std::sync::Arc::new(crate::disk::MemDisk::new());
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::clone(&disk));
        let path = PathBuf::from(JOURNAL_NAME);
        s.items.get_mut().path = Some(path.clone());
        let mut h = Host(std::sync::Arc::default());
        for (caller, key) in [("me/mod", "k"), ("tests:me/mod", "t")] {
            let id = ModId::new(caller);
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            let opts = GrantOptions { count: None, key: Some(key.into()), show: None };
            ItemsApi::grant(&s, &mut cx, "Item_Bomb", &opts, p).unwrap();
        }
        let it = s.items.get_mut();
        (it.grants[0].state, it.grants[0].slot) = (GrantState::Saved, Some(1));
        // (the test's grant given in another slot's play, before slot 1's was saved: its key the same)
        (it.grants[1].state, it.grants[1].slot, it.grants[1].key) = (GrantState::Given, None, "k".into());
        it.bind(1);
        it.write(disk.as_ref());
        let mut again = ItemsService::with_path(Some(path));
        again.load(disk.as_ref());
        let kept: Vec<_> = again.grants.iter().map(|g| (g.key.as_str(), g.state, g.slot)).collect();
        assert_eq!(kept, [("k", GrantState::Saved, Some(1))], "the mod's saved key kept in slot 1");
    }

    /// A mod's tests ended (their runner stopped): the grants they made go, so a second test run in the same game is
    /// not told `known` for a key the first used; the mod's own grants stay.
    #[test]
    fn a_test_runs_grants_go_when_it_ends() {
        let main = MainThread::for_tests();
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        let mut h = Host(std::sync::Arc::default());
        let mut grant = |s: &Services, caller: &str, key: &str| {
            let id = ModId::new(caller);
            let mut cx = CallCx::on_main(&main, &id, &mut h);
            let p = cx.host.promise();
            let opts = GrantOptions { count: None, key: Some(key.into()), show: None };
            ItemsApi::grant(s, &mut cx, "Item_Bomb", &opts, p).unwrap();
        };
        grant(&s, "me/mod", "mod");
        grant(&s, "tests:me/mod", "k");
        assert_eq!(s.items.get_mut().grants.len(), 2);
        s.mod_stopped(&main, &ModId::new("tests:me/mod"));
        let keys: Vec<_> = s.items.get_mut().grants.iter().map(|g| g.key.clone()).collect();
        assert_eq!(keys, ["mod"], "the run's grant gone, the mod's kept");
        grant(&s, "tests:me/mod", "k");
        let it = s.items.get_mut();
        let rows: Vec<_> = it.grants.iter().map(|g| (g.key.as_str(), g.state)).collect();
        assert_eq!(rows, [("mod", GrantState::Queued), ("k", GrantState::Queued)], "the second run's grant is queued");
    }

    #[test]
    fn an_older_files_saved_keys_are_known_in_every_slot() {
        let g = parse_line("s 1 me/mod Item_Bomb k").unwrap();
        assert_eq!(g.slot, Some(EVERY_SLOT));
        assert!(format(&[g]).lines().nth(1).is_some_and(|l| l == "s * 1 me/mod Item_Bomb k"));
        assert_eq!(parse_line("s * 1 me/mod Item_Bomb k").unwrap().slot, Some(EVERY_SLOT));
        assert!(parse_line("q * 1 me/mod Item_Bomb k").is_none(), "only a saved key is known everywhere");
        assert_eq!(parse_line("q 1 me/mod Item_Bomb k").unwrap().slot, None);
        let mut it = ItemsService::default();
        it.grants.push(parse_line("s 1 me/mod Item_Bomb k").unwrap());
        for slot in [3, 0] {
            it.grants.push(keyed("k", GrantState::Queued, None));
            it.bind(slot);
            assert_eq!(rows(&it), [("k", 's', Some(EVERY_SLOT))], "known in slot {slot} too");
        }
    }

    #[test]
    fn nothing_is_given_after_a_load_until_storage_has_seen_its_slot() {
        let mut it = ItemsService { frames: 1, ..ItemsService::default() };
        assert!(it.may_give(5, false));
        it.frames = 2;
        assert!(!it.may_give(5, true), "the load seen before storage's note");
        it.frames = 3;
        assert!(!it.may_give(5, false));
        it.frames = 4;
        assert!(it.may_give(6, false), "storage saw it");
        it.frames = 5;
        assert!(it.may_give(7, true), "storage saw this one already");
        it.frames = 6;
        assert!(!it.may_give(7, true), "a reload with no load note");
        it.frames = 6 + RELOAD_WAIT_FRAMES;
        assert!(it.may_give(7, false), "not for ever");
    }

    /// A grant asking for a window, queued, with its own tag (as `give_one` sets one before the give).
    fn showing(key: &str, tag: u32) -> Grant {
        let mut g = keyed(key, GrantState::Queued, Some(1));
        (g.show, g.tag) = (true, tag);
        g
    }

    fn windows(it: &ItemsService) -> Vec<(&str, u32)> {
        it.shows.iter().map(|s| (s.owner.as_str(), s.tag)).collect()
    }

    #[test]
    fn a_grant_given_again_for_a_load_shows_no_window_again() {
        let mut it = ItemsService { frames: 1000, ..ItemsService::default() };
        it.grants.extend([showing("old", 11), showing("new", 22)]);
        it.frames = 10;
        it.taken(0, 10, true);
        it.frames = 900;
        it.taken(1, 900, true);
        assert_eq!(windows(&it), [("me/mod", 11), ("me/mod", 22)]);
        assert!(it.grants.iter().all(|g| !g.show), "used up once taken");
        it.frames = 1000;
        assert_eq!(it.given_back(false), (1, 1), "a guess keeps the grant just given");
        assert_eq!(windows(&it), [("me/mod", 22)], "a guess drops only the window of the grant that went back");
        it.taken(0, 1000, true);
        assert_eq!(windows(&it), [("me/mod", 22)], "given again: no second window");
        (it.settled, it.window_same) = (99, 9);
        assert_eq!(it.given_back(true), (2, 0), "a load seen takes it back too");
        assert_eq!(windows(&it), [], "a load seen drops every window");
        assert_eq!((it.settled, it.window_seen, it.window_same), (0, None, 0), "and the window's watch starts again");
    }

    #[test]
    fn a_window_asked_after_a_load_seen_is_kept() {
        // (the frame's order: the load's poll, then the grant a mod made in storage.save.loaded)
        let mut it = ItemsService { frames: 50, ..ItemsService::default() };
        it.grants.extend([showing("before", 1), showing("after", 2)]);
        it.taken(0, 40, true);
        it.given_back(true);
        it.taken(1, 50, true);
        assert_eq!(windows(&it), [("me/mod", 2)], "only the new playthrough's window");
    }

    #[test]
    fn a_playthrough_saved_into_another_slot_cannot_show_its_grant_again() {
        let mut it = ItemsService::default();
        it.grants.push(showing("g", 7));
        it.taken(0, 5, true);
        it.shows.clear();
        it.slot_changed(crate::storage::SlotChange::Copied { from: 1, to: 2 });
        assert_eq!(rows(&it), [("g", 'q', Some(1)), ("g", 'g', Some(2))], "the source given again later");
        assert!(it.grants.iter().all(|g| !g.show));
        it.taken(0, 9, true);
        assert_eq!(windows(&it), [], "given again in slot 1: no window");
    }

    #[test]
    fn a_window_is_queued_only_where_it_can_show_and_while_there_is_room() {
        let mut it = ItemsService::default();
        it.grants.push(showing("no-window-build", 1));
        it.taken(0, 1, false);
        assert_eq!(
            (windows(&it), it.grants[0].show),
            (vec![], false),
            "a build without the window: none, show used up"
        );
        it.grants.clear();
        it.grants.extend((0..=SHOWS_MAX).map(|i| showing("k", u32::try_from(i).unwrap() + 1)));
        for i in 0..=SHOWS_MAX {
            it.taken(i, 2, true);
        }
        assert_eq!(it.shows.len(), SHOWS_MAX);
        assert!(it.told_shows_full && it.grants.iter().all(|g| !g.show), "the one past the room used up too");
    }

    #[test]
    fn a_stopped_mods_windows_go_and_its_waiting_grants_show_none_later() {
        let mut it = ItemsService::default();
        it.grants.extend([showing("given", 1), showing("waits", 2)]);
        let mut other = Grant::new("other/mod", "Item_Bomb", 1, "", GrantState::Queued);
        (other.show, other.tag) = (true, 3);
        it.grants.push(other);
        it.taken(0, 1, true);
        it.taken(2, 1, true);
        it.stopped("me/mod");
        assert_eq!(windows(&it), [("other/mod", 3)]);
        assert!(!it.grants[1].show, "its waiting grant shows none when its mod starts again");
        it.taken(1, 2, true);
        assert_eq!(windows(&it), [("other/mod", 3)]);
    }

    /// A mod's stop: the rows it owns show nothing more, and the Promises it holds go, each by its own owner (a test's
    /// grant is the mod's row with the runner's Promise; the last row, of another mod with the mod's Promise, pins the
    /// two apart).
    #[test]
    fn a_stop_takes_the_shows_it_owns_and_the_promises_it_holds() {
        let mut h = Host(std::sync::Arc::default());
        let mut row = |owner: &str, promise_of: &str| {
            let mut g = Grant::new(owner, "Item_Bomb", 1, "", GrantState::Queued);
            (g.show, g.promise) = (true, Some(h.promise()));
            promise_of.clone_into(&mut g.promise_of);
            g
        };
        let rows = [
            row("me/mod", "me/mod"),
            row("me/mod", "tests:me/mod"),
            row("other/mod", "other/mod"),
            row("other/mod", "me/mod"),
        ];
        let mut it = ItemsService::default();
        it.grants.extend(rows);
        it.stopped("me/mod");
        let left: Vec<_> = it.grants.iter().map(|g| (g.show, g.promise.is_some())).collect();
        assert_eq!(left, [(false, false), (false, true), (true, true), (true, false)], "(show, a Promise) of each row");
    }

    #[test]
    fn a_grant_off_the_main_thread_is_refused() {
        let s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        let id = ModId::new("me/mod");
        let mut h = Host(std::sync::Arc::default());
        let p = h.promise();
        let mut cx = CallCx::elsewhere(Context::Worker, &id, &mut h);
        let opts = GrantOptions { count: None, key: Some("k".into()), show: None };
        assert!(ItemsApi::grant(&s, &mut cx, "Item_Bomb", &opts, p).is_err());
        assert!(ItemsApi::pending(&s, &mut cx).is_err());
        assert!(s.items.borrow().grants.is_empty());
    }

    /// `items.equipmentChanged`: the first read of a slot is told as no change; a slot that changed is told once, with
    /// what he wore; a slot not read now (the flags not there) keeps its last read and tells nothing, nor when it is
    /// read again the same.
    #[test]
    fn what_link_wears_is_told_once_for_each_slot_that_changed() {
        let s = |v: &str| Some(Some(v.to_owned()));
        let none = Some(None);
        let mut seen: [Option<Option<String>>; 5] = Default::default();
        let start = [s("Weapon_Sword_Kokiri"), s("Weapon_Shield_Deku"), none.clone(), none.clone(), None];
        assert!(worn_changes(&mut seen, start.clone()).is_empty(), "the first read: nothing told");
        assert!(worn_changes(&mut seen, start).is_empty(), "the same again");
        // (the Bunny Hood on, the boots read for the first time)
        let sword = s("Weapon_Sword_Kokiri");
        let hood = [sword.clone(), s("Weapon_Shield_Deku"), none.clone(), s("Armor_Child_Mask_Bunny"), none.clone()];
        assert_eq!(worn_changes(&mut seen, hood), [(3, Some("Armor_Child_Mask_Bunny".to_owned()), None)]);
        // (nothing read this frame: kept)
        assert!(worn_changes(&mut seen, Default::default()).is_empty());
        // (the hood off and the shield changed in one frame: both, in the slots' order)
        let off = [s("Weapon_Sword_Kokiri"), s("Weapon_Shield_Hylian"), none.clone(), none.clone(), none.clone()];
        assert_eq!(
            worn_changes(&mut seen, off),
            [
                (1, Some("Weapon_Shield_Hylian".to_owned()), Some("Weapon_Shield_Deku".to_owned())),
                (3, None, Some("Armor_Child_Mask_Bunny".to_owned())),
            ]
        );
        assert_eq!(EQUIPMENT_SLOTS[3], EquipmentSlot::Accessory);
        assert_eq!(EQUIPMENT_SLOTS.map(native_slot), game_core::gear::Slot::ALL, "the same order");
    }
}
