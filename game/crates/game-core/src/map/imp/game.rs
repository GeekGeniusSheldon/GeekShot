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

/// Whether a minimap screen is drawn: not while the game hides it where Link is ([`lm::SCREEN_MAY_SHOW`], in a grotto)
/// or it is not drawn at all ([`lm::SCREEN_VISIBLE`], the player's Minimap switch). A field that reads nothing leaves it
/// drawn.
#[must_use]
pub fn minimap_shown(screen: u64) -> bool {
    lm::SCREEN_MAY_SHOW.read(screen) != Some(0) && lm::SCREEN_VISIBLE.read(screen) != Some(0)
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

/// A screen's layout's root pane, the one every pane it draws hangs under.
#[must_use]
pub fn root_pane(screen: u64) -> Option<u64> {
    lm::TABLE_FIRST_PANE.read_ptr(pane_table(screen)?)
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

/// What the icons say of their map, and the pane they are drawn in: map space to the layout. Every map layer places
/// an icon at its spot divided by the pane's own scale ([`lm::PANE_SCALE_X`]), then the pane's transform draws it.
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
    let parent = lm::ICONS_PLACE_PARENT.read_ptr(icons)?;
    let own = Affine {
        a: 1.0 / lm::PANE_SCALE_X.read(parent)?,
        b: 0.0,
        c: 0.0,
        d: 1.0 / lm::PANE_SCALE_Y.read(parent)?,
        tx: 0.0,
        ty: 0.0,
    };
    let m = frame.to_pane()?.then(&own).then(&Affine::from_pane(&pane(parent)?.m));
    m.finite().then_some(m)
}

/// One of the game's own icons as the page load left it.
#[derive(Debug, Clone, PartialEq)]
pub struct RawIcon {
    pub kind: GameIconKind,
    pub id: u64,
    pub xz: [f32; 2],
    pub floor: Option<i32>,
    /// Its entry's address (a tick's, written by the overrides).
    pub at: u64,
    /// Its entry's index in its kind's list: the slot the game draws it in ([`drawn`]).
    pub index: u64,
    /// A tick the game hides (a heart's, in a box).
    pub game_hidden: bool,
    /// The save's flag that says a tick is taken; `None` for an icon of another kind, and for a tick the game never
    /// draws (a Skulltula of no id, a heart with no actor or no name).
    pub taken_by: Option<TickFlag>,
    /// The save's flags that say a place is found; `None` for an icon of another kind, and for a place of no name,
    /// which the game draws always.
    pub found_by: Option<PlaceFlag>,
}

/// The save's flag a tick is taken by, which the ticks' update reads each frame: the game draws a tick only once it is
/// taken, and then as done.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TickFlag {
    /// A Bool64bitKey flag, by a placement's id: a Gold Skulltula's own, a Piece of Heart's actor's.
    Placement(u64),
    /// The Bool of the chest a Piece of Heart is in, by the chest's id ([`crate::flags::chest_flag`]).
    Chest(u64),
    /// A Bool, by its name's hash.
    Bool(u32),
}

/// The flag a Piece of Heart's tick at `at` is taken by, by its entry's [`lm::TICK_TAKEN_BY`].
fn heart_flag(at: u64) -> Option<TickFlag> {
    match lm::TICK_TAKEN_BY.read(at)? {
        lm::TAKEN_BY_ACTOR => lm::TICK_ACTOR.read(at).filter(|&id| id != 0).map(TickFlag::Placement),
        lm::TAKEN_BY_CHEST => lm::TICK_ACTOR.read(at).map(TickFlag::Chest),
        // (a Bool's: the game looks in the BoolArray and the BoolExp flags too, which hold none of these names)
        _ => name_hash::<{ lm::TICK_NAME_ROOM as usize - 1 }>(lm::TICK_NAME.read(at)?).map(TickFlag::Bool),
    }
}

/// The save's flags a place is found by, which the place update reads each frame: the game draws a place only once it
/// is found.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PlaceFlag {
    /// The Bool its name names, by the name's hash.
    pub name: u32,
    /// One of the carpenters' places ([`lm::CARPENTER_TYPES`]): found only while [`lm::CARPENTERS_LEFT`] is not 0 too.
    pub carpenter: bool,
}

/// The flags a place at `at` is found by, from its name and its type.
fn place_flag(at: u64) -> Option<PlaceFlag> {
    let name = name_hash::<{ lm::PLACE_NAME_ROOM as usize - 1 }>(lm::PLACE_NAME.read(at)?)?;
    let carpenter = lm::PLACE_TYPE.read(at).is_some_and(|t| lm::CARPENTER_TYPES.contains(&t));
    Some(PlaceFlag { name, carpenter })
}

/// The hash of a name an entry keeps (its string at `ptr`, at most `LEN` bytes); `None` for an empty name, or one not
/// read.
fn name_hash<const LEN: usize>(ptr: u64) -> Option<u32> {
    let mut name = [0u8; LEN];
    if !mem::read_bytes(ptr, 0, &mut name) {
        return None;
    }
    let name = name.split(|&b| b == 0).next().unwrap_or_default();
    (!name.is_empty()).then(|| crate::flags::hash(name))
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
                index: i,
                game_hidden: false,
                taken_by: None,
                found_by: None,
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
        let taken_by = match kind {
            // (a Skulltula of no id is never drawn)
            GameIconKind::Skull => (id != 0).then_some(TickFlag::Placement(id)),
            GameIconKind::Heart => heart_flag(at),
            _ => None,
        };
        out.push(RawIcon {
            kind,
            id,
            xz,
            floor: fl(lm::TICK_FLOOR.read(at)),
            at,
            index: i,
            game_hidden,
            taken_by,
            found_by: None,
        });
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
                index: i,
                game_hidden: false,
                taken_by: None,
                found_by: None,
            });
        }
    }
    if lm::ICONS_HAS_BOSS.read(icons) == Some(1)
        && let Some((id, xz)) = spot(icons + lm::ICONS_BOSS)
    {
        let floor = fl(lm::ICONS_BOSS_FLOOR.read(icons));
        out.push(RawIcon {
            kind: GameIconKind::Boss,
            id,
            xz,
            floor,
            at: icons + lm::ICONS_BOSS,
            index: 0,
            game_hidden: false,
            taken_by: None,
            found_by: None,
        });
    }
    if let Some(a) = lm::ICONS_PLACES.read_ptr(icons) {
        for i in 0..places.min(u64::from(lm::ICONS_PLACE_CAP.read(icons).unwrap_or(0))) {
            let at = a + i * lm::PLACE_STRIDE;
            if let Some((id, xz)) = spot(at) {
                let floor = fl(lm::SPOT_FLOOR.read(at));
                out.push(RawIcon {
                    kind: GameIconKind::Facility,
                    id,
                    xz,
                    floor,
                    at,
                    index: i,
                    game_hidden: false,
                    taken_by: None,
                    found_by: place_flag(at),
                });
            }
        }
    }
    out
}

/// What [`drawn`] reads once and keeps: each pane's index in its layout by the layout's resource and the pane's name
/// (every slot of a kind is made from one resource), and in one call the panes above whose drawn chain is known (the
/// same for every icon of a kind).
#[derive(Debug, Default)]
pub struct DrawnReads {
    index: HashMap<(u64, &'static str), u64>,
    above: HashMap<u64, bool>,
}

impl DrawnReads {
    /// The pane indices kept at most (a few a resource).
    const INDICES_MAX: usize = 256;

    /// A new call: the panes above are read again (they change from frame to frame).
    pub fn start(&mut self) {
        self.above.clear();
    }

    /// The pane named `name` in the layout's table `table`: its index as kept while its name there is still `name`.
    fn pane(&mut self, table: u64, name: &'static str) -> Option<u64> {
        let res = lm::TABLE_RES.read_ptr(table)?;
        let first = lm::TABLE_FIRST_PANE.read_ptr(table)?;
        let count = u64::from(lm::TABLE_COUNT.read(table)?.min(lm::PANES_MAX));
        let names = lm::RES_PANE_NAMES.read_ptr(res)?;
        let named = |i: u64| {
            i < count && mem::read_ptr(names, 8 * i).and_then(|p| string(p, lm::PANE_NAME_MAX)).as_deref() == Some(name)
        };
        let i = match self.index.get(&(res, name)) {
            Some(&i) if named(i) => i,
            _ => {
                let i = (0..count).find(|&i| named(i))?;
                if self.index.len() >= Self::INDICES_MAX {
                    self.index.clear();
                }
                self.index.insert((res, name), i);
                i
            }
        };
        first.checked_add(lm::PANE_STRIDE * i)
    }
}

/// Where the game draws one of its icons now, in the layout's space: the middle of its picture, drawn at a pane of the
/// part of its kind's slot `index` (an entry of a list is drawn in the slot of its index), under the screen's root pane
/// `top`. `None` while no such pane is drawn ([`drawn_now`]).
#[must_use]
pub fn drawn(icons: u64, top: u64, kind: GameIconKind, index: u64, reads: &mut DrawnReads) -> Option<[f32; 2]> {
    let (slot, names) = match kind {
        GameIconKind::Boss => (lm::ICONS_BOSS_SLOT.read_ptr(icons)?, lm::BOSS_PANES),
        GameIconKind::Chest => {
            (slot(icons, lm::ICONS_CHEST_SLOT_COUNT, lm::ICONS_CHEST_SLOTS, index)?, lm::CHEST_PANES)
        }
        GameIconKind::Tablet => {
            (slot(icons, lm::ICONS_TABLET_SLOT_COUNT, lm::ICONS_TABLET_SLOTS, index)?, lm::TABLET_PANES)
        }
        GameIconKind::Facility => {
            (slot(icons, lm::ICONS_PLACE_SLOT_COUNT, lm::ICONS_PLACE_SLOTS, index)?, lm::PLACE_PANES)
        }
        GameIconKind::Skull | GameIconKind::Heart | GameIconKind::Other => {
            (slot(icons, lm::ICONS_TICK_SLOT_COUNT, lm::ICONS_TICK_SLOTS, index)?, lm::TICK_PANES)
        }
    };
    let table = lm::LAYOUT_TABLE.read_ptr(lm::SLOT_PART.read_ptr(slot)?)?;
    for name in names {
        if let Some(at) = reads.pane(table, name)
            && drawn_now(at, top, &mut reads.above)
        {
            let m = Affine::from_pane(&pane(at)?.m);
            return Some([m.tx, m.ty]);
        }
    }
    None
}

/// Whether the layouts draw `pane` now, and so made its transform this time: it has [`lm::PANE_DRAWN`], and every pane
/// above it, up through the layouts it hangs in to the screen's root pane `top`, bit 0 of [`lm::PANE_FLAGS`]. `above`
/// keeps what was found of each pane above walked, for the icons after.
fn drawn_now(pane: u64, top: u64, above: &mut HashMap<u64, bool>) -> bool {
    let has = |p: u64, bits: u8| lm::PANE_FLAGS.read(p).is_some_and(|f| f & bits == bits);
    if !has(pane, lm::PANE_DRAWN) {
        return false;
    }
    let mut walked = Vec::new();
    let mut at = pane;
    let shown = loop {
        let Some(p) = parent(at).filter(|&p| p != 0) else { break false };
        if let Some(&known) = above.get(&p) {
            break known;
        }
        walked.push(p);
        if !has(p, 1) || walked.len() > lm::PANE_DEPTH_MAX {
            break false;
        }
        if p == top {
            break true;
        }
        at = p;
    };
    for p in walked {
        above.insert(p, shown);
    }
    shown
}

/// The pane `pane` hangs under: its parent in its layout's table, or for the table's root the pane its layout hangs
/// under in the layout above (0 for the top layout's root).
fn parent(pane: u64) -> Option<u64> {
    let table = lm::PANE_TABLE.read_ptr(pane)?;
    let first = lm::TABLE_FIRST_PANE.read_ptr(table)?;
    let offset = pane.checked_sub(first)?;
    let index = offset / lm::PANE_STRIDE;
    if offset % lm::PANE_STRIDE != 0 || index >= u64::from(lm::TABLE_COUNT.read(table)?) {
        return None;
    }
    if index == 0 {
        return lm::TABLE_PARENT_PANE.read(table);
    }
    let up = lm::TREE_PARENT.read(lm::TABLE_TREE.read_ptr(table)?.checked_add(index * lm::TREE_STRIDE)?)?;
    (u64::from(up) < index).then(|| first.checked_add(u64::from(up) * lm::PANE_STRIDE)).flatten()
}

/// The `index`th slot of a kind's slots (count, array).
fn slot(icons: u64, count: crate::mem::Field<u32>, array: crate::mem::Field<u64>, index: u64) -> Option<u64> {
    (index < u64::from(count.read(icons)?)).then(|| mem::read_ptr(array.read_ptr(icons)?, 8 * index)).flatten()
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

    const SCREEN: u64 = 0x8f10_0000;
    const ICONS: u64 = 0x8f20_0000;
    const PARENT: u64 = 0x8f30_0000;

    /// A field page's frame: 960 layout px across a 300 m picture centred at (-5, -12).
    const FRAME: MapFrame = MapFrame {
        origin: [-5.0, -12.0],
        scale: 300.0,
        across: 960.0,
        up: 1.0,
        zoom: 1.0,
        offset: [0.0, 0.0],
        mirrored: false,
    };

    /// A map screen whose icons hold [`FRAME`], placed in a parent pane drawn at `drawn` and of its own scale `own`.
    fn fake_map(drawn: Affine, own: [f32; 2]) {
        host_sys::fake::reset();
        host_sys::fake::map(SCREEN, 0x3000);
        host_sys::fake::map(ICONS, 0x500);
        host_sys::fake::map(PARENT, lm::PANE_STRIDE as usize);
        let _ = lm::ICONS_PLACE_PARENT.write(ICONS, PARENT);
        for (field, v) in [
            (lm::ICONS_ORIGIN_X, FRAME.origin[0]),
            (lm::ICONS_ORIGIN_Y, FRAME.origin[1]),
            (lm::ICONS_SCALE, FRAME.scale),
            (lm::ICONS_ACROSS, FRAME.across),
            (lm::ICONS_UP, FRAME.up),
            (lm::ICONS_ZOOM, FRAME.zoom),
            (lm::ICONS_OFFSET_X, FRAME.offset[0]),
            (lm::ICONS_OFFSET_Z, FRAME.offset[1]),
        ] {
            let _ = field.write(ICONS, v);
        }
        fake_pane(PARENT, drawn);
        let _ = lm::PANE_SCALE_X.write(PARENT, own[0]);
        let _ = lm::PANE_SCALE_Y.write(PARENT, own[1]);
    }

    /// The pane at `at` drawn at `drawn`.
    fn fake_pane(at: u64, drawn: Affine) {
        let mut m = [0.0f32; lm::PANE_TRANSFORM_FLOATS];
        (m[0], m[1], m[3], m[4], m[9], m[10]) = (drawn.a, drawn.b, drawn.c, drawn.d, drawn.tx, drawn.ty);
        let bytes: Vec<u8> = m.iter().flat_map(|v| v.to_le_bytes()).collect();
        host_sys::fake::write(at + lm::PANE_TRANSFORM, &bytes);
    }

    /// #4048 item 3: a field's minimap, its pane drawn at half its size and of its own scale 0.5, draws 960 / 300 =
    /// 3.2 units a metre (as seen in the game); the pause map's pane, of scale 1, draws what it is drawn at; one scaled
    /// unevenly divides each way. The page's centre is the pane's origin whatever the scale.
    #[test]
    fn an_icon_is_placed_by_its_parent_panes_own_scale() {
        let drawn = Affine { a: 0.5, b: 0.0, c: 0.0, d: 0.5, tx: 1456.0, ty: -230.0 };
        let centre = [FRAME.origin[0], FRAME.origin[1]];
        for (own, per_metre) in [([0.5, 0.5], [3.2, 3.2]), ([1.0, 1.0], [1.6, 1.6]), ([0.5, 0.25], [3.2, 6.4])] {
            fake_map(drawn, own);
            let m = map_to_layout(SCREEN, ICONS).expect("a transform");
            let at = |dx: f32, dz: f32| m.apply([centre[0] + dx, centre[1] + dz]);
            let near = |a: f32, b: f32| (a - b).abs() < 1e-3;
            let (c, x, z) = (at(0.0, 0.0), at(1.0, 0.0), at(0.0, 1.0));
            assert!(near(c[0], drawn.tx) && near(c[1], drawn.ty), "{own:?}: the centre at {c:?}");
            assert!(
                near(x[0] - c[0], per_metre[0]) && near(c[1] - z[1], per_metre[1]),
                "{own:?}: {x:?}, {z:?} from {c:?}"
            );
        }
    }

    /// A minimap's transform is its pane's alone, whatever its place slots hold: its places drawn where the game draws
    /// them, then the entries a mod's markers no longer use put away, which the game draws clamped into the corner
    /// towards the put-away spot.
    #[test]
    fn a_minimaps_transform_stays_when_its_places_are_put_away() {
        const SLOTS: u64 = 0x8f40_0000;
        const PLACES: u64 = 0x8f50_0000;
        const PARTS: u64 = 0x9000_0000;
        const N: u64 = 8;
        let drawn = Affine { a: 0.5, b: 0.0, c: 0.0, d: 0.5, tx: 1456.0, ty: -230.0 };
        fake_map(drawn, [0.5, 0.5]);
        let _ = lm::SCREEN_IS_MINIMAP.write(SCREEN, 1);
        host_sys::fake::map(SLOTS, 0x1000);
        host_sys::fake::map(PLACES, (N * lm::PLACE_STRIDE) as usize);
        let _ = lm::ICONS_PLACE_SLOTS.write(ICONS, SLOTS);
        let _ = lm::ICONS_PLACE_SLOT_COUNT.write(ICONS, N as u32);
        let _ = lm::ICONS_PLACES.write(ICONS, PLACES);
        let _ = lm::ICONS_PLACE_COUNT.write(ICONS, N as i32);
        let local = FRAME.to_pane().expect("a frame");
        let place = |i: u64, spot: [f32; 2], at: [f32; 2]| {
            let (slot, part) = (SLOTS + 0x100 + 0x40 * i, PARTS + 0x1000 * i);
            host_sys::fake::write_u64(SLOTS + 8 * i, slot);
            let _ = lm::SLOT_SHOWN.write(slot, 1);
            let _ = lm::SLOT_PART.write(slot, part);
            let _ = lm::SPOT_X.write(PLACES + i * lm::PLACE_STRIDE, spot[0]);
            let _ = lm::SPOT_Z.write(PLACES + i * lm::PLACE_STRIDE, spot[1]);
            fake_pane(part + lm::PLACE_PART_PANE, Affine { a: 0.0, b: 0.0, c: 0.0, d: 0.0, tx: at[0], ty: at[1] });
        };
        for i in 0..N {
            host_sys::fake::map(PARTS + 0x1000 * i, 0x1000);
        }
        #[allow(clippy::cast_precision_loss)]
        let spot = |i: u64| [FRAME.origin[0] + 12.0 * i as f32, FRAME.origin[1] - 9.0 * i as f32];
        for i in 0..N {
            let l = local.apply(spot(i));
            place(i, spot(i), drawn.apply([l[0] / 0.5, l[1] / 0.5]));
        }
        let shown = map_to_layout(SCREEN, ICONS).expect("a transform");
        for i in 2..N {
            place(i, super::super::PUT_AWAY, drawn.apply([140.0, -140.0]));
        }
        assert_eq!(map_to_layout(SCREEN, ICONS), Some(shown));
        let (a, b) = (shown.apply(FRAME.origin), shown.apply([FRAME.origin[0] + 1.0, FRAME.origin[1]]));
        assert!((b[0] - a[0] - 3.2).abs() < 1e-3, "{a:?} to {b:?}");
    }

    #[test]
    fn a_parent_pane_of_no_scale_places_nothing() {
        fake_map(Affine { a: 1.0, b: 0.0, c: 0.0, d: 1.0, tx: 0.0, ty: 0.0 }, [0.0, 0.5]);
        assert_eq!(map_to_layout(SCREEN, ICONS), None);
    }
}
