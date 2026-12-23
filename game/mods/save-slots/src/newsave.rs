//! Save as New: on the pause menu's System tab, a prompt "X Save as New" beside the game's own, and X saves the game
//! into a new slot through the game's own Save (its confirm, its caption), whatever the manual saves are.
//!
//! The pause menu's prompts are its overlay's (`MenuOverlay_00`, the vtable `saves.pauseOverlayVtable`): up to 5 guides
//! (`Pa_Guide_00` to `04`, their panes at `+0x340`), made for the overlay's state (`+0x354`; the System tab is 8, which
//! shows 2: Select and Back) by `f_80a897b0` through the game's own "show n guides" (`saves.pauseGuides`) and "fill guide
//! i with a key and a label" (`saves.pauseGuide`). At the overlay's update (`menu.update`, the core's), while it is on
//! the System tab and its third guide is hidden, the mod shows 3 and fills the third with X and the text "Save as New"
//! (the label's pane set through `saves.layoutSetText`). Stock tabs set their own counts. Registered pages borrow
//! System's overlay state, so the mod puts the guide count back while one of their pages owns the controls.
//!
//! On System, X focuses Save. While the player still holds X, the input filter routes it to the focused Save
//! button as Select. Only that activation can pick a free slot when the Save sequence begins. An ordinary Select
//! cancels the shortcut, including when the game declined to start Save on the same page.
//!
//! The System buttons are consecutive objects named Pa_Button_00 (Save), Pa_Button_01 (Load) and so on. They
//! do not appear in the pause menu's list of entries. The focus handler finds Save from a known button by name.
//!
//! With every slot of the quest held there is no new save to make: the prompt is not shown and X does nothing (Save,
//! with its list, saves over one).

use std::sync::atomic::{AtomicBool, AtomicU8, AtomicU32, AtomicU64, Ordering};

use game_core::call;
use game_core::locations::Location;
use game_core::mem;
use game_core::menus::pause_pages;
use game_sites::SiteCx;
use guest::GuestCtx;

use crate::config;
use crate::layout as l;
use crate::log;

/// The overlay's state.
const OVERLAY_STATE: u64 = 0x354;
/// The overlay's guide panes (a pointer to 5 panes).
const OVERLAY_GUIDES: u64 = 0x340;
/// The System tab's state.
const STATE_SYSTEM: u32 = 8;
/// The guide the prompt takes (the game's System tab shows 0 and 1).
const GUIDE: u64 = 2;
/// The prompt's text.
pub const SAVE_AS_NEW: &str = "Save as New";
/// The prompt's text in Simplified Chinese.
pub const SAVE_AS_NEW_ZH: &str = "新存档";

/// The prompt's text in the language the game runs in: Chinese for a Chinese game (its menu font has the letters), English
/// otherwise (the game's menu font has no Chinese letters in another language, and the prompt would not draw).
#[must_use]
pub fn prompt_text() -> &'static str {
    if host_sys::info::game_language().starts_with("zh") { SAVE_AS_NEW_ZH } else { SAVE_AS_NEW }
}
/// The System page's buttons' names: this and their number, Save's 00.
const BUTTON_NAME: &str = "Pa_Button_";
/// The System page's Save button.
const SAVE_BUTTON: &str = "Pa_Button_00";
/// Between two of the System page's buttons.
const BUTTON_STRIDE: u64 = 0x2c8;

/// The menu thread focuses Save. Only a subsequent read of that same X press can select it.
const IDLE: u8 = 0;
const FOCUSED: u8 = 1;
const SELECTED: u8 = 2;
const RELEASED: u8 = 3;
static SHORTCUT: AtomicU8 = AtomicU8::new(IDLE);
/// X as the last look saw it.
static X_BEFORE: AtomicBool = AtomicBool::new(false);
/// The pause overlay's state at its last update (u32::MAX none), for the tab's own X.
static STATE: AtomicU32 = AtomicU32::new(u32::MAX);
/// The prompt's path and text in guest memory, made once.
static PROMPT: AtomicU64 = AtomicU64::new(0);
/// The pause overlay where this mod added the third guide.
static PROMPT_OVERLAY: AtomicU64 = AtomicU64::new(0);
/// The System page's Save button, as a focus on the tab found it (0 none yet).
static SAVE: AtomicU64 = AtomicU64::new(0);

/// Takes the Save as New asked for the Save that begins now.
#[must_use]
pub fn take_asked() -> bool {
    matches!(SHORTCUT.swap(IDLE, Ordering::AcqRel), SELECTED | RELEASED)
}

fn cancel() {
    SHORTCUT.store(IDLE, Ordering::Release);
}

/// Route the held shortcut only while it owns System's controls. Never queue a press.
/// A fresh Select or Back belongs to the player even if the previous Save never opened.
pub fn route_buttons(buttons: u64, left: u64) -> u64 {
    let state = SHORTCUT.load(Ordering::Acquire);
    if state == IDLE {
        return buttons;
    }
    let x = 1 << l::PAD_X;
    let next = match (state, buttons | left) {
        (FOCUSED | SELECTED, held) if held == x => SELECTED,
        (SELECTED | RELEASED, 0) => RELEASED,
        _ => IDLE,
    };
    if SHORTCUT.compare_exchange(state, next, Ordering::AcqRel, Ordering::Acquire).is_ok() && next == SELECTED {
        return 1 << l::PAD_A;
    }
    buttons
}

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

/// The prompt's buffer: the pane's path at +0, the UTF-16 text at +64, its text object at +128 `{data, bytes, -1}`.
fn prompt_buf() -> u64 {
    let have = PROMPT.load(Ordering::Acquire);
    if have != 0 {
        return have;
    }
    let Some(b) = host_sys::mem::sys_alloc(256, 16) else { return 0 };
    let mut path = format!("Pa_Guide_{GUIDE:02}/T_Guide_00").into_bytes();
    path.push(0);
    let label = prompt_text();
    let utf16: Vec<u8> = label.encode_utf16().flat_map(u16::to_le_bytes).chain([0, 0]).collect();
    let ok = mem::write_bytes(b, 0, &path)
        && mem::write_bytes(b, 64, &utf16)
        && mem::write::<u64>(b, 128, b + 64)
        && mem::write::<u64>(b, 136, 2 * label.encode_utf16().count() as u64)
        && mem::write::<u64>(b, 144, u64::MAX);
    if !ok {
        return 0;
    }
    match PROMPT.compare_exchange(0, b, Ordering::AcqRel, Ordering::Acquire) {
        Ok(_) => b,
        Err(other) => other,
    }
}

/// Whether a new save has a slot to go in (`true` when the slots cannot be read: the Save's start checks again).
fn room() -> bool {
    crate::slots::has_free(crate::slots::caption_manager()) != Some(false)
}

fn available(g: &mut GuestCtx<'_>) -> bool {
    game_core::save_now::restricted(g) == Some(false) && game_core::state::event() == Some(false)
}

/// A menu can close without the game ever starting Save.
pub(super) fn observe_pause() {
    if SHORTCUT.load(Ordering::Acquire) != IDLE
        && game_core::pause::types() != Some(game_core::pause::PauseType::Game.bit())
    {
        cancel();
    }
}

/// Whether the overlay's third guide is shown (its pane's flags, bit 0).
fn prompt_shown(overlay: u64) -> bool {
    mem::read_ptr(overlay, OVERLAY_GUIDES)
        .and_then(|g| mem::read_ptr(g, 8 * GUIDE))
        .and_then(|pane| mem::read::<u32>(pane, 0xa8))
        .is_some_and(|f| f & 1 != 0)
}

/// The prompt shown and filled: 3 guides, the third X with the text.
fn show_prompt(g: &mut GuestCtx<'_>, overlay: u64) {
    let buf = prompt_buf();
    let layout = mem::read_ptr(overlay, l::OVERLAY_LAYOUT).unwrap_or(0);
    if buf == 0 || layout == 0 {
        return;
    }
    if call::at(g, Location::saves_pauseGuides, &[overlay, GUIDE + 1]).is_err() {
        return;
    }
    let made = call::at(g, Location::saves_pauseGuide, &[overlay, GUIDE, l::KEY_X, l::LABEL_BACK]).is_ok()
        && call::at(g, Location::saves_layoutSetText, &[layout, buf, buf + 128, 1, 0]).is_ok();
    if made {
        PROMPT_OVERLAY.store(overlay, Ordering::Relaxed);
        log::debug(format!("save as new: the prompt on the System tab (X {SAVE_AS_NEW})"));
    } else {
        let _ = call::at(g, Location::saves_pauseGuides, &[overlay, GUIDE]);
    }
}

fn update_prompt(g: &mut GuestCtx<'_>, overlay: u64, state: u32) {
    if state != STATE_SYSTEM {
        cancel();
        let _ = PROMPT_OVERLAY.compare_exchange(overlay, 0, Ordering::Relaxed, Ordering::Relaxed);
    } else if pause_pages::custom_controls_active() || !available(g) {
        cancel();
        if PROMPT_OVERLAY.load(Ordering::Relaxed) == overlay
            && (pause_pages::footer_replaced(overlay)
                || !prompt_shown(overlay)
                || call::at(g, Location::saves_pauseGuides, &[overlay, GUIDE]).is_ok())
        {
            let _ = PROMPT_OVERLAY.compare_exchange(overlay, 0, Ordering::Relaxed, Ordering::Relaxed);
        }
    } else if !prompt_shown(overlay) && room() {
        show_prompt(g, overlay);
    }
}

/// A button's name (`[button+0x18]`).
fn button_name(button: u64) -> Option<String> {
    mem::read_ptr(button, 0x18).and_then(|p| text(p, 48))
}

/// The System page's Save button from one of its buttons (`Pa_Button_NN`): NN buttons before it, checked by its name.
#[must_use]
pub fn save_from(button: u64, name: &str) -> Option<u64> {
    let k: u64 = name.strip_prefix(BUTTON_NAME)?.parse().ok()?;
    let save = button.checked_sub(k * BUTTON_STRIDE)?;
    (button_name(save).as_deref() == Some(SAVE_BUTTON)).then_some(save)
}

/// The System page's Save button, while it is still one (its name checked again), 0 none.
fn save_button() -> u64 {
    let save = SAVE.load(Ordering::Relaxed);
    if save != 0 && button_name(save).as_deref() == Some(SAVE_BUTTON) { save } else { 0 }
}

/// `menu.focus` (the pause menu's handler of a pane getting the focus; x0 the screen, x1 the button): on the System tab,
/// its Save button kept.
pub fn on_focus(cx: &mut SiteCx<'_, '_>) -> i32 {
    if config::list_on() && STATE.load(Ordering::Relaxed) == STATE_SYSTEM && !pause_pages::custom_controls_active() {
        let g = cx.guest();
        let (screen, button) = (g.x(0), g.x(1));
        if mem::read::<u64>(screen, 0) == Some(Location::saves_pauseMenuVtable.addr())
            && let Some(save) = button_name(button).and_then(|name| save_from(button, &name))
        {
            if button != save {
                cancel();
            }
            SAVE.store(save, Ordering::Relaxed);
        }
    }
    cx.next()
}

/// `menu.update` (each menu screen's update; x0 the screen): on the pause overlay, the prompt kept while on the System
/// tab; on the pause menu, X there starting a Save as New.
pub fn on_menu_update(cx: &mut SiteCx<'_, '_>) -> i32 {
    if config::list_on() {
        let g = cx.guest();
        let screen = g.x(0);
        match mem::read::<u64>(screen, 0) {
            Some(vt) if vt == Location::saves_pauseOverlayVtable.addr() && vt != 0 => {
                let state = mem::read::<u32>(screen, OVERLAY_STATE).unwrap_or(u32::MAX);
                STATE.store(state, Ordering::Relaxed);
                update_prompt(g, screen, state);
            }
            Some(vt) if vt == Location::saves_pauseMenuVtable.addr() && vt != 0 => {
                x_on_tab(g, screen, host_sys::input::buttons_given());
            }
            _ => {}
        }
    }
    cx.next()
}

fn x_on_tab(g: &mut GuestCtx<'_>, menu: u64, buttons: u64) {
    let x = buttons & (1 << l::PAD_X) != 0;
    let pressed = x && !X_BEFORE.swap(x, Ordering::Relaxed);
    if !x && SHORTCUT.load(Ordering::Acquire) != SELECTED {
        X_BEFORE.store(false, Ordering::Relaxed);
    }
    if !pressed
        || buttons != 1 << l::PAD_X
        || STATE.load(Ordering::Relaxed) != STATE_SYSTEM
        || pause_pages::custom_controls_active()
    {
        return;
    }
    cancel();
    if !available(g) {
        return;
    }
    if !room() {
        log::say("save as new: no slot with room for a new save (Save saves over one)".to_owned());
        return;
    }
    let button = save_button();
    if button == 0 {
        log::say("save as new: the System page's Save button is not known yet".to_owned());
        return;
    }
    if !matches!(call::menus::set_focus(g, menu, button), Ok(true)) {
        log::say("save as new: the Save button did not take the focus".to_owned());
        return;
    }
    SHORTCUT.store(FOCUSED, Ordering::Release);
    log::say("save as new: asked (X on the System tab)".to_owned());
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_refused_shortcut_cannot_redirect_the_next_ordinary_save() {
        use host_sys::{call::CallResult, fake};

        fake::reset();
        game_core::locations::fake::reset();
        let mut raw = guest::Ctx::zeroed();
        let mut g = GuestCtx::new(&mut raw);

        // X requested a new slot, but the game never entered the Save sequence.
        SHORTCUT.store(SELECTED, Ordering::Release);
        update_prompt(&mut g, 0x8600_0000, 0);
        assert!(!take_asked(), "an ordinary Save after leaving System inherited the earlier X");

        // The button can take focus even when we cannot establish that Save is available.
        let button = 0x8600_1000;
        fake::map(button, 256);
        fake::write_u64(button + 0x18, button + 128);
        assert!(mem::write_bytes(button, 128, b"Pa_Button_00\0"));
        fake::add_function(game_core::layout::menus::FOCUS_SET.0, |_| CallResult { x0: 1, ..CallResult::default() });
        STATE.store(STATE_SYSTEM, Ordering::Relaxed);
        SAVE.store(button, Ordering::Relaxed);
        x_on_tab(&mut g, button + 64, 1 << l::PAD_X);
        assert!(!take_asked());
        assert!(fake::taps().is_empty());

        let x = 1 << l::PAD_X;
        let a = 1 << l::PAD_A;
        let b = 1 << l::PAD_B;
        for other in [0, a, b, x | a] {
            SHORTCUT.store(FOCUSED, Ordering::Release);
            assert_eq!(route_buttons(other, 0), other);
            assert!(!take_asked());
        }
        for other in [a, b] {
            SHORTCUT.store(FOCUSED, Ordering::Release);
            assert_eq!(route_buttons(x, 0), a);
            assert_eq!(route_buttons(0, 0), 0);
            assert_eq!(route_buttons(other, 0), other);
            assert!(!take_asked(), "the game refused X on the same page");
        }
        SHORTCUT.store(FOCUSED, Ordering::Release);
        assert_eq!(route_buttons(x, 0), a);
        assert_eq!(route_buttons(0, 0), 0);
        assert!(take_asked());
        assert!(!take_asked());
        assert!(fake::taps().is_empty());
    }
}
