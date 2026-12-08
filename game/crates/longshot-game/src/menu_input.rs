//! The Insert menu's state (`api::services::menu_input`) over the host: the renderer's calls at each present
//! ([`game_ui_begin`], then `game_ui_present`'s input and answer) and the control bridge's status.

use core::ffi::{c_char, c_int};

use api::services::menu_input::{self as menu, Begin, Input as MenuInput, Present, Shell};
use game_ui::core::Host;
use game_ui::input::{Input, Output, flag, nav, out};
use host_sys::devices as host;
use host_sys::settings_link::{self as link, Preview};

/// Whether the Insert menu is open, 1 or 0. Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_insert_menu_open() -> c_int {
    c_int::from(menu::is_open())
}

/// `MKW_UI_BEGIN_*` (`gpu/vk/vk_api.h`).
const BEGIN_FRONT: u32 = 1;
const BEGIN_OFFSCREEN: u32 = 2;
/// `MKW_UI_SHELL_*`.
const SHELL_MODAL: u32 = 1;
const SHELL_DEBUG: u32 = 2;
const SHELL_KEYS: u32 = 4;
const SHELL_PAD: u32 = 8;
/// `HOS_PROMPT_SWITCH`.
const PROMPT_SWITCH: i32 = 0;

fn bound() -> (i32, i32) {
    use binds::{Set, control};
    crate::options::early_doc().with_binds(|t| (t.binding(Set::Pad, control::A, 0), t.binding(Set::Pad, control::B, 0)))
}

fn clock_ns() -> u64 {
    static START: std::sync::OnceLock<std::time::Instant> = std::sync::OnceLock::new();
    u64::try_from(START.get_or_init(std::time::Instant::now).elapsed().as_nanos()).unwrap_or(u64::MAX)
}

fn begin(flags: u32) -> Shell {
    let settings = link::now();
    let front = flags & BEGIN_FRONT != 0;
    // (polled, not taken from the window's queue: a mod's window or page reads these presses)
    let list_keys = (0u32..)
        .zip(menu::LIST_KEYS)
        .filter(|&(_, k)| front && host::key_held(i32::from(k)) && host::keyboard_counts(i32::from(k)))
        .fold(0, |all, (bit, _)| all | 1 << bit);
    let at = Begin {
        front,
        list_keys,
        offscreen: flags & BEGIN_OFFSCREEN != 0,
        now_ns: clock_ns(),
        shortcut: settings.as_ref().map_or(0, |s| s.menu_shortcut),
        menu_button: settings.as_ref().map_or(0, |s| s.controller_menu_button),
        prompt: crate::mods_host::prompt_serial(),
        pad: host::pad_raw(),
        bound: bound(),
        // (asked only while a script waits for it: the renderer's lock)
        preview: menu::Script::env().is_some_and(|s| s.starts_with("confirm:")) && link::preview(Preview::Seconds) > 0,
    };
    menu::with(|m| m.begin(&at, &mut host::take_key_press, &crate::mods_host::current_mod_keys))
}

/// A present's start, before the renderer takes the UI's keys: the menu's keys and buttons taken and acted on
/// (`flags`: `MKW_UI_BEGIN_*`). `MKW_UI_SHELL_*`; `reserved`: eight words, a bit a virtual-key code that is the game's
/// this present.
///
/// # Safety
///
/// `reserved` null or writable for eight words. The renderer's presents, one at a time.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_ui_begin(flags: u32, reserved: *mut u32) -> u32 {
    let shell = begin(flags);
    if !reserved.is_null() {
        // SAFETY: the caller's: eight words.
        unsafe { core::ptr::copy_nonoverlapping(shell.reserved.as_ptr(), reserved, shell.reserved.len()) };
    }
    [(shell.modal, SHELL_MODAL), (shell.debug, SHELL_DEBUG), (shell.keys_used, SHELL_KEYS), (shell.pad_used, SHELL_PAD)]
        .into_iter()
        .filter(|(set, _)| *set)
        .fold(0, |all, (_, bit)| all | bit)
}

/// The renderer's input made the menu's: its page hosted, its switches, moves and unit. `unit`, `safe` and `share`
/// (the Menu size's) come back for the menu's page, unit 0 without one.
pub(crate) fn input(inp: &mut Input, width: u32, height: u32) -> (f32, f32, f32) {
    let settings = link::now();
    let read = MenuInput {
        keys: &inp.keys,
        typed: !inp.text.is_empty(),
        pressed: inp.pressed,
        compact_key: settings.as_ref().map_or(0, |s| s.compact_menu_key),
        pad: host::pad_raw(),
        bound: bound(),
        nintendo: host::prompts_face() == PROMPT_SWITCH,
    };
    let (confirm, back) = menu::confirm_back(read.bound.0, read.bound.1);
    let compact = menu::compact_button(read.nintendo, confirm, back);
    let p: Present = menu::with(|m| m.present(&read, &host::key_held, &host::keyboard_counts));
    inp.set_playstation_action_buttons(confirm, back, compact);
    apply(inp, &p, width, height, settings.as_ref().map_or(0, |s| s.menu_size))
}

#[allow(clippy::cast_precision_loss, reason = "a window's size")]
pub(crate) fn apply(inp: &mut Input, p: &Present, width: u32, height: u32, menu_size: i32) -> (f32, f32, f32) {
    if p.menu_open {
        inp.flags |= flag::MENU_OPEN;
    }
    if p.hosting {
        inp.flags |= flag::HOSTED;
    }
    if let Some(key) = p.swallow {
        inp.keys.retain(|&k| k != key);
    }
    inp.nav |= p.nav;
    // (two opposite moves in one present cancel, as pressed one after the other they would)
    for pair in [nav::TAB_PREV | nav::TAB_NEXT, nav::UP | nav::DOWN, nav::LEFT | nav::RIGHT] {
        if inp.nav & pair == pair {
            inp.nav &= !pair;
        }
    }
    // (a right click with no page to hear it was the menu's Back)
    if p.menu_open && !p.hosting && inp.flags & flag::POINTER_IN == 0 {
        inp.pressed = 0;
    }
    let (w, h) = (width as f32, height as f32);
    let (unit, safe, share) = menu::unit(h, menu_size);
    let Some(page) = p.host.as_ref() else {
        inp.host = None;
        return (0.0, 0.0, 1.0);
    };
    let debug = page.surface == 2;
    inp.host = Some(Host {
        // (a debug page in play: in the middle of the picture)
        rect: if debug { [w * 0.15, h * 0.1, w * 0.85, h * 0.9] } else { [0.0; 4] },
        mod_id: page.mod_id.clone(),
        surface: page.surface,
        bar: None,
        fallback: (!debug && crate::menu_fallback::MENU_MODS.contains(&page.mod_id.as_str()))
            .then(|| crate::menu_fallback::ID.to_owned()),
        // (the menu's frame's "The menu is starting.": only in a tick that hosts no page)
        unhosted: (!debug).then(|| crate::screens::menu_frame::LINE_ID.to_owned()),
        action: None,
        hint_bar: 0.0,
        lift: false,
        density: 1.0,
    });
    if debug { (0.0, 0.0, 1.0) } else { (unit, safe, share) }
}

/// The UI's answer to the present: the menu's own Back and close, the mouse let go or taken back.
pub(crate) fn presented(hosted: bool, o: &Output) {
    let back = o.flags & (out::BACK | out::CLOSE) != 0;
    let focus = o.focus.as_deref().unwrap_or("");
    if let Some((free, esc_opened)) = menu::with(|m| m.presented(hosted, o.flags, back, focus))
        && host::menu_mouse(free, esc_opened)
    {
        menu::with(|m| m.mouse_told(free));
    }
}

/// What is up, for the control bridge's status: a JSON object into `out` (`cap` bytes; `{}` when it does not fit), its
/// length. Any thread.
///
/// # Safety
///
/// `out` null or writable for `cap` bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_menu_control_state(out: *mut c_char, cap: c_int) -> c_int {
    let Ok(cap) = usize::try_from(cap) else { return 0 };
    if out.is_null() || cap == 0 {
        return 0;
    }
    let mut json = menu::with(|m| m.control_state());
    if json.len() >= cap {
        json = if cap > 2 { "{}".to_owned() } else { String::new() };
    }
    // SAFETY: the caller's: cap bytes, and json.len() < cap.
    unsafe {
        core::ptr::copy_nonoverlapping(json.as_ptr(), out.cast::<u8>(), json.len());
        *out.add(json.len()) = 0;
    }
    c_int::try_from(json.len()).unwrap_or(0)
}
