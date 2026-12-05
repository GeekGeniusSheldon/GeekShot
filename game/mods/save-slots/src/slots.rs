//! More slots: the caption manager made for N slots, the slot choosers over them, a saved slot's caption refreshed
//! past the 6th, and the save cards drawn for each save they show.
//!
//! The game keeps 6 slots (Master Quest's: the same 6 as `slot_06` to `slot_11`). Its caption manager, what Continue,
//! Load and the save list show of each slot, is one 0xb8-byte object with two arrays of 6 record pointers inside it
//! (normal at +8, Master Quest at +72: `{num i32, max i32, ptrs}`). Its records are made later, one per place up to
//! `max`, and the lists are as long as `max`. So the manager is allocated 16 bytes a slot bigger
//! (`save.captionMgrSize`) and, once constructed, both arrays point into that tail with N places
//! (`save.captionMgrMade`). Master Quest is not handled: `slot_06` and up are normal slots here as well.
//!
//! The list shows its entries on 6 reused cards; a card's base, hearts, Autosave badge and screenshot are drawn into a
//! texture by a capture pane once, so a card reused for a 7th save kept the 1st's picture. The game re-arms a layout's
//! captures with `f_8045b200` (`saves.rearmCaptures`), as another card's fill does at its end; `save.cardFill` does the
//! same for each save card as it is filled.

use std::sync::atomic::{AtomicU32, Ordering};

use game_core::call;
use game_core::locations::Location;
use game_core::mem;
use game_sites::SiteCx;
use guest::GuestCtx;

use crate::choose::{self, AutoReq, Now, Rec};
use crate::config::{self, Boot};
use crate::layout as l;
use crate::log;

// ---- the caption manager, made for N slots (engine callbacks: the game makes it as it boots)

/// `save.captionMgrSize` (replace `mov w0, #0xb8`): the size the manager is allocated with, room for two arrays of N
/// pointers after it when the run has more slots. The instruction's work is done here in every case.
pub fn on_caption_mgr_size(cx: &mut SiteCx<'_, '_>) -> i32 {
    let made_for = config::made(Boot::read());
    let extra = u64::try_from(made_for).unwrap_or(0) * 16;
    cx.guest().set_x(0, l::MGR_SIZE + extra);
    0
}

/// `save.captionMgrMade` (replace `mov x0, x20`, after the constructor): both arrays pointed into the tail, N places
/// each. The instruction's work (x0 = x20) is done here in every case.
pub fn on_caption_mgr_made(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let mgr = g.x(20);
    g.set_x(0, mgr);
    let n = config::made_for();
    if n == 0 || mgr == 0 {
        return 0;
    }
    let n = n as u64;
    let tail = mgr + l::MGR_SIZE;
    let cleared = (0..2 * n).all(|i| mem::write::<u64>(tail, 8 * i, 0));
    let pointed = cleared
        && mem::write::<u64>(mgr, l::MGR_NORMAL + 8, tail)
        && mem::write::<u32>(mgr, l::MGR_NORMAL + 4, n as u32)
        && mem::write::<u64>(mgr, l::MGR_MQ + 8, tail + 8 * n)
        && mem::write::<u32>(mgr, l::MGR_MQ + 4, n as u32);
    if !pointed {
        log::say(format!("save slots: the caption manager's arrays could not be pointed at {n} places: the game's 6"));
        return 0;
    }
    log::say(format!(
        "save slots: the caption manager holds {n} slots (autosaves {}; manual saves in the rest)",
        config::auto_limit()
    ));
    0
}

// ---- the records

/// The caption manager, as the list and the refresh reach it (`[[saves.captionRef]]`), 0 when there is none.
#[must_use]
pub fn caption_manager() -> u64 {
    mem::read_ptr(Location::saves_captionRef.addr(), 0).and_then(|r| mem::read_ptr(r, 0)).unwrap_or(0)
}

/// How many records of the manager's active array hold a save (the array is kept newest first, the empty records
/// after: the game sorts it as it loads and after each save), `None` when it cannot be read.
#[must_use]
pub fn saves_held(mgr: u64) -> Option<u32> {
    let (num, ptrs) = active_array(mgr)?;
    Some(
        (0..u64::from(num))
            .filter(|&i| {
                mem::read_ptr(ptrs, 8 * i).is_some_and(|r| mem::read::<u8>(r, l::REC_USABLE).unwrap_or(0) & 1 != 0)
            })
            .count() as u32,
    )
}

/// Whether the active array has a record with no save in it, a slot a new save can take; `None` when the manager
/// cannot be read.
#[must_use]
pub fn has_free(mgr: u64) -> Option<bool> {
    let (num, _) = active_array(mgr)?;
    Some(saves_held(mgr)? < num)
}

/// The active array of the manager: `(num, ptrs)`.
fn active_array(mgr: u64) -> Option<(u32, u64)> {
    let mq = mem::read::<u8>(mgr, l::MGR_MQ_MODE)? != 0;
    let arr = mgr + if mq { l::MGR_MQ } else { l::MGR_NORMAL };
    let num = mem::read::<u32>(arr, 0)?;
    let ptrs = if num > 0 { mem::read_ptr(arr, 8)? } else { 0 };
    (num <= l::MAX_RECORDS).then_some((num, ptrs))
}

/// Whether the manager is there and ready, as both choosers require: state 4, every record of both arrays in state 5.
fn ready(mgr: u64) -> bool {
    if mgr == 0 || mem::read::<u8>(mgr, l::MGR_STATE) != Some(l::MGR_READY) {
        return false;
    }
    [l::MGR_NORMAL, l::MGR_MQ].iter().all(|&off| {
        let arr = mgr + off;
        let Some(count) = mem::read::<u32>(arr, 0) else { return false };
        if count > l::MAX_RECORDS {
            return false;
        }
        let ptrs = if count > 0 { mem::read_ptr(arr, 8).unwrap_or(0) } else { 0 };
        (0..u64::from(count)).all(|i| {
            mem::read_ptr(ptrs, 8 * i).is_some_and(|r| r != 0 && mem::read::<u8>(r, l::REC_STATE) == Some(l::REC_READY))
        })
    })
}

/// A guest string in a buffer of `cap` bytes, as the game cuts it (its last byte a NUL), at most [`l::PLACE_MAX`] - 1.
fn read_string(ptr: u64, cap: i32) -> String {
    let mut limit = l::PLACE_MAX - 1;
    if let Ok(c) = usize::try_from(cap)
        && c > 0
    {
        limit = limit.min(c - 1);
    }
    let mut out = Vec::new();
    for k in 0..limit as u64 {
        match mem::read::<u8>(ptr, k) {
            Some(0) | None => break,
            Some(b) => out.push(b),
        }
    }
    String::from_utf8_lossy(&out).into_owned()
}

/// The records of slots `0..n` of the active array (an unusable one where there is none), and each one's address.
fn read_records(mgr: u64, n: usize) -> (Vec<Rec>, Vec<u64>) {
    let (count, ptrs) = active_array(mgr).unwrap_or((0, 0));
    let mut recs = Vec::with_capacity(n);
    let mut at = Vec::with_capacity(n);
    for i in 0..n {
        let slot = i as i32;
        let rec = if (i as u32) < count { mem::read_ptr(ptrs, 8 * i as u64).unwrap_or(0) } else { 0 };
        at.push(rec);
        if rec == 0 {
            recs.push(Rec { slot, ..Rec::default() });
            continue;
        }
        let u32_at = |off: u64| mem::read::<u32>(rec, off).unwrap_or(0);
        let byte = |off: u64| mem::read::<u8>(rec, off).unwrap_or(0);
        let mut r = Rec {
            slot: u32_at(l::REC_SLOT) as i32,
            usable: byte(l::REC_USABLE) & 1 != 0,
            autosave: byte(l::REC_AUTOSAVE),
            flag1435: byte(l::REC_FLAG_1435),
            date: core::array::from_fn(|k| u32_at(l::REC_DATE + 4 * k as u64)),
            ..Rec::default()
        };
        if r.usable && r.flag1435 == 1 {
            // (the game reads +560 of these alone)
            let p = mem::read_ptr(rec, l::REC_PLACE).unwrap_or(0);
            r.place = read_string(p, u32_at(l::REC_PLACE_CAP) as i32);
        }
        recs.push(r);
    }
    (recs, at)
}

/// The scratch frame below the hooked function's stack, where the game's functions run.
fn frame(g: &GuestCtx<'_>) -> u64 {
    (g.sp() - l::FRAME_BELOW) & !0xf
}

/// The current place's string (`saves.placeNow`), `None` when the call was refused.
fn place_now(g: &mut GuestCtx<'_>, frame: u64) -> Option<String> {
    let buf = frame + l::FRAME_PLACE;
    let data = frame + l::FRAME_PLACE_DATA;
    if !(mem::write::<u64>(buf, 0, data)
        && mem::write::<u32>(buf, 8, l::FRAME_PLACE_CAP)
        && mem::write::<u8>(data, 0, 0)
        && mem::write::<u8>(data, 127, 0))
    {
        return None;
    }
    call::at_sp(g, Location::saves_placeNow, frame, &[buf]).ok()?;
    let p = mem::read_ptr(buf, 0)?;
    Some(read_string(p, mem::read::<i32>(buf, 8)?))
}

/// The clock's now as calendar fields (`saves.clockNow`, then `saves.calendar` over 1970-01-01, a Thursday, as the
/// game fills it).
fn clock_now(g: &mut GuestCtx<'_>, frame: u64) -> Option<[u32; 6]> {
    let secs = frame + l::FRAME_SECS;
    let cal = frame + l::FRAME_CAL;
    mem::write::<u64>(secs, 0, 0).then_some(())?;
    call::at_sp(g, Location::saves_clockNow, frame, &[secs]).ok()?;
    for (i, v) in [1970u32, 1, 1, 4, 0, 0, 0].iter().enumerate() {
        mem::write::<u32>(cal, 4 * i as u64, *v).then_some(())?;
    }
    call::at_sp(g, Location::saves_calendar, frame, &[secs, cal]).ok()?;
    let f = |k: u64| mem::read::<u32>(cal, 4 * k);
    // (year, month, day, weekday, hour, minute, second: the weekday left out)
    Some([f(0)?, f(1)?, f(2)?, f(4)?, f(5)?, f(6)?])
}

// ---- the choosers' glue (engine callbacks: outcome sites)

/// `save.chooseAuto` (Save_ChooseSlot's entry, can return; x0 the request): the autosave's slot over N, written where
/// the game writes it (`req+0`, `req+4 = 3`), and the function returns. The game's own while the run's counts are the
/// game's, or the manager is not ready, or a call is refused.
pub fn on_choose_auto(cx: &mut SiteCx<'_, '_>) -> i32 {
    if !config::on() {
        return 0;
    }
    let g = cx.guest();
    let req = g.x(0);
    let mgr = mem::read_ptr(Location::saves_manager.addr(), 0).unwrap_or(0);
    if req == 0 || !ready(mgr) {
        return 0;
    }
    let n = config::slot_count() as usize;
    let many_manual = n as i32 > l::GAME_SLOTS;
    let (mut recs, at) = read_records(mgr, n);
    let fr = frame(g);
    let Some(place) = place_now(g, fr) else { return 0 };
    let Some(date) = clock_now(g, fr) else { return 0 };
    let now = Now { date, place };
    for (r, &a) in recs.iter_mut().zip(&at) {
        // (the game asks of the newest alone; asking of each changes nothing)
        if !r.usable {
            continue;
        }
        let Ok(later) = call::at_sp(g, Location::saves_dateLater, fr, &[a]) else { return 0 };
        r.in_future = later & 1 != 0;
    }
    let rq = AutoReq {
        near_place: mem::read::<u8>(req, l::REQ_FLAGS).unwrap_or(0) >> 4 & 1 != 0,
        window: mem::read::<u32>(req, l::REQ_WINDOW).unwrap_or(0),
    };
    let mut limit = config::auto_limit().max(1);
    if !many_manual && choose::first_manual(&recs) != -1 {
        limit -= 1; // (the game's 6, 5 beside a manual save)
    }
    let slot = choose::choose_auto(&recs, rq, &now, usize::try_from(limit).unwrap_or(1), many_manual);
    if !(mem::write::<u32>(req, l::REQ_SLOT, slot as u32) && mem::write::<u8>(req, l::REQ_STATE, l::REQ_CHOSEN)) {
        return 0; // (the request cannot be written: the game's own choice)
    }
    let autos = recs.iter().filter(|r| r.usable && r.autosave == 1).count();
    log::say(format!(
        "save slots: an autosave into slot_{slot:02} ({autos} autosaves of {limit} kept, {n} slots; same-place {}, window {} s)",
        u8::from(rq.near_place),
        rq.window
    ));
    1
}

/// The slot the save list's player picked for the next manual save (-1: none, the game's rule). It stays until set
/// again: the query can be asked more than once for one save. Any thread.
static PICKED: AtomicU32 = AtomicU32::new(u32::MAX);

/// Sets the picked slot (negative: none).
pub fn set_picked(slot: i32) {
    PICKED.store(if slot < 0 { u32::MAX } else { slot as u32 }, Ordering::Relaxed);
}

/// The picked slot, -1 for none.
#[must_use]
pub fn picked() -> i32 {
    match PICKED.load(Ordering::Relaxed) {
        u32::MAX => -1,
        s => s as i32,
    }
}

/// `save.chooseManual` (the manual save query's evaluate, can return; x0 the node): the slot written to the node's
/// output (the pick, else the game's rule over N), with the game's notice of a changed value, and the function returns.
pub fn on_choose_manual(cx: &mut SiteCx<'_, '_>) -> i32 {
    if !config::on() {
        return 0;
    }
    let g = cx.guest();
    let node = g.x(0);
    let mgr = caption_manager();
    if node == 0 || !ready(mgr) {
        return 0; // (the game's function answers 0 then)
    }
    let out = mem::read::<u64>(node, l::QUERY_OUT).unwrap_or(0);
    let dst = out & !3;
    if dst == 0 {
        return 0;
    }
    let n = config::slot_count() as usize;
    let pick = picked();
    let (recs, _) = read_records(mgr, n);
    let manual = recs.iter().any(|r| r.usable && r.autosave != 1);
    let autos = recs.iter().filter(|r| r.usable && r.autosave == 1).count();
    let mut place = String::new();
    if pick < 0 && !manual && autos == n {
        // (asked when all n are autosaves)
        let fr = frame(g);
        let Some(p) = place_now(g, fr) else { return 0 };
        place = p;
    }
    let value = choose::choose_manual(&recs, &place, pick);
    if out & 2 != 0 && mem::read::<u32>(dst, 0) != Some(value as u32) {
        // (the game's notice of a changed value: its TLS word's top bit, set again)
        if let Some(owner) = mem::read_ptr(Location::saves_noticeOwner.addr(), 0).filter(|o| *o != 0) {
            // (nn::os's GetTlsValue and SetTlsValue, as the game calls them: the calling thread's slot)
            let tls = mem::read::<u32>(owner, l::NOTICE_TLS).unwrap_or(0);
            if host_sys::thread::tls_get(tls) >> 31 & 1 != 0 {
                host_sys::thread::tls_set(tls, l::NOTICE_SET);
            }
        }
    }
    if !mem::write::<u32>(dst, 0, value as u32) {
        return 0;
    }
    1
}

// ---- after a save, and the cards

/// `save.captionRefresh` (the refresh's entry, can return; x0 points at the slot just saved): the game looks for that
/// slot's record among the first 6 places only, else the first unused one; past 6 it refreshed a null record. Done
/// here over all N: the record found refreshed, the latest slot set, the arrays sorted again, and "a save exists".
pub fn on_caption_refresh(cx: &mut SiteCx<'_, '_>) -> i32 {
    let n = config::made_for();
    if n == 0 {
        return 0;
    }
    let g = cx.guest();
    let at = g.x(0);
    let mgr = caption_manager();
    let (Some(slot), true) = (mem::read::<u32>(at, 0), mgr != 0) else { return 0 };
    let Some((num, ptrs)) = active_array(mgr) else { return 0 };
    let num = u64::from(num).min(n as u64);
    let place = |i: u64| mem::read_ptr(ptrs, 8 * i).unwrap_or(0);
    let usable = |r: u64| mem::read::<u8>(r, l::REC_USABLE).unwrap_or(0) & 1 != 0;
    let rec = (0..num)
        .map(place)
        .find(|&r| r != 0 && usable(r) && mem::read::<u32>(r, l::REC_SLOT) == Some(slot))
        .or_else(|| (0..num).map(place).find(|&r| r != 0 && !usable(r)));
    let Some(rec) = rec else {
        log::say(format!(
            "save slots: no caption record for slot_{slot:02} after its save ({num} places): its card is not refreshed"
        ));
        return 1;
    };
    // (the slot, as the game passes it on to the record's re-init, which writes it into the record's +4)
    let _ = call::at(g, Location::saves_recordRefresh, &[rec, u64::from(slot)]);
    let rec_slot = u64::from(mem::read::<u32>(rec, l::REC_SLOT).unwrap_or(slot));
    let _ = call::at(g, Location::saves_setLatest, &[mgr, rec_slot]);
    let _ = call::at(g, Location::saves_sortCaptions, &[mgr]);
    let _ = mem::write::<u8>(mgr, l::MGR_HAS_SAVE, 1);
    if mem::read::<u8>(mgr, l::MGR_MQ_MODE) == Some(1) {
        let _ = mem::write::<u8>(mgr, l::MGR_HAS_SAVE_MQ, 1);
    }
    1
}

/// `save.cardFill` (a save card's fill, x0 the card): its captures taken again when it is next drawn. Only with more
/// slots: 6 cards for 6 saves are never reused.
pub fn on_card_fill(cx: &mut SiteCx<'_, '_>) -> i32 {
    if config::made_for() == 0 {
        return cx.next();
    }
    let g = cx.guest();
    let card = g.x(0);
    let layout = if card != 0 { mem::read_ptr(card, l::CARD_LAYOUT).unwrap_or(0) } else { 0 };
    if layout != 0 {
        // (the call puts back the context's registers: the fill's arguments stay)
        let _ = call::at(g, Location::saves_rearmCaptures, &[layout]);
    }
    cx.next()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_place_string_is_cut_as_the_game_cuts_it() {
        host_sys::fake::reset();
        host_sys::fake::map(0x8400_0000, 0x1000);
        assert!(mem::write_bytes(0x8400_0000, 0, b"Kakariko Village\0"));
        assert_eq!(read_string(0x8400_0000, 0x80), "Kakariko Village");
        assert_eq!(read_string(0x8400_0000, 5), "Kaka", "its last byte the NUL");
        assert_eq!(read_string(0x8400_0000, -1), "Kakariko Village", "a capacity of none: to the NUL");
        assert_eq!(read_string(0, 0x80), "", "no string");
    }

    #[test]
    fn the_pick_is_kept_until_set_again() {
        set_picked(7);
        assert_eq!(picked(), 7);
        assert_eq!(picked(), 7, "asked twice for one save");
        set_picked(-3);
        assert_eq!(picked(), -1, "a negative pick is none");
    }
}
