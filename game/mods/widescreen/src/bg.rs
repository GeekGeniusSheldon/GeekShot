//! The pause menu's background in pieces (`host/hos_wide_ui.c`'s `hos_wide_ui_bg` and `hos_wide_ui_bg_draw`), with
//! Ultrawide menus at Extended: its pages are spaced wider apart, so the background is drawn as three pieces, its
//! left half the extra further left, a column at its centre over the gap between, its right half the extra further
//! right.
//!
//! A picture's draw is made in two steps: its record is packed into the frame's constants, which its drawer keeps,
//! and the drawer draws with them later (`crate::wide::PictureSite`). For the background
//! the record is packed three times here, each with a piece; the drawer keeps the left half's, and the other two are
//! drawn just before it, at its draw.

use std::f32::consts::FRAC_PI_2;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{LazyLock, Mutex};

use game_core::menus::pause_pages::{
    BackdropPage, PAGE_STRIDE, backdrop_clip_active, backdrop_page, tab_highlight_scale, tab_highlights_active,
};

use crate::wide::has_draw_picture;
use crate::wide::{PictureRecord, PictureSite, draw_picture, drawer_packed, set_drawer_packed};
use guest::GuestCtx;

use crate::names::Rule;
use crate::state::{MENUS_FAST, with_ui};
use crate::ui::Ui;
use game_core::lock;

/// The drawers split at once at most.
pub const SPLITS: usize = 8;
/// The cut, in widths from the picture's left: its centre, the Equipment page's.
const SPLIT_AT: f32 = 0.5;
// Keep each band below 2.4 layout units along the curve.
const CORNER_STEPS: usize = 23;
const HIGHLIGHT_PIECES: usize = 2 * CORNER_STEPS + 1;
const HIGHLIGHT_RADIUS: f32 = 34.0;
const HIGHLIGHT_ART_WIDTH: f32 = 540.0;
// This area retains the parchment grain and leaves out its transparent edges.
const HIGHLIGHT_ART_TOP: f32 = 0.22;
const HIGHLIGHT_ART_BOTTOM: f32 = 0.68;
const HIGHLIGHT_ART_MAX_WIDTH: f32 = 0.66;

/// One drawer's pieces.
#[derive(Debug, Clone, Copy)]
struct Split {
    drawer: u64,
    pane: u64,
    layout: u64,
    /// What the drawer keeps: the left half's pack.
    left: [u64; 3],
    /// The pieces' packs, with the drawer's own last.
    pieces: [[u64; 3]; HIGHLIGHT_PIECES],
    count: usize,
    generation: u32,
    highlight: bool,
    /// Its pieces were drawn since the pack.
    drawn: bool,
    /// Its pieces are being drawn now (their draw reaches the site again: it is left alone).
    drawing: bool,
}

const EMPTY_SPLIT: Split = Split {
    drawer: 0,
    pane: 0,
    layout: 0,
    left: [0; 3],
    pieces: [[0; 3]; HIGHLIGHT_PIECES],
    count: 0,
    generation: 0,
    highlight: false,
    drawn: false,
    drawing: false,
};
static SPLITS_NOW: Mutex<[Split; SPLITS]> = Mutex::new([EMPTY_SPLIT; SPLITS]);

thread_local! {
    // Each extra draw re-enters the picture hook on this thread. Skip both
    // lookup tables there, while leaving nested draws of other pictures alone.
    static DRAWING: std::cell::Cell<u64> = const { std::cell::Cell::new(0) };
}

pub(crate) fn drawing(drawer: u64) -> bool {
    drawer != 0 && DRAWING.get() == drawer
}

/// The pieces were told in the log once.
static TOLD: AtomicBool = AtomicBool::new(false);

fn splits() -> std::sync::MutexGuard<'static, [Split; SPLITS]> {
    lock(&SPLITS_NOW)
}

fn find(s: &[Split; SPLITS], drawer: u64) -> Option<usize> {
    s.iter().position(|x| x.drawer != 0 && x.drawer == drawer)
}

/// A slot for `drawer`: its own, else one free, stale (another generation, or its pane gone), else one whose pieces
/// were drawn already. A completed draw is kept for repeated passes until its slot is needed.
fn slot(s: &[Split; SPLITS], ui: &Ui, drawer: u64, generation: u32) -> Option<usize> {
    if let Some(i) = find(s, drawer) {
        return Some(i);
    }
    let mut completed = None;
    for (i, x) in s.iter().enumerate() {
        if x.drawer == 0 || (!x.highlight && x.generation != generation) {
            return Some(i);
        }
        if x.layout != 0 && !ui.node(x.pane).is_some_and(|n| !n.dead && n.layout == x.layout) {
            return Some(i);
        }
        if x.drawn && completed.is_none() {
            completed = Some(i);
        }
    }
    completed
}

/// UV bounds, width in layout units, and displacement on screen.
type Piece = (f32, f32, f32, f32);

fn page_pieces(o: &PictureRecord, centre: f32, page: BackdropPage, extra: f32) -> [Option<Piece>; 3] {
    let at = (page.centre - centre) / o.w + 0.5;
    let radius = PAGE_STRIDE / (2.0 * o.w);
    let (lo, hi) = ((at - radius).clamp(0.0, 1.0), (at + radius).clamp(0.0, 1.0));
    let shift = page.shift * o.m0[0] + page.shift / PAGE_STRIDE * (2.0 * extra);
    if extra == 0.0 {
        return [(hi > lo).then_some((lo, hi, (hi - lo) * o.w, shift)), None, None];
    }
    let left = hi.min(SPLIT_AT);
    let right = lo.max(SPLIT_AT);
    // Preserve Extended's centre column wherever the Equipment region moves.
    [
        (left > lo).then_some((lo, left, (left - lo) * o.w, shift - extra)),
        (lo < SPLIT_AT && hi > SPLIT_AT).then_some((SPLIT_AT, SPLIT_AT, 2.0 * extra / o.m0[0], shift - extra)),
        (hi > right).then_some((right, hi, (hi - right) * o.w, shift + extra)),
    ]
}

// Normalized corner geometry is identical across captions and frames.
#[expect(clippy::cast_precision_loss, reason = "a fixed, small number of corner bands")]
static CORNER: LazyLock<[[f32; 3]; CORNER_STEPS]> = LazyLock::new(|| {
    let step = FRAC_PI_2 / CORNER_STEPS as f32;
    std::array::from_fn(|i| {
        let angle = i as f32 * step;
        [1.0 - (angle + step * 0.5).sin(), 1.0 - angle.cos(), 1.0 - (angle + step).cos()]
    })
});

/// The Minus menu's highlight as the game tints it (its record's second colour, linear): an olive that reads as a stain on
/// the header's brown.
const OLIVE: [f32; 3] = [0.094_117_65, 0.031_372_55, 0.0];
/// The two ends of the tint that takes its place, linear: the header's brown, lighter and warmer.
const TINT: [[f32; 3]; 2] = [[0.202, 0.084, 0.024], [0.138, 0.052, 0.014]];

/// The record's two colours (red, green, blue, opacity each, from its start), the Minus menu's highlight's alone.
fn tint_highlight(record: u64) {
    let dark: [Option<f32>; 3] = std::array::from_fn(|i| game_core::mem::read::<f32>(record, 16 + 4 * i as u64));
    if !dark.iter().zip(OLIVE).all(|(c, olive)| c.is_some_and(|c| (c - olive).abs() < 0.002)) {
        return;
    }
    for (row, colour) in TINT.iter().enumerate() {
        for (i, c) in colour.iter().enumerate() {
            let _ = game_core::mem::write::<f32>(record, (16 * row + 4 * i) as u64, *c);
        }
    }
}

/// The button's silhouette is independent of the original texture's shape.
fn highlight_slices(o: &PictureRecord) -> [[f32; 4]; HIGHLIGHT_PIECES] {
    let radius = HIGHLIGHT_RADIUS.min(o.w * 0.5).min(o.h * 0.3);
    let inner_top = radius / o.h;
    let mut parts = [[0.0, inner_top, 1.0, 1.0 - inner_top]; HIGHLIGHT_PIECES];
    // Equal angles keep the steps fine near the nearly horizontal ends of the curves.
    for (i, &[x, y, z]) in CORNER.iter().enumerate() {
        let inset = radius * x / o.w;
        let start = y * inner_top;
        let end = z * inner_top;
        parts[i] = [inset, start, 1.0 - inset, end];
        parts[HIGHLIGHT_PIECES - 1 - i] = [inset, 1.0 - end, 1.0 - inset, 1.0 - start];
    }
    parts
}

/// A band with no pixel centres contributes nothing. Adjacent bands that cover
/// the same columns can share a draw because the UV map is continuous.
fn compact_slices(o: &PictureRecord, [sx, sy]: [f32; 2], parts: &mut [[f32; 4]; HIGHLIGHT_PIECES]) -> usize {
    if o.m0[1] != 0.0 || o.m1[0] != 0.0 || o.m1[1] <= 0.0 || ![sx, sy].iter().all(|v| v.is_finite() && *v > 0.0) {
        return parts.len();
    }
    // The target has even dimensions and the native world origin is its centre.
    let x = |u: f32| ((o.t[0] + (u - 0.5) * o.w * o.m0[0]) * sx - 0.5).ceil();
    let y = |v: f32| (((v - 0.5) * o.h * o.m1[1] - o.t[1]) * sy - 0.5).ceil();
    let mut previous = None;
    let mut count = 0;
    let mut start = 0.0;
    for i in 0..parts.len() {
        let [left, top, right, bottom] = parts[i];
        if y(top) == y(bottom) {
            continue;
        }
        let columns = [x(left), x(right)];
        if previous == Some(columns) {
            parts[count - 1][3] = bottom;
        } else {
            parts[count] = [left, start, right, bottom];
            count += 1;
            previous = Some(columns);
        }
        start = bottom;
    }
    if count == 0 {
        return parts.len();
    }
    parts[count - 1][3] = 1.0;
    count
}

/// Use a continuous two-dimensional sample so every band keeps the grain.
fn highlight_sample([left, top, right, bottom]: [f32; 4], width: f32) -> [f32; 4] {
    let grain_width = (width / HIGHLIGHT_ART_WIDTH).min(HIGHLIGHT_ART_MAX_WIDTH);
    let u = |x: f32| 0.5 + (x - 0.5) * grain_width;
    let v = |y: f32| HIGHLIGHT_ART_TOP + (HIGHLIGHT_ART_BOTTOM - HIGHLIGHT_ART_TOP) * y;
    [u(left), v(top), u(right), v(bottom)]
}

/// The stock paper extends past both edges of the canvas. On a narrow picture
/// those edges are inside the render target, so the usual viewport no longer
/// trims them. Cut the geometry and texture together, leaving the layout alone.
fn paper_rows(y: f32, height: f32, half: f32) -> Option<[f32; 2]> {
    let span = height.abs();
    if y.abs() + 0.5 * span <= half || span == 0.0 || !span.is_finite() || !y.is_finite() {
        return None;
    }
    let centre = if height < 0.0 { -y } else { y };
    let top = (0.5 + (centre - half) / span).max(0.0);
    let bottom = (0.5 + (centre + half) / span).min(1.0);
    (top < bottom).then_some([top, bottom])
}

fn trim_pause_paper(g: &mut GuestCtx<'_>, site: &PictureSite, half: f32) {
    let Some((y, height)) = PictureRecord::vertical_span(site.record) else { return };
    let Some([top, bottom]) = paper_rows(y, height, half) else { return };
    let Some(o) = PictureRecord::read(site.record).filter(|o| o.m0[1] == 0.0) else { return };
    let bounds = [0.0, top, 1.0, bottom];
    o.write_region(site.record, bounds, bounds, o.w, 0.0);
    if let Ok(Some(pack)) = site.pack(g) {
        PictureSite::set_packed_regs(g, pack);
    }
}

/// At `ui.pictureConstants`, after a picture's record was packed, before the drawer keeps what it returned.
pub(crate) fn constants(g: &mut GuestCtx<'_>) {
    let half = crate::screen::scope().pause_half_height();
    let other_pieces = MENUS_FAST.load(Ordering::Acquire) || backdrop_clip_active();
    let highlights = tab_highlights_active();
    if !other_pieces && !highlights && half.is_none() {
        return;
    }
    let site = PictureSite::of(g);
    if let Some(half) = half {
        trim_pause_paper(g, &site, half);
    }
    let pixels = tab_highlight_scale(site.pane.0);
    let highlight = pixels.is_some();
    if !other_pieces && !highlight {
        return;
    }
    let clipped = backdrop_page(site.pane.0);
    // (how far the pages are apart: the background's only, spaced as a page)
    let (e, layout, generation) = with_ui(|ui| {
        let n = if ui.shape.menus { ui.node(site.pane.0) } else { None };
        let e = n.filter(|n| n.class.rule == Rule::Split && n.space > 0.0).map_or(0.0, |_| ui.shape.mex);
        (e, n.map_or(0, |n| n.layout), ui.menu_generation)
    });
    let drop_own = || {
        let mut s = splits();
        if let Some(i) = find(&s, site.drawer) {
            s[i].drawer = 0;
        }
    };
    if e <= 0.0 && clipped.is_none() && !highlight {
        drop_own();
        return;
    }
    // (no slot free: the background drawn whole, as the game packed it)
    // (the locks in one order everywhere: the splits', then the planner's)
    let free = {
        let s = splits();
        with_ui(|ui| slot(&s, ui, site.drawer, generation)).is_some()
    };
    if !free {
        return;
    }
    let Some(o) = PictureRecord::read(site.record).filter(|o| o.w > 1.0 && o.h > 1.0 && o.m0[0] > 1e-3) else {
        drop_own();
        return;
    };
    let pieces = if highlight {
        [None; 3]
    } else if let Some((centre, page)) = clipped {
        page_pieces(&o, centre, page, e)
    } else {
        let half = o.w * SPLIT_AT;
        let gap = 2.0 * e / o.m0[0];
        [Some((SPLIT_AT, 1.0, o.w - half, e)), Some((SPLIT_AT, SPLIT_AT, gap, -e)), Some((0.0, SPLIT_AT, half, -e))]
    };
    let mut made = [[0u64; 3]; HIGHLIGHT_PIECES];
    let mut count = 0;
    let mut pack = |g: &mut GuestCtx<'_>| match site.pack(g) {
        Ok(Some(p)) => {
            made[count] = p;
            count += 1;
            true
        }
        _ => false,
    };
    if let Some(scale) = pixels {
        tint_highlight(site.record);
        let mut parts = highlight_slices(&o);
        let n = compact_slices(&o, scale, &mut parts);
        for &bounds in &parts[..n] {
            o.write_region(site.record, bounds, highlight_sample(bounds, o.w), (bounds[2] - bounds[0]) * o.w, 0.0);
            if !pack(g) {
                drop_own();
                return;
            }
        }
    } else {
        for (t0, t1, wide, d) in pieces.into_iter().flatten() {
            o.write_piece(site.record, t0, t1, wide, d);
            if !pack(g) {
                drop_own();
                return;
            }
        }
    }
    if count == 0 {
        drop_own();
        return;
    }
    // Leave the primary piece's output on the native pack's stack.
    let primary = made[count - 1];
    {
        let mut s = splits();
        let Some(i) = with_ui(|ui| slot(&s, ui, site.drawer, generation)) else { return };
        s[i] = Split {
            drawer: site.drawer,
            pane: site.pane.0,
            layout,
            left: primary,
            pieces: made,
            count,
            generation,
            highlight,
            drawn: false,
            drawing: false,
        };
    }
    // (the drawer keeps the left half's)
    PictureSite::set_packed_regs(g, primary);
    if e > 0.0 && clipped.is_none() && !TOLD.swap(true, Ordering::Relaxed) {
        crate::log::say(format!(
            "wide ui: the pause menu's background drawn in three pieces, {:.0} units apart",
            2.0 * e
        ));
    }
}

/// At `ui.pictureDraw`, the start of a picture's draw (the drawer x0, what it draws with x1): the pieces before the
/// drawer's own.
pub(crate) fn draw(g: &mut GuestCtx<'_>) {
    let clipping = backdrop_clip_active();
    let highlights = tab_highlights_active();
    if !MENUS_FAST.load(Ordering::Acquire) && !clipping && !highlights {
        return;
    }
    let (drawer, with) = crate::wide::draw_site(g);
    let (pieces, count) = {
        let mut s = splits();
        let Some(i) = find(&s, drawer) else { return };
        let current = if s[i].highlight { highlights } else { with_ui(|ui| s[i].generation == ui.menu_generation) };
        if !current || s[i].drawing {
            return;
        }
        // (the drawer can have been let go and made again at the same address)
        if drawer_packed(drawer) != Some(s[i].left) {
            s[i].drawer = 0;
            return;
        }
        if !has_draw_picture() {
            return;
        }
        s[i].drawing = true;
        (s[i].pieces, s[i].count)
    };
    let previous = DRAWING.replace(drawer);
    for &packed in &pieces[..count - 1] {
        if set_drawer_packed(drawer, packed) {
            let _ = draw_picture(g, drawer, with);
        }
    }
    // Restore once for the game's own final draw, including after a failed piece.
    set_drawer_packed(drawer, pieces[count - 1]);
    DRAWING.set(previous);
    let mut s = splits();
    if let Some(i) = find(&s, drawer) {
        s[i].drawing = false;
        s[i].drawn = true;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pause_paper_ends_at_the_fitted_canvas_without_stretching_the_texture() {
        for fit in [1.0, 0.9, 0.84375] {
            let rows = |y, h| paper_rows(y * fit, h * fit, 1080.0 * fit);
            for y in [0.0, -10.0, 10.0] {
                let [top, bottom] = rows(y, 2200.0).unwrap();
                assert!((top * 2200.0 - (20.0 + y)).abs() < 0.001);
                assert!((bottom * 2200.0 - (2180.0 + y)).abs() < 0.001);
            }
            assert_eq!(rows(0.0, 2160.0), None);
            assert_eq!(rows(980.0, 30.0), None);
            // A shorter layer can also end below the bottom edge, in either texture orientation.
            let [top, bottom] = rows(-900.0, 400.0).unwrap();
            assert!(top.abs() < 0.001 && (bottom - 0.95).abs() < 0.001);
            let [top, bottom] = rows(-900.0, -400.0).unwrap();
            assert!((top - 0.05).abs() < 0.001 && (bottom - 1.0).abs() < 0.001);
        }
    }

    #[test]
    fn pause_highlight_compaction_preserves_the_native_pixel_spans() {
        for width in [138.0, 240.0, 608.0] {
            for scale in [0.25, 1.0 / 3.0, 0.5, 2.0 / 3.0, 1.0, 1.5] {
                for shift in [0.0, 0.125, 0.5, 0.95] {
                    let art = PictureRecord {
                        w: width,
                        h: 140.0,
                        m0: [1.0, 0.0, 0.0],
                        m1: [0.0, 1.0, 0.0],
                        t: [-127.0 + shift, 913.0 - shift, 0.0],
                        ..PictureRecord::default()
                    };
                    let spans = |parts: &[[f32; 4]]| {
                        let col = |u: f32| ((art.t[0] + (u - 0.5) * art.w) * scale - 0.5).ceil();
                        let mut rows = Vec::new();
                        for &[l, top, r, bottom] in parts {
                            let y = |v: f32| ((v - 0.5) * art.h - art.t[1]) * scale;
                            let mut pixel = (y(top) - 0.5).ceil() + 0.5;
                            while pixel < y(bottom) {
                                rows.push((pixel, col(l), col(r)));
                                pixel += 1.0;
                            }
                        }
                        rows
                    };
                    let mut parts = highlight_slices(&art);
                    let before = spans(&parts);
                    let count = compact_slices(&art, [scale; 2], &mut parts);
                    let after = &parts[..count];
                    assert_eq!(spans(after), before);
                    assert!(after.windows(2).all(|s| s[0][3] == s[1][1]));
                    if scale <= 0.5 {
                        assert!(count <= 26, "{count} draws");
                    }
                }
            }
        }
    }

    #[test]
    fn pause_highlight_preserves_all_bands_for_rotated_art() {
        let art =
            PictureRecord { w: 200.0, h: 140.0, m0: [1.0, 0.2, 0.0], m1: [0.0, 1.0, 0.0], ..PictureRecord::default() };
        let mut parts = highlight_slices(&art);
        assert_eq!(compact_slices(&art, [0.5; 2], &mut parts), HIGHLIGHT_PIECES);
        assert_eq!(parts, highlight_slices(&art));
    }

    #[test]
    fn tab_highlights_share_a_rounded_shape_and_sample_one_continuous_gradient() {
        let art = PictureRecord { w: 240.0, h: 140.0, ..PictureRecord::default() };
        let slices = highlight_slices(&art);
        assert_eq!(slices[0][1], 0.0);
        assert_eq!(slices[HIGHLIGHT_PIECES - 1][3], 1.0);
        let sample = |bounds| highlight_sample(bounds, art.w);
        assert!((sample(slices[0])[1] - HIGHLIGHT_ART_TOP).abs() < 1e-6);
        assert!((sample(slices[HIGHLIGHT_PIECES - 1])[3] - HIGHLIGHT_ART_BOTTOM).abs() < 1e-6);
        assert_eq!(slices[CORNER_STEPS][0], 0.0);
        assert!((slices[CORNER_STEPS][1] * art.h - HIGHLIGHT_RADIUS).abs() < 1e-6);
        assert_eq!(slices[CORNER_STEPS][2], 1.0);
        for i in 0..CORNER_STEPS {
            let top = slices[i];
            let bottom = slices[HIGHLIGHT_PIECES - 1 - i];
            assert!(top[0] > slices[i + 1][0]);
            assert!((top[0] - slices[i + 1][0]) * art.w < 2.4);
            assert!((top[3] - top[1]) * art.h < 2.4);
            assert_eq!(top[2], 1.0 - top[0]);
            let [left, _, right, _] = sample(top);
            assert!(left < right && (left + right - 1.0).abs() < 1e-6, "retain a centered patch of grain");
            assert_eq!(bottom[1], 1.0 - top[3]);
            assert!((top[3] - slices[i + 1][1]).abs() < 1e-6);
            assert!((sample(top)[3] - sample(slices[i + 1])[1]).abs() < 1e-6);
        }
    }

    #[test]
    fn the_backdrop_uses_only_the_page_on_screen_through_a_jump() {
        let art = PictureRecord { w: 9200.0, m0: [1.0, 0.0, 0.0], ..PictureRecord::default() };
        let departure = BackdropPage { centre: 2.0 * PAGE_STRIDE, shift: -PAGE_STRIDE };
        let arrival = BackdropPage { centre: 0.0, shift: 0.0 };
        let [Some(items), None, None] = page_pieces(&art, PAGE_STRIDE, departure, 0.0) else {
            panic!("expected only the departing artwork");
        };
        let [Some(collection), None, None] = page_pieces(&art, PAGE_STRIDE, arrival, 0.0) else {
            panic!("expected only the arriving artwork");
        };
        assert!(items.0 > 0.5 && collection.1 < 0.5, "neither phase uses Equipment's centre artwork");
        assert_eq!(items.3, -PAGE_STRIDE);
        assert_eq!(collection.3, 0.0);
    }

    #[test]
    fn a_slot_is_the_drawers_own_else_a_free_one_else_a_drawn_one() {
        let ui = Ui::new();
        let mut s = [EMPTY_SPLIT; SPLITS];
        assert_eq!(slot(&s, &ui, 0x10, 0), Some(0), "a free one");
        s[3] = Split { drawer: 0x10, ..EMPTY_SPLIT };
        assert_eq!(slot(&s, &ui, 0x10, 0), Some(3), "its own");
        for (i, x) in s.iter_mut().enumerate() {
            *x = Split { drawer: 0x100 + i as u64, generation: 1, ..EMPTY_SPLIT };
        }
        assert_eq!(slot(&s, &ui, 0x10, 0), Some(0), "another generation's: stale");
        assert_eq!(slot(&s, &ui, 0x10, 1), None, "preserve packed pieces without a widescreen node until drawn");
        s[2].drawn = true;
        assert_eq!(slot(&s, &ui, 0x10, 1), Some(2), "reuse a completed draw");
        s[0].layout = 1;
        assert_eq!(slot(&s, &ui, 0x10, 1), Some(0), "the absent tracked pane is stale");
    }
}
