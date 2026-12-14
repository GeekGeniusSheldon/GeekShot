//! The maps' geometry, pure: a spot on a page to a place in the icons' pane (the game's own sum, f_80228b60), a
//! pane's transform to the layout, the layout to the HUD's pixels, and back.

use super::super::Rect;
use crate::layout::map as lm;

/// A 2D affine map, `p' = [a c; b d] p + [tx; ty]`: a pane's global transform's across and up columns and its
/// translation.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Affine {
    pub a: f32,
    pub b: f32,
    pub c: f32,
    pub d: f32,
    pub tx: f32,
    pub ty: f32,
}

impl Affine {
    /// From a pane's transform's 12 floats (four columns of three).
    #[must_use]
    pub fn from_pane(m: &[f32; lm::PANE_TRANSFORM_FLOATS]) -> Affine {
        Affine { a: m[0], b: m[1], c: m[3], d: m[4], tx: m[9], ty: m[10] }
    }

    #[must_use]
    pub fn apply(&self, p: [f32; 2]) -> [f32; 2] {
        [self.a * p[0] + self.c * p[1] + self.tx, self.b * p[0] + self.d * p[1] + self.ty]
    }

    /// `self` after `inner`: `self.apply(inner.apply(p))`.
    #[must_use]
    pub fn then(&self, outer: &Affine) -> Affine {
        Affine {
            a: outer.a * self.a + outer.c * self.b,
            b: outer.b * self.a + outer.d * self.b,
            c: outer.a * self.c + outer.c * self.d,
            d: outer.b * self.c + outer.d * self.d,
            tx: outer.a * self.tx + outer.c * self.ty + outer.tx,
            ty: outer.b * self.tx + outer.d * self.ty + outer.ty,
        }
    }

    /// Its inverse, `None` when it collapses a direction.
    #[must_use]
    pub fn inverse(&self) -> Option<Affine> {
        let det = self.a * self.d - self.b * self.c;
        if !det.is_finite() || det.abs() < 1e-12 {
            return None;
        }
        let (a, b, c, d) = (self.d / det, -self.b / det, -self.c / det, self.a / det);
        Some(Affine { a, b, c, d, tx: -(a * self.tx + c * self.ty), ty: -(b * self.tx + d * self.ty) })
    }

    /// Whether every number is finite.
    #[must_use]
    pub fn finite(&self) -> bool {
        [self.a, self.b, self.c, self.d, self.tx, self.ty].iter().all(|v| v.is_finite())
    }
}

/// What the icons object says of its map (f_80228b60's inputs, [`crate::layout::map`]'s `ICONS_*`).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct MapFrame {
    pub origin: [f32; 2],
    pub scale: f32,
    pub across: f32,
    pub up: f32,
    pub zoom: f32,
    pub offset: [f32; 2],
    pub mirrored: bool,
}

impl MapFrame {
    /// The map space (`[x, z]`, metres) to the icons' pane, as the game places an icon there:
    /// `p = (x + offset.x, -(z + offset.z))`, `k = across * up / (scale * zoom)`,
    /// `((p.x - origin.x) * k (negated mirrored), (origin.y + p.y) * k)`. `None` for a frame that places nothing.
    #[must_use]
    pub fn to_pane(self) -> Option<Affine> {
        let k = self.across * self.up / (self.scale * self.zoom);
        if !k.is_finite() || k == 0.0 {
            return None;
        }
        let sx = if self.mirrored { -k } else { k };
        // x' = (x + ox - cx) * sx ; y' = (cy - z - oz) * k
        Some(Affine {
            a: sx,
            b: 0.0,
            c: 0.0,
            d: -k,
            tx: (self.offset[0] - self.origin[0]) * sx,
            ty: (self.origin[1] - self.offset[1]) * k,
        })
    }
}

/// The layout's canvas (its middle 0, up positive) to the HUD's pixels (virtual px, `ui.screen()`'s), the HUD being
/// `hud` big: the canvas fitted inside it, centred, as the game draws its 3840 x 2160 layouts.
#[must_use]
pub fn layout_to_hud(hud: [f32; 2]) -> Affine {
    let s = (hud[0] / lm::CANVAS[0]).min(hud[1] / lm::CANVAS[1]);
    Affine { a: s, b: 0.0, c: 0.0, d: -s, tx: hud[0] / 2.0, ty: hud[1] / 2.0 }
}

/// A pane's box in the layout (centred on its translation, its own size times its axes' lengths) as a HUD rect.
#[must_use]
pub fn pane_rect(m: &[f32; lm::PANE_TRANSFORM_FLOATS], size: [f32; 2], hud: [f32; 2]) -> Option<Rect> {
    let sx = m[0].hypot(m[1]) * size[0];
    let sy = m[3].hypot(m[4]) * size[1];
    if !(sx.is_finite() && sy.is_finite()) || sx < 1.0 || sy < 1.0 {
        return None;
    }
    let to = layout_to_hud(hud);
    let [x0, y0] = to.apply([m[9] - sx / 2.0, m[10] + sy / 2.0]);
    let [x1, y1] = to.apply([m[9] + sx / 2.0, m[10] - sy / 2.0]);
    Some(Rect { x: x0.min(x1), y: y0.min(y1), w: (x1 - x0).abs(), h: (y1 - y0).abs() })
}

/// Whether a point is on a map's visible area: inside `clip`, and inside its ellipse when `round` (the minimap's
/// circle), as the UI's anchors test (`ui::map::inside`). An empty clip holds nothing.
#[must_use]
pub fn inside(clip: Rect, round: bool, p: [f32; 2]) -> bool {
    if !(clip.w > 0.0 && clip.h > 0.0) || !p[0].is_finite() || !p[1].is_finite() {
        return false;
    }
    if p[0] < clip.x || p[0] > clip.x + clip.w || p[1] < clip.y || p[1] > clip.y + clip.h {
        return false;
    }
    if !round {
        return true;
    }
    let dx = (p[0] - (clip.x + clip.w * 0.5)) / (clip.w * 0.5);
    let dy = (p[1] - (clip.y + clip.h * 0.5)) / (clip.h * 0.5);
    dx * dx + dy * dy <= 1.0
}

/// The overlap of two rects (`None`: none).
#[must_use]
pub fn intersect(a: Rect, b: Rect) -> Option<Rect> {
    let (x0, y0) = (a.x.max(b.x), a.y.max(b.y));
    let (x1, y1) = ((a.x + a.w).min(b.x + b.w), (a.y + a.h).min(b.y + b.h));
    (x1 > x0 && y1 > y0).then_some(Rect { x: x0, y: y0, w: x1 - x0, h: y1 - y0 })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn close(a: [f32; 2], b: [f32; 2]) -> bool {
        (a[0] - b[0]).abs() < 1e-3 && (a[1] - b[1]).abs() < 1e-3
    }

    #[test]
    fn a_spot_goes_to_the_pane_as_the_game_sums_it() {
        let f = MapFrame {
            origin: [10.0, -4.0],
            scale: 2.0,
            across: 3.0,
            up: 4.0,
            zoom: 1.5,
            offset: [1.0, 2.0],
            mirrored: false,
        };
        let k = 3.0 * 4.0 / (2.0 * 1.5);
        let (x, z) = (7.0f32, -9.0f32);
        let game = [(x + 1.0 - 10.0) * k, (-4.0 + -(z + 2.0)) * k];
        assert!(close(f.to_pane().unwrap().apply([x, z]), game));
        let m = MapFrame { mirrored: true, ..f };
        let game = [-(x + 1.0 - 10.0) * k, game[1]];
        assert!(close(m.to_pane().unwrap().apply([x, z]), game));
        assert_eq!(MapFrame { zoom: 0.0, ..f }.to_pane(), None);
    }

    #[test]
    fn affine_composes_and_inverts() {
        let a = Affine { a: 2.0, b: 0.5, c: -1.0, d: 3.0, tx: 4.0, ty: -2.0 };
        let b = Affine { a: 0.5, b: 0.0, c: 0.0, d: -0.5, tx: 960.0, ty: 540.0 };
        let p = [3.0, -7.0];
        assert!(close(a.then(&b).apply(p), b.apply(a.apply(p))));
        let inv = a.inverse().unwrap();
        assert!(close(inv.apply(a.apply(p)), p));
        assert_eq!(Affine { a: 0.0, b: 0.0, c: 0.0, d: 1.0, tx: 0.0, ty: 0.0 }.inverse(), None);
    }

    #[test]
    fn the_canvas_fits_the_hud_centred() {
        let to = layout_to_hud([1920.0, 1080.0]);
        assert!(close(to.apply([0.0, 0.0]), [960.0, 540.0]));
        assert!(close(to.apply([1920.0, 1080.0]), [1920.0, 0.0]));
        // (an ultrawide HUD: the canvas by its height, centred across)
        let to = layout_to_hud([2580.0, 1080.0]);
        assert!(close(to.apply([-1920.0, -1080.0]), [330.0, 1080.0]));
    }

    #[test]
    fn a_pane_is_a_rect_and_clips_intersect() {
        let mut m = [0.0f32; 12];
        m[0] = 1.0;
        m[4] = 1.0;
        m[9] = 0.0;
        m[10] = 0.0;
        let r = pane_rect(&m, [400.0, 200.0], [1920.0, 1080.0]).unwrap();
        assert!(close([r.x, r.y], [860.0, 490.0]) && close([r.w, r.h], [200.0, 100.0]));
        assert_eq!(pane_rect(&m, [0.0, 10.0], [1920.0, 1080.0]), None);
        let o = intersect(r, Rect { x: 900.0, y: 0.0, w: 1000.0, h: 520.0 }).unwrap();
        assert!(close([o.x, o.y], [900.0, 490.0]) && close([o.w, o.h], [160.0, 30.0]));
        assert_eq!(intersect(r, Rect { x: 0.0, y: 0.0, w: 10.0, h: 10.0 }), None);
    }

    #[test]
    fn a_round_map_holds_its_ellipse_not_its_corners() {
        let clip = Rect { x: 100.0, y: 100.0, w: 200.0, h: 100.0 };
        assert!(inside(clip, false, [105.0, 105.0]));
        assert!(!inside(clip, true, [105.0, 105.0]), "a corner is off the ellipse");
        assert!(inside(clip, true, [200.0, 150.0]));
        assert!(inside(clip, true, [299.0, 150.0]));
        assert!(!inside(clip, false, [301.0, 150.0]));
        assert!(!inside(Rect { x: 0.0, y: 0.0, w: 0.0, h: 10.0 }, false, [0.0, 5.0]), "an empty clip holds nothing");
        assert!(!inside(clip, false, [f32::NAN, 150.0]));
    }
}
