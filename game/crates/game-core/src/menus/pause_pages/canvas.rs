//! A projection shared by the pause template and the native mouse hit boxes.

use std::sync::atomic::{AtomicU64, Ordering};

use super::PAGE_STRIDE;
use crate::{layout::menus as at, mem};

const ASPECT_16_9: f32 = 16.0 / 9.0;
const WIDTH: f32 = 3840.0;
const HEIGHT: f32 = 2160.0;
const HALF_WIDTH: f32 = WIDTH * 0.5;
pub(super) const HALF_HEIGHT: f32 = HEIGHT * 0.5;
static PROJECTION: AtomicU64 = AtomicU64::new(0);

/// The projection applied to the pause screens by Widescreen, or 1 for an unmodified axis.
pub fn set_menu_projection([x, y]: [f32; 2]) {
    PROJECTION.store(u64::from(x.to_bits()) | (u64::from(y.to_bits()) << 32), Ordering::Relaxed);
}

pub(super) fn menu_projection() -> [f32; 2] {
    let bits = PROJECTION.load(Ordering::Relaxed);
    #[allow(clippy::cast_possible_truncation, reason = "a pair of f32 bit patterns")]
    let projection = [f32::from_bits(bits as u32), f32::from_bits((bits >> 32) as u32)];
    projection.map(|scale| if scale.is_finite() && scale > 0.0 { scale } else { 1.0 })
}

/// The pause overlay can retain its original projection across HUD changes. Its panes
/// are in world units, while the hosted UI and mouse use the current menu canvas.
#[derive(Clone, Copy)]
pub(super) struct OverlayProjection {
    pub(super) x: f32,
    pub(super) y: f32,
    /// Half the visible picture width in overlay world units.
    pub(super) half_width: f32,
}

impl OverlayProjection {
    pub(super) fn current(screen: u64) -> Option<Self> {
        Self::read(screen, menu_projection())
    }

    pub(super) fn read(screen: u64, canvas: [f32; 2]) -> Option<Self> {
        let matrix = screen.checked_add(at::SCREEN_PROJECTION)?;
        let mx = mem::read::<f32>(matrix, 0)?;
        let my = mem::read::<f32>(matrix, 5 * 4)?;
        let x = mx * HALF_WIDTH / canvas[0];
        let y = my * HALF_HEIGHT / canvas[1];
        let half_width = mx.recip();
        [x, y, half_width].into_iter().all(|s| s.is_finite() && s > 0.0).then_some(Self { x, y, half_width })
    }

    /// Return a canvas pointer to the overlay's world coordinates.
    pub(super) fn point(self, x: f32, y: f32) -> [f32; 2] {
        [x / self.x, y / self.y]
    }

    /// Scale of a native picture before the completed frame is fitted to the window.
    #[expect(clippy::cast_precision_loss, reason = "render target dimensions are small")]
    pub(super) fn pixels(self) -> [f32; 2] {
        let (w, h) = match host_sys::info::wide_out() {
            (0, _) | (_, 0) => host_sys::features::output_size(),
            out => out,
        };
        let [kx, ky] = menu_projection();
        [self.x * kx * w as f32 / WIDTH, self.y * ky * h as f32 / HEIGHT]
    }
}

fn picture_aspect() -> f32 {
    let (w, h) = host_sys::info::wide_out();
    if w == 0 || h == 0 {
        return ASPECT_16_9;
    }
    #[expect(clippy::cast_precision_loss, reason = "picture dimensions are small")]
    let aspect = w as f32 / h as f32;
    aspect
}

/// Width seen by the native carousel, independent of the window's black bars.
/// A centered menu still needs to park its other pages outside the full picture.
pub(super) fn view_width() -> f32 {
    WIDTH.max(picture_aspect() * HEIGHT)
}

/// Extended adds the extra width to each page once. The native gap between
/// adjacent pages is fixed, even when the pages themselves are wider.
pub(super) fn page_stride(extra: f32) -> f32 {
    PAGE_STRIDE + 2.0 * extra
}

/// The picture fitted into the current target, and how its pause canvas maps to it.
#[derive(Clone, Copy)]
pub struct Canvas {
    center: [f32; 2],
    scale: [f32; 2],
    size: [f32; 2],
    stride: f32,
}

impl Canvas {
    /// Match the renderer's aspect fit for the current client, including letterbox and pillarbox space.
    #[must_use]
    pub fn current(w: f32, h: f32) -> Self {
        Self::new(w, h, picture_aspect(), menu_projection(), crate::menus::tab_spread())
    }

    fn new(w: f32, h: f32, aspect: f32, projection: [f32; 2], spread: f32) -> Self {
        let (width, height) = if w > h * aspect { ((h * aspect).round(), h) } else { (w, (w / aspect).round()) };
        let [kx, ky] = projection;
        // Fit once. Wider menus add horizontal space, never a second scale for
        // the body, its controls or the gap the carousel crosses between pages.
        let unit = (width / WIDTH).min(height / HEIGHT);
        let extra = HALF_WIDTH * (spread - 1.0);
        Self {
            center: [((w - width) * 0.5).floor() + width * 0.5, ((h - height) * 0.5).floor() + height * 0.5],
            scale: [width * kx / WIDTH, height * ky / HEIGHT],
            size: [(width * kx * spread).min(width), HEIGHT * unit],
            stride: page_stride(extra) * unit,
        }
    }

    /// Horizontal travel in target pixels for the current fraction of a page turn.
    #[must_use]
    pub fn slide(self, fraction: f32) -> f32 {
        self.stride * fraction
    }

    /// Target pixels per UI unit on the fitted 1080-high reference layout.
    #[must_use]
    pub fn widget_scale(self) -> f32 {
        self.size[1] / 1080.0
    }

    /// The area available for the center pane in target pixels.
    #[must_use]
    pub fn bounds(self) -> [f32; 4] {
        let [x, y] = self.center;
        let [w, h] = self.size;
        [x - w * 0.5, y - h * 0.5, x + w * 0.5, y + h * 0.5]
    }

    /// Target pixel column of a native canvas coordinate.
    #[must_use]
    pub fn x(self, x: f32) -> f32 {
        self.center[0] + x * self.scale[0]
    }

    /// Target pixel row of a native canvas coordinate, whose Y axis points up.
    #[must_use]
    pub fn y(self, y: f32) -> f32 {
        self.center[1] - y * self.scale[1]
    }

    /// Size in pixels along the native canvas's vertical axis.
    #[must_use]
    pub fn vertical(self, size: f32) -> f32 {
        size * self.scale[1]
    }

    /// Convert a cursor's target pixels to the game's native coordinates.
    #[must_use]
    pub fn point(self, x: f32, y: f32) -> [f32; 2] {
        [(x - self.center[0]) / self.scale[0], (self.center[1] - y) / self.scale[1]]
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pause_slide_and_widget_scale_follow_the_same_fitted_picture() {
        for (w, h, aspect, scale) in [
            (1200.0, 900.0, 4.0 / 3.0, 0.625),
            (1440.0, 900.0, 16.0 / 10.0, 0.75),
            (1920.0, 1080.0, 4.0 / 3.0, 0.75),
            (1200.0, 900.0, 21.0 / 9.0, 514.0 / 1080.0),
            (3440.0, 1440.0, 3440.0 / 1440.0, 1440.0 / 1080.0),
        ] {
            let wide = (aspect / ASPECT_16_9).max(1.0);
            for spread in [1.0, wide] {
                let canvas = Canvas::new(w, h, aspect, [1.0 / wide, 1.0], spread);
                assert!((canvas.widget_scale() - scale).abs() < 1e-5);
                let native_distance = 4280.0 + 3840.0 * (spread - 1.0);
                for fraction in [-0.5, -0.25, 0.0, 0.25, 0.5] {
                    let travel = fraction * native_distance * scale * 0.5;
                    assert!((canvas.slide(fraction) - travel).abs() < 0.001);
                }
            }
        }
    }

    #[test]
    fn narrow_pictures_fit_the_pause_body_to_the_menu_independently_of_hud_scale() {
        // The HUD and the pause menu can use different scales in the same picture.
        for (width, inset, hud_scale) in [(1200.0, 112.5, 8.0 / 9.0), (1440.0, 45.0, 1.0)] {
            let aspect = width / 900.0;
            let fit = aspect / ASPECT_16_9;
            for scale in [hud_scale, fit] {
                let canvas = Canvas::new(width, 900.0, aspect, [scale / fit, scale], 1.0);
                let [left, top, right, bottom] = canvas.bounds();
                assert_eq!([left, right], [0.0, width]);
                assert!((top - inset).abs() < 0.001, "top {top}, expected {inset}");
                assert!((bottom - (900.0 - inset)).abs() < 0.001);
                // Native coordinates already include the menu root's scale.
                let header_y = HEIGHT * 0.5 * fit / scale;
                assert!((canvas.y(header_y) - top).abs() < 0.001);
                assert!((canvas.point(left, top)[1] - header_y).abs() < 0.001);
            }
        }
    }

    #[test]
    fn a_wide_picture_keeps_the_same_pause_canvas_after_the_window_is_resized() {
        let aspect = 3440.0 / 1440.0;
        let projection = [ASPECT_16_9 / aspect, 1.0];
        let full = Canvas::new(3440.0, 1440.0, aspect, projection, 1.0);
        assert_eq!(full.bounds(), [440.0, 0.0, 3000.0, 1440.0]);
        for (w, h) in [(960.0, 540.0), (3424.0, 1360.0)] {
            let window = Canvas::new(w, h, aspect, projection, 1.0);
            let [l, t, r, b] = window.bounds();
            assert!(((r - l) / (b - t) - ASPECT_16_9).abs() < 0.005);
            assert!(t > 0.0 || l > 0.0);
            let [x, y] = window.point(window.x(720.0), window.y(950.0));
            assert!((x - 720.0).abs() < 0.01 && (y - 950.0).abs() < 0.01);
        }
        let extended = Canvas::new(3440.0, 1440.0, aspect, projection, aspect / ASPECT_16_9);
        assert_eq!(extended.bounds(), [0.0, 0.0, 3440.0, 1440.0]);
    }
}
