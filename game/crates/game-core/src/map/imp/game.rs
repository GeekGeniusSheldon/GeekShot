//! The map screens' guest memory: reads of a screen, its panes and its icons, and the writes of the place list and
//! the ticks. Every read is bounded ([`crate::mem`]); nothing here locks or calls the game.

use std::collections::HashMap;

use super::super::{GameIconKind, MapKind, MapView};
use super::geom::{Affine, MapFrame};
use crate::layout::map as lm;
use crate::locations::Location;
use crate::mem;

/// A guest string, at most `max` bytes (`None`: none there).
pub fn string(at: u64, max: usize) -> Option<String> {
    mem::at(at, 0, 1)?;
    let b = guest::read_cstr(at, max).ok()?;
    Some(String::from_utf8_lossy(&b).into_owned())
}

/// Whether `screen` is a map screen now (its vtable).
#[must_use]
pub fn is_map_screen(screen: u64) -> bool {
    let class = Location::minimap_class.addr();
    class != 0 && mem::read::<u64>(screen, 0) == Some(class)
}

/// A map screen's kind.
#[must_use]
pub fn kind(screen: u64) -> Option<MapKind> {
    lm::SCREEN_IS_MINIMAP.read(screen).map(|m| if m != 0 { MapKind::Minimap } else { MapKind::Pause })
}

/// A map screen's icons object.
#[must_use]
pub fn icons(screen: u64) -> Option<u64> {
    lm::SCREEN_ICONS.read_ptr(screen)
}

/// The page loaded into the icons (`""` while none is).
#[must_use]
pub fn page(icons: u64) -> String {
    lm::ICONS_PAGE_NAME.read_ptr(icons).and_then(|p| string(p, 64)).unwrap_or_default()
}

/// The floor shown, on a page with floors.
#[must_use]
pub fn floor(icons: u64) -> Option<i32> {
    (lm::ICONS_HAS_FLOORS.read(icons) == Some(1)).then(|| lm::ICONS_FLOOR.read(icons)).flatten()
}

/// The pause map's view.
#[must_use]
pub fn view(screen: u64, kind: MapKind) -> MapView {
    match kind {
        MapKind::Minimap => MapView::Area,
        MapKind::Pause if lm::SCREEN_AREA_SHOWN.read(screen) == Some(1) => MapView::Area,
        MapKind::Pause => MapView::World,
    }
}

/// How far a screen that draws is in: a half while it opens or closes, else 1. Asked only of a screen whose icons drew
/// this frame or the last (`placement`), so a state that reads closed (or not at all) is a screen still drawn: 1, never
/// a map root faded out over a map the player sees.
#[must_use]
pub fn alpha(screen: u64) -> f32 {
    match lm::SCREEN_STATE.read(screen) {
        Some(lm::STATE_OPENING | lm::STATE_CLOSING) => 0.5,
        _ => 1.0,
    }
}

/// A pane's transform and size.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Pane {
    pub m: [f32; lm::PANE_TRANSFORM_FLOATS],
    pub size: [f32; 2],
}

/// The pane at `pane`.
#[must_use]
pub fn pane(pane: u64) -> Option<Pane> {
    let mut b = [0u8; 4 * lm::PANE_TRANSFORM_FLOATS + 8];
    if !mem::read_bytes(pane, lm::PANE_TRANSFORM, &mut b) {
        return None;
    }
    let f = |i: usize| f32::from_le_bytes([b[4 * i], b[4 * i + 1], b[4 * i + 2], b[4 * i + 3]]);
    let mut m = [0.0f32; lm::PANE_TRANSFORM_FLOATS];
    for (i, v) in m.iter_mut().enumerate() {
        *v = f(i);
    }
    let size = [f(lm::PANE_TRANSFORM_FLOATS), f(lm::PANE_TRANSFORM_FLOATS + 1)];
    m.iter().chain(&size).all(|v| v.is_finite()).then_some(Pane { m, size })
}

/// A screen's layout's pane table (the key its panes are kept by).
#[must_use]
pub fn pane_table(screen: u64) -> Option<u64> {
    lm::LAYOUT_TABLE.read_ptr(lm::SCREEN_LAYOUT.read_ptr(screen)?)
}

/// A pane table's panes by name.
#[must_use]
pub fn panes(table: u64) -> HashMap<String, u64> {
    let mut out = HashMap::new();
    let (Some(res), Some(first), Some(count)) =
        (lm::TABLE_RES.read_ptr(table), lm::TABLE_FIRST_PANE.read_ptr(table), lm::TABLE_COUNT.read(table))
    else {
        return out;
    };
    let Some(names) = lm::RES_PANE_NAMES.read_ptr(res) else { return out };
    for i in 0..u64::from(count.min(lm::PANES_MAX)) {
        if let Some(name) = mem::read_ptr(names, 8 * i).and_then(|p| string(p, lm::PANE_NAME_MAX)) {
            out.insert(name, first + lm::PANE_STRIDE * i);
        }
    }
    out
}

/// What the icons say of their map, and the pane they are drawn in: map space to the layout.
#[must_use]
pub fn map_to_layout(screen: u64, icons: u64) -> Option<Affine> {
    let f = |field: crate::mem::Field<f32>| field.read(icons);
    let frame = MapFrame {
        origin: [f(lm::ICONS_ORIGIN_X)?, f(lm::ICONS_ORIGIN_Y)?],
        scale: f(lm::ICONS_SCALE)?,
        across: f(lm::ICONS_ACROSS)?,
        up: f(lm::ICONS_UP)?,
        zoom: f(lm::ICONS_ZOOM)?,
        offset: [f(lm::ICONS_OFFSET_X)?, f(lm::ICONS_OFFSET_Z)?],
        mirrored: lm::SCREEN_MIRRORED.read(screen) == Some(1),
    };
    let local = frame.to_pane()?;
    // (#4048: the minimap draws its icons at another scale than its icons' parent pane says (twice it in a run, and
    // nearer half again in others): there the pane is fitted to where the game drew the icons it shows, when it shows
    // enough of them, else the last fit of that minimap kept; the parent pane's transform before any fit, and on the
    // pause map, where the two agree)
    let drawn = if kind(screen) == Some(MapKind::Minimap) { kept_fit(icons, drawn_pane(icons, &local)) } else { None };
    let parent = match drawn {
        Some(d) => d,
        None => Affine::from_pane(&pane(lm::ICONS_PLACE_PARENT.read_ptr(icons)?)?.m),
    };
    let m = local.then(&parent);
    m.finite().then_some(m)
}

/// The icons' pane as the game drew it: fitted ([`super::geom::fit_drawn`]) from the places the place list shows,
/// each at its place in the pane (`local`, the spot's) and where its slot's pane was drawn.
fn drawn_pane(icons: u64, local: &Affine) -> Option<Affine> {
    let slots = lm::ICONS_PLACE_SLOTS.read_ptr(icons)?;
    let count = u64::from(lm::ICONS_PLACE_SLOT_COUNT.read(icons)?);
    let places = lm::ICONS_PLACES.read_ptr(icons)?;
    let n = u64::try_from(lm::ICONS_PLACE_COUNT.read(icons)?).ok()?;
    let mut pairs = Vec::new();
    for i in 0..count.min(n).min(DRAWN_MAX) {
        let Some(slot) = mem::read_ptr(slots, 8 * i) else { continue };
        if lm::SLOT_SHOWN.read(slot) != Some(1) {
            continue;
        }
        let e = places + i * lm::PLACE_STRIDE;
        let (Some(x), Some(z), Some(part)) = (lm::SPOT_X.read(e), lm::SPOT_Z.read(e), lm::SLOT_PART.read_ptr(slot))
        else {
            continue;
        };
        if let Some(p) = pane(part + lm::PLACE_PART_PANE) {
            pairs.push((local.apply([x, z]), [p.m[9], p.m[10]]));
        }
    }
    super::geom::fit_drawn(&pairs)
}

/// The last fit of a minimap's icons pane ([`drawn_pane`]), by its icons object: what it is drawn with while it shows
/// too few places to fit (one marker, or none), so its transform does not jump to the parent pane's and back.
static LAST_FIT: std::sync::Mutex<Option<(u64, Affine)>> = std::sync::Mutex::new(None);

/// `fit` kept as `icons`' last when there is one, else `icons`' last kept.
fn kept_fit(icons: u64, fit: Option<Affine>) -> Option<Affine> {
    let mut last = LAST_FIT.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    match fit {
        Some(f) => {
            *last = Some((icons, f));
            Some(f)
        }
        None => last.filter(|(i, _)| *i == icons).map(|(_, f)| f),
    }
}

/// The most shown places [`drawn_pane`] reads.
const DRAWN_MAX: u64 = 32;

/// One of the game's own icons as the page load left it.
#[derive(Debug, Clone, PartialEq)]
pub struct RawIcon {
    pub kind: GameIconKind,
    pub id: u64,
    pub xz: [f32; 2],
    pub floor: Option<i32>,
    /// Its entry's address (a tick's, written by the overrides).
    pub at: u64,
    /// A tick the game hides (a heart's, in a box).
    pub game_hidden: bool,
}

fn spot(at: u64) -> Option<(u64, [f32; 2])> {
    Some((lm::SPOT_ID.read(at)?, [lm::SPOT_X.read(at)?, lm::SPOT_Z.read(at)?]))
}

/// The entries of a list (count, capacity, array), at most `max`.
fn list(
    icons: u64,
    count: crate::mem::Field<i32>,
    cap: crate::mem::Field<u32>,
    array: crate::mem::Field<u64>,
) -> (u64, u64) {
    let n = u64::try_from(count.read(icons).unwrap_or(0)).unwrap_or(0);
    let n = n.min(u64::from(cap.read(icons).unwrap_or(0))).min(4096);
    match array.read_ptr(icons) {
        Some(a) => (a, n),
        None => (0, 0),
    }
}

/// The game's own icons in the icons now; `places` of the place list (the game's own, below the mods').
#[must_use]
pub fn read_icons(icons: u64, places: u64) -> Vec<RawIcon> {
    let floors = lm::ICONS_HAS_FLOORS.read(icons) == Some(1);
    let fl = |f: Option<i32>| if floors { f } else { None };
    let mut out = Vec::new();
    let (a, n) = list(icons, lm::ICONS_CHEST_COUNT, lm::ICONS_CHEST_CAP, lm::ICONS_CHESTS);
    for i in 0..n {
        let at = a + i * lm::SPOT_STRIDE;
        if let Some((id, xz)) = spot(at) {
            out.push(RawIcon {
                kind: GameIconKind::Chest,
                id,
                xz,
                floor: fl(lm::SPOT_FLOOR.read(at)),
                at,
                game_hidden: false,
            });
        }
    }
    let (a, n) = list(icons, lm::ICONS_TICK_COUNT, lm::ICONS_TICK_CAP, lm::ICONS_TICKS);
    for i in 0..n {
        let at = a + i * lm::TICK_STRIDE;
        let Some((id, xz)) = spot(at) else { continue };
        let kind = match lm::TICK_KIND.read(at) {
            Some(lm::TICK_SKULL) => GameIconKind::Skull,
            Some(lm::TICK_HEART) => GameIconKind::Heart,
            _ => GameIconKind::Other,
        };
        let game_hidden = kind == GameIconKind::Heart && lm::TICK_INVISIBLE.read(at) == Some(1);
        out.push(RawIcon { kind, id, xz, floor: fl(lm::TICK_FLOOR.read(at)), at, game_hidden });
    }
    let (a, n) = list(icons, lm::ICONS_TABLET_COUNT, lm::ICONS_TABLET_CAP, lm::ICONS_TABLETS);
    for i in 0..n {
        let at = a + i * lm::SPOT_STRIDE;
        if let Some((id, xz)) = spot(at) {
            out.push(RawIcon {
                kind: GameIconKind::Tablet,
                id,
                xz,
                floor: fl(lm::SPOT_FLOOR.read(at)),
                at,
                game_hidden: false,
            });
        }
    }
    if lm::ICONS_HAS_BOSS.read(icons) == Some(1)
        && let Some((id, xz)) = spot(icons + lm::ICONS_BOSS)
    {
        let floor = fl(lm::ICONS_BOSS_FLOOR.read(icons));
        out.push(RawIcon { kind: GameIconKind::Boss, id, xz, floor, at: icons + lm::ICONS_BOSS, game_hidden: false });
    }
    if let Some(a) = lm::ICONS_PLACES.read_ptr(icons) {
        for i in 0..places.min(u64::from(lm::ICONS_PLACE_CAP.read(icons).unwrap_or(0))) {
            let at = a + i * lm::PLACE_STRIDE;
            if let Some((id, xz)) = spot(at) {
                let floor = fl(lm::SPOT_FLOOR.read(at));
                out.push(RawIcon { kind: GameIconKind::Facility, id, xz, floor, at, game_hidden: false });
            }
        }
    }
    out
}

/// How many place entries and slots the icons have room for.
#[must_use]
pub fn place_room(icons: u64) -> u64 {
    let cap = u64::from(lm::ICONS_PLACE_CAP.read(icons).unwrap_or(0));
    let slots = u64::from(lm::ICONS_PLACE_SLOT_COUNT.read(icons).unwrap_or(0));
    cap.min(slots)
}

/// One place entry the mods' markers fill.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Fill {
    pub id: u64,
    pub xz: [f32; 2],
    pub floor: i32,
    pub kind: i32,
}

/// Writes the place list's entries from `from` and its count: the game's own `from` entries kept, the mods' after
/// them (an empty name: drawn without a flag of the game's). `false` when the list could not be written whole.
#[must_use]
pub fn write_places(icons: u64, from: u64, fills: &[Fill]) -> bool {
    let Some(a) = lm::ICONS_PLACES.read_ptr(icons) else { return false };
    let room = place_room(icons);
    if from + fills.len() as u64 > room {
        return false;
    }
    let mut ok = true;
    for (i, f) in fills.iter().enumerate() {
        let at = a + (from + i as u64) * lm::PLACE_STRIDE;
        let mut e = [0u8; lm::PLACE_STRIDE as usize];
        let mut put = |off: u64, b: &[u8]| {
            let off = usize::try_from(off).unwrap_or(usize::MAX);
            if let Some(d) = e.get_mut(off..off.saturating_add(b.len())) {
                d.copy_from_slice(b);
            }
        };
        put(lm::SPOT_ID.offset(), &f.id.to_le_bytes());
        put(lm::SPOT_X.offset(), &f.xz[0].to_le_bytes());
        put(lm::SPOT_Z.offset(), &f.xz[1].to_le_bytes());
        put(lm::SPOT_FLOOR.offset(), &f.floor.to_le_bytes());
        put(lm::PLACE_TYPE.offset(), &f.kind.to_le_bytes());
        put(lm::PLACE_NAME.offset(), &(at + lm::PLACE_NAME_INLINE).to_le_bytes());
        put(lm::PLACE_NAME_CAP.offset(), &lm::PLACE_NAME_ROOM.to_le_bytes());
        ok &= mem::write_bytes(at, 0, &e);
    }
    let n = i32::try_from(from as usize + fills.len()).unwrap_or(i32::MAX);
    ok && lm::ICONS_PLACE_COUNT.write(icons, n)
}

/// Makes the entries `from` to `to` of a grown place list as the constructor makes its ten.
pub fn init_places(array: u64, from: u32, to: u32) {
    for i in from..to {
        let at = array + u64::from(i) * lm::PLACE_STRIDE;
        let _ = lm::PLACE_TYPE.write(at, 0);
        let _ = lm::PLACE_NAME.write(at, at + lm::PLACE_NAME_INLINE);
        let _ = lm::PLACE_NAME_CAP.write(at, lm::PLACE_NAME_ROOM);
        let _ = mem::write::<u8>(at, lm::PLACE_NAME_INLINE, 0);
        let _ = mem::write::<u8>(at, lm::PLACE_NAME_END, 0);
    }
}

/// Makes the names `from` to `to` of a grown clones' names list as the constructor makes its nine.
pub fn init_names(array: u64, from: u32, to: u32) {
    for i in from..to {
        let at = array + u64::from(i) * lm::NAME_STRIDE;
        let _ = lm::NAME_PTR.write(at, at + lm::NAME_INLINE);
        let _ = lm::NAME_CAP.write(at, lm::NAME_ROOM);
        let _ = mem::write::<u8>(at, lm::NAME_INLINE, 0);
        let _ = mem::write::<u8>(at, lm::NAME_END, 0);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_minimap_with_too_few_places_keeps_its_last_fit() {
        let f = Affine { a: 2.0, b: 0.0, c: 0.0, d: 2.0, tx: 5.0, ty: -3.0 };
        assert_eq!(kept_fit(0x10, Some(f)), Some(f));
        // (no fit this frame: the last one of these icons; another icons object's: none)
        assert_eq!(kept_fit(0x10, None), Some(f));
        assert_eq!(kept_fit(0x20, None), None);
    }
}
