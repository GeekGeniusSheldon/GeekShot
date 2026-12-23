//! The game's items: what Link takes and checks, and the one way the game side gives him an item. The mods'
//! `items` namespace and the Debug tab's Inventory page come here.
//!
//! What is known of the game's item path, and how (spike S2 of the Modding API plan): docs/dev/reference/items.md. In
//! short:
//!
//! - every item that reaches the pouch passes through the pouch's add: name, count and the game's own reason (a
//!   number, which [`Reason::of_game`] maps to Longshot's). Two hook sites watch it (items.pouchAdd at its entry,
//!   items.pouchAdded at its return, which says whether the add happened). They are reached on the game's threads:
//!   each add is recorded here and handed over at the next [`poll`];
//! - songs are not pouch contents: the game keeps them as `IsGet.<actor>` Bool flags, read here at each poll
//!   ([`crate::songs`] says which songs there are);
//! - a checked place (a heart taken, a collectible) is a Bool64bitKey flag named by the placement's 64-bit id. The
//!   game's setter was not found, so the container is compared with its copy from the last poll: each flag that went
//!   from 0 to 1 is a check;
//! - a chest opened is not: the game keeps it in a Bool of its own, `IsTreasureBoxOpen.<its id, in decimal>`
//!   ([`flags::chest_flag`]), and its Bool64bitKey entry stays 0. The places that have such a Bool are the chests:
//!   each one's Bool is read at each poll, and one gone from 0 to 1 while Link plays or is in an event is a check
//!   ([`crate::state::in_play`]). A save's load writes them after save.load, before Link plays again, and a map's
//!   load may: their values are taken as they are then, a reset told when one changed. While Link reads as stopped
//!   otherwise (the pause menu, a long frame) nothing is read, and an opening then is told once he plays;
//! - a save loaded puts the flags back as that save had them: a lasting flag (one the game never resets by itself)
//!   going from 1 to 0, or the container itself replaced, says so ([`Sink::reloaded`]).
//!
//! Nothing here runs with nothing watching: no site is on and no flag is read until [`watch`] turns it on.
//!
//! The dungeon items (`Item_Dungeon_<Map|Compass|BossKey|SmallKey>_<dungeon>`) are no pouch contents either: the game
//! keeps them in its `DungeonInfo.<dungeon>` flags, which give, held and take read and write.

use core::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering};
use std::cell::RefCell;
use std::sync::{Mutex, OnceLock};

use game_sites::chain::{self, Handler};
use game_sites::{MainCell, MainThread, SiteCx, SiteId};
use guest::GuestCtx;

use crate::call::{self, Caller, OwnThread};
use crate::flags::{self, FlagKind, GameData};
use crate::layout::flags as flag_layout;
use crate::layout::items as layout;
use crate::locations::Location;
use crate::lock;
use crate::mem;
use crate::rewards::guest_text;

// ---- the reasons ----

/// Why an item arrived, in Longshot's own words and order (the schema's `ItemReason`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Reason {
    /// Picked up.
    PickedUp,
    /// Bought in a shop.
    Bought,
    /// Sold.
    Sold,
    /// Borrowed.
    Borrowed,
    /// Used.
    Used,
    /// Put back.
    PutBack,
    /// Broke.
    Broke,
    /// Given by an event.
    Event,
    /// Given by a script (the Debug tab's and the mods' gives).
    Script,
    /// Given by a sequence.
    Sequence,
    /// A museum's trade.
    MuseumTrade,
    /// A museum's return.
    MuseumReturn,
    /// A song learned: Longshot's own (a flag, not the pouch).
    Learned,
    /// A number the game gave that the table has not.
    Unknown,
}

/// The game's reason numbers (the number the pouch's add is given in w4), each mapped to Longshot's: keyed by the
/// game's number, listed in Longshot's order (docs/dev/reference/items.md says which source gives which).
const REASONS: [(u32, Reason); 12] = [
    (0, Reason::PickedUp),
    (5, Reason::Bought),
    (4, Reason::Sold),
    (6, Reason::Borrowed),
    (1, Reason::Used),
    (2, Reason::PutBack),
    (3, Reason::Broke),
    (7, Reason::Event),
    (9, Reason::Script),
    (8, Reason::Sequence),
    (10, Reason::MuseumTrade),
    (11, Reason::MuseumReturn),
];

impl Reason {
    /// The reason of the game's reason number, [`Reason::Unknown`] for one the table has not (`game_item_reason_of`).
    #[must_use]
    pub fn of_game(game: u32) -> Self {
        REASONS.iter().find(|(g, _)| *g == game).map_or(Reason::Unknown, |(_, r)| *r)
    }

    /// The game's number of the reason, `None` for [`Reason::Learned`] and [`Reason::Unknown`]
    /// (`game_item_reason_value`).
    #[must_use]
    pub fn game_value(self) -> Option<u32> {
        REASONS.iter().find(|(_, r)| *r == self).map(|(g, _)| *g)
    }

    /// Its number in the C's `GAME_ITEM_*` (the schema's order).
    #[must_use]
    pub fn index(self) -> usize {
        self as usize
    }
}

/// The game's number of a reason (`game_item_reason_value`).
#[must_use]
pub fn reason_value(reason: Reason) -> Option<u32> {
    reason.game_value()
}

/// An item name as the game names its actors: 1 to 63 of `[A-Za-z0-9_]` (`game_item_name_ok`).
#[must_use]
pub fn name_ok(name: &str) -> bool {
    !name.is_empty() && name.len() < layout::ITEM_CAP && name.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_')
}

// ---- what the service reports ----

/// An item that reached Link (the C's `GameItemGrant`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Grant {
    /// The actor's name ("Item_Bomb"), "" when unreadable.
    pub item: String,
    /// How many were added.
    pub count: i32,
    /// Why.
    pub reason: Reason,
    /// 0: the game's own; else the tag [`give`] was given.
    pub tag: u32,
    /// Its place relative to the game's save observations, sampled when the add began.
    pub observed_at: u64,
}

/// A place checked (the C's `GameItemCheck`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Check {
    /// The map at the poll (`Sequence_CurrentBanc`), "" when unreadable.
    pub map: String,
    /// The placement's 64-bit id.
    pub id: u64,
    /// The game resets the flag by itself later (its entry's reset kind is not 0).
    pub resets: bool,
}

/// What a [`poll`] reports to, in this order: the save asked for, the checks, a reload, the adds.
pub trait Sink {
    /// A place was checked.
    fn checked(&mut self, check: &Check) {
        let _ = check;
    }

    /// The placement baseline was replaced without emitting individual checks.
    fn checks_reset(&mut self) {}

    /// An item reached Link.
    fn granted(&mut self, grant: &Grant) {
        let _ = grant;
    }

    /// A save was loaded: the flags went back; checks were taken anew, none reported. `certain`: the game's
    /// save.load was reached; `false` when only the flags said so (a lasting flag back to 0, the container replaced,
    /// a song forgotten), which the game's own give of an item can do too.
    fn reloaded(&mut self, certain: bool) {
        let _ = certain;
    }

    /// The game was asked to save since the last poll (and did not drop the request).
    fn saved(&mut self) {}
}

/// What this build provides.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Features {
    /// Checks: the Bool64bitKey container and the chests' Bools (the game's flags).
    pub checked: bool,
    /// Items reaching the inventory: the pouch's add is in this build.
    pub granted: bool,
    /// [`give`]: OneShotAddOrRemovePouchContent.
    pub give: bool,
    /// [`held`]: the pouch's count.
    pub held: bool,
    /// [`show`]: the pickup window's event action and its screen's look-up, beside [`give`]'s.
    pub show: bool,
}

/// What this build provides (`game_items_features`).
#[must_use]
pub fn features() -> Features {
    Features {
        checked: true,
        granted: Location::items_pouchAdd.func().is_some(),
        give: Location::items_addOrRemove.func().is_some(),
        held: Location::items_pouchCount.func().is_some(),
        show: Location::items_addOrRemove.func().is_some()
            && Location::items_pickUpWindow.func().is_some()
            && Location::items_uiScreen.func().is_some()
            && Location::saves_screenMgrRef.addr() != 0,
    }
}

/// Why a give or a take did not happen.
#[derive(Debug, Clone, Copy, PartialEq, Eq, thiserror::Error)]
pub enum GiveError {
    /// Not now: the pouch or the flags are not ready, or no guest thread. Try at a later frame.
    #[error("the game cannot take or give an item now")]
    NotNow,
    /// Refused: no such item, a count out of 1 to 999, or this build cannot.
    #[error("no such item, or this build cannot give it")]
    Refused,
}

impl GiveError {
    /// A stable number for the error: 1 not now, 2 refused.
    #[must_use]
    pub fn code(&self) -> u32 {
        match self {
            GiveError::NotNow => 1,
            GiveError::Refused => 2,
        }
    }
}

/// What a give or a take moved, as far as its action knows: the game's count shows a pouch content's change (and a
/// flag's, a song's or a dungeon item's) only from its next update, so what the update shows is for the undo journal
/// to read then (`shown` is what it compares with).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Moved {
    /// The item that changed: the one asked, or for a give the one the game's add added in its place (a gift,
    /// rewards.gift, changes the name inside the action).
    pub item: String,
    /// How many the action is known to have moved, at most: a give what its add was asked to add (ammunition cut to
    /// what fits below the most Link can hold, as the add cuts it), else what was asked while the add is not watched; a
    /// take what was held, at most what was asked. 0 when nothing moved (a song known already, a small key count at its
    /// most, none held).
    pub count: i32,
    /// The item's count as the game showed it at the action, before the update that shows the change (`None`: not
    /// known).
    pub shown: Option<i32>,
}

impl Moved {
    fn of(item: &str, count: i32, shown: Option<i32>) -> Self {
        Self { item: item.to_owned(), count, shown }
    }
}

/// What a give did.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Given {
    /// The game took it: what it moved (a count of 0 when he had it already: a song known, a dungeon item held, a
    /// small key count at its most). What the undo journal keeps, so that a stop takes back only what the grant added.
    Taken(Moved),
    /// Nothing was added.
    Full {
        /// `Some`: the ammunition the pouch had no room for, the give's own or the one a gift gives in its place
        /// ([`crate::rewards::gift_instead`]). Its count and most were read ([`pouch_max`]) before the give's action,
        /// which is not run. The items service lets it wait for room with no table asked (the game has it). `None`: the
        /// action ran and reached no add of the give's (seen only while the service watches, its add site on): in the
        /// game, a name it has no pouch content of; in a fake game, an add never reached (`setNoRoom`) too. The items
        /// service tells those apart by the give's name's `PouchActorInfo` row.
        no_room: Option<String>,
    },
}

// ---- the songs ----

/// The songs the player's game has, and their `IsGet.<actor>` flags' hashes.
#[derive(Debug, Clone, Default)]
pub struct Songs {
    names: Vec<String>,
    flags: Vec<u32>,
}

impl Songs {
    /// The songs of these names (at most [`crate::layout::songs::SONGS_MAX`]).
    #[must_use]
    pub fn new(mut names: Vec<String>) -> Self {
        names.truncate(crate::layout::songs::SONGS_MAX);
        let flags = names.iter().map(|n| flags::hash(format!("IsGet.{n}").as_bytes())).collect();
        Self { names, flags }
    }

    /// The song of that name's index.
    #[must_use]
    pub fn of(&self, name: &str) -> Option<usize> {
        self.names.iter().position(|n| n == name)
    }

    /// How many there are.
    #[must_use]
    pub fn len(&self) -> usize {
        self.names.len()
    }

    /// Whether there are none.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.names.is_empty()
    }
}

/// The songs, read from the player's RomFS at their first use, once it is ready.
fn songs() -> &'static Songs {
    static SONGS: OnceLock<Songs> = OnceLock::new();
    static NONE: Songs = Songs { names: Vec::new(), flags: Vec::new() };
    if let Some(s) = SONGS.get() {
        return s;
    }
    if !host_sys::romfs::ready() {
        return &NONE;
    }
    SONGS.get_or_init(|| Songs::new(crate::songs::names()))
}

// ---- the dungeon items ----

/// A dungeon item's kind.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum DungeonKind {
    /// The map (a Bool).
    Map,
    /// The compass (a Bool).
    Compass,
    /// The boss key (a Bool).
    BossKey,
    /// Small keys: the counts held now and got ever (Ints).
    SmallKey,
}

/// Each kind's word in the item's name, and its member's flag in `DungeonInfo.<dungeon>`.
const DUNGEON_KINDS: [(DungeonKind, &str, &str); 4] = [
    (DungeonKind::Map, "Map", "IsGetMap"),
    (DungeonKind::Compass, "Compass", "IsGetCompass"),
    (DungeonKind::BossKey, "BossKey", "IsGetBossKey"),
    (DungeonKind::SmallKey, "SmallKey", "SmallKeyNum"),
];

impl DungeonKind {
    /// The game's own actor of the kind (`Item_Dungeon_SmallKey`): the item a dungeon's chest of the kind makes,
    /// which names no dungeon. Its give counts for the dungeon the player is in, and outside one for none.
    #[must_use]
    pub const fn actor(self) -> &'static str {
        match self {
            DungeonKind::Map => "Item_Dungeon_Map",
            DungeonKind::Compass => "Item_Dungeon_Compass",
            DungeonKind::BossKey => "Item_Dungeon_BossKey",
            DungeonKind::SmallKey => "Item_Dungeon_SmallKey",
        }
    }

    /// The kind whose game's own actor ([`actor`](Self::actor)) is `name`, `None` for any other name.
    #[must_use]
    pub fn of_actor(name: &[u8]) -> Option<Self> {
        DUNGEON_KINDS.iter().map(|(k, ..)| *k).find(|k| k.actor().as_bytes() == name)
    }
}

/// A dungeon item: its kind, its member's flag, and (small keys) the count ever got's flag.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Dungeon {
    kind: DungeonKind,
    flag: u32,
    total: u32,
}

/// `Item_Dungeon_<kind>_<dungeon>`: the item's flags (the queries QueryDungeonIsGetMap and the like read them for the
/// current scene's dungeon; the event actions OneShotDungeonGet* set them). Which dungeons there are is the player's
/// game's: a name whose flag the game has not is no item of its (the give, the take and the count find no flag).
fn dungeon(name: &str) -> Option<Dungeon> {
    let rest = name.strip_prefix("Item_Dungeon_")?;
    for (kind, word, member) in DUNGEON_KINDS {
        let Some(d) = rest.strip_prefix(word).and_then(|r| r.strip_prefix('_')) else { continue };
        // (the dungeon's name: a word of letters and digits)
        if !(1..=40).contains(&d.len()) || !d.bytes().all(|b| b.is_ascii_alphanumeric()) {
            return None;
        }
        let flag = flags::hash(format!("DungeonInfo.{d}.{member}").as_bytes());
        let total = flags::hash(format!("DungeonInfo.{d}.SmallKeyTotalNum").as_bytes());
        return Some(Dungeon { kind, flag, total });
    }
    None
}

/// Whether the name is a dungeon item (`game_items_dungeon_item`).
#[must_use]
pub fn dungeon_item(name: &str) -> bool {
    dungeon(name).is_some()
}

/// The kind of a dungeon item by Longshot's name (`Item_Dungeon_SmallKey_ForestTemple`), `None` for any other name.
#[must_use]
pub fn dungeon_kind(name: &str) -> Option<DungeonKind> {
    dungeon(name).map(|d| d.kind)
}

/// Whether the player's game has the flag of a dungeon item by Longshot's name (a name of no dungeon of its, as
/// `Item_Dungeon_SmallKey_ForestTempl`, has none): `None` for a name that is no dungeon item, or while the game has no
/// game data to ask.
#[must_use]
pub fn dungeon_known(name: &str) -> Option<bool> {
    let d = dungeon(name)?;
    let mgr = GameData::current()?;
    let kind = if d.kind == DungeonKind::SmallKey { FlagKind::Int } else { FlagKind::Bool };
    Some(mgr.number(kind, d.flag).is_some())
}

/// Gives Link `count` of a dungeon item by Longshot's name (small keys; a map, compass or Boss Key is one), on a
/// hook's guest thread (`caller` its context): the item an event gave as the game's own item of its kind, counted for
/// the dungeon the name says. Reported to the next poll as an event's give. `Ok` with how many changed (0: held
/// already).
pub fn give_dungeon(caller: &mut impl Caller, name: &str, count: i32) -> Result<i32, GiveError> {
    let d = dungeon(name).ok_or(GiveError::Refused)?;
    if !(1..=layout::COUNT_MAX).contains(&count) {
        return Err(GiveError::Refused);
    }
    dungeon_change(caller, d, name, count, 0, Reason::Event, false)
}

/// A dungeon's item by Longshot's name a gift (rewards.giftCount) gave on this thread: when [`give`]'s action is running
/// here, the give is that item's (`moved`: what moved, and its count shown before), not the game's own item of its
/// kind the action adds, which counts for no dungeon outside one. So the grant reports it, and the undo journal keeps
/// it to take back.
pub(crate) fn gift_dungeon_given(moved: Moved) {
    ADDS.with_borrow_mut(|a| {
        if a.giving {
            a.dungeon = Some(moved);
        }
    });
}

// ---- what the sites record (on the game's threads) ----

/// The adds since the last poll, in their order: the sites push under the lock (no call), the poll takes them all.
struct Recorded {
    grants: Vec<Grant>,
    /// Adds past [`layout::RECORDED_MAX`] since the last poll.
    dropped: u32,
}

static RECORDED: Mutex<Recorded> = Mutex::new(Recorded { grants: Vec::new(), dropped: 0 });
/// Odd epochs have active hooks. Each start or stop invalidates in-flight records from other epochs.
static WATCH_EPOCH: AtomicU32 = AtomicU32::new(0);
/// save.load reached, and save requests let through (counters, any thread).
static LOADS: AtomicU32 = AtomicU32::new(0);
static SAVES: AtomicU32 = AtomicU32::new(0);
/// The observations' counter ([`observation`]).
static OBSERVATIONS: AtomicU64 = AtomicU64::new(0);

/// Order an item add or save note relative to the other observations from the game's threads.
#[must_use]
pub fn observation() -> u64 {
    OBSERVATIONS.fetch_add(1, Ordering::Relaxed) + 1
}

fn record(g: Grant, epoch: u32) {
    let mut r = lock(&RECORDED);
    if epoch & 1 == 0 || WATCH_EPOCH.load(Ordering::Acquire) != epoch {
        return;
    }
    if r.grants.len() < layout::RECORDED_MAX {
        r.grants.push(g);
    } else {
        r.dropped += 1;
    }
}

/// Each thread's adds under way (the add calls itself for a wallet's or a quiver's growth): the entry pushes, the
/// return pops. Each add open is kept with whether [`give`] made it (its action called on this thread).
#[derive(Default)]
struct Adds {
    epoch: u32,
    open: Vec<(Grant, bool)>,
    depth: usize,
    /// [`give`]'s tag while it calls the game on this thread.
    tag: u32,
    /// [`give`] calls the game on this thread (with a tag or without: the journal's undo gives with none).
    giving: bool,
    /// An add of the give's happened (the pouch took it; a full one takes nothing).
    added: bool,
    /// The give's outermost add that added: its item (a gift's, when rewards.gift changed the name) and its count (the
    /// add site's: what it was asked to add), read where the game adds, since the pouch's count shows the add only
    /// from its next update.
    added_item: Option<String>,
    added_count: i32,
    /// A dungeon's item by Longshot's name a gift gave inside the give's action (rewards.giftCount,
    /// [`gift_dungeon_given`]): what the give gave, in place of the game's own item its add added.
    dungeon: Option<Moved>,
}

thread_local! {
    static ADDS: RefCell<Adds> = RefCell::new(Adds::default());
}

/// items.pouchAdd, the add's entry: x1 the name's string, w3 the count, w4 the game's reason.
fn site_add(g: &mut GuestCtx<'_>, epoch: u32) {
    let text = mem::read::<u64>(g.x(1), 0).unwrap_or(0);
    let item = String::from_utf8_lossy(&guest_text(text, layout::ITEM_CAP - 1)).into_owned();
    let count = g.w(3) as i32;
    let reason = Reason::of_game(g.w(4));
    ADDS.with_borrow_mut(|a| {
        if a.epoch != epoch {
            a.epoch = epoch;
            a.depth = 0;
            a.open.clear();
        }
        let d = a.depth;
        a.depth += 1;
        // (deeper than the game goes: counted, not recorded)
        if d < layout::ADD_DEPTH {
            a.open.truncate(d);
            a.open.push((Grant { item, count, reason, tag: a.tag, observed_at: observation() }, a.giving));
        }
    });
}

/// items.pouchAdded, the add's return: w0 bit 0 whether it added.
fn site_added(g: &mut GuestCtx<'_>, epoch: u32) {
    let added = g.x(0) & 1 != 0;
    let done = ADDS.with_borrow_mut(|a| {
        // (the site was turned on during this add: its entry was not seen)
        if a.epoch != epoch || a.depth == 0 {
            return None;
        }
        a.depth -= 1;
        let (open, ours) = a.open.get(a.depth)?.clone();
        if added && ours && a.giving {
            a.added = true;
            // (a wallet's or a quiver's growth adds inside the add: counted once, by the outermost)
            if a.depth == 0 {
                a.added_count = a.added_count.saturating_add(open.count.max(0));
                a.added_item.get_or_insert_with(|| open.item.clone());
            }
        }
        Some(open)
    });
    if let Some(open) = done
        && added
        && open.count > 0
        && !open.item.is_empty()
    {
        record(open, epoch);
    }
}

/// The items.pouchAdd site's callback (on while the items are watched).
pub(crate) fn on_items_pouch_add(cx: &mut SiteCx<'_, '_>) -> i32 {
    let epoch = WATCH_EPOCH.load(Ordering::Acquire);
    if epoch & 1 != 0 {
        site_add(cx.guest(), epoch);
    }
    0
}

/// The items.pouchAdded site's callback (on while the items are watched).
pub(crate) fn on_items_pouch_added(cx: &mut SiteCx<'_, '_>) -> i32 {
    let epoch = WATCH_EPOCH.load(Ordering::Acquire);
    if epoch & 1 != 0 {
        site_added(cx.guest(), epoch);
    }
    0
}

/// The save.load site's callback (on while the items are watched): the game's flags are about to be the save's.
pub(crate) fn on_save_load(_cx: &mut SiteCx<'_, '_>) -> i32 {
    LOADS.fetch_add(1, Ordering::Release);
    0
}

/// The save trace's note of a save request it let through (`game_items_note_save`: the save.request site's callback
/// calls it). Any thread.
pub fn note_save() {
    if watching() {
        SAVES.fetch_add(1, Ordering::Release);
    }
}

// ---- the flags the Progress pages' edits change ----

/// A flag an edit ([`crate::edits`]) changes, as the watch knows it: a place (a Bool64bitKey entry) or a Bool (a chest's,
/// a song's).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum Edited {
    /// A place, by its id.
    Place(u64),
    /// A Bool, by its name's hash.
    Switch(u32),
}

/// The polls in play an edit's change is waited for: the game takes a Bool at its next update. (A flag set and cleared
/// between two polls is never seen changed: until then, the player's own change of it would be taken for the edit's.)
const EDITED_POLLS: u8 = 10;

/// The edits' changes not seen yet, oldest first: the flag, whether set or cleared, and the polls left to it.
static EDITED: Mutex<Vec<(Edited, bool, u8)>> = Mutex::new(Vec::new());

/// An edit is about to set (`on`) or clear `at` (told before the write, so a poll that sees the write knows it). The
/// watch then takes that change, once, as it is: not as the player's check, nor, going back to 0, as a save loaded, which
/// would give the mods' grants again ([`Scan`], [`Chests::compare`], the songs). Nothing while the items are not watched.
pub(crate) fn note_edit(at: Edited, on: bool) {
    if !watching() {
        return;
    }
    let mut e = lock(&EDITED);
    // (one change told twice, as a song's is by its gift and by its switch)
    if let Some(last) = e.iter_mut().rfind(|(a, ..)| *a == at).filter(|(_, o, _)| *o == on) {
        last.2 = EDITED_POLLS;
        return;
    }
    e.push((at, on, EDITED_POLLS));
}

/// Whether `at`, seen set (`on`) or cleared since the last poll, was an edit's doing ([`note_edit`]). That change and
/// those of `at` before it are then done with: the next one (the player opens the chest an edit shut) is the player's.
fn edited(at: Edited, on: bool) -> bool {
    let mut e = lock(&EDITED);
    let Some(seen) = e.iter().position(|&(a, o, _)| a == at && o == on) else { return false };
    let mut i = 0;
    e.retain(|(a, ..)| {
        i += 1;
        *a != at || i > seen + 1
    });
    true
}

/// A poll in play done: the changes' time a poll shorter.
fn edits_aged() {
    lock(&EDITED).retain_mut(|(_, _, polls)| {
        *polls -= 1;
        *polls > 0
    });
}

// ---- the checks: the Bool64bitKey container compared with its copy ----

/// What one pass of a [`Scan`] found.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ScanOutcome {
    /// The first pass: the copy taken, nothing reported.
    First,
    /// A reload: the copy taken anew, nothing reported (a lasting entry back to 0, another container, another count,
    /// another id in a place, or more than [`layout::SCAN_MAX`] checks at once).
    Reloaded,
    /// Compared: each entry that went from 0 to 1 was reported.
    Compared,
}

/// The Bool64bitKey container as the last poll saw it.
#[derive(Debug, Default)]
pub struct Scan {
    /// The container's entries' guest address, and their bytes as last copied (16 each: the id at +0, the value at
    /// +12, the reset kind at +15).
    last: Option<(u64, Vec<u8>)>,
}

impl Scan {
    /// A scan with no copy yet.
    #[must_use]
    pub const fn new() -> Self {
        Self { last: None }
    }

    /// Drops the copy: the next pass is a first.
    pub fn drop_copy(&mut self) {
        self.last = None;
    }

    /// How many entries went from 0 to 1 against the copy, `None` when it is a reload.
    fn ups(copy: &[u8], now: &[u8]) -> Option<u32> {
        let stride = flag_layout::BOOL64_STRIDE as usize;
        let value = flag_layout::BOOL64_VALUE as usize;
        let mut ups = 0;
        for (a, b) in copy.chunks_exact(stride).zip(now.chunks_exact(stride)) {
            // (another id in the place: the container was written anew)
            if a[..8] != b[..8] && !Self::fake_filled(&a[..8]) {
                return None;
            }
            let (was, is) = (a[value] != 0, b[value] != 0);
            // (a lasting flag back to 0: only a save loaded does that)
            if was && !is && b[layout::BOOL64_RESETS] == 0 {
                return None;
            }
            ups += u32::from(!was && is);
        }
        Some(ups)
    }

    /// Whether an entry's id was empty and the fake game filled it. The game's container holds every place from the
    /// save's load; the fake game (`modtool mod test`) adds a place's entry when a test first checks it, so an empty
    /// id taking one is not a container written anew there. Never true in the game's build.
    fn fake_filled(was_id: &[u8]) -> bool {
        cfg!(feature = "fake") && was_id.iter().all(|&b| b == 0)
    }

    /// Each entry that went from 0 to 1, to `checked`.
    fn report(copy: &[u8], now: &[u8], map: &str, checked: &mut dyn FnMut(Check)) {
        let stride = flag_layout::BOOL64_STRIDE as usize;
        let value = flag_layout::BOOL64_VALUE as usize;
        for (a, b) in copy.chunks_exact(stride).zip(now.chunks_exact(stride)) {
            if a[value] != 0 || b[value] == 0 {
                continue;
            }
            let mut id = [0u8; 8];
            id.copy_from_slice(&b[..8]);
            checked(Check { map: map.to_owned(), id: u64::from_le_bytes(id), resets: b[layout::BOOL64_RESETS] != 0 });
        }
    }

    /// The entries an edit changed (`edited`, by the place's id and whether it is set now) taken into the copy as they
    /// are now, before [`pass`](Self::pass) compares: whether there was one.
    fn adopt(&mut self, entries: u64, now: &[u8], edited: impl Fn(u64, bool) -> bool) -> bool {
        let Some((at, copy)) = &mut self.last else { return false };
        if *at != entries || copy.len() != now.len() {
            return false;
        }
        let stride = flag_layout::BOOL64_STRIDE as usize;
        let value = flag_layout::BOOL64_VALUE as usize;
        let mut any = false;
        for (a, b) in copy.chunks_exact_mut(stride).zip(now.chunks_exact(stride)) {
            if a[value] == b[value] || a[..8] != b[..8] {
                continue;
            }
            let mut id = [0u8; 8];
            id.copy_from_slice(&b[..8]);
            if edited(u64::from_le_bytes(id), b[value] != 0) {
                a[value] = b[value];
                any = true;
            }
        }
        any
    }

    /// One pass over the entries now at `now` (the container's guest address `entries`) against the copy, each
    /// 0 to 1 to `checked` (with `map`) (`game_items_scan`). The copy is `now` afterwards.
    pub fn pass(&mut self, entries: u64, now: &[u8], map: &str, checked: &mut dyn FnMut(Check)) -> ScanOutcome {
        let outcome = match &self.last {
            None => ScanOutcome::First,
            // (another container, or another size: a save's)
            Some((at, copy)) if *at != entries || copy.len() != now.len() => ScanOutcome::Reloaded,
            Some((_, copy)) => match Self::ups(copy, now) {
                // (a save loaded on top of one with fewer done: not the player's doing)
                None => ScanOutcome::Reloaded,
                Some(ups) if ups > layout::SCAN_MAX => ScanOutcome::Reloaded,
                Some(ups) => {
                    if ups > 0 {
                        Self::report(copy, now, map, checked);
                    }
                    ScanOutcome::Compared
                }
            },
        };
        self.last = Some((entries, now.to_vec()));
        outcome
    }
}

// ---- the chests: each its own Bool, IsTreasureBoxOpen.<id> ----

/// One of the game's chests: its placement's id, its Bool's value byte (guest address; `None` while the Bool
/// container does not name it: not read then), whether its Bool64bitKey entry resets, and its value at the last pass.
#[derive(Debug, Clone, Copy)]
struct Chest {
    id: u64,
    at: Option<u64>,
    resets: bool,
    was: bool,
}

/// What a chests' list was made from: the Bool64bitKey container (its entries' address and size) and the Bool
/// container's header. Another of either (a save loaded, a table grown) makes the list anew.
type ChestsFrom = (u64, usize, Option<flags::FlagTable>);

/// The game's chests: a chest's opening sets its own Bool ([`flags::chest_flag`]), never its Bool64bitKey entry, so
/// the container's compare ([`Scan`]) does not see it. Which places are chests is read from the game itself: each
/// Bool64bitKey entry (the save's places) whose id names such a Bool, once for each container and at each load (a
/// millisecond or so), then one byte read for each chest a pass.
#[derive(Debug, Default)]
struct Chests {
    from: Option<ChestsFrom>,
    list: Vec<Chest>,
    /// A load was seen (a save's, the container replaced, a bulk change, the watch turned on while Link does not
    /// play) and Link has not played since: the chests' Bools the game writes meanwhile are the load's, taken as they
    /// are ([`Chests::take`]).
    settling: bool,
}

impl Chests {
    const fn new() -> Self {
        Self { from: None, list: Vec::new(), settling: false }
    }

    /// A chest's Bool now (its low bit), `None` when unreadable, or not named by the Bool container now.
    fn read(at: Option<u64>) -> Option<bool> {
        mem::read::<u8>(at?, 0).map(|v| v & 1 != 0)
    }

    /// The list for the containers now, from the Bool64bitKey entries `now` (at `entries`). `load`: made anew (the
    /// container rewritten, even in place, or a save's load), each value read as it is, and the load's values taken
    /// until Link plays ([`settling`](Self::settling)). Else made anew only when the containers are not the ones it
    /// was made from (a Bool table grown, or not read), each chest keeping its last value, so an opening in that frame
    /// is still compared. A chest whose Bool is not found then (the Bool container's header not read for a poll) stays
    /// in the list with its last value and no address: not read, and compared once its Bool is found again.
    ///
    /// Whether a chest with no last value was read open outside a load (the Bool table was not read at the load, or
    /// the Bool is new): its opening was not seen, so a tracker reads its places again.
    fn follow(&mut self, mgr: GameData, entries: u64, now: &[u8], load: bool) -> bool {
        let from = (entries, now.len(), mgr.table(FlagKind::Bool));
        if load {
            self.settling = true;
        } else if self.from == Some(from) {
            return false;
        }
        let t0 = host_sys::time::now_ns();
        let kept: std::collections::HashMap<u64, bool> =
            if load { Default::default() } else { self.list.iter().map(|c| (c.id, c.was)).collect() };
        self.list.clear();
        let mut adopted = false;
        let stride = flag_layout::BOOL64_STRIDE as usize;
        let value = FlagKind::Bool.container().value;
        for e in now.chunks_exact(stride) {
            let mut id = [0u8; 8];
            id.copy_from_slice(&e[..8]);
            let id = u64::from_le_bytes(id);
            if id == 0 {
                continue;
            }
            let at = mgr.entry(FlagKind::Bool, flags::chest_flag(id)).map(|entry| entry + value);
            let was = match (kept.get(&id), at) {
                (Some(&was), _) => was,
                (None, Some(_)) => {
                    let open = Self::read(at) == Some(true);
                    adopted |= open && !load;
                    open
                }
                // (no chest: the place has no such Bool)
                (None, None) => continue,
            };
            self.list.push(Chest { id, at, resets: e[layout::BOOL64_RESETS] != 0, was });
        }
        self.from = Some(from);
        // (at a load: what the list costs to make, and the per-poll reads it brings)
        host_sys::log::info(&format!(
            "items: {} chests watched, of {} places ({:.1} ms)",
            self.list.iter().filter(|c| c.at.is_some()).count(),
            now.len() / stride,
            (host_sys::time::now_ns() - t0) as f64 / 1e6
        ));
        adopted
    }

    /// The list for a watch turned on now: each value read as it is. Turned on while Link plays, no load's values are
    /// on their way, so the first poll, a game update later, compares against these: a chest opened in that update is
    /// told. Turned on while he does not play (a save loading), the values that come are the load's
    /// ([`settling`](Self::settling)).
    fn begin(&mut self, mgr: GameData, entries: u64, now: &[u8]) {
        self.follow(mgr, entries, now, true);
        self.settling = !crate::state::in_play(mgr);
    }

    /// Each value read as it is now, nothing reported: whether one changed (a tracker reads its places again then).
    fn take(&mut self) -> bool {
        let mut changed = false;
        for c in &mut self.list {
            if let Some(v) = Self::read(c.at) {
                changed |= c.was != v;
                c.was = v;
            }
        }
        changed
    }

    /// Each chest whose Bool went from 0 to 1 since the last pass to `checked`, with `map`; a chest the game resets
    /// that went back to 0 is only noted. A save's, not the player's (none reported, and `false`): more than
    /// [`layout::SCAN_MAX`] at once, or a lasting chest back to 0 (only a load does that, as the scan takes a lasting
    /// flag back to 0: a save loaded from the pause menu reaches neither save.load nor the container). One an edit
    /// changed ([`note_edit`]) is taken as it is, told by `by_edit`.
    fn compare(&mut self, map: &str, by_edit: &mut bool, checked: &mut dyn FnMut(Check)) -> bool {
        let mut ups = Vec::new();
        let mut load = false;
        for (i, c) in self.list.iter_mut().enumerate() {
            let Some(is) = Self::read(c.at) else { continue };
            if is != c.was && edited(Edited::Switch(flags::chest_flag(c.id)), is) {
                c.was = is;
                *by_edit = true;
                continue;
            }
            if is && !c.was {
                ups.push(i);
            }
            load |= c.was && !is && !c.resets;
            c.was = is;
        }
        if load || ups.len() > layout::SCAN_MAX as usize {
            return false;
        }
        for i in ups {
            let c = self.list[i];
            checked(Check { map: map.to_owned(), id: c.id, resets: c.resets });
        }
        true
    }

    /// The chests' pass of a poll whose container was compared (no load): while Link plays or is in an event, each
    /// opening to `checked`; while a load settles or a map loads, the values taken as they are; while Link reads as
    /// stopped otherwise (the pause menu, a long frame), nothing read: an opening then is compared once he plays.
    fn pass(&mut self, mgr: GameData, map: &str, checked: &mut dyn FnMut(Check)) -> Passed {
        let play = crate::state::in_play(mgr);
        if self.settling || (!play && crate::state::loading(mgr) == Some(true)) {
            if play {
                self.settling = false;
            }
            return if self.take() { Passed::Taken } else { Passed::Quiet };
        }
        if !play {
            return Passed::Quiet;
        }
        let mut by_edit = false;
        if self.compare(map, &mut by_edit, checked) {
            return if by_edit { Passed::Taken } else { Passed::Quiet };
        }
        self.settling = true;
        Passed::Bulk
    }

    fn drop_list(&mut self) {
        self.from = None;
        self.list = Vec::new();
        self.settling = false;
    }
}

/// What a [`Chests::pass`] did beside its checks.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Passed {
    /// Nothing more.
    Quiet,
    /// A load's values taken, one changed, or an edit's ([`note_edit`]): a reset, for a tracker to read them.
    Taken,
    /// A save's (past the bulk limit, or a lasting chest back to 0): a reset, no check told.
    Bulk,
}

// ---- the Treasure Chest Shop ----

/// The flag the game sets as a Treasure Chest Shop chest is opened, for some ten frames, while the event the chest
/// started plays. The shop's chests keep no opened state (no Bool64bitKey entry, no `IsTreasureBoxOpen` Bool: the
/// game sets the rooms anew each round), so neither [`Scan`] nor [`Chests`] sees one; their opening is this flag going
/// up, the chest the event's starter ([`crate::rewards::shop_chest_starter_key`]).
const SHOP_OPENED: &[u8] = b"MiniGame_ChoiceTreasure_OpenedEitherBox";

/// Whether the log said a shop's opening had no chest starting its event.
static SHOP_UNNAMED: AtomicBool = AtomicBool::new(false);

// ---- the poll (the acquire phase) ----

/// The poll's own state (the main thread's).
struct PollState {
    scan: Scan,
    chests: Chests,
    buf: Vec<u8>,
    /// Each song's flag at the last poll, `None` not known yet.
    song_was: [Option<bool>; crate::layout::songs::SONGS_MAX],
    /// A song a mod gave through the game's own setter ([`give`]): its grant's tag, reported by the poll when the
    /// flag is seen set (the setter applies at the game's next update); 0 none.
    song_tag: [u32; crate::layout::songs::SONGS_MAX],
    /// A song a mod took away ([`take`]): its flag going back to 0 is the mod's doing, not a load.
    song_taken: [bool; crate::layout::songs::SONGS_MAX],
    loads_seen: u32,
    load_active: bool,
    saves_seen: u32,
    /// The watch was turned on with a save's places there: their copy was taken then, without a poll, so the next
    /// poll tells `checks_reset` (the checks made while it was off were never compared).
    armed: bool,
    /// A save's load (save.load) was seen and the places have not been read since: the poll that reads them takes
    /// them anew and tells `checks_reset`, the one that saw the load or a later one (the container not there, or not
    /// readable, while the game makes it anew).
    load_unread: bool,
    /// The Treasure Chest Shop's flag ([`SHOP_OPENED`]) at the last poll, `None` not known yet.
    shop_was: Option<bool>,
}

impl PollState {
    // A request can stay active across consecutive frame polls. Count its first
    // poll once, otherwise replaying the first inventory grant starves the queue.
    fn began_load(&mut self, calls: u32) -> bool {
        let active = calls != self.loads_seen;
        let began = active && !self.load_active;
        self.loads_seen = calls;
        self.load_active = active;
        began
    }

    const fn new() -> Self {
        Self {
            scan: Scan::new(),
            chests: Chests::new(),
            buf: Vec::new(),
            song_was: [None; crate::layout::songs::SONGS_MAX],
            song_tag: [0; crate::layout::songs::SONGS_MAX],
            song_taken: [false; crate::layout::songs::SONGS_MAX],
            loads_seen: 0,
            load_active: false,
            saves_seen: 0,
            armed: false,
            load_unread: false,
            shop_was: None,
        }
    }
}

static POLL: MainCell<PollState> = MainCell::new(PollState::new());

/// The three non-engine sites the watch owns, found once: `None` for one this host lacks.
fn sites() -> &'static [(Option<SiteId>, game_sites::SiteFn); 3] {
    static SITES: OnceLock<[(Option<SiteId>, game_sites::SiteFn); 3]> = OnceLock::new();
    SITES.get_or_init(|| {
        [
            (SiteId::by_name("items.pouchAdd"), on_items_pouch_add as game_sites::SiteFn),
            (SiteId::by_name("items.pouchAdded"), on_items_pouch_added),
            (SiteId::by_name("save.load"), on_save_load),
        ]
    })
}

/// The watch on or off (`game_items_watch`). On: take a starting snapshot and turn on the sites.
/// Off: turn off the sites and discard observations that have no remaining consumer.
pub fn watch(main: &MainThread, on: bool) {
    if on == watching() {
        return;
    }
    if !on {
        WATCH_EPOCH.fetch_add(1, Ordering::Release);
    }
    let mut p = POLL.borrow(main);
    if on {
        p.loads_seen = LOADS.load(Ordering::Acquire);
        p.load_active = false;
        p.load_unread = false;
        p.saves_seen = SAVES.load(Ordering::Acquire);
        p.song_was = [None; crate::layout::songs::SONGS_MAX];
        p.song_tag = [0; crate::layout::songs::SONGS_MAX];
        p.song_taken = [false; crate::layout::songs::SONGS_MAX];
        // (the shop's flag as it is now: an opening before the first poll is told by it)
        p.shop_was = GameData::current().and_then(|mgr| mgr.bool(flags::hash(SHOP_OPENED)));
        if let Some(mgr) = GameData::current() {
            let p = &mut *p;
            if let Some(entries) = bool64_now(mgr, &mut p.buf) {
                p.scan.pass(entries, &p.buf, "", &mut |_| {});
                p.chests.begin(mgr, entries, &p.buf);
                p.armed = true;
            }
            for (known, &hash) in p.song_was.iter_mut().zip(&songs().flags) {
                *known = mgr.bool(hash);
            }
        }
        WATCH_EPOCH.fetch_add(1, Ordering::Release);
    }
    for (site, f) in sites() {
        // (a site this host lacks: that part of the watch is off)
        if let Some(site) = *site {
            let _ = chain::set_owner(site, on.then_some(Handler::Fn(*f)));
        }
    }
    if !on {
        p.scan.drop_copy();
        p.chests.drop_list();
        p.armed = false;
        p.load_unread = false;
        p.buf = Vec::new();
        lock(&EDITED).clear();
        let mut recorded = lock(&RECORDED);
        recorded.grants.clear();
        recorded.dropped = 0;
    }
}

/// Whether the items are watched (`game_items_watching`).
#[must_use]
pub fn watching() -> bool {
    WATCH_EPOCH.load(Ordering::Acquire) & 1 != 0
}

/// The container now, into `buf`: its entries' guest address, `None` when there is none (no save loaded).
fn bool64_now(mgr: GameData, buf: &mut Vec<u8>) -> Option<u64> {
    let n = mem::read::<u32>(mgr.addr(), flag_layout::BOOL64_AT)?;
    let entries = mem::read::<u64>(mgr.addr(), flag_layout::BOOL64_AT + 8)?;
    if n == 0 || n > flag_layout::BOOL64_MAX {
        return None;
    }
    buf.resize(n as usize * flag_layout::BOOL64_STRIDE as usize, 0);
    mem::read_bytes(entries, 0, buf).then_some(entries)
}

/// What one poll found, delivered once the poll's state is let go (so a sink may give or take items).
#[derive(Default)]
struct Report {
    saved: bool,
    checks: Vec<Check>,
    checks_reset: bool,
    reloaded: Option<bool>,
    grants: Vec<Grant>,
    lost: u32,
}

/// At the acquire phase: the save asked for, the checks, a reload and the adds since the last poll, in their order, to
/// `sink` (`game_items_poll`). Nothing when not watching.
pub fn poll(main: &MainThread, sink: &mut impl Sink) {
    if !watching() {
        return;
    }
    let r = poll_report(main, songs());
    if r.saved {
        sink.saved();
    }
    for c in &r.checks {
        sink.checked(c);
    }
    if r.checks_reset {
        sink.checks_reset();
    }
    if let Some(certain) = r.reloaded {
        sink.reloaded(certain);
    }
    if r.lost > 0 {
        host_sys::log::info(&format!(
            "items: {} item adds in one frame past the {} kept: not reported",
            r.lost,
            layout::RECORDED_MAX
        ));
    }
    for g in &r.grants {
        sink.granted(g);
    }
}

fn poll_report(main: &MainThread, songs: &Songs) -> Report {
    let mut out = Report::default();
    let mgr = GameData::current();
    let mut guard = POLL.borrow(main);
    let p = &mut *guard;
    let mut reloaded = false;
    let mut certain = false;
    let l = LOADS.load(Ordering::Acquire);
    if p.began_load(l) {
        reloaded = true;
        certain = true;
    }
    let sv = SAVES.load(Ordering::Acquire);
    if sv != p.saves_seen {
        p.saves_seen = sv;
        out.saved = true;
    }

    // the checks: with no save loaded (no container) the copy stays as it was, so the next save's is a reload; a
    // save.load seen meanwhile is kept for the poll that reads the places, which may be where the last ones were
    p.load_unread |= reloaded;
    // (a load seen and its places not taken yet, or taken by this poll: the shop's flag then is the load's)
    let loading = p.load_unread;
    let map = mgr.and_then(crate::state::map).unwrap_or_default();
    if let Some((m, entries)) = mgr.and_then(|m| bool64_now(m, &mut p.buf).map(|e| (m, e))) {
        if std::mem::take(&mut p.load_unread) {
            // (save.load said so: the copy taken anew, nothing reported; the chests' list made anew too)
            p.scan.drop_copy();
            p.scan.pass(entries, &p.buf, &map, &mut |_| {});
            p.chests.follow(m, entries, &p.buf, true);
            out.checks_reset = true;
        } else {
            // (an edit's changes first: no check of the player's, and no save loaded; a tracker reads its places again)
            let by_edit = p.scan.adopt(entries, &p.buf, |id, on| edited(Edited::Place(id), on));
            let outcome = p.scan.pass(entries, &p.buf, &map, &mut |c| out.checks.push(c));
            out.checks_reset = by_edit || outcome != ScanOutcome::Compared;
            reloaded = outcome == ScanOutcome::Reloaded;
            // the chests: their list made anew at the container's load (even rewritten in place), compared where the
            // container was ([`Chests::pass`]); one the container told too is told once. A chest first read open with
            // no load is a reset too
            out.checks_reset |= p.chests.follow(m, entries, &p.buf, outcome != ScanOutcome::Compared);
            if outcome == ScanOutcome::Compared {
                let told = &mut out.checks;
                let passed = p.chests.pass(m, &map, &mut |c| {
                    if !told.iter().any(|o| o.id == c.id) {
                        told.push(c);
                    }
                });
                out.checks_reset |= passed != Passed::Quiet;
                // (the bulk limit holds for the poll's checks together: past it, or the chests a save's, none told)
                if passed == Passed::Bulk || out.checks.len() > layout::SCAN_MAX as usize {
                    out.checks.clear();
                    out.checks_reset = true;
                }
            }
        }
    }
    // (a copy taken when the watch was turned on is a new baseline as a first pass's is: told the same way)
    if std::mem::take(&mut p.armed) {
        out.checks_reset = true;
    }

    // the songs
    let now: Vec<Option<bool>> = songs.flags.iter().map(|&f| mgr.and_then(|m| m.bool(f))).collect();
    for (i, &is) in now.iter().enumerate() {
        if is == Some(false) && p.song_was[i] == Some(true) {
            if p.song_taken[i] {
                // (a mod took it: take)
                p.song_taken[i] = false;
            } else if !edited(Edited::Switch(songs.flags[i]), false) {
                // (a song is never forgotten but by a load)
                reloaded = true;
            }
        }
    }
    for (i, &is) in now.iter().enumerate() {
        if !reloaded && is == Some(true) && p.song_was[i] == Some(false) {
            record(
                Grant {
                    item: songs.names[i].clone(),
                    count: 1,
                    reason: Reason::Learned,
                    tag: p.song_tag[i],
                    observed_at: observation(),
                },
                WATCH_EPOCH.load(Ordering::Acquire),
            );
            p.song_tag[i] = 0;
        }
        if reloaded {
            // (a load before the setter applied: the grant's queue gives it again)
            p.song_tag[i] = 0;
        }
        if is.is_some() {
            p.song_was[i] = is;
        }
    }
    // the Treasure Chest Shop's openings: the flag up, the chest that started the event playing; one at a time, as
    // the player opens them, so past the bulk limit's reach
    let opened = mgr.and_then(|m| m.bool(flags::hash(SHOP_OPENED)));
    if !reloaded && !loading && opened == Some(true) && p.shop_was == Some(false) {
        match crate::rewards::shop_chest_starter_key() {
            0 if !SHOP_UNNAMED.swap(true, Ordering::Relaxed) => {
                host_sys::log::info("items: a Treasure Chest Shop opening with no chest starting its event: not told");
            }
            0 => {}
            id => out.checks.push(Check { map, id, resets: true }),
        }
    }
    if opened.is_some() {
        p.shop_was = opened;
    }
    drop(guard);
    if mgr.is_some_and(|m| crate::state::loading(m) == Some(true)) {
        // (a map or a save loads: what an edit changed before it, compared above, is no longer why a flag goes back)
        lock(&EDITED).clear();
    } else if mgr.is_some_and(crate::state::in_play) {
        // (counted in play alone: what an edit changed while the game is held still is compared once it runs again)
        edits_aged();
    }
    out.reloaded = reloaded.then_some(certain);

    // the adds, in their order
    let mut rec = lock(&RECORDED);
    out.grants = core::mem::take(&mut rec.grants);
    out.lost = core::mem::take(&mut rec.dropped);
    out
}

// ---- giving ----

/// Whether the game can take an item now: a save loaded, Link in play, no event, nothing loading
/// (`game_items_ready`).
#[must_use]
pub fn ready() -> bool {
    crate::state::read().is_some_and(|s| ready_in(&s))
}

/// [`ready`] of a state already read (one read a frame serves both a caller's load check and this).
#[must_use]
pub fn ready_in(s: &crate::state::State) -> bool {
    // (a field not read counts as not so, as the C's state record had it: 0)
    s.mode == crate::state::Mode::Play && s.event != Some(true) && s.loading != Some(true)
}

/// Whether the pouch's count can be read now (`game_items_readable`): in play or in an event (a cutscene, a map
/// change's), not loading. Its changes wait for [`ready`].
#[must_use]
pub fn readable() -> bool {
    crate::state::read().is_some_and(|s| {
        matches!(s.mode, crate::state::Mode::Play | crate::state::Mode::Movie) && s.loading != Some(true)
    })
}

/// Native mutations require affirmative play, load, event and pause state.
pub(crate) fn native_play() -> bool {
    crate::state::read()
        .is_some_and(|s| s.mode == crate::state::Mode::Play && s.event == Some(false) && s.loading == Some(false))
        && crate::pause::types() == Some(0)
}

/// A guest pointer's slot's value, `None` when unreadable or 0: the game's singletons, read through their slots.
fn slot(at: Location) -> Option<u64> {
    mem::read_ptr(at.addr(), 0)
}

/// The pouch's add or remove by name, with the reason Script (`game_items_pouch_change`: the Debug tab's Inventory
/// page's too): `delta` > 0 adds, < 0 removes. The event's status ([`layout::STATUS_DONE`] done, 3 refused), or
/// `None` when the pouch is not ready or the call could not be made.
pub fn pouch_change(caller: &mut impl Caller, name: &str, delta: i32) -> Option<i32> {
    let pouch = slot(Location::items_pouch);
    let state = slot(Location::items_pouchState);
    if Location::items_addOrRemove.func().is_none()
        || !pouch.is_some_and(|p| mem::read_ptr(p, 0).is_some())
        || !state.is_some_and(|s| mem::read_ptr(s, 0).is_some())
        || slot(Location::items_actorDb).is_none()
        || slot(Location::items_actorInfo).is_none()
        || delta == 0
        || name.len() >= layout::POUCH_NAME_MAX
    {
        return None;
    }
    let event = item_event(caller, name, delta)?;
    let called = call::items::add_or_remove(caller, event);
    crate::quick_select::invalidate_candidates();
    called.ok()?;
    // (two bits: 0 to 3)
    layout::EVENT_STATUS.read(event).map(|s| (s >> layout::EVENT_STATUS_SHIFT) as i32)
}

/// Whether a pouch change's status ([`pouch_change`]) says the game made it.
#[must_use]
pub fn pouch_took(status: Option<i32>) -> bool {
    status == Some(layout::STATUS_DONE)
}

/// The event the item actions read their parameters from, built below the caller's stack (they read it through
/// pointers, so it stays put while they run): the item's name, `delta` and the reason Script. Its address, `None` when
/// the thread has no guest stack or it could not be written.
fn item_event(caller: &mut impl Caller, name: &str, delta: i32) -> Option<u64> {
    let event = caller.stack_pointer()?.checked_sub(layout::EVENT_FRAME)? & !0xf;
    let mut ev = [0u8; layout::EVENT_FRAME as usize];
    let at = |o: u64| o as usize;
    ev[at(layout::EVENT_NAME)..at(layout::EVENT_NAME) + name.len()].copy_from_slice(name.as_bytes());
    for (where_, to) in layout::EVENT_POINTERS {
        ev[at(where_)..at(where_) + 8].copy_from_slice(&(event + to).to_le_bytes());
    }
    // (the reason: the game's own text "Script")
    let reason = at(layout::EVENT_REASON.offset());
    ev[reason..reason + 8].copy_from_slice(&Location::items_reasonScript.addr().to_le_bytes());
    let d = at(layout::EVENT_DELTA.offset());
    ev[d..d + 4].copy_from_slice(&(delta as u32).to_le_bytes());
    mem::write_bytes(event, 0, &ev).then_some(event)
}

/// The pickup window's screen, looked up as the window's event action looks it up: `None` when the UI's screens are
/// not made yet, the window is not among them, or the call could not be made. The UI's holder and its manager are
/// copied, never read in place: they come and go with the UI.
fn pick_up_screen(caller: &mut impl Caller) -> Option<u64> {
    let holder = slot(Location::saves_screenMgrRef)?;
    let manager = mem::copy::<u64>(holder, 0).filter(|&m| m != 0)?;
    let frame = caller.stack_pointer()?.checked_sub(layout::COUNT_FRAME)? & !0xf;
    call::items::ui_screen(caller, frame, manager, layout::PICKUP_SCREEN_KEY).ok().filter(|&s| s != 0)
}

/// The pickup window's state, as its screen holds it ([`window`]).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Window {
    /// A request waits (`PICKUP_PENDING`, non-zero).
    pub pending: u8,
    /// The request's wait left (`PICKUP_DELAY`).
    pub delay: f32,
    /// The show timers (`PICKUP_SHOWING`): above 0 while an item shows; they run down below 0 after.
    pub showing: [f32; 2],
}

impl Window {
    /// Whether it would show a request made now: no request waits, no wait is left, and it shows no item (a request
    /// it takes while it shows one is dropped, not shown after). A NaN is no free window.
    #[must_use]
    pub fn free(&self) -> bool {
        self.pending == 0 && self.delay <= 0.0 && self.showing.iter().all(|&t| t <= 0.0)
    }
}

/// The pickup window's state (`game_items_window`), `None` when it cannot be told: no window yet, or one of its
/// fields could not be read. The window does not run while a map is loaded or arrived in, nor through a map change:
/// one left while it showed an item, or with a request waiting, keeps its fields as they were until a request comes
/// (seen in the game for the game's own pickups too: the next one it took ran the window again).
pub fn window(caller: &mut impl Caller) -> Option<Window> {
    let screen = pick_up_screen(caller)?;
    let pending = layout::PICKUP_PENDING.copy(screen)?;
    let delay = layout::PICKUP_DELAY.copy(screen)?;
    let [Some(a), Some(b)] = layout::PICKUP_SHOWING.map(|f| f.copy(screen)) else {
        return None;
    };
    Some(Window { pending, delay, showing: [a, b] })
}

/// Whether the pickup window would show a request made now (`game_items_window_free`, [`Window::free`]); `None` when
/// it cannot be told ([`window`]).
pub fn window_free(caller: &mut impl Caller) -> Option<bool> {
    window(caller).map(|w| w.free())
}

/// The pickup window's state now, read on this guest thread ([`window`]; the acquire phase): `None` when it cannot
/// be told, or no guest thread.
#[must_use]
pub fn window_now(main: &MainThread) -> Option<Window> {
    let _ = main;
    let mut own = OwnThread;
    own.stack_pointer()?;
    window(&mut own)
}

/// Whether the pickup window can show the item: a pouch content (a song or a dungeon item is a flag, which the
/// window has no picture or count for).
#[must_use]
pub fn shows(name: &str) -> bool {
    name_ok(name) && dungeon(name).is_none() && songs().of(name).is_none()
}

/// Asks the game's pickup window to show the item (`game_items_show`; the acquire phase, [`ready`]): the window over
/// Link with the item's picture and how many he has, through the event action OneShotRequestOpenPickUpWindow, as a
/// chest's event shows its content once it has given it. The window shows it after its own short wait, as for an item
/// he picks up. `Ok(true)`: asked. `Ok(false)`: not now, the window is busy or cannot be told, or no guest thread (try
/// at a later frame). `Err(Refused)`: this build cannot, or the item is no pouch content ([`shows`]). `checked`: the
/// caller read the window at this frame ([`window_now`]) and found it free, or stuck (its fields as they were for a
/// while: a window left in a map change, which a request runs again), so it is asked without a second look-up.
pub fn show(main: &MainThread, name: &str, checked: bool) -> Result<bool, GiveError> {
    let _ = main;
    if !shows(name) || !features().show {
        return Err(GiveError::Refused);
    }
    if adding_here() {
        return Ok(false);
    }
    let mut own = OwnThread;
    if own.stack_pointer().is_none() {
        return Ok(false);
    }
    if !checked && !window(&mut own).is_some_and(|w| w.free()) {
        return Ok(false);
    }
    let Some(event) = item_event(&mut own, name, 1) else {
        return Ok(false);
    };
    Ok(call::items::pick_up_window(&mut own, event).is_ok())
}

/// The pouch manager's count of a content by name (`game_items_pouch_count`), `None` when the pouch is not ready or
/// the call could not be made.
pub fn pouch_count(caller: &mut impl Caller, name: &str) -> Option<i32> {
    pouch_ask(caller, name, Location::items_pouchCount, call::items::pouch_count)
}

/// The most of a content by name Link can hold now, which the pouch's add cuts its count to: for ammunition his
/// largest bag's ([`crate::travel::AMMO_BAGS`]), 0 with none of them. `None` when the pouch is not ready or this build
/// cannot ask.
pub fn pouch_max(caller: &mut impl Caller, name: &str) -> Option<i32> {
    pouch_ask(caller, name, Location::items_pouchMax, call::items::pouch_max)
}

/// Asks the pouch manager `ask` (at `loc`) of a content by name, the name record on the stack below the caller's, as
/// the game's own count and most are asked.
fn pouch_ask<C: Caller>(
    caller: &mut C,
    name: &str,
    loc: Location,
    ask: fn(&mut C, u64, u64) -> Result<i32, call::GameCallError>,
) -> Option<i32> {
    let manager = slot(Location::items_pouchManager)?;
    if loc.func().is_none() || name.len() >= layout::POUCH_NAME_MAX {
        return None;
    }
    let frame = caller.stack_pointer()?.checked_sub(layout::COUNT_FRAME)? & !0xf;
    let mut f = vec![0u8; layout::COUNT_FRAME as usize];
    f[..8].copy_from_slice(&(frame + layout::COUNT_NAME).to_le_bytes());
    let n = layout::COUNT_NAME as usize;
    f[n..n + name.len()].copy_from_slice(name.as_bytes());
    if !mem::write_bytes(frame, 0, &f) {
        return None;
    }
    ask(caller, frame, manager).ok()
}

/// How many of the item Link holds now (`game_items_held`): a pouch content's count, 1 or 0 for a song or a dungeon
/// Bool, a dungeon's small keys held; `None` when not known (no save loaded, this build cannot, or not a guest
/// thread). The acquire phase or a guest thread (it calls the game).
#[must_use]
pub fn held(name: &str) -> Option<i32> {
    held_of(songs(), name)
}

fn held_of(songs: &Songs, name: &str) -> Option<i32> {
    if !name_ok(name) {
        return None;
    }
    if let Some(d) = dungeon(name) {
        let mgr = GameData::current()?;
        return match d.kind {
            DungeonKind::SmallKey => mgr.number(FlagKind::Int, d.flag).map(|n| n as i32),
            _ => mgr.bool(d.flag).map(i32::from),
        };
    }
    if let Some(i) = songs.of(name) {
        return GameData::current()?.bool(songs.flags[i]).map(i32::from);
    }
    pouch_count(&mut OwnThread, name)
}

/// A small key count `n` moved by `delta`, clamped to what the game holds: the new count and how many changed.
fn small_keys_moved(n: i64, delta: i32) -> (i64, i32) {
    let now = (n + i64::from(delta)).clamp(0, layout::SMALL_KEYS_MAX);
    (now, (now - n).unsigned_abs().min(i32::MAX as u64) as i32)
}

/// A small key change `delta` as far as the count ever got (`total`, `None` not read) lets it: a give (not an
/// undo's) moves no more keys than that count can still add, so what it adds there is what it gave, and its undo
/// takes off just that ([`small_keys_total`]).
fn small_keys_room(total: Option<i64>, delta: i32, undo: bool) -> i32 {
    match total {
        Some(t) if delta > 0 && !undo => delta.min((i64::from(i32::MAX) - t).clamp(0, i64::from(i32::MAX)) as i32),
        _ => delta,
    }
}

/// What a change of `moved` small keys held (`given` of them, the count ever got `total`) adds to the count ever got:
/// a give adds what it gave, as the game's own (`OneShotDungeonGetSmallKey`), up to the most an Int holds; a take
/// adds none (a key used is still one got). `undo`: the change is the undo journal's, which puts back what a give or a
/// take did: a give's undo takes from the count ever got what it takes (never below none), a take's undo adds none.
fn small_keys_total(total: i64, moved: i64, given: i32, undo: bool) -> i32 {
    match (moved > 0, undo) {
        (true, false) => (i64::from(i32::MAX) - total).clamp(0, i64::from(given)) as i32,
        (false, true) => -(total.clamp(0, -moved) as i32),
        _ => 0,
    }
}

/// How many a pouch change moved, from the counts held before and after (`None`: not known). The game's count shows
/// a change only from the pouch's next update, so a count read straight after the action is often the old one: when
/// it did not move (or is not known), the change counts `unseen`, what the action is known to have moved at most (a
/// give: the add site's count, or what was asked while the add is not watched; a take: what was held, at most what
/// was asked). The undo journal settles it from the count that update shows (`api::journal`).
fn pouch_moved(before: Option<i32>, after: Option<i32>, unseen: i32) -> i32 {
    match (before, after) {
        (Some(b), Some(a)) if a != b => (a - b).abs(),
        _ => unseen,
    }
}

/// Dungeon item `name` (`Item_Dungeon_<kind>_<dungeon>`) given (`delta` above 0) as the game's own event actions give it
/// (a small key adds to the count ever got too), or its getting undone (below 0): a small key then leaves both counts,
/// the one ever got also when the key was used since ([`small_keys_ungot`]). How many changed, `None` when the name is
/// no dungeon item (the Progress pages' chests, `crate::edits`).
pub fn dungeon_move(name: &str, delta: i32) -> Option<Result<i32, GiveError>> {
    let d = dungeon(name)?;
    Some(match (d.kind, delta) {
        (_, 0) => Ok(0),
        (DungeonKind::SmallKey, ..0) => small_keys_undone(&mut OwnThread, &d, delta.saturating_neg()),
        _ => dungeon_change(&mut OwnThread, d, name, delta, 0, Reason::Script, false),
    })
}

/// `n` small keys never got after all: what that takes from the keys held (`held`: none when they were used) and from
/// the count ever got (`total`), neither below none. Not a take ([`dungeon_change`]), which leaves the count ever got:
/// the chests they came from are shut again, and opening them counts them again.
fn small_keys_ungot(held: i64, total: i64, n: i32) -> (i32, i32) {
    let off = |from: i64| from.clamp(0, i64::from(n.max(0))) as i32;
    (off(held), off(total))
}

/// [`small_keys_ungot`] made through the game's own Int adder: how many left the keys held.
fn small_keys_undone(caller: &mut impl Caller, d: &Dungeon, n: i32) -> Result<i32, GiveError> {
    let mgr = GameData::current().ok_or(GiveError::NotNow)?;
    let held = mgr.number(FlagKind::Int, d.flag).ok_or(GiveError::NotNow)?;
    let (from_held, from_total) = small_keys_ungot(held, mgr.number(FlagKind::Int, d.total).unwrap_or(0), n);
    for (flag, by) in [(d.flag, from_held), (d.total, from_total)] {
        if by != 0 && mgr.add_int_queued(caller, flag, -by).is_err() {
            return Err(GiveError::NotNow);
        }
    }
    Ok(from_held)
}

/// A dungeon item given (by the game's flag setters, called with `caller`) or taken: how many changed. A give is
/// reported with `reason`. `undo`: the undo journal's, putting back a give or a take ([`small_keys_total`]).
fn dungeon_change(
    caller: &mut impl Caller,
    d: Dungeon,
    name: &str,
    delta: i32,
    tag: u32,
    reason: Reason,
    undo: bool,
) -> Result<i32, GiveError> {
    let mgr = GameData::current().ok_or(GiveError::NotNow)?;
    let given;
    let ok = if d.kind == DungeonKind::SmallKey {
        // (the count held, never below 0; a give adds to the count ever got too, as OneShotDungeonGetSmallKey)
        let n = mgr.number(FlagKind::Int, d.flag).ok_or(GiveError::NotNow)?;
        let now;
        (now, given) = small_keys_moved(n, small_keys_room(mgr.number(FlagKind::Int, d.total), delta, undo));
        // (through the game's own Int adder, which queues the live value and the save's copy: a write of the live
        // value alone is gone after the next save is loaded, #3766)
        let moved = (now - n) as i32;
        let ok = moved == 0 || mgr.add_int_queued(caller, d.flag, moved).is_ok();
        // (what the clamp let in: the count ever got, and the grant reported, count only that)
        if ok
            && moved != 0
            && let Some(t) = mgr.number(FlagKind::Int, d.total)
        {
            let by = small_keys_total(t, i64::from(moved), given, undo);
            if by != 0 {
                let _ = mgr.add_int_queued(caller, d.total, by);
            }
        }
        ok
    } else {
        let had = mgr.bool(d.flag).ok_or(GiveError::NotNow)?;
        given = i32::from(had != (delta > 0));
        given == 0 || mgr.set_bool_queued(caller, d.flag, delta > 0).is_ok()
    };
    if !ok {
        return Err(GiveError::NotNow);
    }
    if delta > 0 {
        // (reported to the next poll as the pouch's adds are: the grant's tag)
        if given > 0 {
            record(
                Grant { item: name.to_owned(), count: given, reason, tag, observed_at: observation() },
                WATCH_EPOCH.load(Ordering::Acquire),
            );
        }
    }
    Ok(given)
}

/// Whether the pouch's add is under way on this thread (its entry seen, not its return): a listener of
/// items.pouchAdd (a mod's, in place) that gives or takes. The game's add would then run inside itself, and the outer
/// add's tag be the inner one's, so a pouch content is not given or taken there (not now: the next frame can); a song
/// or a dungeon item, which are flags, still is.
fn adding_here() -> bool {
    ADDS.with_borrow(|a| a.depth > 0 && a.epoch == WATCH_EPOCH.load(Ordering::Acquire))
}

/// Diagnostic state for consecutive attempts delayed by the game's save job.
#[derive(Default)]
pub struct SaveDelay {
    held: Option<(i64, bool)>,
    checked: bool,
}

impl SaveDelay {
    /// Count only consecutive attempts. A cancelled grant or a break in
    /// play must not make an unrelated save look overdue.
    pub fn next_frame(&mut self) {
        if !std::mem::take(&mut self.checked) {
            self.held = None;
        }
    }

    fn busy(&mut self) -> bool {
        self.checked = true;
        use crate::layout::session::SAVE_JOB_BUSY;
        let status = crate::save_now::manager_status(&mut OwnThread);
        if matches!(status, Ok((_, true, bits)) if bits & SAVE_JOB_BUSY == 0) {
            self.held = None;
            return false;
        }
        let now = host_sys::time::now_ns();
        let (start, warned) = self.held.get_or_insert((now, false));
        if !*warned && now.saturating_sub(*start) >= 5_000_000_000 {
            let why = match status {
                Ok((_, ready, bits)) => {
                    format!("job stage {}, requested {}, writer ready {ready}", bits & 255, bits & 256 != 0)
                }
                Err(crate::save_now::Failure::Unavailable(reason)) => reason.to_owned(),
                Err(_) => "save pending".to_owned(),
            };
            host_sys::log::warn(&format!(
                "items: save manager still delaying queued rewards after five seconds ({why})"
            ));
            *warned = true;
        }
        true
    }
}

/// Gives Link `count` of the item named (`game_items_give`; the acquire phase, [`ready`]): a pouch content through
/// the event action OneShotAddOrRemovePouchContent with the reason Script (as the Debug tab's Inventory page has
/// always added one), a song by its `IsGet` flag, a dungeon item by its flags. The add is reported to the next poll's
/// sink with `tag` (0 for none).
pub fn give(main: &MainThread, name: &str, count: i32, tag: u32, delay: &mut SaveDelay) -> Result<Given, GiveError> {
    // A menu save can copy progress before the first file opens, without
    // a scripted request. Check the actual job at delivery, even after a
    // request timeout. Hosts without save sites have no job to inspect.
    if Location::saves_managerHolder.addr() != 0 && delay.busy() {
        return Err(GiveError::NotNow);
    }
    give_of(main, songs(), name, count, tag, watching(), false)
}

/// [`give`] for the undo journal, which gives back what a take took: the item named, at its count (no gift,
/// [`crate::rewards::without_gifts`]); a dungeon's small keys given back add none to the count ever got.
pub fn give_back(main: &MainThread, name: &str, count: i32) -> Result<Given, GiveError> {
    give_of(main, songs(), name, count, 0, watching(), true)
}

/// Whether the item is ammunition, which the pouch's add cuts to the most Link can hold ([`crate::travel::AMMO_BAGS`],
/// [`pouch_max`]).
fn ammunition(name: &str) -> bool {
    crate::travel::AMMO_BAGS.iter().any(|(ammo, _)| *ammo == name)
}

/// The give's adds of `item` recorded for the poll (tag `tag`, 0 none: the game's own are not touched) at most `count`:
/// what `granted` reports is the add site's count, and the add adds what fits.
fn cut_recorded(tag: u32, item: &str, count: i32) {
    if tag == 0 {
        return;
    }
    let mut r = lock(&RECORDED);
    for g in r.grants.iter_mut().filter(|g| g.tag == tag && g.item == item) {
        g.count = g.count.min(count);
    }
}

/// The most Link can hold of `item` ([`pouch_max`]) when it is ammunition, whose add cuts to it: `None` for any other
/// item, the undo journal's give back (`undo`), a build without `items.pouchMax` or a most the game does not answer.
fn most_of(own: &mut OwnThread, item: &str, undo: bool) -> Option<i32> {
    (!undo && ammunition(item)).then(|| pouch_max(own, item)).flatten().filter(|m| *m >= 0)
}

/// [`give`], `watched` whether the add sites are on ([`watching`]).
fn give_of(
    main: &MainThread,
    songs: &Songs,
    name: &str,
    count: i32,
    tag: u32,
    watched: bool,
    undo: bool,
) -> Result<Given, GiveError> {
    if !name_ok(name) || !(1..=layout::COUNT_MAX).contains(&count) {
        return Err(GiveError::Refused);
    }
    if let Some(d) = dungeon(name) {
        let shown = held_of(songs, name);
        return dungeon_change(&mut OwnThread, d, name, count, tag, Reason::Script, undo)
            .map(|n| Given::Taken(Moved::of(name, n, shown)));
    }
    if let Some(i) = songs.of(name) {
        let mgr = GameData::current().ok_or(GiveError::NotNow)?;
        let known = mgr.bool(songs.flags[i]).ok_or(GiveError::NotNow)?;
        let mut p = POLL.borrow(main);
        // (known already, or given and not applied yet: nothing more is reported)
        if known || p.song_tag[i] != 0 {
            return Ok(Given::Taken(Moved::of(name, 0, Some(i32::from(known)))));
        }
        // the game's own Bool setter, which queues the live value and the save's copy for its next update (writing
        // the live byte alone would be lost at the next load: the save's copy would not have it). The poll reports it
        // with the tag when it sees the flag set
        mgr.set_bool_queued(&mut OwnThread, songs.flags[i], true).map_err(|_| GiveError::NotNow)?;
        p.song_tag[i] = if tag == 0 { 1 } else { tag };
        return Ok(Given::Taken(Moved::of(name, 1, Some(0))));
    }
    if adding_here() {
        return Err(GiveError::NotNow);
    }
    if !features().give {
        return Err(GiveError::Refused);
    }
    let mut own = OwnThread;
    if own.stack_pointer().is_none() {
        return Err(GiveError::NotNow);
    }
    let before = pouch_count(&mut own, name);
    // (the item the action adds: the gift's in place of it that the gift site will pick, else its own. Not for the
    // undo journal's give back, which runs with no gifts)
    let gift = if undo { None } else { crate::rewards::gift_instead(name) };
    let item = gift.as_ref().map_or(name, |g| g.as_str());
    // (ammunition: the pouch's add cuts its count to the most Link can hold, and at that most is taken and adds none,
    // reported added all the same. So it is not run: no room. Its count is read now, before the action, whose add is
    // shown only from the next update: one not shown yet can only make it wait. Not for the undo journal's give back)
    let most = most_of(&mut own, item, undo);
    let shown = if gift.is_some() && most.is_some() { pouch_count(&mut own, item) } else { before };
    if let (Some(c), Some(m)) = (shown, most)
        && c >= m
    {
        return Ok(Given::Full { no_room: Some(item.to_owned()) });
    }
    // (the adds the action makes on this thread are the give's, reported with the tag)
    ADDS.with_borrow_mut(|a| {
        a.tag = tag;
        a.giving = true;
        a.added = false;
        a.added_item = None;
        a.added_count = 0;
        a.dungeon = None;
    });
    let status = if undo {
        crate::rewards::without_gifts(|| pouch_change(&mut own, name, count))
    } else {
        pouch_change(&mut own, name, count)
    };
    let (added, added_item, added_count, dungeon) = ADDS.with_borrow_mut(|a| {
        a.tag = 0;
        a.giving = false;
        (core::mem::take(&mut a.added), a.added_item.take(), core::mem::take(&mut a.added_count), a.dungeon.take())
    });
    // (a gift gave a dungeon's item by Longshot's name in the action: the give is that, whatever the game's add did)
    if status == Some(layout::STATUS_DONE)
        && let Some(moved) = dungeon
    {
        return Ok(Given::Taken(moved));
    }
    // status 2: the action finished. Its add, when reached, is taken whether or not there is room (ammunition at its
    // most is not run, above); a name with no pouch content finishes with no add; 3: it refused; none: not ready. With
    // the add site on (the service watched) a finish with no add of the give's is `Full`: a name with no pouch content
    // (or a fake game's add never reached, `setNoRoom`)
    match status {
        None => Err(GiveError::NotNow),
        Some(layout::STATUS_DONE) if added || !watched => {
            // (another item added in its place: a gift's. Ammunition is cut to what fits below its most, from its
            // count read before the action, as the add cuts it. Another item than the one foreseen (a gift changed in
            // the action) has its count and most read now, which the add does not show yet: cut the same way, and
            // given, never tried again)
            if let Some(gift_item) = added_item.filter(|i| i != name) {
                let (shown, most) = if item == gift_item && most.is_some() {
                    (shown, most)
                } else {
                    (pouch_count(&mut own, &gift_item), most_of(&mut own, &gift_item, undo))
                };
                let count = match (shown, most) {
                    (Some(c), Some(m)) => added_count.min(m - c).max(0),
                    _ => added_count,
                };
                cut_recorded(tag, &gift_item, count);
                return Ok(Given::Taken(Moved { item: gift_item, count, shown }));
            }
            let after = pouch_count(&mut own, name);
            // (seen added: the add site's count; not watched: what was asked, at most; ammunition: what fits below
            // its most, as the add cuts it)
            let unseen = if added { added_count } else { count };
            // (its own most: read before the action, or now when a gift of another item was foreseen and not given)
            let most = if item == name { most } else { most_of(&mut own, name, undo) };
            let cut = match (before, most) {
                (Some(b), Some(m)) => unseen.min(m - b).max(0),
                _ => unseen,
            };
            cut_recorded(tag, name, cut);
            let unseen = cut;
            Ok(Given::Taken(Moved::of(name, pouch_moved(before, after, unseen), before)))
        }
        Some(layout::STATUS_DONE) => Ok(Given::Full { no_room: None }),
        Some(_) => Err(GiveError::Refused),
    }
}

/// Takes `count` of the item from Link (`game_items_take`; the acquire phase, [`ready`]): a pouch content through the
/// same action with a negative count (it takes what he has, down to none), a song by clearing its `IsGet` flag
/// (marked, so the poll does not read it as a load). `Ok` with what it took: a count of 0 when there was nothing to
/// take.
pub fn take(main: &MainThread, name: &str, count: i32) -> Result<Moved, GiveError> {
    take_of(main, songs(), name, count, false)
}

/// [`take`] for the undo journal, which takes back what a give gave: a dungeon's small keys taken back are taken from
/// the count ever got too, which their give added to.
pub fn take_back(main: &MainThread, name: &str, count: i32) -> Result<Moved, GiveError> {
    take_of(main, songs(), name, count, true)
}

fn take_of(main: &MainThread, songs: &Songs, name: &str, count: i32, undo: bool) -> Result<Moved, GiveError> {
    if !name_ok(name) || !(1..=layout::COUNT_MAX).contains(&count) {
        return Err(GiveError::Refused);
    }
    if let Some(d) = dungeon(name) {
        let shown = held_of(songs, name);
        return dungeon_change(&mut OwnThread, d, name, -count, 0, Reason::Script, undo)
            .map(|n| Moved::of(name, n, shown));
    }
    if let Some(i) = songs.of(name) {
        let mgr = GameData::current().ok_or(GiveError::NotNow)?;
        // (he does not know it: nothing to take)
        if !mgr.bool(songs.flags[i]).ok_or(GiveError::NotNow)? {
            return Ok(Moved::of(name, 0, Some(0)));
        }
        // the game's own Bool setter, as a grant's (the save's copy follows); the poll sees the flag go to 0 as this
        let mut p = POLL.borrow(main);
        p.song_taken[i] = true;
        if mgr.set_bool_queued(&mut OwnThread, songs.flags[i], false).is_err() {
            p.song_taken[i] = false;
            return Err(GiveError::NotNow);
        }
        return Ok(Moved::of(name, 1, Some(1)));
    }
    if adding_here() {
        return Err(GiveError::NotNow);
    }
    if !features().give {
        return Err(GiveError::Refused);
    }
    let before = pouch_count(&mut OwnThread, name);
    // (a take takes the item named: no gift's in its place)
    match crate::rewards::without_gifts(|| pouch_change(&mut OwnThread, name, -count)) {
        None => Err(GiveError::NotNow),
        Some(layout::STATUS_DONE) => {
            let after = pouch_count(&mut OwnThread, name);
            // (the action takes what he has, down to none: what was held, at most what was asked. A second take of
            // the item before the pouch's update reads the same count again: the journal settles what both took from
            // that update's count)
            let unseen = before.map_or(0, |h| h.min(count).max(0));
            Ok(Moved::of(name, pouch_moved(before, after, unseen), before))
        }
        Some(_) => Err(GiveError::Refused),
    }
}

/// Whether the undo journal can take back a give of the item through [`take`] (`game_items_undoable`): a pouch content
/// or a flag, not a bottle (the bottles' slots, which the pouch's remove does not empty).
#[must_use]
pub fn undoable(name: &str) -> bool {
    name != crate::travel::BOTTLE_ITEM
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::locations::fake as locations;
    use host_sys::call::CallResult;
    use host_sys::fake;

    /// Held by each test that turns the watch on or reads its epoch: the watch's epoch, the loads seen, the grants
    /// recorded and the poll's copy are the process's, so two such tests side by side would see each other's.
    static WATCHING: Mutex<()> = Mutex::new(());

    /// F7: a small key's give adds to the count ever got, as the game's own; the undo of a give takes from it what it
    /// takes, and the undo of a take (a key counted when got) adds none to it.
    #[test]
    fn small_keys_ever_got_follow_gives_and_their_undos() {
        assert_eq!(small_keys_total(3, 2, 2, false), 2, "a give");
        assert_eq!(small_keys_total(3, -2, 2, false), 0, "a take: a key used is still one got");
        assert_eq!(small_keys_total(3, -2, 2, true), -2, "a give's undo");
        assert_eq!(small_keys_total(1, -2, 2, true), -1, "never below none");
        assert_eq!(small_keys_total(3, 2, 2, true), 0, "a take's undo");
        assert_eq!(small_keys_total(i64::from(i32::MAX) - 1, 2, 2, false), 1, "never past the most");
        // (F7: two keys given with room in the count ever got for one: one given, and its undo takes off just that)
        let total = i64::from(i32::MAX) - 1;
        let delta = small_keys_room(Some(total), 2, false);
        assert_eq!(delta, 1, "a give takes no more than the count ever got has room for");
        let (now, given) = small_keys_moved(0, delta);
        let added = small_keys_total(total, now, given, false);
        let back = small_keys_total(total + i64::from(added), -now, given, true);
        assert_eq!(total + i64::from(added) + i64::from(back), total, "the give and its undo leave it as it was");
        assert_eq!(small_keys_room(Some(total), 2, true), 2, "an undo's give back is not held to it");
        assert_eq!(small_keys_room(None, 2, false), 2, "nor a give when it is not read");
    }

    /// A key chest shut again by the Progress pages: the key leaves the keys held and the count ever got, the second
    /// also when it was used on a door, so shutting and opening a chest over and over counts its key once.
    #[test]
    fn a_small_key_never_got_leaves_both_counts_used_or_not() {
        assert_eq!(small_keys_ungot(5, 5, 5), (5, 5), "a temple undone: all five, held and ever got");
        assert_eq!(small_keys_ungot(0, 3, 1), (0, 1), "used since: only the count ever got");
        assert_eq!(small_keys_ungot(1, 3, 2), (1, 2), "one of two used");
        assert_eq!(small_keys_ungot(2, 1, 2), (2, 1), "neither below none");
        let (mut held, mut total) = (0i64, 0i64);
        for _ in 0..8 {
            let (now, given) = small_keys_moved(held, 1);
            total += i64::from(small_keys_total(total, now - held, given, false));
            let (h, t) = small_keys_ungot(now, total, 1);
            (held, total) = (now - i64::from(h), total - i64::from(t));
        }
        assert_eq!((held, total), (0, 0), "eight times opened and shut");
    }

    /// A place an edit cleared or set is neither a save loaded nor the player's check; one it did not touch still is.
    #[test]
    fn an_edited_place_is_no_reload_and_no_check() {
        let stride = flag_layout::BOOL64_STRIDE as usize;
        let value = flag_layout::BOOL64_VALUE as usize;
        let at = |on: [u8; 3]| {
            let mut b = vec![0u8; 3 * stride];
            for (i, v) in on.into_iter().enumerate() {
                b[i * stride..][..8].copy_from_slice(&(0x10 + i as u64).to_le_bytes());
                b[i * stride + value] = v;
            }
            b
        };
        let mut told = Vec::new();
        let mut s = Scan::new();
        s.pass(0x9000, &at([1, 0, 0]), "M", &mut |_| {});
        // (the edit clears the first and sets the second; the player takes the third at the same time)
        let now = at([0, 1, 1]);
        assert!(s.adopt(0x9000, &now, |id, on| (id, on) == (0x10, false) || (id, on) == (0x11, true)));
        assert_eq!(s.pass(0x9000, &now, "M", &mut |c| told.push(c.id)), ScanOutcome::Compared, "no save loaded");
        assert_eq!(told, [0x12], "only what the player took");
        assert!(!s.adopt(0x9000, &now, |_, _| true), "nothing changed: nothing to take");
        assert_eq!(s.pass(0x9000, &at([0, 0, 1]), "M", &mut |_| {}), ScanOutcome::Reloaded, "no edit's: a load");
        assert!(!s.adopt(0x9100, &at([1, 1, 1]), |_, _| true), "another container: not compared");
    }

    /// What a poll told: the checks' ids and the resets.
    #[derive(Default)]
    struct Told {
        checks: Vec<u64>,
        resets: u32,
    }
    impl Sink for Told {
        fn checked(&mut self, check: &Check) {
            self.checks.push(check.id);
        }
        fn checks_reset(&mut self) {
            self.resets += 1;
        }
    }

    /// The watch turned off (no mod may be told: a tracker's items.read taken back) and on again takes the places anew
    /// with no poll: a place checked meanwhile is never compared, so the next poll must tell the reset, as a first
    /// pass's baseline is told, for the tracker to read its places again.
    #[test]
    fn a_watch_turned_on_again_tells_its_new_baseline() {
        let _one = lock(&WATCHING);
        const HOLDER: u64 = 0x8e00_0000;
        const MGR: u64 = 0x8e10_0000;
        const ENTRIES: u64 = 0x8e20_0000;
        fake::reset();
        locations::reset();
        for at in [HOLDER, MGR, ENTRIES] {
            fake::map(at, 0x1000);
        }
        fake::write_u64(HOLDER, HOLDER + 0x100);
        fake::write_u64(HOLDER + 0x100, MGR);
        locations::set(Location::flags_manager, HOLDER);
        fake::write_u32(MGR + flag_layout::BOOL64_AT, 4);
        fake::write_u64(MGR + flag_layout::BOOL64_AT + 8, ENTRIES);
        for i in 0..4 {
            fake::write_u64(ENTRIES + i * flag_layout::BOOL64_STRIDE, 0x100 + i);
        }
        let set = |i: u64| fake::write(ENTRIES + i * flag_layout::BOOL64_STRIDE + 12, &[1]);
        let main = MainThread::for_tests();
        let polled = || {
            let mut t = Told::default();
            poll(&main, &mut t);
            (t.resets, t.checks)
        };
        watch(&main, true);
        assert_eq!(polled(), (1, vec![]), "the places taken as the watch went on");
        set(1);
        assert_eq!(polled(), (0, vec![0x101]), "compared: the check told");
        watch(&main, false);
        set(2);
        watch(&main, true);
        assert_eq!(polled(), (1, vec![]), "checked while the watch was off: a reset, the tracker reads its places");
        assert_eq!(polled(), (0, vec![]), "told once");
        watch(&main, false);
    }

    /// A fake save for the chests' tests: the Bool64bitKey entries (`ids`, each at 0) and the Bool container (one
    /// Bool for each hash of `bools`, each at 0, in a table of `size` slots), Link in play (his update just run). The
    /// ids are made up.
    struct FakeSave {
        bools: Vec<u32>,
        size: u32,
    }

    impl FakeSave {
        const HOLDER: u64 = 0x8e00_0000;
        const MGR: u64 = 0x8e10_0000;
        const ENTRIES: u64 = 0x8e20_0000;
        const BOOLS: u64 = 0x8e30_0000;
        const TABLE: u64 = 0x8e40_0000;

        fn new(ids: &[u64], bools: &[u32], size: u32) -> Self {
            fake::reset();
            locations::reset();
            for at in [Self::HOLDER, Self::MGR, Self::ENTRIES, Self::BOOLS, Self::TABLE] {
                fake::map(at, 0x1000);
            }
            fake::write_u64(Self::HOLDER, Self::HOLDER + 0x100);
            fake::write_u64(Self::HOLDER + 0x100, Self::MGR);
            locations::set(Location::flags_manager, Self::HOLDER);
            fake::write_u32(Self::MGR + flag_layout::BOOL64_AT, ids.len() as u32);
            fake::write_u64(Self::MGR + flag_layout::BOOL64_AT + 8, Self::ENTRIES);
            for (i, &id) in (0u64..).zip(ids) {
                fake::write_u64(Self::ENTRIES + i * flag_layout::BOOL64_STRIDE, id);
            }
            let c = flag_layout::BOOL;
            fake::write_u64(Self::MGR + c.at + 16, Self::BOOLS);
            fake::write_u64(Self::MGR + c.at + 24, Self::TABLE);
            fake::write_u32(Self::MGR + c.at + 36, size);
            let mut save = Self { bools: Vec::new(), size };
            for &h in bools {
                save.add_bool(h);
            }
            // (Link in play: his update just ran)
            fake::set_now(1_000_000_000);
            crate::player::seen(1);
            save
        }

        /// One Bool more, at 0: the container's count grows (its header with it).
        fn add_bool(&mut self, h: u32) {
            let i = self.bools.len() as u32;
            let mut s = h % self.size;
            while fake::read(Self::TABLE + u64::from(s) * 8, 4) != [0; 4] {
                s = (s + 1) % self.size;
            }
            fake::write_u32(Self::TABLE + u64::from(s) * 8, h);
            fake::write_u32(Self::TABLE + u64::from(s) * 8 + 4, i);
            self.bools.push(h);
            fake::write_u32(Self::MGR + flag_layout::BOOL.at + 8, i + 1);
        }

        /// The Bool of that hash set to `v`.
        fn set_bool(&self, h: u32, v: u8) {
            let c = flag_layout::BOOL;
            let i = self.bools.iter().position(|&b| b == h).expect("a Bool of the save") as u64;
            fake::write(Self::BOOLS + i * c.stride + c.value, &[v]);
        }

        /// The Bool64bitKey entry `i`'s id, its value at 0.
        fn set_id(i: u64, id: u64) {
            fake::write_u64(Self::ENTRIES + i * flag_layout::BOOL64_STRIDE, id);
            fake::write(Self::ENTRIES + i * flag_layout::BOOL64_STRIDE + flag_layout::BOOL64_VALUE, &[0]);
        }

        /// The Bool64bitKey entry `i`'s value.
        fn set_entry(i: u64, v: u8) {
            fake::write(Self::ENTRIES + i * flag_layout::BOOL64_STRIDE + flag_layout::BOOL64_VALUE, &[v]);
        }
    }

    /// A chest's Bool's hash: `IsTreasureBoxOpen.<id, in decimal>`.
    fn chest(id: u64) -> u32 {
        flags::hash(format!("IsTreasureBoxOpen.{id}").as_bytes())
    }

    /// One poll: the resets and the checks' ids it told.
    fn polled(main: &MainThread) -> (u32, Vec<u64>) {
        let mut t = Told::default();
        poll(main, &mut t);
        (t.resets, t.checks)
    }

    /// Whether the chest reads as done (`flags.placement`).
    fn done(id: u64) -> Option<bool> {
        GameData::current()?.placement(id, &mut flags::Bool64Cursor::default())
    }

    /// A game chest keeps its opened state in a Bool flag of its own, `IsTreasureBoxOpen.<its placement id, in
    /// decimal>`, not in its Bool64bitKey entry (which the save has for it, and which stays 0): a chest opened in play
    /// is a check, one a save loaded has open is not, nor one the game's flags take while a map loads. The values a
    /// load or a map's load brings after the reset are told by another reset, for a tracker to read them. The ids are
    /// made up.
    #[test]
    fn a_chest_opened_is_a_check_and_one_a_load_gives_is_not() {
        let _one = lock(&WATCHING);
        const CHEST_A: u64 = 0x0a1b_2c3d_4e5f_6071;
        const CHEST_B: u64 = 0xf7e6_d5c4_b3a2_9180;
        const CHEST_C: u64 = 0x1357_9bdf_0246_8ace;
        const HEART: u64 = 0x2468_ace0_1357_9bdf;
        let loading = crate::layout::state::FLAG_LOADING_BANC;
        let save = FakeSave::new(
            &[CHEST_A, CHEST_B, CHEST_C, HEART],
            &[chest(CHEST_A), chest(CHEST_B), chest(CHEST_C), loading],
            16,
        );
        let main = MainThread::for_tests();
        watch(&main, true);
        assert_eq!(polled(&main), (1, vec![]), "the places taken as the watch went on");
        save.set_bool(chest(CHEST_A), 1);
        assert_eq!(polled(&main), (0, vec![CHEST_A]), "chest A opened in play: its Bool 0 to 1 is a check");
        assert_eq!(polled(&main), (0, vec![]), "told once");

        // a save loaded (the game's save.load reached) that has chest B open: no check. The game writes the save's
        // Bools in the frames after save.load, before Link's update runs again (from the title, or the pause menu):
        // a reset once they are there, for a tracker to read chest B open
        LOADS.fetch_add(1, Ordering::Release);
        assert_eq!(polled(&main), (1, vec![]), "a save's load: the places taken anew, nothing told");
        assert_eq!(done(CHEST_B), Some(false), "chest B not written yet");
        fake::advance(1_000_000_000);
        save.set_bool(chest(CHEST_B), 1);
        assert_eq!(polled(&main), (1, vec![]), "a save's chest written before Link plays again: a reset, no check");
        assert_eq!(done(CHEST_B), Some(true), "what a tracker reads at that reset");
        assert_eq!(polled(&main), (0, vec![]), "told once");
        crate::player::seen(1);
        assert_eq!(polled(&main), (0, vec![]), "Link in play again: still nothing");

        // the game's flags taken while a map loads (its loading flag set): no check either, a reset for each change
        save.set_bool(loading, 1);
        save.set_bool(chest(CHEST_A), 0);
        assert_eq!(polled(&main), (1, vec![]), "chest A shut while the map loads");
        save.set_bool(chest(CHEST_A), 1);
        assert_eq!(polled(&main), (1, vec![]), "set while the map loads: a save's, not an opening");
        save.set_bool(loading, 0);
        assert_eq!(polled(&main), (0, vec![]), "the load over: nothing");

        // chest C's Bool and its Bool64bitKey entry both set in one frame: one check
        save.set_bool(chest(CHEST_C), 1);
        FakeSave::set_entry(2, 1);
        assert_eq!(polled(&main), (0, vec![CHEST_C]), "told once");
        watch(&main, false);
    }

    /// A chest opened while the host reads Link as stopped (his update not seen for a while, no event, no map
    /// loading: a long frame, or the pause menu's own read) is held, not taken as it is: it is told once he plays
    /// again. Only a load (a save's, a map's) takes the values as they are. The ids are made up.
    #[test]
    fn a_chest_opened_while_link_reads_stopped_is_told_when_he_plays() {
        let _one = lock(&WATCHING);
        const CHEST_A: u64 = 0x0a1b_2c3d_4e5f_6071;
        let save = FakeSave::new(&[CHEST_A], &[chest(CHEST_A)], 16);
        let main = MainThread::for_tests();
        watch(&main, true);
        assert_eq!(polled(&main), (1, vec![]), "the places taken as the watch went on");
        fake::advance(1_000_000_000);
        save.set_bool(chest(CHEST_A), 1);
        assert_eq!(polled(&main), (0, vec![]), "Link read as stopped: held");
        crate::player::seen(1);
        assert_eq!(polled(&main), (0, vec![CHEST_A]), "he plays again: the check told");
        watch(&main, false);
    }

    /// The watch is turned on at a frame's end and first polled a game update later. Turned on while Link plays, no
    /// load's values are on their way: a chest opened in that update is a check, as a Bool64bitKey flag set then is,
    /// beside the reset that tells the new baseline. Turned on while he does not play (a save loading), the values
    /// that come are still the load's: a reset, no check. The ids are made up.
    #[test]
    fn a_chest_opened_before_the_watchs_first_poll_is_told() {
        let _one = lock(&WATCHING);
        const CHEST_A: u64 = 0x0a1b_2c3d_4e5f_6071;
        const CHEST_B: u64 = 0xf7e6_d5c4_b3a2_9180;
        const HEART: u64 = 0x2468_ace0_1357_9bdf;
        let save = FakeSave::new(&[CHEST_A, CHEST_B, HEART], &[chest(CHEST_A), chest(CHEST_B)], 16);
        let main = MainThread::for_tests();
        watch(&main, true);
        save.set_bool(chest(CHEST_A), 1);
        FakeSave::set_entry(2, 1);
        assert_eq!(polled(&main), (1, vec![HEART, CHEST_A]), "both since the watch went on, in play: both told");
        assert_eq!(polled(&main), (0, vec![]), "told once");
        watch(&main, false);

        // (Link's update not seen for a while: a save loading)
        fake::advance(1_000_000_000);
        watch(&main, true);
        save.set_bool(chest(CHEST_B), 1);
        assert_eq!(polled(&main), (1, vec![]), "turned on in a load: chest B is the load's, a reset and no check");
        crate::player::seen(1);
        assert_eq!(polled(&main), (0, vec![]), "Link in play: nothing more");
        watch(&main, false);
    }

    /// A save loaded from the pause menu reaches neither save.load nor the container (seen in the game: the save's
    /// chest Bools change after its map's load, while Link plays): a lasting chest back to 0 is a load's, as a lasting
    /// Bool64bitKey flag back to 0 is the scan's. That poll tells a reset and no check (a chest the loaded save has
    /// open is not an opening); a chest the game resets by itself back to 0 is only noted. The ids are made up.
    #[test]
    fn a_lasting_chest_back_to_0_is_a_load_a_reset_and_no_check() {
        let _one = lock(&WATCHING);
        const CHEST_A: u64 = 0x0a1b_2c3d_4e5f_6071;
        const CHEST_B: u64 = 0xf7e6_d5c4_b3a2_9180;
        const AGAIN: u64 = 0x1357_9bdf_0246_8ace;
        let save = FakeSave::new(&[CHEST_A, CHEST_B, AGAIN], &[chest(CHEST_A), chest(CHEST_B), chest(AGAIN)], 16);
        // (a chest the game shuts again: its Bool64bitKey entry resets)
        fake::write(FakeSave::ENTRIES + 2 * flag_layout::BOOL64_STRIDE + layout::BOOL64_RESETS as u64, &[1]);
        let main = MainThread::for_tests();
        watch(&main, true);
        assert_eq!(polled(&main), (1, vec![]), "the places taken as the watch went on");
        save.set_bool(chest(CHEST_A), 1);
        save.set_bool(chest(AGAIN), 1);
        assert_eq!(polled(&main), (0, vec![CHEST_A, AGAIN]), "both opened in play");
        save.set_bool(chest(AGAIN), 0);
        assert_eq!(polled(&main), (0, vec![]), "the chest shut again by the game: only noted");

        // (a save loaded from the pause menu, in play: chest A shut in it, chest B open)
        save.set_bool(chest(CHEST_A), 0);
        save.set_bool(chest(CHEST_B), 1);
        assert_eq!(polled(&main), (1, vec![]), "a lasting chest back to 0: a load's, a reset and no check");
        assert_eq!((done(CHEST_A), done(CHEST_B)), (Some(false), Some(true)), "what a tracker reads then");
        assert_eq!(polled(&main), (0, vec![]), "told once");
        save.set_bool(chest(CHEST_A), 1);
        assert_eq!(polled(&main), (0, vec![CHEST_A]), "chest A opened again: told");
        watch(&main, false);
    }

    /// What an edit of the Progress pages changes is neither the player's check nor a save loaded, which would give the
    /// mods' grants again: a chest, a place (a Gold Skulltula) and a song, each taken back and given again, by the
    /// edit's own writes. Once a map loaded since, a place back to 0 is a load's again. The ids are made up.
    #[test]
    fn what_an_edit_changes_is_no_check_and_no_load() {
        use crate::edits::{Outcome, Write, made};
        const CHEST: u64 = 0x0a1b_2c3d_4e5f_6071;
        const PLACE: u64 = 0x2468_ace0_1357_9bdf;
        const SETTER: u64 = 0x8e60_0000;
        let _one = lock(&WATCHING);
        let songs = Songs::new(vec!["Item_Melody_Test".into()]);
        let (song, loading) = (songs.flags[0], crate::layout::state::FLAG_LOADING_BANC);
        let save = FakeSave::new(&[CHEST, PLACE], &[chest(CHEST), song, loading], 16);
        fake::add_function(SETTER, |_| host_sys::call::CallResult::default());
        locations::set(Location::flags_setBool, SETTER);
        let main = MainThread::for_tests();
        let told = || {
            let r = poll_report(&main, &songs);
            // (the song's grants alone: the list is the process's, and a test running beside this one adds its own)
            let grants = r.grants.iter().filter(|g| songs.names.contains(&g.item)).count();
            (r.checks.iter().map(|c| c.id).collect::<Vec<_>>(), r.reloaded.is_some(), grants)
        };
        // (an edit writes; the game takes a Bool at its next update: the save's set here as it would)
        let edit = |w: Write| {
            let data = GameData::current().expect("a save");
            assert_eq!(made(data, vec![w], Vec::new()), Outcome::Applied { missed: 0 });
        };
        watch(&main, true);
        save.set_bool(song, 1);
        told();
        save.set_bool(chest(CHEST), 1);
        FakeSave::set_entry(1, 1);
        assert_eq!(told(), (vec![PLACE, CHEST], false, 0), "both done by the player: checks");
        for on in [false, true] {
            edit(Write::Bool { hash: chest(CHEST), on });
            save.set_bool(chest(CHEST), u8::from(on));
            let r = poll_report(&main, &songs);
            assert!(r.checks.is_empty() && r.reloaded.is_none() && r.checks_reset, "the chest, {on}");
            edit(Write::Bool64 { key: PLACE, on });
            let r = poll_report(&main, &songs);
            assert!(r.checks.is_empty() && r.reloaded.is_none() && r.checks_reset, "the place, {on}");
        }
        assert_eq!(told(), (vec![], false, 0), "nothing more");
        // (both taken back by an edit, then done by the player at once: a check each, told once)
        edit(Write::Bool { hash: chest(CHEST), on: false });
        edit(Write::Bool64 { key: PLACE, on: false });
        save.set_bool(chest(CHEST), 0);
        assert_eq!(told(), (vec![], false, 0), "both taken back");
        save.set_bool(chest(CHEST), 1);
        FakeSave::set_entry(1, 1);
        assert_eq!(told(), (vec![PLACE, CHEST], false, 0), "both done again by the player: checks");
        assert_eq!(told(), (vec![], false, 0), "told once");
        // (two edits of one flag, the game taking them an update apart: each one's change is its own)
        edit(Write::Bool { hash: chest(CHEST), on: false });
        edit(Write::Bool { hash: chest(CHEST), on: true });
        for v in [0, 1] {
            save.set_bool(chest(CHEST), v);
            assert_eq!(told(), (vec![], false, 0), "an edit's, to {v}");
        }
        // (a place an edit clears that is clear already: nothing to see, and the player's check after it is told)
        for _ in 0..2 {
            edit(Write::Bool64 { key: PLACE, on: false });
            assert_eq!(told(), (vec![], false, 0), "cleared by an edit");
        }
        FakeSave::set_entry(1, 1);
        assert_eq!(told(), (vec![PLACE], false, 0), "the player's");
        // (a song told twice, by its gift and by its switch, is one change: the next one back is a load's)
        note_edit(Edited::Switch(song), false);
        edit(Write::Bool { hash: song, on: false });
        save.set_bool(song, 0);
        assert!(!told().1, "a song an edit took back");
        save.set_bool(song, 1);
        told();
        save.set_bool(song, 0);
        assert!(told().1, "a song forgotten since: a save's");
        // (an edit's change first seen as a map starts to load is the edit's still)
        edit(Write::Bool64 { key: PLACE, on: false });
        save.set_bool(loading, 1);
        assert!(!told().1, "cleared by an edit, then a map loads");
        save.set_bool(loading, 0);
        FakeSave::set_entry(1, 1);
        told();
        save.set_bool(loading, 1);
        told();
        save.set_bool(loading, 0);
        FakeSave::set_entry(1, 0);
        assert!(told().1, "a map loaded since: a place back to 0 is a save's");
        watch(&main, false);
    }

    /// A save's load seen (save.load) in a poll that cannot read the places (the container's count at 0 while the
    /// game makes it anew) is still that save's load at the next poll that reads them, though they are at the same
    /// address with the same ids: the places taken anew and a reset told, and what the save has done (a heart, an open
    /// chest) is no check. The ids are made up.
    #[test]
    fn a_load_seen_while_the_places_are_not_read_is_told_once_they_are() {
        let _one = lock(&WATCHING);
        const CHEST_A: u64 = 0x0a1b_2c3d_4e5f_6071;
        const CHEST_B: u64 = 0xf7e6_d5c4_b3a2_9180;
        const HEART: u64 = 0x2468_ace0_1357_9bdf;
        let save = FakeSave::new(&[CHEST_A, CHEST_B, HEART], &[chest(CHEST_A), chest(CHEST_B)], 16);
        let count = |n: u32| fake::write_u32(FakeSave::MGR + flag_layout::BOOL64_AT, n);
        let main = MainThread::for_tests();
        watch(&main, true);
        assert_eq!(polled(&main), (1, vec![]), "the places taken as the watch went on");
        save.set_bool(chest(CHEST_A), 1);
        assert_eq!(polled(&main), (0, vec![CHEST_A]), "chest A opened in play");

        // (a save loaded that has the heart and chest B too: its load seen while the places are not read)
        count(0);
        LOADS.fetch_add(1, Ordering::Release);
        assert_eq!(polled(&main), (0, vec![]), "the load seen, no place read: nothing to tell yet");
        FakeSave::set_entry(2, 1);
        save.set_bool(chest(CHEST_B), 1);
        count(3);
        assert_eq!(polled(&main), (1, vec![]), "the places read again: the load's reset, no check");
        assert_eq!((done(CHEST_B), done(HEART)), (Some(true), Some(true)), "what a tracker reads at that reset");
        assert_eq!(polled(&main), (0, vec![]), "told once");
        watch(&main, false);
    }

    /// A chest the game shuts again by itself (its Bool64bitKey entry resets) is a check at each
    /// opening, with `resets` as its entry says; a lasting chest's check says `resets: false`. The ids are made up.
    #[test]
    fn a_chest_the_game_resets_is_told_at_each_opening_with_its_entrys_resets() {
        /// The checks a poll told: each id and its `resets`.
        #[derive(Default)]
        struct Kinds(Vec<(u64, bool)>);
        impl Sink for Kinds {
            fn checked(&mut self, check: &Check) {
                self.0.push((check.id, check.resets));
            }
        }
        let _one = lock(&WATCHING);
        const CHEST_A: u64 = 0x0a1b_2c3d_4e5f_6071;
        const AGAIN: u64 = 0x1357_9bdf_0246_8ace;
        let save = FakeSave::new(&[CHEST_A, AGAIN], &[chest(CHEST_A), chest(AGAIN)], 16);
        fake::write(FakeSave::ENTRIES + flag_layout::BOOL64_STRIDE + layout::BOOL64_RESETS as u64, &[1]);
        let main = MainThread::for_tests();
        let told = || {
            let mut k = Kinds::default();
            poll(&main, &mut k);
            k.0
        };
        watch(&main, true);
        assert_eq!(told(), vec![], "the places taken as the watch went on");
        save.set_bool(chest(CHEST_A), 1);
        save.set_bool(chest(AGAIN), 1);
        assert_eq!(told(), vec![(CHEST_A, false), (AGAIN, true)], "each with its entry's resets");
        for _ in 0..3 {
            save.set_bool(chest(AGAIN), 0);
            assert_eq!(told(), vec![], "shut again by the game: nothing told");
            save.set_bool(chest(AGAIN), 1);
            assert_eq!(told(), vec![(AGAIN, true)], "opened again: one check");
            assert_eq!(told(), vec![], "told once");
        }
        watch(&main, false);
    }

    /// The chests' list follows the save's places: a container rewritten in place (same address, same count, other
    /// ids: the scan's reload) makes the list anew, so a chest of the new places is watched; and a Bool table grown in
    /// play keeps each chest's last value, so a chest opened in that frame is still told. The ids are made up.
    #[test]
    fn the_chests_list_follows_a_rewritten_container_and_a_grown_table() {
        let _one = lock(&WATCHING);
        const CHEST_A: u64 = 0x0a1b_2c3d_4e5f_6071;
        const CHEST_C: u64 = 0x1357_9bdf_0246_8ace;
        const CHEST_D: u64 = 0x5a5a_0f0f_3c3c_9696;
        const OTHER: u32 = 0x1234_5678;
        let mut save = FakeSave::new(&[CHEST_A, CHEST_C], &[chest(CHEST_A), chest(CHEST_C), chest(CHEST_D)], 16);
        let main = MainThread::for_tests();
        watch(&main, true);
        assert_eq!(polled(&main), (1, vec![]), "the places taken as the watch went on");

        // (the Bool table grows by one Bool as chest A opens)
        save.add_bool(OTHER);
        save.set_bool(chest(CHEST_A), 1);
        assert_eq!(polled(&main), (0, vec![CHEST_A]), "the table grown: chest A's opening still told");

        // (the container rewritten in place: chest D where chest C was)
        FakeSave::set_id(1, CHEST_D);
        assert_eq!(polled(&main), (1, vec![]), "another id in a place: a reload");
        assert_eq!(polled(&main), (0, vec![]), "Link in play: nothing");
        save.set_bool(chest(CHEST_D), 1);
        assert_eq!(polled(&main), (0, vec![CHEST_D]), "chest D opened: watched");
        watch(&main, false);
    }

    /// The Bool container's header not read for a poll (here its table's size at 0) while the Bool64bitKey container
    /// still compares: the chests keep their last values and are not read from their old addresses, so a chest opened
    /// meanwhile is told once the table is read again. A save's load in such a gap knows no chest at its reset: the
    /// chests it has open are told by another reset once they are read. The ids are made up.
    #[test]
    fn a_chest_opened_while_the_bool_table_is_not_read_is_told_once_it_is() {
        let _one = lock(&WATCHING);
        const CHEST_A: u64 = 0x0a1b_2c3d_4e5f_6071;
        const CHEST_B: u64 = 0xf7e6_d5c4_b3a2_9180;
        let save = FakeSave::new(&[CHEST_A, CHEST_B], &[chest(CHEST_A), chest(CHEST_B)], 16);
        let size = |n: u32| fake::write_u32(FakeSave::MGR + flag_layout::BOOL.at + 36, n);
        let main = MainThread::for_tests();
        watch(&main, true);
        assert_eq!(polled(&main), (1, vec![]), "the places taken as the watch went on");

        size(0);
        assert_eq!(polled(&main), (0, vec![]), "the Bool table not read: nothing told");
        save.set_bool(chest(CHEST_A), 1);
        assert_eq!(polled(&main), (0, vec![]), "nor read from the old addresses");
        size(16);
        assert_eq!(polled(&main), (0, vec![CHEST_A]), "the table read again: chest A's opening told");
        assert_eq!(polled(&main), (0, vec![]), "told once");

        // (a save's load while the table is not read: chest A shut in it, chest B open)
        size(0);
        LOADS.fetch_add(1, Ordering::Release);
        assert_eq!(polled(&main), (1, vec![]), "a save's load: its reset, no chest read");
        save.set_bool(chest(CHEST_A), 0);
        save.set_bool(chest(CHEST_B), 1);
        size(16);
        assert_eq!(polled(&main), (1, vec![]), "the table read again, chest B open: a reset, no check");
        assert_eq!((done(CHEST_A), done(CHEST_B)), (Some(false), Some(true)), "what a tracker reads at that reset");
        assert_eq!(polled(&main), (0, vec![]), "told once");
        watch(&main, false);
    }

    /// The bulk limit ([`layout::SCAN_MAX`]) holds for a poll's checks all together, the chests' and the container's:
    /// past it, no check is told, only the reset (as `checksReset` says). The ids are made up.
    #[test]
    fn the_bulk_limit_holds_for_the_chests_and_the_container_together() {
        let _one = lock(&WATCHING);
        let max = layout::SCAN_MAX as usize;
        let chests: Vec<u64> = (0..=max as u64).map(|i| 0x7000_0000_0000_0000 + i).collect();
        let others: Vec<u64> = (0..max as u64).map(|i| 0x6000_0000_0000_0000 + i).collect();
        let ids: Vec<u64> = chests.iter().chain(&others).copied().collect();
        let bools: Vec<u32> = chests.iter().map(|&id| chest(id)).collect();
        let main = MainThread::for_tests();
        // (half the limit and more of each, past it together; every chest, past it alone, and one other place)
        for (opened, taken, what) in [
            (max / 2 + 8, max / 2 + 8, "past the limit together: the reset alone"),
            (max + 1, 1, "the chests past the limit: no check of the other place either"),
        ] {
            let save = FakeSave::new(&ids, &bools, 256);
            watch(&main, true);
            assert_eq!(polled(&main), (1, vec![]), "the places taken as the watch went on");
            for &id in &chests[..opened] {
                save.set_bool(chest(id), 1);
            }
            for i in 0..taken {
                FakeSave::set_entry((chests.len() + i) as u64, 1);
            }
            assert_eq!(polled(&main), (1, vec![]), "{what}");
            watch(&main, false);
        }
    }

    /// The Treasure Chest Shop's chests keep no opened state (seen in the game): at an opening no Bool64bitKey entry
    /// and no `IsTreasureBoxOpen` Bool changes, but the game sets `MiniGame_ChoiceTreasure_OpenedEitherBox` for some
    /// ten frames while the event the chest started plays (its actor `Obj_HrlCity_Shop_TBox_A_01`, each of the
    /// shop's chests a placement of its own). Each opening is a check of that chest, with `resets` (the game sets the
    /// rooms anew each round). The ids are made up.
    #[test]
    fn a_treasure_chest_shop_opening_is_a_check_of_its_chest() {
        use crate::layout::{actors as la, flags as lf, rewards as lr, state as ls};
        #[derive(Default)]
        struct Kinds(Vec<(u64, bool)>);
        impl Sink for Kinds {
            fn checked(&mut self, check: &Check) {
                self.0.push((check.id, check.resets));
            }
        }
        let _one = lock(&WATCHING);
        const CHEST_A: u64 = 0x0a1b_2c3d_4e5f_6071;
        const SHOP_A: u64 = 0x1234_5678_9abc_def0;
        const SHOP_B: u64 = 0x0fed_cba9_8765_4321;
        const EVENTS: u64 = 0x8e50_0000;
        let opened = flags::hash(b"MiniGame_ChoiceTreasure_OpenedEitherBox");
        let save = FakeSave::new(&[CHEST_A], &[chest(CHEST_A), opened], 16);
        // (the event manager's event, its starter an actor of a placement)
        fake::map(EVENTS, 0x2000);
        let (slot, holder, events, event, handle) =
            (EVENTS, EVENTS + 0x10, EVENTS + 0x20, EVENTS + 0x100, EVENTS + 0x200);
        let (actor, record, file) = (EVENTS + 0x400, EVENTS + 0x800, EVENTS + 0xc00);
        locations::set(Location::state_eventMgr, slot);
        fake::write_u64(slot, holder);
        fake::write_u64(holder, events);
        fake::write_u64(event + lr::EVENT_STARTER + la::LINK_HANDLE.offset(), handle);
        fake::write_u32(event + lr::EVENT_STARTER + la::LINK_ID.offset(), 0x21);
        fake::write_u64(handle + la::HANDLE_ACTOR.offset(), actor);
        fake::write_u32(handle + la::HANDLE_ID.offset(), 0x21);
        fake::write_u32(actor + la::ID.offset(), 0x21);
        fake::write_u32(actor + la::STATE.offset(), 4);
        fake::write_u64(actor + lf::ACTOR_PLACEMENT.offset(), record);
        fake::write_u64(actor + crate::layout::rules::ACTOR_FILE.offset(), file);
        // (made-up flags with bit 3 clear)
        fake::write_u32(record + lf::PLACEMENT_FLAGS.offset(), 0x0000_0071);
        let starts = |name: &str, id: u64| {
            fake::write(file, &[name.as_bytes(), &[0]].concat());
            fake::write_u64(record + lf::PLACEMENT_ID.offset(), id);
            fake::write_u64(events + ls::EVENTMGR_EVENT.offset(), event);
        };
        let ends = || fake::write_u64(events + ls::EVENTMGR_EVENT.offset(), 0);
        let main = MainThread::for_tests();
        let told = || {
            let mut k = Kinds::default();
            poll(&main, &mut k);
            k.0
        };
        watch(&main, true);
        // (a chest opened as the watch went on, before its first poll: the flag was read low then)
        starts("Obj_HrlCity_Shop_TBox_A_01", SHOP_A);
        save.set_bool(opened, 1);
        assert_eq!(told(), vec![(SHOP_A, true)], "the opening: a check of that chest, which the game sets back");
        assert_eq!(told(), vec![], "told once while the flag stays up");
        save.set_bool(opened, 0);
        ends();
        assert_eq!(told(), vec![], "the flag down");
        // (the next round: another of the shop's chests)
        starts("Obj_HrlCity_Shop_TBox_A_01", SHOP_B);
        assert_eq!(told(), vec![], "the chest's event, the flag not up yet");
        save.set_bool(opened, 1);
        assert_eq!(told(), vec![(SHOP_B, true)], "each opening is a check");
        save.set_bool(opened, 0);
        ends();
        assert_eq!(told(), vec![]);
        // (the flag up in an event another actor started: no chest to name)
        starts("Npc_Hylia_022_Shop_Child", SHOP_A);
        save.set_bool(opened, 1);
        assert_eq!(told(), vec![], "not the shop's chest: nothing told");
        save.set_bool(opened, 0);
        ends();
        save.set_bool(chest(CHEST_A), 1);
        assert_eq!(told(), vec![(CHEST_A, false)], "a game chest is told as before");
        // (a save's load seen while the places are not read: the poll that takes them is the load's)
        let count = |n: u32| fake::write_u32(FakeSave::MGR + flag_layout::BOOL64_AT, n);
        count(0);
        LOADS.fetch_add(1, Ordering::Release);
        assert_eq!(told(), vec![], "the load seen, no place read");
        starts("Obj_HrlCity_Shop_TBox_A_01", SHOP_A);
        save.set_bool(opened, 1);
        count(1);
        assert_eq!(told(), vec![], "the flag up in the poll that takes the load's places: the load's, not told");
        save.set_bool(opened, 0);
        ends();
        watch(&main, false);
    }

    #[test]
    fn a_continuous_load_request_replays_grants_once() {
        let mut p = PollState::new();
        assert!(!p.began_load(0));
        assert!(p.began_load(1));
        assert!(!p.began_load(3));
        assert!(!p.began_load(4));
        assert!(!p.began_load(4));
        assert!(p.began_load(5));
    }

    #[test]
    fn reasons_map_both_ways() {
        assert_eq!(Reason::of_game(9), Reason::Script);
        assert_eq!(Reason::of_game(99), Reason::Unknown);
        assert_eq!(Reason::Bought.game_value(), Some(5));
        assert_eq!(Reason::Learned.game_value(), None);
        for (g, r) in REASONS {
            assert_eq!(Reason::of_game(g), r);
        }
        assert_eq!(Reason::Unknown.index(), 13, "the schema's order");
    }

    #[test]
    fn item_names_are_actor_names() {
        assert!(name_ok("Item_Bomb"));
        assert!(!name_ok(""));
        assert!(!name_ok("Item Bomb"));
        assert!(!name_ok(&"a".repeat(64)));
        assert!(name_ok(&"a".repeat(63)));
    }

    #[test]
    fn dungeon_items_name_their_flags() {
        let d = dungeon("Item_Dungeon_SmallKey_ForestTemple").expect("a small key");
        assert_eq!(d.kind, DungeonKind::SmallKey);
        assert_eq!(d.flag, flags::hash(b"DungeonInfo.ForestTemple.SmallKeyNum"));
        assert_eq!(d.total, flags::hash(b"DungeonInfo.ForestTemple.SmallKeyTotalNum"));
        assert_eq!(dungeon("Item_Dungeon_Map_X").map(|d| d.flag), Some(flags::hash(b"DungeonInfo.X.IsGetMap")));
        assert!(dungeon("Item_Dungeon_Map_").is_none());
        assert!(dungeon("Item_Dungeon_Map_Bad_Name").is_none());
        assert!(dungeon("Item_Dungeon_Sword_X").is_none());
        assert!(!dungeon_item("Item_Bomb"));
    }

    fn entry(id: u64, value: u8, resets: u8) -> [u8; 16] {
        let mut e = [0u8; 16];
        e[..8].copy_from_slice(&id.to_le_bytes());
        e[12] = value;
        e[15] = resets;
        e
    }

    fn container(entries: &[[u8; 16]]) -> Vec<u8> {
        entries.concat()
    }

    #[test]
    fn a_scan_reports_each_flag_set_and_takes_a_lasting_flag_cleared_as_a_load() {
        let mut s = Scan::new();
        let mut seen = Vec::new();
        let mut note = |c: Check| seen.push((c.id, c.resets, c.map));
        let a = container(&[entry(1, 0, 0), entry(2, 0, 1), entry(3, 1, 0)]);
        assert_eq!(s.pass(0x9000, &a, "M", &mut note), ScanOutcome::First);
        let b = container(&[entry(1, 1, 0), entry(2, 1, 1), entry(3, 1, 0)]);
        assert_eq!(s.pass(0x9000, &b, "M", &mut note), ScanOutcome::Compared);
        let c = container(&[entry(1, 1, 0), entry(2, 0, 1), entry(3, 1, 0)]);
        assert_eq!(s.pass(0x9000, &c, "M", &mut note), ScanOutcome::Compared, "a resettable flag cleared");
        let d = container(&[entry(1, 0, 0), entry(2, 0, 1), entry(3, 1, 0)]);
        assert_eq!(s.pass(0x9000, &d, "M", &mut note), ScanOutcome::Reloaded, "a lasting flag cleared");
        assert_eq!(s.pass(0x9100, &d, "M", &mut note), ScanOutcome::Reloaded, "another container");
        let e = container(&[entry(9, 0, 0), entry(2, 0, 1), entry(3, 1, 0)]);
        assert_eq!(s.pass(0x9100, &e, "M", &mut note), ScanOutcome::Reloaded, "another id in a place");
        assert_eq!(seen, [(1, false, "M".to_owned()), (2, true, "M".to_owned())]);
    }

    #[test]
    fn more_checks_at_once_than_the_player_makes_is_a_load() {
        let mut s = Scan::new();
        let none: Vec<_> = (1..=65).map(|i| entry(i, 0, 0)).collect();
        let all: Vec<_> = (1..=65).map(|i| entry(i, 1, 0)).collect();
        let mut n = 0;
        s.pass(0x9000, &container(&none), "", &mut |_| n += 1);
        assert_eq!(s.pass(0x9000, &container(&all), "", &mut |_| n += 1), ScanOutcome::Reloaded);
        assert_eq!(n, 0);
    }

    #[test]
    fn a_give_or_take_inside_the_pouchs_own_add_is_not_now() {
        let _one = lock(&WATCHING);
        // (Q5: a mod's listener of items.pouchAdd calling items.remove or items.give: the game's add would run inside
        // itself and the outer add's tag be lost; it is refused before the game is called)
        let main = MainThread::for_tests();
        let none = Songs { names: Vec::new(), flags: Vec::new() };
        let mut raw = guest::Ctx::zeroed();
        let mut g = GuestCtx::new(&mut raw);
        site_add(&mut g, WATCH_EPOCH.load(Ordering::Acquire));
        assert_eq!(take_of(&main, &none, "Item_Bomb", 1, false), Err(GiveError::NotNow));
        assert!(matches!(give_of(&main, &none, "Item_Bomb", 1, 3, true, false), Err(GiveError::NotNow)));
        assert_eq!(ADDS.with_borrow(|a| (a.depth, a.tag)), (1, 0), "the add under way untouched");
        site_added(&mut g, WATCH_EPOCH.load(Ordering::Acquire));
        assert!(!adding_here(), "its return seen: gives and takes go to the game again");
        ADDS.with_borrow_mut(|a| *a = Adds::default());
    }

    #[test]
    fn an_add_is_matched_to_its_return_on_its_thread() {
        let _one = lock(&WATCHING);
        let mut raw = guest::Ctx::zeroed();
        let mut g = GuestCtx::new(&mut raw);
        ADDS.with_borrow_mut(|a| (a.tag, a.giving) = (7, true));
        site_add(&mut g, WATCH_EPOCH.load(Ordering::Acquire));
        site_add(&mut g, WATCH_EPOCH.load(Ordering::Acquire));
        g.set_x(0, 0);
        site_added(&mut g, WATCH_EPOCH.load(Ordering::Acquire));
        assert!(!ADDS.with_borrow(|a| a.added), "the inner add did not add");
        g.set_x(0, 1);
        site_added(&mut g, WATCH_EPOCH.load(Ordering::Acquire));
        assert!(ADDS.with_borrow(|a| a.added), "the outer one did");
        site_added(&mut g, WATCH_EPOCH.load(Ordering::Acquire));
        assert_eq!(ADDS.with_borrow(|a| a.depth), 0, "a return with no entry seen is left");
        ADDS.with_borrow_mut(|a| *a = Adds::default());
    }

    #[test]
    fn rearming_ignores_an_unmatched_pouch_add_from_an_older_watch() {
        let mut raw = guest::Ctx::zeroed();
        let mut g = GuestCtx::new(&mut raw);
        site_add(&mut g, 1);
        site_added(&mut g, 3);
        site_add(&mut g, 3);
        assert_eq!(ADDS.with_borrow(|a| a.depth), 1);
        site_added(&mut g, 3);
        assert_eq!(ADDS.with_borrow(|a| a.depth), 0);
        ADDS.with_borrow_mut(|a| *a = Adds::default());
    }

    const STACK: u64 = 0x8b00_0000;

    #[test]
    fn the_pouch_change_builds_its_event_below_the_stack() {
        fake::reset();
        locations::reset();
        fake::map(STACK, 0x2000);
        let (pouch_slot, pouch, state_slot, state, db, info) =
            (STACK + 0x1000, STACK + 0x1100, STACK + 0x1008, STACK + 0x1200, STACK + 0x1010, STACK + 0x1018);
        fake::write_u64(pouch_slot, pouch);
        fake::write_u64(pouch, 1);
        fake::write_u64(state_slot, state);
        fake::write_u64(state, 1);
        fake::write_u64(db, 1);
        fake::write_u64(info, 1);
        locations::set(Location::items_pouch, pouch_slot);
        locations::set(Location::items_pouchState, state_slot);
        locations::set(Location::items_actorDb, db);
        locations::set(Location::items_actorInfo, info);
        locations::set(Location::items_reasonScript, 0x8c00_0000);
        fake::add_function(0x8d00_0000, |_| CallResult::default());
        locations::set(Location::items_addOrRemove, 0x8d00_0000);
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = STACK + 0xf08;
        let mut g = GuestCtx::new(&mut raw);
        assert_eq!(pouch_change(&mut g, "Item_Bomb", 3), Some(0));
        let event = (STACK + 0xf08 - 0xe0) & !0xf;
        assert_eq!(fake::read(event + 0x80, 10), b"Item_Bomb\0");
        assert_eq!(fake::read(event + 0x20, 8), (event + 0x60).to_le_bytes());
        assert_eq!(fake::read(event + 0x60, 8), (event + 0x80).to_le_bytes());
        assert_eq!(fake::read(event + 0x68, 8), 0x8c00_0000u64.to_le_bytes());
        assert_eq!(fake::read(event + 0x70, 4), 3u32.to_le_bytes());
        assert_eq!(pouch_change(&mut g, "Item_Bomb", 0), None, "nothing to change");
        fake::write_u64(state, 0);
        assert_eq!(pouch_change(&mut g, "Item_Bomb", 3), None, "the pouch's state is not made yet");
    }

    /// The pickup window's screen and its look-up, as the game's UI has them: the screens' slot holds a holder of the
    /// manager, whose look-up answers the window's key with the screen (and 0 for another key or manager). The
    /// addresses are each distinct, so a look-up given the wrong one finds nothing.
    const SCREENS_SLOT: u64 = STACK + 0x1400;
    const HOLDER: u64 = STACK + 0x1410;
    const MANAGER: u64 = STACK + 0x1420;
    const SCREEN: u64 = STACK + 0x1800;
    const LOOK_UP: u64 = 0x8d10_0000;
    const WINDOW: u64 = 0x8d20_0000;

    fn pick_up_ui() {
        fake::reset();
        locations::reset();
        fake::map(STACK, 0x2000);
        fake::write_u64(SCREENS_SLOT, HOLDER);
        fake::write_u64(HOLDER, MANAGER);
        locations::set(Location::saves_screenMgrRef, SCREENS_SLOT);
        fake::add_function(LOOK_UP, |a| {
            let found = a[0] == MANAGER && a[1] == layout::PICKUP_SCREEN_KEY;
            CallResult { x0: if found { SCREEN } else { 0 }, ..CallResult::default() }
        });
        locations::set(Location::items_uiScreen, LOOK_UP);
    }

    fn window(pending: u8, delay: f32, showing: [f32; 2]) {
        fake::write(SCREEN + layout::PICKUP_PENDING.offset(), &[pending]);
        fake::write(SCREEN + layout::PICKUP_DELAY.offset(), &delay.to_le_bytes());
        for (f, v) in layout::PICKUP_SHOWING.into_iter().zip(showing) {
            fake::write(SCREEN + f.offset(), &v.to_le_bytes());
        }
    }

    #[test]
    fn the_pickup_window_is_free_only_with_nothing_waiting_and_nothing_shown() {
        pick_up_ui();
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = STACK + 0xf08;
        let mut g = GuestCtx::new(&mut raw);
        // (its timers run below 0 once it has shown an item: free)
        window(0, 0.0, [-30.0, -40.0]);
        assert_eq!(window_free(&mut g), Some(true));
        window(1, 0.0, [-30.0, -40.0]);
        assert_eq!(window_free(&mut g), Some(false), "a request waits");
        window(0, 19.0, [-30.0, -40.0]);
        assert_eq!(window_free(&mut g), Some(false), "a request's wait is left");
        window(0, 0.0, [8.0, -40.0]);
        assert_eq!(window_free(&mut g), Some(false), "it shows an item");
        window(0, 0.0, [-30.0, 3.0]);
        assert_eq!(window_free(&mut g), Some(false), "its second timer runs");
        window(0, f32::NAN, [-30.0, -40.0]);
        assert_eq!(window_free(&mut g), Some(false), "a NaN is no free window");
        window(0, 0.0, [-30.0, -40.0]);
        fake::write_u64(HOLDER, 0);
        assert_eq!(window_free(&mut g), None, "the UI's manager is not made yet");
        fake::write_u64(HOLDER, MANAGER + 8);
        assert_eq!(window_free(&mut g), None, "the manager has no pickup window");
        fake::write_u64(HOLDER, MANAGER);
        locations::reset();
        assert_eq!(window_free(&mut g), None, "this build has no screens' slot");
    }

    #[test]
    fn showing_needs_each_of_its_locations() {
        let all = || {
            pick_up_ui();
            fake::add_function(0x8d00_0000, |_| CallResult::default());
            fake::add_function(WINDOW, |_| CallResult::default());
            locations::set(Location::items_addOrRemove, 0x8d00_0000);
            locations::set(Location::items_pickUpWindow, WINDOW);
        };
        all();
        assert!(features().show);
        for missing in [
            Location::items_addOrRemove,
            Location::items_pickUpWindow,
            Location::items_uiScreen,
            Location::saves_screenMgrRef,
        ] {
            all();
            locations::set(missing, 0);
            assert!(!features().show, "{} missing", missing.name());
        }
    }

    #[test]
    fn a_show_asks_the_window_with_the_items_name_and_only_when_it_is_free() {
        thread_local! {
            static ASKED: RefCell<Vec<String>> = const { RefCell::new(Vec::new()) };
        }
        pick_up_ui();
        fake::add_function(0x8d00_0000, |_| CallResult::default());
        locations::set(Location::items_addOrRemove, 0x8d00_0000);
        locations::set(Location::items_reasonScript, 0x8c00_0000);
        fake::add_function(WINDOW, |a| {
            // (the name through the event's two pointers, as the game's action reads it)
            let at = u64::from_le_bytes(fake::read(a[0] + 0x20, 8).try_into().unwrap());
            let text = u64::from_le_bytes(fake::read(at, 8).try_into().unwrap());
            let b = fake::read(text, 32);
            let n = b.iter().position(|&c| c == 0).unwrap_or(b.len());
            ASKED.with_borrow_mut(|v| v.push(String::from_utf8_lossy(&b[..n]).into_owned()));
            CallResult::default()
        });
        locations::set(Location::items_pickUpWindow, WINDOW);
        fake::set_own_sp(Some(STACK + 0xf08));
        let main = MainThread::for_tests();
        window(0, 0.0, [-30.0, -30.0]);
        assert_eq!(show(&main, "Item_Bomb", false), Ok(true));
        window(0, 0.0, [8.0, 8.0]);
        assert_eq!(show(&main, "Item_Arrow", false), Ok(false), "busy: not asked");
        assert_eq!(window_now(&main), Some(Window { pending: 0, delay: 0.0, showing: [8.0, 8.0] }));
        window(0, 0.0, [-1.0, -1.0]);
        assert_eq!(show(&main, "Item_Arrow", false), Ok(true));
        // (left in a map change while it showed: its timers stay above 0, and a request asked as stuck runs it again)
        window(0, 0.0, [8.5, 8.5]);
        assert_eq!(
            show(&main, "Item_Seed", true),
            Ok(true),
            "checked by the caller (stuck): asked though busy, not read again"
        );
        assert_eq!(ASKED.with_borrow(Clone::clone), ["Item_Bomb", "Item_Arrow", "Item_Seed"]);
        assert_eq!(show(&main, "Item Bomb", false), Err(GiveError::Refused), "no item name");
        assert_eq!(
            show(&main, "Item_Dungeon_Map_ForestTemple", false),
            Err(GiveError::Refused),
            "a dungeon item is a flag"
        );
        fake::set_own_sp(None);
        assert_eq!(show(&main, "Item_Bomb", false), Ok(false), "no guest thread");
        locations::set(Location::items_pickUpWindow, 0);
        fake::set_own_sp(Some(STACK + 0xf08));
        assert_eq!(show(&main, "Item_Bomb", false), Err(GiveError::Refused), "this build cannot");
        assert_eq!(ASKED.with_borrow(Vec::len), 3);
        fake::set_own_sp(None);
    }

    #[test]
    fn a_give_is_checked_before_anything_is_asked() {
        locations::reset();
        let main = MainThread::for_tests();
        let none = Songs::default();
        assert_eq!(give_of(&main, &none, "Item Bomb", 1, 0, false, false), Err(GiveError::Refused));
        assert_eq!(give_of(&main, &none, "Item_Bomb", 0, 0, false, false), Err(GiveError::Refused));
        assert_eq!(give_of(&main, &none, "Item_Bomb", 1000, 0, false, false), Err(GiveError::Refused));
        assert_eq!(
            give_of(&main, &none, "Item_Bomb", 1, 0, false, false),
            Err(GiveError::Refused),
            "this build cannot"
        );
        assert_eq!(take_of(&main, &none, "Item_Bomb", 1, false), Err(GiveError::Refused));
        assert_eq!(held_of(&none, "Item Bomb"), None);
    }

    #[test]
    fn what_a_give_or_take_moved_is_what_changed_not_what_was_asked() {
        assert_eq!(small_keys_moved(0, -999), (0, 0), "nothing to take");
        assert_eq!(small_keys_moved(2, -999), (0, 2));
        assert_eq!(small_keys_moved(layout::SMALL_KEYS_MAX - 1, 5), (layout::SMALL_KEYS_MAX, 1), "the clamp");
        assert_eq!(pouch_moved(Some(0), Some(0), 0), 0, "a take with none held");
        assert_eq!(pouch_moved(Some(7), Some(10), 5), 3, "a pouch with room for 3");
        assert_eq!(pouch_moved(Some(30), Some(0), 0), 30);
        assert_eq!(pouch_moved(None, Some(3), 0), 0, "a take not known counts none");
        assert_eq!(pouch_moved(None, None, 5), 5, "a give reported added counts what it asked");
    }

    /// A fake pouch for a give or a take: its count reads `held` (the count the game's count function answers), and
    /// its add-or-remove action runs `change` with the event's address, then answers "done".
    fn fake_pouch(held: std::rc::Rc<core::cell::Cell<i32>>, change: impl Fn(u64) + 'static) {
        fake_pouch_of(move |_| held.get(), change);
    }

    /// [`fake_pouch`] with a count for each item's name (`held`).
    fn fake_pouch_of(held: impl Fn(&str) -> i32 + 'static, change: impl Fn(u64) + 'static) {
        fake::reset();
        locations::reset();
        fake_pouch_here(held, change);
    }

    /// [`fake_pouch_of`] beside what a test made already (another module's fake game: no reset).
    pub(crate) fn fake_pouch_here(held: impl Fn(&str) -> i32 + 'static, change: impl Fn(u64) + 'static) {
        fake::map(STACK, 0x2000);
        let (pouch_slot, pouch, state_slot, state, db, info, manager) = (
            STACK + 0x1000,
            STACK + 0x1100,
            STACK + 0x1008,
            STACK + 0x1200,
            STACK + 0x1010,
            STACK + 0x1018,
            STACK + 0x1020,
        );
        fake::write_u64(pouch_slot, pouch);
        fake::write_u64(pouch, 1);
        fake::write_u64(state_slot, state);
        fake::write_u64(state, 1);
        fake::write_u64(db, 1);
        fake::write_u64(info, 1);
        fake::write_u64(manager, STACK + 0x1300);
        locations::set(Location::items_pouch, pouch_slot);
        locations::set(Location::items_pouchState, state_slot);
        locations::set(Location::items_actorDb, db);
        locations::set(Location::items_actorInfo, info);
        locations::set(Location::items_pouchManager, manager);
        locations::set(Location::items_reasonScript, 0x8c00_0000);
        fake::add_function(0x8d00_0000, move |a| {
            change(a[0]);
            fake::write_u32(
                a[0] + layout::EVENT_STATUS.offset(),
                (layout::STATUS_DONE as u32) << layout::EVENT_STATUS_SHIFT,
            );
            CallResult::default()
        });
        locations::set(Location::items_addOrRemove, 0x8d00_0000);
        fake::add_function(0x8e00_0000, move |a| {
            // (the name in the count's frame, as `pouch_count` writes it)
            let b = fake::read(a[1] + layout::COUNT_NAME, layout::POUCH_NAME_MAX);
            let n = b.iter().position(|&c| c == 0).unwrap_or(b.len());
            CallResult { x0: held(&String::from_utf8_lossy(&b[..n])) as u32 as u64, ..CallResult::default() }
        });
        locations::set(Location::items_pouchCount, 0x8e00_0000);
        fake::set_own_sp(Some(STACK + 0xf08));
    }

    #[test]
    fn a_take_counts_what_it_took_though_the_pouch_shows_it_a_frame_later() {
        // (Willow Woods' report, part 3: the game's count reads the pouch as it was until its next update, so a take
        // read straight after its action took none, and a stopped mod gave nothing back)
        let main = MainThread::for_tests();
        let none = Songs::default();
        let held = std::rc::Rc::new(core::cell::Cell::new(1));
        fake_pouch(held.clone(), |_| ());
        let took = |name: &str, count| take_of(&main, &none, name, count, false).map(|m| (m.count, m.shown));
        assert_eq!(took("Item_Boomerang", 1), Ok((1, Some(1))), "the Boomerang held, taken");
        assert_eq!(
            took("Item_Boomerang", 1),
            Ok((1, Some(1))),
            "again before the update: the count read is the old one (the journal settles both from the update's)"
        );
        held.set(0);
        assert_eq!(took("Item_Boomerang", 1), Ok((0, Some(0))), "none held");
        held.set(10);
        assert_eq!(took("Item_Arrow", 30), Ok((10, Some(10))), "what he had, down to none");
        held.set(5);
        fake_pouch(held.clone(), {
            let held = held.clone();
            move |_| held.set(held.get() - 2)
        });
        assert_eq!(took("Item_Bomb", 2), Ok((2, Some(5))), "a count that shows the take at once");
        fake::reset();
        locations::reset();
    }

    #[test]
    fn a_give_counts_its_add_though_the_pouch_shows_it_a_frame_later() {
        let main = MainThread::for_tests();
        let none = Songs::default();
        let held = std::rc::Rc::new(core::cell::Cell::new(0));
        // (the game's add, inside the action: the add site's entry with its count, then its return with "added")
        fake_pouch(held.clone(), |_| game_add("Item_Boomerang", 1, true));
        let given = Given::Taken(Moved::of("Item_Boomerang", 1, Some(0)));
        assert_eq!(give_of(&main, &none, "Item_Boomerang", 1, 5, true, false), Ok(given.clone()));
        // (L4: the journal's undo gives with no tag: its add is the give's all the same, so a full pouch is told apart)
        assert_eq!(give_of(&main, &none, "Item_Boomerang", 1, 0, true, false), Ok(given), "an add with no tag");
        fake_pouch(held.clone(), |_| game_add("Item_Boomerang", 1, false));
        assert_eq!(
            give_of(&main, &none, "Item_Boomerang", 1, 0, true, false),
            Ok(Given::Full { no_room: None }),
            "no room"
        );
        fake::reset();
        locations::reset();
        ADDS.with_borrow_mut(|a| *a = Adds::default());
    }

    #[test]
    fn a_give_of_ammunition_at_its_most_is_not_run() {
        // (Willow Woods' report: the pouch's add of ammunition past the most Link can hold is taken, reported added,
        // and adds none, so a grant settled given with nothing added. The give asks the most first)
        use std::cell::Cell;
        use std::rc::Rc;
        let full = |item: &str| Given::Full { no_room: Some(item.to_owned()) };
        let main = MainThread::for_tests();
        let none = Songs::default();
        let (held, most, ran) = (Rc::new(Cell::new(7)), Rc::new(Cell::new(7)), Rc::new(Cell::new(0)));
        fake_pouch(held.clone(), {
            let ran = ran.clone();
            move |_| {
                ran.set(ran.get() + 1);
                game_add("Item_Bomb", 5, true);
            }
        });
        fake::add_function(0x8e10_0000, {
            let most = most.clone();
            move |a| {
                // (the name in the count's frame, as `pouch_count` writes it)
                let b = fake::read(a[1] + layout::COUNT_NAME, layout::POUCH_NAME_MAX);
                let n = b.iter().position(|&c| c == 0).unwrap_or(b.len());
                assert_eq!(&b[..n], b"Item_Bomb", "the most asked of the item given");
                CallResult { x0: most.get() as u32 as u64, ..CallResult::default() }
            }
        });
        locations::set(Location::items_pouchMax, 0x8e10_0000);
        assert_eq!(give_of(&main, &none, "Item_Bomb", 1, 5, true, false), Ok(full("Item_Bomb")), "at its most");
        assert_eq!(ran.get(), 0, "no action run: nothing reported added");
        held.set(5);
        let fits = Given::Taken(Moved::of("Item_Bomb", 2, Some(5)));
        assert_eq!(give_of(&main, &none, "Item_Bomb", 5, 6, true, false), Ok(fits), "room for 2 of 5: 2 moved");
        assert_eq!(ran.get(), 1);
        held.set(7);
        assert!(
            matches!(give_of(&main, &none, "Item_Bomb", 1, 0, true, true), Ok(Given::Taken(_))),
            "the undo journal's give back is run as before"
        );
        assert_eq!(ran.get(), 2);
        held.set(0);
        most.set(0);
        assert_eq!(give_of(&main, &none, "Item_Bomb", 1, 7, true, false), Ok(full("Item_Bomb")), "no bag: a most of 0");
        locations::set(Location::items_pouchMax, 0);
        held.set(7);
        assert!(
            matches!(give_of(&main, &none, "Item_Bomb", 1, 8, true, false), Ok(Given::Taken(_))),
            "a build that cannot ask the most: run as before"
        );
        assert_eq!(ran.get(), 3);
        fake::reset();
        locations::reset();
        ADDS.with_borrow_mut(|a| *a = Adds::default());
    }

    #[test]
    fn a_gifts_ammunition_at_its_most_is_not_run() {
        // (BeanBot's F1 on #4097: a gift's ammunition held to its most after the action, from a count its add does not
        // show yet, could take an add that happened for none and give it again. The give asks the item the gift site
        // will give, and that item's most, before the action)
        use crate::rewards::{Gift, ItemName, MapName};
        use std::cell::Cell;
        use std::rc::Rc;
        let main = MainThread::for_tests();
        let none = Songs::default();
        let (held, most, ran) = (Rc::new(Cell::new(9)), Rc::new(Cell::new(9)), Rc::new(Cell::new(0)));
        // (the item the fake action adds: the gift's foreseen, or another, as a gift changed in the action would)
        let adds = Rc::new(Cell::new("Item_Arrow_Normal"));
        fake_pouch(held.clone(), {
            let (ran, adds) = (ran.clone(), adds.clone());
            move |_| {
                ran.set(ran.get() + 1);
                game_add(adds.get(), 5, true);
            }
        });
        fake::add_function(0x8e10_0000, {
            let most = most.clone();
            move |a| {
                let b = fake::read(a[1] + layout::COUNT_NAME, layout::POUCH_NAME_MAX);
                let n = b.iter().position(|&c| c == 0).unwrap_or(b.len());
                // (asked of another item: no answer, the test's asserts after the cleanup say so)
                let ammo = [&b"Item_Arrow_Normal"[..], &b"Item_DekuSeed"[..]].contains(&&b[..n]);
                let x0 = if ammo { most.get() as u32 as u64 } else { u64::MAX };
                CallResult { x0, ..CallResult::default() }
            }
        });
        locations::set(Location::items_pouchMax, 0x8e10_0000);
        // (a made-up name no other test gives: the gifts are the process's)
        let gift = Gift {
            giver: 0,
            map: MapName::EMPTY,
            gives: ItemName::new("Item_GiftTestToken"),
            item: ItemName::new("Item_Arrow_Normal"),
            count: 5,
            text: crate::rewards::GIFT_TEXT_ITEM,
        };
        crate::rewards::gifts_set(&[gift], &[]).expect("gifts");
        let full = Given::Full { no_room: Some("Item_Arrow_Normal".to_owned()) };
        let at_most = give_of(&main, &none, "Item_GiftTestToken", 1, 5, true, false);
        let ran_at_most = ran.get();
        held.set(7);
        let fits = give_of(&main, &none, "Item_GiftTestToken", 1, 6, true, false);
        adds.set("Item_DekuSeed");
        let unforeseen = give_of(&main, &none, "Item_GiftTestToken", 1, 7, true, false);
        crate::rewards::gifts_set(&[], &[]).expect("gifts");
        fake::reset();
        locations::reset();
        ADDS.with_borrow_mut(|a| *a = Adds::default());
        assert_eq!(at_most, Ok(full), "the gift's item at its most");
        assert_eq!(ran_at_most, 0, "no action run: nothing added that a retry would give again");
        assert_eq!(fits, Ok(Given::Taken(Moved::of("Item_Arrow_Normal", 2, Some(7)))), "room for 2 of the gift's 5");
        assert_eq!(
            unforeseen,
            Ok(Given::Taken(Moved::of("Item_DekuSeed", 2, Some(7)))),
            "another item than the one foreseen: given, cut by its most read after the action"
        );
        assert_eq!(ran.get(), 2);
    }

    /// The game's add of `item` inside a fake action: the add site's entry with its name and count, then its return
    /// with whether it `added`.
    pub(crate) fn game_add(item: &str, count: u32, added: bool) {
        const TEXT: u64 = STACK + 0x1500;
        fake::write(TEXT, format!("{item}\0").as_bytes());
        fake::write_u64(TEXT + 0x40, TEXT);
        let epoch = WATCH_EPOCH.load(Ordering::Acquire);
        let mut raw = guest::Ctx::zeroed();
        let mut g = GuestCtx::new(&mut raw);
        g.set_x(1, TEXT + 0x40);
        g.set_x(3, u64::from(count));
        site_add(&mut g, epoch);
        g.set_x(0, u64::from(added));
        site_added(&mut g, epoch);
    }

    /// [`give`] with the add sites watched (no songs): another module's test of a give.
    pub(crate) fn give_watched(name: &str, count: i32, tag: u32) -> Result<Given, GiveError> {
        let r = give_of(&MainThread::for_tests(), &Songs::default(), name, count, tag, true, false);
        ADDS.with_borrow_mut(|a| *a = Adds::default());
        r
    }

    /// L1: a gift (rewards.gift) changes the name inside the action, so the add adds another item than the one asked:
    /// the give is that item's, its count the add's, its count shown that item's (the Boomerang asked, held already,
    /// does not move).
    #[test]
    fn a_give_a_gift_changed_is_the_gifts_item() {
        let main = MainThread::for_tests();
        let none = Songs::default();
        fake_pouch_of(|name| if name == "Item_Bomb" { 3 } else { 1 }, |_| game_add("Item_Bomb", 5, true));
        assert_eq!(
            give_of(&main, &none, "Item_Boomerang", 1, 5, true, false),
            Ok(Given::Taken(Moved::of("Item_Bomb", 5, Some(3))))
        );
        fake::reset();
        locations::reset();
        ADDS.with_borrow_mut(|a| *a = Adds::default());
    }

    /// L2: a remove of the one Boomerang, the pouch's update showing it gone, then a save loaded with a Boomerang (the
    /// count reads 1 again): the next remove takes it and says so. Nothing of the first remove is kept past it.
    #[test]
    fn a_take_after_its_count_came_back_counts_again() {
        let main = MainThread::for_tests();
        let none = Songs::default();
        let held = std::rc::Rc::new(core::cell::Cell::new(1));
        fake_pouch(held.clone(), |_| ());
        let took = |count| take_of(&main, &none, "Item_Boomerang", count, false).map(|m| (m.count, m.shown));
        assert_eq!(took(1), Ok((1, Some(1))));
        held.set(0);
        assert_eq!(took(1), Ok((0, Some(0))), "none held: none taken");
        held.set(1);
        assert_eq!(took(1), Ok((1, Some(1))), "the Boomerang the save had, taken");
        fake::reset();
        locations::reset();
    }

    /// L6: a bottle's give is in the bottles' slots, which the pouch's remove does not empty: no undo takes it back.
    #[test]
    fn a_bottle_is_no_give_an_undo_takes_back() {
        assert!(!undoable("Item_Bottle"));
        assert!(undoable("Item_Boomerang"));
    }

    #[test]
    fn songs_are_named_by_their_flags() {
        let s = Songs::new(vec!["Item_Melody_A".into(), "Item_Melody_B".into()]);
        assert_eq!(s.of("Item_Melody_B"), Some(1));
        assert_eq!(s.flags[0], flags::hash(b"IsGet.Item_Melody_A"));
        assert_eq!(s.len(), 2);
    }
}
