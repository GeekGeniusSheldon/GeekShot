//! The mouse in the game's own menus: the title and its lists, the pause menu, the panel of Key Items, Threads of Time
//! and the Map, the options, the save files' dialogs.
//!
//! The mouse frees itself over them (the host's window), points at their buttons (the focus as the pad moves it),
//! clicks them (A), backs out (the right button: B) and scrolls their lists. Two of the game's functions call here
//! first, at the hook sites menu.focus and menu.update:
//!
//! - f_802ed660 (in the pause menu's vtable at 0x84c0bc18), the pause menu's handler of a pane getting the focus: it
//!   matches the pane's name against the pages (PaItemMenu_00, PaEquipmentMenu_00, PaCollectMenu_00,
//!   PaSystemMenu_00) and hands the pane to the page. The pause menu's page, for its tabs ([`focus`]).
//! - f_802f1380, every menu screen's update (each frame, before its UI controller at +56 runs the buttons' requests):
//!   the screens are tracked, and the mouse is for the one in front ([`tick`]).
//!
//! The focus setter is f_8088ffc0(screen, button, flag), as the game's screens call it (f_80795090): it finds the
//! button's entry in the screen's list and hands it to the focus manager when the manager takes the player's input.
//!
//! The layout's units: 3840 x 2160, the origin at the screen's centre, y up; the window shows it fit (the larger of the
//! two scales) and centred.
//!
//! On Windows only (the host's mouse menus): elsewhere the focus hook clears the input's toggles and the update only
//! tells Sprint a menu is up. `HOS_MENU_TRACE=1`: the focus changes, the screens and what the mouse does logged.
//!
//! The screens' updates run on several of the game's threads: the mouse's state is one, taken by one update at a time
//! (an update that finds it taken passes, it never waits), and held across its calls into the game. The focus hook
//! never waits for it either: a focus change it cannot hand over at once is kept (the latest only) for the mouse to
//! take, right after its own call into the game returns or at its next update.

use std::sync::atomic::{AtomicBool, AtomicI64, AtomicU32, AtomicU64, Ordering};
use std::sync::{LazyLock, Mutex, OnceLock, TryLockError};

use game_sites::{SiteCx, SiteFn};
use host_sys::paths::switch_on;

use crate::call::{Caller, menus as call};
use crate::fixes::high_fps::hex;
use crate::layout::menus as layout;
use crate::lock;
use crate::mem;

/// The stock pause pages and their native layouts and tabs.
pub mod pause_pages;
use pause_pages::{
    PageId, Tab as PauseTab, carousel, header as pause_header, navigation as pause_navigation,
    registered as pause_registered,
};

/// The host's mouse buttons (`HOS_MOUSE_*`, gpu/vk/vk_api.h), as [`host_sys::mouse::Pointer::pressed`] gives them.
const MOUSE_LEFT: u32 = 1;
/// The right button.
const MOUSE_RIGHT: u32 = 2;
const BACK_TAP: &str = "0:B/80";
/// The middle button.
const MOUSE_MIDDLE: u32 = 4;

/// Whether the mouse menus are this platform's (the host's window takes the mouse for them on Windows only).
pub const MOUSE_MENUS: bool = cfg!(windows);

/// A menu choice of the mouse's, as an input recording keeps it and gives it again in a replay
/// (host/input_movie.c's `MovieMenu`): the input movie is the host's, so the type is host-sys's.
pub use host_sys::movie::MenuChoice;

// ---- Sprint's signal ----

/// A screen of the game's menus updated since Sprint last looked.
static SPRINT_MENU_SEEN: AtomicBool = AtomicBool::new(false);
/// When one last updated (0: never).
static MENU_NS: AtomicI64 = AtomicI64::new(0);
/// When the pause screen itself last updated, for Save when the pause manager is unavailable.
static PAUSE_NS: AtomicI64 = AtomicI64::new(0);
#[cfg(test)]
pub(crate) static PAUSE_TESTS: Mutex<()> = Mutex::new(());

/// How long after its last update such a screen still counts as up: four frames at 20 a second.
const MENU_UP_NS: i64 = 200_000_000;

/// Whether the pause menu or one of the panel's pages is up now. Any thread; takes nothing from [`sprint_active`].
#[must_use]
pub fn up_now() -> bool {
    recent_menu(&MENU_NS)
}

/// Whether the pause screen itself updated recently.
pub(crate) fn pause_up() -> bool {
    recent_menu(&PAUSE_NS)
}

/// The pause, panel and title screens' times and Sprint's flag forgotten, for a test that notes its own (hold
/// [`PAUSE_TESTS`]): the times are the process's while each test's clock is its own, so another test's would read as a
/// menu up or a pause, or as the title seen since Link's last update (`state::held_by` latches it, however long ago).
#[cfg(test)]
pub(crate) fn forget_screens() {
    SPRINT_MENU_SEEN.store(false, Ordering::Relaxed);
    for at in [&MENU_NS, &PAUSE_NS, &TITLE_NS] {
        at.store(0, Ordering::Relaxed);
    }
}

fn recent_menu(last: &AtomicI64) -> bool {
    let at = last.load(Ordering::Relaxed);
    at != 0 && host_sys::time::now_ns() - at < MENU_UP_NS
}

/// Whether a game menu's screen updated since the last call (`hos_game_menu_sprint_active`): Sprint consumes it at
/// Link's update, so the first update after the screens stop releases the sprint even when Link stands still. The
/// panel's frame runs on all three panel pages and in pause.
#[must_use]
pub fn sprint_active() -> bool {
    SPRINT_MENU_SEEN.swap(false, Ordering::Relaxed)
}

// ---- the title's screen ----

/// When the title's screen last updated (0: never).
static TITLE_NS: AtomicI64 = AtomicI64::new(0);

/// How long after its last update the title's screen still counts as up: longer than a hitch between the title's movies,
/// so the rate does not flip with them.
const TITLE_UP_NS: i64 = 500_000_000;

/// Whether the title screen or the file select is up now: its screen updated within [`TITLE_UP_NS`]. Any thread.
#[must_use]
pub fn title_up() -> bool {
    let at = TITLE_NS.load(Ordering::Relaxed);
    at != 0 && host_sys::time::now_ns() - at < TITLE_UP_NS
}

/// When the title screen or the file select last updated (ns of the host's clock), `None`: never in this run. Any
/// thread.
#[must_use]
pub fn title_seen_ns() -> Option<i64> {
    let at = TITLE_NS.load(Ordering::Relaxed);
    (at != 0).then_some(at)
}

/// Record which screen updated before platform-specific mouse handling.
pub(crate) fn note_screen(vt: u64) {
    if vt == layout::TITLE_SCREEN_VTABLE {
        TITLE_NS.store(host_sys::time::now_ns(), Ordering::Relaxed);
    } else if layout::SPRINT_MENU_VTABLES.contains(&vt) {
        let now = host_sys::time::now_ns();
        SPRINT_MENU_SEEN.store(true, Ordering::Relaxed);
        MENU_NS.store(now, Ordering::Relaxed);
        if vt == layout::PAUSE_SCREEN_VTABLE {
            PAUSE_NS.store(now, Ordering::Relaxed);
        }
    }
}

// ---- reading the game's objects ----

fn trace() -> bool {
    static ON: OnceLock<bool> = OnceLock::new();
    *ON.get_or_init(|| switch_on("HOS_MENU_TRACE"))
}

fn peek64(a: u64) -> u64 {
    mem::read::<u64>(a, 0).unwrap_or(0)
}

/// `N` floats at `a`, all or none.
fn peek_f32s<const N: usize>(a: u64) -> Option<[f32; N]> {
    let mut out = [0f32; N];
    for (i, v) in out.iter_mut().enumerate() {
        *v = mem::read::<f32>(a, 4 * i as u64)?;
    }
    Some(out)
}

/// A printable C string at `a`, at most `cap - 1` bytes (else `-`): cut at its first unprintable byte past the second.
fn text_at(a: u64, cap: usize) -> String {
    let mut buf = vec![0u8; cap - 1];
    if !mem::read_bytes(a, 0, &mut buf) {
        return "-".to_owned();
    }
    let end = buf.iter().position(|&b| b == 0).unwrap_or(buf.len());
    let s = &buf[..end];
    if let Some(i) = s.iter().position(|&b| !(32..=126).contains(&b)) {
        return if i > 2 { String::from_utf8_lossy(&s[..i]).into_owned() } else { "-".to_owned() };
    }
    if s.is_empty() { "-".to_owned() } else { String::from_utf8_lossy(s).into_owned() }
}

/// The screen's list of entries: `f(button)` for each, at most `max`; how many there were.
pub(crate) fn each_entry(screen: u64, max: usize, mut f: impl FnMut(u64)) -> usize {
    let head = screen.wrapping_add(layout::SCREEN_LIST_HEAD);
    let off = layout::SCREEN_LIST_OFFSET.read(screen).unwrap_or(0);
    let mut node = layout::SCREEN_LIST_FIRST.read(screen).unwrap_or(0);
    let mut i = 0;
    while node != 0 && node != head && i < max {
        let entry = node.wrapping_sub(i64::from(off) as u64);
        f(layout::ENTRY_BUTTON.read(entry).unwrap_or(0));
        node = layout::NODE_NEXT.read(node).unwrap_or(0);
        i += 1;
    }
    i
}

/// A rectangle in the layout's units.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
struct Rect {
    x0: f32,
    y0: f32,
    x1: f32,
    y1: f32,
}

impl Rect {
    const ZERO: Self = Self { x0: 0.0, y0: 0.0, x1: 0.0, y1: 0.0 };

    fn cy(&self) -> f32 {
        (self.y0 + self.y1) / 2.0
    }
}

/// A button's rectangle in the layout's units (`None` when it has none or is hidden). Its first box is its hit box:
/// its global matrix (all 0 while its page is not shown) and its rectangle. The second is centred on the slot's
/// picture. A few slots' hit boxes cover only a side of the picture (Pa_ItemIcon_05: 100 wide on the right of a slot
/// 260 wide): such a box is mirrored about the picture's centre and both taken.
fn button_rect(button: u64) -> Option<Rect> {
    let bx = layout::BUTTON_BOX.read(button).unwrap_or(0);
    let m = peek_f32s::<12>(bx.wrapping_add(layout::BOX_MATRIX))?;
    let b = peek_f32s::<4>(bx.wrapping_add(layout::BOX_RECT))?;
    let (sx, sy, tx, ty) = (m[0], m[4], m[9], m[10]);
    if !(sx > 1e-3 && sy > 1e-3 && b[2] > 0.0 && b[3] > 0.0) {
        return None;
    }
    let mut r =
        Rect { x0: tx + sx * b[0], x1: tx + sx * (b[0] + b[2]), y0: ty + sy * b[1], y1: ty + sy * (b[1] + b[3]) };
    let s2 = mem::read::<f32>(bx, layout::BOX2_SCALE);
    if let (Some(s2), Some(c)) = (s2, peek_f32s::<2>(bx.wrapping_add(layout::BOX2_CENTRE)))
        && s2 > 1e-3
    {
        let (w, h) = (r.x1 - r.x0, r.y1 - r.y0);
        let (cx, cy) = ((r.x0 + r.x1) / 2.0, (r.y0 + r.y1) / 2.0);
        // (the picture's centre near the box)
        if c[0] - cx < w && cx - c[0] < w && c[1] - cy < h && cy - c[1] < h {
            let (x0, x1, y0, y1) = (2.0 * c[0] - r.x1, 2.0 * c[0] - r.x0, 2.0 * c[1] - r.y1, 2.0 * c[1] - r.y0);
            r.x0 = r.x0.min(x0);
            r.x1 = r.x1.max(x1);
            r.y0 = r.y0.min(y0);
            r.y1 = r.y1.max(y1);
        }
    }
    Some(r)
}

fn slot_root(button: u64) -> Option<u64> {
    let hit_box = layout::BUTTON_BOX.read_ptr(button)?;
    let owner = layout::BOX_LAYOUT.read_ptr(hit_box)?;
    layout::LAYOUT_PANES.read_ptr(owner)
}

/// A pause menu slot's drawn frame in screen coordinates. Unlisted slots use the native hit box.
fn slot_rect(button: u64, root: u64, page: &pause_pages::StockPage) -> Option<Rect> {
    let name = text_at(layout::PANE_NAME.read(button).unwrap_or(0), 64);
    let [x0, x1, y0, y1] = page.slot_frame(&name)?;
    let m = peek_f32s::<12>(root.wrapping_add(layout::BOX_MATRIX)).filter(|m| m[0] > 1e-3 && m[4] > 1e-3)?;
    let (sx, sy, tx, ty) = (m[0], m[4], m[9], m[10]);
    Some(Rect {
        x0: tx + sx * f32::from(x0),
        x1: tx + sx * f32::from(x1),
        y0: ty + sy * f32::from(y0),
        y1: ty + sy * f32::from(y1),
    })
}

/// The mouse's place and the buttons shown, with the one under it.
#[derive(Debug, Clone)]
struct Hit {
    x: f32,
    y: f32,
    hit: u64,
    area: f32,
    n: usize,
    button: [u64; 128],
    rect: [Rect; 128],
    /// Boxes taken as they are (the pause menu's slots, as drawn): not widened or grown, and no other's neighbour.
    fixed: [bool; 128],
}

impl Hit {
    const EMPTY: Self = Self {
        x: 0.0,
        y: 0.0,
        hit: 0,
        area: 0.0,
        n: 0,
        button: [0; 128],
        rect: [Rect::ZERO; 128],
        fixed: [false; 128],
    };
}

/// The boxes as the mouse takes them, from the game's: a box under 100 x 100 (the title's: 60 x 60, a cursor's mark
/// at the middle of a line of text) made 1100 wide; then boxes one above the other (centres less than 60 apart across)
/// grown to meet halfway across a gap under 240, and the column's ends by as much as the gap they have (no dead lines
/// between the rows of a list, and its first and last rows as tall as the others). The fixed boxes stay as they are.
fn list_boxes(h: &mut Hit) {
    for (r, _) in h.rect[..h.n].iter_mut().zip(h.fixed).filter(|(_, f)| !f) {
        if r.x1 - r.x0 < 100.0 && r.y1 - r.y0 < 100.0 {
            let cx = (r.x0 + r.x1) / 2.0;
            r.x0 = cx - 550.0;
            r.x1 = cx + 550.0;
        }
    }
    let mut out = [Rect::ZERO; 128];
    let rects = &h.rect[..h.n];
    for (i, (&r, slot)) in rects.iter().zip(out.iter_mut()).enumerate() {
        *slot = r;
        if h.fixed[i] {
            continue;
        }
        let cx = (r.x0 + r.x1) / 2.0;
        // (the gaps to the nearest box above and below in the column)
        let (mut above, mut below) = (-1.0f32, -1.0f32);
        for (j, o) in rects.iter().enumerate() {
            let ox = (o.x0 + o.x1) / 2.0;
            if j == i || h.fixed[j] || ox - cx > 60.0 || cx - ox > 60.0 {
                continue;
            }
            let (up, down) = (o.y0 - r.y1, r.y0 - o.y1);
            if (0.0..240.0).contains(&up) && (above < 0.0 || up < above) {
                above = up;
            }
            if (0.0..240.0).contains(&down) && (below < 0.0 || down < below) {
                below = down;
            }
        }
        if above >= 0.0 {
            slot.y1 += above / 2.0;
        }
        if below >= 0.0 {
            slot.y0 -= below / 2.0;
        }
        // (an end of the column)
        if above >= 0.0 && below < 0.0 {
            slot.y0 -= above / 2.0;
        }
        if below >= 0.0 && above < 0.0 {
            slot.y1 += below / 2.0;
        }
    }
    h.rect[..h.n].copy_from_slice(&out[..h.n]);
}

/// Whether the mouse is on the "Back" prompt at the bottom right (no button's): the fixed box, for a screen whose
/// prompts were not filled through the guide sites below.
fn on_back_prompt(x: f32, y: f32) -> bool {
    y > -1080.0 && y < -960.0 && (1600.0..1900.0).contains(&x)
}

// ---- the overlays' prompts, clickable (#2642)
//
// The system screens' overlay (`SystemOverlay_00`) and the pause menu's (`MenuOverlay_00`) show button guides at the
// bottom right, each filled by the game's guide fill (`f_83424b40`, `f_80a8acb0`: the overlay, the guide, its key, its
// label). The sites `menu.guideSet` and `menu.pauseGuideSet` (their entries) note each guide's key, a mod's guides
// too; a click off the buttons on a guide that is shown taps its key.

/// The system overlay's layout units over the middle 16:9's (the bits of an f32): 1 as the game draws it; the
/// middle's share of the width while a picture of another shape has it kept whole over the whole picture (the
/// Widescreen mod's, each present: [`set_system_overlay_units`]).
static SYSTEM_OVERLAY_UNITS: std::sync::atomic::AtomicU32 = std::sync::atomic::AtomicU32::new(0x3f80_0000);

/// Tells the prompts' clicks how the system overlay is drawn: its layout's units over the middle 16:9's across (1 as
/// the game draws it; `16/9 / ratio` while the overlay covers the whole picture of that ratio).
pub fn set_system_overlay_units(k: f32) {
    let k = if k.is_finite() && k > 0.0 { k } else { 1.0 };
    SYSTEM_OVERLAY_UNITS.store(k.to_bits(), Ordering::Relaxed);
}

fn system_overlay_units() -> f32 {
    f32::from_bits(SYSTEM_OVERLAY_UNITS.load(Ordering::Relaxed))
}

/// The system overlay's layout units over the middle 16:9's up (the bits of an f32): 1 as the game draws it; `ratio /
/// (16:9)` below 16:9, where the kept-whole overlay spreads over the whole height ([`set_system_overlay_up`]).
static SYSTEM_OVERLAY_UP: std::sync::atomic::AtomicU32 = std::sync::atomic::AtomicU32::new(0x3f80_0000);

/// Tells the prompts' clicks the system overlay's units up (1 as the game draws it; `ratio / (16:9)` below 16:9).
pub fn set_system_overlay_up(k: f32) {
    let k = if k.is_finite() && k > 0.0 { k } else { 1.0 };
    SYSTEM_OVERLAY_UP.store(k.to_bits(), Ordering::Relaxed);
}

fn system_overlay_up() -> f32 {
    f32::from_bits(SYSTEM_OVERLAY_UP.load(Ordering::Relaxed))
}

/// How much the prompt bar is squeezed about the bottom edge (the bits of an f32): 1 when it is not (16:9 and wider,
/// or a forced keep mask that skips the squeeze); `ratio / (16:9)` when the Widescreen mod squeezes it
/// ([`set_system_overlay_footer_squeeze`]).
static SYSTEM_OVERLAY_FOOTER: std::sync::atomic::AtomicU32 = std::sync::atomic::AtomicU32::new(0x3f80_0000);

/// Tells the Back fallback how much the prompt bar is squeezed about the bottom edge (1: not squeezed).
pub fn set_system_overlay_footer_squeeze(k: f32) {
    let k = if k.is_finite() && k > 0.0 { k } else { 1.0 };
    SYSTEM_OVERLAY_FOOTER.store(k.to_bits(), Ordering::Relaxed);
}

fn system_overlay_footer_squeeze() -> f32 {
    f32::from_bits(SYSTEM_OVERLAY_FOOTER.load(Ordering::Relaxed))
}

/// A system screen's click y (middle 16:9's units) as the fixed Back box's layout y, the game's own. A click at `y`
/// is at `y * up` in the overlay's units (drawn over the whole height). When the prompt bar is squeezed about the
/// bottom edge by `s` (`-1080 + (box + 1080) * s`), the box is at `(y * up + 1080) / s - 1080`; with no squeeze
/// (`s` is 1) it is `y * up`. At up 1 and s 1 it is the game's `y`.
fn back_box_y(y: f32) -> f32 {
    (y * system_overlay_up() + 1080.0) / system_overlay_footer_squeeze() - 1080.0
}

/// The guides' keys as their fills set them: (overlay, guide, key), the last 64.
static GUIDE_KEYS: Mutex<Vec<(u64, u32, u32, u32)>> = Mutex::new(Vec::new());

/// Notes a guide's key (any thread).
fn note_guide(overlay: u64, guide: u32, key: u32, label: u32) {
    let mut keys = lock(&GUIDE_KEYS);
    keys.retain(|&(o, g, _, _)| (o, g) != (overlay, guide));
    if keys.len() >= 64 {
        keys.remove(0);
    }
    keys.push((overlay, guide, key, label));
}

fn guide_binding(overlay: u64, guide: u32) -> Option<(u32, u32)> {
    lock(&GUIDE_KEYS).iter().find_map(|&(o, i, key, label)| (o == overlay && i == guide).then_some((key, label)))
}

/// The press a guide's key taps: the game's guide keys (None, A, B, X, Y, L, ZL, R, ZR, ...); the sticks and the
/// others are not clicked.
#[must_use]
fn guide_tap(key: u32) -> Option<&'static str> {
    Some(match key {
        1 => "0:A/80",
        2 => BACK_TAP,
        3 => "0:X/80",
        4 => "0:Y/80",
        5 => "0:L/80",
        6 => "0:ZL/80",
        7 => "0:R/80",
        8 => "0:ZR/80",
        _ => return None,
    })
}

/// A pane's box on the screen (its rectangle through its matrix, as a button's box), `None` when it has none.
fn pane_rect(pane: u64) -> Option<Rect> {
    let m = peek_f32s::<12>(pane.wrapping_add(layout::BOX_MATRIX))?;
    let b = peek_f32s::<4>(pane.wrapping_add(layout::BOX_RECT))?;
    let (sx, sy, tx, ty) = (m[0], m[4], m[9], m[10]);
    if !(sx > 1e-3 && sy > 1e-3 && b[2].abs() > 0.0 && b[3].abs() > 0.0) {
        return None;
    }
    let (xa, xb) = (tx + sx * b[0], tx + sx * (b[0] + b[2]));
    let (ya, yb) = (ty + sy * b[1], ty + sy * (b[1] + b[3]));
    Some(Rect { x0: xa.min(xb), x1: xa.max(xb), y0: ya.min(yb), y1: ya.max(yb) })
}

/// The key of the shown guide under (x, y), on a noted overlay: `None` off them. (x, y) in the middle 16:9's layout
/// units, the window showing the picture fit; the system overlay's across in its own ([`set_system_overlay_units`]: the
/// Widescreen mod keeps it over the whole picture of another shape).
///
/// `pause_guides`: whether the pause overlay's guides count: only when the screen in front is the pause menu or one of
/// its panel pages. A system screen over the pause menu (Save) leaves them alive but covered.
fn prompt_at(x: f32, y: f32, pause_guides: bool) -> Option<u32> {
    let keys = lock(&GUIDE_KEYS).clone();
    keys.into_iter().find_map(|(overlay, guide, key, _)| {
        let ((count_at, panes_at), x, y) = match mem::read::<u64>(overlay, 0)? {
            layout::SYSTEM_OVERLAY_VTABLE => {
                (layout::SYSTEM_OVERLAY_GUIDES, x * system_overlay_units(), y * system_overlay_up())
            }
            layout::PAUSE_OVERLAY_VTABLE if pause_guides => (layout::PAUSE_OVERLAY_GUIDES, x, y),
            _ => return None,
        };
        let count = mem::read::<i32>(overlay, count_at)?;
        if i64::from(guide) >= i64::from(count) {
            return None;
        }
        let pane = mem::read_ptr(mem::read_ptr(overlay, panes_at)?, 8 * u64::from(guide))?;
        let shown = mem::read::<u32>(pane, layout::GUIDE_PANE_FLAGS)? & 1 != 0;
        let alpha = mem::read::<f32>(pane, layout::GUIDE_PANE_ALPHA)?;
        let r = pane_rect(pane)?;
        (shown && alpha > 0.5 && x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1).then_some(key)
    })
}

/// The pause menu's button hints shown now (the panel frame's guides, [`panel_frame`]): each one's box in the layout's
/// units (x0, y0, x1, y1; y up), as the prompts' clicks read them. The map's area keeps above them.
#[must_use]
pub fn panel_guides(frame: u64) -> Vec<[f32; 4]> {
    let (count_at, panes_at) = layout::PAUSE_OVERLAY_GUIDES;
    if mem::read::<u64>(frame, 0) != Some(layout::PAUSE_OVERLAY_VTABLE) {
        return Vec::new();
    }
    let count = mem::read::<i32>(frame, count_at).unwrap_or(0).clamp(0, 16);
    let Some(panes) = mem::read_ptr(frame, panes_at) else { return Vec::new() };
    (0..u64::try_from(count).unwrap_or(0))
        .filter_map(|i| {
            let pane = mem::read_ptr(panes, 8 * i)?;
            let shown = mem::read::<u32>(pane, layout::GUIDE_PANE_FLAGS)? & 1 != 0;
            let alpha = mem::read::<f32>(pane, layout::GUIDE_PANE_ALPHA)?;
            let r = pane_rect(pane)?;
            (shown && alpha > 0.5).then_some([r.x0, r.y0, r.x1, r.y1])
        })
        .collect()
}

/// Whether `overlay` is the system screens' overlay (for the trace's hidden guides).
fn overlay_is_system(overlay: u64) -> bool {
    mem::read::<u64>(overlay, 0) == Some(layout::SYSTEM_OVERLAY_VTABLE)
}

/// With the menus' trace (`HOS_MENU_TRACE=1`), the shown prompts' boxes and keys, logged when they change.
fn trace_prompts() {
    static LAST: Mutex<String> = Mutex::new(String::new());
    let keys = lock(&GUIDE_KEYS).clone();
    let mut line = String::new();
    for (overlay, guide, key, _) in keys {
        let r = (|| {
            let (count_at, panes_at) = match mem::read::<u64>(overlay, 0) {
                Some(layout::SYSTEM_OVERLAY_VTABLE) => layout::SYSTEM_OVERLAY_GUIDES,
                Some(layout::PAUSE_OVERLAY_VTABLE) => layout::PAUSE_OVERLAY_GUIDES,
                _ => return Err("gone".to_owned()),
            };
            let count = mem::read::<i32>(overlay, count_at).unwrap_or(-1);
            if i64::from(guide) >= i64::from(count) {
                return Err(format!("past the count {count}"));
            }
            let pane = mem::read_ptr(mem::read_ptr(overlay, panes_at).unwrap_or(0), 8 * u64::from(guide)).unwrap_or(0);
            let flags = mem::read::<u32>(pane, layout::GUIDE_PANE_FLAGS).unwrap_or(0);
            let alpha = mem::read::<f32>(pane, layout::GUIDE_PANE_ALPHA).unwrap_or(-1.0);
            if flags & 1 == 0 || alpha <= 0.5 {
                return Err(format!("pane {pane:#x} flags {flags:#x} alpha {alpha}"));
            }
            pane_rect(pane).ok_or_else(|| format!("pane {pane:#x}: no rect"))
        })();
        let r = match r {
            Ok(r) => r,
            Err(why) if why != "gone" && overlay_is_system(overlay) => {
                line.push_str(&format!(" [{guide}: key {key}, hidden: {why}]"));
                continue;
            }
            Err(_) => continue,
        };
        line.push_str(&format!(
            " [{guide}: key {key}, x {:.0}..{:.0}, y {:.0}..{:.0}]",
            f64::from(r.x0),
            f64::from(r.x1),
            f64::from(r.y0),
            f64::from(r.y1)
        ));
    }
    let mut last = lock(&LAST);
    if *last != line {
        host_sys::log::info(&format!("menu: the prompts shown:{}", if line.is_empty() { " none" } else { &line }));
        *last = line;
    }
}

/// menu.guideSet and menu.pauseGuideSet (the entries of the two overlays' guide fills): the guide's key noted.
pub(crate) fn on_guide_set(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let (o, i, k) = layout::GUIDE_SET_REGS;
    note_guide(g.x(o), g.w(i), g.w(k), g.w(3));
    0
}

/// The object a pane is part of: its owner, or with [`layout::PANE_FLAG_INDIRECT`] its owner's holder's.
fn pane_owner(pane: u64) -> u64 {
    let flags = layout::PANE_FLAGS.read(pane).unwrap_or(0);
    let at = if flags & layout::PANE_FLAG_INDIRECT != 0 {
        peek64(pane.wrapping_add(layout::PANE_OWNER)).wrapping_add(layout::PANE_OWNER_INDIRECT)
    } else {
        pane.wrapping_add(layout::PANE_OWNER)
    };
    peek64(at)
}

/// A page object's name (the pause menu's: [`pause_pages::STOCK_PAGES`]).
fn page_name(obj: u64) -> String {
    text_at(layout::PAGE_NAME_WALK.iter().fold(obj, |p, &o| peek64(p.wrapping_add(o))), 96)
}

/// The stock pause page that owns a button, through its native layout owner.
fn pause_page(button: u64) -> Option<&'static pause_pages::StockPage> {
    pause_pages::by_layout(&page_name(pane_owner(button)))
}

#[derive(Clone, Copy)]
enum HitScope {
    Screen,
    Pause(Option<PageId>),
}

/// The clickable buttons and the smallest frame under the mouse. Pause pages share a native
/// button list and a departing page can retain its last hit boxes after it stops drawing.
fn hit_test(screen: u64, h: &mut Hit, scope: HitScope) {
    h.n = 0;
    h.hit = 0;
    if matches!(scope, HitScope::Pause(None)) {
        return;
    }
    each_entry(screen, 400, |button| {
        let page = match scope {
            HitScope::Screen => None,
            HitScope::Pause(selected) => {
                let Some(page) = pause_page(button).filter(|page| Some(page.id) == selected) else { return };
                let root = slot_root(button);
                if root.is_some_and(|root| layout::OVERLAY_VISIBILITY.read(root).is_some_and(|flags| flags & 1 == 0)) {
                    return;
                }
                root.map(|root| (page, root))
            }
        };
        if h.n < 128
            && let Some(r) = button_rect(button)
        {
            let frame = page.and_then(|(page, root)| slot_rect(button, root, page));
            h.rect[h.n] = frame.unwrap_or(r);
            h.fixed[h.n] = frame.is_some();
            h.button[h.n] = button;
            h.n += 1;
        }
    });
    list_boxes(h);
    for i in 0..h.n {
        let r = h.rect[i];
        if h.x < r.x0 || h.x > r.x1 || h.y < r.y0 || h.y > r.y1 {
            continue;
        }
        let area = (r.x1 - r.x0) * (r.y1 - r.y0);
        if h.hit == 0 || area < h.area {
            h.hit = h.button[i];
            h.area = area;
        }
    }
}

/// The panel's tab bar's L sign.
const TAB_L: i32 = 4;
/// ... its R sign.
const TAB_R: i32 = 5;

/// How far the tab bars (the pause menu's and the panel's) are spread across, the bits of an f32: 1 as the game draws
/// them; the Widescreen mod's factor while it draws each tab and the L and R signs that many times their places across,
/// about the middle (each present: [`set_tab_spread`]).
static TAB_SPREAD: std::sync::atomic::AtomicU32 = std::sync::atomic::AtomicU32::new(0x3f80_0000);

/// Tells the tabs' clicks how the tab bars are drawn: each tab and the L and R signs at `k` times their places across
/// (1 as the game draws them).
pub fn set_tab_spread(k: f32) {
    let k = if k.is_finite() && k > 0.0 { k } else { 1.0 };
    TAB_SPREAD.store(k.to_bits(), Ordering::Relaxed);
}

fn tab_spread() -> f32 {
    f32::from_bits(TAB_SPREAD.load(Ordering::Relaxed))
}

/// The pause menu's tab or shoulder prompt at the pointer.
fn tab_at(x: f32, y: f32) -> Option<PauseTab> {
    pause_header::hit(x, y)
}

/// The panel's tab bar (Key Items, Threads of Time, Map; L and R) across: its tabs 520 apart, Map's highlight measured
/// from the panel as shown (as [`tab_at`]'s) 259 to 784, the others as wide; the boxes meet halfway between the tabs,
/// and the L and R signs (at -990 and 990) take the bar past them. A spread bar's places are taken back as
/// [`tab_at`]'s: the tab (0 to 2), [`TAB_L`], [`TAB_R`], or -1 (none).
fn panel_tab_at(x: f32) -> i32 {
    let x = x / tab_spread();
    if (-1100.0..-784.0).contains(&x) {
        TAB_L
    } else if (784.0..1100.0).contains(&x) {
        TAB_R
    } else if (-784.0..-261.0).contains(&x) {
        0
    } else if (-261.0..259.0).contains(&x) {
        1
    } else if (259.0..784.0).contains(&x) {
        2
    } else {
        -1
    }
}

/// Whether a button is focused and shown (a screen with one takes the mouse).
fn focused_shown(button: u64) -> bool {
    layout::BUTTON_STATE.read(button).is_some_and(|s| s != 0) && button_rect(button).is_some()
}

// ---- the screens ----

/// The screen f_802ed660 ran for: the pause menu.
static PAUSE_SCREEN: AtomicU64 = AtomicU64::new(0);
/// The pause menu's updates since its focus came (for the trace only).
static TICKS: AtomicU32 = AtomicU32::new(0);
/// The panel's frame runs, and neither other page nor the pause menu: the Map page is shown.
static MAP_PAGE: AtomicBool = AtomicBool::new(false);
/// The game's HUD screen, kept as the screens are seen.
static HUD_SCREEN: AtomicU64 = AtomicU64::new(0);

/// The overlay's page: the Minus menu's panel's (Key Items 10, Threads of Time 0, the Map 3, 17, 2 or 19) or the pause
/// menu's.
const PANEL_PAGE_FIELD: u64 = 0x354;

/// The panel's frame (`MenuOverlay_00`: the pause menu's tab bar and button hints), and when its update last ran.
static PANEL_FRAME: AtomicU64 = AtomicU64::new(0);
static PANEL_FRAME_NS: AtomicI64 = AtomicI64::new(0);

/// The panel's frame screen while it runs (its update within the last 200 ms), on every platform: the layout of the
/// pause menu's tab bar and its button hints, which the map's area keeps clear of (`map::placement`).
#[must_use]
pub fn panel_frame() -> Option<u64> {
    let at = PANEL_FRAME_NS.load(Ordering::Relaxed);
    let screen = PANEL_FRAME.load(Ordering::Relaxed);
    (screen != 0 && at != 0 && host_sys::time::now_ns() - at < 200_000_000).then_some(screen)
}

fn pause_screen() -> u64 {
    PAUSE_SCREEN.load(Ordering::Relaxed)
}

/// The panel's page a screen's vtable is (0 Key Items, 1 Threads of Time, 2 the Map), -1 none.
fn panel_page_vt(vt: u64) -> i32 {
    match vt {
        layout::KEY_ITEMS_VTABLE => 0,
        layout::THREADS_VTABLE => 1,
        layout::PANEL_FRAME_VTABLE if MAP_PAGE.load(Ordering::Relaxed) => 2,
        _ => -1,
    }
}

fn panel_page(screen: u64) -> i32 {
    panel_page_vt(peek64(screen))
}

/// The map page's floors from the HUD screen: (the floor chosen, the top, the bottom), when it holds a sane count.
fn map_floors() -> Option<(i32, i32, i32)> {
    let hud = HUD_SCREEN.load(Ordering::Relaxed);
    if hud == 0 {
        return None;
    }
    let f = [0u64, 4, 8].map(|o| mem::read::<i32>(hud, layout::HUD_FLOORS + o));
    let [Some(cur), Some(count), Some(bottom)] = f else { return None };
    if !(1..=12).contains(&count) {
        return None;
    }
    let top = bottom + count - 1;
    (cur >= bottom && cur <= top).then_some((cur, top, bottom))
}

/// Key Items' items, in their grid's order.
const ITEM_KEYS: [&str; 9] = [
    "Item_Medal_Shadow",
    "Item_Medal_Light",
    "Item_Medal_Forest",
    "Item_Stone_Forest",
    "Item_Stone_Fire",
    "Item_Stone_Water",
    "Item_Medal_Spirit",
    "Item_Medal_Water",
    "Item_Medal_Fire",
];

/// One of Key Items' items: its key, its place in the grid, its centre (adult's ring) and, for a stone, its centre in
/// the child's wider row (0: the same).
struct KeyItem {
    key: &'static str,
    row: i32,
    x: f32,
    y: f32,
    cx: f32,
}

/// Key Items' items as the pages are shown (the item's centre in the layout's units, from 1280 x 720 screenshots).
const KEY_ITEMS: [KeyItem; 9] = [
    KeyItem { key: "Item_Medal_Shadow", row: 0, x: -750.0, y: 294.0, cx: 0.0 },
    KeyItem { key: "Item_Medal_Light", row: 0, x: 0.0, y: 660.0, cx: 0.0 },
    KeyItem { key: "Item_Medal_Forest", row: 0, x: 744.0, y: 294.0, cx: 0.0 },
    KeyItem { key: "Item_Stone_Forest", row: 1, x: -429.0, y: -24.0, cx: -640.0 },
    KeyItem { key: "Item_Stone_Fire", row: 1, x: 0.0, y: -15.0, cx: 0.0 },
    KeyItem { key: "Item_Stone_Water", row: 1, x: 429.0, y: -6.0, cx: 650.0 },
    KeyItem { key: "Item_Medal_Spirit", row: 2, x: -756.0, y: -354.0, cx: 0.0 },
    KeyItem { key: "Item_Medal_Water", row: 2, x: 0.0, y: -714.0, cx: 0.0 },
    KeyItem { key: "Item_Medal_Fire", row: 2, x: 759.0, y: -354.0, cx: 0.0 },
];

/// Which of [`ITEM_KEYS`] a key the game read names (the game's strings hold a length: the text need not end in a NUL,
/// so the key's end is where a name's character cannot go).
fn item_of_key(key: &[u8]) -> Option<usize> {
    ITEM_KEYS.iter().position(|k| {
        let n = k.len();
        let after = key.get(n).copied().unwrap_or(0);
        key.len() >= n && &key[..n] == k.as_bytes() && !after.is_ascii_alphanumeric() && after != b'_'
    })
}

/// Key Items' items where the page shows them, as the page finds them to place its cursor (f_833fdaa0): the item
/// database, its lists 4 and 3; each entry's key and its pane's name; the pane in the screen's layout and its
/// position. Bit i of the first: item i found, at the positions given.
fn item_panes(c: &mut impl Caller, screen: u64) -> (u32, [f32; 9], [f32; 9]) {
    let (mut found, mut px, mut py) = (0u32, [0f32; 9], [0f32; 9]);
    let db = peek64(peek64(layout::ITEM_DB_SLOT));
    let lay = layout::SCREEN_LAYOUT.read(screen).unwrap_or(0);
    if db == 0 || lay == 0 {
        return (found, px, py);
    }
    for which in layout::ITEM_LISTS {
        let list = call::item_list(c, db, which).unwrap_or(0);
        let count = layout::ITEM_LIST_COUNT.read(list).unwrap_or(0);
        let entries = layout::ITEM_LIST_ENTRIES.read(list).unwrap_or(0);
        for i in 0..count.clamp(0, 32) {
            let e = peek64(entries.wrapping_add(8 * i as u64));
            if e == 0 {
                continue;
            }
            let k = call::item_key(c, e).unwrap_or(0);
            let mut key = [0u8; 40];
            if k == 0 || !mem::read_bytes(peek64(k), 0, &mut key[..39]) {
                continue;
            }
            let named = call::item_pane_name(c, e).unwrap_or(0);
            let pane = if named != 0 { call::layout_pane(c, lay, peek64(named)).unwrap_or(0) } else { 0 };
            if pane == 0 {
                continue;
            }
            let (x, y) = call::pane_pos(c, pane).unwrap_or((0.0, 0.0));
            if x.is_nan() || y.is_nan() {
                continue;
            }
            let end = key.iter().position(|&b| b == 0).unwrap_or(39);
            if let Some(j) = item_of_key(&key[..end]) {
                found |= 1 << j;
                px[j] = x;
                py[j] = y;
            }
        }
    }
    (found, px, py)
}

/// Key Items' setter (`set_item_key`): the item's key into the page's key buffer and the page's refresh (the cursor's
/// key and the item's name and description; the page's update places the cursor from the key next frame), as the page
/// does when it opens. Only while the page browses.
fn set_item_key(c: &mut impl Caller, screen: u64, key: &str) -> bool {
    let buf = peek64(screen.wrapping_add(layout::KEYS_BUFFER));
    let room = layout::KEYS_ROOM.read(screen).unwrap_or(0);
    let mode = layout::KEYS_MODE.read(screen).unwrap_or(1);
    let n = key.len();
    // (the buffer's whole range checked: a buf near 2^64 would wrap)
    let fits = buf != 0 && mem::at(buf, 0, n as u64 + 1).is_some();
    if !layout::ITEM_REFRESH.exists() || !fits || i64::from(room) <= n as i64 || mode != 0 {
        return false;
    }
    let mut bytes = key.as_bytes().to_vec();
    bytes.push(0);
    if !mem::write_bytes(buf, 0, &bytes) {
        return false;
    }
    let _ = call::item_refresh(c, screen);
    // (HOS_INPUT_RECORD: the mouse's item choice)
    host_sys::movie::menu(screen, &MenuChoice::ItemKey(key.to_owned()));
    true
}

/// The game's focus setter on a button (on the game's thread, at a screen's update): -1 when there is no setter, else
/// its bit 0. An input recording keeps the focus change, to give it again in a replay.
fn focus_button(c: &mut impl Caller, screen: u64, button: u64) -> i32 {
    let r = match call::set_focus(c, screen, button) {
        Ok(took) => i32::from(took),
        Err(_) => -1,
    };
    host_sys::movie::menu(screen, &MenuChoice::Focus(button));
    r
}

// ---- the mouse ----

/// How far apart the panel's page turns are: a press while a page slides in is lost.
const PANEL_TURN_NS: i64 = 300_000_000;

/// The press of a panel page turn (`dir` above 0: the page before).
fn panel_tap(dir: i32) -> &'static str {
    if dir > 0 { "0.00:L/75" } else { "0.00:R/75" }
}

/// The panel's waiting page turn is to be dropped: the panel closes or is not in front.
static PANEL_CANCEL: AtomicBool = AtomicBool::new(false);

/// Each controller read's buttons (`game_menu_input`): Back, Plus or Minus pressed now can close the panel before its
/// screen drops out of the ownership window, so a turn that waits is dropped at once. The input thread.
pub fn buttons(held: u64) {
    /// The close presses of the read before.
    static WAS: AtomicU64 = AtomicU64::new(0);
    let close = held & (1 << 1 | 1 << 10 | 1 << 11);
    if close & !WAS.swap(close, Ordering::Relaxed) != 0 {
        PANEL_CANCEL.store(true, Ordering::Relaxed);
    }
}

/// Key Items' page as the mouse sees it.
#[derive(Debug, Clone, Copy)]
struct Keys {
    /// The ring is shown (worked out again when the page has been away).
    adult: bool,
    /// The page's last update seen.
    keys_ns: i64,
    /// A click on an item: when, and which (-1: none), for Details once it is the one chosen.
    click_ns: i64,
    click_item: i32,
}

#[derive(Debug, Clone, Copy, Eq, PartialEq)]
enum TabTarget {
    Pause(PageId),
    Panel(i32),
}

#[derive(Debug)]
struct PanelTurn {
    target: i32,
    from: Option<i32>,
    started_ns: i64,
}

/// The mouse's state: one, taken by one screen's update at a time.
#[derive(Debug)]
struct Mouse {
    /// A clicked tab and the last page stepped from on the way to it.
    panel_turn: Option<PanelTurn>,
    /// The last pane f_802ed660 was handed.
    focused_button: u64,
    /// The button the mouse asked the focus for, until it has it.
    asked: u64,
    /// A left press on a panel page, its click at the release.
    ldown: bool,
    ldrag: bool,
    lx0: i32,
    ly0: i32,
    llx: i32,
    lly: i32,
    hit: Hit,
    last_x: i32,
    last_y: i32,
    drag_logged: i64,
    refocus_ns: i64,
    /// The row the wheel gave the focus, out of view.
    scroll_row: u64,
    scroll_lo: f32,
    scroll_hi: f32,
    last_cur: Option<TabTarget>,
    arrive_ns: i64,
    keys: Keys,
    /// The panel's wheel turn waiting (its direction, 0 none): the current turn and one waiting are the most that can
    /// be outstanding, and the next press waits for the page to settle.
    panel_pending: i32,
    /// When the panel's next turn may be pressed.
    panel_next_ns: i64,
}

impl Mouse {
    const fn new() -> Self {
        Self {
            panel_turn: None,
            focused_button: 0,
            asked: 0,
            ldown: false,
            ldrag: false,
            lx0: 0,
            ly0: 0,
            llx: 0,
            lly: 0,
            hit: Hit::EMPTY,
            last_x: -1,
            last_y: -1,
            drag_logged: 0,
            refocus_ns: 0,
            scroll_row: 0,
            scroll_lo: 0.0,
            scroll_hi: 0.0,
            last_cur: None,
            arrive_ns: 0,
            keys: Keys { adult: false, keys_ns: 0, click_ns: 0, click_item: -1 },
            panel_pending: 0,
            panel_next_ns: 0,
        }
    }

    /// No turn of the panel's pages waits.
    fn panel_clear(&mut self) {
        self.panel_pending = 0;
        self.panel_next_ns = 0;
    }

    /// The panel's page turns: the waiting one pressed once the page before has settled, all dropped when the panel is
    /// not the screen in front or a press that closes it came ([`buttons`]).
    fn panel_turns(&mut self, screen: u64) {
        let panel = panel_page(screen) >= 0;
        if PANEL_CANCEL.swap(false, Ordering::Relaxed) || !panel {
            self.panel_clear();
        }
        if panel && self.panel_pending != 0 && host_sys::time::now_ns() >= self.panel_next_ns {
            host_sys::input::tap(panel_tap(self.panel_pending));
            self.panel_pending = 0;
            self.panel_next_ns = host_sys::time::now_ns() + PANEL_TURN_NS;
        }
    }

    /// The wheel over the panel, turning its pages: L or R (75 ms, as its tab clicks), 0.3 s apart (a press while a page
    /// slides in is lost), at most its other two pages.
    fn panel_wheel(&mut self, page: i32, wheel: i32, now: i64) {
        let dir = wheel.signum();
        if now >= self.panel_next_ns && self.panel_pending == 0 {
            host_sys::input::tap(panel_tap(dir));
            self.panel_next_ns = now + PANEL_TURN_NS;
            if wheel.unsigned_abs() > 1 {
                self.panel_pending = dir;
            }
        } else if self.panel_pending == 0 {
            self.panel_pending = dir;
        }
        if trace() {
            let way = if wheel > 0 { "L" } else { "R" };
            host_sys::log::info(&format!("menu: panel page {page} wheel {wheel}: the pages ({way})"));
        }
    }

    /// The focus came to a pane of the pause menu (`focus_locked`).
    fn focused(&mut self, screen: u64, pane: u64, lr: u64) {
        if screen != pause_screen() {
            PAUSE_SCREEN.store(screen, Ordering::Relaxed);
            TICKS.store(0, Ordering::Relaxed);
            self.panel_turn = None;
        }
        self.focused_button = pane;
        self.asked = 0;
        if trace() {
            let obj = pane_owner(pane);
            let page = page_name(obj);
            host_sys::log::info(&format!(
                "menu: focus (caller {}, tick {}) screen {} pane {} {} page {} {page}; owner screen {}",
                hex(lr),
                TICKS.load(Ordering::Relaxed),
                hex(screen),
                hex(pane),
                text_at(layout::PANE_NAME.read(pane).unwrap_or(0), 64),
                hex(obj),
                hex(layout::OWNER_SCREEN.read(peek64(pane.wrapping_add(layout::PANE_OWNER))).unwrap_or(0))
            ));
        }
    }

    /// The focus change kept for the mouse, if any.
    fn take_pending(&mut self) {
        let kept = lock(&PENDING).take();
        if let Some((screen, pane, lr)) = kept {
            self.focused(screen, pane, lr);
        }
    }

    /// The game's focus setter, then the focus change its handler made, if it could not hand it over.
    fn set_focus(&mut self, c: &mut impl Caller, screen: u64, button: u64) -> i32 {
        let r = focus_button(c, screen, button);
        self.take_pending();
        r
    }

    /// The R button's item choice (a carousel of the items in a row, shown while R is held in play, turned by the
    /// D-pad's left and right, not wrapping; none of its buttons is focused as it opens, so it is the mouse's screen
    /// whenever it runs, and each of its frames tells the host it is shown, whose mouse motion then steers nothing:
    /// host/nn_hid.c). The mouse stays the camera's; the wheel turns it: the D-pad's right (the
    /// wheel down) or left, a notch each. Each press after the last one queued has been let go (60 ms down, 60 up), at
    /// most 0.72 s ahead, so the row stops soon after the wheel.
    fn item_choice(&mut self) {
        let wheel = host_sys::mouse::wheel_take();
        if wheel == 0 {
            return;
        }
        host_sys::mouse::item_wheel(wheel);
        if trace() {
            let way = if wheel < 0 { "right" } else { "left" };
            host_sys::log::info(&format!("menu: wheel {wheel}: the item choice turned {way}"));
        }
    }

    /// Act on a clicked tab once the current page has settled. A press during the slide is lost.
    fn turn_tabs(&mut self, screen: u64, current: Option<TabTarget>, now: i64) {
        if current != self.last_cur {
            self.last_cur = current;
            self.arrive_ns = now;
        }
        let ready = now - self.arrive_ns > 250_000_000;
        if let Some(TabTarget::Pause(from)) = current {
            pause_registered::advance_stock_click(screen, from, ready, now);
        }
        let Some(turn) = &mut self.panel_turn else { return };
        let Some(TabTarget::Panel(from)) = current else {
            self.panel_turn = None;
            return;
        };
        if from == turn.target || now - turn.started_ns > 4_000_000_000 {
            self.panel_turn = None;
        } else if ready && Some(from) != turn.from {
            let tap = panel_tap((from - turn.target).signum());
            host_sys::input::tap(tap);
            if trace() {
                host_sys::log::info(&format!("menu: tab: page {from} toward {}: {tap}", turn.target));
            }
            turn.from = Some(from);
        }
    }

    /// The mouse on the screen in front (`mouse_tick_locked`).
    #[allow(clippy::too_many_lines, reason = "the C's one pass over the mouse, kept in its order")]
    #[allow(clippy::cast_precision_loss, reason = "pixels and the layout's units")]
    fn tick(&mut self, c: &mut impl Caller, screen: u64) {
        self.panel_turns(screen);
        if peek64(screen) == layout::ITEM_CHOICE_VTABLE {
            self.ldown = false;
            self.ldrag = false;
            self.item_choice();
            return;
        }
        host_sys::mouse::game_menu();
        let Some(p) = host_sys::mouse::game_pointer() else {
            // (outside the window or under the Insert menu: a release there is not seen, so no click on return)
            self.ldown = false;
            self.ldrag = false;
            return;
        };
        let (mut px, mut py, w, h, mut pressed, wheel) = (p.x, p.y, p.width, p.height, p.pressed, p.wheel);
        // (the cursor hidden while the pad is in use: the wheel only, no pointing)
        let hidden = p.hidden;
        let pause = peek64(screen) == layout::PAUSE_BODY_VTABLE;
        let (selected_page, ready_page) = if pause { carousel::mouse_selection(screen) } else { (None, None) };
        let ready_id = if pause_registered::custom_controls_active() { None } else { ready_page };
        let scope = if pause { HitScope::Pause(ready_id) } else { HitScope::Screen };
        let scale = (3840.0 / w as f32).max(2160.0 / h as f32);
        [self.hit.x, self.hit.y] = if pause && pause_pages::template_visible() {
            pause_pages::Canvas::current(w as f32, h as f32).point(px as f32, py as f32)
        } else {
            [(px - w / 2) as f32 * scale, (h / 2 - py) as f32 * scale]
        };
        self.hit.hit = 0;
        let mut moved = !hidden && (px != self.last_x || py != self.last_y);
        if !hidden {
            self.last_x = px;
            self.last_y = py;
        }
        // The panel's pages: the left button dragged pans the map and the tapestry (the left stick, against the drag:
        // the picture follows the mouse) and turns Key Items' stone (the right stick, with the drag); pressed and let
        // go without a drag it is a click, at its release. The middle button is Y on the map (the world map and back).
        let page = panel_page(screen);
        // (a mod page over the Map: the hidden map takes no drag, middle button or wheel; the page has the mouse)
        let over_map = pause_pages::panel_page_shown();
        let (map, keys) = (page == 2 && !over_map, page == 0);
        // The pause menu's Items page: the chosen item's model at the right, turned left and right by the right stick:
        // a drag there turns it, off the buttons; the page's slots at the left (to x about 100), the tabs above (y
        // 900), the prompts below (-960).
        let model_page = ready_id.map(pause_pages::stock_page).filter(|page| page.has_model_drag());
        let item_model = model_page.is_some();
        if pause && ready_page.is_none() {
            self.ldown = false;
            self.ldrag = false;
        }
        if (page >= 0 && !over_map) || item_model {
            let held = host_sys::mouse::left_held();
            let was_down = self.ldown;
            let mut grab = !item_model;
            let (hx, hy) = (self.hit.x, self.hit.y);
            if pressed & MOUSE_LEFT != 0 && !self.ldown && model_page.is_some_and(|page| page.drags_model(hx, hy)) {
                hit_test(screen, &mut self.hit, scope);
                grab = self.hit.hit == 0;
            }
            if pressed & MOUSE_LEFT != 0 && !self.ldown && grab {
                self.ldown = true;
                self.ldrag = false;
                (self.lx0, self.llx, self.ly0, self.lly) = (px, px, py, py);
            }
            if self.ldown {
                // (a click is at the release)
                pressed &= !MOUSE_LEFT;
            }
            if self.ldown && held {
                if !self.ldrag && ((px - self.lx0).abs() > 6 || (py - self.ly0).abs() > 6) {
                    self.ldrag = true;
                    if trace() {
                        host_sys::log::info(&format!("menu: drag from ({}, {})", self.lx0, self.ly0));
                    }
                }
                if self.ldrag && (px != self.llx || py != self.lly) {
                    // (against the drag: the picture follows the mouse)
                    let (dx, dy) = (px - self.llx, py - self.lly);
                    if keys {
                        host_sys::input::drag(dx, -dy, true);
                    } else if item_model {
                        // (left and right only)
                        host_sys::input::drag(dx, 0, true);
                    } else {
                        host_sys::input::drag(-dx, dy, false);
                    }
                    let now = host_sys::time::now_ns();
                    if trace() && now - self.drag_logged > 250_000_000 {
                        self.drag_logged = now;
                        host_sys::log::info(&format!("menu: drag: {dx}, {dy} pixels"));
                    }
                }
                self.llx = px;
                self.lly = py;
            } else if self.ldown && was_down {
                if !self.ldrag {
                    // (a click: where it was pressed)
                    pressed |= MOUSE_LEFT;
                    px = self.lx0;
                    py = self.ly0;
                    self.hit.x = (px - w / 2) as f32 * scale;
                    self.hit.y = (h / 2 - py) as f32 * scale;
                }
                if trace() {
                    let what = if self.ldrag { "the drag's end" } else { "a click" };
                    host_sys::log::info(&format!("menu: left button up: {what}"));
                }
                self.ldown = false;
            }
            if map && pressed & MOUSE_MIDDLE != 0 {
                host_sys::input::tap("0:Y/80");
            }
            if self.ldown {
                // (no hover while dragging)
                moved = false;
            }
        }
        // The wheel: the pause menu's pages (L, R), and the panel's on Key Items (nothing else takes the wheel there) or
        // over its tab bar (y 900 up, on every page). Elsewhere it scrolls a list: the focus to the row shown last that
        // way (the lowest for down), then the pad's down (up) a notch each, which moves the list on by a row as at its
        // end; then the focus back to the row the mouse is over.
        let now = host_sys::time::now_ns();
        // A wheel notch in the overflow area moves the tabs without turning to another page.
        let strip_scroll = wheel != 0 && pause && !hidden && pause_header::scroll(self.hit.x, self.hit.y, wheel);
        if wheel != 0 && !strip_scroll {
            let mut taps = String::new();
            let k = wheel.unsigned_abs();
            // (the wheel scrolls a list, or turns the pages)
            let (mut list, mut pan_off) = (!keys, keys);
            let on_tabs = !hidden && self.hit.y > layout::TAB_BAR_FROM_Y && self.hit.y < 1080.0;
            let panel_turn = page >= 0 && (keys || on_tabs);
            if panel_turn {
                self.panel_wheel(page, wheel, now);
                list = false;
                pan_off = true;
            } else if map && crate::map::cursor_shown() {
                // (the built-in map cursor shown: the wheel is its own, the floors (`map::cursor_input`, fed by the UI
                //  over the map); the pad's taps here and the stick held for the zoom moved its ring, #4048)
                list = false;
                pan_off = true;
            }
            // The Map page, anywhere: a dungeon's floors (the pad's up and down, a notch each) and the world map's
            // zoom (the right stick, below): each view takes its own and lets the other be. The view shown is not
            // known.
            if map && !pan_off {
                let dir = if wheel > 0 { "UP" } else { "DOWN" };
                for i in 0..k.min(4) {
                    let comma = if taps.is_empty() { "" } else { "," };
                    taps.push_str(&format!("{comma}{:.2}:{dir}/75", f64::from(i) * 0.25));
                }
                if trace() {
                    host_sys::log::info(&format!("menu: map wheel {wheel}: the floors ({dir}) and the zoom"));
                }
                list = false;
            }
            if (map || page == 1) && !pan_off {
                // (off the list, or no row of it focused: the world map's, the tapestry's: the zoom. Threads of Time:
                // its list focused, the wheel scrolls it wherever the mouse is; the map: the list's rows under the
                // mouse scroll it, else the zoom)
                let mut focused = false;
                each_entry(screen, 400, |b| focused = focused || focused_shown(b));
                if focused && page != 1 {
                    hit_test(screen, &mut self.hit, scope);
                }
                if !focused || (page != 1 && self.hit.hit == 0) {
                    let ms = 120 * k.min(6) as i32;
                    host_sys::input::stick(0, 0, 0, if wheel > 0 { 32767 } else { -32767 }, ms);
                    list = false;
                    if trace() {
                        let way = if wheel > 0 { "up" } else { "down" };
                        host_sys::log::info(&format!(
                            "menu: map wheel {wheel}: the zoom (right stick {way} for {ms} ms)"
                        ));
                    }
                }
                self.hit.hit = 0;
            }
            if list && !pause {
                self.wheel_list(c, screen, wheel, now);
                list = false;
            }
            let mut i = 0;
            while list && i < k && i < 6 {
                let comma = if taps.is_empty() { "" } else { "," };
                let dir = match (pause, wheel > 0) {
                    (true, true) => "L",
                    (true, false) => "R",
                    (false, true) => "UP",
                    (false, false) => "DOWN",
                };
                taps.push_str(&format!("{comma}{:.2}:{dir}/60", f64::from(i) * 0.12));
                i += 1;
            }
            if !taps.is_empty() {
                host_sys::input::tap(&taps);
            }
        }
        // (the list has moved under the mouse: the row the wheel gave the focus is in view, as the list scrolls at its
        // own pace; at most 1.2 s on. Taken back sooner, the scroll stopped short of it)
        if self.refocus_ns != 0 && self.scroll_row != 0 {
            let cy = button_rect(self.scroll_row).map_or(0.0, |r| r.cy());
            if cy >= self.scroll_lo && cy <= self.scroll_hi {
                self.refocus_ns = now;
            }
        }
        if self.refocus_ns != 0 && now >= self.refocus_ns {
            self.refocus_ns = 0;
            self.scroll_row = 0;
            moved = true;
            self.asked = 0;
        }
        if moved || pressed & MOUSE_LEFT != 0 {
            hit_test(screen, &mut self.hit, scope);
        } else {
            self.hit.hit = 0;
        }
        // hover: the focus to the button under the mouse, only as it moves (the pad keeps the focus it moved)
        let mut just = false;
        let hit = self.hit.hit;
        let state = if hit != 0 { layout::BUTTON_STATE.read(hit).unwrap_or(0) } else { 0 };
        if hit != 0 && hit != self.focused_button && hit != self.asked && state == 0 {
            self.asked = hit;
            just = true;
            let r = self.set_focus(c, screen, hit);
            if trace() {
                host_sys::log::info(&format!(
                    "menu: mouse ({:.0}, {:.0}): the focus to {} ({r}) on screen {}",
                    f64::from(self.hit.x),
                    f64::from(self.hit.y),
                    text_at(layout::PANE_NAME.read(hit).unwrap_or(0), 64),
                    hex(screen)
                ));
            }
        }
        // A caption chooses a destination. The L and R prompts take the ordinary native step.
        let tab_now = if pause { pause_registered::turn_time(now) } else { now };
        if pause && pressed & MOUSE_LEFT != 0 && self.hit.hit == 0 {
            let tab = tab_at(self.hit.x, self.hit.y);
            match tab {
                Some(PauseTab::Left) => host_sys::input::tap("0:L/120"),
                Some(PauseTab::Right) => host_sys::input::tap("0:R/120"),
                Some(tab @ (PauseTab::Custom(_) | PauseTab::Page(_)))
                    if pause_registered::choose(screen, tab, tab_now) => {}
                Some(PauseTab::Page(id)) if selected_page.is_some_and(|current| current != id) => {
                    pause_registered::queue_stock_click(screen, id, tab_now);
                }
                _ => {}
            }
            if trace()
                && let Some(tab) = tab
            {
                host_sys::log::info(&format!(
                    "menu: mouse ({:.0}, {:.0}): tab {tab:?} from page {:?}",
                    f64::from(self.hit.x),
                    f64::from(self.hit.y),
                    selected_page
                ));
            }
        }
        let current =
            if pause { selected_page.map(TabTarget::Pause) } else { (page >= 0).then_some(TabTarget::Panel(page)) };
        self.turn_tabs(screen, current, tab_now);
        if keys {
            self.key_items(c, screen, &mut pressed, moved, now);
        }
        if page >= 0 && pressed & MOUSE_LEFT != 0 && self.hit.hit == 0 {
            // (with mod tabs after the Map, the row is the header's, drawn in the pause canvas: its point there)
            let row = pause_header::panel_row()
                .then(|| pause_pages::Canvas::current(w as f32, h as f32).point(px as f32, py as f32));
            self.panel_click(page, map, row, now);
        }
        // A prompt at the bottom right, off the buttons: a guide the overlays' fills noted taps its key (Back's B,
        // a mod's X ...); else the "Back" prompt's fixed box (B), on every screen with one (the title's load list, the
        // pause menu, the map).
        if pressed & MOUSE_LEFT != 0 && self.hit.hit == 0 {
            let (x, y) = (self.hit.x, self.hit.y);
            // A registered page's Back button owns its entire painted area, even on an
            // ultrawide menu where the stock fallback would leave an extra hit box.
            let back = if pause { pause_pages::footer::back_hit(x, y) } else { None };
            let prompt = if back.is_none() { prompt_at(x, y, pause || page >= 0) } else { None };
            let tap = match prompt.and_then(guide_tap) {
                Some(tap) => Some(tap),
                None if back.unwrap_or_else(|| on_back_prompt(x, if pause { y } else { back_box_y(y) })) => {
                    Some(BACK_TAP)
                }
                None => None,
            };
            if trace() {
                host_sys::log::info(&format!(
                    "menu: a click off the buttons ({:.0}, {:.0}; window {w}x{h}): the prompt {prompt:?}, custom Back {back:?}",
                    f64::from(x),
                    f64::from(y)
                ));
            }
            if let Some(tap) = tap {
                host_sys::input::tap(tap);
                if trace() {
                    host_sys::log::info(&format!(
                        "menu: a prompt clicked ({:.0}, {:.0}): {tap}",
                        f64::from(x),
                        f64::from(y)
                    ));
                }
            }
        }
        // a click: the button under it decided (A: after the focus has landed, at the next update, when it moved
        // it), the right button back (B)
        if pressed & MOUSE_LEFT != 0 && self.hit.hit != 0 {
            host_sys::input::tap(if just || self.hit.hit == self.asked { "0.05:A/80" } else { "0:A/80" });
        }
        if pressed & MOUSE_RIGHT != 0 {
            host_sys::input::tap(BACK_TAP);
        }
    }

    /// The wheel over a list off the pause menu. A list's rows in their order down the screen. The wheel's target is
    /// the row the pad's down would bring in from the lowest row shown (up: the highest), a notch each: the first rows
    /// off the screen that way. Given the focus, the list scrolls it in, without the pad's sound; the focus goes back
    /// to the row under the mouse once the list has moved. With no row off the screen that way (a short list, or a
    /// list's end) the focus steps from the focused row to the next, and stays.
    fn wheel_list(&mut self, c: &mut impl Caller, screen: u64, wheel: i32, now: i64) {
        hit_test(screen, &mut self.hit, HitScope::Screen);
        let n_rows = self.hit.n;
        let mut order = [0usize; 128];
        for i in 0..n_rows {
            let mut j = i;
            let cy = self.hit.rect[i].cy();
            while j > 0 && self.hit.rect[order[j - 1]].cy() < cy {
                order[j] = order[j - 1];
                j -= 1;
            }
            order[j] = i;
        }
        let at_focus = (0..n_rows)
            .find(|&j| layout::BUTTON_STATE.read(self.hit.button[order[j]]).unwrap_or(0) != 0)
            .map_or(-1, |j| j as i32);
        let k = wheel.unsigned_abs().min(3) as i32;
        let step = if wheel < 0 { 1 } else { -1 };
        let want = k * step;
        // (the rows in view: the screen's height, or Threads of Time's list frame, y -756 to 594 (from the page as
        // shown): the game takes a row as shown once its centre is in it, and scrolls a focused row only that far)
        let threads = peek64(screen) == layout::THREADS_VTABLE;
        let (view_lo, view_hi) = if threads { (-760.0f32, 598.0f32) } else { (-1080.0, 1080.0) };
        let (mut first, mut last) = (-1i32, -1i32);
        for (j, &row) in order[..n_rows].iter().enumerate() {
            let cy = self.hit.rect[row].cy();
            if cy >= view_lo && cy <= view_hi {
                last = j as i32;
                if first < 0 {
                    first = j as i32;
                }
            }
        }
        let n = n_rows as i32;
        let to = if first >= 0 && step > 0 && last + 1 < n {
            (last + want).min(n - 1)
        } else if first >= 0 && step < 0 && first > 0 {
            (first + want).max(0)
        } else if at_focus >= 0 {
            (at_focus + want).clamp(0, n - 1)
        } else {
            -1
        };
        if to >= 0 && to != at_focus {
            let row = order[to as usize];
            let (button, cy) = (self.hit.button[row], self.hit.rect[row].cy());
            self.set_focus(c, screen, button);
            let out_of_view = cy < view_lo || cy > view_hi;
            if trace() {
                host_sys::log::info(&format!(
                    "menu: wheel {wheel}: the focus from row {at_focus} to {to} of {n} (y {:.0}){}",
                    f64::from(cy),
                    if out_of_view { ", out of view: the list moves" } else { "" }
                ));
            }
            if out_of_view {
                // (then the row under the mouse, once the list has brought it into view)
                self.refocus_ns = now + 1_200_000_000;
                self.scroll_row = button;
                self.scroll_lo = view_lo;
                self.scroll_hi = view_hi;
                self.asked = 0;
            } else {
                // (the hover leaves it be until the mouse moves on)
                self.asked = button;
            }
        }
        self.hit.hit = 0;
    }

    /// Key Items: the stones and the medallions (not the framework's buttons). The item chosen is the page's own key
    /// of it, a string at the page's key buffer (an empty slot has its key too). The page moves its choice with the
    /// left stick on a 3 x 3 grid, and a press off the grid's edge leaves the page. With the medallions (an adult's
    /// page) the items sit in a ring round the stones; without (a child's) only the stones are shown, further apart.
    /// The key is the page's whole choice: so the mouse moved onto an item sets that item's key and calls the page's
    /// own refresh, silently; a click on an item is Details (A) for it, once it is the one chosen (given up after 2 s).
    fn key_items(&mut self, c: &mut impl Caller, screen: u64, pressed: &mut u32, moved: bool, now: i64) {
        if now - self.keys.keys_ns > 1_000_000_000 {
            // The page shown anew: the layout from the items' panes, found as the page finds them to place its glow;
            // the Emerald's x tells them apart (a child's wider row: about -680, the ring's -430). The panes'
            // positions are their parent's, about 200 below the items as drawn: the hit boxes stay those measured.
            let (found, px, py) = item_panes(c, screen);
            self.keys.adult = found & (1 << 3) != 0 && px[3] > -540.0;
            if trace() {
                let shown = if self.keys.adult { "the ring" } else { "the stones' row" };
                let mut line = format!("menu: Key Items' panes ({shown}):");
                for (i, item) in KEY_ITEMS.iter().enumerate() {
                    if line.len() >= 560 {
                        break;
                    }
                    if found & (1 << i) != 0 {
                        line.push_str(&format!(" {} {:.0},{:.0}", &item.key[5..], f64::from(px[i]), f64::from(py[i])));
                    } else {
                        line.push_str(&format!(" {} -", &item.key[5..]));
                    }
                }
                host_sys::log::info(&line);
            }
        }
        self.keys.keys_ns = now;
        let mut key = [0u8; 40];
        let p = peek64(screen.wrapping_add(layout::KEYS_BUFFER));
        if p == 0 || !mem::read_bytes(p, 0, &mut key[..39]) {
            key = [0; 40];
        }
        let end = key.iter().position(|&b| b == 0).unwrap_or(39);
        let key = String::from_utf8_lossy(&key[..end]).into_owned();
        let at = KEY_ITEMS.iter().rposition(|i| i.key == key).map_or(-1, |i| i as i32);
        if at >= 0 && KEY_ITEMS[at as usize].row != 1 {
            self.keys.adult = true;
        }
        let mut want = -1i32;
        let mut best = 0f32;
        for (i, item) in KEY_ITEMS.iter().enumerate() {
            if !self.keys.adult && item.row != 1 {
                // (a child's page: the stones alone)
                continue;
            }
            let ix = if self.keys.adult || item.cx == 0.0 { item.x } else { item.cx };
            let r = if self.keys.adult { 190.0f32 } else { 240.0 };
            let (dx, dy) = (self.hit.x - ix, self.hit.y - item.y);
            let d = dx * dx + dy * dy;
            if d < r * r && (want < 0 || d < best) {
                want = i as i32;
                best = d;
            }
        }
        if *pressed & MOUSE_LEFT != 0 && want >= 0 {
            self.keys.click_item = want;
            self.keys.click_ns = now;
            // (a click on an item is this, not the tabs' or the prompts')
            *pressed &= !MOUSE_LEFT;
        }
        if self.keys.click_item >= 0 && now - self.keys.click_ns > 2_000_000_000 {
            self.keys.click_item = -1;
        }
        if self.keys.click_item >= 0 && at == self.keys.click_item {
            host_sys::input::tap("0:A/75");
            if trace() {
                host_sys::log::info(&format!("menu: Key Items: {key} clicked: A"));
            }
            self.keys.click_item = -1;
        }
        // (the mouse moved onto an item, or clicked one: the stick may move the choice away while the mouse rests)
        let to = if self.keys.click_item >= 0 {
            self.keys.click_item
        } else if moved && !self.ldown {
            want
        } else {
            -1
        };
        if to >= 0 && at >= 0 && to != at {
            let item = KEY_ITEMS[to as usize].key;
            let r = set_item_key(c, screen, item);
            if trace() {
                let not = if r { "" } else { "(not now)" };
                host_sys::log::info(&format!("menu: Key Items: {key} chosen, the mouse over {item}: set {not}"));
            }
        }
    }

    /// A click on one of the panel's tabs (0 to 2, [`TAB_L`], [`TAB_R`], -1 none) from `page`: another tab is a turn
    /// toward it, which replaces one waiting; the tab shown already leaves none waiting.
    fn panel_tab(&mut self, tab: i32, page: i32, now: i64, tap: &mut String) {
        match tab {
            TAB_L => tap.push_str("0:L/75"),
            TAB_R => tap.push_str("0:R/75"),
            to if to >= 0 && to != page => {
                self.panel_turn = Some(PanelTurn { target: to, from: None, started_ns: now });
            }
            to if to >= 0 => self.panel_turn = None,
            _ => {}
        }
    }

    /// A click on the panel's pages off the buttons (in the layout's units, from its screens as shown): the prompts at
    /// the bottom right ("World Map" / "Current Location" with Y, "Back" with B) and the panel's tab bar (Key Items,
    /// Threads of Time, Map; L and R): the map's screen has the mouse while the Map page is shown, so a tab is that many
    /// pages from it.
    fn panel_click(&mut self, page: i32, map: bool, row: Option<[f32; 2]>, now: i64) {
        let (x, y) = (self.hit.x, self.hit.y);
        let mut tap = String::new();
        // (the header's row with mod tabs after the Map: its tabs where it drew them, tested in its own canvas)
        let header_tab = row.and_then(|[x, y]| pause_header::hit(x, y)).map(|hit| match hit {
            PauseTab::Left => TAB_L,
            PauseTab::Right => TAB_R,
            PauseTab::Page(id) => {
                pause_registered::panel_click(None);
                pause_pages::STOCK_PAGES.iter().position(|p| p.id == id).map_or(-1, |i| i as i32)
            }
            PauseTab::Custom(key) => {
                pause_registered::panel_click(Some(key));
                2
            }
        });
        if let Some(tab) = header_tab {
            self.panel_tab(tab, page, now, &mut tap);
        } else if y > -1080.0 && y < -960.0 {
            // (the Y prompt: World Map / Current Location, See Tapestry)
            if page >= 1 && (page == 1 || map) && x > 1040.0 && x < 1570.0 {
                tap.push_str("0:Y/75");
            }
        } else if map && x > 1400.0 && x < 1880.0 && y > -960.0 && y < -560.0 {
            // (an area's map, not a dungeon's: its World Map picture and prompt above Back)
            tap.push_str("0:Y/75");
        } else if map && x > -1850.0 && x < -1200.0 && y < 700.0 && y > -1000.0 {
            // A dungeon's floors (not the framework's buttons): the rows 142 apart, the list centred at y -119 (from
            // the screens as shown: Lord Jabu-Jabu's 3 floors' top row at y 23; the Water Temple's 4 sit half a row
            // higher): the floor of the row clicked, and the pad's up or down as many times as it is from the floor
            // chosen. A row past the last floor is the last.
            if let Some((cur, top, bottom)) = map_floors() {
                let top_y = -119.0 + (top - bottom) as f32 * 71.0;
                #[allow(clippy::cast_possible_truncation, reason = "a row of a dozen at most")]
                let row = (((top_y - y) / 142.0 + 0.5) as i32).max(0);
                let want = (top - row).max(bottom);
                let steps = want - cur;
                let dir = if steps > 0 { "UP" } else { "DOWN" };
                for i in 0..steps.abs() {
                    if tap.len() >= 256 - 16 {
                        break;
                    }
                    let comma = if tap.is_empty() { "" } else { "," };
                    tap.push_str(&format!("{comma}{:.2}:{dir}/60", f64::from(i) * 0.15));
                }
                if trace() {
                    host_sys::log::info(&format!(
                        "menu: map floors {bottom}..{top}, floor {cur}; row {row} clicked: floor {want}"
                    ));
                }
            }
        } else if row.is_none() && y > layout::TAB_BAR_FROM_Y && y < 1080.0 {
            // (the tabs: Key Items, Threads of Time, Map; L and R. Another tab: L to the left, R to the right, stepped
            // toward it in the tick)
            self.panel_tab(panel_tab_at(x), page, now, &mut tap);
        }
        if !tap.is_empty() {
            host_sys::input::tap(&tap);
        }
        if trace() {
            let what = if tap.is_empty() { "-" } else { &tap };
            host_sys::log::info(&format!(
                "menu: panel page {page} click ({:.0}, {:.0}): {what}",
                f64::from(x),
                f64::from(y)
            ));
        }
    }
}

/// The mouse's state.
static MOUSE: Mutex<Mouse> = Mutex::new(Mouse::new());
/// A focus change the hook could not hand over at once (the mouse taken, by an update on another thread or by the
/// mouse's own call into the game): the latest only, for the mouse to take. Held only to copy these words.
static PENDING: Mutex<Option<(u64, u64, u64)>> = Mutex::new(None);

/// The pause menu's handler of a pane getting the focus (`hos_game_menu_focus`): the screen, the pane and the
/// caller's return address, before the handler runs.
pub fn focus(screen: u64, pane: u64, lr: u64) {
    if let Some(page) = pause_page(pane)
        && carousel::initial_focus(screen, page.id)
    {
        pause_header::focus(screen, page.id);
    }
    if !MOUSE_MENUS {
        // (every menu screen's pane-focus hook runs elsewhere too, without the mouse menus)
        host_sys::input::clear_toggles();
        return;
    }
    let mine = match MOUSE.try_lock() {
        Ok(g) => Some(g),
        Err(TryLockError::Poisoned(p)) => Some(p.into_inner()),
        Err(TryLockError::WouldBlock) => None,
    };
    // (a newer one than any kept)
    *lock(&PENDING) = mine.is_none().then_some((screen, pane, lr));
    if let Some(mut m) = mine {
        m.focused(screen, pane, lr);
    }
}

/// The mouse for the screen in front: one update at a time (an update that finds it taken passes).
fn mouse_tick(c: &mut impl Caller, screen: u64) {
    let mut m = match MOUSE.try_lock() {
        Ok(g) => g,
        Err(TryLockError::Poisoned(p)) => p.into_inner(),
        Err(TryLockError::WouldBlock) => return,
    };
    m.take_pending();
    m.tick(c, screen);
}

/// One screen f_802f1380 runs for (the HUD's, the menus', the title's: each frame each).
#[derive(Debug, Clone, Copy)]
struct Seen {
    screen: u64,
    vt: u64,
    first_ns: i64,
    seen_ns: i64,
    lost_ns: i64,
    focus: bool,
    running: bool,
    n: u32,
}

impl Seen {
    const EMPTY: Self =
        Self { screen: 0, vt: 0, first_ns: 0, seen_ns: 0, lost_ns: 0, focus: false, running: false, n: 0 };
}

/// The screens seen, and which held the mouse.
#[derive(Debug)]
struct Screens {
    seen: [Seen; 24],
    front_was: u64,
    none_since: i64,
}

static SCREENS: Mutex<Screens> = Mutex::new(Screens { seen: [Seen::EMPTY; 24], front_was: 0, none_since: 0 });

/// Whether a foreground native screen is covering the pause body.
#[must_use]
pub fn pause_page_covered() -> bool {
    let screens = lock(&SCREENS);
    let now = host_sys::time::now_ns();
    screens.seen.iter().any(|s| {
        s.screen != 0
            && s.screen == screens.front_was
            && s.running
            && now - s.seen_ns < 100_000_000
            && !matches!(s.vt, layout::PAUSE_BODY_VTABLE | layout::PAUSE_OVERLAY_VTABLE)
    })
}

/// The manual Save confirmation owns the game's prepared caption until the screen is unloaded.
/// An autosave in the meantime would replace that caption, including its manual-save marker.
/// None while the loaded screen directory cannot be read.
pub(crate) fn manual_save_confirmation() -> Option<bool> {
    // The directory and screens can be released on another guest thread.
    let ptr = |base, offset| mem::copy::<u64>(base, offset).filter(|&p| p != 0 && p.is_multiple_of(8));
    let holder = ptr(crate::locations::Location::saves_screenMgrRef.addr(), 0)?;
    let manager = ptr(holder, 0)?;
    let count = layout::SCREEN_MGR_COUNT.copy(manager).filter(|&n| n <= 256)?;
    if count == 0 {
        return Some(false);
    }
    let screens = ptr(manager, layout::SCREEN_MGR_SCREENS.offset())?;
    for i in 0..u64::from(count) {
        let screen = mem::copy::<u64>(screens, 8 * i)?;
        if screen != 0
            && mem::copy::<u64>(screen, 0)? == layout::SAVE_CONFIRM_VTABLE
            && layout::SAVE_CONFIRM_MODE.copy(screen)? == 0
        {
            return Some(true);
        }
    }
    Some(false)
}

impl Screens {
    /// The screen's place, or the place of the one gone longest, made anew for it.
    fn place(&mut self, screen: u64, now: i64) -> usize {
        let mut free = 0;
        for (i, s) in self.seen.iter().enumerate() {
            if s.screen == screen {
                return i;
            }
            if i == 0 || s.seen_ns < self.seen[free].seen_ns {
                free = i;
            }
        }
        let vt = peek64(screen);
        self.seen[free] = Seen { screen, first_ns: now, vt, ..Seen::EMPTY };
        if vt == layout::HUD_SCREEN_VTABLE {
            HUD_SCREEN.store(screen, Ordering::Relaxed);
        }
        if trace() {
            let ctl = layout::SCREEN_CONTROLLER.read(screen).unwrap_or(0);
            let mgr = layout::CONTROLLER_FOCUS.read(ctl).unwrap_or(0);
            let pause = if screen == pause_screen() { " (the pause menu)" } else { "" };
            host_sys::log::info(&format!(
                "menu: a screen: {} (vtable {}) entries {}, focus manager {}{pause}",
                hex(screen),
                hex(vt),
                each_entry(screen, 400, |_| {}),
                hex(mgr)
            ));
        }
        free
    }

    /// Tracks the screen's update; whether the mouse is for it, whether the menus have closed, and whether the panel is
    /// in front.
    /// `pointing`: the platform's menus point with the mouse (Windows): the Map page is told to the pointing too
    /// (`MAP_PAGE`).
    fn update(&mut self, screen: u64, now: i64, pointing: bool) -> (bool, bool, bool) {
        let me = self.place(screen, now);
        if !self.seen[me].running {
            self.seen[me].running = true;
            if trace() {
                host_sys::log::info(&format!("menu: screen {} (vtable {}) runs", hex(screen), hex(peek64(screen))));
            }
        }
        self.seen[me].seen_ns = now;
        // (a screen with no update for 200 ms has stopped)
        for s in &mut self.seen {
            if s.running && now - s.seen_ns > 200_000_000 {
                s.running = false;
                if trace() {
                    host_sys::log::info(&format!("menu: screen {} stopped", hex(s.screen)));
                }
            }
        }
        // (whether a screen has a focused button is looked at 10 times a second: each look reads its list)
        let n = self.seen[me].n;
        self.seen[me].n = n.wrapping_add(1);
        if n.is_multiple_of(6) {
            let had = self.seen[me].focus;
            let ctl = layout::SCREEN_CONTROLLER.read(screen).unwrap_or(0);
            let mut focus = false;
            if layout::CONTROLLER_FOCUS.read(ctl).unwrap_or(0) != 0 {
                each_entry(screen, 400, |b| focus = focus || focused_shown(b));
            }
            self.seen[me].focus = focus;
            if had && !focus {
                self.seen[me].lost_ns = now;
            }
            if trace() && focus != had {
                let has = if focus { "has" } else { "no longer has" };
                host_sys::log::info(&format!(
                    "menu: screen {} {has} a focused button ({} frames in)",
                    hex(screen),
                    self.seen[me].n
                ));
            }
        }
        // (the Map page: the panel's frame running alone. It shows no focused button, so it is in front by this alone,
        // on every platform: without it the menus would seem closed on it where the menus don't point (Linux), and the
        // camera would take the mouse back. `MAP_PAGE`, for the pointing's wheel and turns, is told only where they run)
        let running = self.seen.iter().filter(|s| s.screen != 0 && s.running);
        let (mut frame, mut other) = (false, false);
        for s in running {
            frame |= s.vt == layout::PANEL_FRAME_VTABLE;
            other |= s.vt == layout::KEY_ITEMS_VTABLE || s.vt == layout::THREADS_VTABLE || s.screen == pause_screen();
        }
        let map = frame && !other;
        if pointing && MAP_PAGE.swap(map, Ordering::Relaxed) != map && trace() {
            host_sys::log::info(&format!("menu: the panel's Map page {}", if map { "shown" } else { "gone" }));
        }
        // The mouse is for the one in front: of those that ran in the last 100 ms with a focused button shown (or one
        // gone for under 0.5 s: the map's list loses it for 6 to 24 frames as it moves; the panel's pages and the item
        // carousel, which show none, whenever they run), the one that came last (a dialog over the menu that opened it).
        let mut front: Option<usize> = None;
        for (i, s) in self.seen.iter().enumerate() {
            let takes = s.focus
                || now - s.lost_ns < 500_000_000
                || panel_page_vt(s.vt) >= 0
                || (map && s.vt == layout::PANEL_FRAME_VTABLE)
                || s.vt == layout::ITEM_CHOICE_VTABLE;
            if s.screen != 0
                && takes
                && s.running
                && now - s.seen_ns < 100_000_000
                && front.is_none_or(|f| s.first_ns > self.seen[f].first_ns)
            {
                front = Some(i);
            }
        }
        let front_screen = front.map_or(0, |f| self.seen[f].screen);
        if trace() && front.is_some() && front_screen != self.front_was {
            host_sys::log::info(&format!("menu: the mouse is for screen {}", hex(front_screen)));
        }
        self.front_was = front_screen;
        // (no screen has held the mouse for 50 ms of frames, the HUD's among them in play: the game's menus have
        // closed, and the window gives the camera its mouse back now, not after the host's 300 ms)
        let gone = front.is_none() && self.none_since != 0 && now - self.none_since > 50_000_000;
        self.none_since = if front.is_some() {
            0
        } else if self.none_since != 0 {
            self.none_since
        } else {
            now
        };
        (front == Some(me), gone, front.is_some_and(|f| panel_page_vt(self.seen[f].vt) >= 0))
    }

    /// The screen in front is the item carousel (L or R held in play), by its vtable as read when it came.
    fn front_is_item_choice(&self) -> bool {
        self.seen.iter().any(|s| s.screen != 0 && s.screen == self.front_was && s.vt == layout::ITEM_CHOICE_VTABLE)
    }
}

/// The Minus menu's Map hidden under a mod page from the update that shows the page, and back from the one that leaves
/// it: the HUD, whose screen it is, can have had its own before the overlay's. After the header, which can refuse a page.
fn map_under_page() {
    let hud = HUD_SCREEN.load(Ordering::Relaxed);
    if hud != 0 && peek64(hud) == layout::HUD_SCREEN_VTABLE {
        pause_pages::panel_map(hud);
    }
}

/// Track each menu screen and give the pointer to the one in front. A recording
/// supplies its own choices, validated against the current screen and registry.
pub fn tick(c: &mut impl Caller, screen: u64) {
    if screen == 0 {
        return;
    }
    let vt = peek64(screen);
    note_screen(vt);
    if vt == layout::PANEL_FRAME_VTABLE {
        PANEL_FRAME.store(screen, Ordering::Relaxed);
        PANEL_FRAME_NS.store(host_sys::time::now_ns(), Ordering::Relaxed);
    }
    // (before the mouse menus' gate: the mouse's motion turns the item carousel on every platform, host/nn_hid.c)
    let now = host_sys::time::now_ns();
    let pause = vt == layout::PAUSE_BODY_VTABLE;
    let tab_now = if pause { pause_registered::turn_time(now) } else { now };
    if pause {
        carousel::update(screen, tab_now);
    }
    // (before the header, which draws the row of the menu this says is open: else it is the last menu's a frame longer)
    if vt == layout::PAUSE_OVERLAY_VTABLE {
        // (the Minus menu's panel and the pause menu share the overlay: the pause menu's body tells them apart)
        // (and its page field: the panel's values are none of the pause menu's, even while its body stalls or closes)
        static OWNER: LazyLock<Mutex<pause_registered::OverlayOwner>> = LazyLock::new(Mutex::default);
        let page = mem::read::<u32>(screen, PANEL_PAGE_FIELD);
        let (up, coming) = (pause_header::pause_body_up(), pause_header::pause_body_coming());
        let panel = lock(&OWNER).panel(page, up, coming, now);
        if trace() {
            static LAST: std::sync::Mutex<(Option<u32>, Option<u32>)> = std::sync::Mutex::new((None, None));
            let state = (mem::read::<u32>(screen, PANEL_PAGE_FIELD), panel);
            let mut last = lock(&LAST);
            if *last != state {
                *last = state;
                host_sys::log::info(&format!("menu: overlay page {:?}, the Minus menu's {:?}", state.0, state.1));
            }
        }
        pause_registered::panel_update(panel, now);
    }
    pause_header::update(c, screen, vt, now);
    if vt == layout::PAUSE_OVERLAY_VTABLE {
        map_under_page();
    }
    if vt == layout::HUD_SCREEN_VTABLE {
        pause_pages::panel_map(screen);
        pause_header::rest(now);
    }
    if vt == layout::PAUSE_OVERLAY_VTABLE {
        pause_pages::footer::update(c, screen);
    }
    if vt == layout::ITEM_CHOICE_VTABLE {
        host_sys::mouse::item_choice_shown();
    }
    let playing = (MOUSE_MENUS || pause) && host_sys::movie::playing();
    let mut screens = lock(&SCREENS);
    let previous = screens.front_was;
    let (mine, gone, panel) = screens.update(screen, now, MOUSE_MENUS);
    let changed = screens.front_was != previous && screens.front_was != 0;
    // On Linux a foreground menu releases the camera's pointer for mod windows.
    // The item carousel held open in play keeps the camera's pointer.
    let free_pointer = !MOUSE_MENUS && mine && !screens.front_is_item_choice();
    drop(screens);
    // Drop SCREENS before taking the registry. A controller read takes them in the other order.
    if changed && pause_page_covered() {
        pause_registered::cover_input();
    }
    if free_pointer {
        host_sys::mouse::game_menu();
    }
    if MOUSE_MENUS && (!panel || playing) {
        PANEL_CANCEL.store(true, Ordering::Relaxed);
    }
    if gone {
        host_sys::mouse::game_menu_gone();
    }
    // Both hosts record explicit tab choices from the hosted page and inspector.
    // Focus and item choices belong to native mouse handling on Windows.
    if playing {
        while let Some(choice) = host_sys::movie::menu_take(screen, pause) {
            let met = match &choice {
                MenuChoice::Focus(button) if MOUSE_MENUS => {
                    let mut has = false;
                    each_entry(screen, 400, |b| has = has || (b != 0 && b == *button));
                    has && focus_button(c, screen, *button) >= 0
                }
                MenuChoice::ItemKey(key) => match key.strip_prefix("tab:") {
                    Some(tab) => pause && pause_registered::replay_tab(screen, tab, tab_now),
                    None => MOUSE_MENUS && ITEM_KEYS.contains(&key.as_str()) && set_item_key(c, screen, key),
                },
                MenuChoice::Focus(_) => false,
            };
            host_sys::movie::menu_done(met);
        }
    } else if MOUSE_MENUS && mine {
        mouse_tick(c, screen);
    }
    if MOUSE_MENUS && screen == pause_screen() {
        TICKS.fetch_add(1, Ordering::Relaxed);
    }
}

/// Begin the pause menu's lifetime with the pause body.
pub(crate) fn pause_scene_started(screen: u64) {
    carousel::scene_started(screen);
    pause_registered::started(screen);
    pause_header::scene_started(screen);
}

/// Drop pause menu references to a screen being destroyed.
pub(crate) fn pause_scene_gone(screen: u64) {
    pause_registered::gone(screen);
    carousel::scene_gone(screen);
    pause_header::scene_gone(screen);
}

/// menu.focus (entry): the screen, the pane and the caller's return address, before the handler runs.
pub(crate) fn on_menu_focus(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    focus(g.x(layout::FOCUS_SCREEN_REG), g.x(layout::FOCUS_PANE_REG), g.lr());
    0
}

/// menu.update (entry): the screen, before its update runs.
pub(crate) fn on_menu_update(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let screen = g.x(layout::UPDATE_SCREEN_REG);
    crate::pause_buttons::on_update(g, screen);
    tick(g, screen);
    if trace() {
        trace_prompts();
    }
    0
}

/// This module's engine callbacks, by site (for `engine::install`).
pub(crate) const ENGINE_CALLBACKS: &[(&str, SiteFn)] = &[
    ("menu.focus", on_menu_focus),
    ("menu.update", on_menu_update),
    ("pausePages.turn", pause_navigation::on_turn),
    ("menu.guideSet", on_guide_set),
    ("menu.pauseGuideSet", on_guide_set),
];

#[cfg(test)]
mod tests {
    use super::*;
    use PageId::{Collection, Equipment, Items, System};
    use PauseTab::{Left, Page, Right};

    #[test]
    fn a_guide_s_key_taps_its_button_and_the_last_fill_wins() {
        assert_eq!(guide_tap(2), Some("0:B/80"));
        assert_eq!(guide_tap(3), Some("0:X/80"));
        assert_eq!(guide_tap(0), None, "no key");
        assert_eq!(guide_tap(19), None, "a stick's: not clicked");
        note_guide(0x1000, 0, 1, 0);
        note_guide(0x1000, 0, 3, 0);
        let keys = GUIDE_KEYS.lock().unwrap().clone();
        assert_eq!(keys.iter().filter(|e| (e.0, e.1) == (0x1000, 0)).count(), 1);
        assert!(keys.contains(&(0x1000, 0, 3, 0)));
    }

    #[test]
    fn the_map_under_a_mod_page_is_hidden_by_the_overlays_own_update() {
        use host_sys::fake::{self, write, write_u64};
        let _alone = (lock(&MENU_STATE), lock(&PAUSE_TESTS));
        const HUD: u64 = 0x5210_0000;
        const TABLE: u64 = HUD + 0x400;
        const RESOURCE: u64 = HUD + 0x800;
        const NAMES: u64 = HUD + 0xa00;
        const ROOT: u64 = HUD + 0xc00;
        fake::reset();
        fake::map(HUD, 0x2000);
        write_u64(HUD, layout::HUD_SCREEN_VTABLE);
        write_u64(HUD + layout::SCREEN_LAYOUT.offset(), HUD + 0x200);
        write_u64(HUD + 0x200 + layout::OVERLAY_TABLE.offset(), TABLE);
        write_u64(TABLE + layout::OVERLAY_RESOURCE.offset(), RESOURCE);
        write_u64(TABLE + layout::OVERLAY_PANES.offset(), ROOT);
        write(TABLE + layout::OVERLAY_PANE_COUNT.offset(), &1u16.to_le_bytes());
        write_u64(RESOURCE + layout::OVERLAY_NAME.offset(), NAMES + 0x40);
        write_u64(RESOURCE + layout::OVERLAY_PANE_NAMES.offset(), NAMES);
        write_u64(NAMES, NAMES + 0x80);
        write(NAMES + 0x40, b"MapMenu_00\0");
        write(NAMES + 0x80, b"RootPane\0");
        let visibility = ROOT + layout::OVERLAY_VISIBILITY.offset();
        let shown = || mem::read::<u8>(visibility, 0).unwrap() & 1 != 0;
        write(visibility, &[1]);
        HUD_SCREEN.store(HUD, Ordering::Relaxed);
        let placement = pause_registered::PagePlacement::AfterMap;
        assert!(pause_registered::add_page(150, "test", "over", "Over", 100.0, placement));
        pause_registered::panel_update(Some(3), host_sys::time::now_ns());
        map_under_page();
        assert!(shown(), "the Map's own page");
        // (the HUD updated already: the page comes with the overlay's update)
        pause_registered::panel_click(Some(150));
        map_under_page();
        assert!(!shown(), "hidden with no update of the HUD's");
        write(visibility, &[1]);
        map_under_page();
        assert!(!shown(), "the game showed it once more, opening on it");
        pause_registered::panel_click(None);
        map_under_page();
        assert!(shown(), "the Map again");
        // (a page the header refuses, its layout with no tab row: the Map is there in that same update)
        const OVERLAY: u64 = HUD + 0x1000;
        write_u64(OVERLAY, layout::PAUSE_OVERLAY_VTABLE);
        write_u64(OVERLAY + layout::SCREEN_LAYOUT.offset(), OVERLAY + 0x400);
        write_u64(OVERLAY + 0x400 + layout::OVERLAY_TABLE.offset(), OVERLAY + 0x600);
        write(OVERLAY + PANEL_PAGE_FIELD, &3u32.to_le_bytes());
        pause_registered::panel_update(Some(0), host_sys::time::now_ns());
        pause_registered::panel_row_ready(true);
        pause_registered::panel_click(Some(150));
        tick(&mut crate::call::OwnThread, OVERLAY);
        assert!(!pause_pages::panel_page_shown(), "refused");
        assert!(shown(), "not left hidden for the HUD's next update");
        HUD_SCREEN.store(0, Ordering::Relaxed);
        pause_registered::remove_page(150);
        pause_registered::panel_update(None, 0);
        fake::reset();
    }

    #[test]
    fn a_click_finds_the_shown_prompt_under_it_in_the_overlay_s_units() {
        let _alone = lock(&MENU_STATE);
        const OVERLAY: u64 = 0x5200_0000;
        const PANES: u64 = 0x5200_1000;
        const PANE: u64 = 0x5200_2000;
        host_sys::fake::reset();
        host_sys::fake::map(OVERLAY, 0x4000);
        let (count_at, panes_at) = layout::SYSTEM_OVERLAY_GUIDES;
        host_sys::fake::write_u64(OVERLAY, layout::SYSTEM_OVERLAY_VTABLE);
        host_sys::fake::write_u32(OVERLAY + count_at, 1);
        host_sys::fake::write_u64(OVERLAY + panes_at, PANES);
        host_sys::fake::write_u64(PANES, PANE);
        let f = |at: u64, v: f32| host_sys::fake::write_u32(PANE + at, v.to_bits());
        f(layout::BOX_MATRIX, 1.0);
        f(layout::BOX_MATRIX + 16, 1.0);
        f(layout::BOX_MATRIX + 36, 800.0);
        f(layout::BOX_MATRIX + 40, -1000.0);
        for (i, v) in [-100.0, -50.0, 200.0, 100.0].into_iter().enumerate() {
            f(layout::BOX_RECT + 4 * i as u64, v);
        }
        f(layout::GUIDE_PANE_ALPHA, 1.0);
        host_sys::fake::write_u32(PANE + layout::GUIDE_PANE_FLAGS, 1);
        note_guide(OVERLAY, 0, 3, 0);
        assert_eq!(prompt_at(800.0, -1000.0, true), Some(3), "on it");
        assert_eq!(prompt_at(950.0, -1000.0, true), None, "beside it");
        // A button overlapping the guide wins; off the button the guide remains available.
        const SCREEN: u64 = 0x5200_3000;
        const ENTRY: u64 = SCREEN + 0x100;
        const BUTTON: u64 = SCREEN + 0x200;
        const BOX: u64 = SCREEN + 0x300;
        host_sys::fake::write_u64(SCREEN + 144, ENTRY);
        host_sys::fake::write_u64(ENTRY + 24, BUTTON);
        host_sys::fake::write_u64(BUTTON + 0x58, BOX);
        let b = |at: u64, v: f32| host_sys::fake::write_u32(BOX + at, v.to_bits());
        b(layout::BOX_MATRIX, 1.0);
        b(layout::BOX_MATRIX + 16, 1.0);
        b(layout::BOX_MATRIX + 36, 800.0);
        b(layout::BOX_MATRIX + 40, -1000.0);
        for (i, v) in [-50.0, -40.0, 100.0, 80.0].into_iter().enumerate() {
            b(layout::BOX_RECT + 4 * i as u64, v);
        }
        let mut h = Hit { x: 800.0, y: -1000.0, ..Hit::EMPTY };
        hit_test(SCREEN, &mut h, HitScope::Screen);
        assert_eq!(h.hit, BUTTON, "button over guide");
        h.y = -1045.0;
        hit_test(SCREEN, &mut h, HitScope::Screen);
        assert_eq!(h.hit, 0, "off button");
        assert_eq!(prompt_at(h.x, h.y, true), Some(3), "on guide");
        // (a wider picture, the overlay over the whole of it: 1000 in the middle 16:9 is 750 in the overlay's units)
        set_system_overlay_units(0.75);
        assert_eq!(prompt_at(1000.0, -1000.0, true), Some(3));
        assert_eq!(prompt_at(800.0, -1000.0, true), None);
        set_system_overlay_units(1.0);
        // (a narrower picture: across as drawn, up the ratio's share: 4:3 is 0.75, so -1333 here is -1000 there)
        set_system_overlay_up(0.75);
        assert_eq!(prompt_at(800.0, -1333.0, true), Some(3));
        assert_eq!(prompt_at(800.0, -1000.0, true), None);
        set_system_overlay_up(1.0);
        host_sys::fake::write_u32(PANE + layout::GUIDE_PANE_FLAGS, 0);
        assert_eq!(prompt_at(800.0, -1000.0, true), None, "hidden");
        host_sys::fake::write_u32(PANE + layout::GUIDE_PANE_FLAGS, 1);
        host_sys::fake::write_u64(OVERLAY, 0);
        assert_eq!(prompt_at(800.0, -1000.0, true), None, "the overlay is gone");
    }

    #[test]
    fn a_system_screen_in_front_leaves_the_pause_overlay_s_guides_unclicked() {
        const PAUSE: u64 = 0x5300_0000;
        const PANES: u64 = 0x5300_1000;
        const PANE: u64 = 0x5300_2000;
        host_sys::fake::reset();
        host_sys::fake::map(PAUSE, 0x4000);
        let (count_at, panes_at) = layout::PAUSE_OVERLAY_GUIDES;
        host_sys::fake::write_u64(PAUSE, layout::PAUSE_OVERLAY_VTABLE);
        host_sys::fake::write_u32(PAUSE + count_at, 1);
        host_sys::fake::write_u64(PAUSE + panes_at, PANES);
        host_sys::fake::write_u64(PANES, PANE);
        let f = |at: u64, v: f32| host_sys::fake::write_u32(PANE + at, v.to_bits());
        f(layout::BOX_MATRIX, 1.0);
        f(layout::BOX_MATRIX + 16, 1.0);
        f(layout::BOX_MATRIX + 36, 800.0);
        f(layout::BOX_MATRIX + 40, -1000.0);
        for (i, v) in [-100.0, -50.0, 200.0, 100.0].into_iter().enumerate() {
            f(layout::BOX_RECT + 4 * i as u64, v);
        }
        f(layout::GUIDE_PANE_ALPHA, 1.0);
        host_sys::fake::write_u32(PANE + layout::GUIDE_PANE_FLAGS, 1);
        note_guide(PAUSE, 0, 1, 0);
        assert_eq!(prompt_at(800.0, -1000.0, true), Some(1), "the pause menu in front");
        assert_eq!(prompt_at(800.0, -1000.0, false), None, "covered by a system screen");

        // The click handler's own classification: a left click over the guide, with each screen in front.
        let _alone = lock(&MENU_STATE);
        // (a press and its release: the panel's pages take a click at its release)
        let click = |screen: u64| {
            let before = host_sys::fake::taps().len();
            let mut mouse = Mouse::new();
            for pressed in [MOUSE_LEFT, 0] {
                let pointer = host_sys::mouse::Pointer {
                    x: 1920 + 800,
                    y: 1080 + 1000,
                    width: 3840,
                    height: 2160,
                    pressed,
                    wheel: 0,
                    hidden: false,
                };
                host_sys::fake::set_mouse(host_sys::fake::MouseState { pointer: Some(pointer), ..Default::default() });
                mouse.tick(&mut crate::call::OwnThread, screen);
            }
            host_sys::fake::taps()[before..].iter().filter(|t| *t == "0:A/80").count()
        };
        let other = screen(PAUSE + 0x3000, layout::SYSTEM_OVERLAY_VTABLE);
        let page = screen(PAUSE + 0x3100, layout::THREADS_VTABLE);
        let pause = screen(PAUSE + 0x3200, layout::PAUSE_BODY_VTABLE);
        assert_eq!(click(other), 0, "a system screen in front: no A from the covered pause guide");
        assert_eq!(click(pause), 1, "the pause menu itself in front: the pause guide's A");
        assert_eq!(click(page), 1, "a panel page in front: the pause guide's A");
    }

    fn rect(x0: f32, y0: f32, x1: f32, y1: f32) -> Rect {
        Rect { x0, y0, x1, y1 }
    }

    #[test]
    fn a_lists_rows_meet_halfway_and_its_ends_grow_alike() {
        let mut h = Hit::EMPTY;
        h.n = 3;
        h.rect[0] = rect(-500.0, 100.0, 500.0, 200.0);
        h.rect[1] = rect(-500.0, -100.0, 500.0, 0.0);
        h.rect[2] = rect(-500.0, -300.0, 500.0, -200.0);
        list_boxes(&mut h);
        assert_eq!(h.rect[0], rect(-500.0, 50.0, 500.0, 250.0), "the top row: down to halfway, up as much");
        assert_eq!(h.rect[1], rect(-500.0, -150.0, 500.0, 50.0));
        assert_eq!(h.rect[2], rect(-500.0, -350.0, 500.0, -150.0));
    }

    #[test]
    fn a_small_box_is_made_a_line_wide() {
        let mut h = Hit::EMPTY;
        h.n = 1;
        h.rect[0] = rect(-30.0, -30.0, 30.0, 30.0);
        list_boxes(&mut h);
        assert_eq!(h.rect[0], rect(-550.0, -30.0, 550.0, 30.0));
    }

    #[test]
    fn the_tabs_are_where_the_menu_shows_them() {
        let _alone = lock(&MENU_STATE);
        set_tab_spread(1.0);
        assert_eq!(tab_at(-1000.0, 1000.0), Some(Left));
        assert_eq!(tab_at(-700.0, 1000.0), Some(Page(Collection)));
        assert_eq!(tab_at(-228.0, 1000.0), Some(Page(Equipment)));
        assert_eq!(tab_at(240.0, 1000.0), Some(Page(Items)));
        assert_eq!(tab_at(708.0, 1000.0), Some(Page(System)));
        assert_eq!(tab_at(1014.0, 1000.0), Some(Right));
        assert_eq!(tab_at(0.0, 0.0), None);
        assert!(on_back_prompt(1700.0, -1000.0));
        assert!(!on_back_prompt(1700.0, -900.0));
    }

    #[test]
    fn a_click_on_a_tab_bar_spread_wider_finds_the_tab_or_sign_drawn_there() {
        // (the Widescreen mod's Extended on a 3440 x 1440 screen: each tab and the L and R signs drawn at 43/32 times
        // their places across, as a run's panes showed them: the pause menu's tabs at -690, -230, 230 and 690, the
        // panel's at -520, 0 and 520, the signs at -990 and 990)
        let _alone = lock(&MENU_STATE);
        let k = (3440.0 / 1440.0) / (16.0 / 9.0);
        let pause = [
            (-990.0, Left),
            (-690.0, Page(Collection)),
            (-230.0, Page(Equipment)),
            (230.0, Page(Items)),
            (690.0, Page(System)),
            (990.0, Right),
        ];
        let panel = [(-990.0, TAB_L), (-520.0, 0), (0.0, 1), (520.0, 2), (990.0, TAB_R)];
        set_tab_spread(1.0);
        assert_eq!(tab_at(-690.0 * k, 1000.0), Some(Left), "spread, the clicks not told: Collection's click is L's");
        assert_eq!(tab_at(990.0 * k, 1000.0), None, "... and R's sign takes none");
        set_tab_spread(k);
        for (x, tab) in pause {
            assert_eq!(tab_at(x * k, 1000.0), Some(tab), "the pause menu's, drawn at {x} times {k}");
        }
        for (x, tab) in panel {
            assert_eq!(panel_tab_at(x * k), tab, "the panel's, drawn at {x} times {k}");
        }
        assert_eq!(tab_at(-690.0 * k, 0.0), None, "below the bar: none");
        set_tab_spread(f32::NAN);
        assert_eq!(tab_at(-690.0, 1000.0), Some(Page(Collection)), "a factor that is no number: the game's places");
        set_tab_spread(1.0);
        for (x, tab) in panel {
            assert_eq!(panel_tab_at(x), tab, "the panel's as the game draws it");
        }
    }

    #[test]
    fn a_click_just_inside_a_tab_s_edge_finds_that_tab() {
        // (each tab's highlight measured from the menus as shown, 21:9 at Centred, 2 units a pixel: the pause menu's
        // Collection -917 to -462, Equipment -457 to -2, Items 3 to 458, System 463 to 918; the panel's Map 259 to 784,
        // its tabs 520 apart; the L and R signs past them. A click 10 inside an edge is that tab's, as drawn and spread.)
        let _alone = lock(&MENU_STATE);
        let pause = [
            (-927.0, Left),
            (-907.0, Page(Collection)),
            (-472.0, Page(Collection)),
            (-447.0, Page(Equipment)),
            (-12.0, Page(Equipment)),
            (13.0, Page(Items)),
            (448.0, Page(Items)),
            (473.0, Page(System)),
            (908.0, Page(System)),
            (928.0, Right),
        ];
        let panel = [
            (-794.0, TAB_L),
            (-774.0, 0),
            (-271.0, 0),
            (-251.0, 1),
            (249.0, 1),
            (269.0, 2),
            (774.0, 2),
            (794.0, TAB_R),
        ];
        for k in [1.0, (3440.0 / 1440.0) / (16.0 / 9.0)] {
            set_tab_spread(k);
            for (x, tab) in pause {
                assert_eq!(tab_at(x * k, 1000.0), Some(tab), "the pause menu's bar at {x}, spread {k}");
            }
            for (x, tab) in panel {
                assert_eq!(panel_tab_at(x * k), tab, "the panel's bar at {x}, spread {k}");
            }
        }
        set_tab_spread(1.0);
    }

    #[test]
    fn an_item_key_ends_where_a_name_cannot_go_on() {
        assert_eq!(item_of_key(b"Item_Medal_Fire"), Some(8));
        assert_eq!(item_of_key(b"Item_Medal_Fire.x"), Some(8), "a length-held string: what follows is not the name's");
        assert_eq!(item_of_key(b"Item_Medal_Fire_2"), None);
        assert_eq!(item_of_key(b"Item_Medal_FireX"), None);
        assert_eq!(item_of_key(b"Item_Stone"), None);
    }

    #[test]
    fn a_text_is_printable_or_a_dash() {
        host_sys::fake::reset();
        host_sys::fake::map(0x8000_0000, 0x1000);
        host_sys::fake::write(0x8000_0000, b"PaItemMenu_00\0");
        assert_eq!(text_at(0x8000_0000, 96), "PaItemMenu_00");
        host_sys::fake::write(0x8000_0100, b"Pane\x01rest\0");
        assert_eq!(text_at(0x8000_0100, 64), "Pane");
        host_sys::fake::write(0x8000_0200, b"ab\x01\0");
        assert_eq!(text_at(0x8000_0200, 64), "-");
        assert_eq!(text_at(0x10, 64), "-");
    }

    #[test]
    fn a_buttons_hit_box_is_its_rectangle_through_its_matrix() {
        host_sys::fake::reset();
        host_sys::fake::map(0x8000_0000, 0x1000);
        let (button, bx) = (0x8000_0000u64, 0x8000_0100u64);
        host_sys::fake::write_u64(button + 0x58, bx);
        let mut m = [0f32; 12];
        m[0] = 2.0;
        m[4] = 1.0;
        m[9] = 100.0;
        m[10] = -50.0;
        for (i, v) in m.iter().enumerate() {
            host_sys::fake::write_u32(bx + 0x28 + 4 * i as u64, v.to_bits());
        }
        for (i, v) in [-10.0f32, -5.0, 20.0, 10.0].iter().enumerate() {
            host_sys::fake::write_u32(bx + 0x84 + 4 * i as u64, v.to_bits());
        }
        assert_eq!(button_rect(button), Some(rect(80.0, -55.0, 120.0, -45.0)));
        host_sys::fake::write_u32(bx + 0x28, 0);
        assert_eq!(button_rect(button), None, "hidden: its matrix is 0");
    }

    #[test]
    fn the_mouse_takes_only_the_buttons_of_the_pause_menus_page_shown() {
        // (A page the pause menu has turned away from keeps its buttons' boxes where it was last drawn, partway
        // through its slide: at 21:9, on the Collection page, the Items page's slots at the right over Collection's
        // own column and past it. The mouse found them: the focus asked for a button of a page not shown.)
        const SCREEN: u64 = 0x5300_0000;
        host_sys::fake::reset();
        host_sys::fake::map(SCREEN, 0x8000);
        // (a page: an object whose name is reached through PAGE_NAME_WALK)
        let page = |at: u64, name: &str| {
            let [a, b, c] = layout::PAGE_NAME_WALK;
            host_sys::fake::write_u64(at + a, at + 0x100);
            host_sys::fake::write_u64(at + 0x100 + b, at + 0x200);
            host_sys::fake::write_u64(at + 0x200 + c, at + 0x300);
            host_sys::fake::write(at + 0x300, name.as_bytes());
            at
        };
        let collection = page(SCREEN + 0x4000, "PaCollectMenu_00");
        let items = page(SCREEN + 0x5000, "PaItemMenu_00");
        // (a button of a page: its owner the page, its box at that place, its focus state)
        let button = |at: u64, owner: u64, (x0, y0, x1, y1): (f32, f32, f32, f32), state: u8| {
            let bx = at + 0x100;
            host_sys::fake::write_u64(at + layout::PANE_OWNER, owner);
            host_sys::fake::write(at + 56, &[state]);
            host_sys::fake::write_u64(at + 0x58, bx);
            let f = |o: u64, v: f32| host_sys::fake::write_u32(bx + o, v.to_bits());
            f(layout::BOX_MATRIX, 1.0);
            f(layout::BOX_MATRIX + 16, 1.0);
            f(layout::BOX_MATRIX + 36, x0);
            f(layout::BOX_MATRIX + 40, y0);
            for (i, v) in [0.0, 0.0, x1 - x0, y1 - y0].into_iter().enumerate() {
                f(layout::BOX_RECT + 4 * i as u64, v);
            }
            at
        };
        // (the screen's list, the page left first: Items' slot 17 and a small one inside Collection's heart piece)
        let left = button(SCREEN + 0x1000, items, (2237.0, -1060.0, 2497.0, -744.0), 0);
        let small = button(SCREEN + 0x1400, items, (700.0, 300.0, 800.0, 400.0), 0);
        let bag = button(SCREEN + 0x1800, collection, (2196.0, -923.0, 2416.0, -657.0), 3);
        let heart = button(SCREEN + 0x1c00, collection, (536.0, 136.0, 1036.0, 764.0), 0);
        let list = [left, small, bag, heart];
        for (i, b) in list.iter().enumerate() {
            let node = SCREEN + 0x200 + 0x40 * i as u64;
            if i == 0 {
                host_sys::fake::write_u64(SCREEN + 144, node);
            }
            host_sys::fake::write_u64(node + 24, *b);
            let next = if i + 1 < list.len() { node + 0x40 } else { 0 };
            host_sys::fake::write_u64(node + 8, next);
        }
        let at = |page, x: f32, y: f32| {
            let mut h = Hit { x, y, ..Hit::EMPTY };
            hit_test(SCREEN, &mut h, HitScope::Pause(page));
            h.hit
        };
        assert_eq!(at(Some(Collection), 2300.0, -800.0), bag, "Collection's own slot");
        assert_eq!(
            at(Some(Collection), 2370.0, -1000.0),
            0,
            "below Collection's column: Items' slot left there is not shown"
        );
        assert_eq!(at(Some(Collection), 750.0, 350.0), heart, "the heart piece, not a smaller box of a page not shown");
        // (the Items page shown: its own buttons, not Collection's)
        // The departed button still reports focus and both pages retain their boxes.
        assert_eq!(at(None, 750.0, 350.0), 0, "all body input waits for the slide to land");
        assert_eq!(at(Some(Items), 2370.0, -1000.0), left);
        assert_eq!(at(Some(Items), 750.0, 350.0), small);
        assert_eq!(at(Some(Items), 900.0, 600.0), 0, "Collection's heart piece, its page not shown");

        // A replacement layout can keep its native buttons without the carousel's pane names.
        let _alone = lock(&PAUSE_TESTS);
        carousel::scene_started(SCREEN);
        carousel::update(SCREEN, 0);
        let (selected, ready) = carousel::mouse_selection(SCREEN);
        assert_eq!((selected, ready), (Some(Collection), Some(Collection)));
        assert_eq!(at(ready, 750.0, 350.0), heart);
        carousel::turn(SCREEN, Collection, Items, Equipment, 1);
        assert_eq!(carousel::mouse_selection(SCREEN), (Some(Items), None), "focus is still on the old page");
        host_sys::fake::write(bag + 56, &[0]);
        host_sys::fake::write(left + 56, &[3]);
        let (_, ready) = carousel::mouse_selection(SCREEN);
        assert_eq!(at(ready, 750.0, 350.0), small);
        carousel::scene_gone(SCREEN);
    }

    #[test]
    fn the_pause_menus_slots_take_the_mouse_over_their_frames_only() {
        // (A pause menu slot's hit box is the game's touch box: Pa_HeadEquip_00's is 800 wide for a hexagon about 300
        // across, and mirrored about the slot it was 1200; boxes one above the other were grown to meet over the gap
        // between them. The mouse took a slot from far off its frame. Now each slot takes it over its frame as drawn,
        // through its slot layout's root pane, centred on the slot.)
        const SCREEN: u64 = 0x5400_0000;
        host_sys::fake::reset();
        host_sys::fake::map(SCREEN, 0x10000);
        let page = |at: u64, name: &str| {
            let [a, b, c] = layout::PAGE_NAME_WALK;
            host_sys::fake::write_u64(at + a, at + 0x100);
            host_sys::fake::write_u64(at + 0x100 + b, at + 0x200);
            host_sys::fake::write_u64(at + 0x200 + c, at + 0x300);
            host_sys::fake::write(at + 0x300, name.as_bytes());
            at
        };
        let equipment = page(SCREEN + 0xc000, "PaEquipmentMenu_00");
        let items = page(SCREEN + 0xd000, "PaItemMenu_00");
        let f = |a: u64, v: f32| host_sys::fake::write_u32(a, v.to_bits());
        // (a slot: its button (owner, focus state, name), its hit box (B_Hit_00, about the slot's centre) in its slot
        // layout, whose first pane (the root) is at the slot's centre at a scale, and the next pane the picture's)
        let slot = |at: u64, owner: u64, name: &str, (cx, cy, s): (f32, f32, f32), hit: (f32, f32, f32, f32)| {
            let (bx, lay, root) = (at + 0x100, at + 0x300, at + 0x500);
            host_sys::fake::write_u64(at + layout::PANE_OWNER, owner);
            host_sys::fake::write_u64(at + 0x18, at + 0x280);
            host_sys::fake::write(at + 0x280, format!("{name}\0").as_bytes());
            host_sys::fake::write_u64(at + 0x58, bx);
            host_sys::fake::write_u64(bx + 0x18, lay);
            host_sys::fake::write_u64(lay + 0x100, root);
            host_sys::fake::write(root + layout::OVERLAY_VISIBILITY.offset(), &[1]);
            for (pane, sc) in [(bx, 1.0), (bx + 0xb0, s), (root, s)] {
                f(pane + layout::BOX_MATRIX, sc);
                f(pane + layout::BOX_MATRIX + 16, sc);
                f(pane + layout::BOX_MATRIX + 36, cx);
                f(pane + layout::BOX_MATRIX + 40, cy);
            }
            let (x0, x1, y0, y1) = hit;
            for (i, v) in [x0 * s, y0 * s, (x1 - x0) * s, (y1 - y0) * s].into_iter().enumerate() {
                f(bx + layout::BOX_RECT + 4 * i as u64, v);
            }
            at
        };
        // (Equipment: the hexagon under the tunics, its hit box 800 wide; Items: a slot whose hit box covers only the
        // right of its frame, at a scale of 0.9, and two squares one above the other 300 apart)
        let head =
            slot(SCREEN + 0x1000, equipment, "Pa_HeadEquip_00", (-1500.0, -700.0, 1.0), (-194.0, 606.0, -160.0, 160.0));
        let five = slot(SCREEN + 0x1800, items, "Pa_ItemIcon_05", (-1886.0, -278.0, 0.9), (30.0, 130.0, -110.0, 110.0));
        let upper = slot(SCREEN + 0x2000, items, "Pa_ItemIcon_17", (-1000.0, 0.0, 1.0), (-130.0, 130.0, -110.0, 110.0));
        let lower =
            slot(SCREEN + 0x2800, items, "Pa_ItemIcon_18", (-1000.0, -300.0, 1.0), (-130.0, 130.0, -110.0, 110.0));
        // (two slots not in the table, as a mod's: one whose hit box covers only the right of its picture, and one
        // 300 below it)
        let odd = slot(SCREEN + 0x3000, items, "Pa_ModIcon_00", (1000.0, 500.0, 1.0), (30.0, 130.0, -110.0, 110.0));
        let odd_below =
            slot(SCREEN + 0x3800, items, "Pa_ModIcon_01", (1000.0, 200.0, 1.0), (-130.0, 130.0, -110.0, 110.0));
        let list = [head, five, upper, lower, odd, odd_below];
        for (i, b) in list.iter().enumerate() {
            let node = SCREEN + 0x200 + 0x40 * i as u64;
            if i == 0 {
                host_sys::fake::write_u64(SCREEN + 144, node);
            }
            host_sys::fake::write_u64(node + 24, *b);
            let next = if i + 1 < list.len() { node + 0x40 } else { 0 };
            host_sys::fake::write_u64(node + 8, next);
        }
        let at = |page, x: f32, y: f32| {
            let mut h = Hit { x, y, ..Hit::EMPTY };
            hit_test(SCREEN, &mut h, HitScope::Pause(Some(page)));
            h.hit
        };
        host_sys::fake::write(head + 56, &[3]);
        assert_eq!(at(Equipment, -1500.0 - 150.0, -700.0 + 130.0), head, "the hexagon's corner");
        assert_eq!(at(Equipment, -1500.0 + 400.0, -700.0), 0, "right of the hexagon, inside its hit box");
        assert_eq!(at(Equipment, -1500.0 - 400.0, -700.0), 0, "left of it, inside the hit box mirrored");
        host_sys::fake::write(head + 56, &[0]);
        host_sys::fake::write(upper + 56, &[3]);
        assert_eq!(at(Items, -1886.0 - 0.9 * 125.0, -278.0), five, "the left of its frame, off its hit box");
        assert_eq!(at(Items, -1886.0 + 0.9 * 140.0, -278.0), 0, "past its frame's right");
        assert_eq!(at(Items, -1000.0, -120.0), upper, "the upper square's frame, below its hit box");
        assert_eq!(at(Items, -1000.0, -150.0), 0, "between the two squares: neither");
        assert_eq!(at(Items, -1000.0, -180.0), lower);
        host_sys::fake::write(lower + 0x500 + layout::OVERLAY_VISIBILITY.offset(), &[0]);
        assert_eq!(at(Items, -1000.0, -180.0), 0, "a hidden slot can retain a measurable box");
        // (a slot not in the table keeps the box the mouse took before: its hit box mirrored about its picture, and
        // grown to meet the one below over the gap)
        assert_eq!(at(Items, 1000.0 - 100.0, 500.0), odd, "an unlisted slot's hit box mirrored, as before");
        assert_eq!(at(Items, 1000.0, 360.0), odd, "grown down over the gap, as before");
        assert_eq!(at(Items, 1000.0, 340.0), odd_below, "... and the one below grown up to meet it");
    }

    /// The tests that read or write the process's menu state ([`MAP_PAGE`]) run one at a time.
    static MENU_STATE: Mutex<()> = Mutex::new(());

    #[test]
    fn a_recorded_pause_tab_reaches_the_registry_through_the_screen_tick_on_both_hosts() {
        let _alone = lock(&MENU_STATE);
        let _pause = lock(&PAUSE_TESTS);
        let open = || {
            host_sys::fake::reset();
            host_sys::fake::map(0x8000_0000, 0x4000);
            let body = screen(0x8000_0200, layout::PAUSE_BODY_VTABLE);
            carousel::tests::mount_body(body, System);
            pause_scene_started(body);
            assert!(carousel::initial_focus(body, System));
            pause_registered::header_ready(true);
            carousel::update(body, 0);
            body
        };
        let add = |key, owner, id| {
            assert!(pause_registered::add_page(key, owner, id, id, 80.0, pause_pages::PagePlacement::After(System)));
        };
        let body = open();
        add(129, "test", "two");
        host_sys::fake::set_movie(host_sys::fake::MovieState { active: true, ..Default::default() });
        assert!(pause_registered::choose(body, PauseTab::Custom(129), 0));
        let recorded = host_sys::fake::movie_menus();
        assert_eq!(recorded.len(), 1);
        pause_scene_gone(body);
        pause_registered::remove_page(129);
        let body = open();
        // A new launch reuses the recorded slot for a different mod with the same local id.
        add(129, "other", "two");
        add(128, "test", "one");
        add(130, "test", "two");
        assert!(!pause_registered::replay_tab(body, "129", 0), "the old slot cannot identify a recorded page");
        assert!(pause_registered::choose(body, PauseTab::Custom(128), 0));
        host_sys::fake::advance(1_000_000_000);
        host_sys::fake::set_movie(host_sys::fake::MovieState {
            active: true,
            playing: true,
            menus: vec![(body + 0x1000, recorded[0].1.clone())],
            ..Default::default()
        });
        tick(&mut crate::call::OwnThread, body);
        host_sys::fake::advance(1_000_000_000);
        assert_eq!(pause_registered::hosted_page().unwrap().key, 130);
        assert_eq!(host_sys::fake::movie_menus(), recorded, "re-record the destination exactly once");
        assert!(host_sys::movie::menu_take(body, true).is_none());
        pause_scene_gone(body);
        pause_registered::remove_page(128);
        pause_registered::remove_page(129);
        pause_registered::remove_page(130);
        host_sys::fake::reset();
    }

    #[test]
    fn a_stock_caption_waiting_for_the_slide_expires_on_a_cached_close() {
        let _alone = lock(&MENU_STATE);
        let _pause = lock(&PAUSE_TESTS);
        let screen = 7;
        let now = host_sys::time::now_ns().max(crate::player::seen_ns().unwrap_or_default());
        pause_registered::started(screen);
        pause_header::scene_started(screen);
        pause_registered::native(screen, Some(Collection), Some(Collection), None, now);
        let mut mouse = Mouse::new();
        pause_registered::queue_stock_click(screen, System, now);
        mouse.turn_tabs(screen, Some(TabTarget::Pause(Collection)), now);
        assert_eq!(pause_registered::step_page(), None);
        let reopen = now + 300_000_000;
        pause_header::update(&mut crate::call::OwnThread, screen, layout::PAUSE_BODY_VTABLE, reopen);
        assert_eq!(pause_registered::step_page(), None);
        mouse.turn_tabs(screen, Some(TabTarget::Pause(Collection)), reopen);
        let word = pause_registered::filter_for_screen(0, true, reopen);
        pause_header::scene_gone(screen);
        pause_registered::gone(screen);
        assert_eq!(word, 0);
    }

    #[test]
    fn a_stock_tab_click_requests_one_native_turn_in_either_direction() {
        use TabTarget::Pause;

        let _alone = lock(&MENU_STATE);
        host_sys::fake::reset();
        let now = 1_000_000_000;
        let screen = 7;
        let _pause = lock(&PAUSE_TESTS);
        for (start, end, button) in [(Collection, System, 5), (System, Collection, 4)] {
            pause_registered::started(screen);
            pause_registered::native(screen, Some(start), Some(start), None, now);
            let mut mouse = Mouse::new();
            pause_registered::queue_stock_click(screen, end, now);
            let before = host_sys::fake::taps().len();
            mouse.turn_tabs(screen, Some(Pause(start)), now);
            mouse.turn_tabs(screen, Some(Pause(start)), now + 250_000_000);
            assert_eq!(host_sys::fake::taps().len(), before, "wait for the native slide");
            mouse.turn_tabs(screen, Some(Pause(start)), now + 250_000_001);
            mouse.turn_tabs(screen, Some(Pause(Items)), now + 500_000_002);
            assert!(!pause_registered::waiting_for_stock_click());
            let turn = now + 250_000_001;
            let shoulder = 1 << host_sys::input::HID_BITS[button];
            assert_eq!(pause_registered::filter_for_screen(0, true, turn), shoulder);
            assert_eq!(pause_registered::filter_for_screen(0, true, turn + 120_000_000), 0);
            assert_eq!(host_sys::fake::taps().len(), before);
            pause_registered::gone(screen);
        }
    }

    /// A menu screen of that vtable, with nothing in it.
    fn screen(at: u64, vtable: u64) -> u64 {
        host_sys::fake::write_u64(at, vtable);
        at
    }

    /// The mouse at a place of the layout, with the wheel's notches.
    fn wheel_at(x: i32, y: i32, wheel: i32) {
        // (a window of 3840 x 2160: a pixel is a unit of the layout's)
        let pointer = host_sys::mouse::Pointer {
            x: 1920 + x,
            y: 1080 - y,
            width: 3840,
            height: 2160,
            pressed: 0,
            wheel,
            hidden: false,
        };
        host_sys::fake::set_mouse(host_sys::fake::MouseState { pointer: Some(pointer), ..Default::default() });
    }

    #[test]
    fn the_back_fallback_converts_a_click_s_y_below_16_9_through_the_mouse() {
        let _alone = lock(&MENU_STATE);
        host_sys::fake::reset();
        host_sys::fake::map(0x8000_0000, 0x1000);
        host_sys::fake::set_now(1_000_000_000_000);
        // (a screen with no guide noted and no tabs: the fixed Back box alone)
        let plain = screen(0x8000_0600, 0x1234);
        let mut m = Mouse::new();
        // (a 4:3 client of 2880 x 2160: the pointer's pixels from the scale `Mouse::tick` reads them with)
        let (w, h) = (2880, 2160);
        let scale = (3840.0 / w as f32).max(2160.0 / h as f32);
        let click = |m: &mut Mouse, y: i32| {
            let before = host_sys::fake::taps().len();
            host_sys::fake::advance(300_000_000);
            let pointer = host_sys::mouse::Pointer {
                x: w / 2 + (1700.0 / scale).round() as i32,
                y: h / 2 - (y as f32 / scale).round() as i32,
                width: w,
                height: h,
                pressed: MOUSE_LEFT,
                wheel: 0,
                hidden: false,
            };
            assert!(pointer.x < w && pointer.y < h, "the click is inside the window");
            host_sys::fake::set_mouse(host_sys::fake::MouseState { pointer: Some(pointer), ..Default::default() });
            m.tick(&mut crate::call::OwnThread, plain);
            host_sys::fake::taps().len() - before
        };
        assert_eq!(click(&mut m, -1000), 1, "as drawn (up 1): in the box");
        set_system_overlay_up(0.75);
        set_system_overlay_footer_squeeze(0.75);
        // (the bar squeezed about the bottom edge: the box's -1080..-960 draws at -1440..-1320 at 4:3)
        assert_eq!(click(&mut m, -1000), 0, "4:3: above the drawn box");
        assert_eq!(click(&mut m, -1300), 0, "4:3: still above the drawn box");
        assert_eq!(click(&mut m, -1400), 1, "4:3: on the drawn box");
        // (a forced keep mask: the overlay whole but the bar not squeezed; the box is where the game draws it, in
        // the overlay's units: -1080..-960 over the whole height is -1440..-1280 in the middle 16:9's)
        set_system_overlay_footer_squeeze(1.0);
        assert_eq!(click(&mut m, -1300), 1, "4:3, bar not squeezed: on the box");
        assert_eq!(click(&mut m, -1200), 0, "4:3, bar not squeezed: above the box");
        set_system_overlay_footer_squeeze(1.0);
        set_system_overlay_up(1.0);
        assert!(host_sys::fake::taps().iter().all(|t| t.contains("B/")), "Back is B: {:?}", host_sys::fake::taps());
    }

    /// The built-in map cursor shown: the Map page's wheel is its own (the floors, fed by the UI over the map), with no
    /// floor tap and no zoom stick from here, which moved its ring (#4048); the tab bar still turns the page.
    #[test]
    fn the_map_pages_wheel_is_the_map_cursors_while_it_is_shown() {
        let _alone = lock(&MENU_STATE);
        host_sys::fake::reset();
        host_sys::fake::map(0x8000_0000, 0x1000);
        host_sys::fake::set_now(1_000_000_000_000);
        let panel = screen(0x8000_0200, layout::PANEL_FRAME_VTABLE);
        let mut m = Mouse::new();
        let run = |m: &mut Mouse, at: (i32, i32), wheel: i32| {
            host_sys::fake::advance(300_000_000);
            wheel_at(at.0, at.1, wheel);
            m.tick(&mut crate::call::OwnThread, panel);
        };
        let sticks = || {
            host_sys::fake::input_events().iter().filter(|e| matches!(e, host_sys::fake::InputEvent::Stick(..))).count()
        };
        MAP_PAGE.store(true, Ordering::Relaxed);
        crate::map::CURSOR_SHOWN_IN_TEST.store(true, Ordering::Relaxed);
        run(&mut m, (0, 0), -1);
        let (taps, held) = (host_sys::fake::taps(), sticks());
        crate::map::CURSOR_SHOWN_IN_TEST.store(false, Ordering::Relaxed);
        run(&mut m, (0, 0), -1);
        let (taps_off, held_off) = (host_sys::fake::taps(), sticks());
        crate::map::CURSOR_SHOWN_IN_TEST.store(true, Ordering::Relaxed);
        run(&mut m, (0, 1000), -1);
        let tab = host_sys::fake::taps();
        crate::map::CURSOR_SHOWN_IN_TEST.store(false, Ordering::Relaxed);
        MAP_PAGE.store(false, Ordering::Relaxed);
        assert_eq!((taps.len(), held), (0, 0), "no floor tap and no zoom stick under the map cursor: {taps:?}");
        assert_eq!(taps_off, ["0.00:DOWN/75"], "the cursor off: the floors, as before");
        assert!(held_off <= 1, "the cursor off: the zoom's stick, as before (when no row is focused)");
        assert_eq!(tab[1..], ["0.00:R/75"], "the tab bar turns the page under the map cursor too");
    }

    #[test]
    fn the_wheel_turns_the_panels_pages_on_key_items_and_over_its_tab_bar() {
        let _alone = lock(&MENU_STATE);
        host_sys::fake::reset();
        host_sys::fake::map(0x8000_0000, 0x1000);
        host_sys::fake::set_now(1_000_000_000_000);
        let keys = screen(0x8000_0000, layout::KEY_ITEMS_VTABLE);
        let panel = screen(0x8000_0200, layout::PANEL_FRAME_VTABLE);
        let threads = screen(0x8000_0400, layout::THREADS_VTABLE);
        let mut m = Mouse::new();
        let run = |m: &mut Mouse, screen: u64, at: (i32, i32), wheel: i32, after_ns: i64| {
            host_sys::fake::advance(after_ns);
            wheel_at(at.0, at.1, wheel);
            m.tick(&mut crate::call::OwnThread, screen);
        };
        let taps = host_sys::fake::taps;
        // (successive notches: one turn now, one waiting, the third dropped, the waiting one 0.3 s on)
        run(&mut m, keys, (0, 0), -1, 0);
        assert_eq!(taps(), ["0.00:R/75"], "Key Items, anywhere: down is the next page");
        run(&mut m, keys, (0, 0), -1, 0);
        run(&mut m, keys, (0, 0), -1, 0);
        run(&mut m, keys, (0, 0), 0, 200_000_000);
        assert_eq!(taps().len(), 1, "not while the page slides in");
        run(&mut m, keys, (0, 0), 0, 100_000_000);
        assert_eq!(taps(), ["0.00:R/75", "0.00:R/75"]);
        run(&mut m, keys, (-800, -500), 1, 300_000_000);
        assert_eq!(taps()[2], "0.00:L/75", "up: the page before");
        // (a spin: one now, one waiting)
        run(&mut m, keys, (0, 0), -5, 300_000_000);
        run(&mut m, keys, (0, 0), 0, 300_000_000);
        assert_eq!(taps()[3..], ["0.00:R/75", "0.00:R/75"]);
        // (the Map page: the tab bar turns the page, with no floor and no zoom; its middle keeps both)
        MAP_PAGE.store(true, Ordering::Relaxed);
        run(&mut m, panel, (0, 1000), -1, 300_000_000);
        assert_eq!(taps()[5..], ["0.00:R/75"]);
        run(&mut m, panel, (0, 0), -1, 300_000_000);
        assert_eq!(taps()[6..], ["0.00:DOWN/75"]);
        MAP_PAGE.store(false, Ordering::Relaxed);
        run(&mut m, threads, (300, 1000), 1, 300_000_000);
        assert_eq!(taps()[7..], ["0.00:L/75"], "Threads of Time, over the tab bar");
        // (closing before the second turn discards it: B, read before the screen leaves the front)
        run(&mut m, threads, (300, 1000), -2, 300_000_000);
        assert_eq!(taps()[8..], ["0.00:R/75"]);
        buttons(1 << 1);
        buttons(0);
        run(&mut m, threads, (300, 1000), 0, 300_000_000);
        assert_eq!(taps().len(), 9, "no turn survives the panel's close");
        // (a press held across reads is one press)
        buttons(1 << 10);
        assert!(PANEL_CANCEL.swap(false, Ordering::Relaxed));
        buttons(1 << 10);
        assert!(!PANEL_CANCEL.load(Ordering::Relaxed));
        buttons(0);
        // (another screen takes the mouse: the waiting turn is dropped)
        run(&mut m, threads, (300, 1000), -2, 300_000_000);
        m.panel_turns(0x8000_0600);
        run(&mut m, threads, (300, 1000), 0, 300_000_000);
        assert_eq!(taps().len(), 10);
    }

    #[test]
    fn a_click_on_the_minus_menus_tab_shown_drops_a_turn_waiting_for_another() {
        let mut m = Mouse::new();
        let mut tap = String::new();
        // (from Key Items, Progress clicked: a turn to the Map waits; then Key Items itself: none)
        m.panel_tab(2, 0, 1, &mut tap);
        assert_eq!(m.panel_turn.as_ref().map(|turn| turn.target), Some(2));
        m.panel_tab(0, 0, 2, &mut tap);
        assert!(m.panel_turn.is_none(), "the player chose the page shown");
        m.panel_tab(1, 0, 3, &mut tap);
        m.panel_tab(2, 0, 4, &mut tap);
        assert_eq!(m.panel_turn.as_ref().map(|turn| turn.target), Some(2), "the latest click's");
        assert!(tap.is_empty());
    }

    #[test]
    fn the_item_carousel_has_the_mouse_with_none_of_its_buttons_focused() {
        // (as it opens, showing its choice: Longshot #2672)
        let _alone = lock(&MENU_STATE);
        host_sys::fake::reset();
        host_sys::fake::map(0x8000_0000, 0x1000);
        let choice = screen(0x8000_0000, layout::ITEM_CHOICE_VTABLE);
        let mut s = Screens { seen: [Seen::EMPTY; 24], front_was: 0, none_since: 0 };
        // (past the half second in which any screen's focus gone counts)
        assert_eq!(s.update(choice, 10_000_000_000, true), (true, false, false));
        assert!(s.front_is_item_choice(), "the carousel in front, as the tracker read its vtable");
        let other = screen(0x8000_0200, 0x8400_0000);
        assert!(!s.update(other, 10_000_000_000, false).0, "a screen with no focused button");
    }

    #[test]
    fn where_the_menus_do_not_point_the_map_page_is_not_told_to_the_pointing_and_the_screens_type_is_kept() {
        // (Linux: `tick` runs the tracker with the pointing off, for the screen in front and the carousel. The Map page
        // still counts as a screen there (the next test), but `MAP_PAGE`, the pointing's, stays unset; #3501)
        let _alone = lock(&MENU_STATE);
        host_sys::fake::reset();
        host_sys::fake::map(0x8000_0000, 0x1000);
        MAP_PAGE.store(false, Ordering::Relaxed);
        let panel = screen(0x8000_0200, layout::PANEL_FRAME_VTABLE);
        let mut s = Screens { seen: [Seen::EMPTY; 24], front_was: 0, none_since: 0 };
        s.update(panel, 10_000_000_000, false);
        assert!(!MAP_PAGE.load(Ordering::Relaxed), "the panel's frame alone: no Map page told with no pointing");
        s.update(panel, 10_000_000_000, true);
        assert!(MAP_PAGE.load(Ordering::Relaxed), "... and told where the menus point (Windows)");
        MAP_PAGE.store(false, Ordering::Relaxed);
        // (the carousel by the vtable the tracker read as it came, not read again from the screen)
        let choice = screen(0x8000_0000, layout::ITEM_CHOICE_VTABLE);
        let mut s = Screens { seen: [Seen::EMPTY; 24], front_was: 0, none_since: 0 };
        assert!(s.update(choice, 10_000_000_000, false).0);
        host_sys::fake::write_u64(choice, 0x8400_0000);
        assert!(s.front_is_item_choice(), "the carousel in front, by the tracker's own record of its type");
    }

    #[test]
    fn the_map_page_alone_is_the_screen_in_front_where_the_menus_do_not_point() {
        // (Linux: the panel's frame running alone, with no focused button and no `MAP_PAGE`, keeps the mouse let go as
        // long as it runs, and its close is the menus' close; #3501)
        let _alone = lock(&MENU_STATE);
        host_sys::fake::reset();
        host_sys::fake::map(0x8000_0000, 0x1000);
        MAP_PAGE.store(false, Ordering::Relaxed);
        let panel = screen(0x8000_0200, layout::PANEL_FRAME_VTABLE);
        let mut s = Screens { seen: [Seen::EMPTY; 24], front_was: 0, none_since: 0 };
        let mut now = 10_000_000_000;
        for _ in 0..60 {
            let (mine, gone, _) = s.update(panel, now, false);
            assert!(mine && !gone, "the Map page in front, frame after frame, at {now}");
            now += 16_666_667;
        }
        assert!(!MAP_PAGE.load(Ordering::Relaxed), "the pointing's Map page untold");
        // (with a page of its own running beside it, the frame is no screen in front by itself)
        let keys = screen(0x8000_0400, layout::KEY_ITEMS_VTABLE);
        s.update(keys, now, false);
        assert!(!s.update(panel, now, false).0, "Key Items over the frame: the page in front");
        // (closed: no screen runs; past 50 ms of others' updates the menus are gone)
        let hud = screen(0x8000_0600, 0x8400_0000);
        now += 300_000_000;
        s.update(hud, now, false);
        assert!(s.update(hud, now + 60_000_000, false).1, "the menus gone once the frame stops");
    }

    #[test]
    fn every_callback_names_a_site_of_the_def() {
        for (site, _) in ENGINE_CALLBACKS {
            assert!(game_sites::SiteId::by_name(site).is_some(), "{site}");
        }
    }
}
