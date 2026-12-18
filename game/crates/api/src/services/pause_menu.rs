//! `game.pauseMenu` owns the handles for System buttons, registered pages and their footer actions.
//! The game queues presses by key. Only handles still live on the next script frame receive them.

use std::collections::{BTreeMap, VecDeque};

use game_core::menus::pause_pages::{self, FooterChange, PageId, PagePlacement};
use game_core::pause_buttons;
use game_sites::MainThread;

use crate::bindings::{
    EventId, GameMode, GamePauseMenuApi, HandleType, PadButton, PauseMenuAfterTab, PauseMenuButtonApi,
    PauseMenuButtonOptions, PauseMenuFooterButtonApi, PauseMenuFooterOptions, PauseMenuFooterShortcut,
    PauseMenuPageApi, PauseMenuPageEvent, PauseMenuPageOptions, PauseMenuPagePlacement, PauseMenuPress,
    PauseMenuStockTab, Permission,
};
use crate::call::{CallCx, HeapCharge, ModId};
use crate::error::{ApiError, ApiResult};
use crate::journal::LiveKey;
use crate::script::ScriptHost;
use crate::value::{Handle, ToValue};

use super::Services;
use super::slots::Slots;

// Charge for the slot and game-side registration, including room for a full
// caption after a rename. Pages also carry their tab order, shortcuts and footer storage.
const PAGE_BYTES: usize = 640;
const FOOTER_BYTES: usize = 320;

/// A page owns its footer actions. System buttons live independently.
pub(crate) struct PauseMenuService {
    buttons: Slots<LiveKey>,
    pages: Slots<HeapCharge>,
    // One undo per owner so stopping a mod never rebuilds its footer for every button.
    page_owners: BTreeMap<ModId, LiveKey>,
    active: Option<(u64, u64)>,
    footer_buttons: Slots<FooterRegistration>,
    // An earlier callback can still cancel a press in the batch taken from the game.
    dispatch: VecDeque<u64>,
}

struct FooterRegistration {
    page: Handle,
    _charge: HeapCharge,
}

impl Default for PauseMenuService {
    fn default() -> Self {
        Self {
            buttons: Slots::new(HandleType::PauseMenuButton, pause_buttons::SLOTS),
            pages: Slots::new(HandleType::PauseMenuPage, u32::MAX as usize),
            page_owners: BTreeMap::new(),
            active: None,
            footer_buttons: Slots::new(HandleType::PauseMenuFooterButton, u32::MAX as usize),
            dispatch: VecDeque::new(),
        }
    }
}

impl PauseMenuService {
    fn set_grant(&mut self, ui: &mut super::ui::UiService, id: &str, granted: bool) {
        pause_pages::set_owner_grant(id, granted);
        if granted {
            ui.pause_granted(id);
        }
        for (handle, owner, _) in self.buttons.iter() {
            if owner.as_str() == id {
                pause_buttons::set_grant(key_of(handle), granted);
            }
        }
        if !granted
            && let Some((_, key)) = self.active
            && self.pages.iter().any(|(h, owner, _)| owner.as_str() == id && key_of(h) == key)
        {
            self.active = None;
            self.dispatch.clear();
        }
    }

    fn check_page(&self, owner: &ModId, page: Handle) -> ApiResult<()> {
        self.pages.get(owner, page).map(|_| ()).ok_or_else(|| ApiError::stale("pause page"))
    }

    fn footer(&self, owner: &ModId, button: Handle) -> ApiResult<&FooterRegistration> {
        self.footer_buttons.get(owner, button).ok_or_else(|| ApiError::stale("pause footer button"))
    }
}

/// The game side's key of a handle (never 0: a handle's generation never is).
fn key_of(h: Handle) -> u64 {
    u64::from(h.id) << 32 | u64::from(h.generation)
}

fn handle_for<T>(slots: &Slots<T>, key: u64) -> Option<Handle> {
    slots.iter().find_map(|(h, _, _)| (key_of(h) == key).then_some(h))
}

impl Services {
    /// Apply the player's switches before the UI and handle queues drain. Regranting restores
    /// registrations in place, without selecting a page or reviving an earlier press.
    pub(super) fn pause_menu_permissions(&mut self) {
        let menu = self.pause_menu.get_mut();
        for (id, granted) in self.perms.get_mut().changes_to(Permission::UiPausemenu) {
            menu.set_grant(self.ui.get_mut(), id, granted);
        }
    }

    /// Stopping or restarting the tested mod changes its runner's grants without a permission switch.
    pub(super) fn pause_menu_followers(&mut self, id: &ModId) {
        let perms = self.perms.get_mut();
        for runner in perms.followers(id.as_str()) {
            let granted = perms.delivers(runner, Permission::UiPausemenu);
            self.pause_menu.get_mut().set_grant(self.ui.get_mut(), runner, granted);
        }
    }

    /// Validate saved event references against the live registration before allocating a listener.
    pub fn check_handle_subscription(&self, owner: &ModId, handle: Handle) -> ApiResult<()> {
        if handle.ty == HandleType::PauseMenuPage as u16 {
            self.pause_menu.borrow().check_page(owner, handle)?;
        } else if handle.ty == HandleType::PauseMenuFooterButton as u16 {
            self.pause_menu.borrow().footer(owner, handle)?;
        }
        Ok(())
    }

    /// The System button presses since the last frame, each to its button.
    pub(crate) fn pause_menu_step(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost) {
        // (with no button now, still run: the host is told where the cursor is)
        let playing = self.game_mode() == GameMode::Play;
        let pressed = pause_buttons::frame(playing);
        let frame = self.frame_no();
        for key in pressed {
            if let Some(h) = handle_for(&self.pause_menu.get_mut().buttons, key) {
                let payload = PauseMenuPress { frame }.to_value();
                scripts.fire_handle(main, self, EventId::PauseMenuButtonPressed as u16, h, &payload);
            }
        }
    }

    /// The active body and its actions, after the game's pause event and title menu events.
    pub(crate) fn pause_pages_step(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost) {
        let frame = self.frame_no();
        // An exit listener can hide or release the incoming tab. Resolve its body
        // and handle after that listener has had a chance to change the registry.
        let mut current = pause_pages::step_page();
        let previous = self.pause_menu.get_mut().active;
        if previous != current {
            let payload = PauseMenuPageEvent { frame }.to_value();
            if let Some((_, key)) = previous
                && let Some(h) = handle_for(&self.pause_menu.get_mut().pages, key)
            {
                scripts.fire_handle(main, self, EventId::PauseMenuPageOnExit as u16, h, &payload);
                current = pause_pages::active_page();
            }
            self.pause_menu.get_mut().active = current;
            if let Some((_, key)) = current
                && let Some(h) = handle_for(&self.pause_menu.get_mut().pages, key)
            {
                scripts.fire_handle(main, self, EventId::PauseMenuPageOnEnter as u16, h, &payload);
            }
        }
        let (visit, presses) = pause_pages::take_footer_presses();
        self.pause_menu.get_mut().dispatch = presses.into();
        while let Some(key) = self.pause_menu.get_mut().dispatch.pop_front() {
            if let Some((_, page)) = current
                && let Some(h) = handle_for(&self.pause_menu.get_mut().footer_buttons, key)
                && pause_pages::footer_action_available(visit, page, key)
            {
                let payload = PauseMenuPress { frame }.to_value();
                scripts.fire_handle(main, self, EventId::PauseMenuFooterButtonPressed as u16, h, &payload);
            }
        }
    }

    fn pause_pages_gone(&self, id: &ModId) {
        let mut menu = self.pause_menu.borrow_mut();
        pause_pages::remove_owner(id.as_str());
        menu.page_owners.remove(id);
        let pages = menu.pages.remove_owner(id);
        menu.footer_buttons.remove_owner(id);
        if let Some((_, key)) = menu.active
            && pages.iter().any(|(h, _)| key_of(*h) == key)
        {
            menu.active = None;
            menu.dispatch.clear();
        }
    }

    fn change_footer(&self, cx: &CallCx<'_>, button: Handle, change: FooterChange<'_>) -> ApiResult<()> {
        cx.main()?;
        let mut menu = self.pause_menu.borrow_mut();
        let page = menu.footer(cx.mod_id, button)?.page;
        match change {
            FooterChange::Label(label) => label_ok(label)?,
            FooterChange::Enabled(false) | FooterChange::Visible(false) => {
                menu.dispatch.retain(|&key| key != key_of(button));
            }
            _ => {}
        }
        pause_pages::change_footer_action(key_of(page), key_of(button), change);
        Ok(())
    }

    /// A button taken away: its live effect's key, if it was there.
    fn pause_button_give(&self, id: &ModId, h: Handle) -> Option<LiveKey> {
        let mut p = self.pause_menu.borrow_mut();
        let live = p.buttons.remove(id, h)?;
        pause_buttons::remove(key_of(h));
        Some(live)
    }
}

/// Tabs and buttons use the same single-line label limits.
fn label_ok(label: &str) -> ApiResult<()> {
    if label.is_empty() || label.len() > pause_buttons::LABEL_MAX || label.chars().any(char::is_control) {
        return Err(ApiError::argument(format!(
            "a pause menu label is one line of 1 to {} bytes",
            pause_buttons::LABEL_MAX
        )));
    }
    Ok(())
}

impl GamePauseMenuApi for Services {
    fn add_page(
        &self,
        cx: &mut CallCx<'_>,
        options: &PauseMenuPageOptions,
        placement: &PauseMenuPagePlacement,
    ) -> ApiResult<Handle> {
        let main = cx.main()?;
        if !pause_pages::pages_available() {
            return Err(ApiError::not_available("game.pauseMenu.addPage"));
        }
        label_ok(&options.label)?;
        if !pause_pages::valid_page_id(&options.id) {
            return Err(ApiError::argument(
                "a pause page id takes 1 to 48 lowercase ASCII letters, digits, hyphens or underscores",
            ));
        }
        let stock_page = |tab| match tab {
            PauseMenuStockTab::Collection => PageId::Collection,
            PauseMenuStockTab::Equipment => PageId::Equipment,
            PauseMenuStockTab::Items => PageId::Items,
            PauseMenuStockTab::System => PageId::System,
        };
        let after_page = |tab| match tab {
            PauseMenuAfterTab::Collection => Some(PageId::Collection),
            PauseMenuAfterTab::Equipment => Some(PageId::Equipment),
            PauseMenuAfterTab::Items => Some(PageId::Items),
            PauseMenuAfterTab::System => Some(PageId::System),
            PauseMenuAfterTab::Map => None,
        };
        let placement = match (placement.before, placement.after) {
            (Some(_), Some(_)) => {
                return Err(ApiError::argument("a pause page placement takes either before or after"));
            }
            (Some(tab), None) => PagePlacement::Before(stock_page(tab)),
            (None, Some(tab)) => after_page(tab).map_or(PagePlacement::AfterMap, PagePlacement::After),
            (None, None) => PagePlacement::After(PageId::System),
        };
        let owner = cx.mod_id.clone();
        let bytes = PAGE_BYTES + owner.as_str().len() + options.id.len();
        let charge = cx.host.charge(bytes).ok_or_else(|| ApiError::limit("pause page exceeds the mod's heap"))?;
        let width = self.pause_caption_width(&options.label);
        let mut menu = self.pause_menu.borrow_mut();
        let handle = menu.pages.insert(&owner, charge).ok_or_else(|| ApiError::limit("pause page registry is full"))?;
        if !pause_pages::add_page(key_of(handle), owner.as_str(), &options.id, &options.label, width, placement) {
            menu.pages.remove(&owner, handle);
            return Err(ApiError::argument("a pause page with that id is already registered by this mod"));
        }
        menu.page_owners.entry(owner.clone()).or_insert_with(|| {
            let release_owner = owner.clone();
            self.live_add(main, &owner, "its pause pages".into(), move |s, _| s.pause_pages_gone(&release_owner))
        });
        Ok(handle)
    }

    fn add_button(&self, cx: &mut CallCx<'_>, options: &PauseMenuButtonOptions) -> ApiResult<Handle> {
        let main = cx.main()?;
        let label = &options.label;
        label_ok(label)?;
        let id = cx.mod_id.clone();
        let live = self.live_key();
        let h = {
            let mut p = self.pause_menu.borrow_mut();
            if p.buttons.count_of(&id) != 0 {
                return Err(ApiError::limit("a mod may have 1 button on the pause menu"));
            }
            let full = || {
                ApiError::limit(format!(
                    "the pause menu has room for {} of the mods' buttons, and they are taken",
                    pause_buttons::SLOTS
                ))
            };
            let h = p.buttons.insert(&id, live).ok_or_else(full)?;
            if !pause_buttons::add(key_of(h), label) {
                p.buttons.remove(&id, h);
                return Err(full());
            }
            h
        };
        let owner = id.clone();
        self.live_hold(main, &id, live, "a button on the pause menu (game.pauseMenu)".into(), move |s, _| {
            s.pause_button_give(&owner, h);
        });
        Ok(h)
    }

    fn add_footer_button(
        &self,
        cx: &mut CallCx<'_>,
        page: Handle,
        options: &PauseMenuFooterOptions,
    ) -> ApiResult<Handle> {
        cx.main()?;
        if !pause_pages::footer_available() {
            return Err(ApiError::not_available("game.pauseMenu.addFooterButton"));
        }
        let owner = cx.mod_id.clone();
        self.pause_menu.borrow().check_page(&owner, page)?;
        let label = options.label.as_str();
        label_ok(label)?;
        let charge =
            cx.host.charge(FOOTER_BYTES).ok_or_else(|| ApiError::limit("pause action exceeds the mod's heap"))?;
        let h = self
            .pause_menu
            .borrow_mut()
            .footer_buttons
            .insert(&owner, FooterRegistration { page, _charge: charge })
            .ok_or_else(|| ApiError::limit("pause footer registry is full"))?;
        let button = options.button.map(|shortcut| {
            let button = match shortcut {
                PauseMenuFooterShortcut::A => PadButton::A,
                PauseMenuFooterShortcut::X => PadButton::X,
                PauseMenuFooterShortcut::Y => PadButton::Y,
                PauseMenuFooterShortcut::Zl => PadButton::Zl,
                PauseMenuFooterShortcut::Zr => PadButton::Zr,
            };
            u8::try_from(super::input::button_index(button)).expect("game pad button index")
        });
        if let Err(error) = pause_pages::add_footer_action(key_of(page), key_of(h), button, label) {
            self.pause_menu.borrow_mut().footer_buttons.remove(&owner, h);
            use pause_pages::FooterActionError::{Duplicate, PageGone, Reserved};
            return Err(match error {
                PageGone => ApiError::stale("pause page"),
                Reserved => {
                    ApiError::argument("pause footer buttons use A, X, Y, ZL or ZR. Back uses the game's binding")
                }
                Duplicate => ApiError::argument("this page already has a footer button on that control"),
            });
        }
        Ok(h)
    }
}

impl PauseMenuButtonApi for Services {
    fn set_visible(&self, cx: &mut CallCx<'_>, button: Handle, visible: bool) -> ApiResult<()> {
        cx.main()?;
        if self.pause_menu.borrow().buttons.get(cx.mod_id, button).is_some() {
            pause_buttons::show(key_of(button), visible);
        }
        Ok(())
    }

    fn set_label(&self, cx: &mut CallCx<'_>, button: Handle, label: &str) -> ApiResult<()> {
        cx.main()?;
        label_ok(label)?;
        if self.pause_menu.borrow().buttons.get(cx.mod_id, button).is_some() {
            pause_buttons::relabel(key_of(button), label);
        }
        Ok(())
    }

    fn release(&self, cx: &mut CallCx<'_>, button: Handle) -> ApiResult<()> {
        cx.main()?;
        self.live_end(self.pause_button_give(cx.mod_id, button));
        Ok(())
    }
}

impl PauseMenuPageApi for Services {
    fn set_label(&self, cx: &mut CallCx<'_>, page: Handle, label: &str) -> ApiResult<()> {
        cx.main()?;
        self.pause_menu.borrow().check_page(cx.mod_id, page)?;
        label_ok(label)?;
        pause_pages::set_page_label(key_of(page), label, self.pause_caption_width(label));
        Ok(())
    }

    fn set_visible(&self, cx: &mut CallCx<'_>, page: Handle, visible: bool) -> ApiResult<()> {
        cx.main()?;
        let mut menu = self.pause_menu.borrow_mut();
        menu.check_page(cx.mod_id, page)?;
        if !visible && menu.active.is_some_and(|(_, key)| key == key_of(page)) {
            menu.dispatch.clear();
        }
        pause_pages::set_page_visible(key_of(page), visible);
        Ok(())
    }

    fn is_active(&self, cx: &mut CallCx<'_>, page: Handle) -> ApiResult<bool> {
        cx.main()?;
        self.pause_menu.borrow().check_page(cx.mod_id, page)?;
        Ok(pause_pages::active_page().is_some_and(|(_, key)| key == key_of(page)))
    }

    fn release(&self, cx: &mut CallCx<'_>, page: Handle) -> ApiResult<()> {
        cx.main()?;
        let mut menu = self.pause_menu.borrow_mut();
        if menu.pages.remove(cx.mod_id, page).is_none() {
            return Ok(());
        }
        pause_pages::remove_page(key_of(page));
        let children: Vec<_> = menu
            .footer_buttons
            .iter()
            .filter_map(|(h, owner, action)| (owner == cx.mod_id && action.page == page).then_some(h))
            .collect();
        for &h in &children {
            menu.footer_buttons.remove(cx.mod_id, h);
        }
        if menu.pages.count_of(cx.mod_id) == 0
            && let Some(live) = menu.page_owners.remove(cx.mod_id)
        {
            self.live_end(live);
        }
        drop(menu);
        if !children.is_empty() {
            cx.host.release_handle_events(&children);
        }
        Ok(())
    }
}

impl PauseMenuFooterButtonApi for Services {
    fn set_label(&self, cx: &mut CallCx<'_>, button: Handle, label: &str) -> ApiResult<()> {
        self.change_footer(cx, button, FooterChange::Label(label))
    }

    fn set_visible(&self, cx: &mut CallCx<'_>, button: Handle, visible: bool) -> ApiResult<()> {
        self.change_footer(cx, button, FooterChange::Visible(visible))
    }

    fn set_enabled(&self, cx: &mut CallCx<'_>, button: Handle, enabled: bool) -> ApiResult<()> {
        self.change_footer(cx, button, FooterChange::Enabled(enabled))
    }

    fn release(&self, cx: &mut CallCx<'_>, button: Handle) -> ApiResult<()> {
        cx.main()?;
        if let Some(action) = self.pause_menu.borrow_mut().footer_buttons.remove(cx.mod_id, button) {
            pause_pages::remove_footer_action(key_of(action.page), key_of(button));
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use std::sync::{Arc, Mutex};

    use super::*;
    use crate::services::together::tests::Host;
    use crate::value::{FromValue, Value};

    // Independent Services instances can issue the same handles in the game's shared registry.
    static REGISTRY: Mutex<()> = Mutex::new(());

    fn pause_host() -> Host {
        use game_core::locations::{Location, fake as locations};

        host_sys::fake::set_build("fake", game_core::layout::queries::BUILD);
        locations::set(Location::saves_pauseGuides, 1);
        locations::set(Location::saves_pauseGuide, 2);
        Host::new()
    }

    #[test]
    fn pause_registrations_charge_the_mod_until_release() {
        let _guard = REGISTRY.lock().unwrap_or_else(|e| e.into_inner());
        let main = MainThread::for_tests();
        let services = Services::for_tests(Arc::new(crate::disk::MemDisk::new()));
        let owner = ModId::new("test/pages");
        let mut host = pause_host();
        let heap = Arc::clone(&host.heap);
        let mut cx = CallCx::on_main(&main, &owner, &mut host);
        let options = PauseMenuPageOptions { id: "log".into(), label: "Log".into() };
        let footer = PauseMenuFooterOptions { label: "Read".into(), button: None };
        let page = services.add_page(&mut cx, &options, &PauseMenuPagePlacement::default()).unwrap();
        let page_bytes = heap.used();
        services.add_footer_button(&mut cx, page, &footer).unwrap();
        let both = heap.used();
        let rest = cx.host.charge(heap.limit() - both).unwrap();
        let over = services.add_footer_button(&mut cx, page, &footer);
        drop(rest);
        PauseMenuPageApi::release(&services, &mut cx, page).unwrap();
        assert!(page_bytes > 0 && both > page_bytes);
        assert_eq!(over.unwrap_err().class, crate::error::ErrorClass::Limit);
        assert_eq!(heap.used(), 0);
        assert!(services.journal.borrow_mut().take_live(&owner).is_empty());
    }

    #[test]
    fn a_pause_button_ends_given_back_or_with_its_mod() {
        let _guard = REGISTRY.lock().unwrap_or_else(|e| e.into_inner());
        Services::for_tests(Arc::new(crate::disk::MemDisk::new())).live_handle_ends(
            |s, cx| GamePauseMenuApi::add_button(s, cx, &PauseMenuButtonOptions { label: "Map".into() }).unwrap(),
            |s, cx, h| PauseMenuButtonApi::release(s, cx, h).unwrap(),
            |s, id| s.pause_menu.borrow().buttons.count_of(id),
        );
    }

    #[test]
    fn stopping_a_mod_drops_its_pause_pages_and_large_footer_together() {
        let _guard = REGISTRY.lock().unwrap_or_else(|e| e.into_inner());
        let main = MainThread::for_tests();
        let mut services = Services::for_tests(Arc::new(crate::disk::MemDisk::new()));
        let owner = ModId::new("test/pages");
        let other = ModId::new("test/other");
        let mut host = pause_host();
        let mut other_host = Host::new();
        let mut cx = CallCx::on_main(&main, &owner, &mut host);
        let mut other_cx = CallCx::on_main(&main, &other, &mut other_host);
        let options = |id: &str| PauseMenuPageOptions { id: id.into(), label: "Log".into() };
        let placement = PauseMenuPagePlacement::default();
        let page = services.add_page(&mut cx, &options("log"), &placement).unwrap();
        let kept = services.add_page(&mut other_cx, &options("log"), &placement).unwrap();
        let hidden = services.add_page(&mut cx, &options("notes"), &placement).unwrap();
        PauseMenuPageApi::set_visible(&services, &mut cx, hidden, false).unwrap();
        let shortcut = PauseMenuFooterOptions { label: "Open".into(), button: Some(PauseMenuFooterShortcut::X) };
        let action = services.add_footer_button(&mut cx, page, &shortcut).unwrap();
        let kept_action = services.add_footer_button(&mut other_cx, kept, &shortcut).unwrap();
        services.add_footer_button(&mut cx, hidden, &shortcut).unwrap();
        let extra = PauseMenuFooterOptions { label: "Read".into(), button: None };
        for _ in 1..2700 {
            services.add_footer_button(&mut cx, page, &extra).unwrap();
        }
        let menu = services.pause_menu.get_mut();
        menu.active = Some((1, key_of(page)));
        menu.dispatch.push_back(key_of(action));
        services.mod_stopped(&main, &owner);
        assert_eq!(host.heap.used(), 0);
        assert!(!pause_pages::owns_page(owner.as_str(), "log"));
        assert!(!pause_pages::owns_page(owner.as_str(), "notes"));
        assert!(pause_pages::owns_page(other.as_str(), "log"));
        let menu = services.pause_menu.get_mut();
        assert!(menu.dispatch.is_empty() && menu.active.is_none());
        assert_eq!(menu.pages.len(), 1);
        assert_eq!(menu.footer_buttons.len(), 1);
        assert!(menu.footer(&other, kept_action).is_ok());
        services.mod_stopped(&main, &other);
        assert_eq!(other_host.heap.used(), 0);
    }

    #[test]
    fn pause_inspection_includes_large_footers() {
        let main = MainThread::for_tests();
        let services = Services::for_tests(Arc::new(crate::disk::MemDisk::new()));
        let owner = ModId::new("tests:inspector");
        services.perms.borrow_mut().started(owner.as_str(), crate::perms::Grants::from_names(["mods.inspect"]));
        services.set_dev_mode(true);
        let mut host = Host::new();
        let cx = CallCx::on_main(&main, &owner, &mut host);
        let key = u64::MAX;
        let placement = PagePlacement::After(PageId::System);
        assert!(pause_pages::add_page(key, owner.as_str(), "bulk", "Bulk", 80.0, placement));
        let label = "A".repeat(pause_buttons::LABEL_MAX);
        for id in 1..=2700 {
            pause_pages::add_footer_action(key, id, None, &label).unwrap();
        }
        let result = services.inspect_pause(&cx);
        pause_pages::remove_page(key);
        let Value::Json(snapshot) = result.unwrap() else { panic!("expected pause diagnostics") };
        let json = snapshot.to_value().unwrap();
        let page = json["pages"].as_array().unwrap().iter().find(|p| p["id"] == "bulk").unwrap();
        assert_eq!(page["footer"].as_array().unwrap().len(), 2700);
    }

    #[test]
    fn pause_placement_accepts_either_anchor_or_neither() {
        let read = |fields| PauseMenuPagePlacement::from_value(&Value::Record(fields), "placement");
        let before = ("before".into(), Value::String("items".into()));
        let after = ("after".into(), Value::String("equipment".into()));
        assert_eq!(read(vec![]).unwrap(), PauseMenuPagePlacement::default());
        assert_eq!(read(vec![before.clone()]).unwrap().before, Some(PauseMenuStockTab::Items));
        assert_eq!(read(vec![after.clone()]).unwrap().after, Some(PauseMenuAfterTab::Equipment));
        assert!(read(vec![before, after]).is_err());
    }

    #[test]
    fn footer_options_require_a_label_and_only_accept_available_shortcuts() {
        let read = |fields| PauseMenuFooterOptions::from_value(&Value::Record(fields), "action");
        let label = ("label".into(), Value::String("Details".into()));
        let button = |name: &str| ("button".into(), Value::String(name.into()));
        assert!(read(vec![button("x")]).is_err());
        let plain = read(vec![label.clone()]).unwrap();
        assert_eq!(plain.button, None);
        assert_eq!(plain.to_value(), Value::Record(vec![label.clone()]));
        for name in ["a", "x", "y", "zl", "zr"] {
            let action = read(vec![button(name), label.clone()]).unwrap();
            assert_eq!(action.button.unwrap().name(), name);
            assert_eq!(action.to_value(), Value::Record(vec![label.clone(), button(name)]));
        }
        for name in ["b", "l", "r", "plus", "dpadLeft", "unknown"] {
            assert!(read(vec![label.clone(), button(name)]).is_err());
        }
    }

    #[test]
    fn releasing_a_page_retires_only_its_actions_and_rejects_late_presses() {
        let _guard = REGISTRY.lock().unwrap_or_else(|e| e.into_inner());
        let main = MainThread::for_tests();
        let services = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        let owner = ModId::new("test/pages");
        let mut host = pause_host();
        let mut cx = CallCx::on_main(&main, &owner, &mut host);
        let options = |id: &str| PauseMenuPageOptions { id: id.into(), label: "Log".into() };
        let placement = PauseMenuPagePlacement::default();
        let first = services.add_page(&mut cx, &options("first"), &placement).unwrap();
        let second = services.add_page(&mut cx, &options("second"), &placement).unwrap();
        let action = PauseMenuFooterOptions { label: "Read".into(), button: None };
        let old = services.add_footer_button(&mut cx, first, &action).unwrap();
        let kept = services.add_footer_button(&mut cx, second, &action).unwrap();
        services.add_footer_button(&mut cx, first, &action).unwrap();
        let mut other_host = Host::new();
        let other = ModId::new("other/mod");
        let mut other_cx = CallCx::on_main(&main, &other, &mut other_host);
        PauseMenuPageApi::release(&services, &mut other_cx, first).unwrap();
        assert!(services.check_handle_subscription(&owner, first).is_ok());
        PauseMenuPageApi::release(&services, &mut cx, first).unwrap();
        PauseMenuPageApi::release(&services, &mut cx, first).unwrap();
        assert_eq!(services.pause_menu.borrow().footer_buttons.len(), 1);
        assert!(services.check_handle_subscription(&owner, kept).is_ok());
        let reused = services.add_footer_button(&mut cx, second, &action).unwrap();
        assert_eq!(old.id, reused.id);
        assert_eq!(handle_for(&services.pause_menu.borrow().footer_buttons, key_of(old)), None);
        PauseMenuPageApi::release(&services, &mut cx, second).unwrap();
        assert_eq!(host.heap.used(), 0);
    }
}
