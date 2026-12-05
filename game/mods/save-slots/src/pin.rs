//! The save list's background, pinned.
//!
//! The list screen's layout (`SystemLoadList_00`) is `N_ExceptBG_00 > N_List_00 > {P_ListBg_00, N_SlideList_00,
//! Pa_ScrollBar_00}`: the brown panel `P_ListBg_00` (2640 x 3800, its own y 1320) is the slide list's sibling, and the
//! layout moves it with the scroll (its own y 1320 plus about 436 an entry, eased). It is made for the game's few saves:
//! past them the list scrolls on beyond its bottom edge. With the mod's slots it is kept where it rests, under the cards
//! as they scroll: its own y put back to its first one as its transform is remade (`ui.paneDirty`, the core's, in
//! `f_8154caa0` before bit 6 is tested; the Widescreen mod's handler there runs first). The pane is found by name at the
//! list screen's update (`menu.update`, the core's) and checked again by its layout's and its own name before each
//! write, so a screen gone and its memory reused is let be.
//!
//! A pane table (`[layout+0x80]`, as `Layout_FindPane` `f_8078e2b0` reaches it): `+0x100` the panes (0xb0 each),
//! `+0x13c` the count, `[+0xf8]` the layout file (`+0x18` its name, `[+0x20]` the panes' names); a pane: `+0x18` its
//! table, `+0x6c`, `+0x70` its own place.

use std::sync::Mutex;
use std::sync::atomic::{AtomicU32, AtomicU64, Ordering};

use game_core::locations::Location;
use game_core::mem;
use game_sites::SiteCx;

use crate::config;
use crate::layout as l;
use crate::log;

/// The panel pinned, 0 none.
static PANE: AtomicU64 = AtomicU64::new(0);
/// Its own y at rest (the float's bits).
static REST_Y: AtomicU32 = AtomicU32::new(0);
/// The list screen and pane table it was found for (`menu.update`'s threads).
static SEEN: Mutex<(u64, u64)> = Mutex::new((0, 0));

/// The text at `a`, NUL-ended within `max` bytes.
fn text(a: u64, max: usize) -> Option<String> {
    let mut out = Vec::new();
    for i in 0..max as u64 {
        match mem::read::<u8>(a, i)? {
            0 => return String::from_utf8(out).ok(),
            b => out.push(b),
        }
    }
    None
}

/// Whether `pane` is the list layout's `P_ListBg_00` (its table's file `SystemLoadList_00`).
#[must_use]
pub fn is_panel(pane: u64) -> bool {
    let Some(table) = mem::read_ptr(pane, l::PANE_TABLE) else { return false };
    let (Some(res), Some(panes)) = (mem::read_ptr(table, l::TABLE_RES), mem::read_ptr(table, l::TABLE_PANES)) else {
        return false;
    };
    let (Some(names), Some(count)) = (mem::read_ptr(res, l::RES_PANE_NAMES), mem::read::<u16>(table, l::TABLE_COUNT))
    else {
        return false;
    };
    if panes == 0 || names == 0 || pane < panes || !(pane - panes).is_multiple_of(l::PANE_SIZE) {
        return false;
    }
    let i = (pane - panes) / l::PANE_SIZE;
    i < u64::from(count)
        && mem::read_ptr(res, l::RES_NAME).and_then(|p| text(p, 24)).as_deref() == Some(l::LIST_LAYOUT)
        && mem::read_ptr(names, 8 * i).and_then(|p| text(p, 24)).as_deref() == Some(l::LIST_PANEL)
}

/// `menu.update` (each menu screen's update; x0 the screen): on a list screen (or its pane table) first seen, its
/// panel found and its own y at rest kept.
pub fn on_menu_update(cx: &mut SiteCx<'_, '_>) -> i32 {
    if config::list_on() {
        find(cx.guest().x(0));
    }
    cx.next()
}

fn find(screen: u64) {
    if mem::read::<u64>(screen, 0) != Some(Location::saves_listScreenVtable.addr()) {
        return;
    }
    let Some(table) = mem::read_ptr(screen, l::OVERLAY_LAYOUT).and_then(|lay| mem::read_ptr(lay, l::LAYOUT_TABLE))
    else {
        return;
    };
    {
        let mut seen = SEEN.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        if *seen == (screen, table) {
            return;
        }
        *seen = (screen, table);
    }
    PANE.store(0, Ordering::Release);
    let (Some(panes), Some(count)) = (mem::read_ptr(table, l::TABLE_PANES), mem::read::<u16>(table, l::TABLE_COUNT))
    else {
        return;
    };
    for i in 0..u64::from(count).min(64) {
        let pane = panes + l::PANE_SIZE * i;
        if !is_panel(pane) {
            continue;
        }
        let Some(y) = mem::read::<u32>(pane, l::PANE_OWN_Y) else { return };
        REST_Y.store(y, Ordering::Relaxed);
        PANE.store(pane, Ordering::Release);
        log::debug(format!("save list: its background pinned at y {} (pane {i})", f32::from_bits(y)));
        return;
    }
}

/// `ui.paneDirty` (a pane's dirty bits in w8, the pane in x0; the Widescreen mod's handler first): the panel's
/// transform about to be remade, its own y put back.
pub fn on_pane_dirty(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let pane = g.x(0);
    if g.w(8) & l::DIRTY_TRANSFORM != 0 && pane == PANE.load(Ordering::Acquire) && pane != 0 && is_panel(pane) {
        let _ = mem::write::<u32>(pane, l::PANE_OWN_Y, REST_Y.load(Ordering::Relaxed));
    }
    cx.next()
}

#[cfg(test)]
mod tests {
    use super::*;

    const SCREEN: u64 = 0x8450_0000;
    const LAYOUT: u64 = 0x8450_1000;
    const TABLE: u64 = 0x8450_2000;
    const RES: u64 = 0x8450_3000;
    const NAMES: u64 = 0x8450_4000;
    const TEXT: u64 = 0x8450_5000;
    const PANES: u64 = 0x8451_0000;

    fn put_text(i: u64, t: &str) {
        let mut b = t.as_bytes().to_vec();
        b.push(0);
        assert!(mem::write_bytes(TEXT + 64 * i, 0, &b));
    }

    #[test]
    fn the_panel_is_found_by_its_names_and_checked_again() {
        host_sys::fake::reset();
        host_sys::fake::map(0x8450_0000, 0x2_0000);
        let names = ["RootPane", "N_SystemBG_00", "N_ExceptBG_00", "N_List_00", "P_ListBg_00", "N_SlideList_00"];
        assert!(
            mem::write::<u64>(SCREEN, l::OVERLAY_LAYOUT, LAYOUT) && mem::write::<u64>(LAYOUT, l::LAYOUT_TABLE, TABLE)
        );
        assert!(mem::write::<u64>(TABLE, l::TABLE_PANES, PANES) && mem::write::<u16>(TABLE, l::TABLE_COUNT, 6));
        assert!(mem::write::<u64>(TABLE, l::TABLE_RES, RES) && mem::write::<u64>(RES, l::RES_PANE_NAMES, NAMES));
        put_text(10, "SystemLoadList_00");
        assert!(mem::write::<u64>(RES, l::RES_NAME, TEXT + 640));
        for (i, n) in names.iter().enumerate() {
            let i = i as u64;
            put_text(i, n);
            assert!(mem::write::<u64>(NAMES, 8 * i, TEXT + 64 * i));
            assert!(mem::write::<u64>(PANES + l::PANE_SIZE * i, l::PANE_TABLE, TABLE));
        }
        let panel = PANES + l::PANE_SIZE * 4;
        assert!(is_panel(panel), "P_ListBg_00 of SystemLoadList_00");
        assert!(!is_panel(PANES + l::PANE_SIZE * 5), "the slide list");
        assert!(!is_panel(panel + 8), "not a pane's start");
        put_text(10, "SystemLoadList_01");
        assert!(!is_panel(panel), "another layout at the place");
        put_text(10, "SystemLoadList_00");
        assert!(mem::write::<u64>(SCREEN, 0, 0x1234));
        find(SCREEN);
        assert_eq!(PANE.load(Ordering::Relaxed), 0, "not a list screen: nothing pinned");
    }
}
