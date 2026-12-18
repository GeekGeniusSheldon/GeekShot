//! The pause body background, shared by every registered page.

use crate::draw::{self, DrawList, Quad, Texture, quad};
use crate::style::rgba8;

#[derive(Clone, Copy, PartialEq)]
pub(crate) struct PauseBody {
    pub(crate) rect: [f32; 4],
    pub(crate) viewport: [f32; 4],
    /// Where a page mounted `underFrame` paints ([`crate::core::Host::pause_paint`]).
    pub(crate) paint: [f32; 4],
    pub(crate) density: f32,
    pub(crate) display: u64,
    pub(crate) input_page: Option<u64>,
}

impl PauseBody {
    pub(crate) fn inner(self, scale: f32) -> [f32; 4] {
        // Keep the content and its hit targets inset by the same amount at every scale.
        draw::inset(self.rect, [3.0 * scale * self.density; 4])
    }

    pub(crate) fn paint(self, alpha: f32) -> DrawList {
        let mut list = DrawList::new();
        if alpha > 0.0 {
            list.quad(
                Quad {
                    rect: self.rect,
                    kind: quad::SHAPE,
                    color: rgba8(16, 14, 13, 102).map(|c| c * alpha),
                    ..Quad::default()
                },
                Texture::None,
            );
        }
        list
    }
}
