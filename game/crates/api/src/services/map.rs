//! `longshot/map` and `longshot/navi` (api::services::map, over [`game_core::map`]): the map screens read
//! (`state.read`), the mods' marker layers, the overrides of the game's own icons (under the claim `map.game-icons`),
//! the pause map's cursor and floor (`map.draw`), and Navi's lines (`navi`).
//!
//! The game's map is reached through [`MapGame`]: the game's own ([`GameMap`], `game_core::map`'s functions), or a
//! stand-in's (`Hosts::map`: `mod test`'s fake map screen). Nothing here reads the game's memory.
//!
//! **Layers live on the host.** A layer's markers are parsed and checked at the call (`map.layer`, `layer.set`,
//! `layer.add`, a marker's `set`), kept here, and handed to the game side whole once a frame at the frame's end, for
//! the layers that changed ([`Services::map_frame_end`]), which diffs them by id: the game draws them every frame with
//! no script running. A marker's PNG is one of the mod's UI images (`api::services::ui`'s image set), its texture key
//! the mod's UI serial and the image's id.
//!
//! **Events.** `map.changed` (37) from the game side's changes since the last frame; `map.focused` and `map.chosen`
//! (38, 39) from the cursor's, each mod told its own view: its own marker by layer, id and data, another mod's as
//! `other`.

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::sync::Arc;

use game_core::map::{self as gm, LayerKey, MapKind as GKind, Picture, Spot};
use game_sites::MainThread;

use crate::bindings::{
    EventId, GameIcon, GameIconKind, HandleType, MapApi, MapAt, MapChange, MapCursorApi, MapCursorOptions, MapKind,
    MapLayerApi, MapLayerOptions, MapMarkerApi, MapOverrideOptions, MapPage, MapPoint, MapScreen, MapScreenOptions,
    MapShow, MapTarget, MapTargetKind, MapView, MarkerAtOptions, NaviApi, NaviSayOptions, PageAtOptions, ScreenPoint,
    Vec3,
};
use crate::call::{CallCx, ModId};
use crate::error::{ApiError, ApiResult, ErrorClass};
use crate::script::ScriptHost;
use crate::value::{Handle, Json, ToValue};

use super::Services;
use super::slots::Slots;

/// A layer's name and a marker's id, at most bytes.
pub const NAME_MAX: usize = 64;
/// A marker's `data` as JSON, at most bytes.
pub const DATA_MAX: usize = 1024;
/// A marker's scale.
pub const SCALE: (f64, f64) = (0.25, 4.0);
/// `markerAt`'s radius when left out, and at most, in HUD pixels.
pub const RADIUS: (f64, f64) = (24.0, 256.0);
/// A mod's Navi lines are this far apart at least, in nanoseconds.
pub const NAVI_GAP_NS: i64 = 2_000_000_000;
/// The claim a mod's manifest names to change the game's icons.
pub const ICONS_CLAIM: &str = "map.game-icons";
/// Layers all mods hold at once (each mod [`gm::MAX_LAYERS_PER_MOD`]).
const LAYER_SLOTS: usize = 4096;
/// Marker handles all mods hold at once.
const MARKER_SLOTS: usize = 1 << 16;
/// A mod's PNGs its layers name at once, all its layers together: the game side's, which refuses a mod's 17th picture.
pub const MAX_PICTURES: usize = gm::MAX_PICTURES_PER_MOD;
/// A mod's PNGs as the game side holds them ([`MapService::held_named`]): the keys of those it holds that a layer
/// names, the files of those it has not, and the keys of those it holds that no layer names.
type Named = (HashMap<String, u64>, BTreeSet<String>, Vec<u64>);
/// How often, in frames, the mods' UI is asked whether some mod has a map root (a walk of every mod's mounts).
const UI_ROOTS_EVERY: i64 = 15;

/// The game's map as the services reach it: `game_core::map`'s contract ([`GameMap`]), or a stand-in's
/// (`Hosts::map`, the fake game's). Main thread; every call cheap.
pub trait MapGame: Send + Sync {
    /// The map sites are placed (the stand-in's: true).
    fn available(&self) -> bool;
    /// A screen as it is this frame.
    fn screen(&self, kind: GKind) -> Option<gm::Screen>;
    /// The changes since the last call.
    fn take_changes(&self) -> Vec<gm::ScreenChange>;
    /// The page (and floor) a world position is on.
    fn page_at(&self, pos: [f32; 3], map: Option<&str>) -> Option<(String, Option<i32>)>;
    /// A world position in a page's map space.
    fn world_to_page(&self, page: &str, pos: [f32; 3]) -> Option<[f32; 2]>;
    /// A layer's markers, replaced (diffed by id).
    fn set_layer(&self, key: &LayerKey, markers: Vec<gm::Marker>) -> Result<(), &'static str>;
    /// A layer dropped.
    fn remove_layer(&self, key: &LayerKey);
    /// Several layers changed in one go (`game_core::map::set_layers`): `removed` dropped, each of `layers` replaced,
    /// the limits checked by the result. A stand-in's: one at a time.
    fn set_layers(&self, removed: &[LayerKey], layers: Vec<(LayerKey, Vec<gm::Marker>)>) -> Result<(), &'static str> {
        for k in removed {
            self.remove_layer(k);
        }
        for (k, markers) in layers {
            self.set_layer(&k, markers)?;
        }
        Ok(())
    }
    /// A mod's layers and cursor dropped.
    fn remove_owner(&self, owner: u32);
    /// The game's icons on a page.
    fn game_icons(&self, page: &str) -> Vec<gm::GameIcon>;
    /// The overrides, replaced.
    fn set_overrides(&self, overrides: Vec<gm::Override>, totals: bool);
    /// A point of a page on the screen.
    fn to_screen(&self, kind: GKind, spot: &Spot) -> Option<[f32; 2]>;
    /// The point of the open pause map's page under a point of the screen (`game_core::map::from_screen`).
    fn point_under(&self, point: [f32; 2]) -> Option<Spot>;
    /// The target nearest a point of the open pause map.
    fn target_at(&self, point: [f32; 2], radius: f32) -> Option<gm::Target>;
    /// A mod wants the cursor, or no longer does.
    fn cursor_want(&self, owner: u32, on: bool, snap: bool);
    /// The cursor's point.
    fn cursor(&self) -> Option<[f32; 2]>;
    /// The cursor's events since the last call.
    fn take_cursor_events(&self) -> Vec<gm::CursorEvent>;
    /// A floor shown on the open pause map.
    fn set_floor(&self, floor: i32) -> bool;
    /// Navi's lines.
    fn navi_lines(&self) -> Vec<String>;
    /// One of Navi's lines played.
    fn navi_say(&self, line: &str, if_idle: bool) -> bool;
    /// A mod's PNG's pixels for its texture key (`Picture::Texture`: RGBA8, width, height, rows top first), or `None`:
    /// let go. Given once a key, when decoded (a stand-in draws none: nothing to do).
    fn set_picture(&self, key: u64, pixels: Option<(u32, u32, &[u8])>) {
        let _ = (key, pixels);
    }
    /// A PNG given (`set_picture`) that no layer names now, held for its next naming: its textures let go for other
    /// pictures, its pixels kept (a stand-in draws none: nothing to do).
    fn rest_picture(&self, key: u64) {
        let _ = key;
    }
    /// Where a screen's map is drawn this frame, while it is open (`game_core::map::placement`): the UI's map surface.
    /// None by default: a stand-in with no map surface.
    fn placement(&self, kind: GKind) -> Option<gm::Placement> {
        let _ = kind;
        None
    }
    /// A layer's marker's spot (`game_core::map::marker_spot`): a map root's `MapAnchor` that follows it.
    fn marker_spot(&self, owner: u32, layer: &str, id: &str) -> Option<Spot> {
        let _ = (owner, layer, id);
        None
    }
    /// What `placement` read, or why it has none, for a run's log (`game_core::map::placement_note`).
    fn placement_note(&self, kind: GKind) -> String {
        let _ = kind;
        String::new()
    }
    /// The map screens made from now on have room for the mods' markers (`game_core::map::set_marker_room`).
    fn set_marker_room(&self, on: bool) {
        let _ = on;
    }
    /// Whether something of the mods' reads the map screens each frame (`game_core::map::set_consumers`).
    fn set_consumers(&self, on: bool) {
        let _ = on;
    }
    /// A page's frame in the world, or none (`game_core::map::set_page_frame`): what `page_at` finds a page by.
    fn set_page_frame(&self, page: &str, frame: Option<gm::PageFrame>) {
        let _ = (page, frame);
    }
    /// Whether the cursor is shown on the open pause map now (`game_core::map::cursor_shown`): the input service takes
    /// the right stick and A from the game while it is.
    fn cursor_shown(&self) -> bool {
        false
    }
}

/// The game's own map: `game_core::map`.
pub struct GameMap;

/// Whether the pause map is open on an area page: where its points and targets mean something (not the world view).
fn area_open() -> bool {
    gm::screen(GKind::Pause).is_some_and(|s| s.open && s.view == gm::MapView::Area)
}

impl MapGame for GameMap {
    fn available(&self) -> bool {
        gm::available()
    }
    fn screen(&self, kind: GKind) -> Option<gm::Screen> {
        gm::screen(kind)
    }
    fn take_changes(&self) -> Vec<gm::ScreenChange> {
        gm::take_changes()
    }
    fn page_at(&self, pos: [f32; 3], map: Option<&str>) -> Option<(String, Option<i32>)> {
        gm::page_at(pos, map)
    }
    fn world_to_page(&self, page: &str, pos: [f32; 3]) -> Option<[f32; 2]> {
        gm::world_to_page(page, pos)
    }
    fn set_layer(&self, key: &LayerKey, markers: Vec<gm::Marker>) -> Result<(), &'static str> {
        gm::set_layer(key, markers)
    }
    fn remove_layer(&self, key: &LayerKey) {
        gm::remove_layer(key);
    }
    fn set_layers(&self, removed: &[LayerKey], layers: Vec<(LayerKey, Vec<gm::Marker>)>) -> Result<(), &'static str> {
        gm::set_layers(removed, layers)
    }
    fn remove_owner(&self, owner: u32) {
        gm::remove_owner(owner);
    }
    fn game_icons(&self, page: &str) -> Vec<gm::GameIcon> {
        gm::game_icons(page)
    }
    fn set_overrides(&self, overrides: Vec<gm::Override>, totals: bool) {
        gm::set_overrides(overrides, totals);
    }
    fn to_screen(&self, kind: GKind, spot: &Spot) -> Option<[f32; 2]> {
        gm::to_screen(kind, spot)
    }
    fn point_under(&self, point: [f32; 2]) -> Option<Spot> {
        area_open().then(|| gm::from_screen(point)).flatten()
    }
    fn target_at(&self, point: [f32; 2], radius: f32) -> Option<gm::Target> {
        area_open().then(|| gm::target_at(point, radius)).flatten()
    }
    fn cursor_want(&self, owner: u32, on: bool, snap: bool) {
        gm::cursor_want(owner, on, snap);
    }
    fn cursor(&self) -> Option<[f32; 2]> {
        gm::cursor()
    }
    fn take_cursor_events(&self) -> Vec<gm::CursorEvent> {
        gm::take_cursor_events()
    }
    fn set_floor(&self, floor: i32) -> bool {
        gm::set_floor(floor)
    }
    fn navi_lines(&self) -> Vec<String> {
        gm::navi_lines()
    }
    fn navi_say(&self, line: &str, if_idle: bool) -> bool {
        gm::navi_say(line, if_idle)
    }
    fn set_picture(&self, key: u64, pixels: Option<(u32, u32, &[u8])>) {
        gm::set_picture(key, pixels);
    }
    fn rest_picture(&self, key: u64) {
        gm::rest_picture(key);
    }
    fn placement(&self, kind: GKind) -> Option<gm::Placement> {
        gm::placement(kind)
    }
    fn marker_spot(&self, owner: u32, layer: &str, id: &str) -> Option<Spot> {
        gm::marker_spot(owner, layer, id)
    }
    fn placement_note(&self, kind: GKind) -> String {
        gm::placement_note(kind)
    }
    fn set_marker_room(&self, on: bool) {
        gm::set_marker_room(on);
    }
    fn set_consumers(&self, on: bool) {
        gm::set_consumers(on);
    }
    fn set_page_frame(&self, page: &str, frame: Option<gm::PageFrame>) {
        gm::set_page_frame(page, frame);
    }
    fn cursor_shown(&self) -> bool {
        gm::cursor_shown()
    }
}

/// A marker's picture as the mod gave it.
#[derive(Debug, Clone, PartialEq)]
enum Pic {
    /// One of the game's common UI textures, by its name.
    Game(String),
    /// A PNG of the mod's folder.
    File(String),
}

/// One marker, checked: what the game side is given, with the mod's own fields kept.
#[derive(Debug, Clone, PartialEq)]
struct Mark {
    id: String,
    spot: Spot,
    icon: Pic,
    done: Option<Pic>,
    state: gm::MarkerState,
    pause: bool,
    minimap: bool,
    scale: f64,
    /// Its heart badges (at most [`gm::MAX_BADGES`]).
    badges: Vec<gm::Badge>,
    /// Drawn with its picture's shadow.
    shadow: bool,
    /// The mod's `data`, as given (`None`: none).
    data: Option<serde_json::Value>,
    /// The marker as the mod gave it last (its fields merged by a marker's `set`).
    spec: serde_json::Map<String, serde_json::Value>,
}

/// A layer of a mod's.
#[derive(Debug)]
struct Layer {
    name: String,
    order: i32,
    /// Its markers, in the order given.
    marks: Vec<Mark>,
    /// The key the game side has it under now (`None`: not handed over yet).
    sent: Option<LayerKey>,
    /// Changed since it was last handed over.
    dirty: bool,
}

/// A marker handle's marker: its layer's handle and its id.
#[derive(Debug, Clone)]
struct MarkRef {
    layer: Handle,
    id: String,
}

/// The mods' layers, marker handles, overrides and cursor wants.
pub(crate) struct MapService {
    layers: Slots<Layer>,
    marks: Slots<MarkRef>,
    /// Each mod's number on the game side ([`LayerKey::owner`]), given at its first layer or cursor, kept for the run.
    owners: BTreeMap<ModId, u32>,
    next_owner: u32,
    /// The overrides of the mod that holds the claim: by selector, and the counters' totals.
    overrides: Option<(ModId, Vec<gm::Override>, bool)>,
    /// The mods that want the cursor.
    cursor: BTreeSet<ModId>,
    /// Layers taken away whose key the game side still has (dropped at the frame's end).
    gone: Vec<LayerKey>,
    /// Each mod's last Navi line, in nanoseconds.
    navi_at: HashMap<ModId, i64>,
    /// The PNGs' texture keys whose pixels the game side has.
    pictures: BTreeSet<u64>,
    /// Each mod's PNGs whose pixels the game side has, by file, the most recently named first: held once no layer
    /// names them, so a layer naming one again shows it at once; at most [`MAX_PICTURES`] with those named and not
    /// handed over yet, the least recently named let go first; all at the mod's stop.
    held: BTreeMap<ModId, Vec<(String, u64)>>,
    /// [`held`](Self::held) changed since the game side was last told (a picture held, let go, or a mod's gone).
    held_changed: bool,
    /// The marker room and the consumers as last told the game side (`None`: not yet).
    room: Option<bool>,
    consumers: Option<bool>,
    /// Some mod has a map root on its UI, as last asked ([`UI_ROOTS_EVERY`]).
    ui_roots: bool,
    /// Each mod's PNGs as last handed to its UI's image set (`ui_map_images`: those its layers name that are not
    /// [`held`](Self::held)): an empty set handed too, so the images of a layer cleared or disposed are let go.
    image_sets: BTreeMap<ModId, BTreeSet<String>>,
    /// The pages' frames read from the maps' files ([`PageFrames`]).
    frames: PageFrames,
    /// The layers whose last hand-over the game side refused (and those gone with them), said once in the log until a
    /// hand-over is taken.
    refused: BTreeSet<LayerKey>,
}

/// The pages' frames in the world (`game_core::map::set_page_frame`), read off the main thread from the maps' files
/// (`content.read.mapFrame`'s reader) the first time a page is needed: a page a map screen loads, the map Link is on,
/// a page `pageAt` names.
#[derive(Default)]
struct PageFrames {
    /// The pages asked of the reader, answered or not (each once a run).
    asked: BTreeSet<String>,
    /// The reader's thread's queue, made at the first page.
    tx: Option<std::sync::mpsc::Sender<String>>,
    /// Its answers.
    rx: Option<std::sync::mpsc::Receiver<(String, Option<gm::PageFrame>)>>,
    /// The map Link was on at the last look.
    map: Option<String>,
    /// The pages seen needed this run (a screen's, Link's map), frames read or not: where a placement's icon is
    /// looked for.
    seen: BTreeSet<String>,
    /// The pages the maps' files have no frame of (read, none): `pageAt` on one of them is null.
    none: BTreeSet<String>,
}

/// At most this many pages are asked of the reader in a run (the game's maps are fewer).
const PAGES_ASKED: usize = 512;

impl Default for MapService {
    fn default() -> Self {
        Self {
            layers: Slots::new(HandleType::MapLayer, LAYER_SLOTS),
            marks: Slots::new(HandleType::MapMarker, MARKER_SLOTS),
            owners: BTreeMap::new(),
            next_owner: 1,
            overrides: None,
            cursor: BTreeSet::new(),
            gone: Vec::new(),
            navi_at: HashMap::new(),
            pictures: BTreeSet::new(),
            held: BTreeMap::new(),
            held_changed: false,
            room: None,
            consumers: None,
            ui_roots: false,
            image_sets: BTreeMap::new(),
            frames: PageFrames::default(),
            refused: BTreeSet::new(),
        }
    }
}

impl MapService {
    fn owner(&mut self, id: &ModId) -> u32 {
        if let Some(&o) = self.owners.get(id) {
            return o;
        }
        let o = self.next_owner;
        self.next_owner = self.next_owner.wrapping_add(1).max(1);
        self.owners.insert(id.clone(), o);
        o
    }

    /// Markers on each page, every mod's layers together, `except` one layer (whose markers are about to be
    /// replaced): what the game side holds once the frame's end has handed them over, so the limit is the game's
    /// (`game_core::map::page_room`) with what is not handed over yet counted too.
    fn per_page(&self, except: Option<Handle>) -> HashMap<String, usize> {
        let mut out: HashMap<String, usize> = HashMap::new();
        for (h, _, l) in self.layers.iter() {
            if Some(h) == except {
                continue;
            }
            for m in &l.marks {
                *out.entry(m.spot.page.clone()).or_default() += 1;
            }
        }
        out
    }

    /// The PNGs `id`'s layers name, `except` one layer's.
    fn files_of(&self, id: &ModId, except: Option<Handle>) -> BTreeSet<String> {
        self.layers
            .iter()
            .filter(|(h, o, _)| *o == id && Some(*h) != except)
            .flat_map(|(_, _, l)| l.marks.iter())
            .flat_map(|x| [Some(&x.icon), x.done.as_ref()])
            .flatten()
            .filter_map(|p| if let Pic::File(f) = p { Some(f.clone()) } else { None })
            .collect()
    }

    /// `files`, the PNGs `id`'s layers name now, as the game side holds them: the keys of those it holds (made the
    /// most recently named), the others (for the mod's UI to make), and the keys of those it holds that no layer names
    /// (to rest). The held ones past the room the others leave are let go, the least recently named first.
    fn held_named(&mut self, id: &ModId, files: &BTreeSet<String>) -> Named {
        let Some(held) = self.held.get_mut(id) else { return (HashMap::new(), files.clone(), Vec::new()) };
        held.sort_by_key(|(f, _)| !files.contains(f));
        let keys: HashMap<String, u64> = held.iter().filter(|(f, _)| files.contains(f)).cloned().collect();
        let resting: Vec<u64> = held.iter().filter(|(f, _)| !files.contains(f)).map(|(_, k)| *k).collect();
        let fresh: BTreeSet<String> = files.iter().filter(|f| !keys.contains_key(*f)).cloned().collect();
        let room = MAX_PICTURES.saturating_sub(fresh.len());
        let over = held.len() > room;
        held.truncate(room);
        self.held_changed |= over;
        (keys, fresh, resting)
    }

    /// The marker handles of a layer's markers not in `keep` let go.
    fn drop_marks(&mut self, layer: Handle, keep: &dyn Fn(&str) -> bool) {
        let gone: Vec<(Handle, ModId)> = self
            .marks
            .iter()
            .filter(|(_, _, r)| r.layer == layer && !keep(&r.id))
            .map(|(h, o, _)| (h, o.clone()))
            .collect();
        for (h, o) in gone {
            self.marks.remove(&o, h);
        }
    }
}

// ---- checking what a mod gives

fn arg(why: impl Into<String>) -> ApiError {
    ApiError::argument(why)
}

/// A name or an id: 1 to [`NAME_MAX`] bytes, no control character.
fn name_ok(what: &str, s: &str) -> ApiResult<()> {
    if s.is_empty() || s.len() > NAME_MAX || s.chars().any(char::is_control) {
        return Err(arg(format!("{what} is 1 to {NAME_MAX} bytes of text, one line")));
    }
    Ok(())
}

/// A map page's name: 1 to 63 letters, digits and `_`.
fn page_ok(page: &str) -> ApiResult<()> {
    if page.is_empty() || page.len() > 63 || !page.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_') {
        let shown: String = page.chars().take(40).collect();
        return Err(arg(format!("\"{shown}\" is not a map page's name (letters, digits and _, as MapScreen.page)")));
    }
    Ok(())
}

/// A marker's game picture: the name of one of the game's common UI textures, 1 to [`gm::MAX_PICTURE_NAME`] letters,
/// digits and `_`.
fn texture_ok(name: &str) -> ApiResult<()> {
    let max = gm::MAX_PICTURE_NAME;
    if name.is_empty() || name.len() > max || !name.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_') {
        let shown: String = name.chars().take(40).collect();
        return Err(arg(format!(
            "\"{shown}\" is not a texture's name (letters, digits and _, 1 to {max} bytes: MapIconTreasure_00, \
             OcarinaMelodyIcon_00)"
        )));
    }
    Ok(())
}

fn finite(v: &serde_json::Value, what: &str) -> ApiResult<f64> {
    v.as_f64().filter(|f| f.is_finite()).ok_or_else(|| arg(format!("{what} is a finite number")))
}

#[allow(clippy::cast_possible_truncation)]
fn f32_of(v: f64) -> f32 {
    v as f32
}

/// A floor: a whole number within 32 bits.
fn floor_of(v: &serde_json::Value) -> ApiResult<Option<i32>> {
    if v.is_null() {
        return Ok(None);
    }
    v.as_i64().and_then(|f| i32::try_from(f).ok()).map(Some).ok_or_else(|| arg("a marker's floor is a whole number"))
}

/// A marker's `at` (`{ page, pos }` or `{ page, xz }`), as a spot on its page.
fn at_of(game: &dyn MapGame, v: &serde_json::Value, floor: Option<i32>) -> ApiResult<Spot> {
    let o = v.as_object().ok_or_else(|| arg("`at` is { page, pos } or { page, xz }"))?;
    if let Some(k) = o.keys().find(|k| !matches!(k.as_str(), "page" | "pos" | "xz")) {
        return Err(arg(format!("`at` has no field {k:?}: it is {{ page, pos }} or {{ page, xz }}")));
    }
    let page = o.get("page").and_then(serde_json::Value::as_str).ok_or_else(|| arg("`at.page` is a page's name"))?;
    page_ok(page)?;
    let xz = match (o.get("pos"), o.get("xz")) {
        (Some(p), None) => {
            let p = p.as_object().ok_or_else(|| arg("`at.pos` is { x, y, z }"))?;
            let c = |k: &str| p.get(k).ok_or_else(|| arg(format!("`at.pos` has no {k}"))).and_then(|v| finite(v, k));
            let pos = [f32_of(c("x")?), f32_of(c("y")?), f32_of(c("z")?)];
            game.world_to_page(page, pos)
                .ok_or_else(|| arg(format!("the game places nothing on the page {page:?}: it has no map of it")))?
        }
        (None, Some(xz)) => match xz.as_array().map(Vec::as_slice) {
            Some([x, z]) => [f32_of(finite(x, "at.xz[0]")?), f32_of(finite(z, "at.xz[1]")?)],
            _ => return Err(arg("`at.xz` is [x, z]")),
        },
        _ => return Err(arg("`at` has one of pos and xz")),
    };
    Ok(Spot { page: page.to_owned(), xz, floor })
}

/// A marker's picture: `{ game }` or `{ file }`.
fn pic_of(v: &serde_json::Value, what: &str) -> ApiResult<Pic> {
    let o =
        v.as_object().filter(|o| o.len() == 1).ok_or_else(|| arg(format!("`{what}` is {{ game }} or {{ file }}")))?;
    match (o.get("game").and_then(serde_json::Value::as_str), o.get("file").and_then(serde_json::Value::as_str)) {
        (Some(g), _) => {
            texture_ok(g)?;
            Ok(Pic::Game(g.to_owned()))
        }
        (_, Some(f)) => {
            super::images::path_ok(f).map_err(arg)?;
            Ok(Pic::File(f.to_owned()))
        }
        _ => Err(arg(format!("`{what}` is {{ game: \"MapIconTreasure_00\" }} or {{ file: \"icons/x.png\" }}"))),
    }
}

/// A marker checked from the fields the mod gave.
fn mark_of(game: &dyn MapGame, spec: serde_json::Map<String, serde_json::Value>) -> ApiResult<Mark> {
    const KEYS: [&str; 11] =
        ["id", "at", "floor", "icon", "done", "state", "show", "scale", "badges", "shadow", "data"];
    if let Some(k) = spec.keys().find(|k| !KEYS.contains(&k.as_str())) {
        return Err(arg(format!("a marker has no field {k:?} (it has {})", KEYS.join(", "))));
    }
    let id = spec.get("id").and_then(serde_json::Value::as_str).ok_or_else(|| arg("a marker's `id` is a string"))?;
    name_ok("a marker's id", id)?;
    let floor = spec.get("floor").map_or(Ok(None), floor_of)?;
    let spot = at_of(game, spec.get("at").ok_or_else(|| arg("a marker has its `at`"))?, floor)?;
    let icon = pic_of(spec.get("icon").ok_or_else(|| arg("a marker has its `icon`"))?, "icon")?;
    let done = spec.get("done").filter(|d| !d.is_null()).map(|d| pic_of(d, "done")).transpose()?;
    let state = match spec.get("state").map(|s| s.as_str()) {
        None | Some(Some("todo")) => gm::MarkerState::Todo,
        Some(Some("done")) => gm::MarkerState::Done,
        Some(Some("hidden")) => gm::MarkerState::Hidden,
        _ => return Err(arg("a marker's state is \"todo\", \"done\" or \"hidden\"")),
    };
    let (mut pause, mut minimap) = (true, true);
    if let Some(s) = spec.get("show") {
        let o = s.as_object().ok_or_else(|| arg("a marker's `show` is { pause?, minimap? }"))?;
        for (k, v) in o {
            let b = v.as_bool().ok_or_else(|| arg(format!("`show.{k}` is true or false")))?;
            match k.as_str() {
                "pause" => pause = b,
                "minimap" => minimap = b,
                _ => return Err(arg(format!("`show` has no field {k:?}: it is {{ pause?, minimap? }}"))),
            }
        }
    }
    let scale = match spec.get("scale") {
        None => 1.0,
        Some(v) => finite(v, "a marker's scale")?,
    };
    if !(SCALE.0..=SCALE.1).contains(&scale) {
        return Err(arg(format!("a marker's scale is {} to {}", SCALE.0, SCALE.1)));
    }
    let badges = match spec.get("badges") {
        None => Vec::new(),
        Some(v) => badges_of(v)?,
    };
    let shadow = match spec.get("shadow") {
        None => true,
        Some(v) => v.as_bool().ok_or_else(|| arg("a marker's shadow is true or false"))?,
    };
    let data = spec.get("data").filter(|d| !d.is_null()).cloned();
    if let Some(d) = &data
        && d.to_string().len() > DATA_MAX
    {
        return Err(arg(format!("a marker's data is at most {DATA_MAX} bytes as JSON")));
    }
    Ok(Mark { id: id.to_owned(), spot, icon, done, state, pause, minimap, scale, badges, shadow, data, spec })
}

/// A marker's `badges`: a list of at most [`gm::MAX_BADGES`] `{ done }`, the game's heart badges.
fn badges_of(v: &serde_json::Value) -> ApiResult<Vec<gm::Badge>> {
    let why = || arg(format!("a marker's badges are a list of at most {} {{ done: boolean }}", gm::MAX_BADGES));
    let list = v.as_array().filter(|l| l.len() <= gm::MAX_BADGES).ok_or_else(why)?;
    list.iter()
        .map(|b| {
            let o = b.as_object().filter(|o| o.len() == 1).ok_or_else(why)?;
            let done = o.get("done").and_then(serde_json::Value::as_bool).ok_or_else(why)?;
            Ok(gm::Badge { done })
        })
        .collect()
}

/// A JSON value's object, or an ArgumentError naming `what`.
fn object(v: &serde_json::Value, what: &str) -> ApiResult<serde_json::Map<String, serde_json::Value>> {
    v.as_object().cloned().ok_or_else(|| arg(format!("{what} is an object")))
}

fn kind_g(k: MapKind) -> GKind {
    match k {
        MapKind::Pause => GKind::Pause,
        MapKind::Minimap => GKind::Minimap,
    }
}

fn kind_api(k: GKind) -> MapKind {
    match k {
        GKind::Pause => MapKind::Pause,
        GKind::Minimap => MapKind::Minimap,
    }
}

fn screen_api(s: &gm::Screen) -> MapScreen {
    MapScreen {
        kind: kind_api(s.kind),
        page: s.page.clone(),
        floor: s.floor.map(i64::from),
        view: match s.view {
            gm::MapView::Area => MapView::Area,
            gm::MapView::World => MapView::World,
        },
        open: s.open,
    }
}

fn icon_kind_api(k: gm::GameIconKind) -> GameIconKind {
    match k {
        gm::GameIconKind::Chest => GameIconKind::Chest,
        gm::GameIconKind::Skull => GameIconKind::Skull,
        gm::GameIconKind::Heart => GameIconKind::Heart,
        gm::GameIconKind::Boss => GameIconKind::Boss,
        gm::GameIconKind::Tablet => GameIconKind::Tablet,
        gm::GameIconKind::Facility => GameIconKind::Facility,
        gm::GameIconKind::Other => GameIconKind::Other,
    }
}

fn icon_kind_g(k: GameIconKind) -> gm::GameIconKind {
    match k {
        GameIconKind::Chest => gm::GameIconKind::Chest,
        GameIconKind::Skull => gm::GameIconKind::Skull,
        GameIconKind::Heart => gm::GameIconKind::Heart,
        GameIconKind::Boss => gm::GameIconKind::Boss,
        GameIconKind::Tablet => gm::GameIconKind::Tablet,
        GameIconKind::Facility => gm::GameIconKind::Facility,
        GameIconKind::Other => gm::GameIconKind::Other,
    }
}

fn at_api(s: &Spot) -> MapAt {
    MapAt { page: s.page.clone(), xz: vec![f64::from(s.xz[0]), f64::from(s.xz[1])] }
}

fn game_icon_api(i: &gm::GameIcon) -> GameIcon {
    GameIcon {
        kind: icon_kind_api(i.kind),
        placement: i.placement.clone(),
        at: at_api(&i.spot),
        floor: i.spot.floor.map(i64::from),
        shown: i.shown,
        done: i.done,
    }
}

fn point(p: &ScreenPoint) -> ApiResult<[f32; 2]> {
    if !p.x.is_finite() || !p.y.is_finite() {
        return Err(arg("a screen point's x and y are finite"));
    }
    Ok([f32_of(p.x), f32_of(p.y)])
}

/// A placement's id, 16 hex digits (a `0x` before them or not), lower case.
fn placement_id(s: &str) -> ApiResult<String> {
    let h = s.strip_prefix("0x").unwrap_or(s);
    if h.len() != 16 || !h.bytes().all(|c| c.is_ascii_hexdigit()) {
        return Err(arg("a placement's id is 16 hex digits, as content.read.placements' id"));
    }
    Ok(h.to_ascii_lowercase())
}

/// What the game draws of an override of a kind's icons ([`MapApi::override`]'s table), or an ArgumentError naming
/// it: a chest's show and done; a Gold Skulltula's sign's, a heart's, a boss's and a tablet's show; a facility's
/// show `never` (or `game`), the game draws them all; nothing of another icon's; a tablet's by its kind only. A placement's icon is checked by its kind when a page
/// the game loaded this session has it ([`Services::map_placement_kind`]), else taken as it is.
fn honoured(kind: gm::GameIconKind, done: bool, placement: bool, show: Option<MapShow>) -> ApiResult<()> {
    use gm::GameIconKind as K;
    const TABLE: &str = "chest: show and done; skull, heart, boss: show; tablet: show, by kind only; facility: \
                         show never or game; other: nothing";
    match kind {
        K::Chest => Ok(()),
        K::Tablet if placement => {
            Err(arg(format!("the game shows a page's tablets all or none: override \"tablet\" ({TABLE})")))
        }
        K::Skull | K::Heart | K::Boss | K::Tablet if !done => Ok(()),
        K::Skull | K::Heart | K::Boss | K::Tablet => {
            Err(arg(format!("the game draws no done look of its own for this kind of icon ({TABLE})")))
        }
        K::Facility if !done && !matches!(show, Some(MapShow::Always)) => Ok(()),
        K::Facility => {
            Err(arg(format!("the game draws every place: a place's override hides it or lets it go ({TABLE})")))
        }
        K::Other => Err(arg(format!("the game's icons of this kind cannot be overridden ({TABLE})"))),
    }
}

/// A floor's number from its name as the maps' files name it: `1F` is 0, `2F` 1, `B1` -1.
fn floor_number(name: &str) -> Option<i32> {
    if let Some(n) = name.strip_prefix('B') {
        return n.parse::<i32>().ok().filter(|n| (1..=9).contains(n)).map(|n| -n);
    }
    name.strip_suffix('F').and_then(|n| n.parse::<i32>().ok()).filter(|n| (1..=9).contains(n)).map(|n| n - 1)
}

/// A page's frame from `content.read.mapFrame`'s answer (`left`, `right`: the world's X at the picture's edges; `top`,
/// `bottom`: its Z; `floors` each `{ name, y }`), or none: no such map, or an answer that is not one.
fn frame_of(json: &str) -> Option<gm::PageFrame> {
    let v: serde_json::Value = serde_json::from_str(json).ok()?;
    let n = |k: &str| v.get(k).and_then(serde_json::Value::as_f64).filter(|f| f.is_finite()).map(f32_of);
    let floors = v
        .get("floors")
        .and_then(serde_json::Value::as_array)
        .map(|fs| {
            fs.iter()
                .filter_map(|f| {
                    let num = floor_number(f.get("name")?.as_str()?)?;
                    let y = f.get("y")?.as_f64().filter(|y| y.is_finite())?;
                    Some((num, f32_of(y)))
                })
                .collect()
        })
        .unwrap_or_default();
    Some(gm::PageFrame { x: [n("left")?, n("right")?], z: [n("top")?, n("bottom")?], floors })
}

/// A page's frame read with the game's data reader (on the frames' thread).
fn page_frame(reader: &dyn super::host::ContentReader, page: &str) -> Option<gm::PageFrame> {
    match reader.read(&super::host::ReadJob::MapFrame { map: page.to_owned() }) {
        Ok(Some(json)) => frame_of(&json),
        Ok(None) => None,
        Err((_, why)) => {
            host_sys::log::warn(&format!("script runtime: the map page {page:?}'s frame: {why}"));
            None
        }
    }
}

impl Services {
    /// The game's map: the stand-in's when the hosts give one, else the game's own.
    pub(crate) fn map_game(&self) -> Arc<dyn MapGame> {
        self.hosts.borrow().map.clone().unwrap_or_else(|| Arc::new(GameMap))
    }

    /// A mod's number on the game side, the [`LayerKey::owner`] of its layers (and the owner of its cursor want): `None`
    /// until it made a layer or turned the cursor on. Kept for the run, a stopped mod's too (its layers are gone from
    /// the game side: `remove_owner`), so a number never names another mod. For the map's UI surface, which keys a
    /// mod's markers as its layers do (`game_core::map::marker_spot(owner, layer, id)`).
    pub(crate) fn map_owner(&self, id: &ModId) -> Option<u32> {
        self.map.borrow().owners.get(id).copied()
    }

    /// What a target is, as mod `id` is told it: its own marker in full, another's as `other`.
    fn map_target(&self, id: &ModId, t: Option<&gm::Target>) -> MapTarget {
        let none = MapTarget { target: MapTargetKind::None, layer: None, id: None, data: Json::null(), game: None };
        match t {
            None => none,
            Some(gm::Target::Game(icon)) => {
                MapTarget { target: MapTargetKind::Game, game: Some(game_icon_api(icon)), ..none }
            }
            Some(gm::Target::Marker { layer, id: mid }) => {
                let m = self.map.borrow();
                if m.owners.get(id) != Some(&layer.owner) {
                    return MapTarget { target: MapTargetKind::Other, ..none };
                }
                let data = m
                    .layers
                    .iter()
                    .find(|(_, o, l)| *o == id && l.name == layer.name)
                    .and_then(|(_, _, l)| l.marks.iter().find(|x| &x.id == mid))
                    .and_then(|x| x.data.clone())
                    .and_then(|d| Json::tree(d).ok())
                    .unwrap_or_else(Json::null);
                MapTarget {
                    target: MapTargetKind::Marker,
                    layer: Some(layer.name.clone()),
                    id: Some(mid.clone()),
                    data,
                    game: None,
                }
            }
        }
    }

    /// The screen a read is about: the one asked, else the pause map while it is open, else the minimap.
    fn map_kind(&self, asked: Option<MapKind>) -> GKind {
        asked.map_or_else(
            || {
                let open = self.map_game().screen(GKind::Pause).is_some_and(|s| s.open);
                if open { GKind::Pause } else { GKind::Minimap }
            },
            kind_g,
        )
    }

    /// A layer of `id`'s, live: its slot, or StaleHandleError.
    fn map_layer_check(&self, id: &ModId, h: Handle) -> ApiResult<()> {
        if self.map.borrow().layers.get(id, h).is_none() {
            return Err(ApiError::stale("map layer"));
        }
        Ok(())
    }

    /// A layer's markers replaced by `marks` (checked against the limits first), their handles kept by id.
    fn map_replace(&self, id: &ModId, h: Handle, marks: Vec<Mark>) -> ApiResult<()> {
        let mut ids = BTreeSet::new();
        for m in &marks {
            if !ids.insert(m.id.as_str()) {
                return Err(arg(format!("two markers of a layer have the id {:?}", m.id)));
            }
        }
        let mut m = self.map.borrow_mut();
        let mut pages = m.per_page(Some(h));
        for x in &marks {
            let n = pages.entry(x.spot.page.clone()).or_default();
            *n += 1;
            if *n > gm::MAX_MARKERS_PER_PAGE {
                return Err(ApiError::limit(format!(
                    "a map page has room for {} markers, every mod's layers together ({:?} would have more)",
                    gm::MAX_MARKERS_PER_PAGE,
                    x.spot.page
                )));
            }
        }
        let mut files = m.files_of(id, Some(h));
        files.extend(
            marks
                .iter()
                .flat_map(|x| [Some(&x.icon), x.done.as_ref()])
                .flatten()
                .filter_map(|p| if let Pic::File(f) = p { Some(f.clone()) } else { None }),
        );
        if files.len() > MAX_PICTURES {
            return Err(ApiError::limit(format!(
                "a mod's map layers name at most {MAX_PICTURES} PNGs at once, all its layers together ({} here)",
                files.len()
            )));
        }
        let keep: BTreeSet<String> = marks.iter().map(|x| x.id.clone()).collect();
        m.drop_marks(h, &|i| keep.contains(i));
        let l = m.layers.get_mut(id, h).ok_or_else(|| ApiError::stale("map layer"))?;
        l.marks = marks;
        l.dirty = true;
        Ok(())
    }

    /// Markers given as a list, checked.
    fn map_marks_of(&self, v: &serde_json::Value) -> ApiResult<Vec<Mark>> {
        let list = v.as_array().ok_or_else(|| arg("a layer's markers are a list of markers"))?;
        let game = self.map_game();
        list.iter().map(|x| mark_of(game.as_ref(), object(x, "a marker")?)).collect()
    }

    /// The mod's PNG markers' pictures need its UI's images: a stand-in or game with no UI thread refuses them.
    fn map_files_ok(&self, marks: &[Mark]) -> ApiResult<()> {
        let files = marks.iter().any(|m| matches!(m.icon, Pic::File(_)) || matches!(m.done, Some(Pic::File(_))));
        if files && (!self.feature_by_name("map.layer.file") || self.hosts.borrow().ui.is_none()) {
            return Err(ApiError::not_available("map.layer.file (a mod's PNG as a marker's picture)"));
        }
        Ok(())
    }

    /// The frame's end: the PNGs decoded since handed to the game side and held (before a layer's change can let their
    /// images go), then the layers that changed handed to the game side (their PNGs made the mod's UI images first),
    /// and those taken away dropped.
    pub(crate) fn map_frame_end(&self, main: &MainThread) {
        let game = self.map_game();
        self.map_pictures(game.as_ref());
        let gone = std::mem::take(&mut self.map.borrow_mut().gone);
        let dirty: Vec<(Handle, ModId)> =
            self.map.borrow().layers.iter().filter(|(_, _, l)| l.dirty).map(|(h, o, _)| (h, o.clone())).collect();
        if gone.is_empty() && dirty.is_empty() {
            return;
        }
        // (the image set of each mod whose layers changed or went, whatever is left of them: the UI keeps the PNGs
        //  its layers name that the game side does not hold, and lets go of the others, an empty set's too)
        let mut owners: BTreeSet<ModId> = dirty.iter().map(|(_, id)| id.clone()).collect();
        {
            let m = self.map.borrow();
            for k in &gone {
                if let Some((id, _)) = m.owners.iter().find(|(_, o)| **o == k.owner) {
                    owners.insert(id.clone());
                }
            }
        }
        let mut keys: HashMap<ModId, HashMap<String, u64>> = HashMap::new();
        for id in owners {
            let files = self.map.borrow().files_of(&id, None);
            let (mut named, fresh, resting) = self.map.borrow_mut().held_named(&id, &files);
            for k in resting {
                game.rest_picture(k);
            }
            let had = self.map.borrow().image_sets.get(&id).is_some_and(|f| !f.is_empty());
            if !fresh.is_empty() || had {
                let srcs: BTreeSet<Arc<str>> = fresh.iter().map(|f| Arc::from(f.as_str())).collect();
                named.extend(self.ui_map_images(main, &id, srcs));
                self.map.borrow_mut().image_sets.insert(id.clone(), fresh);
            }
            keys.insert(id, named);
        }
        // (every layer that changed, as one batch: checked by the result, so changes that pass through a page over
        //  its room one at a time are taken; the old keys of layers whose order changed dropped with those gone)
        let mut removed = gone;
        let mut set: Vec<(LayerKey, Vec<gm::Marker>)> = Vec::new();
        let mut sent: Vec<(ModId, Handle, LayerKey)> = Vec::new();
        {
            let mut m = self.map.borrow_mut();
            for (h, id) in &dirty {
                let owner = m.owner(id);
                let Some(l) = m.layers.get(id, *h) else { continue };
                let key = LayerKey { owner, name: l.name.clone(), order: l.order };
                let k = keys.get(id);
                let picture = |p: &Pic| match p {
                    Pic::Game(g) => Some(Picture::Game(g.clone())),
                    Pic::File(f) => k.and_then(|k| k.get(f.as_str())).map(|k| Picture::Texture(*k)),
                };
                let markers: Vec<gm::Marker> = l
                    .marks
                    .iter()
                    .filter_map(|x| {
                        Some(gm::Marker {
                            id: x.id.clone(),
                            spot: x.spot.clone(),
                            picture: picture(&x.icon)?,
                            done_picture: x.done.as_ref().and_then(picture),
                            state: x.state,
                            on_pause: x.pause,
                            on_minimap: x.minimap,
                            scale: f32_of(x.scale),
                            badges: x.badges.clone(),
                            shadow: x.shadow,
                        })
                    })
                    .collect();
                if let Some(old) = l.sent.as_ref().filter(|o| **o != key) {
                    removed.push(old.clone());
                }
                set.push((key.clone(), markers));
                sent.push((id.clone(), *h, key));
            }
        }
        match game.set_layers(&removed, set) {
            Ok(()) => {
                let mut m = self.map.borrow_mut();
                m.refused.clear();
                for (id, h, key) in sent {
                    if let Some(l) = m.layers.get_mut(&id, h) {
                        l.dirty = false;
                        l.sent = Some(key);
                    }
                }
            }
            Err(why) => {
                // (refused: handed over again at the next frame's end, said once until it is taken; the layers gone
                //  stay to drop)
                let mut m = self.map.borrow_mut();
                m.gone = removed;
                let names: Vec<String> = sent.iter().map(|(id, _, k)| format!("{id}'s {:?}", k.name)).collect();
                let keys: Vec<LayerKey> =
                    sent.iter().map(|(_, _, k)| k.clone()).chain(m.gone.iter().cloned()).collect();
                let first = keys.into_iter().fold(false, |said, k| m.refused.insert(k) | said);
                if first {
                    host_sys::log::warn(&format!(
                        "script runtime: the map's layers ({}) were refused: {why} (tried again each frame)",
                        names.join(", ")
                    ));
                }
            }
        }
    }

    /// The PNGs the layers name handed to the game side once decoded (a marker names its key at once, and shows the
    /// game's icon until then) and [`held`](MapService::held) from then on, and those no longer held let go.
    fn map_pictures(&self, game: &dyn MapGame) {
        let ready = self.ui_map_pixels();
        let mut m = self.map.borrow_mut();
        if ready.is_empty() && !m.held_changed {
            return;
        }
        m.held_changed = false;
        for (id, src, k, ..) in &ready {
            let held = m.held.entry(id.clone()).or_default();
            if !held.iter().any(|(_, key)| key == k) {
                held.insert(0, (src.to_string(), *k));
            }
        }
        let now: BTreeSet<u64> = m.held.values().flatten().map(|(_, k)| *k).collect();
        for k in m.pictures.difference(&now) {
            game.set_picture(*k, None);
        }
        for (_, _, k, w, h, px) in &ready {
            if !m.pictures.contains(k) {
                game.set_picture(*k, Some((*w, *h, px)));
            }
        }
        m.pictures = now;
    }

    /// `map.changed`, `map.focused` and `map.chosen` (37 to 39): the game side's changes since the last frame. First
    /// what the game side is told each frame: whether the screens it makes have room for markers, whether anything
    /// reads them, and the frames of the pages now needed.
    pub(crate) fn map_step(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost) {
        let game = self.map_game();
        self.map_room(game.as_ref());
        self.map_consumers(game.as_ref(), scripts);
        // (the frames read since, whoever asked: a mod that only calls `pageAt` is no consumer, and its reads land too)
        self.map_frames_take(game.as_ref());
        // (nothing of a mod's reads the map: no screen polled, no page's frame read; `pageAt` asks its own)
        if !game.available() || self.map.get_mut().consumers != Some(true) {
            return;
        }
        self.map_frames_step(game.as_ref());
        for c in game.take_changes() {
            if !scripts.listened(EventId::MapChanged as u16) {
                continue;
            }
            let now = screen_api(&c.now);
            let p = MapChange {
                kind: now.kind,
                page: now.page,
                floor: now.floor,
                view: now.view,
                open: now.open,
                was: c.was.as_ref().map(screen_api),
            };
            scripts.fire(main, self, EventId::MapChanged as u16, &p.to_value(), None);
        }
        for e in game.take_cursor_events() {
            let (ev, t) = match &e {
                gm::CursorEvent::Focused(t) => (EventId::MapFocused, t.as_ref()),
                gm::CursorEvent::Chosen(t) => (EventId::MapChosen, Some(t)),
            };
            if !scripts.listened(ev as u16) {
                continue;
            }
            let mods: BTreeSet<ModId> = scripts.subscriptions(ev as u16).into_iter().map(|(id, _)| id).collect();
            for id in mods {
                let p = self.map_target(&id, t).to_value();
                scripts.fire(main, self, ev as u16, &p, Some(&id));
            }
        }
    }

    /// The screens made from now on have room for the mods' markers while a running mod holds `map.draw` (one test a
    /// frame of the running mods' permissions). The pools grow only then, so a player with no map mod pays nothing. A
    /// screen the game made before has the game's own room only: turned on with one made, the Mods tab's restart note
    /// says so.
    fn map_room(&mut self, game: &dyn MapGame) {
        let on = self.perms.get_mut().running_bits() & crate::bindings::Permission::MapDraw.bit() != 0;
        let m = self.map.get_mut();
        if m.room == Some(on) {
            return;
        }
        let was = m.room.replace(on);
        game.set_marker_room(on);
        let made = [GKind::Pause, GKind::Minimap].into_iter().any(|k| game.screen(k).is_some());
        if on && was.is_some() && made {
            super::restart_note::RESTART_NOTE.needed(
                "a mod holding map.draw started after the game made a map screen: that screen has room for the game's \
                 own ten places a page, and the mods' markers past them show on the screens the game makes after (a \
                 restart is sure)",
            );
        }
    }

    /// Whether something of the mods' reads the map screens each frame: a listener of the map's events, a layer, an
    /// override, the cursor, or a map root on a mod's UI (asked every [`UI_ROOTS_EVERY`] frames). Told the game side
    /// as it changes; off, its frame's step is near nothing.
    fn map_consumers(&mut self, game: &dyn MapGame, scripts: &dyn ScriptHost) {
        if self.frame_no() % UI_ROOTS_EVERY == 0 {
            let roots =
                self.ui.get_mut().mods.values().any(|u| {
                    u.shadow.mounts().any(|(_, surface)| matches!(surface, game_ui::ops::Surface::Map { .. }))
                });
            self.map.get_mut().ui_roots = roots;
        }
        let listened = [EventId::MapChanged, EventId::MapFocused, EventId::MapChosen]
            .into_iter()
            .any(|e| scripts.listened(e as u16));
        let m = self.map.get_mut();
        let on =
            listened || m.ui_roots || m.layers.iter().next().is_some() || m.overrides.is_some() || !m.cursor.is_empty();
        if m.consumers != Some(on) {
            m.consumers = Some(on);
            game.set_consumers(on);
        }
    }

    /// The pages needed now asked of the reader (each once a run): those the map screens have loaded and the map Link
    /// is on; and the frames read since given the game side.
    fn map_frames_step(&mut self, game: &dyn MapGame) {
        let mut want: Vec<String> = [GKind::Pause, GKind::Minimap]
            .into_iter()
            .filter_map(|k| game.screen(k).map(|s| s.page))
            .filter(|p| !p.is_empty())
            .collect();
        let map = game_core::state::read().and_then(|s| s.map);
        if map != self.map.get_mut().frames.map {
            want.extend(map.clone());
            self.map.get_mut().frames.map = map;
        }
        for page in want {
            let seen = &mut self.map.get_mut().frames.seen;
            if seen.len() < PAGES_ASKED {
                seen.insert(page.clone());
            }
            self.map_frame_ask(&page);
        }
    }

    /// The pages' frames the reader's thread has read since the last frame given the game side (a page with none:
    /// `None`, so `pageAt` answers null where no page holds a point). Every frame, consumer or none: one channel's
    /// look while nothing was asked.
    fn map_frames_take(&mut self, game: &dyn MapGame) {
        let f = &mut self.map.get_mut().frames;
        let Some(rx) = &f.rx else { return };
        for (page, frame) in rx.try_iter() {
            if frame.is_some() {
                f.none.remove(&page);
            } else {
                f.none.insert(page.clone());
            }
            game.set_page_frame(&page, frame);
        }
    }

    /// A page's frame asked of the reader's thread, once a run: read from `content.read.mapFrame`'s reader, made at
    /// the first ask. Nothing without a reader (the fake game's frames are its own).
    fn map_frame_ask(&self, page: &str) {
        if page_ok(page).is_err() {
            return;
        }
        let mut m = self.map.borrow_mut();
        let f = &mut m.frames;
        if f.asked.contains(page) || f.asked.len() >= PAGES_ASKED {
            return;
        }
        if f.tx.is_none() {
            let Some(reader) = self.hosts.borrow().reader.clone() else { return };
            let (tx, rx_pages) = std::sync::mpsc::channel::<String>();
            let (tx_frames, rx) = std::sync::mpsc::channel();
            let made = std::thread::Builder::new().name("lsmap-frames".into()).stack_size(1 << 20).spawn(move || {
                for page in rx_pages {
                    let frame = page_frame(reader.as_ref(), &page);
                    if tx_frames.send((page, frame)).is_err() {
                        return;
                    }
                }
            });
            if made.is_err() {
                return;
            }
            f.tx = Some(tx);
            f.rx = Some(rx);
        }
        f.asked.insert(page.to_owned());
        if let Some(tx) = &f.tx {
            let _ = tx.send(page.to_owned());
        }
    }

    /// The kind of the game's icon of a placement, from the pages the game loaded into a map screen this session (the
    /// screens' pages and Link's maps), or `None`: not seen yet.
    fn map_placement_kind(&self, placement: &str) -> Option<gm::GameIconKind> {
        let game = self.map_game();
        let pages: Vec<String> = self.map.borrow().frames.seen.iter().cloned().collect();
        pages.iter().find_map(|page| {
            game.game_icons(page).into_iter().find(|i| i.placement.as_deref() == Some(placement)).map(|i| i.kind)
        })
    }

    /// The mods want the map's cursor (the input service reads the controller for it while one does).
    pub(crate) fn map_cursor_wanted(&self) -> bool {
        !self.map.borrow().cursor.is_empty()
    }

    /// The cursor is shown on the open pause map now: the right stick and A are its, not the game's.
    pub(crate) fn map_cursor_shown(&self) -> bool {
        !self.map.borrow().cursor.is_empty() && self.map_game().cursor_shown()
    }

    /// A mod stopped: its layers, marker handles, PNGs held, overrides (and its claim's), cursor and owner on the game
    /// side.
    pub(crate) fn map_gone(&mut self, id: &ModId) {
        let game = self.map_game();
        let m = self.map.get_mut();
        let layers = m.layers.remove_owner(id);
        m.marks.remove_owner(id);
        for (_, l) in layers {
            if let Some(k) = l.sent {
                m.gone.push(k);
            }
        }
        let had = m.overrides.as_ref().is_some_and(|(o, _, _)| o == id);
        if had {
            m.overrides = None;
        }
        let cursor = m.cursor.remove(id);
        m.navi_at.remove(id);
        m.image_sets.remove(id);
        m.held_changed |= m.held.remove(id).is_some();
        let owner = m.owners.get(id).copied();
        if had {
            game.set_overrides(Vec::new(), false);
        }
        if let Some(o) = owner {
            if cursor {
                game.cursor_want(o, false, true);
            }
            game.remove_owner(o);
        }
    }
}

impl MapApi for Services {
    fn screen(&self, cx: &mut CallCx<'_>, options: &MapScreenOptions) -> ApiResult<Option<MapScreen>> {
        cx.main()?;
        Ok(self.map_game().screen(self.map_kind(options.kind)).as_ref().map(screen_api))
    }

    fn page_at(&self, cx: &mut CallCx<'_>, pos: &Vec3, options: &PageAtOptions) -> ApiResult<Option<MapPage>> {
        cx.main()?;
        if let Some(m) = &options.map {
            page_ok(m)?;
        }
        if ![pos.x, pos.y, pos.z].iter().all(|v| v.is_finite()) {
            return Err(arg("a position's x, y and z are finite"));
        }
        let p = [f32_of(pos.x), f32_of(pos.y), f32_of(pos.z)];
        // (the frames it looks in: the page named, else the map Link is on and the screens' pages, which the frame's
        //  step asks only while something reads the map; a page named that the maps' files have no frame of holds
        //  nothing)
        match &options.map {
            Some(m) if self.map.borrow().frames.none.contains(m) => return Ok(None),
            Some(m) => self.map_frame_ask(m),
            None => {
                let game = self.map_game();
                let pages = [GKind::Pause, GKind::Minimap]
                    .into_iter()
                    .filter_map(|k| game.screen(k).map(|s| s.page))
                    .chain(game_core::state::read().and_then(|s| s.map));
                for p in pages.filter(|p| !p.is_empty()) {
                    self.map_frame_ask(&p);
                }
            }
        }
        Ok(self
            .map_game()
            .page_at(p, options.map.as_deref())
            .map(|(page, floor)| MapPage { page, floor: floor.map(i64::from) }))
    }

    fn layer(&self, cx: &mut CallCx<'_>, name: &str, options: &MapLayerOptions) -> ApiResult<Handle> {
        cx.main()?;
        name_ok("a layer's name", name)?;
        let order = match options.order {
            None => None,
            Some(o) => Some(i32::try_from(o).map_err(|_| arg("a layer's order is a whole number within 32 bits"))?),
        };
        let id = cx.mod_id.clone();
        let mut m = self.map.borrow_mut();
        m.owner(&id);
        let found = m.layers.iter().find(|(_, o, l)| *o == &id && l.name == name).map(|(h, _, _)| h);
        if let Some(h) = found {
            if let (Some(order), Some(l)) = (order, m.layers.get_mut(&id, h))
                && l.order != order
            {
                l.order = order;
                l.dirty = true;
            }
            return Ok(h);
        }
        if m.layers.count_of(&id) >= gm::MAX_LAYERS_PER_MOD {
            return Err(ApiError::limit(format!("a mod has at most {} map layers", gm::MAX_LAYERS_PER_MOD)));
        }
        let layer =
            Layer { name: name.to_owned(), order: order.unwrap_or(0), marks: Vec::new(), sent: None, dirty: true };
        m.layers.insert(&id, layer).ok_or_else(|| ApiError::limit("no room for another map layer, all mods together"))
    }

    fn add(&self, cx: &mut CallCx<'_>, layer: Handle, marker: &Json) -> ApiResult<Handle> {
        cx.main()?;
        let id = cx.mod_id.clone();
        self.map_layer_check(&id, layer)?;
        let tree = marker.to_value()?;
        let x = mark_of(self.map_game().as_ref(), object(&tree, "a marker")?)?;
        self.map_files_ok(std::slice::from_ref(&x))?;
        let mut marks = self.map.borrow().layers.get(&id, layer).map(|l| l.marks.clone()).unwrap_or_default();
        let mid = x.id.clone();
        match marks.iter_mut().find(|m| m.id == mid) {
            Some(m) => *m = x,
            None => marks.push(x),
        }
        self.map_replace(&id, layer, marks)?;
        let mut m = self.map.borrow_mut();
        if let Some((h, _, _)) = m.marks.iter().find(|(_, o, r)| *o == &id && r.layer == layer && r.id == mid) {
            return Ok(h);
        }
        m.marks
            .insert(&id, MarkRef { layer, id: mid })
            .ok_or_else(|| ApiError::limit("no room for another marker handle"))
    }

    fn game_icons(&self, cx: &mut CallCx<'_>, page: &str) -> ApiResult<Vec<GameIcon>> {
        cx.main()?;
        page_ok(page)?;
        Ok(self.map_game().game_icons(page).iter().map(game_icon_api).collect())
    }

    fn r#override(&self, cx: &mut CallCx<'_>, select: &Json, options: &MapOverrideOptions) -> ApiResult<()> {
        let main = cx.main()?;
        let id = cx.mod_id.clone();
        let declared = self.manifest_of(cx)?.claims.iter().any(|c| c == ICONS_CLAIM);
        if !declared {
            return Err(ApiError::new(
                ErrorClass::Claim,
                format!("changing the game's map icons needs the claim {ICONS_CLAIM} in the mod's mod.toml claims"),
            )
            .with_field(0, ICONS_CLAIM)
            .with_field(1, ""));
        }
        let sel = select.to_value()?;
        // (the counters: `totals` alone)
        let what = match &sel {
            serde_json::Value::String(s) if s == "counters" => None,
            serde_json::Value::String(s) => {
                let k = GameIconKind::ALL
                    .into_iter()
                    .find(|k| k.name() == s)
                    .ok_or_else(|| arg(format!("{s:?} is no kind of the game's map icons, nor \"counters\"")))?;
                Some(gm::IconSelector::Kind(icon_kind_g(k)))
            }
            serde_json::Value::Object(o) if o.len() == 1 => {
                let p = o.get("placement").and_then(serde_json::Value::as_str).ok_or_else(|| {
                    arg("an override selects a kind, { placement: \"<16 hex digits>\" }, or \"counters\"")
                })?;
                Some(gm::IconSelector::Placement(placement_id(p)?))
            }
            _ => return Err(arg("an override selects a kind, { placement: \"<16 hex digits>\" }, or \"counters\"")),
        };
        if what.is_none() && (options.show.is_some() || options.done.is_some() || options.screen.is_some()) {
            return Err(arg("the counters' override takes `totals` alone"));
        }
        if what.is_some() && options.totals.is_some() {
            return Err(arg("`totals` is the counters' (override(\"counters\", { totals }))"));
        }
        match &what {
            Some(gm::IconSelector::Kind(k)) => honoured(*k, options.done.is_some(), false, options.show)?,
            Some(gm::IconSelector::Placement(p)) => {
                if let Some(k) = self.map_placement_kind(p) {
                    honoured(k, options.done.is_some(), true, options.show)?;
                }
            }
            None => {}
        }
        // (the claim taken once, held until the mod stops)
        let holds = self.map.borrow().overrides.as_ref().is_some_and(|(o, _, _)| o == &id);
        if !holds {
            self.claims.borrow_mut().take(main, id.as_str(), ICONS_CLAIM)?;
        }
        let (list, totals) = {
            let mut m = self.map.borrow_mut();
            let (_, list, totals) = m.overrides.get_or_insert_with(|| (id.clone(), Vec::new(), false));
            match what {
                None => *totals = options.totals == Some(true),
                Some(select) => {
                    // (one for both replaces the selection's every one; one for a screen, that screen's, and stands
                    //  over one for both there: the list is applied in order)
                    let on = options.screen.map(kind_g);
                    list.retain(|o| o.select != select || (on.is_some() && o.on != on));
                    let show = match options.show {
                        None | Some(MapShow::Game) => gm::Show::Game,
                        Some(MapShow::Always) => gm::Show::Always,
                        Some(MapShow::Never) => gm::Show::Never,
                    };
                    // (let go on one screen while one for both stands: kept, as the game's own there)
                    let over_both = on.is_some() && list.iter().any(|o| o.select == select && o.on.is_none());
                    if show != gm::Show::Game || options.done.is_some() || over_both {
                        list.push(gm::Override { select, show, done: options.done, on });
                    }
                }
            }
            (list.clone(), *totals)
        };
        self.map_game().set_overrides(list, totals);
        Ok(())
    }

    fn to_screen(&self, cx: &mut CallCx<'_>, at: &Json, options: &MapScreenOptions) -> ApiResult<Option<ScreenPoint>> {
        cx.main()?;
        let game = self.map_game();
        let spot = at_of(game.as_ref(), &at.to_value()?, None)?;
        let kind = self.map_kind(options.kind);
        Ok(game.to_screen(kind, &spot).map(|p| ScreenPoint { x: f64::from(p[0]), y: f64::from(p[1]) }))
    }

    fn from_screen(&self, cx: &mut CallCx<'_>, point: &ScreenPoint) -> ApiResult<Option<MapPoint>> {
        cx.main()?;
        let p = self::point(point)?;
        Ok(self.map_game().point_under(p).map(|s| MapPoint {
            page: s.page,
            xz: vec![f64::from(s.xz[0]), f64::from(s.xz[1])],
            floor: s.floor.map(i64::from),
        }))
    }

    fn marker_at(
        &self,
        cx: &mut CallCx<'_>,
        point: &ScreenPoint,
        options: &MarkerAtOptions,
    ) -> ApiResult<Option<MapTarget>> {
        cx.main()?;
        let p = self::point(point)?;
        let r = options.radius.unwrap_or(RADIUS.0);
        if !(0.0..=RADIUS.1).contains(&r) {
            return Err(arg(format!("markerAt's radius is 0 to {} pixels", RADIUS.1)));
        }
        let t = self.map_game().target_at(p, f32_of(r));
        Ok(t.map(|t| self.map_target(cx.mod_id, Some(&t))))
    }

    fn set_floor(&self, cx: &mut CallCx<'_>, floor: i64) -> ApiResult<bool> {
        cx.main()?;
        let Ok(f) = i32::try_from(floor) else { return Ok(false) };
        Ok(self.map_game().set_floor(f))
    }
}

impl MapCursorApi for Services {
    fn enable(&self, cx: &mut CallCx<'_>, options: &MapCursorOptions) -> ApiResult<()> {
        cx.main()?;
        let owner = {
            let mut m = self.map.borrow_mut();
            m.cursor.insert(cx.mod_id.clone());
            m.owner(cx.mod_id)
        };
        self.map_game().cursor_want(owner, true, options.snap != Some(false));
        Ok(())
    }

    fn disable(&self, cx: &mut CallCx<'_>) -> ApiResult<()> {
        cx.main()?;
        let owner = {
            let mut m = self.map.borrow_mut();
            if !m.cursor.remove(cx.mod_id) {
                return Ok(());
            }
            m.owner(cx.mod_id)
        };
        self.map_game().cursor_want(owner, false, true);
        Ok(())
    }

    fn position(&self, cx: &mut CallCx<'_>) -> ApiResult<Option<ScreenPoint>> {
        cx.main()?;
        Ok(self.map_game().cursor().map(|p| ScreenPoint { x: f64::from(p[0]), y: f64::from(p[1]) }))
    }
}

impl MapLayerApi for Services {
    fn set(&self, cx: &mut CallCx<'_>, this: Handle, markers: &Json) -> ApiResult<()> {
        cx.main()?;
        let id = cx.mod_id.clone();
        self.map_layer_check(&id, this)?;
        let marks = self.map_marks_of(&markers.to_value()?)?;
        self.map_files_ok(&marks)?;
        self.map_replace(&id, this, marks)
    }

    fn clear(&self, cx: &mut CallCx<'_>, this: Handle) -> ApiResult<()> {
        cx.main()?;
        let id = cx.mod_id.clone();
        self.map_layer_check(&id, this)?;
        self.map_replace(&id, this, Vec::new())
    }

    fn dispose(&self, cx: &mut CallCx<'_>, this: Handle) -> ApiResult<()> {
        cx.main()?;
        let mut m = self.map.borrow_mut();
        if let Some(l) = m.layers.remove(cx.mod_id, this) {
            m.drop_marks(this, &|_| false);
            if let Some(k) = l.sent {
                m.gone.push(k);
            }
        }
        Ok(())
    }
}

impl MapMarkerApi for Services {
    fn set(&self, cx: &mut CallCx<'_>, this: Handle, changes: &Json) -> ApiResult<()> {
        cx.main()?;
        let id = cx.mod_id.clone();
        let r = self.map.borrow().marks.get(&id, this).cloned().ok_or_else(|| ApiError::stale("map marker"))?;
        let tree = changes.to_value()?;
        let changes = object(&tree, "a marker's changes")?;
        if let Some(i) = changes.get("id")
            && i.as_str() != Some(r.id.as_str())
        {
            return Err(arg("a marker's id cannot change (add another marker)"));
        }
        let mut marks = self.map.borrow().layers.get(&id, r.layer).map(|l| l.marks.clone()).unwrap_or_default();
        let Some(at) = marks.iter().position(|m| m.id == r.id) else { return Err(ApiError::stale("map marker")) };
        let mut spec = marks[at].spec.clone();
        for (k, v) in changes {
            spec.insert(k, v);
        }
        let x = mark_of(self.map_game().as_ref(), spec)?;
        self.map_files_ok(std::slice::from_ref(&x))?;
        marks[at] = x;
        self.map_replace(&id, r.layer, marks)
    }

    fn dispose(&self, cx: &mut CallCx<'_>, this: Handle) -> ApiResult<()> {
        cx.main()?;
        let id = cx.mod_id.clone();
        let Some(r) = self.map.borrow_mut().marks.remove(&id, this) else { return Ok(()) };
        let mut m = self.map.borrow_mut();
        if let Some(l) = m.layers.get_mut(&id, r.layer) {
            l.marks.retain(|x| x.id != r.id);
            l.dirty = true;
        }
        Ok(())
    }
}

impl NaviApi for Services {
    fn lines(&self, cx: &mut CallCx<'_>) -> ApiResult<Vec<String>> {
        cx.main()?;
        Ok(self.map_game().navi_lines())
    }

    fn say(&self, cx: &mut CallCx<'_>, line: &str, options: &NaviSayOptions) -> ApiResult<bool> {
        cx.main()?;
        let game = self.map_game();
        if !game.navi_lines().iter().any(|l| l == line) {
            return Err(ApiError::unknown_name("naviLines", line));
        }
        if self.game_mode() != crate::bindings::GameMode::Play {
            return Ok(false);
        }
        let now = host_sys::time::now_ns();
        {
            let m = self.map.borrow();
            if m.navi_at.get(cx.mod_id).is_some_and(|&t| now - t < NAVI_GAP_NS) {
                return Ok(false);
            }
        }
        let said = game.navi_say(line, options.if_idle == Some(true));
        if said {
            self.map.borrow_mut().navi_at.insert(cx.mod_id.clone(), now);
        }
        Ok(said)
    }
}

#[cfg(test)]
mod tests;
