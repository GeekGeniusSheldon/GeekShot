//! The Progress pages' edits: a flag's (or a whole part's flags') new values and the gifts that go with them, made
//! together at one of Link's updates, against the save and the inventory as they are then, and the outcome told back.
//!
//! The pages run on the script's thread, which sees the inventory as last read (up to a quarter of a second old) and
//! cannot make a pouch change. An edit is queued there ([`queue`]) and made at Link's next update
//! (`debug::Tools::update`, [`apply_next`]): its gifts resolved on the inventory then (a toggle only when the item is
//! held or not as wanted, an upgrade's next size from the sizes held then), every gift found possible and every flag
//! looked up, then its gifts made and its flags written, or none of them when the edit cannot be made (a load since, no
//! inventory, a bottle to take back with none empty, a flag the save has no entry of, an input recording, the Debug tools
//! gone off: [`Outcome`]). The gifts go first, as the game can still refuse one: its switch ([`Given::of`]) then stays as
//! it was, not cleared with what it stands for left in the inventory, to be got again.
//! What came of each edit is kept for the pages to read ([`take_outcomes`]).
//!
//! **What comes with an item goes with it.** The Bow's chest brings a quiver and 30 arrows, and the quiver prizes bigger
//! ones: the Bow taken back takes them all ([`Gift::Line`]). And the game keeps more of an item than its count: the marks
//! that it was ever got (the pause menu shows Bombs by theirs, and the next bag a character gives goes by the bags'), the
//! item button, Link's strength, the magic the Lens of Truth brings. Those are put right a few updates later, once the
//! game has made the change ([`tidy`]).
//!
//! **One after another.** A change asked while an earlier one waits is planned on what that one will have made: unticking
//! a bottle's chest just ticked takes a bottle back. Were the earlier one then not made, or not all of it, the later one
//! would take a bottle Link had before. So an edit names those it was planned on, and is refused with them ([`queue`]).
//!
//! **Which save.** The manager's address does not say: a save loaded from the pause menu fills it in place. An edit is of
//! the save played as it was asked, so the pages' step drops those waiting as soon as a load begins ([`drop_all`]), and
//! one whose turn comes while a map loads is refused ([`apply`]). Link is not updated while the game is paused, so none
//! is made between the load's asking and its start.

use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Mutex, MutexGuard, PoisonError};

use guest::GuestCtx;
use host_sys::log;

use crate::flags::{Bool64Cursor, FlagKind, GameData, hash, int_parts};
use crate::items::{Edited, note_edit};
use crate::locations::Location;
use crate::travel;

/// A piece of heart, as the pouch counts it (0 to 3).
const PIECE: &str = "Obj_Heart_Piece";
/// The most life Link can have, in quarters: 20 hearts.
const LIFE_MOST: i64 = 80;

/// A flag's new value.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Write {
    /// A Bool set or cleared.
    Bool {
        /// Its name's hash.
        hash: u32,
        /// Set (else cleared).
        on: bool,
    },
    /// An Enum to a value (its name's hash).
    Enum {
        /// Its name's hash.
        hash: u32,
        /// The value.
        value: u32,
    },
    /// An Int to a value, through the game's adder from its value then.
    IntTo {
        /// Its name's hash.
        hash: u32,
        /// The value.
        value: i32,
    },
    /// A placement's switch of the 64-bit table (a Gold Skulltula, a piece of heart, a chest the table keeps).
    Bool64 {
        /// Its id.
        key: u64,
        /// Set (else cleared).
        on: bool,
    },
}

/// The flag a write changes: its kind (a Bool, an Enum, an Int, a 64-bit table switch) and its key.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Target(u8, u64);

impl Write {
    /// The flag it changes.
    #[must_use]
    pub fn target(&self) -> Target {
        match *self {
            Write::Bool { hash, .. } => Target(0, u64::from(hash)),
            Write::Enum { hash, .. } => Target(1, u64::from(hash)),
            Write::IntTo { hash, .. } => Target(2, u64::from(hash)),
            Write::Bool64 { key, .. } => Target(3, key),
        }
    }
}

/// A gift, given or taken back, resolved on the inventory at Link's update.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Gift {
    /// One of the Inventory editor's items had or not (`travel::INVENTORY_ITEMS`' name): changed only when it is not
    /// as wanted then.
    Have {
        /// The item.
        item: String,
        /// Had (else taken).
        have: bool,
    },
    /// An amount of a counted item (ammunition, the rupees, bottles) added, or taken when negative (never past none).
    Count {
        /// The item.
        item: String,
        /// How many.
        delta: i32,
    },
    /// An upgrade's sizes (smallest first) stepped up (the next above the biggest held) or down (the biggest held taken
    /// back) by `steps`.
    Upgrade {
        /// The sizes.
        sizes: Vec<String>,
        /// The steps, up when above 0.
        steps: i32,
    },
    /// An item that brings the first size of an upgrade (the Bow its quiver, the first Bomb Bag itself), with every size
    /// up to `size` and what they come filled with; or, at none, all of it taken back: the item, every size, and the
    /// ammunition they hold.
    Line {
        /// The item.
        item: String,
        /// The upgrade's sizes, smallest first.
        sizes: Vec<String>,
        /// The biggest size had with it, counted from 1 (0: the item taken back).
        size: usize,
    },
    /// Nothing gives this upgrade any more: once the edit is made, when Link has no size of it above the smallest and no
    /// weapon that shoots what it holds, the smallest goes too (it came with the first of what it holds, and brought some),
    /// with what is left in it, and `with` it the item that was needed to use them ([`tidy`]).
    Last {
        /// The upgrade's sizes, smallest first.
        sizes: Vec<String>,
        /// The item it needed, to go with it.
        with: Option<String>,
    },
    /// Pieces of heart added (taken when negative): four make a heart.
    HeartPieces(i32),
    /// A dungeon item (`Item_Dungeon_<kind>_<dungeon>`) given through the game's own, or its getting undone (a small key
    /// counts in the keys ever got too, both ways: [`crate::items::dungeon_move`]).
    Dungeon {
        /// The item.
        item: String,
        /// How many (a map, a compass or a boss key: given above 0, taken below).
        delta: i32,
    },
}

/// A gift of an edit, with the flags that stand for it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Given {
    /// The gift.
    pub gift: Gift,
    /// The edit's flags that say it was got (a chest's switch, both of a Gold Skulltula's), not written when the game
    /// does not take the gift. None: a part's reward that no switch of it stands for.
    pub of: Vec<Target>,
}

impl From<Gift> for Given {
    fn from(gift: Gift) -> Self {
        Self { gift, of: Vec::new() }
    }
}

/// The gifts of an edit merged, so each item is changed once: counts, steps and pieces summed, an item had or not by
/// its last say, for the flags of them all. A [`Gift::Line`] says the size its upgrade ends at, so a step of that upgrade
/// in the same edit is in it already; taken back, so is an amount of its ammunition. (The game makes a pouch change after
/// the call that asks for it: two changes of one item at one update would each start from the count before both.)
#[must_use]
pub fn merged(gifts: Vec<Given>) -> Vec<Given> {
    let mut out: Vec<Given> = Vec::new();
    for Given { gift: g, of } in gifts {
        let same = out.iter_mut().find(|o| match (&o.gift, &g) {
            (Gift::Have { item: a, .. }, Gift::Have { item: b, .. })
            | (Gift::Count { item: a, .. }, Gift::Count { item: b, .. })
            | (Gift::Dungeon { item: a, .. }, Gift::Dungeon { item: b, .. }) => a == b,
            (Gift::Upgrade { sizes: a, .. }, Gift::Upgrade { sizes: b, .. })
            | (Gift::Line { sizes: a, .. }, Gift::Line { sizes: b, .. })
            | (Gift::Last { sizes: a, .. }, Gift::Last { sizes: b, .. }) => a == b,
            (Gift::HeartPieces(_), Gift::HeartPieces(_)) => true,
            _ => false,
        });
        let Some(same) = same else {
            out.push(Given { gift: g, of });
            continue;
        };
        same.of.extend(of);
        match (&mut same.gift, g) {
            (Gift::Have { have, .. }, Gift::Have { have: h, .. }) => *have = h,
            (Gift::Line { size, .. }, Gift::Line { size: s, .. }) => *size = s,
            (
                Gift::Count { delta, .. } | Gift::Dungeon { delta, .. },
                Gift::Count { delta: d, .. } | Gift::Dungeon { delta: d, .. },
            )
            | (Gift::Upgrade { steps: delta, .. }, Gift::Upgrade { steps: d, .. })
            | (Gift::HeartPieces(delta), Gift::HeartPieces(d)) => *delta = delta.saturating_add(d),
            // (two kinds are never the same gift)
            _ => {}
        }
    }
    while let Some((line, i)) = within_a_line(&out) {
        let of = out[i].of.clone();
        out[line].of.extend(of);
        out.remove(i);
    }
    out.retain(|g| {
        !matches!(
            g.gift,
            Gift::Count { delta: 0, .. }
                | Gift::Dungeon { delta: 0, .. }
                | Gift::Upgrade { steps: 0, .. }
                | Gift::HeartPieces(0)
        )
    });
    out
}

/// A gift that one of the [`Gift::Line`]s of the same edit makes already: the line's place, and the gift's.
fn within_a_line(gifts: &[Given]) -> Option<(usize, usize)> {
    gifts.iter().enumerate().find_map(|(line, x)| {
        let Gift::Line { sizes, size, .. } = &x.gift else { return None };
        let i = gifts.iter().position(|o| match &o.gift {
            Gift::Upgrade { sizes: s, .. } => s == sizes,
            Gift::Count { item, .. } => *size == 0 && ammo_of(sizes).contains(&item.as_str()),
            _ => false,
        })?;
        Some((line, i))
    })
}

/// The ammunition an upgrade's sizes hold (`travel::AMMO_BAGS`: a Bomb Bag's Bombs and Bombchus).
fn ammo_of(sizes: &[String]) -> Vec<&'static str> {
    travel::AMMO_BAGS.iter().filter(|(_, bags)| sizes.first().is_some_and(|s| s == bags[0])).map(|&(a, _)| a).collect()
}

/// The writes of an edit with each flag written once, by its last value (a flag planned twice takes its last).
#[must_use]
pub fn last_writes(writes: Vec<Write>) -> Vec<Write> {
    let mut out: Vec<Write> = Vec::new();
    for w in writes {
        match out.iter().position(|o| o.target() == w.target()) {
            Some(i) => out[i] = w,
            None => out.push(w),
        }
    }
    out
}

/// What came of an edit.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Outcome {
    /// Made: its gifts asked of the game, its flags written (`missed` of them it could not make).
    Applied {
        /// What the game did not take although [`apply`] had found it possible: a gift (its switch left with it), or a
        /// flag.
        missed: u32,
    },
    /// Not made, none of it: why.
    Refused(String),
}

/// An edit waiting for Link's update.
#[derive(Debug)]
struct Edit {
    id: u64,
    /// The save it was asked of: another one at Link's update refuses it.
    data: GameData,
    writes: Vec<Write>,
    gifts: Vec<Given>,
    /// The edits it was planned on: one of them not made, or not all of it, refuses it.
    after: Vec<u64>,
}

/// The most edits waiting: past it, [`queue`] refuses.
const WAITING_MOST: usize = 64;
/// The most outcomes kept for the pages: the oldest go past it.
const OUTCOMES_MOST: usize = 256;

static WAITING: Mutex<VecDeque<Edit>> = Mutex::new(VecDeque::new());
static OUTCOMES: Mutex<VecDeque<(u64, Outcome)>> = Mutex::new(VecDeque::new());
/// The last edits not made, or not all of them, and why: what an edit planned on one of them goes by (apart from
/// [`OUTCOMES`], which the pages take). At most [`OUTCOMES_MOST`], more than can wait at once.
static UNMADE: Mutex<VecDeque<(u64, String)>> = Mutex::new(VecDeque::new());
static NEXT: AtomicU64 = AtomicU64::new(1);

/// Why an edit planned on one that was not made is not made, before that one's own reason.
const FOLLOWS: &str = "a change it follows was not made: ";

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(PoisonError::into_inner)
}

fn told(id: u64, outcome: Outcome) {
    let unmade = match &outcome {
        Outcome::Applied { missed: 0 } => None,
        Outcome::Applied { .. } => Some("the game did not take all of it"),
        // (the first one's reason, however many follow it)
        Outcome::Refused(why) => Some(why.strip_prefix(FOLLOWS).unwrap_or(why)),
    };
    if let Some(why) = unmade {
        let mut u = lock(&UNMADE);
        if u.len() >= OUTCOMES_MOST {
            u.pop_front();
        }
        u.push_back((id, why.to_owned()));
    }
    let mut o = lock(&OUTCOMES);
    if o.len() >= OUTCOMES_MOST {
        o.pop_front();
    }
    o.push_back((id, outcome));
}

/// An edit of save `data` queued for Link's next update: its id (its outcome's, [`take_outcomes`]), `None` when too
/// many wait or it changes nothing. `after`: the edits whose changes it was planned on as if made; when one of them is
/// not made, or not all of it, nor is this one.
pub fn queue(data: GameData, writes: Vec<Write>, gifts: Vec<Given>, after: Vec<u64>) -> Option<u64> {
    let (writes, gifts) = (last_writes(writes), merged(gifts));
    if writes.is_empty() && gifts.is_empty() {
        return None;
    }
    let mut q = lock(&WAITING);
    if q.len() >= WAITING_MOST {
        return None;
    }
    let id = NEXT.fetch_add(1, Ordering::Relaxed);
    q.push_back(Edit { id, data, writes, gifts, after });
    Some(id)
}

/// The edits waiting.
#[must_use]
pub fn waiting() -> usize {
    lock(&WAITING).len()
}

/// Every edit waiting dropped, none of it made: told as refused for `why` (a save or a map loading), and what the edits
/// made left to put right dropped with them: the game's data may be another save's by then.
pub fn drop_all(why: &str) {
    *lock(&TIDY) = None;
    drop_waiting(why);
}

/// Every edit waiting dropped, none of it made: told as refused for `why` (the Debug tools gone off). What the edits
/// already made left to put right is still put right, on their save ([`tidy`]): they were told as made.
pub fn drop_waiting(why: &str) {
    let dropped: Vec<u64> = lock(&WAITING).drain(..).map(|e| e.id).collect();
    for id in dropped {
        told(id, Outcome::Refused(why.to_owned()));
    }
}

/// The outcomes since the last take, oldest first.
pub fn take_outcomes() -> Vec<(u64, Outcome)> {
    lock(&OUTCOMES).drain(..).collect()
}

/// The next edit waiting made (Link's update, `debug::Tools::update`, one that made no change of the Debug tools'): its
/// flags and its gifts, or none of it. With none waiting, what the last ones left is put right ([`tidy`]).
pub(crate) fn apply_next(g: &mut GuestCtx<'_>) {
    let Some(edit) = lock(&WAITING).pop_front() else { return tidy_next(g) };
    let follows =
        lock(&UNMADE).iter().find(|(id, _)| edit.after.contains(id)).map(|(_, why)| format!("{FOLLOWS}{why}"));
    let mut untaken = Vec::new();
    let outcome = follows.map_or_else(|| apply(g, &edit, &mut untaken), Outcome::Refused);
    if let Outcome::Refused(why) = &outcome {
        log::info(&format!("progress: edit {} not made: {why}", edit.id));
    } else {
        tidy_after(&edit, &untaken);
    }
    told(edit.id, outcome);
}

/// An upgrade nothing gives any more, as [`Gift::Last`] says it.
struct Last {
    sizes: Vec<String>,
    with: Option<String>,
}

/// What the last edits gave and took, to be put right.
struct Tidy {
    /// Their save.
    data: GameData,
    /// The items taken back, or of an upgrade that went a size down (its ammunition with them).
    took: Vec<String>,
    /// The items given, those that came with one left out.
    gave: Vec<String>,
    /// The upgrades nothing gives any more ([`Gift::Last`]).
    last: Vec<Last>,
    /// Whether they gave or took one of [`STRENGTH`]'s.
    strength: bool,
    /// Link's updates left before it.
    wait: u8,
}

static TIDY: Mutex<Option<Tidy>> = Mutex::new(None);

/// Link's updates between the last edit and [`tidy`]: the game makes a pouch change after the call that asks for it, and
/// a flag's at its next update.
const TIDY_UPDATES: u8 = 4;

/// The items that make Link strong, strongest first, and the value of `PlayerStatus.LiftGrade` the game sets as it gives
/// each. (It sets it whatever he has already, so the Silver Gauntlets given beside the Golden ones make him weaker, and
/// leaves it when one is taken.)
const STRENGTH: [(&str, &str); 3] =
    [("Armor_Adult_Gauntlet_Gold", "High"), ("Armor_Adult_Gauntlet_Silver", "Middle"), ("Item_Gauntlet_Goron", "Low")];

/// The items that use magic, or give it: with none of them, Link has none, as in a new game. (The game gives a meter with
/// the Lens of Truth when he has none.)
const MAGIC: [&str; 9] = [
    "Item_GlassTruth",
    "Item_FairyBless_MP",
    "Item_FairyBless_MPDouble",
    "Item_DinFire",
    "Item_FaroreWind",
    "Item_NayruLove",
    "Item_Arrow_Fire",
    "Item_Arrow_Ice",
    "Item_Arrow_Light",
];

/// The names the game's marks have for an item the Inventory's list has under another.
const MARKED_AS: [(&str, &str); 2] =
    [("Item_GlassTruth", "Armor_GlassTruth"), ("Item_Gauntlet_Goron", "Armor_Child_Gauntlet_Goron")];

/// Whether an edit's leftovers are still to be put right.
#[must_use]
pub fn tidying() -> bool {
    lock(&TIDY).is_some()
}

/// Edit `edit` was made, but for its gifts `untaken` (their indices) that the game did not take: what it gave and took is
/// put right [`TIDY_UPDATES`] of Link's updates from now, with what the edits before it left.
fn tidy_after(edit: &Edit, untaken: &[usize]) {
    let mut due =
        Tidy { data: edit.data, took: vec![], gave: vec![], last: vec![], strength: false, wait: TIDY_UPDATES };
    // (the last of an item is planned on its switches all off: one that then stays as it was, a gift the game did not take
    // being of it, leaves it out. Every other gift is put right as he holds what it names, taken or not)
    let left = |x: &Given| {
        matches!(x.gift, Gift::Last { .. })
            && untaken.iter().any(|&u| x.of.iter().any(|t| edit.gifts[u].of.contains(t)))
    };
    let kept: Vec<&Given> = edit.gifts.iter().filter(|x| !left(x)).collect();
    for x in &kept {
        let all = || names(&x.gift).into_iter().map(str::to_owned);
        match &x.gift {
            Gift::Have { item, have } => {
                due.strength |= STRENGTH.iter().any(|(s, _)| s == item);
                if *have { due.gave.push(item.clone()) } else { due.took.push(item.clone()) }
            }
            Gift::Upgrade { sizes, steps: ..0 } => {
                due.took.extend(all().chain(ammo_of(sizes).into_iter().map(str::to_owned)));
            }
            // (whichever of them he then holds: [`tidy`] marks no size he has not)
            Gift::Upgrade { sizes, .. } => due.gave.extend(sizes.iter().skip(1).cloned()),
            Gift::Line { size: 0, .. } => due.took.extend(all()),
            // (the first size of a weapon's comes with it, the bigger ones are prizes)
            Gift::Line { item, sizes, size } => {
                due.gave.push(item.clone());
                due.gave.extend(sizes.iter().take(*size).skip(1).cloned());
                // (and what they come filled with)
                due.gave.extend(ammo_of(sizes).into_iter().map(str::to_owned));
            }
            Gift::Last { sizes, with } => due.last.push(Last { sizes: sizes.clone(), with: with.clone() }),
            // (the marks of what a bag holds, or of a bottle: a count of anything else may come to none in play and still
            // be his, as a business scrub's seed planted)
            Gift::Count { item, delta } if travel::bags_of(item).is_some() || item == travel::BOTTLE_ITEM => {
                if *delta > 0 { due.gave.push(item.clone()) } else { due.took.push(item.clone()) }
            }
            _ => {}
        }
    }
    // (of an upgrade this edit gives something of, the game taking it, an earlier one's last is not the last)
    let taken: Vec<&Given> =
        edit.gifts.iter().enumerate().filter(|&(i, x)| !untaken.contains(&i) && !left(x)).map(|(_, x)| x).collect();
    let given = |sizes: &[String]| {
        taken.iter().any(|x| match &x.gift {
            Gift::Upgrade { sizes: s, steps } => *steps > 0 && s == sizes,
            Gift::Line { sizes: s, size, .. } => *size > 0 && s == sizes,
            Gift::Count { item, delta } => *delta > 0 && ammo_of(sizes).contains(&item.as_str()),
            _ => false,
        })
    };
    let mut t = lock(&TIDY);
    if due.took.is_empty() && due.gave.is_empty() && due.last.is_empty() && t.is_none() {
        return;
    }
    if let Some(before) = t.take().filter(|b| b.data == edit.data) {
        for l in before.last.into_iter().filter(|l| !given(&l.sizes)) {
            if !due.last.iter().any(|d| d.sizes == l.sizes) {
                due.last.push(l);
            }
        }
        // (an item given and taken again before then is in both: [`tidy`] goes by what he holds of it)
        due.took.extend(before.took);
        due.gave.extend(before.gave);
        due.strength |= before.strength;
    }
    *t = Some(due);
}

/// [`tidy`] when its turn has come: not of another save, nor while a map loads or an input recording runs (then never).
fn tidy_next(g: &mut GuestCtx<'_>) {
    let mut t = lock(&TIDY);
    if let Some(left) = t.as_mut().filter(|t| t.wait > 0) {
        left.wait -= 1;
        return;
    }
    let Some(due) = t.take() else { return };
    drop(t);
    let Some(mgr) = GameData::current().filter(|&m| m == due.data) else { return };
    if crate::state::loading(mgr) == Some(true) || host_sys::movie::active() {
        return;
    }
    tidy(g, mgr, &due);
}

/// Whether Link has none of `item`, nor what holds it: ammunition used up with its bag still had is not gone, and a
/// bottle with something in it is one. False when it cannot be read.
fn gone(g: &mut GuestCtx<'_>, mgr: GameData, item: &str) -> bool {
    if item == travel::BOTTLE_ITEM {
        return travel::Bottles::read(mgr).is_some_and(|b| b.valid == [false; 5]);
    }
    let bags = travel::AMMO_BAGS.iter().find(|(ammo, _)| *ammo == item).map_or(&[][..], |(_, bags)| &bags[..]);
    std::iter::once(&item).chain(bags).all(|i| travel::item_count(g, i) == Some(0))
}

/// What the game leaves of the items `due` took back, on the inventory as it is now: of each one Link has none of any
/// more, the marks that it was got and that its scene was played, and the item button that still names it; his strength,
/// by the strongest gauntlets he has; and his magic, gone with the last item that uses it. An item `due` gave has the mark
/// that its scene was played set, as its chest sets it (the game sets the other as it gives one), so an item taken back and
/// given again leaves the save as it was.
fn tidy(g: &mut GuestCtx<'_>, mgr: GameData, due: &Tidy) {
    let marked =
        |item: &str| MARKED_AS.iter().find(|(i, _)| *i == item).map_or(item.to_owned(), |&(_, m)| m.to_owned());
    let mark = |g: &mut GuestCtx<'_>, mark: &str, item: &str, on: bool| {
        let hash = hash(format!("{mark}.{}", marked(item)).as_bytes());
        if mgr.bool(hash) == Some(!on) {
            write(g, mgr, &Write::Bool { hash, on });
        }
    };
    // (an item both given and taken back: one he holds is marked got here, one he has none of loses its marks below)
    for item in &due.gave {
        if !gone(g, mgr, item) {
            mark(g, "HavePlayedGetEvent", item, true);
        }
    }
    for item in &due.took {
        if !gone(g, mgr, item) {
            continue;
        }
        mark(g, "IsGet", item, false);
        mark(g, "HavePlayedGetEvent", item, false);
        // (a button names an item by the end of its name: "Bow", "Bomb", "SlingShot")
        let short = item.rsplit('_').next().unwrap_or(item);
        for button in travel::ITEM_BUTTONS.map(|b| hash(b.as_bytes())) {
            if mgr.number(FlagKind::Enum, button) == Some(i64::from(hash(short.as_bytes()))) {
                write(g, mgr, &Write::Enum { hash: button, value: hash(b"Empty") });
            }
        }
    }
    if due.strength {
        let best = STRENGTH.iter().find(|(s, _)| travel::item_count(g, s).is_some_and(|n| n > 0));
        let (grade, value) = (hash(b"PlayerStatus.LiftGrade"), hash(best.map_or("None", |(_, v)| v).as_bytes()));
        if mgr.number(FlagKind::Enum, grade).is_some_and(|now| now != i64::from(value)) {
            write(g, mgr, &Write::Enum { hash: grade, value });
        }
    }
    let mut then = Tidy { data: mgr, took: vec![], gave: vec![], last: vec![], strength: false, wait: TIDY_UPDATES };
    for Last { sizes, with } in &due.last {
        let ammo = ammo_of(sizes);
        let weapons = travel::WEAPON_AMMO.iter().filter(|(_, a)| ammo.contains(a)).map(|(w, _)| *w);
        let kept = sizes.get(1..).unwrap_or_default().iter().map(String::as_str).chain(weapons);
        // (one that cannot be read counts as held)
        if kept.collect::<Vec<_>>().iter().any(|i| travel::item_count(g, i) != Some(0)) {
            continue;
        }
        for a in &ammo {
            if let Some(n) = travel::pouch_count(g, a).filter(|&n| n > 0) {
                let _ = travel::pouch_add(g, a, -n);
            }
        }
        for item in sizes.first().into_iter().chain(with).cloned().collect::<Vec<_>>() {
            if had(g, &item, false) {
                then.strength |= STRENGTH.iter().any(|(s, _)| *s == item);
                then.took.push(item);
            }
        }
        then.took.extend(ammo.into_iter().map(str::to_owned));
    }
    // (what that leaves, once the game has made it; an edit waiting comes first, and its own takes this with it)
    if !then.took.is_empty() {
        *lock(&TIDY) = Some(then);
    }
    if due.took.iter().any(|t| MAGIC.contains(&t.as_str())) && MAGIC.iter().all(|m| gone(g, mgr, m)) {
        for meter in ["PlayerStatus.MP", "PlayerStatus.MPMax"] {
            write(g, mgr, &Write::IntTo { hash: hash(meter.as_bytes()), value: 0 });
        }
    }
}

/// Why an edit waiting as a save or a map loads is not made.
pub const LOADED: &str = "a save or a map was loaded before it could be";

/// Edit `edit` made, or none of it: `untaken` given the indices of its gifts the game did not take.
fn apply(g: &mut GuestCtx<'_>, edit: &Edit, untaken: &mut Vec<usize>) -> Outcome {
    let Some(mgr) = GameData::current().filter(|&m| m == edit.data) else {
        return Outcome::Refused("the save it was made for is no longer played".into());
    };
    if crate::state::loading(mgr) == Some(true) {
        return Outcome::Refused(LOADED.into());
    }
    // (a playback could not make it again, and one made beside a playback would part it from its recording)
    if host_sys::movie::active() {
        return Outcome::Refused("an input recording is being made or played".into());
    }
    // (every item a gift names readable now: else nothing is made, flags included)
    let unreadable = edit.gifts.iter().flat_map(|x| names(&x.gift)).find(|n| travel::item_count(g, n).is_none());
    if let Some(n) = unreadable {
        return Outcome::Refused(format!("the inventory cannot be read now ({n})"));
    }
    // (and every gift possible as the inventory is now)
    if let Some(why) = edit.gifts.iter().find_map(|x| impossible(mgr, &x.gift)) {
        return Outcome::Refused(why);
    }
    // (and every flag there to write and its setter in this build, before anything is changed: one that cannot be would
    // leave those before it in the save)
    if let Some(w) = edit.writes.iter().find(|w| !writable(mgr, w)) {
        return Outcome::Refused(format!("a flag is not in this save ({:016x})", w.target().1));
    }
    // (the gifts first, each tried: none taken, nothing is written)
    untaken.extend(edit.gifts.iter().enumerate().filter(|(_, x)| !give(g, mgr, &x.gift)).map(|(i, _)| i));
    // (the last of an upgrade is no gift of its own: it is looked at later)
    let asked = edit.gifts.iter().filter(|x| !matches!(x.gift, Gift::Last { .. })).count();
    if !untaken.is_empty() && untaken.len() == asked {
        return Outcome::Refused("the game did not take what goes with it".into());
    }
    // (a switch never turns without what it stands for: one whose gift was not taken stays, the rest of a part is made)
    let stays = |w: &Write| untaken.iter().any(|&i| edit.gifts[i].of.contains(&w.target()));
    // (a call the game's setter still refuses: told as missed, as what went before it is made)
    let unwritten = edit.writes.iter().filter(|w| !stays(w) && !write(g, mgr, w)).count();
    if edit.gifts.is_empty() && unwritten > 0 && unwritten == edit.writes.len() {
        return Outcome::Refused("the game took none of its flags".into());
    }
    Outcome::Applied { missed: u32::try_from(untaken.len() + unwritten).unwrap_or(u32::MAX) }
}

/// Why gift `gift` cannot be made on the inventory as it is now, `None` when it can: what the game would refuse, found
/// before anything is changed.
fn impossible(mgr: GameData, gift: &Gift) -> Option<String> {
    let adder = || Location::flags_addInt.func().is_some();
    match gift {
        Gift::Count { item, delta } if item == travel::BOTTLE_ITEM => {
            let b = travel::Bottles::read(mgr)?;
            if *delta < 0 && b.empty() < -delta {
                return Some("it takes back an empty bottle, and Link has none empty: empty one first".into());
            }
            (b.free() < *delta).then(|| "Link has no room for another bottle".into())
        }
        Gift::Count { item, .. } if item == travel::RUPEE_ITEM => {
            (!adder()).then(|| "this build cannot change the rupees".into())
        }
        Gift::HeartPieces(_) => {
            let life = crate::player::actor().and_then(crate::actors::max_life_now);
            (life.is_none() || !adder()).then(|| "Link's hearts cannot be read now".into())
        }
        Gift::Dungeon { item, .. } => {
            (crate::items::dungeon_known(item) != Some(true)).then(|| format!("this save has no {item}"))
        }
        Gift::Have { .. } | Gift::Count { .. } | Gift::Upgrade { .. } | Gift::Line { .. } | Gift::Last { .. } => None,
    }
}

/// The items gift `g` reads (a dungeon item is a flag: none).
fn names(g: &Gift) -> Vec<&str> {
    match g {
        Gift::Have { item, .. } | Gift::Count { item, .. } => vec![item.as_str()],
        Gift::Upgrade { sizes, .. } => sizes.iter().map(String::as_str).collect(),
        Gift::Line { item, sizes, .. } => {
            let bags = sizes.iter().map(String::as_str).filter(|s| s != item);
            std::iter::once(item.as_str()).chain(bags).chain(ammo_of(sizes)).collect()
        }
        Gift::HeartPieces(_) => vec![PIECE],
        Gift::Dungeon { .. } | Gift::Last { .. } => Vec::new(),
    }
}

/// Whether `w` can be made now: its flag in the save being played, and the game's setter for its kind in this build.
fn writable(mgr: GameData, w: &Write) -> bool {
    match *w {
        Write::Bool { hash, .. } => mgr.bool(hash).is_some() && Location::flags_setBool.func().is_some(),
        Write::Enum { hash, .. } => {
            mgr.number(FlagKind::Enum, hash).is_some() && Location::flags_setEnum.func().is_some()
        }
        Write::IntTo { hash, .. } => {
            mgr.number(FlagKind::Int, hash).is_some() && Location::flags_addInt.func().is_some()
        }
        Write::Bool64 { key, .. } => mgr.bool64(key, &mut Bool64Cursor::default()).is_some(),
    }
}

fn write(g: &mut GuestCtx<'_>, mgr: GameData, w: &Write) -> bool {
    match *w {
        Write::Bool { hash, on } => note_edit(Edited::Switch(hash), on),
        Write::Bool64 { key, on } => note_edit(Edited::Place(key), on),
        Write::Enum { .. } | Write::IntTo { .. } => {}
    }
    match *w {
        Write::Bool { hash, on } => mgr.set_bool_queued(g, hash, on).is_ok(),
        Write::Enum { hash, value } => mgr.set_enum_queued(g, hash, value).is_ok(),
        Write::IntTo { hash, value } => mgr
            .number(FlagKind::Int, hash)
            .is_some_and(|n| int_parts(i64::from(value) - n).all(|d| mgr.add_int_queued(g, hash, d).is_ok())),
        Write::Bool64 { key, on } => mgr.set_bool64(key, on, &mut Bool64Cursor::default()).is_ok(),
    }
}

/// The size an upgrade goes to: from `level` (0 none, else the biggest held's place plus 1) by `steps`, within its
/// `sizes`.
#[must_use]
pub fn upgrade_level(level: usize, sizes: usize, steps: i32) -> usize {
    let to = i64::try_from(level).unwrap_or(0) + i64::from(steps);
    usize::try_from(to.clamp(0, i64::try_from(sizes).unwrap_or(0))).unwrap_or(0)
}

/// Pieces of heart moved by `n` from `held` (0 to 3) with most life `most` (in quarters): the change of the pieces
/// held and of the most life. Four pieces make a heart; one taken from none takes a heart back and leaves three; the
/// most life never goes below the 3 hearts Link starts with, nor above the 20 he can have (the pieces then go to none).
#[must_use]
pub fn heart_move(held: i32, most: i64, n: i32) -> (i32, i64) {
    let total = held.saturating_add(n);
    let (mut hearts, mut left) = (total.div_euclid(4), total.rem_euclid(4));
    let floor = -i32::try_from((most - 12).max(0) / 4).unwrap_or(i32::MAX);
    let room = i32::try_from((LIFE_MOST - most).max(0) / 4).unwrap_or(i32::MAX);
    if hearts < floor {
        (hearts, left) = (floor, 0);
    } else if hearts > room {
        (hearts, left) = (room, 0);
    }
    (left - held, i64::from(hearts) * 4)
}

/// Whether an edit changed Link's most life since the last take: his heart gauge, which draws what it holds, is to take
/// it ([`crate::heart_gauge::refresh`], on the main thread).
static HEARTS: AtomicBool = AtomicBool::new(false);

/// Whether an edit changed Link's most life since the last call.
pub fn take_hearts() -> bool {
    HEARTS.swap(false, Ordering::Relaxed)
}

/// Link's most life `by` quarters more (fewer when negative), in his life component and the flag, both or neither: the
/// game copies the component into the flag each frame, so a write of the flag alone is put back. His life is lowered to
/// it when it was above. Whether it was made.
fn most_life_by(caller: &mut impl crate::call::Caller, mgr: GameData, link: u64, by: i32) -> bool {
    use crate::actors::{life_now, max_life_now, set_life, set_max_life};
    let Some(was) = max_life_now(link) else { return false };
    let to = was + by;
    if !set_max_life(link, to) {
        return false;
    }
    if mgr.add_int_queued(caller, crate::layout::travel::PLAYER_MAX_LIFE, by).is_err() {
        set_max_life(link, was);
        return false;
    }
    if life_now(link).is_some_and(|life| life > to) {
        set_life(link, to);
    }
    HEARTS.store(true, Ordering::Relaxed);
    true
}

/// Inventory item `name` had (or not), as the Inventory pages make it: whether the game took it, one as wanted already so.
fn had(g: &mut GuestCtx<'_>, name: &str, have: bool) -> bool {
    let op = if have { crate::debug::INVENTORY_UNLOCK } else { crate::debug::INVENTORY_RELOCK };
    let place = travel::INVENTORY_ITEMS.iter().position(|n| *n == name);
    place.is_some_and(|i| crate::debug::inventory_edit(g, i, op))
}

/// Gift `gift` made: whether the game took it (one already as wanted counts as made).
fn give(g: &mut GuestCtx<'_>, mgr: GameData, gift: &Gift) -> bool {
    let held = |g: &mut GuestCtx<'_>, name: &str| travel::item_count(g, name).is_some_and(|c| c > 0);
    match gift {
        Gift::Have { item, have } => had(g, item, *have),
        Gift::Count { item, delta } => count(g, mgr, item, *delta),
        Gift::Upgrade { sizes, steps } => {
            let top = sizes.iter().rposition(|s| held(g, s));
            let level = top.map_or(0, |t| t + 1);
            let to = upgrade_level(level, sizes.len(), *steps);
            if to > level {
                // (the size wanted alone, as the Inventory's tiered rows give it)
                had(g, &sizes[to - 1], true)
            } else {
                // (each tried, whatever came of the one before; then the size it goes to, which Link may never have held:
                // a bigger one given alone)
                let left = sizes.iter().skip(to).filter(|s| !had(g, s, false)).count();
                left == 0 && (to == 0 || had(g, &sizes[to - 1], true))
            }
        }
        Gift::Line { item, sizes, size: 0 } => {
            // (the ammunition first, as the game cuts it to what the bags hold as they go; one it does not take is gone
            // with them, so it is no reason to leave the switch)
            for ammo in ammo_of(sizes) {
                if let Some(n) = travel::pouch_count(g, ammo).filter(|&n| n > 0) {
                    let _ = travel::pouch_add(g, ammo, -n);
                }
            }
            // (each tried, whatever came of the one before)
            let bags = sizes.iter().rev().filter(|s| *s != item);
            let left = bags.chain([item]).filter(|s| !had(g, s, false)).count();
            left == 0
        }
        Gift::Line { item, sizes, size } => {
            // (a weapon with none of its bags held brings the smallest: `travel::pouch_add`)
            let brings = !sizes.contains(item) && !held(g, item) && !sizes.iter().any(|s| held(g, s));
            let bags = sizes.iter().take(*size).skip(usize::from(brings)).filter(|s| *s != item);
            // (each a content of its own, as in play: the bigger ones beside the first)
            let left = std::iter::once(item).chain(bags).filter(|s| !had(g, s, true)).count();
            left == 0
        }
        Gift::HeartPieces(n) => {
            let Some(have) = travel::pouch_count(g, PIECE) else { return false };
            let Some(link) = crate::player::actor() else { return false };
            let Some(most) = crate::actors::max_life_now(link) else { return false };
            let (pieces, life) = heart_move(have, i64::from(most), *n);
            let Ok(life) = i32::try_from(life) else { return false };
            // (the pouch first: the one of the two the game can refuse, and then no heart comes or goes; the pieces put
            // back when the life is not)
            if pieces != 0 && !crate::items::pouch_took(travel::pouch_add(g, PIECE, pieces)) {
                return false;
            }
            let lived = life == 0 || most_life_by(g, mgr, link, life);
            if !lived && pieces != 0 {
                let _ = travel::pouch_add(g, PIECE, -pieces);
            }
            lived
        }
        Gift::Dungeon { item, delta } => crate::items::dungeon_move(item, *delta).is_some_and(|r| r.is_ok()),
        // (later: [`tidy`])
        Gift::Last { .. } => true,
    }
}

/// A counted item moved by `delta` at once: the rupees through the game's Int adder within the wallet, bottles taken
/// from their slots, the rest through the pouch (an add of ammunition gives its bag first; a removal is cut to what is
/// held, so of none it is made already: the arrows were shot). Whether the game took it: for bottles, as many as asked
/// (one with something in it stays).
fn count(g: &mut GuestCtx<'_>, mgr: GameData, item: &str, delta: i32) -> bool {
    if delta == 0 {
        return true;
    }
    if item == travel::RUPEE_ITEM {
        let (Some(cap), Some(have)) = (travel::rupee_cap(), travel::rupee_balance()) else { return false };
        let to = (have + delta).clamp(0, cap);
        return to == have || mgr.add_int_queued(g, crate::layout::player::FLAG_RUPEES, to - have).is_ok();
    }
    if item == travel::BOTTLE_ITEM && delta < 0 {
        // (the slots: the game's pouch can't take a bottle away)
        return travel::bottles_remove(g, -delta) == Some(-delta);
    }
    if delta < 0 && travel::pouch_count(g, item) == Some(0) {
        return true;
    }
    crate::items::pouch_took(travel::pouch_add(g, item, delta))
}

/// The edits waiting, as a test of what asks them looks at them: each one's flags, and its gifts with their flags.
#[cfg(any(test, feature = "fake"))]
#[must_use]
pub fn queued() -> Vec<(Vec<Write>, Vec<Given>)> {
    lock(&WAITING).iter().map(|e| (e.writes.clone(), e.gifts.clone())).collect()
}

/// The next edit waiting made as at Link's update, for the tests of what asks them.
#[cfg(any(test, feature = "fake"))]
pub fn make_next() {
    let mut raw = guest::Ctx::zeroed();
    raw.x[31] = 0x8400_8000;
    apply_next(&mut GuestCtx::new(&mut raw));
}

/// An edit made at once (Link's update), as [`apply_next`] makes the next one waiting.
#[cfg(test)]
pub(crate) fn made(data: GameData, writes: Vec<Write>, gifts: Vec<Gift>) -> Outcome {
    made_of(data, writes, gifts.into_iter().map(Given::from).collect())
}

/// [`made`], its gifts with the flags that stand for them.
#[cfg(test)]
fn made_of(data: GameData, writes: Vec<Write>, gifts: Vec<Given>) -> Outcome {
    let mut raw = guest::Ctx::zeroed();
    raw.x[31] = 0x8400_8000;
    apply(&mut GuestCtx::new(&mut raw), &Edit { id: 1, data, writes, gifts, after: Vec::new() }, &mut Vec::new())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::layout::flags as layout;
    use host_sys::fake;
    use std::cell::RefCell;
    use std::rc::Rc;

    const MGR: u64 = 0x8000_0000;
    const FORTY: u64 = 0x4040_4040_4040_4040;

    /// What the game's setters were asked: (setter, value, hash), in order.
    type Asked = Rc<RefCell<Vec<(&'static str, u64, u64)>>>;

    /// A save with one Bool, one Int at 5 and one 64-bit placement, and the game's setters, which note what they are
    /// asked; `refuse` a setter this build has not.
    fn game(refuse: Option<Location>) -> (GameData, u32, u32, Asked) {
        const HOLDERS: u64 = 0x8001_0000;
        const B64: u64 = 0x8002_0000;
        fake::reset();
        crate::locations::fake::reset();
        for at in [MGR, HOLDERS, B64] {
            fake::map(at, 0x2000);
        }
        fake::map(0x8400_0000, 0x1_0000);
        fake::write_u64(HOLDERS, HOLDERS + 0x100);
        fake::write_u64(HOLDERS + 0x100, MGR);
        crate::locations::fake::set(Location::flags_manager, HOLDERS);
        let (flag, count) = (hash(b"A_Door"), hash(b"A_Count"));
        for (kind, h, table, entries, value) in
            [(FlagKind::Bool, flag, 0x8003_0000, 0x8004_0000, 0), (FlagKind::Int, count, 0x8005_0000, 0x8006_0000, 5)]
        {
            fake::map(table, 0x1000);
            fake::map(entries, 0x1000);
            let c = kind.container();
            fake::write_u32(MGR + c.at + 8, 1);
            fake::write_u64(MGR + c.at + 16, entries);
            fake::write_u64(MGR + c.at + 24, table);
            fake::write_u32(MGR + c.at + 36, 4);
            fake::write_u32(table + u64::from(h % 4) * 8, h);
            fake::write(entries + c.value, &[value]);
        }
        fake::write_u32(MGR + layout::BOOL64_AT, 1);
        fake::write_u64(MGR + layout::BOOL64_AT + 8, B64);
        fake::write_u64(B64, FORTY);
        let asked = Rc::new(RefCell::new(Vec::new()));
        for (at, f, name) in [
            (Location::flags_setBool, 0x8007_0000, "bool"),
            (Location::flags_setEnum, 0x8007_1000, "enum"),
            (Location::flags_addInt, 0x8007_2000, "int"),
        ] {
            if Some(at) == refuse {
                continue;
            }
            let asked = Rc::clone(&asked);
            fake::add_function(f, move |a| {
                asked.borrow_mut().push((name, a[1], a[2]));
                host_sys::call::CallResult::default()
            });
            crate::locations::fake::set(at, f);
        }
        (GameData::current().expect("a save"), flag, count, asked)
    }

    #[test]
    fn an_edit_writes_all_its_flags() {
        let (data, flag, count, asked) = game(None);
        let out = made(
            data,
            vec![
                Write::Bool { hash: flag, on: true },
                Write::IntTo { hash: count, value: 8 },
                Write::Bool64 { key: FORTY, on: true },
            ],
            Vec::new(),
        );
        assert_eq!(out, Outcome::Applied { missed: 0 });
        assert_eq!(*asked.borrow(), [("bool", 1, u64::from(flag)), ("int", 3, u64::from(count))]);
        assert_eq!(data.bool64(FORTY, &mut Bool64Cursor::default()), Some(true));
    }

    #[test]
    fn a_count_goes_from_any_32_bit_value_to_any_other() {
        // (BeanBot's F20 on #2421: -1 to i32::MAX is a change of 2^31, past the 32 bits the adder takes, and was refused)
        for (from, to, calls) in
            [(-1, i32::MAX, 2), (i32::MIN, i32::MAX, 3), (i32::MAX, i32::MIN, 2), (0, i32::MIN, 1), (7, 7, 0)]
        {
            let (data, _, count, asked) = game(None);
            put_flags(FlagKind::Int, 0x8016_0000, &[(count, from.cast_unsigned())]);
            let out = made(data, vec![Write::IntTo { hash: count, value: to }], Vec::new());
            assert_eq!(out, Outcome::Applied { missed: 0 }, "{from} to {to}");
            let asked = asked.borrow();
            assert!(asked.iter().all(|&(f, _, h)| f == "int" && h == u64::from(count)), "{asked:x?}");
            // (what the game adds up to, each step within 32 bits)
            let end = asked.iter().try_fold(from, |n, &(_, d, _)| n.checked_add((d as u32).cast_signed()));
            assert_eq!((end, asked.len()), (Some(to), calls), "{from} to {to}: {asked:x?}");
        }
    }

    #[test]
    fn an_edit_with_one_flag_that_cannot_be_written_writes_none() {
        let no_setter = Some(Location::flags_addInt);
        let (_, flag, count, _) = game(None);
        for (refuse, last) in [
            // (a placement the list has not, flags this save has not, a build without the adder)
            (None, Write::Bool64 { key: 0x77, on: true }),
            (None, Write::Bool { hash: 0x77, on: true }),
            (None, Write::Enum { hash: 0x77, value: 1 }),
            (None, Write::IntTo { hash: 0x77, value: 1 }),
            (no_setter, Write::IntTo { hash: count, value: 8 }),
        ] {
            let (data, _, _, asked) = game(refuse);
            let first = [Write::Bool { hash: flag, on: true }, Write::Bool64 { key: FORTY, on: true }];
            let out = made(data, first.into_iter().chain([last.clone()]).collect(), Vec::new());
            assert!(matches!(out, Outcome::Refused(_)), "{last:?}: {out:?}");
            assert!(asked.borrow().is_empty(), "{last:?}: nothing asked of the game before it was refused");
            assert_eq!(data.bool64(FORTY, &mut Bool64Cursor::default()), Some(false), "{last:?}");
        }
    }

    #[test]
    fn an_edit_whose_gift_cannot_be_made_writes_none() {
        // (no pouch here, so nothing but the rupees and songs can be counted; and a key of no dungeon)
        let (data, flag, _, asked) = game(None);
        for gift in [
            Gift::HeartPieces(1),
            Gift::Have { item: "Item_Hookshot".into(), have: true },
            Gift::Dungeon { item: "Item_Dungeon_Nothing".into(), delta: 1 },
        ] {
            let out = made(data, vec![Write::Bool { hash: flag, on: true }], vec![gift]);
            assert!(matches!(out, Outcome::Refused(_)), "{out:?}");
        }
        assert!(asked.borrow().is_empty());
    }

    /// Save `kind`'s flags are `flags` from now on (its table and entries at `at`, 0x2000 bytes).
    fn put_flags(kind: FlagKind, at: u64, flags: &[(u32, u32)]) {
        const SIZE: u32 = 64;
        let (c, entries) = (kind.container(), at + 0x1000);
        fake::map(at, 0x2000);
        fake::write(at, &[0; 0x2000]);
        fake::write_u32(MGR + c.at + 8, flags.len() as u32);
        fake::write_u64(MGR + c.at + 16, entries);
        fake::write_u64(MGR + c.at + 24, at);
        fake::write_u32(MGR + c.at + 36, SIZE);
        for (i, &(h, value)) in flags.iter().enumerate() {
            let free = |slot: u32| fake::read(at + u64::from(slot) * 8, 4) == [0; 4];
            let slot = (0..SIZE).map(|n| (h + n) % SIZE).find(|&slot| free(slot)).expect("room");
            fake::write_u32(at + u64::from(slot) * 8, h);
            fake::write_u32(at + u64::from(slot) * 8 + 4, i as u32);
            let entry = entries + i as u64 * c.stride + c.value;
            if kind == FlagKind::Bool { fake::write(entry, &[value as u8]) } else { fake::write_u32(entry, value) }
        }
    }

    /// [`game`]'s save with five bottle slots (`holds`: what is in each, none: no bottle), a song and the loading flag.
    fn game_with(holds: [Option<&str>; 5], song: bool, loading: bool) -> (GameData, u32, u32, Asked) {
        let (data, flag, count, asked) = game(None);
        let slot = |i: usize, m: &str| {
            hash(format!("PlayerStatus.AssignableItem.BottleInfo.{}.{m}", travel::BOTTLE_SLOTS[i]).as_bytes())
        };
        let mut bools = vec![
            (flag, 0),
            (travel::song_flag(SONG).expect("a song"), u32::from(song)),
            (crate::layout::state::FLAG_LOADING_BANC, u32::from(loading)),
        ];
        bools.extend((0..5).map(|i| (slot(i, "IsValid"), u32::from(holds[i].is_some()))));
        put_flags(FlagKind::Bool, 0x8010_0000, &bools);
        let items: Vec<_> =
            (0..5).map(|i| (slot(i, "BottleItem"), hash(holds[i].unwrap_or("Empty").as_bytes()))).collect();
        put_flags(FlagKind::Enum, 0x8012_0000, &items);
        (data, flag, count, asked)
    }

    const SONG: &str = "Item_Melody_SunSong";

    /// The edits waiting are every test's here: those that queue some take turns.
    static QUEUE: Mutex<()> = Mutex::new(());

    /// The pouch there, with nothing in it and no way to add to it.
    fn empty_pouch() {
        const SLOT: u64 = 0x8014_0000;
        fake::map(SLOT, 0x1000);
        fake::write_u64(SLOT, SLOT + 0x100);
        crate::locations::fake::set(Location::items_pouchManager, SLOT);
        fake::add_function(0x8e00_0000, |_| host_sys::call::CallResult::default());
        crate::locations::fake::set(Location::items_pouchCount, 0x8e00_0000);
    }

    #[test]
    fn a_bottle_with_something_in_it_is_not_taken_back_and_its_switch_stays() {
        let back = || vec![Gift::Count { item: travel::BOTTLE_ITEM.into(), delta: -1 }];
        let (data, flag, _, asked) = game_with([Some("Fish"), None, None, None, None], false, false);
        let out = made(data, vec![Write::Bool { hash: flag, on: false }], back());
        assert!(matches!(&out, Outcome::Refused(why) if why.contains("empty one first")), "{out:?}");
        assert!(asked.borrow().is_empty(), "its chest is not shut with the bottle kept");
        let (data, flag, _, asked) = game_with([Some("Fish"), Some("Empty"), None, None, None], false, false);
        assert_eq!(made(data, vec![Write::Bool { hash: flag, on: false }], back()), Outcome::Applied { missed: 0 });
        assert_eq!(asked.borrow().last(), Some(&("bool", 0, u64::from(flag))), "the bottle first, then its switch");
        assert!(asked.borrow().len() > 1);
        let (data, flag, _, asked) = game_with([Some("Fish"); 5], false, false);
        let sixth = vec![Gift::Count { item: travel::BOTTLE_ITEM.into(), delta: 1 }];
        let out = made(data, vec![Write::Bool { hash: flag, on: true }], sixth);
        assert!(matches!(out, Outcome::Refused(_)) && asked.borrow().is_empty(), "no slot for it");
    }

    #[test]
    fn a_gift_the_game_refuses_leaves_its_switch_and_one_of_two_is_missed() {
        let song = || Gift::Have { item: SONG.into(), have: true };
        // (the pouch counts none and takes none: no adder here)
        let seeds = || Gift::Count { item: "Item_DekuSeed".into(), delta: 5 };
        let none = [None; 5];
        let (data, flag, _, asked) = game_with(none, false, false);
        assert_eq!(
            made(data, vec![Write::Bool { hash: flag, on: true }], vec![song()]),
            Outcome::Applied { missed: 0 }
        );
        assert_eq!(asked.borrow().len(), 2, "the song and the switch");
        let (data, flag, _, asked) = game_with(none, false, false);
        empty_pouch();
        let out = made(data, vec![Write::Bool { hash: flag, on: true }], vec![seeds()]);
        assert!(matches!(out, Outcome::Refused(_)) && asked.borrow().is_empty(), "{out:?}: the switch stays");
        let out = made(data, vec![Write::Bool { hash: flag, on: true }], vec![song(), seeds()]);
        assert_eq!(out, Outcome::Applied { missed: 1 }, "a whole part: the rest is made, what was not is told");
    }

    #[test]
    fn a_parts_switch_whose_gift_is_not_taken_stays_and_the_others_turn() {
        let (data, flag, _, asked) = game_with([None; 5], false, false);
        empty_pouch();
        // (the song is learned, the seeds refused: the door's switch stands for the seeds, the placement's for the song)
        let (door, placed) = (Write::Bool { hash: flag, on: true }, Write::Bool64 { key: FORTY, on: true });
        let gifts = vec![
            Given { gift: Gift::Count { item: "Item_DekuSeed".into(), delta: 5 }, of: vec![door.target()] },
            Given { gift: Gift::Have { item: SONG.into(), have: true }, of: vec![placed.target()] },
        ];
        assert_eq!(made_of(data, vec![door, placed], gifts), Outcome::Applied { missed: 1 });
        let song = travel::song_flag(SONG).expect("a song");
        assert_eq!(*asked.borrow(), [("bool", 1, u64::from(song))], "the door's switch is not set without its seeds");
        assert_eq!(data.bool64(FORTY, &mut Bool64Cursor::default()), Some(true), "the rest of the part is made");
    }

    #[test]
    fn an_edit_planned_on_one_not_made_is_not_made() {
        let _one = lock(&QUEUE);
        let bottle = |delta| vec![Given::from(Gift::Count { item: travel::BOTTLE_ITEM.into(), delta })];
        let next = |id: u64| {
            make_next();
            take_outcomes().into_iter().find(|(i, _)| *i == id).expect("its outcome").1
        };
        // (five empty bottles: a sixth is refused, and picking it back must not take one of the five)
        let (data, flag, _, asked) = game_with([Some("Empty"); 5], false, false);
        let set = |on| vec![Write::Bool { hash: flag, on }];
        let sixth = queue(data, set(true), bottle(1), Vec::new()).expect("queued");
        let back = queue(data, set(false), bottle(-1), vec![sixth]).expect("queued");
        let again = queue(data, set(true), Vec::new(), vec![back]).expect("queued");
        let why = "Link has no room for another bottle";
        assert_eq!(next(sixth), Outcome::Refused(why.into()));
        for id in [back, again] {
            assert_eq!(next(id), Outcome::Refused(format!("{FOLLOWS}{why}")), "the first one's reason, once");
        }
        assert!(asked.borrow().is_empty(), "no bottle taken, no switch turned");
        // (one that follows none, and one that follows an edit made, are made)
        let alone = queue(data, set(false), bottle(-1), Vec::new()).expect("queued");
        let after = queue(data, set(true), Vec::new(), vec![alone]).expect("queued");
        assert_eq!([next(alone), next(after)], [const { Outcome::Applied { missed: 0 } }; 2]);
    }

    #[test]
    fn an_edit_planned_on_one_made_in_part_or_dropped_is_not_made() {
        let _one = lock(&QUEUE);
        let next = |id: u64| {
            make_next();
            take_outcomes().into_iter().find(|(i, _)| *i == id).expect("its outcome").1
        };
        let (data, flag, _, asked) = game_with([None; 5], false, false);
        empty_pouch();
        let set = |on| vec![Write::Bool { hash: flag, on }];
        let gifts = vec![
            Gift::Have { item: SONG.into(), have: true }.into(),
            Gift::Count { item: "Item_DekuSeed".into(), delta: 5 }.into(),
        ];
        let part = queue(data, Vec::new(), gifts, Vec::new()).expect("queued");
        let after = queue(data, set(true), Vec::new(), vec![part]).expect("queued");
        assert_eq!(next(part), Outcome::Applied { missed: 1 });
        assert_eq!(next(after), Outcome::Refused(format!("{FOLLOWS}the game did not take all of it")));
        assert_eq!(asked.borrow().len(), 1, "the song alone");
        let dropped = queue(data, set(true), Vec::new(), Vec::new()).expect("queued");
        drop_all(LOADED);
        let after = queue(data, set(false), Vec::new(), vec![dropped]).expect("queued");
        assert_eq!(next(after), Outcome::Refused(format!("{FOLLOWS}{LOADED}")));
    }

    #[test]
    fn a_chest_whose_ammunition_is_used_up_can_still_be_shut() {
        let (data, flag, _, asked) = game_with([None; 5], false, false);
        empty_pouch();
        let back = vec![Gift::Count { item: "Item_DekuSeed".into(), delta: -5 }];
        let out = made(data, vec![Write::Bool { hash: flag, on: false }], back);
        assert_eq!(out, Outcome::Applied { missed: 0 }, "none left to take back");
        assert_eq!(*asked.borrow(), [("bool", 0, u64::from(flag))]);
    }

    #[test]
    fn nothing_is_made_while_a_map_loads_or_an_input_recording_runs() {
        let (data, flag, _, asked) = game_with([None; 5], false, true);
        let one = || vec![Write::Bool { hash: flag, on: true }];
        assert_eq!(made(data, one(), Vec::new()), Outcome::Refused(LOADED.into()));
        let (data, ..) = game_with([None; 5], false, false);
        fake::set_movie(fake::MovieState { active: true, ..Default::default() });
        let out = made(data, one(), Vec::new());
        assert!(matches!(&out, Outcome::Refused(why) if why.contains("recording")), "{out:?}");
        fake::set_movie(fake::MovieState::default());
        assert!(asked.borrow().is_empty());
    }

    #[test]
    fn gifts_of_one_item_are_made_once() {
        let gifts = vec![
            Gift::HeartPieces(1),
            Gift::Have { item: "Item_Bow".into(), have: true },
            Gift::Count { item: "Item_Bottle".into(), delta: 1 },
            Gift::HeartPieces(1),
            Gift::Count { item: "Item_Bottle".into(), delta: 1 },
            Gift::Have { item: "Item_Bow".into(), have: false },
            Gift::Upgrade { sizes: vec!["A".into(), "B".into()], steps: 1 },
            Gift::Upgrade { sizes: vec!["A".into(), "B".into()], steps: -1 },
        ];
        let m = merged(gifts.into_iter().zip(0..).map(|(gift, i)| Given { gift, of: vec![Target(3, i)] }).collect());
        assert_eq!(m[0].of, [Target(3, 0), Target(3, 3)], "the flags of both pieces");
        assert_eq!(
            m.into_iter().map(|x| x.gift).collect::<Vec<_>>(),
            vec![
                Gift::HeartPieces(2),
                Gift::Have { item: "Item_Bow".into(), have: false },
                Gift::Count { item: "Item_Bottle".into(), delta: 2 },
            ],
            "summed, the last say kept, what adds to nothing left out"
        );
    }

    #[test]
    fn a_flag_written_twice_keeps_its_last_value() {
        let w = last_writes(vec![
            Write::Bool { hash: 1, on: true },
            Write::IntTo { hash: 1, value: 3 },
            Write::Bool { hash: 1, on: false },
            Write::IntTo { hash: 1, value: 2 },
        ]);
        assert_eq!(
            w,
            vec![Write::Bool { hash: 1, on: false }, Write::IntTo { hash: 1, value: 2 }],
            "a Bool and an Int apart"
        );
    }

    #[test]
    fn pieces_of_heart_make_hearts_and_never_take_the_first_three() {
        assert_eq!(heart_move(3, 12, 1), (-3, 4), "a fourth makes a heart");
        assert_eq!(heart_move(1, 12, 1), (1, 0));
        assert_eq!(heart_move(0, 16, -1), (3, -4), "one from none takes a heart back, leaves three");
        assert_eq!(heart_move(0, 12, -1), (0, 0), "never below three hearts");
        assert_eq!(heart_move(2, 12, -1), (-1, 0));
        assert_eq!(heart_move(2, 12, 7), (-1, 8), "nine pieces: two hearts and one over");
        assert_eq!(heart_move(1, 20, -10), (-1, -8), "two hearts back of the two over three, the pieces gone");
        assert_eq!(heart_move(3, 80, 1), (-3, 0), "twenty hearts: no more");
        assert_eq!(heart_move(0, 80, 1), (1, 0), "a loose piece still held");
        assert_eq!(heart_move(3, 76, 5), (-3, 4), "to twenty, the rest gone");
    }

    #[test]
    fn a_heart_is_links_in_his_life_component_and_the_flag_or_in_neither() {
        use crate::actors::testing::{actor, put_actor, put_life, world};
        use crate::actors::{life_now, max_life_now};
        const ADDER: u64 = 0x8e00_7000;
        let data = GameData::at(MGR);
        let own = &mut crate::call::OwnThread;
        world();
        fake::set_own_sp(Some(0x8400_8000));
        put_actor(1, 1);
        put_life(1, "Player", 12, 12);
        take_hearts();
        // (no adder in this build: the component put back)
        assert!(!most_life_by(own, data, actor(1), 4));
        assert_eq!(max_life_now(actor(1)), Some(12));
        assert!(!take_hearts());
        let asked = Asked::default();
        let to = Rc::clone(&asked);
        fake::add_function(ADDER, move |a| {
            to.borrow_mut().push(("int", a[1], a[2]));
            host_sys::call::CallResult::default()
        });
        crate::locations::fake::set(Location::flags_addInt, ADDER);
        assert!(most_life_by(own, data, actor(1), 4));
        assert_eq!(
            (max_life_now(actor(1)), life_now(actor(1))),
            (Some(16), Some(12)),
            "a heart more, his life as it was"
        );
        assert_eq!(*asked.borrow(), [("int", 4, u64::from(crate::layout::travel::PLAYER_MAX_LIFE))]);
        assert!(take_hearts() && !take_hearts(), "his heart gauge told once");
        // (full, then a heart taken back: his life no higher than his hearts)
        put_life(1, "Player", 16, 16);
        assert!(most_life_by(own, data, actor(1), -4));
        assert_eq!((max_life_now(actor(1)), life_now(actor(1))), (Some(12), Some(12)));
        assert!(!most_life_by(own, data, actor(2), 4), "no life component: nothing written");
    }

    /// A pouch as the game keeps it: what it holds, and the changes asked since it last ran, which it makes after the
    /// call that asks for them ([`Pouch::run`]). A bag is had once, and ammunition is cut to what the biggest holds.
    struct Pouch {
        held: Rc<RefCell<std::collections::BTreeMap<String, i32>>>,
        asked: Rc<RefCell<Vec<(String, i32)>>>,
    }

    impl Pouch {
        /// One holding `held`, beside the fake game made already.
        fn with(held: &[(&str, i32)]) -> Self {
            use crate::layout::items as at;
            let held: std::collections::BTreeMap<_, _> = held.iter().map(|&(n, c)| (n.to_owned(), c)).collect();
            let (held, asked) = (Rc::new(RefCell::new(held)), Rc::<RefCell<Vec<_>>>::default());
            let (count, to) = (Rc::clone(&held), Rc::clone(&asked));
            crate::items::tests::fake_pouch_here(
                move |name| count.borrow().get(name).copied().unwrap_or(0),
                move |event| {
                    let b = fake::read(event + at::EVENT_NAME, at::POUCH_NAME_MAX);
                    let n = b.iter().position(|&c| c == 0).unwrap_or(b.len());
                    let delta = at::EVENT_DELTA.read(event).expect("a count").cast_signed();
                    to.borrow_mut().push((String::from_utf8_lossy(&b[..n]).into_owned(), delta));
                },
            );
            Self { held, asked }
        }

        /// The game's own update: the changes asked made, each once, and told.
        fn run(&self) -> Vec<(String, i32)> {
            let asked = self.asked.take();
            let mut held = self.held.borrow_mut();
            for (name, delta) in &asked {
                let n = held.entry(name.clone()).or_default();
                assert!(*n + delta >= 0, "{name} {delta} with {n} held: the game refuses it");
                *n += delta;
                assert!(*n <= 1 || travel::bags_of(name).is_some_and(|b| !b.contains(&name.as_str())), "two {name}");
            }
            for (ammo, bags) in travel::AMMO_BAGS {
                let most = bags.iter().rposition(|b| held.get(*b).is_some_and(|&n| n > 0)).map_or(0, |i| 20 + 10 * i);
                if let Some(n) = held.get_mut(*ammo) {
                    *n = (*n).min(most as i32);
                }
            }
            held.retain(|_, n| *n > 0);
            asked
        }

        /// What it holds.
        fn holds(&self) -> Vec<(String, i32)> {
            self.held.borrow().iter().map(|(n, c)| (n.clone(), *c)).collect()
        }
    }

    const QUIVERS: [&str; 3] = ["Item_Quiver_Small", "Item_Quiver_Medium", "Item_Quiver_Large"];
    const BOMB_BAGS: [&str; 3] = ["Item_BombBag_Small", "Item_BombBag_Medium", "Item_BombBag_Large"];
    const BOW: &str = "Weapon_Range_Bow";

    fn line(item: &str, sizes: [&str; 3], size: usize) -> Gift {
        Gift::Line { item: item.into(), sizes: sizes.map(str::to_owned).to_vec(), size }
    }

    fn some(held: &[(&str, i32)]) -> Vec<(String, i32)> {
        held.iter().map(|&(n, c)| (n.to_owned(), c)).collect()
    }

    #[test]
    fn a_bow_taken_back_takes_its_quivers_and_arrows_and_given_again_brings_those_its_prizes_say() {
        let _one = lock(&QUEUE);
        let (data, flag, ..) = game_with([None; 5], false, false);
        let pouch =
            Pouch::with(&[(BOW, 1), (QUIVERS[0], 1), (QUIVERS[1], 1), (QUIVERS[2], 1), ("Item_Arrow_Normal", 30)]);
        let bow = |size| made(data, vec![Write::Bool { hash: flag, on: size > 0 }], vec![line(BOW, QUIVERS, size)]);
        assert_eq!(bow(0), Outcome::Applied { missed: 0 });
        pouch.run();
        assert_eq!(pouch.holds(), [], "nothing of it left");
        assert_eq!(bow(0), Outcome::Applied { missed: 0 }, "none of it had: as wanted already");
        assert_eq!(pouch.run(), []);
        // (its chest alone: the quiver the game brings with it, asked for once)
        assert_eq!(bow(1), Outcome::Applied { missed: 0 });
        assert_eq!(pouch.run(), some(&[(QUIVERS[0], 1), (BOW, 1)]));
        // (and with both prizes ticked: the bigger ones too)
        bow(0);
        pouch.run();
        assert_eq!(bow(3), Outcome::Applied { missed: 0 });
        assert_eq!(pouch.run(), some(&[(QUIVERS[0], 1), (BOW, 1), (QUIVERS[1], 1), (QUIVERS[2], 1)]));
        assert_eq!(bow(3), Outcome::Applied { missed: 0 });
        assert_eq!(pouch.run(), [], "had already: nothing twice");
        // (a bow had with a quiver missing gets it)
        let (data, ..) = game_with([None; 5], false, false);
        let pouch = Pouch::with(&[(BOW, 1)]);
        made(data, Vec::new(), vec![line(BOW, QUIVERS, 1)]);
        assert_eq!(pouch.run(), some(&[(QUIVERS[0], 1)]));
        drop_all("a test's end");
    }

    #[test]
    fn a_bomb_bag_and_its_two_prizes_taken_back_in_any_order_leave_none() {
        let step = |steps| Gift::Upgrade { sizes: BOMB_BAGS.map(str::to_owned).to_vec(), steps };
        let all = [(BOMB_BAGS[0], 1), (BOMB_BAGS[1], 1), (BOMB_BAGS[2], 1), ("Item_Bomb", 40), ("Item_Bombchu", 7)];
        for order in [[0, 1, 2], [1, 0, 2], [1, 2, 0]] {
            let (data, ..) = game_with([None; 5], false, false);
            let pouch = Pouch::with(&all);
            for what in order {
                let gift = if what == 0 { line(BOMB_BAGS[0], BOMB_BAGS, 0) } else { step(-1) };
                assert_eq!(made(data, Vec::new(), vec![gift]), Outcome::Applied { missed: 0 }, "{order:?}");
                pouch.run();
            }
            assert_eq!(pouch.holds(), [], "{order:?}");
        }
    }

    #[test]
    fn a_line_holds_the_other_changes_of_its_upgrade() {
        let quivers = QUIVERS.map(str::to_owned).to_vec();
        let of = |gift, i| Given { gift, of: vec![Target(0, i)] };
        let arrows = || Gift::Count { item: "Item_Arrow_Normal".into(), delta: -30 };
        for back in [false, true] {
            let mut gifts = vec![
                of(Gift::Upgrade { sizes: quivers.clone(), steps: -1 }, 1),
                of(line(BOW, QUIVERS, 0), 2),
                of(arrows(), 3),
                of(Gift::HeartPieces(1), 4),
            ];
            if back {
                gifts.reverse();
            }
            let mut m = merged(gifts);
            m.sort_by_key(|x| matches!(x.gift, Gift::HeartPieces(_)));
            assert_eq!(m.len(), 2, "{m:?}");
            assert_eq!(m[0].gift, line(BOW, QUIVERS, 0));
            assert!((1..4).all(|i| m[0].of.contains(&Target(0, i))), "the switches of them all: {m:?}");
        }
        let given =
            vec![of(line(BOW, QUIVERS, 2), 1), of(Gift::Count { item: "Item_Arrow_Normal".into(), delta: 10 }, 2)];
        assert_eq!(merged(given).len(), 2, "arrows given beside a bow given are more");
    }

    /// [`game_with`]'s save with what the game keeps of the items beside their counts: `marks` (Bools, on), the child's
    /// item button, Link's strength and his magic.
    fn game_kept(marks: &[&str], button: &str, grade: &str) -> (GameData, Asked) {
        let (data, _, _, asked) = game_with([None; 5], false, false);
        let bools: Vec<_> = marks.iter().map(|m| (hash(m.as_bytes()), 1)).collect();
        put_flags(FlagKind::Bool, 0x8018_0000, &bools);
        let enums = [(travel::ITEM_BUTTONS[0], button), ("PlayerStatus.LiftGrade", grade)];
        put_flags(FlagKind::Enum, 0x801a_0000, &enums.map(|(f, v)| (hash(f.as_bytes()), hash(v.as_bytes()))));
        put_flags(
            FlagKind::Int,
            0x8016_0000,
            &["PlayerStatus.MP", "PlayerStatus.MPMax"].map(|f| (hash(f.as_bytes()), 240)),
        );
        (data, asked)
    }

    /// Link's updates until what the last edits left is put right; how many.
    fn updates_until_tidy() -> usize {
        let n = (0..20).take_while(|_| tidying()).map(|_| make_next()).count();
        assert!(n < 20, "never");
        n
    }

    #[test]
    fn what_the_game_keeps_of_an_item_goes_with_it_once_it_is_gone() {
        let _one = lock(&QUEUE);
        let marks = [
            "IsGet.Item_BombBag_Small",
            "IsGet.Item_Bomb",
            "HavePlayedGetEvent.Item_BombBag_Small",
            "IsGet.Item_Hammer",
        ];
        let (data, asked) = game_kept(&marks, "Bomb", "None");
        let pouch = Pouch::with(&[(BOMB_BAGS[0], 1), ("Item_Bomb", 20), ("Item_Hammer", 1)]);
        let back = || vec![Given::from(line(BOMB_BAGS[0], BOMB_BAGS, 0))];
        queue(data, Vec::new(), back(), Vec::new()).expect("queued");
        make_next();
        pouch.run();
        assert!(tidying() && asked.borrow().is_empty(), "not before the game has made the change");
        assert_eq!(updates_until_tidy(), usize::from(TIDY_UPDATES) + 1);
        let h = |f: &str| u64::from(hash(f.as_bytes()));
        let mut got = asked.borrow().clone();
        got.sort_unstable();
        let mut want = vec![
            ("bool", 0, h(marks[0])),
            ("bool", 0, h(marks[1])),
            ("bool", 0, h(marks[2])),
            ("enum", h("Empty"), h(travel::ITEM_BUTTONS[0])),
        ];
        want.sort_unstable();
        assert_eq!(got, want, "the bag's and the Bombs' marks and the button; the hammer's stays, as he has it");
        // (one the game did not take, or got again since, keeps its marks)
        let (data, asked) = game_kept(&marks, "Bomb", "None");
        let _pouch = Pouch::with(&[(BOMB_BAGS[0], 1), ("Item_Bomb", 20)]);
        queue(data, Vec::new(), back(), Vec::new()).expect("queued");
        updates_until_tidy_after_one();
        assert!(asked.borrow().is_empty(), "{asked:?}");
        // (nor is another save's touched: a load drops it)
        queue(data, Vec::new(), back(), Vec::new()).expect("queued");
        make_next();
        assert!(tidying());
        drop_all(LOADED);
        assert!(!tidying());
        take_outcomes();
    }

    #[test]
    fn the_last_of_the_bombs_takes_the_bag_that_came_with_them_and_the_bracelet_they_needed() {
        let _one = lock(&QUEUE);
        const BRACELET: &str = "Item_Gauntlet_Goron";
        let last = || Gift::Last { sizes: BOMB_BAGS.map(str::to_owned).to_vec(), with: Some(BRACELET.into()) };
        let bundle = |delta| Gift::Count { item: "Item_Bomb".into(), delta };
        let step = Gift::Upgrade { sizes: BOMB_BAGS.map(str::to_owned).to_vec(), steps: -1 };
        // (each change, run by the game before the next of Link's updates)
        let run = |held: &[(&str, i32)], gifts: Vec<Gift>| {
            let (data, asked) = game_kept(&["IsGet.Item_Bomb", "IsGet.Armor_Child_Gauntlet_Goron"], "Bomb", "Low");
            let pouch = Pouch::with(held);
            queue(data, vec![], gifts.into_iter().map(Given::from).collect(), vec![]).expect("queued");
            for _ in 0..20 {
                make_next();
                pouch.run();
            }
            assert!(!tidying());
            // (each mark once: the fake save keeps it, so what looks again asks again)
            let cleared: std::collections::BTreeSet<_> =
                asked.borrow().iter().filter(|a| a.0 == "bool" && a.1 == 0).map(|a| a.2).collect();
            (pouch.holds(), cleared.len(), asked.borrow().contains(&("enum", h("None"), h("PlayerStatus.LiftGrade"))))
        };
        fn h(f: &str) -> u64 {
            u64::from(hash(f.as_bytes()))
        }
        let all = [(BRACELET, 1), (BOMB_BAGS[0], 1), ("Item_Bomb", 5)];
        assert_eq!(run(&all, vec![bundle(-5), last()]), (vec![], 2, true), "a bundle's five, all he had");
        assert_eq!(run(&all, vec![step, last()]), (vec![], 2, true), "the one bag he had");
        let bag = || line(BOMB_BAGS[0], BOMB_BAGS, 0);
        assert_eq!(run(&all, vec![bag(), last()]), (vec![], 2, true));
        let left = Gift::Last { sizes: BOMB_BAGS.map(str::to_owned).to_vec(), with: None };
        assert_eq!(run(&all, vec![bag(), left]), (some(&[(BRACELET, 1)]), 1, false), "the story gave it: it stays");
        // (the bag brought 20 of its own: they go with it; a bigger bag than comes with a bundle is still his)
        let more = [(BRACELET, 1), (BOMB_BAGS[0], 1), ("Item_Bomb", 20), ("Item_Bombchu", 5)];
        let chus = Gift::Count { item: "Item_Bombchu".into(), delta: -5 };
        assert_eq!(run(&more, vec![chus, last()]), (vec![], 2, true));
        let bigger = [(BRACELET, 1), (BOMB_BAGS[1], 1), ("Item_Bomb", 5)];
        assert_eq!(run(&bigger, vec![bundle(-5), last()]).0, some(&[(BOMB_BAGS[1], 1), (BRACELET, 1)]));
        // (arrows and the quiver of a Bow he has)
        let of = |sizes: [&str; 3]| Gift::Last { sizes: sizes.map(str::to_owned).to_vec(), with: None };
        let arrows = || Gift::Count { item: "Item_Arrow_Normal".into(), delta: -10 };
        let bow = [("Item_Arrow_Normal", 30), (QUIVERS[0], 1), (BOW, 1)];
        let left = [("Item_Arrow_Normal", 20), (QUIVERS[0], 1), (BOW, 1)];
        assert_eq!(run(&bow, vec![arrows(), of(QUIVERS)]).0, some(&left));
        assert_eq!(run(&bow[..2], vec![arrows(), of(QUIVERS)]).0, []);
        // (no sizes: nothing to take)
        assert_eq!(
            run(&all, vec![Gift::Last { sizes: vec![], with: None }]).0,
            some(&all).into_iter().rev().collect::<Vec<_>>()
        );
        take_outcomes();
    }

    #[test]
    fn a_count_that_no_bag_holds_keeps_its_marks_at_none() {
        let _one = lock(&QUEUE);
        // (a business scrub's seed planted in play leaves none and its marks: one ticked and unticked leaves them too)
        const SEED: &str = "Item_ScrubBusinessSeed";
        let marks = [format!("IsGet.{SEED}"), format!("HavePlayedGetEvent.{SEED}")];
        let (data, asked) = game_kept(&marks.each_ref().map(String::as_str), "Empty", "None");
        let pouch = Pouch::with(&[(SEED, 1)]);
        queue(data, vec![], vec![Gift::Count { item: SEED.into(), delta: -1 }.into()], vec![]).expect("queued");
        for _ in 0..10 {
            make_next();
            pouch.run();
        }
        assert_eq!(pouch.holds(), []);
        assert!(asked.borrow().is_empty(), "{asked:?}");
        take_outcomes();
    }

    #[test]
    fn an_upgrade_given_again_before_its_last_is_looked_at_stays() {
        let _one = lock(&QUEUE);
        // (a bundle of Bombs unticked, the last of them, then ticked again at once)
        let sizes = || BOMB_BAGS.map(str::to_owned).to_vec();
        let (data, _) = game_kept(&[], "Bomb", "Low");
        let held = [("Item_Bomb", 5), (BOMB_BAGS[0], 1), ("Item_Gauntlet_Goron", 1)];
        let pouch = Pouch::with(&held);
        let bombs = |delta| Gift::Count { item: "Item_Bomb".into(), delta };
        let last = Gift::Last { sizes: sizes(), with: Some("Item_Gauntlet_Goron".into()) };
        queue(data, vec![], vec![bombs(-5).into(), last.into()], vec![]).expect("queued");
        queue(data, vec![], vec![bombs(5).into()], vec![]).expect("queued");
        for _ in 0..20 {
            make_next();
            pouch.run();
        }
        assert_eq!(pouch.holds(), some(&held));
        // (and twice the last of one upgrade, from two edits, asks once)
        let (data, _) = game_kept(&[], "Bomb", "Low");
        let pouch = Pouch::with(&held);
        for _ in 0..2 {
            let last = Gift::Last { sizes: sizes(), with: Some("Item_Gauntlet_Goron".into()) };
            queue(data, vec![], vec![last.into()], vec![]).expect("queued");
        }
        let mut asked = Vec::new();
        for _ in 0..20 {
            make_next();
            asked.extend(pouch.run());
        }
        asked.sort();
        let want = some(&[("Item_Bomb", -5), (BOMB_BAGS[0], -1), ("Item_Gauntlet_Goron", -1)]);
        assert_eq!(asked, want);
        take_outcomes();
    }

    #[test]
    fn the_last_of_what_a_gift_the_game_did_not_take_stands_for_is_not_put_right() {
        let _one = lock(&QUEUE);
        let (data, _) = game_kept(&[], "Bomb", "Low");
        let (chest, other) = (Write::Bool { hash: 7, on: false }.target(), Write::Bool { hash: 8, on: false }.target());
        let sizes = BOMB_BAGS.map(str::to_owned).to_vec();
        let gifts = vec![
            Given { gift: Gift::Count { item: "Item_Bomb".into(), delta: -5 }, of: vec![chest] },
            Given { gift: Gift::Last { sizes, with: Some("Item_Gauntlet_Goron".into()) }, of: vec![chest] },
            Given { gift: Gift::Have { item: "Item_Hammer".into(), have: false }, of: vec![other] },
            Given { gift: Gift::Have { item: "Item_Gauntlet_Goron".into(), have: true }, of: vec![chest] },
        ];
        let edit = Edit { id: 1, data, writes: vec![], gifts, after: vec![] };
        // (the Bombs not taken: their chest stays open, so the last of them is not put right. The rest goes by what he
        // holds: the Bombs he still has keep their marks, the bracelet the game took beside them is marked got)
        for (untaken, last) in [(&[0][..], 0), (&[][..], 1)] {
            drop_all(LOADED);
            tidy_after(&edit, untaken);
            let t = lock(&TIDY);
            let due = t.as_ref().expect("a tidy");
            assert_eq!(due.took, ["Item_Bomb", "Item_Hammer"], "untaken: {untaken:?}");
            assert_eq!(due.gave, ["Item_Gauntlet_Goron"], "untaken: {untaken:?}");
            assert_eq!(due.last.len(), last, "untaken: {untaken:?}");
        }
        // (then Bombs given by another switch: not taken, they give no bag, and the last of the first still stands)
        let another = Write::Bool { hash: 9, on: false }.target();
        let bombs = Given { gift: Gift::Count { item: "Item_Bomb".into(), delta: 5 }, of: vec![another] };
        let more = Edit { id: 2, data, writes: vec![], gifts: vec![bombs], after: vec![] };
        for (untaken, last) in [(&[0][..], 1), (&[][..], 0)] {
            drop_all(LOADED);
            tidy_after(&edit, &[]);
            tidy_after(&more, untaken);
            assert_eq!(lock(&TIDY).as_ref().expect("a tidy").last.len(), last, "the Bombs untaken: {untaken:?}");
        }
        drop_all(LOADED);
    }

    #[test]
    fn the_debug_tools_turned_off_keep_what_a_made_edit_left_to_put_right() {
        let _one = lock(&QUEUE);
        let marks = ["IsGet.Item_Hammer", "HavePlayedGetEvent.Item_Hammer"];
        let (data, asked) = game_kept(&marks, "Hammer", "None");
        let pouch = Pouch::with(&[("Item_Hammer", 1)]);
        let back = Gift::Have { item: "Item_Hammer".into(), have: false };
        queue(data, vec![], vec![back.into()], vec![]).expect("queued");
        make_next();
        pouch.run();
        // (the edits waiting dropped, as when the Debug tools go off: the one made was told as made)
        crate::debug::clear_queued_actions();
        assert!(tidying());
        updates_until_tidy();
        let h = |f: &str| u64::from(hash(f.as_bytes()));
        let mut got = asked.borrow().clone();
        got.sort_unstable();
        let mut want =
            vec![("bool", 0, h(marks[0])), ("bool", 0, h(marks[1])), ("enum", h("Empty"), h(travel::ITEM_BUTTONS[0]))];
        want.sort_unstable();
        assert_eq!(got, want);
        take_outcomes();
    }

    #[test]
    fn an_item_given_taken_and_given_again_before_it_is_put_right_is_marked_got() {
        let _one = lock(&QUEUE);
        const HAMMER: &str = "Item_Hammer";
        let seen = hash(format!("HavePlayedGetEvent.{HAMMER}").as_bytes());
        let (data, _, _, asked) = game_with([None; 5], false, false);
        put_flags(FlagKind::Bool, 0x8018_0000, &[(seen, 0)]);
        let pouch = Pouch::with(&[]);
        // (a new save's: ticked, unticked and ticked again, each made before what the last left is put right)
        for have in [true, false, true] {
            queue(data, vec![], vec![Gift::Have { item: HAMMER.into(), have }.into()], vec![]).expect("queued");
        }
        for _ in 0..20 {
            make_next();
            pouch.run();
        }
        assert!(!tidying());
        assert_eq!(pouch.holds(), some(&[(HAMMER, 1)]));
        assert!(asked.borrow().contains(&("bool", 1, u64::from(seen))), "{asked:?}");
        take_outcomes();
    }

    #[test]
    fn a_bag_given_back_after_two_were_taken_marks_only_the_one_he_holds() {
        let _one = lock(&QUEUE);
        let marks = |bag: &str| [format!("IsGet.{bag}"), format!("HavePlayedGetEvent.{bag}")];
        let kept: Vec<String> = BOMB_BAGS[1..].iter().flat_map(|b| marks(b)).collect();
        let (data, asked) = game_kept(&kept.iter().map(String::as_str).collect::<Vec<_>>(), "Bomb", "Low");
        let pouch = Pouch::with(&[(BOMB_BAGS[0], 1), (BOMB_BAGS[1], 1), (BOMB_BAGS[2], 1), ("Item_Bomb", 40)]);
        let step = |steps| Gift::Upgrade { sizes: BOMB_BAGS.map(str::to_owned).to_vec(), steps };
        // (each made before what the last left is put right: the big bag and the middle one taken, the middle one given back)
        for steps in [-1, -1, 1] {
            queue(data, vec![], vec![step(steps).into()], vec![]).expect("queued");
        }
        for _ in 0..20 {
            make_next();
            pouch.run();
        }
        assert!(!tidying());
        assert_eq!(
            pouch.holds().iter().filter(|(i, _)| i.starts_with("Item_BombBag")).count(),
            2,
            "{:?}",
            pouch.holds()
        );
        let cleared = |m: &str| asked.borrow().contains(&("bool", 0, u64::from(hash(m.as_bytes()))));
        for [got, seen] in [BOMB_BAGS[1], BOMB_BAGS[2]].map(marks) {
            let big = got.ends_with(BOMB_BAGS[2]);
            assert_eq!((cleared(&got), cleared(&seen)), (big, big), "{got}: cleared only for the bag he has not");
        }
        take_outcomes();
    }

    /// The edit waiting made, then what it left put right.
    fn updates_until_tidy_after_one() {
        make_next();
        updates_until_tidy();
    }

    #[test]
    fn his_strength_is_his_best_gauntlets_and_his_magic_goes_with_the_last_that_uses_it() {
        let _one = lock(&QUEUE);
        let (silver, gold) = ("Armor_Adult_Gauntlet_Silver", "Armor_Adult_Gauntlet_Gold");
        let h = |f: &str| u64::from(hash(f.as_bytes()));
        let grade = |v: &str| ("enum", h(v), h("PlayerStatus.LiftGrade"));
        // (what he has after, what he is as strong as before, what the edit gave or took, and the strength written)
        for (held, before, item, have, want) in [
            (&[][..], "Middle", silver, false, Some("None")),
            (&[(silver, 1)][..], "High", gold, false, Some("Middle")),
            (&[(silver, 1), (gold, 1)][..], "Middle", silver, true, Some("High")),
            (&[(gold, 1)][..], "High", silver, false, None),
            (&[("Item_Gauntlet_Goron", 1)][..], "Middle", silver, false, Some("Low")),
        ] {
            let (data, asked) = game_kept(&[], "Empty", before);
            let _pouch = Pouch::with(held);
            let gift = Gift::Have { item: item.into(), have };
            queue(data, Vec::new(), vec![gift.into()], Vec::new()).expect("queued");
            updates_until_tidy_after_one();
            assert_eq!(*asked.borrow(), want.map(grade).into_iter().collect::<Vec<_>>(), "{held:?} {item} {have}");
        }
        for (held, gone) in [(&[][..], true), (&[("Item_DinFire", 1)][..], false)] {
            let (data, asked) = game_kept(&[], "Empty", "None");
            let _pouch = Pouch::with(held);
            let lens = Gift::Have { item: "Item_GlassTruth".into(), have: false };
            queue(data, Vec::new(), vec![lens.into()], Vec::new()).expect("queued");
            updates_until_tidy_after_one();
            let none = (-240_i64).cast_unsigned();
            let took = |f: &str| ("int", none, h(f));
            let want = if gone { vec![took("PlayerStatus.MP"), took("PlayerStatus.MPMax")] } else { Vec::new() };
            let low = |v: &(&'static str, u64, u64)| (v.0, v.1 as u32, v.2);
            assert_eq!(asked.borrow().iter().map(low).collect::<Vec<_>>(), want.iter().map(low).collect::<Vec<_>>());
        }
        take_outcomes();
    }

    #[test]
    fn an_upgrade_steps_within_its_sizes() {
        assert_eq!(upgrade_level(0, 3, 1), 1);
        assert_eq!(upgrade_level(3, 3, 1), 3, "the biggest held: no further");
        assert_eq!(upgrade_level(2, 3, -1), 1);
        assert_eq!(upgrade_level(0, 3, -1), 0);
        assert_eq!(upgrade_level(1, 3, 2), 3);
    }

    #[test]
    fn an_edit_that_changes_nothing_is_not_queued_and_a_drop_tells_each_refused() {
        let _one = lock(&QUEUE);
        let data = GameData::at(0x1000);
        let pieces = |n: i32| Given::from(Gift::HeartPieces(n));
        assert_eq!(queue(data, Vec::new(), vec![pieces(1), pieces(-1)], Vec::new()), None);
        let a = queue(data, vec![Write::Bool { hash: 7, on: true }], Vec::new(), Vec::new()).expect("queued");
        let b = queue(data, Vec::new(), vec![pieces(1)], Vec::new()).expect("queued");
        assert_eq!(waiting(), 2);
        drop_all("the Debug tools went off");
        assert_eq!(waiting(), 0);
        let told = take_outcomes();
        for id in [a, b] {
            assert!(told.contains(&(id, Outcome::Refused("the Debug tools went off".into()))), "{told:?}");
        }
    }
}
