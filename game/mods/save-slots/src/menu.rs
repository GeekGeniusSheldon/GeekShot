//! Pause, Save lets the player pick the slot, in the game's own save list.
//!
//! The game's Save (Sequence `Save.module`) loads and opens the confirm screen (`SystemSaveLoad_00`: the current game's
//! card, Save and Cancel) and saves into the slot SeqQueryGameDataGetManualSaveIndex gives: the one manual save,
//! overwritten. With two manual saves or more, it loads and opens the save list
//! (`SystemLoadList_00`, the screen Continue and Load show) in its place, with its own entries: each manual save,
//! newest first. A on a card, or X while a slot is free, opens the game's own confirm in the list's place, in the same
//! Save ([`crate::switch`]): the current game's card, Save and Back, the game's own saving, over the card's slot or
//! into the lowest free one (the pick, [`crate::slots::on_choose_manual`]); Back there opens the list again. B on the
//! list backs out as Cancel does. With none or one manual save, Save is the game's own (the confirm, the one save
//! overwritten).
//!
//! The module is not changed: each of its nodes that names `SystemSaveLoad_00` is given the list's name where it hashes
//! it, and only for a node of `Save.module` (its graph file's name) while a Save is under way. One Save, as the sites
//! see it:
//! - `[36]` OpenAppMenuOverlay (Preset 12: the title "Save", the guide B Back): the overlay is the Save's
//!   (`save.overlayGuides`);
//! - `[22]` SetMapDataForCaption (`save.listBegin`): the entries made from the caption manager, and the overlay's
//!   guides with X New Save while there is room; nothing, and the game's own confirm, when there is no entry;
//! - `[4]` LoadScreen, `[6]` OpenScreen (`save.listLoad`, `save.listOpen`): the list's name; `[7]` SetSaveLoadScreen
//!   finds no confirm and does nothing;
//! - the list's OnOpen (`save.listCount`): its length, the entries'; each card is filled through `save.listRecord`
//!   (entry i: the entry's caption record);
//! - `[41]` WaitScreenButtonInputIgnoreDecideAnim (`save.listWaitOpen`): waits on the list. B answers
//!   `Pa_CheckButton_01`, Cancel (`save.listBack`); the decided card (`save.listName`) or X answers
//!   `Pa_CheckButton_00` with its slot picked, and the wait's update (`save.listWaitUpdate`) is held while the list
//!   closes and the confirm opens in its place, then the wait is entered again on the confirm: from there the Save is
//!   the game's own (its decide, its Save animation, `[5]` SaveGameData and `[18]` asking `[17]` for the slot: the
//!   pick, SaveEnd, `[14]` closing the confirm). The confirm's other answers (Back, Cancel) hold the wait again while
//!   it closes and the list opens, and the wait is entered on the list;
//! - `[42]` WaitInputButtonDecideAnim (`save.listDecideAnim`) waits on the list's decide animation; a wait for one of
//!   the confirm's animations, which the list has not, ends (`save.listAnimSkip`);
//! - `[15]` (B on the list) closes and unloads the list (`save.listClose`), the overlay's own guide is put back, and the
//!   Save is over.

use std::sync::atomic::{AtomicBool, AtomicI32, AtomicU64, Ordering};
use std::sync::{Mutex, PoisonError};

use game_core::call;
use game_core::locations::Location;
use game_core::mem;
use game_sites::SiteCx;
use guest::GuestCtx;

use crate::config;
use crate::layout as l;
use crate::log;
use crate::slots;
use crate::switch::{self, Progress};

/// One caption record, as the entries read it.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct ListRec {
    /// `+4`: its slot.
    pub slot: i32,
    /// `+640` bit 0: it holds a save.
    pub usable: bool,
    /// `+472`: 1 an autosave.
    pub autosave: u8,
}

/// The list's entries over `recs` (the caption array in its order, newest first): each usable record that is not an
/// autosave, with its slot, as `(index into recs, slot)`. The second value is the slot a new save goes into (the
/// prompt's), or -1: the lowest slot of `0..n` that no usable record holds, while a record is unused (the place its
/// caption takes). Manual saves have no limit but the slots.
#[must_use]
pub fn entries(recs: &[ListRec]) -> (Vec<(usize, i32)>, i32) {
    let mut list = Vec::new();
    let mut empty = false;
    for (i, r) in recs.iter().enumerate() {
        if r.usable && r.autosave != 1 && r.slot >= 0 {
            list.push((i, r.slot));
        } else if !r.usable {
            empty = true;
        }
    }
    let n = i32::try_from(recs.len()).unwrap_or(i32::MAX);
    let free = (0..n).find(|s| !recs.iter().any(|r| r.usable && r.slot == *s));
    let new_slot = match free {
        Some(s) if empty => s,
        _ => -1,
    };
    (list, new_slot)
}

// ---- the Save's state

/// Where a Save is: idle (the game's own), begun (the entries made), opening (the list's name given), open.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(i32)]
pub enum State {
    /// No Save, or the game's own confirm.
    Idle = 0,
    /// The entries made; the list's screen to be loaded.
    Begun = 1,
    /// The list's screen opening.
    Opening = 2,
    /// The list open.
    Open = 3,
    /// The game's own confirm open in the list's place (the list's pick): its Back opens the list again.
    Confirm = 4,
}

/// The Save's state (written with release, read with acquire; the entries are made while idle).
static STATE: AtomicI32 = AtomicI32::new(State::Idle as i32);

fn now() -> State {
    match STATE.load(Ordering::Acquire) {
        1 => State::Begun,
        2 => State::Opening,
        3 => State::Open,
        4 => State::Confirm,
        _ => State::Idle,
    }
}

fn set(s: State) {
    STATE.store(s as i32, Ordering::Release);
}

/// Whether the list is the Save's screen (its nodes naming the confirm are given the list's name).
fn listing() -> bool {
    matches!(now(), State::Begun | State::Opening | State::Open)
}

/// The entries of the Save under way: each one's caption record and slot, and the new save's slot (-1 none).
#[derive(Debug, Default)]
struct Entries {
    records: Vec<u64>,
    slots: Vec<i32>,
    new_slot: i32,
}

static ENTRIES: Mutex<Entries> = Mutex::new(Entries { records: Vec::new(), slots: Vec::new(), new_slot: -1 });

fn entries_lock() -> std::sync::MutexGuard<'static, Entries> {
    ENTRIES.lock().unwrap_or_else(PoisonError::into_inner)
}

/// The new save's slot of the Save under way, -1 none (read on the list's threads: one relaxed load).
static NEW_SLOT: AtomicI32 = AtomicI32::new(-1);
/// B and X as the last look saw them: a press is down after up.
static B_BEFORE: AtomicBool = AtomicBool::new(false);
static X_BEFORE: AtomicBool = AtomicBool::new(false);
/// The Save's overlay (its guides made for kind 12), 0 none.
static OVERLAY: AtomicU64 = AtomicU64::new(0);
/// The prompt's text in guest memory, made once: the pane's path at +0, the UTF-16 text at +64, the text's object at
/// +128 `{data, bytes, -1}`.
static PROMPT_BUF: AtomicU64 = AtomicU64::new(0);

/// The overlay's guides or title were changed for the Save under way: its own put back at the list's close.
static GUIDES_CHANGED: AtomicBool = AtomicBool::new(false);
/// The guide panes' array with the third guide's pane in it, made once (four pointers).
static GUIDE_ARRAY: AtomicU64 = AtomicU64::new(0);
/// The title's pane path, made once.
static TITLE_BUF: AtomicU64 = AtomicU64::new(0);
/// The confirm the list opens is a Save as New (the list's X): titled so.
static TITLE_NEW: AtomicBool = AtomicBool::new(false);

/// The prompt's text.
/// (the System tab's prompt's text: one name for the one action, wherever it is offered)
pub const NEW_SAVE: &str = crate::newsave::SAVE_AS_NEW;

fn pad(bit: u32) -> bool {
    host_sys::input::buttons_given() >> bit & 1 != 0
}

/// Whether the New Save prompt is shown: the list open for a Save, with room for one.
#[must_use]
pub fn new_prompt_shown() -> bool {
    now() == State::Open && NEW_SLOT.load(Ordering::Relaxed) >= 0
}

// ---- reading the game

/// The text at `a` (a NUL within `max` bytes), `None` when there is none.
fn text(a: u64, max: usize) -> Option<String> {
    if a == 0 {
        return None;
    }
    let mut out = Vec::new();
    for i in 0..max as u64 {
        match mem::read::<u8>(a, i)? {
            0 => return String::from_utf8(out).ok(),
            b => out.push(b),
        }
    }
    None
}

/// Whether the node is one of `Save.module`'s: its graph file's name (the `.ainb`'s: magic "AIB ", the string pool at
/// +0x24, the file's name at +8 into it).
fn in_save_module(node: u64) -> bool {
    let base = mem::read_ptr(node, l::NODE_INST)
        .and_then(|inst| mem::read_ptr(inst, 16))
        .and_then(|file| mem::read_ptr(file, 16))
        .unwrap_or(0);
    if base == 0 || mem::read::<u32>(base, 0) != Some(l::AINB_MAGIC) {
        return false;
    }
    let (Some(pool), Some(at)) = (mem::read::<i32>(base, l::AINB_POOL), mem::read::<i32>(base, l::AINB_NAME)) else {
        return false;
    };
    pool > 0 && at >= 0 && text(base + pool as u64 + at as u64, 64).as_deref() == Some(l::SAVE_MODULE)
}

/// The list screen a wait request of `Save.module`'s button wait is on (0: another request, node or screen).
fn wait_screen(req: u64) -> u64 {
    if req < l::WAIT_REQ || mem::read::<u64>(req - l::WAIT_REQ, 0) != Some(Location::saves_waitNodeVtable.addr()) {
        return 0;
    }
    let owner = mem::read_ptr(req, l::REQ_OWNER).unwrap_or(0);
    if owner < l::SCREEN_INPUT {
        return 0;
    }
    let screen = owner - l::SCREEN_INPUT;
    if mem::read::<u64>(screen, 0) != Some(Location::saves_listScreenVtable.addr())
        || !in_save_module(req - l::WAIT_REQ)
    {
        return 0;
    }
    screen
}

/// The list's card objects (their pointers).
fn cards(screen: u64) -> Vec<u64> {
    let Some(list) = mem::read_ptr(screen, l::SCREEN_LIST) else { return Vec::new() };
    let n = mem::read::<i32>(list, l::LIST_CARDS_N).unwrap_or(0);
    let ptrs = mem::read_ptr(list, l::LIST_CARDS).unwrap_or(0);
    if !(1..=64).contains(&n) || ptrs == 0 {
        return Vec::new();
    }
    (0..n as u64).filter_map(|i| mem::read_ptr(ptrs, 8 * i)).collect()
}

/// The request's button name set to `name` (as the game's string: its bytes, NUL, length); false when it does not fit.
fn set_name(req: u64, name: &str) -> bool {
    let at = req + l::REQ_NAME;
    let (Some(buf), Some(cap)) = (mem::read_ptr(at, 0), mem::read::<i32>(at, 12)) else { return false };
    if buf == 0 || usize::try_from(cap).map_or(true, |c| c <= name.len()) {
        return false;
    }
    let mut bytes = name.as_bytes().to_vec();
    bytes.push(0);
    mem::write_bytes(buf, 0, &bytes) && mem::write::<u32>(at, 8, name.len() as u32)
}

// ---- the prompts: the app menu overlay (UISystemOverlayScreen, layout SystemOverlay_00: the system screens' title
// and their button guides Pa_Guide_NN, each a T_Icon_00 and a T_Guide_00). Save.module opens it with Preset 12, whose
// guides are one: B, Back. While the list has room for a new save its guides are the pause menu's System tab's, in its
// order: A Select, B Back, X Save as New (the overlay's own fill for each key and a label; the first's text the pause
// overlay's own "Select" (its message Guide_Select in LayoutMsg/MenuOverlay_00, in the player's language), the third's
// "Save as New"). The system overlay's messages have no Select: Back and ResetOption only. The overlay shows and hides
// its guides through an array of their panes that holds the layout's two, so the third (the copy, `THIRD_GUIDE`) is
// put in a copy of it for each show (`show_guides`). A Save begun from the System tab's X prompt titles the confirm
// "Save as New".

/// `save.overlayGuides` (the overlay's guides for its kind; x0 the screen, its kind at +712): kept when it is the
/// Save's (Preset 12), let go when made for another kind.
pub fn on_overlay_guides(cx: &mut SiteCx<'_, '_>) -> i32 {
    if config::list_on() {
        let screen = cx.guest().x(0);
        if mem::read::<u32>(screen, l::OVERLAY_KIND) == Some(l::KIND_SAVE) {
            OVERLAY.store(screen, Ordering::Relaxed);
        } else if OVERLAY.load(Ordering::Relaxed) == screen {
            OVERLAY.store(0, Ordering::Relaxed);
        }
    }
    cx.next()
}

/// The Save's overlay, while it is still one (its vtable the overlay's, its kind the Save's); 0 otherwise.
fn overlay_now() -> u64 {
    let screen = OVERLAY.load(Ordering::Relaxed);
    if screen == 0
        || mem::read::<u64>(screen, 0) != Some(Location::saves_overlayVtable.addr())
        || mem::read::<u32>(screen, l::OVERLAY_KIND) != Some(l::KIND_SAVE)
    {
        return 0;
    }
    screen
}

/// The prompts' texts in guest memory, made at their first use; 0 when the system region is full. At +0 Save as New's
/// pane path, +64 its UTF-16, +128 its text `{data, bytes, -1}`; at +160 Select's pane path, +192 the message's key,
/// +224 the key `{&key}`, +232 the message's text (`{data, bytes, -1}`, the lookup's), +256 the English UTF-16 and
/// +280 its text.
fn prompt_buf() -> u64 {
    let have = PROMPT_BUF.load(Ordering::Acquire);
    if have != 0 {
        return have;
    }
    let Some(b) = host_sys::mem::sys_alloc(320, 16) else { return 0 };
    let mut path = l::GUIDE3_TEXT_PATH.as_bytes().to_vec();
    path.push(0);
    let mut select_path = l::GUIDE_TEXT_PATH.as_bytes().to_vec();
    select_path.push(0);
    let mut key = l::SELECT_MESSAGE.as_bytes().to_vec();
    key.push(0);
    let english: Vec<u8> = l::SELECT_TEXT.encode_utf16().flat_map(u16::to_le_bytes).chain([0, 0]).collect();
    let select_ok = mem::write_bytes(b, 160, &select_path)
        && mem::write_bytes(b, 192, &key)
        && mem::write::<u64>(b, 224, b + 192)
        && mem::write_bytes(b, 256, &english)
        && mem::write::<u64>(b, 280, b + 256)
        && mem::write::<u64>(b, 288, 2 * l::SELECT_TEXT.encode_utf16().count() as u64)
        && mem::write::<u64>(b, 296, u64::MAX);
    if !select_ok {
        return 0;
    }
    let utf16: Vec<u8> = NEW_SAVE.encode_utf16().flat_map(u16::to_le_bytes).chain([0, 0]).collect();
    let ok = mem::write_bytes(b, 0, &path)
        && mem::write_bytes(b, 64, &utf16)
        && mem::write::<u64>(b, 128, b + 64)
        && mem::write::<u64>(b, 136, 2 * NEW_SAVE.encode_utf16().count() as u64)
        && mem::write::<u64>(b, 144, u64::MAX);
    if !ok {
        return 0;
    }
    match PROMPT_BUF.compare_exchange(0, b, Ordering::AcqRel, Ordering::Acquire) {
        Ok(_) => b,
        Err(other) => other,
    }
}

/// The system overlay's third guide slot (its layout has two, `Pa_Guide_00` and `01`): a copy of the second.
pub const THIRD_GUIDE: game_core::layouts::PartCopy =
    game_core::layouts::PartCopy { layout: "SystemOverlay_00", source: "Pa_Guide_01", name: "Pa_Guide_02" };

/// Select's text: the pause overlay's message (in the player's language), else the English.
fn select_text(g: &mut GuestCtx<'_>, buf: u64) -> u64 {
    let msg = buf + 232;
    let fresh = mem::write::<u64>(msg, 0, 0) && mem::write::<u64>(msg, 8, 0) && mem::write::<u64>(msg, 16, u64::MAX);
    let file = Location::saves_pauseMessages.addr();
    let found = fresh
        && file != 0
        && call::at(g, Location::saves_layoutMessage, &[msg, file, buf + 224, 1]).is_ok_and(|r| r & 0xff == 1)
        && mem::read::<u64>(msg, 0).is_some_and(|d| d != 0);
    if found { msg } else { buf + 280 }
}

/// The pane named `name` among the panes of `pane`'s table (its layout's), 0 none.
fn pane_beside(pane: u64, name: &str) -> u64 {
    let Some(table) = mem::read_ptr(pane, l::PANE_TABLE) else { return 0 };
    let (Some(res), Some(panes), Some(count)) = (
        mem::read_ptr(table, l::TABLE_RES),
        mem::read_ptr(table, l::TABLE_PANES),
        mem::read::<u16>(table, l::TABLE_COUNT),
    ) else {
        return 0;
    };
    let Some(names) = mem::read_ptr(res, l::RES_PANE_NAMES) else { return 0 };
    if panes == 0 || names == 0 || pane < panes || !(pane - panes).is_multiple_of(l::PANE_SIZE) {
        return 0; // (not one of its table's panes: not a layout as read)
    }
    (0..u64::from(count).min(256))
        .find(|&i| mem::read_ptr(names, 8 * i).and_then(|p| text(p, 32)).as_deref() == Some(name))
        .map_or(0, |i| panes + l::PANE_SIZE * i)
}

/// `saves.overlayShow` (the overlay's first `n` guides shown, the others hidden), with the third guide's pane among
/// the ones it shows and hides: the overlay's own array counts the layout's two, so for the call it is given one with
/// the copy as its third, and its own back after. Without the copy (not made, not found), the overlay's own call.
fn show_guides(g: &mut GuestCtx<'_>, screen: u64, n: u64) -> bool {
    let count = mem::read::<u32>(screen, l::OVERLAY_GUIDES_N).unwrap_or(0);
    let own = mem::read_ptr(screen, l::OVERLAY_GUIDES).unwrap_or(0);
    let (first, second) = if count == 2 && own != 0 {
        (mem::read_ptr(own, 0).unwrap_or(0), mem::read_ptr(own, 8).unwrap_or(0))
    } else {
        (0, 0)
    };
    let third = if first != 0 && second != 0 { pane_beside(first, l::GUIDE3_PANE) } else { 0 };
    let arr = match GUIDE_ARRAY.load(Ordering::Acquire) {
        0 if third != 0 => {
            let Some(a) = host_sys::mem::sys_alloc(32, 16) else {
                return call::at(g, Location::saves_overlayShow, &[screen, n]).is_ok();
            };
            match GUIDE_ARRAY.compare_exchange(0, a, Ordering::AcqRel, Ordering::Acquire) {
                Ok(_) => a,
                Err(other) => other,
            }
        }
        a => a,
    };
    let swapped = third != 0
        && arr != 0
        && mem::write::<u64>(arr, 0, first)
        && mem::write::<u64>(arr, 8, second)
        && mem::write::<u64>(arr, 16, third)
        && mem::write::<u64>(screen, l::OVERLAY_GUIDES, arr)
        && mem::write::<u32>(screen, l::OVERLAY_GUIDES_N, 3);
    if third == 0 {
        log::once("save menu: the overlay's third guide pane (Pa_Guide_02) not found: two guides shown");
    }
    let shown = call::at(g, Location::saves_overlayShow, &[screen, n]).is_ok();
    if swapped || mem::read_ptr(screen, l::OVERLAY_GUIDES) == Some(arr) {
        // (the count first: a reader between the two sees the array with three, or its own with two)
        let _ = mem::write::<u32>(screen, l::OVERLAY_GUIDES_N, count);
        let _ = mem::write::<u64>(screen, l::OVERLAY_GUIDES, own);
    }
    shown
}

/// The title's pane path in guest memory, made at its first use; 0 when the system region is full.
fn title_buf() -> u64 {
    let have = TITLE_BUF.load(Ordering::Acquire);
    if have != 0 {
        return have;
    }
    let Some(b) = host_sys::mem::sys_alloc(16, 16) else { return 0 };
    let mut path = l::TITLE_PATH.as_bytes().to_vec();
    path.push(0);
    if path.len() > 16 || !mem::write_bytes(b, 0, &path) {
        return 0;
    }
    match TITLE_BUF.compare_exchange(0, b, Ordering::AcqRel, Ordering::Acquire) {
        Ok(_) => b,
        Err(other) => other,
    }
}

/// The overlay's title set to the text object at `text` (`{data, bytes, -1}`), as the overlay sets its own.
fn set_title(g: &mut GuestCtx<'_>, screen: u64, text: u64) -> bool {
    let (buf, layout) = (title_buf(), mem::read_ptr(screen, l::OVERLAY_LAYOUT).unwrap_or(0));
    buf != 0 && layout != 0 && call::at(g, Location::saves_layoutSetText, &[layout, buf, text, 1, 0]).is_ok()
}

/// The overlay's prompts a Save shows.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Prompts {
    /// The overlay kind's own (the confirm's).
    Own,
    /// The list's: A Select and B Back, and X Save as New when a new save has a slot (`new`).
    List {
        /// X Save as New shown.
        new: bool,
    },
}

/// The guides: the list's (A Select, B Back, and X Save as New with room for one); or, back, the kind's own.
fn guides(g: &mut GuestCtx<'_>, prompts: Prompts) {
    let screen = overlay_now();
    if screen == 0 {
        return;
    }
    let Prompts::List { new } = prompts else {
        let _ = call::at(g, Location::saves_overlayGuides, &[screen]);
        // (the kind's own shows and hides its two; the third hidden with them: the shown ones are the first few)
        let own = mem::read_ptr(screen, l::OVERLAY_GUIDES).unwrap_or(0);
        let count = mem::read::<u32>(screen, l::OVERLAY_GUIDES_N).unwrap_or(0).min(8);
        let shown = (0..u64::from(count))
            .take_while(|&i| {
                mem::read_ptr(own, 8 * i).and_then(|p| mem::read::<u32>(p, l::PANE_FLAGS)).is_some_and(|f| f & 1 != 0)
            })
            .count() as u64;
        let _ = show_guides(g, screen, shown);
        return;
    };
    let buf = prompt_buf();
    if buf == 0 {
        return;
    }
    GUIDES_CHANGED.store(true, Ordering::Relaxed);
    let made = show_guides(g, screen, if new { 3 } else { 2 })
        && call::at(g, Location::saves_overlayGuide, &[screen, 0, l::KEY_A, l::LABEL_BACK]).is_ok()
        && call::at(g, Location::saves_overlayGuide, &[screen, 1, l::KEY_B, l::LABEL_BACK]).is_ok()
        && (!new || call::at(g, Location::saves_overlayGuide, &[screen, 2, l::KEY_X, l::LABEL_RESET]).is_ok());
    let layout = mem::read_ptr(screen, l::OVERLAY_LAYOUT).unwrap_or(0);
    if made && layout != 0 {
        let select = select_text(g, buf);
        let _ = call::at(g, Location::saves_layoutSetText, &[layout, buf + 160, select, 1, 0]);
        if new {
            let _ = call::at(g, Location::saves_layoutSetText, &[layout, buf, buf + 128, 1, 0]);
        }
        let which = if select == buf + 280 { " (Select in English: the pause menu's message not found)" } else { "" };
        let x = if new { format!(", X {NEW_SAVE}") } else { " (every slot held: no Save as New)".to_owned() };
        log::say(format!("save menu: the prompts: A Select, B Back{x}{which}"));
    }
}

// ---- the Save

/// `save.listBegin` (SeqOneShotSetMapDataForCaption's calc; x0 the node): a Save begins. With room for more manual
/// saves, the entries are made; one or more: the list in place of the confirm from here on.
pub fn on_list_begin(cx: &mut SiteCx<'_, '_>) -> i32 {
    if config::list_on() {
        begin(cx.guest());
    }
    cx.next()
}

fn begin(g: &mut GuestCtx<'_>) {
    set(State::Idle); // (a Save left before its close: begun again)
    let new_file = crate::newsave::take_asked();
    TITLE_NEW.store(false, Ordering::Relaxed);
    slots::set_picked(-1); // (a pick a cancelled Save left goes)
    let node = g.x(0);
    if !in_save_module(node) {
        log::once("save menu: the caption node's graph is not Save.module as read: the game's confirm");
        return;
    }
    let mgr = slots::caption_manager();
    if mgr == 0 || mem::read::<u8>(mgr, l::MGR_STATE) != Some(l::MGR_READY) {
        return;
    }
    let mq = mem::read::<u8>(mgr, l::MGR_MQ_MODE).unwrap_or(0) != 0;
    let arr = mgr + if mq { l::MGR_MQ } else { l::MGR_NORMAL };
    let n = mem::read::<i32>(arr, 0).unwrap_or(0);
    let ptrs = mem::read_ptr(arr, 8).unwrap_or(0);
    if !(1..=128).contains(&n) || ptrs == 0 {
        return;
    }
    let mut recs = Vec::with_capacity(n as usize);
    let mut at = Vec::with_capacity(n as usize);
    for i in 0..n as u64 {
        let r = mem::read_ptr(ptrs, 8 * i).unwrap_or(0);
        if mem::at(r, 0, l::REC_LIST_READ).is_none() {
            return;
        }
        at.push(r);
        recs.push(ListRec {
            slot: mem::read::<i32>(r, l::REC_SLOT).unwrap_or(-1),
            usable: mem::read::<u8>(r, l::REC_USABLE).unwrap_or(0) & 1 != 0,
            autosave: mem::read::<u8>(r, l::REC_AUTOSAVE).unwrap_or(0),
        });
    }
    let shown: Vec<String> = recs.iter().map(|r| format!("{}:{}:{}", r.slot, u8::from(r.usable), r.autosave)).collect();
    log::debug(format!("save menu: the records (slot:usable:autosave): {}", shown.join(" ")));
    let (list, new_slot) = entries(&recs);
    if new_file {
        // (Save as New: the game's own confirm, into the lowest free slot)
        if new_slot >= 0 {
            slots::set_picked(new_slot);
            // (the title "Save as New" over the confirm; the overlay sets its kind's own again as it next opens)
            let screen = overlay_now();
            let buf = prompt_buf();
            let titled = screen != 0 && buf != 0 && set_title(g, screen, buf + 128);
            log::say(format!("save as new: the confirm saves into slot {new_slot} (titled: {titled})"));
            return;
        }
        // (every slot held since the X: no new save, the Save as Save makes it, the list with two or more)
        log::say("save as new: every slot is held: the Save goes on as Save".to_owned());
    }
    if list.len() < 2 {
        return; // (none or one manual save: the game's own confirm, the one save overwritten; Save as New adds more)
    }
    {
        let mut e = entries_lock();
        e.records = list.iter().map(|&(i, _)| at[i]).collect();
        e.slots = list.iter().map(|&(_, s)| s).collect();
        e.new_slot = new_slot;
    }
    NEW_SLOT.store(new_slot, Ordering::Relaxed);
    B_BEFORE.store(pad(l::PAD_B), Ordering::Relaxed);
    X_BEFORE.store(pad(l::PAD_X), Ordering::Relaxed);
    set(State::Begun);
    guides(g, Prompts::List { new: new_slot >= 0 });
    log::say(format!(
        "save menu: the list for the save: {} entries (a new save: slot {new_slot}; first slot {})",
        list.len(),
        list[0].1
    ));
}

/// The hash a Save's screen node names: the list's in the confirm's place, for a node of `Save.module`.
fn swap_hash(g: &mut GuestCtx<'_>, node_reg: usize, hash_reg: usize) -> bool {
    if g.w(hash_reg) != l::H_CONFIRM || !in_save_module(g.x(node_reg)) {
        return false;
    }
    g.set_x(hash_reg, u64::from(l::H_LIST));
    true
}

/// `save.listLoad` (SeqOneShotLoadScreen's calc, after the name's hash; x19 the node, w0 the hash).
pub fn on_list_load(cx: &mut SiteCx<'_, '_>) -> i32 {
    if now() == State::Begun {
        swap_hash(cx.guest(), 19, 0);
    }
    cx.next()
}

/// `save.listOpen` (SeqExecuteOpenScreen's enter, before the hash is kept; x19 the node, w0 the hash).
pub fn on_list_open(cx: &mut SiteCx<'_, '_>) -> i32 {
    let s = now();
    if (s == State::Begun || s == State::Opening) && swap_hash(cx.guest(), 19, 0) {
        set(State::Opening);
    }
    cx.next()
}

/// `save.listCount` (the list's OnOpen, its length loaded into w1): a Save's, the entries'. A list that opens while one
/// of a Save is still open is another's: the Save was left without its close, and the list is the game's again. The
/// game's own lists (Continue, Load) are as long as the slots, empty ones included: with every slot the game names,
/// that is the saves that exist, never fewer than the game's 6 places (a game with few saves looks as it shipped).
pub fn on_list_count(cx: &mut SiteCx<'_, '_>) -> i32 {
    if now() == State::Opening {
        let n = entries_lock().records.len();
        cx.guest().set_x(1, n as u64);
        set(State::Open);
        return cx.next();
    }
    if now() == State::Open {
        set(State::Idle);
    }
    if config::list_on() {
        let g = cx.guest();
        let length = g.w(1);
        if let Some(held) = slots::saves_held(slots::caption_manager()) {
            g.set_x(1, u64::from(load_length(held, length)));
        }
    }
    cx.next()
}

/// A Continue or Load list's length: the saves held, at least the game's 6 places, at most the list's own.
#[must_use]
pub fn load_length(held: u32, length: u32) -> u32 {
    held.max(l::GAME_SLOTS as u32).min(length)
}

/// `save.listRecord` (the caption lookup's entry, can return; x0 the manager, x1 where the record goes, w2 the entry):
/// while the list is open for a Save, entry i is the entry's record; past the end, none (x0 = 0).
pub fn on_list_record(cx: &mut SiteCx<'_, '_>) -> i32 {
    if now() != State::Open {
        return 0;
    }
    let g = cx.guest();
    let mgr = slots::caption_manager();
    if mgr == 0 || g.x(0) != mgr || mem::read::<u8>(mgr, l::MGR_STATE) != Some(l::MGR_READY) {
        return 0;
    }
    let e = g.w(2) as i32;
    let rec = usize::try_from(e).ok().and_then(|i| entries_lock().records.get(i).copied());
    let Some(rec) = rec else {
        g.set_x(0, 0);
        return 1;
    };
    if !mem::write::<u64>(g.x(1), 0, rec) {
        return 0;
    }
    g.set_x(0, 1);
    1
}

/// `save.listWaitOpen` (the button wait's enter, the name's hash copied for the lookup; x19 the node, w1 the hash).
pub fn on_list_wait_open(cx: &mut SiteCx<'_, '_>) -> i32 {
    if listing() {
        swap_hash(cx.guest(), 19, 1);
    }
    cx.next()
}

/// The first card's part, for a request answered without a decided part (the node asks it whether it is disabled).
fn first_part(screen: u64) -> u64 {
    cards(screen).first().and_then(|&c| mem::read_ptr(c, l::CARD_PART)).unwrap_or(0)
}

/// `save.listBack` (the button wait request's process, can return; x0 the request): while the list waits for a Save,
/// B pressed answers `Pa_CheckButton_01`, the confirm's Cancel; X pressed, with room for a new save, answers
/// `Pa_CheckButton_00`, the confirm's Save, into the new save's slot.
pub fn on_list_back(cx: &mut SiteCx<'_, '_>) -> i32 {
    if now() != State::Open {
        return 0;
    }
    let g = cx.guest();
    let req = g.x(0);
    let screen = wait_screen(req);
    if screen == 0 {
        return 0;
    }
    let (b, x) = (pad(l::PAD_B), pad(l::PAD_X));
    let back = b && !B_BEFORE.swap(b, Ordering::Relaxed);
    let new_slot = NEW_SLOT.load(Ordering::Relaxed);
    let make = x && !X_BEFORE.swap(x, Ordering::Relaxed) && new_slot >= 0;
    if !b {
        B_BEFORE.store(false, Ordering::Relaxed);
    }
    if !x {
        X_BEFORE.store(false, Ordering::Relaxed);
    }
    if !back && !make {
        return 0;
    }
    let part = first_part(screen);
    if part == 0 || !set_name(req, if back { l::NO } else { l::YES }) || !mem::write::<u64>(req, l::REQ_PART, part) {
        return 0;
    }
    if !back {
        // (the game's own confirm in the list's place, into the new save's slot, titled Save as New)
        slots::set_picked(new_slot);
        TITLE_NEW.store(true, Ordering::Relaxed);
        switch::begin(true);
        log::say(format!("save menu: X: the Save as New confirm, into slot_{new_slot:02}"));
    }
    g.set_x(0, 1);
    1
}

/// `save.listName` (the request's process, after the decided part's name is written; x20 the request): the decided
/// card's entry gives the slot picked, and the answer is `Pa_CheckButton_00`, the confirm's Save; anything else,
/// Cancel.
pub fn on_list_name(cx: &mut SiteCx<'_, '_>) -> i32 {
    let s = now();
    if s != State::Idle {
        name(cx.guest(), s);
    }
    cx.next()
}

fn name(g: &mut GuestCtx<'_>, s: State) {
    let req = g.x(20);
    let screen = wait_screen(req);
    if screen == 0 {
        return;
    }
    if s == State::Open {
        let part = mem::read_ptr(req, l::REQ_PART).unwrap_or(0);
        if part != 0 {
            for card in cards(screen) {
                if mem::read_ptr(card, l::CARD_PART) != Some(part) {
                    continue;
                }
                let Some(e) = mem::read::<i32>(card, l::CARD_ENTRY) else { continue };
                let slot = usize::try_from(e).ok().and_then(|i| entries_lock().slots.get(i).copied());
                let Some(slot) = slot else { break };
                if !set_name(req, l::YES) {
                    return;
                }
                // (the game's own confirm in the list's place, over the picked save)
                slots::set_picked(slot);
                TITLE_NEW.store(false, Ordering::Relaxed);
                switch::begin(true);
                log::say(format!("save menu: entry {e} picked: the confirm over slot_{slot:02}"));
                return;
            }
        }
    }
    set_name(req, l::NO);
}

/// `save.listDecideAnim` (the decide animation wait's update, after its hash's load; x0 the node, w1 the hash).
pub fn on_list_decide_anim(cx: &mut SiteCx<'_, '_>) -> i32 {
    if listing() {
        let g = cx.guest();
        if swap_hash(g, 0, 1) {
            let _ = mem::write::<u32>(g.x(0), l::NODE_HASH, l::H_LIST);
        }
    }
    cx.next()
}

/// The screen an animation end wait names: its ScreenName input, a tagged pointer at +56 (its tag cleared, then the
/// text's pointer read through it: `[[node+56] & ~3]`).
fn anim_screen(node: u64) -> Option<String> {
    let input = mem::read::<u64>(node, l::NODE_ANIM_SCREEN)? & !3;
    text(mem::read::<u64>(input, 0)?, 64)
}

/// `save.listAnimSkip` (the animation end wait's update, can return; x0 the node): a wait for the confirm's animation,
/// which the list does not play, is done. (The list answers Cancel to every request now, so only Cancel's waits come
/// here; a save is the game's own confirm's, with its own animations.)
pub fn on_list_anim_skip(cx: &mut SiteCx<'_, '_>) -> i32 {
    if !listing() {
        return 0;
    }
    let node = cx.guest().x(0);
    if anim_screen(node).as_deref() != Some(l::CONFIRM_NAME) || !in_save_module(node) {
        return 0;
    }
    let v = mem::read::<u32>(node, l::NODE_FLAGS).unwrap_or(0);
    if !mem::write::<u32>(node, l::NODE_FLAGS, (v & 0x3fff_ffff) | 0x8000_0000) {
        return 0;
    }
    1
}

/// `save.listClose` (the close and unload's update, after its hash's load; x0 the node, w1 the hash): the list closed in
/// the confirm's place, kept in the node for its later frames; the Save is over, and the pick with it. The confirm the
/// list handed over to closing (after its save) ends the Save the same way.
pub fn on_list_close(cx: &mut SiteCx<'_, '_>) -> i32 {
    let s = now();
    let g = cx.guest();
    if s == State::Confirm && g.w(1) == l::H_CONFIRM && in_save_module(g.x(0)) {
        set(State::Idle);
        slots::set_picked(-1);
        NEW_SLOT.store(-1, Ordering::Relaxed);
        GUIDES_CHANGED.store(false, Ordering::Relaxed);
    } else if s != State::Idle && s != State::Confirm && swap_hash(g, 0, 1) {
        let _ = mem::write::<u32>(g.x(0), l::NODE_HASH, l::H_LIST);
        set(State::Idle);
        slots::set_picked(-1);
        let had_new = NEW_SLOT.swap(-1, Ordering::Relaxed) >= 0;
        if GUIDES_CHANGED.swap(false, Ordering::Relaxed) || had_new {
            guides(g, Prompts::Own); // (the overlay's own guide again, B Back, and the third hidden)
        }
    }
    cx.next()
}

/// The answer a button wait's request holds (its decided part's name), `None` when it cannot be read.
fn answer(req: u64) -> Option<String> {
    let at = req + l::REQ_NAME;
    let buf = mem::read_ptr(at, 0)?;
    let len = mem::read::<u32>(at, 8)?.min(64);
    let mut out = Vec::with_capacity(len as usize);
    for i in 0..u64::from(len) {
        out.push(mem::read::<u8>(buf, i)?);
    }
    String::from_utf8(out).ok()
}

/// `save.listWaitUpdate` (the button wait's update, can return; x0 the node): the Save's wait, while the list hands
/// over to the confirm or the confirm back to the list ([`crate::switch`]), is held (1) and the change made a frame at a
/// time; once the new screen is open, the wait is entered again on it. The confirm's Back or Cancel (any answer but
/// its Save) starts the change back to the list.
pub fn on_list_wait_update(cx: &mut SiteCx<'_, '_>) -> i32 {
    let s = now();
    if s == State::Idle {
        return 0;
    }
    let g = cx.guest();
    let node = g.x(0);
    if mem::read::<u64>(node, 0) != Some(Location::saves_waitNodeVtable.addr()) || !in_save_module(node) {
        return 0;
    }
    if switch::busy() {
        return match switch::step(g, || set(State::Opening)) {
            Progress::Going => 1,
            Progress::Opened { to_confirm } => {
                entered(g, node, to_confirm);
                1
            }
            Progress::Failed => 0,
        };
    }
    let req = node + l::WAIT_REQ;
    if s != State::Confirm || mem::read::<u64>(req, l::REQ_OWNER).unwrap_or(1) != 0 {
        return 0; // (still waiting, or the list's own answer: the game's update)
    }
    if answer(req).as_deref() == Some(l::YES) {
        return 0; // (the confirm's Save: the game's own from here)
    }
    slots::set_picked(-1);
    switch::begin(false);
    log::say("save menu: Back on the confirm: the list again".to_owned());
    1
}

/// The new screen open: the prompts and title for it, the Save's state, and the wait entered again (its request now
/// the new screen's: on the list through `save.listWaitOpen`'s name, on the confirm as the game names it).
fn entered(g: &mut GuestCtx<'_>, node: u64, to_confirm: bool) {
    let screen = overlay_now();
    if to_confirm {
        set(State::Confirm);
        guides(g, Prompts::Own);
        if screen != 0 {
            let _ = call::at(g, Location::saves_overlayTitle, &[screen]);
        }
        if TITLE_NEW.load(Ordering::Relaxed) {
            let buf = prompt_buf();
            let _ = screen != 0 && buf != 0 && set_title(g, screen, buf + 128);
        }
    } else {
        set(State::Open);
        TITLE_NEW.store(false, Ordering::Relaxed);
        if screen != 0 {
            let _ = call::at(g, Location::saves_overlayTitle, &[screen]);
        }
        guides(g, Prompts::List { new: NEW_SLOT.load(Ordering::Relaxed) >= 0 });
        // (B or X still held from the confirm is not a press on the list)
        B_BEFORE.store(pad(l::PAD_B), Ordering::Relaxed);
        X_BEFORE.store(pad(l::PAD_X), Ordering::Relaxed);
    }
    let entered = call::at(g, Location::saves_waitEnter, &[node]).is_ok();
    log::say(format!(
        "save menu: the {} open in the Save, its wait entered again: {entered}",
        if to_confirm { "confirm" } else { "list" }
    ));
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_third_guide_pane_is_found_beside_the_overlays_own_by_its_name() {
        const TABLE: u64 = 0x8460_2000;
        const RES: u64 = 0x8460_3000;
        const NAMES: u64 = 0x8460_4000;
        const TEXT: u64 = 0x8460_5000;
        const PANES: u64 = 0x8461_0000;
        host_sys::fake::reset();
        host_sys::fake::map(0x8460_0000, 0x2_0000);
        let names = ["RootPane", "N_Footer_00", "Pa_Guide_00", "Pa_Guide_01", "Pa_Guide_02"];
        assert!(mem::write::<u64>(TABLE, l::TABLE_PANES, PANES) && mem::write::<u16>(TABLE, l::TABLE_COUNT, 5));
        assert!(mem::write::<u64>(TABLE, l::TABLE_RES, RES) && mem::write::<u64>(RES, l::RES_PANE_NAMES, NAMES));
        for (i, n) in names.iter().enumerate() {
            let i = i as u64;
            let mut b = n.as_bytes().to_vec();
            b.push(0);
            assert!(mem::write_bytes(TEXT + 64 * i, 0, &b) && mem::write::<u64>(NAMES, 8 * i, TEXT + 64 * i));
            assert!(mem::write::<u64>(PANES + l::PANE_SIZE * i, l::PANE_TABLE, TABLE));
        }
        let first = PANES + l::PANE_SIZE * 2;
        assert_eq!(pane_beside(first, l::GUIDE3_PANE), PANES + l::PANE_SIZE * 4);
        assert_eq!(pane_beside(first, "Pa_Guide_03"), 0, "none of that name");
        assert_eq!(pane_beside(first + 8, l::GUIDE3_PANE), 0, "not a pane's start");
        assert!(mem::write::<u16>(TABLE, l::TABLE_COUNT, 4));
        assert_eq!(pane_beside(first, l::GUIDE3_PANE), 0, "past the table's count");
    }

    fn r(slot: i32, usable: bool, autosave: u8) -> ListRec {
        ListRec { slot, usable, autosave }
    }

    #[test]
    fn an_animation_wait_s_screen_is_read_through_its_tagged_input() {
        host_sys::fake::reset();
        host_sys::fake::map(0x8400_0000, 0x1000);
        let (node, input, name) = (0x8400_0000u64, 0x8400_0100u64, 0x8400_0200u64);
        assert!(mem::write::<u64>(node, l::NODE_ANIM_SCREEN, input | 1), "the input's pointer, tagged");
        assert!(mem::write::<u64>(input, 0, name));
        assert!(mem::write_bytes(name, 0, b"SystemSaveLoad_00\0"));
        assert_eq!(anim_screen(node).as_deref(), Some(l::CONFIRM_NAME));
        assert!(mem::write::<u64>(node, l::NODE_ANIM_SCREEN, 0));
        assert_eq!(anim_screen(node), None, "no input");
    }

    #[test]
    fn the_entries_are_the_manual_saves_and_the_new_save_takes_a_free_slot() {
        // a manual save, autosaves, two empty records: the manual save; a new save into the lowest free slot
        let (list, new) = entries(&[r(3, true, 0), r(0, true, 1), r(1, false, 0), r(2, true, 1), r(4, false, 0)]);
        assert_eq!((list, new), (vec![(0, 3)], 1));
        // every manual save in the array's order, no autosave; no limit but a free slot
        let recs = [r(5, true, 0), r(0, true, 1), r(2, true, 0), r(1, false, 0), r(4, true, 2), r(3, false, 0)];
        let (list, new) = entries(&recs);
        assert_eq!((list.iter().map(|e| e.1).collect::<Vec<_>>(), new), (vec![5, 2, 4], 1));
        // every slot held: no new save; all autosaves: no entry at all
        let all = [r(0, true, 1), r(1, true, 1), r(2, true, 1), r(3, true, 1)];
        assert_eq!(entries(&all), (vec![], -1));
        let full = [r(0, true, 1), r(1, true, 0), r(2, true, 1), r(3, true, 1)];
        assert_eq!(entries(&full), (vec![(1, 1)], -1));
        // an empty record whose slot a save holds: the new save's slot is a free one
        assert_eq!(entries(&[r(0, true, 0), r(3, true, 1), r(3, false, 0), r(2, false, 0)]).1, 1);
        // a manual record with slot -1 is no entry; no records
        assert_eq!(entries(&[r(-1, true, 0), r(1, true, 0)]), (vec![(1, 1)], -1));
        assert_eq!(entries(&[]), (vec![], -1));
    }

    #[test]
    fn continue_and_load_show_the_saves_never_fewer_than_six_places() {
        assert_eq!(load_length(9, 99), 9);
        assert_eq!(load_length(2, 99), 6, "few saves: the game's 6 places");
        assert_eq!(load_length(0, 99), 6);
        assert_eq!(load_length(4, 6), 6, "the game's own list (6): as it is");
        assert_eq!(load_length(99, 99), 99);
    }
}
