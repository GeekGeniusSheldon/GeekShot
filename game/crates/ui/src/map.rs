//! The map surface (`mount(el, { surface: "map" })`, docs/modding/ui.md "The map surface"): a mod's root drawn over
//! the game's pause map or minimap while that map is up, its `MapAnchor`s placed each frame where their spots are on
//! the map, its `MapSide` docked beside the pause map.
//!
//! The main thread works out where each map is and where each anchor's spot is on it (`api::services::ui_map`, from
//! `game_core::map::placement`), once a frame and with no script running, and tells the UI thread one [`MapFrame`] when
//! anything moved. The UI thread lays a map root out over the whole screen, and at paint moves each anchor's subtree
//! to its point ([`anchor_shift`]) and cuts it to the map ([`clip_radii`]); the root is faded by the map's alpha as it
//! is pushed. Everything here is plain maths, tested without the game.

use std::collections::BTreeMap;

/// Which map screens a map root shows on (`Surface::Map`'s `maps`), as bits.
pub mod maps {
    /// The pause menu's map.
    pub const PAUSE: u8 = 1;
    /// The minimap in the HUD.
    pub const MINIMAP: u8 = 2;
    /// Either: the pause map while it is up, else the minimap.
    pub const BOTH: u8 = PAUSE | MINIMAP;
}

/// A view's index in [`MapFrame::views`].
pub mod view {
    /// The pause map.
    pub const PAUSE: u8 = 0;
    /// The minimap.
    pub const MINIMAP: u8 = 1;
}

/// A map screen as the main thread placed it this frame, in fractions of the game's picture.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct MapView {
    /// The map's visible area: left, top, right, bottom, 0 to 1 of the picture.
    pub clip: [f32; 4],
    /// The visible area is the ellipse inside `clip` (the minimap's circle).
    pub round: bool,
    /// The map's own fade, 0 to 1, as it slides or fades in and out.
    pub alpha: f32,
    /// The built-in map cursor's point while it is on (fractions of the picture): the pointer over this map (and not
    /// over a mod's control) is the cursor's (`game_core::map::cursor_input`), and the UI host draws its reticle there
    /// over the map roots ([`cursor_reticle`]). The pause map's alone.
    pub cursor: Option<[f32; 2]>,
}

/// Where everything on the maps is this frame ([`crate::core::Msg::Map`]).
#[derive(Debug, Clone, PartialEq, Default)]
pub struct MapFrame {
    /// The pause map and the minimap ([`view`]), each `None` while it is not up.
    pub views: [Option<MapView>; 2],
    /// Each map root shown, by its mod's serial and its id: the view it is on.
    pub roots: BTreeMap<(u32, u32), u8>,
    /// Each anchor shown, by its mod's serial and its node's id: its point, fractions of the picture (the anchor's
    /// offset not added: the UI thread adds it in virtual px). An anchor of a shown root missing here is hidden.
    pub anchors: BTreeMap<(u32, u32), [f32; 2]>,
}

impl MapFrame {
    /// Moved enough from `other` to tell the UI thread: a root or an anchor shown or hidden, a view up or down, or
    /// anything moved by more than a hundredth of a pixel at 8K (or faded by a 250th).
    #[must_use]
    pub fn differs(&self, other: &Self) -> bool {
        const EPS: f32 = 1e-6;
        let near = |a: &[f32], b: &[f32]| a.iter().zip(b).all(|(x, y)| (x - y).abs() <= EPS);
        if self.roots != other.roots || self.anchors.len() != other.anchors.len() {
            return true;
        }
        for (a, b) in self.views.iter().zip(&other.views) {
            match (a, b) {
                (None, None) => {}
                (Some(a), Some(b)) => {
                    if a.round != b.round
                        || a.cursor.is_some() != b.cursor.is_some()
                        || (a.alpha - b.alpha).abs() > 0.004
                    {
                        return true;
                    }
                    if let (Some(x), Some(y)) = (a.cursor, b.cursor)
                        && !near(&x, &y)
                    {
                        return true;
                    }
                    if !near(&a.clip, &b.clip) {
                        return true;
                    }
                }
                _ => return true,
            }
        }
        self.anchors.iter().zip(&other.anchors).any(|((ka, pa), (kb, pb))| ka != kb || !near(pa, pb))
    }
}

/// The built-in map cursor's reticle, virtual px: its ring's radius, the ring's width, its outline's width, and the
/// dot at its middle's radius.
pub const RETICLE: [f32; 4] = [20.0, 4.0, 2.5, 3.5];

/// The built-in map cursor's reticle at `point` (pixels), `scale` pixels a virtual px: a ring and a dot in `ink` (the
/// theme's focus colour, the kit's focus ring), each outlined in `outline` (its shade) so it reads over any map, faded by
/// `alpha` (the map's). The game's map has no cursor of its own; the UI host draws this over the map roots, uncut.
#[must_use]
pub fn cursor_reticle(
    point: [f32; 2],
    scale: f32,
    ink: [f32; 4],
    outline: [f32; 4],
    alpha: f32,
) -> crate::draw::DrawList {
    use crate::draw::{DrawList, Quad, Texture, quad};
    let [r, w, o, dot] = RETICLE.map(|v| v * scale);
    let fade = |c: [f32; 4]| c.map(|x| x * alpha.clamp(0.0, 1.0));
    let mut l = DrawList::new();
    let mut ring = |radius: f32, width: f32, color: [f32; 4]| {
        let [x, y] = point;
        l.quad(
            Quad {
                rect: [x - radius, y - radius, x + radius, y + radius],
                border_color: fade(color),
                border: [width; 4],
                radii: [radius; 4],
                kind: quad::SHAPE,
                ..Quad::default()
            },
            Texture::None,
        );
    };
    // (the outline under the ring, a width wider each side; then the ring; then the dot, outlined the same)
    ring(r + o, w + 2.0 * o, outline);
    ring(r, w, ink);
    ring(dot + o, dot + o, outline);
    ring(dot, dot, ink);
    l
}

/// A rect of fractions made pixels of a `size` picture.
#[must_use]
pub fn to_px(r: [f32; 4], size: [f32; 2]) -> [f32; 4] {
    [r[0] * size[0], r[1] * size[1], r[2] * size[0], r[3] * size[1]]
}

/// Whether point `p` is on the map's visible area: inside `clip` (left, top, right, bottom), and inside its ellipse
/// when `round`. An empty clip holds nothing.
#[must_use]
pub fn inside(clip: [f32; 4], round: bool, p: [f32; 2]) -> bool {
    let (w, h) = (clip[2] - clip[0], clip[3] - clip[1]);
    if !(w > 0.0 && h > 0.0) || !p[0].is_finite() || !p[1].is_finite() {
        return false;
    }
    if p[0] < clip[0] || p[0] > clip[2] || p[1] < clip[1] || p[1] > clip[3] {
        return false;
    }
    if !round {
        return true;
    }
    let dx = (p[0] - (clip[0] + clip[2]) * 0.5) / (w * 0.5);
    let dy = (p[1] - (clip[1] + clip[3]) * 0.5) / (h * 0.5);
    dx * dx + dy * dy <= 1.0
}

/// The most strips a control's box is cut into on a round map ([`click_rects`]).
pub const CLICK_STRIPS: usize = 16;

/// Where a map control with box `b` (left, top, right, bottom, pixels) takes clicks on the map `clip`: the box cut to
/// the map's rect, and on a round map to strips across it that lie inside its ellipse ([`CLICK_STRIPS`] at most, each
/// as wide as the ellipse is at the strip's edge farther from its middle). The same rects are the host's capture (it
/// tests each click at its own point against them, with no pointer of the UI's) and the UI's own test of a press and a
/// release ([`in_rects`]), so the two always agree on whose a click is; only a sliver at the circle's edge, inside it but
/// outside every strip, is neither's (the game's).
#[must_use]
pub fn click_rects(clip: [f32; 4], round: bool, b: [f32; 4]) -> Vec<[f32; 4]> {
    let r = [b[0].max(clip[0]), b[1].max(clip[1]), b[2].min(clip[2]), b[3].min(clip[3])];
    if !(r[2] > r[0] && r[3] > r[1]) || !r.iter().all(|v| v.is_finite()) {
        return Vec::new();
    }
    let corners = [[r[0], r[1]], [r[2], r[1]], [r[0], r[3]], [r[2], r[3]]];
    if !round || corners.iter().all(|c| inside(clip, true, *c)) {
        return vec![r];
    }
    let (cx, cy) = ((clip[0] + clip[2]) * 0.5, (clip[1] + clip[3]) * 0.5);
    let (a, bb) = ((clip[2] - clip[0]) * 0.5, (clip[3] - clip[1]) * 0.5);
    #[allow(clippy::cast_precision_loss)]
    let n = CLICK_STRIPS as f32;
    let band = ((r[3] - r[1]) / n).max(2.0);
    let mut out = Vec::new();
    let mut y0 = r[1];
    while y0 < r[3] {
        let y1 = (y0 + band).min(r[3]);
        // (the ellipse's narrowest across the strip: at its edge farther from the middle row, a strip across that row
        // included, so every point of the strip is inside)
        let far = if (y0 - cy).abs() >= (y1 - cy).abs() { y0 } else { y1 };
        let d = (far - cy) / bb;
        if d.abs() < 1.0 {
            let hw = a * (1.0 - d * d).sqrt();
            let (x0, x1) = (r[0].max(cx - hw), r[2].min(cx + hw));
            if x1 > x0 {
                out.push([x0, y0, x1, y1]);
            }
        }
        y0 = y1;
    }
    out
}

/// Whether `p` is in any of `rects` (as the host tests them: the left and top edges in, the right and bottom out).
#[must_use]
pub fn in_rects(rects: &[[f32; 4]], p: [f32; 2]) -> bool {
    rects.iter().any(|r| p[0] >= r[0] && p[0] < r[2] && p[1] >= r[1] && p[1] < r[3])
}

/// The corners of the rounded clip the map's drawing is cut to: none for a square map; for a round one the circle
/// inside `clip` (its corners half its shorter side each: the circle itself for a square clip, the minimap's; a
/// stadium for a wider one, whose ellipse [`inside`] tests anchors' points against exactly).
#[must_use]
pub fn clip_radii(clip: [f32; 4], round: bool) -> [f32; 4] {
    if !round {
        return [0.0; 4];
    }
    let r = ((clip[2] - clip[0]).min(clip[3] - clip[1]) * 0.5).max(0.0);
    [r; 4]
}

/// How far an anchor's box `laid` (left, top, right, bottom, pixels, where layout put it) moves so its centre sits on
/// `point` moved by `offset` (pixels).
#[must_use]
pub fn anchor_shift(point: [f32; 2], laid: [f32; 4], offset: [f32; 2]) -> [f32; 2] {
    let cx = (laid[0] + laid[2]) * 0.5;
    let cy = (laid[1] + laid[3]) * 0.5;
    [point[0] + offset[0] - cx, point[1] + offset[1] - cy]
}

/// `MapSide`'s side of the map.
pub mod side {
    /// Right of the map (the default).
    pub const RIGHT: u8 = 0;
    /// Left of it.
    pub const LEFT: u8 = 1;
}

/// The room a `MapSide` has on the map `clip` on a `screen` (both pixels): the map's visible area (which the game's own
/// controls round it are already out of: the floor list, the title, the item column, the tab bar, the button hints),
/// `gap` in from each of its edges and on the screen. What it draws is cut to it, so it never reaches the controls; the
/// game's map has no room beside it (its area runs to them), so a side is a panel over the map's own edge.
#[must_use]
pub fn side_room(clip: [f32; 4], screen: [f32; 2], gap: f32) -> [f32; 4] {
    let x0 = clip[0].max(0.0) + gap;
    let y0 = clip[1].max(0.0) + gap;
    let x1 = (clip[2].min(screen[0]) - gap).max(x0);
    let y1 = (clip[3].min(screen[1]) - gap).max(y0);
    [x0, y0, x1, y1]
}

/// How far a `MapSide` laid out at `laid` (pixels) moves into its `room`: docked against the room's right edge (or its
/// left, `side::LEFT`), at its top.
#[must_use]
pub fn side_shift(room: [f32; 4], laid: [f32; 4], which: u8) -> [f32; 2] {
    let w = laid[2] - laid[0];
    let x = if which == side::LEFT { room[0] } else { room[2] - w };
    [x - laid[0], room[1] - laid[1]]
}

/// The view a root mounted for `maps` shows on this frame, given the views up: the pause map first (it is the one the
/// player looks at), then the minimap; `None` while neither of its maps is up (or faded all the way out).
#[must_use]
pub fn view_for(maps: u8, views: &[Option<MapView>; 2]) -> Option<u8> {
    let up = |i: u8| views[usize::from(i)].is_some_and(|v| v.alpha > 0.004);
    if maps & self::maps::PAUSE != 0 && up(view::PAUSE) {
        Some(view::PAUSE)
    } else if maps & self::maps::MINIMAP != 0 && up(view::MINIMAP) {
        Some(view::MINIMAP)
    } else {
        None
    }
}

/// What the pointer did over the pause map this tick that no mod's control took, for the built-in map cursor
/// (`game_core::map::cursor_input`): kept until a present takes it, so two ticks between presents add up.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct CursorFeed {
    /// The pointer over the map, pixels, as it moved there or clicked (`None`: still, off it, or on a mod's control: the
    /// cursor is the stick's).
    pub mouse: Option<[f32; 2]>,
    /// Wheel steps, up positive.
    pub wheel: i32,
    /// A left click.
    pub click: bool,
}

impl CursorFeed {
    /// A later tick's feed over this one: its pointer (else this one's: a move is kept until a present takes it), the
    /// wheels added, a click from either.
    #[must_use]
    pub fn then(self, later: Self) -> Self {
        Self {
            mouse: later.mouse.or(self.mouse),
            wheel: self.wheel.saturating_add(later.wheel),
            click: self.click || later.click,
        }
    }
}

/// The wheel's lines (up positive) as whole steps: rounded, and a turn of less than a line still one step its way.
#[must_use]
pub fn wheel_steps(lines: f32) -> i32 {
    if !lines.is_finite() || lines == 0.0 {
        return 0;
    }
    #[allow(clippy::cast_possible_truncation)]
    let n = lines.round().clamp(-1000.0, 1000.0) as i32;
    if n == 0 { if lines > 0.0 { 1 } else { -1 } } else { n }
}

#[cfg(test)]
mod tests {
    use super::*;

    const MAP: [f32; 4] = [100.0, 100.0, 300.0, 200.0];

    #[test]
    fn a_square_map_holds_its_rect_and_nothing_else() {
        assert!(inside(MAP, false, [100.0, 100.0]), "its corner");
        assert!(inside(MAP, false, [299.0, 199.0]));
        assert!(!inside(MAP, false, [99.9, 150.0]));
        assert!(!inside(MAP, false, [200.0, 200.1]));
        assert!(!inside([10.0, 10.0, 10.0, 50.0], false, [10.0, 20.0]), "an empty clip holds nothing");
        assert!(!inside(MAP, false, [f32::NAN, 150.0]));
    }

    #[test]
    fn a_round_map_holds_its_ellipse_not_its_corners() {
        assert!(inside(MAP, true, [200.0, 150.0]), "its centre");
        assert!(inside(MAP, true, [299.0, 150.0]), "the end of its long axis");
        assert!(inside(MAP, true, [200.0, 101.0]), "the end of its short one");
        assert!(!inside(MAP, true, [105.0, 105.0]), "a corner of the rect is off the ellipse");
        // (on the ellipse's edge at 45 degrees: x = cx + a cos, y = cy + b sin)
        let (a, b) = (100.0_f32, 50.0_f32);
        let c = std::f32::consts::FRAC_1_SQRT_2;
        assert!(inside(MAP, true, [200.0 + a * c * 0.99, 150.0 + b * c * 0.99]));
        assert!(!inside(MAP, true, [200.0 + a * c * 1.02, 150.0 + b * c * 1.02]));
    }

    #[test]
    fn a_round_maps_drawing_is_cut_to_its_circle() {
        assert_eq!(clip_radii(MAP, false), [0.0; 4]);
        assert_eq!(clip_radii([0.0, 0.0, 120.0, 120.0], true), [60.0; 4], "a square clip: its circle");
        assert_eq!(clip_radii(MAP, true), [50.0; 4], "a wide one: half its height");
    }

    #[test]
    fn an_anchor_is_centred_on_its_point_and_moved_by_its_offset() {
        // (laid out at the root's top-left, 32 x 24)
        let laid = [0.0, 0.0, 32.0, 24.0];
        assert_eq!(anchor_shift([200.0, 150.0], laid, [0.0, 0.0]), [184.0, 138.0]);
        assert_eq!(anchor_shift([200.0, 150.0], laid, [0.0, -24.0]), [184.0, 114.0], "offset up");
        // (laid elsewhere: the same place)
        let at = [10.0, 5.0, 42.0, 29.0];
        let s = anchor_shift([200.0, 150.0], at, [0.0, 0.0]);
        assert_eq!([at[0] + s[0], at[1] + s[1]], [184.0, 138.0]);
    }

    #[test]
    fn the_side_panel_docks_inside_the_maps_area_against_its_edge() {
        let screen = [1920.0, 1080.0];
        let map = [315.0, 90.0, 1743.0, 1020.0];
        let room = side_room(map, screen, 24.0);
        assert_eq!(room, [339.0, 114.0, 1719.0, 996.0], "the area, the gap in from each edge");
        assert_eq!(side_shift(room, [0.0, 0.0, 300.0, 200.0], side::RIGHT), [1419.0, 114.0], "against its right edge");
        assert_eq!(side_shift(room, [0.0, 0.0, 300.0, 200.0], side::LEFT), [339.0, 114.0], "against its left");
        // (laid elsewhere: the same place)
        let s = side_shift(room, [50.0, 60.0, 350.0, 260.0], side::RIGHT);
        assert_eq!([50.0 + s[0], 60.0 + s[1]], [1419.0, 114.0]);
        // (an area past the screen: kept on it; one too small for the gaps: an empty room, never a negative one)
        assert_eq!(side_room([-50.0, -10.0, 2000.0, 1100.0], screen, 24.0), [24.0, 24.0, 1896.0, 1056.0]);
        let none = side_room([100.0, 100.0, 120.0, 120.0], screen, 24.0);
        assert!(none[2] >= none[0] && none[3] >= none[1] && none[2] - none[0] <= f32::EPSILON);
    }

    #[test]
    fn a_root_shows_on_the_pause_map_first_then_the_minimap() {
        let up = Some(MapView { alpha: 1.0, ..MapView::default() });
        let faded = Some(MapView { alpha: 0.0, ..MapView::default() });
        assert_eq!(view_for(maps::BOTH, &[up, up]), Some(view::PAUSE));
        assert_eq!(view_for(maps::BOTH, &[None, up]), Some(view::MINIMAP));
        assert_eq!(view_for(maps::PAUSE, &[None, up]), None, "a pause root is hidden while only the minimap is up");
        assert_eq!(view_for(maps::MINIMAP, &[up, None]), None);
        assert_eq!(view_for(maps::PAUSE, &[faded, None]), None, "faded all the way out");
    }

    #[test]
    fn the_cursors_reticle_is_a_ring_and_a_dot_on_its_point_outlined() {
        let ink = [0.0, 0.5, 1.0, 1.0];
        let shade = [0.0, 0.0, 0.0, 0.6];
        let l = cursor_reticle([100.0, 50.0], 2.0, ink, shade, 0.5);
        assert_eq!(l.quads.len(), 4, "the ring's outline, the ring, the dot's outline, the dot");
        let ring = l.quads[1];
        assert_eq!(ring.rect, [60.0, 10.0, 140.0, 90.0], "20 virtual px round its point, 2 px a virtual px");
        assert_eq!((ring.border, ring.radii), ([8.0; 4], [40.0; 4]));
        assert_eq!(ring.border_color, [0.0, 0.25, 0.5, 0.5], "faded with the map");
        assert_eq!(ring.color, [0.0; 4], "a ring: no fill");
        assert!(l.quads[0].rect[0] < ring.rect[0] && l.quads[0].border_color[3] > 0.0, "outlined under it");
        assert_eq!(l.quads[3].rect, [93.0, 43.0, 107.0, 57.0], "the dot, filled by its border");
    }

    #[test]
    fn a_controls_click_rects_are_inside_the_round_maps_circle() {
        let clip = [480.0, 270.0, 1440.0, 810.0];
        // (a box inside the circle, and any on a square map: the box, cut to the map)
        assert_eq!(click_rects(clip, true, [900.0, 500.0, 1000.0, 600.0]), [[900.0, 500.0, 1000.0, 600.0]]);
        assert_eq!(click_rects(clip, false, [400.0, 250.0, 520.0, 300.0]), [[480.0, 270.0, 520.0, 300.0]]);
        // (a box across the edge: strips, every point of them inside the ellipse, its corner past it in none)
        let b = [600.0, 339.0, 640.0, 359.0];
        let rs = click_rects(clip, true, b);
        assert!(!rs.is_empty() && rs.len() <= CLICK_STRIPS);
        for r in &rs {
            for c in [[r[0], r[1]], [r[2], r[1]], [r[0], r[3]], [r[2], r[3]]] {
                assert!(inside(clip, true, c), "{r:?}");
            }
        }
        assert!(!in_rects(&rs, [602.0, 341.0]), "the cut-away corner");
        assert!(in_rects(&rs, [638.0, 357.0]), "the part in the circle");
        // (wholly past the circle: none)
        assert!(click_rects(clip, true, [482.0, 272.0, 500.0, 290.0]).is_empty());
        // (a box at the ellipse's left edge, with a strip across its middle row: that strip too stays inside)
        let rs = click_rects(clip, true, [470.0, 502.0, 520.0, 582.0]);
        assert!(rs.iter().any(|r| r[1] < 540.0 && r[3] > 540.0), "a strip crosses the middle row: {rs:?}");
        for r in &rs {
            for c in [[r[0], r[1]], [r[2], r[1]], [r[0], r[3]], [r[2], r[3]]] {
                assert!(inside(clip, true, c), "{r:?}");
            }
        }
        assert!(!in_rects(&rs, [480.0, 538.0]), "the ellipse's edge, beside the middle row");
    }

    #[test]
    fn the_cursors_feed_adds_up_between_presents() {
        let a = CursorFeed { mouse: Some([1.0, 2.0]), wheel: 1, click: true };
        let b = CursorFeed { mouse: None, wheel: -3, click: false };
        assert_eq!(a.then(b), CursorFeed { mouse: Some([1.0, 2.0]), wheel: -2, click: true }, "a move kept");
        let c = CursorFeed { mouse: Some([5.0, 6.0]), ..CursorFeed::default() };
        assert_eq!(a.then(c).mouse, Some([5.0, 6.0]), "the later move");
        assert_eq!(wheel_steps(0.0), 0);
        assert_eq!(wheel_steps(0.2), 1, "a touchpad's small turn is still a step");
        assert_eq!(wheel_steps(-0.2), -1);
        assert_eq!(wheel_steps(2.4), 2);
        assert_eq!(wheel_steps(f32::NAN), 0);
    }

    #[test]
    fn a_frame_differs_only_when_something_moved() {
        let mut a = MapFrame::default();
        a.views[0] =
            Some(MapView { clip: [0.1, 0.1, 0.9, 0.9], alpha: 1.0, cursor: Some([0.5, 0.5]), ..MapView::default() });
        a.roots.insert((1, 1), view::PAUSE);
        a.anchors.insert((1, 2), [0.5, 0.5]);
        let mut b = a.clone();
        assert!(!a.differs(&b));
        b.anchors.insert((1, 2), [0.5 + 1e-7, 0.5]);
        assert!(!a.differs(&b), "a ten-millionth is no move");
        b.anchors.insert((1, 2), [0.51, 0.5]);
        assert!(a.differs(&b));
        let mut c = a.clone();
        c.anchors.clear();
        c.anchors.insert((1, 3), [0.5, 0.5]);
        assert!(a.differs(&c), "another anchor shown");
        let mut d = a.clone();
        d.views[0] = None;
        assert!(a.differs(&d), "the map closed");
        let mut e = a.clone();
        e.views[0] = e.views[0].map(|v| MapView { cursor: Some([0.52, 0.5]), ..v });
        assert!(a.differs(&e), "the cursor moved");
    }
}
