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
//! The page is made when the game makes its pause screen. A button removed hides at once; one added takes a slot the page
//! already made and shows at once, and one added to a page with no such slot shows from the next time the game makes it.

pub mod layout;

use std::sync::Mutex;

use game_sites::SiteCx;
use guest::{GameFn, GuestCtx};

use crate::call::{self, Caller, GameCallError};
use crate::mem;

use crate::lock;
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
/// Starts a layout animation (animation, s0 the speed, w1 a flag the game gives 1 for `CursorLoop` and 0 for the
/// others).
const ANIM_PLAY: GameFn = GameFn(0x802e_e030);
/// Stops a layout animation (animation).
const ANIM_STOP: GameFn = GameFn(0x802f_0fe0);
/// Plays a button object's `Decide` animation, the click (button object).
const BUTTON_DECIDE: GameFn = GameFn(0x833d_dbf0);
/// Plays a button control's `Select` animation (control): the static glow of a button the cursor is on.
const CONTROL_SELECT: GameFn = GameFn(0x80ad_4fa0);
/// Plays a button control's `UnSelect` animation (control): the look of a button the cursor is not on.
const CONTROL_UNSELECT: GameFn = GameFn(0x80ad_51a0);
/// Plays the pause screen's UI sound (owner, control, suffix), picked by the control's name and the suffix.
const UI_SOUND: GameFn = GameFn(0x8046_2940);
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
/// Room for the expanded pause header's reusable caption panes.
const COPY_ROOM: usize = 0x10000;
/// A button control's part.
const CONTROL_PART: u64 = 0x20;
/// A button object's `CursorLoop` animation, bound by its set-up (`BUTTON_INIT`): the pulse of the glow around the
/// button the cursor is on. The game starts and stops it for its own five buttons as the cursor comes and goes, and
/// nothing does for a mod's, so [`pulse`] does.
const CURSOR_LOOP: u64 = 72;
/// What else a button object holds: the pause screen that owns it, its `Decide` animation, and its control.
const BUTTON_OWNER: u64 = 24;
const DECIDE_ANIM: u64 = 48;
const BUTTON_CONTROL: u64 = 96;
/// A layout animation's flags: bit 0 is set once it has played to its end.
const ANIM_FLAGS: u64 = 20;
const ANIM_ENDED: u16 = 1;
/// The System page's field holding its Options button. A press's sound is played under that button's control, so a
/// mod's button makes the same click as Options.
const SOUND_BUTTON: u64 = 72;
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
/// Our guest memory, a slot each: the pane's name, the label, the press's sound suffix, and the record the text setter
/// takes.
const NAME_AT: u64 = 0;
const TEXT_AT: u64 = 0x20;
const SOUND_AT: u64 = 0x58;
const RECORD_AT: u64 = 0x60;
const SLOT_BYTES: u64 = 0x80;
const DECIDE_SOUND: &[u8] = b"_decide\0";
// (the label is written as LABEL_MAX + 1 bytes: they and the sound stay clear of each other and of the record)
const _: () = assert!(TEXT_AT + (LABEL_MAX as u64) < SOUND_AT);
const _: () = assert!(SOUND_AT + DECIDE_SOUND.len() as u64 <= RECORD_AT);

#[derive(Debug, Clone, PartialEq, Eq)]
struct Button {
    key: u64,
    label: String,
    /// Shown on the page, or hidden there ([`show`]).
    visible: bool,
    granted: bool,
}

#[derive(Debug, Default, Clone, Copy)]
struct Page {
    screen: u64,
    /// The System page object, which holds the game's own five buttons.
    system: u64,
    /// Each slot's part and the button whose it is (0, none), and the pane that shows the part.
    parts: [u64; SLOTS],
    panes: [u64; SLOTS],
    keys: [u64; SLOTS],
    /// Each slot's button object (0, none), which holds its animations and its control.
    objects: [u64; SLOTS],
    /// Whether the cursor is on each, as its control's state last changed.
    cursor: [bool; SLOTS],
    /// Each slot's `Decide` animation is playing, from a press until it ends. The press is held back until then,
    /// which is when the game's own buttons act.
    deciding: [bool; SLOTS],
    /// Each slot's press, due to the mod at the next frame.
    ready: [bool; SLOTS],
    /// The pause screen's update has run for this page, so it reads the presses ([`effects_step`]). Until then the
    /// frame does ([`frame`]).
    updated: bool,
    /// A button's label changed since the page was given it.
    relabel: bool,
    /// A slot's button was replaced on the made page: its pane stays hidden, and no press of it counts, until its label
    /// is given on the game's thread ([`relabel_page`]).
    fresh: [bool; SLOTS],
}

#[derive(Debug, Default)]
struct State {
    buttons: [Option<Button>; SLOTS],
    page: Page,
    /// The host's count of each slot's presses when they were last read: each press is read once, by the pause
    /// screen's update or by the frame.
    taken: [u32; SLOTS],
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
        system: 0,
        parts: [0; SLOTS],
        panes: [0; SLOTS],
        keys: [0; SLOTS],
        objects: [0; SLOTS],
        cursor: [false; SLOTS],
        deciding: [false; SLOTS],
        ready: [false; SLOTS],
        updated: false,
        relabel: false,
        fresh: [false; SLOTS],
    },
    taken: [0; SLOTS],
    playing: 0,
    memory: 0,
    layouts: Vec::new(),
});

/// The lock, never held across a call into the game ([`crate::call`]).
fn state() -> std::sync::MutexGuard<'static, State> {
    lock(&STATE)
}

/// `label` cut to what a button shows, at a whole letter.
fn cut(label: &str) -> String {
    let mut end = label.len().min(LABEL_MAX);
    while !label.is_char_boundary(end) {
        end -= 1;
    }
    label[..end].to_owned()
}

/// A new text for `key`'s button: on the page at the next pause-screen update (the game's thread), so within a frame
/// while the menu is open.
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
    state().buttons.iter().flatten().filter(|b| b.granted).map(|b| b.label.clone()).collect()
}

/// Puts a button of `key` (not 0) in a slot the page already made for a released button, else in the first free
/// slot: false when every slot is taken.
#[must_use]
pub fn add(key: u64, label: &str) -> bool {
    let mut s = state();
    // (a free slot the page already made a button for, with no button behind its key, is preferred: the new button takes
    // it, so it shows at once. Else the first free slot)
    let reusable = |s: &State, i: usize| {
        s.buttons[i].is_none()
            && s.page.parts[i] != 0
            && s.page.objects[i] != 0
            && !s.buttons.iter().flatten().any(|b| b.key == s.page.keys[i])
    };
    let reuse = (0..SLOTS).find(|&i| reusable(&s, i));
    let Some(slot) = reuse.or_else(|| s.buttons.iter().position(Option::is_none)) else { return false };
    s.buttons[slot] = Some(Button { key, label: cut(label), visible: true, granted: true });
    if reuse.is_some() {
        s.page.keys[slot] = key;
        // (nothing of the old button's carries over: a click playing, a press ready or counted by the host)
        s.page.deciding[slot] = false;
        s.page.ready[slot] = false;
        s.taken[slot] = host_sys::input::pad_menu_presses(slot as i32 + 1);
        s.page.fresh[slot] = true;
        s.page.relabel = true;
        draw(&s);
    }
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

/// A revoked button keeps its slot and visibility preference, but no unfinished press.
pub fn set_grant(key: u64, granted: bool) {
    let mut s = state();
    let Some(button) = s.buttons.iter_mut().flatten().find(|b| b.key == key) else { return };
    button.granted = granted;
    if let Some(slot) = s.page.keys.iter().position(|&k| k == key) {
        s.page.ready[slot] = false;
        s.page.deciding[slot] = false;
        s.taken[slot] = host_sys::input::pad_menu_presses(slot as i32 + 1);
    }
    draw(&s);
}

/// Whether `key` is a button's, and one shown.
fn shown(s: &State, key: u64) -> bool {
    s.buttons.iter().flatten().any(|b| b.key == key && b.granted && b.visible)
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
    for (slot, &pane) in s.page.panes.iter().enumerate() {
        if pane != 0 {
            draw_pane(pane, shown(s, s.page.keys[slot]) && !s.page.fresh[slot]);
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
fn slot_of(s: &State, custom: bool) -> i32 {
    match s.page.cursor.iter().position(|&on| on) {
        // A registered page parks the native cursor on System. Keep tracking A
        // across the handoff without giving it to the hidden button.
        Some(_) if custom => 0,
        // (a button taken away keeps its A from the game while the page still shows it: choosing it would lock the page)
        Some(i) => i as i32 + 1,
        None if s.buttons.iter().any(Option::is_some) || s.page.keys.iter().any(|&k| k != 0) => 0,
        None => -1,
    }
}

/// The host told, under the lock (atomics: no call into the game).
fn publish(s: &State) {
    let custom = s.page.cursor.contains(&true) && crate::menus::pause_pages::custom_controls_active();
    host_sys::input::pad_menu_button(slot_of(s, custom));
}

/// What a press does to the button the game draws: its effects, as the game's own buttons have them.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Effect {
    /// The `Decide` animation over the button and the press's sound (`sound`: the suffix's text in guest memory), made
    /// as the control `control` makes it (0: the button's own).
    Press { object: u64, sound: u64, control: u64 },
    /// `Decide` has ended: the button's own look again, selected while the cursor is on it.
    Settle { object: u64, selected: bool },
}

/// One effect, in the game. For a press, whether its `Decide` started: a sound that failed after it is only logged, as
/// the animation plays all the same and its end is still waited for.
fn run(c: &mut GuestCtx<'_>, effect: Effect) -> Result<bool, GameCallError> {
    match effect {
        Effect::Press { object, sound, control } => {
            let own = mem::read_ptr(object, BUTTON_CONTROL).unwrap_or(0);
            let owner = mem::read_ptr(object, BUTTON_OWNER).unwrap_or(0);
            if owner == 0 || own == 0 {
                return Ok(false);
            }
            call1(c, BUTTON_DECIDE, "a button's Decide animation", &[object])?;
            let control = if control == 0 { own } else { control };
            if let Err(e) = call1(c, UI_SOUND, "the pause screen's UI sound", &[owner, control, sound]) {
                host_sys::log::warn(&format!("pause menu: a press's sound was not played: {e}"));
            }
            Ok(true)
        }
        Effect::Settle { object, selected } => {
            // (the game plays `UnSelect` here, as it leaves the page. A mod's button stays on it, so it takes the look
            // of where the cursor is. `CursorLoop` keeps running, as on the game's buttons)
            let control = mem::read_ptr(object, BUTTON_CONTROL).unwrap_or(0);
            if control != 0 {
                let (f, what) = if selected {
                    (CONTROL_SELECT, "a control's selected animation")
                } else {
                    (CONTROL_UNSELECT, "a control's unselected animation")
                };
                call1(c, f, what, &[control])?;
            }
            Ok(true)
        }
    }
}

/// A game frame's (`playing`: the game is in play, not paused): the host told again where the cursor is, and the keys of
/// the buttons pressed since the last frame.
#[must_use]
pub fn frame(playing: bool) -> Vec<u64> {
    let mut s = state();
    let mut pressed = Vec::new();
    for slot in 0..SLOTS {
        let key = s.page.keys[slot];
        // (once the pause screen's update runs, it reads the presses and makes their effects first)
        if !s.page.updated {
            let count = host_sys::input::pad_menu_presses(slot as i32 + 1);
            let new = count.wrapping_sub(s.taken[slot]);
            s.taken[slot] = count;
            if new != 0 && shown(&s, key) && !s.page.fresh[slot] {
                pressed.push(key);
            }
        }
        if std::mem::take(&mut s.page.ready[slot]) && shown(&s, key) && !s.page.fresh[slot] {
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

/// `menu.update` (entry): a menu screen's update, which runs before its controller handles the buttons' requests and
/// steps the animations. For the pause screen, a press of a mod's button makes its effects here, so they start in the
/// frame the press is read in, as the game's own buttons' do.
pub(crate) fn on_update(g: &mut GuestCtx<'_>, screen: u64) {
    if screen == 0 || state().page.screen != screen {
        return;
    }
    // (a replaced button's label first, on the game's thread, before it shows or can be pressed)
    if let Err(e) = relabel_page(g) {
        host_sys::log::warn(&format!("pause menu: a button's new text was not given: {e}"));
    }
    let effects = {
        let mut s = state();
        if s.page.screen != screen {
            return;
        }
        s.page.updated = true;
        effects_step(&mut s)
    };
    // (never with the lock held: the game's calls can wait on other threads)
    for effect in effects {
        let started = run(g, effect).unwrap_or_else(|e| {
            host_sys::log::warn(&format!("pause menu: a press's effect was not made: {e}"));
            false
        });
        // (a press whose `Decide` did not start has no end to wait for: it is given at the next frame)
        if let Effect::Press { object, .. } = effect
            && !started
        {
            let mut s = state();
            for slot in 0..SLOTS {
                if s.page.objects[slot] == object && s.page.deciding[slot] {
                    s.page.deciding[slot] = false;
                    s.page.ready[slot] = true;
                }
            }
        }
    }
}

/// [`on_update`]'s bookkeeping: the effects to make.
fn effects_step(s: &mut State) -> Vec<Effect> {
    let mut effects = Vec::new();
    for slot in 0..SLOTS {
        let object = s.page.objects[slot];
        let flags = mem::read_ptr(object, DECIDE_ANIM).and_then(|a| mem::read::<u16>(a, ANIM_FLAGS));
        // (waited for wherever the cursor went, as the game's own button finishes its click: the cursor only decides
        // the look it settles to)
        if s.page.deciding[slot] && (object == 0 || flags.is_none_or(|f| f & ANIM_ENDED != 0)) {
            s.page.deciding[slot] = false;
            s.page.ready[slot] = true;
            if object != 0 {
                effects.push(Effect::Settle { object, selected: s.page.cursor[slot] });
            }
        }
        let count = host_sys::input::pad_menu_presses(slot as i32 + 1);
        let new = count.wrapping_sub(s.taken[slot]);
        s.taken[slot] = count;
        // (a press while `Decide` plays is ignored, as on the game's own buttons)
        if new == 0 || !shown(s, s.page.keys[slot]) || s.page.fresh[slot] || s.page.deciding[slot] {
            continue;
        }
        if object != 0 && s.memory != 0 && flags.is_some() {
            s.page.deciding[slot] = true;
            let control = mem::read_ptr(s.page.system, SOUND_BUTTON)
                .and_then(|button| mem::read_ptr(button, BUTTON_CONTROL))
                .unwrap_or(0);
            effects.push(Effect::Press { object, sound: s.memory + SLOT_BYTES * slot as u64 + SOUND_AT, control });
        } else {
            // (no `Decide` to play: given at once)
            s.page.ready[slot] = true;
        }
    }
    effects
}

/// The edited copy of the layout at `at`, or 0 when it is not the layout known. The copies are kept by what the layout
/// holds: another loaded where an earlier one was gets its own, and the same one again the copy made before.
fn edited(at: u64, add: fn(&[u8], u64) -> Option<Vec<u8>>) -> u64 {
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
    let copy = add(&offsets, 0)
        .filter(|new| new.len() <= size + COPY_ROOM)
        .and_then(|probe| {
            let to = host_sys::mem::sys_alloc(probe.len() as u64, 0x100)?;
            layout::rebase(&mut old, at, to);
            let new = add(&old, to)?;
            mem::write_bytes(to, 0, &new).then_some(to)
        })
        .unwrap_or(0);
    if copy == 0 {
        host_sys::log::warn("pause menu: no extension for this native layout");
    }
    state().layouts.push((hash, copy));
    copy
}

fn call1(c: &mut impl Caller, f: GameFn, what: &'static str, args: &[u64]) -> Result<u64, GameCallError> {
    let f = call::fixed(f, what)?;
    Ok(c.call(f, args)?)
}

/// Our memory for the slots, with the panes' names and the press's sound suffix in it.
fn memory() -> Option<u64> {
    let kept = state().memory;
    if kept != 0 {
        return Some(kept);
    }
    let m = host_sys::mem::sys_alloc(SLOT_BYTES * (SLOTS + layout::TAB_NAMES.len()) as u64, 16)?;
    for (slot, name) in layout::NAMES.iter().enumerate() {
        mem::write_bytes(m + SLOT_BYTES * slot as u64, NAME_AT, name.as_bytes()).then_some(())?;
        mem::write_bytes(m + SLOT_BYTES * slot as u64, SOUND_AT, DECIDE_SOUND).then_some(())?;
    }
    state().memory = m;
    Some(m)
}

fn label_record(at: u64, label: &str) -> Option<u64> {
    let mut text = [0u8; LABEL_MAX + 1];
    text.get_mut(..label.len())?.copy_from_slice(label.as_bytes());
    let record = at + RECORD_AT;
    (mem::write_bytes(at, TEXT_AT, &text)
        && mem::write::<u64>(record, 0, at + TEXT_AT)
        && mem::write::<u32>(record, 8, label.len() as u32)
        && mem::write::<u64>(record, 16, u64::MAX))
    .then_some(record)
}

/// The label given to each text box of the part (the text and its shadow).
fn set_label(c: &mut impl Caller, part: u64, at: u64, label: &str) -> Result<(), GameCallError> {
    let tree = call1(c, PART_LAYOUT, "a part's layout", &[part + PART_BODY])?;
    if tree == 0 {
        return Ok(());
    }
    let Some(record) = label_record(at, label) else { return Ok(()) };
    let panes = mem::read::<u16>(tree, LAYOUT_COUNT).unwrap_or(0).min(64);
    for i in 0..panes {
        let pane = call1(c, LAYOUT_PANE, "a layout's pane", &[tree, u64::from(i)])?;
        if pane != 0 && mem::read::<u32>(pane, PANE_FLAGS).is_some_and(|f| (f >> 22) & 0xf == TEXT_BOX) {
            call1(c, SET_TEXT, "a text box's text", &[pane, record, 0])?;
        }
    }
    Ok(())
}

/// The tab already knows its visible Plus text pane. A failed write must leave the slot unbound.
pub(crate) fn set_tab_label(c: &mut impl Caller, pane: u64, slot: usize, label: &str) -> Result<bool, GameCallError> {
    if !mem::read::<u32>(pane, PANE_FLAGS).is_some_and(|f| (f >> 22) & 0xf == TEXT_BOX) {
        return Ok(false);
    }
    let Some(base) = memory() else { return Ok(false) };
    let Some(record) = label_record(base + (SLOTS + slot) as u64 * SLOT_BYTES, label) else { return Ok(false) };
    call1(c, SET_TEXT, "a tab's text", &[pane, record, 0])?;
    Ok(true)
}

/// Shows each taken slot of the page and makes its button. A slot with none stays as the layout has it: hidden.
fn make(c: &mut impl Caller, system: u64, heap: u64) -> Result<(), GameCallError> {
    if !available() {
        return Ok(());
    }
    state().page.system = system;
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
            s.page.objects[slot] = object;
        }
        let made = call1(c, BUTTON_NEW, "a button's constructor", &[object, part])
            .and_then(|_| call1(c, BUTTON_INIT, "a button's set-up", &[object, heap]));
        if let Err(e) = made {
            let mut s = state();
            s.page.parts[slot] = 0;
            s.page.keys[slot] = 0;
            s.page.objects[slot] = 0;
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
    if data != 0 && mem::read_bytes(name, 0, &mut b) {
        let copy = if &b == b"PaSystemMenu_00\0" {
            edited(data, layout::add_slots)
        } else if b.starts_with(b"MenuOverlay_00\0") {
            edited(data, layout::add_tabs)
        } else {
            0
        };
        if copy != 0 {
            g.set_x(0, copy);
        }
    }
    0
}

/// `pauseButtons.screen` (entry): the pause screen (x0) being set up.
pub(crate) fn on_screen(cx: &mut SiteCx<'_, '_>) -> i32 {
    let screen = cx.guest().x(0);
    crate::menus::pause_scene_started(screen);
    let mut s = state();
    s.page = Page { screen, ..Page::default() };
    // (a press made before this page is not this page's)
    for (slot, taken) in s.taken.iter_mut().enumerate() {
        *taken = host_sys::input::pad_menu_presses(slot as i32 + 1);
    }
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
    if let Some((object, on)) = note(mem::read_ptr(control, CONTROL_PART).unwrap_or(0), CURSOR_ON.contains(&new))
        && let Err(e) = pulse(g, object, on)
    {
        host_sys::log::warn(&format!("pause menu: a button's glow was not set: {e}"));
    }
    if let Err(e) = relabel_page(g) {
        host_sys::log::warn(&format!("pause menu: a button's new text was not given: {e}"));
    }
    0
}

/// The control of the part `part` has the cursor (`on`) or not: kept and told the host at once when the part is one of
/// our slots' (A may come before the next frame). When the cursor came or went, that slot's button object and which.
fn note(part: u64, on: bool) -> Option<(u64, bool)> {
    let mut s = state();
    let slot = s.page.parts.iter().position(|&p| p != 0 && p == part)?;
    let was = std::mem::replace(&mut s.page.cursor[slot], on);
    if on {
        s.playing = 0;
    }
    publish(&s);
    (was != on && s.page.objects[slot] != 0).then_some((s.page.objects[slot], on))
}

/// The glow of the button object `object` pulsing while the cursor is on it, as the game's own buttons' is: its
/// `CursorLoop` animation started as the cursor comes (at the speed 1.0), stopped as it goes.
fn pulse(c: &mut GuestCtx<'_>, object: u64, on: bool) -> Result<(), GameCallError> {
    let animation = mem::read_ptr(object, CURSOR_LOOP).unwrap_or(0);
    if animation == 0 {
        return Ok(());
    }
    if on {
        // (the speed in s0, as the game passes it, and the site's own v0 put back after)
        let kept = c.vreg(0);
        c.set_vreg_f32(0, 1.0);
        let started = call1(c, ANIM_PLAY, "an animation's start", &[animation, 1]);
        c.set_vreg(0, kept);
        started?;
    } else {
        call1(c, ANIM_STOP, "an animation's stop", &[animation])?;
    }
    Ok(())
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
            if let Err(e) = set_label(c, part, ours + SLOT_BYTES * slot as u64, &button.label) {
                state().page.relabel = true;
                return Err(e);
            }
            // (given: a replaced button shows now, if it is still the page's)
            let mut s = state();
            if s.page.keys[slot] == button.key && s.page.fresh[slot] {
                // (only a button that was not showing yet: a press made while it was hidden is not its, counted as
                // read before it shows. A button already visible keeps its presses, a relabel never swallows one)
                s.taken[slot] = host_sys::input::pad_menu_presses(slot as i32 + 1);
                s.page.fresh[slot] = false;
            }
        }
    }
    draw(&state());
    Ok(())
}

/// `pauseButtons.gone` (entry): a screen (x0) being destroyed.
pub(crate) fn on_gone(cx: &mut SiteCx<'_, '_>) -> i32 {
    let screen = cx.guest().x(0);
    crate::menus::pause_scene_gone(screen);
    let mut s = state();
    if screen != 0 && screen == s.page.screen {
        s.page = Page::default();
        publish(&s);
    }
    0
}

#[cfg(test)]
mod tests {
    use std::cell::RefCell;
    use std::rc::Rc;

    use super::*;

    /// Two buttons, keys 5 and 6, on a page's parts 0x10 and 0x20.
    fn two_on_a_page() -> std::sync::MutexGuard<'static, ()> {
        let one = lock(&crate::menus::PAUSE_TESTS);
        host_sys::fake::reset();
        {
            let mut s = state();
            s.buttons = [None, None];
            s.taken = [0; SLOTS];
            s.playing = 0;
        }
        assert!(add(5, "Five"));
        assert!(add(6, &"é".repeat(40)));
        state().page = Page { screen: 7, parts: [0x10, 0x20], keys: [5, 6], ..Page::default() };
        one
    }

    #[test]
    fn a_parked_system_cursor_does_not_take_a_from_the_pause_body() {
        let _one = two_on_a_page();
        note(0x10, true);
        let s = state();
        assert_eq!(slot_of(&s, true), 0);
        assert_eq!(slot_of(&s, false), 1);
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

    /// A caller whose every game call returns 0 (the fake game has no guest thread to call on).
    struct NoLayout;

    impl Caller for NoLayout {
        fn call_with(
            &mut self,
            _: GameFn,
            _: guest::CallOpts,
            _: &[u64],
        ) -> Result<host_sys::call::CallResult, guest::CallError> {
            Ok(host_sys::call::CallResult::default())
        }

        fn stack_pointer(&self) -> Option<u64> {
            None
        }
    }

    /// The changed labels given, as [`on_update`] gives them (no part has a layout here: their text calls have nothing
    /// to set, but the function must be there).
    fn labels_given() {
        host_sys::fake::add_function(PART_LAYOUT.0, |_| host_sys::call::CallResult::default());
        assert!(relabel_page(&mut NoLayout).is_ok());
    }

    #[test]
    fn a_button_added_again_on_a_made_page_shows_at_once() {
        let _one = two_on_a_page();
        host_sys::fake::map(0x80_0000, 0x100);
        host_sys::fake::write_u32(0x80_0000 + PANE_FLAGS, 0x4b);
        {
            let mut s = state();
            s.page.panes = [0x80_0000, 0];
            s.page.objects = [0x80_4000, 0];
            s.memory = 0x90_0000;
        }
        remove(5);
        assert_eq!(mem::read::<u32>(0x80_0000, PANE_FLAGS), Some(0x4a), "hidden as it is taken out");
        assert!(add(9, "Nine"));
        assert_eq!(mem::read::<u32>(0x80_0000, PANE_FLAGS), Some(0x4a), "hidden until its own text is given");
        assert_eq!(state().page.keys[0], 9);
        assert!(state().page.relabel, "its text is given again");
        labels_given();
        assert_eq!(mem::read::<u32>(0x80_0000, PANE_FLAGS), Some(0x4b), "shown with the new key");
        show(9, false);
        assert_eq!(mem::read::<u32>(0x80_0000, PANE_FLAGS), Some(0x4a), "its own setting hides it");
        show(9, true);
        assert_eq!(mem::read::<u32>(0x80_0000, PANE_FLAGS), Some(0x4b), "and shows it");
    }

    #[test]
    fn a_replacement_does_not_inherit_the_old_buttons_click_or_press() {
        let _one = two_on_a_page();
        a_button_to_press();
        assert!(host_sys::fake::press_menu_button());
        assert_eq!(effects_step(&mut state()).len(), 1, "the click plays");
        remove(5);
        assert!(add(9, "Nine"));
        labels_given();
        decide_ends();
        assert!(effects_step(&mut state()).is_empty(), "no end of a click to settle");
        assert!(frame(false).is_empty(), "the replacement was not chosen");
        assert!(!state().page.deciding[0] && !state().page.ready[0]);
        // (a press ready or counted by the host before the swap)
        state().page.ready[0] = true;
        remove(9);
        assert!(add(10, "Ten"));
        labels_given();
        assert!(frame(false).is_empty(), "a ready press is dropped with the old button");
    }

    #[test]
    fn a_replacement_takes_the_slot_whose_page_object_exists() {
        let _one = two_on_a_page();
        remove(5);
        remove(6);
        // (the page made only slot 1's button)
        {
            let mut s = state();
            s.page.parts = [0, 0x20];
            s.page.objects = [0, 0x80_4000];
        }
        assert!(add(9, "Nine"));
        assert!(state().buttons[1].is_some() && state().buttons[0].is_none(), "the slot with an object");
        assert_eq!(state().page.keys[1], 9);
    }

    #[test]
    fn a_replaced_button_is_not_pressed_before_its_label_is_given() {
        let _one = two_on_a_page();
        a_button_to_press();
        remove(5);
        assert!(add(9, "Nine"));
        note(0x10, true);
        assert!(effects_step(&mut state()).is_empty());
        assert!(frame(false).is_empty());
        // (a press while it is hidden, read by nothing before its label is given, is not its either)
        assert!(host_sys::fake::press_menu_button());
        labels_given();
        assert!(effects_step(&mut state()).is_empty(), "pressed before it showed");
        assert!(host_sys::fake::press_menu_button());
        assert_eq!(effects_step(&mut state()).len(), 1, "and once it shows, pressed");
    }

    #[test]
    fn a_relabel_keeps_the_press_of_a_button_already_showing() {
        let _one = two_on_a_page();
        a_button_to_press();
        assert!(!state().page.fresh[0], "slot 0's button is already showing");
        assert!(host_sys::fake::press_menu_button());
        relabel(5, "Cinq");
        labels_given();
        assert!(!state().page.relabel, "the relabel ran");
        assert_eq!(effects_step(&mut state()).len(), 1, "the press survived the relabel, once");
        assert!(effects_step(&mut state()).is_empty(), "and is not given again");
    }

    #[test]
    fn a_removed_button_is_not_pressed() {
        let _one = two_on_a_page();
        note(0x10, true);
        remove(5);
        assert!(host_sys::fake::press_menu_button(), "still kept from the game while the page shows it");
        assert!(frame(false).is_empty());
    }

    /// The game's start and stop of a layout animation, stood in for: each call as (function, animation, flag), the
    /// stop's flag 0 (it takes none).
    fn animation_calls() -> Rc<RefCell<Vec<(u64, u64, u64)>>> {
        let calls = Rc::new(RefCell::new(Vec::new()));
        for f in [ANIM_PLAY, ANIM_STOP] {
            let calls = Rc::clone(&calls);
            host_sys::fake::add_function(f.0, move |a| {
                calls.borrow_mut().push((f.0, a[0], a.get(1).copied().unwrap_or(0)));
                host_sys::call::CallResult::default()
            });
        }
        calls
    }

    /// A control at `control` of the part `part`, as the game's button controls hold their part.
    fn control_of(control: u64, part: u64) -> u64 {
        host_sys::fake::map(control, 0x40);
        host_sys::fake::write_u64(control + CONTROL_PART, part);
        control
    }

    /// The control at `control` taking the state `new`, as the game's state setter hands it to `pauseButtons.state`.
    fn takes(control: u64, new: u32) {
        let mut regs = guest::Ctx::zeroed();
        regs.x[0] = control;
        regs.x[1] = u64::from(new);
        guest::GuestCtx::new(&mut regs).set_vreg(0, [0x1234, 0x5678]);
        assert_eq!(crate::engine::run_site("pauseButtons.state", &mut regs), 0);
        assert_eq!(guest::GuestCtx::new(&mut regs).vreg(0), [0x1234, 0x5678], "the site's own v0 put back");
    }

    #[test]
    fn the_cursor_on_a_mod_s_button_starts_its_pulse_and_leaving_stops_it() {
        let _one = two_on_a_page();
        let calls = animation_calls();
        host_sys::fake::map(0x80_4000, 0x100);
        host_sys::fake::write_u64(0x80_4000 + CURSOR_LOOP, 0x80_6000);
        state().page.objects = [0x80_4000, 0];
        let ours = control_of(0x80_1000, 0x10);
        takes(ours, 1);
        assert_eq!(*calls.borrow(), [(ANIM_PLAY.0, 0x80_6000, 1)], "started, looping, as the game starts its own");
        takes(ours, 3);
        assert_eq!(calls.borrow().len(), 1, "a second state with the cursor still on it restarts nothing");
        takes(ours, 2);
        assert_eq!(calls.borrow()[1..], [(ANIM_STOP.0, 0x80_6000, 0)], "stopped as the cursor leaves");
        takes(ours, 0);
        assert_eq!(calls.borrow().len(), 2);
    }

    #[test]
    fn a_game_s_own_button_or_a_slot_without_its_object_is_left_alone() {
        let _one = two_on_a_page();
        let calls = animation_calls();
        takes(control_of(0x80_1000, 0x10), 1);
        assert!(calls.borrow().is_empty(), "no button object yet");
        assert!(host_sys::fake::press_menu_button(), "the cursor is kept all the same");
        takes(control_of(0x80_2000, 0x30), 1);
        assert!(calls.borrow().is_empty(), "a part that is none of ours: the game's own button");
    }

    /// A button object at `object` whose `Decide` animation is at `anim`, with its flags `flags`.
    fn object_with_decide(object: u64, anim: u64, flags: u32) {
        host_sys::fake::map(object, 0x100);
        host_sys::fake::map(anim, 0x100);
        host_sys::fake::write_u32(anim + ANIM_FLAGS, flags);
        ptr(object + DECIDE_ANIM, anim);
    }

    /// A pointer written where the game keeps one.
    fn ptr(at: u64, v: u64) {
        host_sys::fake::write_u32(at, v as u32);
        host_sys::fake::write_u32(at + 4, (v >> 32) as u32);
    }

    /// Slot 0's button object at 0x80_4000 with its `Decide` at 0x80_5000 (playing), our memory, and the cursor on it.
    fn a_button_to_press() {
        object_with_decide(0x80_4000, 0x80_5000, 0);
        {
            let mut s = state();
            s.page.objects = [0x80_4000, 0];
            s.memory = 0x90_0000;
        }
        note(0x10, true);
    }

    /// Slot 0's `Decide` played to its end.
    fn decide_ends() {
        host_sys::fake::write_u32(0x80_5000 + ANIM_FLAGS, u32::from(ANIM_ENDED));
    }

    #[test]
    fn a_press_plays_decide_and_its_sound_and_settles_when_decide_ends() {
        let _one = two_on_a_page();
        a_button_to_press();
        assert!(host_sys::fake::press_menu_button());
        // (the pause screen's update runs first in a game frame, and starts the effects)
        assert_eq!(
            effects_step(&mut state()),
            [Effect::Press { object: 0x80_4000, sound: 0x90_0000 + SOUND_AT, control: 0 }],
            "no System page known: the button's own control"
        );
        assert!(frame(false).is_empty(), "the press is held back while Decide plays");
        assert!(effects_step(&mut state()).is_empty(), "Decide still plays");
        decide_ends();
        assert!(frame(false).is_empty(), "still held");
        assert_eq!(effects_step(&mut state()), [Effect::Settle { object: 0x80_4000, selected: true }], "it ended");
        assert_eq!(frame(false), [5], "given as it ended");
        assert!(frame(false).is_empty(), "once");
        assert!(effects_step(&mut state()).is_empty(), "once");
    }

    #[test]
    fn revoking_a_system_button_cancels_decide_and_input_while_suspended() {
        let _one = two_on_a_page();
        a_button_to_press();
        assert!(host_sys::fake::press_menu_button());
        assert_eq!(effects_step(&mut state()).len(), 1);
        set_grant(5, false);
        show(5, true);
        assert!(!shown(&state(), 5));
        assert!(shown(&state(), 6));
        decide_ends();
        assert!(host_sys::fake::press_menu_button());
        set_grant(5, true);
        assert!(effects_step(&mut state()).is_empty());
        assert!(frame(false).is_empty());
        assert!(host_sys::fake::press_menu_button());
        assert_eq!(frame(false), [5]);
    }

    #[test]
    fn a_press_over_a_slot_without_its_object_or_a_hidden_one_has_no_effects() {
        let _one = two_on_a_page();
        state().memory = 0x90_0000;
        note(0x10, true);
        assert!(host_sys::fake::press_menu_button());
        assert!(effects_step(&mut state()).is_empty(), "no button object yet");
        assert_eq!(frame(false), [5], "given at once: no Decide to wait for");
        state().page.objects = [0x80_4000, 0];
        show(5, false);
        note(0x10, true);
        assert!(host_sys::fake::press_menu_button());
        assert!(effects_step(&mut state()).is_empty(), "a hidden button is not pressed");
        assert!(frame(false).is_empty());
    }

    #[test]
    fn a_press_whose_decide_cannot_be_read_is_given_at_once() {
        let _one = two_on_a_page();
        {
            let mut s = state();
            s.page.objects = [0x80_4000, 0];
            s.memory = 0x90_0000;
        }
        host_sys::fake::map(0x80_4000, 0x100);
        note(0x10, true);
        assert!(host_sys::fake::press_menu_button());
        assert!(effects_step(&mut state()).is_empty(), "no Decide animation: nothing is started");
        assert_eq!(frame(false), [5], "and nothing is waited for");
    }

    #[test]
    fn the_cursor_leaving_during_decide_still_waits_for_its_end() {
        let _one = two_on_a_page();
        a_button_to_press();
        assert!(host_sys::fake::press_menu_button());
        assert_eq!(effects_step(&mut state()).len(), 1);
        note(0x10, false);
        assert!(effects_step(&mut state()).is_empty(), "Decide still plays");
        assert!(frame(false).is_empty(), "held until it ends, wherever the cursor is");
        decide_ends();
        assert_eq!(
            effects_step(&mut state()),
            [Effect::Settle { object: 0x80_4000, selected: false }],
            "the look of a button the cursor is not on"
        );
        assert_eq!(frame(false), [5]);
    }

    #[test]
    fn a_press_makes_the_sound_of_the_options_button_the_game_s_own_third() {
        let _one = two_on_a_page();
        a_button_to_press();
        // (the System page, its third button's object, and that object's control)
        for at in [0xa0_0000u64, 0xa1_0000] {
            host_sys::fake::map(at, 0x100);
        }
        ptr(0xa0_0000 + SOUND_BUTTON, 0xa1_0000);
        ptr(0xa1_0000 + BUTTON_CONTROL, 0xa2_0000);
        state().page.system = 0xa0_0000;
        assert!(host_sys::fake::press_menu_button());
        let effects = effects_step(&mut state());
        assert_eq!(effects, [Effect::Press { object: 0x80_4000, sound: 0x90_0000 + SOUND_AT, control: 0xa2_0000 }]);
    }

    #[test]
    fn a_press_before_the_pause_screen_s_update_runs_is_given_by_the_frame() {
        let _one = two_on_a_page();
        a_button_to_press();
        assert!(host_sys::fake::press_menu_button());
        assert_eq!(frame(false), [5], "no update has run for this page: the frame reads the press");
        assert!(effects_step(&mut state()).is_empty(), "read once: no click for a press already given");
    }

    #[test]
    fn once_the_update_runs_a_frame_before_it_leaves_the_press_to_it() {
        let _one = two_on_a_page();
        a_button_to_press();
        state().page.updated = true;
        assert!(host_sys::fake::press_menu_button());
        assert!(frame(false).is_empty(), "the frame came first: the press is the update's");
        assert_eq!(effects_step(&mut state()).len(), 1, "the click, for that press");
        decide_ends();
        assert_eq!(effects_step(&mut state()).len(), 1, "settled");
        assert_eq!(frame(false), [5]);
        assert!(frame(false).is_empty(), "once");
    }

    #[test]
    fn a_second_press_while_decide_plays_changes_nothing() {
        let _one = two_on_a_page();
        a_button_to_press();
        state().page.updated = true;
        assert!(host_sys::fake::press_menu_button());
        assert_eq!(effects_step(&mut state()).len(), 1, "the first press");
        assert!(frame(false).is_empty(), "held");
        assert!(host_sys::fake::press_menu_button());
        assert!(frame(false).is_empty(), "the frame leaves it to the update");
        assert!(effects_step(&mut state()).is_empty(), "no second animation or sound");
        decide_ends();
        let _ = effects_step(&mut state());
        assert_eq!(frame(false), [5], "one press given");
        assert!(frame(false).is_empty());
    }

    #[test]
    fn a_press_as_decide_ends_is_a_click_of_its_own() {
        let _one = two_on_a_page();
        a_button_to_press();
        state().page.updated = true;
        assert!(host_sys::fake::press_menu_button());
        assert_eq!(effects_step(&mut state()).len(), 1);
        decide_ends();
        assert!(host_sys::fake::press_menu_button(), "between the update's read and the next");
        assert_eq!(
            effects_step(&mut state()),
            [
                Effect::Settle { object: 0x80_4000, selected: true },
                Effect::Press { object: 0x80_4000, sound: 0x90_0000 + SOUND_AT, control: 0 }
            ]
        );
        assert_eq!(frame(false), [5], "the first press, once");
        host_sys::fake::write_u32(0x80_5000 + ANIM_FLAGS, 0);
        assert!(effects_step(&mut state()).is_empty(), "the second's Decide plays");
        assert!(frame(false).is_empty(), "the second is held, not given with the first");
        decide_ends();
        let _ = effects_step(&mut state());
        assert_eq!(frame(false), [5], "the second, after its own Decide");
    }

    /// Each call to a stood-in game function: (function, its arguments).
    type Calls = Rc<RefCell<Vec<(u64, Vec<u64>)>>>;

    /// The game functions a click calls, stood in for.
    fn click_calls() -> Calls {
        let calls = Rc::new(RefCell::new(Vec::new()));
        for f in [BUTTON_DECIDE, UI_SOUND, CONTROL_SELECT, CONTROL_UNSELECT] {
            let calls = Rc::clone(&calls);
            host_sys::fake::add_function(f.0, move |a| {
                calls.borrow_mut().push((f.0, a.to_vec()));
                host_sys::call::CallResult::default()
            });
        }
        calls
    }

    /// The `menu.update` site run for `screen`, as the game's menu screens' update enters it.
    fn menu_update(screen: u64) {
        let mut regs = guest::Ctx::zeroed();
        regs.x[crate::layout::menus::UPDATE_SCREEN_REG] = screen;
        assert_eq!(crate::engine::run_site("menu.update", &mut regs), 0);
    }

    #[test]
    fn the_menu_update_site_clicks_with_the_game_s_functions() {
        let _one = two_on_a_page();
        let calls = click_calls();
        a_button_to_press();
        // (the button's owner and control, and the System page's Options button with its control)
        ptr(0x80_4000 + BUTTON_OWNER, 0xb0_0000);
        ptr(0x80_4000 + BUTTON_CONTROL, 0xb1_0000);
        for at in [0xa0_0000u64, 0xa1_0000] {
            host_sys::fake::map(at, 0x100);
        }
        ptr(0xa0_0000 + SOUND_BUTTON, 0xa1_0000);
        ptr(0xa1_0000 + BUTTON_CONTROL, 0xa2_0000);
        state().page.system = 0xa0_0000;
        assert!(host_sys::fake::press_menu_button());
        menu_update(8);
        assert!(calls.borrow().is_empty(), "another menu screen's update makes nothing");
        menu_update(7);
        assert_eq!(
            *calls.borrow(),
            [(BUTTON_DECIDE.0, vec![0x80_4000]), (UI_SOUND.0, vec![0xb0_0000, 0xa2_0000, 0x90_0000 + SOUND_AT])],
            "Decide on the button, the sound under Options' control"
        );
        assert!(frame(false).is_empty(), "held");
        decide_ends();
        menu_update(7);
        assert_eq!(calls.borrow()[2..], [(CONTROL_SELECT.0, vec![0xb1_0000])], "its selected look again");
        assert_eq!(frame(false), [5]);
    }

    #[test]
    fn a_click_whose_decide_does_not_start_gives_its_press_at_once() {
        let _one = two_on_a_page();
        let calls = click_calls();
        a_button_to_press();
        // (no owner: the click cannot be made)
        ptr(0x80_4000 + BUTTON_CONTROL, 0xb1_0000);
        assert!(host_sys::fake::press_menu_button());
        menu_update(7);
        assert!(calls.borrow().is_empty());
        assert_eq!(frame(false), [5], "nothing plays, so nothing is waited for");
    }
}
