//! The native Back prompt and the guide metrics shared by registered pages.

use std::sync::Mutex;

use crate::call::{self, Caller, GameCallError};
use crate::layout::menus as at;
use crate::locations::Location;
use crate::mem::{self, Field};
use crate::menus::{guide_binding, lock, note_guide, pane_rect};

use super::{
    canvas::OverlayProjection,
    panes::{DIRTY_RECT, NATIVE_HEIGHT, NATIVE_SCALE_Y, NATIVE_WIDTH, PaneTable, move_x, resize},
    registered,
};

const STATE: Field<u32> = Field::new(0x354);
const SYSTEM: u32 = 8;
const NATIVE_GUIDES: u64 = 5;
const BACK: (u32, u32) = (2, 0);
const ROW_HEIGHT: f32 = 120.0;
const ENTRY_GAP: f32 = 90.0;
// Match the hit area of a hosted action.
const BUTTON_HEIGHT: f32 = ROW_HEIGHT * 0.88;
// The native size setter (f_8154b260) also invalidates the window's frame
// pieces. Updating the pane's rectangle alone leaves the old corners in place.
const SUPPORTED_DIRTY: Field<u32> = Field::new(4);
const WINDOW_SIZE_DIRTY: u32 = 0x1_ac80;
// Transparent margin at each end of the guide artwork's vertical axis.
const EDGE: f32 = 16.0;

/// The Back button and native guide styling in the current pause canvas.
pub struct FooterChrome {
    /// Left and right edges of Back, including the padding around the native prompt.
    pub back: [f32; 2],
    /// Horizontal bounds of the native background before adding the other prompts.
    pub background: Option<[f32; 2]>,
    /// Original spacing between the native guide boxes.
    pub entry_gap: f32,
    /// Center of the row containing Back.
    pub center_y: f32,
    /// Vertical step between rows.
    pub row_height: f32,
    /// Back's caption metrics for the shared prompts.
    pub label: GuideText,
    /// The original gamepad or keyboard icon's metrics.
    pub icon: GuideText,
    /// Gap between the end of the label and the start of the icon.
    pub gap: f32,
}

/// A native guide textbox's font size, baseline and color.
pub struct GuideText {
    /// Font size in native units.
    pub size: f32,
    /// Baseline distance below the row center, in native units.
    pub baseline: f32,
    /// The original textbox's color, as straight RGBA.
    pub color: [f32; 4],
}

impl GuideText {
    fn scaled(self, scale: f32) -> Self {
        Self { size: self.size * scale, baseline: self.baseline * scale, ..self }
    }

    fn read(pane: u64, center_y: f32) -> Option<Self> {
        let area = pane_rect(pane)?;
        let text = mem::read_ptr(mem::read_ptr(pane, 8)?, 8)?;
        let scale = at::OVERLAY_WORLD_SCALE_Y.read(pane)?;
        // TextBox's em size, ascender, and first vertex color.
        let size = mem::read::<f32>(text, 0x188)? * scale;
        let baseline = center_y - area.y1 + mem::read::<f32>(text, 0xb4)? * scale;
        let color = crate::menus::peek_f32s::<4>(text + 0x1d4)?;
        ((1.0..512.0).contains(&size) && baseline.is_finite() && color.iter().all(|c| (0.0..=1.0).contains(c)))
            .then_some(Self { size, baseline, color })
    }
}

/// Back remains a native guide. Read its current pose even when the overlay survives a resize.
struct Back {
    edges: [f32; 2],
    center_y: f32,
    scale: [f32; 2],
}

impl Back {
    fn read(guide: u64) -> Option<Self> {
        if at::OVERLAY_VISIBILITY.read(guide)? & 1 == 0 {
            return None;
        }
        let area = pane_rect(guide)?;
        let sx = at::OVERLAY_WORLD_SCALE_X.read(guide)?;
        let sy = at::OVERLAY_WORLD_SCALE_Y.read(guide)?;
        let pad = (ENTRY_GAP / 3.0) * sx;
        let edges = [area.x0 - pad, area.x1 + pad];
        let center_y = f32::midpoint(area.y0, area.y1);
        (sx.is_finite() && sy.is_finite() && center_y.is_finite() && edges.into_iter().all(f32::is_finite))
            .then_some(Self { edges, center_y, scale: [sx, sy] })
    }

    fn hit(&self, projection: OverlayProjection, x: f32, y: f32) -> bool {
        let [x, y] = projection.point(x, y);
        (self.edges[0]..self.edges[1]).contains(&x) && (y - self.center_y).abs() <= BUTTON_HEIGHT * self.scale[1] * 0.5
    }
}

// The bottom-right guide windows have a stretchable middle but fixed-height
// end pieces. Resize across, then scale the complete artwork for extra rows.
struct Window {
    pane: u64,
    dirty: u32,
    visible_height: f32,
    stock: [f32; 3],
    applied: [f32; 3],
}

impl Window {
    fn read(pane: u64) -> Option<Self> {
        let stock = [NATIVE_WIDTH.read(pane)?, NATIVE_SCALE_Y.read(pane)?, at::OVERLAY_LOCAL_Y.read(pane)?];
        let visible_height = NATIVE_HEIGHT.read(pane)? - 2.0 * EDGE;
        let dirty = DIRTY_RECT | at::OVERLAY_DIRTY_TRANSFORM | (SUPPORTED_DIRTY.read(pane)? & WINDOW_SIZE_DIRTY);
        (stock.into_iter().all(f32::is_finite) && stock[0] > 0.0 && stock[1] > 0.0 && visible_height > 0.0)
            .then_some(Self { pane, dirty, visible_height, stock, applied: stock })
    }

    fn fit(&mut self, [width, height]: [f32; 2]) {
        let scale = height / self.visible_height;
        // Keep the bottom of the visible artwork fixed as its transparent margin grows.
        let extra = [width, scale, -EDGE * scale];
        for (i, field) in [NATIVE_WIDTH, NATIVE_SCALE_Y, at::OVERLAY_LOCAL_Y].into_iter().enumerate() {
            let Some(current) = field.read(self.pane).filter(|n| n.is_finite()) else { continue };
            // Rebinding a key or switching pages can rewrite the game's own size.
            if current != self.applied[i] {
                self.stock[i] = current;
            }
            self.applied[i] = self.stock[i] + extra[i];
            if self.applied[i] != current {
                let dirty = if i == 0 { self.dirty } else { at::OVERLAY_DIRTY_TRANSFORM };
                resize(self.pane, field, self.applied[i], dirty);
            }
        }
    }
}

struct Layout {
    table: u64,
    panes: u64,
    guide: u64,
    parent: Option<u64>,
    original_x: Option<f32>,
    text_panes: Option<[u64; 2]>,
    backgrounds: Option<[Window; 2]>,
    display: u64,
    extra: [f32; 2],
}

fn overlay_table(screen: u64) -> Option<u64> {
    at::SCREEN_LAYOUT.read_ptr(screen).and_then(|layout| at::OVERLAY_TABLE.read_ptr(layout))
}

impl Layout {
    fn bind(screen: u64) -> Option<Self> {
        let table = overlay_table(screen)?;
        let layout = PaneTable::read(table, "MenuOverlay_00")?;
        let guide = layout.pane("Pa_Guide_00")?;
        let text_panes = (|| {
            let layout = PaneTable::read(mem::read_ptr(guide, 8)? + 0xa8, "PaGuideKey_00")?;
            Some([layout.pane("T_Guide_00")?, layout.pane("T_Icon_00")?])
        })();
        let backgrounds =
            (|| Some([Window::read(layout.pane("W_GuideBg_00")?)?, Window::read(layout.pane("W_GuideBg_01")?)?]))();
        let parent = layout.parent("Pa_Guide_00");
        Some(Self {
            table,
            panes: layout.panes,
            guide,
            parent,
            original_x: None,
            text_panes,
            backgrounds,
            display: 0,
            extra: [0.0; 2],
        })
    }

    fn matches(&self, screen: u64) -> bool {
        overlay_table(screen) == Some(self.table) && at::OVERLAY_PANES.read_ptr(self.table) == Some(self.panes)
    }

    fn restore(mut self, screen: u64) {
        if self.matches(screen) {
            if let Some(x) = self.original_x {
                move_x(self.guide, x);
            }
            if let Some(windows) = &mut self.backgrounds {
                for window in windows {
                    window.fit([0.0; 2]);
                }
            }
        }
    }

    // On a narrow picture a live HUD change can grow the guide beyond the overlay.
    // Move the guide itself so its native text, icon and hit area still travel together.
    fn fit_back(&mut self, projection: OverlayProjection, back: &Back) {
        let Some(parent) = self.parent else { return };
        let Some(sx) = at::OVERLAY_WORLD_SCALE_X.read(parent).filter(|s| s.is_finite() && *s > 0.0) else { return };
        let Some(current) = at::OVERLAY_LOCAL_X.read(self.guide) else { return };
        let stock = self.original_x.unwrap_or(current);
        let margin = ENTRY_GAP / 3.0 * back.scale[0];
        let right = back.edges[1] + (stock - current) * sx;
        let overflow = (right + margin - projection.half_width).max(0.0);
        let x = stock - overflow / sx;
        if x.is_finite() && (current - x).abs() > 0.01 && move_x(self.guide, x) {
            self.original_x = (overflow > 0.0).then_some(stock);
        }
    }

    fn back_shift(&self) -> f32 {
        self.original_x.and_then(|x| Some(x - at::OVERLAY_LOCAL_X.read(self.guide)?)).unwrap_or(0.0)
    }

    fn update(&mut self, screen: u64, display: u64) {
        if self.display != display {
            self.display = display;
            self.extra = [0.0; 2];
        }
        let live = OverlayProjection::current(screen).zip(Back::read(self.guide));
        if let Some((projection, back)) = &live {
            self.fit_back(*projection, back);
        }
        let extra = [self.extra[0] + self.back_shift(), self.extra[1]];
        if let Some(windows) = &mut self.backgrounds {
            for window in windows {
                window.fit(extra);
            }
        }
    }

    fn chrome(&self, projection: OverlayProjection) -> Option<FooterChrome> {
        let back = Back::read(self.guide)?;
        let [sx, sy] = back.scale;
        let text = |index: usize, size, baseline| {
            self.text_panes
                .and_then(|panes| GuideText::read(panes[index], back.center_y))
                .unwrap_or_else(|| GuideText { size, baseline, color: [1.0; 4] }.scaled(sy))
                .scaled(projection.y)
        };
        let gap = self
            .text_panes
            .and_then(|[label, icon]| pane_rect(label).zip(pane_rect(icon)))
            .map_or(7.0 * sx, |(label, icon)| (icon.x0 - label.x1).max(0.0));
        Some(FooterChrome {
            back: back.edges.map(|x| x * projection.x),
            background: self.backgrounds.as_ref().and_then(|[window, _]| {
                let right = at::OVERLAY_WORLD_X.read(window.pane)?;
                let scale = at::OVERLAY_WORLD_SCALE_X.read(window.pane)?;
                let left = right - (window.stock[0] + self.back_shift()) * scale;
                (left.is_finite() && left < right).then_some([left * projection.x, right * projection.x])
            }),
            entry_gap: ENTRY_GAP * sx * projection.x,
            center_y: back.center_y * projection.y,
            row_height: ROW_HEIGHT * sy * projection.y,
            label: text(0, 48.0, 20.0),
            icon: text(1, 102.0, 26.6),
            gap: gap * projection.x,
        })
    }
}

struct Row {
    screen: u64,
    /// The game's guides to give back: none when the game showed Back alone.
    stock: Vec<(u32, u32)>,
    /// The overlay's page they were read on: they go back only on it.
    page: Option<u32>,
    layout: Option<Layout>,
    /// The Minus menu's panel's row.
    panel: bool,
}

static ROW: Mutex<Option<Row>> = Mutex::new(None);

/// Whether this build can keep the native Back guide on a registered page.
#[must_use]
pub fn footer_available() -> bool {
    registered::pages_available()
        && game_sites::placed("menu.pauseGuideSet")
        && [Location::saves_pauseGuides, Location::saves_pauseGuide].into_iter().all(|loc| loc.addr() != 0)
}

/// Whether the footer owns the pause overlay's guides. Stock extensions leave this row to its page.
#[must_use]
pub fn footer_replaced(screen: u64) -> bool {
    lock(&ROW).as_ref().is_some_and(|row| row.screen == screen)
}

/// Read the live native guide even when Back is the only button.
pub fn footer_chrome() -> Option<FooterChrome> {
    let row = lock(&ROW);
    let row = row.as_ref()?;
    let layout = row.layout.as_ref().filter(|layout| layout.matches(row.screen))?;
    layout.chrome(OverlayProjection::current(row.screen)?)
}

/// The UI measures the current group in native prompt gaps and row heights.
/// Only the game thread resizes panes, and only for the matching picture.
pub fn set_footer_extent(display: u64, gaps: f32, rows: f32) {
    if let Some(layout) = lock(&ROW).as_mut().and_then(|r| r.layout.as_mut())
        && display != 0
        && layout.display == display
    {
        layout.extra = [gaps * ENTRY_GAP, rows * ROW_HEIGHT];
    }
}

/// A custom page replaces the stock click area, including its fixed-position fallback.
/// Leave the stock handler in control when there is no replacement.
pub(in crate::menus) fn back_hit(x: f32, y: f32) -> Option<bool> {
    let row = lock(&ROW);
    let row = row.as_ref()?;
    let layout = row.layout.as_ref().filter(|layout| layout.matches(row.screen))?;
    let projection = OverlayProjection::current(row.screen)?;
    Some(
        mem::read::<f32>(layout.guide, at::GUIDE_PANE_ALPHA)? > 0.5
            && Back::read(layout.guide).is_some_and(|back| back.hit(projection, x, y)),
    )
}

pub(in crate::menus) fn gone(screen: u64) {
    let _ = lock(&ROW).take_if(|row| row.screen == screen);
}

fn fill_guide(c: &mut impl Caller, screen: u64, index: usize, (key, label): (u32, u32)) -> Result<(), GameCallError> {
    call::at(c, Location::saves_pauseGuide, &[screen, index as u64, u64::from(key), u64::from(label)])?;
    note_guide(screen, index as u32, key, label);
    Ok(())
}

fn shown_guides(screen: u64) -> Option<u64> {
    let panes = mem::read_ptr(screen, at::PAUSE_OVERLAY_GUIDES.1)?;
    Some(
        (0..NATIVE_GUIDES)
            .filter(|&i| {
                mem::read_ptr(panes, i * 8)
                    .and_then(|pane| at::OVERLAY_VISIBILITY.read(pane))
                    .is_some_and(|flags| flags & 1 != 0)
            })
            .fold(0, |shown, i| shown | 1 << i),
    )
}

fn matches_back_guide(screen: u64) -> bool {
    guide_binding(screen, 0) == Some(BACK) && shown_guides(screen) == Some(1)
}

/// The guides a Map shows under the panel's page, Back among them: none to give back when it is alone, else all of them
/// (a dungeon's map's World Map, the overworld's Move and Zoom opened from it).
fn panel_stock(screen: u64) -> Option<Vec<(u32, u32)>> {
    if matches_back_guide(screen) {
        return Some(Vec::new());
    }
    let shown = shown_guides(screen)?;
    if shown == 0 || shown & (shown + 1) != 0 {
        return None;
    }
    let stock = (0..shown.count_ones()).map(|i| guide_binding(screen, i)).collect::<Option<Vec<_>>>()?;
    stock.iter().any(|&(key, _)| key == BACK.0).then_some(stock)
}

fn show(c: &mut impl Caller, screen: u64) -> Result<(), GameCallError> {
    call::at(c, Location::saves_pauseGuides, &[screen, 1])?;
    fill_guide(c, screen, 0, BACK)
}

fn restore(c: &mut impl Caller, screen: u64, stock: &[(u32, u32)]) -> Result<(), GameCallError> {
    call::at(c, Location::saves_pauseGuides, &[screen, stock.len() as u64])?;
    for (index, &binding) in stock.iter().enumerate() {
        fill_guide(c, screen, index, binding)?;
    }
    Ok(())
}

pub(in crate::menus) fn update(c: &mut impl Caller, screen: u64) {
    // (the Minus menu's panel's mod page, over its Map: Back alone, the page's actions beside it; the Map's other
    // guides come back with it)
    let native = STATE.read(screen);
    if registered::panel_page_shown()
        && registered::panel_map(native)
        && let Some(stock) = panel_stock(screen)
    {
        let more = !stock.is_empty();
        // (Back alone not set: the game's guides as they were, as for the pause menu's row)
        if more && show(c, screen).is_err() {
            let _ = restore(c, screen, &stock);
            return;
        }
        let display = registered::displayed_page();
        let mut row = lock(&ROW);
        // (the pause menu's row, left as that menu closed: its layout put back before this one takes its place)
        if let Some(old) = row.take_if(|old| old.screen != screen || !old.panel)
            && old.screen == screen
            && let Some(layout) = old.layout
        {
            layout.restore(screen);
        }
        let current =
            row.get_or_insert_with(|| Row { screen, stock: Vec::new(), page: native, layout: None, panel: true });
        // (the guides read on another Map, the menu closed over the page and opened again elsewhere: not this one's)
        if more || current.page != native {
            current.stock = stock;
            current.page = native;
        }
        if current.layout.as_ref().is_none_or(|layout| !layout.matches(screen)) {
            current.layout = Layout::bind(screen);
        }
        if let Some(layout) = &mut current.layout {
            layout.update(screen, display);
        }
        return;
    }
    // (the panel's row once its page has gone: its layout put back, and the Map's guides if the page took them)
    let old = lock(&ROW).take_if(|row| row.panel);
    if let Some(old) = old {
        if let Some(layout) = old.layout {
            layout.restore(old.screen);
        }
        if !old.stock.is_empty() && old.screen == screen && native == old.page {
            let _ = restore(c, screen, &old.stock);
        }
    }
    if native != Some(SYSTEM) {
        if let Some(old) = lock(&ROW).take_if(|row| row.screen == screen)
            && let Some(layout) = old.layout
        {
            layout.restore(screen);
        }
        return;
    }
    let custom = registered::custom_controls_active();
    let display = registered::displayed_page();
    let hosted = display != 0;
    let mut row = lock(&ROW);
    if row.as_ref().is_some_and(|old| old.screen != screen) {
        *row = None;
    }
    if !custom {
        let old = row.take();
        drop(row);
        if let Some(old) = old {
            if let Some(layout) = old.layout {
                layout.restore(screen);
            }
            let _ = restore(c, screen, &old.stock);
        }
        return;
    }
    let mut refresh = !matches_back_guide(screen);
    if row.is_none() {
        let Some(first) = guide_binding(screen, 0) else { return };
        let Some(back) = guide_binding(screen, 1) else { return };
        *row = Some(Row { screen, stock: vec![first, back], page: native, layout: None, panel: false });
        refresh = true;
    }
    let current = row.as_mut().expect("the native footer is owned");
    if !hosted && let Some(layout) = current.layout.take() {
        layout.restore(screen);
        refresh = true;
    }
    if refresh {
        let stock = current.stock.clone();
        drop(row);
        if show(c, screen).is_err() {
            if let Some(old) = lock(&ROW).take_if(|row| row.screen == screen)
                && let Some(layout) = old.layout
            {
                layout.restore(screen);
            }
            let _ = restore(c, screen, &stock);
            return;
        }
        row = lock(&ROW);
    }
    if hosted && let Some(current) = row.as_mut().filter(|row| row.screen == screen) {
        if current.layout.as_ref().is_none_or(|layout| !layout.matches(screen)) {
            current.layout = Layout::bind(screen);
        }
        if let Some(layout) = &mut current.layout {
            layout.update(screen, display);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::fake;

    /// A caller that records each call's arguments: the guides' count (two) and a guide's fill (four); with `fail`, the
    /// fill of Back as the first guide fails.
    #[derive(Default)]
    struct Guides(Vec<Vec<u64>>, bool);

    impl Caller for Guides {
        fn call_with(
            &mut self,
            _: guest::GameFn,
            _: guest::CallOpts,
            args: &[u64],
        ) -> Result<host_sys::call::CallResult, guest::CallError> {
            self.0.push(args.to_vec());
            if self.1 && args[1..] == [0, u64::from(BACK.0), u64::from(BACK.1)] {
                return Err(guest::CallError::Refused(0));
            }
            Ok(host_sys::call::CallResult::default())
        }

        fn stack_pointer(&self) -> Option<u64> {
            None
        }
    }

    #[test]
    fn a_mod_page_over_a_dungeons_map_shows_back_alone_and_gives_that_map_its_guides_back() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        const COUNT: u64 = 0x7100_0000;
        const FILL: u64 = 0x7100_0100;
        const WORLD_MAP: (u32, u32) = (4, 7);
        let screen = 0x8463_0000;
        let slots = screen + 0x400;
        let panes = screen + 0x700;
        fake::reset();
        crate::locations::fake::reset();
        fake::map(screen, 0x1000);
        fake::add_function(COUNT, |_| host_sys::call::CallResult::default());
        fake::add_function(FILL, |_| host_sys::call::CallResult::default());
        crate::locations::fake::set(Location::saves_pauseGuides, COUNT);
        crate::locations::fake::set(Location::saves_pauseGuide, FILL);
        fake::write_u64(screen + at::PAUSE_OVERLAY_GUIDES.1, slots);
        let shown = |guides: u64| {
            for i in 0..NATIVE_GUIDES {
                let pane = panes + i * at::OVERLAY_PANE_SIZE;
                fake::write_u64(slots + i * 8, pane);
                fake::write_u32(pane + at::OVERLAY_VISIBILITY.offset(), u32::from(i < guides));
            }
        };
        let on_map = |page: u32| {
            fake::write_u32(screen + STATE.offset(), page);
            registered::panel_update(Some(page), host_sys::time::now_ns());
        };
        // (the page, the panel and the row left as they were, the test passed or not)
        struct Gone;
        impl Drop for Gone {
            fn drop(&mut self) {
                registered::remove_page(149);
                registered::panel_update(None, host_sys::time::now_ns());
                let _ = registered::take_cue();
                let _ = lock(&ROW).take();
                crate::locations::fake::reset();
                fake::reset();
            }
        }
        let _gone = Gone;
        let _ = lock(&ROW).take();
        // (a dungeon's map: World Map and Back)
        on_map(17);
        shown(2);
        note_guide(screen, 0, WORLD_MAP.0, WORLD_MAP.1);
        note_guide(screen, 1, BACK.0, BACK.1);
        assert!(registered::add_page(149, "test", "page", "Page", 100.0, registered::PagePlacement::AfterMap));
        registered::panel_row_ready(true);
        registered::panel_click(Some(149));
        // (Back alone not set: the map's guides put back as they were)
        let mut c = Guides(Vec::new(), true);
        update(&mut c, screen);
        assert_eq!(
            c.0,
            [vec![screen, 1], vec![screen, 0, 2, 0], vec![screen, 2], vec![screen, 0, 4, 7], vec![screen, 1, 2, 0]],
            "a failed Back gives the guides back"
        );
        let mut c = Guides::default();
        update(&mut c, screen);
        assert_eq!(c.0, [vec![screen, 1], vec![screen, 0, 2, 0]], "the page shows Back alone");
        shown(1);
        c.0.clear();
        update(&mut c, screen);
        assert!(c.0.is_empty(), "once");
        registered::panel_click(None);
        update(&mut c, screen);
        assert_eq!(
            c.0,
            [vec![screen, 2], vec![screen, 0, 4, 7], vec![screen, 1, 2, 0]],
            "leaving it gives the map its guides back"
        );
        // (the page again, then the overworld's map under it with Back alone, as when the menu closed over the page
        // opens again there)
        shown(2);
        registered::panel_click(Some(149));
        update(&mut c, screen);
        shown(1);
        on_map(3);
        c.0.clear();
        update(&mut c, screen);
        registered::panel_click(None);
        update(&mut c, screen);
        assert!(c.0.is_empty(), "the dungeon map's guides stay off the overworld's: {:?}", c.0);
        // (the page again over the dungeon's map, then the pause menu's Items (5) with no page shown, as with Plus)
        on_map(17);
        shown(2);
        note_guide(screen, 0, WORLD_MAP.0, WORLD_MAP.1);
        note_guide(screen, 1, BACK.0, BACK.1);
        registered::panel_click(Some(149));
        update(&mut c, screen);
        shown(1);
        on_map(5);
        c.0.clear();
        update(&mut c, screen);
        assert!(c.0.is_empty(), "nor on the pause menu's: {:?}", c.0);
    }

    #[test]
    fn back_and_its_click_area_follow_the_guide_across_live_hud_changes() {
        const SCREEN: u64 = 0x8462_0000;
        const GUIDE: u64 = SCREEN + 0x500;
        let layout = Layout {
            table: 0,
            panes: 0,
            guide: GUIDE,
            parent: None,
            original_x: None,
            text_panes: None,
            backgrounds: None,
            display: 0,
            extra: [0.0; 2],
        };
        fake::reset();
        fake::map(SCREEN, 0x1000);
        let matrix = SCREEN + at::SCREEN_PROJECTION;
        fake::write_u32(matrix, (1.0_f32 / 1620.0).to_bits());
        fake::write_u32(matrix + 20, (1.0_f32 / 1215.0).to_bits());
        fake::write_u32(GUIDE + at::OVERLAY_VISIBILITY.offset(), 1);
        for (i, v) in [-100.0_f32, -60.0, 200.0, 120.0].into_iter().enumerate() {
            fake::write_u32(GUIDE + at::BOX_RECT + 4 * i as u64, v.to_bits());
        }
        // The 4:3 projection on this live overlay remains unchanged while the HUD changes
        // both the current pause canvas and the native guide scale.
        for (scale, canvas, factor) in
            [(0.84375_f32, [32.0 / 27.0, 8.0 / 9.0], 0.84375), (1.0, [1.0, 0.75], 32.0 / 27.0)]
        {
            fake::write_u32(GUIDE + at::OVERLAY_WORLD_SCALE_X.offset(), scale.to_bits());
            fake::write_u32(GUIDE + at::OVERLAY_WORLD_SCALE_Y.offset(), scale.to_bits());
            fake::write_u32(GUIDE + at::OVERLAY_WORLD_X.offset(), (1400.0 * scale).to_bits());
            fake::write_u32(GUIDE + at::OVERLAY_WORLD_Y.offset(), (-1000.0 * scale).to_bits());
            let projection = OverlayProjection::read(SCREEN, canvas).unwrap();
            let chrome = layout.chrome(projection).unwrap();
            let back = Back::read(GUIDE).unwrap();
            for (actual, native) in [
                (chrome.back[0], 1270.0),
                (chrome.back[1], 1530.0),
                (chrome.center_y, -1000.0),
                (chrome.row_height, 120.0),
                (chrome.entry_gap, 90.0),
                (chrome.gap, 7.0),
                (chrome.label.size, 48.0),
                (chrome.icon.size, 102.0),
            ] {
                assert!((actual - native * factor).abs() < 0.001);
            }
            let [left, right] = chrome.back;
            let y = chrome.center_y;
            assert!(back.hit(projection, left + 1.0, y));
            assert!(back.hit(projection, right - 1.0, y));
            assert!(!back.hit(projection, left - 1.0, y));
            assert!(!back.hit(projection, right + 1.0, y));
            assert!(back.hit(projection, left + 1.0, y + chrome.row_height * 0.43));
            assert!(!back.hit(projection, left + 1.0, y - chrome.row_height * 0.45));
        }
        fake::reset();
    }

    #[test]
    fn both_guide_windows_grow_from_back_and_restore_the_latest_native_size() {
        const SCREEN: u64 = 0x8462_0000;
        const ROOT: u64 = SCREEN + 0x300;
        const TABLE: u64 = SCREEN + 0x400;
        const GUIDE: u64 = SCREEN + 0x600;
        let backgrounds = [(GUIDE + 0x100, true), (GUIDE + 0x200, false)];
        let mut layout = Layout {
            table: TABLE,
            panes: GUIDE,
            guide: GUIDE,
            parent: Some(ROOT),
            original_x: None,
            text_panes: None,
            backgrounds: None,
            display: 0,
            extra: [0.0; 2],
        };
        fake::reset();
        fake::map(SCREEN, 0x1000);
        fake::write_u64(SCREEN + at::SCREEN_LAYOUT.offset(), ROOT);
        fake::write_u64(ROOT + at::OVERLAY_TABLE.offset(), TABLE);
        fake::write_u64(TABLE + at::OVERLAY_PANES.offset(), GUIDE);
        fake::write_u32(SCREEN + at::SCREEN_PROJECTION, (1.0_f32 / 1920.0).to_bits());
        fake::write_u32(SCREEN + at::SCREEN_PROJECTION + 20, (1.0_f32 / 1080.0).to_bits());
        fake::write_u32(GUIDE + at::OVERLAY_WORLD_SCALE_X.offset(), 1.0_f32.to_bits());
        fake::write_u32(GUIDE + at::OVERLAY_WORLD_SCALE_Y.offset(), 1.0_f32.to_bits());
        fake::write_u32(GUIDE + at::BOX_RECT + 8, 200.0_f32.to_bits());
        fake::write_u32(GUIDE + at::BOX_RECT + 12, 120.0_f32.to_bits());
        fake::write_u32(GUIDE + at::OVERLAY_VISIBILITY.offset(), 1);
        for (pane, visible) in backgrounds {
            fake::write_u32(pane + at::OVERLAY_VISIBILITY.offset(), u32::from(visible));
            fake::write_u32(pane + SUPPORTED_DIRTY.offset(), 0x800);
            fake::write_u32(pane + NATIVE_WIDTH.offset(), 706.0_f32.to_bits());
            fake::write_u32(pane + NATIVE_HEIGHT.offset(), 160.0_f32.to_bits());
            fake::write_u32(pane + NATIVE_SCALE_Y.offset(), 1.0_f32.to_bits());
            fake::write_u32(pane + at::OVERLAY_LOCAL_Y.offset(), (-19.0_f32).to_bits());
            fake::write_u32(pane + at::OVERLAY_WORLD_SCALE_X.offset(), 1.0_f32.to_bits());
            fake::write_u32(pane + at::OVERLAY_WORLD_X.offset(), 2110.0_f32.to_bits());
        }
        layout.backgrounds = Some(backgrounds.map(|(pane, _)| Window::read(pane).unwrap()));
        let visibility = || backgrounds.map(|(pane, _)| at::OVERLAY_VISIBILITY.read(pane).unwrap());
        let sizes = || backgrounds.map(|(p, _)| [NATIVE_WIDTH.read(p).unwrap(), NATIVE_HEIGHT.read(p).unwrap()]);
        layout.update(SCREEN, 1);
        assert_eq!(sizes(), [[706.0, 160.0]; 2]);
        layout.extra = [450.0, 120.0];
        for _ in 0..3 {
            layout.update(SCREEN, 1);
            for (p, _) in backgrounds {
                assert_eq!(at::OVERLAY_DIRTY.read(p), Some(DIRTY_RECT | at::OVERLAY_DIRTY_TRANSFORM | 0x800));
            }
            assert_eq!(sizes(), [[1156.0, 160.0]; 2]);
            for (p, _) in backgrounds {
                assert_eq!(NATIVE_SCALE_Y.read(p), Some(1.9375));
                assert_eq!(at::OVERLAY_LOCAL_Y.read(p), Some(-34.0));
            }
            assert_eq!(visibility(), [1, 0]);
            let chrome = layout.chrome(OverlayProjection::current(SCREEN).unwrap()).unwrap();
            assert_eq!(chrome.background, Some([1404.0, 2110.0]));
        }
        layout.update(SCREEN, 2);
        for (p, _) in backgrounds {
            assert_eq!(NATIVE_SCALE_Y.read(p), Some(1.0));
            assert_eq!(at::OVERLAY_LOCAL_Y.read(p), Some(-19.0));
        }
        assert_eq!(sizes(), [[706.0, 160.0]; 2], "a new picture cannot inherit another page's rows");
        assert_eq!(at::OVERLAY_VISIBILITY.read(GUIDE), Some(1));
        // A live HUD change pushed the right edge past the picture. The adjustment
        // must be in parent units and must neither accumulate nor leak into stock.
        fake::write_u32(ROOT + at::OVERLAY_WORLD_SCALE_X.offset(), 0.75_f32.to_bits());
        fake::write_u32(GUIDE + at::OVERLAY_LOCAL_X.offset(), 2400.0_f32.to_bits());
        fake::write_u32(GUIDE + at::OVERLAY_WORLD_X.offset(), 1800.0_f32.to_bits());
        layout.update(SCREEN, 2);
        let adjusted = at::OVERLAY_LOCAL_X.read(GUIDE).unwrap();
        assert!((adjusted * 0.75 - 1660.0).abs() < 0.01);
        fake::write_u32(GUIDE + at::OVERLAY_WORLD_X.offset(), (adjusted * 0.75).to_bits());
        layout.update(SCREEN, 2);
        assert_eq!(at::OVERLAY_LOCAL_X.read(GUIDE), Some(adjusted));
        assert!(sizes()[0][0] > 706.0, "the native panel follows Back inward");
        fake::write_u32(backgrounds[0].0 + NATIVE_WIDTH.offset(), 805.0_f32.to_bits());
        layout.restore(SCREEN);
        assert_eq!(sizes(), [[805.0, 160.0], [706.0, 160.0]]);
        assert_eq!(at::OVERLAY_LOCAL_X.read(GUIDE), Some(2400.0));
        assert_eq!(visibility(), [1, 0]);
        fake::reset();
    }

    #[test]
    fn back_is_the_only_native_guide_on_a_custom_page() {
        let screen = 0x8462_0000;
        let slots = screen + 0x400;
        let panes = screen + 0x700;
        fake::reset();
        fake::map(screen, 0x1000);
        fake::write_u32(screen + at::PAUSE_OVERLAY_GUIDES.0, 5);
        fake::write_u64(screen + at::PAUSE_OVERLAY_GUIDES.1, slots);
        for i in 0..NATIVE_GUIDES {
            let pane = panes + i * at::OVERLAY_PANE_SIZE;
            fake::write_u64(slots + i * 8, pane);
            fake::write_u32(pane + at::OVERLAY_VISIBILITY.offset(), u32::from(i == 0));
        }
        note_guide(screen, 0, BACK.0, BACK.1);
        assert!(matches_back_guide(screen));
        fake::write_u32(panes + at::OVERLAY_PANE_SIZE + at::OVERLAY_VISIBILITY.offset(), 1);
        assert!(!matches_back_guide(screen));
        fake::reset();
    }
}
