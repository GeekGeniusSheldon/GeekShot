//! The pause body shows one page at a time through the native slide.
//! Unshown pages are placed outside the viewport so the native capture and blend passes still run.

use std::sync::Mutex;
use std::sync::atomic::{AtomicU64, Ordering};

use crate::layout::menus as at;
use crate::menus::{lock, trace};

use super::{
    BackdropPage, PAGE_STRIDE, PageId, STOCK_PAGES, StockPage,
    canvas::{OverlayProjection, page_stride, view_width},
    index,
    panes::{PaneTable, mark, move_x, set_alpha},
    registered,
};

static SCENE: Mutex<Scene> = Mutex::new(Scene { screen: 0, selected: None, carousel: None });
/// The shared backdrop's pane, published while the displayed page needs its own crop.
static BACKDROP: AtomicU64 = AtomicU64::new(0);
/// Native panes taking part in a turn supplied by the registry.
const MAX_SLIDING_PANES: usize = {
    let mut max = 0;
    let mut i = 0;
    while i < STOCK_PAGES.len() {
        let page = &STOCK_PAGES[i];
        let count = 2 + page.body_decoration.len();
        if count > max {
            max = count;
        }
        i += 1;
    }
    max
};
static SLIDING: [AtomicU64; MAX_SLIDING_PANES] = [const { AtomicU64::new(0) }; MAX_SLIDING_PANES];

struct Scene {
    screen: u64,
    selected: Option<usize>,
    carousel: Option<Carousel>,
}

pub(in crate::menus) fn scene_started(screen: u64) {
    let mut scene = lock(&SCENE);
    BACKDROP.store(0, Ordering::Relaxed);
    publish_slide(None);
    *scene = Scene { screen, selected: None, carousel: None };
}

pub(in crate::menus) fn scene_gone(screen: u64) {
    let mut scene = lock(&SCENE);
    if scene.screen == screen {
        if let Some(mut carousel) = scene.carousel.take().filter(Carousel::still_live) {
            carousel.restore();
        }
        BACKDROP.store(0, Ordering::Relaxed);
        publish_slide(None);
        *scene = Scene { screen: 0, selected: None, carousel: None };
    }
}

/// Use native focus on opening, before any accepted turn has supplied a destination.
pub(in crate::menus) fn initial_focus(screen: u64, page: PageId) -> bool {
    let mut scene = lock(&SCENE);
    if scene.screen != screen || scene.selected.is_some() {
        return false;
    }
    scene.selected = Some(index(page));
    true
}

/// A replacement layout can keep the native button list even when the named panes are missing.
/// Only the mouse can use that fallback. It must not enable a custom turn on an unbound strip.
pub(in crate::menus) fn mouse_selection(screen: u64) -> (Option<PageId>, Option<PageId>) {
    let scene = lock(&SCENE);
    if scene.screen != screen {
        return (None, None);
    }
    let destination = scene.selected.map(|page| STOCK_PAGES[page].id);
    let Some(carousel) = &scene.carousel else {
        drop(scene);
        let mut focused = None;
        crate::menus::each_entry(screen, 400, |button| {
            if focused.is_none() && at::BUTTON_STATE.read(button).is_some_and(|state| state != 0) {
                focused = crate::menus::pause_page(button).map(|page| page.id);
            }
        });
        let selected = destination.or(focused);
        return (selected, focused.filter(|&page| Some(page) == selected));
    };
    if !carousel.still_live() {
        return (destination, None);
    }
    carousel.selection(scene.selected)
}

/// The native pause body already supplies the opening and closing animation.
fn animation(screen: u64, carousel: &Carousel) -> Option<(f32, f32)> {
    let (root, layer) = carousel.animation?;
    if at::OVERLAY_VISIBILITY.read(root)? & 1 == 0 || at::OVERLAY_VISIBILITY.read(layer)? & 1 == 0 {
        return Some((0.0, 0.0));
    }
    let opacity = crate::mem::read::<f32>(layer, at::GUIDE_PANE_ALPHA)?;
    // The local animation may be written before the next layout pass computes inherited opacity.
    let opacity = opacity.min(at::OVERLAY_LOCAL_ALPHA.read(layer)?);
    let y = at::OVERLAY_WORLD_Y.read(layer)? * OverlayProjection::current(screen).map_or(1.0, |p| p.y);
    (opacity.is_finite() && y.is_finite()).then_some((opacity.clamp(0.0, 1.0), y))
}

pub(in crate::menus) fn turn(screen: u64, from: PageId, to: PageId, entry: PageId, now: i64) {
    let mut scene = lock(&SCENE);
    if scene.screen != screen || from == to {
        return;
    }
    let (from, to, entry) = (index(from), index(to), index(entry));
    scene.selected = Some(to);
    if let Some(carousel) = &mut scene.carousel
        && carousel.still_live()
    {
        carousel.begin(from, to, entry);
        carousel.place(Some(to), view_width(), |shown, progress| registered::update_body_pose(shown, progress, now));
    }
}

pub(in crate::menus) fn update(screen: u64, now: i64) {
    let mut scene = lock(&SCENE);
    if scene.screen != screen {
        return;
    }
    let table = at::SCREEN_LAYOUT.read_ptr(screen).and_then(|layout| at::OVERLAY_TABLE.read_ptr(layout));
    if scene.carousel.as_ref().is_none_or(|carousel| Some(carousel.table) != table || !carousel.still_live()) {
        if let Some(mut carousel) = scene.carousel.take().filter(Carousel::still_live) {
            carousel.restore();
        }
        scene.carousel = table.and_then(|table| Carousel::bind(table, STOCK_PAGES));
    }
    let Scene { selected, carousel, .. } = &mut *scene;
    let Some(carousel) = carousel else {
        BACKDROP.store(0, Ordering::Relaxed);
        publish_slide(None);
        registered::unbound(screen, selected.map(|i| STOCK_PAGES[i].id));
        return;
    };
    if carousel.turn.as_ref().is_some_and(|turn| carousel.landed(turn)) {
        carousel.turn = None;
    }
    // A pickup can reopen the same screen directly on its item's category, bypassing
    // the turn hook. Only a centred native page outside a turn supersedes the last tab.
    if carousel.turn.is_none()
        && let Some(previous) = *selected
        && let Some(x) = at::OVERLAY_LOCAL_X.read(carousel.strip)
        && x != page_x(previous)
        && let Some(page) = centred_page(x, carousel.pages.len())
        && x == page_x(page)
    {
        *selected = Some(page);
        carousel.effect_pages = None;
        let id = carousel.pages[page].id;
        registered::refocus(screen, id);
        super::header::refocus(screen, id);
    }
    carousel.place(*selected, view_width(), |shown, progress| registered::update_body_pose(shown, progress, now));
    let (destination, settled) = carousel.selection(*selected);
    registered::native(screen, destination, settled, animation(screen, carousel), now);
}

struct Carousel {
    table: u64,
    panes: u64,
    strip: u64,
    backdrop: Option<Position>,
    animation: Option<(u64, u64)>,
    bodies: Vec<(usize, Position)>,
    effects: Vec<(usize, Position)>,
    slide: Option<Slide>,
    pages: &'static [StockPage],
    turn: Option<Turn>,
    /// The two actual endpoints when the native clip was borrowed from a different page.
    effect_pages: Option<[usize; 2]>,
    on_screen: usize,
    traced: Option<usize>,
}

struct Turn {
    from: usize,
    to: usize,
    handoff_x: f32,
    shift: f32,
}

struct Slide {
    panes: [u64; MAX_SLIDING_PANES],
    fraction: f32,
    native_offset: f32,
}

impl Slide {
    fn add(&mut self, pane: u64) {
        if let Some(slot) = self.panes.iter_mut().find(|p| **p == 0) {
            *slot = pane;
        }
    }

    fn offset(&self, extra: f32) -> f32 {
        let stride = page_stride(extra);
        self.fraction * stride - self.native_offset * (stride / PAGE_STRIDE)
    }
}

fn publish_slide(slide: Option<&Slide>) {
    let panes = slide.map_or([0; MAX_SLIDING_PANES], |slide| slide.panes);
    for (slot, pane) in SLIDING.iter().zip(panes) {
        slot.store(pane, Ordering::Relaxed);
    }
}

struct Position {
    pane: u64,
    moved: Option<(f32, f32)>,
    faded: Option<(f32, f32)>,
}

impl Position {
    const fn new(pane: u64) -> Self {
        Self { pane, moved: None, faded: None }
    }

    /// Keep a position written by the game since the last update as the new native position.
    fn apply(&mut self, offset: f32) {
        if self.moved.is_none() && offset == 0.0 {
            return;
        }
        let Some(current) = at::OVERLAY_LOCAL_X.read(self.pane).filter(|x| x.is_finite()) else { return };
        let native = self.moved.filter(|&(_, written)| written == current).map_or(current, |(x, _)| x);
        let next = native + offset;
        if next == current || move_x(self.pane, next) {
            self.moved = (offset != 0.0).then_some((native, next));
        }
    }

    fn fade(&mut self, opacity: Option<f32>) {
        if self.faded.is_none() && opacity.is_none_or(|alpha| alpha == 1.0) {
            return;
        }
        let Some(current) = at::OVERLAY_LOCAL_ALPHA.read(self.pane).filter(|a| a.is_finite()) else { return };
        let native = self.faded.filter(|&(_, written)| written == current).map_or(current, |(alpha, _)| alpha);
        let next = native * opacity.unwrap_or(1.0);
        if set_alpha(self.pane, next) {
            self.faded = (native != next).then_some((native, next));
        }
    }
}

impl Carousel {
    fn bind(table: u64, pages: &'static [StockPage]) -> Option<Self> {
        let layout = PaneTable::read(table, "PlusMenu_00")?;
        let strip = layout.pane("N_MenuChange_01")?;
        let backdrop = layout.pane("P_MenuBg_00").map(Position::new);
        let animation = layout.pane("RootPane").zip(layout.pane("N_InOut_00"));
        let mut bodies = Vec::new();
        let mut effects = Vec::new();
        for (page, entry) in pages.iter().enumerate() {
            bodies.push((page, Position::new(layout.pane(entry.body_pane)?)));
            bodies.extend(
                entry
                    .body_decoration
                    .iter()
                    .filter_map(|&(name, _)| layout.pane(name).map(|pane| (page, Position::new(pane)))),
            );
            effects.extend(
                entry
                    .native_effects
                    .iter()
                    .filter_map(|&(name, _)| layout.pane(name).map(|pane| (page, Position::new(pane)))),
            );
        }
        Some(Self {
            table,
            panes: layout.panes,
            strip,
            backdrop,
            animation,
            bodies,
            effects,
            slide: None,
            pages,
            turn: None,
            effect_pages: None,
            on_screen: 0,
            traced: None,
        })
    }

    fn still_live(&self) -> bool {
        at::OVERLAY_PANES.read_ptr(self.table) == Some(self.panes)
    }

    fn begin(&mut self, from: usize, to: usize, entry: usize) {
        let shift = page_x(from) - page_x(entry);
        let handoff_x = f32::midpoint(page_x(entry), page_x(to));
        self.turn = Some(Turn { from, to, handoff_x, shift });
        self.effect_pages = (from != entry).then_some([from, to]);
    }

    fn landed(&self, turn: &Turn) -> bool {
        at::OVERLAY_LOCAL_X.read(self.strip) == Some(page_x(turn.to))
    }

    fn restore(&mut self) {
        for (_, pane) in &mut self.bodies {
            pane.apply(0.0);
            pane.fade(None);
        }
        for (_, pane) in &mut self.effects {
            pane.apply(0.0);
        }
        self.set_slide(None);
        if let Some(pane) = &mut self.backdrop {
            pane.apply(0.0);
            pane.fade(None);
        }
    }

    fn destination(&self, selected: Option<usize>) -> usize {
        self.turn.as_ref().map(|turn| turn.to).or(selected).unwrap_or_else(|| {
            at::OVERLAY_LOCAL_X.read(self.strip).and_then(|x| centred_page(x, self.pages.len())).unwrap_or(0)
        })
    }

    fn selection(&self, selected: Option<usize>) -> (Option<PageId>, Option<PageId>) {
        let selected = self.destination(selected);
        let aligned = self.turn.as_ref().is_none_or(|turn| self.landed(turn))
            && at::OVERLAY_LOCAL_X.read(self.strip) == Some(page_x(selected));
        let page = self.pages[selected].id;
        (Some(page), aligned.then_some(page))
    }

    fn aligned_strip_x(&self, page: usize) -> f32 {
        let shift = self.turn.as_ref().filter(|turn| page == turn.from).map_or(0.0, |turn| turn.shift);
        page_x(page) - shift
    }

    /// Hand off at the midpoint of the native movement.
    fn painted(&self, selected: Option<usize>) -> usize {
        if let Some(turn) = &self.turn
            && at::OVERLAY_LOCAL_X
                .read(self.strip)
                .is_some_and(|x| (x - turn.handoff_x) * (page_x(turn.to) - turn.handoff_x) < 0.0)
        {
            return turn.from;
        }
        self.destination(selected)
    }

    fn place(
        &mut self,
        selected: Option<usize>,
        width: f32,
        body_at: impl FnOnce(PageId, f32) -> registered::BodyPose,
    ) {
        let shown = self.painted(selected);
        let aligned_x = self.aligned_strip_x(shown);
        let slot_shift = page_x(shown) - aligned_x;
        let strip_x = at::OVERLAY_LOCAL_X.read(self.strip);
        let progress = self.turn.as_ref().map_or(1.0, |turn| {
            let end = page_x(turn.to);
            let start = 2.0 * turn.handoff_x - end;
            let x = strip_x.unwrap_or(start);
            ((x - start) / (end - start)).clamp(0.0, 1.0)
        });
        let registered::BodyPose { custom, slide, opacity } = body_at(self.pages[shown].id, progress);
        let mut slide = slide.filter(|_| !custom).map(|fraction| Slide {
            panes: [0; MAX_SLIDING_PANES],
            fraction,
            native_offset: strip_x.unwrap_or(aligned_x) - aligned_x,
        });
        let isolate = custom || slide.is_some() || self.turn.is_some() || width > PAGE_STRIDE;
        let offscreen = page_x(self.pages.len() + 1) - width;
        for (page, pane) in &mut self.bodies {
            let parked = custom || (isolate && *page != shown);
            pane.apply(if parked { offscreen } else { slot_shift });
            let visible = *page == shown && !parked;
            pane.fade(visible.then_some(opacity).flatten());
            if visible && let Some(slide) = &mut slide {
                slide.add(pane.pane);
            }
        }
        // The native capture fade animates independently of the page body.
        for (page, pane) in &mut self.effects {
            let borrowed = self.effect_pages.is_some_and(|pages| !pages.contains(page));
            let parked = custom || borrowed || (slide.is_some() && *page != shown);
            pane.apply(if parked { offscreen } else { 0.0 });
        }
        self.on_screen = shown;
        let mut crop = 0;
        if let Some(backdrop) = &mut self.backdrop {
            let strip_art = self.pages[shown].strip_art;
            let parked = custom || (isolate && !strip_art);
            backdrop.apply(if parked { offscreen } else { 0.0 });
            backdrop.fade(if parked { None } else { opacity });
            if !parked && isolate {
                crop = backdrop.pane;
                if let Some(slide) = &mut slide {
                    slide.add(backdrop.pane);
                }
            }
        }
        self.set_slide(slide);
        BACKDROP.store(crop, Ordering::Relaxed);
        if self.traced != Some(shown) && trace() {
            self.traced = Some(shown);
            host_sys::log::info(&format!("menu: pause body: showing {}", self.pages[shown].layout));
        }
    }

    fn set_slide(&mut self, next: Option<Slide>) {
        for slide in self.slide.iter().chain(&next) {
            for &pane in slide.panes.iter().take_while(|&&pane| pane != 0) {
                mark(pane, at::OVERLAY_DIRTY_TRANSFORM);
            }
        }
        self.slide = next;
        publish_slide(self.slide.as_ref());
    }
}

pub(super) fn page_slide_offset(pane: u64, extra: f32) -> Option<f32> {
    if pane == 0
        || !SLIDING.iter().map(|slot| slot.load(Ordering::Relaxed)).take_while(|&slot| slot != 0).any(|p| p == pane)
    {
        return None;
    }
    let scene = lock(&SCENE);
    let slide = scene.carousel.as_ref()?.slide.as_ref()?;
    // Replace any remaining native settle motion with the registry's slide, after the widescreen placement.
    slide.panes.contains(&pane).then(|| slide.offset(extra))
}

pub(super) fn backdrop_clip_active() -> bool {
    BACKDROP.load(Ordering::Relaxed) != 0
}

pub(super) fn backdrop_page(pane: u64) -> Option<(f32, BackdropPage)> {
    if pane == 0 || BACKDROP.load(Ordering::Relaxed) != pane {
        return None;
    }
    let scene = lock(&SCENE);
    let carousel = scene.carousel.as_ref().filter(|c| c.backdrop.as_ref().is_some_and(|p| p.pane == pane))?;
    let page = carousel.on_screen;
    if !carousel.pages[page].strip_art {
        return None;
    }
    let shift = page_x(page) - carousel.aligned_strip_x(page);
    let centre = at::OVERLAY_LOCAL_X.read(pane)?;
    Some((centre, BackdropPage { centre: -page_x(page), shift }))
}

fn page_x(index: usize) -> f32 {
    -(index as f32) * PAGE_STRIDE
}

/// The opening frame may draw before the first focus notification. It already has the native position.
#[expect(clippy::cast_possible_truncation, clippy::cast_sign_loss, reason = "rounded and clamped below")]
fn centred_page(strip_x: f32, count: usize) -> Option<usize> {
    (strip_x.is_finite() && count != 0).then(|| ((-strip_x / PAGE_STRIDE).round().max(0.0) as usize).min(count - 1))
}

#[cfg(test)]
pub(in crate::menus) mod tests {
    use super::*;
    use host_sys::fake;

    #[test]
    fn the_initial_native_position_is_bounded_at_both_ends_for_any_length() {
        assert_eq!(centred_page(0.0, 0), None);
        assert_eq!(centred_page(f32::NAN, 4), None);
        for count in [1, 2, 4, 50] {
            assert_eq!(centred_page(2.0, count), Some(0));
            let last = count - 1;
            assert_eq!(centred_page(-100.0 * PAGE_STRIDE, count), Some(last));
        }
    }

    const BASE: u64 = 0x8460_0000;
    const PANES: u64 = BASE + 0x800;

    fn map_panes() {
        const RESOURCE: u64 = BASE + 0x200;
        const NAMES: u64 = BASE + 0x400;
        const STRINGS: u64 = BASE + 0x500;
        fake::map(BASE, 0x2000);
        fake::write_u64(BASE + at::OVERLAY_RESOURCE.offset(), RESOURCE);
        fake::write_u64(BASE + at::OVERLAY_PANES.offset(), PANES);
        fake::write_u64(RESOURCE + at::OVERLAY_NAME.offset(), STRINGS);
        fake::write_u64(RESOURCE + at::OVERLAY_PANE_NAMES.offset(), NAMES);
        fake::write(STRINGS, b"PlusMenu_00\0");

        // The layout's order can differ from navigation order.
        let names = [
            "P_SystemBg_00",
            "P_MenuBg_00",
            "Pa_Item_00",
            "Pa_Equip_00",
            "Pa_Collect_00",
            "Pa_System_00",
            "N_MenuChange_01",
            "P_Equipment3DFade_00",
        ];
        fake::write_u32(BASE + at::OVERLAY_PANE_COUNT.offset(), names.len() as u32);
        for (i, name) in names.into_iter().enumerate() {
            let text = STRINGS + 32 * (i as u64 + 1);
            fake::write(text, name.as_bytes());
            fake::write_u64(NAMES + 8 * i as u64, text);
        }
    }

    pub(in crate::menus) fn mount_body(screen: u64, page: PageId) {
        map_panes();
        let layout = BASE + 0x1800;
        fake::write_u64(screen + at::SCREEN_LAYOUT.offset(), layout);
        fake::write_u64(layout + at::OVERLAY_TABLE.offset(), BASE);
        centre_body(page);
    }

    pub(in crate::menus) fn centre_body(page: PageId) {
        let strip = PANES + 6 * at::OVERLAY_PANE_SIZE;
        fake::write_u32(strip + at::OVERLAY_LOCAL_X.offset(), page_x(index(page)).to_bits());
    }

    #[test]
    fn keeps_the_native_pass_and_places_the_other_page_offscreen() {
        fake::reset();
        map_panes();
        let pane = |i| PANES + i * at::OVERLAY_PANE_SIZE;
        let stride = at::OVERLAY_LOCAL_X.offset();
        let mut carousel = Carousel::bind(BASE, STOCK_PAGES).unwrap();
        let x = |i| at::OVERLAY_LOCAL_X.read(pane(i)).unwrap();
        let strip = |value: f32| fake::write_u32(pane(6) + stride, value.to_bits());
        let stock = |_, _| registered::BodyPose { custom: false, slide: None, opacity: None };

        carousel.place(Some(0), 3840.0, stock);
        assert_eq!(x(2), 0.0, "stationary stock-width draws use native placement");

        let (_, paper) = carousel.bodies.iter_mut().find(|(_, p)| p.pane == pane(0)).unwrap();
        assert!(at::OVERLAY_LOCAL_ALPHA.write(paper.pane, 0.8));
        for (opacity, expected) in [(0.5, 0.4), (0.25, 0.2), (0.0, 0.0)] {
            paper.fade(Some(opacity));
            assert_eq!(at::OVERLAY_LOCAL_ALPHA.read(paper.pane), Some(expected));
        }
        paper.fade(None);
        assert_eq!(at::OVERLAY_LOCAL_ALPHA.read(paper.pane), Some(0.8), "the stock paper opacity is restored");

        // System to Collection borrows the native slide from Equipment.
        carousel.begin(3, 0, 1);
        assert_eq!(carousel.aligned_strip_x(3), page_x(1), "the departure aligns to the borrowed native slot");
        strip(page_x(1));
        carousel.place(Some(0), 5040.0, |shown, progress| {
            assert_eq!(shown, PageId::System, "report the departure even when borrowing another slot");
            stock(shown, progress)
        });
        assert_eq!(carousel.on_screen, 3);
        assert_eq!(x(5), -2.0 * PAGE_STRIDE);
        assert!(x(4) < -5040.0 && x(7) < -5040.0, "the arrival and borrowed overlay are offscreen");

        strip(-0.4 * PAGE_STRIDE);
        carousel.place(Some(0), 5040.0, stock);
        assert_eq!(carousel.on_screen, 0);
        assert_eq!(x(4), 0.0);
        assert!(x(5) < -5040.0);

        // A normal turn keeps the native preview effects and restores all authored coordinates.
        carousel.begin(0, 1, 0);
        strip(page_x(1));
        carousel.turn = None;
        carousel.place(Some(1), 3840.0, stock);
        assert_eq!(x(5), 0.0);
        assert_eq!(x(7), 0.0);

        // The native capture is still offscreen on the custom page. At the handoff the
        // native fade takes over, while the incoming page body is still fading in.
        carousel.begin(3, 1, 2);
        strip(page_x(2));
        assert!(at::OVERLAY_LOCAL_ALPHA.write(pane(7), 0.8));
        carousel.place(Some(1), 3840.0, |_, _| registered::BodyPose {
            custom: true,
            slide: Some(0.0),
            opacity: Some(1.0),
        });
        assert!(x(7) < -3840.0);
        strip(-1.3 * PAGE_STRIDE);
        carousel.place(Some(1), 3840.0, |_, _| registered::BodyPose {
            custom: false,
            slide: Some(0.3),
            opacity: Some(0.25),
        });
        assert_eq!(x(7), 0.0);
        assert_eq!(at::OVERLAY_LOCAL_ALPHA.read(pane(7)), Some(0.8), "the game's own preview fade is left intact");
        carousel.restore();
        fake::reset();
    }

    #[test]
    fn a_mod_turn_replaces_the_unfinished_native_pause_slide_on_its_background() {
        let slide = Slide { panes: [0; MAX_SLIDING_PANES], fraction: -0.25, native_offset: 100.0 };
        assert_eq!(slide.offset(0.0), -1170.0);
        assert_eq!(slide.offset(PAGE_STRIDE / 2.0), -2340.0);
        assert_eq!(Slide { fraction: 0.25, ..slide }.offset(0.0), 970.0);
    }
}
