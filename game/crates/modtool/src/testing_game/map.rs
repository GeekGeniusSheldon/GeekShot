//! The fake game's map screens (`api::services::map::MapGame`, as `game_core::map` is the game's): a pause map and a
//! minimap a test opens on its pages (`game.map.open`, `minimap`), the game's icons it gives a page (`game.map.page`),
//! the layers the mods hand over as the game would draw them (`game.map.markers`), the overrides, and the cursor a test
//! moves and chooses with (`moveCursor`, `choose`), whose events the services tell the mods. Navi's lines a test gives
//! and reads back (`naviLines`, `naviSaid`).
//!
//! **Its coordinates.** A page's map space is the world's x and z (a world point is at `[x, z]` on any page); a screen
//! draws it at `origin + xz * scale` HUD pixels: the pause map from (640, 360) at 1 pixel a metre, the minimap from
//! (1180, 140) at a quarter, unless the test says otherwise (`open(page, { origin, scale })`). The UI's map surface sees
//! the pause map's area as the 960 x 540 rectangle round (640, 360) and the minimap as a 200 px square round
//! (1180, 140).

use std::collections::BTreeMap;
use std::sync::{Mutex, PoisonError};

use api::services::map::MapGame;
use game_core::map::{
    CursorEvent, GameIcon, GameIconKind, IconSelector, LayerKey, MapKind, MapView, Marker, MarkerState, Override,
    Picture, Placement, Rect, Screen, ScreenChange, Show, Spot, Target, same_target,
};
use serde_json::{Value as J, json};

/// Navi's lines the fake game has until a test gives others.
const NAVI_LINES: [&str; 4] = ["hey", "listen", "look", "watchOut"];

/// One screen: what it shows and how it draws a page.
#[derive(Debug, Clone)]
struct Shown {
    screen: Screen,
    origin: [f32; 2],
    scale: f32,
}

#[derive(Default)]
struct State {
    pause: Option<Shown>,
    minimap: Option<Shown>,
    changes: Vec<ScreenChange>,
    /// Each page's floors (none: a page without) and icons, as the test gave them.
    pages: BTreeMap<String, (Vec<i32>, Vec<GameIcon>)>,
    /// What `pageAt` answers for a map (`"*"`: any map).
    places: BTreeMap<String, (String, Option<i32>)>,
    layers: BTreeMap<LayerKey, Vec<Marker>>,
    overrides: (Vec<Override>, bool),
    /// The mods that want the cursor, and whether each snaps.
    wants: BTreeMap<u32, bool>,
    cursor: Option<[f32; 2]>,
    focused: Option<Target>,
    events: Vec<CursorEvent>,
    navi: Option<Vec<String>>,
    said: Vec<(String, bool)>,
}

impl State {
    fn shown(&self, kind: MapKind) -> Option<&Shown> {
        match kind {
            MapKind::Pause => self.pause.as_ref(),
            MapKind::Minimap => self.minimap.as_ref(),
        }
    }

    /// The pause map, open on an area page.
    fn pause_area(&self) -> Option<&Shown> {
        self.pause.as_ref().filter(|s| s.screen.open && s.screen.view == MapView::Area && !s.screen.page.is_empty())
    }

    /// A screen set, its change queued when it is one.
    fn set(&mut self, kind: MapKind, now: Shown) {
        let slot = match kind {
            MapKind::Pause => &mut self.pause,
            MapKind::Minimap => &mut self.minimap,
        };
        let was = slot.as_ref().map(|s| s.screen.clone());
        if was.as_ref() != Some(&now.screen) {
            self.changes.push(ScreenChange { now: now.screen.clone(), was });
        }
        *slot = Some(now);
    }

    /// The game's icons of a page after the overrides.
    fn icons(&self, page: &str) -> Vec<GameIcon> {
        let Some((_, icons)) = self.pages.get(page) else { return Vec::new() };
        // (as the screen showing the page draws it, an open one first, the pause map's before the minimap's, as the
        //  game: an override for one screen counts on that one, the last of a selection's over those before)
        let showing = |open_only: bool| {
            [MapKind::Pause, MapKind::Minimap]
                .into_iter()
                .find(|k| self.shown(*k).is_some_and(|s| s.screen.page == page && (s.screen.open || !open_only)))
        };
        let screen = showing(true).or_else(|| showing(false)).unwrap_or(MapKind::Pause);
        // (drawn by an open screen on an area page, on its floor)
        let drawing = showing(true).and_then(|k| self.shown(k)).filter(|s| s.screen.view == MapView::Area);
        let floor = drawing.and_then(|s| s.screen.floor);
        let on = |o: &&Override| o.on.is_none_or(|k| k == screen);
        icons
            .iter()
            .map(|i| {
                let mut i = i.clone();
                // (the minimap draws no tick of the game's but those an override shows always)
                if screen == MapKind::Minimap && matches!(i.kind, GameIconKind::Skull | GameIconKind::Heart) {
                    i.shown = false;
                }
                // (one rule an icon, as the game's: its placement's, else its kind's)
                let by_kind = || self.overrides.0.iter().filter(on).rfind(|o| o.select == IconSelector::Kind(i.kind));
                let by_place = i.placement.as_ref().and_then(|p| {
                    self.overrides.0.iter().filter(on).rfind(|o| o.select == IconSelector::Placement(p.clone()))
                });
                if let Some(o) = by_place.or_else(by_kind) {
                    match o.show {
                        Show::Always => i.shown = true,
                        Show::Never => i.shown = false,
                        Show::Game => {}
                    }
                    // (the game takes `done` for a chest only: a tick's is whether it is taken)
                    if let (Some(d), GameIconKind::Chest) = (o.done, i.kind) {
                        i.done = d;
                    }
                }
                // (the game draws a tick only once it is taken, whatever an override says)
                if matches!(i.kind, GameIconKind::Skull | GameIconKind::Heart) && !i.done {
                    i.shown = false;
                }
                if !i.shown || drawing.is_none() || i.spot.floor.zip(floor).is_some_and(|(a, b)| a != b) {
                    i.drawn = None;
                }
                i
            })
            .collect()
    }

    /// On the screen, a point of a page shown there.
    fn on_screen(&self, kind: MapKind, spot: &Spot) -> Option<[f32; 2]> {
        let s = self.shown(kind).filter(|s| s.screen.open && s.screen.page == spot.page)?;
        if spot.floor.is_some() && s.screen.floor.is_some() && spot.floor != s.screen.floor {
            return None;
        }
        Some([s.origin[0] + spot.xz[0] * s.scale, s.origin[1] + spot.xz[1] * s.scale])
    }

    /// The target nearest a point of the open pause map, within `radius`: the layers' markers drawn there (the
    /// top layer first), then the game's icons shown.
    fn target(&self, point: [f32; 2], radius: f32) -> Option<Target> {
        let s = self.pause_area()?;
        let d = |spot: &Spot| {
            self.on_screen(MapKind::Pause, spot).map(|p| ((p[0] - point[0]).powi(2) + (p[1] - point[1]).powi(2)).sqrt())
        };
        let mut best: Option<(f32, Target)> = None;
        let mut take = |dist: Option<f32>, t: Target| {
            if let Some(dist) = dist.filter(|x| *x <= radius)
                && best.as_ref().is_none_or(|b| dist < b.0)
            {
                best = Some((dist, t));
            }
        };
        let mut layers: Vec<(&LayerKey, &Vec<Marker>)> = self.layers.iter().collect();
        layers.sort_by_key(|(k, _)| std::cmp::Reverse((k.order, k.owner, k.name.clone())));
        for (k, ms) in layers {
            for m in ms.iter().filter(|m| m.on_pause && m.state != MarkerState::Hidden) {
                take(d(&m.spot), Target::Marker { layer: k.clone(), id: m.id.clone() });
            }
        }
        for i in self.icons(&s.screen.page) {
            let Some(xz) = i.drawn else { continue };
            let dist = d(&Spot { xz, ..i.spot.clone() });
            take(dist, Target::Game(i));
        }
        best.map(|b| b.1)
    }
}

/// The fake game's map.
#[derive(Default)]
pub struct FakeMap(Mutex<State>);

impl FakeMap {
    fn lock(&self) -> std::sync::MutexGuard<'_, State> {
        self.0.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// `game.map.open(page, { floor, view, origin, scale })` (`page` null: the pause map closes).
    pub fn open(&self, a: &J) -> Result<J, String> {
        self.show(MapKind::Pause, a, [640.0, 360.0], 1.0)
    }

    /// `game.map.minimap(page, { floor, origin, scale })` (`page` null: the minimap is hidden).
    pub fn minimap(&self, a: &J) -> Result<J, String> {
        self.show(MapKind::Minimap, a, [1180.0, 140.0], 0.25)
    }

    fn show(&self, kind: MapKind, a: &J, origin: [f32; 2], scale: f32) -> Result<J, String> {
        let mut st = self.lock();
        let o = a.get("options").cloned().unwrap_or(J::Null);
        let Some(page) = a.get("page").and_then(J::as_str) else {
            // (closed: the screen kept, not drawn)
            if let Some(mut s) = st.shown(kind).cloned() {
                s.screen.open = false;
                st.set(kind, s);
            }
            return Ok(J::Null);
        };
        let floors = st.pages.get(page).map(|p| p.0.clone()).unwrap_or_default();
        let floor = match o.get("floor").and_then(J::as_i64) {
            Some(f) => Some(i32::try_from(f).map_err(|_| "map: a floor is a whole number")?),
            None => floors.first().copied(),
        };
        let view = match o.get("view").and_then(J::as_str) {
            None | Some("area") => MapView::Area,
            Some("world") if kind == MapKind::Pause => MapView::World,
            Some(v) => return Err(format!("map: no view {v:?} (\"area\", or \"world\" for the pause map)")),
        };
        let xy = |k: &str| {
            o.get(k)
                .and_then(J::as_array)
                .filter(|a| a.len() == 2)
                .map(|a| [a[0].as_f64().unwrap_or(0.0) as f32, a[1].as_f64().unwrap_or(0.0) as f32])
        };
        let screen = Screen { kind, page: page.to_owned(), floor, view, open: true };
        let origin = xy("origin").unwrap_or(origin);
        let scale = o.get("scale").and_then(J::as_f64).map_or(scale, |s| s as f32);
        st.set(kind, Shown { screen, origin, scale });
        Ok(J::Null)
    }

    /// `game.map.page(page, { floors, icons })`: the page's floors and the game's icons on it.
    pub fn page(&self, a: &J) -> Result<J, String> {
        let page = a.get("page").and_then(J::as_str).ok_or("map.page: a page's name")?.to_owned();
        let o = a.get("options").cloned().unwrap_or(J::Null);
        let floors: Vec<i32> = o
            .get("floors")
            .and_then(J::as_array)
            .into_iter()
            .flatten()
            .filter_map(|f| f.as_i64().and_then(|f| i32::try_from(f).ok()))
            .collect();
        let mut icons = Vec::new();
        for i in o.get("icons").and_then(J::as_array).into_iter().flatten() {
            let kind = match i.get("kind").and_then(J::as_str).unwrap_or("other") {
                "chest" => GameIconKind::Chest,
                "skull" => GameIconKind::Skull,
                "heart" => GameIconKind::Heart,
                "boss" => GameIconKind::Boss,
                "tablet" => GameIconKind::Tablet,
                "facility" => GameIconKind::Facility,
                "other" => GameIconKind::Other,
                k => return Err(format!("map.page: no icon kind {k:?}")),
            };
            let pair = |key: &str| -> Result<Option<[f32; 2]>, String> {
                let Some(v) = i.get(key) else { return Ok(None) };
                let n = |k: usize| v.get(k).and_then(J::as_f64).map(|v| v as f32);
                match (n(0), n(1)) {
                    (Some(x), Some(z)) => Ok(Some([x, z])),
                    _ => Err(format!("map.page: an icon's {key} is [x, z]")),
                }
            };
            let xz = pair("xz")?.ok_or("map.page: an icon's xz is [x, z]")?;
            icons.push(GameIcon {
                kind,
                placement: i.get("placement").and_then(J::as_str).map(str::to_ascii_lowercase),
                spot: Spot {
                    page: page.clone(),
                    xz,
                    floor: i.get("floor").and_then(J::as_i64).and_then(|f| i32::try_from(f).ok()),
                },
                shown: i.get("shown").and_then(J::as_bool).unwrap_or(true),
                done: i.get("done").and_then(J::as_bool).unwrap_or(false),
                drawn: Some(pair("drawn")?.unwrap_or(xz)),
            });
        }
        self.lock().pages.insert(page, (floors, icons));
        Ok(J::Null)
    }

    /// `game.map.places({ map: { page, floor } })`: what `pageAt` answers for a map (`"*"`: any).
    pub fn places(&self, a: &J) -> Result<J, String> {
        let mut st = self.lock();
        for (map, p) in a.as_object().into_iter().flatten() {
            let page = p.get("page").and_then(J::as_str).ok_or("map.places: each a { page, floor? }")?;
            let floor = p.get("floor").and_then(J::as_i64).and_then(|f| i32::try_from(f).ok());
            st.places.insert(map.clone(), (page.to_owned(), floor));
        }
        Ok(J::Null)
    }

    /// `game.map.markers`: every marker the layers hand the game, as it draws them: by layer (lower `order` first).
    pub fn markers(&self) -> J {
        let st = self.lock();
        let pic = |p: &Picture| match p {
            Picture::Game(g) => json!({ "game": g }),
            Picture::Texture(k) => json!({ "texture": k }),
        };
        let mut out = Vec::new();
        for (k, ms) in &st.layers {
            for m in ms {
                out.push(json!({
                    "layer": k.name,
                    "order": k.order,
                    "id": m.id,
                    "page": m.spot.page,
                    "xz": [m.spot.xz[0], m.spot.xz[1]],
                    "floor": m.spot.floor,
                    "icon": pic(&m.picture),
                    "done": m.done_picture.as_ref().map(pic),
                    "state": match m.state { MarkerState::Todo => "todo", MarkerState::Done => "done", MarkerState::Hidden => "hidden" },
                    "pause": m.on_pause,
                    "minimap": m.on_minimap,
                    "scale": m.scale,
                    "badges": m.badges.iter().map(|b| json!({ "done": b.done })).collect::<Vec<_>>(),
                    "shadow": m.shadow,
                }));
            }
        }
        J::Array(out)
    }

    /// `game.map.overrides`: `{ icons: [{ kind | placement, show, done, screen }], totals }`.
    pub fn overrides(&self) -> J {
        let st = self.lock();
        let icons: Vec<J> = st
            .overrides
            .0
            .iter()
            .map(|o| {
                let mut v = match &o.select {
                    IconSelector::Kind(k) => json!({ "kind": format!("{k:?}").to_ascii_lowercase() }),
                    IconSelector::Placement(p) => json!({ "placement": p }),
                };
                v["show"] = json!(match o.show {
                    Show::Game => "game",
                    Show::Always => "always",
                    Show::Never => "never",
                });
                v["done"] = json!(o.done);
                v["screen"] = json!(o.on.map(|k| if k == MapKind::Pause { "pause" } else { "minimap" }));
                v
            })
            .collect();
        json!({ "icons": icons, "totals": st.overrides.1 })
    }

    /// `game.map.cursor`: `{ on, snap, at }`.
    pub fn cursor_state(&self) -> J {
        let st = self.lock();
        let at = st.cursor.filter(|_| !st.wants.is_empty() && st.pause_area().is_some());
        json!({
            "on": !st.wants.is_empty(),
            "snap": st.wants.values().any(|s| *s),
            "at": at.map(|p| json!({ "x": p[0], "y": p[1] })),
        })
    }

    /// `game.map.moveCursor({ x, y })`: the cursor there, and `focused` told when what it is on changed.
    pub fn move_cursor(&self, a: &J) -> Result<J, String> {
        let mut st = self.lock();
        if st.wants.is_empty() || st.pause_area().is_none() {
            return Err(
                "map.moveCursor: no cursor (a mod enables it, and the pause map is open on an area page)".into()
            );
        }
        let p = [
            a.get("x").and_then(J::as_f64).ok_or("map.moveCursor: { x, y }")? as f32,
            a.get("y").and_then(J::as_f64).ok_or("map.moveCursor: { x, y }")? as f32,
        ];
        st.cursor = Some(p);
        let t = st.target(p, 24.0);
        // (as the game's cursor: the same target moved or changed is not focused again)
        let moved_on = match (&t, &st.focused) {
            (Some(a), Some(b)) => !same_target(a, b),
            (a, b) => a.is_some() != b.is_some(),
        };
        st.focused.clone_from(&t);
        if moved_on {
            st.events.push(CursorEvent::Focused(t));
        }
        Ok(J::Null)
    }

    /// `game.map.choose()`: the player chooses what the cursor is on (false: on nothing, nothing told).
    pub fn choose(&self) -> Result<J, String> {
        let mut st = self.lock();
        let Some(t) = st.focused.clone() else { return Ok(J::Bool(false)) };
        st.events.push(CursorEvent::Chosen(t));
        Ok(J::Bool(true))
    }

    /// `game.map.naviLines(lines)`: Navi's lines from now on.
    pub fn set_navi(&self, a: &J) -> J {
        self.lock().navi =
            Some(a.as_array().into_iter().flatten().filter_map(|l| l.as_str().map(str::to_owned)).collect());
        J::Null
    }

    /// `game.map.naviSaid`: what Navi was asked to say, in order: `{ line, ifIdle }`.
    pub fn said(&self) -> J {
        J::Array(self.lock().said.iter().map(|(l, i)| json!({ "line": l, "ifIdle": i })).collect())
    }
}

impl MapGame for FakeMap {
    fn available(&self) -> bool {
        true
    }
    fn screen(&self, kind: MapKind) -> Option<Screen> {
        self.lock().shown(kind).map(|s| s.screen.clone())
    }
    fn take_changes(&self) -> Vec<ScreenChange> {
        std::mem::take(&mut self.lock().changes)
    }
    fn page_at(&self, _pos: [f32; 3], map: Option<&str>) -> Option<(String, Option<i32>)> {
        let st = self.lock();
        map.and_then(|m| st.places.get(m)).or_else(|| st.places.get("*")).cloned()
    }
    fn world_to_page(&self, _page: &str, pos: [f32; 3]) -> Option<[f32; 2]> {
        Some([pos[0], pos[2]])
    }
    fn set_layer(&self, key: &LayerKey, markers: Vec<Marker>) -> Result<(), &'static str> {
        self.lock().layers.insert(key.clone(), markers);
        Ok(())
    }
    fn remove_layer(&self, key: &LayerKey) {
        self.lock().layers.remove(key);
    }
    fn remove_owner(&self, owner: u32) {
        let mut st = self.lock();
        st.layers.retain(|k, _| k.owner != owner);
        st.wants.remove(&owner);
    }
    fn game_icons(&self, page: &str) -> Vec<GameIcon> {
        self.lock().icons(page)
    }
    fn set_overrides(&self, overrides: Vec<Override>, totals: bool) {
        self.lock().overrides = (overrides, totals);
    }
    fn to_screen(&self, kind: MapKind, spot: &Spot) -> Option<[f32; 2]> {
        self.lock().on_screen(kind, spot)
    }
    fn point_under(&self, point: [f32; 2]) -> Option<Spot> {
        let st = self.lock();
        let s = st.pause_area()?;
        Some(Spot {
            page: s.screen.page.clone(),
            xz: [(point[0] - s.origin[0]) / s.scale, (point[1] - s.origin[1]) / s.scale],
            floor: s.screen.floor,
        })
    }
    fn target_at(&self, point: [f32; 2], radius: f32) -> Option<Target> {
        self.lock().target(point, radius)
    }
    fn cursor_want(&self, owner: u32, on: bool, snap: bool) {
        let mut st = self.lock();
        if on {
            st.wants.insert(owner, snap);
        } else {
            st.wants.remove(&owner);
        }
    }
    fn cursor(&self) -> Option<[f32; 2]> {
        let st = self.lock();
        st.cursor.filter(|_| !st.wants.is_empty() && st.pause_area().is_some())
    }
    fn take_cursor_events(&self) -> Vec<CursorEvent> {
        std::mem::take(&mut self.lock().events)
    }
    fn set_floor(&self, floor: i32) -> bool {
        let mut st = self.lock();
        let Some(mut s) = st.pause_area().cloned() else { return false };
        if !st.pages.get(&s.screen.page).is_some_and(|p| p.0.contains(&floor)) {
            return false;
        }
        s.screen.floor = Some(floor);
        st.set(MapKind::Pause, s);
        true
    }
    fn navi_lines(&self) -> Vec<String> {
        self.lock().navi.clone().unwrap_or_else(|| NAVI_LINES.map(str::to_owned).to_vec())
    }
    fn navi_say(&self, line: &str, if_idle: bool) -> bool {
        self.lock().said.push((line.to_owned(), if_idle));
        true
    }
    fn placement(&self, kind: MapKind) -> Option<Placement> {
        let st = self.lock();
        let s = st.shown(kind).filter(|s| s.screen.open)?;
        // (the pause map's area: 960 x 540 round its origin's default; the minimap: a 200 px square round its own)
        let clip = match kind {
            MapKind::Pause => Rect { x: 160.0, y: 90.0, w: 960.0, h: 540.0 },
            MapKind::Minimap => Rect { x: 1080.0, y: 40.0, w: 200.0, h: 200.0 },
        };
        Some(Placement { clip, origin: s.origin, scale: [s.scale, s.scale], alpha: 1.0 })
    }
    fn marker_spot(&self, owner: u32, layer: &str, id: &str) -> Option<Spot> {
        let st = self.lock();
        let (_, ms) = st.layers.iter().find(|(k, _)| k.owner == owner && k.name == layer)?;
        ms.iter().find(|m| m.id == id).map(|m| m.spot.clone())
    }
}
