//! The fake game's pause screen. The registry owns the tabs and action queue as in play.
//! A selection completes the native turn immediately, without a renderer or a guest screen.

use super::{Entry, PageId, REGISTRY, Registry, Scene, inspector::stock_id as name, lock};

const SCREEN: u64 = 1;
/// The Minus menu's panel as the game would show it every frame: seen this far ahead, it stays open until closed.
const PANEL_HELD: i64 = i64::MAX / 4;

/// One visible tab. Mod page ids are local to their owner.
pub enum Page {
    /// The stock tab's stable name, independent of the game's language.
    Stock(&'static str),
    /// A registered tab.
    Mod {
        /// Id of the mod that registered this page.
        owner: String,
        /// Local page id within the owning mod.
        id: String,
        /// Current text of the tab.
        label: String,
    },
}

fn describe(r: &Registry, entry: Entry) -> Page {
    match entry {
        Entry::Stock(id) => Page::Stock(name(id)),
        Entry::Custom(i) => {
            let p = &r.pages[i];
            Page::Mod { owner: p.owner.clone(), id: p.id.clone(), label: p.label.clone() }
        }
    }
}

/// Begin an independent test, even if the previous one ended while the menu was open.
pub fn reset() {
    *lock(&REGISTRY) = Registry::default();
    super::PANEL_PAGE.store(0, std::sync::atomic::Ordering::Relaxed);
    super::PANEL_SEEN.store(0, std::sync::atomic::Ordering::Relaxed);
    super::panel_row_ready(false);
}

/// Visible tabs in the same order used for navigation.
pub fn pages() -> Vec<Page> {
    let r = lock(&REGISTRY);
    r.order.iter().map(|&entry| describe(&r, entry)).collect()
}

/// The fake menu has no renderer to complete a turn. Native animation tests use their own screens.
pub(super) fn settle(scene: &mut Scene) {
    if scene.screen != SCREEN {
        return;
    }
    if let Some(jump) = scene.jump {
        scene.native_turn(jump.from, jump.to, jump.at);
    }
    scene.settled = true;
    scene.motion = None;
    scene.cue = None;
}

/// The current tab, or none while the menu is closed. The Minus menu's are its Map (`map`) and the pages after it.
pub fn active() -> Option<Page> {
    {
        let r = lock(&REGISTRY);
        if r.panel.native.is_some() {
            return Some(match r.panel.selected.and_then(|key| r.pages.iter().position(|p| p.key == key)) {
                Some(i) => describe(&r, Entry::Custom(i)),
                None => Page::Stock(MAP),
            });
        }
    }
    if !super::menu_open() {
        return None;
    }
    let r = lock(&REGISTRY);
    if r.scene.screen != SCREEN {
        return None;
    }
    r.current().map(|i| describe(&r, r.order[i]))
}

const MAP: &str = "map";

/// Open the Minus menu on its Map or one of the pages after it (`open`), or turn to one there: `Ok(false)` when the
/// page is none of these.
fn select_panel(open: bool, owner: Option<&str>, id: &str) -> Result<bool, &'static str> {
    let mut r = lock(&REGISTRY);
    let key = if owner.is_none() && id == MAP {
        None
    } else {
        let Some(page) = r.pages.iter().find(|p| r.panel_has(p.key) && owner == Some(&*p.owner) && p.id == id) else {
            return Ok(false);
        };
        Some(page.key)
    };
    if open {
        drop(r);
        close();
        // (the fake menu's header draws the row at once)
        super::panel_row_ready(true);
        super::panel_update(Some(super::PANEL_MAP), PANEL_HELD);
        r = lock(&REGISTRY);
    } else if r.panel.native.is_none() {
        return Err("open the pause menu before selecting a page");
    }
    r.panel_select(key);
    Ok(true)
}

/// Open the menu or select a visible page on an existing screen.
pub fn select(open: bool, owner: Option<&str>, id: &str) -> Result<(), &'static str> {
    if select_panel(open, owner, id)? {
        return Ok(());
    }
    if !open && !super::menu_open() {
        return Err("open the pause menu before selecting a page");
    }
    let target = {
        let r = lock(&REGISTRY);
        r.order.iter().position(|&entry| match entry {
            Entry::Stock(page) => owner.is_none() && name(page) == id,
            Entry::Custom(i) => owner == Some(r.pages[i].owner.as_str()) && r.pages[i].id == id,
        })
    }
    .ok_or("no visible pause page with that identity")?;
    let now = host_sys::time::now_ns();
    if open {
        // (a fresh pause menu: the Minus menu, if it was open, closes first)
        super::panel_update(None, 0);
        super::started(SCREEN);
        super::header_ready(true);
        super::native(SCREEN, Some(PageId::Items), Some(PageId::Items), None, now);
    }
    let mut r = lock(&REGISTRY);
    if r.scene.screen != SCREEN {
        return Err("open the pause menu before selecting a page");
    }
    let from = r.current().ok_or("no active pause page")?;
    if target != from {
        let entry = r.order[target];
        let _ = r.navigate(entry, target > from, now);
    }
    Ok(())
}

/// End the menu instance, dropping any undelivered footer presses.
pub fn close() {
    super::gone(SCREEN);
    super::panel_update(None, 0);
}

/// Resolve the visible action counted from Back for a click through the fake UI.
pub fn footer_target(index: usize) -> Option<(u64, u64)> {
    if !(super::menu_open() || super::panel_page_shown()) || crate::menus::pause_page_covered() {
        return None;
    }
    let page = super::hosted_page().filter(|page| page.interactive)?;
    let action = page.footer.iter().filter(|a| a.visible).nth(index)?;
    action.enabled.then_some((page.visit, action.input_key))
}

/// Route a bound controller word on the fake pause screen, returning what the game receives.
pub fn filter_held(held: u64) -> u64 {
    filter_controls(held, 0, false).0
}

/// Read a logical pad, the left stick's D-pad direction and the reorder chord together.
pub fn filter_controls(buttons: u64, left: u64, reorder: bool) -> (u64, bool) {
    let input = super::Controls { buttons, left, reorder };
    super::route_read(input, true, host_sys::time::now_ns(), host_sys::movie::playing(), 0, true)
}

/// Press and release a shortcut using the same controller input path as the game.
pub fn press_footer_button(button: usize) {
    if super::menu_open()
        && let Some(&bit) = host_sys::input::HID_BITS.get(button)
    {
        filter_held(1 << bit);
        filter_held(0);
    }
}

#[test]
fn reading_the_fake_pause_selection_cannot_consume_a_pending_native_turn() {
    use super::super::header;
    use crate::layout::menus::PAUSE_BODY_VTABLE;

    let _alone = lock(&crate::menus::PAUSE_TESTS);
    select(true, None, "items").unwrap();
    let now = host_sys::time::now_ns().max(crate::player::seen_ns().unwrap_or_default());
    header::scene_started(SCREEN);
    header::update(&mut crate::call::OwnThread, SCREEN, PAUSE_BODY_VTABLE, now);
    // Stage a native turn before the fake game's normal immediate handoff.
    let jump = super::NativeJump {
        from: PageId::Items,
        to: PageId::System,
        custom: None,
        right: true,
        at: now,
        first_read: None,
    };
    lock(&REGISTRY).scene.jump = Some(jump);
    let read = active();
    let pending = lock(&REGISTRY).scene.jump;
    header::scene_gone(SCREEN);
    close();
    assert!(matches!(read, Some(Page::Stock("items"))));
    assert_eq!(pending, Some(jump));
}

#[test]
fn fake_pause_inspector_turns_complete_without_reading_the_active_page() {
    let _alone = lock(&crate::menus::PAUSE_TESTS);
    let after = super::PagePlacement::After(PageId::Equipment);
    assert!(super::add_page(131, "test", "notes", "Notes", 100.0, after));
    select(true, None, "equipment").unwrap();
    let choose = |key| super::inspector::select_on_screen(SCREEN, key, host_sys::time::now_ns());
    let selected = choose("131");
    let ready = super::hosted_page().is_some_and(|page| page.key == 131 && page.interactive);
    super::set_page_visible(131, false);
    let returned = lock(&REGISTRY).scene.native;
    let changed = choose("collection");
    let stock = lock(&REGISTRY).scene.native;
    super::remove_page(131);
    close();
    assert!(selected && ready, "the inspector's jump hosts an interactive body without a getter");
    assert_eq!(returned, Some(PageId::Equipment), "hiding the page restores its original stock tab");
    assert!(changed);
    assert_eq!(stock, Some(PageId::Collection));
}
