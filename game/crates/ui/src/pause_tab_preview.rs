//! Noninteractive pause margins and captions clipped at the edges of the expanded pause strip.

use crate::atlas::Atlas;
use crate::draw::{DrawList, Quad, Texture, quad};
use crate::text::{self, Fonts, TextFont, TextStyle};

/// A partially visible tab in target pixels.
#[derive(Clone, Debug, PartialEq)]
pub struct Spec {
    /// Caption from the game's current locale or the page registry.
    pub label: String,
    /// Where the full word would fit before clipping.
    pub text_edges: [f32; 2],
    /// The visible part of the word.
    pub clip_edges: [f32; 2],
    /// Fade toward the left shoulder prompt when set, or toward the right prompt otherwise.
    pub fade_left: bool,
    /// Center of the animated caption's visible letters.
    pub center: f32,
    /// The native caption's font size.
    pub size: f32,
    /// Inherited opacity of the pause header.
    pub alpha: f32,
}

/// Artwork painted with the pause header, below floating windows.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Overlay {
    /// Clipped left and right captions.
    pub previews: [Option<Spec>; 2],
    margins: Option<[[f32; 4]; 2]>,
}

impl Overlay {
    /// Cover only the rows outside the fitted canvas. Preserve partially covered
    /// edge pixels when the window scales the picture to an odd height.
    pub fn set_margins(&mut self, [left, top, right, bottom]: [f32; 4], height: f32) {
        self.margins = Some([[left, 0.0, right, top.floor()], [left, bottom.ceil(), right, height]]);
    }

    fn paint_margins(&self, list: &mut DrawList) {
        let Some(margins) = self.margins else { return };
        for rect in margins {
            if rect[3] > rect[1] {
                list.quad(
                    Quad { kind: quad::SHAPE, rect, color: [0.0, 0.0, 0.0, 1.0], ..Quad::default() },
                    Texture::None,
                );
            }
        }
    }
}

pub(crate) fn paint(overlay: &Overlay, fonts: &mut Fonts, atlas: &mut Atlas) -> DrawList {
    let mut list = DrawList::new();
    overlay.paint_margins(&mut list);
    for spec in overlay.previews.iter().flatten() {
        let [left, right] = spec.clip_edges;
        let [text_left, text_right] = spec.text_edges;
        fonts.set_density(1.0);
        let style = TextStyle {
            size: spec.size,
            weight: 700.0,
            font: TextFont::Game,
            wrap: false,
            max_lines: Some(1),
            ..TextStyle::default()
        };
        let mut layout = text::layout(fonts, &spec.label, &style, 1.0);
        layout.break_lines(None);
        let width = layout.size().0;
        if width <= 0.0 {
            continue;
        }
        let scale_x = ((text_right - text_left) / width).min(1.0);
        let origin = f32::midpoint(text_left, text_right) - width * scale_x * 0.5;
        let clip = list.clip(0, [left, spec.center - spec.size, right, spec.center + spec.size], [0.0; 4]);
        let color = crate::style::rgba8(255, 253, 227, 255).map(|c| c * spec.alpha);
        let first = list.quads.len();
        // (laid out at the origin unclipped, then moved to its place and clipped there: a quad wholly outside its clip
        //  where it is painted is not drawn (DrawList::quad))
        text::paint(&layout, [0.0, 0.0], width, color, 0, atlas, &mut list);
        let quads = &mut list.quads[first..];
        let top = quads.iter().map(|q| q.rect[1]).fold(f32::INFINITY, f32::min);
        let bottom = quads.iter().map(|q| q.rect[3]).fold(f32::NEG_INFINITY, f32::max);
        let shift = spec.center - f32::midpoint(top, bottom);
        let [opaque, clear] = if spec.fade_left { [right, left] } else { [left, right] };
        for quad in quads {
            quad.rect[0] = origin + quad.rect[0] * scale_x;
            quad.rect[2] = origin + quad.rect[2] * scale_x;
            quad.rect[1] += shift;
            quad.rect[3] += shift;
            quad.border = [opaque, 0.0, clear, 0.0];
            quad.clip = clip;
        }
    }
    list
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pause_margins_clear_only_the_space_outside_the_fitted_menu() {
        let mut overlay = Overlay::default();
        let mut list = DrawList::new();
        overlay.paint_margins(&mut list);
        assert!(list.quads.is_empty());
        overlay.set_margins([760.0, 180.0, 2680.0, 1260.0], 1440.0);
        overlay.paint_margins(&mut list);
        assert_eq!(list.quads.len(), 2);
        assert_eq!(list.quads[0].rect, [760.0, 0.0, 2680.0, 180.0]);
        assert_eq!(list.quads[1].rect, [760.0, 1260.0, 2680.0, 1440.0]);
        overlay.set_margins([0.0, 112.5, 1200.0, 787.5], 900.0);
        overlay.paint_margins(&mut list);
        assert_eq!(list.quads[2].rect[3], 112.0);
        assert_eq!(list.quads[3].rect[1], 788.0);
    }

    /// A caption at the right shoulder, far from where its glyphs are laid out before they are moved there: drawn, and
    /// clipped to its visible part.
    #[test]
    fn a_caption_far_right_and_low_is_drawn_in_its_clip() {
        let spec = Spec {
            label: "Graphics".into(),
            text_edges: [2200.0, 2400.0],
            clip_edges: [2200.0, 2300.0],
            fade_left: false,
            center: 900.0,
            size: 24.0,
            alpha: 1.0,
        };
        let overlay = Overlay { previews: [None, Some(spec)], margins: None };
        let (mut fonts, mut atlas) = (Fonts::new(), Atlas::new());
        let list = paint(&overlay, &mut fonts, &mut atlas);
        assert!(!list.quads.is_empty(), "its glyphs drawn");
        for q in &list.quads {
            assert!(q.clip != 0 && q.rect[0] >= 2190.0 && (q.rect[1] - 900.0).abs() < 40.0, "{q:?}");
        }
    }
}
