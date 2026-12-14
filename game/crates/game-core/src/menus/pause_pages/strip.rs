//! Layout and scrolling in the native tab pane's local units. The same cells drive drawing and hit testing.

use core::ops::Range;

/// Width and centre of the stock caption area (between the two shoulder prompts).
pub(super) const STOCK_WIDTH: f32 = 1835.0;
const CENTRE: f32 = 0.5;
const END_MARGIN: f32 = 0.10;
const PROMPT_OFFSET: [f32; 2] = [73.0, 72.0];
const PROMPT_OUTSET: f32 = 110.0;
const SHOULDER_ROOM: f32 = PROMPT_OFFSET[0] + PROMPT_OUTSET;
// The stock pause HUD's ten hearts per row, from its canvas edge through the outline and a small gap.
const HEALTH_ROOM: f32 = 735.0;
const MIN_PREVIEW_WIDTH: f32 = 18.0;
const LABEL_PADDING: f32 = 40.0;
const TAB_GAP: f32 = 16.0;
/// The inset from a caption to the midpoint between neighbouring highlights.
const HIGHLIGHT_PADDING: f32 = LABEL_PADDING + TAB_GAP * 0.5;
// Keep even a one-letter caption easy to click. At the game's widest supported ratio, 64 caption panes cover the strip.
const MIN_TAB_WIDTH: f32 = 144.0;

#[derive(Clone, Copy)]
pub(super) struct Cell {
    before: f32,
    after: f32,
}

impl Cell {
    pub(super) const fn new(before: f32, after: f32) -> Self {
        Self { before, after }
    }

    pub(super) fn caption(text: f32, available: f32) -> Self {
        let half = (text + 2.0 * HIGHLIGHT_PADDING).clamp(MIN_TAB_WIDTH, available) * 0.5;
        Self::new(half, half)
    }

    fn width(self) -> f32 {
        self.before + self.after
    }
}

#[derive(Clone, Copy, PartialEq)]
pub(super) struct Space {
    width: f32,
    left_limit: f32,
}

impl Space {
    /// Reserve the pause hearts and both shoulder prompts inside the visible header.
    pub(super) fn from_pane(visible: f32) -> Self {
        let width = visible * (1.0 - 2.0 * END_MARGIN) - 2.0 * SHOULDER_ROOM;
        let capacity = MIN_TAB_WIDTH * crate::pause_buttons::layout::TAB_NAMES.len() as f32;
        Self { width: width.clamp(MIN_TAB_WIDTH, capacity), left_limit: -visible * 0.5 + HEALTH_ROOM + SHOULDER_ROOM }
    }

    pub(super) const fn centered(width: f32) -> Self {
        Self { width, left_limit: f32::NEG_INFINITY }
    }

    fn bounds(self, width: f32) -> Range<f32> {
        let right = CENTRE + width * 0.5;
        (right - width).max(self.left_limit.min(right - MIN_TAB_WIDTH))..right
    }

    pub(super) fn tab_width(self) -> f32 {
        let area = self.bounds(self.width);
        area.end - area.start
    }
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub(super) enum Hit {
    Left,
    Tab(usize),
    Right,
}

pub(super) struct Placed {
    pub(super) x: f32,
    bounds: Range<f32>,
    highlight: Range<f32>,
}

impl Placed {
    pub(super) fn highlight_width(&self, ink_offset: f32, ink_width: Option<f32>) -> f32 {
        let centre = self.x + ink_offset;
        let half_cell = (centre - self.bounds.start).min(self.bounds.end - centre).max(0.0);
        let room = self.highlight.end - self.highlight.start;
        let padding = room - self.label_room();
        let wanted = ink_width.map_or(room, |width| width + padding);
        wanted.min(room).min(2.0 * half_cell)
    }

    pub(super) fn label_room(&self) -> f32 {
        self.bounds.end - self.bounds.start - TAB_GAP - 2.0 * LABEL_PADDING
    }
}

/// The text of a tab whose native caption pane would cross a viewport edge.
pub(super) struct Clipped {
    pub(super) index: usize,
    pub(super) text: Range<f32>,
    pub(super) visible: Range<f32>,
}

pub(super) struct View {
    pub(super) first: usize,
    pub(super) anchor: usize,
    area: Range<f32>,
    overflow: bool,
    centre_neighbours: [usize; 2],
    last: usize,
    pub(super) tabs: Vec<Placed>,
    pub(super) clipped: [Option<Clipped>; 2],
}

impl View {
    pub(super) fn new(cells: &[Cell], space: Space, anchor: usize) -> Self {
        let full: f32 = cells.iter().map(|c| c.width()).sum();
        let widest = cells.iter().map(|c| c.width()).fold(0.0, f32::max);
        let mut area = space.bounds(space.width.max(widest));
        let width = (area.end - area.start).min(full);
        let overflow = full > width;
        if !overflow {
            let start = (CENTRE - width * 0.5).max(area.start);
            area = start..start + width;
        }
        let last = cells.len().saturating_sub(1);
        let anchor = anchor.min(last);
        let (alignment, offset) = if overflow {
            let cell = cells[anchor];
            // Leave room for the whole selected caption when a wide cell reaches the heart margin.
            let left = area.start + cell.before;
            let right = (area.end - cell.after).max(left);
            let alignment = CENTRE.clamp(left, right);
            let centre = cells[..anchor].iter().map(|c| c.width()).sum::<f32>() + cell.before;
            (alignment, (area.start + centre - alignment).clamp(0.0, full - width))
        } else {
            (CENTRE, 0.0)
        };
        let mut centre_neighbours = [0, last];
        let mut x = area.start - offset;
        let mut first = 0;
        let mut tabs: Vec<Placed> = Vec::new();
        let mut clipped = [None, None];
        for (index, &cell) in cells.iter().enumerate() {
            let start = x;
            x += cell.width();
            let centre = start + cell.before;
            if centre <= alignment + 0.01 {
                centre_neighbours[0] = index;
            }
            if centre >= alignment - 0.01 {
                centre_neighbours[1] = centre_neighbours[1].min(index);
            }
            if x <= area.start {
                continue;
            }
            if start >= area.end {
                break;
            }
            if start < area.start - 0.01 || x > area.end + 0.01 {
                let text = start + HIGHLIGHT_PADDING..x - HIGHLIGHT_PADDING;
                let visible = text.start.max(area.start)..text.end.min(area.end);
                if visible.end - visible.start >= MIN_PREVIEW_WIDTH {
                    let edge = usize::from(start >= area.start - 0.01);
                    clipped[edge] = Some(Clipped { index, text, visible });
                }
                continue;
            }

            // Share the gap at each neighbour. Keep the outside edges clear of the shoulder prompts.
            let gap = TAB_GAP * 0.5;
            let left = if let Some(previous) = tabs.last_mut() {
                previous.highlight.end = start;
                start
            } else {
                first = index;
                start + gap
            };
            tabs.push(Placed { x: centre, bounds: start..x, highlight: left..x - gap });
        }
        Self { first, anchor, area, overflow, centre_neighbours, last, tabs, clipped }
    }

    pub(super) fn overflow(&self) -> bool {
        self.overflow
    }

    /// Move to the next tab from the current alignment point, including at the clamped ends.
    pub(super) fn scroll_anchor(&self, pending_anchor: usize, steps: isize) -> usize {
        let start = if pending_anchor != self.anchor || steps == 0 {
            pending_anchor
        } else {
            self.centre_neighbours[usize::from(steps < 0)]
        };
        start.saturating_add_signed(steps).min(self.last)
    }

    pub(super) fn prompt_x(&self) -> [f32; 2] {
        [self.area.start - PROMPT_OFFSET[0], self.area.end + PROMPT_OFFSET[1]]
    }

    pub(super) fn over_tabs(&self, x: f32, y: f32) -> bool {
        (crate::layout::menus::TAB_BAR_FROM_Y..=1080.0).contains(&y) && self.area.contains(&x)
    }

    pub(super) fn hit(&self, x: f32, y: f32) -> Option<Hit> {
        if !(crate::layout::menus::TAB_BAR_FROM_Y..=1080.0).contains(&y) {
            return None;
        }
        let [left, right] = self.prompt_x();
        if (left - PROMPT_OUTSET..self.area.start).contains(&x) {
            return Some(Hit::Left);
        }
        if (self.area.end..=right + PROMPT_OUTSET).contains(&x) {
            return Some(Hit::Right);
        }
        self.tabs.iter().position(|tab| tab.bounds.contains(&x)).map(|i| Hit::Tab(self.first + i)).or_else(|| {
            self.clipped.iter().flatten().find(|tab| tab.visible.contains(&x)).map(|tab| Hit::Tab(tab.index))
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const CELL: Cell = Cell::new(230.0, 230.0);

    #[test]
    fn scrolling_centres_the_active_tab_and_leaves_the_prompts_pinned() {
        let mut cells = [CELL; 12];
        cells[5] = Cell::caption(520.0, 1600.0);
        let space = Space::centered(1600.0);
        let start = View::new(&cells, space, 0);
        let view = View::new(&cells, space, 5);
        let end = View::new(&cells, space, cells.len() - 1);
        assert!(view.overflow());
        let selected = &view.tabs[5 - view.first];
        assert!((selected.x - CENTRE).abs() < 0.01);
        assert_eq!(view.hit(selected.x, 1000.0), Some(Hit::Tab(5)));
        assert_eq!(start.tabs[0].bounds.start, view.area.start);
        assert_eq!(end.tabs.last().unwrap().bounds.end, view.area.end);
        assert_eq!(start.prompt_x(), view.prompt_x());
        assert_eq!(end.prompt_x(), view.prompt_x());
        assert_eq!(view.hit(view.prompt_x()[0], 1000.0), Some(Hit::Left));
        assert_eq!(view.hit(view.prompt_x()[1], 1000.0), Some(Hit::Right));
        assert_eq!(view.scroll_anchor(5, -1), 4);
        assert_eq!(view.scroll_anchor(5, 1), 6);
        assert_eq!(start.scroll_anchor(0, 1), 2);
    }

    #[test]
    fn a_narrow_resize_and_selection_keep_the_active_tab_in_view() {
        let cells = [CELL; 40];
        let width = Space::from_pane(2880.0);
        let view = View::new(&cells, width, 39);
        assert_eq!(view.first, 37);
        assert_eq!(view.hit(view.tabs[2].x, 1000.0), Some(Hit::Tab(39)));
        let back = View::new(&cells, width, 0);
        assert_eq!(back.first, 0);
        assert_eq!(back.hit(back.tabs[0].x, 1000.0), Some(Hit::Tab(0)));

        let tiny = View::new(&cells, Space::centered(200.0), 17);
        assert_eq!(tiny.tabs.len(), 1);
        assert_eq!(tiny.hit(tiny.tabs[0].x, 1000.0), Some(Hit::Tab(17)));
    }

    #[test]
    fn captions_and_highlights_fit_their_text_without_scrolling_when_there_is_room() {
        let width = Space::from_pane(3840.0);
        let cells = [295.0, 313.0, 159.0, 202.0, 119.0].map(|text| Cell::caption(text, width.tab_width()));
        let view = View::new(&cells, width, 4);
        assert_eq!(view.first, 0);
        assert!(!view.overflow());
        assert_eq!(view.tabs.len(), 5);
        assert_eq!(view.tabs[1].label_room(), 313.0);
        assert_eq!(view.tabs[1].highlight_width(0.0, None), 409.0);
        assert_eq!(view.tabs[1].highlight_width(2.0, None), 405.0);
        assert_eq!(view.tabs[1].highlight_width(2.0, Some(281.0)), 377.0);
        assert_eq!(view.tabs[4].highlight_width(0.0, None), 207.0);
        for (i, pair) in view.tabs.windows(2).enumerate() {
            let edge = pair[0].highlight.end;
            assert_eq!(edge, pair[1].highlight.start);
            assert_eq!(view.hit(edge - 1.0, 1000.0), Some(Hit::Tab(i)));
            assert_eq!(view.hit(edge, 1000.0), Some(Hit::Tab(i + 1)));
        }
        assert_eq!(view.hit(view.tabs[4].x, 1000.0), Some(Hit::Tab(4)));
    }

    #[test]
    fn the_viewport_keeps_both_end_margins_free_at_each_pane_width() {
        for canvas in [2880.0, 3840.0, 5184.0] {
            let space = Space::from_pane(canvas);
            let cells = vec![Cell::caption(320.0, space.tab_width()); 20];
            let view = View::new(&cells, space, 6);
            assert!(view.overflow());
            assert!(view.area.start - SHOULDER_ROOM >= CENTRE - canvas * 0.4 - 0.01);
            assert!(view.area.end + SHOULDER_ROOM <= CENTRE + canvas * 0.4 + 0.01);
        }
        let max = Space::from_pane(20000.0);
        assert_eq!(max.tab_width() / MIN_TAB_WIDTH, crate::pause_buttons::layout::TAB_NAMES.len() as f32);
    }

    #[test]
    fn full_hearts_keep_the_left_prompt_clear_and_leave_the_right_prompt_in_place() {
        let space = Space::from_pane(3840.0);
        let cells = [CELL; 12];
        let packed = View::new(&cells, space, 0);
        let original = View::new(&cells, Space::centered(space.width), 0);
        assert!(packed.area.start - SHOULDER_ROOM >= -1920.0 + 735.0);
        assert_eq!(packed.prompt_x()[1], original.prompt_x()[1]);
        assert!(packed.prompt_x()[0] > original.prompt_x()[0]);

        let extended = View::new(&cells, Space::from_pane(5184.0), 0);
        let heart_edge = -2592.0 + HEALTH_ROOM;
        assert!((extended.area.start - SHOULDER_ROOM - heart_edge).abs() < 0.01);

        let selected = View::new(&cells, space, 5);
        assert!(f32::midpoint(selected.area.start, selected.area.end) > CENTRE);
        assert!((selected.tabs[5 - selected.first].x - CENTRE).abs() < 0.01);
        assert_eq!(selected.prompt_x(), packed.prompt_x());
        assert_eq!(selected.scroll_anchor(5, -1), 4);
        assert_eq!(selected.scroll_anchor(5, 1), 6);

        let mut cells = cells;
        cells[5] = Cell::caption(space.tab_width(), space.tab_width());
        let wide = View::new(&cells, space, 5);
        assert_eq!(wide.first, 5);
        assert_eq!(wide.tabs.len(), 1);
        assert!((wide.tabs[0].bounds.start - wide.area.start).abs() < 0.01);
        assert!((wide.tabs[0].bounds.end - wide.area.end).abs() < 0.01);
    }

    #[test]
    fn partial_captions_keep_their_word_positions_and_are_clickable_on_both_edges() {
        let cells = [CELL; 12];
        let space = Space::centered(1600.0);
        let view = View::new(&cells, space, 5);
        let left = view.clipped[0].as_ref().unwrap();
        let right = view.clipped[1].as_ref().unwrap();
        assert_eq!([left.index, right.index], [3, 7]);
        assert_eq!(left.visible, view.area.start..left.text.end);
        assert_eq!(right.visible, right.text.start..view.area.end);
        assert!(left.text.start < left.visible.start);
        assert!(right.text.end > right.visible.end);
        for tab in [left, right] {
            let x = (tab.visible.start + tab.visible.end) * 0.5;
            assert_eq!(view.hit(x, 1000.0), Some(Hit::Tab(tab.index)));
        }
        assert!(View::new(&cells, space, 0).clipped[0].is_none());
        assert!(View::new(&cells, space, cells.len() - 1).clipped[1].is_none());
    }
}
