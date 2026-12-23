//! The module `longshot/storage` (spec 9.5, 9.6): each mod's own key-value data in three scopes, kept as files under
//! the user folder, never inside the game's own save files.
//!
//! ```text
//! <user>/modstore/global/<owner>~<name>.json                  storage.global: with the mod
//! <user>/modstore/profile/<list>/<owner>~<name>.json          storage.profile: with the mod list ("default", or
//!                                                             "list-" and the FNV-1a hash of the profile's
//!                                                             profile.json's path)
//! <user>/modstore/save/<user id>/slot_NN/<owner>~<name>.json  storage.save: with save slot NN (the one per-save
//!                                                             store: a mod's separate saves' slot NN is its
//!                                                             slot_NN/.profiles/<save profile>/, api::profiles)
//! ```
//!
//! A file, one a mod and a scope (format 1; `docs/modding/storage.md#on-the-disk`):
//!
//! ```text
//! {"format":1,"mod":"owner/name","modVersion":"1.2.0","scope":"save","slot":0,"dataVersion":3,"data":{
//! "key":<the value's JSON>,
//! ...
//! }}
//! ```
//!
//! Keys in byte order, one a line. A file from a newer version of the mod than the one running, or of a newer format,
//! is refused for this run (`NewerDataError`) and never written over; a file that is not one is kept aside as
//! `<file>.bad` and the scope starts empty.
//!
//! **Writes never wait for the disk** on the main thread: a write takes a snapshot of the scope (its values are shared,
//! so a snapshot is one pointer a key) and hands it to one writer thread, which makes the file's text and writes it
//! whole or not at all. The main thread reads the disk only when it is bounded and expected: a mod's global and profile
//! data when it starts, and the mods' data of a slot when the game loads that slot.
//!
//! **The save's moments.** The game's file system and save request tell [`StorageNotes`] about the save slots, from
//! any thread; [`Storage::frame`] acts on them at the next acquire phase. A save asked snapshots `storage.save`; the
//! save written commits that snapshot to the slot; a slot read makes the working data that slot's (what changed since
//! is dropped, as the game drops its own). The undo journal follows the same moments (save asked, saved, loaded), and
//! the items' grant queue follows what became of each slot's playthrough ([`SlotChange`], [`Storage::take_slot_changes`]).
//!
//! **Quotas** (spec 12.6), checked before anything changes: `storage.global` 16 MB a mod, `storage.profile` 4 MB a
//! mod and list, `storage.save` 4 MB a mod and slot, counted as each key's bytes and its value's JSON text; a key 1 to
//! 256 bytes, a scope at most 8192 keys.
//!
//! **Save flags** (`storage.save.flags`, ported from untested C): a mod's declared save flags, kept in the save scope's
//! data as one entry of the empty key, which no mod's key can be, so they are committed, read back and refused with
//! the rest of `storage.save`, and counted in its quota.

use std::collections::{BTreeMap, VecDeque};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::{Arc, Condvar, Mutex, MutexGuard};

use game_sites::MainThread;
use strict_json::{Kind, Node};

use crate::disk::Disk;
use crate::error::{ApiError, ApiResult, ErrorClass};
use crate::journal::Journal;
use crate::json;
pub use crate::manifest::SettingScope as Scope;
use crate::manifest::{ModManifest, SaveFlag, SaveFlagKind, Version};

/// The most bytes of a key.
pub const KEY_BYTES: usize = 256;
/// Keys one scope holds, at most.
pub const KEYS: usize = 8192;
/// `storage.global`'s quota.
pub const GLOBAL_QUOTA: usize = 16 << 20;
/// `storage.profile`'s quota.
pub const PROFILE_QUOTA: usize = 4 << 20;
/// `storage.save`'s quota.
pub const SAVE_QUOTA: usize = 4 << 20;
/// The files' format.
pub const FORMAT: i64 = 1;
/// Global and profile data is written this long after its last change.
pub const FLUSH_NS: i64 = 1_000_000_000;
/// Save slots: `slot_00` to `slot_99`.
pub const SLOTS: i32 = 100;
/// The game's notes kept between two frames.
pub const NOTES: usize = 64;
/// Maximum number of in-flight snapshots retained across mounts and loads.
pub const STAGED_MAX: usize = 4;
/// How long a request can wait for a progress file to open. Once claimed, its snapshot follows
/// that write through close and commit. Hosts without identified opens use the first close or
/// completion. Compare event times so a late frame cannot make a timely request expire (#3718).
pub const REQUEST_WAIT_NS: i64 = game_core::save_now::CONFIRM_TIMEOUT_NS;
/// A data version's highest.
pub const DATA_VERSION_MAX: i64 = 2_147_483_647;
/// A value's JSON text, at most (`LSAPI_VALUE_BYTES`).
pub const VALUE_BYTES: usize = 262_144;
/// A value's depth, at most (`LSAPI_VALUE_DEPTH`).
pub const VALUE_DEPTH: usize = 64;

const FLAGS_KEY: &str = "";

/// The save flags' changes kept for `storage.save.flagChanged` until the services tell them (at the next acquire phase),
/// at most: a set that would change a value past them is refused (`LimitError`, nothing changed), as the other queues'
/// adds are, so an accepted set is always told.
pub const FLAG_CHANGES: usize = 1024;

/// A save flag set to another value (`storage.save.flagChanged`'s, the services tell it).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct FlagChange {
    /// The mod whose flag it is (its declaration's).
    pub owner: String,
    /// The flag's id.
    pub name: String,
    /// Its value now.
    pub value: i64,
    /// Its value before.
    pub previous: i64,
}

/// Whether `other` may reach `owner`'s shared save flags (`save.flags.of(owner)`): joined to it by a dependency, either
/// way (`owner` names `other` in `"dependencies"`, or `other` names `owner`), of any kind but `!` (incompatible). The
/// one place this is decided.
#[must_use]
pub fn flags_joined(owner: &ModManifest, other: &ModManifest) -> bool {
    let names = |m: &ModManifest, id: &str| {
        m.dependencies.iter().any(|d| d.kind != crate::manifest::DepKind::Incompatible && d.id == id)
    };
    names(owner, &other.id) || names(other, &owner.id)
}

/// A mod's settings of a scope not read or written: the scope's file is refused (a newer version's), kept as it is.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Refused;

/// A scope's quota.
#[must_use]
pub fn quota(s: Scope) -> usize {
    match s {
        Scope::Global => GLOBAL_QUOTA,
        Scope::Profile => PROFILE_QUOTA,
        Scope::Save => SAVE_QUOTA,
    }
}

/// A scope's file's largest size: its quota, each key escaped at worst and each line's punctuation, and the header.
#[must_use]
pub fn file_max(s: Scope) -> usize {
    quota(s) + KEYS * (6 * KEY_BYTES + 8) + 4096
}

/// What the game did to a save slot.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Note {
    /// Take each mod's `storage.save` snapshot when the next frame handles this request.
    Request,
    /// The latest request was withdrawn before any write: its snapshot must not go to another save.
    Withdrawn,
    /// The game opened a slot's `progress.sav` to read it: it loads that slot.
    Read(i32),
    /// Progress opened through an alias, so the host cannot identify its slot.
    UnknownLoad,
    /// The game's save of a slot is done: the data taken at the request is committed to it.
    Written(i32),
    /// The game created a slot folder, for a save in progress or for a new game.
    Created(i32),
    /// The game deleted a slot: its mod data goes too.
    Deleted(i32),
    /// A different account committed a slot deletion while this account was active.
    AccountDeleted(u128, i32),
    /// In a staged save, the slot's file closed whole, its Commit to come: the data kept for it.
    Staged(i32),
    /// That staged save is no save any more: what was kept for the slot is dropped.
    Unstaged(i32),
    /// A host write with an identity shared by every phase.
    Write(SaveWriteEvent),
    /// The active writable account changed. A missing UID means this mount cannot own a store.
    Mount(Option<u128>),
}

impl Note {
    fn is_load(self) -> bool {
        matches!(self, Self::Read(_) | Self::UnknownLoad)
    }
}

/// What the host observed about an identified write to a physical save slot.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SaveWriteKind {
    /// A writable `progress.sav` handle opened successfully.
    Started,
    /// Progress received data and closed successfully.
    Staged,
    /// The host confirmed publication of both files for this write.
    Published,
    /// The host abandoned the write or lost proof that both files belong to it.
    Discarded,
}

/// A host observation for one write. `Started` alone does not identify which data the game captured.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SaveWriteEvent {
    /// The write's phase at the time of the observation.
    pub kind: SaveWriteKind,
    /// The process-local identity assigned by the host when progress opens for writing.
    pub write: u64,
    /// The physical slot whose files are written.
    pub slot: i32,
    /// The event's place among requests and item observations.
    pub observed_at: u64,
    /// Generation of the writable mount. Reusing a folder name after remounting starts a new generation.
    pub mount: u64,
    /// Host monotonic time of this phase. All publications in one commit share a timestamp.
    pub at_ns: i64,
}

/// A reader's position in one [`StorageNotes`] write history.
/// The power menu (#4036) and reward tracking (#4067) can follow the same writes independently.
#[derive(Debug, Default)]
pub struct SaveWriteCursor {
    seen: u64,
}

/// The retained write observations since a reader's last call, in the order the host reported them.
#[derive(Debug, Default)]
pub struct SaveWriteBatch {
    /// Observations lost before this batch. On a gap, clear associations based on earlier observations.
    pub missed: u64,
    /// Observations still available. Match each phase by its write identity and physical slot.
    pub events: Vec<SaveWriteEvent>,
}

/// What became of a save slot's playthrough, for the items' grant queue (`services::items`), in the notes' order.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum GrantChange {
    /// The change history and all open grant cuts were invalidated together.
    Overflow,
    /// Restore known keys from the matching write after applying its slot changes.
    PublishedKeys(usize, i32),
    /// Do not reassign or replay these deliveries until the file is published or discarded.
    Staged {
        /// On first open, index of the write and slot being copied. Rebuilding
        /// the delivery mask for another account must not retake the snapshot.
        capture: Option<(usize, Option<i32>)>,
        /// Destination file.
        slot: i32,
        /// Start of the playthrough.
        start: u64,
        /// Last included observation.
        through: u64,
    },
    /// The staged file was abandoned.
    Released(i32),
    /// A load or a return to title ended the previous playthrough.
    Loaded,
    /// A successful write, after any change of slot. Only grants delivered
    /// before the snapshot belong to the file that was committed.
    Committed {
        /// Destination slot.
        slot: i32,
        /// Order of the request, or of the file open for a manual save.
        through: u64,
    },
    /// A previous playthrough's snapshot published after a load or return to title.
    Late {
        /// The slot that was active at the snapshot.
        from: Option<i32>,
        /// The slot written.
        slot: i32,
        /// The start of the outgoing playthrough.
        start: u64,
        /// Last observation included.
        through: u64,
    },
    /// The slot was deleted.
    Gone(i32),
    /// A new playthrough is in the slot: a new game made there, or a new game not yet saved saved into it.
    New(i32),
    /// The playthrough of slot `from` (the one played) was saved into slot `to`, which held another or none.
    Copied {
        /// The slot it was loaded or last saved as.
        from: i32,
        /// The slot it was saved into.
        to: i32,
    },
}

/// What became of a save slot's playthrough, for the items' grant queue (`services::items`), in the notes' order.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SlotChange {
    /// The slot was deleted.
    Gone(i32),
    /// A new playthrough is in the slot: a new game made there, or a new game not yet saved saved into it.
    New(i32),
    /// The playthrough of slot `from` (the one played) was saved into slot `to`, which held another or none.
    Copied {
        /// The slot it was loaded or last saved as.
        from: i32,
        /// The slot it was saved into.
        to: i32,
    },
}

/// Where an item observation belongs relative to the working save.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub(crate) enum ItemSave {
    Previous,
    Current,
    PendingLoad(u64),
}

/// The most slot changes kept between two reads of them (more are dropped, oldest first).
const SLOT_CHANGES: usize = 64;

/// The slot a save path names, or `None`: `rel` is a path inside the save folder (`"slot_00/progress.sav"`; `/` or
/// `\`), `file` for the slot's `progress.sav` (any case), else the slot's folder itself.
#[must_use]
pub fn slot_of(rel: &str, file: bool) -> Option<i32> {
    let rel = rel.trim_start_matches(['/', '\\']);
    // The host already checked the platform's path rules. Windows accepts mixed case.
    let (prefix, rest) = rel.split_at_checked(5)?;
    if !prefix.eq_ignore_ascii_case("slot_") {
        return None;
    }
    let digits = rest.bytes().take(3).take_while(u8::is_ascii_digit).count();
    if digits == 0 {
        return None;
    }
    let n: i32 = rest[..digits].parse().ok()?;
    if n >= SLOTS {
        return None;
    }
    let after = &rest[digits..];
    if !file {
        return (after.is_empty() || after == "/" || after == "\\").then_some(n);
    }
    let name = after.strip_prefix(['/', '\\'])?;
    name.eq_ignore_ascii_case("progress.sav").then_some(n)
}

/// The game's save notes from any thread, with a separate history of identified writes.
#[derive(Clone, Default)]
pub struct StorageNotes {
    shared: Arc<NotesShared>,
}

/// A note as queued.
#[derive(Clone, Copy)]
struct Queued {
    note: Note,
    /// Its place among the item observations (`game_core::items::observation`).
    order: u64,
    /// The host's clock when it was queued.
    at_ns: i64,
    mount: u64,
}

/// Requests, loads and host writes share one ordering point. The replay history remains
/// available to independent observers after the storage frame or final flush drains its queue.
#[derive(Default)]
struct NotesShared {
    watching: AtomicBool,
    queue: Mutex<NoteQueue>,
}

#[derive(Default)]
struct NoteQueue {
    pending: VecDeque<Queued>,
    lost: usize,
    // Replay the last displaced mount and subsequent load before any surviving requests.
    displaced_mount: Option<Queued>,
    displaced_load: Option<Queued>,
    total: u64,
    events: VecDeque<SaveWriteEvent>,
}

impl NoteQueue {
    fn events_since(&self, cursor: &mut SaveWriteCursor) -> SaveWriteBatch {
        let oldest = self.total - self.events.len() as u64;
        let missed = oldest.saturating_sub(cursor.seen);
        let start = cursor.seen.saturating_sub(oldest);
        cursor.seen = self.total;
        SaveWriteBatch { missed, events: self.events.iter().skip(start as usize).copied().collect() }
    }

    fn push(&mut self, q: Queued) {
        if self.pending.len() == NOTES {
            if let Some(old) = self.pending.pop_front() {
                if matches!(old.note, Note::Mount(_)) {
                    self.displaced_mount = Some(old);
                    self.displaced_load = None;
                } else if old.note.is_load() {
                    self.displaced_load = Some(old);
                }
            }
            self.lost += 1;
        }
        self.pending.push_back(q);
    }
}

impl StorageNotes {
    /// Whether any mod's storage is open.
    #[must_use]
    pub fn watching(&self) -> bool {
        self.shared.watching.load(Ordering::Relaxed)
    }

    fn queue(&self) -> MutexGuard<'_, NoteQueue> {
        self.shared.queue.lock().unwrap_or_else(std::sync::PoisonError::into_inner)
    }

    /// A save note from the active game or a test host.
    pub fn note(&self, n: Note) {
        self.note_on(n, 0);
    }

    /// Keep even the first mount before mods start watching. Never call the host from this callback.
    pub fn mounted(&self, mount: u64, uid: Option<u128>) {
        let mut queue = self.queue();
        queue.push(Queued { note: Note::Mount(uid), order: game_core::items::observation(), at_ns: 0, mount });
    }

    /// A load, request or directory change from a particular writable mount.
    pub fn note_on(&self, n: Note, mount: u64) {
        if !self.watching() {
            return;
        }
        if let Note::Read(s)
        | Note::Written(s)
        | Note::Created(s)
        | Note::Deleted(s)
        | Note::AccountDeleted(_, s)
        | Note::Staged(s)
        | Note::Unstaged(s) = n
            && !(0..SLOTS).contains(&s)
        {
            return;
        }
        let mut queue = self.queue();
        queue.push(Queued { note: n, order: game_core::items::observation(), at_ns: host_sys::time::now_ns(), mount });
    }

    #[cfg(test)]
    fn note_save_write(&self, kind: SaveWriteKind, write: u64, slot: i32) {
        self.host_write(kind, write, slot, host_sys::files::save_mount(), host_sys::time::now_ns());
    }

    /// Record one host phase for storage and readers, including when no mod has opened a store yet.
    pub fn host_write(&self, kind: SaveWriteKind, write: u64, slot: i32, mount: u64, at_ns: i64) {
        self.record_write(kind, write, slot, mount, at_ns, mount);
    }

    /// The host verifies that the opening name belongs to the active account before routing a start to storage.
    pub fn write_started(&self, write: u64, slot: i32, mount: u64, at_ns: i64, active_mount: u64) {
        self.record_write(SaveWriteKind::Started, write, slot, mount, at_ns, active_mount);
    }

    fn record_write(&self, kind: SaveWriteKind, write: u64, slot: i32, mount: u64, at_ns: i64, route: u64) {
        if write == 0 || mount == 0 || !(0..SLOTS).contains(&slot) {
            return;
        }
        let mut queue = self.queue();
        let order = game_core::items::observation();
        let event = SaveWriteEvent { kind, write, slot, mount, observed_at: order, at_ns };
        if queue.events.len() == NOTES {
            queue.events.pop_front();
        }
        queue.events.push_back(event);
        queue.total += 1;
        if self.watching() && route != 0 {
            queue.push(Queued { note: Note::Write(event), order, at_ns, mount: route });
        }
    }

    /// A menu waiting to exit or a reward tracker retiring grants can read without draining mod storage.
    /// Read write phases directly from the host's history, including during shutdown without another storage frame.
    #[must_use]
    pub fn save_write_events(&self, cursor: &mut SaveWriteCursor) -> SaveWriteBatch {
        let batch = self.queue().events_since(cursor);
        if batch.missed > 0 {
            host_sys::log::warn(&format!("save writes: {} observations were lost before this read", batch.missed));
        }
        batch
    }

    fn take(&self, cursor: &mut SaveWriteCursor) -> (Vec<Queued>, usize, SaveWriteBatch) {
        let mut queue = self.queue();
        // Take both histories under one lock. A callback between two reads could
        // otherwise advance the grant cursor beyond the notes in this frame.
        let events = queue.events_since(cursor);
        let lost = std::mem::take(&mut queue.lost);
        let first = queue.displaced_mount.take().into_iter().chain(queue.displaced_load.take());
        (first.chain(queue.pending.drain(..)).collect(), lost, events)
    }
}

/// One scope's data: its entries by key (bytes order), what they add up to, its data version, the version that wrote
/// it. Cloned for a snapshot: the values are shared.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
struct Data {
    map: BTreeMap<String, Arc<str>>,
    bytes: usize,
    data_version: i64,
    ver: Version,
}

impl Data {
    fn put(&mut self, k: &str, v: Arc<str>) {
        let add = k.len() + v.len();
        if let Some(old) = self.map.insert(k.to_owned(), v) {
            self.bytes -= k.len() + old.len();
        }
        self.bytes += add;
    }

    fn remove(&mut self, k: &str) -> bool {
        match self.map.remove(k) {
            Some(old) => {
                self.bytes -= k.len() + old.len();
                true
            }
            None => false,
        }
    }

    fn touched(&self) -> bool {
        !self.map.is_empty() || self.data_version != 0
    }
}

/// The save flags' object read (by id), with the stored text it was read from (`None`: the data has none).
type FlagsRead = (Option<Arc<str>>, Arc<BTreeMap<String, f64>>);

#[derive(Debug, Clone, Default)]
struct ScopeData {
    d: Data,
    /// (save) The save flags' object as last read, with the stored text it was read from: read again only when the
    /// data's own text is another (a set, a load, another slot's), so a `get` does not read every flag again.
    flags_read: Option<FlagsRead>,
    /// `NewerDataError`: its file is a newer version's (or format's), kept as it is and never written: (why, version).
    refused: Option<(String, String)>,
    dirty: bool,
    changed_at: i64,
    touched: bool,
}

#[derive(Debug, Default)]
struct Staged {
    refused_from: Option<i32>,
    touched: bool,
    data: Data,
}

struct Snapshot {
    grant_cut: u64,
    journal: Option<u32>,
    stores: Vec<Staged>,
}

/// The destination and source of an open write survive a load or a change of account.
struct Attempt {
    key_index: usize,
    grant_start: u64,
    grant_cut: Option<u64>,
    mount: u64,
    destination: PathBuf,
    from: Option<i32>,
    write: u64,
    slot: i32,
    playthrough: u32,
    snapshot: Option<Snapshot>,
    staged: bool,
    /// When the progress file closed (host time), and whether its missing publication was reported.
    staged_at: i64,
    stall_reported: bool,
}

#[derive(Debug)]
struct Store {
    id: String,
    file: String,
    ver: Version,
    attached: bool,
    sc: [ScopeData; 3],
    base: Option<(i32, Data)>,
    base_refused: Option<(i32, (String, String))>,
    /// The working copy can stay refused even after a late publication invalidates the disk cache.
    refused_from: Option<i32>,
}

fn idx(s: Scope) -> usize {
    match s {
        Scope::Global => 0,
        Scope::Profile => 1,
        Scope::Save => 2,
    }
}

/// Whether a file name is one of Windows' device names before its first `.`: such a name opens the device.
pub(crate) fn device_name(name: &str) -> bool {
    let stem = name.split('.').next().unwrap_or("").to_ascii_lowercase();
    ["con", "prn", "aux", "nul"].contains(&stem.as_str())
        || (stem.len() == 4
            && (stem.starts_with("com") || stem.starts_with("lpt"))
            && (b'1'..=b'9').contains(&stem.as_bytes()[3]))
}

/// `"owner/name"` as its files' name: `"owner~name.json"` (a device's name gets `_` first, which no id begins with).
#[must_use]
pub fn file_name(id: &str) -> String {
    let f: String = format!("{id}.json").chars().map(|c| if matches!(c, '/' | '\\' | ':') { '~' } else { c }).collect();
    if device_name(&f) { format!("_{f}") } else { f }
}

/// Where the stores are, and what names the profile and the save folder.
pub struct StorageConfig {
    /// The files.
    pub disk: Arc<dyn Disk>,
    /// `<user>/modstore`.
    pub root: PathBuf,
    /// Where the per-save stores go (`save/<uid>/slot_NN/`) when not under `root`: `<profile>/saves/modstore`, a
    /// launcher profile's, so two profiles' slot 0 never share a mod's save data. `None`: under `root`, as before.
    pub save_root: Option<PathBuf>,
    /// The save profile the run plays in when it is a mod's own (`api::profiles`, its folder's name): its slots' data
    /// is `slot_NN/.profiles/<it>/` of the one per-save store, never a store of the profile's tree. `None`: the
    /// player's own saves.
    pub save_profile: Option<String>,
    /// The profile's `profile.json`'s path (`LONGSHOT_PROFILE`'s), when the run has a profile.
    pub mods_list: Option<String>,
    /// The save folder's last part (the user id), `None` before the game mounted its saves ("default").
    pub save_user: Box<dyn Fn() -> Option<String> + Send + Sync>,
}

impl StorageConfig {
    /// The profile's folder name and what it stands for: `("default", "default")`, or `"list-"` and 16 hex digits of
    /// the FNV-1a hash of the list's path (`/` for `\`).
    #[must_use]
    pub fn profile(&self) -> (String, String) {
        match self.mods_list.as_deref().filter(|l| !l.is_empty()) {
            None => ("default".into(), "default".into()),
            Some(l) => {
                let label = l.replace('\\', "/");
                (format!("list-{:016x}", content::fnv::hash(label.as_bytes())), label)
            }
        }
    }

    fn scope_path(&self, file: &str, sc: Scope, slot: i32) -> PathBuf {
        match sc {
            Scope::Global => self.root.join("global").join(file),
            Scope::Profile => self.root.join("profile").join(self.profile().0).join(file),
            Scope::Save => self.slot_dir(slot).join(file),
        }
    }

    fn slot_dir(&self, slot: i32) -> PathBuf {
        let user = (self.save_user)().unwrap_or_else(|| "default".into());
        self.user_slot(&user, slot)
    }

    fn user_slot(&self, user: &str, slot: i32) -> PathBuf {
        let slot =
            self.save_root.as_ref().unwrap_or(&self.root).join("save").join(user).join(format!("slot_{slot:02}"));
        match &self.save_profile {
            Some(p) => slot.join(crate::profiles::DIR).join(p),
            None => slot,
        }
    }
}

// ---- the files' text ----

/// A JSON string as the stores write one: `"` and `\` escaped, `\n`, `\t` and `\r` by their letter, other control
/// characters as `\u00XX`.
fn store_string(out: &mut String, s: &str) {
    out.push('"');
    for c in s.chars() {
        match c {
            '"' | '\\' => {
                out.push('\\');
                out.push(c);
            }
            '\n' => out.push_str("\\n"),
            '\t' => out.push_str("\\t"),
            '\r' => out.push_str("\\r"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out.push('"');
}

fn file_text(id: &str, ver: Version, sc: Scope, slot: i32, profile: &str, d: &Data) -> String {
    let mut t = String::with_capacity(d.bytes + 256);
    t.push_str(&format!("{{\"format\":{FORMAT},\"mod\":"));
    store_string(&mut t, id);
    t.push_str(",\"modVersion\":");
    store_string(&mut t, &ver.to_string());
    t.push_str(&format!(",\"scope\":\"{}\"", sc.name()));
    if sc == Scope::Save {
        t.push_str(&format!(",\"slot\":{slot}"));
    }
    if sc == Scope::Profile {
        t.push_str(",\"profile\":");
        store_string(&mut t, profile);
    }
    t.push_str(&format!(",\"dataVersion\":{},\"data\":{{", d.data_version));
    for (i, (k, v)) in d.map.iter().enumerate() {
        t.push_str(if i > 0 { ",\n" } else { "\n" });
        store_string(&mut t, k);
        t.push(':');
        t.push_str(v);
    }
    t.push_str(if d.map.is_empty() { "}}\n" } else { "\n}}\n" });
    t
}

fn depth(n: &Node) -> usize {
    match &n.kind {
        Kind::Array(a) => 1 + a.iter().map(depth).max().unwrap_or(0),
        Kind::Object(o) => 1 + o.iter().map(|(_, v)| depth(v)).max().unwrap_or(0),
        _ => 0,
    }
}

fn whole(n: &Node, lo: i64, hi: i64) -> Option<i64> {
    n.as_f64().filter(|v| v.fract() == 0.0 && *v >= lo as f64 && *v <= hi as f64).map(|v| v as i64)
}

/// `"%u.%u.%u"` as the C's `sscanf` read it: three numbers, what follows them aside.
fn loose_version(s: &str) -> Option<Version> {
    let mut parts = s.splitn(3, '.');
    let mut num = |last: bool| -> Option<u32> {
        let p = parts.next()?;
        let d: String = p.chars().take_while(char::is_ascii_digit).collect();
        if d.is_empty() || (!last && d.len() != p.len()) {
            return None;
        }
        d.parse().ok()
    };
    Some(Version::new(num(false)?, num(false)?, num(true)?))
}

/// A file's `"format"`, read before anything else of it (`None`: none found, or not a JSON object): a newer format's
/// file may have a shape this reader does not know, and is refused as newer.
fn format_of(root: &Node) -> Option<i64> {
    whole(root.get("format")?, 0, i64::MAX / 2)
}

struct Parsed {
    d: Data,
    format: i64,
    has_ver: bool,
}

fn parse_file(text: &str, root: &Node) -> Result<Parsed, String> {
    let Kind::Object(members) = &root.kind else { return Err("it is not a JSON object".into()) };
    let mut p = Parsed { d: Data::default(), format: 0, has_ver: false };
    let (mut has_format, mut has_data) = (false, false);
    for (name, v) in members {
        match name.as_str() {
            "format" => {
                p.format = whole(v, 0, 1_000_000).ok_or("its \"format\" is not a number")?;
                has_format = true;
            }
            "modVersion" => {
                p.d.ver = v.as_str().and_then(loose_version).ok_or("its \"modVersion\" is not a version")?;
                p.has_ver = true;
            }
            "dataVersion" => {
                p.d.data_version = whole(v, 0, DATA_VERSION_MAX).ok_or("its \"dataVersion\" is not a number")?
            }
            "data" => {
                let Kind::Object(entries) = &v.kind else { return Err("its \"data\" is not an object".into()) };
                has_data = true;
                for (key, val) in entries {
                    // (the empty key is the save flags': no mod's key can be it)
                    if key.len() > KEY_BYTES {
                        return Err(format!("a key of its \"data\" is longer than {KEY_BYTES} bytes"));
                    }
                    let raw = val.raw(text);
                    if depth(val) > VALUE_DEPTH || raw.len() > VALUE_BYTES {
                        let k: String = key.chars().take(40).collect();
                        return Err(format!("the value of \"{k}\" is deeper or bigger than a value may be"));
                    }
                    if p.d.map.len() >= KEYS && !p.d.map.contains_key(key) {
                        return Err(format!("it has more than {KEYS} keys"));
                    }
                    // (a key twice: the later one counts, as JSON.parse has it)
                    p.d.put(key, Arc::from(raw));
                }
            }
            _ => {} // ("mod", "scope", "slot", "profile" are for people; unknown ones are a newer format's)
        }
    }
    if !has_format || !has_data {
        return Err(format!("it has no \"{}\"", if has_format { "data" } else { "format" }));
    }
    Ok(p)
}

// ---- the writer ----

#[derive(Clone)]
enum Job {
    Write { path: PathBuf, id: String, ver: Version, sc: Scope, slot: i32, profile: String, d: Data },
    DeleteDir(PathBuf),
    DeleteFile(PathBuf),
}

#[derive(Default)]
struct Queue {
    jobs: VecDeque<Job>,
    busy: bool,
    current: Option<Job>,
    started: bool,
}

struct WriterShared {
    q: Mutex<Queue>,
    work: Condvar,
    done: Condvar,
    disk: Arc<dyn Disk>,
    #[cfg(test)]
    synchronous: bool,
    /// The global and profile scopes whose write failed, (mod, scope): made dirty again at the next hand-over, so
    /// a failed write is tried again (a second later), not lost until the mod's next change.
    failed: Mutex<Vec<(String, Scope)>>,
    /// Per-save writes and removals that failed.
    save_failures: AtomicU32,
}

/// A job done: `false` when a write failed.
fn run_job(disk: &dyn Disk, j: &Job) -> bool {
    match j {
        Job::DeleteDir(dir) => {
            // (only the mods' files are here; a folder or a link is not ours and is left, never followed)
            for e in disk.list(dir).unwrap_or_default() {
                if let (Some(n), crate::disk::EntryKind::File) = (e.name, e.kind) {
                    disk.remove_file(&dir.join(n));
                }
            }
            disk.remove_dir(dir);
        }
        Job::DeleteFile(path) => {
            if !disk.remove_file(path) {
                host_sys::log::warn(&format!("mod storage: {} could not be removed", path.display()));
                return false;
            }
        }
        Job::Write { path, id, ver, sc, slot, profile, d } => {
            let text = file_text(id, *ver, *sc, *slot, profile, d);
            if let Some(parent) = path.parent() {
                disk.make_dirs(parent);
            }
            if !disk.write_atomic(path, text.as_bytes()) {
                host_sys::log::warn(&format!(
                    "mod storage: {id}: {} could not be written: the last copy on the disk stays",
                    path.display()
                ));
                return false;
            }
        }
    }
    true
}

impl WriterShared {
    /// A job run; a global or profile write that failed noted for the next hand-over.
    fn ran(&self, j: &Job) {
        if run_job(self.disk.as_ref(), j) {
            return;
        }
        let Job::Write { id, sc: sc @ (Scope::Global | Scope::Profile), .. } = j else {
            self.save_failures.fetch_add(1, Ordering::Relaxed);
            return;
        };
        let mut f = self.failed.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        if !f.iter().any(|(i, s)| i == id && s == sc) {
            f.push((id.clone(), *sc));
        }
    }

    fn lock(&self) -> MutexGuard<'_, Queue> {
        self.q.lock().unwrap_or_else(std::sync::PoisonError::into_inner)
    }

    fn worker(self: Arc<Self>) {
        loop {
            let job = {
                let mut q = self.lock();
                while q.jobs.is_empty() {
                    q = self.work.wait(q).unwrap_or_else(std::sync::PoisonError::into_inner);
                }
                q.busy = true;
                let job = q.jobs.pop_front().expect("a job");
                q.current = Some(job.clone());
                job
            };
            self.ran(&job);
            let mut q = self.lock();
            q.busy = false;
            q.current = None;
            self.done.notify_all();
        }
    }

    /// A job to the writer: a write over a queued write of the same file (with no delete of it or its folder after
    /// it) replaces it.
    fn enqueue(self: &Arc<Self>, j: Job) {
        #[cfg(test)]
        if self.synchronous {
            self.ran(&j);
            return;
        }
        let mut q = self.lock();
        if !q.started {
            let me = Arc::clone(self);
            q.started = std::thread::Builder::new()
                .name("lsmod-store".into())
                .stack_size(256 << 10)
                .spawn(move || me.worker())
                .is_ok();
        }
        if !q.started {
            drop(q);
            host_sys::log::warn("mod storage: the writer thread could not start: writing on this thread");
            self.ran(&j);
            return;
        }
        if let Job::Write { path, .. } = &j {
            let mut same = None;
            for (k, x) in q.jobs.iter().enumerate() {
                match x {
                    Job::Write { path: p, .. } if p == path => same = Some(k),
                    Job::DeleteDir(d) if path.starts_with(d) => same = None,
                    Job::DeleteFile(p) if p == path => same = None,
                    _ => {}
                }
            }
            if let Some(k) = same {
                q.jobs[k] = j;
                return;
            }
        }
        q.jobs.push_back(j);
        self.work.notify_one();
    }

    fn idle(&self) -> bool {
        let q = self.lock();
        !q.busy && q.jobs.is_empty()
    }

    /// What the writer will leave in `path`, when a job for it waits: `Some(Some(data))` a write, `Some(None)` a
    /// delete, `None` nothing waits (the disk has it).
    fn peek(&self, path: &Path) -> Option<Option<Data>> {
        let q = self.lock();
        let mut found = None;
        for x in q.current.iter().chain(q.jobs.iter()) {
            match x {
                Job::Write { path: p, d, .. } if p == path => found = Some(Some(d.clone())),
                Job::DeleteDir(dir) if path.starts_with(dir) => found = Some(None),
                Job::DeleteFile(p) if p == path => found = Some(None),
                _ => {}
            }
        }
        found
    }

    /// Up to `timeout_ns` waiting for the queue to be written: `true` when it is.
    fn wait(&self, timeout_ns: i64) -> bool {
        let until = std::time::Instant::now() + std::time::Duration::from_nanos(timeout_ns.max(0) as u64);
        let mut q = self.lock();
        while (q.busy || !q.jobs.is_empty()) && q.started {
            let now = std::time::Instant::now();
            if now >= until {
                return false;
            }
            q = self.done.wait_timeout(q, until - now).unwrap_or_else(std::sync::PoisonError::into_inner).0;
        }
        true
    }
}

// ---- the stores ----

struct Inner {
    cfg: StorageConfig,
    stores: Vec<Store>,
    cur_slot: Option<i32>,
    /// The working data is a slot's read (a load) since the playthrough began; a slot the game only saved to, as a
    /// new game's first save on the title screen, is not.
    slot_read: bool,
    unknown_load: bool,
    waiting: Option<(i64, Snapshot)>,
    request_expiry_reported: bool,
    unpublished_warning: Option<(i64, u64)>,
    writes: Vec<Attempt>,
    last_started: u64,
    /// The highest write whose commit was handled.
    published: u64,
    /// Pin the account for all file paths derived from this batch, even if the mount changes mid-frame.
    account: Option<String>,
    mount: u64,
    title_was: bool,
    title_seen: bool,
    loaded_pending: bool,
    loaded_slot: Option<i32>,
    /// The save flags set to another value since the services last told them (`take_flag_changes`).
    flag_changes: VecDeque<FlagChange>,
    save_serial: u32,
    playthrough_start: u64,
    slot_changes: VecDeque<SlotChange>,
    grant_changes: VecDeque<GrantChange>,
    grant_cursor: SaveWriteCursor,
    grants: crate::services::items::GrantCheckpoint,
}

/// The storage service.
pub struct Storage {
    inner: Arc<Mutex<Inner>>,
    writer: Arc<WriterShared>,
    notes: StorageNotes,
}

/// A handle that writes everything kept so far and waits for the disk, from any thread (the game's close).
#[derive(Clone)]
pub struct FlushHandle {
    inner: Arc<Mutex<Inner>>,
    writer: Arc<WriterShared>,
    notes: StorageNotes,
}

impl FlushHandle {
    /// Every change kept so far handed to the writer (the notes not yet acted on, first), then up to `timeout_ns`
    /// waiting for it to be on the disk.
    pub fn flush(&self, timeout_ns: i64, journal: Option<&mut Journal>) {
        if !self.notes.watching() {
            return;
        }
        {
            let mut inner = self.inner.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
            inner.act_on_notes(&self.notes, &self.writer, journal, false);
            inner.grants.flush(inner.cfg.disk.as_ref(), &inner.grant_changes);
            inner.hand_over(&self.writer, true, 0);
        }
        if !self.writer.wait(timeout_ns) {
            host_sys::log::warn(
                "mod storage: the writer had not finished when the game closed: the files it had not written keep their last copy",
            );
        }
    }
}

fn newer_data(sc: Scope, why: &str, ver: &str) -> ApiError {
    ApiError::new(ErrorClass::NewerData, why).with_field(0, sc.name()).with_field(1, ver)
}

fn check_key(key: &str) -> ApiResult<()> {
    if (1..=KEY_BYTES).contains(&key.len()) {
        Ok(())
    } else {
        Err(ApiError::argument(format!("a key is 1 to {KEY_BYTES} bytes of text (this one is {})", key.len())))
    }
}

impl Inner {
    fn find(&self, id: &str) -> Option<usize> {
        self.stores.iter().position(|s| s.id == id)
    }

    /// A store for the mod, its global and profile data read (judged against `ver` when `attached`).
    fn make(&mut self, writer: &WriterShared, id: &str, ver: Version, attached: bool) -> usize {
        let mut s = Store {
            id: id.to_owned(),
            file: file_name(id),
            ver,
            attached,
            sc: Default::default(),
            base: None,
            base_refused: None,
            refused_from: None,
        };
        for sc in [Scope::Global, Scope::Profile] {
            let path = self.cfg.scope_path(&s.file, sc, 0);
            let (d, refused) = self.load_file(&s, sc, &path);
            s.sc[idx(sc)].d = d;
            s.sc[idx(sc)].refused = refused;
        }
        self.stores.push(s);
        let k = self.stores.len() - 1;
        if let Some(slot) = self.cur_slot {
            self.work_from_slot(writer, k, slot);
        }
        k
    }

    /// A scope's file read (empty when there is none). A newer version's or format's is refused (kept, never
    /// written); one that is not ours is put aside as `<file>.bad`. Logged.
    fn load_file(&self, s: &Store, sc: Scope, path: &Path) -> (Data, Option<(String, String)>) {
        let disk = &self.cfg.disk;
        let text = match disk.read(path, file_max(sc)) {
            Ok(t) => t,
            Err(crate::disk::DiskError::Missing) => return (Data::default(), None),
            Err(e) => {
                host_sys::log::warn(&format!(
                    "mod storage: {}: storage.{} cannot be read ({e}): it is kept, and not used or written this session",
                    s.id,
                    sc.name()
                ));
                return (
                    Data::default(),
                    Some((format!("its data cannot be read ({e}): it is kept as it is"), "unknown".into())),
                );
            }
        };
        let text = String::from_utf8_lossy(&text).into_owned();
        let rules = strict_json::Rules { depth: VALUE_DEPTH + 2, ..strict_json::Rules::VALUE };
        let root = strict_json::parse(&text, rules);
        let newer = |f: i64| {
            format!(
                "its data was written by a newer Longshot (storage format {f}): it is kept as it is and not read (update Longshot)"
            )
        };
        if let Ok(r) = &root
            && let Some(f) = format_of(r).filter(|&f| f > FORMAT)
        {
            let why = newer(f);
            host_sys::log::warn(&format!("mod storage: {}: storage.{}: {why}", s.id, sc.name()));
            return (Data::default(), Some((why, "unknown".into())));
        }
        let parsed = root.map_err(|e| e.what).and_then(|r| parse_file(&text, &r));
        let p = match parsed {
            Ok(p) => p,
            Err(why) => {
                let bad = PathBuf::from(format!("{}.bad", path.display()));
                let moved = disk.rename(path, &bad);
                host_sys::log::warn(&format!(
                    "mod storage: {}: {} is not a storage file ({why}): {}, and storage.{} starts empty",
                    s.id,
                    path.display(),
                    if moved { "kept aside as .bad" } else { "left where it is (it could not be moved aside)" },
                    sc.name()
                ));
                return if moved {
                    (Data::default(), None)
                } else {
                    (
                        Data::default(),
                        Some((format!("its file is not one Longshot can read ({why})"), "unknown".into())),
                    )
                };
            }
        };
        let have = p.d.ver.to_string();
        let ver = if p.has_ver { have.clone() } else { "unknown".into() };
        let why = if p.format > FORMAT {
            newer(p.format)
        } else if s.attached && p.has_ver && p.d.ver > s.ver {
            format!(
                "its data was written by version {have} of this mod, newer than the {} running: it is kept as it is and not read (update the mod)",
                s.ver
            )
        } else {
            return (p.d, None);
        };
        host_sys::log::warn(&format!("mod storage: {}: storage.{}: {why}", s.id, sc.name()));
        (Data::default(), Some((why, ver)))
    }

    fn slot_dir(&self, slot: i32) -> PathBuf {
        match &self.account {
            Some(user) => self.cfg.user_slot(user, slot),
            None => self.cfg.slot_dir(slot),
        }
    }

    /// The slot's committed data into the store's base (from memory, the writer's queue or the disk).
    fn load_base(&mut self, writer: &WriterShared, k: usize, slot: i32) {
        if self.stores[k].base.as_ref().is_some_and(|b| b.0 == slot)
            || self.stores[k].base_refused.as_ref().is_some_and(|b| b.0 == slot)
        {
            return;
        }
        self.stores[k].base = None;
        self.stores[k].base_refused = None;
        let path = self.slot_dir(slot).join(&self.stores[k].file);
        match writer.peek(&path) {
            Some(Some(d)) => self.stores[k].base = Some((slot, d)),
            Some(None) => self.stores[k].base = Some((slot, Data::default())),
            None => {
                let (d, refused) = self.load_file(&self.stores[k], Scope::Save, &path);
                match refused {
                    Some(r) => self.stores[k].base_refused = Some((slot, r)),
                    None => self.stores[k].base = Some((slot, d)),
                }
            }
        }
    }

    /// `storage.save` becomes `slot`'s committed data (the game loaded it).
    fn work_from_slot(&mut self, writer: &WriterShared, k: usize, slot: i32) {
        self.load_base(writer, k, slot);
        let s = &mut self.stores[k];
        let w = &mut s.sc[2];
        w.refused = s.base_refused.as_ref().filter(|b| b.0 == slot).map(|b| b.1.clone());
        s.refused_from = w.refused.as_ref().map(|_| slot);
        w.d = if w.refused.is_some() {
            Data::default()
        } else {
            s.base.as_ref().map(|b| b.1.clone()).unwrap_or_default()
        };
        w.touched = w.d.touched();
    }

    fn work_empty(&mut self, k: usize) {
        let s = &mut self.stores[k];
        s.sc[2] = ScopeData::default();
        s.refused_from = None;
    }

    fn write_scope(&self, writer: &Arc<WriterShared>, k: usize, sc: Scope, slot: i32, mut d: Data, path: PathBuf) {
        let s = &self.stores[k];
        d.ver = s.ver;
        let (_, profile) = self.cfg.profile();
        writer.enqueue(Job::Write { path, id: s.id.clone(), ver: s.ver, sc, slot, profile, d });
    }

    fn commit(&mut self, writer: &Arc<WriterShared>, k: usize, attempt: &Attempt, staged: Staged, same_account: bool) {
        let slot = attempt.slot;
        let s = &mut self.stores[k];
        let path = attempt.destination.join(&s.file);
        if let Some(from) = staged.refused_from {
            if from == slot {
                return;
            }
            host_sys::log::warn(&format!(
                "mod storage: {}: storage.save is a newer version's, read from slot {from}: it stays there, and slot {slot} keeps none of this mod's data",
                s.id
            ));
        }
        if same_account {
            s.base.take_if(|b| b.0 == slot);
            s.base_refused.take_if(|b| b.0 == slot);
        }
        if staged.refused_from.is_some() || !staged.touched {
            // An empty copy must not leave the destination's previous mod data in place.
            writer.enqueue(Job::DeleteFile(path));
            return;
        }
        if attempt.playthrough == self.save_serial {
            s.base = Some((slot, staged.data.clone()));
            s.base_refused = None;
        }
        self.write_scope(writer, k, Scope::Save, slot, staged.data, path);
    }

    /// Hold the data and journal together, including when the final flush has no journal.
    fn snapshot(&self, journal: Option<&mut Journal>) -> Snapshot {
        let journal = journal.map(|j| {
            let held = self
                .writes
                .iter()
                .filter(|w| w.playthrough == self.save_serial)
                .filter_map(|w| w.snapshot.as_ref()?.journal)
                .collect::<Vec<_>>();
            j.save_asked_keeping(&held)
        });
        let stores = self
            .stores
            .iter()
            .map(|s| Staged { refused_from: s.refused_from, touched: s.sc[2].touched, data: s.sc[2].d.clone() })
            .collect();
        Snapshot { grant_cut: 0, journal, stores }
    }

    // A failed file open can be retried thousands of times per second.
    fn warn_unpublished(&mut self, write: u64, slot: i32, reason: &str, at_ns: i64) {
        if let Some((last, skipped)) = &mut self.unpublished_warning
            && at_ns.saturating_sub(*last) < 5_000_000_000
        {
            *skipped = skipped.saturating_add(1);
            return;
        }
        let skipped = self.unpublished_warning.replace((at_ns, 0)).map_or(0, |(_, n)| n);
        let summary = if skipped > 0 { format!(" ({skipped} similar warnings suppressed)") } else { String::new() };
        host_sys::log::warn(&format!(
            "mod storage: write {write} to slot {slot} {reason} without publication{summary}"
        ));
    }

    /// The native game can ask without ever opening a file. Only an unclaimed request expires.
    fn begin(&mut self, write: u64, slot: i32, at_ns: i64, mount: u64, order: u64) {
        if self.unknown_load {
            return;
        }
        if write != 0 {
            if write <= self.last_started {
                return;
            }
            self.last_started = write;
        }
        let destination = self.slot_dir(slot);
        if let Some(i) = self.writes.iter().position(|w| w.destination == destination) {
            let old = self.writes.remove(i);
            self.warn_unpublished(old.write, old.slot, "replaced", at_ns);
            self.release_grants(slot);
        }
        if self.writes.len() == STAGED_MAX {
            let dropped = self.writes.remove(0);
            self.release_grants(dropped.slot);
            host_sys::log::warn("mod storage: too many simultaneous writes, dropping the oldest snapshot");
        }
        let snapshot = self
            .waiting
            // An older open can reach the queue after a newer request on another thread.
            .take_if(|(asked, _)| *asked <= at_ns)
            .and_then(|(asked, snapshot)| (at_ns.saturating_sub(asked) <= REQUEST_WAIT_NS).then_some(snapshot));
        let start = self.playthrough_start;
        let through = snapshot.as_ref().map_or(order, |s| s.grant_cut);
        // At most STAGED_MAX writes coexist. Every open overwrites its
        // scratch entry, so a discarded write can never supply keys.
        let key_index = (0..STAGED_MAX)
            .find(|i| self.writes.iter().all(|w| w.key_index != *i))
            .expect("oldest write already evicted");
        self.grant_changed(GrantChange::Staged { slot, start, through, capture: Some((key_index, self.cur_slot)) });
        self.writes.push(Attempt {
            key_index,
            grant_start: start,
            grant_cut: Some(through),
            mount,
            destination,
            from: self.cur_slot,
            write,
            slot,
            playthrough: self.save_serial,
            snapshot,
            staged: false,
            staged_at: 0,
            stall_reported: false,
        });
    }

    fn stage(&mut self, write: u64, slot: i32, at_ns: i64, journal: Option<&mut Journal>) {
        let Some(i) = self.writes.iter().position(|w| w.write == write && w.slot == slot && !w.staged) else {
            return;
        };
        if self.writes[i].snapshot.is_none() {
            // A System Save can start without a request. Its close takes the working data.
            if self.writes[i].playthrough != self.save_serial {
                return;
            }
            self.writes[i].snapshot = Some(self.snapshot(journal));
        }
        self.writes[i].staged = true;
        self.writes[i].staged_at = at_ns;
    }

    /// A save was committed without the mods' data of it.
    fn lost_save(&self, writer: &WriterShared) {
        if !self.stores.is_empty() {
            writer.save_failures.fetch_add(1, Ordering::Relaxed);
        }
    }

    fn publish(&mut self, writer: &Arc<WriterShared>, write: u64, slot: i32, journal: Option<&mut Journal>) {
        self.published = self.published.max(write);
        let Some(i) = self.writes.iter().position(|w| w.write == write && w.slot == slot) else {
            // (its open was lost: the mods' data of this save was not kept)
            self.lost_save(writer);
            return;
        };
        // Reserve the release, surviving holds and up to three publication changes
        // together. Overflow must invalidate this cut before we remove it.
        self.reserve_grant_changes(1 + STAGED_MAX + 3);
        let mut attempt = self.writes.remove(i);
        self.release_grants(slot);
        if !attempt.staged {
            host_sys::log::warn("mod storage: ignoring publication without the matching close");
            self.lost_save(writer);
            return;
        }
        let Some(snapshot) = attempt.snapshot.take() else { return };
        let same_account = attempt.mount == self.mount || attempt.destination == self.slot_dir(slot);
        for (k, data) in snapshot.stores.into_iter().enumerate() {
            self.commit(writer, k, &attempt, data, same_account);
        }
        // Slot changes have no account field. A late copy within the same account
        // still belongs to the original playthrough, even when a different slot is open.
        if same_account && let Some(through) = attempt.grant_cut {
            if attempt.playthrough != self.save_serial {
                self.grant_changed(GrantChange::Late { from: attempt.from, slot, start: attempt.grant_start, through });
            } else {
                match attempt.from {
                    None => self.grant_changed(GrantChange::New(slot)),
                    Some(from) if from != slot => self.grant_changed(GrantChange::Copied { from, to: slot }),
                    Some(_) => (),
                }
                self.grant_changed(GrantChange::Committed { slot, through });
            }
            self.grant_changed(GrantChange::PublishedKeys(attempt.key_index, slot));
        }
        if same_account {
            match attempt.from {
                None => self.slot_changed(SlotChange::New(slot)),
                Some(c) if c != slot => self.slot_changed(SlotChange::Copied { from: c, to: slot }),
                Some(_) => (),
            }
        }
        if attempt.playthrough != self.save_serial {
            return;
        }
        if let (Some(j), Some(n)) = (journal, snapshot.journal) {
            j.saved_at(slot, n);
        }
        self.cur_slot = Some(slot);
    }

    fn act(&mut self, writer: &Arc<WriterShared>, q: Queued, mut journal: Option<&mut Journal>) {
        let Queued { note, order: observed_at, at_ns, .. } = q;
        match note {
            Note::Request | Note::Created(_) if self.unknown_load => (),
            Note::UnknownLoad => {
                self.leave_playthrough(observed_at, journal);
                self.unknown_load = true;
            }
            Note::Request => {
                let mut snapshot = self.snapshot(journal);
                snapshot.grant_cut = observed_at;
                self.request_expiry_reported = false;
                self.waiting = Some((at_ns, snapshot));
            }
            Note::Withdrawn => self.waiting = None,
            // Only act_on_notes switches accounts. A stray mount cannot change the loaded slot.
            Note::Mount(_) => (),
            Note::Read(slot) => {
                self.unknown_load = false;
                self.freeze_outgoing(journal.as_deref_mut());
                self.waiting = None;
                if let Some(j) = journal {
                    j.loaded(slot);
                }
                for k in 0..self.stores.len() {
                    self.work_from_slot(writer, k, slot);
                }
                self.cur_slot = Some(slot);
                self.slot_read = true;
                self.loaded(Some(slot), observed_at);
            }
            Note::Write(event) => {
                let SaveWriteEvent { write, slot, kind, .. } = event;
                if kind != SaveWriteKind::Started
                    && !self.writes.iter().any(|w| (w.mount, w.write, w.slot) == (event.mount, write, slot))
                {
                    // An active mount can publish even when we missed its open.
                    // Advance the receipt without committing any other write's grants.
                    if kind == SaveWriteKind::Published && event.mount == self.mount {
                        self.published = self.published.max(write);
                        self.lost_save(writer);
                    }
                    return;
                }
                match kind {
                    SaveWriteKind::Started => self.begin(write, slot, at_ns, event.mount, observed_at),
                    SaveWriteKind::Staged => self.stage(write, slot, at_ns, journal),
                    SaveWriteKind::Discarded => {
                        self.warn_unpublished(write, slot, "discarded", at_ns);
                        self.writes.retain(|w| (w.write, w.slot) != (write, slot));
                        self.release_grants(slot);
                    }
                    SaveWriteKind::Published => self.publish(writer, write, slot, journal),
                }
            }
            // Hosts without write IDs, including the mod test game, can report just a completed save.
            Note::Written(slot) | Note::Staged(slot) => {
                if self.writes.iter().any(|w| w.slot == slot && w.write != 0) {
                    return;
                }
                if !self.writes.iter().any(|w| w.slot == slot) {
                    self.begin(0, slot, at_ns, self.mount, observed_at);
                    self.stage(0, slot, at_ns, journal.as_deref_mut());
                }
                if matches!(note, Note::Written(_)) {
                    self.publish(writer, 0, slot, journal);
                }
            }
            Note::Unstaged(slot) => {
                if self.writes.iter().any(|w| w.slot == slot && w.write == 0) {
                    self.writes.retain(|w| w.slot != slot || w.write != 0);
                    self.release_grants(slot);
                }
            }
            Note::Created(slot) => {
                // (a slot made anew while another one's playthrough is loaded: a new game there, whose data starts
                // empty. The game remaking the slot it plays, a new game's first save, or a save asked for that makes
                // its slot (the game's autosave: the playthrough saved there, told as a copy when it is written)
                // keeps the data)
                // (a new game passes the title screen, which ends the playthrough: with the title seen, a slot made
                // while one is open is the pause menu's Save, which asks no request)
                if self.waiting.is_some()
                    || self.writes.iter().any(|w| w.playthrough == self.save_serial)
                    || self.title_seen
                    || self.cur_slot.is_none_or(|c| c == slot)
                {
                    return;
                }
                if let Some(j) = journal {
                    j.playthrough_gone();
                }
                self.grant_changed(GrantChange::New(slot));
                self.slot_changed(SlotChange::New(slot));
                for k in 0..self.stores.len() {
                    self.work_empty(k);
                }
                self.cur_slot = None;
                self.slot_read = false;
                self.loaded(None, observed_at);
            }
            Note::AccountDeleted(uid, slot) => {
                let destination = self.cfg.user_slot(&format!("{uid:032x}"), slot);
                if let Some(index) = self.writes.iter().position(|w| w.destination == destination) {
                    self.writes.remove(index);
                    self.release_grants(slot);
                }
                writer.enqueue(Job::DeleteDir(destination));
            }
            Note::Deleted(slot) => {
                self.grant_changed(GrantChange::Gone(slot));
                self.slot_changed(SlotChange::Gone(slot));
                let destination = self.slot_dir(slot);
                self.writes.retain(|w| w.destination != destination);
                self.release_grants(slot);
                writer.enqueue(Job::DeleteDir(destination));
                for s in &mut self.stores {
                    s.base.take_if(|b| b.0 == slot);
                    s.base_refused.take_if(|b| b.0 == slot);
                }
                if self.cur_slot == Some(slot) {
                    self.cur_slot = None;
                    self.slot_read = false;
                }
            }
        }
    }

    // The grant mask has one bit per slot. Different accounts can have writes
    // to the same slot in flight, so restore the union of the surviving cuts.
    fn release_grants(&mut self, slot: i32) {
        self.reserve_grant_changes(1 + self.writes.len());
        self.grant_changed(GrantChange::Released(slot));
        for i in 0..self.writes.len() {
            let other = &self.writes[i];
            if other.slot == slot
                && let Some(through) = other.grant_cut
            {
                self.grant_changed(GrantChange::Staged { slot, start: other.grant_start, through, capture: None });
            }
        }
    }

    fn reserve_grant_changes(&mut self, count: usize) {
        if self.grant_changes.len() + count > SLOT_CHANGES * 4 {
            // Do not commit a suffix whose earlier loads and copies are missing.
            // Only a real load returns unsaved grants to the queue. Retain that
            // fact even if several overflows occur before the next items step.
            let loaded = self.grant_changes.contains(&GrantChange::Loaded);
            self.grant_changes.clear();
            self.grant_changes.push_back(GrantChange::Overflow);
            if loaded {
                self.grant_changes.push_back(GrantChange::Loaded);
            }
            for w in &mut self.writes {
                w.grant_cut = None;
            }
        }
    }

    fn grant_changed(&mut self, c: GrantChange) {
        self.reserve_grant_changes(1);
        self.grant_changes.push_back(c);
    }

    fn slot_changed(&mut self, c: SlotChange) {
        if self.slot_changes.len() == SLOT_CHANGES {
            self.slot_changes.pop_front();
        }
        self.slot_changes.push_back(c);
    }

    fn loaded(&mut self, slot: Option<i32>, observed_at: u64) {
        self.grant_changed(GrantChange::Loaded);
        self.save_serial = self.save_serial.wrapping_add(1);
        // Title is sampled before the queued file notes. A late read cannot make an earlier
        // item observation current again after the title has ended that playthrough.
        self.playthrough_start = self.playthrough_start.max(observed_at);
        self.loaded_pending = true;
        self.loaded_slot = slot;
        // (the data is another slot's, or none: a change not told yet was the data left's, and `loaded` says the rest)
        self.flag_changes.clear();
    }

    /// Requestless saves normally take their snapshot at close. If a load or title intervenes,
    /// this is the last point where their own working data is available.
    fn freeze_outgoing(&mut self, mut journal: Option<&mut Journal>) {
        for i in 0..self.writes.len() {
            let w = &self.writes[i];
            if w.playthrough == self.save_serial && w.snapshot.is_none() {
                self.writes[i].snapshot = Some(self.snapshot(journal.as_deref_mut()));
            }
        }
    }

    fn leave_playthrough(&mut self, order: u64, mut journal: Option<&mut Journal>) {
        self.freeze_outgoing(journal.as_deref_mut());
        if let Some(j) = journal {
            j.playthrough_gone();
        }
        for k in 0..self.stores.len() {
            self.work_empty(k);
        }
        self.cur_slot = None;
        self.slot_read = false;
        self.waiting = None;
        self.loaded(None, order);
    }

    fn switched(&mut self, mount: u64, order: u64, user: Option<String>, journal: Option<&mut Journal>) {
        if self.mount != 0 && user.is_some() && self.account == user {
            // A second name for the same save folder starts a generation, not a new playthrough.
            self.mount = mount;
            self.waiting = None;
            return;
        }
        if self.mount != 0 {
            self.leave_playthrough(order, journal);
            for s in &mut self.stores {
                s.base = None;
                s.base_refused = None;
            }
        }
        self.mount = mount;
        self.account = user;
    }

    fn act_on_notes(
        &mut self,
        notes: &StorageNotes,
        writer: &Arc<WriterShared>,
        mut journal: Option<&mut Journal>,
        title: bool,
    ) {
        let (got, lost, batch) = notes.take(&mut self.grant_cursor);
        if lost > 0 || batch.missed > 0 {
            let slots: Vec<_> = self
                .writes
                .iter_mut()
                .map(|w| {
                    w.grant_cut = None;
                    w.slot
                })
                .collect();
            for slot in slots {
                self.grant_changed(GrantChange::Released(slot));
            }
        }
        if lost > 0 {
            self.waiting = None;
            self.writes.clear();
            // Missing transitions can invalidate the working slot even when the account still matches.
            if let Some(first) = got.first() {
                self.leave_playthrough(first.order, journal.as_deref_mut());
                self.unknown_load = true;
            }
            host_sys::log::warn(&format!("mod storage: {lost} save notes lost, dropping uncertain snapshots"));
        }
        // The file selection can arrive while the title screen is still sampled. End the
        // outgoing playthrough before that load. Its open writes retain their own snapshots.
        let boundary = if title { got.iter().position(|q| q.note.is_load()).unwrap_or(got.len()) } else { got.len() };
        for (i, q) in got.iter().enumerate() {
            if title && i == boundary {
                self.leave_playthrough(game_core::items::observation(), journal.as_deref_mut());
            }
            if let Note::Mount(uid) = q.note {
                self.switched(q.mount, q.order, uid.map(|id| format!("{id:032x}")), journal.as_deref_mut());
                continue;
            }
            if q.mount != 0 && !matches!(q.note, Note::AccountDeleted(..)) {
                // The service may have started after the host mounted the account. Bracket the UID
                // lookup so a remount can never redirect this write between the two reads.
                if self.mount == 0 && host_sys::files::save_mount() == q.mount {
                    let user = (self.cfg.save_user)();
                    if host_sys::files::save_mount() == q.mount {
                        self.switched(q.mount, q.order, user, journal.as_deref_mut());
                    }
                }
                if q.mount != self.mount || self.account.is_none() {
                    // Only a known, already open write may finish on a previous mount.
                    let Note::Write(e) = q.note else { continue };
                    if e.kind == SaveWriteKind::Started
                        || !self.writes.iter().any(|w| (w.mount, w.write, w.slot) == (e.mount, e.write, e.slot))
                    {
                        continue;
                    }
                }
            }
            if let Note::Write(event) = q.note
                && (lost > 0 || batch.missed > 0 || !batch.events.contains(&event))
            {
                for w in &mut self.writes {
                    if (w.mount, w.write, w.slot) == (event.mount, event.write, event.slot) {
                        w.grant_cut = None;
                    }
                }
                self.act(writer, *q, journal.as_deref_mut());
                if event.kind == SaveWriteKind::Started {
                    for w in &mut self.writes {
                        if w.write == event.write {
                            w.grant_cut = None;
                        }
                    }
                }
                continue;
            }
            self.act(writer, *q, journal.as_deref_mut());
        }
        if title && boundary == got.len() {
            // A mount identifies only the account. Resume snapshots after a known load or
            // after the title has ended the old playthrough and drained its file notes.
            self.leave_playthrough(game_core::items::observation(), journal);
            self.unknown_load = false;
        }
    }

    /// The global and profile data that changed handed to the writer: all of it (`now`), or what has been quiet for
    /// [`FLUSH_NS`].
    fn hand_over(&mut self, writer: &Arc<WriterShared>, now: bool, t: i64) {
        // (a write that failed: its scope dirty again, written again once quiet, or now)
        let failed = std::mem::take(&mut *writer.failed.lock().unwrap_or_else(std::sync::PoisonError::into_inner));
        for (id, sc) in failed {
            if let Some(k) = self.find(&id) {
                let c = &mut self.stores[k].sc[idx(sc)];
                if !c.dirty {
                    c.dirty = true;
                    c.changed_at = t;
                }
            }
        }
        for k in 0..self.stores.len() {
            for sc in [Scope::Global, Scope::Profile] {
                let c = &self.stores[k].sc[idx(sc)];
                if !c.dirty || c.refused.is_some() || (!now && t - c.changed_at < FLUSH_NS) {
                    continue;
                }
                let d = c.d.clone();
                self.stores[k].sc[idx(sc)].dirty = false;
                self.write_scope(writer, k, sc, 0, d, self.cfg.scope_path(&self.stores[k].file, sc, 0));
            }
        }
    }

    /// The mod's scope, or `NewerDataError` (its fields: the scope, the version that wrote it) when its data is
    /// refused. A store for a mod not attached (a test's) is made at version 0.0.0.
    fn enter(&mut self, writer: &WriterShared, id: &str, sc: Scope) -> ApiResult<usize> {
        let k = match self.find(id) {
            Some(k) => k,
            None => self.make(writer, id, Version::default(), false),
        };
        if let Some((why, ver)) = &self.stores[k].sc[idx(sc)].refused {
            return Err(newer_data(sc, why, ver));
        }
        Ok(k)
    }

    /// `key`'s value put into the scope, checked against the scope's keys and quota first: nothing changes when it
    /// is refused.
    fn put(&mut self, k: usize, sc: Scope, key: &str, value: &str, now_ns: i64) -> ApiResult<()> {
        let c = &mut self.stores[k].sc[idx(sc)];
        let had = c.d.map.get(key).map(|v| key.len() + v.len());
        let before = c.d.bytes;
        let after = before - had.unwrap_or(0) + key.len() + value.len();
        if had.is_none() && c.d.map.len() >= KEYS {
            return Err(ApiError::new(
                ErrorClass::Quota,
                format!("storage.{} holds at most {KEYS} keys; nothing was changed", sc.name()),
            )
            .with_field(0, sc.name()));
        }
        if after > quota(sc) && after > before {
            return Err(ApiError::new(
                ErrorClass::Quota,
                format!(
                    "{after} bytes would pass storage.{}'s quota of {} (spec 12.6); nothing was changed",
                    sc.name(),
                    quota(sc)
                ),
            )
            .with_field(0, sc.name()));
        }
        c.d.put(key, Arc::from(value));
        changed(c, now_ns);
        Ok(())
    }
}

fn changed(c: &mut ScopeData, now_ns: i64) {
    c.dirty = true;
    c.touched = true;
    c.changed_at = now_ns;
}

impl Storage {
    /// A service over these places. Nothing is read until a mod's storage is attached.
    #[must_use]
    pub fn new(cfg: StorageConfig) -> Self {
        let writer = Arc::new(WriterShared {
            q: Mutex::default(),
            work: Condvar::new(),
            done: Condvar::new(),
            disk: Arc::clone(&cfg.disk),
            #[cfg(test)]
            synchronous: false,
            failed: Mutex::default(),
            save_failures: AtomicU32::new(0),
        });
        let inner = Inner {
            cfg,
            stores: Vec::new(),
            cur_slot: None,
            slot_read: false,
            unknown_load: false,
            waiting: None,
            request_expiry_reported: false,
            unpublished_warning: None,
            writes: Vec::new(),
            last_started: 0,
            published: 0,
            account: None,
            mount: 0,
            title_was: false,
            title_seen: false,
            loaded_pending: false,
            loaded_slot: None,
            flag_changes: VecDeque::new(),
            save_serial: 0,
            playthrough_start: 0,
            slot_changes: VecDeque::new(),
            grant_changes: VecDeque::new(),
            grant_cursor: SaveWriteCursor::default(),
            grants: Default::default(),
        };
        Storage { inner: Arc::new(Mutex::new(inner)), writer, notes: StorageNotes::default() }
    }

    fn lock(&self) -> MutexGuard<'_, Inner> {
        self.inner.lock().unwrap_or_else(std::sync::PoisonError::into_inner)
    }

    /// The handle the game's file system and save request tell their moments through (any thread).
    #[must_use]
    pub fn notes(&self) -> StorageNotes {
        self.notes.clone()
    }

    /// The handle the game's close flushes through (any thread).
    #[must_use]
    pub fn flush_handle(&self) -> FlushHandle {
        FlushHandle { inner: Arc::clone(&self.inner), writer: Arc::clone(&self.writer), notes: self.notes.clone() }
    }

    /// A mod that starts with `storage`: its store opened (its global and profile data read now, before its entry
    /// runs; its `storage.save` data when a slot is loaded). Started again in this session (perhaps updated): what it
    /// wrote stays, the version is the new one's.
    pub fn attach(&mut self, _main: &MainThread, id: &str, ver: Version) {
        let mut inner = self.lock();
        match inner.find(id) {
            None => {
                inner.make(&self.writer, id, ver, true);
            }
            Some(k) => {
                let s = &mut inner.stores[k];
                s.ver = ver;
                s.attached = true;
            }
        }
        self.notes.shared.watching.store(true, Ordering::Relaxed);
    }

    /// The version a mod's store was opened at ([`Self::attach`]): `None` when none was, or when it was only made by a
    /// read (not judged against a version).
    #[cfg(test)]
    pub(crate) fn attached_at(&self, id: &str) -> Option<Version> {
        let inner = self.lock();
        inner.find(id).filter(|&k| inner.stores[k].attached).map(|k| inner.stores[k].ver)
    }

    /// The game's save notes wanted from now on, with no store open: the undo journal follows the saves' moments for
    /// every mod (a mod that only writes flags has no store, and its writes are kept when a save takes them).
    pub fn watch(&self, _main: &MainThread) {
        self.notes.shared.watching.store(true, Ordering::Relaxed);
    }

    /// How far the mods' part of the game's saves has come, for the power menu ([`game_core::save_now`]).
    pub fn save_receipt(&mut self) -> game_core::save_now::StorageReceipt {
        let write = self.lock().published;
        // (the failures after the queue: the worker counts one before it is idle again)
        let idle = self.writer.idle();
        let failures = self.writer.save_failures.load(Ordering::Relaxed);
        game_core::save_now::StorageReceipt { write, idle, failures }
    }

    /// At the acquire phase, before the mods' frame event: the title screen seen (`on_title`: the game's state says
    /// so, `None` when the game cannot tell), the notes acted on (the journal following the save's moments), and the
    /// global and profile data quiet for a second handed to the writer.
    pub fn frame(&mut self, _main: &MainThread, now_ns: i64, on_title: Option<bool>, journal: &mut Journal) {
        if !self.notes.watching() {
            return;
        }
        let mut inner = self.lock();
        if on_title.is_none() {
            // (the game cannot tell: a title screen may pass unseen, so the playthrough's end is not known. A slot
            // made now is taken for a new game's, never a save that would carry the last playthrough's data over)
            inner.title_seen = false;
        }
        if let Some(title) = on_title {
            if !title && inner.title_was && !inner.slot_read {
                // (the title left with no slot loaded: a new game, whose data starts empty. What a mod set on the
                // title belongs to no playthrough and is not carried into it; a load from the title has made the
                // working data its slot's, and a load noted only now replaces it below. A slot the new game's first
                // save made while the title was still reported is not a load: what that save wrote of the mods' data
                // was the title's, so it goes, as a save of empty data leaves none)
                for k in 0..inner.stores.len() {
                    inner.work_empty(k);
                }
                if let Some(slot) = inner.cur_slot {
                    let dir = inner.slot_dir(slot);
                    for st in &mut inner.stores {
                        st.base.take_if(|b| b.0 == slot);
                        st.base_refused.take_if(|b| b.0 == slot);
                        self.writer.enqueue(Job::DeleteFile(dir.join(&st.file)));
                    }
                }
                // (a save asked while the title was still reported keeps no snapshot of the title's data: one still
                // open takes the new game's at its close, as a save without a request does; one already closed takes
                // the emptied data now, the new game's as it starts. A write of the playthrough before the title keeps
                // that one's, frozen as the title came. And the new game's data is new to the mods: `save.loaded` with
                // no slot, as a load tells it, so a mod sets its data up there, its dataVersion the first)
                inner.waiting = None;
                let serial = inner.save_serial;
                for w in inner.writes.iter_mut().filter(|w| w.playthrough == serial && !w.staged) {
                    w.snapshot = None;
                }
                for i in 0..inner.writes.len() {
                    if inner.writes[i].playthrough == serial && inner.writes[i].staged {
                        inner.writes[i].snapshot = None; // (its journal mark is not held while the new one is taken)
                        let snapshot = inner.snapshot(Some(journal));
                        inner.writes[i].snapshot = Some(snapshot);
                    }
                }
                inner.loaded_pending = true;
                inner.loaded_slot = None;
                // (a flag change of the playthrough left is not told in the new game's: its data starts over)
                inner.flag_changes.clear();
            }
            let entering = title && !inner.title_was;
            inner.title_was = title;
            if title {
                inner.title_seen = true;
            }
            inner.act_on_notes(&self.notes, &self.writer, Some(journal), entering);
        } else {
            inner.act_on_notes(&self.notes, &self.writer, Some(journal), false);
        }
        // Keep the snapshot: a delayed notification can still carry an in-time open.
        if !inner.request_expiry_reported
            && inner.waiting.as_ref().is_some_and(|(at, _)| now_ns.saturating_sub(*at) > REQUEST_WAIT_NS)
        {
            inner.request_expiry_reported = true;
            host_sys::log::info("mod storage: save request expired without an observed write");
        }
        // (a refused or missing Commit sends no note: the write stays closed, and the rewards it holds stay held, until
        // a later Commit publishes or discards it)
        for w in inner.writes.iter_mut().filter(|w| w.staged && !w.stall_reported) {
            if now_ns.saturating_sub(w.staged_at) > REQUEST_WAIT_NS {
                w.stall_reported = true;
                host_sys::log::warn(&format!(
                    "mod storage: write {} to slot {} closed but not published after {} s, still waiting for a commit",
                    w.write,
                    w.slot,
                    REQUEST_WAIT_NS / 1_000_000_000
                ));
            }
        }
        inner.hand_over(&self.writer, false, now_ns);
    }

    /// `storage.save.loaded`'s payload, when the working data became a slot's (or none) since the last time: the slot.
    pub fn take_loaded(&mut self, _main: &MainThread) -> Option<Option<i32>> {
        let mut inner = self.lock();
        if !std::mem::take(&mut inner.loaded_pending) {
            return None;
        }
        Some(inner.loaded_slot)
    }

    /// What became of the slots' playthroughs since the last call, in order (for the items' grant queue).
    pub fn take_slot_changes(&mut self, _main: &MainThread) -> Vec<SlotChange> {
        self.lock().slot_changes.drain(..).collect()
    }

    pub(crate) fn grant_checkpoint(&self) -> crate::services::items::GrantCheckpoint {
        self.lock().grants.clone()
    }

    // Hold the storage lock until the checkpoint includes the drained changes.
    // Otherwise shutdown can observe neither the publication nor its effects.
    pub(crate) fn apply_grant_changes(
        &mut self,
        _main: &MainThread,
        apply: impl FnOnce(std::collections::vec_deque::Drain<'_, GrantChange>),
    ) {
        let mut s = self.lock();
        s.slot_changes.clear();
        if !s.grant_changes.is_empty() {
            apply(s.grant_changes.drain(..));
        }
    }

    /// Slot sync already checked active writes. A worker can still have
    /// queued a request since then. Order the attempt under the same lock
    /// as the request, releasing it before calling the game. Only a give
    /// accepted after the save manager's idle check uses this number.
    pub(crate) fn delivery_order(&self) -> Option<u64> {
        let queue = self.notes.queue();
        queue.pending.is_empty().then(game_core::items::observation)
    }

    pub(crate) fn grant_save_pending(&self) -> bool {
        {
            let s = self.lock();
            if s.unknown_load
                || s.waiting
                    .as_ref()
                    .is_some_and(|(t, _)| host_sys::time::now_ns().saturating_sub(*t) <= REQUEST_WAIT_NS)
                || s.writes.iter().any(|w| w.playthrough == s.save_serial)
            {
                return true;
            }
        }
        // A request can arrive between the storage and item steps.
        !self.notes.queue().pending.is_empty()
    }

    /// A number that changes each time `storage.save`'s working data becomes a slot's (or none).
    #[must_use]
    pub fn save_serial(&self) -> u32 {
        self.lock().save_serial
    }

    /// The observation that began the working save's playthrough.
    pub(crate) fn playthrough_id(&self) -> u64 {
        self.lock().playthrough_start
    }

    /// An item observed after a file read can need the next storage frame to identify its owning save.
    pub(crate) fn item_save(&self, observed_at: u64) -> ItemSave {
        if observed_at < self.playthrough_id() {
            return ItemSave::Previous;
        }
        let mount = host_sys::files::save_mount();
        let notes = self.notes.queue();
        notes
            .displaced_load
            .iter()
            .chain(&notes.pending)
            .rev()
            .find_map(|&Queued { note, order, mount: source, .. }| {
                ((source == 0 || source == mount) && note.is_load() && observed_at >= order)
                    .then_some(ItemSave::PendingLoad(order))
            })
            .unwrap_or(ItemSave::Current)
    }

    /// Losing the slot suspends snapshots, but actors still belong to the running game.
    pub(crate) fn actor_play_open(&self) -> bool {
        let inner = self.lock();
        inner.cur_slot.is_some() || (!inner.title_was && (inner.title_seen || inner.unknown_load))
    }

    /// Whether a playthrough's data is open (a slot loaded or saved, or play begun since the title screen).
    #[must_use]
    pub fn save_open(&self) -> bool {
        let inner = self.lock();
        !inner.unknown_load && (inner.cur_slot.is_some() || (inner.title_seen && !inner.title_was))
    }

    /// `storage.save.slot`: the slot the data belongs to, `None` on a new game not saved yet and on the title screen.
    #[must_use]
    pub fn slot(&self, _main: &MainThread) -> Option<i32> {
        self.lock().cur_slot
    }

    // ---- the Store interface, each scope's ----

    /// A key's value's JSON text, `None` for none.
    pub fn get(&self, _main: &MainThread, id: &str, sc: Scope, key: &str) -> ApiResult<Option<Arc<str>>> {
        let mut inner = self.lock();
        let k = inner.enter(&self.writer, id, sc)?;
        check_key(key)?;
        Ok(inner.stores[k].sc[idx(sc)].d.map.get(key).cloned())
    }

    /// Whether the scope has the key.
    pub fn has(&self, main: &MainThread, id: &str, sc: Scope, key: &str) -> ApiResult<bool> {
        self.get(main, id, sc, key).map(|v| v.is_some())
    }

    /// A key's value set to `json` (checked JSON text: the thunks check it); `null` takes the key out.
    pub fn set(&mut self, _main: &MainThread, id: &str, sc: Scope, key: &str, json: &str) -> ApiResult<()> {
        let now = host_sys::time::now_ns();
        let mut inner = self.lock();
        let k = inner.enter(&self.writer, id, sc)?;
        check_key(key)?;
        if json == "null" {
            if inner.stores[k].sc[idx(sc)].d.remove(key) {
                changed(&mut inner.stores[k].sc[idx(sc)], now);
            }
            return Ok(());
        }
        inner.put(k, sc, key, json, now)
    }

    /// A key taken out.
    pub fn remove(&mut self, main: &MainThread, id: &str, sc: Scope, key: &str) -> ApiResult<()> {
        self.set(main, id, sc, key, "null")
    }

    /// The scope's keys, in byte order (never the save flags' entry).
    pub fn keys(&self, _main: &MainThread, id: &str, sc: Scope) -> ApiResult<Vec<String>> {
        let mut inner = self.lock();
        let k = inner.enter(&self.writer, id, sc)?;
        Ok(inner.stores[k].sc[idx(sc)].d.map.keys().filter(|k| !k.is_empty()).cloned().collect())
    }

    /// The bytes the scope counts against its quota.
    pub fn used_bytes(&self, _main: &MainThread, id: &str, sc: Scope) -> ApiResult<i64> {
        let mut inner = self.lock();
        let k = inner.enter(&self.writer, id, sc)?;
        Ok(inner.stores[k].sc[idx(sc)].d.bytes as i64)
    }

    /// The mod's own number for its data's shape.
    pub fn data_version(&self, _main: &MainThread, id: &str, sc: Scope) -> ApiResult<i64> {
        let mut inner = self.lock();
        let k = inner.enter(&self.writer, id, sc)?;
        Ok(inner.stores[k].sc[idx(sc)].d.data_version)
    }

    /// The data version set, 0 to [`DATA_VERSION_MAX`].
    pub fn set_data_version(&mut self, _main: &MainThread, id: &str, sc: Scope, version: i64) -> ApiResult<()> {
        let now = host_sys::time::now_ns();
        let mut inner = self.lock();
        let k = inner.enter(&self.writer, id, sc)?;
        if !(0..=DATA_VERSION_MAX).contains(&version) {
            return Err(ApiError::argument(format!("the version is from 0 to {DATA_VERSION_MAX}")));
        }
        let c = &mut inner.stores[k].sc[idx(sc)];
        if c.d.data_version != version {
            c.d.data_version = version;
            changed(c, now);
        }
        Ok(())
    }

    // ---- storage.save.flags (ported from untested C) ----

    /// The save flags' object of the data, by id (none when it has none or it is not an object), read once for each
    /// stored text.
    fn flags_of(c: &mut ScopeData) -> Arc<BTreeMap<String, f64>> {
        let raw = c.d.map.get(FLAGS_KEY).cloned();
        if let Some((was, all)) = &c.flags_read {
            let same = match (was, &raw) {
                (Some(a), Some(b)) => Arc::ptr_eq(a, b),
                (None, None) => true,
                _ => false,
            };
            if same {
                return Arc::clone(all);
            }
        }
        let all = Arc::new(match raw.as_deref().map(|r| strict_json::parse(r, strict_json::Rules::VALUE)) {
            Some(Ok(Node { kind: Kind::Object(m), .. })) => {
                m.into_iter().filter_map(|(k, v)| v.as_f64().map(|n| (k, n))).collect()
            }
            _ => BTreeMap::new(), // (none, or not an object: as none)
        });
        c.flags_read = Some((raw, Arc::clone(&all)));
        all
    }

    fn flag_value(all: &BTreeMap<String, f64>, f: &SaveFlag) -> i64 {
        match all.get(&f.id) {
            Some(&v) if v >= f.min as f64 && v <= f.max as f64 && v.fract() == 0.0 => v as i64,
            _ => f.default, // (a stored value outside its range, a later version's narrower one, reads the default)
        }
    }

    /// A declared save flag's value (its default when never set).
    pub fn flag_get(&self, _main: &MainThread, id: &str, m: &ModManifest, name: &str) -> ApiResult<i64> {
        let mut inner = self.lock();
        let k = inner.enter(&self.writer, id, Scope::Save)?;
        let f = m.save_flag(name).ok_or_else(|| flag_unknown(name))?;
        Ok(Self::flag_value(&Self::flags_of(&mut inner.stores[k].sc[2]), f))
    }

    /// Whether the manifest declares the flag.
    #[must_use]
    pub fn flag_has(m: &ModManifest, name: &str) -> bool {
        m.save_flag(name).is_some()
    }

    /// A declared save flag set, within its range: the stored object written again with this flag's value (ids in
    /// byte order; a stored member that is no flag's id now is kept, for a later version).
    pub fn flag_set(&mut self, _main: &MainThread, id: &str, m: &ModManifest, name: &str, value: i64) -> ApiResult<()> {
        let now = host_sys::time::now_ns();
        let mut inner = self.lock();
        let k = inner.enter(&self.writer, id, Scope::Save)?;
        let f = m.save_flag(name).ok_or_else(|| flag_unknown(name))?;
        if value < f.min || value > f.max {
            let kind = if f.kind == SaveFlagKind::Switch { "switch" } else { "counter" };
            return Err(ApiError::argument(format!(
                "\"{}\" is a {kind}, from {} to {}; {value} is refused and nothing was changed",
                f.id, f.min, f.max
            )));
        }
        let mut all = (*Self::flags_of(&mut inner.stores[k].sc[2])).clone();
        let previous = Self::flag_value(&all, f);
        if previous != value && inner.flag_changes.len() >= FLAG_CHANGES {
            return Err(ApiError::limit(format!(
                "{FLAG_CHANGES} save flag changes are waiting to be told (save.flagChanged, every mod's) this frame: \
                 \"{}\" is refused and nothing was changed",
                f.id
            )));
        }
        all.insert(f.id.clone(), value as f64);
        let write = |all: &BTreeMap<String, f64>| {
            let body: Vec<String> = all
                .iter()
                .filter(|(k, _)| k.len() <= crate::manifest::SAVE_FLAG_ID)
                .map(|(k, v)| format!("{}:{}", json::string(k), *v as i64))
                .collect();
            format!("{{{}}}", body.join(","))
        };
        let mut text = write(&all);
        // (one stored value is VALUE_BYTES at most, or the slot's file is refused as it is read again: past it, the
        // members no flag of the manifest's are dropped, then the set refused. 1024 declared flags, the ceiling, are
        // 81 KB at most, so only a stored object grown by earlier versions' flags gets here.)
        if text.len() > VALUE_BYTES {
            all.retain(|id, _| m.save_flag(id).is_some());
            text = write(&all);
        }
        if text.len() > VALUE_BYTES {
            return Err(ApiError::new(
                ErrorClass::Quota,
                format!(
                    "{}'s save flags would be {} bytes, past the {VALUE_BYTES} a stored value holds; nothing was changed",
                    id,
                    text.len()
                ),
            ));
        }
        inner.put(k, Scope::Save, FLAGS_KEY, &text, now)?;
        // (the object as written kept as read, so the next get reads none of it again)
        all.retain(|k, _| k.len() <= crate::manifest::SAVE_FLAG_ID);
        all.values_mut().for_each(|v| *v = *v as i64 as f64);
        let c = &mut inner.stores[k].sc[2];
        c.flags_read = Some((c.d.map.get(FLAGS_KEY).cloned(), Arc::new(all)));
        if previous != value {
            inner.flag_changes.push_back(FlagChange { owner: id.to_owned(), name: f.id.clone(), value, previous });
        }
        Ok(())
    }

    /// The save flags set to another value since the last call, in the order they were set (none from before the
    /// data last became a slot's: `storage.save.loaded` tells that).
    pub fn take_flag_changes(&mut self, _main: &MainThread) -> Vec<FlagChange> {
        self.lock().flag_changes.drain(..).collect()
    }

    /// The save flags as stored in `id`'s current data: the object of the empty key, by id (the fake game's
    /// `storedFlags`).
    pub fn flags_stored(&self, _main: &MainThread, id: &str) -> ApiResult<BTreeMap<String, i64>> {
        let mut inner = self.lock();
        let k = inner.enter(&self.writer, id, Scope::Save)?;
        Ok(Self::flags_of(&mut inner.stores[k].sc[2]).iter().map(|(n, v)| (n.clone(), *v as i64)).collect())
    }

    /// The manifest's flags' ids, in its order.
    #[must_use]
    pub fn flag_names(m: &ModManifest) -> Vec<String> {
        m.save_flags.iter().map(|f| f.id.clone()).collect()
    }

    // ---- a mod's settings' values: a store of their own beside its data ----

    fn settings_store(inner: &mut Inner, writer: &WriterShared, id: &str, ver: Version) -> usize {
        let name = format!("{id}+settings");
        match inner.find(&name) {
            Some(k) => k,
            None => inner.make(writer, &name, ver, false),
        }
    }

    /// A mod that starts with declared settings: their store opened, `"<id>+settings"` (a `+` no mod's id has), in
    /// the same three folders, never counted against the mod's own data, needing no permission.
    pub fn settings_attach(&mut self, main: &MainThread, id: &str, ver: Version) {
        self.attach(main, &format!("{id}+settings"), ver);
    }

    /// A setting's stored value: `Ok(Some(json))`, `Ok(None)` when none is stored, `Err(Refused)` when the scope's
    /// file is refused (a newer one's). `ver`: the mod's version, for a store made now (a mod that does not run).
    pub fn setting_get(&self, id: &str, ver: Version, sc: Scope, key: &str) -> Result<Option<Arc<str>>, Refused> {
        let mut inner = self.lock();
        let k = Self::settings_store(&mut inner, &self.writer, id, ver);
        let c = &inner.stores[k].sc[idx(sc)];
        if c.refused.is_some() {
            return Err(Refused);
        }
        Ok(c.d.map.get(key).cloned())
    }

    /// A setting's value kept (`None`: taken out, its default again): `Ok(true)` kept, `Ok(false)` not (the scope full),
    /// `Err(Refused)` the scope's file is refused. `now`: handed to the writer at once (the Mods tab's: no frame may
    /// come).
    pub fn setting_put(
        &mut self,
        id: &str,
        ver: Version,
        sc: Scope,
        key: &str,
        json: Option<&str>,
        now: bool,
    ) -> Result<bool, Refused> {
        let t = host_sys::time::now_ns();
        let mut inner = self.lock();
        let k = Self::settings_store(&mut inner, &self.writer, id, ver);
        let c = &mut inner.stores[k].sc[idx(sc)];
        if c.refused.is_some() {
            return Err(Refused);
        }
        match json {
            None => {
                if c.d.remove(key) {
                    changed(c, t);
                }
            }
            Some(v) => {
                if c.d.map.len() >= KEYS && !c.d.map.contains_key(key) {
                    return Ok(false);
                }
                c.d.put(key, Arc::from(v));
                changed(c, t);
            }
        }
        if now && sc != Scope::Save && inner.stores[k].sc[idx(sc)].dirty {
            let d = inner.stores[k].sc[idx(sc)].d.clone();
            inner.stores[k].sc[idx(sc)].dirty = false;
            inner.write_scope(&self.writer, k, sc, 0, d, inner.cfg.scope_path(&inner.stores[k].file, sc, 0));
        }
        Ok(true)
    }

    /// Each write made as it is handed over, on this thread: a test sees every one, none replaced by a later one.
    #[cfg(test)]
    pub(crate) fn write_at_once_for_tests(&mut self) {
        Arc::get_mut(&mut self.writer).expect("no other handle").synchronous = true;
    }

    /// Up to `timeout_ns` waiting for everything handed over to be written (the tests', and the close's after its
    /// flush).
    pub fn wait_written(&self, timeout_ns: i64) -> bool {
        self.writer.wait(timeout_ns)
    }

    /// Whether a global or profile file handed over could not be written, and has not been written since: the disk has
    /// its last copy ([`Self::wait_written`] first).
    #[must_use]
    pub fn write_failed(&self) -> bool {
        !self.writer.failed.lock().unwrap_or_else(std::sync::PoisonError::into_inner).is_empty()
    }
}

fn flag_unknown(name: &str) -> ApiError {
    let n: String = name.chars().take(80).collect();
    ApiError::new(ErrorClass::UnknownName, format!("no flag named \"{n}\" in mod.toml's \"saveFlags\""))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::disk::MemDisk;
    use crate::manifest::{Reader, parse};

    fn storage(disk: &Arc<MemDisk>) -> Storage {
        Storage::new(StorageConfig {
            disk: Arc::clone(disk) as Arc<dyn Disk>,
            root: "/u/modstore".into(),
            save_root: None,
            save_profile: None,
            mods_list: None,
            save_user: Box::new(|| Some("0001".into())),
        })
    }

    const SECOND: i64 = 1_000_000_000;

    #[test]
    fn a_lists_profile_folder_is_its_paths_fnv_1a() {
        let cfg = StorageConfig {
            disk: Arc::new(MemDisk::new()) as Arc<dyn Disk>,
            root: "/u/modstore".into(),
            save_root: None,
            save_profile: None,
            mods_list: Some("C:\\p\\profile.json".into()),
            save_user: Box::new(|| None),
        };
        assert_eq!(cfg.profile(), (String::from("list-692f7c7c8f3f675f"), String::from("C:/p/profile.json")));
    }

    #[test]
    fn a_profiles_save_folder_holds_the_per_save_stores() {
        // (LONGSHOT_PROFILE: a launcher profile's saves, and with them its mods' per-save data; the global and profile stores
        // stay in the user folder's modstore)
        let cfg = |save_root: Option<&str>| StorageConfig {
            disk: Arc::new(MemDisk::new()) as Arc<dyn Disk>,
            root: "/u/modstore".into(),
            save_root: save_root.map(PathBuf::from),
            save_profile: None,
            mods_list: None,
            save_user: Box::new(|| Some("0001".into())),
        };
        let two = cfg(Some("/profiles/two/modstore"));
        assert_eq!(
            two.scope_path("a.json", Scope::Save, 0),
            PathBuf::from("/profiles/two/modstore/save/0001/slot_00/a.json")
        );
        assert_eq!(two.scope_path("a.json", Scope::Global, 0), PathBuf::from("/u/modstore/global/a.json"));
        // (a mod's separate saves: a flag of the one store, never a store of their own tree)
        let sep =
            StorageConfig { save_profile: Some("mooki~rando@seed-1".into()), ..cfg(Some("/profiles/two/modstore")) };
        assert_eq!(
            sep.scope_path("a.json", Scope::Save, 3),
            PathBuf::from("/profiles/two/modstore/save/0001/slot_03/.profiles/mooki~rando@seed-1/a.json")
        );
        assert!(two.scope_path("a.json", Scope::Profile, 0).starts_with("/u/modstore/profile"));
        let one = cfg(Some("/profiles/one/modstore"));
        assert_ne!(one.scope_path("a.json", Scope::Save, 0), two.scope_path("a.json", Scope::Save, 0), "never shared");
        assert_eq!(
            cfg(None).scope_path("a.json", Scope::Save, 3),
            PathBuf::from("/u/modstore/save/0001/slot_03/a.json"),
            "unset: as before"
        );
    }

    #[test]
    fn global_data_is_written_a_second_after_its_last_change() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 2, 0));
        s.set(&main, "a/b", Scope::Global, "z", "[1,2]").unwrap();
        s.set(&main, "a/b", Scope::Global, "a\n", "\"x\"").unwrap();
        s.frame(&main, 0, None, &mut j);
        assert!(s.wait_written(SECOND));
        assert_eq!(disk.get("/u/modstore/global/a~b.json"), None, "not yet");
        s.frame(&main, 2 * SECOND, None, &mut j);
        assert!(s.wait_written(SECOND));
        assert_eq!(
            disk.text("/u/modstore/global/a~b.json").unwrap(),
            "{\"format\":1,\"mod\":\"a/b\",\"modVersion\":\"1.2.0\",\"scope\":\"global\",\"dataVersion\":0,\"data\":{\n\"a\\n\":\"x\",\n\"z\":[1,2]\n}}\n"
        );
        assert_eq!(s.keys(&main, "a/b", Scope::Global).unwrap(), ["a\n", "z"]);
        assert_eq!(s.used_bytes(&main, "a/b", Scope::Global).unwrap(), 1 + 5 + 2 + 3);
    }

    #[test]
    fn item_receipts_stay_in_their_playthrough_across_loads_and_reverts() {
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        let mut j = Journal::new();
        s.watch(&main);
        let notes = s.notes();
        notes.note(Note::Read(0));
        s.frame(&main, 0, Some(false), &mut j);
        let first = game_core::items::observation();
        assert_eq!(s.item_save(first), ItemSave::Current);

        notes.note(Note::Read(1));
        let second = game_core::items::observation();
        let ItemSave::PendingLoad(next_playthrough) = s.item_save(second) else {
            panic!("the receipt belongs to a pending load");
        };
        s.frame(&main, SECOND, Some(false), &mut j);
        assert_eq!(s.playthrough_id(), next_playthrough);
        assert_eq!(s.item_save(first), ItemSave::Previous);
        assert_eq!(s.item_save(second), ItemSave::Current);

        notes.note(Note::Read(1));
        let after_revert = game_core::items::observation();
        s.frame(&main, 2 * SECOND, Some(false), &mut j);
        assert_eq!(s.item_save(second), ItemSave::Previous);
        assert_eq!(s.item_save(after_revert), ItemSave::Current);

        notes.note(Note::Request);
        notes.note(Note::Written(2));
        s.frame(&main, 3 * SECOND, Some(false), &mut j);
        assert_eq!(s.item_save(after_revert), ItemSave::Current, "Save As keeps the working playthrough");

        notes.note(Note::Read(2));
        let before_title = game_core::items::observation();
        s.frame(&main, 4 * SECOND, Some(true), &mut j);
        assert_eq!(s.item_save(before_title), ItemSave::Previous, "a queued read cannot undo a title cutoff");
    }

    #[test]
    fn the_save_follows_the_games_moments() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        notes.note(Note::Request);
        s.frame(&main, 0, None, &mut j);
        s.set(&main, "a/b", Scope::Save, "k", "2").unwrap(); // (after the request: not in that save)
        notes.note(Note::Written(3));
        s.frame(&main, 0, None, &mut j);
        assert!(s.wait_written(SECOND));
        let path = "/u/modstore/save/0001/slot_03/a~b.json";
        assert!(disk.text(path).unwrap().contains("\"k\":1"));
        assert_eq!(s.slot(&main), Some(3));
        notes.note(Note::Read(3));
        s.frame(&main, 0, None, &mut j);
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap().as_deref(), Some("1"), "the slot's committed data");
        assert_eq!(s.take_loaded(&main), Some(Some(3)));
        assert_eq!(s.take_loaded(&main), None);
        s.frame(&main, 0, Some(true), &mut j);
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap(), None, "the title screen empties it");
        assert_eq!(s.take_loaded(&main), Some(None));
    }

    #[test]
    fn a_late_terminal_phase_on_the_title_frame_keeps_the_incoming_load() {
        use SaveWriteKind::{Discarded, Published, Staged, Started};
        for last in [Discarded, Published] {
            let main = MainThread::for_tests();
            let disk = Arc::new(MemDisk::new());
            let mut s = storage(&disk);
            let mut j = Journal::new();
            s.watch(&main);
            let n = s.notes();
            n.note(Note::Read(4));
            s.frame(&main, 0, Some(false), &mut j);
            n.note_save_write(Started, 1, 5);
            n.note_save_write(Staged, 1, 5);
            n.note(Note::Read(6));
            n.note_save_write(last, 1, 5);
            s.frame(&main, SECOND, Some(true), &mut j);
            assert_eq!(s.slot(&main), Some(6));
            assert_eq!(s.take_loaded(&main), Some(Some(6)));
        }
    }

    #[test]
    fn another_accounts_late_save_cannot_clear_a_newer_formats_protection() {
        use SaveWriteKind::{Published, Staged, Started};
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let path = format!("/u/modstore/save/{:032x}/slot_05/a~b.json", 2);
        let original = r#"{"format":999}"#;
        disk.put(&path, original.as_bytes().to_vec());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let mut j = Journal::new();
        let n = s.notes();
        n.mounted(10, Some(1));
        n.note_on(Note::Read(4), 10);
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
        n.host_write(Started, 1, 5, 10, 1);
        n.host_write(Staged, 1, 5, 10, 2);
        n.mounted(20, Some(2));
        n.note_on(Note::Read(5), 20);
        n.host_write(Published, 1, 5, 10, 3);
        at(&mut s, &main, &mut j, SECOND);
        assert!(s.get(&main, "a/b", Scope::Save, "k").is_err());
        n.host_write(Started, 2, 5, 20, 4);
        n.host_write(Staged, 2, 5, 20, 5);
        n.host_write(Published, 2, 5, 20, 6);
        s.flush_handle().flush(SECOND, None);
        assert_eq!(disk.text(&path).as_deref(), Some(original));
    }

    #[test]
    fn the_receipt_follows_the_commit_and_the_mods_files() {
        use SaveWriteKind::{Published, Staged, Started};
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.watch(&main);
        let mut j = Journal::new();
        let n = s.notes();
        n.mounted(10, Some(1));
        n.note_on(Note::Read(4), 10);
        let mut save = |s: &mut Storage, write, slot, kinds: &[SaveWriteKind]| {
            for &kind in kinds {
                n.host_write(kind, write, slot, 10, write as i64);
            }
            at(s, &main, &mut j, 0);
            let r = s.save_receipt();
            (r.write, r.idle, r.failures)
        };
        assert_eq!(save(&mut s, 1, 5, &[Started, Staged]), (0, true, 0), "not committed");
        assert_eq!(save(&mut s, 1, 5, &[Published]), (1, true, 0), "no mod has data");
        assert_eq!(save(&mut s, 2, 5, &[Published]), (2, true, 0), "nor loses any");

        s.attach(&main, "a/b", Version::new(1, 0, 0));
        assert_eq!(save(&mut s, 3, 5, &[Started, Staged, Published]), (3, true, 0), "no file to remove");
        s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
        assert_eq!(save(&mut s, 4, 5, &[Started, Staged, Published]), (4, true, 0));
        assert_eq!(save(&mut s, 5, 5, &[Published]), (5, true, 1), "its open was never seen");
        // (a file stands where the slot's folder goes)
        disk.put(format!("/u/modstore/save/{:032x}/slot_07", 1), b"x".to_vec());
        assert_eq!(save(&mut s, 6, 7, &[Started, Staged, Published]), (6, true, 2));
    }

    #[test]
    fn a_withdrawn_request_leaves_no_old_data_to_the_next_save() {
        use SaveWriteKind::{Published, Staged, Started};
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let mut j = Journal::new();
        let n = s.notes();
        n.mounted(10, Some(1));
        n.note_on(Note::Read(4), 10);
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
        n.note_on(Note::Request, 10);
        at(&mut s, &main, &mut j, 0);
        n.note_on(Note::Withdrawn, 10);
        s.set(&main, "a/b", Scope::Save, "k", "202").unwrap();
        // (the pause menu's Save, which asks for nothing)
        for kind in [Started, Staged, Published] {
            n.host_write(kind, 1, 5, 10, 1);
        }
        at(&mut s, &main, &mut j, 0);
        let kept = disk.text(format!("/u/modstore/save/{:032x}/slot_05/a~b.json", 1)).unwrap();
        assert!(kept.contains("202") && !kept.contains("101"), "{kept}");
    }

    #[test]
    fn a_late_write_invalidates_the_old_files_refusal() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        disk.put("/u/modstore/save/0001/slot_05/a~b.json", br#"{"format":999}"#.to_vec());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut journal = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        notes.note(Note::Read(4));
        at(&mut s, &main, &mut journal, 0);
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        notes.note_save_write(SaveWriteKind::Started, 1, 5);
        notes.note_save_write(SaveWriteKind::Staged, 1, 5);
        notes.note(Note::Read(5));
        at(&mut s, &main, &mut journal, SECOND);
        assert!(s.get(&main, "a/b", Scope::Save, "k").is_err());
        notes.note_save_write(SaveWriteKind::Published, 1, 5);
        notes.note(Note::Read(5));
        at(&mut s, &main, &mut journal, 2 * SECOND);
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap().as_deref(), Some("1"));
    }

    #[test]
    fn an_incomplete_or_discarded_write_cannot_publish_the_next_playthrough() {
        use SaveWriteKind::{Discarded, Published, Staged, Started};
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let mut j = Journal::new();
        let n = s.notes();
        n.note(Note::Read(4));
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
        for (phase, id) in [(Started, 1), (Published, 1), (Started, 2), (Staged, 2), (Discarded, 2), (Published, 2)] {
            n.note_save_write(phase, id, 5);
        }
        n.note(Note::Read(6));
        at(&mut s, &main, &mut j, SECOND);
        assert_eq!(s.slot(&main), Some(6));
        assert!(s.take_slot_changes(&main).is_empty());
        assert!(disk.text("/u/modstore/save/0001/slot_05/a~b.json").is_none());
    }

    #[test]
    fn a_mount_reaching_the_slot_handler_leaves_the_loaded_slot_alone() {
        let s = storage(&Arc::new(MemDisk::new()));
        let mut inner = s.lock();
        inner.cur_slot = Some(4);
        let stray = Queued { note: Note::Mount(Some(2)), order: 1, at_ns: 0, mount: 2 };
        inner.act(&s.writer, stray, None);
        assert_eq!(inner.cur_slot, Some(4));
        assert_ne!(inner.mount, 2);
    }

    #[test]
    fn an_earlier_open_cannot_consume_a_later_request() {
        use SaveWriteKind::{Published, Staged, Started};
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let mut j = Journal::new();
        let n = s.notes();
        n.mounted(1, Some(1));
        n.note_on(Note::Read(4), 1);
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
        host_sys::fake::set_now(20);
        n.note_on(Note::Request, 1);
        n.host_write(Started, 1, 5, 1, 19);
        at(&mut s, &main, &mut j, 20);
        s.set(&main, "a/b", Scope::Save, "k", "202").unwrap();
        n.host_write(Staged, 1, 5, 1, 21);
        n.host_write(Published, 1, 5, 1, 22);
        n.host_write(Started, 2, 6, 1, 23);
        n.host_write(Staged, 2, 6, 1, 24);
        n.host_write(Published, 2, 6, 1, 25);
        s.flush_handle().flush(SECOND, None);
        for (slot, expected) in [(5, "202"), (6, "101")] {
            let path = format!("/u/modstore/save/{:032x}/slot_{slot:02}/a~b.json", 1);
            assert!(disk.text(&path).is_some_and(|data| data.contains(&format!(r#""k":{expected}"#))), "{path}");
        }
    }

    #[test]
    fn an_alias_keeps_the_opening_mount_and_the_active_accounts_snapshot() {
        use SaveWriteKind::{Published, Staged};
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let mut j = Journal::new();
        let n = s.notes();
        n.mounted(10, Some(1));
        n.mounted(20, Some(1));
        n.note_on(Note::Read(4), 20);
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
        n.write_started(1, 5, 10, 1, 20);
        n.host_write(Staged, 1, 5, 10, 2);
        n.mounted(30, Some(2));
        n.note_on(Note::Read(5), 30);
        n.host_write(Published, 1, 5, 10, 3);
        n.write_started(2, 6, 10, 4, 0);
        n.host_write(Staged, 2, 6, 10, 5);
        n.host_write(Published, 2, 6, 10, 6);
        s.flush_handle().flush(SECOND, None);
        let batch = n.save_write_events(&mut SaveWriteCursor::default());
        assert_eq!(batch.events.len(), 6);
        assert!(batch.events.iter().all(|e| e.mount == 10));
        let path = |uid, slot| format!("/u/modstore/save/{uid:032x}/slot_{slot:02}/a~b.json");
        assert!(disk.text(path(1, 5)).unwrap().contains(r#""k":101"#));
        assert!(disk.text(path(2, 5)).is_none());
        assert!(disk.text(path(2, 6)).is_none());
    }

    #[test]
    fn a_late_deletion_removes_only_the_inactive_accounts_directory() {
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.watch(&main);
        let mut j = Journal::new();
        let n = s.notes();
        let path = |uid| format!("/u/modstore/save/{uid:032x}/slot_05/disabled.json");
        for uid in [1, 2] {
            disk.put(path(uid), "{}");
        }
        n.mounted(10, Some(1));
        n.mounted(20, Some(2));
        n.note_on(Note::Read(5), 20);
        n.note_on(Note::AccountDeleted(1, 5), 10);
        at(&mut s, &main, &mut j, SECOND);
        assert!(disk.text(path(1)).is_none());
        assert!(disk.text(path(2)).is_some());
        assert_eq!(s.slot(&main), Some(5));
        assert!(s.lock().slot_changes.is_empty());
    }

    #[test]
    fn a_mount_change_keeps_publications_in_their_original_accounts() {
        use SaveWriteKind::{Published, Staged, Started};
        for publish_first in [true, false] {
            let main = MainThread::for_tests();
            let disk = Arc::new(MemDisk::new());
            let mut s = storage(&disk);
            Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
            s.attach(&main, "a/b", Version::new(1, 0, 0));
            let mut j = Journal::new();
            let n = s.notes();
            n.mounted(10, Some(1));
            n.note_on(Note::Read(4), 10);
            at(&mut s, &main, &mut j, 0);
            s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
            n.host_write(Started, 1, 5, 10, 1);
            if publish_first {
                n.host_write(Staged, 1, 5, 10, 2);
                n.host_write(Published, 1, 5, 10, 3);
            }
            n.mounted(20, Some(2));
            n.note_on(Note::Read(6), 20);
            let receipt = game_core::items::observation();
            at(&mut s, &main, &mut j, SECOND);
            assert_eq!(s.item_save(receipt), ItemSave::Current);
            s.set(&main, "a/b", Scope::Save, "k", "202").unwrap();
            n.host_write(Started, 2, 5, 20, 4);
            n.host_write(Staged, 2, 5, 20, 5);
            if !publish_first {
                n.host_write(Staged, 1, 5, 10, 6);
                n.host_write(Published, 1, 5, 10, 7);
            }
            n.host_write(Published, 2, 5, 20, 8);
            s.flush_handle().flush(SECOND, None);
            for (uid, expected) in [(1, "101"), (2, "202")] {
                let path = format!("/u/modstore/save/{uid:032x}/slot_05/a~b.json");
                assert!(disk.text(&path).is_some_and(|data| data.contains(&format!(r#""k":{expected}"#))), "{path}");
            }
        }
    }

    #[test]
    fn an_unknown_load_blocks_new_snapshots_until_a_known_load() {
        use SaveWriteKind::{Published, Staged, Started};
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let mut j = Journal::new();
        let n = s.notes();
        n.note(Note::Read(4));
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
        n.note(Note::Request);
        n.note(Note::UnknownLoad);
        n.note(Note::Created(6));
        n.note_save_write(Started, 1, 6);
        n.note_save_write(Staged, 1, 6);
        n.note_save_write(Published, 1, 6);
        at(&mut s, &main, &mut j, SECOND);
        assert!(!s.save_open());
        assert!(s.take_slot_changes(&main).is_empty());
        assert!(disk.text("/u/modstore/save/0001/slot_06/a~b.json").is_none());
        n.note(Note::Read(7));
        at(&mut s, &main, &mut j, 2 * SECOND);
        s.set(&main, "a/b", Scope::Save, "k", "202").unwrap();
        n.note_save_write(Started, 2, 6);
        n.note_save_write(Staged, 2, 6);
        n.note_save_write(Published, 2, 6);
        s.flush_handle().flush(SECOND, None);
        assert!(disk.text("/u/modstore/save/0001/slot_06/a~b.json").is_some_and(|d| d.contains(r#""k":202"#)));
    }

    #[test]
    fn an_unknown_save_slot_keeps_actor_operations_open_during_play() {
        let main = MainThread::for_tests();
        let mut s = storage(&Arc::new(MemDisk::new()));
        let mut j = Journal::new();
        s.watch(&main);
        s.frame(&main, 0, Some(true), &mut j);
        s.frame(&main, SECOND, Some(false), &mut j);

        let n = s.notes();
        n.note(Note::Read(4));
        s.frame(&main, 2 * SECOND, Some(false), &mut j);
        assert!(s.save_open());
        assert!(s.actor_play_open());

        n.note(Note::UnknownLoad);
        s.frame(&main, 3 * SECOND, Some(false), &mut j);
        assert!(!s.save_open(), "the unknown slot cannot publish snapshots");
        assert!(s.actor_play_open(), "actor cleanup still needs the gameplay gate");

        s.frame(&main, 4 * SECOND, Some(true), &mut j);
        assert!(!s.actor_play_open(), "the title screen closes the gameplay gate");
    }

    #[test]
    fn a_displaced_load_still_owns_the_next_request_and_item() {
        use SaveWriteKind::{Published, Staged, Started};
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let mut j = Journal::new();
        let n = s.notes();
        n.note(Note::Read(4));
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
        n.note(Note::Read(6));
        let item = game_core::items::observation();
        for _ in 0..NOTES - 3 {
            n.note(Note::Request);
        }
        n.note_save_write(Started, 1, 6);
        n.note_save_write(Staged, 1, 6);
        n.note_save_write(Published, 1, 6);
        let owner = s.item_save(item);
        s.flush_handle().flush(SECOND, None);
        assert!(disk.text("/u/modstore/save/0001/slot_06/a~b.json").is_none());
        assert_eq!(s.take_loaded(&main), Some(Some(6)));
        assert_eq!(owner, ItemSave::PendingLoad(s.playthrough_id()));
    }

    #[test]
    fn remounting_the_same_account_keeps_the_working_save() {
        use SaveWriteKind::{Published, Staged, Started};
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let mut j = Journal::new();
        let n = s.notes();
        n.mounted(10, Some(1));
        n.note_on(Note::Read(4), 10);
        at(&mut s, &main, &mut j, 0);
        let serial = s.save_serial();
        s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
        n.mounted(11, Some(1));
        n.host_write(Started, 1, 4, 11, 1);
        n.host_write(Staged, 1, 4, 11, 2);
        n.host_write(Published, 1, 4, 11, 3);
        s.flush_handle().flush(SECOND, None);
        let path = format!("/u/modstore/save/{:032x}/slot_04/a~b.json", 1);
        assert!(disk.text(&path).is_some_and(|data| data.contains(r#""k":101"#)));
        assert_eq!(s.save_serial(), serial);
    }

    #[test]
    fn losing_a_load_between_mounts_cannot_erase_the_destination() {
        use SaveWriteKind::{Published, Staged, Started};
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let path = format!("/u/modstore/save/{:032x}/slot_06/a~b.json", 2);
        let original = r#"{"format":1,"data":{"k":202}}"#;
        disk.put(&path, original.as_bytes().to_vec());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let mut j = Journal::new();
        let n = s.notes();
        n.mounted(10, Some(1));
        n.note_on(Note::Read(4), 10);
        at(&mut s, &main, &mut j, 0);
        n.mounted(20, Some(2));
        n.note_on(Note::Read(6), 20);
        n.mounted(21, Some(2));
        for _ in 0..NOTES - 3 {
            n.note_on(Note::Request, 21);
        }
        n.host_write(Started, 1, 6, 21, 1);
        n.host_write(Staged, 1, 6, 21, 2);
        n.host_write(Published, 1, 6, 21, 3);
        s.flush_handle().flush(SECOND, None);
        assert_eq!(disk.text(&path).as_deref(), Some(original));
        // A final write from the unknown playthrough can arrive on the first title frame.
        n.host_write(Started, 2, 6, 21, 4);
        n.host_write(Staged, 2, 6, 21, 5);
        n.host_write(Published, 2, 6, 21, 6);
        s.frame(&main, SECOND, Some(true), &mut j);
        assert_eq!(disk.text(&path).as_deref(), Some(original));
        n.note_on(Note::Read(6), 21);
        at(&mut s, &main, &mut j, SECOND);
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap().as_deref(), Some("202"));
    }

    #[test]
    fn losing_a_mount_note_does_not_send_later_loads_to_the_old_account() {
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        let mut j = Journal::new();
        let n = s.notes();
        s.watch(&main);
        n.mounted(10, Some(1));
        n.note_on(Note::Read(4), 10);
        at(&mut s, &main, &mut j, 0);
        n.mounted(11, Some(2));
        for _ in 0..NOTES {
            n.note_on(Note::Read(6), 11);
        }
        at(&mut s, &main, &mut j, SECOND);
        assert_eq!(s.slot(&main), Some(6));
        assert_eq!(s.lock().mount, 11);
    }

    #[test]
    fn the_request_deadline_ends_at_the_identified_open() {
        use SaveWriteKind::{Published, Staged, Started};
        for (late, expected) in [(0, "101"), (1, "202")] {
            host_sys::fake::reset();
            let main = MainThread::for_tests();
            let disk = Arc::new(MemDisk::new());
            let mut s = storage(&disk);
            Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
            s.attach(&main, "a/b", Version::new(1, 0, 0));
            let mut j = Journal::new();
            let n = s.notes();
            s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
            n.note(Note::Request);
            at(&mut s, &main, &mut j, 0);
            s.set(&main, "a/b", Scope::Save, "k", "202").unwrap();
            n.host_write(Started, 1, 5, 1, REQUEST_WAIT_NS + late);
            n.host_write(Staged, 1, 5, 1, 2 * REQUEST_WAIT_NS);
            n.host_write(Published, 1, 5, 1, 3 * REQUEST_WAIT_NS);
            s.flush_handle().flush(SECOND, None);
            let path = "/u/modstore/save/0001/slot_05/a~b.json";
            assert!(disk.text(path).is_some_and(|data| data.contains(&format!(r#""k":{expected}"#))));
        }
    }

    #[test]
    fn a_failed_close_cannot_supply_the_next_writers_snapshot() {
        use SaveWriteKind::{Discarded, Published, Staged, Started};
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let mut j = Journal::new();
        let notes = s.notes();
        notes.note(Note::Read(4));
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
        notes.note(Note::Request);
        notes.note_save_write(Started, 1, 5);
        at(&mut s, &main, &mut j, 0);
        notes.note_save_write(Discarded, 1, 5);
        s.set(&main, "a/b", Scope::Save, "k", "202").unwrap();
        notes.note_save_write(Started, 2, 5);
        notes.note_save_write(Staged, 2, 5);
        notes.note_save_write(Discarded, 1, 5);
        notes.note_save_write(Published, 2, 5);
        s.flush_handle().flush(SECOND, None);
        let path = "/u/modstore/save/0001/slot_05/a~b.json";
        assert!(disk.text(path).is_some_and(|data| data.contains(r#""k":202"#)), "only writer 2 published");
        assert_eq!(s.slot(&main), Some(5));
    }

    #[test]
    fn a_load_before_or_after_close_preserves_the_outgoing_writers_data() {
        use SaveWriteKind::{Published, Staged, Started};
        for (before_close, requested) in [(true, true), (true, false), (false, true), (false, false)] {
            let main = MainThread::for_tests();
            let disk = Arc::new(MemDisk::new());
            let mut s = storage(&disk);
            Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
            s.attach(&main, "a/b", Version::new(1, 0, 0));
            let mut j = Journal::new();
            let notes = s.notes();
            notes.note(Note::Read(4));
            at(&mut s, &main, &mut j, 0);
            s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
            if requested {
                notes.note(Note::Request);
            }
            notes.note_save_write(Started, 1, 5);
            if !before_close {
                notes.note_save_write(Staged, 1, 5);
            }
            notes.note(Note::Read(6));
            at(&mut s, &main, &mut j, SECOND);
            s.set(&main, "a/b", Scope::Save, "k", "202").unwrap();
            if before_close {
                notes.note_save_write(Staged, 1, 5);
            }
            notes.note_save_write(Published, 1, 5);
            at(&mut s, &main, &mut j, 2 * SECOND);
            let path = "/u/modstore/save/0001/slot_05/a~b.json";
            assert!(disk.text(path).is_some_and(|data| data.contains(r#""k":101"#)), "lost outgoing snapshot");
            assert_eq!(s.take_slot_changes(&main), [SlotChange::Copied { from: 4, to: 5 }]);
            assert_eq!(s.slot(&main), Some(6));
            assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap().as_deref(), Some("202"));
        }
    }

    #[test]
    fn publishing_an_older_write_keeps_the_newer_request_during_slot_creation() {
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let mut j = Journal::new();
        let notes = s.notes();
        notes.note(Note::Read(4));
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "101").unwrap();
        notes.note(Note::Request);
        notes.note(Note::Staged(5));
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "202").unwrap();
        notes.note(Note::Request);
        notes.note(Note::Written(5));
        notes.note(Note::Created(6));
        notes.note(Note::Staged(6));
        notes.note(Note::Written(6));
        at(&mut s, &main, &mut j, SECOND);
        assert!(disk.text("/u/modstore/save/0001/slot_06/a~b.json").is_some_and(|s| s.contains(r#""k":202"#)));
    }

    #[test]
    fn write_events_keep_order_and_remain_available_after_the_last_flush() {
        use SaveWriteKind::{Discarded, Published, Staged, Started};

        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut journal = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        let mut menu = SaveWriteCursor::default();
        let mut storage = SaveWriteCursor::default();
        let older = u64::from(u32::MAX) + 1;
        let newer = older + 1;
        let latest = newer + 1;
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        notes.note(Note::Request);
        notes.note_save_write(Started, older, 98);
        s.frame(&main, 0, Some(false), &mut journal);
        let first = notes.save_write_events(&mut menu);
        assert_eq!(first.missed, 0);
        assert_eq!(first.events.len(), 1);
        let item = game_core::items::observation();

        s.set(&main, "a/b", Scope::Save, "k", "2").unwrap();
        notes.note_save_write(Discarded, older, 98);
        notes.note_save_write(Started, newer, 98);
        notes.note_save_write(Staged, newer, 98);
        notes.note_save_write(Started, latest, 99);
        notes.note_save_write(Staged, latest, 99);
        notes.note_save_write(Published, newer, 98);
        notes.note_save_write(Published, latest, 99);

        s.flush_handle().flush(SECOND, Some(&mut journal));
        assert!(disk.text("/u/modstore/save/0001/slot_98/a~b.json").unwrap().contains("\"k\":2"));
        assert!(disk.text("/u/modstore/save/0001/slot_99/a~b.json").unwrap().contains("\"k\":2"));
        let final_events = notes.save_write_events(&mut menu);
        let full_history = notes.save_write_events(&mut storage);
        assert_eq!(final_events.missed, 0);
        assert_eq!(full_history.missed, 0);
        assert_eq!(full_history.events[0], first.events[0]);
        assert_eq!(full_history.events[1..], final_events.events);
        assert!(first.events[0].observed_at < item);
        assert!(item < final_events.events[0].observed_at);
        assert!(full_history.events.windows(2).all(|w| w[0].observed_at < w[1].observed_at));
        let phases: Vec<_> = final_events.events.iter().map(|e| (e.kind, e.write, e.slot)).collect();
        assert_eq!(
            phases,
            [
                (Discarded, older, 98),
                (Started, newer, 98),
                (Staged, newer, 98),
                (Started, latest, 99),
                (Staged, latest, 99),
                (Published, newer, 98),
                (Published, latest, 99),
            ]
        );
        assert!(notes.save_write_events(&mut menu).events.is_empty());
    }

    #[test]
    fn a_write_history_gap_is_reported_once_then_new_writes_are_available() {
        use SaveWriteKind::{Discarded, Published, Staged, Started};

        host_sys::fake::reset();
        let notes = StorageNotes::default();
        let mut cursor = SaveWriteCursor::default();
        notes.note_save_write(Started, 1, 2);
        assert_eq!(notes.save_write_events(&mut cursor).events.len(), 1);
        notes.note_save_write(Staged, 1, 2);
        for write in 2..=NOTES as u64 + 1 {
            notes.note_save_write(Discarded, write, 3);
        }
        notes.note_save_write(Published, 1, 2);
        let after_gap = notes.save_write_events(&mut cursor);
        assert_eq!(after_gap.missed, 2);
        assert_eq!(after_gap.events.len(), NOTES);
        assert_eq!(after_gap.events.last().unwrap().kind, Published);

        let write = NOTES as u64 + 2;
        notes.note_save_write(Started, write, 2);
        notes.note_save_write(Staged, write, 2);
        notes.note_save_write(Published, write, 2);
        notes.note_save_write(Started, 0, 2);
        notes.note_save_write(Started, write + 1, SLOTS);
        let next = notes.save_write_events(&mut cursor);
        assert_eq!(next.missed, 0);
        assert_eq!(next.events.iter().map(|e| e.kind).collect::<Vec<_>>(), [Started, Staged, Published]);
        assert!(next.events.iter().all(|e| e.write == write && e.slot == 2));
        assert_eq!(host_sys::fake::log_lines().len(), 1);
    }

    #[test]
    fn what_became_of_each_slot_is_told_in_order() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        let mut j = Journal::new();
        let notes = s.notes();
        s.watch(&main);
        notes.note(Note::Written(1)); // (a new game's first save)
        notes.note(Note::Written(1)); // (saved again: nothing new)
        notes.note(Note::Written(2)); // (slot 1's playthrough saved into slot 2)
        notes.note(Note::Created(2)); // (the slot it plays remade: nothing new)
        notes.note(Note::Created(4)); // (a new game made in slot 4)
        notes.note(Note::Deleted(1));
        s.frame(&main, 0, None, &mut j);
        let got = s.take_slot_changes(&main);
        assert_eq!(
            got,
            [SlotChange::New(1), SlotChange::Copied { from: 1, to: 2 }, SlotChange::New(4), SlotChange::Gone(1)]
        );
        assert!(s.take_slot_changes(&main).is_empty());
    }

    #[test]
    fn a_save_into_a_slot_it_makes_keeps_the_playthroughs_data() {
        // (the game's autosave makes a slot of its own for the playthrough it saves: its data goes with it, as a save
        // into another slot's does, and no new game is told)
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        notes.note(Note::Read(0));
        s.frame(&main, 0, None, &mut j);
        assert_eq!(s.take_loaded(&main), Some(Some(0)));
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        notes.note(Note::Request);
        notes.note(Note::Created(1));
        notes.note(Note::Staged(1));
        notes.note(Note::Written(1));
        s.frame(&main, 0, None, &mut j);
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap().as_deref(), Some("1"), "the data kept");
        assert_eq!(s.take_loaded(&main), None, "no new playthrough told");
        assert_eq!(s.slot(&main), Some(1));
        assert_eq!(s.take_slot_changes(&main), [SlotChange::Copied { from: 0, to: 1 }]);
        assert!(disk.text("/u/modstore/save/0001/slot_01/a~b.json").unwrap().contains("\"k\":1"));
        // (a slot made with no save asked for is still a new game there)
        notes.note(Note::Created(2));
        s.frame(&main, 0, None, &mut j);
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap(), None, "a new game's data starts empty");
        assert_eq!(s.take_loaded(&main), Some(None));
    }

    #[test]
    fn a_menu_save_into_a_new_slot_keeps_the_playthroughs_data() {
        // (#3718: the pause menu's Save makes its slot with no request seen. A new game passes the title screen
        // first, so a slot made while a playthrough is open, the title seen, is that playthrough's save)
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        s.frame(&main, 0, Some(true), &mut j); // (the title screen)
        s.frame(&main, 0, Some(false), &mut j);
        notes.note(Note::Written(0)); // (the new game's autosave)
        s.frame(&main, 0, Some(false), &mut j);
        let _ = s.take_loaded(&main);
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        notes.note(Note::Created(1)); // (the pause menu's Save: no request)
        notes.note(Note::Staged(1));
        notes.note(Note::Written(1));
        s.frame(&main, 0, Some(false), &mut j);
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap().as_deref(), Some("1"), "the data kept");
        assert_eq!(s.take_loaded(&main), None, "no new playthrough told");
        assert_eq!(s.slot(&main), Some(1));
        assert!(disk.text("/u/modstore/save/0001/slot_01/a~b.json").unwrap().contains("\"k\":1"));
    }

    #[test]
    fn a_title_screen_missed_does_not_carry_the_last_playthroughs_data_into_a_new_game() {
        // (#3718: with the game unable to tell the title screen, the end of a playthrough can pass unseen; a slot made
        // then is a new game's, whose data starts empty)
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        s.frame(&main, 0, Some(true), &mut j);
        s.frame(&main, 0, Some(false), &mut j);
        notes.note(Note::Written(0));
        s.frame(&main, 0, Some(false), &mut j);
        let _ = s.take_loaded(&main);
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        s.frame(&main, 0, None, &mut j); // (the title screen passes here, unseen)
        notes.note(Note::Created(1));
        s.frame(&main, 0, Some(false), &mut j);
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap(), None, "a new game's data starts empty");
        assert_eq!(s.take_loaded(&main), Some(None));
    }

    #[test]
    fn a_write_on_the_title_screen_is_not_carried_into_the_new_game() {
        // (the title screen has no playthrough: a new game started from it begins with empty data, so what a mod set
        // there, the flags included, belongs to no game; a write once the new game plays is its own and is saved)
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        s.frame(&main, 0, Some(true), &mut j); // (the title screen)
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        s.frame(&main, 0, Some(true), &mut j);
        s.frame(&main, 0, Some(false), &mut j); // (a new game)
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap(), None, "a new game's data starts empty");
        s.set(&main, "a/b", Scope::Save, "m", "2").unwrap();
        notes.note(Note::Written(0)); // (the new game's autosave)
        s.frame(&main, 0, Some(false), &mut j);
        assert_eq!(s.get(&main, "a/b", Scope::Save, "m").unwrap().as_deref(), Some("2"), "the game's own write kept");
        let saved = disk.text("/u/modstore/save/0001/slot_00/a~b.json").unwrap();
        assert!(saved.contains("\"m\":2") && !saved.contains("\"k\""), "{saved}");
    }

    #[test]
    fn a_save_asked_on_the_title_screen_keeps_none_of_its_data() {
        // (the game can ask the new game's first save while it still reports the title: the request's snapshot is of
        // the title's data, which the new game does not carry, so the save writes the new game's)
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        s.frame(&main, 0, Some(true), &mut j); // (the title screen)
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        notes.note(Note::Request); // (the new game's autosave asked, the title still reported)
        s.frame(&main, 0, Some(true), &mut j);
        s.frame(&main, 0, Some(false), &mut j); // (the new game)
        s.set(&main, "a/b", Scope::Save, "m", "2").unwrap();
        notes.note(Note::Written(0));
        s.frame(&main, 0, Some(false), &mut j);
        let saved = disk.text("/u/modstore/save/0001/slot_00/a~b.json").unwrap();
        assert!(
            saved.contains("\"m\":2") && !saved.contains("\"k\""),
            "the new game's data, none of the title's: {saved}"
        );
    }

    #[test]
    fn a_save_opened_on_the_title_screen_writes_the_new_games_data() {
        // (the new game's first save can open its file while the game still reports the title: the write has taken
        // the request's snapshot of the title's data by then, and the new game does not carry it)
        use SaveWriteKind::{Published, Staged, Started};
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        s.frame(&main, 0, Some(true), &mut j); // (the title screen)
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        notes.note(Note::Request);
        notes.note_save_write(Started, 1, 0); // (its file opened, the title still reported)
        s.frame(&main, 0, Some(true), &mut j);
        s.frame(&main, 0, Some(false), &mut j); // (the new game)
        s.set(&main, "a/b", Scope::Save, "m", "2").unwrap();
        notes.note_save_write(Staged, 1, 0);
        notes.note_save_write(Published, 1, 0);
        s.frame(&main, 0, Some(false), &mut j);
        let saved = disk.text("/u/modstore/save/0001/slot_00/a~b.json").unwrap();
        assert!(
            saved.contains("\"m\":2") && !saved.contains("\"k\""),
            "the new game's data, none of the title's: {saved}"
        );
    }

    #[test]
    fn a_save_closed_on_the_title_screen_writes_none_of_the_titles_data() {
        // (the new game's first save can open and close its file while the game still reports the title, and be
        // published only once the new game plays: the title's data it took at its close is not the new game's)
        use SaveWriteKind::{Published, Staged, Started};
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        s.frame(&main, 0, Some(true), &mut j); // (the title screen)
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        notes.note(Note::Request);
        notes.note_save_write(Started, 1, 0);
        notes.note_save_write(Staged, 1, 0); // (its file opened and closed, the title still reported)
        s.frame(&main, 0, Some(true), &mut j);
        s.frame(&main, 0, Some(false), &mut j); // (the new game)
        notes.note_save_write(Published, 1, 0);
        s.frame(&main, 0, Some(false), &mut j);
        let saved = disk.text("/u/modstore/save/0001/slot_00/a~b.json").unwrap_or_default();
        assert!(!saved.contains("\"k\""), "none of the title's data: {saved}");
    }

    #[test]
    fn a_save_published_on_the_title_screen_keeps_none_of_its_data() {
        // (the new game's first save can open, close and be published while the game still reports the title: that
        // makes the slot the game's, not a load of it, and the new game it plays still starts with empty data)
        use SaveWriteKind::{Published, Staged, Started};
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        s.frame(&main, 0, Some(true), &mut j); // (the title screen)
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        notes.note(Note::Request);
        notes.note_save_write(Started, 1, 0);
        notes.note_save_write(Staged, 1, 0);
        notes.note_save_write(Published, 1, 0); // (the whole save, the title still reported)
        s.frame(&main, 0, Some(true), &mut j);
        let _ = s.take_loaded(&main);
        s.frame(&main, 0, Some(false), &mut j); // (the new game)
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap(), None, "a new game's data starts empty");
        assert_eq!(s.take_loaded(&main), Some(None), "`save.loaded` with no slot: the data is new");
        let saved = disk.text("/u/modstore/save/0001/slot_00/a~b.json").unwrap_or_default();
        assert!(!saved.contains("\"k\""), "the slot keeps none of the title's data: {saved}");
        s.set(&main, "a/b", Scope::Save, "m", "2").unwrap();
        notes.note(Note::Request);
        notes.note_save_write(Started, 2, 0);
        notes.note_save_write(Staged, 2, 0);
        notes.note_save_write(Published, 2, 0);
        s.frame(&main, 0, Some(false), &mut j);
        let saved = disk.text("/u/modstore/save/0001/slot_00/a~b.json").unwrap();
        assert!(saved.contains("\"m\":2") && !saved.contains("\"k\""), "the new game's next save: {saved}");
    }

    #[test]
    fn a_new_game_from_the_title_screen_tells_the_mods_its_data_is_new() {
        // (`save.loaded` with no slot as the new game starts, as after a load: a mod sets its data up there)
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        s.frame(&main, 0, Some(true), &mut j); // (the title screen)
        let _ = s.take_loaded(&main); // (the title's own, taken as each frame takes it)
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        s.frame(&main, 0, Some(true), &mut j);
        assert_eq!(s.take_loaded(&main), None, "nothing new on the title");
        s.frame(&main, 0, Some(false), &mut j); // (the new game)
        assert_eq!(s.take_loaded(&main), Some(None), "the new game's data: new, with no slot");
        assert_eq!(s.take_loaded(&main), None, "once");
    }

    #[test]
    fn a_slot_loaded_from_the_title_screen_keeps_its_data() {
        // (leaving the title screen by a load: the working data is the slot's, whatever the title frames held)
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        s.frame(&main, 0, Some(false), &mut j);
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        notes.note(Note::Written(2));
        s.frame(&main, 0, Some(false), &mut j);
        s.frame(&main, 0, Some(true), &mut j); // (back to the title screen)
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap(), None);
        notes.note(Note::Read(2)); // (Continue: the file read while the title is still up)
        s.frame(&main, 0, Some(true), &mut j);
        s.frame(&main, 0, Some(false), &mut j);
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap().as_deref(), Some("1"), "the slot's data");
        assert_eq!(s.slot(&main), Some(2));
    }

    /// The host's clock and the frame's both at `t` (a note is stamped with the host's clock as it is queued).
    fn at(s: &mut Storage, main: &MainThread, j: &mut Journal, t: i64) {
        host_sys::fake::set_now(t);
        s.frame(main, t, None, j);
    }

    #[test]
    fn a_request_the_game_never_saves_is_not_a_later_saves_snapshot() {
        // (#3718: the save manager holds back the requests made shortly after a load, so their save never comes; the
        // pause menu's Save asks no request of its own, and must keep the data as it is then, not as it was at those)
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        notes.note(Note::Read(4));
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        host_sys::fake::set_now(SECOND);
        notes.note(Note::Request); // (as the map loads: held back, never written)
        at(&mut s, &main, &mut j, SECOND);
        s.set(&main, "a/b", Scope::Save, "k", "2").unwrap(); // (in play)
        at(&mut s, &main, &mut j, 60 * SECOND);
        notes.note(Note::Staged(5)); // (the pause menu's Save, a minute later)
        notes.note(Note::Written(5));
        at(&mut s, &main, &mut j, 61 * SECOND);
        let saved = disk.text("/u/modstore/save/0001/slot_05/a~b.json").unwrap();
        assert!(saved.contains("\"k\":2"), "the data as it was at the save: {saved}");
        notes.note(Note::Read(5));
        at(&mut s, &main, &mut j, 62 * SECOND);
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap().as_deref(), Some("2"), "and loaded back");
        assert_eq!(s.take_loaded(&main), Some(Some(5)));
        // (a held-back request, then a save into a slot it makes a minute later: the data as it is then, kept as the
        // playthrough's, as the request said a save was under way)
        host_sys::fake::set_now(63 * SECOND);
        notes.note(Note::Request);
        at(&mut s, &main, &mut j, 63 * SECOND);
        s.set(&main, "a/b", Scope::Save, "k", "3").unwrap();
        host_sys::fake::set_now(120 * SECOND);
        notes.note(Note::Created(8));
        notes.note(Note::Staged(8));
        notes.note(Note::Written(8));
        at(&mut s, &main, &mut j, 121 * SECOND);
        let saved = disk.text("/u/modstore/save/0001/slot_08/a~b.json").unwrap();
        assert!(saved.contains("\"k\":3"), "the data as it was at the save: {saved}");
        assert_eq!(s.get(&main, "a/b", Scope::Save, "k").unwrap().as_deref(), Some("3"), "the data kept");
        assert_eq!(s.take_loaded(&main), None, "no new playthrough told");
    }

    #[test]
    fn a_save_that_closes_in_time_keeps_its_requests_snapshot_however_late_its_notes_are_read() {
        // (the wait counts to the slot's file closing (Staged), or to the save written when no close was seen, as the
        // game did them: not to the frame that reads their notes, which can come later, or the game's close's flush)
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        notes.note(Note::Read(4));
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        notes.note(Note::Request);
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "2").unwrap(); // (after the request: not in that save)
        host_sys::fake::set_now(9 * SECOND);
        notes.note(Note::Staged(5)); // (the file closed within the wait)
        host_sys::fake::set_now(11 * SECOND);
        notes.note(Note::Written(5)); // (its Commit, past it)
        at(&mut s, &main, &mut j, 11 * SECOND); // (both read past it)
        let saved = disk.text("/u/modstore/save/0001/slot_05/a~b.json").unwrap();
        assert!(saved.contains("\"k\":1"), "the data as it was at the request: {saved}");
        // (a save with no close seen: its Written counts, and its notes read at the game's close)
        s.set(&main, "a/b", Scope::Save, "k", "3").unwrap();
        host_sys::fake::set_now(20 * SECOND);
        notes.note(Note::Request);
        at(&mut s, &main, &mut j, 20 * SECOND);
        s.set(&main, "a/b", Scope::Save, "k", "4").unwrap();
        host_sys::fake::set_now(29 * SECOND);
        notes.note(Note::Written(6));
        host_sys::fake::set_now(31 * SECOND);
        s.flush_handle().flush(SECOND, Some(&mut j));
        let saved = disk.text("/u/modstore/save/0001/slot_06/a~b.json").unwrap();
        assert!(saved.contains("\"k\":3"), "the data as it was at the request: {saved}");
    }

    #[test]
    fn the_wait_is_ten_seconds_to_the_nanosecond() {
        // (a file closed at exactly REQUEST_WAIT_NS after its request still takes the request's snapshot, as the power
        // menu's Save still counts a save committed at its WAIT_NS; one closed a nanosecond later does not)
        for (late, want) in [(0, "1"), (1, "2")] {
            host_sys::fake::reset();
            let main = MainThread::for_tests();
            let disk = Arc::new(MemDisk::new());
            let mut s = storage(&disk);
            Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
            let mut j = Journal::new();
            s.attach(&main, "a/b", Version::new(1, 0, 0));
            let notes = s.notes();
            notes.note(Note::Read(4));
            at(&mut s, &main, &mut j, 0);
            s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
            notes.note(Note::Request);
            at(&mut s, &main, &mut j, 0);
            s.set(&main, "a/b", Scope::Save, "k", "2").unwrap();
            host_sys::fake::set_now(REQUEST_WAIT_NS + late);
            notes.note(Note::Staged(5));
            notes.note(Note::Written(5));
            at(&mut s, &main, &mut j, REQUEST_WAIT_NS + late);
            let saved = disk.text("/u/modstore/save/0001/slot_05/a~b.json").unwrap();
            assert!(saved.contains(&format!("\"k\":{want}")), "closed {late} ns past the wait: {saved}");
        }
    }

    /// F13: the pause menu's Save comes with no request. Past an earlier request's wait (one the save manager held back),
    /// its file's close marks every write the undo journal has as in that save, as the save holds the game as it is
    /// then: a stopped mod's grants in it are not undone or given again. With no close seen, its commit does.
    #[test]
    fn a_save_with_no_request_holds_the_journals_writes_made_before_it() {
        use crate::call::ModId;
        use crate::journal::Write;
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        let mut j = Journal::new();
        s.watch(&main);
        let a = ModId::new("a/mod");
        let give = |j: &mut Journal, item: &str, tag| {
            j.write_item(&main, &a, Write::ItemGiven { item: item.into(), count: 1 }, 0, tag);
        };
        let notes = s.notes();
        notes.note(Note::Read(0));
        at(&mut s, &main, &mut j, 0);
        give(&mut j, "Item_Boomerang", 7);
        notes.note(Note::Request); // (held back by the save manager: no save comes)
        at(&mut s, &main, &mut j, SECOND);
        give(&mut j, "Item_Hookshot", 8);
        host_sys::fake::set_now(20 * SECOND);
        notes.note(Note::Staged(1)); // (the pause menu's Save)
        notes.note(Note::Written(1));
        at(&mut s, &main, &mut j, 20 * SECOND);
        assert_eq!((j.count(&a).saved, j.count(&a).unsaved), (2, 0), "both in the save");
        // (a save with no close seen: its commit)
        give(&mut j, "Item_Bow", 9);
        host_sys::fake::set_now(40 * SECOND);
        notes.note(Note::Written(2));
        at(&mut s, &main, &mut j, 40 * SECOND);
        assert_eq!((j.count(&a).saved, j.count(&a).unsaved), (3, 0), "the Bow in the second");
        // (a requested save keeps what was made after its request out of it)
        give(&mut j, "Item_Slingshot", 10);
        notes.note(Note::Request);
        at(&mut s, &main, &mut j, 41 * SECOND);
        give(&mut j, "Item_Ocarina", 11);
        host_sys::fake::set_now(42 * SECOND);
        notes.note(Note::Staged(3));
        notes.note(Note::Written(3));
        at(&mut s, &main, &mut j, 42 * SECOND);
        assert_eq!((j.count(&a).saved, j.count(&a).unsaved), (4, 1), "the Ocarina, after the request, is not");
        // (F14: a save with no request closes, a grant, then a request before that save's commit: the commit holds
        // what was made before its close, not the grant the newer request marked)
        host_sys::fake::set_now(60 * SECOND);
        notes.note(Note::Staged(4));
        at(&mut s, &main, &mut j, 60 * SECOND);
        give(&mut j, "Item_Lens", 12);
        host_sys::fake::set_now(61 * SECOND);
        notes.note(Note::Request); // (held back, never written)
        notes.note(Note::Written(4));
        at(&mut s, &main, &mut j, 61 * SECOND);
        assert_eq!((j.count(&a).saved, j.count(&a).unsaved), (5, 1), "the Ocarina in it, the Lens not");
    }

    #[test]
    fn an_older_saves_commit_keeps_a_newer_requests_wait() {
        // (a request while an earlier staged save waits for its Commit: that Commit is the earlier save's, and the
        // newer request's snapshot still waits for its own save for as long as any other; so do the undo journal's
        // writes (F14): a grant made after A's close stays undoable when A commits)
        use crate::call::ModId;
        use crate::journal::Write;
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        Arc::get_mut(&mut s.writer).unwrap().synchronous = true;
        let mut j = Journal::new();
        let m = ModId::new("m/mod");
        let give = |j: &mut Journal, item: &str| {
            j.write_item(&main, &m, Write::ItemGiven { item: item.into(), count: 1 }, 0, 0);
        };
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let notes = s.notes();
        notes.note(Note::Read(4));
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "1").unwrap();
        give(&mut j, "Item_Boomerang");
        notes.note(Note::Request); // (A)
        notes.note(Note::Staged(5)); // (A's file closed)
        at(&mut s, &main, &mut j, 0);
        s.set(&main, "a/b", Scope::Save, "k", "2").unwrap();
        give(&mut j, "Item_Hookshot");
        host_sys::fake::set_now(SECOND);
        notes.note(Note::Request); // (B: held back, never written)
        at(&mut s, &main, &mut j, SECOND);
        s.set(&main, "a/b", Scope::Save, "k", "3").unwrap();
        give(&mut j, "Item_Bow");
        host_sys::fake::set_now(2 * SECOND);
        notes.note(Note::Written(5)); // (A's Commit)
        at(&mut s, &main, &mut j, 2 * SECOND);
        let saved = disk.text("/u/modstore/save/0001/slot_05/a~b.json").unwrap();
        assert!(saved.contains("\"k\":1"), "A's data: {saved}");
        assert_eq!((j.count(&m).saved, j.count(&m).unsaved), (1, 2), "A holds the Boomerang alone");
        s.set(&main, "a/b", Scope::Save, "k", "4").unwrap(); // (in play)
        host_sys::fake::set_now(60 * SECOND);
        notes.note(Note::Staged(5)); // (the pause menu's Save, a minute later)
        notes.note(Note::Written(5));
        at(&mut s, &main, &mut j, 60 * SECOND);
        let saved = disk.text("/u/modstore/save/0001/slot_05/a~b.json").unwrap();
        assert!(saved.contains("\"k\":4"), "the data as it was at the save, not B's: {saved}");
        assert_eq!((j.count(&m).saved, j.count(&m).unsaved), (3, 0), "the pause menu's Save holds all three");
    }

    #[test]
    fn newer_data_is_refused_and_kept() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let text = "{\"format\":1,\"mod\":\"a/b\",\"modVersion\":\"2.0.0\",\"scope\":\"global\",\"dataVersion\":0,\"data\":{}}\n";
        disk.put("/u/modstore/global/a~b.json", text);
        disk.put("/u/modstore/profile/default/a~b.json", "not json");
        let mut s = storage(&disk);
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let e = s.set(&main, "a/b", Scope::Global, "k", "1").unwrap_err();
        assert_eq!(e.class, ErrorClass::NewerData);
        assert_eq!(e.fields, [Some("global".into()), Some("2.0.0".into())]);
        assert_eq!(disk.text("/u/modstore/global/a~b.json").as_deref(), Some(text), "never written over");
        assert!(disk.get("/u/modstore/profile/default/a~b.json.bad").is_some(), "kept aside");
        s.set(&main, "a/b", Scope::Profile, "k", "1").unwrap();
    }

    #[test]
    fn quotas_and_keys() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        assert_eq!(s.set(&main, "a/b", Scope::Save, "", "1").unwrap_err().class, ErrorClass::Argument);
        let big = format!("\"{}\"", "x".repeat(SAVE_QUOTA));
        assert_eq!(s.set(&main, "a/b", Scope::Save, "k", &big).unwrap_err().class, ErrorClass::Quota);
        assert_eq!(s.used_bytes(&main, "a/b", Scope::Save).unwrap(), 0, "nothing was changed");
    }

    #[test]
    fn save_flags() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        let m = parse(
            b"{\"id\":\"a/b\",\"name\":\"B\",\"version\":\"1.0.0\",\"permissions\":[\"storage\"],\"saveFlags\":[{\"id\":\"met\",\"kind\":\"switch\"},{\"id\":\"kills\",\"kind\":\"counter\",\"min\":2,\"max\":9}]}",
            Reader::Player,
        )
        .unwrap();
        assert_eq!(s.flag_get(&main, "a/b", &m, "kills").unwrap(), 2);
        s.flag_set(&main, "a/b", &m, "met", 1).unwrap();
        s.flag_set(&main, "a/b", &m, "kills", 5).unwrap();
        assert_eq!(s.get(&main, "a/b", Scope::Save, "").unwrap_err().class, ErrorClass::Argument, "no mod's key");
        assert!(s.keys(&main, "a/b", Scope::Save).unwrap().is_empty());
        assert_eq!(s.flag_get(&main, "a/b", &m, "kills").unwrap(), 5);
        assert_eq!(s.flag_set(&main, "a/b", &m, "met", 2).unwrap_err().class, ErrorClass::Argument);
        assert_eq!(s.flag_get(&main, "a/b", &m, "nope").unwrap_err().class, ErrorClass::UnknownName);
    }

    /// A manifest of `a/b` with `n` counters of 64-byte ids (`saveFlagsMax` as needed).
    fn many_flags(n: usize) -> ModManifest {
        let list: Vec<String> =
            (0..n).map(|i| format!("{{\"id\":\"{i:0>64}\",\"kind\":\"counter\",\"min\":-2147483648}}")).collect();
        let max = if n > crate::manifest::SAVE_FLAGS_MAX { format!(",\"saveFlagsMax\":{n}") } else { String::new() };
        let text = format!(
            "{{\"id\":\"a/b\",\"name\":\"B\",\"version\":\"1.0.0\",\"permissions\":[\"storage\"]{max},\"saveFlags\":[{}]}}",
            list.join(",")
        );
        parse(text.as_bytes(), Reader::Player).unwrap()
    }

    /// The ceiling's 1024 flags, each set to its longest value: kept, read back, and read again from the slot's
    /// file, the stored value under the 256 KB one may be.
    #[test]
    fn save_flags_up_to_the_ceiling() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        let m = many_flags(crate::manifest::SAVE_FLAGS_CEILING);
        for f in &m.save_flags {
            s.flag_set(&main, "a/b", &m, &f.id, -2_147_483_648).unwrap();
        }
        assert!(m.save_flags.iter().all(|f| s.flag_get(&main, "a/b", &m, &f.id).unwrap() == -2_147_483_648));
        let stored = s.flags_stored(&main, "a/b").unwrap();
        assert_eq!(stored.len(), 1024);
        let bytes = s.lock().stores.iter().find(|st| st.sc[2].d.map.contains_key(FLAGS_KEY)).unwrap().sc[2].d.map
            [FLAGS_KEY]
            .len();
        assert!(bytes < VALUE_BYTES / 3, "{bytes} bytes");
    }

    /// A set never stores a value past VALUE_BYTES (the slot's file would be refused as it is read again): the
    /// members no flag of the manifest's are dropped first; still past it, the set is refused and nothing changes.
    #[test]
    fn a_save_flag_set_never_stores_past_a_value_s_size() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        let m = many_flags(2);
        // (an object grown by earlier versions' flags, as a slot's file may hold it: past VALUE_BYTES with the set)
        let old: Vec<String> = (0..3400).map(|i| format!("\"old{i:0>60}\":-2147483648")).collect();
        let put = |s: &mut Storage, text: String| {
            let mut inner = s.lock();
            let k = inner.enter(&s.writer, "a/b", Scope::Save).unwrap();
            inner.stores[k].sc[2].d.put(FLAGS_KEY, Arc::from(text));
        };
        put(&mut s, format!("{{{}}}", old.join(",")));
        s.flag_set(&main, "a/b", &m, &m.save_flags[0].id, 7).unwrap();
        let stored = s.flags_stored(&main, "a/b").unwrap();
        assert_eq!(stored.len(), 1, "the undeclared members dropped: {}", stored.len());
        assert_eq!(s.flag_get(&main, "a/b", &m, &m.save_flags[0].id).unwrap(), 7);
        // (declared flags alone past it: a manifest past the ceiling, made here by hand, as no reader takes it)
        let mut big = many_flags(2);
        let one = big.save_flags[0].clone();
        big.save_flags = (0..3400).map(|i| SaveFlag { id: format!("{i:0>64}"), ..one.clone() }).collect();
        let all: Vec<String> = big.save_flags.iter().map(|f| format!("\"{}\":-214748364", f.id)).collect();
        put(&mut s, format!("{{{}}}", all.join(",")));
        let before = s.flags_stored(&main, "a/b").unwrap();
        let e = s.flag_set(&main, "a/b", &big, &big.save_flags[0].id, -2_147_483_648).unwrap_err();
        assert_eq!(e.class, ErrorClass::Quota, "{e:?}");
        assert_eq!(s.flags_stored(&main, "a/b").unwrap(), before, "nothing was changed");
    }

    /// Each set to another value is kept for `storage.save.flagChanged`, in order, with the value before; a set to the
    /// value it has (a flag never set has its default), or one refused, is not; the data becoming none (the title screen) drops what was not told.
    #[test]
    fn save_flag_changes_are_kept_until_told_and_dropped_with_the_data() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let m = parse(
            b"{\"id\":\"a/b\",\"name\":\"B\",\"version\":\"1.0.0\",\"permissions\":[\"storage\"],\"saveFlags\":[{\"id\":\"met\",\"kind\":\"switch\"},{\"id\":\"kills\",\"kind\":\"counter\",\"min\":2,\"max\":9}]}",
            Reader::Player,
        )
        .unwrap();
        // (a flag never set reads its default: a set to it is to the value it has, nothing to tell)
        s.flag_set(&main, "a/b", &m, "met", 0).unwrap();
        s.flag_set(&main, "a/b", &m, "kills", 2).unwrap();
        assert_eq!(s.take_flag_changes(&main), vec![], "a set to the default of a flag never set");
        s.flag_set(&main, "a/b", &m, "kills", 5).unwrap();
        s.flag_set(&main, "a/b", &m, "kills", 5).unwrap(); // (the value it has: nothing to tell)
        s.flag_set(&main, "a/b", &m, "met", 1).unwrap();
        assert!(s.flag_set(&main, "a/b", &m, "kills", 10).is_err()); // (refused: nothing changed)
        let change =
            |name: &str, value, previous| FlagChange { owner: "a/b".into(), name: name.into(), value, previous };
        assert_eq!(s.take_flag_changes(&main), vec![change("kills", 5, 2), change("met", 1, 0)]);
        assert_eq!(s.take_flag_changes(&main), vec![], "told once");
        s.flag_set(&main, "a/b", &m, "kills", 7).unwrap();
        s.frame(&main, 0, Some(true), &mut j);
        assert_eq!(s.take_loaded(&main), Some(None));
        assert_eq!(s.take_flag_changes(&main), vec![], "dropped with the data: `loaded` says it");
        assert_eq!(s.flag_get(&main, "a/b", &m, "kills").unwrap(), 2, "the title screen's: its default");
    }

    /// A flag set on the title screen and not told yet belongs to no game: the new game started from the title starts
    /// its data empty, so the change is dropped with it and not told there (`loaded` says the data is new), as a load
    /// drops one (with #4465's new game from the title).
    #[test]
    fn a_save_flag_change_on_the_title_screen_is_not_told_in_the_new_game() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        let mut j = Journal::new();
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let m = parse(
            b"{\"id\":\"a/b\",\"name\":\"B\",\"version\":\"1.0.0\",\"permissions\":[\"storage\"],\"saveFlags\":[{\"id\":\"met\",\"kind\":\"switch\"}]}",
            Reader::Player,
        )
        .unwrap();
        s.frame(&main, 0, Some(true), &mut j); // (the title screen)
        assert_eq!(s.take_loaded(&main), Some(None));
        s.flag_set(&main, "a/b", &m, "met", 1).unwrap();
        s.frame(&main, 0, Some(false), &mut j); // (a new game, no slot loaded)
        assert_eq!(s.take_loaded(&main), Some(None), "the new game's data is new to the mods");
        assert_eq!(s.take_flag_changes(&main), vec![], "the title's change is not told in the new game");
        assert_eq!(s.flag_get(&main, "a/b", &m, "met").unwrap(), 0, "the new game's: its default");
        s.flag_set(&main, "a/b", &m, "met", 1).unwrap();
        let told = s.take_flag_changes(&main);
        assert_eq!(told.len(), 1, "a change in the new game is told: {told:?}");
    }

    /// The changes waiting to be told are FLAG_CHANGES at most: a set that would change a value past them is refused
    /// (`LimitError`) and changes nothing, so every accepted set is told; a set to the value it has still passes (it
    /// tells nothing), and once they are told sets pass again.
    #[test]
    fn a_save_flag_set_past_the_changes_waiting_is_refused_and_every_accepted_one_told() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let disk = Arc::new(MemDisk::new());
        let mut s = storage(&disk);
        s.attach(&main, "a/b", Version::new(1, 0, 0));
        let m = parse(
            b"{\"id\":\"a/b\",\"name\":\"B\",\"version\":\"1.0.0\",\"permissions\":[\"storage\"],\"saveFlags\":[{\"id\":\"kills\",\"kind\":\"counter\",\"max\":2000}]}",
            Reader::Player,
        )
        .unwrap();
        for v in 1..=FLAG_CHANGES as i64 {
            s.flag_set(&main, "a/b", &m, "kills", v).unwrap();
        }
        let e = s.flag_set(&main, "a/b", &m, "kills", 1999).unwrap_err();
        assert_eq!(e.class, ErrorClass::Limit, "{e:?}");
        assert_eq!(s.flag_get(&main, "a/b", &m, "kills").unwrap(), FLAG_CHANGES as i64, "nothing changed");
        s.flag_set(&main, "a/b", &m, "kills", FLAG_CHANGES as i64).unwrap(); // (its value: nothing to tell)
        let told = s.take_flag_changes(&main);
        assert_eq!(told.len(), FLAG_CHANGES);
        assert_eq!((told[0].value, told[0].previous), (1, 0), "none dropped: the first is told");
        assert_eq!(told.last().map(|c| c.value), Some(FLAG_CHANGES as i64));
        s.flag_set(&main, "a/b", &m, "kills", 1999).unwrap();
        assert_eq!(s.take_flag_changes(&main).len(), 1);
    }

    /// A mod reaches another's shared save flags when one names the other in its dependencies, either way, of any
    /// kind but incompatible.
    #[test]
    fn mods_are_joined_by_a_dependency_either_way_never_an_incompatible_one() {
        let m = |id: &str, deps: &str| {
            let text = format!("{{\"id\":\"{id}\",\"name\":\"X\",\"version\":\"1.0.0\",\"dependencies\":[{deps}]}}");
            parse(text.as_bytes(), Reader::Player).unwrap()
        };
        let owner = m("a/owner", "\"a/sys >= 1.0\"");
        assert!(flags_joined(&owner, &m("a/sys", "")), "a mod the owner depends on");
        assert!(flags_joined(&owner, &m("a/user", "\"? a/owner\"")), "a mod that depends on the owner (optional too)");
        assert!(flags_joined(&owner, &m("a/late", "\"~ a/owner\"")), "unordered");
        assert!(!flags_joined(&owner, &m("a/far", "")), "no dependency");
        assert!(!flags_joined(&owner, &m("a/foe", "\"! a/owner\"")), "incompatible");
        assert!(!flags_joined(&m("a/owner", "\"! a/foe\""), &m("a/foe", "")), "incompatible, the other way");
    }

    #[test]
    fn slots_and_names() {
        assert_eq!(slot_of("slot_03/progress.sav", true), Some(3));
        assert_eq!(slot_of("\\slot_99\\PROGRESS.SAV", true), Some(99));
        assert_eq!(slot_of("SLOT_04/PROGRESS.SAV", true), Some(4));
        assert_eq!(slot_of("Slot_04", false), Some(4));
        assert_eq!(slot_of("slot_100/progress.sav", true), None);
        assert_eq!(slot_of("slot_07/", false), Some(7));
        assert_eq!(slot_of("slot_07/x", false), None);
        // (a device's name is the part before the first '.': "con.x~y.json" opens CON on Windows, "con~x.json" does not)
        assert_eq!(file_name("con.x/y"), "_con.x~y.json");
        assert_eq!(file_name("lpt1.a/b"), "_lpt1.a~b.json");
        assert_eq!(file_name("con/x"), "con~x.json");
        assert_eq!(file_name("a/b"), "a~b.json");
    }
}
