//! The contract's functions, and the map sites' engine callbacks behind them.
//!
//! What runs where:
//! - **the sites** (game threads): `map.pageSetup` and `map.pageLoaded` note a screen and its page (the game's own
//!   icons read once, there, for that screen's icons object); `map.iconUpdate`, each drawn frame of a map, notes the
//!   frame with two atomics and, only while a mod has markers or overrides or a screen still holds some ([`NEED`]),
//!   takes the lock and writes what is due: the mods' markers into the place list when the page, the floor, the kind
//!   or a layer changed, and the ticks' overrides when they or the page changed. The pools' sites grow the place list
//!   and its slots as each map screen is made, only while [`set_marker_room`] is on. The overrides' sites
//!   (`map.chestShown`, `map.chestDone`, `map.bossShown`, `map.tabletsShown`, `map.minimapTicks`, `map.placeShown`,
//!   `map.totals*`) cost a relaxed load while nothing is overridden, and take no lock while the overrides stay as they
//!   are. `navi.voiceTick` plays a line a mod asked for.
//! - **the main thread** (the services): everything else, reading the screens' memory and the state the sites keep,
//!   never calling the game. With no consumer ([`set_consumers`]) and nothing of a mod's on, the frame's step is one
//!   load.

mod cursor;
mod game;
mod geom;
mod layers;
mod pictures;

/// A mod's PNGs its layers may name at once (all its layers together); the 17th is refused.
pub use cursor::same_target;
pub use pictures::host::MAX_PICTURES_PER_MOD;

use std::cell::{Cell, RefCell};
use std::collections::HashMap;
use std::sync::atomic::{AtomicBool, AtomicI64, AtomicU8, AtomicU32, AtomicU64, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};

use game_sites::{SiteCx, SiteFn};
use guest::CallOpts;

use super::*;
use crate::layout::map as lm;
use crate::locations::Location;
use crate::lock;
use crate::mem;

// ---- sizes ----

/// The place entries and slots each map screen is made with: the game's own and the mods' markers of a page.
pub const PLACE_ROOM: u32 = lm::GAME_PLACES + MAX_MARKERS_PER_PAGE as u32;
/// The place icon type a marker is drawn with (the game's icon picture for it; a mod's own picture is not bound yet).
pub const MARKER_TYPE: i32 = 33;
/// A marker's place entry's id: these bits set (no placement's), its badges' frame at [`BADGE_SHIFT`], its index
/// below.
const MARKER_ID: u64 = 0x4c53_4d41_0000_0000;
/// The id bits that say a place entry is a marker's.
const MARKER_ID_MASK: u64 = 0xffff_ffff_0000_0000;
/// Where a marker's badges' frame sits in its id (`map.placeBadges` reads it there, with no lock).
const BADGE_SHIFT: u32 = 16;
/// Where a place entry no marker has now is put (map space, metres): far past any map's edge, its slot drawn out of
/// every clip. The game draws the slots past its list's count as they were, so the list never shrinks below what the
/// markers took until the page loads again (which makes the slots again).
const PUT_AWAY: [f32; 2] = [1.0e6, 1.0e6];
/// The most map screens kept track of (the game has two: the minimap and the pause map).
const SCREENS: usize = 4;
/// A screen not drawn for this many presents is not open.
const OPEN_PRESENTS: i64 = 2;

/// The sites the map's features need: all of them, or `available()` says no.
const SITES: [&str; 3] = ["map.pageSetup", "map.pageLoaded", "map.iconUpdate"];
/// The sites the markers' room needs.
const POOL_SITES: [&str; 8] = [
    "map.placeListSize",
    "map.placeListCount",
    "map.placeSlotsSize",
    "map.placeSlotsSizeOther",
    "map.placeSlotsCount",
    "map.slotNamesSize",
    "map.slotNamesSizeOther",
    "map.slotNamesCount",
];

/// The map's sites' engine callbacks (`game_core::engine` installs them).
pub(crate) const ENGINE_CALLBACKS: &[(&str, SiteFn)] = &[
    ("map.pageSetup", on_page_setup),
    ("map.pageLoaded", on_page_loaded),
    ("map.iconUpdate", on_icon_update),
    ("map.placeListSize", on_place_list_size),
    ("map.placeListCount", on_place_list_count),
    ("map.placeSlotsSize", on_place_slots_size),
    ("map.placeSlotsSizeOther", on_place_slots_size),
    ("map.placeSlotsCount", on_place_slots_count),
    ("map.slotNamesSize", on_slot_names_size),
    ("map.slotNamesSizeOther", on_slot_names_size),
    ("map.slotNamesCount", on_slot_names_count),
    ("map.chestShown", on_chest_shown),
    ("map.chestDone", on_chest_done),
    ("map.bossShown", on_boss_shown),
    ("map.tabletsShown", on_tablets_shown),
    ("map.minimapTicks", on_minimap_ticks),
    ("map.placeShown", on_place_shown),
    ("map.totals", on_totals),
    ("map.totalsOther", on_totals),
    ("map.totalsThird", on_totals),
    ("map.placeBadges", on_place_badges),
    ("navi.voiceTick", on_navi_tick),
];

// ---- the state ----

/// A map screen as the sites saw it.
#[derive(Debug, Default)]
struct Rec {
    screen: u64,
    icons: u64,
    page: String,
    /// The game's own place entries (below the mods').
    game_places: u64,
    /// What the place list holds of the mods': the markers' generation, the kind and the floor it was filled for,
    /// and how many.
    filled: Option<(u64, MapKind, Option<i32>, usize)>,
    /// The place entries past the game's the mods' markers took since the page loaded: those no marker has now are
    /// put away ([`PUT_AWAY`]), as the game draws a slot past the list's count as it last drew it.
    used: usize,
    /// The game's own icons of the page as this screen's icons object loaded it (a tick's address is this object's).
    raw: Arc<Vec<game::RawIcon>>,
    /// The ticks an override changed, by address: their kind and visibility as the game had them.
    ticks: HashMap<u64, (u32, u8)>,
    /// The overrides' generation the ticks were last made for, and whether the game's own were hidden (the minimap's
    /// ticks drawn for an override's sake).
    ticks_for: Option<(u64, bool)>,
    /// The game's own places an override hides, put away ([`PUT_AWAY`]) in the place list: by address, where the game
    /// had them (put back when the override goes).
    places_hidden: HashMap<u64, [f32; 2]>,
    /// The overrides' generation the places were last put away for.
    places_for: Option<u64>,
    /// The pictures the markers in the place list are drawn with, bound at each icon update.
    pics: Arc<Vec<pictures::Job>>,
    /// The markers the place list holds (written: within the screen's room, on its floor), by layer and id, and
    /// where on the page: the cursor's targets.
    placed: Arc<Vec<(LayerKey, String, [f32; 2])>>,
}

#[derive(Debug, Default)]
struct Engine {
    screens: Vec<Rec>,
    store: layers::Store,
    pages: Arc<HashMap<String, Vec<layers::Placed>>>,
    generation: u64,
    overrides: Arc<Overrides>,
    over_gen: u64,
    /// The game's own icons of each page, as last loaded by either screen (`game_icons`).
    loaded: HashMap<String, Arc<Vec<game::RawIcon>>>,
    /// The pages' frames in the world, as the services gave them ([`set_page_frame`]): `None`, a page the maps' files
    /// have no frame of; a page not here is one not read yet.
    frames: HashMap<String, Option<PageFrame>>,
    last: HashMap<u8, Screen>,
    panes: HashMap<u64, HashMap<String, u64>>,
    /// The layouts whose panes were logged once ([`Engine::panes_note`]).
    noted: std::collections::HashSet<u64>,
    cursor: cursor::Cursor,
    held_a: bool,
    stepped_ns: i64,
    /// Where each tick's Bool64bitKey flag was found ([`game::TickFlag::Placement`]): read again, it is one entry.
    tick_flags: HashMap<u64, crate::flags::Bool64Cursor>,
    /// What reading where the game draws its icons keeps ([`game::drawn`]).
    drawn_reads: game::DrawnReads,
}

fn key(k: MapKind) -> u8 {
    match k {
        MapKind::Pause => 0,
        MapKind::Minimap => 1,
    }
}

static ENGINE: Mutex<Option<Engine>> = Mutex::new(None);

fn engine() -> MutexGuard<'static, Option<Engine>> {
    lock(&ENGINE)
}

fn with<R>(f: impl FnOnce(&mut Engine) -> R) -> R {
    let mut g = engine();
    f(g.get_or_insert_with(Engine::default))
}

/// The icon update has work: a mod's markers or an override.
static NEED: AtomicBool = AtomicBool::new(false);

/// Each known screen's icons, the present it was last drawn at and which screen it is ([`kind_code`]), lock-free for
/// the icon update and the overrides' sites.
struct Seen {
    icons: AtomicU64,
    present: AtomicI64,
    kind: AtomicU8,
}
static SEEN: [Seen; SCREENS] =
    [const { Seen { icons: AtomicU64::new(0), present: AtomicI64::new(i64::MIN), kind: AtomicU8::new(0) } }; SCREENS];

/// A screen's kind kept in [`Seen`]: 0 not known, 1 the pause map, 2 the minimap.
fn kind_code(k: Option<MapKind>) -> u8 {
    match k {
        None => 0,
        Some(MapKind::Pause) => 1,
        Some(MapKind::Minimap) => 2,
    }
}

/// The screen whose icons object `icons` is, as [`seen_set`] kept it; else the one this thread's icon update draws
/// ([`DRAWING`]): which table an override's site reads (#4048).
fn drawing(icons: u64) -> MapKind {
    let kept = SEEN.iter().find(|s| icons != 0 && s.icons.load(Ordering::Relaxed) == icons);
    match kept.map(|s| s.kind.load(Ordering::Relaxed)) {
        Some(1) => MapKind::Pause,
        Some(2) => MapKind::Minimap,
        _ => DRAWING.get(),
    }
}

fn note_drawn(icons: u64) {
    let now = host_sys::time::present_count();
    for s in &SEEN {
        if s.icons.load(Ordering::Relaxed) == icons {
            s.present.store(now, Ordering::Relaxed);
            return;
        }
    }
}

/// Whether a screen is open: its icons drawn this frame or the last, and a minimap not hidden
/// ([`game::minimap_shown`]: its icons go on updating while the game or the player hides it).
fn open(r: &Rec) -> bool {
    drawn_at(r.icons).is_some_and(|p| host_sys::time::present_count() - p <= OPEN_PRESENTS)
        && (game::kind(r.screen) != Some(MapKind::Minimap) || game::minimap_shown(r.screen))
}

fn drawn_at(icons: u64) -> Option<i64> {
    SEEN.iter()
        .find(|s| icons != 0 && s.icons.load(Ordering::Relaxed) == icons)
        .map(|s| s.present.load(Ordering::Relaxed))
        .filter(|&p| p != i64::MIN)
}

/// The screens' icons objects kept in [`SEEN`], each in the entry it had (its drawn present kept): an entry
/// whose icons went is let go, and new icons take a free one.
fn seen_set(screens: &[Rec]) {
    let want: Vec<(u64, u8)> =
        screens.iter().filter(|r| r.icons != 0).map(|r| (r.icons, kind_code(game::kind(r.screen)))).collect();
    for s in &SEEN {
        let i = s.icons.load(Ordering::Relaxed);
        if i != 0 && !want.iter().any(|w| w.0 == i) {
            s.icons.store(0, Ordering::Relaxed);
            s.present.store(i64::MIN, Ordering::Relaxed);
            s.kind.store(0, Ordering::Relaxed);
        }
    }
    for (icons, kind) in want {
        if let Some(s) = SEEN.iter().find(|s| s.icons.load(Ordering::Relaxed) == icons) {
            s.kind.store(kind, Ordering::Relaxed);
            continue;
        }
        if let Some(s) = SEEN.iter().find(|s| s.icons.load(Ordering::Relaxed) == 0) {
            s.present.store(i64::MIN, Ordering::Relaxed);
            s.kind.store(kind, Ordering::Relaxed);
            s.icons.store(icons, Ordering::Relaxed);
        }
    }
}

/// Something reads the map each frame: the services said so ([`set_consumers`]), or a mod's markers, overrides or
/// cursor are on. Without, the frame's map work ([`take_changes`], [`set_hud_size`]) is one load.
static CONSUMERS: AtomicBool = AtomicBool::new(false);
/// The cursor is wanted (its step runs).
static CURSOR_ON: AtomicBool = AtomicBool::new(false);

fn consumed() -> bool {
    CONSUMERS.load(Ordering::Relaxed) || NEED.load(Ordering::Relaxed) || CURSOR_ON.load(Ordering::Relaxed)
}

/// Whether something reads the map's screens each frame (the services: a mod listens to `map.changed`, has a map
/// surface or a map anchor). Off, [`take_changes`] answers nothing at the cost of one load, unless a mod's markers,
/// overrides or cursor are on.
pub fn set_consumers(on: bool) {
    CONSUMERS.store(on, Ordering::Relaxed);
}

/// The UI's target size in pixels (its bits, 0 none), kept without the engine's lock.
static HUD_W: AtomicU32 = AtomicU32::new(0);
static HUD_H: AtomicU32 = AtomicU32::new(0);

fn hud() -> Option<[f32; 2]> {
    let (w, h) = (f32::from_bits(HUD_W.load(Ordering::Relaxed)), f32::from_bits(HUD_H.load(Ordering::Relaxed)));
    (w > 0.0 && h > 0.0).then_some([w, h])
}

// ---- availability ----

/// Whether the game build has the map sites placed (the `map.*` features are absent otherwise).
#[must_use]
pub fn available() -> bool {
    SITES.iter().all(|s| game_sites::placed(s)) && Location::minimap_class.addr() != 0
}

/// Whether a marker's `Picture::Game` is drawn (the game's texture bound on its icon): otherwise it shows the game's
/// own place icon.
#[must_use]
pub fn game_pictures_available() -> bool {
    markers_available() && pictures::available()
}

/// Whether a marker's `Picture::Texture` (a mod's PNG) is drawn: the host makes it textures the game's bind takes, bound
/// as the game's pictures are (`pictures::host`). Otherwise such a marker shows the game's place icon, and the API
/// refuses the files.
#[must_use]
pub fn host_pictures_available() -> bool {
    game_pictures_available() && pictures::host::available()
}

/// A mod's PNG's pixels for `Picture::Texture(key)` (RGBA8, width, height, rows top first), or `None`: let go. Until
/// they are given, its markers show the game's place icon.
pub fn set_picture(key: u64, pixels: Option<(u32, u32, &[u8])>) {
    pictures::host::set(key, pixels);
}

/// A mod's PNG no layer names now, held: its textures let go for other pictures, its pixels kept for its next naming.
pub fn rest_picture(key: u64) {
    pictures::host::rest(key);
}

/// Whether the markers' room (the grown pools) is placed: markers are drawn only with it.
#[must_use]
pub fn markers_available() -> bool {
    available() && POOL_SITES.iter().all(|s| game_sites::placed(s))
}

// ---- the screens ----

/// Whether `vtable` is UIMapMenuScreen's (the location `minimap.class`), which runs both maps.
#[must_use]
pub fn is_map_vtable(vtable: u64) -> bool {
    let class = Location::minimap_class.addr();
    class != 0 && vtable == class
}

/// Whether `screen` is a map screen (UIMapMenuScreen) now.
#[must_use]
pub fn is_map_screen(screen: u64) -> bool {
    game::is_map_screen(screen)
}

/// Whether a map screen draws the minimap now (its IsMiniMap byte is 1).
#[must_use]
pub fn is_minimap(screen: u64) -> bool {
    lm::SCREEN_IS_MINIMAP.read(screen) == Some(1)
}

impl Engine {
    fn rec(&mut self, screen: u64) -> &mut Rec {
        self.screens.retain(|r| r.screen == screen || game::is_map_screen(r.screen));
        if let Some(i) = self.screens.iter().position(|r| r.screen == screen) {
            return &mut self.screens[i];
        }
        if self.screens.len() >= SCREENS {
            self.screens.remove(0);
        }
        self.screens.push(Rec { screen, ..Rec::default() });
        self.screens.last_mut().expect("just pushed")
    }

    /// The screen of a kind now, the latest drawn first.
    fn of(&self, kind: MapKind) -> Option<&Rec> {
        self.screens
            .iter()
            .filter(|r| r.icons != 0 && game::is_map_screen(r.screen) && game::kind(r.screen) == Some(kind))
            .filter(|r| game::icons(r.screen) == Some(r.icons))
            .max_by_key(|r| drawn_at(r.icons).unwrap_or(i64::MIN))
    }

    /// The record a question about `page` reads ([`screen_showing`]), of the screens as [`Engine::of`] takes them: a
    /// map screen whose icons now are the record's (#4048: a pause map's record kept after it closed, its screen still
    /// a map's, is not one).
    fn showing(&self, page: &str, on: Option<MapKind>) -> Option<usize> {
        let showing = self
            .screens
            .iter()
            .enumerate()
            .filter(|(_, r)| {
                r.page == page
                    && r.icons != 0
                    && game::is_map_screen(r.screen)
                    && game::icons(r.screen) == Some(r.icons)
            })
            .map(|(i, r)| (i, game::kind(r.screen), open(r)));
        screen_showing(showing, on)
    }

    fn screen(&self, kind: MapKind) -> Option<Screen> {
        let r = self.of(kind)?;
        let open = open(r);
        Some(Screen {
            kind,
            page: game::page(r.icons),
            floor: game::floor(r.icons),
            view: game::view(r.screen, kind),
            open,
        })
    }

    /// The icon update's work: a mod's markers or overrides, or what a screen still holds of them (markers in its
    /// place list, ticks to give back) until its next update has taken them away.
    fn need(&self) {
        let on = !self.store.is_empty()
            || !self.overrides.is_empty()
            || self.screens.iter().any(|r| r.holds_game_state() && game::is_map_screen(r.screen));
        NEED.store(on, Ordering::Relaxed);
    }

    /// The panes of a screen's layout by name (read once a layout).
    fn panes_of(&mut self, screen: u64) -> Option<&HashMap<String, u64>> {
        let table = game::pane_table(screen)?;
        if !self.panes.contains_key(&table) {
            let p = game::panes(table);
            if p.is_empty() {
                return None;
            }
            if self.panes.len() > 8 {
                self.panes.clear();
            }
            self.panes.insert(table, p);
        }
        self.panes.get(&table)
    }

    /// Map space to HUD pixels on the screen of `kind`, the screen and its icons.
    fn to_hud(&self, kind: MapKind) -> Option<(geom::Affine, u64, u64)> {
        let hud = hud()?;
        let r = self.of(kind)?;
        let m = game::map_to_layout(r.screen, r.icons)?.then(&geom::layout_to_hud(hud));
        Some((m, r.screen, r.icons))
    }

    fn placement(&mut self, kind: MapKind) -> Option<Placement> {
        let hud = hud()?;
        let (m, screen, _) = self.to_hud(kind)?;
        let names: &[&str] = if kind == MapKind::Minimap { &lm::MINIMAP_CLIPS } else { &lm::PAUSE_CLIPS };
        let full = Rect { x: 0.0, y: 0.0, w: hud[0], h: hud[1] };
        let clip = match self.panes_of(screen) {
            Some(panes) => {
                let rects: Vec<Rect> = names
                    .iter()
                    .filter_map(|n| panes.get(*n))
                    .filter_map(|&p| game::pane(p))
                    .filter_map(|p| geom::pane_rect(&p.m, p.size, hud))
                    .collect();
                rects.into_iter().try_fold(full, geom::intersect)
            }
            None => Some(full),
        }?;
        let clip = if kind == MapKind::Pause { self.pause_area(screen, hud, clip).0 } else { clip };
        Some(Placement { clip, origin: [m.tx, m.ty], scale: [m.a, m.d], alpha: game::alpha(screen) })
    }

    /// The pause map's area: `clip` (its icons' clip, the whole screen) narrowed to its parchment ([`lm::PAUSE_AREA`])
    /// and to the side of each of its own controls the map is on ([`lm::PAUSE_LEFT`] ...), those drawn; and what it
    /// was narrowed by, for the log.
    fn pause_area(&mut self, screen: u64, hud: [f32; 2], clip: Rect) -> (Rect, String) {
        let Some(panes) = self.panes_of(screen) else { return (clip, "no panes".into()) };
        let rect = |name: &str| -> Option<Rect> {
            let &at = panes.get(name)?;
            if lm::PANE_FLAGS.read(at).is_none_or(|f| f & 1 == 0) {
                return None;
            }
            let p = game::pane(at)?;
            geom::pane_rect(&p.m, p.size, hud)
        };
        let mut out = clip;
        let mut by = Vec::new();
        for n in lm::PAUSE_AREA {
            if let Some(r) = rect(n).filter(|r| r.w < hud[0] * 0.98 || r.h < hud[1] * 0.98)
                && let Some(i) = geom::intersect(out, r)
            {
                out = i;
                by.push(format!("{n} {:.0},{:.0} {:.0}x{:.0}", r.x, r.y, r.w, r.h));
            }
        }
        // (a control narrows the area only from its own side of the screen: a third of it in)
        let sides: [(&[&str], u8); 4] =
            [(&lm::PAUSE_LEFT, 0), (&lm::PAUSE_RIGHT, 1), (&lm::PAUSE_TOP, 2), (&lm::PAUSE_BOTTOM, 3)];
        for (names, side) in sides {
            for n in names {
                let Some(r) = rect(n) else { continue };
                let (cx, cy) = (r.x + r.w / 2.0, r.y + r.h / 2.0);
                let (x0, y0, x1, y1) = (out.x, out.y, out.x + out.w, out.y + out.h);
                let (nx0, ny0, nx1, ny1) = match side {
                    0 if cx < hud[0] / 3.0 => (x0.max(r.x + r.w), y0, x1, y1),
                    1 if cx > hud[0] * 2.0 / 3.0 => (x0, y0, x1.min(r.x), y1),
                    2 if cy < hud[1] / 3.0 => (x0, y0.max(r.y + r.h), x1, y1),
                    3 if cy > hud[1] * 2.0 / 3.0 => (x0, y0, x1, y1.min(r.y)),
                    _ => continue,
                };
                if nx1 - nx0 >= hud[0] / 4.0 && ny1 - ny0 >= hud[1] / 4.0 {
                    out = Rect { x: nx0, y: ny0, w: nx1 - nx0, h: ny1 - ny0 };
                    by.push(format!("{n} {:.0},{:.0} {:.0}x{:.0}", r.x, r.y, r.w, r.h));
                }
            }
        }
        // (the pause menu's own, of the panel's frame (`MenuOverlay_00`), not this layout: its tab bar across the top and
        //  its button hints at the bottom)
        let (top, bottom, menu_by) = self.menu_bars(hud);
        let (y0, y1) = (top.map_or(out.y, |t| out.y.max(t)), bottom.map_or(out.y + out.h, |b| (out.y + out.h).min(b)));
        if y1 - y0 >= hud[1] / 4.0 && (y0 != out.y || y1 != out.y + out.h) {
            out = Rect { x: out.x, y: y0, w: out.w, h: y1 - y0 };
            by.extend(menu_by);
        }
        let note = if by.is_empty() { "nothing".to_owned() } else { by.join(", ") };
        (out, note)
    }

    /// The pause menu's bars round the map, read from the panel's frame as it is drawn now ([`crate::menus::panel_frame`]):
    /// where its tab bar ends (the bottom of its drawn panes that span a third of the screen across from its top edge,
    /// in its top quarter; else its band as the menus' clicks measure it, [`tab_bar_bottom`]) and where its button hints
    /// start (the top of its guides shown in the bottom third, and of its drawn panes in the bottom quarter that reach the
    /// bottom tenth: the hints' bar and their keys); with what each was read from, for the log. None of either while the
    /// frame is not running.
    fn menu_bars(&mut self, hud: [f32; 2]) -> (Option<f32>, Option<f32>, Vec<String>) {
        let Some(frame) = crate::menus::panel_frame() else { return (None, None, Vec::new()) };
        let (w, h) = (hud[0], hud[1]);
        let (mut top, mut bottom, mut by) = (None::<f32>, None::<f32>, Vec::new());
        let to = geom::layout_to_hud(hud);
        for g in crate::menus::panel_guides(frame) {
            let (a, b) = (to.apply([g[0], g[1]]), to.apply([g[2], g[3]]));
            let r = Rect { x: a[0].min(b[0]), y: a[1].min(b[1]), w: (b[0] - a[0]).abs(), h: (b[1] - a[1]).abs() };
            if r.y + r.h / 2.0 > h * 2.0 / 3.0 {
                bottom = Some(bottom.map_or(r.y, |v| v.min(r.y)));
                by.push(format!("a hint {:.0},{:.0} {:.0}x{:.0}", r.x, r.y, r.w, r.h));
            }
        }
        if let Some(panes) = self.panes_of(frame) {
            let mut bars: Vec<(String, Rect)> = panes
                .iter()
                .filter(|(_, at)| lm::PANE_FLAGS.read(**at).is_some_and(|f| f & 1 != 0))
                .filter_map(|(n, &at)| {
                    Some((n.clone(), game::pane(at).and_then(|p| geom::pane_rect(&p.m, p.size, hud))?))
                })
                .filter(|(_, r)| r.h < h / 4.0)
                .collect();
            bars.sort_by(|a, b| a.0.cmp(&b.0));
            // (a bar pane drawn across the top's bottom, else the tab bar's band as the menus' clicks have it: its tabs
            //  are parts with no box of their own; at the bottom, every pane drawn there, the hints' keys too)
            for (n, r) in bars {
                if r.w >= w / 3.0 && r.y <= h * 0.05 && r.y + r.h <= h / 4.0 {
                    top = Some(top.map_or(r.y + r.h, |v| v.max(r.y + r.h)));
                    by.push(format!("{n} {:.0},{:.0} {:.0}x{:.0}", r.x, r.y, r.w, r.h));
                } else if r.y + r.h >= h * 0.9 && r.y >= h * 3.0 / 4.0 {
                    bottom = Some(bottom.map_or(r.y, |v| v.min(r.y)));
                    by.push(format!("{n} {:.0},{:.0} {:.0}x{:.0}", r.x, r.y, r.w, r.h));
                }
            }
        }
        if top.is_none() {
            let y = tab_bar_bottom(hud);
            top = Some(y);
            by.push(format!("the tab bar to {y:.0}"));
        }
        (top, bottom, by)
    }

    /// Every pane of a screen's layout as it is drawn now (its rect, or why none), once a layout, for a run's log.
    fn panes_note(&mut self, screen: u64, hud: [f32; 2]) -> Option<String> {
        let table = game::pane_table(screen)?;
        if !self.noted.insert(table) {
            return None;
        }
        let panes = self.panes_of(screen)?;
        let mut names: Vec<(&String, &u64)> = panes.iter().collect();
        names.sort();
        let list: Vec<String> = names
            .into_iter()
            .map(|(n, &at)| {
                let shown = lm::PANE_FLAGS.read(at).is_some_and(|f| f & 1 != 0);
                match game::pane(at).and_then(|p| geom::pane_rect(&p.m, p.size, hud)) {
                    Some(r) => format!(
                        "{n}{} {:.0},{:.0} {:.0}x{:.0}",
                        if shown { "" } else { "(hidden)" },
                        r.x,
                        r.y,
                        r.w,
                        r.h
                    ),
                    None => format!("{n}{} -", if shown { "" } else { "(hidden)" }),
                }
            })
            .collect();
        Some(list.join("; "))
    }

    /// Why [`Self::placement`] has none, or what it read: the HUD size, each clip pane's rect
    /// (or that the layout has no such pane), and the screen's state; for a run's log.
    fn placement_note(&mut self, kind: MapKind) -> String {
        let Some(hud) = hud() else { return "no HUD size yet".into() };
        let Some((_, screen, _)) = self.to_hud(kind) else { return format!("HUD {hud:?}, no map transform") };
        let names: &[&str] = if kind == MapKind::Minimap { &lm::MINIMAP_CLIPS } else { &lm::PAUSE_CLIPS };
        let state = lm::SCREEN_STATE.read(screen);
        // (no transform: it moves as the map scrolls, and the line is logged as it changes)
        let mut out = format!("HUD {hud:?}, state {state:?}");
        match self.panes_of(screen) {
            None => out.push_str(", no panes read"),
            Some(panes) => {
                let panes = panes.clone();
                for n in names {
                    match panes.get(*n).map(|&p| (p, game::pane(p))) {
                        None => out.push_str(&format!(", {n}: no such pane")),
                        Some((_, None)) => out.push_str(&format!(", {n}: unread")),
                        Some((_, Some(p))) => match geom::pane_rect(&p.m, p.size, hud) {
                            Some(r) => out.push_str(&format!(", {n}: {:.0},{:.0} {:.0}x{:.0}", r.x, r.y, r.w, r.h)),
                            None => out.push_str(&format!(", {n}: size {:?}, under a pixel", p.size)),
                        },
                    }
                }
            }
        }
        if kind == MapKind::Pause {
            let full = Rect { x: 0.0, y: 0.0, w: hud[0], h: hud[1] };
            let (r, by) = self.pause_area(screen, hud, full);
            out.push_str(&format!(", the area {:.0},{:.0} {:.0}x{:.0} by {by}", r.x, r.y, r.w, r.h));
            // (the pause menu's frame's panes too, once a layout: its tab bar's and its hints' names)
            if let Some(frame) = crate::menus::panel_frame() {
                match self.panes_note(frame, hud) {
                    Some(all) => {
                        for chunk in all.split("; ").collect::<Vec<_>>().chunks(12) {
                            host_sys::log::info(&format!("map: the pause menu's frame's panes: {}", chunk.join("; ")));
                        }
                    }
                    None if game::pane_table(frame).is_none() => out.push_str(", the menu's frame: no layout read"),
                    None => {}
                }
            } else {
                out.push_str(", the menu's frame not running");
            }
            if let Some(all) = self.panes_note(screen, hud) {
                // (in lines the log keeps whole)
                let mut line = String::new();
                for p in all.split("; ") {
                    if line.len() + p.len() > 800 {
                        host_sys::log::info(&format!("map: the pause map's panes: {line}"));
                        line.clear();
                    }
                    if !line.is_empty() {
                        line.push_str("; ");
                    }
                    line.push_str(p);
                }
                host_sys::log::info(&format!("map: the pause map's panes: {line}"));
            }
        }
        out
    }

    /// The targets on the open pause map: the markers its place list holds now (those it had room for, as written)
    /// and the game's icons it draws, each where it is drawn, those on the map's visible area.
    fn targets(&mut self) -> Vec<(Target, [f32; 2])> {
        let Some(clip) = self.placement(MapKind::Pause).map(|p| p.clip) else { return Vec::new() };
        let Some((m, _, icons)) = self.to_hud(MapKind::Pause) else { return Vec::new() };
        let page = game::page(icons);
        let floor = game::floor(icons);
        let placed = self.screens.iter().find(|r| r.icons == icons).map(|r| r.placed.clone()).unwrap_or_default();
        let icons: Vec<GameIcon> = self
            .game_icons(&page, Some(MapKind::Pause))
            .into_iter()
            .filter(|g| g.drawn.is_some() && (g.spot.floor.is_none() || floor.is_none() || g.spot.floor == floor))
            .collect();
        visible_targets(&placed, icons, &m, clip)
    }

    fn game_icons(&mut self, page: &str, on: Option<MapKind>) -> Vec<GameIcon> {
        let Some(raw) = self.loaded.get(page).cloned() else { return Vec::new() };
        // (the live icons of a screen showing the page, for the map and the compass held)
        let rec = self.showing(page, on).map(|i| &self.screens[i]);
        let live = rec.map(|r| r.icons);
        // (as the screen showing it draws it)
        let screen = on.or_else(|| rec.and_then(|r| game::kind(r.screen))).unwrap_or(MapKind::Pause);
        // (drawn by an open screen on an area page: the world page fades the area's icons out, still laid out)
        let drawing =
            rec.filter(|r| open(r) && game::kind(r.screen).is_some_and(|k| game::view(r.screen, k) == MapView::Area));
        let to_page = drawing.and_then(|r| game::map_to_layout(r.screen, r.icons)).and_then(|m| m.inverse());
        let top = drawing.and_then(|r| game::root_pane(r.screen));
        let reads = &mut self.drawn_reads;
        reads.start();
        let mut drawn =
            |i: &game::RawIcon| Some(to_page?.apply(game::drawn(live?, top?, i.kind, i.index, &mut *reads)?));
        let flags = crate::flags::GameData::current();
        let tick_flags = &mut self.tick_flags;
        raw.iter()
            .map(|i| {
                let taken = i.taken_by.is_some_and(|by| tick_taken(flags, by, tick_flags));
                // (only what a site makes the game draw: [`Overrides::honoured`])
                let (show, forced_done) = self.overrides.honoured(screen, i.kind, i.id);
                let game_shown = match i.kind {
                    GameIconKind::Chest | GameIconKind::Boss | GameIconKind::Tablet => live.is_none_or(|icons| {
                        lm::ICONS_MAP_HELD.read(icons).unwrap_or(0) != 0
                            && lm::ICONS_COMPASS.read(icons).unwrap_or(0) != 0
                    }),
                    // (the minimap draws no tick of the game's but those an override shows always: `map.minimapTicks`)
                    GameIconKind::Skull | GameIconKind::Heart if screen == MapKind::Minimap => false,
                    GameIconKind::Heart => !i.game_hidden,
                    GameIconKind::Facility => i.found_by.is_none_or(|by| place_found(flags, by)),
                    _ => true,
                };
                // (the game draws a tick only once it is taken, whatever an override says)
                let drawable = taken || !matches!(i.kind, GameIconKind::Skull | GameIconKind::Heart);
                let shown = drawable
                    && match show {
                        Show::Game => game_shown,
                        Show::Always => true,
                        Show::Never => false,
                    };
                let game_done = match i.kind {
                    GameIconKind::Chest => flags.and_then(|f| f.bool(crate::flags::chest_flag(i.id))).unwrap_or(false),
                    GameIconKind::Skull | GameIconKind::Heart => taken,
                    _ => false,
                };
                GameIcon {
                    kind: i.kind,
                    placement: (i.id != 0).then(|| format!("{:016x}", i.id)),
                    spot: Spot { page: page.to_owned(), xz: i.xz, floor: i.floor },
                    shown,
                    done: forced_done.unwrap_or(game_done),
                    drawn: if shown { drawn(i) } else { None },
                }
            })
            .collect()
    }

    /// The icon update's work on a screen: the mods' markers into its place list, the ticks' overrides. What it
    /// hands back is the pictures to bind (outside the lock: they call the game).
    fn update(&mut self, icons: u64) -> Option<Arc<Vec<pictures::Job>>> {
        let i = self.screens.iter().position(|r| r.icons == icons)?;
        let screen = self.screens[i].screen;
        let kind = game::kind(screen)?;
        let floor = game::floor(icons);
        let (generation, over_gen) = (self.generation, self.over_gen);
        let (pages, overrides) = (self.pages.clone(), self.overrides.clone());
        let r = &mut self.screens[i];
        // ---- the markers ----
        let want = (generation, kind, floor);
        let stale = r.filled.is_none_or(|(g, k, f, _)| (g, k, f) != want);
        if stale && markers_available() {
            let room = game::place_room(icons).saturating_sub(r.game_places) as usize;
            let list = pages.get(&r.page).map(|l| layers::shown(l, kind, floor, room)).unwrap_or_default();
            // (a done badge for each done marker of a game picture, after them all, in the room left: the tick over it)
            let badged: Vec<usize> = if pictures::host::available() {
                (0..list.len())
                    .filter(|&n| pictures::wants_badge(&list[n].marker))
                    .take(room.saturating_sub(list.len()))
                    .collect()
            } else {
                Vec::new()
            };
            let had = r.filled.map_or(0, |f| f.3);
            let mut wrote = 0;
            if !list.is_empty() || r.used > 0 {
                let mut fills: Vec<game::Fill> = list
                    .iter()
                    .enumerate()
                    .map(|(n, p)| game::Fill {
                        id: MARKER_ID | (u64::from(badge_frame(&p.marker)) << BADGE_SHIFT) | n as u64,
                        xz: p.marker.spot.xz,
                        floor: p.marker.spot.floor.or(floor).unwrap_or(0),
                        kind: MARKER_TYPE,
                    })
                    .collect();
                for &n in &badged {
                    let m = &list[n].marker;
                    fills.push(game::Fill {
                        id: MARKER_ID | fills.len() as u64,
                        xz: m.spot.xz,
                        floor: m.spot.floor.or(floor).unwrap_or(0),
                        kind: MARKER_TYPE,
                    });
                }
                for n in fills.len()..r.used {
                    fills.push(game::Fill {
                        id: MARKER_ID | n as u64,
                        xz: PUT_AWAY,
                        floor: floor.unwrap_or(0),
                        kind: MARKER_TYPE,
                    });
                }
                if game::write_places(icons, r.game_places, &fills) {
                    wrote = list.len();
                    r.used = fills.len();
                    let mut jobs = pictures::jobs(r.game_places, &list);
                    let of: Vec<(u64, f32)> =
                        badged.iter().map(|&n| (r.game_places + n as u64, list[n].marker.scale)).collect();
                    jobs.extend(pictures::badge_jobs(r.game_places + list.len() as u64, &of));
                    r.pics = Arc::new(jobs);
                    r.placed = Arc::new(
                        list.iter().map(|p| ((*p.layer).clone(), p.marker.id.clone(), p.marker.spot.xz)).collect(),
                    );
                    if had != wrote {
                        host_sys::log::info(&format!("map: {wrote} marker(s) on {} ({kind:?})", r.page));
                    }
                } else {
                    host_sys::log::warn(&format!(
                        "map: the markers of {} were not written ({} of room {room})",
                        r.page,
                        fills.len()
                    ));
                }
            }
            if wrote == 0 {
                r.pics = Arc::default();
                r.placed = Arc::default();
            }
            r.filled = Some((generation, kind, floor, wrote));
        }
        // ---- the game's places (shops, facilities): one an override hides put away, as an unused marker's entry ----
        if r.places_for != Some(over_gen) {
            r.places_for = Some(over_gen);
            let raw = r.raw.clone();
            for i in raw.iter().filter(|i| i.kind == GameIconKind::Facility) {
                let hide = overrides.decide(kind, i.kind, i.id).0 == Show::Never;
                match (hide, r.places_hidden.get(&i.at).copied()) {
                    (true, None) => {
                        if lm::SPOT_X.write(i.at, PUT_AWAY[0]) && lm::SPOT_Z.write(i.at, PUT_AWAY[1]) {
                            r.places_hidden.insert(i.at, i.xz);
                        }
                    }
                    (false, Some(xz)) => {
                        let _ = lm::SPOT_X.write(i.at, xz[0]) && lm::SPOT_Z.write(i.at, xz[1]);
                        r.places_hidden.remove(&i.at);
                    }
                    _ => {}
                }
            }
        }
        // ---- the ticks ----
        // (the minimap draws no tick of the game's: while an override draws some there, the others are hidden)
        let hide_game = kind == MapKind::Minimap && overrides.tick_always;
        if r.ticks_for != Some((over_gen, hide_game)) {
            r.ticks_for = Some((over_gen, hide_game));
            let raw = r.raw.clone();
            for t in raw.iter().filter(|t| matches!(t.kind, GameIconKind::Skull | GameIconKind::Heart)) {
                let show = match overrides.decide(kind, t.kind, t.id).0 {
                    Show::Game if hide_game => Show::Never,
                    s => s,
                };
                let (kind0, inv0) = r.ticks.get(&t.at).copied().unwrap_or_else(|| {
                    (lm::TICK_KIND.read(t.at).unwrap_or(0), lm::TICK_INVISIBLE.read(t.at).unwrap_or(0))
                });
                let want = match show {
                    Show::Game => None,
                    // (the game honours a tick's invisibility for a heart's kind only)
                    Show::Never => Some((lm::TICK_HEART, 1u8)),
                    Show::Always => Some((kind0, 0u8)),
                };
                match want {
                    Some((k, inv)) => {
                        r.ticks.entry(t.at).or_insert((kind0, inv0));
                        let _ = lm::TICK_KIND.write(t.at, k);
                        let _ = lm::TICK_INVISIBLE.write(t.at, inv);
                    }
                    None => {
                        if let Some((k, inv)) = r.ticks.remove(&t.at) {
                            let _ = lm::TICK_KIND.write(t.at, k);
                            let _ = lm::TICK_INVISIBLE.write(t.at, inv);
                        }
                    }
                }
            }
        }
        let pics = r.pics.clone();
        self.need();
        Some(pics)
    }
}

/// The cursor's targets: the markers placed and the game's icons drawn, each where it is drawn (`m`: page to HUD), those
/// on the map's visible area `clip`.
fn visible_targets(
    placed: &[(LayerKey, String, [f32; 2])],
    icons: Vec<GameIcon>,
    m: &geom::Affine,
    clip: Rect,
) -> Vec<(Target, [f32; 2])> {
    let mut out: Vec<(Target, [f32; 2])> = placed
        .iter()
        .map(|(layer, id, xz)| (Target::Marker { layer: layer.clone(), id: id.clone() }, m.apply(*xz)))
        .collect();
    out.extend(icons.into_iter().filter_map(|g| {
        let at = m.apply(g.drawn?);
        Some((Target::Game(g), at))
    }));
    out.retain(|(_, at)| geom::inside(clip, *at));
    out
}

/// The map screen of a kind, as it is this frame.
#[must_use]
pub fn screen(kind: MapKind) -> Option<Screen> {
    if !available() {
        return None;
    }
    with(|e| e.screen(kind))
}

/// Changes since the last call (the services' frame step calls it once a frame). The cursor takes its step here too.
pub fn take_changes() -> Vec<ScreenChange> {
    if !consumed() || !available() {
        return Vec::new();
    }
    with(|e| {
        let mut out = Vec::new();
        for kind in [MapKind::Pause, MapKind::Minimap] {
            let now = e.screen(kind);
            let was = e.last.get(&key(kind)).cloned();
            match now {
                Some(now) if was.as_ref() != Some(&now) => {
                    e.last.insert(key(kind), now.clone());
                    out.push(ScreenChange { now, was });
                }
                Some(_) => {}
                None => {
                    // (a screen gone: told as closed once, then forgotten)
                    if let Some(w) = e.last.remove(&key(kind))
                        && w.open
                    {
                        out.push(ScreenChange { now: Screen { open: false, ..w.clone() }, was: Some(w) });
                    }
                }
            }
        }
        if FLOOR_ASK.load(Ordering::Relaxed) != NO_FLOOR && !e.screen(MapKind::Pause).is_some_and(|s| s.open) {
            FLOOR_ASK.store(NO_FLOOR, Ordering::Relaxed);
        }
        cursor_step(e);
        out
    })
}

/// A page's frame as the maps' files give it, read (`content`'s readers, for the pages a mod asks of): `Some`, the
/// frame [`page_at`] finds a point's page and floor by; `None`, the files have no frame of the page, so no point is
/// on it. A page never given is not read yet: a point is taken to be on it while a screen has it loaded.
pub fn set_page_frame(page: &str, frame: Option<PageFrame>) {
    let frame = frame.filter(|f| f.x.iter().chain(&f.z).all(|v| v.is_finite()));
    with(|e| {
        if e.frames.len() >= 256 && !e.frames.contains_key(page) {
            e.frames.clear();
        }
        e.frames.insert(page.to_owned(), frame);
    });
}

impl PageFrame {
    /// Whether the point's X and Z are on the page.
    fn holds(&self, pos: [f32; 3]) -> bool {
        let within = |v: f32, r: [f32; 2]| v >= r[0].min(r[1]) && v <= r[0].max(r[1]);
        within(pos[0], self.x) && within(pos[2], self.z)
    }

    /// The floor a height is on: the highest whose start is at or below it (the lowest below them all). `None` with
    /// no floors.
    fn floor_at(&self, y: f32) -> Option<i32> {
        let lowest = self.floors.iter().min_by(|a, b| a.1.total_cmp(&b.1)).map(|f| f.0);
        self.floors.iter().filter(|f| f.1 <= y).max_by(|a, b| a.1.total_cmp(&b.1)).map(|f| f.0).or(lowest)
    }

    /// Its area, for the smallest page holding a point.
    fn area(&self) -> f32 {
        (self.x[1] - self.x[0]).abs() * (self.z[1] - self.z[0]).abs()
    }
}

/// The page (and floor) a world position is on: on `map` when given, else the page a map screen has loaded (the
/// minimap's first), else the smallest page given a frame ([`set_page_frame`]) that holds it. With a frame, `None`
/// where the page does not hold the point, and the floor is found by its height; without, the point is taken to be
/// on the page, its floor the one shown while a screen has the page loaded.
#[must_use]
pub fn page_at(pos: [f32; 3], map: Option<&str>) -> Option<(String, Option<i32>)> {
    if !pos.iter().all(|v| v.is_finite()) {
        return None;
    }
    with(|e| {
        let on = |e: &Engine, page: &str| -> Option<(String, Option<i32>)> {
            if page.is_empty() {
                return None;
            }
            match e.frames.get(page) {
                Some(Some(f)) => f.holds(pos).then(|| (page.to_owned(), f.floor_at(pos[1]))),
                // (read: the files have no frame of it)
                Some(None) => None,
                None => {
                    let floor = e.screens.iter().find(|r| r.page == page).and_then(|r| game::floor(r.icons));
                    Some((page.to_owned(), floor))
                }
            }
        };
        if let Some(m) = map {
            return on(e, m);
        }
        let loaded: Vec<String> = [MapKind::Minimap, MapKind::Pause]
            .into_iter()
            .filter_map(|k| e.of(k).map(|r| game::page(r.icons)))
            .collect();
        if let Some(hit) = loaded.iter().find_map(|p| on(e, p)) {
            return Some(hit);
        }
        let best = e
            .frames
            .iter()
            .filter_map(|(p, f)| Some((p, f.as_ref()?)))
            .filter(|(_, f)| f.holds(pos))
            .min_by(|a, b| a.1.area().total_cmp(&b.1.area()).then_with(|| a.0.cmp(b.0)))
            .map(|(p, _)| p.clone())?;
        on(e, &best)
    })
}

/// World position → the page's map space: the world's X and Z in metres. The game keeps its own icons' spots so
/// (a chest's is its placement's Translate) and moves the page's picture over them by its frame (the icons' origin,
/// scale and offset: `map_to_layout`), so a page's map space is the world's on every page.
#[must_use]
pub fn world_to_page(page: &str, pos: [f32; 3]) -> Option<[f32; 2]> {
    (!page.is_empty() && pos[0].is_finite() && pos[2].is_finite()).then_some([pos[0], pos[2]])
}

/// How many more markers fit on a page, every mod's layers together but `except` (a layer about to be replaced):
/// the screens have room for [`MAX_MARKERS_PER_PAGE`] a page, and [`set_layer`] refuses a layer that would pass it.
#[must_use]
pub fn page_room(page: &str, except: Option<&LayerKey>) -> usize {
    with(|e| MAX_MARKERS_PER_PAGE.saturating_sub(e.store.on_page(page, except)))
}

// ---- the markers ----

/// Replace a layer's markers (diffed by id). Errors name the limit that was hit.
pub fn set_layer(key: &LayerKey, markers: Vec<Marker>) -> Result<(), &'static str> {
    if !available() {
        return Err("map not available");
    }
    with(|e| {
        let d = e.store.set(key, markers)?;
        if d.any() {
            republish(e);
        }
        Ok(())
    })
}

/// Several layers changed in one go (the services' frame end): `removed` dropped and each of `layers` replaced, the
/// limits checked by the result, so changes that only pass through a page over its room one at a time are taken;
/// published once. Errors name the limit hit (nothing changed).
pub fn set_layers(removed: &[LayerKey], layers: Vec<(LayerKey, Vec<Marker>)>) -> Result<(), &'static str> {
    if !available() {
        return Err("map not available");
    }
    with(|e| {
        if e.store.set_many(removed, layers)? {
            republish(e);
        }
        Ok(())
    })
}

fn republish(e: &mut Engine) {
    e.pages = Arc::new(e.store.pages());
    e.generation += 1;
    e.need();
}

/// A marker's spot as last set, whatever its state: its layer by owner and name (`order` aside). The UI's map anchors
/// follow it.
#[must_use]
pub fn marker_spot(owner: u32, layer: &str, id: &str) -> Option<Spot> {
    with(|e| e.store.spot(owner, layer, id))
}

/// Drop a layer.
pub fn remove_layer(key: &LayerKey) {
    with(|e| {
        if e.store.remove(key) {
            republish(e);
        }
    });
}

/// Drop every layer of a mod (when it stops), and its want of the cursor.
pub fn remove_owner(owner: u32) {
    let on = with(|e| {
        if e.store.remove_owner(owner) {
            republish(e);
        }
        e.cursor.want(owner, false, false);
        e.cursor.on()
    });
    CURSOR_ON.store(on, Ordering::Relaxed);
    crate::pad::watch_for_map(on);
}

// ---- the game's own icons ----

/// One map screen's overrides.
#[derive(Debug, Default, PartialEq)]
struct Table {
    kinds: HashMap<u8, (Show, Option<bool>)>,
    placements: HashMap<u64, (Show, Option<bool>)>,
}

/// The overrides, as the sites read them: a table for each screen (an override for both is in both), so a mod whose
/// rule differs between the pause map and the minimap has each drawn from the frame that screen opens (#4048: one table
/// for both, changed at `map.changed`, drew the other screen's rule for that frame).
#[derive(Debug, Default, PartialEq)]
struct Overrides {
    /// The pause map's, the minimap's ([`screen_at`]).
    screens: [Table; 2],
    /// Some tick may be drawn always on the minimap (a tick kind's override, or any placement's): its ticks are drawn
    /// then, the others hidden.
    tick_always: bool,
}

fn kind_key(k: GameIconKind) -> u8 {
    k as u8
}

/// A screen's table in [`Overrides::screens`].
fn screen_at(k: MapKind) -> usize {
    match k {
        MapKind::Pause => 0,
        MapKind::Minimap => 1,
    }
}

thread_local! {
    /// The screen whose icons this thread updates now (set at `map.iconUpdate`, the sites of the overrides run inside
    /// the update): which table they read. The pause map's before any.
    static DRAWING: Cell<MapKind> = const { Cell::new(MapKind::Pause) };
}

impl Overrides {
    fn is_empty(&self) -> bool {
        self.screens.iter().all(|t| t.kinds.is_empty() && t.placements.is_empty())
    }
    /// How an icon shows on `screen`, and its done look forced (a placement's override over its kind's).
    fn decide(&self, screen: MapKind, kind: GameIconKind, id: u64) -> (Show, Option<bool>) {
        let t = &self.screens[screen_at(screen)];
        t.placements.get(&id).or_else(|| t.kinds.get(&kind_key(kind))).copied().unwrap_or((Show::Game, None))
    }

    /// What of [`Self::decide`] the game is made to draw (the rest is the game's own):
    ///
    /// | kind | `show` by kind | `show` by placement | `done` |
    /// |---|---|---|---|
    /// | chest | yes | yes | yes (`map.chestDone`) |
    /// | skull, heart (ticks) | yes, once taken | yes, once taken | no: a tick is the game's done mark itself |
    /// | boss | yes | yes (a page has one) | no |
    /// | tablet | yes | no: one switch draws all of a page's | no |
    /// | facility | yes (never: its entry put away) | yes | no |
    /// | other | no | no | no |
    fn honoured(&self, screen: MapKind, kind: GameIconKind, id: u64) -> (Show, Option<bool>) {
        match kind {
            GameIconKind::Chest => self.decide(screen, kind, id),
            GameIconKind::Skull | GameIconKind::Heart | GameIconKind::Boss | GameIconKind::Facility => {
                (self.decide(screen, kind, id).0, None)
            }
            GameIconKind::Tablet => {
                (self.screens[screen_at(screen)].kinds.get(&kind_key(kind)).map_or(Show::Game, |o| o.0), None)
            }
            GameIconKind::Other => (Show::Game, None),
        }
    }
}

/// The overrides the sites read (a lock of its own, never held long).
static OVERRIDES: Mutex<Option<Arc<Overrides>>> = Mutex::new(None);
/// Some override is set (the sites' quick look).
static OVERRIDDEN: AtomicBool = AtomicBool::new(false);
/// The counters show their totals.
static TOTALS: AtomicBool = AtomicBool::new(false);

/// The overrides' generation: a site's thread takes [`OVERRIDES`]' lock only when it moved.
static OVERRIDES_GEN: AtomicU64 = AtomicU64::new(0);

thread_local! {
    /// The overrides as this thread last took them, and their generation.
    static OVERRIDES_SEEN: RefCell<(u64, Option<Arc<Overrides>>)> = const { RefCell::new((u64::MAX, None)) };
}

/// The overrides, for a site: a relaxed load while none is set; else the thread's own copy, taken again (the lock)
/// only when they changed.
fn overrides() -> Option<Arc<Overrides>> {
    if !OVERRIDDEN.load(Ordering::Relaxed) {
        return None;
    }
    let generation = OVERRIDES_GEN.load(Ordering::Acquire);
    OVERRIDES_SEEN.with(|seen| {
        let mut seen = seen.borrow_mut();
        if seen.0 != generation {
            *seen = (generation, lock(&OVERRIDES).clone());
        }
        seen.1.clone()
    })
}

/// The game's own icons on a page, as last loaded (empty until the page has been loaded once).
#[must_use]
pub fn game_icons(page: &str) -> Vec<GameIcon> {
    with(|e| e.game_icons(page, None))
}

impl Rec {
    /// What the icon update changed in the game's own lists and has to put back once nothing asks for it (#4048: a
    /// facility hidden by the last override, removed): markers written, ticks changed, places put away.
    fn holds_game_state(&self) -> bool {
        self.filled.is_some_and(|f| f.3 > 0) || !self.ticks.is_empty() || !self.places_hidden.is_empty()
    }
}

/// Whether the save has a tick's flag set, as the ticks' update reads it (`false` while there are no flags); a
/// Bool64bitKey flag's place is kept in `found` ([`Engine::tick_flags`]).
fn tick_taken(
    flags: Option<crate::flags::GameData>,
    by: game::TickFlag,
    found: &mut HashMap<u64, crate::flags::Bool64Cursor>,
) -> bool {
    let Some(f) = flags else { return false };
    match by {
        game::TickFlag::Placement(id) => f.bool64(id, found.entry(id).or_default()),
        game::TickFlag::Chest(id) => f.bool(crate::flags::chest_flag(id)),
        game::TickFlag::Bool(hash) => f.bool(hash),
    }
    .unwrap_or(false)
}

/// Whether the save has a place found, as the place update reads it (`false` while there are no flags): the Bool its
/// name names (a name no Bool holds is drawn: the game's BoolArray and BoolExp flags hold none), and for a carpenter's
/// place [`lm::CARPENTERS_LEFT`] not 0 too.
fn place_found(flags: Option<crate::flags::GameData>, by: game::PlaceFlag) -> bool {
    let Some(f) = flags else { return false };
    f.bool(by.name).is_none_or(|found| {
        found
            && (!by.carpenter
                || f.number(crate::flags::FlagKind::Int, lm::CARPENTERS_LEFT).is_some_and(|left| left != 0))
    })
}

/// Of the screen records showing a page (index, kind, drawn in the last presents), the one a question about `on`
/// reads: `on`'s; else the one on screen now, the pause map's before the minimap's, whichever record was made first
/// (#4048: the minimap's record, made first, answered for the pause map; a pause map's record kept after it closed
/// answered while only the minimap showed); else the pause map's before the minimap's.
fn screen_showing(showing: impl Iterator<Item = (usize, Option<MapKind>, bool)>, on: Option<MapKind>) -> Option<usize> {
    let showing: Vec<_> = showing.collect();
    let of = |k: MapKind, open_only: bool| {
        showing.iter().find(|(_, s, open)| *s == Some(k) && (*open || !open_only)).map(|(i, ..)| *i)
    };
    match on {
        Some(k) => of(k, false),
        None => of(MapKind::Pause, true)
            .or_else(|| of(MapKind::Minimap, true))
            .or_else(|| of(MapKind::Pause, false))
            .or_else(|| of(MapKind::Minimap, false)),
    }
}

/// Set the overrides (replaces the previous set). The counters' totals switch rides along.
pub fn set_overrides(overrides: Vec<Override>, totals: bool) {
    let mut o = Overrides::default();
    for v in overrides {
        let screens: &[usize] = match v.on {
            None => &[0, 1],
            Some(k) => &[screen_at(k)],
        };
        for &s in screens {
            let t = &mut o.screens[s];
            match &v.select {
                IconSelector::Kind(k) => {
                    t.kinds.insert(kind_key(*k), (v.show, v.done));
                }
                IconSelector::Placement(p) => {
                    if let Ok(id) = u64::from_str_radix(p, 16) {
                        t.placements.insert(id, (v.show, v.done));
                    }
                }
            }
        }
    }
    let ticks = [GameIconKind::Skull, GameIconKind::Heart];
    let mini = &o.screens[screen_at(MapKind::Minimap)];
    o.tick_always = ticks.iter().any(|k| mini.kinds.get(&kind_key(*k)).is_some_and(|v| v.0 == Show::Always))
        || mini.placements.values().any(|v| v.0 == Show::Always);
    TOTALS.store(totals, Ordering::Relaxed);
    with(|e| {
        if *e.overrides == o {
            return;
        }
        let o = Arc::new(o);
        *lock(&OVERRIDES) = Some(o.clone());
        OVERRIDES_GEN.fetch_add(1, Ordering::Release);
        OVERRIDDEN.store(!o.is_empty(), Ordering::Relaxed);
        e.overrides = o;
        e.over_gen += 1;
        e.need();
    });
}

// ---- where things are ----

/// The UI's target size in pixels (`ui.screen()`'s), set by the frame (`longshot-game`) before the services' step:
/// what the map's places, the cursor and its mouse are measured in.
pub fn set_hud_size(size: [f32; 2]) {
    if size[0] > 0.0 && size[1] > 0.0 && size.iter().all(|v| v.is_finite()) {
        HUD_W.store(size[0].to_bits(), Ordering::Relaxed);
        HUD_H.store(size[1].to_bits(), Ordering::Relaxed);
    }
}

/// Where a map screen's map is drawn this frame.
#[must_use]
pub fn placement(kind: MapKind) -> Option<Placement> {
    if !available() {
        return None;
    }
    with(|e| {
        let open = e.screen(kind)?.open;
        open.then(|| e.placement(kind)).flatten()
    })
}

/// Where the pause menu's tab bar ends, HUD pixels down from the top: its band in the layout
/// ([`crate::layout::menus::TAB_BAR_FROM_Y`]) through the layout's fit on a `hud` picture.
#[must_use]
fn tab_bar_bottom(hud: [f32; 2]) -> f32 {
    geom::layout_to_hud(hud).apply([0.0, crate::layout::menus::TAB_BAR_FROM_Y])[1]
}

/// What [`placement`] read for a screen, or why it has none: a line for a run's log (the UI's map surface logs it as
/// it changes).
#[must_use]
pub fn placement_note(kind: MapKind) -> String {
    if !available() {
        return "no map engine".into();
    }
    with(|e| e.placement_note(kind))
}

/// Page map space → HUD pixels on an open map screen.
#[must_use]
pub fn to_screen(kind: MapKind, spot: &Spot) -> Option<[f32; 2]> {
    if !available() {
        return None;
    }
    with(|e| {
        let s = e.screen(kind)?;
        if !s.open || s.page != spot.page {
            return None;
        }
        let (m, _, _) = e.to_hud(kind)?;
        let at = m.apply(spot.xz);
        // (only on the map's visible area, as the anchors are placed)
        let p = e.placement(kind)?;
        geom::inside(p.clip, at).then_some(at)
    })
}

/// HUD pixels → page map space on the open pause map.
#[must_use]
pub fn from_screen(point: [f32; 2]) -> Option<Spot> {
    if !available() {
        return None;
    }
    with(|e| {
        let s = e.screen(MapKind::Pause).filter(|s| s.open && !s.page.is_empty())?;
        let p = e.placement(MapKind::Pause)?;
        if !geom::inside(p.clip, point) {
            // (the tab bar, the floor list, the controls: not the map)
            return None;
        }
        let (m, _, _) = e.to_hud(MapKind::Pause)?;
        Some(Spot { page: s.page, xz: m.inverse()?.apply(point), floor: s.floor })
    })
}

/// The target nearest a point on the open pause map, within `radius` HUD pixels.
#[must_use]
pub fn target_at(point: [f32; 2], radius: f32) -> Option<Target> {
    if !available() {
        return None;
    }
    with(|e| {
        e.screen(MapKind::Pause).filter(|s| s.open)?;
        nearest(&e.targets(), point, radius).map(|(t, _)| t)
    })
}

fn nearest(targets: &[(Target, [f32; 2])], at: [f32; 2], radius: f32) -> Option<(Target, [f32; 2])> {
    targets
        .iter()
        .map(|(t, p)| ((p[0] - at[0]).hypot(p[1] - at[1]), t, *p))
        .filter(|(d, _, _)| *d <= radius)
        .min_by(|a, b| a.0.total_cmp(&b.0))
        .map(|(_, t, p)| (t.clone(), p))
}

// ---- the cursor ----

/// Turn the built-in map cursor on or off (counted: on while any mod wants it).
pub fn cursor_want(owner: u32, on: bool, snap: bool) {
    let on = with(|e| {
        e.cursor.want(owner, on, snap);
        e.cursor.on()
    });
    CURSOR_ON.store(on, Ordering::Relaxed);
    crate::pad::watch_for_map(on);
}

/// The cursor's position in HUD pixels while it is on and the pause map is open.
#[must_use]
pub fn cursor() -> Option<[f32; 2]> {
    with(|e| e.cursor.pos())
}

/// The cursor's input as fed, until the game side's step takes it: mouse, wheel steps, a click.
static CURSOR_INPUT: Mutex<(Option<[f32; 2]>, i32, bool)> = Mutex::new((None, 0, false));

/// Feed the cursor from the UI's input routing (mouse position in the UI's target pixels, wheel steps, a click). Any
/// thread (the renderer's present thread feeds it): queued, and taken at the next step on the game side.
pub fn cursor_input(mouse: Option<[f32; 2]>, wheel: i32, click: bool) {
    let mut q = lock(&CURSOR_INPUT);
    if mouse.is_some() {
        q.0 = mouse;
    }
    q.1 = q.1.saturating_add(wheel);
    q.2 |= click;
}

/// Whether the cursor is shown on the open pause map now: while it is, it reads the right stick and A (the
/// services' input step may take those from the game then, as an action's `consume`).
#[must_use]
pub fn cursor_shown() -> bool {
    #[cfg(test)]
    if CURSOR_SHOWN_IN_TEST.load(Ordering::Relaxed) {
        return true;
    }
    CURSOR_ON.load(Ordering::Relaxed) && with(|e| e.cursor.pos().is_some())
}

/// The cursor shown, for another module's tests (the menus' wheel), with no pause map to show it on.
#[cfg(test)]
pub(crate) static CURSOR_SHOWN_IN_TEST: AtomicBool = AtomicBool::new(false);

/// Cursor events since the last call.
pub fn take_cursor_events() -> Vec<CursorEvent> {
    with(|e| e.cursor.take_events())
}

/// The cursor's step: once a frame, from [`take_changes`].
fn cursor_step(e: &mut Engine) {
    let now = host_sys::time::now_ns();
    #[allow(clippy::cast_precision_loss)]
    let dt = if e.stepped_ns == 0 { 1.0 / 60.0 } else { ((now - e.stepped_ns) as f32 / 1e9).clamp(0.0, 0.1) };
    e.stepped_ns = now;
    let (mouse, wheel, click) = std::mem::take(&mut *lock(&CURSOR_INPUT));
    if !e.cursor.on() {
        return;
    }
    let open = e.screen(MapKind::Pause).is_some_and(|s| s.open && s.view == MapView::Area);
    let clip = if open { e.placement(MapKind::Pause).map(|p| p.clip) } else { None };
    let Some(clip) = clip else {
        e.cursor.hide();
        return;
    };
    let (stick, a) = match crate::pad::last() {
        crate::pad::PadRead::Read(p) => ([p.stick[2], p.stick[3]], p.buttons & crate::pad::Button::A.bit() != 0),
        _ => ([0.0; 2], e.held_a),
    };
    let confirm = click || (a && !e.held_a);
    e.held_a = a;
    if wheel != 0
        && let Some(f) = e.screen(MapKind::Pause).and_then(|s| s.floor)
    {
        let _ = set_floor_in(e, f.saturating_add(wheel.signum()));
    }
    let targets = e.targets();
    let mut near = |at: [f32; 2], radius: f32| nearest(&targets, at, radius);
    let px = hud().map_or(1.0, |h| h[1] / 1080.0);
    e.cursor.step(cursor::Input { stick, mouse, confirm, dt, px }, clip, &mut near);
}

/// No floor asked for ([`FLOOR_ASK`]).
const NO_FLOOR: i64 = i64::MIN;
/// The floor asked of the pause map (and its screen, in the high half: [`ask_floor`]), made at its next icon update.
static FLOOR_ASK: AtomicI64 = AtomicI64::new(NO_FLOOR);
/// ... the screen it was asked of.
static FLOOR_SCREEN: AtomicU64 = AtomicU64::new(0);
/// ... the present it was asked at.
static FLOOR_ASKED_AT: AtomicI64 = AtomicI64::new(0);
/// A floor asked and not made within this many presents is let go (the pause map closed meanwhile).
const FLOOR_ASK_PRESENTS: i64 = 2;

/// Show a floor on the open pause map's page, as its floor tabs do: the floor's picture is loaded, then the game moves
/// the picture, the tabs' choice and the icons to it together. `false` when the pause map is not open on an area
/// page that has that floor.
pub fn set_floor(floor: i32) -> bool {
    with(|e| set_floor_in(e, floor))
}

fn set_floor_in(e: &mut Engine, floor: i32) -> bool {
    if !available() || Location::map_floorRequest.func().is_none() {
        return false;
    }
    let Some(s) = e.screen(MapKind::Pause).filter(|s| s.open && s.view == MapView::Area) else { return false };
    let Some(r) = e.of(MapKind::Pause) else { return false };
    let (Some(lowest), Some(count)) = (lm::SCREEN_FLOOR_LOWEST.read(r.screen), lm::SCREEN_FLOOR_COUNT.read(r.screen))
    else {
        return false;
    };
    if s.floor.is_none() || count < 2 || floor < lowest || floor >= lowest.saturating_add(count) {
        return false;
    }
    ask_floor(r.screen, lm::SCREEN_FLOOR_SHOWN.read(r.screen), floor);
    true
}

/// A floor asked of the pause map `screen` showing `shown`: it replaces any ask not made yet; the floor shown already
/// cancels it (the last call wins: floor 1 shown, 2 then 1 asked before the icon update stays on 1).
fn ask_floor(screen: u64, shown: Option<i32>, floor: i32) {
    if shown == Some(floor) {
        FLOOR_ASK.store(NO_FLOOR, Ordering::Release);
        return;
    }
    FLOOR_SCREEN.store(screen, Ordering::Relaxed);
    FLOOR_ASKED_AT.store(host_sys::time::present_count(), Ordering::Relaxed);
    FLOOR_ASK.store(i64::from(floor), Ordering::Release);
}

/// The floor asked, on the pause map's own thread (its icon update): the floor shown set, and its picture asked for.
fn request_floor(g: &mut guest::GuestCtx<'_>, icons: u64, floor: i64) {
    let screen = FLOOR_SCREEN.load(Ordering::Relaxed);
    if !game::is_map_screen(screen) || game::icons(screen) != Some(icons) || game::kind(screen) != Some(MapKind::Pause)
    {
        return;
    }
    FLOOR_ASK.store(NO_FLOOR, Ordering::Relaxed);
    let (Ok(floor), Some(request)) = (i32::try_from(floor), Location::map_floorRequest.func()) else { return };
    if !lm::SCREEN_FLOOR_SHOWN.write(screen, floor) {
        return;
    }
    let r = g.call(request, &[screen, lm::FLOOR_REQUEST_ANIMATED]);
    // (the tabs' choice moved as the floor tabs move it: tab i is the floor lowest + i)
    let mut tabs = 0;
    if let (Some(tab), Some(array), Some(count), Some(lowest)) = (
        Location::map_floorTab.func(),
        lm::SCREEN_FLOOR_TABS.read_ptr(screen),
        lm::SCREEN_FLOOR_TAB_COUNT.read(screen),
        lm::SCREEN_FLOOR_LOWEST.read(screen),
    ) {
        for i in 0..count.min(lm::FLOOR_TABS_MAX) {
            let Some(t) = mem::read_ptr(array, 8 * u64::from(i)) else { continue };
            let chosen = i64::from(floor) - i64::from(lowest) == i64::from(i);
            if g.call(tab, &[t, u64::from(chosen), lm::FLOOR_REQUEST_ANIMATED]).is_ok() {
                tabs += 1;
            }
        }
    }
    host_sys::log::info(&format!("map: the pause map asked for floor {floor} ({}, {tabs} tabs)", r.is_ok()));
}

// ---- Navi ----

/// Navi's voice lines (the voice's keys this build plays: their names, nothing of the game's sound).
const NAVI_LINES: [&str; 27] = [
    "Attention_00",
    "Attention_01",
    "Attention_02",
    "Attention_03",
    "Attention_04",
    "Notice_00",
    "Notice_01",
    "Happy_00",
    "Happy_01",
    "Enthusiastic_00",
    "Enthusiastic_01",
    "Enthusiastic_02",
    "Enthusiastic_03",
    "SurpriseS_00",
    "SurpriseS_01",
    "SurpriseS_02",
    "SurpriseS_03",
    "ImpressedS_00",
    "ImpressedS_01",
    "ImpressedL_00",
    "ImpressedL_01",
    "Disappointed_00",
    "Disappointed_01",
    "Sad_00",
    "Sad_01",
    "Angry_00",
    "Angry_01",
];
/// A line asked for and not played within this long is dropped (the tick did not run: no Navi).
const NAVI_LIVE_NS: i64 = 500_000_000;
/// After a line, `if_idle` refuses for this long.
const NAVI_BUSY_NS: i64 = 1_500_000_000;

/// The line waiting for the voice tick (its index in [`NAVI_LINES`] + 1, 0 none) and when it was asked.
static NAVI_ASK: AtomicU64 = AtomicU64::new(0);
static NAVI_ASKED_NS: AtomicI64 = AtomicI64::new(0);
static NAVI_PLAYED_NS: AtomicI64 = AtomicI64::new(i64::MIN / 2);

/// Navi's voice lines this build has.
#[must_use]
pub fn navi_lines() -> Vec<String> {
    if !game_sites::placed("navi.voiceTick") || Location::navi_voicePlay.func().is_none() {
        return Vec::new();
    }
    NAVI_LINES.iter().map(|s| (*s).to_owned()).collect()
}

/// Play one of Navi's voice lines (queued to the game thread; false when unknown or busy).
pub fn navi_say(line: &str, if_idle: bool) -> bool {
    let Some(i) = NAVI_LINES.iter().position(|l| *l == line) else { return false };
    if navi_lines().is_empty() {
        return false;
    }
    let now = host_sys::time::now_ns();
    let pending = NAVI_ASK.load(Ordering::Relaxed) != 0 && now - NAVI_ASKED_NS.load(Ordering::Relaxed) < NAVI_LIVE_NS;
    if if_idle && (pending || now - NAVI_PLAYED_NS.load(Ordering::Relaxed) < NAVI_BUSY_NS) {
        return false;
    }
    NAVI_ASKED_NS.store(now, Ordering::Relaxed);
    NAVI_ASK.store(i as u64 + 1, Ordering::Release);
    true
}

/// `navi.voiceTick` (entry): a line asked for is played, from the tick's owner (x0) to Navi's voice.
fn on_navi_tick(cx: &mut SiteCx<'_, '_>) -> i32 {
    if NAVI_ASK.load(Ordering::Relaxed) == 0 {
        return 0;
    }
    let ask = NAVI_ASK.swap(0, Ordering::Acquire);
    let Some(line) = ask.checked_sub(1).and_then(|i| NAVI_LINES.get(usize::try_from(i).ok()?)) else { return 0 };
    let now = host_sys::time::now_ns();
    if now - NAVI_ASKED_NS.load(Ordering::Relaxed) > NAVI_LIVE_NS {
        return 0;
    }
    let g = cx.guest();
    let mut voice = g.x(0);
    for off in lm::NAVI_PATH {
        match mem::read_ptr(voice, off) {
            Some(p) => voice = p,
            None => {
                host_sys::log::warn(&format!("map: Navi's line {line}: no voice object (+{off:#x})"));
                return 0;
            }
        }
    }
    let Some(play) = Location::navi_voicePlay.func() else { return 0 };
    // (below the thread's stack: the line's name, the cell pointing at it, the handle the call hands back)
    let frame = (g.sp() - 0x200) & !0xf;
    let (name_at, cell_at, out_at) = (frame + 0x100, frame + 0x80, frame + 0x60);
    let mut name = line.as_bytes().to_vec();
    name.push(0);
    if !mem::write_bytes(name_at, 0, &name)
        || !mem::write::<u64>(cell_at, 0, name_at)
        || !mem::write_bytes(out_at, 0, &[0u8; lm::NAVI_RESULT_SIZE as usize])
    {
        return 0;
    }
    let opts = CallOpts { sp: frame, x8: Some(out_at), lr: None };
    match g.call_with(play, opts, &[voice, cell_at, lm::NAVI_PLAY_MODE]) {
        Ok(_) => {
            NAVI_PLAYED_NS.store(now, Ordering::Relaxed);
            host_sys::log::info(&format!("map: Navi says {line}"));
        }
        Err(e) => host_sys::log::warn(&format!("map: Navi's line {line} was not played: {e}")),
    }
    0
}

// ---- the sites ----

/// `map.pageSetup` (entry): a map screen (x0) sets a page up.
fn on_page_setup(cx: &mut SiteCx<'_, '_>) -> i32 {
    let screen = cx.guest().x(0);
    let mut g = engine();
    let e = g.get_or_insert_with(Engine::default);
    let r = e.rec(screen);
    if let Some(icons) = game::icons(screen) {
        r.icons = icons;
    }
    seen_set(&e.screens);
    0
}

/// `map.pageLoaded` (before the floor is set): a map screen (x19) has its page in its icons: the game's own icons
/// read, the mods' to be written again.
fn on_page_loaded(cx: &mut SiteCx<'_, '_>) -> i32 {
    let screen = cx.guest().x(19);
    let Some(icons) = game::icons(screen) else { return 0 };
    let page = game::page(icons);
    let game_places = u64::try_from(lm::ICONS_PLACE_COUNT.read(icons).unwrap_or(0).max(0)).unwrap_or(0);
    let raw = Arc::new(game::read_icons(icons, game_places));
    host_sys::log::info(&format!(
        "map: page {page} loaded ({}: {} icons of the game's, {game_places} places, room {})",
        if game::kind(screen) == Some(MapKind::Minimap) { "minimap" } else { "pause map" },
        raw.len(),
        game::place_room(icons)
    ));
    let mut g = engine();
    let e = g.get_or_insert_with(Engine::default);
    let r = e.rec(screen);
    *r = Rec { screen, icons, page: page.clone(), game_places, raw: raw.clone(), ..Rec::default() };
    if e.loaded.len() > 64 {
        e.loaded.clear();
    }
    e.loaded.insert(page, raw);
    seen_set(&e.screens);
    e.need();
    drop(g);
    // (the slots' panes as the game made them again: a marker's picture, shadow and scale undone)
    pictures::forget(cx.guest(), icons);
    0
}

/// `map.iconUpdate` (entry): a map's place icons (x0) about to be updated, each drawn frame.
fn on_icon_update(cx: &mut SiteCx<'_, '_>) -> i32 {
    let icons = cx.guest().x(0);
    note_drawn(icons);
    let mut floor = FLOOR_ASK.load(Ordering::Relaxed);
    if floor != NO_FLOOR
        && host_sys::time::present_count() - FLOOR_ASKED_AT.load(Ordering::Relaxed) > FLOOR_ASK_PRESENTS
    {
        // (asked of a pause map that did not draw since: let go, never made on a screen opened later)
        FLOOR_ASK.store(NO_FLOOR, Ordering::Relaxed);
        floor = NO_FLOOR;
    }
    let need = NEED.load(Ordering::Relaxed);
    if !need && floor == NO_FLOOR && !pictures::any_touched() {
        return 0;
    }
    // (the lock let go before the game is called: the floor change, the pictures' binds)
    let done = if need {
        engine().as_mut().and_then(|e| {
            // (the overrides' sites inside this update read this screen's table)
            if let Some(k) = e.screens.iter().find(|r| r.icons == icons).and_then(|r| game::kind(r.screen)) {
                DRAWING.set(k);
            }
            e.update(icons)
        })
    } else {
        None
    };
    if floor != NO_FLOOR {
        request_floor(cx.guest(), icons, floor);
    }
    let pics = done.unwrap_or_default();
    if !pics.is_empty() || pictures::any_touched() {
        pictures::bind(cx.guest(), icons, &pics);
    }
    0
}

/// The map screens are made with room for the mods' markers ([`set_marker_room`]).
static MARKER_ROOM: AtomicBool = AtomicBool::new(false);

thread_local! {
    /// This thread's place list was made with the room (its size's site said so, its count's follows).
    static LIST_GROWN: Cell<bool> = const { Cell::new(false) };
    /// This thread's place slots were made with the room (their size's site said so; their count's and the slots'
    /// names' follow, so a slot never lacks its name).
    static SLOTS_GROWN: Cell<bool> = const { Cell::new(false) };
}

/// Whether the map screens made from now on have room for the mods' markers ([`PLACE_ROOM`] entries and slots, the
/// game's ten otherwise): the services turn it on while an enabled mod holds `map.draw`, before the screens are made.
/// A screen made without it draws only the markers that fit in the game's own ten. Off, the pools' sites cost a
/// relaxed load at each screen's making.
pub fn set_marker_room(on: bool) {
    MARKER_ROOM.store(on, Ordering::Relaxed);
}

/// `map.placeListSize` (replace `mov w1, #0x780`): the place list made for [`PLACE_ROOM`] entries.
fn on_place_list_size(cx: &mut SiteCx<'_, '_>) -> i32 {
    let grow = MARKER_ROOM.load(Ordering::Relaxed);
    LIST_GROWN.set(grow);
    let n = if grow { PLACE_ROOM } else { lm::GAME_PLACES };
    cx.guest().set_w(lm::PLACE_LIST_SIZE_REG, n * lm::PLACE_STRIDE as u32);
    0
}

/// `map.placeListCount` (replace `mov w8, #0xa`): the entries past the game's ten made as it makes them.
fn on_place_list_count(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    if LIST_GROWN.replace(false) {
        game::init_places(g.x(lm::PLACE_LIST_ARRAY_REG), lm::GAME_PLACES, PLACE_ROOM);
        g.set_w(lm::PLACE_LIST_COUNT_REG, PLACE_ROOM);
    } else {
        g.set_w(lm::PLACE_LIST_COUNT_REG, lm::GAME_PLACES);
    }
    0
}

/// `map.placeSlotsSize` and `map.placeSlotsSizeOther` (replace `mov w1, #0x50`): room for [`PLACE_ROOM`] slots.
fn on_place_slots_size(cx: &mut SiteCx<'_, '_>) -> i32 {
    let grow = MARKER_ROOM.load(Ordering::Relaxed);
    SLOTS_GROWN.set(grow);
    let n = if grow { PLACE_ROOM } else { lm::GAME_PLACES };
    cx.guest().set_w(lm::PLACE_SLOTS_SIZE_REG, n * 8);
    0
}

/// The slots this thread's screen is being made with.
fn slots_made() -> u32 {
    if SLOTS_GROWN.get() { PLACE_ROOM } else { lm::GAME_PLACES }
}

/// `map.placeSlotsCount` (replace `mov w8, #0xa`): [`PLACE_ROOM`] slots made.
fn on_place_slots_count(cx: &mut SiteCx<'_, '_>) -> i32 {
    cx.guest().set_w(lm::PLACE_SLOTS_COUNT_REG, slots_made());
    0
}

/// `map.slotNamesSize` and `map.slotNamesSizeOther` (replace `mov w1, #0x2d0`): names for every slot but the first.
fn on_slot_names_size(cx: &mut SiteCx<'_, '_>) -> i32 {
    cx.guest().set_w(lm::SLOT_NAMES_SIZE_REG, (slots_made() - 1) * lm::NAME_STRIDE as u32);
    0
}

/// `map.slotNamesCount` (replace `mov w8, #9`): the names past the game's nine made as it makes them.
fn on_slot_names_count(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let n = slots_made();
    SLOTS_GROWN.set(false);
    if n > lm::GAME_PLACES {
        game::init_names(g.x(lm::SLOT_NAMES_ARRAY_REG), lm::GAME_PLACES - 1, n - 1);
    }
    g.set_w(lm::SLOT_NAMES_COUNT_REG, n - 1);
    0
}

/// `map.chestShown` (after the compass's load): a chest drawn as an override says.
fn on_chest_shown(cx: &mut SiteCx<'_, '_>) -> i32 {
    let Some(o) = overrides() else { return 0 };
    let g = cx.guest();
    let (icons, index) = (g.x(lm::CHEST_ICONS_REG), g.x(lm::CHEST_INDEX_REG));
    let id = lm::ICONS_CHESTS
        .read_ptr(icons)
        .filter(|_| index < u64::from(lm::ICONS_CHEST_CAP.read(icons).unwrap_or(0)))
        .and_then(|a| lm::SPOT_ID.read(a + index * lm::SPOT_STRIDE))
        .unwrap_or(0);
    match o.honoured(drawing(icons), GameIconKind::Chest, id).0 {
        Show::Game => {}
        Show::Always => {
            g.set_w(lm::CHEST_MAP_REG, 1);
            g.set_w(lm::CHEST_COMPASS_REG, 1);
        }
        Show::Never => g.set_w(lm::CHEST_COMPASS_REG, 0),
    }
    0
}

/// `map.chestDone` (after the opened byte's store): a chest's opened look as an override's `done` says.
fn on_chest_done(cx: &mut SiteCx<'_, '_>) -> i32 {
    let Some(o) = overrides() else { return 0 };
    let entry = cx.guest().x(lm::CHEST_DONE_ENTRY_REG);
    let Some(id) = lm::SPOT_ID.read(entry) else { return 0 };
    if let (_, Some(done)) = o.honoured(DRAWING.get(), GameIconKind::Chest, id) {
        let _ = lm::CHEST_OPENED.write(entry, u8::from(done));
    }
    0
}

/// One register an icon's override decides (1 shown, 0 hidden), on the screen whose icons object `icons` is.
fn shown_by(cx: &mut SiteCx<'_, '_>, o: &Overrides, icons: u64, kind: GameIconKind, id: u64, reg: usize) {
    match o.honoured(drawing(icons), kind, id).0 {
        Show::Game => {}
        Show::Always => cx.guest().set_w(reg, 1),
        Show::Never => cx.guest().set_w(reg, 0),
    }
}

/// `map.bossShown`: the boss room's icon as an override says (its kind's, or its placement's: a page has one).
fn on_boss_shown(cx: &mut SiteCx<'_, '_>) -> i32 {
    let Some(o) = overrides() else { return 0 };
    let icons = cx.guest().x(lm::BOSS_ICONS_REG);
    let id = lm::SPOT_ID.read(icons + lm::ICONS_BOSS).unwrap_or(0);
    shown_by(cx, &o, icons, GameIconKind::Boss, id, lm::BOSS_COMPASS_REG);
    0
}

/// `map.tabletsShown`: the tablets' icons as their kind's override says (one switch draws them all).
fn on_tablets_shown(cx: &mut SiteCx<'_, '_>) -> i32 {
    let Some(o) = overrides() else { return 0 };
    let icons = cx.guest().x(lm::TABLETS_ICONS_REG);
    shown_by(cx, &o, icons, GameIconKind::Tablet, 0, lm::TABLETS_COMPASS_REG);
    0
}

/// The id of the place entry at `index` of the icons' place list (0 past its capacity).
fn place_id(icons: u64, index: u64) -> u64 {
    lm::ICONS_PLACES
        .read_ptr(icons)
        .filter(|_| index < u64::from(lm::ICONS_PLACE_CAP.read(icons).unwrap_or(0)))
        .and_then(|a| lm::SPOT_ID.read(a + index * lm::PLACE_STRIDE))
        .unwrap_or(0)
}

/// `map.placeShown` (a place of a name, before its found test): a place an override shows always is drawn as the game
/// draws one of no name, its flag not read (one it hides is put away instead: [`Engine::update`]). The mods' markers,
/// of no name, never reach it.
fn on_place_shown(cx: &mut SiteCx<'_, '_>) -> i32 {
    let Some(o) = overrides() else { return 0 };
    let g = cx.guest();
    let icons = g.x(lm::PLACE_SHOWN_ICONS_REG);
    let id = place_id(icons, g.x(lm::PLACE_SHOWN_INDEX_REG));
    i32::from(o.honoured(drawing(icons), GameIconKind::Facility, id).0 == Show::Always)
}

/// `map.minimapTicks`: the ticks drawn on the minimap too while an override may show one always (the icon update
/// hides the others there: `Engine::update`).
fn on_minimap_ticks(cx: &mut SiteCx<'_, '_>) -> i32 {
    let Some(o) = overrides() else { return 0 };
    if o.tick_always && cx.guest().w(lm::MINIMAP_TICKS_REG) == 0 {
        cx.guest().set_w(lm::MINIMAP_TICKS_REG, 1);
    }
    0
}

/// `map.totals*` (replace the bool read's call): the counters' totals shown while the switch is on, else the
/// game's own read.
/// A marker's badges as the place icon's badge animation's frame, as the game sets its own places': the count of
/// its prize hearts collected (0 none drawn, 1 one heart with its tick, 2 two). A badge not done is not drawn, as the
/// game draws none for a prize heart not collected.
fn badge_frame(m: &Marker) -> u8 {
    let done = m.badges.iter().take(MAX_BADGES).filter(|b| b.done).count();
    u8::try_from(done).unwrap_or(0)
}

/// `map.placeBadges` (replace the `bl` setting a place icon's badge animation's frame: x0 the animation, s0 the
/// frame, x24 the place's index, x19 the icons): a marker's entry gets its badges' frame ([`badge_frame`], kept in
/// its id), the game's own entries theirs.
fn on_place_badges(cx: &mut SiteCx<'_, '_>) -> i32 {
    let callee = cx.callee();
    let g = cx.guest();
    if !NEED.load(Ordering::Relaxed) {
        // (no marker anywhere: the game's own frame, one load)
        if let Err(e) = g.run(guest::GameFn(callee)) {
            host_sys::log::warn(&format!("map: a place's badges were not set: {e}"));
        }
        return 0;
    }
    let id = place_id(g.x(lm::BADGES_ICONS_REG), g.x(lm::BADGES_INDEX_REG));
    if id & MARKER_ID_MASK == MARKER_ID {
        g.set_vreg_f32(0, f32::from(((id >> BADGE_SHIFT) & 0xff) as u8));
    }
    if let Err(e) = g.run(guest::GameFn(callee)) {
        host_sys::log::warn(&format!("map: a place's badges were not set: {e}"));
    }
    0
}

fn on_totals(cx: &mut SiteCx<'_, '_>) -> i32 {
    let callee = cx.callee();
    let g = cx.guest();
    if TOTALS.load(Ordering::Relaxed) && mem::write::<u8>(g.x(lm::TOTALS_OUT_REG), 0, 1) {
        g.set_x(0, 1);
    } else if let Err(e) = g.run(guest::GameFn(callee)) {
        host_sys::log::warn(&format!("map: the counters' totals read failed: {e}"));
    }
    0
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The pause map's area ends at the tab bar's band, a twelfth of the picture down: 60 px at 720p, 90 at 1080p,
    /// the same on a wider picture (the layout fits by its height).
    #[test]
    fn the_tab_bar_ends_a_twelfth_down_on_every_picture() {
        assert!((tab_bar_bottom([1280.0, 720.0]) - 60.0).abs() < 1e-3);
        assert!((tab_bar_bottom([1920.0, 1080.0]) - 90.0).abs() < 1e-3);
        assert!((tab_bar_bottom([2560.0, 1080.0]) - 90.0).abs() < 1e-3);
    }

    #[test]
    fn every_callback_names_a_site() {
        for (site, _) in ENGINE_CALLBACKS {
            assert!(game_sites::SiteId::by_name(site).is_some(), "{site}");
        }
        for s in SITES.iter().chain(&POOL_SITES) {
            assert!(ENGINE_CALLBACKS.iter().any(|(n, _)| n == s), "{s}");
        }
    }

    #[test]
    fn an_override_of_a_placement_wins_over_its_kind() {
        let mut o = Overrides::default();
        o.screens[0].kinds.insert(kind_key(GameIconKind::Chest), (Show::Never, None));
        o.screens[0].placements.insert(0x12, (Show::Always, Some(true)));
        let p = MapKind::Pause;
        assert_eq!(o.decide(p, GameIconKind::Chest, 0x12), (Show::Always, Some(true)));
        assert_eq!(o.decide(p, GameIconKind::Chest, 0x13), (Show::Never, None));
        assert_eq!(o.decide(p, GameIconKind::Skull, 0x13), (Show::Game, None));
        assert_eq!(o.decide(MapKind::Minimap, GameIconKind::Chest, 0x12), (Show::Game, None), "the pause map's only");
    }

    #[test]
    fn only_what_a_site_draws_is_said_overridden() {
        let mut o = Overrides::default();
        for k in [GameIconKind::Tablet, GameIconKind::Facility, GameIconKind::Skull, GameIconKind::Boss] {
            o.screens[0].kinds.insert(kind_key(k), (Show::Never, Some(true)));
        }
        o.screens[0].placements.insert(0x7, (Show::Always, Some(false)));
        let p = MapKind::Pause;
        assert_eq!(o.honoured(p, GameIconKind::Chest, 0x7), (Show::Always, Some(false)), "a chest's done is drawn");
        assert_eq!(o.honoured(p, GameIconKind::Skull, 0x8), (Show::Never, None), "a tick has no done look");
        assert_eq!(o.honoured(p, GameIconKind::Boss, 0x7), (Show::Always, None), "the boss by its placement");
        assert_eq!(o.honoured(p, GameIconKind::Tablet, 0x7), (Show::Never, None), "a tablet by its kind only");
        assert_eq!(o.honoured(p, GameIconKind::Facility, 0x9), (Show::Never, None), "a place put away");
        o.screens[0].kinds.insert(kind_key(GameIconKind::Facility), (Show::Always, None));
        assert_eq!(o.honoured(p, GameIconKind::Facility, 0x9), (Show::Always, None), "drawn as one of no name");
    }

    /// An override for one screen is drawn on that screen only; one for both, on each (#4048).
    #[test]
    fn a_place_put_away_keeps_the_icon_update_on_until_it_is_back() {
        let mut r = Rec::default();
        assert!(!r.holds_game_state());
        r.places_hidden.insert(0x40, [1.0, 2.0]);
        assert!(r.holds_game_state(), "the last override gone: the update runs once more to put it back");
    }

    /// A map screen in the stand-in's memory: of `kind`, its icons now `icons`.
    fn fake_screen(at: u64, kind: MapKind, icons: u64) {
        crate::locations::fake::set(Location::minimap_class, MAP_CLASS);
        host_sys::fake::map(at, 0x3000);
        host_sys::fake::write_u64(at, MAP_CLASS);
        let _ = lm::SCREEN_ICONS.write(at, icons);
        let _ = lm::SCREEN_IS_MINIMAP.write(at, u8::from(kind == MapKind::Minimap));
        let _ = lm::SCREEN_MAY_SHOW.write(at, 1);
        let _ = lm::SCREEN_VISIBLE.write(at, 1);
    }

    /// The minimap the game hides (in a grotto: its "may show" latch 0) or the player hides (its draw switch 0) is
    /// not open, though its icons still update; the pause map is not judged by them.
    #[test]
    fn a_minimap_the_game_hides_is_not_open() {
        let _one = lock(&SEEN_TESTS);
        const MINI: u64 = 0x8a10_0000;
        const MINI_ICONS: u64 = 0x8a20_0000;
        const PAUSE: u64 = 0x8a30_0000;
        const PAUSE_ICONS: u64 = 0x8a40_0000;
        host_sys::fake::reset();
        fake_screen(MINI, MapKind::Minimap, MINI_ICONS);
        fake_screen(PAUSE, MapKind::Pause, PAUSE_ICONS);
        let _ = lm::SCREEN_MAY_SHOW.write(PAUSE, 0);
        let _ = lm::SCREEN_VISIBLE.write(PAUSE, 0);
        let mut e = Engine::default();
        e.screens.push(Rec { screen: MINI, icons: MINI_ICONS, ..Rec::default() });
        e.screens.push(Rec { screen: PAUSE, icons: PAUSE_ICONS, ..Rec::default() });
        seen_set(&e.screens);
        let open = |e: &Engine, kind| {
            note_drawn(MINI_ICONS);
            note_drawn(PAUSE_ICONS);
            e.screen(kind).is_some_and(|s| s.open)
        };
        assert!(open(&e, MapKind::Minimap), "shown");
        assert!(open(&e, MapKind::Pause), "the pause map by its icons alone");
        let _ = lm::SCREEN_MAY_SHOW.write(MINI, 0);
        assert!(!open(&e, MapKind::Minimap), "hidden by the game");
        let _ = lm::SCREEN_MAY_SHOW.write(MINI, 1);
        let _ = lm::SCREEN_VISIBLE.write(MINI, 0);
        assert!(!open(&e, MapKind::Minimap), "hidden by the player");
        let _ = lm::SCREEN_VISIBLE.write(MINI, 1);
        assert!(open(&e, MapKind::Minimap), "shown again");
    }

    const MAP_CLASS: u64 = 0x8f00_0000;

    /// An engine with a minimap in the stand-in's memory, on a 3840 x 2160 picture: its icons placed by a pane of
    /// scale 1, and its layout's panes `clips`, each a name, its scale and the HUD rect it is drawn at with a scale of
    /// 1 (left, top, width, height).
    fn fake_minimap(clips: &[(&str, f32, [f32; 4])]) -> Engine {
        const SCREEN: u64 = 0x8e10_0000;
        const ICONS: u64 = 0x8e20_0000;
        const PARENT: u64 = 0x8e30_0000;
        const LAYOUT: u64 = 0x8e40_0000;
        const TABLE: u64 = 0x8e50_0000;
        const RES: u64 = 0x8e60_0000;
        const NAMES: u64 = 0x8e70_0000;
        const PANES: u64 = 0x8e80_0000;
        host_sys::fake::reset();
        set_hud_size(lm::CANVAS);
        fake_screen(SCREEN, MapKind::Minimap, ICONS);
        for (at, size) in [
            (ICONS, 0x500),
            (PARENT, 0x100),
            (LAYOUT, 0x100),
            (TABLE, 0x200),
            (RES, 0x100),
            (NAMES, 0x1000),
            (PANES, 0x1000),
        ] {
            host_sys::fake::map(at, size);
        }
        for (field, v) in
            [(lm::ICONS_SCALE, 300.0), (lm::ICONS_ACROSS, 960.0), (lm::ICONS_UP, 1.0), (lm::ICONS_ZOOM, 1.0)]
        {
            let _ = field.write(ICONS, v);
        }
        let _ = lm::ICONS_PLACE_PARENT.write(ICONS, PARENT);
        let _ = lm::PANE_SCALE_X.write(PARENT, 1.0);
        let _ = lm::PANE_SCALE_Y.write(PARENT, 1.0);
        let pane = |at: u64, scale: f32, centre: [f32; 2], size: [f32; 2]| {
            let mut f = [0.0f32; lm::PANE_TRANSFORM_FLOATS + 2];
            (f[0], f[4], f[9], f[10]) = (scale, scale, centre[0], centre[1]);
            (f[lm::PANE_TRANSFORM_FLOATS], f[lm::PANE_TRANSFORM_FLOATS + 1]) = (size[0], size[1]);
            let bytes: Vec<u8> = f.iter().flat_map(|v| v.to_le_bytes()).collect();
            host_sys::fake::write(at + lm::PANE_TRANSFORM, &bytes);
        };
        pane(PARENT, 1.0, [0.0, 0.0], [0.0, 0.0]);
        let _ = lm::SCREEN_LAYOUT.write(SCREEN, LAYOUT);
        let _ = lm::LAYOUT_TABLE.write(LAYOUT, TABLE);
        let _ = lm::TABLE_RES.write(TABLE, RES);
        let _ = lm::TABLE_FIRST_PANE.write(TABLE, PANES);
        let _ = lm::TABLE_COUNT.write(TABLE, u16::try_from(clips.len()).expect("a few panes"));
        let _ = lm::RES_PANE_NAMES.write(RES, NAMES);
        for (i, (name, scale, [x, y, w, h])) in (0u64..).zip(clips) {
            let text = NAMES + 0x100 + 0x40 * i;
            host_sys::fake::write(text, format!("{name}\0").as_bytes());
            host_sys::fake::write_u64(NAMES + 8 * i, text);
            let centre = [x + w / 2.0 - lm::CANVAS[0] / 2.0, lm::CANVAS[1] / 2.0 - (y + h / 2.0)];
            pane(PANES + lm::PANE_STRIDE * i, *scale, centre, [*w, *h]);
        }
        let mut e = Engine::default();
        e.screens.push(Rec { screen: SCREEN, icons: ICONS, ..Rec::default() });
        e
    }

    /// A dungeon's minimap is the square its icons are clipped to, drawn by the game to its corners: a spot in a
    /// corner is on it.
    #[test]
    fn a_spot_in_a_dungeon_minimaps_corner_is_on_it() {
        let mut e = fake_minimap(&[
            ("S_MapIcon_00", 1.0, [3181.0, 1495.0, 550.0, 550.0]),
            ("S_FieldMini_00", 0.0, [2832.0, 1374.0, 960.0, 960.0]),
            ("S_MapTex_00", 1.0, [3180.0, 1494.0, 552.0, 552.0]),
        ]);
        let p = e.placement(MapKind::Minimap).expect("the minimap placed");
        assert_eq!(p.clip, Rect { x: 3181.0, y: 1495.0, w: 550.0, h: 550.0 });
        assert!(geom::inside(p.clip, [3186.0, 1500.0]), "its top-left corner");
        assert!(geom::inside(p.clip, [3726.0, 2040.0]), "its bottom-right corner");
    }

    /// A field's minimap is its field's area (`S_FieldMini_00`, cut by the picture's bottom), the game drawing the
    /// field's icons to its corners: the picture pane `S_MapTex_00`, which can keep a dungeon's size on a field after
    /// one, narrows nothing.
    #[test]
    fn a_field_minimap_is_its_fields_area_to_its_corners() {
        let mut e = fake_minimap(&[
            ("S_MapIcon_00", 1.0, [1392.0, -66.0, 3840.0, 3840.0]),
            ("S_FieldMini_00", 1.0, [2832.0, 1374.0, 960.0, 960.0]),
            ("S_MapTex_00", 1.0, [3180.0, 1494.0, 552.0, 552.0]),
        ]);
        let p = e.placement(MapKind::Minimap).expect("the minimap placed");
        assert_eq!(p.clip, Rect { x: 2832.0, y: 1374.0, w: 960.0, h: 786.0 });
        assert!(geom::inside(p.clip, [2846.0, 1388.0]), "its top-left corner");
        assert!(geom::inside(p.clip, [3778.0, 2146.0]), "its bottom-right corner, at the picture's edge");
    }

    /// #4048 F1: a facility put away by an override is put back once the last override is removed: the icon update
    /// stays needed until the screen's update has put it back.
    #[test]
    fn removing_the_last_override_keeps_the_update_on_until_the_facility_is_back() {
        host_sys::fake::reset();
        const SCREEN: u64 = 0x8f10_0000;
        fake_screen(SCREEN, MapKind::Pause, 0x8f20_0000);
        let mut e = Engine::default();
        e.screens.push(Rec { screen: SCREEN, icons: 0x8f20_0000, ..Rec::default() });
        let mut o = Overrides::default();
        o.screens[screen_at(MapKind::Pause)].placements.insert(0x40, (Show::Never, None));
        e.overrides = Arc::new(o);
        e.need();
        assert!(NEED.load(Ordering::Relaxed));
        // (the update put the facility away; then the mod removed its last override)
        e.screens[0].places_hidden.insert(0x40, [1.0, 2.0]);
        e.overrides = Arc::new(Overrides::default());
        e.need();
        assert!(NEED.load(Ordering::Relaxed), "the update runs once more, to put it back");
        // (the update put it back)
        e.screens[0].places_hidden.clear();
        e.need();
        assert!(!NEED.load(Ordering::Relaxed));
    }

    /// #4048 F9: a pause map's record kept after it closed, its screen still a map's but its icons another's now, does
    /// not answer for the page: the minimap's does.
    #[test]
    fn a_kept_pause_record_whose_screen_moved_on_does_not_answer_for_the_page() {
        host_sys::fake::reset();
        const PAUSE: u64 = 0x8f30_0000;
        const MINI: u64 = 0x8f40_0000;
        fake_screen(PAUSE, MapKind::Pause, 0x8f50_0000);
        fake_screen(MINI, MapKind::Minimap, 0x8f60_0000);
        let mut e = Engine::default();
        let rec = |screen, icons| Rec { screen, icons, page: "Field".to_owned(), ..Rec::default() };
        e.screens.push(rec(PAUSE, 0x8f70_0000));
        e.screens.push(rec(MINI, 0x8f60_0000));
        assert_eq!(e.showing("Field", None), Some(1));
        assert_eq!(e.showing("Field", Some(MapKind::Pause)), None);
        // (the pause map's screen with its record's icons again: it answers, the pause map's first)
        let _ = lm::SCREEN_ICONS.write(PAUSE, 0x8f70_0000);
        assert_eq!(e.showing("Field", None), Some(0));
        assert_eq!(e.showing("Other", None), None);
    }

    /// The minimap draws none of the game's ticks but those an override shows always (`map.minimapTicks`): the
    /// minimap's answer says so, the pause map's is the game's own (both ticks taken).
    #[test]
    fn the_minimap_shows_none_of_the_games_ticks_but_those_shown_always() {
        host_sys::fake::reset();
        const MINI: u64 = 0x8f80_0000;
        const ICONS: u64 = 0x8f90_0000;
        let taken = crate::flags::hash(b"Taken");
        crate::flags::fake_bools(0x8fb0_0000, &[(taken, true)]);
        fake_screen(MINI, MapKind::Minimap, ICONS);
        let mut e = Engine::default();
        e.screens.push(Rec { screen: MINI, icons: ICONS, page: "Field".to_owned(), ..Rec::default() });
        let tick = |kind, id| game::RawIcon {
            kind,
            id,
            xz: [0.0, 0.0],
            floor: None,
            at: 0,
            index: 0,
            game_hidden: false,
            taken_by: Some(game::TickFlag::Bool(taken)),
            found_by: None,
        };
        e.loaded.insert(
            "Field".to_owned(),
            Arc::new(vec![tick(GameIconKind::Skull, 0x13), tick(GameIconKind::Heart, 0x14)]),
        );
        let shown = |e: &mut Engine, on| e.game_icons("Field", on).iter().map(|i| i.shown).collect::<Vec<_>>();
        assert_eq!(shown(&mut e, None), [false, false], "the minimap shows the page: no tick of the game's");
        assert_eq!(shown(&mut e, Some(MapKind::Pause)), [true, true]);
        let mut o = Overrides::default();
        o.screens[screen_at(MapKind::Minimap)].kinds.insert(kind_key(GameIconKind::Skull), (Show::Always, None));
        e.overrides = Arc::new(o);
        assert_eq!(shown(&mut e, None), [true, false], "the Skulltulas' shown always");
    }

    /// The game draws the boss room's face beside its door, 80 layout units off its spot while the door is locked and
    /// 60 once open, in its slot's part: `gameIcons` gives where the face is drawn, the pane drawn of the two, and none
    /// while the part or a pane of the map above it is hidden (a page not known yet: their panes keep their last
    /// transforms). The cursor's target is there too.
    #[test]
    fn the_boss_room_is_where_its_face_is_drawn() {
        let _one = lock(&SEEN_TESTS);
        host_sys::fake::reset();
        const PAUSE: u64 = 0x8d10_0000;
        const ICONS: u64 = 0x8d20_0000;
        const PARENT: u64 = 0x8d30_0000;
        const SLOT: u64 = 0x8d40_0000;
        const PART: u64 = 0x8d50_0000;
        const TABLE: u64 = 0x8d60_0000;
        const RES: u64 = 0x8d70_0000;
        const NAMES: u64 = 0x8d80_0000;
        const PANES: u64 = 0x8d90_0000;
        const TREE: u64 = 0x8da0_0000;
        const MAP_TABLE: u64 = 0x8db0_0000;
        const MAP_PANES: u64 = 0x8dc0_0000;
        const MAP_TREE: u64 = 0x8dd0_0000;
        const LAYOUT: u64 = 0x8de0_0000;
        fake_screen(PAUSE, MapKind::Pause, ICONS);
        for (at, size) in [(ICONS, 0x500), (PARENT, 0x100), (SLOT, 0x40), (PART, 0x100), (TABLE, 0x200), (RES, 0x100)] {
            host_sys::fake::map(at, size);
        }
        for at in [NAMES, PANES, TREE, MAP_TABLE, MAP_PANES, MAP_TREE, LAYOUT] {
            host_sys::fake::map(at, 0x1000);
        }
        // (300 m across 960 layout units: 3.2 units a metre, z down)
        for (field, v) in
            [(lm::ICONS_SCALE, 300.0), (lm::ICONS_ACROSS, 960.0), (lm::ICONS_UP, 1.0), (lm::ICONS_ZOOM, 1.0)]
        {
            let _ = field.write(ICONS, v);
        }
        let _ = lm::ICONS_PLACE_PARENT.write(ICONS, PARENT);
        let _ = lm::PANE_SCALE_X.write(PARENT, 1.0);
        let _ = lm::PANE_SCALE_Y.write(PARENT, 1.0);
        let pane = |at: u64, xy: [f32; 2], flags: u8| {
            let mut m = [0.0f32; lm::PANE_TRANSFORM_FLOATS];
            (m[0], m[4], m[9], m[10]) = (1.0, 1.0, xy[0], xy[1]);
            let bytes: Vec<u8> = m.iter().flat_map(|v| v.to_le_bytes()).collect();
            host_sys::fake::write(at + lm::PANE_TRANSFORM, &bytes);
            let _ = lm::PANE_FLAGS.write(at, flags);
        };
        pane(PARENT, [0.0, 0.0], 1);
        let _ = lm::ICONS_HAS_BOSS.write(ICONS, 1);
        let _ = lm::ICONS_MAP_HELD.write(ICONS, 1);
        let _ = lm::ICONS_COMPASS.write(ICONS, 1);
        let _ = lm::SPOT_ID.write(ICONS + lm::ICONS_BOSS, 0xb0);
        let _ = lm::SPOT_X.write(ICONS + lm::ICONS_BOSS, 10.0);
        let _ = lm::SPOT_Z.write(ICONS + lm::ICONS_BOSS, 20.0);
        let _ = lm::ICONS_BOSS_SLOT.write(ICONS, SLOT);
        let _ = lm::SLOT_PART.write(SLOT, PART);
        let _ = lm::LAYOUT_TABLE.write(PART, TABLE);
        let _ = lm::TABLE_RES.write(TABLE, RES);
        // (a table's panes by their parents' indices (the root's unused), under the pane `up` of the layout above)
        let table = |table: u64, panes: u64, tree: u64, parents: &[u16], up: u64| {
            let _ = lm::TABLE_FIRST_PANE.write(table, panes);
            let _ = lm::TABLE_COUNT.write(table, parents.len() as u16);
            let _ = lm::TABLE_TREE.write(table, tree);
            let _ = lm::TABLE_PARENT_PANE.write(table, up);
            for (i, &p) in (0u64..).zip(parents) {
                let _ = lm::PANE_TABLE.write(panes + lm::PANE_STRIDE * i, table);
                let _ = lm::TREE_PARENT.write(tree + lm::TREE_STRIDE * i, p);
            }
        };
        // (the map's root, its icons' group (`N_Common_00`, hidden on a page not known yet), the boss's pane)
        table(MAP_TABLE, MAP_PANES, MAP_TREE, &[0, 0, 1], 0);
        let map = |i: u64| MAP_PANES + lm::PANE_STRIDE * i;
        for i in 0..3 {
            let _ = lm::PANE_FLAGS.write(map(i), 1);
        }
        table(TABLE, PANES, TREE, &[0, 0, 1, 1], map(2));
        let _ = lm::SCREEN_LAYOUT.write(PAUSE, LAYOUT);
        let _ = lm::LAYOUT_TABLE.write(LAYOUT, MAP_TABLE);
        let _ = lm::SCREEN_AREA_SHOWN.write(PAUSE, 1);
        let names = ["RootPane", "N_Pattern_00", "N_OpenDoor_00", "N_LockDoor_00"];
        let _ = lm::RES_PANE_NAMES.write(RES, NAMES);
        for (i, name) in (0u64..).zip(names) {
            let text = NAMES + 0x100 + 0x40 * i;
            host_sys::fake::write(text, format!("{name}\0").as_bytes());
            host_sys::fake::write_u64(NAMES + 8 * i, text);
        }
        let at = |i: u64| PANES + lm::PANE_STRIDE * i;
        let spot = [10.0 * 3.2, -20.0 * 3.2];
        pane(at(0), spot, 1);
        pane(at(1), spot, lm::PANE_DRAWN);
        let mut e = Engine::default();
        e.screens.push(Rec { screen: PAUSE, icons: ICONS, page: "Temple".to_owned(), ..Rec::default() });
        e.loaded.insert("Temple".to_owned(), Arc::new(game::read_icons(ICONS, 0)));
        // (drawn this frame, as before each read)
        let read = |e: &mut Engine| {
            seen_set(&e.screens);
            note_drawn(ICONS);
            e.game_icons("Temple", Some(MapKind::Pause))
        };
        let drawn = |e: &mut Engine| read(e)[0].drawn.map(|[x, z]| [x.round(), z.round()]);
        // (locked: the open door's face hidden, its transform an old one)
        pane(at(2), [0.0, 0.0], 0);
        pane(at(3), [spot[0], spot[1] + 80.0], lm::PANE_DRAWN);
        assert_eq!(drawn(&mut e), Some([10.0, -5.0]), "80 units up from (10, 20): 25 m");
        pane(at(2), [spot[0], spot[1] + 60.0], lm::PANE_DRAWN);
        pane(at(3), [spot[0], spot[1] + 80.0], 0);
        assert_eq!(drawn(&mut e), Some([10.0, 1.0]), "open: 60 units, 18.75 m");
        let to_hud = geom::Affine { a: 1.0, b: 0.0, c: 0.0, d: 1.0, tx: 0.0, ty: 0.0 };
        let icons = read(&mut e);
        let clip = Rect { x: 0.0, y: 0.0, w: 100.0, h: 10.0 };
        assert_eq!(visible_targets(&[], icons, &to_hud, clip).len(), 1, "the target at (10, 1.25), not at (10, 20)");
        let _ = lm::PANE_FLAGS.write(map(1), 0);
        assert_eq!(drawn(&mut e), None, "the map's icons hidden");
        let whole = Rect { x: 0.0, y: 0.0, w: 100.0, h: 100.0 };
        assert!(
            visible_targets(&[], read(&mut e), &to_hud, whole).is_empty(),
            "nor a target at its spot, though shown"
        );
        let _ = lm::PANE_FLAGS.write(map(1), 1);
        let _ = lm::ICONS_COMPASS.write(ICONS, 0);
        assert_eq!(drawn(&mut e), None, "not shown: no compass");
        let _ = lm::ICONS_COMPASS.write(ICONS, 1);
        pane(at(0), spot, 0);
        assert_eq!(drawn(&mut e), None, "the part hidden");
    }

    /// The game draws a Gold Skulltula's or a Piece of Heart's tick only once it is taken, a flag of the save it reads
    /// each frame: a Skulltula's Bool64bitKey by its id; a heart's by its entry's type, its actor's Bool64bitKey, the
    /// Bool of the chest it is in, or a Bool by name. `gameIcons` gives one not taken neither shown nor done, shown
    /// always too, and a taken one done (a heart the game hides, a place's prize heart, not shown).
    #[test]
    fn a_tick_is_shown_and_done_only_once_taken() {
        host_sys::fake::reset();
        const PAUSE: u64 = 0x8f80_0000;
        const ICONS: u64 = 0x8f90_0000;
        const TICKS: u64 = 0x8fa0_0000;
        const FLAGS: u64 = 0x8fb0_0000;
        const BOOL64: u64 = 0x8fc0_0000;
        fake_screen(PAUSE, MapKind::Pause, ICONS);
        host_sys::fake::map(ICONS, 0x500);
        host_sys::fake::map(TICKS, 0x1000);
        // (kind, id, how a heart is kept taken, its actor, its Bool's name)
        const BY_NAME: i32 = 2;
        let ticks: [(u32, u64, i32, u64, &str); 8] = [
            (lm::TICK_SKULL, 0x11, 0, 0, ""),
            (lm::TICK_SKULL, 0x12, 0, 0, ""),
            (lm::TICK_HEART, 0x21, lm::TAKEN_BY_ACTOR, 0x31, ""),
            (lm::TICK_HEART, 0x22, lm::TAKEN_BY_CHEST, 0x32, ""),
            (lm::TICK_HEART, 0x23, BY_NAME, 0, "Heart_Taken"),
            (lm::TICK_HEART, 0x24, BY_NAME, 0, "Heart_Left"),
            (lm::TICK_HEART, 0x25, lm::TAKEN_BY_ACTOR, 0x33, ""),
            (lm::TICK_HEART, 0x26, BY_NAME, 0, "Heart_Taken"),
        ];
        for (i, &(kind, id, by, actor, name)) in ticks.iter().enumerate() {
            let at = TICKS + i as u64 * lm::TICK_STRIDE;
            let _ = lm::SPOT_ID.write(at, id);
            let _ = lm::TICK_KIND.write(at, kind);
            let _ = lm::TICK_ACTOR.write(at, actor);
            let _ = lm::TICK_TAKEN_BY.write(at, by);
            let _ = lm::TICK_NAME.write(at, at + lm::TICK_NAME_INLINE);
            host_sys::fake::write(at + lm::TICK_NAME_INLINE, name.as_bytes());
        }
        let _ = lm::TICK_INVISIBLE.write(TICKS + 7 * lm::TICK_STRIDE, 1);
        let _ = lm::ICONS_TICKS.write(ICONS, TICKS);
        let _ = lm::ICONS_TICK_CAP.write(ICONS, 50);
        let _ = lm::ICONS_TICK_COUNT.write(ICONS, ticks.len() as i32);
        crate::flags::fake_bools(
            FLAGS,
            &[
                (crate::flags::chest_flag(0x32), true),
                (crate::flags::hash(b"Heart_Taken"), true),
                (crate::flags::hash(b"Heart_Left"), false),
            ],
        );
        // (the Bool64bitKey list, by id: the Skulltula 0x11 taken, 0x12 not; the actors 0x31 taken, 0x33 not; the
        //  heart 0x21's own id, not its flag, 0)
        let bool64 = [(0x11u64, 1u8), (0x12, 0), (0x21, 0), (0x31, 1), (0x33, 0)];
        host_sys::fake::map(BOOL64, 0x1000);
        for (i, &(id, v)) in bool64.iter().enumerate() {
            let at = BOOL64 + i as u64 * crate::layout::flags::BOOL64_STRIDE;
            host_sys::fake::write_u64(at + crate::layout::flags::BOOL64_ID, id);
            host_sys::fake::write(at + crate::layout::flags::BOOL64_VALUE, &[v]);
        }
        let mgr = crate::flags::GameData::current().expect("the fake's flags").addr();
        host_sys::fake::write_u32(mgr + crate::layout::flags::BOOL64_AT, bool64.len() as u32);
        host_sys::fake::write_u64(mgr + crate::layout::flags::BOOL64_AT + 8, BOOL64);
        let mut e = Engine::default();
        e.screens.push(Rec { screen: PAUSE, icons: ICONS, page: "Field".to_owned(), ..Rec::default() });
        e.loaded.insert("Field".to_owned(), Arc::new(game::read_icons(ICONS, 0)));
        let answer = |e: &mut Engine| {
            e.game_icons("Field", Some(MapKind::Pause)).iter().map(|i| (i.shown, i.done)).collect::<Vec<_>>()
        };
        let (t, f) = (true, false);
        assert_eq!(answer(&mut e), [(t, t), (f, f), (t, t), (t, t), (t, t), (f, f), (f, f), (f, t)]);
        let mut o = Overrides::default();
        for kind in [GameIconKind::Skull, GameIconKind::Heart] {
            o.screens[screen_at(MapKind::Pause)].kinds.insert(kind_key(kind), (Show::Always, None));
        }
        e.overrides = Arc::new(o);
        assert_eq!(
            answer(&mut e),
            [(t, t), (f, f), (t, t), (t, t), (t, t), (f, f), (f, f), (t, t)],
            "shown always: those taken"
        );
    }

    /// The game draws a place only once it is found, a flag of the save its place update reads each frame: one of no
    /// name always; else the Bool its name names (one no Bool holds is drawn), and a carpenter's place only while the
    /// carpenters not helped yet are not 0 too. `gameIcons` gives one not found not shown, and one an override shows
    /// always shown, found or not (`map.placeShown` draws it as one of no name).
    #[test]
    fn a_place_is_shown_only_once_found_or_shown_always() {
        host_sys::fake::reset();
        const PAUSE: u64 = 0x8f80_0000;
        const ICONS: u64 = 0x8f90_0000;
        const PLACES: u64 = 0x8fa0_0000;
        const FLAGS: u64 = 0x8fb0_0000;
        const INTS: u64 = 0x8fc0_0000;
        fake_screen(PAUSE, MapKind::Pause, ICONS);
        host_sys::fake::map(ICONS, 0x500);
        host_sys::fake::map(PLACES, 0x1000);
        // (type, name)
        let places: [(i32, &str); 6] = [
            (21, "Shop_Found"),
            (29, "Shop_NotFound"),
            (17, ""),
            (24, "Shop_NoFlag"),
            (35, "Carpenter_Freed"),
            (36, "Carpenter_NotFreed"),
        ];
        for (i, &(kind, name)) in places.iter().enumerate() {
            let at = PLACES + i as u64 * lm::PLACE_STRIDE;
            let _ = lm::SPOT_ID.write(at, 0x41 + i as u64);
            let _ = lm::PLACE_TYPE.write(at, kind);
            let _ = lm::PLACE_NAME.write(at, at + lm::PLACE_NAME_INLINE);
            host_sys::fake::write(at + lm::PLACE_NAME_INLINE, name.as_bytes());
        }
        let _ = lm::ICONS_PLACES.write(ICONS, PLACES);
        let _ = lm::ICONS_PLACE_CAP.write(ICONS, lm::GAME_PLACES);
        let flag = |name: &str, on| (crate::flags::hash(name.as_bytes()), on);
        crate::flags::fake_bools(
            FLAGS,
            &[
                flag("Shop_Found", true),
                flag("Shop_NotFound", false),
                flag("Carpenter_Freed", true),
                flag("Carpenter_NotFreed", false),
            ],
        );
        // (the carpenters not helped yet, the manager's only Int: two left)
        let mgr = crate::flags::GameData::current().expect("the fake's flags").addr();
        let int = crate::layout::flags::INT;
        let entry = INTS + crate::layout::flags::SLOT_SIZE;
        host_sys::fake::map(INTS, 0x100);
        host_sys::fake::write_u32(INTS, lm::CARPENTERS_LEFT);
        host_sys::fake::write_u32(entry + int.value, 2);
        let _ = crate::layout::flags::HEADER_COUNT.write(mgr + int.at, 1);
        let _ = crate::layout::flags::HEADER_ENTRIES.write(mgr + int.at, entry);
        let _ = crate::layout::flags::HEADER_TABLE.write(mgr + int.at, INTS);
        let _ = crate::layout::flags::HEADER_SIZE.write(mgr + int.at, 1);
        let mut e = Engine::default();
        e.screens.push(Rec { screen: PAUSE, icons: ICONS, page: "Field".to_owned(), ..Rec::default() });
        e.loaded.insert("Field".to_owned(), Arc::new(game::read_icons(ICONS, places.len() as u64)));
        let shown =
            |e: &mut Engine| e.game_icons("Field", Some(MapKind::Pause)).iter().map(|i| i.shown).collect::<Vec<_>>();
        let (t, f) = (true, false);
        assert_eq!(shown(&mut e), [t, f, t, t, t, f]);
        host_sys::fake::write_u32(entry + int.value, 0);
        assert_eq!(shown(&mut e), [t, f, t, t, f, f], "every carpenter helped: none of their places");
        let mut o = Overrides::default();
        o.screens[screen_at(MapKind::Pause)].kinds.insert(kind_key(GameIconKind::Facility), (Show::Always, None));
        e.overrides = Arc::new(o);
        assert_eq!(shown(&mut e), [t; 6], "shown always: found or not");
    }

    #[test]
    fn a_question_of_the_pause_map_reads_its_record_whichever_was_made_first() {
        let both = |pause_open| [(0, Some(MapKind::Minimap), true), (1, Some(MapKind::Pause), pause_open)].into_iter();
        assert_eq!(screen_showing(both(true), None), Some(1));
        assert_eq!(screen_showing(both(true), Some(MapKind::Pause)), Some(1));
        assert_eq!(screen_showing(both(true), Some(MapKind::Minimap)), Some(0));
        // (the pause map closed, its record kept: the minimap on screen answers)
        assert_eq!(screen_showing(both(false), None), Some(0));
        assert_eq!(screen_showing(both(false), Some(MapKind::Pause)), Some(1));
        // (neither drawn lately: the pause map's)
        let closed = [(0, Some(MapKind::Minimap), false), (1, Some(MapKind::Pause), false)];
        assert_eq!(screen_showing(closed.into_iter(), None), Some(1));
        assert_eq!(screen_showing([(0, Some(MapKind::Minimap), true)].into_iter(), Some(MapKind::Pause)), None);
    }

    #[test]
    fn an_override_on_one_screen_is_that_screens_alone() {
        let ov = |select, show, on| Override { select, show, done: None, on };
        set_overrides(
            vec![
                ov(IconSelector::Kind(GameIconKind::Chest), Show::Always, Some(MapKind::Minimap)),
                ov(IconSelector::Kind(GameIconKind::Boss), Show::Never, None),
                ov(IconSelector::Placement("00000000000000a1".into()), Show::Always, Some(MapKind::Pause)),
            ],
            false,
        );
        let o = overrides().expect("set");
        let (p, m) = (MapKind::Pause, MapKind::Minimap);
        assert_eq!(o.honoured(m, GameIconKind::Chest, 1).0, Show::Always);
        assert_eq!(o.honoured(p, GameIconKind::Chest, 1).0, Show::Game, "the minimap's rule only");
        assert_eq!(
            (o.honoured(p, GameIconKind::Boss, 2).0, o.honoured(m, GameIconKind::Boss, 2).0),
            (Show::Never, Show::Never)
        );
        assert_eq!(o.honoured(p, GameIconKind::Heart, 0xa1).0, Show::Always);
        assert!(!o.tick_always, "a tick shown always on the pause map draws no minimap ticks");
        set_overrides(Vec::new(), false);
    }

    #[test]
    fn a_point_is_on_the_page_whose_frame_holds_it() {
        let frame = PageFrame { x: [100.0, -100.0], z: [-50.0, 50.0], floors: vec![(0, -10.0), (1, 5.0), (-1, -30.0)] };
        assert_eq!(frame.floor_at(0.0), Some(0));
        assert_eq!(frame.floor_at(5.0), Some(1));
        assert_eq!(frame.floor_at(-20.0), Some(-1));
        assert_eq!(frame.floor_at(-99.0), Some(-1), "below them all: the lowest");
        assert_eq!(PageFrame::default().floor_at(3.0), None);
        set_page_frame("TestTemple", Some(frame));
        set_page_frame("TestField", Some(PageFrame { x: [-1000.0, 1000.0], z: [-1000.0, 1000.0], floors: Vec::new() }));
        assert_eq!(page_at([0.0, 6.0, 0.0], Some("TestTemple")), Some(("TestTemple".into(), Some(1))));
        assert_eq!(page_at([500.0, 0.0, 0.0], Some("TestTemple")), None, "off the page");
        assert_eq!(
            page_at([0.0, 6.0, 0.0], None),
            Some(("TestTemple".into(), Some(1))),
            "the smallest page holding it"
        );
        assert_eq!(page_at([500.0, 0.0, 0.0], None), Some(("TestField".into(), None)));
        assert_eq!(page_at([5000.0, 0.0, 0.0], None), None, "no page holds it");
        assert_eq!(page_at([0.0, 0.0, 0.0], Some("Unframed")), Some(("Unframed".into(), None)), "no frame: on it");
        set_page_frame("TestTemple", None);
        set_page_frame("TestField", None);
        assert_eq!(world_to_page("P", [1.0, 2.0, 3.0]), Some([1.0, 3.0]));
    }

    /// The tests that set which screens drew ([`SEEN`]): one at a time.
    static SEEN_TESTS: Mutex<()> = Mutex::new(());

    #[test]
    fn the_seen_screens_keep_their_entries() {
        let _one = lock(&SEEN_TESTS);
        let rec = |icons| Rec { icons, ..Rec::default() };
        seen_set(&[rec(0x100), rec(0x200)]);
        SEEN.iter().find(|s| s.icons.load(Ordering::Relaxed) == 0x200).unwrap().present.store(7, Ordering::Relaxed);
        // (the first screen gone: the second keeps its entry and when it drew)
        seen_set(&[rec(0x200), rec(0x300)]);
        assert_eq!(drawn_at(0x200), Some(7));
        assert_eq!(drawn_at(0x100), None);
        assert!(SEEN.iter().any(|s| s.icons.load(Ordering::Relaxed) == 0x300));
        // (an override's site reads the screen its icons are: the minimap's kept; one not known, this thread's)
        SEEN.iter().find(|s| s.icons.load(Ordering::Relaxed) == 0x300).unwrap().kind.store(2, Ordering::Relaxed);
        assert_eq!(drawing(0x300), MapKind::Minimap);
        DRAWING.set(MapKind::Minimap);
        assert_eq!(drawing(0x200), MapKind::Minimap);
        DRAWING.set(MapKind::Pause);
        assert_eq!(drawing(0x999), MapKind::Pause);
        seen_set(&[]);
    }

    #[test]
    fn a_markers_badges_are_its_done_ones_counted() {
        let mut m = layers::tests_marker("m");
        assert_eq!(badge_frame(&m), 0);
        m.badges = vec![Badge { done: true }, Badge { done: false }];
        assert_eq!(badge_frame(&m), 1, "a badge not done is not drawn");
        m.badges = vec![Badge { done: true }; 5];
        assert_eq!(badge_frame(&m), MAX_BADGES as u8, "at most two");
        let id = MARKER_ID | (u64::from(badge_frame(&m)) << BADGE_SHIFT) | 511;
        assert_eq!(id & MARKER_ID_MASK, MARKER_ID, "the badges stay out of the marker bits");
        assert_eq!((id >> BADGE_SHIFT) & 0xff, 2);
        assert_eq!(id & 0xffff, 511);
    }

    #[test]
    fn the_targets_are_the_placed_markers_and_icons_on_the_map() {
        let k = LayerKey { owner: 1, name: "l".into(), order: 0 };
        let placed = vec![(k.clone(), "in".to_owned(), [10.0, 10.0]), (k.clone(), "out".to_owned(), [500.0, 10.0])];
        let icon = |x: f32| GameIcon {
            kind: GameIconKind::Chest,
            placement: None,
            spot: Spot { page: "P".into(), xz: [x, 20.0], floor: None },
            shown: true,
            done: false,
            drawn: Some([x, 20.0]),
        };
        let m = geom::Affine { a: 1.0, b: 0.0, c: 0.0, d: 1.0, tx: 0.0, ty: 0.0 };
        let clip = Rect { x: 0.0, y: 0.0, w: 100.0, h: 100.0 };
        let t = visible_targets(&placed, vec![icon(50.0), icon(-1.0)], &m, clip);
        assert_eq!(t.len(), 2, "{t:?}");
        assert_eq!(t[0].0, Target::Marker { layer: k, id: "in".into() });
        assert_eq!(t[1].0, Target::Game(icon(50.0)));
        // (a marker the screen had no room for is not in `placed`: never a target)
        assert!(visible_targets(&[], Vec::new(), &m, clip).is_empty());
    }

    #[test]
    fn a_page_the_files_have_no_frame_of_holds_no_point() {
        assert_eq!(page_at([0.0, 0.0, 0.0], Some("TestPending")), Some(("TestPending".into(), None)), "not read yet");
        set_page_frame("TestMissing", None);
        assert_eq!(page_at([0.0, 0.0, 0.0], Some("TestMissing")), None, "read: no frame");
        set_page_frame("TestMissing", Some(PageFrame { x: [-1.0, 1.0], z: [-1.0, 1.0], floors: Vec::new() }));
        assert_eq!(page_at([0.0, 0.0, 0.0], Some("TestMissing")), Some(("TestMissing".into(), None)));
        set_page_frame("TestMissing", Some(PageFrame { x: [f32::NAN, 1.0], z: [-1.0, 1.0], floors: Vec::new() }));
        assert_eq!(page_at([0.0, 0.0, 0.0], Some("TestMissing")), None, "a frame not finite: none");
    }

    #[test]
    fn the_last_floor_asked_wins() {
        // (floor 1 shown: 2, then 1 again before the icon update: nothing left to make)
        ask_floor(0x1000, Some(1), 2);
        assert_eq!(FLOOR_ASK.load(Ordering::Relaxed), 2);
        ask_floor(0x1000, Some(1), 1);
        assert_eq!(FLOOR_ASK.load(Ordering::Relaxed), NO_FLOOR);
        ask_floor(0x1000, Some(1), 3);
        ask_floor(0x1000, Some(1), 0);
        assert_eq!(FLOOR_ASK.load(Ordering::Relaxed), 0, "a later ask replaces an earlier one");
        FLOOR_ASK.store(NO_FLOOR, Ordering::Relaxed);
    }

    #[test]
    fn the_pools_fit_a_page_of_markers() {
        assert_eq!(PLACE_ROOM as usize, lm::GAME_PLACES as usize + MAX_MARKERS_PER_PAGE);
        assert!(u64::from(PLACE_ROOM) * lm::PLACE_STRIDE < u64::from(u32::MAX));
    }

    #[test]
    fn navi_has_its_lines_by_name() {
        assert!(NAVI_LINES.contains(&"Attention_00"));
        assert!(!navi_say("nope", false));
    }

    #[test]
    fn nothing_answers_without_the_sites() {
        // (the stand-in host's build places no map site)
        assert!(!available());
        assert_eq!(screen(MapKind::Pause), None);
        assert!(take_changes().is_empty());
        assert_eq!(set_layer(&LayerKey { owner: 1, name: "l".into(), order: 0 }, Vec::new()), Err("map not available"));
        assert_eq!(placement(MapKind::Minimap), None);
        assert!(navi_lines().is_empty());
    }
}
