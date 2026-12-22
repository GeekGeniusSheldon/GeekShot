//! What placements, events, shops and bottles give, on the game's side: the mods' rules.rewards, rules.prices and
//! rules.bottles, each a table published whole for an inline data rule of the lifted code (the Modding API spec's 8.2:
//! a data rule, never a script call on a game thread). The site's inline C, while its table is published, calls the
//! host function `longshot-game` exports ([`drop`], [`gift`], [`gift_count`], [`price`], [`bottle`] here). The lifted C
//! reads none of a table's fields: only its pointer, which it hands on.
//!
//! **What a placement gives** (rewards.drop, rewards.dropOther; for randomizers: a pot's or an enemy's drop, by its
//! placement id). When the game creates an actor that drops something (a pot, an enemy), it reads the drop's
//! actor name from the actor's placement (its dynamic parameter `Drop__DropActor`, or `Drop__OverwriteDropActor`) into
//! the drop's record. The two callers of that reader are the sites, just after the call: a reward whose placement id is
//! the dropping actor's writes its item's name in place of the game's. So a reward is the item the drop is, its model
//! and what reaches the pouch; it applies to drops the game sets up after the table is published, which is when the
//! placement's actor is created (its map loaded, or the actor coming back in range). A placement whose id cannot be
//! read (no saved key: a drop the save does not keep) is never matched.
//!
//! **What an event gives** (rewards.gift in OneShotAddOrRemovePouchContent): the item an event action is about to give,
//! by its name, in a map (or any), from a giver's placement (or any), becomes another; rewards.giftCount, later in the
//! same action, gives the gift's count. The giver is the action's owner (an NPC whose own tree gives), else the actor
//! that started the event: a game chest, which gives its item through its item-get event, not its drop.
//!
//! **A dungeon's item by Longshot's name** (`Item_Dungeon_SmallKey_ForestTemple`, a randomizer's key in any chest):
//! no actor has that name. A chest rewarded so makes the game's own item of the kind (`Item_Dungeon_SmallKey`, which
//! names no dungeon: its give counts for the dungeon the player is in, outside one for none), and the gifts' table
//! keeps that chest's reward apart from the gifts ([`dungeon_places`]). When the chest's item-get event gives the
//! game's item, the gift's site gives the named dungeon's flags itself and leaves the event's name alone, so the action
//! still gives a name it knows; inside a dungeon, the sites at the game's dungeon adds (`rewards.dungeon*`,
//! [`on_dungeon_add`]) hold the one add of that kind that follows, which would count for that dungeon.
//!
//! **What a shop asks** (rules.price, rules.priceOther): after the price reader of a shopkeeper's offers' set-up, the
//! entry's price from the table, by its item, the host's map and the shopkeeper's placement. The price set up is the
//! one shown and the one paid (a run in the Kokiri shop: docs/dev/reference/items.md).
//!
//! **What a bottle is filled with** (rules.bottle in OneShotPushToEmptyBottle, before the pouch's fill): the content's
//! number from the table. A cow's milk is such a fill. Numbers are the pouch's own, asked of its name lookup for each
//! rule's two names when the table is made.
//!
//! docs/dev/reference/items.md has how each was found.

use core::sync::atomic::{AtomicU32, Ordering};
use std::cell::{Cell, LazyCell};

use game_sites::SiteCx;
use game_sites::rules::{self as tables, TableId};

use crate::call::{self, Caller, OwnThread};
use crate::flags::{self, GameData};
use crate::items::DungeonKind;
use crate::layout::rewards as layout;
use crate::locations::Location;
use crate::lock;
use crate::mem;

// ---- names held in a fixed buffer, as the C's tables keep them ----

/// A name in a fixed buffer of `N` bytes, NUL-ended: at most `N - 1` bytes (a longer one is cut, as the C's copy
/// was). The tables' entries keep names so, in the C's layout.
#[repr(transparent)]
#[derive(Clone, Copy, PartialEq, Eq, Hash)]
pub struct FixedName<const N: usize>([u8; N]);

/// An item's name ("Item_Bomb").
pub type ItemName = FixedName<{ layout::ITEM_CAP }>;
/// A map's name.
pub type MapName = FixedName<{ layout::MAP_CAP }>;

impl<const N: usize> FixedName<N> {
    /// The empty name.
    pub const EMPTY: Self = Self([0; N]);

    /// The name `s`, cut to `N - 1` bytes.
    #[must_use]
    pub fn new(s: &str) -> Self {
        let mut b = [0u8; N];
        let n = s.len().min(N.saturating_sub(1));
        b[..n].copy_from_slice(&s.as_bytes()[..n]);
        Self(b)
    }

    /// Its bytes, up to its NUL.
    #[must_use]
    pub fn bytes(&self) -> &[u8] {
        let n = self.0.iter().position(|&b| b == 0).unwrap_or(N);
        &self.0[..n]
    }

    /// The name as text ("" when it is not UTF-8: the game's names are ASCII).
    #[must_use]
    pub fn as_str(&self) -> &str {
        core::str::from_utf8(self.bytes()).unwrap_or("")
    }

    /// Whether it is empty.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        N == 0 || self.0[0] == 0
    }
}

impl<const N: usize> Default for FixedName<N> {
    fn default() -> Self {
        Self::EMPTY
    }
}

impl<const N: usize> core::fmt::Debug for FixedName<N> {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        write!(f, "{:?}", String::from_utf8_lossy(self.bytes()))
    }
}

/// The guest's NUL-ended text at `at`, at most `max` bytes, read a byte at a time with bounded reads: what was read
/// before an unreadable byte or the NUL ("" when there is none).
pub(crate) fn guest_text(at: u64, max: usize) -> Vec<u8> {
    let mut out = Vec::new();
    while out.len() < max {
        let Some(a) = at.checked_add(out.len() as u64) else { break };
        match mem::read::<u8>(a, 0) {
            None | Some(0) => break,
            Some(b) => out.push(b),
        }
    }
    out
}

/// Why a table was not published.
#[derive(Debug, Clone, Copy, PartialEq, Eq, thiserror::Error)]
pub enum RewardsError {
    /// The host has no such table (`game/sites/sites.toml` has no `[[table]]` of that name).
    #[error("the host has no rule table {0}")]
    NoTable(&'static str),
    /// Not now: no guest thread to ask the game on, or the pouch is not there yet. Ask again at a later frame.
    #[error("the game cannot be asked yet (no guest thread, or no pouch)")]
    NotNow,
}

impl RewardsError {
    /// A stable number for the error: 1 no table, 2 not now.
    #[must_use]
    pub fn code(&self) -> u32 {
        match self {
            RewardsError::NoTable(_) => 1,
            RewardsError::NotNow => 2,
        }
    }
}

fn table_id(name: &'static str) -> Result<TableId, RewardsError> {
    TableId::by_name(name).ok_or(RewardsError::NoTable(name))
}

/// The placement id of the actor the node's owner is ([[[node + 8] + 8] + 0x1f0]), 0 for none (no owner, or one with
/// no saved key). Bounded reads.
fn owner_placement(node: u64) -> u64 {
    node_owner(node).and_then(flags::actor_placement_id).unwrap_or(0)
}

/// The actor the node's owner is ([[[node + 8] + 8] + 0x1f0]), `None` for none. Bounded reads.
fn node_owner(node: u64) -> Option<u64> {
    layout::NODE_LINK
        .read_ptr(node)
        .and_then(|n1| layout::NODE_LINK.read_ptr(n1))
        .and_then(|n2| layout::NODE_OWNER.read(n2))
}

/// The shopkeeper's placement id, the node's owner's whether or not its record has the saved-by-id bit
/// ([`flags::actor_placement_key`]): the Kokiri shop's keeper's record has it clear, so [`owner_placement`] reads 0 for
/// it. 0 for none (no owner, or an actor no placement made).
fn shopkeeper_placement(node: u64) -> u64 {
    node_owner(node).and_then(flags::actor_placement_key).unwrap_or(0)
}

/// The giver of what an event action gives: the node's owner's placement ([`owner_placement`]: an NPC whose own tree
/// gives, as a shopkeeper), else the placement id of the actor that started the event playing, whether or not the save
/// keeps the placement by it. A game chest gives so: its item-get event's action runs in the game's PouchSystemActor,
/// an actor of no place, and the event's starter is the chest, whose record has the saved-by-id bit clear. 0 for none.
/// Bounded reads: the event's link is the game's own (an id, the handle's the same, an actor not being torn down).
fn giver_placement(node: u64) -> u64 {
    match owner_placement(node) {
        0 => event_starter().and_then(flags::actor_placement_key).unwrap_or(0),
        id => id,
    }
}

/// The actor that started the event playing, `None` with no event (or none the link names now).
fn event_starter() -> Option<u64> {
    let event = crate::layout::state::EVENTMGR_EVENT.read_ptr(crate::travel::event_manager()?)?;
    crate::actors::link_actor(event.checked_add(layout::EVENT_STARTER)?)
}

// ---- what an event's item-get texts name (rewards.giftMessage, rewards.giftCaption) ----

/// A name an item-get label's site pointed at a gift's item, on this thread: the name's address, the game's own text
/// it held and the gift's item's text written there, for the same builder's found site to give back.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Named {
    slot: u64,
    own: u64,
    to: u64,
}

thread_local! {
    // (the name rewards.giftMessage or rewards.giftCaption pointed at a gift's item, for the same builder's found site)
    static NAMED: Cell<Option<Named>> = const { Cell::new(None) };
    // (the builder called again by a found site, on this thread: its sites leave its name alone)
    static NAMING_AGAIN: Cell<bool> = const { Cell::new(false) };
}

/// The last name an item-get label was made from while an event played and the item its texts named (the name
/// itself for the game's own texts; [`text_name`]), for [`gift`] to check once that the event gives what its texts
/// said ([`texts_said`]).
static LAST_NAMED: std::sync::Mutex<Option<LastNamed>> = std::sync::Mutex::new(None);

/// [`LAST_NAMED`]'s record.
#[derive(Debug, Clone, Copy)]
struct LastNamed {
    name: ItemName,
    shown: ItemName,
    /// The event whose message fell back to the game's text ([`found_with`]), 0 for none: a later label of the same
    /// name in that event (its caption, made with it) leaves the record as it is for [`FELL_BACK_KEPT`].
    fell_back_in: u64,
    /// When it was recorded.
    at: std::time::Instant,
}

/// How long a message fallback's record outlasts the labels after it: a message and its caption are made together, and
/// an event's address may be the next event's.
const FELL_BACK_KEPT: std::time::Duration = std::time::Duration::from_secs(1);

/// The record [`gift`] takes at each give, whatever the give does: an event's texts are checked against its own give,
/// never a later one's.
fn last_named_take() -> Option<LastNamed> {
    LAST_NAMED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take()
}

static TEXTS_DIFFERED: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);

/// [`found_with`]'s line for a gift's item with no such label, said once.
static TEXT_MISSING_SAID: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);

/// An event's give of `name` gave `shown` ([`shown_item`]'s; `name` itself for the game's own item): when its
/// item-get texts were last made from `name` and named another item, the log says so once (the texts read before
/// the give, from the starter and the map; the give from its own giver). `last` is the record this give took.
fn texts_said(last: Option<LastNamed>, name: &[u8], shown: &[u8]) {
    let Some(LastNamed { name: from, shown: to, .. }) = last else { return };
    if from.bytes() == name && to.bytes() != shown && !TEXTS_DIFFERED.swap(true, Ordering::Relaxed) {
        let said = if to.bytes() == name {
            "the game's".to_owned()
        } else {
            format!("{}'s", String::from_utf8_lossy(to.bytes()))
        };
        host_sys::log::info(&format!(
            "rewards: an event's item-get texts for {} were {said}, but its give gave {} (said once)",
            String::from_utf8_lossy(name),
            String::from_utf8_lossy(shown),
        ));
    }
}

/// The event playing (EventMgr's), `None` with none.
fn event_playing() -> Option<u64> {
    crate::layout::state::EVENTMGR_EVENT.read_ptr(crate::travel::event_manager()?).filter(|&e| e != 0)
}

/// (rewards.giftMessage's and rewards.giftCaption's inline C, while "rewards.gift" is published: `hos_rewards_text`)
/// `slot` is the address of the name's text pointer an item-get label is about to be made from (the message's tag
/// read it from the game's data: the item the event gives, `UI_MessageTargetActorName`). While an event plays, a gift
/// that changes what it gives of that name points it at the gift's item's text ([`GiftTable::text_of`]: the giver is
/// the event's starter, as the give's is when no NPC's own tree gives), so the label is the gift's item's: its
/// `_GetMessage`, its `_GetCaption`. The item-get texts are read before the event's action gives (a chest's 0.6 s
/// before, a shop's 1.7 s), so the give itself cannot tell them. The text is the pool's, never written; the slot is
/// the message tag's own, which it reads for this call alone. A label the gift's item has not is the found sites'
/// ([`text_found`]).
pub fn text_name(table: &GiftTable, slot: u64) {
    NAMED.set(None);
    if NAMING_AGAIN.get() || slot == 0 || (table.gifts.is_empty() && !deciding()) {
        return;
    }
    let Some(own) = mem::read::<u64>(slot, 0).filter(|&t| t != 0) else { return };
    let name = guest_text(own, layout::ITEM_CAP);
    if name.is_empty() || name.len() >= layout::ITEM_CAP {
        return;
    }
    let Some(event) = event_playing() else { return };
    // (no gift left, and no decision for this event's labels: the game's)
    if table.gifts.is_empty() && decided(event, &name).is_none() {
        return;
    }
    // (an item picked up from the ground starts its own get event, named after its own actor: no action of an event
    // gives it, so no gift does)
    if event_starter().is_some_and(|a| is_actor_file(a, &name)) {
        return;
    }
    let to = decided(event, &name)
        .unwrap_or_else(|| decide(event, &name, table.text_of(&name, starter_key, chest_starter_key, current_map)));
    let named = to.is_some_and(|to| mem::write::<u64>(slot, 0, to));
    let shown =
        if named { to.map(|to| guest_text(to, layout::ITEM_CAP - 1)).unwrap_or_default() } else { name.clone() };
    if let (true, Some(to)) = (named, to) {
        NAMED.set(Some(Named { slot, own, to }));
    }
    texts_name(&name, &shown, 0);
}

/// What an event's item-get labels of a name name, decided at its first label ([`decide`]): the event (EventMgr's), the
/// name, the text (`None`: the game's) and when. Its message and its caption are made together, from one decision, even
/// when a mod's rules change between them.
#[derive(Debug, Clone, Copy)]
struct Decided {
    event: u64,
    name: ItemName,
    to: Option<u64>,
    at: std::time::Instant,
}

static DECIDED: std::sync::Mutex<Option<Decided>> = std::sync::Mutex::new(None);

/// How long a decision holds for the labels after its first: an event's message and caption are made together (a
/// few milliseconds apart), and an event's address may be the next event's.
const DECIDED_KEPT: std::time::Duration = std::time::Duration::from_secs(1);

/// The decision for `name`'s labels in `event`, when one was made for them in the last [`DECIDED_KEPT`].
fn decided(event: u64, name: &[u8]) -> Option<Option<u64>> {
    let d = (*DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner))?;
    (d.event == event && d.name.bytes() == name && d.at.elapsed() < DECIDED_KEPT).then_some(d.to)
}

/// Whether a decision may still hold ([`decided`]): one made in the last [`DECIDED_KEPT`], for an empty table's labels
/// to ask further.
fn deciding() -> bool {
    DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).is_some_and(|d| d.at.elapsed() < DECIDED_KEPT)
}

/// Keeps `to` as the decision for `name`'s labels in `event` ([`decided`]), and answers it; a decision another label
/// of theirs made meanwhile (its builder on another worker, from another table) holds, and is answered: the look and
/// the keep are one lock's.
fn decide(event: u64, name: &[u8], to: Option<u64>) -> Option<u64> {
    let mut n = ItemName::EMPTY;
    let len = name.len().min(layout::ITEM_CAP - 1);
    n.0[..len].copy_from_slice(&name[..len]);
    let mut d = DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    if let Some(d) = *d
        && d.event == event
        && d.name == n
        && d.at.elapsed() < DECIDED_KEPT
    {
        return d.to;
    }
    *d = Some(Decided { event, name: n, to, at: std::time::Instant::now() });
    to
}

/// The item-get texts of a give of `name` name `shown` ([`LAST_NAMED`]); `fell_back_in` the event a message fell
/// back in. A record of a message fallback of the same name, in the event playing, is kept.
fn texts_name(name: &[u8], shown: &[u8], fell_back_in: u64) {
    let fixed = |n: &[u8]| {
        let mut f = ItemName::EMPTY;
        let n = &n[..n.len().min(layout::ITEM_CAP - 1)];
        f.0[..n.len()].copy_from_slice(n);
        f
    };
    let mut last = LAST_NAMED.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    if fell_back_in == 0
        && let Some(l) = *last
        && l.fell_back_in != 0
        && l.name.bytes() == &name[..name.len().min(layout::ITEM_CAP - 1)]
        && event_playing() == Some(l.fell_back_in)
        && l.at.elapsed() < FELL_BACK_KEPT
    {
        return;
    }
    *last = Some(LastNamed { name: fixed(name), shown: fixed(shown), fell_back_in, at: std::time::Instant::now() });
}

/// Clears [`NAMING_AGAIN`] when dropped: the builder's call again ended (or unwound).
struct NamingAgain;

impl Drop for NamingAgain {
    fn drop(&mut self) {
        NAMING_AGAIN.set(false);
    }
}

/// The label made from the name [`text_name`] pointed at a gift's item has been looked up, `found` bit 0 whether the
/// message file has it. The game's name is given back to its slot whatever the answer (the builder reads it no more,
/// and its caller may make another label from the same slot: a gift of the gift's item never names a third). A gift's
/// item the file has no such label of (an item with none, a caption's second form it has not) gets the game's own text:
/// the builder called again (`again`, with `second` the caption's second-form bit), with the game's name; for a
/// caption's second form, the gift's item's item-get message first ([`AGAIN_MESSAGE`]). The builder's sites leave those
/// calls' names alone. Answers what the builder answers its caller. A name its slot no longer holds (a found site
/// skipped while the gifts were unpublished, and this one another call's) is dropped, never written. `message` for the
/// message's label: the event's texts are its own item's when that falls back ([`LAST_NAMED`]); a caption's alone
/// leaves them.
fn found_with(found: u32, slot: u64, second: u32, message: bool, mut again: impl FnMut(u32) -> Option<u32>) -> u32 {
    let Some(named) = NAMED.take() else { return found };
    if named.slot != slot || mem::read::<u64>(slot, 0) != Some(named.to) {
        return found;
    }
    let give_back = || mem::write::<u64>(slot, 0, named.own);
    if found & 1 != 0 {
        give_back();
        return found;
    }
    let mut call = |second| {
        NAMING_AGAIN.set(true);
        let _again = NamingAgain;
        again(second)
    };
    // (a caption's second form the gift's item has not: its item-get message, when it has that. The second form is
    // the event's whole text, its own message's line among it (a repeat's: a bottle content caught again), where the
    // first form is a description of its own; and a label left missing holds the event)
    if second & 1 != 0
        && let Some(r) = call(AGAIN_MESSAGE).filter(|r| r & 1 != 0)
    {
        give_back();
        return r;
    }
    if !give_back() {
        return found;
    }
    let own = guest_text(named.own, layout::ITEM_CAP - 1);
    if !TEXT_MISSING_SAID.swap(true, Ordering::Relaxed) {
        host_sys::log::info(&format!(
            "rewards: a gift's item has no item-get {} label: {}'s shown (said once)",
            if second & 1 != 0 { "second caption" } else { "text" },
            String::from_utf8_lossy(&own),
        ));
    }
    // (the event's message is its own item's now, as its give is not: the check at the give says so)
    if message {
        texts_name(&own, &own, event_playing().unwrap_or(0));
    }
    call(second).unwrap_or(found)
}

/// [`found_with`]'s `again` asked for the item-get message's label in place of a caption's second form.
const AGAIN_MESSAGE: u32 = u32::MAX;

/// A found site's answer with no guest context to call the builder again in: the game's name given back (when the
/// name was the gift's), the builder's answer kept.
pub fn found_alone(slot: u64, second: u32, message: bool, found: u32) -> u32 {
    found_with(found, slot, second, message, |_| None)
}

/// (rewards.giftMessageFound's inline C, while "rewards.gift" is published: `hos_rewards_text_found`) The item-get
/// message's label looked up ([`found_with`]): `out` the builder's text out, `slot` its name's address.
pub fn text_found(caller: &mut impl Caller, out: u64, slot: u64, found: u32) -> u32 {
    found_with(found, slot, 0, true, |_| crate::call::rewards::message_label(caller, out, slot).ok())
}

/// (rewards.giftCaptionFound's inline C, while "rewards.gift" is published: `hos_rewards_caption_found`) The item-get
/// caption's label looked up ([`found_with`]): `second` its second-form bit.
pub fn caption_found(caller: &mut impl Caller, out: u64, slot: u64, second: u32, found: u32) -> u32 {
    found_with(found, slot, second, false, |second| {
        if second == AGAIN_MESSAGE {
            crate::call::rewards::message_label(caller, out, slot).ok()
        } else {
            crate::call::rewards::caption_label(caller, out, slot, second).ok()
        }
    })
}

// ---- what a placement gives (rewards.drop) ----

/// One reward: the item a placement's drop is instead. The C's `GameReward`.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Reward {
    /// The placement id.
    pub id: u64,
    /// The item it gives, by its actor's name ("Item_Bomb").
    pub item: ItemName,
}

const _: () = {
    assert!(core::mem::size_of::<Reward>() == 72);
    assert!(core::mem::offset_of!(Reward, item) == 8);
};

/// The rewards' table ("rewards.drop"): sorted by id, one an id (the site's binary search).
#[repr(C)]
#[derive(Debug)]
pub struct RewardTable {
    /// The C's header (count, padding), kept for its layout: the slice has its own count.
    _n: u32,
    _pad: u32,
    rewards: Box<[Reward]>,
    /// Each reward's item as a text in guest memory, for `rewards.content` (0: none; [`RewardTable::with_texts`]).
    texts: Box<[u64]>,
}

impl RewardTable {
    /// The table of no reward, published while a chest made with a dungeon's item is loaded ([`LOADED`]).
    fn empty() -> Self {
        Self { _n: 0, _pad: 0, rewards: Box::new([]), texts: Box::new([]) }
    }
}

const _: () = assert!(core::mem::offset_of!(RewardTable, rewards) == 8);

impl RewardTable {
    /// The table of these rewards (at most [`layout::REWARDS_MAX`]): sorted by id, a later reward for the same id
    /// winning, those of id 0 left out; `None` when none is left.
    #[must_use]
    pub fn new(rewards: &[Reward]) -> Option<Self> {
        let mut all: Vec<Reward> = rewards.iter().take(layout::REWARDS_MAX).copied().collect();
        // (a stable sort: among the same id, the order given, so the last is the later rule)
        all.sort_by_key(|r| r.id);
        let mut kept: Vec<Reward> = Vec::with_capacity(all.len());
        for r in all.into_iter().filter(|r| r.id != 0) {
            match kept.last_mut() {
                Some(last) if last.id == r.id => *last = r,
                _ => kept.push(r),
            }
        }
        (!kept.is_empty()).then(|| Self {
            _n: kept.len() as u32,
            _pad: 0,
            texts: vec![0; kept.len()].into_boxed_slice(),
            rewards: kept.into_boxed_slice(),
        })
    }

    /// The table with each reward's item as a text in guest memory, from the run's pool of item names
    /// ([`NamePool`]), before it is published: `rewards.content` hands the game those texts and never allocates. A
    /// name the pool cannot keep has none (its placement's actor makes its own item), said once in the log.
    #[must_use]
    pub fn with_texts(mut self) -> Self {
        let mut pool = lock(&POOL);
        let mut missing = 0usize;
        for (r, t) in self.rewards.iter().zip(self.texts.iter_mut()) {
            *t = pool.text(chest_item(&r.item)).unwrap_or(0);
            missing += usize::from(*t == 0 && !r.item.is_empty());
        }
        core::mem::drop(pool);
        if missing > 0 && !POOL_FULL_SAID.swap(true, Ordering::Relaxed) {
            host_sys::log::info(&format!(
                "rewards: {missing} reward(s) by place have no text for their item (the run keeps at most {NAMES_MAX} \
                 item names, or the host's memory is full): a chest rewarded so makes its own item"
            ));
        }
        self
    }

    /// Its rewards, by id.
    #[must_use]
    pub fn rewards(&self) -> &[Reward] {
        &self.rewards
    }
}

/// The actor a chest makes for a reward's item: the item, or for a dungeon's item by Longshot's name, which no actor
/// has, the game's own item of its kind.
fn chest_item(item: &ItemName) -> &[u8] {
    match crate::items::dungeon_kind(item.as_str()) {
        Some(kind) => kind.actor().as_bytes(),
        None => item.bytes(),
    }
}

/// The rewards by place of a dungeon's item by Longshot's name, for the gifts' table ([`GiftTable::new`]): sorted by
/// id, a later reward for a place winning (as the rewards' table keeps them), only those whose last reward is such an
/// item. A chest rewarded so makes the game's item of the kind ([`RewardTable::with_texts`]) and its item-get event
/// gives it; [`gift`] gives the named dungeon's instead, before any gift.
#[must_use]
pub fn dungeon_places(rewards: &[Reward]) -> Vec<Reward> {
    let Some(t) = RewardTable::new(rewards) else { return Vec::new() };
    t.rewards().iter().filter(|r| crate::items::dungeon_kind(r.item.as_str()).is_some()).copied().collect()
}

static GIVEN: AtomicU32 = AtomicU32::new(0);

/// Whether this build has the drop reader the sites are after (`game_rewards_features`).
#[must_use]
pub fn features() -> bool {
    Location::rewards_dropRead.func().is_some()
}

/// Drops rewarded since the start (`game_rewards_given`: the tests', and the log's).
#[must_use]
pub fn given() -> u32 {
    GIVEN.load(Ordering::Relaxed)
}

/// The rewards from now on (none: the sites go back to one load, unless a dungeon's item by Longshot's name was ever a
/// reward, [`DUNGEON_PLACES`]) (`game_rewards_set`). Copied and sorted by id; a later rule for the same id wins. Any
/// thread; the table replaced is freed once no site can still hold it.
pub fn set(rewards: &[Reward]) -> Result<(), RewardsError> {
    let id = table_id("rewards.drop")?;
    tables::publish(id, reward_table(rewards, &DUNGEON_PLACES).map(|t| Box::new(t.with_texts())));
    Ok(())
}

/// Whether a reward by place of a dungeon's item by Longshot's name was ever published in this run: from then on the
/// rewards' and the gifts' tables are never taken down (with no rule, an empty one), so a chest made with such an item
/// ([`LOADED`]) is always seen made again and given, whatever thread made it while its rule was being removed. Set
/// before the table with the reward is published, and never cleared.
static DUNGEON_PLACES: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);

/// The rewards' table [`set`] publishes for `rewards`, by the latch `ever` ([`DUNGEON_PLACES`]).
fn reward_table(rewards: &[Reward], ever: &core::sync::atomic::AtomicBool) -> Option<RewardTable> {
    let t = RewardTable::new(rewards);
    if t.as_ref().is_some_and(has_dungeon_place) {
        ever.store(true, Ordering::SeqCst);
    }
    t.or_else(|| ever.load(Ordering::SeqCst).then(RewardTable::empty))
}

/// Whether a reward the table keeps (a place's last) is a dungeon's item by Longshot's name: one a later reward for its
/// place replaced reaches no chest.
fn has_dungeon_place(t: &RewardTable) -> bool {
    t.rewards.iter().any(|r| crate::items::dungeon_kind(r.item.as_str()).is_some())
}

/// (the sites' inline C, just after the drop's name was read, while "rewards.drop" is published: `hos_rewards_drop`)
/// Writes the reward's item in place of the drop's name when the dropping actor's placement has one. `drop` is the
/// drop's record; `info` the reader's second argument. A buffer too small for the name keeps the game's drop: never a
/// cut name.
pub fn drop(table: &RewardTable, drop: u64, info: u64) {
    if table.rewards.is_empty() || info == 0 {
        return;
    }
    let Some(actor) = layout::DROP_INFO_ACTOR.read(info) else { return };
    let Some(id) = flags::actor_placement_id(actor).filter(|&id| id != 0) else { return };
    let Ok(i) = table.rewards.binary_search_by_key(&id, |r| r.id) else { return };
    let name = table.rewards[i].item.bytes();
    // (a dungeon's item by Longshot's name is a chest's reward: a drop no actor has the name of is the game's own)
    if name.is_empty() || crate::items::dungeon_kind(table.rewards[i].item.as_str()).is_some() {
        return;
    }
    let Some(buf) = layout::DROP_NAME.read_ptr(drop) else { return };
    let Some(cap) = layout::DROP_NAME_CAP.read(drop) else { return };
    if cap < 1 || name.len() + 1 > cap as usize {
        return;
    }
    if write_name(buf, name) {
        GIVEN.fetch_add(1, Ordering::Relaxed);
    }
}

// ---- what a placement's actor makes (rewards.content) ----

/// (the site's inline C, before an AI's actor holder makes an actor by its file name, while "rewards.drop" is
/// published: `hos_rewards_content`; `node` the AI's node, `frame` the frame holding the name's pointer)
///
/// A reward whose placement id is the AI's owner's (read whether or not the save keeps the placement by it: a game
/// chest's record has the saved-by-id bit clear) makes the reward's item instead, when the owner is a game chest
/// ([`is_chest`]: the node is every AI's, and a pot's or an enemy's drop is [`drop`]'s): the holder is asked with the
/// item's name, a text of the run's pool made when the table was ([`RewardTable::with_texts`]). So a chest holds the
/// reward, its model, its get animation and text, and what its item-get event gives. The game's own text is never
/// written, and nothing is allocated here. A chest made with a dungeon's item by Longshot's name is kept in [`LOADED`]
/// with it, and a chest's placement made again replaces or clears that.
pub fn content(table: &RewardTable, node: u64, frame: u64) {
    if node == 0 {
        return;
    }
    let owner = layout::NODE_LINK
        .read_ptr(node)
        .and_then(|n1| layout::NODE_LINK.read_ptr(n1))
        .and_then(|n2| layout::NODE_OWNER.read(n2));
    let Some(owner) = owner.filter(|&o| is_chest(o)) else { return };
    let Some(id) = flags::actor_placement_key(owner) else { return };
    // (the chest made again: what it was made with before is gone, whatever it is made with now)
    loaded_set(id, None);
    let Ok(i) = table.rewards.binary_search_by_key(&id, |r| r.id) else { return };
    let Some(text) = table.texts.get(i).copied().filter(|&t| t != 0) else { return };
    // (a dungeon's item by Longshot's name of a dungeon the player's game has no flags of, which `add` could not refuse
    // before the game had data to ask: the chest's own request, as no give could count it)
    let item = table.rewards[i].item;
    if crate::items::dungeon_kind(item.as_str()).is_some() && crate::items::dungeon_known(item.as_str()) != Some(true) {
        if !UNKNOWN_DUNGEON_SAID.swap(true, Ordering::Relaxed) {
            host_sys::log::info(&format!(
                "rewards: {}: no such dungeon in this game, the chest keeps its item",
                item.as_str()
            ));
        }
        return;
    }
    let Some(cell) = frame.checked_add(layout::CONTENT_NAME) else { return };
    // (the frame's cell must hold a pointer now: a frame that is not the holder's is left alone)
    if mem::read::<u64>(cell, 0).is_none_or(|p| p == 0) {
        return;
    }
    // (a cell that cannot be written: the game asks with its own name)
    if mem::write::<u64>(cell, 0, text) && crate::items::dungeon_kind(item.as_str()).is_some() {
        loaded_set(id, Some(item));
    }
}

/// The most chests [`LOADED`] keeps: more than a map loads with a dungeon's item (a randomizer's every dungeon item is
/// under 150), the oldest replaced past it.
const LOADED_MAX: usize = 256;

/// The game chests [`content`] made with a dungeon's item by Longshot's name (the game's item of its kind), by
/// placement id (0 a free slot), with that item: what the chest gives ([`gift`], [`dungeon_add`]) for as long as it is
/// loaded, whatever the rules are by the time it is opened (its reward removed, or replaced by another dungeon's). A
/// chest's placement made again replaces its record or clears it: the rewards' and the gifts' tables stay published
/// ([`DUNGEON_PLACES`]), so `rewards.content`, `rewards.gift` and `rewards.giftCount` see it. Any thread.
static LOADED: std::sync::Mutex<([(u64, ItemName); LOADED_MAX], usize)> =
    std::sync::Mutex::new(([(0, FixedName([0; layout::ITEM_CAP])); LOADED_MAX], 0));

/// [`LOADED`]'s record of the chest placement `id`: set to `item`, or cleared (`None`).
fn loaded_set(id: u64, item: Option<ItemName>) {
    if id == 0 {
        return;
    }
    let mut l = lock(&LOADED);
    let (slots, next) = &mut *l;
    if let Some(s) = slots.iter_mut().find(|s| s.0 == id) {
        *s = item.map_or((0, FixedName([0; layout::ITEM_CAP])), |i| (id, i));
        return;
    }
    let Some(item) = item else { return };
    let i = slots.iter().position(|s| s.0 == 0).unwrap_or_else(|| {
        let i = *next;
        *next = (i + 1) % LOADED_MAX;
        i
    });
    slots[i] = (id, item);
}

/// The dungeon's item by Longshot's name of `kind` the chest placement `id` was made with ([`LOADED`]), if any.
fn loaded(kind: DungeonKind, id: u64) -> Option<ItemName> {
    if id == 0 {
        return None;
    }
    let l = lock(&LOADED);
    let (_, item) = l.0.iter().find(|s| s.0 == id)?;
    (crate::items::dungeon_kind(item.as_str()) == Some(kind)).then_some(*item)
}

/// Whether a chest made with a dungeon's item is kept ([`LOADED`]).
fn loaded_any() -> bool {
    lock(&LOADED).0.iter().any(|s| s.0 != 0)
}

/// Whether the log said a chest kept its item for a dungeon of no flags.
static UNKNOWN_DUNGEON_SAID: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);

/// The first bytes of a game chest's actor file's name: `Obj_TBox_A_01` to `_A_06`, their `_NoBake` kinds and
/// `Obj_TBox_GlassTruth_A_01`, in every map read (a chest's pedestal, `Obj_TBoxPedestal_A_01`, is not one).
const CHEST_ACTOR: &[u8] = b"Obj_TBox_";

/// The first bytes of the Treasure Chest Shop's chests' actor file's name (`Obj_HrlCity_Shop_TBox_A_01`): not game
/// chests by [`CHEST_ACTOR`] (they keep no opened state; their item is the shop's game's).
const SHOP_CHEST_ACTOR: &[u8] = b"Obj_HrlCity_Shop_TBox_";

/// Whether an actor's file's name starts with `prefix` (at most 32 bytes). Bounded reads.
fn file_starts(actor: u64, prefix: &[u8]) -> bool {
    let mut name = [0u8; 32];
    let Some(name) = name.get_mut(..prefix.len()) else { return false };
    crate::layout::rules::ACTOR_FILE.read_ptr(actor).is_some_and(|f| mem::read_bytes(f, 0, name)) && name == prefix
}

/// Whether an actor's file's name is `name` (at most [`layout::ITEM_CAP`] bytes). Bounded reads.
fn is_actor_file(actor: u64, name: &[u8]) -> bool {
    name.len() < layout::ITEM_CAP && crate::layout::rules::ACTOR_FILE.read_ptr(actor).is_some_and(|f| text_is(f, name))
}

/// Whether an actor is one of the game's chests, by its actor file's name ([`CHEST_ACTOR`]). Bounded reads.
fn is_chest(actor: u64) -> bool {
    file_starts(actor, CHEST_ACTOR)
}

/// Item names the run keeps as texts (one an item: a mod's rewards name a few hundred items at most), each in a slot
/// of [`layout::ITEM_CAP`] bytes of one block: 64 KiB of the host's guest memory, asked for once.
const NAMES_MAX: usize = 1024;

/// The run's item names as texts in guest memory ([`NamePool::text`]).
static POOL: std::sync::Mutex<NamePool> = std::sync::Mutex::new(NamePool::new(NAMES_MAX));
/// The gifts' item names as texts ([`GiftTable::with_texts`]): a pool of their own, so the gifts never take the room the
/// rewards by place need.
static GIFT_POOL: std::sync::Mutex<NamePool> = std::sync::Mutex::new(NamePool::new(NAMES_MAX));
/// Whether the log said a gift's item had no text.
static GIFT_POOL_FULL_SAID: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);
/// Whether the log said a reward's item had no text.
static POOL_FULL_SAID: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);

/// Item names as texts in guest memory the game may keep a pointer to, each written once for the run in its slot of
/// one block and never freed or written again (the game may read it after the request that named it returns), at most
/// `cap` names. The block is the host's system memory, asked for whole at the first name, once: the host's allocator
/// stops the game when its region is full, so the pool asks it nothing more however many rules come and go.
struct NamePool {
    names: Vec<Vec<u8>>,
    cap: usize,
    /// The block's guest address, 0 before the first name.
    block: u64,
}

impl NamePool {
    const fn new(cap: usize) -> Self {
        Self { names: Vec::new(), cap, block: 0 }
    }

    /// The text of the `i`th name: its slot.
    fn slot(&self, i: usize) -> u64 {
        self.block + (i * layout::ITEM_CAP) as u64
    }

    /// The text of `name`: the pool's, else a new one while the pool has room. `None` for an empty name or one too long
    /// for a slot, a full pool, or the block not had.
    fn text(&mut self, name: &[u8]) -> Option<u64> {
        if name.is_empty() || name.len() >= layout::ITEM_CAP {
            return None;
        }
        // (the block no longer holding its first name: only a fake host's reset in a test, which drops its memory)
        if self.names.first().is_some_and(|first| !text_is(self.block, first)) {
            self.names.clear();
            self.block = 0;
        }
        if let Some(i) = self.names.iter().position(|n| n == name) {
            return Some(self.slot(i));
        }
        if self.names.len() >= self.cap {
            return None;
        }
        if self.block == 0 {
            self.block = host_sys::mem::sys_alloc((self.cap * layout::ITEM_CAP) as u64, 16)?;
        }
        let at = self.slot(self.names.len());
        if !write_name(at, name) {
            return None;
        }
        self.names.push(name.to_vec());
        Some(at)
    }
}

/// Whether the text at `at` is `name`, its NUL included.
fn text_is(at: u64, name: &[u8]) -> bool {
    let mut b = vec![0u8; name.len() + 1];
    mem::read_bytes(at, 0, &mut b) && b[..name.len()] == *name && b[name.len()] == 0
}

/// Writes a name and its NUL at `at`, and marks the bytes written.
fn write_name(at: u64, name: &[u8]) -> bool {
    let mut b = Vec::with_capacity(name.len() + 1);
    b.extend_from_slice(name);
    b.push(0);
    mem::write_bytes(at, 0, &b)
}

// ---- what events give (rewards.gift, rewards.giftCount) ----

/// One gift: what an event gives instead of an item. The C's `GameGift`.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Gift {
    /// The giver's placement id, 0 any.
    pub giver: u64,
    /// The map (`state().map`'s name), empty any.
    pub map: MapName,
    /// The item the game would give.
    pub gives: ItemName,
    /// What it gives instead.
    pub item: ItemName,
    /// How many, 1 to [`layout::GIFT_COUNT_MAX`]; 0 the event's own (a dungeon's item by Longshot's name in place of
    /// an item not of its kind: one).
    pub count: i32,
    /// Its text: [`GIFT_TEXT_ITEM`] (the event's item-get texts name the gift's item) or [`GIFT_TEXT_KEEP`] (the game's).
    pub text: u32,
}

/// [`Gift::text`]: the event's item-get message and caption are the gift's item's own ([`text_name`]).
pub const GIFT_TEXT_ITEM: u32 = 0;
/// [`Gift::text`]: the event's item-get texts stay the game's (`give.text: "keep"`).
pub const GIFT_TEXT_KEEP: u32 = 1;

const _: () = {
    use core::mem::{offset_of, size_of};
    assert!(size_of::<Gift>() == 208);
    assert!(offset_of!(Gift, map) == 8);
    assert!(offset_of!(Gift, gives) == 72);
    assert!(offset_of!(Gift, item) == 136);
    assert!(offset_of!(Gift, count) == 200);
    assert!(offset_of!(Gift, text) == 204);
};

/// The gifts' table ("rewards.gift"), in the order given: the site looks for the best match.
#[repr(C)]
#[derive(Debug)]
pub struct GiftTable {
    /// The C's header (count, padding), kept for its layout: the slice has its own count.
    _n: u32,
    _pad: u32,
    gifts: Box<[Gift]>,
    /// The rewards by place of a dungeon's item by Longshot's name ([`dungeon_places`]), sorted by id: apart from the
    /// gifts, so neither the gifts' bound nor their ranks reach them.
    places: Box<[Reward]>,
    /// For each gift, the text of the item its event's get texts name ([`GiftTable::with_texts`]: the run's pool, as
    /// [`RewardTable::with_texts`]'s), 0 for none (the game's texts).
    texts: Box<[u64]>,
}

const _: () = assert!(core::mem::offset_of!(GiftTable, gifts) == 8);

impl GiftTable {
    /// The table of these gifts (at most [`layout::GIFTS_MAX`]) and of the rewards by place of a dungeon's item by
    /// Longshot's name (`places`, as [`dungeon_places`] makes them: at most [`layout::REWARDS_MAX`]), `None` when
    /// there are neither.
    #[must_use]
    pub fn new(gifts: &[Gift], places: &[Reward]) -> Option<Self> {
        let gifts: Box<[Gift]> = gifts.iter().take(layout::GIFTS_MAX).copied().collect();
        let mut places: Vec<Reward> = places
            .iter()
            .filter(|r| r.id != 0 && crate::items::dungeon_kind(r.item.as_str()).is_some())
            .take(layout::REWARDS_MAX)
            .copied()
            .collect();
        places.sort_by_key(|r| r.id);
        places.dedup_by(|later, earlier| {
            // (the later of one id wins, as in the rewards' table)
            let same = later.id == earlier.id;
            if same {
                *earlier = *later;
            }
            same
        });
        (!gifts.is_empty() || !places.is_empty()).then(|| Self {
            _n: gifts.len() as u32,
            _pad: 0,
            texts: vec![0; gifts.len()].into_boxed_slice(),
            gifts,
            places: places.into_boxed_slice(),
        })
    }

    /// The table with each gift's text of the item its event's get texts name ([`shown_item`]; none for a gift that
    /// keeps the game's text), from the run's pool of names (made once a name, never freed: a site may hold the text
    /// after the table is gone), the gifts' own ([`GIFT_POOL`]). A gift past the pool's room keeps the game's texts,
    /// said once in the log.
    #[must_use]
    pub fn with_texts(mut self) -> Self {
        let mut pool = GIFT_POOL.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let mut missing = 0usize;
        for (g, t) in self.gifts.iter().zip(self.texts.iter_mut()) {
            *t = if g.text == GIFT_TEXT_KEEP { 0 } else { pool.text(shown_item(&g.item)).unwrap_or(0) };
            missing += usize::from(*t == 0 && g.text != GIFT_TEXT_KEEP && !g.item.is_empty());
        }
        core::mem::drop(pool);
        if missing > 0 && !GIFT_POOL_FULL_SAID.swap(true, Ordering::Relaxed) {
            host_sys::log::info(&format!(
                "rewards: {missing} gift(s) have no text for their item (the run keeps at most {NAMES_MAX} gifts' item \
                 names, or the host's memory is full): their events show the game's item-get texts"
            ));
        }
        self
    }

    /// The table of no gift, published while a chest made with a dungeon's item is loaded ([`LOADED`]).
    fn empty() -> Self {
        Self { _n: 0, _pad: 0, gifts: Box::new([]), places: Box::new([]), texts: Box::new([]) }
    }

    /// Its gifts.
    #[must_use]
    pub fn gifts(&self) -> &[Gift] {
        &self.gifts
    }

    /// The item the best gift of `name` with no giver gives in place of it ([`gift_instead`]), on the map `map` names
    /// (asked only when a gift names one): `None` when that gift is of `name`'s own (a count), or there is none.
    fn instead(&self, name: &str, map: impl FnOnce() -> Vec<u8>) -> Option<ItemName> {
        self.best(name.as_bytes(), || 0, map).map(|g| g.item).filter(|i| i.as_str() != name)
    }

    /// The best gift for an item given by name: one with a giver wins over one with a map only, which wins over one
    /// with neither; among equals the later. `giver` and `map` are asked only when a gift names one.
    fn best(&self, name: &[u8], giver: impl FnOnce() -> u64, map: impl FnOnce() -> Vec<u8>) -> Option<&Gift> {
        self.best_at(name, giver, map).map(|i| &self.gifts[i])
    }

    /// [`GiftTable::best`]'s gift, by its index.
    fn best_at(&self, name: &[u8], giver: impl FnOnce() -> u64, map: impl FnOnce() -> Vec<u8>) -> Option<usize> {
        let giver = LazyCell::new(giver);
        let map = LazyCell::new(map);
        let mut best: Option<(usize, u8)> = None;
        for (i, g) in self.gifts.iter().enumerate().filter(|(_, g)| g.gives.bytes() == name) {
            if g.giver != 0 && *giver != g.giver {
                continue;
            }
            if !g.map.is_empty() && map.as_slice() != g.map.bytes() {
                continue;
            }
            let rank = (if g.giver != 0 { 2 } else { 0 }) + u8::from(!g.map.is_empty());
            if best.is_none_or(|(_, r)| rank >= r) {
                best = Some((i, rank));
            }
        }
        best.map(|(i, _)| i)
    }

    /// The text of the item an event's give of `name` names in its item-get texts, as [`gift`] will give it (`giver`
    /// the give's giver, `chest` the placement of the game chest that started the event, `map` the map: each asked
    /// only when needed), `None` for the game's own texts: no gift, a gift of the same item (a count), a gift that
    /// keeps the game's text, the game's dungeon item a chest was made with or a gift of its kind keeps (the event
    /// gives that name), or a dungeon's item by Longshot's name of a dungeon the game has no flags of (no give).
    fn text_of(
        &self,
        name: &[u8],
        giver: impl FnOnce() -> u64,
        chest: impl FnOnce() -> u64,
        map: impl FnOnce() -> Vec<u8>,
    ) -> Option<u64> {
        if self.gifts.is_empty() {
            return None;
        }
        let giver = LazyCell::new(giver);
        let map = LazyCell::new(map);
        // (as gift(): the game's own dungeon item of a kind, which a chest was made with or a gift of that kind names,
        // is given by its name; the dungeon's is given beside it)
        if let Some(kind) = DungeonKind::of_actor(name) {
            if loaded(kind, chest()).is_some() {
                return None;
            }
            if self
                .best(name, || *giver, || map.clone())
                .is_some_and(|g| crate::items::dungeon_kind(g.item.as_str()) == Some(kind))
            {
                return None;
            }
        }
        let i = self.best_at(name, || *giver, || map.clone())?;
        let g = &self.gifts[i];
        if g.text == GIFT_TEXT_KEEP {
            return None;
        }
        if crate::items::dungeon_kind(g.item.as_str()).is_some()
            && crate::items::dungeon_known(g.item.as_str()) != Some(true)
        {
            return None;
        }
        let shown = shown_item(&g.item);
        if shown.is_empty() || shown == name {
            return None;
        }
        self.texts.get(i).copied().filter(|&t| t != 0)
    }
}

/// The item an event's give names in its item-get texts for a gift of `item`: the item, or for a dungeon's item by
/// Longshot's name, which no actor has, the game's own item of its kind (the one the event gives, [`gift`]).
fn shown_item(item: &ItemName) -> &[u8] {
    chest_item(item)
}

/// A dungeon's item by Longshot's name [`gift`] found for an action, for [`gift_count_with`] to give.
#[derive(Debug, Clone, Copy)]
struct DungeonGift {
    /// The action's frame.
    frame: u64,
    /// The dungeon's item by Longshot's name.
    item: ItemName,
    /// How many: the gift's count of small keys (0: the action's, or one in place of an item not of its kind), 1 for
    /// a reward by place.
    count: i32,
    /// For a gift in place of an item not of its kind, the frame's name buffer and the event's own item it held,
    /// before [`gift`] wrote the game's item of the kind there: put back when nothing is given.
    swapped: Option<(u64, ItemName)>,
    /// The action's count [`gift`] read from its node before it wrote ([`node_count`]), for the count's site to
    /// compare (`None` for a gift of the same kind, which writes nothing).
    read: Option<i32>,
    /// For a gift in place of an item not of its kind, the event's texts' record [`gift`] took ([`texts_said`]) and
    /// the item they are checked against when the dungeon's is given (the game's item of its kind, or the event's own
    /// for a gift that keeps its texts): checked where the count's site settles the give.
    texts: Option<(Option<LastNamed>, ItemName)>,
}

impl DungeonGift {
    /// The event's texts checked against what the action gave ([`texts_said`]): the dungeon's item, shown as its kind's
    /// (`given`), else the event's own put back. Only for a gift in place of an item not of its kind.
    fn texts_said(&self, given: bool) {
        if let (Some((last, shown)), Some((_, own))) = (self.texts, self.swapped) {
            texts_said(last, own.bytes(), if given { shown.bytes() } else { own.bytes() });
        }
    }

    /// Whether the frame's buffer still holds what [`gift`] wrote there in place of the event's own item (the game's
    /// item of the kind): only then is it given or the event's own put back. `None` for no such write.
    fn swap_holds(&self) -> Option<bool> {
        let (text, _) = self.swapped?;
        let kind = crate::items::dungeon_kind(self.item.as_str())?;
        Some(text_is(text, kind.actor().as_bytes()))
    }
}

thread_local! {
    // (the count of the gift rewards.gift just wrote on this thread, for the action's add that follows: its frame)
    static GIFT_COUNT: Cell<Option<(u64, i32)>> = const { Cell::new(None) };
    // (the dungeon's item by Longshot's name rewards.gift found on this thread, given by rewards.giftCount once the
    // action's count says it gives)
    static DUNGEON_GIFT: Cell<Option<DungeonGift>> = const { Cell::new(None) };
    // (gifts held off on this thread, [`without_gifts`])
    static NO_GIFTS: Cell<bool> = const { Cell::new(false) };
}

/// The gifts from now on, with the rewards by place of a dungeon's item by Longshot's name (`places`,
/// [`dungeon_places`]: the site is up for the chests made with them, [`LOADED`]) (neither: the site costs one load,
/// unless such a reward, or a gift that names an event's texts, was ever published: [`DUNGEON_PLACES`],
/// [`GIFT_TEXTS`]) (`game_gifts_set`). Any thread.
pub fn gifts_set(gifts: &[Gift], places: &[Reward]) -> Result<(), RewardsError> {
    let id = table_id("rewards.gift")?;
    tables::publish(id, gift_table(gifts, places, &DUNGEON_PLACES, &GIFT_TEXTS).map(|t| Box::new(t.with_texts())));
    Ok(())
}

/// Whether a gift that names an event's item-get texts ([`text_name`]) was ever published in this run: from then on the
/// gifts' table is never taken down (with no rule, an empty one), so a label whose name a gift's rule pointed at the
/// gift's item reaches its found site ([`found_with`]) even when that rule went between the two sites. Never cleared.
static GIFT_TEXTS: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);

/// The gifts' table [`gifts_set`] publishes for `gifts` and `places`, by the latches `ever` ([`DUNGEON_PLACES`]) and
/// `texts` ([`GIFT_TEXTS`]).
fn gift_table(
    gifts: &[Gift],
    places: &[Reward],
    ever: &core::sync::atomic::AtomicBool,
    texts: &core::sync::atomic::AtomicBool,
) -> Option<GiftTable> {
    let t = GiftTable::new(gifts, places);
    // (a gift that names the texts: set before its table is published, so no later table of none takes it down)
    if t.as_ref().is_some_and(|t| t.gifts().iter().any(|g| g.text != GIFT_TEXT_KEEP)) {
        texts.store(true, Ordering::SeqCst);
    }
    // (a dungeon's item by Longshot's name as a gift too: a give rewards.gift wrote must reach rewards.giftCount, which
    // is up while this table is, even when its rule went between the two sites)
    if t.as_ref().is_some_and(|t| {
        !t.places.is_empty() || t.gifts().iter().any(|g| crate::items::dungeon_kind(g.item.as_str()).is_some())
    }) {
        ever.store(true, Ordering::SeqCst);
    }
    t.or_else(|| (ever.load(Ordering::SeqCst) || texts.load(Ordering::SeqCst)).then(GiftTable::empty))
}

/// The item a mod's give of `name` (`items.grant`) adds in place of it: the best gift ([`GiftTable::best`]) of `name`
/// with no giver (a give has none: no event's placement) on the current map, the one the gift site picks in the give's
/// action, when it is of another item. `None`: the action adds `name` (no gift, or one of its own, a count). Any
/// thread.
#[must_use]
pub fn gift_instead(name: &str) -> Option<ItemName> {
    let Ok(id) = table_id("rewards.gift") else { return None };
    tables::with_live::<GiftTable, _>(id, |t| t.and_then(|t| t.instead(name, current_map)))
}

/// The item the gifts make of an event's give of `gives` (`game_gift_of`): `map` the current map's name, `giver` the
/// giver's placement id (0 none); `None` when no gift matches. The best gift's ([`GiftTable::best`], the one the site
/// picks): one naming the giver wins over one naming the map only, over one naming neither; among equals the later.
/// Pure.
#[must_use]
pub fn gift_of(gifts: &[Gift], gives: &[u8], map: &[u8], giver: u64) -> Option<ItemName> {
    GiftTable::new(gifts, &[])?.best(gives, || giver, || map.to_vec()).map(|g| g.item)
}

/// Runs `f` with gifts held off on this thread: an action it calls gives the item it names, at its count (the undo
/// journal's give back of what a take took, and every take: a gift is never what is taken).
pub fn without_gifts<R>(f: impl FnOnce() -> R) -> R {
    // (put back however `f` ends, a panic too)
    struct Restore(bool);
    impl Drop for Restore {
        fn drop(&mut self) {
            NO_GIFTS.set(self.0);
        }
    }
    let _restore = Restore(NO_GIFTS.replace(true));
    f()
}

/// The map the gifts compare: the game's current map, cut as the C's 64-byte buffer was.
fn current_map() -> Vec<u8> {
    let mut m = GameData::current().and_then(crate::state::map).unwrap_or_default().into_bytes();
    m.truncate(layout::MAP_CAP - 1);
    m
}

/// (rewards.gift's inline C, while "rewards.gift" is published: `hos_rewards_gift`)
/// `frame` is the action's x29, `node` its x19: the item the action is about to give, in the frame's own name buffer,
/// becomes the best gift's.
///
/// The game's own item of a dungeon item's kind (`Item_Dungeon_SmallKey`), given by a game chest made with a
/// dungeon's item by Longshot's name of that kind ([`LOADED`]), else the best gift of one, is that item: the name is
/// left as it is (the action gives the game's item, a name it knows: one it does not know fails the action, and the
/// event waits on it), and [`gift_count_with`], at the action's count, gives the named dungeon's flags when the
/// action gives (the gift's count of small keys, else the action's; a reward by place one). The game's item counts for
/// no dungeon outside one; inside one, `rewards.dungeon*` holds that add, the one after that give alone
/// ([`DUNGEON_HOLD`]).
///
/// A gift of a dungeon's item by Longshot's name for any other item (an NPC's prize, a scrub's sale) writes the game's
/// own item of its kind in its place, as any gift is written, and is given the same way: the gift's count of small
/// keys, else one (never the action's: ten bombs are not ten keys), and the action gives one of the game's item. The
/// event's own name is kept, and put back when the action takes (a count below 1) or the named dungeon is not given.
/// The action reads its name between the two sites, so the game's item is written only when the give is known to
/// give: a count of 1 or more read from the action's node ([`node_count`]; a take, or a count it cannot read, is not
/// written) and a dungeon the game has flags of. The put-back is for a count the count's site then disagrees with.
pub fn gift(table: &GiftTable, frame: u64, node: u64) {
    let last = last_named_take();
    GIFT_COUNT.set(None);
    DUNGEON_GIFT.set(None);
    dungeon_hold_set(None);
    // (no gift, no place and no chest made with a dungeon's item: the event gives its own, said against its texts
    // when they were made while a gift's rule was up)
    let none = table.gifts.is_empty() && table.places.is_empty() && !loaded_any();
    if NO_GIFTS.get() || (none && last.is_none()) || frame < layout::GIFT_NAME_BELOW {
        return;
    }
    let Some(text) = mem::read_ptr(frame - layout::GIFT_NAME_BELOW, 0) else { return };
    let Some(cap) = mem::read::<i32>(frame - layout::GIFT_CAP_BELOW, 0) else { return };
    if !(2..=layout::GIFT_CAP_MAX).contains(&cap) {
        return;
    }
    // (the buffer is the frame's own, just after its capacity: a text anywhere else is not written)
    if text <= frame - layout::GIFT_CAP_BELOW || text.checked_add(cap as u64).is_none_or(|end| end > frame) {
        return;
    }
    let name = guest_text(text, layout::ITEM_CAP - 1);
    if name.is_empty() {
        return;
    }
    if none {
        texts_said(last, &name, &name);
        return;
    }
    let giver = LazyCell::new(|| giver_placement(node));
    if let Some(kind) = DungeonKind::of_actor(&name) {
        // (the dungeon's item a game chest was made with wins over any gift; then the best gift, of the same kind)
        let chest = if owner_placement(node) == 0 { chest_starter_key() } else { 0 };
        let target = match loaded(kind, chest) {
            Some(item) => Some((item, 1)),
            None => table
                .best(&name, || *giver, current_map)
                .filter(|g| crate::items::dungeon_kind(g.item.as_str()) == Some(kind))
                .map(|g| (g.item, g.count.max(0))),
        };
        if let Some((item, count)) = target {
            texts_said(last, &name, &name);
            DUNGEON_GIFT.set(Some(DungeonGift { frame, item, count, swapped: None, read: None, texts: None }));
            return;
        }
    }
    let Some(best) = table.best(&name, || *giver, current_map) else {
        texts_said(last, &name, &name);
        return;
    };
    // (a dungeon's item by Longshot's name for any other item: no action knows the name, so the action gives the
    // game's own item of its kind, written as any gift's name, and gift_count_with gives the named dungeon's)
    if let Some(kind) = crate::items::dungeon_kind(best.item.as_str()) {
        // (decided before the write: a dungeon the game has no flags of gives nothing, nor does a take; the event
        // keeps its own item throughout)
        let read = node_count(node);
        if crate::items::dungeon_known(best.item.as_str()) != Some(true) || !read.is_some_and(|c| c >= 1) {
            texts_said(last, &name, &name);
            return;
        }
        let actor = kind.actor().as_bytes();
        // (the event's own name is put back when nothing is given: one cut by the read, not ended where it was read
        // to, could not be, so the event keeps it)
        let ended = name.len() < cap as usize && mem::read::<u8>(text + name.len() as u64, 0) == Some(0);
        if !ended || actor.len() + 1 > cap as usize || !write_name(text, actor) {
            texts_said(last, &name, &name);
            return;
        }
        let mut own = ItemName::EMPTY;
        own.0[..name.len()].copy_from_slice(&name);
        let mut shown = ItemName::EMPTY;
        let s = if best.text == GIFT_TEXT_KEEP { name.as_slice() } else { actor };
        shown.0[..s.len()].copy_from_slice(s);
        DUNGEON_GIFT.set(Some(DungeonGift {
            frame,
            item: best.item,
            count: best.count.max(0),
            swapped: Some((text, own)),
            read,
            texts: Some((last, shown)),
        }));
        return;
    }
    let item = best.item.bytes();
    // (a name too long for the buffer: the game's own, never a cut name)
    if item.is_empty() || item.len() + 1 > cap as usize || !write_name(text, item) {
        texts_said(last, &name, &name);
        return;
    }
    texts_said(last, &name, if best.text == GIFT_TEXT_KEEP || item == name.as_slice() { &name } else { item });
    if best.count > 0 {
        GIFT_COUNT.set(Some((frame, best.count)));
    }
}

/// The count of the action whose node `node` is (the action's x19), as the count's site loads it
/// ([`layout::NODE_COUNT`]): `None` when it cannot be read.
fn node_count(node: u64) -> Option<i32> {
    let param = mem::read::<u64>(node.checked_add(layout::NODE_COUNT.offset())?, 0)? & !3;
    if param == 0 {
        return None;
    }
    mem::read::<i32>(param, 0)
}

static COUNT_DIFFERED: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);

/// (rewards.giftCount's inline C, while "rewards.gift" is published: `hos_rewards_gift_count`; the table is not
/// read) The count of the gift [`gift`] just wrote for this frame on this thread when it has one, else the game's
/// `count`; read once. A remove (a count below 1) is the game's. With no context to call the game's flag setters from,
/// a dungeon's item by Longshot's name [`gift`] found is not given ([`gift_count_with`]), and the event's own item it
/// replaced is put back.
#[must_use]
pub fn gift_count(frame: u64, count: u32) -> u32 {
    if let Some(d) = DUNGEON_GIFT.take()
        && d.frame == frame
        && d.swap_holds() == Some(true)
        && let Some((text, own)) = d.swapped
    {
        write_name(text, own.bytes());
        d.texts_said(false);
    }
    match GIFT_COUNT.take() {
        Some((f, c)) if f == frame && count.cast_signed() >= 1 => c as u32,
        _ => count,
    }
}

/// [`gift_count`] on a hook's guest thread (`caller` its context): a dungeon's item by Longshot's name [`gift`]
/// found for this frame is given here, when the action gives (`count` 1 or more: a remove is the game's), by the
/// named dungeon's flags, its own count or the action's; the game's item is still given, `count` of it, and inside a
/// dungeon its add, the next of its kind in this event, is held ([`DUNGEON_HOLD`]).
///
/// One [`gift`] wrote in place of another item gives its own count of small keys, else one, and the action one of the
/// game's item (its add held as above); when nothing is given (a remove, a dungeon the game has no flags of), the
/// event's own item is put back and the action's count is the game's. Either only while the buffer still holds the
/// game's item [`gift`] wrote. A count is at most [`crate::layout::items::COUNT_MAX`].
#[must_use]
pub fn gift_count_with(caller: &mut impl Caller, frame: u64, count: u32) -> u32 {
    if let Some(d) = DUNGEON_GIFT.take()
        && d.frame == frame
    {
        GIFT_COUNT.set(None);
        // (a buffer that no longer holds the game's item gift wrote: not this action's give, left as it is)
        if d.swap_holds() == Some(false) {
            return count;
        }
        let max = crate::layout::items::COUNT_MAX;
        let asked = count.cast_signed();
        // (the count gift read from the node is the one loaded here: said once if not, and the put-back below decides)
        if d.read.is_some_and(|r| r != asked) && !COUNT_DIFFERED.swap(true, Ordering::Relaxed) {
            host_sys::log::info(&format!(
                "rewards: the action's count read at its gift ({:?}) is not its count's ({asked}): put back on a take",
                d.read
            ));
        }
        let n = match (d.count, d.swapped) {
            (n, _) if n > 0 => n.min(max),
            (_, Some(_)) => 1,
            (_, None) => asked.min(max),
        };
        let shown = crate::items::held(d.item.as_str());
        let given = asked >= 1
            && match crate::items::give_dungeon(caller, d.item.as_str(), n) {
                Ok(moved) => {
                    // (a give's action (items.grant) is this item's give: the grant reports it, the journal keeps it)
                    crate::items::gift_dungeon_given(crate::items::Moved {
                        item: d.item.as_str().to_owned(),
                        count: moved,
                        shown,
                    });
                    if let Some(kind) = crate::items::dungeon_kind(d.item.as_str()) {
                        dungeon_hold_set(Some((kind, starter_key())));
                    }
                    true
                }
                Err(e) => {
                    host_sys::log::info(&format!("rewards: {} not given: {e}", d.item.as_str()));
                    false
                }
            };
        d.texts_said(given);
        return match d.swapped {
            None => count,
            Some(_) if given => 1,
            Some((text, own)) => {
                write_name(text, own.bytes());
                count
            }
        };
    }
    gift_count(frame, count)
}

// ---- the game's dungeon adds (rewards.dungeon*) ----

/// rewards.dungeonSmallKey (entry, can return; engine): the game is about to add `w1` small keys to the dungeon the
/// player is in. Non-zero holds it (the function returns at once), as [`on_dungeon_add`] says.
pub(crate) fn on_dungeon_small_key(cx: &mut SiteCx<'_, '_>) -> i32 {
    on_dungeon_add(cx, DungeonKind::SmallKey)
}

/// rewards.dungeonMap (entry, can return; engine): the game is about to set the map's flag of the dungeon the player
/// is in to `w1` bit 0. As [`on_dungeon_small_key`].
pub(crate) fn on_dungeon_map(cx: &mut SiteCx<'_, '_>) -> i32 {
    on_dungeon_add(cx, DungeonKind::Map)
}

/// rewards.dungeonCompass (entry, can return; engine): the compass's, as [`on_dungeon_map`].
pub(crate) fn on_dungeon_compass(cx: &mut SiteCx<'_, '_>) -> i32 {
    on_dungeon_add(cx, DungeonKind::Compass)
}

/// rewards.dungeonBossKey (entry, can return; engine): the Boss Key's, as [`on_dungeon_map`].
pub(crate) fn on_dungeon_boss_key(cx: &mut SiteCx<'_, '_>) -> i32 {
    on_dungeon_add(cx, DungeonKind::BossKey)
}

/// The add of a dungeon item the next `rewards.dungeon*` of its kind holds: the kind and the event's starter
/// ([`starter_key`]) of the give [`gift_count_with`] made for its dungeon, set by that give alone and taken by the
/// hold. Any thread: the gift's action and the game's add that follows it may run on different ones.
static DUNGEON_HOLD: std::sync::Mutex<Option<(DungeonKind, u64)>> = std::sync::Mutex::new(None);

fn dungeon_hold_set(v: Option<(DungeonKind, u64)>) {
    *lock(&DUNGEON_HOLD) = v;
}

/// The placement id of the event's starter, 0 for none: what [`DUNGEON_HOLD`] compares.
fn starter_key() -> u64 {
    event_starter().and_then(flags::actor_placement_key).unwrap_or(0)
}

/// The placement id of the event's starter when it is a game chest ([`is_chest`]), 0 otherwise: the chest whose
/// dungeon's item ([`LOADED`]) is given (a placement of another actor, rewarded so, gives its own item).
fn chest_starter_key() -> u64 {
    event_starter().filter(|&a| is_chest(a)).and_then(flags::actor_placement_key).unwrap_or(0)
}

/// The placement id of the event's starter when it is one of the Treasure Chest Shop's chests ([`SHOP_CHEST_ACTOR`]),
/// 0 otherwise: the chest an opening of the shop's game names (`items.checked`).
pub(crate) fn shop_chest_starter_key() -> u64 {
    event_starter().filter(|&a| file_starts(a, SHOP_CHEST_ACTOR)).and_then(flags::actor_placement_key).unwrap_or(0)
}

/// The game's add of a dungeon item of `kind` to the dungeon the player is in (x0 that dungeon's part of the scene,
/// w1 how many keys, or the flag's value): held (non-zero) when it is a give (a key or more, a flag set) right after
/// [`gift_count_with`] gave a dungeon's item by Longshot's name of that kind, in the same event, for its own dungeon.
///
/// Some chests' item-get events give the game's dungeon item without naming it (the Deku Tree's big chests): the
/// gifts' site never sees them. A give of the kind from a chest (the event's starter) made with a dungeon's item by
/// Longshot's name of the kind ([`LOADED`]), with no mark, is that item's give: given here, for its own dungeon, and
/// the game's add held. Every other add (a key used at a door, another event's, a give whose named dungeon was not
/// given) is the game's.
fn on_dungeon_add(cx: &mut SiteCx<'_, '_>, kind: DungeonKind) -> i32 {
    let v = cx.guest().w(1).cast_signed();
    let Ok(id) = table_id("rewards.gift") else { return 0 };
    i32::from(tables::with_live::<GiftTable, _>(id, |t| dungeon_add(cx.guest(), t, kind, v)))
}

/// [`on_dungeon_add`] with the live gifts' table (`table`) and the add's value `v`: whether the add is held.
fn dungeon_add(caller: &mut impl Caller, table: Option<&GiftTable>, kind: DungeonKind, v: i32) -> bool {
    let gives = if kind == DungeonKind::SmallKey { v > 0 } else { v & 1 == 1 };
    if !gives {
        return false;
    }
    if dungeon_hold_take(kind, starter_key) {
        return true;
    }
    let Some(item) = table.and_then(|_| loaded(kind, chest_starter_key())) else { return false };
    match crate::items::give_dungeon(caller, item.as_str(), 1) {
        Ok(_) => true,
        Err(e) => {
            host_sys::log::info(&format!("rewards: {} not given: {e}", item.as_str()));
            false
        }
    }
}

/// Whether the hold [`gift_count_with`] set is for this add (`kind`, and the event's starter): taken when it is.
fn dungeon_hold_take(kind: DungeonKind, starter: impl FnOnce() -> u64) -> bool {
    let mut hold = lock(&DUNGEON_HOLD);
    match *hold {
        Some((k, s)) if k == kind && s == starter() => {
            *hold = None;
            true
        }
        _ => false,
    }
}

// ---- what a shop asks (rules.prices) ----

/// One price: what a shop asks for an offer. The C's `GamePrice`.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Price {
    /// The item offered, empty any.
    pub item: ItemName,
    /// The map's hash ([`flags::hash`] of `state().map`'s name), 0 any.
    pub map: u32,
    /// 0 to [`layout::PRICE_MAX`] rupees.
    pub price: u32,
    /// The shopkeeper's placement id, 0 any.
    pub giver: u64,
}

const _: () = {
    assert!(core::mem::size_of::<Price>() == 80);
    assert!(core::mem::offset_of!(Price, price) == 68);
    assert!(core::mem::offset_of!(Price, giver) == 72);
};

/// The prices' table ("rules.prices"), in the order given: the site looks for the best match.
#[repr(C)]
#[derive(Debug)]
pub struct PriceTable {
    /// The C's header (count, padding), kept for its layout: the slice has its own count.
    _n: u32,
    _pad: u32,
    prices: Box<[Price]>,
}

const _: () = assert!(core::mem::offset_of!(PriceTable, prices) == 8);

impl PriceTable {
    /// The table of these prices (at most [`layout::PRICES_MAX`], each at most [`layout::PRICE_MAX`]), `None` when
    /// there are none.
    #[must_use]
    pub fn new(prices: &[Price]) -> Option<Self> {
        let prices: Box<[Price]> = prices
            .iter()
            .take(layout::PRICES_MAX)
            .map(|p| Price { price: p.price.min(layout::PRICE_MAX), ..*p })
            .collect();
        (!prices.is_empty()).then_some(Self { _n: prices.len() as u32, _pad: 0, prices })
    }

    /// Its prices.
    #[must_use]
    pub fn prices(&self) -> &[Price] {
        &self.prices
    }
}

/// The prices from now on (none: the sites cost one load) (`game_prices_set`). Any thread.
pub fn prices_set(prices: &[Price]) -> Result<(), RewardsError> {
    let id = table_id("rules.prices")?;
    tables::publish(id, PriceTable::new(prices).map(Box::new));
    Ok(())
}

/// Whether this build has the price's reader the sites follow (`game_prices_features`).
#[must_use]
pub fn prices_features() -> bool {
    Location::rules_priceRead.func().is_some()
}

/// The price the table makes of an offer (`game_price_of`): `item` its name (empty: unread), `map` the host's (0
/// unknown), `giver` the owner's placement id (0 none); `None` when none matches. One naming the giver wins over one
/// naming the item, over one naming the map only; among equals the later. Pure.
#[must_use]
pub fn price_of(prices: &[Price], item: &[u8], map: u32, giver: u64) -> Option<u32> {
    let mut best: Option<(u32, u8)> = None;
    for p in prices {
        if (!p.item.is_empty() && (item.is_empty() || p.item.bytes() != item))
            || (p.map != 0 && (map == 0 || p.map != map))
            || (p.giver != 0 && (giver == 0 || p.giver != giver))
        {
            continue;
        }
        let rank = (if p.giver != 0 { 4 } else { 0 }) + (if p.item.is_empty() { 0 } else { 2 }) + u8::from(p.map != 0);
        if best.is_none_or(|(_, r)| rank >= r) {
            best = Some((p.price, rank));
        }
    }
    best.map(|(p, _)| p)
}

/// A name of letters, digits and `_` from `buf`, ended within it and not empty.
fn item_text(buf: &[u8]) -> Option<Vec<u8>> {
    let len = buf.iter().position(|&b| b == 0)?;
    let name = &buf[..len];
    (!name.is_empty() && name.iter().all(|&b| b.is_ascii_alphanumeric() || b == b'_')).then(|| name.to_vec())
}

/// An offer's item, the name at the entry's +0: a pointer to its text, else the text itself; empty when unread.
fn entry_item(entry: u64) -> Vec<u8> {
    let mut buf = [0u8; layout::ITEM_CAP];
    if let Some(text) = mem::read_ptr(entry, 0)
        && mem::read_bytes(text, 0, &mut buf)
        && let Some(name) = item_text(&buf)
    {
        return name;
    }
    if mem::read_bytes(entry, 0, &mut buf) { item_text(&buf).unwrap_or_default() } else { Vec::new() }
}

/// (rules.price's and rules.priceOther's inline C, while "rules.prices" is published: `hos_rules_price`) The price to
/// keep: `node` the walk's node (x21), `shop` the Shop component (x22), `at` the entry's offset in the walk, `price`
/// the game's.
#[must_use]
pub fn price(table: &PriceTable, node: u64, shop: u64, at: u64, price: u32) -> u32 {
    if table.prices.is_empty() || shop == 0 || !at.is_multiple_of(layout::SHOP_ENTRY_SIZE) {
        return price;
    }
    // (not an entry of this shop's: the game's)
    let Some(count) = layout::SHOP_COUNT.read(shop) else { return price };
    if count > layout::SHOP_ENTRIES_MAX || at / layout::SHOP_ENTRY_SIZE >= u64::from(count) {
        return price;
    }
    let Some(entries) = layout::SHOP_ENTRIES.read_ptr(shop) else { return price };
    let item = entries.checked_add(at).map(entry_item).unwrap_or_default();
    // (the shopkeeper's placement id: only for a rule naming one)
    let giver = if table.prices.iter().any(|p| p.giver != 0) { shopkeeper_placement(node) } else { 0 };
    let Some(q) = price_of(&table.prices, &item, crate::rules::map(), giver) else { return price };
    q
}

// ---- what a bottle is filled with (rules.bottles) ----

/// One fill rule, by names. The C's `GameBottle`.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Bottle {
    /// The content the game would fill a bottle with.
    pub gives: ItemName,
    /// The content it fills it with instead.
    pub item: ItemName,
}

const _: () = assert!(core::mem::size_of::<Bottle>() == 128);

/// One fill, by the contents' numbers.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Fill {
    /// The content the game would fill with.
    pub from: u32,
    /// The content it fills with instead.
    pub to: u32,
}

/// The bottles' table ("rules.bottles"): one fill a content, the later rule's.
#[repr(C)]
#[derive(Debug)]
pub struct BottleTable {
    /// The C's header (count, padding), kept for its layout: the slice has its own count.
    _n: u32,
    _pad: u32,
    fills: Box<[Fill]>,
}

const _: () = assert!(core::mem::offset_of!(BottleTable, fills) == 8);

impl BottleTable {
    /// The table of these fills (a later fill of the same content wins), `None` when there are none.
    #[must_use]
    pub fn new(fills: &[Fill]) -> Option<Self> {
        let mut kept: Vec<Fill> = Vec::new();
        for f in fills {
            match kept.iter_mut().find(|k| k.from == f.from) {
                Some(k) => k.to = f.to,
                None => kept.push(*f),
            }
        }
        (!kept.is_empty()).then(|| Self { _n: kept.len() as u32, _pad: 0, fills: kept.into_boxed_slice() })
    }

    /// Its fills.
    #[must_use]
    pub fn fills(&self) -> &[Fill] {
        &self.fills
    }
}

/// Whether this build has the action and the pouch's lookup (`game_bottles_features`).
#[must_use]
pub fn bottles_features() -> bool {
    Location::rules_bottlePush.func().is_some() && Location::rules_bottleContent.func().is_some()
}

/// A content's number by its name (`game_bottle_content`): the pouch's lookup, called on `caller`'s guest thread
/// with the name record below its stack. `None` when the pouch is not there yet, the name is not one, or the call
/// could not be made.
pub fn bottle_content(caller: &mut impl Caller, name: &str) -> Option<u32> {
    if name.is_empty() || name.len() >= layout::ITEM_CAP || Location::rules_bottleContent.func().is_none() {
        return None;
    }
    let pouch = mem::read_ptr(Location::items_pouch.addr(), 0)?;
    // (the name record below the caller's stack: its first word the text's address, then its capacity; the text after)
    let frame = caller.stack_pointer()?.checked_sub(layout::NAME_RECORD_FRAME)? & !0xf;
    let mut rec = [0u8; layout::NAME_RECORD_FRAME as usize];
    let text = frame + layout::NAME_RECORD_TEXT;
    rec[..8].copy_from_slice(&text.to_le_bytes());
    let cap = layout::NAME_RECORD_CAP as usize;
    rec[cap..cap + 4].copy_from_slice(&(layout::ITEM_CAP as i32).to_le_bytes());
    let t = layout::NAME_RECORD_TEXT as usize;
    rec[t..t + name.len()].copy_from_slice(name.as_bytes());
    if !mem::write_bytes(frame, 0, &rec) {
        return None;
    }
    let r = call::rewards::bottle_content(caller, frame, pouch).ok()?;
    u32::try_from(r).ok()
}

/// The fills from now on (none: the site costs one load) (`game_bottles_set`), each name resolved to its number on
/// the calling guest thread (a later rule for the same content wins; one whose names do not resolve is left out, and
/// said in the log). [`RewardsError::NotNow`] when there is no guest thread or no pouch yet: ask again next frame.
pub fn bottles_set(bottles: &[Bottle]) -> Result<(), RewardsError> {
    let id = table_id("rules.bottles")?;
    if bottles.is_empty() {
        tables::publish::<BottleTable>(id, None);
        return Ok(());
    }
    let mut own = OwnThread;
    if own.stack_pointer().is_none() || mem::read_ptr(Location::items_pouch.addr(), 0).is_none() {
        return Err(RewardsError::NotNow);
    }
    let mut fills = Vec::new();
    for b in bottles.iter().take(layout::BOTTLES_MAX) {
        match (bottle_content(&mut own, b.gives.as_str()), bottle_content(&mut own, b.item.as_str())) {
            (Some(from), Some(to)) => fills.push(Fill { from, to }),
            _ => host_sys::log::info(&format!(
                "rules: a bottle's {} or {} is no content the pouch knows: left out",
                b.gives.as_str(),
                b.item.as_str()
            )),
        }
    }
    tables::publish(id, BottleTable::new(&fills).map(Box::new));
    Ok(())
}

/// (rules.bottle's inline C, while "rules.bottles" is published: `hos_rules_bottle`) The content to fill with: the
/// table's for `content`, else `content`.
#[must_use]
pub fn bottle(table: &BottleTable, content: u32) -> u32 {
    table.fills.iter().find(|f| f.from == content).map_or(content, |f| f.to)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// [`super::text_name`] with no decision kept: the tests change the rules within one fake event.
    fn text_name(table: &GiftTable, slot: u64) {
        DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
        super::text_name(table, slot);
    }
    use host_sys::fake;

    #[test]
    fn a_fixed_name_is_cut_and_ended() {
        let n = FixedName::<4>::new("abcdef");
        assert_eq!(n.bytes(), b"abc");
        assert_eq!(n.as_str(), "abc");
        assert!(FixedName::<4>::new("").is_empty());
        assert_eq!(ItemName::new("Item_Bomb").as_str(), "Item_Bomb");
    }

    #[test]
    fn rewards_are_sorted_by_id_and_the_later_wins() {
        let r = |id, item| Reward { id, item: ItemName::new(item) };
        let t = RewardTable::new(&[r(5, "A"), r(2, "B"), r(5, "C"), r(0, "D")]).expect("two ids");
        let ids: Vec<_> = t.rewards().iter().map(|r| (r.id, r.item.as_str())).collect();
        assert_eq!(ids, [(2, "B"), (5, "C")]);
        assert!(RewardTable::new(&[r(0, "A")]).is_none(), "only id 0: nothing");
    }

    #[test]
    fn a_give_is_gifted_the_item_of_the_best_gift_with_no_giver_on_its_map() {
        let g = |giver, map: &str, item: &str| Gift {
            giver,
            map: MapName::new(map),
            gives: ItemName::new("Item_Bomb"),
            item: ItemName::new(item),
            count: 1,
            text: GIFT_TEXT_ITEM,
        };
        let instead = |gifts: &[Gift], map: &'static str| {
            GiftTable::new(gifts, &[])
                .expect("gifts")
                .instead("Item_Bomb", || map.as_bytes().to_vec())
                .map(|i| i.as_str().to_owned())
        };
        let arrows = Some("Item_Arrow_Normal".to_owned());
        assert_eq!(instead(&[g(0, "", "Item_Arrow_Normal")], "Field"), arrows, "any giver's, any map");
        assert_eq!(instead(&[g(0, "Field", "Item_Arrow_Normal")], "Field"), arrows, "this map's");
        assert_eq!(instead(&[g(0, "Lake", "Item_Arrow_Normal")], "Field"), None, "another map's");
        assert_eq!(instead(&[g(7, "", "Item_Arrow_Normal")], "Field"), None, "an event's giver: never a mod's give");
        assert_eq!(instead(&[g(0, "", "Item_Bomb")], "Field"), None, "the same item: no other item in its place");
        let other = Gift { gives: ItemName::new("Item_DekuNut"), ..g(0, "", "Item_Arrow_Normal") };
        assert_eq!(instead(&[other], "Field"), None, "another item's gift");
        // (BeanBot's F6 on #4072: the map's gift of the item's own wins over another item's for every map, whatever
        // their order, as the gift site picks)
        let mine = [g(0, "Field", "Item_Bomb"), g(0, "", "Item_Arrow_Normal")];
        assert_eq!(instead(&mine, "Field"), None, "the map's own gift picked");
        assert_eq!(instead(&mine, "Lake"), arrows, "elsewhere, the gift for every map");
        assert_eq!(instead(&[g(0, "", "Item_DekuSeed"), g(0, "", "Item_Arrow_Normal")], "Field"), arrows, "the later");
    }

    #[test]
    fn the_best_gift_names_the_giver_then_the_map() {
        let g = |giver, map: &str, item: &str| Gift {
            giver,
            map: MapName::new(map),
            gives: ItemName::new("Item_A"),
            item: ItemName::new(item),
            count: 0,
            text: GIFT_TEXT_ITEM,
        };
        let t = GiftTable::new(&[g(0, "", "any"), g(0, "M", "map"), g(7, "", "giver"), g(0, "", "any2")], &[])
            .expect("gifts");
        let pick = |giver: u64, map: &str| t.best(b"Item_A", || giver, || map.as_bytes().to_vec()).map(|g| g.item);
        assert_eq!(pick(7, "M").map(|i| i.as_str().to_owned()), Some("giver".into()));
        assert_eq!(pick(0, "M").map(|i| i.as_str().to_owned()), Some("map".into()));
        assert_eq!(pick(0, "X").map(|i| i.as_str().to_owned()), Some("any2".into()), "among equals the later");
        assert!(t.best(b"Item_B", || 0, Vec::new).is_none());
    }

    #[test]
    fn a_price_naming_the_giver_wins() {
        let p = |item: &str, map, price, giver| Price { item: ItemName::new(item), map, price, giver };
        let prices = [p("", 0, 1, 0), p("Item_A", 0, 2, 0), p("", 9, 3, 0), p("", 0, 4, 5)];
        assert_eq!(price_of(&prices, b"Item_A", 9, 5), Some(4));
        assert_eq!(price_of(&prices, b"Item_A", 9, 0), Some(2));
        assert_eq!(price_of(&prices, b"Item_B", 9, 0), Some(3));
        assert_eq!(price_of(&prices, b"", 0, 0), Some(1));
        assert_eq!(price_of(&prices[1..2], b"", 0, 0), None, "an item rule with the item unread");
        let t = PriceTable::new(&[p("", 0, 5000, 0)]).expect("a price");
        assert_eq!(t.prices()[0].price, layout::PRICE_MAX);
    }

    #[test]
    fn a_later_fill_of_the_same_content_wins() {
        let t = BottleTable::new(&[Fill { from: 1, to: 2 }, Fill { from: 3, to: 4 }, Fill { from: 1, to: 5 }])
            .expect("fills");
        assert_eq!(bottle(&t, 1), 5);
        assert_eq!(bottle(&t, 3), 4);
        assert_eq!(bottle(&t, 9), 9);
    }

    const BASE: u64 = 0x8900_0000;

    #[test]
    fn a_gift_writes_only_into_the_frames_own_buffer() {
        // (gift clears the process-wide dungeon hold: serialize with the dungeon tests)
        let _one = lock(&ONE_DUNGEON_GAME);
        fake::reset();
        crate::locations::fake::reset();
        fake::map(BASE, 0x1000);
        let frame = BASE + 0x800;
        let text = frame - 0x80;
        fake::write_u64(frame - layout::GIFT_NAME_BELOW, text);
        fake::write_u32(frame - layout::GIFT_CAP_BELOW, 32);
        fake::write(text, b"Item_A\0");
        let t = GiftTable::new(
            &[Gift { gives: ItemName::new("Item_A"), item: ItemName::new("Item_B"), count: 3, ..Gift::default() }],
            &[],
        )
        .expect("a gift");
        gift(&t, frame, 0);
        assert_eq!(fake::read(text, 7), b"Item_B\0");
        assert_eq!(gift_count(frame, 1), 3);
        assert_eq!(gift_count(frame, 1), 1, "read once");
        // (a buffer outside the frame is not written)
        fake::write(text, b"Item_A\0");
        fake::write_u64(frame - layout::GIFT_NAME_BELOW, BASE);
        fake::write(BASE, b"Item_A\0");
        gift(&t, frame, 0);
        assert_eq!(fake::read(BASE, 7), b"Item_A\0");
    }

    /// F3: a give the undo journal makes puts back the item it took, whatever gifts the running mods set: while gifts
    /// are held off, no gift names the action's item, nor gives its count.
    #[test]
    fn no_gift_is_written_while_gifts_are_held_off() {
        // (gift clears the process-wide dungeon hold: serialize with the dungeon tests)
        let _one = lock(&ONE_DUNGEON_GAME);
        fake::reset();
        crate::locations::fake::reset();
        fake::map(BASE, 0x1000);
        let frame = BASE + 0x800;
        let text = frame - 0x80;
        fake::write_u64(frame - layout::GIFT_NAME_BELOW, text);
        fake::write_u32(frame - layout::GIFT_CAP_BELOW, 32);
        fake::write(text, b"Item_A\0");
        let t = GiftTable::new(
            &[Gift { gives: ItemName::new("Item_A"), item: ItemName::new("Item_B"), count: 3, ..Gift::default() }],
            &[],
        )
        .expect("a gift");
        without_gifts(|| gift(&t, frame, 0));
        assert_eq!(fake::read(text, 7), b"Item_A\0");
        assert_eq!(gift_count(frame, 1), 1, "the action's count");
        gift(&t, frame, 0);
        assert_eq!(fake::read(text, 7), b"Item_B\0", "gifts again after");
        // (and after a panic inside)
        fake::write(text, b"Item_A\0");
        let _ = gift_count(frame, 1);
        assert!(std::panic::catch_unwind(|| without_gifts(|| panic!("in the action"))).is_err());
        gift(&t, frame, 0);
        assert_eq!(fake::read(text, 7), b"Item_B\0", "gifts again after a panic");
    }

    #[test]
    fn a_gift_by_giver_reaches_the_chest_that_started_the_event() {
        // (Willow Woods' report, part 2: a game chest gives its item through its item-get event, whose action runs in a
        // system actor's tree, an actor of no place; the chest is the actor that started the event playing, and its
        // placement record has bit 3, the saved-by-id bit, clear. A gift naming the chest as giver is matched.)
        use crate::layout::{actors as la, flags as lf, state as ls};
        // (gift clears the process-wide dungeon hold: serialize with the dungeon tests)
        let _one = lock(&ONE_DUNGEON_GAME);
        fake::reset();
        crate::locations::fake::reset();
        fake::map(BASE, 0x2000);
        let frame = BASE + 0x800;
        let text = frame - 0x80;
        fake::write_u64(frame - layout::GIFT_NAME_BELOW, text);
        fake::write_u32(frame - layout::GIFT_CAP_BELOW, 32);
        fake::write(text, b"Item_A\0");
        // (the node's owner, [[[node + 8] + 8] + 0x1f0]: a system actor, its record's id all ones, bit 3 clear)
        let (node, n1, n2, owner, owner_record) = (BASE, BASE + 0x40, BASE + 0x80, BASE + 0x900, BASE + 0xd00);
        fake::write_u64(node + layout::NODE_LINK.offset(), n1);
        fake::write_u64(n1 + layout::NODE_LINK.offset(), n2);
        fake::write_u64(n2 + layout::NODE_OWNER.offset(), owner);
        fake::write_u64(owner + lf::ACTOR_PLACEMENT.offset(), owner_record);
        fake::write_u32(owner_record + lf::PLACEMENT_FLAGS.offset(), 0x0000_0100);
        fake::write_u64(owner_record + lf::PLACEMENT_ID.offset(), u64::MAX);
        // (the event manager's event playing, its starter link to the chest through the chest's handle)
        let (slot, holder, events, event, handle) =
            (BASE + 0x1000, BASE + 0x1010, BASE + 0x1020, BASE + 0x1100, BASE + 0x1200);
        crate::locations::fake::set(Location::state_eventMgr, slot);
        fake::write_u64(slot, holder);
        fake::write_u64(holder, events);
        fake::write_u64(events + ls::EVENTMGR_EVENT.offset(), event);
        let (chest, chest_record) = (BASE + 0x1400, BASE + 0x1800);
        fake::write_u64(event + layout::EVENT_STARTER + la::LINK_HANDLE.offset(), handle);
        fake::write_u32(event + layout::EVENT_STARTER + la::LINK_ID.offset(), 0x21);
        fake::write_u64(handle + la::HANDLE_ACTOR.offset(), chest);
        fake::write_u32(handle + la::HANDLE_ID.offset(), 0x21);
        fake::write_u32(chest + la::ID.offset(), 0x21);
        fake::write_u32(chest + la::STATE.offset(), 4);
        fake::write_u64(chest + lf::ACTOR_PLACEMENT.offset(), chest_record);
        // (made-up flags with bit 3 clear, and a made-up id)
        fake::write_u32(chest_record + lf::PLACEMENT_FLAGS.offset(), 0x0000_0071);
        fake::write_u64(chest_record + lf::PLACEMENT_ID.offset(), 0x1234_5678_9abc_def0);
        let t = GiftTable::new(
            &[Gift {
                gives: ItemName::new("Item_A"),
                giver: 0x1234_5678_9abc_def0,
                item: ItemName::new("Item_B"),
                ..Gift::default()
            }],
            &[],
        )
        .expect("a gift");
        gift(&t, frame, node);
        assert_eq!(fake::read(text, 7), b"Item_B\0", "the chest's item is the gift's");
        // (another chest's event: not matched)
        fake::write(text, b"Item_A\0");
        fake::write_u64(chest_record + lf::PLACEMENT_ID.offset(), 0x0fed_cba9_8765_4321);
        gift(&t, frame, node);
        assert_eq!(fake::read(text, 7), b"Item_A\0", "another giver's");
        // (no event playing: no giver)
        fake::write_u64(chest_record + lf::PLACEMENT_ID.offset(), 0x1234_5678_9abc_def0);
        fake::write_u64(events + ls::EVENTMGR_EVENT.offset(), 0);
        gift(&t, frame, node);
        assert_eq!(fake::read(text, 7), b"Item_A\0", "no event, no giver");
    }

    /// A fake game with an event playing that the actor `starter` started (its placement id `id`, its actor file's
    /// name `file`), and a label's name slot at `slot` pointing at the text `name`: made-up addresses.
    fn event_with_label(starter_id: u64, file: &[u8], name: &[u8]) -> (u64, u64, u64) {
        use crate::layout::{actors as la, flags as lf, state as ls};
        fake::reset();
        crate::locations::fake::reset();
        fake::map(BASE, 0x2000);
        let (slot, own) = (BASE + 0x100, BASE + 0x140);
        fake::write(own, name);
        fake::write(own + name.len() as u64, b"\0");
        fake::write_u64(slot, own);
        let (mgr, holder, events, event, handle) =
            (BASE + 0x1000, BASE + 0x1010, BASE + 0x1020, BASE + 0x1100, BASE + 0x1200);
        crate::locations::fake::set(Location::state_eventMgr, mgr);
        fake::write_u64(mgr, holder);
        fake::write_u64(holder, events);
        fake::write_u64(events + ls::EVENTMGR_EVENT.offset(), event);
        let (starter, record, file_text) = (BASE + 0x1400, BASE + 0x1800, BASE + 0x1900);
        fake::write_u64(event + layout::EVENT_STARTER + la::LINK_HANDLE.offset(), handle);
        fake::write_u32(event + layout::EVENT_STARTER + la::LINK_ID.offset(), 0x21);
        fake::write_u64(handle + la::HANDLE_ACTOR.offset(), starter);
        fake::write_u32(handle + la::HANDLE_ID.offset(), 0x21);
        fake::write_u32(starter + la::ID.offset(), 0x21);
        fake::write_u32(starter + la::STATE.offset(), 4);
        fake::write_u64(starter + lf::ACTOR_PLACEMENT.offset(), record);
        fake::write_u32(record + lf::PLACEMENT_FLAGS.offset(), 0x0000_0071);
        fake::write_u64(record + lf::PLACEMENT_ID.offset(), starter_id);
        fake::write(file_text, file);
        fake::write(file_text + file.len() as u64, b"\0");
        fake::write_u64(starter + crate::layout::rules::ACTOR_FILE.offset(), file_text);
        (slot, own, events + ls::EVENTMGR_EVENT.offset())
    }

    /// The text pointer at `slot`.
    fn slot_ptr(slot: u64) -> u64 {
        mem::read::<u64>(slot, 0).expect("mapped")
    }

    /// The name an item-get label is made from, as the label's site leaves it.
    fn label_name(slot: u64) -> Vec<u8> {
        guest_text(slot_ptr(slot), layout::ITEM_CAP)
    }

    #[test]
    fn a_gifts_item_names_the_events_get_texts() {
        // (Willow Woods' report, part 9: an NPC's, a shop's or a chest's event read its item-get texts, made from the
        // item it gives, before its action gave the gift's item, so the message named the game's item. The label is
        // made from the gift's item now: the gift's giver is the event's starter, as the give's is.)
        let _one = ONE_DUNGEON_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let (slot, own, playing) = event_with_label(0x1234_5678_9abc_def0, b"Npc_Made_Up", b"Item_A");
        let table = |g: &[Gift]| GiftTable::new(g, &[]).expect("a gift").with_texts();
        let t = table(&[gift_of(0x1234_5678_9abc_def0, "Item_A", "Item_B", 0)]);
        text_name(&t, slot);
        assert_eq!(label_name(slot), b"Item_B", "the gift's item's labels");
        assert_ne!(slot_ptr(slot), own, "the pool's text, the game's own left as it was");
        assert_eq!(guest_text(own, 16), b"Item_A");
        // (another giver's gift, a gift that keeps the game's text, a count of the same item: the game's)
        for (g, why) in [
            (gift_of(0x0fed_cba9_8765_4321, "Item_A", "Item_B", 0), "another giver's"),
            (Gift { text: GIFT_TEXT_KEEP, ..gift_of(0, "Item_A", "Item_B", 0) }, "kept"),
            (gift_of(0, "Item_A", "Item_A", 5), "a count"),
            (gift_of(0, "Item_C", "Item_B", 0), "another item's"),
        ] {
            fake::write_u64(slot, own);
            text_name(&table(&[g]), slot);
            assert_eq!(slot_ptr(slot), own, "{why}: the game's text");
        }
        // (a map's gift and a giver's, both of this map and giver: the giver's wins, as at the give; the map's alone
        // names its own item there, and another map's none)
        let giver = || 0x1234_5678_9abc_def0;
        let here = || b"Map_Made_Up".to_vec();
        let by_map = Gift { map: MapName::new("Map_Made_Up"), ..gift_of(0, "Item_A", "Item_C", 0) };
        let t = table(&[gift_of(0x1234_5678_9abc_def0, "Item_A", "Item_B", 0), by_map]);
        assert_eq!(t.text_of(b"Item_A", giver, || 0, here), Some(t.texts[0]), "the giver's");
        let t = table(&[by_map, gift_of(0x1234_5678_9abc_def0, "Item_A", "Item_B", 0)]);
        assert_eq!(t.text_of(b"Item_A", giver, || 0, here), Some(t.texts[1]), "the giver's, listed after");
        let t = table(&[by_map]);
        assert_eq!(t.text_of(b"Item_A", giver, || 0, here), Some(t.texts[0]), "the map's");
        assert_eq!(t.text_of(b"Item_A", giver, || 0, || b"Map_Other".to_vec()), None, "another map's");
        // (no event playing: a text read outside an event, never a give's)
        fake::write_u64(slot, own);
        fake::write_u64(playing, 0);
        text_name(&table(&[gift_of(0, "Item_A", "Item_B", 0)]), slot);
        assert_eq!(slot_ptr(slot), own, "no event");
    }

    #[test]
    fn an_item_picked_up_keeps_its_own_get_text() {
        // (an item picked up from the ground plays its own get event, which it started and which is named after its
        // actor; no action gives it, so no gift does, and its text stays its own)
        let _one = ONE_DUNGEON_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let (slot, own, _) = event_with_label(0x1234_5678_9abc_def0, b"Item_A", b"Item_A");
        let t = GiftTable::new(&[gift_of(0, "Item_A", "Item_B", 0)], &[]).expect("a gift").with_texts();
        text_name(&t, slot);
        assert_eq!(slot_ptr(slot), own, "the pickup's own");
    }

    #[test]
    fn a_gifts_item_with_no_such_label_gets_the_games_text() {
        // (a given item the item texts have no label of, or no second caption of where the game shows one: the
        // game's own text, never an empty box)
        let _one = ONE_DUNGEON_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let (slot, own, _) = event_with_label(0x1234_5678_9abc_def0, b"Npc_Made_Up", b"Item_A");
        let t = GiftTable::new(&[gift_of(0, "Item_A", "Item_B", 0)], &[]).expect("a gift").with_texts();
        // (found: the gift's item's label, answered as it was, and the game's name back in its slot)
        text_name(&t, slot);
        assert_eq!(label_name(slot), b"Item_B");
        let asked = Cell::new(0);
        assert_eq!(
            found_with(1, slot, 0, true, |_| {
                asked.set(asked.get() + 1);
                Some(0)
            }),
            1
        );
        assert_eq!((asked.get(), slot_ptr(slot)), (0, own));
        // (not found: the game's name back, and the builder asked again, its sites leaving that name alone)
        fake::write_u64(slot, own);
        text_name(&t, slot);
        let again = found_with(0, slot, 0, true, |second| {
            assert_eq!(second, 0);
            assert!(NAMING_AGAIN.get(), "the builder's call again is marked");
            text_name(&t, slot);
            Some(1)
        });
        assert_eq!((again, slot_ptr(slot)), (1, own), "the game's text");
        assert!(!NAMING_AGAIN.get());
        // (the message fell back: a caption made after it in the same event keeps the record of the game's texts, for
        // the give's check)
        text_name(&t, slot);
        let last = LAST_NAMED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).expect("a record");
        assert_eq!((last.name.bytes(), last.shown.bytes()), (&b"Item_A"[..], &b"Item_A"[..]), "still the game's");
        assert_eq!(found_with(1, slot, 0, false, |_| panic!("found")), 1);
        // (a record older than a message and its caption's making: a later label's own)
        if let Some(l) = LAST_NAMED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).as_mut() {
            l.at -= FELL_BACK_KEPT;
        }
        text_name(&t, slot);
        let last = LAST_NAMED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).expect("a record");
        assert_eq!(last.shown.bytes(), b"Item_B", "the next event's");
        assert_eq!(found_with(1, slot, 0, false, |_| panic!("found")), 1);
        // (a give takes the record whatever it gives)
        assert!(last_named_take().is_some() && last_named_take().is_none());
        // (a second caption the gift's item has not: its item-get message, when it has that)
        fake::write_u64(slot, own);
        text_name(&t, slot);
        let seconds = std::cell::RefCell::new(Vec::new());
        let r = found_with(0, slot, 1, false, |second| {
            seconds.borrow_mut().push(second);
            assert_eq!(label_name(slot), b"Item_B", "the gift's item's message");
            Some(1)
        });
        assert_eq!((r, seconds.borrow().as_slice(), slot_ptr(slot)), (1, &[AGAIN_MESSAGE][..], own));
        // (neither: the game's second caption)
        fake::write_u64(slot, own);
        text_name(&t, slot);
        seconds.borrow_mut().clear();
        let r = found_with(0, slot, 1, false, |second| {
            seconds.borrow_mut().push(second);
            Some(u32::from(slot_ptr(slot) == own))
        });
        assert_eq!((r, seconds.borrow().as_slice(), slot_ptr(slot)), (1, &[AGAIN_MESSAGE, 1][..], own));
        // (a builder no name was swapped for, or another builder's slot: as found)
        assert_eq!(found_with(0, slot, 0, true, |_| panic!("not asked")), 0);
        fake::write_u64(slot, own);
        text_name(&t, slot);
        assert_eq!(found_with(0, slot + 8, 0, true, |_| panic!("not asked")), 0);
        // (a name its slot no longer holds: a found site skipped while the gifts were unpublished, and the slot since
        // another call's; that call's text stays, never the old one written back)
        fake::write_u64(slot, own);
        text_name(&t, slot);
        let other = own ^ 0x10;
        fake::write_u64(slot, other);
        assert_eq!(found_with(0, slot, 0, true, |_| panic!("not asked")), 0);
        assert_eq!(slot_ptr(slot), other, "the other call's name kept");
        // (with no guest context to call again in: the game's name back, the answer kept)
        fake::write_u64(slot, own);
        text_name(&t, slot);
        assert_eq!(found_alone(slot, 0, true, 0), 0);
        assert_eq!(slot_ptr(slot), own);
    }

    #[test]
    fn a_chain_of_gifts_names_the_first_gifts_item_in_every_label() {
        // (a randomizer's gifts chain: A gives B, B gives C. The event gives B, and the caller may make its message's
        // and its caption's labels from one slot: each is made from A, so each names B, never C)
        let _one = ONE_DUNGEON_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let (slot, own, _) = event_with_label(0x1234_5678_9abc_def0, b"Npc_Made_Up", b"Item_A");
        let t = GiftTable::new(&[gift_of(0, "Item_A", "Item_B", 0), gift_of(0, "Item_B", "Item_C", 0)], &[])
            .expect("gifts")
            .with_texts();
        for label in ["message", "caption"] {
            text_name(&t, slot);
            assert_eq!(label_name(slot), b"Item_B", "the {label}'s");
            assert_eq!(found_with(1, slot, 0, true, |_| panic!("found")), 1);
            assert_eq!(slot_ptr(slot), own, "the {label}'s slot given back");
        }
    }

    #[test]
    fn a_dungeon_gift_names_the_item_its_event_gives() {
        // (a gift of a dungeon's item by Longshot's name gives the game's item of its kind, so its texts are that
        // item's; the game's own dungeon item a gift of its kind names, or one of a dungeon the game has no flags of,
        // keeps the game's texts, as gift() gives the event's own name then)
        let _game = DungeonGame::new();
        let key = "Item_Dungeon_SmallKey_ForestTemple";
        let text_for = |gives: &str, item: &str| {
            let t = GiftTable::new(&[gift_of(0, gives, item, 0)], &[]).expect("a gift").with_texts();
            t.text_of(gives.as_bytes(), || 0, || 0, Vec::new).map(|t| guest_text(t, layout::ITEM_CAP))
        };
        assert_eq!(text_for("Item_Bomb", key).as_deref(), Some(&b"Item_Dungeon_SmallKey"[..]), "the game's key");
        assert_eq!(text_for("Item_Dungeon_SmallKey", key), None, "the game's key by its own name");
        assert_eq!(text_for("Item_Bomb", "Item_Dungeon_SmallKey_ForestTempl"), None, "no such dungeon");
    }

    #[test]
    fn a_reward_by_place_is_the_item_a_chest_makes() {
        // (Willow Woods' report, part 2: a game chest makes the item it holds from its own AI, an actor holder asked to
        // make an actor by its file name once the map is loaded, not from its drop; its placement record has bit 3,
        // the saved-by-id bit, clear. A reward by the chest's place names the item it makes, so the game shows and
        // gives that item.)
        use crate::layout::flags as lf;
        // (content keeps a chest of the fixture's id, as the dungeon tests do: one at a time)
        let _one = lock(&ONE_DUNGEON_GAME);
        fake::reset();
        crate::locations::fake::reset();
        fake::map(BASE, 0x2000);
        let (node, n1, n2, chest, record) = (BASE, BASE + 0x40, BASE + 0x80, BASE + 0x400, BASE + 0x800);
        let (frame, text, file) = (BASE + 0xc00, BASE + 0xd00, BASE + 0xe00);
        fake::write_u64(node + layout::NODE_LINK.offset(), n1);
        fake::write_u64(n1 + layout::NODE_LINK.offset(), n2);
        fake::write_u64(n2 + layout::NODE_OWNER.offset(), chest);
        fake::write_u64(chest + lf::ACTOR_PLACEMENT.offset(), record);
        fake::write_u64(chest + crate::layout::rules::ACTOR_FILE.offset(), file);
        fake::write(file, b"Obj_TBox_A_01\0");
        // (made-up flags with bit 3 clear, and a made-up id)
        fake::write_u32(record + lf::PLACEMENT_FLAGS.offset(), 0x0000_0071);
        fake::write_u64(record + lf::PLACEMENT_ID.offset(), 0x1234_5678_9abc_def0);
        fake::write(text, b"Item_A\0");
        fake::write_u64(frame + layout::CONTENT_NAME, text);
        let named = || u64::from_le_bytes(fake::read(frame + layout::CONTENT_NAME, 8).try_into().expect("8 bytes"));
        let t = RewardTable::new(&[Reward { id: 0x1234_5678_9abc_def0, item: ItemName::new("Item_B") }])
            .expect("a reward")
            .with_texts();
        content(&t, node, frame);
        assert_eq!(fake::read(named(), 7), b"Item_B\0", "the chest makes the reward's item");
        assert_eq!(fake::read(text, 7), b"Item_A\0", "the game's own text is left as it is");
        // (the same item again: the same text, kept for the run)
        let first = named();
        fake::write_u64(frame + layout::CONTENT_NAME, text);
        content(&t, node, frame);
        assert_eq!(named(), first);
        // (another chest's place: what it makes is its own)
        fake::write_u64(frame + layout::CONTENT_NAME, text);
        fake::write_u64(record + lf::PLACEMENT_ID.offset(), 0x0fed_cba9_8765_4321);
        content(&t, node, frame);
        assert_eq!(named(), text, "another place's");
        // (an owner of no place, its record's id all ones: nothing)
        fake::write_u64(record + lf::PLACEMENT_ID.offset(), u64::MAX);
        content(&t, node, frame);
        assert_eq!(named(), text, "no place");
    }

    /// Review F2 on PR 3645: the holder node is every AI's, so a reward by place changes only a chest's request (an
    /// owner whose actor is a game chest, `Obj_TBox_...`): a pot, an enemy or a chest's pedestal rewarded by the same
    /// place asks for what it always did (their drops are `rewards.drop`'s).
    #[test]
    fn a_reward_by_place_changes_only_a_chests_request() {
        use crate::layout::flags as lf;
        // (content keeps a chest of the fixture's id, as the dungeon tests do: one at a time)
        let _one = lock(&ONE_DUNGEON_GAME);
        fake::reset();
        crate::locations::fake::reset();
        fake::map(BASE, 0x2000);
        let (node, n1, n2, owner, record) = (BASE, BASE + 0x40, BASE + 0x80, BASE + 0x400, BASE + 0x800);
        let (frame, text, file) = (BASE + 0xc00, BASE + 0xd00, BASE + 0xe00);
        fake::write_u64(node + layout::NODE_LINK.offset(), n1);
        fake::write_u64(n1 + layout::NODE_LINK.offset(), n2);
        fake::write_u64(n2 + layout::NODE_OWNER.offset(), owner);
        fake::write_u64(owner + lf::ACTOR_PLACEMENT.offset(), record);
        fake::write_u64(owner + crate::layout::rules::ACTOR_FILE.offset(), file);
        fake::write_u32(record + lf::PLACEMENT_FLAGS.offset(), 0x0000_0071);
        fake::write_u64(record + lf::PLACEMENT_ID.offset(), 0x1234_5678_9abc_def0);
        fake::write(text, b"Obj_Fairy\0");
        let t = RewardTable::new(&[Reward { id: 0x1234_5678_9abc_def0, item: ItemName::new("Item_B") }])
            .expect("a reward")
            .with_texts();
        let named = || u64::from_le_bytes(fake::read(frame + layout::CONTENT_NAME, 8).try_into().expect("8 bytes"));
        for (actor, chest) in [
            (&b"Obj_Pot_A_01\0"[..], false),
            (b"Obj_TBoxPedestal_A_01\0", false),
            (b"Enemy_Madeup\0", false),
            (b"Obj_TBox_A_01_NoBake\0", true),
            (b"Obj_TBox_GlassTruth_A_01\0", true),
        ] {
            fake::write(file, &[0u8; 32]);
            fake::write(file, actor);
            fake::write_u64(frame + layout::CONTENT_NAME, text);
            content(&t, node, frame);
            let what = String::from_utf8_lossy(actor);
            if chest {
                assert_eq!(fake::read(named(), 7), b"Item_B\0", "{what}: a chest makes the reward");
            } else {
                assert_eq!(named(), text, "{what}: not a chest, its own request");
            }
        }
        // (an owner whose actor file cannot be read: its own request)
        fake::write_u64(owner + crate::layout::rules::ACTOR_FILE.offset(), 0);
        fake::write_u64(frame + layout::CONTENT_NAME, text);
        content(&t, node, frame);
        assert_eq!(named(), text, "no actor file");
    }

    /// A chest rewarded by place (`ID`, its record's saved-by-id bit clear) whose item-get event is playing (the
    /// action in a system actor of no place, the event started by the chest), and the game's flags: the Forest
    /// Temple's small keys held and ever got (Ints) and its map (a Bool), and the game's Int adder, which records
    /// each add and makes it. Made-up ids, addresses and flags.
    struct DungeonGame {
        chest: u64,
        gnode: u64,
        gframe: u64,
        gtext: u64,
        held: u32,
        total: u32,
        adds: std::rc::Rc<std::cell::RefCell<Vec<(u32, i32)>>>,
        // (the hold and the chests content keeps are the process's: one such test at a time)
        _one: std::sync::MutexGuard<'static, ()>,
    }

    static ONE_DUNGEON_GAME: std::sync::Mutex<()> = std::sync::Mutex::new(());

    const ID: u64 = 0x1234_5678_9abc_def0;

    impl DungeonGame {
        fn new() -> Self {
            use crate::layout::{actors as la, flags as lf, state as ls};
            let one = lock(&ONE_DUNGEON_GAME);
            fake::reset();
            crate::locations::fake::reset();
            dungeon_hold_set(None);
            fake::map(BASE, 0x4000);
            let (chest, chest_record) = (BASE + 0x400, BASE + 0x800);
            fake::write_u32(chest_record + lf::PLACEMENT_FLAGS.offset(), 0x0000_0071);
            fake::write_u64(chest_record + lf::PLACEMENT_ID.offset(), ID);
            fake::write_u64(chest + lf::ACTOR_PLACEMENT.offset(), chest_record);
            // (a game chest: its actor's file)
            fake::write(BASE + 0x900, b"Obj_TBox_A_01\0");
            fake::write_u64(chest + crate::layout::rules::ACTOR_FILE.offset(), BASE + 0x900);
            let (gnode, gn1, gn2, system, system_record) =
                (BASE + 0xa00, BASE + 0xa40, BASE + 0xa80, BASE + 0xb00, BASE + 0xc00);
            fake::write_u64(gnode + layout::NODE_LINK.offset(), gn1);
            fake::write_u64(gn1 + layout::NODE_LINK.offset(), gn2);
            fake::write_u64(gn2 + layout::NODE_OWNER.offset(), system);
            fake::write_u64(system + lf::ACTOR_PLACEMENT.offset(), system_record);
            fake::write_u32(system_record + lf::PLACEMENT_FLAGS.offset(), 0x0000_0100);
            fake::write_u64(system_record + lf::PLACEMENT_ID.offset(), u64::MAX);
            let (slot, holder, events, event, handle) =
                (BASE + 0x2000, BASE + 0x2010, BASE + 0x2020, BASE + 0x2100, BASE + 0x2200);
            crate::locations::fake::set(Location::state_eventMgr, slot);
            fake::write_u64(slot, holder);
            fake::write_u64(holder, events);
            fake::write_u64(events + ls::EVENTMGR_EVENT.offset(), event);
            fake::write_u64(event + layout::EVENT_STARTER + la::LINK_HANDLE.offset(), handle);
            fake::write_u32(event + layout::EVENT_STARTER + la::LINK_ID.offset(), 0x21);
            fake::write_u64(handle + la::HANDLE_ACTOR.offset(), chest);
            fake::write_u32(handle + la::HANDLE_ID.offset(), 0x21);
            fake::write_u32(chest + la::ID.offset(), 0x21);
            fake::write_u32(chest + la::STATE.offset(), 4);
            let (gframe, gtext) = (BASE + 0x1800, BASE + 0x1800 - 0x80);
            fake::write_u64(gframe - layout::GIFT_NAME_BELOW, gtext);
            fake::write_u32(gframe - layout::GIFT_CAP_BELOW, 32);

            let (fslot, fholder, mgr, ints, int_entries, bools, bool_entries, adder) = (
                BASE + 0x3000,
                BASE + 0x3010,
                0x8a00_0000_u64,
                0x8a01_0000_u64,
                0x8a02_0000_u64,
                0x8a03_0000_u64,
                0x8a04_0000_u64,
                0x8a05_0000_u64,
            );
            for at in [mgr, ints, int_entries, bools, bool_entries] {
                fake::map(at, 0x1000);
            }
            crate::locations::fake::set(Location::flags_manager, fslot);
            fake::write_u64(fslot, fholder);
            fake::write_u64(fholder, mgr);
            let held = flags::hash(b"DungeonInfo.ForestTemple.SmallKeyNum");
            let total = flags::hash(b"DungeonInfo.ForestTemple.SmallKeyTotalNum");
            let map = flags::hash(b"DungeonInfo.ForestTemple.IsGetMap");
            let size = 16u32;
            let container = |kind: crate::flags::FlagKind, table: u64, entries: u64, hashes: &[u32]| {
                let c = kind.container();
                fake::write_u32(mgr + c.at + 8, hashes.len() as u32);
                fake::write_u64(mgr + c.at + 16, entries);
                fake::write_u64(mgr + c.at + 24, table);
                fake::write_u32(mgr + c.at + 36, size);
                for (i, h) in hashes.iter().enumerate() {
                    let mut s = h % size;
                    while fake::read(table + u64::from(s) * 8, 4) != [0; 4] {
                        s = (s + 1) % size;
                    }
                    fake::write_u32(table + u64::from(s) * 8, *h);
                    fake::write_u32(table + u64::from(s) * 8 + 4, i as u32);
                }
            };
            container(crate::flags::FlagKind::Int, ints, int_entries, &[held, total]);
            container(crate::flags::FlagKind::Bool, bools, bool_entries, &[map]);
            let adds = std::rc::Rc::new(std::cell::RefCell::new(Vec::new()));
            let seen = std::rc::Rc::clone(&adds);
            let c = crate::flags::FlagKind::Int.container();
            fake::add_function(adder, move |a| {
                if a[0] == mgr {
                    let (hash, delta) = (a[2] as u32, a[1] as u32 as i32);
                    seen.borrow_mut().push((hash, delta));
                    let i = if hash == held { 0 } else { 1 };
                    let at = int_entries + i * c.stride + c.value;
                    let now = i32::from_le_bytes(fake::read(at, 4).try_into().expect("4 bytes"));
                    fake::write_u32(at, (now + delta) as u32);
                }
                host_sys::call::CallResult::default()
            });
            crate::locations::fake::set(Location::flags_addInt, adder);
            *lock(&LOADED) = ([(0, FixedName([0; layout::ITEM_CAP])); LOADED_MAX], 0);
            DungeonGame { chest, gnode, gframe, gtext, held, total, adds, _one: one }
        }

        /// The chest made (`rewards.content`) with these rewards by place (none: an empty table's).
        fn load(&self, rewards: &[Reward]) {
            let (cnode, cn1, cn2, cframe, ctext) = (BASE, BASE + 0x40, BASE + 0x80, BASE + 0x100, BASE + 0x180);
            fake::write_u64(cnode + layout::NODE_LINK.offset(), cn1);
            fake::write_u64(cn1 + layout::NODE_LINK.offset(), cn2);
            fake::write_u64(cn2 + layout::NODE_OWNER.offset(), self.chest);
            fake::write(ctext, b"TBox_Rupee_Blue\0");
            fake::write_u64(cframe + layout::CONTENT_NAME, ctext);
            let t = RewardTable::new(rewards).unwrap_or_else(RewardTable::empty).with_texts();
            content(&t, cnode, cframe);
        }

        /// The chest made with these rewards by place (none: as it was), then its action's give of `name`, with these
        /// gifts.
        fn give(&self, name: &str, gifts: &[Gift], places: &[Reward]) {
            if !places.is_empty() {
                self.load(places);
            }
            self.act(name, gifts, places, 1);
        }

        /// The action of `name` with `count` (below 1 a remove): its gift's site, then its count's.
        fn act(&self, name: &str, gifts: &[Gift], places: &[Reward], count: i32) -> u32 {
            fake::write(self.gtext, format!("{name}\0").as_bytes());
            self.node_count(Some(count));
            let t = GiftTable::new(gifts, places).unwrap_or_else(GiftTable::empty);
            let mut raw = guest::Ctx::zeroed();
            raw.x[31] = 0x8400_8000;
            let mut caller = guest::GuestCtx::new(&mut raw);
            gift(&t, self.gframe, self.gnode);
            gift_count_with(&mut caller, self.gframe, count as u32)
        }

        /// The action's count as its node keeps it, where the count's site loads it from: the parameter [x19 + 0x30],
        /// its low bits a tag (`and x9, x9, #~3`), then its first word. `None`: no parameter there.
        fn node_count(&self, count: Option<i32>) {
            let param = BASE + 0x3800;
            fake::write_u32(param, count.unwrap_or(0) as u32);
            fake::write_u64(self.gnode + 0x30, count.map_or(0, |_| param | 1));
        }

        fn given(&self) -> Vec<(u32, i32)> {
            std::mem::take(&mut *self.adds.borrow_mut())
        }
    }

    fn place(id: u64, item: &str) -> Reward {
        Reward { id, item: ItemName::new(item) }
    }

    fn gift_of(giver: u64, gives: &str, item: &str, count: i32) -> Gift {
        Gift { giver, gives: ItemName::new(gives), item: ItemName::new(item), count, ..Gift::default() }
    }

    #[test]
    fn a_dungeon_item_by_place_counts_for_the_dungeon_it_names() {
        // (a randomizer's Forest Temple small key in a chest anywhere, by Longshot's name of it. No chest can make that
        // name: the chest makes the game's own small key, which names no dungeon, and its item-get event's give of the
        // game's key, from that chest, counts for the dungeon the reward names. In the player's game a chest gives a
        // dungeon item through the event's pouch add, and outside a dungeon that add counts it for none.)
        let g = DungeonGame::new();
        let (cnode, cn1, cn2, cframe, ctext) = (BASE, BASE + 0x40, BASE + 0x80, BASE + 0x100, BASE + 0x180);
        fake::write_u64(cnode + layout::NODE_LINK.offset(), cn1);
        fake::write_u64(cn1 + layout::NODE_LINK.offset(), cn2);
        fake::write_u64(cn2 + layout::NODE_OWNER.offset(), g.chest);
        fake::write(ctext, b"TBox_Rupee_Blue\0");
        fake::write_u64(cframe + layout::CONTENT_NAME, ctext);
        let rewards = [place(ID, "Item_Dungeon_SmallKey_ForestTemple")];
        let t = RewardTable::new(&rewards).expect("a reward").with_texts();
        content(&t, cnode, cframe);
        let named = u64::from_le_bytes(fake::read(cframe + layout::CONTENT_NAME, 8).try_into().expect("8 bytes"));
        assert_eq!(fake::read(named, 22), b"Item_Dungeon_SmallKey\0", "the chest makes the game's own small key");

        g.give("Item_Dungeon_SmallKey", &[], &dungeon_places(&rewards));
        assert_eq!(fake::read(g.gtext, 22), b"Item_Dungeon_SmallKey\0", "the action gives the game's own key");
        assert_eq!(
            g.given(),
            [(g.held, 1), (g.total, 1)],
            "the Forest Temple's small keys held and ever got, through the game's Int adder (the save keeps them)"
        );
        assert_eq!(crate::items::held("Item_Dungeon_SmallKey_ForestTemple"), Some(1));
        // (inside another dungeon the game's own add of the key, after this give, is held: that one alone)
        assert!(!dungeon_hold_take(DungeonKind::Map, || ID), "another kind's add");
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID + 1), "another event's");
        assert!(dungeon_hold_take(DungeonKind::SmallKey, || ID));
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID), "the next add of the kind is the game's");
    }

    #[test]
    fn the_games_dungeon_add_is_held_after_a_give_to_another_dungeon_alone() {
        let g = DungeonGame::new();
        let key = "Item_Dungeon_SmallKey";
        // (a gift of the game's key for a bomb, beside one of the game's key for a Forest Temple key: the bomb's give
        // becomes the game's key, which no give for the Forest Temple came before, so its add is the game's)
        let gifts = [gift_of(ID, "Item_Bomb", key, 0), gift_of(0, key, "Item_Dungeon_SmallKey_ForestTemple", 0)];
        g.give("Item_Bomb", &gifts, &[]);
        assert_eq!(fake::read(g.gtext, 22), b"Item_Dungeon_SmallKey\0");
        assert_eq!(g.given(), []);
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID), "nothing given for another dungeon: not held");
        // (the game's key itself, given: the gift's, for the Forest Temple, and the add after it held)
        g.give(key, &gifts, &[]);
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)]);
        assert!(dungeon_hold_take(DungeonKind::SmallKey, || ID));
        // (a dungeon the game has no flags of: nothing given, and the game's own add not held)
        g.give(key, &[], &[place(ID, "Item_Dungeon_SmallKey_ForestTempl")]);
        assert_eq!(g.given(), []);
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID), "no give for another dungeon: the game's add");
        // (a give that sets a flag already set: the event's give was still for that dungeon, so the add is held)
        fake::write_u32(0x8a04_0000 + crate::flags::FlagKind::Bool.container().value, 1);
        let map = "Item_Dungeon_Map";
        g.give(map, &[], &[place(ID, "Item_Dungeon_Map_ForestTemple")]);
        assert!(dungeon_hold_take(DungeonKind::Map, || ID));
    }

    #[test]
    fn a_chests_dungeon_item_by_place_wins_over_gifts_however_many() {
        let g = DungeonGame::new();
        let key = "Item_Dungeon_SmallKey";
        // (the gifts' bound filled, and a gift naming the same chest for another dungeon: the place's reward wins)
        let mut gifts = vec![gift_of(0, "Item_Rupee", "Item_Bomb", 0); layout::GIFTS_MAX];
        gifts.push(gift_of(ID, key, "Item_Dungeon_SmallKey_WaterTemple", 0));
        let places = dungeon_places(&[place(ID, "Item_Dungeon_SmallKey_ForestTemple")]);
        g.give(key, &gifts, &places);
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)], "the Forest Temple's keys");
        let gifts = [gift_of(ID, key, "Item_Dungeon_SmallKey_WaterTemple", 0)];
        g.give(key, &gifts, &places);
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)], "a giver's gift for another dungeon: the place's still");
    }

    #[test]
    fn a_gift_of_a_dungeons_small_keys_gives_its_count() {
        let g = DungeonGame::new();
        let key = "Item_Dungeon_SmallKey";
        let three = [gift_of(0, key, "Item_Dungeon_SmallKey_ForestTemple", 3)];
        assert_eq!(g.act(key, &three, &[], 1), 1, "the action still gives the game's one key");
        assert_eq!(g.given(), [(g.held, 3), (g.total, 3)]);
        assert_eq!(crate::items::held("Item_Dungeon_SmallKey_ForestTemple"), Some(3));
        // (a gift with no count: the action's)
        let any = [gift_of(0, key, "Item_Dungeon_SmallKey_ForestTemple", 0)];
        assert_eq!(g.act(key, &any, &[], 2), 2);
        assert_eq!(g.given(), [(g.held, 2), (g.total, 2)]);
        // (an action that takes the game's key: the game's, nothing given, and its add not held)
        assert_eq!(g.act(key, &three, &[], -1), (-1i32) as u32);
        assert_eq!(g.act(key, &three, &[], 0), 0);
        assert_eq!(g.given(), [], "a remove gives nothing");
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID), "nor holds the game's add");
        // (a reward by place gives one, whatever the action's count)
        let places = dungeon_places(&[place(ID, "Item_Dungeon_SmallKey_ForestTemple")]);
        g.load(&places);
        assert_eq!(g.act(key, &[], &places, 2), 2);
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)]);
    }

    #[test]
    fn a_gift_of_a_dungeons_item_in_place_of_any_item_gives_the_games_item_of_its_kind() {
        // (#3924: a randomizer's Forest Temple small key as an NPC's prize, by Longshot's name in place of any item the
        // event gives. No action knows that name: the event gives the game's own item of its kind, and the named
        // dungeon's flags are given, the gift's count of small keys or one: never the action's, as ten bombs are not
        // ten keys)
        let g = DungeonGame::new();
        let bomb = "Item_Bomb";
        let any = [gift_of(0, bomb, "Item_Dungeon_SmallKey_ForestTemple", 0)];
        assert_eq!(g.act(bomb, &any, &[], 10), 1, "the action gives the game's one key, not ten");
        assert_eq!(fake::read(g.gtext, 22), b"Item_Dungeon_SmallKey\0", "the game's own key, a name the action knows");
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)], "one of the Forest Temple's keys, through the game's adder");
        assert_eq!(crate::items::held("Item_Dungeon_SmallKey_ForestTemple"), Some(1));
        // (inside another dungeon the game's own add of the key, after this give, is held: that one alone)
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID + 1), "another event's");
        assert!(dungeon_hold_take(DungeonKind::SmallKey, || ID));
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID), "the next add of the kind is the game's");
        // (the gift's count of small keys)
        let three = [gift_of(0, bomb, "Item_Dungeon_SmallKey_ForestTemple", 3)];
        assert_eq!(g.act(bomb, &three, &[], 1), 1);
        assert_eq!(g.given(), [(g.held, 3), (g.total, 3)]);
        assert!(dungeon_hold_take(DungeonKind::SmallKey, || ID));
        // (an event that takes the item: the event's own taken, nothing given, the game's add not held)
        assert_eq!(g.act(bomb, &three, &[], -1), (-1i32) as u32);
        assert_eq!(fake::read(g.gtext, 10), b"Item_Bomb\0", "the event's own item put back for its take");
        assert_eq!(g.act(bomb, &three, &[], 0), 0);
        assert_eq!(fake::read(g.gtext, 10), b"Item_Bomb\0");
        assert_eq!(g.given(), [], "a remove gives nothing");
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID), "nor holds the game's add");
        // (a buffer too small for the game's item: the event's own, and nothing given)
        fake::write_u32(g.gframe - layout::GIFT_CAP_BELOW, 21);
        assert_eq!(g.act(bomb, &any, &[], 1), 1);
        assert_eq!(fake::read(g.gtext, 10), b"Item_Bomb\0");
        assert_eq!(g.given(), []);
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID));
        // (an event's name longer than the read, which could not be put back whole: the event's own, nothing given)
        fake::write_u32(g.gframe - layout::GIFT_CAP_BELOW, 0x7f);
        let long = format!("Item_{}", "A".repeat(70));
        let cut = [gift_of(0, &long, "Item_Dungeon_SmallKey_ForestTemple", 0)];
        assert_eq!(g.act(&long, &cut, &[], 1), 1);
        assert_eq!(fake::read(g.gtext, long.len() + 1), format!("{long}\0").as_bytes());
        assert_eq!(g.given(), []);
        fake::write_u32(g.gframe - layout::GIFT_CAP_BELOW, 32);
        // (no context to give from: the event's own put back, nothing given)
        let t = GiftTable::new(&any, &[]).expect("a gift");
        fake::write(g.gtext, b"Item_Bomb\0");
        gift(&t, g.gframe, g.gnode);
        assert_eq!(fake::read(g.gtext, 22), b"Item_Dungeon_SmallKey\0");
        assert_eq!(gift_count(g.gframe, 1), 1);
        assert_eq!(fake::read(g.gtext, 10), b"Item_Bomb\0");
        assert_eq!(g.given(), []);
        // (a buffer rewritten between the two sites: not this give, left as it is and nothing given)
        gift(&t, g.gframe, g.gnode);
        fake::write(g.gtext, b"Item_Arrow\0");
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = 0x8400_8000;
        let mut caller = guest::GuestCtx::new(&mut raw);
        assert_eq!(gift_count_with(&mut caller, g.gframe, 4), 4);
        assert_eq!(fake::read(g.gtext, 11), b"Item_Arrow\0");
        assert_eq!(g.given(), []);
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID));
        // (a map, in place of the game's own small key: the game's map, and the Forest Temple's map's flag set)
        let set = std::rc::Rc::new(std::cell::RefCell::new(Vec::new()));
        let seen = std::rc::Rc::clone(&set);
        let setter = 0x8a06_0000_u64;
        fake::add_function(setter, move |a| {
            seen.borrow_mut().push((a[2] as u32, a[1]));
            host_sys::call::CallResult::default()
        });
        crate::locations::fake::set(Location::flags_setBool, setter);
        let map = [gift_of(0, "Item_Dungeon_SmallKey", "Item_Dungeon_Map_ForestTemple", 0)];
        assert_eq!(g.act("Item_Dungeon_SmallKey", &map, &[], 1), 1);
        assert_eq!(fake::read(g.gtext, 17), b"Item_Dungeon_Map\0");
        assert_eq!(
            *set.borrow(),
            [(flags::hash(b"DungeonInfo.ForestTemple.IsGetMap"), 1)],
            "through the game's setter"
        );
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID), "the game's add of a key was not given");
        assert!(dungeon_hold_take(DungeonKind::Map, || ID));
        // (a dungeon the game has no flags of: nothing given, and the event gives its own item, not a stray key)
        let typo = [gift_of(0, bomb, "Item_Dungeon_SmallKey_ForestTempl", 0)];
        assert_eq!(g.act(bomb, &typo, &[], 1), 1);
        assert_eq!(fake::read(g.gtext, 10), b"Item_Bomb\0");
        assert_eq!(g.given(), []);
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID));
    }

    #[test]
    fn a_dungeon_gift_in_place_of_another_item_is_decided_before_the_name_is_written() {
        // (#3924's review: the action reads its name between the two sites, so the game's item is written only for a
        // give that gives: not for an event that takes the item, whose count its node already holds, nor for a dungeon
        // the game has no flags of. An unreadable initial count leaves the original name alone.)
        let g = DungeonGame::new();
        let bomb = "Item_Bomb";
        let key = [gift_of(0, bomb, "Item_Dungeon_SmallKey_ForestTemple", 0)];
        let t = GiftTable::new(&key, &[]).expect("a gift");
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = 0x8400_8000;
        let mut caller = guest::GuestCtx::new(&mut raw);
        for take in [-1, 0] {
            fake::write(g.gtext, b"Item_Bomb\0");
            g.node_count(Some(take));
            gift(&t, g.gframe, g.gnode);
            assert_eq!(fake::read(g.gtext, 10), b"Item_Bomb\0", "a take ({take}) reads its own item throughout");
            assert_eq!(gift_count_with(&mut caller, g.gframe, take as u32), take as u32);
            assert_eq!(fake::read(g.gtext, 10), b"Item_Bomb\0");
        }
        // (a dungeon the game has no flags of: never written)
        let typo = GiftTable::new(&[gift_of(0, bomb, "Item_Dungeon_SmallKey_ForestTempl", 0)], &[]).expect("a gift");
        g.node_count(Some(1));
        gift(&typo, g.gframe, g.gnode);
        assert_eq!(fake::read(g.gtext, 10), b"Item_Bomb\0", "an unknown dungeon's gift writes nothing");
        assert_eq!(gift_count_with(&mut caller, g.gframe, 1), 1);
        assert_eq!(g.given(), []);
        // (a give: written, and given)
        gift(&t, g.gframe, g.gnode);
        assert_eq!(fake::read(g.gtext, 22), b"Item_Dungeon_SmallKey\0");
        assert_eq!(gift_count_with(&mut caller, g.gframe, 1), 1);
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)]);
        assert!(dungeon_hold_take(DungeonKind::SmallKey, || ID));
        // (a count the node does not show: not written, the event's own item throughout (#3964's review, F3))
        fake::write(g.gtext, b"Item_Bomb\0");
        g.node_count(None);
        gift(&t, g.gframe, g.gnode);
        assert_eq!(fake::read(g.gtext, 10), b"Item_Bomb\0", "an unreadable count writes nothing");
        assert_eq!(gift_count_with(&mut caller, g.gframe, 1), 1);
        assert_eq!(g.given(), []);
        // (one the count's site disagrees with: written, then put back for a take)
        fake::write(g.gtext, b"Item_Bomb\0");
        g.node_count(Some(1));
        gift(&t, g.gframe, g.gnode);
        assert_eq!(fake::read(g.gtext, 22), b"Item_Dungeon_SmallKey\0");
        assert_eq!(gift_count_with(&mut caller, g.gframe, (-1i32) as u32), (-1i32) as u32);
        assert_eq!(fake::read(g.gtext, 10), b"Item_Bomb\0", "put back");
        assert_eq!(g.given(), []);
        assert!(!dungeon_hold_take(DungeonKind::SmallKey, || ID));
    }

    #[test]
    fn a_grant_a_dungeon_gift_replaced_is_the_named_items_give() {
        // (#3964's review, F2: items.grant of an item a gift replaces with a dungeon's item by Longshot's name. The
        // grant's add is the game's own key, which counts for no dungeon outside one: the grant is the named dungeon's
        // key, at what it moved and what the game showed before, so the undo journal takes that back when the mod stops)
        let g = DungeonGame::new();
        let t = std::rc::Rc::new(
            GiftTable::new(&[gift_of(0, "Item_Shield_Deku", "Item_Dungeon_SmallKey_ForestTemple", 0)], &[])
                .expect("a gift"),
        );
        let (gframe, gnode, gtext) = (g.gframe, g.gnode, g.gtext);
        crate::items::tests::fake_pouch_here(
            |_| 0,
            move |_| {
                // (the action: the gift's site, the count's site, then the game's add of what its buffer names)
                fake::write(gtext, b"Item_Shield_Deku\0");
                fake::write_u32(BASE + 0x3800, 1);
                fake::write_u64(gnode + 0x30, (BASE + 0x3800) | 1);
                gift(&t, gframe, gnode);
                let mut raw = guest::Ctx::zeroed();
                raw.x[31] = 0x8400_8000;
                let mut caller = guest::GuestCtx::new(&mut raw);
                let n = gift_count_with(&mut caller, gframe, 1);
                let name = guest_text(gtext, layout::ITEM_CAP - 1);
                crate::items::tests::game_add(&String::from_utf8_lossy(&name), n, true);
            },
        );
        let named = crate::items::Moved { item: "Item_Dungeon_SmallKey_ForestTemple".into(), count: 1, shown: Some(0) };
        assert_eq!(crate::items::tests::give_watched("Item_Shield_Deku", 1, 7), Ok(crate::items::Given::Taken(named)));
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)], "given once");
        fake::reset();
        crate::locations::fake::reset();
    }

    #[test]
    fn removing_the_last_rule_between_gift_and_count_finishes_the_named_give() {
        let g = DungeonGame::new();
        let ever = core::sync::atomic::AtomicBool::new(false);
        // (the texts' latch kept clear: the dungeon's alone keeps the table up here)
        let texts = core::sync::atomic::AtomicBool::new(false);
        let key = "Item_Dungeon_SmallKey_ForestTemple";
        let rule = Gift { text: GIFT_TEXT_KEEP, ..gift_of(0, "Item_Bomb", key, 3) };
        fake::write(g.gtext, b"Item_Bomb\0");
        g.node_count(Some(10));
        {
            let live = gift_table(&[rule], &[], &ever, &texts).expect("the only gift");
            gift(&live, g.gframe, g.gnode);
        }
        assert_eq!(fake::read(g.gtext, 22), b"Item_Dungeon_SmallKey\0");
        assert!(g.given().is_empty());

        // No chest rewards. Removing the last gift must leave the count site enabled
        // for the action that already read the replacement name (#3964 F1).
        let live = gift_table(&[], &[], &ever, &texts).expect("giftCount must still run");
        assert!(live.gifts().is_empty() && live.places.is_empty());
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = 0x8400_8000;
        let mut caller = guest::GuestCtx::new(&mut raw);
        assert_eq!(gift_count_with(&mut caller, g.gframe, 10), 1);
        assert_eq!(g.given(), [(g.held, 3), (g.total, 3)]);
        assert_eq!(crate::items::held(key), Some(3));
        assert!(dungeon_add(&mut caller, Some(&live), DungeonKind::SmallKey, 1), "hold the current dungeon's add");
        assert!(!dungeon_add(&mut caller, Some(&live), DungeonKind::SmallKey, 1), "only once");
        assert!(g.given().is_empty());
        assert_eq!(g.act("Item_Bomb", &[], &[], 10), 10);
        assert_eq!(fake::read(g.gtext, 10), b"Item_Bomb\0");
        assert!(g.given().is_empty());
    }

    #[test]
    fn the_gifts_table_stays_up_once_a_dungeons_item_was_a_gift() {
        // (#3964's review, F1: rewards.giftCount is up while the gifts' table is published. A give rewards.gift wrote
        // for a dungeon's item must reach it even when the last rule went between the two sites, on another thread)
        use core::sync::atomic::AtomicBool;
        let (ever, texts) = (AtomicBool::new(false), AtomicBool::new(false));
        let kept = Gift { text: GIFT_TEXT_KEEP, ..gift_of(0, "Item_Bomb", "Item_Arrow", 0) };
        assert!(gift_table(&[kept], &[], &ever, &texts).is_some());
        assert!(gift_table(&[], &[], &ever, &texts).is_none(), "an ordinary gift's table may go");
        let key = [Gift { text: GIFT_TEXT_KEEP, ..gift_of(0, "Item_Bomb", "Item_Dungeon_SmallKey_ForestTemple", 0) }];
        assert!(gift_table(&key, &[], &ever, &texts).is_some());
        let up =
            gift_table(&[], &[], &ever, &texts).expect("the gifts' table, empty, once a dungeon's item was a gift");
        assert!(up.gifts().is_empty() && up.places.is_empty());
    }

    #[test]
    fn the_gifts_table_stays_up_once_a_gift_named_the_texts() {
        // (#4131's review, F1: a label's name a gift's rule pointed at the gift's item must reach its found site,
        // which runs while the gifts' table is published, even when the rule went between the two sites)
        use core::sync::atomic::AtomicBool;
        let (ever, texts) = (AtomicBool::new(false), AtomicBool::new(false));
        let kept = Gift { text: GIFT_TEXT_KEEP, ..gift_of(0, "Item_Bomb", "Item_Arrow", 0) };
        assert!(gift_table(&[kept], &[], &ever, &texts).is_some());
        assert!(gift_table(&[], &[], &ever, &texts).is_none(), "a gift that keeps the texts: its table may go");
        assert!(gift_table(&[gift_of(0, "Item_Bomb", "Item_Arrow", 0)], &[], &ever, &texts).is_some());
        let up = gift_table(&[], &[], &ever, &texts).expect("the gifts' table, empty, once a gift named the texts");
        assert!(up.gifts().is_empty() && up.places.is_empty());
        assert!(!ever.load(Ordering::SeqCst), "the dungeons' latch untouched");
        // (the empty table up: the caption made after the rule went names what the message did)
        let _one = ONE_DUNGEON_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
        let (slot, own, _) = event_with_label(0x1234_5678_9abc_def0, b"Npc_Made_Up", b"Item_A");
        super::text_name(
            &GiftTable::new(&[gift_of(0, "Item_A", "Item_B", 0)], &[]).expect("a gift").with_texts(),
            slot,
        );
        assert_eq!(label_name(slot), b"Item_B", "the message's");
        assert_eq!(found_with(1, slot, 0, true, |_| panic!("found")), 1);
        super::text_name(&up, slot);
        assert_eq!(label_name(slot), b"Item_B", "the caption's, the rule gone");
        assert_eq!(found_with(1, slot, 0, false, |_| panic!("found")), 1);
        assert_eq!(slot_ptr(slot), own);
        // (and no decision for its name: the empty table's labels are the game's, and decide nothing)
        DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
        let other = decide(0x1234, b"Item_Other", Some(0x5678));
        LAST_NAMED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
        super::text_name(&up, slot);
        assert_eq!(slot_ptr(slot), own, "the game's");
        let kept = DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).expect("the other decision");
        assert_eq!((kept.event, kept.name.bytes(), kept.to), (0x1234, &b"Item_Other"[..], other));
        assert!(LAST_NAMED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).is_none(), "no record");
        DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
    }

    #[test]
    fn the_gifts_texts_take_no_room_from_the_rewards_by_place() {
        // (#4131's review, F2: the rewards by place and the gifts each have their own pool of names)
        let _one = ONE_DUNGEON_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let rewards = || POOL.lock().unwrap_or_else(std::sync::PoisonError::into_inner).names.len();
        let before = rewards();
        let t = GiftTable::new(&[gift_of(0, "Item_A", "Item_Pool_Made_Up", 0)], &[]).expect("a gift").with_texts();
        assert_ne!(t.texts[0], 0, "the gift's text");
        assert_eq!(rewards(), before, "no reward's room taken");
    }

    #[test]
    fn a_decision_made_meanwhile_holds_for_the_labels_that_decide_after_it() {
        // (#4131's review, F7: an event's message and caption, their builders on two workers, both found no decision
        // and decided from two tables: the first kept holds, and is the second's answer)
        let _one = ONE_DUNGEON_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
        assert_eq!(decide(0x1234, b"Item_A", Some(0xb0)), Some(0xb0));
        assert_eq!(decide(0x1234, b"Item_A", Some(0xc0)), Some(0xb0), "the first decision");
        assert_eq!(decide(0x1234, b"Item_A", None), Some(0xb0));
        assert_eq!(decided(0x1234, b"Item_A"), Some(Some(0xb0)));
        // (the game's text decided first holds too)
        DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
        assert_eq!(decide(0x1234, b"Item_A", None), None);
        assert_eq!(decide(0x1234, b"Item_A", Some(0xc0)), None);
        // (another event, another name, or a decision past its time: the new one)
        assert_eq!(decide(0x5678, b"Item_A", Some(0xc0)), Some(0xc0));
        assert_eq!(decide(0x5678, b"Item_B", Some(0xd0)), Some(0xd0));
        if let Some(d) = DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).as_mut() {
            d.at -= DECIDED_KEPT;
        }
        assert_eq!(decide(0x5678, b"Item_B", Some(0xe0)), Some(0xe0));
        DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
    }

    #[test]
    fn a_rule_gone_between_a_labels_two_sites_leaves_its_found_site_up_to_give_the_name_back() {
        // (#4131's review, F1: the label's entry site names the gift's item from the published table, the mod's last
        // rule goes and the table is published again, then the label's found site: it still runs, on the table
        // published now, and gives the game's name back; a label the gift's item has not, the game's)
        use core::sync::atomic::AtomicBool;
        let _one = ONE_DUNGEON_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        let (ever, texts) = (AtomicBool::new(false), AtomicBool::new(false));
        let (slot, own, _) = event_with_label(0x1234_5678_9abc_def0, b"Npc_Made_Up", b"Item_A");
        for found in [1, 0] {
            fake::write_u64(slot, own);
            DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
            let published = gift_table(&[gift_of(0, "Item_A", "Item_B", 0)], &[], &ever, &texts)
                .expect("the gift's table")
                .with_texts();
            super::text_name(&published, slot);
            assert_eq!(label_name(slot), b"Item_B", "the entry site named the gift's item");
            assert!(gift_table(&[], &[], &ever, &texts).is_some(), "the found site's table, up with no rule");
            let again = std::cell::Cell::new(0);
            let r = found_with(found, slot, 0, true, |_| {
                again.set(again.get() + 1);
                assert_eq!(slot_ptr(slot), own, "called again with the game's name");
                Some(1)
            });
            assert_eq!((r, again.get(), slot_ptr(slot)), (1, u32::from(found == 0), own));
        }
        LAST_NAMED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
        DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
    }

    #[test]
    fn an_events_labels_name_one_decision_whatever_the_rules_do_between_them() {
        // (#4131's review, F3: a mod's rules changed between an event's message and its caption: both name the item
        // the first decided, never one each)
        let _one = ONE_DUNGEON_GAME.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
        let (slot, own, _) = event_with_label(0x1234_5678_9abc_def0, b"Npc_Made_Up", b"Item_A");
        let first = GiftTable::new(&[gift_of(0, "Item_A", "Item_B", 0)], &[]).expect("a gift").with_texts();
        let then = GiftTable::new(&[gift_of(0, "Item_A", "Item_C", 0)], &[]).expect("a gift").with_texts();
        super::text_name(&first, slot);
        assert_eq!(found_with(1, slot, 0, true, |_| panic!("found")), 1);
        super::text_name(&then, slot);
        assert_eq!(label_name(slot), b"Item_B", "the caption names the message's item");
        assert_eq!(found_with(1, slot, 0, false, |_| panic!("found")), 1);
        // (a decision older than an event's labels: the rules as they are)
        if let Some(d) = DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).as_mut() {
            d.at -= DECIDED_KEPT;
        }
        super::text_name(&then, slot);
        assert_eq!(label_name(slot), b"Item_C");
        assert_eq!(found_with(1, slot, 0, true, |_| panic!("found")), 1);
        assert_eq!(slot_ptr(slot), own);
        DECIDED.lock().unwrap_or_else(std::sync::PoisonError::into_inner).take();
    }

    #[test]
    fn a_reward_by_place_of_a_dungeon_item_is_a_game_chests_alone() {
        // (a placement of another actor, rewarded with a dungeon's item by Longshot's name, starts an event giving the
        // game's item: its own give, and the game's add of it not held)
        let g = DungeonGame::new();
        fake::write(BASE + 0x900, b"Npc_Madeup_A_01\0");
        let key = "Item_Dungeon_SmallKey";
        let places = dungeon_places(&[place(ID, "Item_Dungeon_SmallKey_ForestTemple")]);
        g.give(key, &[], &places);
        assert_eq!(g.given(), [], "by name");
        let t = GiftTable::new(&[], &places).expect("a place");
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = 0x8400_8000;
        let mut caller = guest::GuestCtx::new(&mut raw);
        assert!(!dungeon_add(&mut caller, Some(&t), DungeonKind::SmallKey, 1), "without a name: the game's add");
        assert_eq!(g.given(), []);
        // (the same placement a game chest: given, both ways)
        fake::write(BASE + 0x900, b"Obj_TBox_A_02\0");
        g.give(key, &[], &places);
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)]);
        assert!(dungeon_add(&mut caller, Some(&t), DungeonKind::SmallKey, 1), "the add after it held");
        assert!(dungeon_add(&mut caller, Some(&t), DungeonKind::SmallKey, 1), "without a name: given there");
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)]);
    }

    #[test]
    fn a_chest_keeps_its_item_for_a_dungeon_the_game_has_not() {
        // (a reward `add` could not check, before the game had data to ask: when the chest asks, a dungeon the game
        // has no flags of leaves the chest its own item)
        let g = DungeonGame::new();
        let (cnode, cn1, cn2, cframe, ctext) = (BASE, BASE + 0x40, BASE + 0x80, BASE + 0x100, BASE + 0x180);
        fake::write_u64(cnode + layout::NODE_LINK.offset(), cn1);
        fake::write_u64(cn1 + layout::NODE_LINK.offset(), cn2);
        fake::write_u64(cn2 + layout::NODE_OWNER.offset(), g.chest);
        fake::write(ctext, b"TBox_Rupee_Blue\0");
        let named = || u64::from_le_bytes(fake::read(cframe + layout::CONTENT_NAME, 8).try_into().expect("8 bytes"));
        for (item, swapped) in [
            ("Item_Dungeon_SmallKey_ForestTempl", false),
            ("Item_Dungeon_Compass_ForestTemple", false),
            ("Item_Dungeon_SmallKey_ForestTemple", true),
        ] {
            fake::write_u64(cframe + layout::CONTENT_NAME, ctext);
            let t = RewardTable::new(&[place(ID, item)]).expect("a reward").with_texts();
            content(&t, cnode, cframe);
            assert_eq!(named() != ctext, swapped, "{item}");
        }
    }

    #[test]
    fn a_dungeons_own_chest_gives_its_reward_by_place_at_the_games_add() {
        // (some chests (the Deku Tree's big ones) give the game's dungeon item without naming it: no gift is made, and
        // the game's add of the kind, from the chest, gives the named dungeon's instead)
        let g = DungeonGame::new();
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = 0x8400_8000;
        let mut caller = guest::GuestCtx::new(&mut raw);
        let places = dungeon_places(&[place(ID, "Item_Dungeon_SmallKey_ForestTemple")]);
        let t = GiftTable::new(&[], &places).expect("a place");
        assert!(!dungeon_add(&mut caller, Some(&t), DungeonKind::SmallKey, 1), "a chest not made with it: the game's");
        g.load(&places);
        assert!(dungeon_add(&mut caller, Some(&t), DungeonKind::SmallKey, 1), "the game's add held");
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)], "the Forest Temple's key given");
        assert!(!dungeon_add(&mut caller, Some(&t), DungeonKind::SmallKey, -1), "a key used at a door");
        assert!(!dungeon_add(&mut caller, Some(&t), DungeonKind::Map, 1), "another kind");
        assert!(!dungeon_add(&mut caller, None, DungeonKind::SmallKey, 1), "no table");
        g.load(&dungeon_places(&[place(ID + 1, "Item_Dungeon_SmallKey_ForestTemple")]));
        assert!(!dungeon_add(&mut caller, Some(&t), DungeonKind::SmallKey, 1), "another chest's");
        assert_eq!(g.given(), []);
        // (a chest that gave by name: the gift's site gave, and its add is held without a second give)
        g.give("Item_Dungeon_SmallKey", &[], &places);
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)]);
        assert!(dungeon_add(&mut caller, Some(&t), DungeonKind::SmallKey, 1));
        assert_eq!(g.given(), [], "given once");
    }

    #[test]
    fn a_chest_gives_the_dungeon_item_it_was_made_with() {
        // (a chest is made with the game's item of a dungeon's item by Longshot's name, when its map loads, and opened
        // later: its reward removed or replaced in between, it still gives the dungeon's it was made with; made again,
        // the rules' of then)
        let g = DungeonGame::new();
        let key = "Item_Dungeon_SmallKey";
        let forest = [place(ID, "Item_Dungeon_SmallKey_ForestTemple")];
        let mut raw = guest::Ctx::zeroed();
        raw.x[31] = 0x8400_8000;
        let mut caller = guest::GuestCtx::new(&mut raw);
        let empty = GiftTable::empty();
        g.load(&forest);
        assert!(loaded_any());
        // (its reward removed: no gift or place left)
        g.act(key, &[], &[], 1);
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)], "by name");
        assert!(dungeon_add(&mut caller, Some(&empty), DungeonKind::SmallKey, 1), "the add after it held");
        assert!(dungeon_add(&mut caller, Some(&empty), DungeonKind::SmallKey, 1), "without a name");
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)]);
        // (replaced by another dungeon's key: the Forest Temple's still, the fixture's game having no other)
        g.act(key, &[], &dungeon_places(&[place(ID, "Item_Dungeon_SmallKey_WaterTemple")]), 1);
        assert_eq!(g.given(), [(g.held, 1), (g.total, 1)], "the Forest Temple's");
        // (made again with no reward: its own item, the game's)
        g.load(&[]);
        assert!(!loaded_any(), "cleared");
        g.act(key, &[], &[], 1);
        assert_eq!(g.given(), []);
        assert!(!dungeon_add(&mut caller, Some(&empty), DungeonKind::SmallKey, 1));
        // (a reward added after it was made: the chest shows its own item, and gives it)
        g.act(key, &[], &dungeon_places(&forest), 1);
        assert_eq!(g.given(), []);
        assert!(!dungeon_add(&mut caller, Some(&empty), DungeonKind::SmallKey, 1));
    }

    #[test]
    fn the_tables_stay_up_once_a_dungeons_item_was_a_reward_by_place() {
        // (a chest made with a dungeon's item while its rule was being removed, on another thread, is recorded after
        // the rules were last looked at: the sites must still be up for it, with no rule left at all)
        use core::sync::atomic::AtomicBool;
        let forest = [place(ID, "Item_Dungeon_SmallKey_ForestTemple")];
        let bomb = place(ID, "Item_Bomb");
        // (before any: no rule, no table)
        let ever = AtomicBool::new(false);
        assert!(reward_table(&[], &ever).is_none() && gift_table(&[], &[], &ever, &AtomicBool::new(false)).is_none());
        // (a dungeon's item a later reward for its place replaced reaches no chest: the latch stays clear)
        assert!(reward_table(&[forest[0], bomb], &ever).is_some());
        assert!(gift_table(&[], &dungeon_places(&[forest[0], bomb]), &ever, &AtomicBool::new(false)).is_none());
        assert!(!ever.load(Ordering::SeqCst), "a replaced dungeon's item");
        assert!(reward_table(&[], &ever).is_none(), "and the table may go");
        // (one that wins: set, by the rewards' table alone, and then both tables stay up with no rule)
        assert!(reward_table(&[bomb, forest[0]], &ever).is_some());
        assert!(ever.load(Ordering::SeqCst), "a winning dungeon's item");
        let rewards = reward_table(&[], &ever).expect("the rewards' table, empty");
        assert!(rewards.rewards().is_empty());
        let gifts = gift_table(&[], &[], &ever, &AtomicBool::new(false)).expect("the gifts' table, empty");
        assert!(gifts.gifts().is_empty() && gifts.places.is_empty());
        // (the gifts' table sets it too, from its places)
        let ever = AtomicBool::new(false);
        assert!(gift_table(&[], &dungeon_places(&forest), &ever, &AtomicBool::new(false)).is_some());
        assert!(ever.load(Ordering::SeqCst));
    }

    #[test]
    fn a_dungeon_of_the_players_game_is_known_by_its_flags() {
        let _g = DungeonGame::new();
        assert_eq!(crate::items::dungeon_known("Item_Dungeon_SmallKey_ForestTemple"), Some(true));
        assert_eq!(crate::items::dungeon_known("Item_Dungeon_Map_ForestTemple"), Some(true));
        assert_eq!(crate::items::dungeon_known("Item_Dungeon_SmallKey_ForestTempl"), Some(false), "a typo");
        assert_eq!(crate::items::dungeon_known("Item_Dungeon_Compass_ForestTemple"), Some(false), "no flag of it");
        assert_eq!(crate::items::dungeon_known("Item_Bomb"), None);
        fake::reset();
        crate::locations::fake::reset();
        assert_eq!(crate::items::dungeon_known("Item_Dungeon_SmallKey_ForestTemple"), None, "no game data yet");
    }

    #[test]
    fn a_chests_dungeon_items_by_place_are_its_last_reward_of_one() {
        let made: Vec<_> = dungeon_places(&[
            place(1, "Item_Dungeon_SmallKey_ForestTemple"),
            place(2, "Item_Boomerang"),
            place(3, "Item_Dungeon_Map_WaterTemple"),
            place(3, "Item_Dungeon_Compass_WaterTemple"),
            place(4, "Item_Dungeon_Map_WaterTemple"),
            place(4, "Item_Bomb"),
        ])
        .iter()
        .map(|r| (r.id, r.item.as_str().to_owned()))
        .collect();
        assert_eq!(
            made,
            [(1, "Item_Dungeon_SmallKey_ForestTemple".to_owned()), (3, "Item_Dungeon_Compass_WaterTemple".to_owned())],
            "the later reward of a place winning"
        );
        assert!(GiftTable::new(&[], &[place(1, "Item_Dungeon_SmallKey_ForestTemple")]).is_some(), "a place alone");
        assert!(GiftTable::new(&[], &[place(1, "Item_Bomb")]).is_none(), "no dungeon item, no gift: none");
        // (the chest's text is the game's item of the kind; a drop of a dungeon item's Longshot name is the game's)
        assert_eq!(chest_item(&ItemName::new("Item_Dungeon_BossKey_FireTemple")), b"Item_Dungeon_BossKey");
        assert_eq!(chest_item(&ItemName::new("Item_Bomb")), b"Item_Bomb");
    }

    #[test]
    fn the_name_pool_keeps_each_name_once_and_no_more_than_its_bound() {
        fake::reset();
        let mut pool = NamePool::new(2);
        let a = pool.text(b"Item_A").expect("room");
        assert_eq!(fake::read(a, 7), b"Item_A\0");
        assert_eq!(pool.text(b"Item_A"), Some(a), "the same text again");
        let b = pool.text(b"Item_B").expect("room");
        assert_eq!(b, a + layout::ITEM_CAP as u64, "the next slot of the one block");
        assert_eq!(fake::read(a, 7), b"Item_A\0", "a text is never written again");
        assert_eq!(pool.text(b"Item_C"), None, "full: no new text");
        assert_eq!(pool.text(b"Item_B"), Some(b), "a kept name still is");
        assert_eq!(pool.text(b""), None);
        assert_eq!(pool.text(&[b'x'; layout::ITEM_CAP]), None, "too long for a slot");
        // (the host's memory full: no text, nothing kept)
        let mut pool = NamePool::new(2);
        fake::set_sys_fail(true);
        assert_eq!(pool.text(b"Item_A"), None);
        fake::set_sys_fail(false);
        assert!(pool.names.is_empty());
    }

    #[test]
    fn a_price_is_ruled_only_for_an_entry_of_the_shop() {
        fake::reset();
        crate::locations::fake::reset();
        fake::map(BASE, 0x1000);
        let (shop, entries) = (BASE, BASE + 0x100);
        fake::write_u32(shop + layout::SHOP_COUNT.offset(), 2);
        fake::write_u64(shop + layout::SHOP_ENTRIES.offset(), entries);
        fake::write(entries + layout::SHOP_ENTRY_SIZE, b"Item_A\0");
        let t =
            PriceTable::new(&[Price { item: ItemName::new("Item_A"), price: 7, ..Price::default() }]).expect("a price");
        assert_eq!(price(&t, 0, shop, layout::SHOP_ENTRY_SIZE, 50), 7, "the entry's text inline");
        assert_eq!(price(&t, 0, shop, 0, 50), 50, "another item");
        assert_eq!(price(&t, 0, shop, 2 * layout::SHOP_ENTRY_SIZE, 50), 50, "past the count");
        assert_eq!(price(&t, 0, shop, 3, 50), 50, "not an entry's offset");
    }

    /// A run of PR 3783 (F14a): a price naming the Kokiri shop's keeper never applied, as its placement's record has
    /// the saved-by-id bit clear. The keeper's placement id is read whatever that bit; an owner of no placement (an id
    /// of all ones) names no giver.
    #[test]
    fn a_price_names_a_keeper_whose_record_has_the_saved_bit_clear() {
        use crate::layout::flags as lf;
        fake::reset();
        crate::locations::fake::reset();
        fake::map(BASE, 0x1000);
        let (shop, entries, node, n1, n2) = (BASE, BASE + 0x100, BASE + 0x400, BASE + 0x440, BASE + 0x480);
        let (keeper, record) = (BASE + 0x800, BASE + 0xc00);
        fake::write_u32(shop + layout::SHOP_COUNT.offset(), 1);
        fake::write_u64(shop + layout::SHOP_ENTRIES.offset(), entries);
        fake::write(entries, b"Shop_Weapon_Shield_Deku\0");
        fake::write_u64(node + layout::NODE_LINK.offset(), n1);
        fake::write_u64(n1 + layout::NODE_LINK.offset(), n2);
        fake::write_u64(n2 + layout::NODE_OWNER.offset(), keeper);
        fake::write_u64(keeper + lf::ACTOR_PLACEMENT.offset(), record);
        // (bit 3, the saved-by-id bit, clear: as the keeper's)
        fake::write_u32(record + lf::PLACEMENT_FLAGS.offset(), 0x0000_0071);
        fake::write_u64(record + lf::PLACEMENT_ID.offset(), 0x4f5a_7597_6a12_a94d);
        let p = |item: &str, price, giver| Price { item: ItemName::new(item), price, giver, ..Price::default() };
        let t =
            PriceTable::new(&[p("Shop_Weapon_Shield_Deku", 1, 0), p("", 4, 0x4f5a_7597_6a12_a94d)]).expect("prices");
        assert_eq!(price(&t, node, shop, 0, 50), 4, "the keeper's price wins over the item's");
        let other = PriceTable::new(&[p("Shop_Weapon_Shield_Deku", 1, 0), p("", 4, 0x0123)]).expect("prices");
        assert_eq!(price(&other, node, shop, 0, 50), 1, "another keeper's: the item's");
        fake::write_u64(record + lf::PLACEMENT_ID.offset(), u64::MAX);
        assert_eq!(price(&t, node, shop, 0, 50), 1, "an owner of no placement names no giver");
    }
}
