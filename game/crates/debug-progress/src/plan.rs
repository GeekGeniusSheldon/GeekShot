//! A group's state from the flags' values, and the changes that make it done or not done.
//!
//! Done, a group's chapters go to the step it ends at (not back from a later one), its kept switches are set, the
//! chests that matter to the story are opened, the chests elsewhere that give one of its rewards opened, and its
//! rewards given. Not done, the same are undone: its chapters back to the step an earlier group of theirs ends at (not
//! on from an earlier one), its switches as a new game has them. The chapters that wait for one of its chapters follow,
//! as the game's own end of a chapter moves them, and so does the Three Spiritual Stones' step.
//!
//! **Where a new game starts.** The game has a chapter that waits for no other at `Ready` from its first load, and some
//! switches on (a fire that burns, a spike that stands: [`crate::catalog::Flag::starts_on`]). Neither is progress. Not
//! done puts both back so; done leaves such a switch as it is, since the game ends some of them off and some on.
//!
//! **Gifts.** Every switch a plan or a row's edit changes gives what it stands for (ticked) or takes it back (unticked),
//! the same way for both ([`gifts_of`]): a chest's content, a prize, a Gold Skulltula's token, a piece of heart. A
//! group's own rewards come after, but for one a chest or a prize of the plan gives already; a counted one (a bottle)
//! only as the group crosses Done (given as it becomes done, taken back as a done group is undone), so asking again
//! gives nothing more. The host leaves every gift out when the pages' "Give and take items too" is off.

use crate::catalog::{Catalog, Collectible, Gift, Kind};

/// A group's state.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GroupState {
    /// Nothing of it done.
    NotDone,
    /// Some of it.
    Part,
    /// All of it.
    Done,
}

impl GroupState {
    /// Its number for the page: 0 not done, 1 part done, 2 done.
    #[must_use]
    pub fn number(self) -> u8 {
        match self {
            GroupState::NotDone => 0,
            GroupState::Part => 1,
            GroupState::Done => 2,
        }
    }
}

/// One change to the game.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Change {
    /// A flag (by its index in [`Catalog::flags`]) to a value: a switch's 0 or 1, a count, an Enum's value's hash.
    Flag {
        /// The flag.
        flag: usize,
        /// Its value.
        value: i64,
    },
    /// A gift given (else taken back).
    Gift {
        /// The gift.
        gift: Gift,
        /// Given (else taken back).
        give: bool,
        /// The flag of the plan that stands for it: left as it is when the game does not take the gift. `None`: a
        /// group's reward that none of its switches stands for.
        of: Option<usize>,
    },
}

/// The bottle, the one reward that is counted (a group's reward given twice would be a second bottle).
pub const BOTTLE: &str = "Item_Bottle";

/// What flag `i`'s switch stands for, given as it is set and taken back as it is cleared: its chest's content, its
/// prize's, a Gold Skulltula's token, a piece of heart. Empty for anything else.
#[must_use]
pub fn gifts_of(cat: &Catalog, i: usize) -> Vec<Gift> {
    if !matches!(cat.flags.get(i).map(|f| f.kind), Some(Kind::Bool | Kind::Bool64)) {
        return Vec::new();
    }
    if let Some(c) = cat.chests.iter().find(|c| c.flag == i) {
        return c.gives.clone();
    }
    if let Some(p) = cat.prizes.iter().find(|p| p.flag == i) {
        return p.gives.clone();
    }
    let placed = cat.areas.iter().flat_map(|a| &a.placed).find(|p| p.flag == i);
    match placed.map(|p| p.kind) {
        Some(Collectible::Skulltula) => vec![Gift::Count { item: "Item_Token_Gold".into(), n: 1 }],
        Some(Collectible::Heart) => vec![Gift::HeartPiece],
        None => Vec::new(),
    }
}

/// The upgrade that comes with `item` ([`crate::groups::LINES`]), and the size Link has of it with the switches as
/// `values` has them: the first with the item, one more for each of its prizes ticked. `None`: nothing comes with it.
#[must_use]
pub fn line_of(cat: &Catalog, item: &str, values: &dyn Values) -> Option<(&'static [&'static str], usize)> {
    let &(_, sizes) = crate::groups::LINES.iter().find(|(i, _)| *i == item)?;
    let more = cat.prizes.iter().filter(|p| {
        let of = |g: &Gift| matches!(g, Gift::Upgrade { items } if items == sizes);
        p.gives.iter().any(of) && values.get(p.flag).is_some_and(|v| v != 0)
    });
    Some((sizes, (1 + more.count()).min(sizes.len())))
}

/// The upgrade `gift` is of: its own sizes, those that come with an item, or those that hold an ammunition.
fn sizes_of(gift: &Gift) -> Option<&'static [&'static str]> {
    use crate::groups::{HOLDS, LINES};
    match gift {
        Gift::Have { item } => LINES.iter().find(|(i, _)| i == item).map(|&(_, sizes)| sizes),
        Gift::Count { item, .. } => {
            HOLDS.iter().find(|(_, ammo)| ammo.contains(&item.as_str())).map(|&(sizes, _)| sizes)
        }
        Gift::Upgrade { items } => HOLDS.iter().map(|&(sizes, _)| sizes).find(|s| items == s),
        Gift::HeartPiece | Gift::Dungeon { .. } => None,
    }
}

/// What goes with a gift beside what it names ([`beside`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Beside {
    /// Given: an item it is of no use without ([`crate::groups::NEEDS`]).
    Needs(&'static str),
    /// Taken back, and no switch left on gives any of its upgrade: the smallest size goes (which came with the first of it),
    /// and with it the item it needed, when neither the story nor another switch that is on gives that.
    Last {
        /// The upgrade's sizes, smallest first.
        sizes: &'static [&'static str],
        /// The item it needed, to go with it.
        with: Option<&'static str>,
    },
}

/// What goes with `gift` given (or taken back), by the switches as `values` has them after it. An item that brings its
/// upgrade ([`line_of`]) takes all of it back whatever else is ticked, so its last is always told. A bag Link may have
/// found himself ([`crate::groups::FOUND`]) is never taken.
#[must_use]
pub fn beside(cat: &Catalog, gift: &Gift, give: bool, values: &dyn Values) -> Option<Beside> {
    let sizes = sizes_of(gift)?;
    if crate::groups::FOUND.contains(&sizes) {
        return None;
    }
    let need = crate::groups::NEEDS.iter().find(|n| n.of == sizes);
    if give {
        return need.map(|n| Beside::Needs(n.item));
    }
    if !matches!(gift, Gift::Have { .. }) && still_given(cat, values, &|g| sizes_of(g) == Some(sizes)) {
        return None;
    }
    // (as `stays` keeps it: one edit takes it with the bag, or neither)
    let with =
        need.filter(|n| !story_gave(cat, n.given, values) && !stays(cat, &Gift::Have { item: n.item.into() }, values));
    Some(Beside::Last { sizes, with: with.map(|n| n.item) })
}

/// Whether a switch that is on gives something `is` says of.
fn still_given(cat: &Catalog, values: &dyn Values, is: &dyn Fn(&Gift) -> bool) -> bool {
    let chests = cat.chests.iter().map(|c| (c.flag, &c.gives));
    let mut sources = chests.chain(cat.prizes.iter().map(|p| (p.flag, &p.gives)));
    // (a switch's value read only when it gives such a thing: what asks follows the edits of the switches read)
    sources.any(|(f, g)| g.iter().any(is) && values.get(f).is_some_and(|v| v != 0))
}

/// Whether `gift`, about to be taken back, stays: an item another switch that is on gives too (a Deku Shield, in four
/// chests), or one that something still given is of no use without (the bracelet of a part undone, with Bombs from
/// elsewhere).
#[must_use]
pub fn stays(cat: &Catalog, gift: &Gift, values: &dyn Values) -> bool {
    let Gift::Have { item } = gift else { return false };
    let needed = |g: &Gift| crate::groups::NEEDS.iter().any(|n| n.item == item && sizes_of(g) == Some(n.of));
    still_given(cat, values, &|g| g == gift || needed(g))
}

/// Whether chapter `given.0` is at step `given.1` or past it. One not known counts as so: what it gave is then left.
fn story_gave(cat: &Catalog, given: (&str, &str), values: &dyn Values) -> bool {
    let named = |c: &crate::catalog::Chapter| cat.flags.get(c.flag).is_some_and(|f| f.name == given.0);
    let Some(c) = cat.chapters.iter().position(named) else { return true };
    let at = cat.chapters[c].steps.iter().position(|s| s.name == given.1);
    let now = step_now(cat, c, &|f| values.get(f));
    at.zip(now).is_none_or(|(at, now)| now >= at)
}

/// The flags' values as read: a flag's by its index, `None` when not known.
pub trait Values {
    /// Flag `flag`'s value.
    fn get(&self, flag: usize) -> Option<i64>;
}

impl<F: Fn(usize) -> Option<i64>> Values for F {
    fn get(&self, flag: usize) -> Option<i64> {
        self(flag)
    }
}

/// A plan's values: the read ones, with the plan's own changes over them (a next change plans from it).
struct Planned<'a> {
    read: &'a dyn Values,
    set: Vec<(usize, i64)>,
}

impl Planned<'_> {
    fn get(&self, flag: usize) -> Option<i64> {
        self.set.iter().rev().find(|(f, _)| *f == flag).map(|&(_, v)| v).or_else(|| self.read.get(flag))
    }
}

/// A chapter's step as read (its index among its steps).
fn step_now(cat: &Catalog, chapter: usize, v: &dyn Fn(usize) -> Option<i64>) -> Option<usize> {
    let flag = cat.chapters.get(chapter)?.flag;
    cat.step_of(chapter, v(flag)?)
}

/// Whether a chapter is at its last step.
fn complete(cat: &Catalog, chapter: usize, v: &dyn Fn(usize) -> Option<i64>) -> bool {
    let last = cat.chapters.get(chapter).map_or(0, |c| c.steps.len().saturating_sub(1));
    step_now(cat, chapter, v) == Some(last)
}

/// The Three Spiritual Stones' step between Step02 and Step03 as the stones' chapters say, given its step now `s`;
/// `None` outside them.
fn stones_step(cat: &Catalog, s: usize, v: &dyn Fn(usize) -> Option<i64>) -> Option<usize> {
    let st = cat.stones.as_ref()?;
    if s < st.step02 || s > st.step03 {
        return None;
    }
    let (fire, water) = (complete(cat, st.fire, v), complete(cat, st.water, v));
    Some(match (fire, water) {
        (true, true) => st.step03,
        (true, false) if Some(s) == st.srep211 => s,
        (true, false) => st.step21.unwrap_or(s),
        (false, true) => st.step22.unwrap_or(s),
        (false, false) => st.step02,
    })
}

/// Where a chapter not done rests, from `from`: the stones' step for the Door of Time between them; from its first step,
/// its `Ready` when it waits for no other chapter or that one is complete (the game moves it on), or the step the
/// game's opening leaves it at ([`crate::groups::OPENING`]).
fn rest_step(cat: &Catalog, chapter: usize, from: usize, v: &dyn Fn(usize) -> Option<i64>) -> usize {
    if cat.stones.as_ref().is_some_and(|s| s.door == chapter)
        && let Some(s) = stones_step(cat, from, v)
    {
        return s;
    }
    if from != 0 {
        return from;
    }
    let start = match cat.depends.iter().find(|d| d.chapter == chapter) {
        Some(d) if complete(cat, d.on, v) => d.ready,
        Some(_) => 0,
        None => {
            cat.chapters.get(chapter).and_then(|c| c.steps.iter().position(|s| s.name == "Ready")).unwrap_or_default()
        }
    };
    start.max(opening_step(cat, chapter).unwrap_or(0))
}

/// The step the game's opening leaves `chapter` at, when it moves it ([`crate::groups::OPENING`]).
fn opening_step(cat: &Catalog, chapter: usize) -> Option<usize> {
    let ch = cat.chapters.get(chapter)?;
    let name = &cat.flags.get(ch.flag)?.name;
    let &(_, step) = crate::groups::OPENING.iter().find(|(c, _)| c == name)?;
    ch.steps.iter().position(|s| s.name == step)
}

/// Whether a new game starts with switch `f` on.
fn starts_on(cat: &Catalog, f: usize) -> bool {
    cat.flags.get(f).is_some_and(|f| f.starts_on)
}

/// Group `g`'s state from the values read, `None` while nothing of it is known. Done: its chapters are at the step it ends
/// at or past it, whatever its switches (a dungeon finished in play leaves some of its switches never set); a group with
/// no chapter, when its switches are all set and its chests open. Not done: as a new game has it. Its chests are the
/// ones [`plan`] opens: those that matter in its maps, and those elsewhere that give one of its rewards. A switch a new
/// game starts with on says nothing either way.
#[must_use]
pub fn state(cat: &Catalog, g: usize, values: &dyn Values) -> Option<GroupState> {
    let group = cat.groups.get(g)?;
    let v = |f: usize| values.get(f);
    let (mut done, mut none, mut any) = (true, true, false);
    for s in &group.steps {
        let Some(now) = step_now(cat, s.chapter, &v) else { continue };
        any = true;
        done &= now >= s.to;
        none &= now <= rest_step(cat, s.chapter, s.from, &v);
    }
    let by_chapter = any;
    let own = group.chests.iter().filter_map(|&c| cat.chests.get(c)).filter(|c| c.matters);
    let chests = own.chain(group.opens.iter().filter_map(|&c| cat.chests.get(c))).map(|c| c.flag);
    for f in group.flags.iter().copied().filter(|&f| !starts_on(cat, f)).chain(chests) {
        let Some(x) = v(f) else { continue };
        any = true;
        done &= by_chapter || x != 0;
        none &= x == 0;
    }
    any.then_some(if done {
        GroupState::Done
    } else if none {
        GroupState::NotDone
    } else {
        GroupState::Part
    })
}

/// The changes that make group `g` done (or not done), from the values read: each flag only where it changes (one the
/// save has no value of is left out: it can't be written), with what it stands for ([`gifts_of`]); then the group's
/// rewards, but for one those gifts hold already, and a counted one only as the group crosses Done (the editor gives an
/// item Link has not and takes one he has; one as wanted is left).
#[must_use]
pub fn plan(cat: &Catalog, g: usize, done: bool, values: &dyn Values) -> Vec<Change> {
    let Some(group) = cat.groups.get(g) else { return Vec::new() };
    let before = state(cat, g, values);
    let mut p = Planned { read: values, set: Vec::new() };
    let want = |p: &mut Planned<'_>, flag: usize, value: i64| {
        // (one the save has no value of can't be written: left out, as its row is)
        if p.get(flag).is_some_and(|now| now != value) {
            p.set.push((flag, value));
        }
    };
    let hash_of = |chapter: usize, step: usize| -> Option<i64> {
        cat.chapters.get(chapter)?.steps.get(step).map(|s| i64::from(s.hash))
    };
    for s in &group.steps {
        let Some(ch) = cat.chapters.get(s.chapter) else { continue };
        let now = {
            let v = |f: usize| p.get(f);
            step_now(cat, s.chapter, &v)
        };
        let mut target =
            if done { now.map_or(s.to, |n| n.max(s.to)) } else { now.filter(|&n| n < s.from).unwrap_or(s.from) };
        if !done {
            let v = |f: usize| p.get(f);
            target = rest_step(cat, s.chapter, target, &v);
        }
        if let Some(h) = hash_of(s.chapter, target) {
            want(&mut p, ch.flag, h);
        }
        // the chapters that wait for this one: on to Ready when it is complete, back to NotReady from Ready when not (as
        // the game's own end of a chapter does; one further on is left as it is)
        let is_complete = target + 1 == ch.steps.len();
        for d in cat.depends.iter().filter(|d| d.on == s.chapter) {
            let ds = {
                let v = |f: usize| p.get(f);
                step_now(cat, d.chapter, &v)
            };
            let Some(flag) = cat.chapters.get(d.chapter).map(|c| c.flag) else { continue };
            if is_complete && ds == Some(0) {
                if let Some(h) = hash_of(d.chapter, d.ready) {
                    want(&mut p, flag, h);
                }
            } else if !is_complete
                && ds == Some(d.ready)
                && let Some(h) = hash_of(d.chapter, 0)
            {
                want(&mut p, flag, h);
            }
        }
    }
    let to = i64::from(done);
    for &f in &group.flags {
        match (starts_on(cat, f), done) {
            (false, _) => want(&mut p, f, to),
            (true, false) => want(&mut p, f, 1),
            (true, true) => {}
        }
    }
    for c in group.chests.iter().filter_map(|&c| cat.chests.get(c)).filter(|c| c.matters) {
        want(&mut p, c.flag, to);
    }
    for c in group.opens.iter().filter_map(|&c| cat.chests.get(c)) {
        want(&mut p, c.flag, to);
    }
    // the Three Spiritual Stones after the stones' chapters changed (the game's: a stone's end moves it on)
    if let Some(st) = &cat.stones
        && let Some(door) = cat.chapters.get(st.door)
    {
        let v = |f: usize| p.get(f);
        if let Some(now) = step_now(cat, st.door, &v)
            && let Some(t) = stones_step(cat, now, &v).filter(|&t| t != now)
            && let Some(h) = hash_of(st.door, t)
        {
            let flag = door.flag;
            want(&mut p, flag, h);
        }
    }
    // (in the order planned: a flag planned twice takes its last value, made last)
    let mut set: Vec<(usize, i64)> = Vec::new();
    for (flag, value) in p.set {
        set.retain(|&(f, _)| f != flag);
        set.push((flag, value));
    }
    let mut out: Vec<Change> = set.iter().map(|&(flag, value)| Change::Flag { flag, value }).collect();
    // (what each switch changed stands for: the same gifts as its row's edit)
    let mut gifts: Vec<Change> = Vec::new();
    for &(flag, value) in &set {
        let was = values.get(flag);
        if was.is_some_and(|w| (w != 0) == (value != 0)) {
            continue;
        }
        let change = |gift| Change::Gift { gift, give: value != 0, of: Some(flag) };
        gifts.extend(gifts_of(cat, flag).into_iter().map(change));
    }
    let given = |item: &str, gifts: &[Change]| {
        gifts.iter().any(|c| matches!(c, Change::Gift { gift: Gift::Have { item: i }, .. } if i == item))
    };
    let crosses = if done { before != Some(GroupState::Done) } else { before == Some(GroupState::Done) };
    for r in &group.rewards {
        if given(r, &gifts) || (r == BOTTLE && !crosses) {
            continue;
        }
        gifts.push(Change::Gift { gift: Gift::Have { item: r.clone() }, give: done, of: None });
    }
    out.extend(gifts);
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::catalog::{Chapter, Chest, Depend, Flag, Group, GroupStep, Kind, Step, Stones};
    use crate::hash;
    use std::collections::HashMap;

    #[test]
    fn the_quiver_that_comes_with_the_bow_is_as_big_as_the_prizes_ticked() {
        use crate::catalog::Prize;
        use crate::groups::{BOMB_BAGS, QUIVERS};
        let up = |flag, sizes: &[&str]| Prize {
            flag,
            gives: vec![Gift::Upgrade { items: sizes.iter().map(|&s| s.into()).collect() }],
        };
        let cat = Catalog { prizes: vec![up(0, QUIVERS), up(1, QUIVERS), up(2, BOMB_BAGS)], ..Catalog::default() };
        for (on, size) in [([0, 0, 0], 1), ([0, 1, 0], 2), ([1, 1, 0], 3), ([0, 0, 1], 1)] {
            let read = |i: usize| on.get(i).copied();
            assert_eq!(line_of(&cat, "Weapon_Range_Bow", &read), Some((QUIVERS, size)), "{on:?}");
        }
        let none = |_: usize| None;
        assert_eq!(line_of(&cat, "Item_BombBag_Small", &none), Some((BOMB_BAGS, 1)), "a switch not known: not ticked");
        assert_eq!(line_of(&cat, "Item_Hookshot", &none), None);
        for (item, sizes) in crate::groups::LINES {
            let own = *item == sizes[0];
            assert!(own || item.starts_with("Weapon_Range_"), "{item}: the first size, or a weapon that comes with it");
        }
    }

    #[test]
    fn bombs_come_with_the_bracelet_they_need_and_leave_it_when_the_story_gave_it() {
        use crate::catalog::Prize;
        use crate::groups::{BOMB_BAGS, NEEDS, QUIVERS};
        let [need] = NEEDS else { panic!("one") };
        let count = |item: &str| Gift::Count { item: item.into(), n: 5 };
        let bag = Gift::Have { item: BOMB_BAGS[0].into() };
        let chest = |flag, gives: &Gift| Chest { flag, gives: vec![gives.clone()], ..bare_chest() };
        // (0 the bag's chest, 1 the next bag's prize, 2 a bundle's, 3 the story's chapter, 4 and 5 two nut chests)
        let up = Gift::Upgrade { items: BOMB_BAGS.iter().map(|&s| s.into()).collect() };
        let cat = Catalog {
            flags: (0..6)
                .map(|i| Flag { name: if i == 3 { need.given.0.into() } else { String::new() }, ..Flag::default() })
                .collect(),
            chapters: vec![chapter(3, &["NotReady", need.given.1, "Complete"])],
            chests: vec![
                chest(0, &bag),
                chest(2, &count("Item_Bomb")),
                chest(4, &count("Item_DekuNut")),
                chest(5, &count("Item_DekuNut")),
            ],
            prizes: vec![Prize { flag: 1, gives: vec![up.clone()] }],
            ..Catalog::default()
        };
        let story = |s: &str| i64::from(hash(s.as_bytes()));
        let ask = |g: &Gift, give, on: &[usize], step: &str| {
            let read = |f: usize| Some(if f == 3 { story(step) } else { i64::from(on.contains(&f)) });
            beside(&cat, g, give, &read)
        };
        for g in [&bag, &up, &count("Item_Bomb"), &count("Item_Bombchu")] {
            assert_eq!(ask(g, true, &[], "NotReady"), Some(Beside::Needs(need.item)), "{g:?}");
        }
        assert_eq!(ask(&count("Item_Arrow_Normal"), true, &[], "NotReady"), None, "arrows need nothing");
        let last = |with| Some(Beside::Last { sizes: BOMB_BAGS, with });
        // (before Darunia gives it, it goes with the Bombs; from then on it is the story's)
        assert_eq!(ask(&bag, false, &[], "NotReady"), last(Some(need.item)));
        assert_eq!(ask(&bag, false, &[], need.given.1), last(None));
        assert_eq!(ask(&bag, false, &[], "Complete"), last(None));
        assert_eq!(beside(&cat, &bag, false, &|_: usize| None), last(None), "a story not known: left");
        // (the first bag takes the others with it, so nothing that is ticked keeps it; a prize's or a bundle's does not,
        // and while one still gives Bombs, the bracelet stays, as a part undone leaves it)
        assert_eq!(ask(&bag, false, &[1, 2], "NotReady"), last(None));
        assert_eq!(ask(&bag, false, &[4], "NotReady"), last(Some(need.item)));
        for (g, on) in [(&up, 0), (&up, 2), (&count("Item_Bomb"), 1)] {
            assert_eq!(ask(g, false, &[on], "NotReady"), None, "{g:?}: {on} still gives Bombs");
            assert_eq!(ask(g, false, &[4], "NotReady"), last(Some(need.item)), "{g:?}: nuts are no Bombs");
        }
        // (its part undone: it stays while a switch gives Bombs)
        let bracelet = Gift::Have { item: need.item.into() };
        for (on, stay) in [(&[][..], false), (&[1], true), (&[2], true), (&[4], false)] {
            assert_eq!(stays(&cat, &bracelet, &|f: usize| Some(i64::from(on.contains(&f)))), stay, "{on:?}");
        }
        // (what two chests give stays while one is open)
        assert!(stays(&cat, &bag, &|f: usize| Some(i64::from(f == 0))));
        assert!(!stays(&cat, &bag, &|f: usize| Some(i64::from(f != 0))));
        assert!(!stays(&cat, &count("Item_Bomb"), &|_: usize| Some(1)), "an amount is each switch's own");
        // (a nut bag he may have found himself: never taken)
        let nuts = count("Item_DekuNut");
        assert_eq!((ask(&nuts, false, &[5], "NotReady"), ask(&nuts, false, &[], "NotReady")), (None, None));
        assert_eq!(
            ask(&Gift::Have { item: "Weapon_Range_Bow".into() }, false, &[], "NotReady"),
            Some(Beside::Last { sizes: QUIVERS, with: None })
        );
        for g in [Gift::HeartPiece, Gift::Have { item: "Item_Hookshot".into() }, count("Item_ScrubBusinessSeed")] {
            assert_eq!((ask(&g, true, &[], "NotReady"), ask(&g, false, &[], "NotReady")), (None, None), "{g:?}");
        }
    }

    #[test]
    fn a_chapter_the_opening_moves_is_not_done_where_it_leaves_it_and_goes_back_there() {
        // (the Deku Tree's part, its chapter as the game names it; 1 a chest of it)
        let (chapter_name, step) = crate::groups::OPENING[0];
        let steps = ["NotReady", "Ready", step, "Step02", "Complete"];
        let cat = Catalog {
            flags: vec![Flag { name: chapter_name.into(), ..Flag::default() }, Flag::default()],
            chapters: vec![chapter(0, &steps)],
            groups: vec![Group {
                key: "deku_tree".into(),
                label: "Deku Tree".into(),
                name: String::new(),
                side: false,
                steps: vec![GroupStep { chapter: 0, to: 4, from: 0 }],
                flags: vec![],
                chests: vec![],
                opens: vec![],
                rewards: vec![],
                shown: vec![],
            }],
            ..Catalog::default()
        };
        let at = |s: &str| i64::from(hash(s.as_bytes()));
        let state_at = |s: &str| state(&cat, 0, &|f: usize| (f == 0).then(|| at(s)));
        for (s, want) in [
            ("Ready", GroupState::NotDone),
            (step, GroupState::NotDone),
            ("Step02", GroupState::Part),
            ("Complete", GroupState::Done),
        ] {
            assert_eq!(state_at(s), Some(want), "at {s}");
        }
        let undone = plan(&cat, 0, false, &|f: usize| (f == 0).then(|| at("Complete")));
        assert_eq!(undone, [Change::Flag { flag: 0, value: at(step) }], "back to where the opening leaves it");
        assert!(plan(&cat, 0, false, &|f: usize| (f == 0).then(|| at(step))).is_empty(), "not done already");
    }

    fn bare_chest() -> Chest {
        Chest {
            flag: 0,
            item: String::new(),
            area: String::new(),
            map: String::new(),
            at: String::new(),
            key: None,
            matters: false,
            gives: vec![],
        }
    }

    fn chapter(flag: usize, steps: &[&str]) -> Chapter {
        Chapter {
            flag,
            title: String::new(),
            steps: steps
                .iter()
                .map(|s| Step { name: (*s).into(), hash: hash(s.as_bytes()), done: String::new(), next: String::new() })
                .collect(),
        }
    }

    fn flag(name: &str, kind: Kind) -> Flag {
        Flag { key: u64::from(hash(name.as_bytes())), kind, name: name.into(), ..Flag::default() }
    }

    fn h(s: &str) -> i64 {
        i64::from(hash(s.as_bytes()))
    }

    /// Two chapters (the forest's and the fire's, which waits for it), a group for each, a switch and two chests of the
    /// forest's, one that matters and gives the bow.
    fn catalog() -> Catalog {
        let steps: &[&str] = &["NotReady", "Ready", "Step01", "Complete"];
        Catalog {
            flags: vec![
                flag("Step_SageOfForest", Kind::Enum),
                flag("Step_SageOfFire", Kind::Enum),
                flag("ForestTemple_Door", Kind::Bool),
                flag("IsTreasureBoxOpen.1", Kind::Bool),
                flag("IsTreasureBoxOpen.2", Kind::Bool),
            ],
            chapters: vec![chapter(0, steps), chapter(1, steps)],
            groups: vec![
                Group {
                    key: "forest".into(),
                    label: "Forest".into(),
                    name: String::new(),
                    side: false,
                    steps: vec![GroupStep { chapter: 0, to: 3, from: 0 }],
                    flags: vec![2],
                    chests: vec![0, 1],
                    opens: vec![],
                    rewards: vec!["Item_Hookshot".into()],
                    shown: vec![],
                },
                Group {
                    key: "fire".into(),
                    label: "Fire".into(),
                    name: String::new(),
                    side: false,
                    steps: vec![GroupStep { chapter: 1, to: 3, from: 0 }],
                    flags: vec![],
                    chests: vec![],
                    opens: vec![],
                    rewards: vec![],
                    shown: vec![],
                },
            ],
            chests: vec![
                Chest {
                    flag: 3,
                    item: "Item_Range_Bow".into(),
                    area: "ForestTemple".into(),
                    map: String::new(),
                    at: String::new(),
                    key: Some("Weapon_Range_Bow".into()),
                    matters: true,
                    gives: vec![Gift::Have { item: "Weapon_Range_Bow".into() }],
                },
                Chest {
                    flag: 4,
                    item: "Item_Rupee_Red".into(),
                    area: "ForestTemple".into(),
                    map: String::new(),
                    at: String::new(),
                    key: None,
                    matters: false,
                    gives: Vec::new(),
                },
            ],
            depends: vec![Depend { chapter: 1, on: 0, ready: 1 }],
            ..Catalog::default()
        }
    }

    fn values(v: &[(usize, i64)]) -> HashMap<usize, i64> {
        v.iter().copied().collect()
    }

    #[test]
    fn a_group_done_sets_its_chapter_switches_chests_and_items_and_moves_who_waits() {
        let cat = catalog();
        let read = values(&[(0, h("NotReady")), (1, h("NotReady")), (2, 0), (3, 0), (4, 0)]);
        let v = |f: usize| read.get(&f).copied();
        assert_eq!(state(&cat, 0, &v), Some(GroupState::NotDone));
        let p = plan(&cat, 0, true, &v);
        assert_eq!(
            p,
            vec![
                Change::Flag { flag: 0, value: h("Complete") },
                Change::Flag { flag: 1, value: h("Ready") },
                Change::Flag { flag: 2, value: 1 },
                Change::Flag { flag: 3, value: 1 },
                Change::Gift { gift: Gift::Have { item: "Weapon_Range_Bow".into() }, give: true, of: Some(3) },
                Change::Gift { gift: Gift::Have { item: "Item_Hookshot".into() }, give: true, of: None },
            ]
        );
        assert!(!p.iter().any(|c| matches!(c, Change::Flag { flag: 4, .. })), "a rupee chest is left");
    }

    #[test]
    fn a_chest_the_save_has_no_value_of_is_left_out() {
        let mut cat = catalog();
        cat.flags[3].kind = Kind::Bool64;
        let mut v = HashMap::from([(0, h("NotReady")), (1, h("NotReady")), (2, 0), (3, 0), (4, 0)]);
        let sets = |v: &HashMap<usize, i64>, flag| {
            plan(&cat, 0, true, &|f: usize| v.get(&f).copied()).contains(&Change::Flag { flag, value: 1 })
        };
        assert!(sets(&v, 3));
        v.remove(&3);
        assert!(!sets(&v, 3), "no value read: a write could only fail");
        assert!(sets(&v, 2), "the rest of the part is");
    }

    #[test]
    fn a_whole_part_gives_what_its_switches_stand_for_and_a_bottle_only_as_it_crosses_done() {
        let mut cat = catalog();
        let scale = Gift::Upgrade { items: vec!["Item_Scale_Silver".into(), "Item_Scale_Gold".into()] };
        cat.prizes.push(crate::catalog::Prize { flag: 2, gives: vec![scale.clone()] });
        cat.groups[0].rewards.push(BOTTLE.into());
        let bottle = |give| Change::Gift { gift: Gift::Have { item: BOTTLE.into() }, give, of: None };
        let prize = |give| Change::Gift { gift: scale.clone(), give, of: Some(2) };
        let read = values(&[(0, h("NotReady")), (1, h("NotReady")), (2, 0), (3, 0), (4, 0)]);
        let v = |f: usize| read.get(&f).copied();
        let p = plan(&cat, 0, true, &v);
        assert!(p.contains(&prize(true)), "the prize's switch set gives its prize, as its row does ({p:?})");
        assert_eq!(p.iter().filter(|c| **c == bottle(true)).count(), 1, "the bottle, once");
        // (done already: asked again, neither the prize nor a second bottle)
        let read = values(&[(0, h("Complete")), (1, h("Ready")), (2, 1), (3, 1), (4, 1)]);
        let v = |f: usize| read.get(&f).copied();
        let p = plan(&cat, 0, true, &v);
        assert!(!p.contains(&prize(true)) && !p.contains(&bottle(true)), "{p:?}");
        // (undone from done: the prize and the bottle taken back)
        let p = plan(&cat, 0, false, &v);
        assert!(p.contains(&prize(false)) && p.contains(&bottle(false)), "{p:?}");
        // (undone from part done: no bottle taken, one the group never gave)
        let read = values(&[(0, h("Step01")), (1, h("NotReady")), (2, 0), (3, 1), (4, 1)]);
        let v = |f: usize| read.get(&f).copied();
        assert_eq!(state(&cat, 0, &v), Some(GroupState::Part));
        assert!(!plan(&cat, 0, false, &v).contains(&bottle(false)));
    }

    #[test]
    fn a_reward_a_chest_of_the_plan_gives_is_given_once() {
        let mut cat = catalog();
        cat.groups[0].rewards.push("Weapon_Range_Bow".into());
        let read = values(&[(0, h("NotReady")), (1, h("NotReady")), (2, 0), (3, 0), (4, 0)]);
        let v = |f: usize| read.get(&f).copied();
        let p = plan(&cat, 0, true, &v);
        let bows = p
            .iter()
            .filter(|c| matches!(c, Change::Gift { gift: Gift::Have { item }, .. } if item == "Weapon_Range_Bow"));
        assert_eq!(bows.count(), 1, "{p:?}");
    }

    #[test]
    fn undone_it_goes_back_and_who_waits_at_ready_goes_back_too() {
        let cat = catalog();
        let read = values(&[(0, h("Complete")), (1, h("Ready")), (2, 1), (3, 1), (4, 1)]);
        let v = |f: usize| read.get(&f).copied();
        assert_eq!(state(&cat, 0, &v), Some(GroupState::Done));
        let p = plan(&cat, 0, false, &v);
        assert_eq!(
            p[..4],
            [
                Change::Flag { flag: 0, value: h("Ready") },
                Change::Flag { flag: 1, value: h("NotReady") },
                Change::Flag { flag: 2, value: 0 },
                Change::Flag { flag: 3, value: 0 },
            ]
        );
        let part = values(&[(0, h("Step01")), (2, 0)]);
        let v = |f: usize| part.get(&f).copied();
        assert_eq!(state(&cat, 0, &v), Some(GroupState::Part));
    }

    #[test]
    fn a_new_game_is_not_done_and_a_part_finished_in_play_is_done() {
        let mut cat = catalog();
        cat.flags.push(Flag { starts_on: true, ..flag("ForestTemple_FireOn", Kind::Bool) });
        cat.groups[0].flags.push(5);
        let of = |g: usize, v: &[(usize, i64)]| {
            let read = values(v);
            state(&cat, g, &|f: usize| read.get(&f).copied())
        };
        // (a new game: the chapter that waits for none at Ready, the fire lit, nothing of it progress)
        let new = [(0, h("Ready")), (1, h("NotReady")), (2, 0), (3, 0), (4, 0), (5, 1)];
        assert_eq!(of(0, &new), Some(GroupState::NotDone));
        assert_eq!(of(1, &new), Some(GroupState::NotDone));
        assert_eq!(of(1, &[(0, h("Ready")), (1, h("Ready"))]), Some(GroupState::Part), "at Ready before its own time");
        let mut lit = new;
        lit[2].1 = 1;
        assert_eq!(of(0, &lit), Some(GroupState::Part), "a switch of it set");
        // (finished in play: a switch never set, a chest left shut, the fire out)
        let played = [(0, h("Complete")), (1, h("Ready")), (2, 0), (3, 0), (4, 0), (5, 0)];
        assert_eq!(of(0, &played), Some(GroupState::Done));
        // (a part with no chapter: its switches and chests say it)
        let mut bare = cat.clone();
        bare.groups[0].steps.clear();
        let by = |v: &[(usize, i64)]| {
            let read = values(v);
            state(&bare, 0, &|f: usize| read.get(&f).copied())
        };
        assert_eq!(by(&new), Some(GroupState::NotDone));
        assert_eq!(by(&lit), Some(GroupState::Part));
        assert_eq!(by(&[(2, 1), (3, 1), (5, 0)]), Some(GroupState::Done));
    }

    #[test]
    fn a_chest_elsewhere_that_gives_a_reward_counts_in_the_state() {
        let mut cat = catalog();
        cat.groups[0].opens.push(1);
        let of = |cat: &Catalog, v: &[(usize, i64)]| {
            let read = values(v);
            state(cat, 0, &|f: usize| read.get(&f).copied())
        };
        let new = [(0, h("Ready")), (1, h("NotReady")), (2, 0), (3, 0), (4, 0)];
        assert_eq!(of(&cat, &new), Some(GroupState::NotDone));
        let mut early = new;
        early[4].1 = 1;
        assert_eq!(of(&cat, &early), Some(GroupState::Part), "its reward's chest opened before it was begun");
        // (a part with no chapter: done once that one is open too)
        cat.groups[0].steps.clear();
        assert_eq!(of(&cat, &[(2, 1), (3, 1), (4, 0)]), Some(GroupState::Part));
        assert_eq!(of(&cat, &[(2, 1), (3, 1), (4, 1)]), Some(GroupState::Done));
    }

    #[test]
    fn undone_is_a_new_games_start_and_done_leaves_what_starts_on() {
        let mut cat = catalog();
        cat.flags.push(Flag { starts_on: true, ..flag("ForestTemple_FireOn", Kind::Bool) });
        cat.groups[0].flags.push(5);
        for fire in [0, 1] {
            let read = values(&[(0, h("Ready")), (1, h("NotReady")), (2, 0), (3, 0), (4, 0), (5, fire)]);
            let p = plan(&cat, 0, true, &|f: usize| read.get(&f).copied());
            assert!(p.contains(&Change::Flag { flag: 2, value: 1 }));
            assert!(!p.iter().any(|c| matches!(c, Change::Flag { flag: 5, .. })), "done leaves the fire ({p:?})");
        }
        let read = values(&[(0, h("Complete")), (1, h("Ready")), (2, 1), (3, 1), (4, 1), (5, 0)]);
        let v = |f: usize| read.get(&f).copied();
        let p = plan(&cat, 0, false, &v);
        assert!(p.contains(&Change::Flag { flag: 5, value: 1 }), "not done lights it again ({p:?})");
        // (what it asks, made: not done, with nothing more to ask)
        let mut after = read.clone();
        for c in &p {
            if let Change::Flag { flag, value } = c {
                after.insert(*flag, *value);
            }
        }
        let v = |f: usize| after.get(&f).copied();
        assert_eq!(state(&cat, 0, &v), Some(GroupState::NotDone));
        assert!(!plan(&cat, 0, false, &v).iter().any(|c| matches!(c, Change::Flag { .. })));
    }

    #[test]
    fn a_chapter_further_on_is_not_moved_back_by_done_nor_on_by_undone() {
        let cat = catalog();
        let read = values(&[(0, h("Complete")), (1, h("Step01"))]);
        let v = |f: usize| read.get(&f).copied();
        assert!(plan(&cat, 0, true, &v).iter().all(|c| !matches!(c, Change::Flag { flag: 0 | 1, .. })));
        // (the fire's undone rests at Ready: the forest it waits for is complete)
        let p = plan(&cat, 1, false, &v);
        assert_eq!(p, vec![Change::Flag { flag: 1, value: h("Ready") }]);
    }

    #[test]
    fn the_stones_move_the_door_of_time_between_step02_and_step03() {
        let steps: &[&str] = &["NotReady", "Ready", "Step01", "Step02", "Step2_1", "Srep2_1_1", "Step2_2", "Step03"];
        let mut cat = catalog();
        cat.flags.push(flag("Step_DoorOfTime", Kind::Enum));
        cat.chapters.push(chapter(5, steps));
        cat.stones = Some(Stones {
            door: 2,
            fire: 0,
            water: 1,
            step02: 3,
            step21: Some(4),
            srep211: Some(5),
            step22: Some(6),
            step03: 7,
        });
        cat.depends.clear();
        let read = values(&[(0, h("NotReady")), (1, h("Complete")), (5, h("Step02"))]);
        let v = |f: usize| read.get(&f).copied();
        let p = plan(&cat, 0, true, &v);
        assert!(p.contains(&Change::Flag { flag: 5, value: h("Step03") }), "both stones: Step03 ({p:?})");
        let read = values(&[(0, h("NotReady")), (1, h("NotReady")), (5, h("Step02"))]);
        let v = |f: usize| read.get(&f).copied();
        let p = plan(&cat, 1, true, &v);
        assert!(p.contains(&Change::Flag { flag: 5, value: h("Step2_2") }), "the Zora Sapphire's alone ({p:?})");
    }
}
