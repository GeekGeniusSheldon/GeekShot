//! The map surface's placing on the main thread (docs/modding/ui.md, "The map surface"): once a frame, with no
//! script running, where the pause map and the minimap are drawn (`game_core::map::placement`), which mods' map roots
//! show on which, and where each of their `MapAnchor`s' spots is on the map ([`anchor_point`]); the UI thread is told
//! one [`MapFrame`] when anything moved, and lays nothing out again for it (`game_ui::map`).

use std::sync::Arc;

use game_core::map::{MapKind, Placement, Screen, Spot};
use game_ui::map::{MapFrame, MapView, view};
use game_ui::ops::{Kind, MapProps, Surface};

use crate::call::ModId;

use super::Services;
use super::ui::UiSink;

/// A map's place as a [`MapView`]: its clip as fractions of a `picture`-sized picture.
#[must_use]
pub fn map_view(p: &Placement, picture: [f32; 2], cursor: Option<[f32; 2]>) -> MapView {
    let [w, h] = picture.map(|v| v.max(1.0));
    let c = p.clip;
    MapView {
        clip: [c.x / w, c.y / h, (c.x + c.w) / w, (c.y + c.h) / h],
        round: p.round,
        alpha: if p.alpha.is_finite() { p.alpha.clamp(0.0, 1.0) } else { 0.0 },
        cursor: cursor.map(|c| [c[0] / w, c[1] / h]),
    }
}

/// Where `spot` is on the map `screen` placed at `p` (HUD pixels, as `to_screen` gives it: `origin + xz * scale`), or
/// none when it does not show there: another page than the one loaded (or none loaded), another floor than the one
/// shown (a spot on every floor shows on each; a page with no floors shows every spot), or off the map's visible
/// area (its rect, and its ellipse when round).
#[must_use]
pub fn anchor_point(screen: &Screen, p: &Placement, spot: &Spot) -> Option<[f32; 2]> {
    if screen.page.is_empty() || spot.page != screen.page {
        return None;
    }
    if let (Some(f), Some(shown)) = (spot.floor, screen.floor)
        && f != shown
    {
        return None;
    }
    let at = [p.origin[0] + spot.xz[0] * p.scale[0], p.origin[1] + spot.xz[1] * p.scale[1]];
    let c = p.clip;
    game_ui::map::inside([c.x, c.y, c.x + c.w, c.y + c.h], p.round, at).then_some(at)
}

/// A layer's marker's spot, by the layer's name and the marker's id (`game_core::map::marker_spot`, its owner bound).
pub type MarkerSpot<'a> = dyn Fn(&str, &str) -> Option<Spot> + 'a;
/// The page (and floor) a point of the world is on (`game_core::map::page_at`).
pub type PageAt<'a> = dyn Fn([f32; 3]) -> Option<(String, Option<i32>)> + 'a;
/// A point of the world in a page's map space (`game_core::map::world_to_page`).
pub type ToPage<'a> = dyn Fn(&str, [f32; 3]) -> Option<[f32; 2]> + 'a;

/// What a MapAnchor's props name as a spot, its page and place worked out from a world point when it gives one
/// (`page_at`, `world_to_page`), or the marker of its mod's own layer it follows (`marker`: the layer's owner, its name
/// and the marker's id, to [`game_core::map::marker_spot`]); none when it names none, or the game knows none of it. Its
/// own `floor`, when it gives one, is the spot's, a marker's too.
pub fn spot_of(
    m: &MapProps,
    marker: &MarkerSpot<'_>,
    page_at: &PageAt<'_>,
    world_to_page: &ToPage<'_>,
) -> Option<Spot> {
    if let (Some(layer), Some(id)) = (&m.layer, &m.marker) {
        // (its own floor over the marker's: an anchor on one floor of a marker shown on every one)
        return marker(layer, id).map(|mut spot| {
            spot.floor = m.floor.or(spot.floor);
            spot
        });
    }
    if let Some(xz) = m.xz {
        return Some(Spot { page: m.page.as_deref()?.to_owned(), xz, floor: m.floor });
    }
    let pos = m.pos?;
    let (page, floor) = match &m.page {
        Some(p) => (p.to_string(), None),
        None => page_at(pos)?,
    };
    let xz = world_to_page(&page, pos)?;
    Some(Spot { page, xz, floor: m.floor.or(floor) })
}

impl Services {
    /// The map layers' owner number of mod `id` (`game_core::map::LayerKey::owner`), for a `MapAnchor` that follows a
    /// marker of its mod's own layer: [`Services::map_owner`], none until the mod has made a layer (such an anchor is
    /// hidden).
    fn ui_map_owner(&self, id: &ModId) -> Option<u32> {
        self.map_owner(id)
    }

    /// This frame's maps and the map roots' anchors placed, and the UI thread told when anything moved. Only the maps
    /// asked for are read: one a map root is mounted for, and the pause map while the built-in cursor is on (its
    /// reticle and pointer need the view alone); with neither, nothing is read from the game, and the UI thread is told
    /// once that no map is up. The maps are the host's (`map_game`: the game's own, or the fake game's), and what each
    /// view is, and why a map is not up, is logged as it changes (the line made only then).
    #[allow(clippy::cast_precision_loss)]
    pub(crate) fn ui_map_frame(&self, sink: &Arc<dyn UiSink>) {
        // (the maps wanted: cheap checks first, the mods' mounts, then the cursor)
        let mut wanted = 0u8;
        {
            let g = self.ui.borrow();
            for u in g.mods.values() {
                for (_, surface) in u.shadow.mounts() {
                    if let Surface::Map { maps } = surface {
                        wanted |= maps;
                    }
                }
            }
        }
        let game = self.map_game();
        let mut f = MapFrame::default();
        let picture = game_ui::core::picture().map(|[w, h]| [w as f32, h as f32]);
        let available = game.available();
        let cursor_on = wanted & game_ui::map::maps::PAUSE == 0 && available && game.cursor().is_some();
        if wanted == 0 && !cursor_on {
            let mut g = self.ui.borrow_mut();
            if g.map_sent.differs(&f) {
                g.map_sent = Arc::new(f);
                let m = Arc::clone(&g.map_sent);
                drop(g);
                sink.send(game_ui::core::Msg::Map(m));
            }
            return;
        }
        let pause_wanted = wanted & game_ui::map::maps::PAUSE != 0 || cursor_on;
        let mut screens: [Option<(Screen, Placement)>; 2] = [None, None];
        // (each map's state, and what changes it: its numbers move with the map's scroll, so they are said only with a
        //  change of state, and made only then)
        let mut keys = [String::new(), String::new()];
        for (i, kind, want) in [
            (view::PAUSE, MapKind::Pause, pause_wanted),
            (view::MINIMAP, MapKind::Minimap, wanted & game_ui::map::maps::MINIMAP != 0),
        ] {
            let key = &mut keys[usize::from(i)];
            if !want {
                *key = "not asked for".into();
                continue;
            }
            let Some(picture) = picture.filter(|_| available) else {
                *key = if available { "no picture yet" } else { "no map engine" }.into();
                continue;
            };
            let Some(s) = game.screen(kind).filter(|s| s.open) else {
                *key = "closed".into();
                continue;
            };
            let Some(p) = game.placement(kind) else {
                *key = format!("open on {:?}, no placement", s.page);
                continue;
            };
            let cursor = if kind == MapKind::Pause { game.cursor() } else { None };
            let v = map_view(&p, picture, cursor);
            *key = format!(
                "up on {:?} floor {:?}{}",
                s.page,
                s.floor,
                if cursor.is_some() { ", the cursor on" } else { "" }
            );
            f.views[usize::from(i)] = Some(v);
            screens[usize::from(i)] = Some((s, p));
        }
        let ids: Vec<ModId> = self.ui.borrow().mods.keys().cloned().collect();
        for id in &ids {
            let owner = self.ui_map_owner(id);
            let g = self.ui.borrow();
            let Some(u) = g.mods.get(id) else { continue };
            let mut left = game_ui::caps::MAP_ANCHORS;
            for (root, surface) in u.shadow.mounts() {
                let Surface::Map { maps } = surface else { continue };
                let Some(v) = game_ui::map::view_for(maps, &f.views) else { continue };
                let Some((screen, place)) = &screens[usize::from(v)] else { continue };
                f.roots.insert((u.serial, root), v);
                let picture = picture.unwrap_or([1.0, 1.0]);
                for (node, props) in u.shadow.under(root, Kind::MapAnchor, left) {
                    left -= 1;
                    let marker = |layer: &str, mid: &str| game.marker_spot(owner?, layer, mid);
                    let spot = spot_of(&props.map, &marker, &|pos| game.page_at(pos, None), &|page, pos| {
                        game.world_to_page(page, pos)
                    });
                    if let Some(at) = spot.and_then(|s| anchor_point(screen, place, &s)) {
                        f.anchors.insert((u.serial, node), [at[0] / picture[0], at[1] / picture[1]]);
                    }
                }
            }
        }
        let key = format!("{}; {}; {} {}", keys[0], keys[1], f.roots.len(), f.anchors.len());
        let say = {
            let g = self.ui.borrow();
            g.map_said != key && !g.mods.is_empty()
        };
        if say {
            // (said as it changes, while a mod has UI: why a map root shows or not, from a run's log)
            let mut said = keys.clone();
            for (i, kind) in [(view::PAUSE, MapKind::Pause), (view::MINIMAP, MapKind::Minimap)] {
                let at = usize::from(i);
                if let (Some((_, p)), Some(v), Some(picture)) = (&screens[at], f.views[at], picture) {
                    let c = p.clip;
                    said[at].push_str(&format!(
                        ", its area {:.0},{:.0} {:.0}x{:.0} of {:.0}x{:.0}, alpha {:.2}",
                        c.x, c.y, c.w, c.h, picture[0], picture[1], v.alpha
                    ));
                }
                if said[at].starts_with("up on") || said[at].starts_with("open on") {
                    let note = game.placement_note(kind);
                    if !note.is_empty() {
                        said[at].push_str(&format!(" ({note})"));
                    }
                }
            }
            host_sys::log::info(&format!(
                "mods: UI: the map surface: the pause map {}; the minimap {}; {} map roots shown, {} anchors placed",
                said[0],
                said[1],
                f.roots.len(),
                f.anchors.len()
            ));
            self.ui.borrow_mut().map_said = key;
        }
        let changed = {
            let mut g = self.ui.borrow_mut();
            let changed = g.map_sent.differs(&f);
            if changed {
                g.map_sent = Arc::new(f);
            }
            changed.then(|| Arc::clone(&g.map_sent))
        };
        if let Some(m) = changed {
            sink.send(game_ui::core::Msg::Map(m));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use game_core::map::{MapView as GameView, Rect};

    fn screen(page: &str, floor: Option<i32>) -> Screen {
        Screen { kind: MapKind::Pause, page: page.into(), floor, view: GameView::Area, open: true }
    }

    /// A 1000 x 500 map at (100, 50), 2 px a metre, its page's origin at the map's centre.
    fn placed(round: bool) -> Placement {
        Placement {
            clip: Rect { x: 100.0, y: 50.0, w: 1000.0, h: 500.0 },
            round,
            origin: [600.0, 300.0],
            scale: [2.0, 2.0],
            alpha: 1.0,
        }
    }

    fn spot(page: &str, xz: [f32; 2], floor: Option<i32>) -> Spot {
        Spot { page: page.into(), xz, floor }
    }

    #[test]
    fn an_anchor_follows_the_maps_scroll_and_zoom() {
        let s = screen("Field", None);
        let mut p = placed(false);
        assert_eq!(anchor_point(&s, &p, &spot("Field", [10.0, -20.0], None)), Some([620.0, 260.0]));
        // (scrolled 100 px left and zoomed in twice: the same spot where the map has it now)
        p.origin = [500.0, 300.0];
        p.scale = [4.0, 4.0];
        assert_eq!(anchor_point(&s, &p, &spot("Field", [10.0, -20.0], None)), Some([540.0, 220.0]));
    }

    #[test]
    fn an_anchor_hides_off_its_page_its_floor_and_the_map() {
        let p = placed(false);
        let on = spot("Dungeon01", [0.0, 0.0], Some(2));
        assert!(anchor_point(&screen("Dungeon01", Some(2)), &p, &on).is_some());
        assert!(anchor_point(&screen("Dungeon01", Some(1)), &p, &on).is_none(), "another floor shown");
        assert!(anchor_point(&screen("Field", None), &p, &on).is_none(), "another page loaded");
        assert!(anchor_point(&screen("", None), &p, &spot("", [0.0, 0.0], None)).is_none(), "no page loaded");
        let every = spot("Dungeon01", [0.0, 0.0], None);
        assert!(anchor_point(&screen("Dungeon01", Some(1)), &p, &every).is_some(), "a spot on every floor");
        let floored = spot("Field", [0.0, 0.0], Some(3));
        assert!(anchor_point(&screen("Field", None), &p, &floored).is_some(), "a page with no floors shows it");
        // (scrolled off the map's rect)
        assert!(anchor_point(&screen("Field", None), &p, &spot("Field", [260.0, 0.0], None)).is_none());
    }

    #[test]
    fn on_the_round_minimap_an_anchor_in_a_corner_hides() {
        let s = screen("Field", None);
        // (the rect's top-left corner, inside the rect and off the ellipse)
        let corner = spot("Field", [-245.0, -120.0], None);
        assert!(anchor_point(&s, &placed(false), &corner).is_some());
        assert!(anchor_point(&s, &placed(true), &corner).is_none());
        assert!(anchor_point(&s, &placed(true), &spot("Field", [0.0, 0.0], None)).is_some());
    }

    #[test]
    fn a_maps_view_is_fractions_of_the_picture() {
        let v = map_view(&placed(true), [2000.0, 1000.0], Some([500.0, 250.0]));
        assert_eq!(v.clip, [0.05, 0.05, 0.55, 0.55]);
        assert_eq!(v.cursor, Some([0.25, 0.25]));
        assert!(v.round);
        let mut p = placed(false);
        p.alpha = f32::NAN;
        assert!(map_view(&p, [2000.0, 1000.0], None).alpha.abs() < f32::EPSILON, "a broken fade hides it");
    }

    #[test]
    fn an_anchors_spot_from_its_props() {
        let none = |_: &str, _: &str| None;
        let page_at = |_: [f32; 3]| Some(("Field".to_owned(), Some(1)));
        let to_page = |_: &str, p: [f32; 3]| Some([p[0] / 10.0, p[2] / 10.0]);
        let xz = MapProps { page: Some("Field".into()), xz: Some([1.0, 2.0]), floor: Some(2), ..MapProps::default() };
        assert_eq!(spot_of(&xz, &none, &page_at, &to_page), Some(spot("Field", [1.0, 2.0], Some(2))));
        let no_page = MapProps { xz: Some([1.0, 2.0]), ..MapProps::default() };
        assert_eq!(spot_of(&no_page, &none, &page_at, &to_page), None, "a map place needs its page");
        let pos = MapProps { pos: Some([10.0, 5.0, 20.0]), ..MapProps::default() };
        assert_eq!(spot_of(&pos, &none, &page_at, &to_page), Some(spot("Field", [1.0, 2.0], Some(1))), "page_at's");
        let pos_floor = MapProps { pos: Some([10.0, 5.0, 20.0]), floor: Some(3), ..MapProps::default() };
        assert_eq!(spot_of(&pos_floor, &none, &page_at, &to_page).and_then(|s| s.floor), Some(3), "its own floor wins");
        let marker = MapProps { layer: Some("notes".into()), marker: Some("a".into()), ..MapProps::default() };
        let marks = |l: &str, i: &str| (l == "notes" && i == "a").then(|| spot("Field", [7.0, 8.0], None));
        assert_eq!(spot_of(&marker, &marks, &page_at, &to_page), Some(spot("Field", [7.0, 8.0], None)));
        assert_eq!(spot_of(&marker, &none, &page_at, &to_page), None, "a marker gone");
        let on_floor = MapProps { floor: Some(4), ..marker.clone() };
        assert_eq!(
            spot_of(&on_floor, &marks, &page_at, &to_page),
            Some(spot("Field", [7.0, 8.0], Some(4))),
            "its floor"
        );
        let marks_floor = |_: &str, _: &str| Some(spot("Field", [7.0, 8.0], Some(2)));
        assert_eq!(spot_of(&marker, &marks_floor, &page_at, &to_page).and_then(|s| s.floor), Some(2), "the marker's");
        assert_eq!(spot_of(&on_floor, &marks_floor, &page_at, &to_page).and_then(|s| s.floor), Some(4), "its own wins");
    }
}
