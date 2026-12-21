//! The two slot choosers, over any number of slots: the autosave's slot (Save_ChooseSlot, `f_830506a0`) and the
//! manual save's (SeqQueryGameDataGetManualSaveIndex, `f_83310630`: its "Index"). Pure: records in, a slot out, no
//! game; at 6 slots, with the parameters the game has, each gives the game's own answer (the tests hold a model of the
//! game's functions as read and compare the two over named and random cases). [`crate::slots`] reads the records from
//! the game and writes the answer where the game's function writes it.
//!
//! The game's rules, as read:
//!
//! **The autosave** (the request in x0). Over the 6 slots of the active array, usable records only: an autosave joins
//! a list; the first other record is M, kept out; any later one joins the list too. The list is put in order newest
//! first (`f_80bce620`, stable). Then, the first that answers:
//! 1. the first record of the list that is not an autosave (`+472` bit 0 clear): a second manual save is overwritten;
//! 2. the request's same-place bit: the first of the list with `+1435 == 1` whose place contains the current place
//!    (an empty current place is in every place). This one wins over 1 when both answer;
//! 3. the first of the list saved in the same year, month, day and hour as now, and (minutes * 60 + seconds) since
//!    then, unsigned, below the request's window; a `+1435 == 1` record whose place contains the current one is passed
//!    over, unless the same-place bit;
//! 4. a full list, as many as the limit (6, or 5 beside M): the newest when its date is later than the clock's; else
//!    from the oldest towards the newest, the first that 3's place test does not protect (none: -1);
//! 5. else the lowest slot neither M nor in the list (an empty list: 0, or 1 when M is 0).
//!
//! **The manual save**. The first usable record that is not an autosave gives its slot at once (the manual save is
//! overwritten). Else the autosaves, newest first: all 6 autosaves, from the oldest towards the newest, the first the
//! place test does not protect, the newest always; else the lowest slot no autosave holds (none: 0).
//!
//! **More slots** ([`choose_auto`]'s `many_manual`): a manual save is never an autosave's to take; autosaves rotate
//! through `auto_limit` slots, and a free slot is any slot no usable record holds.

use std::cmp::Ordering;

/// One slot's caption record, as the choosers read it (the record's fields: [`crate::layout`]).
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Rec {
    /// `+4`: the slot number.
    pub slot: i32,
    /// `+640` bit 0: it holds a save. An unusable record is passed over entirely.
    pub usable: bool,
    /// `+472`, the byte: an autosave when it is 1 (rule 1 tests bit 0).
    pub autosave: u8,
    /// `+1435`, the byte: 1 puts the record's place under the place tests.
    pub flag1435: u8,
    /// `+560`: the place string, read only for usable `+1435 == 1` records (empty otherwise).
    pub place: String,
    /// `+448` to `+468`: year, month, day, hour, minute, second.
    pub date: [u32; 6],
    /// `f_809d25e0` of the record: its date is later than the clock's now.
    pub in_future: bool,
}

/// The clock's now and the current place (`f_805aaac0`).
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Now {
    /// Year, month, day, hour, minute, second.
    pub date: [u32; 6],
    /// The current place string (empty: every place has it).
    pub place: String,
}

/// The autosave request's fields the choice reads.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct AutoReq {
    /// `+5` bit 4: the same-place rule.
    pub near_place: bool,
    /// `+12`: seconds within the same hour that a save counts as the same one.
    pub window: u32,
}

/// `f_80bce620`, the records' order: `Greater` when `a` goes after `b` (older, or unusable beside a usable one).
/// Usable records by date, newest first (each field compared signed); unusable ones after, by slot number.
#[must_use]
pub fn date_cmp(a: &Rec, b: &Rec) -> Ordering {
    match (a.usable, b.usable) {
        (false, true) => Ordering::Greater,
        (true, false) => Ordering::Less,
        (false, false) => a.slot.cmp(&b.slot),
        (true, true) => {
            for (x, y) in a.date.iter().zip(&b.date) {
                // (signed, as the game compares; a later field sorts first)
                match (*y as i32).cmp(&(*x as i32)) {
                    Ordering::Equal => {}
                    o => return o,
                }
            }
            Ordering::Equal
        }
    }
}

/// The place test: `cur` empty, or `cur` inside `rec_place` (a `cur` longer than it never is).
#[must_use]
pub fn place_match(rec_place: &str, cur: &str) -> bool {
    cur.is_empty() || (rec_place.len() >= cur.len() && rec_place.contains(cur))
}

/// The first usable record that is not an autosave: its slot (the game's M), or -1.
#[must_use]
pub fn first_manual(recs: &[Rec]) -> i32 {
    recs.iter().find(|r| r.usable && r.autosave != 1 && r.slot >= 0).map_or(-1, |r| r.slot)
}

/// Whether the place test protects `r`: `+1435 == 1` and its place contains the current one.
fn protected(r: &Rec, place: &str) -> bool {
    r.flag1435 == 1 && place_match(&r.place, place)
}

/// The list in order, newest first, stable (the game's shaker sort swaps only records strictly out of order).
fn sort(list: &mut [&Rec]) {
    list.sort_by(|a, b| date_cmp(a, b));
}

/// The lowest slot of `0..n` that no record of `held` holds, or -1.
fn lowest_free(held: &[&Rec], n: i32) -> i32 {
    (0..n).find(|s| !held.iter().any(|r| r.slot == *s)).unwrap_or(-1)
}

/// Rule 4, the full list.
fn full_auto(list: &[&Rec], req: AutoReq, now: &Now) -> i32 {
    if let Some(first) = list.first()
        && first.usable
        && first.in_future
        && first.slot != -1
    {
        return first.slot;
    }
    list.iter().rev().find(|r| r.usable && (req.near_place || !protected(r, &now.place))).map_or(-1, |r| r.slot)
}

/// The autosave's slot over `recs` (the record of each slot, unusable where there is none). `auto_limit`: how many
/// autosaves are kept before the oldest is replaced (the game's: 6, or 5 beside a manual save). `many_manual` false
/// keeps the game's rules; true never chooses a manual save (more slots). -1: no slot fits (the game writes -1 then).
#[must_use]
pub fn choose_auto(recs: &[Rec], req: AutoReq, now: &Now, auto_limit: usize, many_manual: bool) -> i32 {
    let n = i32::try_from(recs.len()).unwrap_or(i32::MAX);
    if n == 0 {
        return -1;
    }
    let mut list: Vec<&Rec> = Vec::with_capacity(recs.len());
    let mut usable: Vec<&Rec> = Vec::with_capacity(recs.len());
    let mut m = -1;
    for r in recs.iter().filter(|r| r.usable) {
        usable.push(r);
        if r.autosave == 1 {
            list.push(r);
        } else if many_manual {
            // (a manual save is never an autosave's to take)
        } else if m < 0 {
            m = r.slot;
        } else {
            list.push(r);
        }
    }
    sort(&mut list);

    let mut slot = -1;
    if !many_manual && let Some(r) = list.iter().find(|r| r.autosave & 1 == 0) {
        slot = r.slot; // 1
    }
    if req.near_place
        && let Some(r) = list.iter().find(|r| protected(r, &now.place))
    {
        slot = r.slot; // 2
    }
    if slot != -1 {
        return slot;
    }

    for r in &list {
        // 3
        if r.date[..4] != now.date[..4] {
            continue;
        }
        let since =
            now.date[4].wrapping_sub(r.date[4]).wrapping_mul(60).wrapping_add(now.date[5].wrapping_sub(r.date[5]));
        if since >= req.window || (!req.near_place && protected(r, &now.place)) {
            continue;
        }
        if r.slot != -1 {
            return r.slot;
        }
        break; // (the game leaves the walk at a slot of -1)
    }

    let full = if many_manual { list.len() >= auto_limit } else { list.len() == auto_limit };
    if !list.is_empty() && full {
        return full_auto(&list, req, now); // 4
    }
    let slot = lowest_free(&usable, n); // 5 (the game's: M and the list are every usable record)
    if slot == -1 && many_manual && !list.is_empty() {
        return full_auto(&list, req, now); // (manual saves fill the rest)
    }
    slot
}

/// The manual save's slot over `recs`: `picked` when it is a slot (the player's choice in the list); else the game's
/// rule: the first usable manual save's slot; else the lowest slot no autosave holds; all autosaves: from the oldest,
/// the first the place test does not protect, else the newest. -1: no slot fits.
#[must_use]
pub fn choose_manual(recs: &[Rec], place: &str, picked: i32) -> i32 {
    if picked >= 0 {
        return picked;
    }
    let n = i32::try_from(recs.len()).unwrap_or(i32::MAX);
    if n == 0 {
        return -1;
    }
    let mut list: Vec<&Rec> = Vec::with_capacity(recs.len());
    for r in recs.iter().filter(|r| r.usable) {
        if r.autosave == 1 {
            list.push(r);
            continue;
        }
        if r.slot != -1 {
            return r.slot;
        }
        break; // (a manual record with slot -1 ends the walk)
    }
    sort(&mut list);
    if list.len() == recs.len() {
        for (k, r) in list.iter().enumerate().rev() {
            if k == 0 || !protected(r, place) {
                if r.slot != -1 {
                    return r.slot;
                }
                break;
            }
        }
    }
    if list.is_empty() {
        return 0;
    }
    lowest_free(&list, n)
}

#[cfg(test)]
mod tests {
    use super::*;

    // ---- the game's functions at 6 slots, as read (a model written apart from the port: the shaker sort, the rules)

    fn model_cmp(a: &Rec, b: &Rec) -> i32 {
        if a.usable && b.usable {
            for (x, y) in a.date.iter().zip(&b.date) {
                if (*x as i32) < (*y as i32) {
                    return 1;
                }
                if (*y as i32) < (*x as i32) {
                    return -1;
                }
            }
            return 0;
        }
        if a.usable {
            return -1;
        }
        if b.usable {
            return 1;
        }
        a.slot.cmp(&b.slot) as i32
    }

    fn model_found(rec: &str, cur: &str) -> bool {
        let (r, c) = (rec.as_bytes(), cur.as_bytes());
        if r.len() < c.len() {
            return false;
        }
        if c.is_empty() {
            return true;
        }
        (0..=r.len() - c.len()).any(|i| r[i..i + c.len()] == *c)
    }

    fn model_shaker(l: &mut [&Rec]) {
        if l.len() < 2 {
            return;
        }
        let (mut lo, mut hi) = (0usize, l.len() - 1);
        while lo < hi {
            let mut last = lo;
            for j in lo + 1..=hi {
                if model_cmp(l[j - 1], l[j]) >= 1 {
                    l.swap(j - 1, j);
                    last = j - 1;
                }
            }
            if last <= lo {
                break;
            }
            hi = last;
            let mut first = hi;
            for j in (lo + 1..=hi).rev() {
                if model_cmp(l[j], l[j - 1]) < 0 {
                    l.swap(j - 1, j);
                    first = j;
                }
            }
            if first == hi {
                break;
            }
            lo = first;
        }
    }

    fn model_auto6(r: &[Rec], q: AutoReq, now: &Now) -> i32 {
        let mut l: Vec<&Rec> = Vec::new();
        let mut m = -1;
        for x in r.iter().take(6) {
            if !x.usable {
                continue;
            }
            if x.autosave == 1 {
                l.push(x);
                continue;
            }
            if m < 0 {
                m = x.slot;
                continue;
            }
            l.push(x); // (compared with itself: 0, so it joins the list)
        }
        model_shaker(&mut l);
        let mut s = -1;
        if let Some(x) = l.iter().find(|x| x.usable && x.autosave & 1 == 0) {
            s = x.slot;
        }
        if q.near_place
            && let Some(x) = l.iter().find(|x| x.usable && x.flag1435 == 1 && model_found(&x.place, &now.place))
        {
            s = x.slot;
        }
        if s != -1 {
            return s;
        }
        for x in &l {
            if !x.usable || x.date[..4] != now.date[..4] {
                continue;
            }
            let d =
                now.date[5].wrapping_sub(x.date[5]).wrapping_add(now.date[4].wrapping_sub(x.date[4]).wrapping_mul(60));
            if d >= q.window {
                continue;
            }
            if !q.near_place && x.flag1435 == 1 && model_found(&x.place, &now.place) {
                continue;
            }
            if x.slot != -1 {
                return x.slot;
            }
            break;
        }
        let limit = if m == -1 { 6 } else { 5 };
        if l.len() == limit {
            if l[0].usable && l[0].in_future && l[0].slot != -1 {
                return l[0].slot;
            }
            for x in l.iter().rev() {
                if !x.usable {
                    continue;
                }
                if q.near_place || x.flag1435 != 1 || !model_found(&x.place, &now.place) {
                    return x.slot;
                }
            }
            return -1;
        }
        if l.is_empty() {
            return if m != 0 { 0 } else { 1 };
        }
        (0..6).find(|t| *t != m && !l.iter().any(|x| x.usable && x.slot == *t)).unwrap_or(-1)
    }

    fn model_manual6(r: &[Rec], place: &str) -> i32 {
        let mut l: Vec<&Rec> = Vec::new();
        for x in r.iter().take(6) {
            if !x.usable {
                continue;
            }
            if x.autosave == 1 {
                l.push(x);
                continue;
            }
            if x.slot != -1 {
                return x.slot;
            }
            break;
        }
        model_shaker(&mut l);
        if l.len() == 6 {
            for k in (0..6).rev() {
                let x = l[k];
                if !x.usable {
                    continue;
                }
                if k != 0 && x.flag1435 == 1 && model_found(&x.place, place) {
                    continue;
                }
                if x.slot != -1 {
                    return x.slot;
                }
                break;
            }
        }
        if l.is_empty() {
            return 0;
        }
        (0..6).find(|t| !l.iter().any(|x| x.usable && x.slot == *t)).unwrap_or(-1)
    }

    // ---- records

    fn rec(slot: i32, autosave: u8, day: u32, hour: u32, minute: u32, second: u32) -> Rec {
        Rec { slot, usable: true, autosave, date: [2026, 5, day, hour, minute, second], ..Rec::default() }
    }
    fn none(slot: i32) -> Rec {
        Rec { slot, ..Rec::default() }
    }
    fn placed(mut r: Rec, place: &str) -> Rec {
        r.flag1435 = 1;
        r.place = place.to_owned();
        r
    }
    fn now() -> Now {
        Now { date: [2026, 5, 10, 12, 30, 0], place: "Kakariko".to_owned() }
    }

    #[test]
    fn reuse_window_is_evaluated_when_the_chooser_runs() {
        let slots = [rec(0, 1, 9, 0, 0, 0), rec(1, 0, 9, 0, 0, 0), rec(2, 1, 10, 12, 30, 0), none(3), none(4), none(5)];
        let choose = |age, window| {
            let mut time = now();
            time.date[5] = age;
            choose_auto(&slots, AutoReq { near_place: false, window }, &time, 5, true)
        };
        assert_eq!(choose(4, 0), 3);
        assert_eq!(choose(4, 30), 2);
        assert_eq!(choose(29, 30), 2);
        assert_eq!(choose(30, 30), 3);
        assert_eq!(choose(35, 30), 3);
        assert_eq!(choose(35, 40), 2);
        // A request held for two seconds crosses the boundary.
        assert_eq!((choose(29, 30), choose(31, 30)), (2, 3));
    }

    /// The game's answer at 6: the port with the game's parameters, checked against the model.
    fn game_auto(r: &[Rec], near: bool, window: u32, now: &Now) -> i32 {
        let q = AutoReq { near_place: near, window };
        let limit = if first_manual(r) == -1 { 6 } else { 5 };
        let a = choose_auto(r, q, now, limit, false);
        let b = model_auto6(r, q, now);
        assert_eq!(a, b, "auto at 6: the port {a}, the model {b}: {r:?}, {q:?}, {now:?}");
        a
    }
    fn game_manual(r: &[Rec], place: &str) -> i32 {
        let (a, b) = (choose_manual(r, place, -1), model_manual6(r, place));
        assert_eq!(a, b, "manual at 6: the port {a}, the model {b}: {r:?}, {place:?}");
        a
    }

    #[test]
    fn the_named_cases_at_six() {
        let n = now();
        let auto =
            |expect: i32, near: bool, window: u32, r: [Rec; 6]| assert_eq!(game_auto(&r, near, window, &n), expect);
        let manual = |expect: i32, place: &str, r: [Rec; 6]| assert_eq!(game_manual(&r, place), expect);
        // empty; one manual save; the lowest free slot, with and without M
        auto(0, false, 30, [none(0), none(1), none(2), none(3), none(4), none(5)]);
        manual(0, "", [none(0), none(1), none(2), none(3), none(4), none(5)]);
        auto(1, false, 30, [rec(0, 0, 9, 1, 0, 0), none(1), none(2), none(3), none(4), none(5)]);
        manual(0, "", [rec(0, 0, 9, 1, 0, 0), none(1), none(2), none(3), none(4), none(5)]);
        auto(
            3,
            false,
            30,
            [rec(0, 1, 9, 1, 0, 0), rec(1, 1, 9, 2, 0, 0), rec(2, 0, 9, 3, 0, 0), none(3), none(4), none(5)],
        );
        auto(
            2,
            false,
            30,
            [rec(0, 1, 9, 1, 0, 0), rec(1, 1, 9, 2, 0, 0), none(2), rec(3, 1, 9, 3, 0, 0), none(4), none(5)],
        );
        manual(2, "", [rec(0, 1, 9, 1, 0, 0), rec(1, 1, 9, 2, 0, 0), rec(2, 0, 9, 3, 0, 0), none(3), none(4), none(5)]);
        manual(3, "", [rec(0, 1, 9, 1, 0, 0), rec(1, 1, 9, 2, 0, 0), rec(2, 1, 9, 3, 0, 0), none(3), none(4), none(5)]);
        auto(
            5,
            false,
            30,
            [
                rec(0, 0, 9, 1, 0, 0),
                rec(1, 1, 9, 2, 0, 0),
                rec(2, 1, 9, 3, 0, 0),
                rec(3, 1, 9, 4, 0, 0),
                rec(4, 1, 9, 5, 0, 0),
                none(5),
            ],
        );
        // 1: the second manual save
        auto(
            4,
            false,
            30,
            [rec(0, 1, 9, 1, 0, 0), rec(1, 0, 9, 2, 0, 0), none(2), none(3), rec(4, 0, 9, 3, 0, 0), none(5)],
        );
        auto(
            3,
            false,
            30,
            [none(0), rec(1, 0, 9, 2, 0, 0), none(2), rec(3, 0, 9, 9, 0, 0), rec(4, 0, 9, 3, 0, 0), none(5)],
        );
        auto(
            4,
            false,
            30,
            [none(0), rec(1, 0, 9, 2, 0, 0), none(2), rec(3, 0, 9, 1, 0, 0), rec(4, 0, 9, 3, 0, 0), none(5)],
        );
        manual(1, "", [rec(0, 1, 9, 1, 0, 0), rec(1, 0, 9, 2, 0, 0), none(2), none(3), rec(4, 0, 9, 3, 0, 0), none(5)]);
        // (+472 == 3: no autosave for the list, yet bit 0 keeps rule 1 from taking it)
        auto(2, false, 30, [rec(0, 0, 9, 1, 0, 0), rec(1, 3, 9, 2, 0, 0), none(2), none(3), none(4), none(5)]);
        // 2: the place rule, and its win over 1
        let kv = || placed(rec(0, 1, 9, 1, 0, 0), "Kakariko Village");
        auto(0, true, 30, [kv(), rec(1, 0, 9, 2, 0, 0), none(2), none(3), rec(4, 0, 9, 3, 0, 0), none(5)]);
        auto(4, false, 30, [kv(), rec(1, 0, 9, 2, 0, 0), none(2), none(3), rec(4, 0, 9, 3, 0, 0), none(5)]);
        let lw = placed(rec(0, 1, 9, 1, 0, 0), "Lost Woods");
        auto(4, true, 30, [lw, rec(1, 0, 9, 2, 0, 0), none(2), none(3), rec(4, 0, 9, 3, 0, 0), none(5)]);
        auto(
            2,
            true,
            30,
            [placed(rec(0, 1, 9, 1, 0, 0), "Kak"), rec(1, 1, 9, 2, 0, 0), none(2), none(3), none(4), none(5)],
        );
        auto(
            1,
            true,
            30,
            [
                placed(rec(0, 1, 9, 1, 0, 0), "Zora"),
                placed(rec(1, 1, 9, 2, 0, 0), "Kakariko"),
                none(2),
                none(3),
                none(4),
                none(5),
            ],
        );
        auto(
            1,
            true,
            30,
            [
                placed(rec(0, 1, 9, 1, 0, 0), "Zora's Domain"),
                placed(rec(1, 1, 9, 2, 0, 0), "Old Kakariko"),
                placed(rec(2, 1, 9, 0, 0, 0), "Kakariko"),
                none(3),
                none(4),
                none(5),
            ],
        );
        let empty = Now { place: String::new(), ..now() };
        let r = [rec(0, 1, 9, 1, 0, 0), placed(rec(1, 1, 9, 2, 0, 0), ""), none(2), none(3), none(4), none(5)];
        assert_eq!(game_auto(&r, true, 30, &empty), 1, "an empty current place is in every place");
        assert_eq!(game_auto(&r, false, 30, &empty), 2, "without bit 4 no place rule");
        // 3: the same-hour window and its edges
        auto(0, false, 30, [rec(0, 1, 10, 12, 29, 40), rec(1, 1, 10, 11, 0, 0), none(2), none(3), none(4), none(5)]);
        auto(2, false, 20, [rec(0, 1, 10, 12, 29, 40), rec(1, 1, 10, 11, 0, 0), none(2), none(3), none(4), none(5)]);
        auto(0, false, 21, [rec(0, 1, 10, 12, 29, 40), rec(1, 1, 10, 11, 0, 0), none(2), none(3), none(4), none(5)]);
        auto(0, false, 2, [rec(0, 1, 10, 12, 29, 59), none(1), none(2), none(3), none(4), none(5)]);
        auto(1, false, 1, [rec(0, 1, 10, 12, 29, 59), none(1), none(2), none(3), none(4), none(5)]);
        auto(1, false, 3600, [rec(0, 1, 10, 11, 59, 59), none(1), none(2), none(3), none(4), none(5)]);
        auto(1, false, 3600, [rec(0, 1, 9, 12, 29, 0), none(1), none(2), none(3), none(4), none(5)]);
        auto(1, false, 3600, [rec(0, 1, 10, 12, 31, 0), none(1), none(2), none(3), none(4), none(5)]);
        auto(0, false, u32::MAX, [rec(0, 1, 10, 12, 0, 0), none(1), none(2), none(3), none(4), none(5)]);
        auto(
            5,
            false,
            60,
            [
                rec(0, 1, 10, 12, 10, 0),
                rec(1, 0, 10, 12, 29, 50),
                rec(2, 1, 9, 3, 0, 0),
                rec(3, 1, 9, 1, 0, 0),
                rec(4, 1, 9, 2, 0, 0),
                none(5),
            ],
        );
        auto(
            0,
            false,
            60,
            [rec(0, 1, 10, 12, 29, 10), rec(1, 1, 10, 12, 28, 50), rec(2, 1, 10, 12, 28, 0), none(3), none(4), none(5)],
        );
        auto(1, false, 60, [rec(0, 1, 10, 12, 29, 10), rec(1, 1, 10, 12, 29, 50), none(2), none(3), none(4), none(5)]);
        // 3 with +1435: the place test passes over a matching record, takes another; bit 4 takes it
        let kv5 = || placed(rec(0, 1, 10, 12, 29, 50), "Kakariko Village");
        auto(1, false, 30, [kv5(), none(1), none(2), none(3), none(4), none(5)]);
        let lw5 = || placed(rec(0, 1, 10, 12, 29, 50), "Lost Woods");
        auto(0, false, 30, [lw5(), none(1), none(2), none(3), none(4), none(5)]);
        auto(0, true, 30, [lw5(), none(1), none(2), none(3), none(4), none(5)]);
        auto(
            1,
            false,
            30,
            [
                placed(rec(0, 1, 10, 12, 29, 50), "Kakariko"),
                rec(1, 1, 10, 12, 29, 40),
                none(2),
                none(3),
                none(4),
                none(5),
            ],
        );
        // 4: full lists: the oldest; the newest when later than now; protected ones passed over
        auto(
            3,
            false,
            30,
            [
                rec(0, 1, 9, 5, 0, 0),
                rec(1, 1, 9, 4, 0, 0),
                rec(2, 1, 9, 6, 0, 0),
                rec(3, 1, 9, 1, 0, 0),
                rec(4, 1, 9, 2, 0, 0),
                rec(5, 1, 9, 3, 0, 0),
            ],
        );
        let mut r = [
            rec(0, 1, 9, 5, 0, 0),
            rec(1, 1, 9, 4, 0, 0),
            rec(2, 1, 11, 6, 0, 0),
            rec(3, 1, 9, 1, 0, 0),
            rec(4, 1, 9, 2, 0, 0),
            rec(5, 1, 9, 3, 0, 0),
        ];
        r[2].in_future = true;
        assert_eq!(game_auto(&r, false, 30, &n), 2, "the newest, later than now");
        r[2].in_future = false;
        r[3].in_future = true;
        assert_eq!(game_auto(&r, false, 30, &n), 3, "only the newest is asked");
        r[3].in_future = false;
        r[3] = placed(r[3].clone(), "Kakariko Village");
        assert_eq!(game_auto(&r, false, 30, &n), 4, "the oldest protected: the next oldest");
        assert_eq!(game_auto(&r, true, 30, &n), 3, "bit 4: the oldest protected or not");
        r[3].place = "Lost Woods".to_owned();
        assert_eq!(game_auto(&r, false, 30, &n), 3, "another place: no protection");
        for x in &mut r {
            *x = placed(x.clone(), "Kakariko");
        }
        assert_eq!(game_auto(&r, false, 30, &n), -1, "every one protected: no slot");
        assert_eq!(game_manual(&r, "Kakariko"), 2, "the manual save: the newest then");
        assert_eq!(game_manual(&r, "Zora"), 3, "the manual save: the oldest, unprotected");
        r[3].flag1435 = 0;
        assert_eq!(game_manual(&r, "Kakariko"), 3, "the manual save: the oldest unprotected");
        auto(
            1,
            false,
            30,
            [
                rec(0, 0, 9, 9, 0, 0),
                rec(1, 1, 9, 1, 0, 0),
                rec(2, 1, 9, 2, 0, 0),
                rec(3, 1, 9, 3, 0, 0),
                rec(4, 1, 9, 4, 0, 0),
                rec(5, 1, 9, 5, 0, 0),
            ],
        );
        auto(
            5,
            false,
            30,
            [
                rec(0, 1, 9, 3, 0, 0),
                rec(1, 1, 9, 3, 0, 0),
                rec(2, 1, 9, 4, 0, 0),
                rec(3, 1, 9, 5, 0, 0),
                rec(4, 1, 9, 1, 0, 0),
                rec(5, 1, 9, 1, 0, 0),
            ],
        );
        auto(
            0,
            false,
            30,
            [
                rec(5, 1, 9, 3, 0, 0),
                rec(4, 1, 9, 3, 0, 0),
                rec(3, 1, 9, 4, 0, 0),
                rec(2, 1, 9, 5, 0, 0),
                rec(1, 1, 9, 1, 0, 0),
                rec(0, 1, 9, 1, 0, 0),
            ],
        );
    }

    #[test]
    fn random_records_at_six_give_the_games_slot() {
        let mut lcg: u32 = 12345;
        let mut rnd = |n: u32| {
            lcg = lcg.wrapping_mul(1_103_515_245).wrapping_add(12345);
            (lcg >> 8) % n
        };
        let places = ["", "", "Kak", "Kakariko", "Kakariko Village", "Field", "Old Kakariko"];
        let autos = [0u8, 1, 1, 1, 3];
        let windows = [0u32, 1, 30, 60, 90, 3600];
        let currents = ["", "Kak", "Kakariko", "Field"];
        for _ in 0..200_000 {
            let mut order = [0i32, 1, 2, 3, 4, 5];
            for i in (1..6).rev() {
                let j = rnd(i as u32 + 1) as usize;
                order.swap(i, j);
            }
            let r: Vec<Rec> = (0..6)
                .map(|i| {
                    let slot =
                        if rnd(10) != 0 { if rnd(4) != 0 { i } else { order[i as usize] } } else { rnd(6) as i32 };
                    let mut x = rec(slot, autos[rnd(5) as usize], 9 + rnd(2), 11 + rnd(2), 28 + rnd(3), rnd(3) * 29);
                    x.usable = rnd(6) != 0;
                    x.date[0] = 2026 - rnd(8) / 7;
                    x.flag1435 = if rnd(3) == 1 { 1 } else { (rnd(2) * 2) as u8 };
                    x.place = places[rnd(7) as usize].to_owned();
                    x.in_future = rnd(5) == 0;
                    x
                })
                .collect();
            let now =
                Now { date: [2026, 5, 10, 12, 29 + rnd(2), rnd(60)], place: currents[rnd(4) as usize].to_owned() };
            game_auto(&r, rnd(2) == 1, windows[rnd(6) as usize], &now);
            game_manual(&r, &now.place);
        }
    }

    #[test]
    fn nine_autosaves_rotate_through_twelve_slots_past_two_manual_saves() {
        const N: usize = 12;
        const KEEP: usize = 9;
        let mut r: Vec<Rec> = (0..N as i32).map(none).collect();
        r[3] = rec(3, 0, 1, 0, 0, 0);
        r[10] = rec(10, 0, 1, 1, 0, 0);
        let q = AutoReq { near_place: false, window: 30 };
        let mut order = Vec::new();
        let mut wrote = [false; N];
        for step in 0..40u32 {
            let mut now = Now { date: [2026, 6, 1 + step / 24, step % 24, 0, 0], place: "Kakariko".to_owned() };
            let s = choose_auto(&r, q, &now, KEEP, true);
            assert!((0..N as i32).contains(&s) && s != 3 && s != 10, "step {step}: autosave into {s}");
            let autos = r.iter().filter(|x| x.usable && x.autosave == 1).count();
            if (step as usize) < KEEP {
                let fill = [0, 1, 2, 4, 5, 6, 7, 8, 9];
                assert_eq!(s, fill[step as usize], "step {step}: the lowest free slot");
            } else {
                assert_eq!(s, order[step as usize - KEEP], "step {step}: the oldest autosave");
                assert_eq!(autos, KEEP, "step {step}: autosaves before it");
            }
            let mut x = rec(s, 1, now.date[2], now.date[3], 0, 0);
            x.date[1] = 6;
            r[s as usize] = x;
            order.push(s);
            wrote[s as usize] = true;
            now.date[5] = 10;
            assert_eq!(choose_auto(&r, q, &now, KEEP, true), s, "step {step}: the same hour reuses it");
        }
        assert!(!wrote[11] && !wrote[3] && !wrote[10], "slot 11 is past the 9 kept; 3 and 10 are manual saves");
        assert!(r[3].autosave == 0 && r[10].autosave == 0, "the manual saves are as they were");

        let n = now();
        let mut s6 = vec![rec(0, 0, 1, 0, 0, 0), rec(1, 0, 1, 1, 0, 0), none(2), none(3), none(4), none(5)];
        assert_eq!(choose_auto(&s6, q, &n, 5, false), 1, "at 6, the game's way: the second manual save");
        assert_eq!(choose_auto(&s6, q, &n, 6, true), 2, "more slots: a free slot instead");
        s6[1].date = [2026, 5, 10, 12, 29, 50];
        assert_eq!(choose_auto(&s6, q, &n, 6, true), 2, "a manual save in the window is not taken");

        let mut f: Vec<Rec> =
            (0..N as i32).map(|i| if i < 6 { rec(i, 1, 2, i as u32, 0, 0) } else { none(i) }).collect();
        assert_eq!(choose_auto(&f, q, &n, KEEP, true), 6, "6 autosaves of 9: slot 6");
        assert_eq!(choose_manual(&f, "", -1), 6, "the manual save: slot 6 too");
        for (i, x) in f.iter_mut().enumerate() {
            *x = rec(i as i32, u8::from(i >= 10), 2, (N - i) as u32, 0, 0);
        }
        assert_eq!(choose_auto(&f, q, &n, KEEP, true), 11, "no free slot: the oldest autosave");
        for x in &mut f {
            x.autosave = 0;
        }
        assert_eq!(choose_auto(&f, q, &n, KEEP, true), -1, "only manual saves: no slot");
        assert_eq!(choose_manual(&r, "", 7), 7, "the player's pick");
        assert_eq!(choose_manual(&r, "", -1), 3, "no pick: the first manual save");
        for (i, x) in f.iter_mut().enumerate() {
            *x = rec(i as i32, 1, 2, (N - i) as u32, 0, 0);
        }
        f[11] = placed(f[11].clone(), "Kakariko Field");
        assert_eq!(choose_manual(&f, "Kakariko", -1), 10, "12 autosaves: the oldest unprotected");
        assert_eq!(choose_manual(&f, "Zora", -1), 11, "12 autosaves: the oldest");
    }

    #[test]
    fn the_order_and_the_place_test() {
        assert_eq!(date_cmp(&rec(0, 1, 9, 1, 0, 0), &rec(1, 1, 9, 2, 0, 0)), Ordering::Greater, "older after");
        assert_eq!(date_cmp(&none(0), &rec(1, 1, 9, 2, 0, 0)), Ordering::Greater, "unusable after");
        assert_eq!(date_cmp(&none(4), &none(2)), Ordering::Greater, "unusable by slot");
        assert!(place_match("Kakariko Village", "Kakariko") && place_match("x", "") && !place_match("Kak", "Kakariko"));
        assert_eq!(first_manual(&[rec(0, 1, 1, 0, 0, 0), rec(2, 0, 1, 0, 0, 0)]), 2);
        assert_eq!(first_manual(&[rec(0, 1, 1, 0, 0, 0)]), -1);
    }
}
