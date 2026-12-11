//! Buttons of the mods' on the pause menu's System page, below Title Screen (`game.pauseMenu`).
//!
//! The page makes five buttons from its layout's panes. [`layout`] gives the layout two more panes as the game reads
//! it, and the sites here make a button on each that is taken, as the page makes its own:
//! - `pauseButtons.layout`: the layout's bytes about to be read: the edited copy in their place.
//! - `pauseButtons.screen`: the pause screen being set up (kept, to know when it goes).
//! - `pauseButtons.page`: the System page's own buttons made: ours after them, with their texts.
//! - `pauseButtons.state`: a button's state about to change: whether the cursor is on one of ours.
//!
//! A press: the game never sees the A that chooses one of ours. A choice the game makes leaves the page waiting for its
//! script's end of it, which a button it does not know has none of: the menu could then not be left. So while the
//! cursor is on one, the host keeps A from the game and counts its presses, each for its button ([`frame`]). Both the
//! state site and the frame tell the host under the module's lock, so neither tells it of a state older than the
//! other's.
//! - `pauseButtons.gone`: the screen destroyed: its buttons forgotten.
//!
//! The page is made when the game makes its pause screen, so a button added or removed shows from the next time it
//! does.

pub mod layout;

use std::sync::{Mutex, PoisonError};

use game_sites::SiteCx;
use guest::GameFn;

use crate::call::{self, Caller, GameCallError};
use crate::mem;

pub use layout::SLOTS;

/// The longest label a button shows, in bytes of UTF-8.
pub const LABEL_MAX: usize = 48;

// ---- the game's functions (build e0f3ccfa) ----

/// A layout's part by its name (page, name).
const PART: GameFn = GameFn(0x8045_c3e0);
/// The game's allocation (size, heap, alignment).
const ALLOC: GameFn = GameFn(0x8005_ebe0);
/// A button object's constructor (button, part).
const BUTTON_NEW: GameFn = GameFn(0x80f9_9390);
/// ... and its set-up (button, heap).
const BUTTON_INIT: GameFn = GameFn(0x8045_c6c0);
/// A part's layout (part + 0x40).
const PART_LAYOUT: GameFn = GameFn(0x8045_c040);
/// A layout's pane by index.
const LAYOUT_PANE: GameFn = GameFn(0x8045_b1f0);
/// A text box given a message (pane, {text, length, -1}, 0).
const SET_TEXT: GameFn = GameFn(0x8045_9520);

const BUTTON_SIZE: u64 = 0x68;
/// The System page's layout part, in its object.
const PAGE_PART: u64 = 0x20;
/// A part's own layout, in the part.
const PART_BODY: u64 = 0x40;
/// A layout's pane count (16 bits).
const LAYOUT_COUNT: u64 = 0x13c;
/// A pane's flags: bit 0 visible, its type at bits 22-25, 2 a text box.
const PANE_FLAGS: u64 = 0xa8;
const TEXT_BOX: u32 = 2;
const VISIBLE: u32 = 1;
/// More than the two slots add to the layout.
const COPY_ROOM: usize = 0x2000;
/// A button control's part.
const CONTROL_PART: u64 = 0x20;
/// The sites the buttons work through: all of them, or none of the buttons (a button drawn that cannot be told from
/// the game's own would lock the menu).
const SITES: [&str; 5] =
    ["pauseButtons.layout", "pauseButtons.screen", "pauseButtons.page", "pauseButtons.state", "pauseButtons.gone"];

/// Whether this game build places every one of the buttons' sites.
#[must_use]
pub fn available() -> bool {
    SITES.iter().all(|s| game_sites::placed(s))
}

/// The states of a button control the cursor is on.
const CURSOR_ON: [u32; 2] = [1, 3];
/// Frames of the game in play after which no button is taken to be under a cursor (the menu cannot be up).
const PLAY_FRAMES: u32 = 30;
/// Our guest memory, a slot each: the pane's name, the label, and the record the text setter takes.
const NAME_AT: u64 = 0;
const TEXT_AT: u64 = 0x20;
const RECORD_AT: u64 = 0x60;
const SLOT_BYTES: u64 = 0x80;

#[derive(Debug, Clone, PartialEq, Eq)]
struct Button {
    key: u64,
    label: String,
    /// Shown on the page, or hidden there ([`show`]).
    visible: bool,
}

#[derive(Debug, Default, Clone, Copy)]
struct Page {
    screen: u64,
    /// Each slot's part and the button whose it is (0, none), and the pane that shows the part.
    parts: [u64; SLOTS],
    panes: [u64; SLOTS],
    keys: [u64; SLOTS],
    /// Whether the cursor is on each, as its control's state last changed.
    cursor: [bool; SLOTS],
    /// A button's label changed since the page was given it.
    relabel: bool,
}

#[derive(Debug, Default)]
struct State {
    buttons: [Option<Button>; SLOTS],
    page: Page,
    /// The host's count of each slot's presses at the last frame.
    counted: [u32; SLOTS],
    /// The frames in a row the game was in play.
    playing: u32,
    /// Our guest memory, 0 until taken.
    memory: u64,
    /// Each layout edited: the hash of the bytes it was made from (its pointers as offsets), and our copy (0, not the
    /// layout known).
    layouts: Vec<(u64, u64)>,
}

static STATE: Mutex<State> = Mutex::new(State {
    buttons: [None, None],
    page: Page {
        screen: 0,
        parts: [0; SLOTS],
        panes: [0; SLOTS],
        keys: [0; SLOTS],
        cursor: [false; SLOTS],
        relabel: false,
    },
    counted: [0; SLOTS],
    playing: 0,
    memory: 0,
    layouts: Vec::new(),
});

/// The lock, never held across a call into the game ([`crate::call`]).
fn state() -> std::sync::MutexGuard<'static, State> {
    STATE.lock().unwrap_or_else(PoisonError::into_inner)
}

/// `label` cut to what a button shows, at a whole letter.
fn cut(label: &str) -> String {
    let mut end = label.len().min(LABEL_MAX);
    while !label.is_char_boundary(end) {
        end -= 1;
    }
    label[..end].to_owned()
}

/// A new text for `key`'s button: on the page the next time one of its buttons changes state (the game's thread), which
/// is as the menu is opened or its cursor moved.
pub fn relabel(key: u64, label: &str) {
    let mut s = state();
    for b in s.buttons.iter_mut().flatten().filter(|b| b.key == key) {
        b.label = cut(label);
    }
    s.page.relabel = true;
}

/// Each button's text, by its slot (a test's check: the fake game draws no pause menu).
#[must_use]
pub fn labels() -> Vec<String> {
    state().buttons.iter().flatten().map(|b| b.label.clone()).collect()
}

/// Puts a button of `key` (not 0) in the first free slot: false when every slot is taken.
#[must_use]
pub fn add(key: u64, label: &str) -> bool {
    let mut s = state();
    let Some(free) = s.buttons.iter_mut().find(|b| b.is_none()) else { return false };
    *free = Some(Button { key, label: cut(label), visible: true });
    true
}

/// Shows `key`'s button or hides it, at once on a page that has it.
pub fn show(key: u64, visible: bool) {
    let mut s = state();
    for b in s.buttons.iter_mut().flatten().filter(|b| b.key == key) {
        b.visible = visible;
    }
    draw(&s);
}

/// Whether `key` is a button's, and one shown.
fn shown(s: &State, key: u64) -> bool {
    s.buttons.iter().flatten().any(|b| b.key == key && b.visible)
}

/// A pane's flags written to show it or not (its visibility alone: the game reads it as it draws).
fn draw_pane(pane: u64, visible: bool) {
    let Some(flags) = mem::read::<u32>(pane, PANE_FLAGS) else { return };
    let to = if visible { flags | VISIBLE } else { flags & !VISIBLE };
    if to != flags {
        let _ = mem::write::<u32>(pane, PANE_FLAGS, to);
    }
}

/// Each slot's pane on the page shown as its button is (hidden once it is taken out). Memory writes alone, under the
/// lock, which [`on_gone`] takes before the page goes.
fn draw(s: &State) {
    for (&pane, &key) in s.page.panes.iter().zip(&s.page.keys) {
        if pane != 0 {
            draw_pane(pane, shown(s, key));
        }
    }
}

/// Takes `key`'s button out. A press of it not yet taken is dropped.
pub fn remove(key: u64) {
    let mut s = state();
    for b in &mut s.buttons {
        if b.as_ref().is_some_and(|b| b.key == key) {
            *b = None;
        }
    }
    draw(&s);
}

/// Where the cursor is among the buttons, as the host is told it.
fn slot_of(s: &State) -> i32 {
    match s.page.cursor.iter().position(|&on| on) {
        // (a button taken away keeps its A from the game while the page still shows it: choosing it would lock the page)
        Some(i) => i as i32 + 1,
        None if s.buttons.iter().any(Option::is_some) || s.page.keys.iter().any(|&k| k != 0) => 0,
        None => -1,
    }
}

/// The host told, under the lock (atomics: no call into the game).
fn publish(s: &State) {
    host_sys::input::pad_menu_button(slot_of(s));
}

/// A game frame's (`playing`: the game is in play, not paused): the host told again where the cursor is, and the keys of
/// the buttons pressed since the last frame.
#[must_use]
pub fn frame(playing: bool) -> Vec<u64> {
    let mut s = state();
    let mut pressed = Vec::new();
    for slot in 0..SLOTS {
        let count = host_sys::input::pad_menu_presses(slot as i32 + 1);
        let new = count.wrapping_sub(s.counted[slot]);
        s.counted[slot] = count;
        let key = s.page.keys[slot];
        if new != 0 && shown(&s, key) {
            pressed.push(key);
        }
    }
    // (a page that went without its buttons' states changing: not believed for long. Not at the first frame of play,
    // which the game's state reads for a moment as the menu opens)
    s.playing = if playing { s.playing.saturating_add(1) } else { 0 };
    if s.playing >= PLAY_FRAMES {
        s.page.cursor = [false; SLOTS];
    }
    draw(&s);
    publish(&s);
    pressed
}

/// The edited copy of the layout at `at`, or 0 when it is not the layout known. The copies are kept by what the layout
/// holds: another loaded where an earlier one was gets its own, and the same one again the copy made before.
fn edited(at: u64) -> u64 {
    let mut head = [0u8; 12];
    if !mem::read_bytes(at, 0, &mut head) {
        return 0;
    }
    let Some(size) = layout::size_of(&head).filter(|&n| n <= 0x10_0000) else { return 0 };
    let mut old = vec![0u8; size];
    if !mem::read_bytes(at, 0, &mut old) {
        return 0;
    }
    // (loaded, its pointers are addresses: as offsets, the same wherever it is)
    let mut offsets = old.clone();
    layout::rebase(&mut offsets, at, 0);
    let hash = {
        let mut h = std::collections::hash_map::DefaultHasher::new();
        std::hash::Hash::hash(&offsets, &mut h);
        std::hash::Hasher::finish(&h)
    };
    let known = state().layouts.iter().find(|l| l.0 == hash).map(|l| l.1);
    if let Some(copy) = known {
        return copy;
    }
    // (checked before any memory is taken, which is never given back; the copy's pointers are to the copy's own)
    let copy = layout::add_slots(&offsets, 0)
        .filter(|new| new.len() <= size + COPY_ROOM)
        .and_then(|_| {
            let to = host_sys::mem::sys_alloc((size + COPY_ROOM) as u64, 0x100)?;
            layout::rebase(&mut old, at, to);
            let new = layout::add_slots(&old, to)?;
            mem::write_bytes(to, 0, &new).then_some(to)
        })
        .unwrap_or(0);
    if copy == 0 {
        host_sys::log::warn(
            "pause menu: its System page's layout is not the one known: the mods' buttons are not shown",
        );
    }
    state().layouts.push((hash, copy));
    copy
}

fn call1(c: &mut impl Caller, f: GameFn, what: &'static str, args: &[u64]) -> Result<u64, GameCallError> {
    let f = call::fixed(f, what)?;
    Ok(c.call(f, args)?)
}

/// Our memory for the slots, with the panes' names in it.
fn memory() -> Option<u64> {
    let kept = state().memory;
    if kept != 0 {
        return Some(kept);
    }
    let m = host_sys::mem::sys_alloc(SLOT_BYTES * SLOTS as u64, 16)?;
    for (slot, name) in layout::NAMES.iter().enumerate() {
        mem::write_bytes(m + SLOT_BYTES * slot as u64, NAME_AT, name.as_bytes()).then_some(())?;
    }
    state().memory = m;
    Some(m)
}

/// The label given to each text box of the part (the text and its shadow).
fn set_label(c: &mut impl Caller, part: u64, at: u64, label: &str) -> Result<(), GameCallError> {
    let mut text = [0u8; LABEL_MAX + 1];
    text[..label.len()].copy_from_slice(label.as_bytes());
    let record = at + RECORD_AT;
    if !(mem::write_bytes(at, TEXT_AT, &text)
        && mem::write::<u64>(record, 0, at + TEXT_AT)
        && mem::write::<u32>(record, 8, label.len() as u32)
        && mem::write::<u64>(record, 16, u64::MAX))
    {
        return Ok(());
    }
    let tree = call1(c, PART_LAYOUT, "a part's layout", &[part + PART_BODY])?;
    if tree == 0 {
        return Ok(());
    }
    let panes = mem::read::<u16>(tree, LAYOUT_COUNT).unwrap_or(0).min(64);
    for i in 0..panes {
        let pane = call1(c, LAYOUT_PANE, "a layout's pane", &[tree, u64::from(i)])?;
        if pane != 0 && mem::read::<u32>(pane, PANE_FLAGS).is_some_and(|f| (f >> 22) & 0xf == TEXT_BOX) {
            call1(c, SET_TEXT, "a text box's text", &[pane, record, 0])?;
        }
    }
    Ok(())
}

/// Shows each taken slot of the page and makes its button. A slot with none stays as the layout has it: hidden.
fn make(c: &mut impl Caller, system: u64, heap: u64) -> Result<(), GameCallError> {
    if !available() {
        return Ok(());
    }
    let page = mem::read_ptr(system, PAGE_PART).unwrap_or(0);
    let Some(ours) = memory().filter(|_| page != 0) else { return Ok(()) };
    let buttons = state().buttons.clone();
    for (slot, button) in buttons.iter().enumerate() {
        let at = ours + SLOT_BYTES * slot as u64;
        let part = call1(c, PART, "a layout's part", &[page, at + NAME_AT])?;
        if part == 0 {
            // (the layout was not edited)
            return Ok(());
        }
        let Some(button) = button else { continue };
        let tree = call1(c, PART_LAYOUT, "a part's layout", &[page + PART_BODY])?;
        let pane = call1(c, LAYOUT_PANE, "a layout's pane", &[tree, (layout::FIRST_PANE + slot) as u64])?;
        if pane == 0 {
            return Ok(());
        }
        let object = call1(c, ALLOC, "the game's allocation", &[BUTTON_SIZE, heap, 8])?;
        if object == 0 {
            return Ok(());
        }
        // (noted before the button is set up, so that its control is known as ours from its first state)
        {
            let mut s = state();
            s.page.parts[slot] = part;
            s.page.keys[slot] = button.key;
        }
        let made = call1(c, BUTTON_NEW, "a button's constructor", &[object, part])
            .and_then(|_| call1(c, BUTTON_INIT, "a button's set-up", &[object, heap]));
        if let Err(e) = made {
            let mut s = state();
            s.page.parts[slot] = 0;
            s.page.keys[slot] = 0;
            return Err(e);
        }
        // (shown only now that there is a button behind it)
        {
            let mut s = state();
            s.page.panes[slot] = pane;
            draw(&s);
        }
        set_label(c, part, at, &button.label)?;
    }
    Ok(())
}

// ---- the sites ----

/// `pauseButtons.layout`: a layout's bytes (x0) and its name (x25), about to be read.
pub(crate) fn on_layout(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let (data, name) = (g.x(0), g.x(25));
    let mut b = [0u8; 16];
    if data != 0 && mem::read_bytes(name, 0, &mut b) && &b == b"PaSystemMenu_00\0" {
        let copy = edited(data);
        if copy != 0 {
            g.set_x(0, copy);
        }
    }
    0
}

/// `pauseButtons.screen` (entry): the pause screen (x0) being set up.
pub(crate) fn on_screen(cx: &mut SiteCx<'_, '_>) -> i32 {
    let screen = cx.guest().x(0);
    state().page = Page { screen, ..Page::default() };
    0
}

/// `pauseButtons.page`: the System page (x20) has made its own buttons, from the heap x19.
pub(crate) fn on_page(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let (system, heap) = (g.x(20), g.x(19));
    if let Err(e) = make(g, system, heap) {
        host_sys::log::warn(&format!("pause menu: the mods' buttons were not made: {e}"));
    }
    0
}

/// `pauseButtons.state` (entry): a button control (x0) about to take the state w1.
pub(crate) fn on_state(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let (control, new) = (g.x(0), g.x(1) as u32);
    note(mem::read_ptr(control, CONTROL_PART).unwrap_or(0), CURSOR_ON.contains(&new));
    if let Err(e) = relabel_page(g) {
        host_sys::log::warn(&format!("pause menu: a button's new text was not given: {e}"));
    }
    0
}

/// The control of the part `part` has the cursor (`on`) or not: kept and told the host at once when the part is one of
/// our slots' (A may come before the next frame).
fn note(part: u64, on: bool) {
    let mut s = state();
    let Some(slot) = s.page.parts.iter().position(|&p| p != 0 && p == part) else { return };
    s.page.cursor[slot] = on;
    if on {
        s.playing = 0;
    }
    publish(&s);
}

/// The page's buttons given their texts again, when one changed.
fn relabel_page(c: &mut impl Caller) -> Result<(), GameCallError> {
    let (page, buttons, ours) = {
        let mut s = state();
        if !std::mem::take(&mut s.page.relabel) {
            return Ok(());
        }
        (s.page, s.buttons.clone(), s.memory)
    };
    for (slot, &part) in page.parts.iter().enumerate() {
        let Some(button) = buttons.iter().flatten().find(|b| b.key == page.keys[slot]) else { continue };
        if part != 0 && ours != 0 {
            set_label(c, part, ours + SLOT_BYTES * slot as u64, &button.label)?;
        }
    }
    Ok(())
}

/// `pauseButtons.gone` (entry): a screen (x0) being destroyed.
pub(crate) fn on_gone(cx: &mut SiteCx<'_, '_>) -> i32 {
    let screen = cx.guest().x(0);
    let mut s = state();
    if screen != 0 && screen == s.page.screen {
        s.page = Page::default();
        publish(&s);
    }
    0
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The tests share the module's one state.
    static ONE: Mutex<()> = Mutex::new(());

    /// Two buttons, keys 5 and 6, on a page's parts 0x10 and 0x20.
    fn two_on_a_page() -> std::sync::MutexGuard<'static, ()> {
        let one = ONE.lock().unwrap_or_else(PoisonError::into_inner);
        host_sys::fake::reset();
        {
            let mut s = state();
            s.buttons = [None, None];
            s.counted = [0; SLOTS];
            s.playing = 0;
        }
        assert!(add(5, "Five"));
        assert!(add(6, &"é".repeat(40)));
        state().page = Page { screen: 7, parts: [0x10, 0x20], keys: [5, 6], ..Page::default() };
        one
    }

    #[test]
    fn two_slots_and_their_labels() {
        let _one = two_on_a_page();
        assert!(!add(7, "Seven"), "both slots taken");
        assert_eq!(state().buttons[1].as_ref().unwrap().label.len(), LABEL_MAX, "cut at a whole letter");
        relabel(5, "Cinq");
        assert_eq!(state().buttons[0].as_ref().unwrap().label, "Cinq");
        assert!(state().page.relabel, "given to the page at its next state change");
        remove(5);
        assert!(add(7, "Seven"), "a slot freed");
    }

    #[test]
    fn a_press_is_its_own_buttons_though_the_cursor_moved_on() {
        let _one = two_on_a_page();
        assert!(frame(false).is_empty());
        assert!(!host_sys::fake::press_menu_button(), "on no button");
        note(0x10, true);
        note(0x30, true);
        assert!(host_sys::fake::press_menu_button(), "told at once, before any frame");
        note(0x10, false);
        note(0x20, true);
        assert_eq!(frame(false), [5], "the button pressed, not the one the cursor is on now");
        assert!(frame(false).is_empty(), "once");
        assert!(host_sys::fake::press_menu_button());
        assert_eq!(frame(false), [6]);
    }

    #[test]
    fn a_frame_never_undoes_what_the_cursor_just_did() {
        let _one = two_on_a_page();
        // (the cursor comes between two frames: the next one tells the host the same)
        assert!(frame(false).is_empty());
        note(0x10, true);
        assert!(frame(false).is_empty());
        assert!(host_sys::fake::press_menu_button());
        // (a moment of play as the menu opens is not believed; half a second of it is)
        let _ = frame(true);
        assert!(host_sys::fake::press_menu_button());
        for _ in 0..PLAY_FRAMES {
            let _ = frame(true);
        }
        assert!(!host_sys::fake::press_menu_button(), "no menu is up in play");
    }

    #[test]
    fn a_hidden_button_s_pane_follows_at_once() {
        let _one = two_on_a_page();
        host_sys::fake::map(0x80_0000, 0x100);
        host_sys::fake::write_u32(0x80_0000 + PANE_FLAGS, 0x4b);
        state().page.panes = [0x80_0000, 0];
        show(5, false);
        assert_eq!(mem::read::<u32>(0x80_0000, PANE_FLAGS), Some(0x4a));
        note(0x10, true);
        assert!(host_sys::fake::press_menu_button());
        assert!(frame(false).is_empty(), "a hidden button is not pressed");
        show(5, true);
        assert_eq!(mem::read::<u32>(0x80_0000, PANE_FLAGS), Some(0x4b));
    }

    #[test]
    fn a_removed_button_is_not_pressed() {
        let _one = two_on_a_page();
        note(0x10, true);
        remove(5);
        assert!(host_sys::fake::press_menu_button(), "still kept from the game while the page shows it");
        assert!(frame(false).is_empty());
    }
}
