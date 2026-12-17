//! The order of stock and mod tabs, and the pause body's transitions through that order.

use std::collections::VecDeque;
use std::sync::{
    Arc, LazyLock, Mutex,
    atomic::{AtomicU64, Ordering},
};

use crate::fixes::high_fps::MovieTime;
use crate::menus::lock;

use super::{PageId, STOCK_PAGES, Tab, direction, index};

pub mod inspector;
#[cfg(feature = "fake")]
pub mod testing;

// Stock accepts the next turn on its fourteenth 60 Hz update, while the slide is still settling.
const TURN_READY_NS: i64 = 13 * 1_000_000_000 / 60;
const SLIDE_HANDOFF_NS: i64 = 5 * 1_000_000_000 / 60;
const SLIDE_END_NS: i64 = 26 * 1_000_000_000 / 60;
// Only the live pause screen can consume a requested native turn.
const REQUEST_NS: i64 = 400_000_000;
const SHOULDER_NS: i64 = 120_000_000;
const L: u64 = 1 << host_sys::input::HID_BITS[4];
const R: u64 = 1 << host_sys::input::HID_BITS[5];
const BACK: u64 = 1 << host_sys::input::HID_BITS[1];
const Y: u64 = 1 << host_sys::input::HID_BITS[3];
const DIRECTIONS: u64 = 0xf << 12;
const UI_INPUT: u64 = 1 | DIRECTIONS;
const PAGE_INPUT: u64 = L | R | UI_INPUT | (1 << 2) | Y;

#[derive(Clone, Debug)]
pub(super) struct Page {
    pub(super) key: u64,
    pub(super) owner: String,
    pub(super) id: String,
    pub(super) label: String,
    pub(super) label_width: f32,
    label_revision: u64,
    visible: bool,
    granted: bool,
    gap: usize,
    footer: Arc<Vec<FooterAction>>,
    shortcuts: [Option<usize>; 8],
}

/// Where a mod tab goes relative to a stock tab.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PagePlacement {
    /// Place the tab before the given stock tab.
    Before(PageId),
    /// Place the tab after the given stock tab.
    After(PageId),
}

impl PagePlacement {
    fn gap(self) -> usize {
        match self {
            Self::Before(page) => index(page),
            Self::After(page) => index(page) + 1,
        }
    }
}

/// An entry in the shared order. Custom entries index the accompanying page snapshot.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub(super) enum Entry {
    Stock(PageId),
    Custom(usize),
}

impl Entry {
    pub(super) fn tab(self, pages: &[Page]) -> Tab {
        match self {
            Self::Stock(page) => Tab::Page(page),
            Self::Custom(i) => Tab::Custom(pages[i].key),
        }
    }
}

fn entries(pages: &[Page], include_hidden: bool) -> impl Iterator<Item = Entry> + '_ {
    (0..=STOCK_PAGES.len()).flat_map(move |gap| {
        pages
            .iter()
            .enumerate()
            .filter(move |(_, page)| page.gap == gap && page.granted && (include_hidden || page.visible))
            .map(|(i, _)| Entry::Custom(i))
            .chain(STOCK_PAGES.get(gap).map(|stock| Entry::Stock(stock.id)))
    })
}

fn order(pages: &[Page]) -> Vec<Entry> {
    entries(pages, false).collect()
}

static STOCK_ORDER: LazyLock<Arc<Vec<Entry>>> = LazyLock::new(|| Arc::new(order(&[])));

// The UI thread can return clicks after a page was reopened or a script restored an action.
// Registration keys survive both. Assign a new input key for each live interval.
fn next_input_key() -> u64 {
    static NEXT: AtomicU64 = AtomicU64::new(1);
    NEXT.fetch_add(1, Ordering::Relaxed)
}

/// A selectable footer action.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct FooterAction {
    /// Registry key.
    pub id: u64,
    /// Opaque key for UI input, retired when the action is hidden or disabled.
    pub input_key: u64,
    /// Optional shortcut (a PadButton index).
    pub button: Option<u8>,
    /// Visible caption.
    pub label: String,
    /// Hidden actions keep their registration and shortcut but occupy no space.
    pub visible: bool,
    /// Disabled actions remain visible and cannot be invoked.
    pub enabled: bool,
}

impl FooterAction {
    fn available(&self) -> bool {
        self.visible && self.enabled
    }
}

/// A change to a live action. The registration, shortcut and relative position stay the same.
pub enum FooterChange<'a> {
    /// Change the caption.
    Label(&'a str),
    /// Include or exclude the action in layout.
    Visible(bool),
    /// Allow or block activation.
    Enabled(bool),
}

impl Page {
    /// The same tab can acquire new text while its native pane is still bound.
    pub(super) fn caption_key(&self) -> (u64, u64) {
        (self.key, self.label_revision)
    }

    fn rebuild_shortcuts(&mut self) {
        self.shortcuts = [None; 8];
        for (i, action) in self.footer.iter().enumerate() {
            if let Some(b) = action.button {
                self.shortcuts[usize::from(b)] = Some(i);
            }
        }
    }

    fn change_action(&mut self, id: u64, change: FooterChange<'_>) -> bool {
        let Some(i) = self.footer.iter().position(|a| a.id == id) else { return false };
        let action = &self.footer[i];
        match change {
            FooterChange::Label(label) if action.label != label => {
                Arc::make_mut(&mut self.footer)[i].label = label.to_owned();
            }
            FooterChange::Visible(visible) if action.visible != visible => {
                Arc::make_mut(&mut self.footer)[i].visible = visible
            }
            FooterChange::Enabled(enabled) if action.enabled != enabled => {
                Arc::make_mut(&mut self.footer)[i].enabled = enabled
            }
            _ => return false,
        }
        if self.footer[i].available() {
            return false;
        }
        Arc::make_mut(&mut self.footer)[i].input_key = next_input_key();
        true
    }
}

struct Motion {
    from: Pose,
    to: Option<u64>,
    clock: Clock,
    started: i64,
    right: bool,
}

enum Clock {
    Timed,
    Native(f32),
}

#[derive(Clone, Copy)]
struct Pose {
    page: Option<u64>,
    display: u64,
    slide: f32,
    opacity: f32,
}

impl Pose {
    fn resting(page: Option<u64>, display: u64) -> Self {
        Self { page, display, slide: 0.0, opacity: 1.0 }
    }
}

impl Motion {
    fn progress(&self, now: i64) -> f32 {
        match self.clock {
            Clock::Timed => {
                let elapsed = now - self.started;
                if elapsed < SLIDE_HANDOFF_NS {
                    let t = (elapsed as f32 / SLIDE_HANDOFF_NS as f32).clamp(0.0, 1.0);
                    0.5 * (1.0 - (1.0 - t).powi(2))
                } else {
                    let t = ((elapsed - SLIDE_HANDOFF_NS) as f32 / (SLIDE_END_NS - SLIDE_HANDOFF_NS) as f32)
                        .clamp(0.0, 1.0);
                    1.0 - 0.5 * (1.0 - t).powi(3)
                }
            }
            Clock::Native(progress) => progress,
        }
    }

    fn pose(&self, now: i64, display: u64) -> Pose {
        let progress = self.progress(now);
        let direction = if self.right { 1.0 } else { -1.0 };
        // One layout is painted at a time, with the same handoff used by the stock carousel.
        if progress < 0.5 {
            Pose {
                page: self.from.page,
                display: self.from.display,
                slide: self.from.slide * (1.0 - 2.0 * progress) - direction * progress,
                opacity: self.from.opacity * (1.0 - 2.0 * progress),
            }
        } else {
            Pose { page: self.to, display, slide: direction * (1.0 - progress), opacity: 2.0 * progress - 1.0 }
        }
    }
}

/// One controller read. Bindings keep the input keys they had at press time.
#[derive(Debug, Default)]
pub struct PagePress {
    /// Directions, Confirm and Back in the game's button word.
    pub buttons: u64,
    /// Pick up or drop a reorderable row with Ctrl+Space or an unassigned Y.
    pub reorder: bool,
    /// Optional shortcut for Confirm when the body has no higher-priority use for it.
    pub confirm: Option<u64>,
    /// Other shortcuts pressed in the same read.
    pub shortcuts: Vec<u64>,
    /// The source of this sample, including the last reads of a finished recording.
    pub playback: bool,
    /// Cancel only an editor or key listener, never the game menu.
    pub cancel: bool,
}

enum BackPulse {
    Pending,
    Until(i64),
}

#[derive(Default)]
struct ConsumedInput {
    buttons: u64,
    left: bool,
}

#[derive(Default)]
struct Scene {
    screen: u64,
    // Shared by native turns, input and the pose that the renderer samples.
    clock: MovieTime,
    native: Option<PageId>,
    // The carousel keeps painting the outgoing stock page until the handoff.
    painted_native: Option<PageId>,
    // The last stock tab remains the return target while System is parked, even across a cached close.
    return_to: Option<PageId>,
    body_bound: bool,
    settled: bool,
    last_native_turn: Option<i64>,
    header_ready: bool,
    native_back: Option<BackPulse>,
    covered_actions: Vec<u64>,
    visit: u64,
    // Covering the body retires input without replacing its picture or its lifecycle.
    display: u64,
    covered: bool,
    // The closing animation can still display the body after the input visit has ended.
    input_closed: bool,
    // A recent native draw can outlive a close observed on the script thread.
    manager_closed: bool,
    // Native updates in the new visit, independent of whether Link updated between visits.
    reopen_updates: u8,
    // Stock-only caption clicks wait for the native slide before requesting a turn.
    stock_click: Option<(PageId, i64)>,
    selected: Option<u64>,
    jump: Option<NativeJump>,
    motion: Option<Motion>,
    cue: Option<bool>,
    body_animation: Option<(f32, f32)>,
    // Live and recorded controls are released independently, including across page turns.
    consumed_input: [ConsumedInput; 2],
    presses: VecDeque<PagePress>,
    playback: bool,
    footer_presses: Vec<u64>,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
struct NativeJump {
    from: PageId,
    to: PageId,
    custom: Option<u64>,
    right: bool,
    at: i64,
    first_read: Option<i64>,
}

impl Scene {
    fn now(&mut self) -> i64 {
        self.clock.now(host_sys::time::now_ns())
    }

    fn pose(&self, now: i64) -> Pose {
        let display = self.display;
        self.motion.as_ref().map_or_else(|| Pose::resting(self.selected, display), |m| m.pose(now, display))
    }

    fn custom_controls_active(&self, now: i64) -> bool {
        self.selected.is_some() || self.pose(now).page.is_some()
    }

    fn opacity(&self, pose: Pose) -> f32 {
        self.body_animation.map_or(1.0, |(alpha, _)| alpha) * pose.opacity
    }

    // The tab can already be selected while the native body is hidden or handing off.
    fn input_page(&self, now: i64) -> Option<u64> {
        let page = self.selected?;
        if self.visit == 0 || self.covered || !self.header_ready || !self.can_select(now) {
            return None;
        }
        let pose = self.pose(now);
        (pose.page == Some(page) && self.opacity(pose) > 0.0).then_some(page)
    }

    fn can_turn(&self, now: i64) -> bool {
        self.motion.as_ref().is_none_or(|m| now - m.started >= TURN_READY_NS)
    }

    fn can_select(&self, now: i64) -> bool {
        self.body_bound
            && self.can_turn(now)
            && self.jump.is_none()
            && (self.selected.is_some()
                || self.settled
                || self.last_native_turn.is_some_and(|since| now - since >= TURN_READY_NS))
    }

    fn clear_page_input(&mut self) {
        self.native_back = None;
        self.covered_actions.clear();
        self.presses.clear();
        self.footer_presses.clear();
    }

    fn release_body(&mut self) {
        self.selected = None;
        self.motion = None;
        self.clear_page_input();
        self.cue = None;
        self.display = 0;
        self.input_closed = false;
        self.covered = false;
        self.visit = 0;
    }

    // Starting playback supersedes pending live commands. Ending playback leaves
    // the last recorded presses ahead of new live presses on this visit.
    fn sync_playback(&mut self, playback: bool) {
        if playback && !self.playback {
            self.presses.clear();
            self.footer_presses.clear();
            self.native_back = None;
        }
        self.playback = playback;
    }

    fn next_press(&mut self, playback: bool) -> PagePress {
        self.sync_playback(playback);
        self.presses.pop_front().unwrap_or_else(|| PagePress { playback, ..PagePress::default() })
    }

    // Match the native Back tap's 80 ms, starting at the first read. This pulse
    // never goes through the physical input queue or into the recording again.
    fn back_word(&mut self, now: i64) -> u64 {
        match self.native_back {
            Some(BackPulse::Pending) => {
                self.native_back = Some(BackPulse::Until(now.saturating_add(80_000_000)));
                BACK
            }
            Some(BackPulse::Until(until)) if now < until => BACK,
            _ => {
                self.native_back = None;
                0
            }
        }
    }

    fn cover_input(&mut self) {
        if self.visit != 0 && !self.covered {
            self.covered = true;
            self.visit = next_input_key();
            self.clear_page_input();
        }
    }

    fn begin_visit(&mut self) {
        self.visit = self.selected.map_or(0, |_| next_input_key());
        self.display = self.visit;
        self.covered = false;
        self.input_closed = false;
    }

    fn close_input(&mut self) {
        self.stock_click = None;
        self.jump = None;
        self.cue = None;
        self.clear_page_input();
        self.input_closed = true;
        self.visit = 0;
        self.consumed_input = Default::default();
    }

    // The first update can still show the previous category. With no opening
    // animation to sample, wait for the next update of this visit.
    fn reopening_body_ready(&self) -> bool {
        match self.body_animation {
            Some((alpha, _)) => self.reopen_updates > 0 && alpha > 0.0,
            None => self.reopen_updates >= 2,
        }
    }

    fn reopen_input(&mut self) {
        if self.input_closed {
            self.begin_visit();
            if let Some(motion) = &mut self.motion
                && motion.from.page.is_some()
            {
                motion.from.display = next_input_key();
            }
        }
    }

    // Keep each physical press hidden until release. A turn can use the opposite
    // shoulder, and a footer action can return control to System while still held.
    fn consume(&mut self, held: u64, mask: u64) -> u64 {
        self.consumed_input[usize::from(self.playback)].buttons |= held & mask;
        held & !mask
    }

    fn change(&mut self, to: Option<u64>, right: bool, clock: Clock, now: i64) {
        if self.selected != to {
            if matches!(clock, Clock::Timed) {
                self.cue = Some(right);
            }
            let from = self.pose(now);
            self.motion = Some(Motion { from, to, clock, started: now, right });
            self.selected = to;
            self.begin_visit();
            self.clear_page_input();
            if crate::menus::trace() {
                host_sys::log::info(&format!("menu: registered pause page {to:?}"));
            }
        }
    }

    fn request_turn(&mut self, from: PageId, to: PageId, custom: Option<u64>, right: bool, now: i64) {
        if from == to {
            if self.selected.is_none() || custom.is_none() {
                self.return_to = None;
            }
            self.change(custom, right, Clock::Timed, now);
        } else {
            self.jump = Some(NativeJump { from, to, custom, right, at: now, first_read: None });
        }
        #[cfg(feature = "fake")]
        testing::settle(self);
    }

    // Only arm a stock return while the menu can consume it. A close cancels the
    // transient shoulder, leaving the original tab available for the next opening.
    fn restore_stock(&mut self, now: i64) {
        if self.selected.is_none()
            && !self.manager_closed
            && self.can_select(now)
            && let Some((from, to)) = self.native.zip(self.return_to)
        {
            self.request_turn(from, to, None, direction(from, to).is_gt(), now);
        }
    }

    fn expire_jump(&mut self, now: i64) {
        if let Some(jump) = self.jump.take_if(|jump| now - jump.at >= REQUEST_NS)
            && self.selected.is_none()
            && jump.first_read.is_some()
        {
            // Never keep sending shoulders if an open native screen declined the return.
            self.return_to = None;
        }
    }

    fn native_turn(&mut self, from: PageId, step: PageId, now: i64) -> PageId {
        let jump = self.jump.take().filter(|jump| {
            now - jump.at < REQUEST_NS && jump.from == from && direction(from, step) == direction(from, jump.to)
        });
        let to = jump.map_or(step, |jump| jump.to);
        self.last_native_turn = Some(now);
        self.native = Some(to);
        self.settled = false;
        let destination = jump.and_then(|jump| jump.custom);
        // A requested jump can expire or be cancelled before the game accepts it.
        // Only a committed turn changes which stock page owns the parked category.
        if destination.is_none() {
            self.return_to = None;
        } else if self.selected.is_none() {
            self.return_to = Some(from);
        }
        if self.selected.is_some() || destination.is_some() {
            let right = jump.map_or_else(|| direction(from, to).is_gt(), |jump| jump.right);
            self.change(destination, right, Clock::Native(0.0), now);
        } else {
            // A stock turn owns the positions and opacity of its two pages.
            self.motion = None;
        }
        to
    }
}

#[derive(Clone, Copy, Default)]
struct Controls {
    buttons: u64,
    left: u64,
    reorder: bool,
}

struct Registry {
    pages: Arc<Vec<Page>>,
    order: Arc<Vec<Entry>>,
    caption_revision: u64,
    scene: Scene,
    session: u64,
    held: Controls,
    recorded_held: Option<Controls>,
}

impl Default for Registry {
    fn default() -> Self {
        Self {
            pages: Arc::default(),
            order: Arc::clone(&STOCK_ORDER),
            caption_revision: 0,
            scene: Scene::default(),
            session: 0,
            held: Controls::default(),
            recorded_held: None,
        }
    }
}

impl Registry {
    fn strip_ready(&self) -> bool {
        self.scene.body_bound && self.scene.header_ready && self.order.len() > STOCK_PAGES.len()
    }

    // Both stock and mod jumps need a carousel. Extra tabs also need the expanded header.
    fn supports_pages(&self) -> bool {
        self.scene.body_bound && (self.order.len() == STOCK_PAGES.len() || self.scene.header_ready)
    }

    fn select_on_screen(&mut self, screen: u64, tab: Tab, now: i64) -> bool {
        screen != 0 && self.scene.screen == screen && self.supports_pages() && self.select(tab, now)
    }

    fn select(&mut self, tab: Tab, now: i64) -> bool {
        if !self.scene.can_select(now) {
            return false;
        }
        let Some((from, to)) = self.current().zip(self.position(tab)) else { return false };
        if from != to {
            self.choose_entry(self.order[to], to > from, now);
        }
        true
    }

    // The movie records the controller before pause filtering. Record a pointer's
    // destination as a named menu key, so a replay can also jump over several tabs.
    fn choose_entry(&mut self, to: Entry, right: bool, now: i64) {
        // The host can record a replay too. It alone decides whether to write the choice.
        if host_sys::movie::active() {
            let key = match to {
                Entry::Stock(page) => inspector::stock_id(page).to_owned(),
                Entry::Custom(i) => movie_page_id(&self.pages[i]),
            };
            host_sys::movie::menu(self.scene.screen, &host_sys::movie::MenuChoice::ItemKey(format!("tab:{key}")));
        }
        self.navigate(to, right, now);
    }

    fn live_action(&self, page: u64, matches: impl Fn(&FooterAction) -> bool) -> Option<u64> {
        let page = self.pages.iter().find(|p| p.key == page)?;
        page.footer
            .iter()
            .find(|a| matches(a) && a.available() && !self.scene.covered_actions.contains(&a.input_key))
            .map(|a| a.id)
    }

    fn active_page(&self, now: i64) -> Option<(u64, u64)> {
        self.scene.pose(now).page.map(|page| (self.session, page))
    }

    fn position(&self, tab: Tab) -> Option<usize> {
        self.order.iter().position(|entry| entry.tab(&self.pages) == tab)
    }

    fn current(&self) -> Option<usize> {
        let tab = self.scene.selected.map(Tab::Custom).or_else(|| self.scene.native.map(Tab::Page))?;
        self.position(tab)
    }

    fn neighbour(&self, right: bool) -> Option<Entry> {
        let next = self.current()?.checked_add_signed(if right { 1 } else { -1 })?;
        self.order.get(next).copied()
    }

    // A turn or a header rebind masks the same controls as the active page,
    // including its bound triggers. Pass no press edges while dispatch is suspended.
    fn consume_page_input(&mut self, held: u64, pressed: u64, reorder: bool) -> u64 {
        let scene = &mut self.scene;
        let Some(key) = scene.selected else { return scene.consume(held, PAGE_INPUT) };
        let mut sample =
            PagePress { buttons: pressed & (UI_INPUT | BACK), playback: scene.playback, ..PagePress::default() };
        let mut action_mask = 0;
        if let Some(page) = self.pages.iter().find(|p| p.key == key) {
            for (button, index) in page.shortcuts.iter().enumerate() {
                let Some(action) = index.and_then(|i| page.footer.get(i)).filter(|a| a.available()) else { continue };
                let bit = 1 << host_sys::input::HID_BITS[button];
                action_mask |= bit;
                if pressed & bit == 0 {
                    continue;
                }
                let covered = scene.covered_actions.contains(&action.input_key);
                if button == 0 {
                    // A covered binding still reserves Confirm. Zero is never a live input key.
                    sample.confirm = Some(if covered { 0 } else { action.input_key });
                } else if !covered {
                    sample.shortcuts.push(action.input_key);
                }
            }
        }
        // Even a covered shortcut reserves Y. A disabled or hidden one has no binding.
        sample.reorder = reorder || pressed & Y != 0 && action_mask & Y == 0;
        if sample.buttons != 0 || sample.reorder || !sample.shortcuts.is_empty() {
            scene.presses.push_back(sample);
        }
        scene.consume(held, PAGE_INPUT | action_mask | (pressed & BACK))
    }

    /// Begin a mod transition now, or wait for the game's turn to a different native layout.
    fn navigate(&mut self, to: Entry, right: bool, now: i64) -> Option<NativeJump> {
        let from = self.scene.native?;
        let (to, custom) = match to {
            Entry::Custom(i) => {
                // Preview scenes are owned by the native category, outside its UI panes.
                // Park on System so the game retires the outgoing 3D scene itself.
                (PageId::System, Some(self.pages[i].key))
            }
            Entry::Stock(to) => (to, None),
        };
        self.scene.request_turn(from, to, custom, right, now);
        self.scene.jump
    }
}

static REGISTRY: LazyLock<Mutex<Registry>> = LazyLock::new(Mutex::default);

/// Convert a native update's wall timestamp once for the whole turn. Screen liveness
/// and the mouse's unrelated menus keep their own wall timestamps.
pub(in crate::menus) fn turn_time(wall_ns: i64) -> i64 {
    lock(&REGISTRY).scene.clock.now(wall_ns)
}

/// Whether the game has the native tab, navigation and body render hooks.
pub fn pages_available() -> bool {
    ["pauseButtons.layout", "pauseButtons.screen", "pauseButtons.gone", "menu.focus", "menu.update", "pausePages.turn"]
        .into_iter()
        .chain(super::RENDER_SITES)
        .all(game_sites::placed)
}

/// Page ids are scoped to the owning mod.
pub fn valid_page_id(id: &str) -> bool {
    !id.is_empty()
        && id.len() <= 48
        && id.bytes().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == b'-' || c == b'_')
}

/// Register a tab in the chosen stock gap, in registration order within that gap.
pub fn add_page(key: u64, owner: &str, id: &str, label: &str, label_width: f32, placement: PagePlacement) -> bool {
    let mut r = lock(&REGISTRY);
    if r.pages.iter().any(|page| page.owner == owner && page.id == id) {
        return false;
    }
    Arc::make_mut(&mut r.pages).push(Page {
        key,
        owner: owner.to_owned(),
        id: id.to_owned(),
        label: label.to_owned(),
        label_width,
        label_revision: 0,
        visible: true,
        granted: true,
        gap: placement.gap(),
        footer: Arc::default(),
        shortcuts: [None; 8],
    });
    r.order = Arc::new(order(&r.pages));
    true
}

/// Update the tab and ask the header to measure the new caption.
pub fn set_page_label(key: u64, label: &str, width: f32) {
    let mut r = lock(&REGISTRY);
    let Some(i) = r.pages.iter().position(|p| p.key == key && p.label != label) else { return };
    let page = &mut Arc::make_mut(&mut r.pages)[i];
    page.label = label.to_owned();
    page.label_width = width;
    page.label_revision = page.label_revision.wrapping_add(1);
    if page.visible && page.granted {
        r.caption_revision = r.caption_revision.wrapping_add(1);
    }
}

/// Hide or restore a tab without changing its registration order or the contents it owns.
pub fn set_page_visible(key: u64, visible: bool) {
    let mut r = lock(&REGISTRY);
    let Some(i) = r.pages.iter().position(|p| p.key == key && p.visible != visible) else { return };
    Arc::make_mut(&mut r.pages)[i].visible = visible;
    r.order = Arc::new(order(&r.pages));
    if !visible {
        detach(&mut r.scene, key);
    }
}

/// Remove a tab and its footer when its handle is released.
pub fn remove_page(key: u64) {
    remove_pages(|page| page.key == key);
}

/// Remove all of a stopping mod's tabs and footers in one registry update.
pub fn remove_owner(owner: &str) {
    remove_pages(|page| page.owner == owner);
}

fn remove_pages(remove: impl Fn(&Page) -> bool) {
    let mut r = lock(&REGISTRY);
    let Registry { pages, scene, order: tabs, .. } = &mut *r;
    Arc::make_mut(pages).retain(|page| {
        if remove(page) {
            detach(scene, page.key);
            return false;
        }
        true
    });
    *tabs = Arc::new(order(pages));
}

/// Suspend a mod's registrations together, preserving its own visibility choices for a later grant.
pub fn set_owner_grant(owner: &str, granted: bool) {
    let mut r = lock(&REGISTRY);
    let Registry { pages, scene, order: tabs, .. } = &mut *r;
    if !pages.iter().any(|p| p.owner == owner && p.granted != granted) {
        return;
    }
    for page in Arc::make_mut(pages).iter_mut().filter(|p| p.owner == owner) {
        page.granted = granted;
        if !granted {
            detach(scene, page.key);
        }
    }
    *tabs = Arc::new(order(pages));
}

/// A hidden tab leaves navigation and the carousel just like a released tab.
fn detach(scene: &mut Scene, key: u64) {
    scene.jump.take_if(|jump| jump.custom == Some(key));
    // The outgoing page may still own the body during the first half of a turn.
    if scene.motion.as_ref().is_some_and(|motion| motion.from.page == Some(key)) {
        scene.motion = None;
    }
    if scene.selected == Some(key) {
        let visiting = scene.visit != 0;
        scene.release_body();
        if visiting {
            let now = scene.now();
            scene.restore_stock(now);
        }
    }
}

/// Why an action cannot be registered on a pause page.
#[derive(Debug, Clone, Copy, Eq, PartialEq)]
pub enum FooterActionError {
    /// The page has already been released.
    PageGone,
    /// The binding is reserved by the pause menu.
    Reserved,
    /// Another action on this page already uses the binding.
    Duplicate,
}

/// Add a selectable action, optionally with a direct shortcut.
pub fn add_footer_action(page: u64, id: u64, button: Option<u8>, label: &str) -> Result<(), FooterActionError> {
    if button.is_some_and(|b| !matches!(b, 0 | 2 | 3 | 6 | 7)) {
        return Err(FooterActionError::Reserved);
    }
    let mut r = lock(&REGISTRY);
    let page = Arc::make_mut(&mut r.pages).iter_mut().find(|p| p.key == page).ok_or(FooterActionError::PageGone)?;
    if let Some(b) = button {
        let shortcut = &mut page.shortcuts[usize::from(b)];
        if shortcut.is_some() {
            return Err(FooterActionError::Duplicate);
        }
        *shortcut = Some(page.footer.len());
    }
    Arc::make_mut(&mut page.footer).push(FooterAction {
        id,
        input_key: next_input_key(),
        button,
        label: label.to_owned(),
        visible: true,
        enabled: true,
    });
    Ok(())
}

/// Update the action in place. A disabled or hidden action loses any unhandled press.
pub fn change_footer_action(page: u64, id: u64, change: FooterChange<'_>) {
    let mut r = lock(&REGISTRY);
    if let Some(page) = Arc::make_mut(&mut r.pages).iter_mut().find(|p| p.key == page)
        && page.change_action(id, change)
    {
        r.scene.footer_presses.retain(|&press| press != id);
    }
}

/// Remove a footer action and discard any unhandled press.
pub fn remove_footer_action(page: u64, id: u64) {
    let mut r = lock(&REGISTRY);
    if let Some(page) = Arc::make_mut(&mut r.pages).iter_mut().find(|p| p.key == page) {
        Arc::make_mut(&mut page.footer).retain(|a| a.id != id);
        page.rebuild_shortcuts();
    }
    r.scene.footer_presses.retain(|&press| press != id);
}

/// Take page footer actions and the visit that produced them under the same lock.
pub fn take_footer_presses() -> (u64, Vec<u64>) {
    let mut r = lock(&REGISTRY);
    (r.scene.visit, std::mem::take(&mut r.scene.footer_presses))
}

/// An earlier callback may have disabled the action or left and reopened the same page.
pub fn footer_action_available(visit: u64, page: u64, id: u64) -> bool {
    // The game can keep the selected tab cached after a listener closes the menu.
    if visit == 0 || !menu_open() || crate::menus::pause_page_covered() {
        return false;
    }
    let mut r = lock(&REGISTRY);
    let now = r.scene.now();
    r.scene.visit == visit && r.scene.input_page(now) == Some(page) && r.live_action(page, |a| a.id == id).is_some()
}

/// Queue a click or focused confirmation from the shared footer. Delayed input from an
/// outgoing or released page is discarded.
pub fn activate_footer_action(visit: u64, input_key: u64) {
    if crate::menus::pause_page_covered() || !menu_open() {
        return;
    }
    activate_open_footer(visit, input_key);
}

fn activate_open_footer(visit: u64, input_key: u64) {
    let mut r = lock(&REGISTRY);
    let now = r.scene.now();
    if r.scene.visit == visit
        && let Some(page) = r.scene.input_page(now)
        && let Some(id) = r.live_action(page, |a| a.input_key == input_key)
    {
        r.scene.footer_presses.push(id);
    }
}

/// Each covered pair identifies the visit and the displayed action's current input key.
pub fn set_covered_actions(covered: &[(u64, u64)]) {
    let mut r = lock(&REGISTRY);
    let scene = &mut r.scene;
    let live = scene.selected.is_some() && scene.visit != 0;
    scene.covered_actions.clear();
    if live {
        scene.covered_actions.extend(covered.iter().filter_map(|&(visit, key)| (visit == scene.visit).then_some(key)));
    }
}

pub(super) struct Tabs {
    pub(super) pages: Arc<Vec<Page>>,
    pub(super) order: Arc<Vec<Entry>>,
    pub(super) custom: Option<u64>,
    pub(super) caption_revision: u64,
}

pub(super) fn tabs() -> Tabs {
    let r = lock(&REGISTRY);
    let order = if r.scene.body_bound { &r.order } else { &*STOCK_ORDER };
    Tabs {
        pages: Arc::clone(&r.pages),
        order: Arc::clone(order),
        custom: r.scene.selected,
        caption_revision: r.caption_revision,
    }
}

pub(in crate::menus) fn started(screen: u64) {
    let mut r = lock(&REGISTRY);
    // The game can reuse the same screen address on the next opening.
    r.session = r.session.wrapping_add(1);
    r.scene = Scene { screen, ..Scene::default() };
}

pub(in crate::menus) fn gone(screen: u64) {
    let mut r = lock(&REGISTRY);
    if r.scene.screen == screen {
        r.scene = Scene::default();
    }
}

pub(in crate::menus) fn header_ready(ready: bool) {
    lock(&REGISTRY).scene.header_ready = ready;
}

pub(in crate::menus) fn take_cue() -> Option<bool> {
    lock(&REGISTRY).scene.cue.take()
}

/// A replacement body can keep stock focus and turns without the panes that advance
/// a hosted transition. Leave the game on its current category until a body binds.
pub(super) fn unbound(screen: u64, destination: Option<PageId>) {
    let mut r = lock(&REGISTRY);
    let s = &mut r.scene;
    if s.screen != screen {
        return;
    }
    s.native = destination;
    s.painted_native = None;
    s.last_native_turn = None;
    if s.body_bound {
        s.body_bound = false;
        s.reopen_updates = 0;
        s.header_ready = false;
        s.settled = false;
        s.body_animation = None;
        s.jump.take_if(|jump| jump.custom.is_some());
        s.return_to = None;
        s.release_body();
    }
}

/// The game replaced the parked category without a turn. Retire the old visit
/// before placing the new body, without starting a second animation or sound.
pub(super) fn refocus(screen: u64, page: PageId) {
    let mut r = lock(&REGISTRY);
    let scene = &mut r.scene;
    if scene.screen == screen {
        scene.native = Some(page);
        scene.return_to = None;
        scene.last_native_turn = None;
        scene.jump = None;
        scene.stock_click = None;
        scene.release_body();
    }
}

pub(in crate::menus) fn native(
    screen: u64,
    selected: Option<PageId>,
    settled: Option<PageId>,
    animation: Option<(f32, f32)>,
    now: i64,
) {
    let mut r = lock(&REGISTRY);
    let s = &mut r.scene;
    if s.screen != screen {
        return;
    }
    s.body_bound = true;
    s.native = selected;
    s.body_animation = animation;
    if s.manager_closed {
        // Closing frames can still paint the old category after the manager lets go.
        s.reopen_updates = if manager_open() == Some(false) { 0 } else { s.reopen_updates.saturating_add(1) };
    }
    s.settled = settled.is_some();
    if s.motion.as_ref().is_some_and(|m| m.progress(now) >= 1.0) {
        s.motion = None;
    }
    s.expire_jump(now);
}

/// Tie a click that crosses between stock and mod content to the native turn's handoff.
pub(super) fn native_turn(screen: u64, from: PageId, step: PageId, now: i64) -> PageId {
    let mut r = lock(&REGISTRY);
    if r.scene.screen == screen { r.scene.native_turn(from, step, now) } else { step }
}

/// Keep a delayed click in the same scene as the turn it will request.
pub(in crate::menus) fn queue_stock_click(screen: u64, to: PageId, now: i64) {
    let mut r = lock(&REGISTRY);
    if r.scene.screen == screen && !r.scene.manager_closed {
        r.scene.stock_click = Some((to, now));
    }
}

#[cfg(test)]
pub(in crate::menus) fn waiting_for_stock_click() -> bool {
    lock(&REGISTRY).scene.stock_click.is_some()
}

pub(in crate::menus) fn advance_stock_click(screen: u64, from: PageId, ready: bool, now: i64) {
    let mut r = lock(&REGISTRY);
    if r.scene.screen != screen {
        return;
    }
    let Some((to, at)) = r.scene.stock_click else { return };
    if from == to || now - at > 4_000_000_000 {
        r.scene.stock_click = None;
    } else if ready && r.scene.native == Some(from) && r.scene.jump.is_none() {
        r.scene.stock_click = None;
        r.choose_entry(Entry::Stock(to), direction(from, to).is_gt(), now);
    }
}

/// The page and phase to apply to the pause body's native layers on this update.
pub(super) struct BodyPose {
    pub(super) custom: bool,
    pub(super) slide: Option<f32>,
    pub(super) opacity: Option<f32>,
}

pub(super) fn update_body_pose(shown: PageId, progress: f32, now: i64) -> BodyPose {
    let mut r = lock(&REGISTRY);
    r.scene.painted_native = Some(shown);
    if let Some(Motion { clock: Clock::Native(phase), .. }) = &mut r.scene.motion {
        *phase = progress;
    }
    let pose = r.scene.pose(now);
    let custom = pose.page.is_some();
    let moving = r.scene.motion.is_some();
    BodyPose { custom, slide: moving.then_some(pose.slide), opacity: moving.then_some(pose.opacity) }
}

// A movie key has 63 bytes including "tab:". Use the fixed FNV-1a hashes of both names
// so even the longest ids fit. A live inspector token is valid only in its original session.
fn movie_page_id(page: &Page) -> String {
    use crate::layouts::name_hash;
    format!("mod:{:016x}:{:016x}", name_hash(&page.owner), name_hash(&page.id))
}

pub(in crate::menus) fn replay_tab(screen: u64, key: &str, now: i64) -> bool {
    let mut r = lock(&REGISTRY);
    let tab = if let Some(stock) = STOCK_PAGES.iter().find(|page| inspector::stock_id(page.id) == key) {
        Tab::Page(stock.id)
    } else {
        // Refuse ambiguous identities and old numeric handles. Never guess which mod should receive input.
        let mut matches = r.pages.iter().filter(|page| movie_page_id(page) == key);
        let Some(page) = matches.next() else { return false };
        if matches.next().is_some() {
            return false;
        }
        Tab::Custom(page.key)
    };
    r.select_on_screen(screen, tab, now)
}

/// A caption click chooses the visible tab directly, using the same order as the shoulder buttons.
/// A false result leaves the stock-only menu's click handling in place.
pub(in crate::menus) fn choose(screen: u64, tab: Tab, now: i64) -> bool {
    let mut r = lock(&REGISTRY);
    if r.scene.screen != screen || !r.strip_ready() {
        return false;
    }
    r.select(tab, now);
    true
}

fn with_pointer_visit(visit: u64, handle: impl FnOnce(&mut Registry, i64)) {
    if host_sys::movie::playing() || !super::header::template_visible() || crate::menus::pause_page_covered() {
        return;
    }
    let mut r = lock(&REGISTRY);
    let now = r.scene.now();
    if r.scene.visit == visit && r.scene.input_page(now).is_some() {
        handle(&mut r, now);
    }
}

/// Turn one tab when the hosted pause page leaves a wheel notch unclaimed.
pub fn wheel_turn(visit: u64, right: bool) {
    with_pointer_visit(visit, |r, now| {
        if let Some(to) = r.neighbour(right) {
            r.choose_entry(to, right, now);
        }
    });
}

/// Use the game's regular Back after the UI has checked foreground windows.
pub fn pointer_back(visit: u64) {
    with_pointer_visit(visit, |_, _| host_sys::input::tap(crate::menus::BACK_TAP));
}

/// Return Back to the game only after the UI has handled all earlier presses.
pub fn controller_back(visit: u64) {
    // filter_for_screen checks visibility again on each read, including the first
    // one after a drawing stall when the overlay may not have been refreshed yet.
    if manager_open() == Some(false) || crate::menus::pause_page_covered() {
        return;
    }
    let mut r = lock(&REGISTRY);
    let scene = &mut r.scene;
    let now = scene.now();
    if scene.visit == visit && scene.input_page(now).is_some() {
        scene.native_back = Some(BackPulse::Pending);
    }
}

// game_menu_input's playback flags. A skipped tick must cancel the prior
// capture before a new Confirm can open another one.
const CANCEL_AFTER: i32 = 1;
const CANCEL_BEFORE: i32 = 2;

/// Receives the native controller word before the game reads it. Return the native buttons
/// and whether to withhold the left stick from the native screen for this read.
/// `hosted` tells whether the renderer ticks the UI that handles presses on a mod page.
pub fn filter_buttons(
    buttons: u64,
    playback: bool,
    cancel: i32,
    left: u64,
    reorder: bool,
    hosted: bool,
) -> (u64, bool) {
    let wall = host_sys::time::now_ns();
    route_read(Controls { buttons, left, reorder }, super::header::input_active(wall), wall, playback, cancel, hosted)
}

#[cfg(test)]
pub(in crate::menus) fn filter_for_screen(held: u64, visible: bool, wall_ns: i64) -> u64 {
    route_read(Controls { buttons: held, ..Controls::default() }, visible, wall_ns, host_sys::movie::playing(), 0, true)
        .0
}

fn route_read(input: Controls, visible: bool, wall_ns: i64, playback: bool, cancel: i32, hosted: bool) -> (u64, bool) {
    let mut r = lock(&REGISTRY);
    // The host chose this sample's source before merging it. A later movie
    // start or stop cannot move the sample into the other button history.
    let previous = if playback {
        r.recorded_held.replace(input).unwrap_or_default()
    } else {
        r.recorded_held = None;
        r.scene.consumed_input[1] = ConsumedInput::default();
        std::mem::replace(&mut r.held, input)
    };
    if !visible || r.scene.manager_closed {
        r.scene.close_input();
        return (input.buttons, false);
    }
    r.scene.reopen_input();
    r.scene.sync_playback(playback);
    let (buttons, mask_left) = route_open_read(&mut r, input, previous, wall_ns, cancel, hosted);
    // System saw neutral axes while the page owned the stick. Don't give it a fresh
    // tilt when a turn, hide or release hands the native page its controls back.
    let consumed = &mut r.scene.consumed_input[usize::from(playback)];
    consumed.left = input.left != 0 && (mask_left || consumed.left);
    (buttons, mask_left || consumed.left)
}

fn route_open_read(
    r: &mut Registry,
    input: Controls,
    previous: Controls,
    wall_ns: i64,
    cancel: i32,
    hosted: bool,
) -> (u64, bool) {
    let playback = r.scene.playback;
    let pressed = input.buttons & !previous.buttons;
    let consumed = &mut r.scene.consumed_input[usize::from(playback)];
    consumed.buttons &= input.buttons;
    let held = input.buttons & !consumed.buttons;
    if crate::menus::pause_page_covered() {
        r.scene.cover_input();
        return (held, false);
    }
    if hosted && r.scene.covered {
        // The native cover has gone, but the body has yet to reclaim input.
        // Keep its controls away from the parked System category until then.
        return (r.consume_page_input(held, 0, false), true);
    }
    let now = r.scene.clock.now(wall_ns);
    let ready = r.strip_ready();
    // Deliver a synthetic shoulder only to this menu, even if the last mod page
    // just disappeared. A global host tap would survive closing the menu.
    r.scene.expire_jump(now);
    r.scene.restore_stock(now);
    if let Some(jump) = &mut r.scene.jump {
        let start = *jump.first_read.get_or_insert(now);
        let shoulder = if direction(jump.from, jump.to).is_gt() { R } else { L };
        let synthetic = if now - start < SHOULDER_NS { shoulder } else { 0 };
        let consume_left = jump.custom.is_some() || r.scene.custom_controls_active(now);
        return (r.consume_page_input(held, 0, false) | synthetic, consume_left);
    }
    // Replacing the header leaves System parked behind the custom body. Keep
    // masking its controls and bound shortcuts, but dispatch nothing until ready.
    if r.order.len() == STOCK_PAGES.len() || (!ready && !r.scene.custom_controls_active(now)) {
        return (held, false);
    }
    let active = r.scene.selected;
    let reorder = active.is_some() && input.reorder && !previous.reorder;
    let can_turn = ready && r.scene.can_turn(now);
    let right = pressed & R != 0;
    if ready
        && pressed & (L | R) != 0
        && let Some(to) = r.neighbour(right)
        && (active.is_some() || matches!(to, Entry::Custom(_)))
    {
        let remaining = r.consume_page_input(held, 0, false);
        if r.scene.can_select(now) {
            r.navigate(to, right, now);
        }
        return (remaining, true);
    }
    if active.is_none() && can_turn {
        return (held, false);
    }
    // With no UI tick there is nobody to consume a press or return a Back pulse.
    // Mask the parked category's shortcuts as usual but let the native menu see Back.
    let deliver = hosted && r.scene.input_page(now).is_some();
    if deliver && playback && cancel & CANCEL_BEFORE != 0 {
        r.scene.presses.push_back(PagePress { playback, cancel: true, ..PagePress::default() });
    }
    // Keep the stick separate until this point so a native page never receives synthetic
    // D-pad bits. As with the physical D-pad, one deflection supplies one navigation edge.
    let direction = if held & DIRECTIONS == 0 { input.left & !previous.left & DIRECTIONS } else { 0 };
    let edges = if deliver { pressed | direction } else { 0 };
    let native = r.consume_page_input(held, edges, deliver && reorder);
    // An editor can have been opened by this very sample. Its recorded cancel
    // comes after that press and before navigation from any subsequent sample.
    if deliver && playback && cancel & CANCEL_AFTER != 0 {
        r.scene.presses.push_back(PagePress { playback, cancel: true, ..PagePress::default() });
    }
    let buttons = if deliver { native | r.scene.back_word(now) } else { native };
    (buttons, r.scene.custom_controls_active(now))
}

impl super::OverlayState {
    /// Only a new visible present can return input to a previously covered page.
    pub fn hosted_page(self) -> Option<HostedPage> {
        if self == Self::Hidden {
            return None;
        }
        let mut r = lock(&REGISTRY);
        if self == Self::Visible {
            r.scene.covered = false;
        }
        page_snapshot(&mut r)
    }

    /// Give each controller read its own UI tick. A drawing stall keeps the queue
    /// and the input source of its first command until the same visit is visible.
    pub fn page_press(self, visit: Option<u64>) -> PagePress {
        let mut r = lock(&REGISTRY);
        let scene = &mut r.scene;
        if self == Self::Hidden {
            scene.cover_input();
            return PagePress::default();
        }
        if visit.is_none() {
            scene.clear_page_input();
            return PagePress::default();
        }
        if visit != Some(scene.visit) {
            return PagePress::default();
        }
        let playback = host_sys::movie::playing();
        if self == Self::Stalled {
            scene.sync_playback(playback);
            let source = scene.presses.front().map_or(playback, |p| p.playback);
            return PagePress { playback: source, ..PagePress::default() };
        }
        scene.next_press(playback)
    }
}

/// A native screen or the shell can cover the page before the next renderer present.
pub fn cover_input() {
    lock(&REGISTRY).scene.cover_input();
}

// The game can keep both the screen and its selected tab alive across a close.
// Check the pause manager independently of the overlay, which can rebind on a resize.
pub(super) fn manager_open() -> Option<bool> {
    use crate::pause::PauseType;
    const MENU: u32 = PauseType::PreGame.bit() | PauseType::Game.bit() | PauseType::PostGame.bit();
    crate::pause::types().map(|held| held & MENU != 0)
}

// Call outside REGISTRY because the fallback takes the header lock first.
fn menu_open() -> bool {
    manager_open().unwrap_or_else(|| super::header::overlay_visible(true))
}

/// The pause session and registration hosting the body at the carousel handoff.
/// A pending turn, a temporary overlay or a header resize does not replace the body.
#[must_use]
pub fn active_page() -> Option<(u64, u64)> {
    let active = {
        let mut r = lock(&REGISTRY);
        if r.scene.manager_closed {
            return None;
        }
        let now = r.scene.now();
        r.active_page(now)?
    };
    menu_open().then_some(active)
}

/// Sample the lifecycle once per script frame. The selected tab can already own
/// input before its first enter event, or while another page is sliding out.
/// A cached screen can close and reopen entirely between controller reads.
#[must_use]
pub fn step_page() -> Option<(u64, u64)> {
    let (active, owner, on_open, on_close, reopening) = {
        let mut r = lock(&REGISTRY);
        if r.scene.screen == 0 {
            return None;
        }
        let now = r.scene.now();
        let active = r.active_page(now);
        let scene = &r.scene;
        let pending = scene.jump.is_some() || scene.stock_click.is_some();
        let restore = scene.selected.is_none() && scene.return_to.is_some() && !pending;
        if active.is_none() && scene.selected.is_none() && !pending && !restore && !scene.manager_closed {
            return None;
        }
        let owner = (r.session, scene.selected, scene.visit);
        let on_open = scene.manager_closed || scene.input_closed || restore;
        // A reopen can be cancelled before the cached page becomes visible.
        let on_close = !scene.manager_closed || pending || scene.reopen_updates != 0;
        // A renderer-free menu has no native body to wait for.
        let reopening = (scene.manager_closed && active.is_some() && scene.painted_native.is_some())
            .then_some((scene.screen, scene.reopening_body_ready()));
        (active, owner, on_open, on_close, reopening)
    };
    let open = menu_open();
    if open && reopening.is_some_and(|(screen, ready)| !ready || !super::header::body_visible(screen)) {
        return None;
    }
    if (open && on_open) || (!open && on_close) {
        // The input thread may have moved on while the registry was unlocked.
        let mut r = lock(&REGISTRY);
        if (r.session, r.scene.selected, r.scene.visit) == owner {
            r.scene.manager_closed = !open;
            if open {
                r.scene.reopen_input();
                let now = r.scene.now();
                r.scene.restore_stock(now);
            } else {
                r.scene.reopen_updates = 0;
                r.scene.close_input();
            }
        }
    }
    active.filter(|_| open)
}

/// Only an interactive, uncovered visit can receive a delayed widget callback.
#[must_use]
pub fn active_visit() -> Option<u64> {
    if !menu_open() || crate::menus::pause_page_covered() {
        return None;
    }
    let mut r = lock(&REGISTRY);
    let now = r.scene.now();
    r.scene.input_page(now)?;
    Some(r.scene.visit)
}

/// Display identity at the carousel handoff, or zero for a native body.
#[must_use]
pub fn displayed_page() -> u64 {
    // Draw hooks follow the pose even during the native open and close animations.
    let mut r = lock(&REGISTRY);
    let now = r.scene.now();
    r.scene.pose(now).display
}

/// Whether the native category's stock controls should be parked offscreen.
pub fn show_custom_body() -> bool {
    displayed_page() != 0
}

/// Whether tab-specific native controls should yield to a registered pause page.
/// Protects both the selected tab and the outgoing hosted content until its handoff.
#[must_use]
pub fn custom_controls_active() -> bool {
    let mut r = lock(&REGISTRY);
    let now = r.scene.now();
    r.scene.custom_controls_active(now)
}

/// The content the pause menu is hosting on this present.
pub struct HostedPage {
    /// The page's registry key.
    pub key: u64,
    /// Opaque display identity of this body, including the outgoing half of a turn.
    pub display: u64,
    /// Input identity of this visit, even when the same registration is selected more than once.
    pub visit: u64,
    /// Footer actions, shared until the page changes its registrations.
    pub footer: Arc<Vec<FooterAction>>,
    /// Whether this frame accepts input.
    pub interactive: bool,
    /// The mod that owns the page.
    pub owner: String,
    /// The id the mod used to mount its content.
    pub id: String,
    /// Horizontal displacement as a fraction of the carousel's page-to-page distance.
    pub slide: f32,
    /// The native open/close animation's vertical displacement in canvas units.
    pub y: f32,
    /// The page's opacity for this frame.
    pub opacity: f32,
}

/// The renderer uses the same transition phase as the native pause body.
pub fn hosted_page() -> Option<HostedPage> {
    page_snapshot(&mut lock(&REGISTRY))
}

fn page_snapshot(r: &mut Registry) -> Option<HostedPage> {
    let now = r.scene.now();
    let pose = r.scene.pose(now);
    let key = pose.page?;
    let page = r.pages.iter().find(|p| p.key == key)?;
    Some(HostedPage {
        key,
        display: pose.display,
        visit: r.scene.visit,
        footer: Arc::clone(&page.footer),
        interactive: r.scene.input_page(now) == Some(key),
        owner: page.owner.clone(),
        id: page.id.clone(),
        slide: pose.slide,
        y: r.scene.body_animation.map_or(0.0, |(_, y)| y),
        opacity: r.scene.opacity(pose),
    })
}

/// Whether the mod has registered an id it can mount into the pause body.
#[must_use]
pub fn owns_page(owner: &str, id: &str) -> bool {
    lock(&REGISTRY).pages.iter().any(|page| page.owner == owner && page.id == id)
}

#[cfg(test)]
mod tests {
    use super::super::OverlayState;
    use super::*;
    use PageId::{Collection, Equipment, Items, System};
    use PagePlacement::{After, Before};

    fn next_page_press(visit: Option<u64>) -> PagePress {
        OverlayState::Visible.page_press(visit)
    }

    fn stock_turn(screen: u64, from: PageId, to: PageId, now: i64) {
        queue_stock_click(screen, to, now);
        advance_stock_click(screen, from, true, now);
    }

    fn page(key: u64, placement: PagePlacement) -> Page {
        Page {
            key,
            owner: "test".into(),
            id: key.to_string(),
            label: key.to_string(),
            label_width: 100.0,
            label_revision: 0,
            visible: true,
            granted: true,
            gap: placement.gap(),
            footer: Arc::default(),
            shortcuts: [None; 8],
        }
    }

    #[test]
    fn lifecycle_follows_the_body_handoff_even_when_the_header_rebinds() {
        let mut r = Registry { session: 8, ..Registry::default() };
        r.scene.change(Some(5), true, Clock::Timed, 0);
        // Sample one 60 Hz update before the handoff, outside the easing curve's f32 rounding.
        assert_eq!(r.active_page(SLIDE_HANDOFF_NS - 1_000_000_000 / 60), None);
        assert_eq!(r.active_page(SLIDE_HANDOFF_NS), Some((8, 5)));
        r.scene.change(Some(6), true, Clock::Timed, TURN_READY_NS);
        r.scene.header_ready = false;
        assert_eq!(r.active_page(TURN_READY_NS), Some((8, 5)));
        assert_eq!(r.active_page(TURN_READY_NS + SLIDE_HANDOFF_NS), Some((8, 6)));
        r.scene.change(None, false, Clock::Native(0.49), SLIDE_END_NS);
        assert_eq!(r.active_page(SLIDE_END_NS), Some((8, 6)));
        r.scene.motion.as_mut().unwrap().clock = Clock::Native(0.5);
        assert_eq!(r.active_page(SLIDE_END_NS), None);
    }

    #[test]
    fn a_slow_present_keeps_repeated_pad_edges_in_order_for_one_visit() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        started(31);
        native(31, Some(System), Some(System), None, 0);
        header_ready(true);
        assert!(add_page(131, "test", "queued", "Queued", 100.0, After(System)));
        assert!(choose(31, Tab::Custom(131), 0));
        let visit = lock(&REGISTRY).scene.visit;
        let down = 1 << host_sys::input::HID_BITS[15];
        for held in [0, down, down, 0, down, 0, 1, 0] {
            assert_eq!(filter_for_screen(held, true, SLIDE_END_NS), 0);
        }
        assert_eq!(next_page_press(Some(visit + 1)).buttons, 0);
        let next = || next_page_press(Some(visit)).buttons;
        assert_eq!([next(), next(), next(), next()], [down, down, 1, 0]);
        remove_page(131);
        gone(31);
    }

    #[test]
    fn a_page_without_ui_ticks_forwards_back_and_does_not_queue_live_or_replayed_input() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 28;
        started(screen);
        native(screen, Some(System), Some(System), None, 0);
        header_ready(true);
        assert!(add_page(118, "test", "choice", "Choice", 100.0, After(System)));
        assert!(choose(screen, Tab::Custom(118), 0));
        native(screen, Some(System), Some(System), None, SLIDE_END_NS);
        for playback in [false, true] {
            let read = |buttons| {
                route_read(
                    Controls { buttons, ..Default::default() },
                    true,
                    SLIDE_END_NS,
                    playback,
                    CANCEL_AFTER,
                    false,
                )
            };
            read(0);
            assert_eq!(read(BACK | 1).0, BACK);
            assert_eq!(read(BACK).0, BACK);
            assert_eq!(read(0).0, 0);
            assert!(lock(&REGISTRY).scene.presses.is_empty());
        }
        remove_page(118);
        gone(screen);
    }

    #[test]
    fn pending_navigation_precedes_bound_confirm_and_back_even_without_a_present() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 28;
        started(screen);
        native(screen, Some(System), Some(System), None, 0);
        header_ready(true);
        assert!(add_page(118, "test", "choice", "Choice", 100.0, After(System)));
        add_footer_action(118, 17, Some(0), "Okay").unwrap();
        assert!(choose(screen, Tab::Custom(118), 0));
        native(screen, Some(System), Some(System), None, SLIDE_END_NS);
        let visit = lock(&REGISTRY).scene.visit;
        let read = |word| filter_for_screen(word, true, SLIDE_END_NS);
        let down = 1 << host_sys::input::HID_BITS[15];
        for held in [0, down, 0, 1, 0, BACK, BACK, 0] {
            assert_eq!(read(held), 0, "Back cannot reach System ahead of the UI");
        }
        assert_eq!(next_page_press(Some(visit)).buttons, down);
        let confirm = next_page_press(Some(visit));
        assert_eq!(confirm.buttons, 1);
        assert!(confirm.confirm.is_some());
        assert_eq!(next_page_press(Some(visit)).buttons, BACK);
        assert_eq!(next_page_press(Some(visit)).buttons, 0);
        assert_eq!(take_footer_presses(), (visit, vec![]));
        change_footer_action(118, 17, FooterChange::Enabled(false));
        change_footer_action(118, 17, FooterChange::Enabled(true));
        activate_open_footer(visit, confirm.confirm.unwrap());
        assert!(take_footer_presses().1.is_empty(), "the old shortcut cannot activate the restored binding");
        controller_back(visit + 1);
        assert_eq!(read(0), 0, "another visit cannot return Back to the game");
        controller_back(visit);
        assert_eq!(read(0), BACK);
        assert_eq!(filter_for_screen(0, true, SLIDE_END_NS + 80_000_000), 0);
        assert_eq!(next_page_press(Some(visit)).buttons, 0, "the native pulse is not queued again");
        remove_page(118);
        gone(screen);
    }

    #[test]
    fn live_and_recorded_presses_have_separate_edges_and_release_masks() {
        use host_sys::fake;

        let _alone = lock(&crate::menus::PAUSE_TESTS);
        fake::reset();
        started(31);
        native(31, Some(System), Some(System), None, 0);
        header_ready(true);
        assert!(add_page(131, "test", "queued", "Queued", 100.0, After(System)));
        assert!(choose(31, Tab::Custom(131), 0));
        native(31, Some(System), Some(System), None, SLIDE_END_NS);
        let visit = lock(&REGISTRY).scene.visit;
        let read = |word| assert_eq!(filter_for_screen(word, true, SLIDE_END_NS), 0);
        let next = || next_page_press(Some(visit));
        let down = 1 << host_sys::input::HID_BITS[15];
        read(0);
        read(down);
        fake::set_movie(fake::MovieState { active: true, playing: true, ..Default::default() });
        assert_eq!(next().buttons, 0, "the presenter can see playback first");
        read(down);
        read(down);
        assert_eq!(next().buttons, down);
        assert_eq!(next().buttons, 0);
        read(BACK);
        fake::set_movie(fake::MovieState::default());
        read(down | BACK);
        let stalled = OverlayState::Stalled.page_press(Some(visit));
        assert!(stalled.playback, "a stall must not end playback ahead of the queued Back");
        assert_eq!(stalled.buttons, 0);
        let tape = next();
        assert!(tape.playback);
        assert_eq!(tape.buttons, BACK);
        let live = next();
        assert!(!live.playback);
        assert_eq!(live.buttons, BACK, "the original live Down is still held");
        read(0);
        read(down);
        assert_eq!(next().buttons, down);
        remove_page(131);
        gone(31);
        fake::reset();
    }

    #[test]
    fn the_last_recorded_read_precedes_the_first_live_read() {
        let mut scene = Scene::default();
        scene.presses.push_back(PagePress { buttons: 1, ..PagePress::default() });
        scene.sync_playback(true);
        assert!(scene.presses.is_empty());
        scene.presses.push_back(PagePress { buttons: BACK, playback: true, ..PagePress::default() });
        scene.sync_playback(false);
        scene.presses.push_back(PagePress { buttons: 1, ..PagePress::default() });
        let recorded = scene.next_press(false);
        assert_eq!((recorded.buttons, recorded.playback), (BACK, true));
        let live = scene.next_press(false);
        assert_eq!((live.buttons, live.playback), (1, false));
        assert_eq!(scene.next_press(false).buttons, 0);
    }

    #[test]
    fn covering_a_page_retires_body_and_footer_input_without_a_new_display() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        host_sys::fake::reset();
        let screen = 32;
        crate::menus::pause_scene_started(screen);
        header_ready(true);
        native(screen, Some(System), Some(System), None, 0);
        assert!(add_page(132, "test", "cover", "Cover", 100.0, After(System)));
        add_footer_action(132, 20, None, "Read").unwrap();
        assert!(choose(screen, Tab::Custom(132), 0));
        host_sys::fake::advance(SLIDE_END_NS);
        let now = host_sys::time::now_ns().max(crate::player::seen_ns().unwrap_or_default());
        super::super::header::update(&mut crate::call::OwnThread, screen, crate::layout::menus::PAUSE_BODY_VTABLE, now);
        native(screen, Some(System), Some(System), None, now);
        let before = hosted_page().unwrap();
        let key = before.footer[0].input_key;
        assert_eq!(active_visit(), Some(before.visit));
        activate_open_footer(before.visit, key);
        controller_back(before.visit);
        OverlayState::Hidden.page_press(None);
        assert_eq!(active_visit(), None);
        assert!(take_footer_presses().1.is_empty());
        let after = OverlayState::Visible.hosted_page().unwrap();
        assert_eq!(before.display, after.display);
        assert_ne!(before.visit, after.visit);
        assert_eq!(active_visit(), Some(after.visit));
        activate_open_footer(before.visit, key);
        controller_back(before.visit);
        assert!(take_footer_presses().1.is_empty());
        assert_eq!(filter_for_screen(0, true, now), 0);
        activate_open_footer(after.visit, key);
        assert_eq!(take_footer_presses(), (after.visit, vec![20]));
        remove_page(132);
        crate::menus::pause_scene_gone(screen);
        host_sys::fake::reset();
    }

    #[test]
    fn a_transparent_pause_page_masks_shortcuts_until_a_fresh_visible_press() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        host_sys::fake::reset();
        let screen = 30;
        crate::menus::pause_scene_started(screen);
        header_ready(true);
        native(screen, Some(System), Some(System), None, 0);
        assert!(add_page(125, "test", "fade", "Fade", 100.0, After(System)));
        add_footer_action(125, 19, Some(2), "Details").unwrap();
        assert!(choose(screen, Tab::Custom(125), 0));
        host_sys::fake::advance(SLIDE_END_NS);
        let now = host_sys::time::now_ns().max(crate::player::seen_ns().unwrap_or_default());
        super::super::header::update(&mut crate::call::OwnThread, screen, crate::layout::menus::PAUSE_BODY_VTABLE, now);
        let fade = |alpha| native(screen, Some(System), Some(System), Some((alpha, 0.0)), now);
        let shortcut = 1 << host_sys::input::HID_BITS[2];
        filter_for_screen(0, false, now);
        fade(0.0);
        let read = |word| filter_for_screen(word, true, now);
        assert_eq!(read(shortcut), 0);
        let page = hosted_page().unwrap();
        assert!(!page.interactive);
        activate_open_footer(page.visit, page.footer[0].input_key);
        assert!(take_footer_presses().1.is_empty());
        fade(0.5);
        assert_eq!(read(shortcut), 0);
        assert!(next_page_press(Some(page.visit)).shortcuts.is_empty());
        assert!(take_footer_presses().1.is_empty());
        for _ in 0..2 {
            read(0);
            assert_eq!(read(shortcut), 0);
            let press = next_page_press(Some(page.visit));
            assert_eq!(press.shortcuts, [page.footer[0].input_key]);
            activate_open_footer(page.visit, press.shortcuts[0]);
        }
        assert_eq!(take_footer_presses(), (page.visit, vec![19, 19]));
        assert!(footer_action_available(page.visit, 125, 19));
        fade(0.0);
        assert!(!footer_action_available(page.visit, 125, 19));
        read(0);
        remove_page(125);
        crate::menus::pause_scene_gone(screen);
        host_sys::fake::reset();
    }

    #[test]
    fn a_covered_pause_footer_shortcut_is_consumed_until_released() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 29;
        crate::menus::pause_scene_started(screen);
        let mut raw = guest::Ctx::zeroed();
        crate::menus::pause_header::update(
            &mut guest::GuestCtx::new(&mut raw),
            screen,
            crate::layout::menus::PAUSE_BODY_VTABLE,
            host_sys::time::now_ns(),
        );
        native(screen, Some(System), Some(System), None, 0);
        header_ready(true);
        assert!(add_page(119, "test", "cover", "Cover", 100.0, After(System)));
        add_footer_action(119, 18, Some(0), "Okay").unwrap();
        assert!(choose(screen, Tab::Custom(119), 0));
        native(screen, Some(System), Some(System), None, SLIDE_END_NS);
        let read = |word| filter_for_screen(word, true, SLIDE_END_NS);
        read(0);
        let (visit, key) = {
            let r = lock(&REGISTRY);
            (r.scene.visit, r.pages.iter().find(|p| p.key == 119).unwrap().footer[0].input_key)
        };
        set_covered_actions(&[(visit, key)]);
        assert_eq!(read(1), 0);
        assert_eq!(next_page_press(Some(visit)).confirm, Some(0), "reserved without a live action");
        assert_eq!(take_footer_presses(), (visit, vec![]));
        assert!(!footer_action_available(visit, 119, 18));
        set_covered_actions(&[]);
        assert!(footer_action_available(visit, 119, 18));
        assert_eq!(read(1), 0);
        assert_eq!(next_page_press(Some(visit)).buttons, 0);
        assert_eq!(take_footer_presses(), (visit, vec![]));
        read(0);
        set_covered_actions(&[(visit + 1, key)]);
        assert_eq!(read(1), 0);
        assert_eq!(next_page_press(Some(visit)).confirm, Some(key));
        activate_open_footer(visit, key);
        assert_eq!(take_footer_presses(), (visit, vec![18]));
        read(0);
        remove_page(119);
        crate::menus::pause_scene_gone(screen);
    }

    #[test]
    fn a_stick_held_when_a_page_disappears_waits_for_neutral_on_system() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 7;
        let down = 1 << host_sys::input::HID_BITS[15];
        for playback in [false, true] {
            assert!(add_page(115, "test", "exit", "Exit", 100.0, After(System)));
            started(screen);
            header_ready(true);
            native(screen, Some(System), Some(System), None, 0);
            assert!(choose(screen, Tab::Custom(115), 0));
            native(screen, Some(System), Some(System), None, SLIDE_END_NS);
            let read = |left, recorded| {
                route_read(Controls { left, ..Controls::default() }, true, SLIDE_END_NS, recorded, 0, true).1
            };
            assert!(read(down, playback));
            remove_page(115);
            assert!(read(down, playback), "System must not see the same tilt as a new press");
            if !playback {
                assert!(!read(down, true), "a new recording has its own stick history");
                assert!(read(down, false), "the live stick is still held");
            }
            assert!(!read(0, playback));
            assert!(!read(down, playback), "a fresh stock tilt passes through");
            filter_for_screen(0, false, SLIDE_END_NS);
            gone(screen);
        }
    }

    #[test]
    fn held_page_controls_stay_consumed_when_a_footer_action_leaves_the_page() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 7;
        let back = 1 << host_sys::input::HID_BITS[1];
        let unbound = 1 << host_sys::input::HID_BITS[7];
        let down = 1 << host_sys::input::HID_BITS[15];
        // A hides the page, ZL releases it. Both leave the native System tab in place.
        for button in [0, 6] {
            let shortcut = 1 << host_sys::input::HID_BITS[usize::from(button)];
            assert!(add_page(115, "test", "exit", "Exit", 100.0, After(System)));
            add_footer_action(115, 10, Some(button), "Close").unwrap();
            started(screen);
            header_ready(true);
            native(screen, Some(System), Some(System), None, 0);
            assert!(choose(screen, Tab::Custom(115), 0));
            let now = SLIDE_END_NS;
            native(screen, Some(System), Some(System), None, now);
            filter_for_screen(0, true, now);
            let held = shortcut | down;
            let first = filter_for_screen(held | unbound, true, now + 1);
            let page = hosted_page().unwrap();
            let sample = next_page_press(Some(page.visit));
            let key = sample.confirm.or_else(|| sample.shortcuts.first().copied()).unwrap();
            assert_eq!(key, page.footer[0].input_key);
            activate_open_footer(page.visit, key);
            let (_, presses) = take_footer_presses();
            if button == 0 {
                set_page_visible(115, false);
            } else {
                remove_page(115);
            }
            let system = filter_for_screen(held | back, true, now + 2);
            filter_for_screen(down, true, now + 3);
            let fresh = filter_for_screen(held, true, now + 4);
            filter_for_screen(0, false, now + 5);
            remove_page(115);
            gone(screen);
            assert_eq!(presses, [10]);
            assert_eq!(first, unbound);
            assert_eq!(system, back);
            assert_eq!(fresh, shortcut);
        }
    }

    #[test]
    fn a_rebinding_pause_header_keeps_the_parked_system_controls_silent() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 30;
        let shortcut = 1 << host_sys::input::HID_BITS[6];
        let unbound = 1 << host_sys::input::HID_BITS[7];
        assert!(add_page(120, "test", "resize", "Resize", 100.0, After(Equipment)));
        add_footer_action(120, 19, Some(6), "Read").unwrap();
        started(screen);
        native(screen, Some(System), Some(System), None, 0);
        let read = |word| filter_for_screen(word, true, SLIDE_END_NS);
        read(0);
        // A stock screen still works before the first header binds.
        assert_eq!(read(PAGE_INPUT), PAGE_INPUT);
        read(0);
        header_ready(true);
        assert!(choose(screen, Tab::Custom(120), 0));
        native(screen, Some(System), Some(System), None, SLIDE_END_NS);
        let visit = lock(&REGISTRY).scene.visit;
        header_ready(false);
        let held = PAGE_INPUT | shortcut;
        let rebinding = read(held | BACK | unbound);
        header_ready(true);
        let rebound = read(held);
        let body = next_page_press(Some(visit)).buttons;
        let footer = take_footer_presses();
        read(0);
        // The turn to Equipment masks simultaneous shortcuts, even on a fresh
        // press while the native screen is waiting for its synthetic shoulder.
        let leaving = read(L | shortcut);
        read(0);
        header_ready(false);
        let jumping = read(held | unbound);
        let destination = native_turn(screen, System, Items, SLIDE_END_NS);
        remove_page(120);
        let stock = read(held);
        read(0);
        let released = read(held);
        read(0);
        gone(screen);
        assert_eq!(rebinding, BACK | unbound);
        assert_eq!((rebound, body, footer), (0, 0, (visit, vec![])));
        assert_eq!((leaving, jumping, destination), (0, L | unbound, Equipment));
        assert_eq!((stock, released), (0, held));
    }

    #[test]
    fn a_shoulder_held_through_a_pause_page_turn_is_not_a_second_native_press() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 7;
        assert!(add_page(114, "test", "middle", "Middle", 100.0, After(Equipment)));
        started(screen);
        header_ready(true);
        native(screen, Some(System), Some(System), None, 0);
        assert!(choose(screen, Tab::Custom(114), 0));
        let start = SLIDE_END_NS;
        native(screen, Some(System), Some(System), None, start);
        filter_for_screen(0, true, start);
        // The user presses R to reach Items. The parked System screen has to receive L instead.
        let press = filter_for_screen(R, true, start);
        let step = filter_for_screen(R, true, start + 1);
        let target = native_turn(screen, System, Items, start + 2);
        let moving = filter_for_screen(R, true, start + 3);
        let held = filter_for_screen(R, true, start + TURN_READY_NS + 3);
        native(screen, Some(Items), Some(Items), None, start * 2);
        let settled = filter_for_screen(R, true, start * 2);
        filter_for_screen(0, true, start * 2 + 1);
        let next = filter_for_screen(R, true, start * 2 + 2);
        filter_for_screen(0, false, start * 2 + 3);
        remove_page(114);
        gone(screen);
        assert_eq!((press, step, target, moving, held, settled, next), (0, L, Items, 0, 0, 0, R));
    }

    #[test]
    fn a_recorded_shoulder_turn_uses_the_same_game_tick_despite_a_wall_clock_hitch() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        host_sys::fake::reset();
        assert!(add_page(126, "test", "one", "One", 100.0, After(System)));
        assert!(add_page(127, "test", "two", "Two", 100.0, After(System)));
        for (playing, elapsed) in [(false, 225_000_000), (true, 200_000_000)] {
            let sample = |tick, wall, held| {
                host_sys::fake::set_movie(host_sys::fake::MovieState {
                    active: true,
                    playing,
                    clock: Some(tick),
                    ..Default::default()
                });
                filter_for_screen(held, true, wall)
            };
            started(7);
            header_ready(true);
            native(7, Some(System), Some(System), None, 0);
            sample(0.0, 0, 0);
            sample(0.0, 0, R);
            sample(1.0, 16_666_666, 0);
            sample(12.0, elapsed, R);
            assert_eq!(tabs().custom, Some(126));
            sample(13.0, elapsed + 1, 0);
            sample(14.0, elapsed + 2, R);
            assert_eq!(tabs().custom, Some(127));
            sample(15.0, elapsed + 3, 0);
            gone(7);
        }
        remove_page(126);
        remove_page(127);
        host_sys::fake::reset();
    }

    #[test]
    fn a_replayed_jump_and_its_synthetic_shoulder_share_the_movie_clock() {
        use crate::locations::{Location, fake as locations};
        use crate::menus::pause_pages::header;
        use host_sys::fake;

        let _alone = lock(&crate::menus::PAUSE_TESTS);
        fake::reset();
        locations::reset();
        let mgr = 0x8000_0100;
        let entry = mgr + 0x100;
        fake::map(0x8000_0000, 0x1000);
        fake::write_u64(0x8000_0000, mgr);
        fake::write_u32(mgr, 1);
        fake::write_u64(mgr + 8, entry);
        fake::write_u32(entry + 8, crate::flags::hash(b"GamePause"));
        fake::write_u32(entry + 0x1c, 1);
        locations::set(Location::pause_manager, 0x8000_0000);
        for (site, addr) in [(Location::pause_request, 0x8100_0000), (Location::pause_release, 0x8100_0010)] {
            fake::add_function(addr, |_| host_sys::call::CallResult::default());
            locations::set(site, addr);
        }
        let at = |tick| {
            host_sys::fake::set_movie(host_sys::fake::MovieState {
                active: true,
                playing: true,
                clock: Some(tick),
                ..Default::default()
            });
        };
        started(7);
        header::scene_started(7);
        let seen = crate::player::seen_ns().unwrap_or_default();
        fake::advance(seen);
        header::update(&mut crate::call::OwnThread, 7, crate::layout::menus::PAUSE_BODY_VTABLE, seen);
        at(60.0);
        let start = turn_time(0);
        native(7, Some(Collection), Some(Collection), None, start);
        assert!(replay_tab(7, "system", start));
        // A long wall-clock hitch costs only one tick on the recording.
        at(61.0);
        let wall = 2_000_000_000;
        fake::advance(wall);
        assert!(!header::overlay_visible(true));
        assert_eq!(header::overlay_state(true), header::OverlayState::Stalled);
        // The pad read precedes the next body update. Confirm must not reach the parked page.
        assert_eq!(filter_buttons(1, true, 0, 0, false, true).0, R);
        at(69.0);
        assert_eq!(filter_buttons(0, true, 0, 0, false, true).0, 0);
        assert_eq!(native_turn(7, Collection, Equipment, turn_time(wall + 2)), System);
        // The overlay can run before the first body refresh. Its missing layout
        // must not unbind the header and turn the pending press into a hidden one.
        native(7, Some(System), Some(System), None, turn_time(wall + 2));
        header_ready(true);
        assert!(add_page(133, "test", "stall", "Stall", 100.0, After(System)));
        assert!(choose(7, Tab::Custom(133), turn_time(wall + 2)));
        at(120.0);
        native(7, Some(System), Some(System), None, turn_time(wall + 3));
        let visit = hosted_page().unwrap().visit;
        assert_eq!(filter_buttons(1, true, CANCEL_AFTER, 0, false, true).0, 0);
        header::update(&mut crate::call::OwnThread, 8, crate::layout::menus::PAUSE_OVERLAY_VTABLE, seen + wall);
        let stalled = header::overlay_state(true);
        assert!(stalled.hosted_page().unwrap().interactive);
        assert_eq!(stalled.page_press(Some(visit)).buttons, 0);
        assert_eq!(next_page_press(Some(visit)).buttons, 1);
        let cancel = next_page_press(Some(visit));
        assert!(cancel.playback && cancel.cancel);
        assert_eq!(cancel.buttons, 0);
        assert!(!next_page_press(Some(visit)).cancel);
        // A hitch can skip a cancellation and land on a new Confirm which
        // itself opens an editor and has a cancellation on the same tick.
        assert_eq!(filter_buttons(0, true, 0, 0, false, true).0, 0);
        assert_eq!(filter_buttons(1, true, CANCEL_BEFORE | CANCEL_AFTER, 0, false, true).0, 0);
        assert!(next_page_press(Some(visit)).cancel);
        assert_eq!(next_page_press(Some(visit)).buttons, 1);
        assert!(next_page_press(Some(visit)).cancel);
        assert!(!next_page_press(Some(visit)).cancel);
        remove_page(133);
        fake::write_u32(entry + 0x1c, 0);
        assert!(!header::input_active(seen + wall));
        assert_eq!(header::overlay_state(true), header::OverlayState::Hidden);
        header::scene_gone(7);
        gone(7);
        locations::reset();
        fake::reset();
    }

    #[test]
    fn a_late_first_read_still_gets_the_recorded_caption_turn() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 7;
        host_sys::fake::reset();
        host_sys::fake::set_movie(host_sys::fake::MovieState { active: true, ..Default::default() });
        started(screen);
        native(screen, Some(Collection), Some(Collection), None, 0);
        stock_turn(screen, Collection, System, 0);
        let recording = host_sys::fake::movie_menus();
        let first = filter_for_screen(0, true, 130_000_000);
        let next = filter_for_screen(0, true, 250_000_000);
        gone(screen);
        host_sys::fake::reset();
        assert_eq!(first, R);
        assert_eq!(next, 0);
        let [(recorded_screen, host_sys::movie::MenuChoice::ItemKey(key))] = &recording[..] else {
            panic!("missing tab choice: {recording:?}");
        };
        assert_eq!((*recorded_screen, key.as_str()), (screen, "tab:system"));
        started(screen);
        native(screen, Some(Collection), Some(Collection), None, 0);
        assert!(replay_tab(screen, key.strip_prefix("tab:").unwrap(), 0));
        assert_eq!(native_turn(screen, Collection, Equipment, 1), System);
        gone(screen);
    }

    #[test]
    fn only_a_matching_native_turn_consumes_the_requested_destination() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 7;
        started(screen);
        native(screen, Some(Collection), Some(Collection), None, 10);
        stock_turn(screen, Collection, System, 10);
        assert_eq!(native_turn(8, Collection, Equipment, 11), Equipment);
        assert_eq!(native_turn(screen, Collection, Equipment, 11), System);
        assert_eq!(native_turn(screen, Collection, Equipment, 12), Equipment);
        stock_turn(screen, Equipment, System, 20);
        assert_eq!(native_turn(screen, Equipment, Collection, 21), Collection);
        stock_turn(screen, Collection, System, 30);
        assert_eq!(native_turn(screen, Collection, Equipment, 30 + REQUEST_NS), Equipment);
        gone(screen);
    }

    #[test]
    fn pause_footer_rejects_delayed_clicks_after_an_action_or_visit_ends() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 7;
        let show = || {
            started(screen);
            header_ready(true);
            native(screen, Some(System), Some(System), None, 0);
            assert!(choose(screen, Tab::Custom(113), 0));
            native(screen, Some(System), Some(System), None, SLIDE_END_NS);
        };
        let snapshot = |index: usize| {
            let page = hosted_page().unwrap();
            (page.visit, page.footer[index].input_key)
        };
        let deliver = |(page, action)| activate_open_footer(page, action);
        assert!(add_page(113, "test", "journal", "Journal", 100.0, After(System)));
        add_footer_action(113, 51, None, "Read").unwrap();
        add_footer_action(113, 52, None, "Save").unwrap();
        show();

        for i in [0, 0, 1, 0] {
            deliver(snapshot(i));
        }
        assert_eq!(take_footer_presses().1, [51, 51, 52, 51], "each activation is delivered in order");
        deliver(snapshot(0));
        deliver(snapshot(0));
        change_footer_action(113, 51, FooterChange::Enabled(false));
        change_footer_action(113, 51, FooterChange::Enabled(true));
        assert!(take_footer_presses().1.is_empty(), "retiring the key still cancels every pending press");

        for (off, on) in [
            (FooterChange::Enabled(false), FooterChange::Enabled(true)),
            (FooterChange::Visible(false), FooterChange::Visible(true)),
        ] {
            let stale = snapshot(0);
            let other = snapshot(1);
            change_footer_action(113, 51, off);
            change_footer_action(113, 51, on);
            deliver(stale);
            deliver(other);
            assert_eq!(take_footer_presses().1, [52], "cancel only the affected action");
            deliver(snapshot(0));
            assert_eq!(take_footer_presses().1, [51]);
        }

        // The native pause body may stay alive during a close and reopen.
        let stale = snapshot(0);
        filter_for_screen(0, false, SLIDE_END_NS);
        assert!(!hosted_page().unwrap().interactive);
        deliver((0, stale.1));
        filter_for_screen(0, true, SLIDE_END_NS);
        deliver(stale);
        assert!(take_footer_presses().1.is_empty());
        deliver(snapshot(0));
        assert_eq!(take_footer_presses().1, [51]);

        let stale = snapshot(0);
        gone(screen);
        show();
        deliver(stale);
        let (_, late) = take_footer_presses();
        deliver(snapshot(0));
        let (_, fresh) = take_footer_presses();
        remove_page(113);
        gone(screen);
        assert_eq!((late, fresh), (vec![], vec![51]));
    }

    #[test]
    fn releasing_a_page_drops_its_pose_and_unconsumed_input() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 0x8462_5000;
        started(screen);
        native(screen, Some(System), Some(System), None, 0);
        header_ready(true);
        for (key, now) in [(110, 0), (111, SLIDE_END_NS)] {
            assert!(add_page(key, "test", &key.to_string(), "Test", 100.0, After(System)));
            assert!(choose(screen, Tab::Custom(key), now));
        }
        remove_page(110);
        let stale_pose = lock(&REGISTRY).scene.pose(SLIDE_END_NS).page;
        {
            let mut r = lock(&REGISTRY);
            r.scene.presses.push_back(PagePress { buttons: UI_INPUT, ..PagePress::default() });
            r.scene.footer_presses.push(15);
            r.scene.native_back = Some(BackPulse::Pending);
        }
        remove_page(111);
        let presses = lock(&REGISTRY).scene.presses.len();
        let (_, footer) = take_footer_presses();
        let pending_back = lock(&REGISTRY).scene.native_back.is_some();
        let cue = take_cue();
        gone(screen);
        assert_eq!(stale_pose, Some(111), "an unregistered outgoing page has no body to draw");
        assert_eq!((presses, footer, pending_back, cue), (0, vec![], false, None));
    }

    #[test]
    fn a_cached_pause_screen_cannot_intercept_or_inject_gameplay_buttons() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 0x8462_5000;
        // The native menu can keep its screen and header alive in gameplay.
        started(screen);
        native(screen, Some(Items), Some(Items), None, 0);
        header_ready(true);
        assert!(add_page(112, "test", "again", "Test", 100.0, After(Equipment)));
        let before = host_sys::fake::taps().len();
        assert!(choose(screen, Tab::Custom(112), 0));
        native_turn(screen, Items, System, 0);
        update_body_pose(System, 1.0, SLIDE_END_NS);
        native(screen, Some(System), Some(System), None, SLIDE_END_NS);
        let gameplay = filter_for_screen(PAGE_INPUT, false, SLIDE_END_NS);
        let queued = lock(&REGISTRY).scene.presses.len();
        remove_page(112);
        let after_release = filter_for_screen(0, false, SLIDE_END_NS);
        gone(screen);
        assert_eq!((gameplay, queued, after_release), (PAGE_INPUT, 0, 0));
        assert_eq!(host_sys::fake::taps().len(), before, "no shoulder press can escape the menu");
    }

    #[test]
    fn the_display_token_follows_the_body_through_handoff_and_reopening() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        host_sys::fake::reset();
        let screen = 7;
        started(screen);
        header_ready(true);
        native(screen, Some(System), Some(System), None, 0);
        assert!(add_page(123, "test", "one", "One", 100.0, After(System)));
        assert!(add_page(124, "test", "two", "Two", 100.0, After(System)));
        assert!(choose(screen, Tab::Custom(123), 0));
        host_sys::fake::advance(SLIDE_END_NS);
        let first = displayed_page();
        assert_ne!(first, 0);
        assert!(choose(screen, Tab::Custom(124), SLIDE_END_NS));
        let outgoing = hosted_page().unwrap();
        assert_eq!((outgoing.key, outgoing.display, displayed_page()), (123, first, first));
        assert_ne!(outgoing.visit, first, "input already belongs to the destination");
        host_sys::fake::advance(SLIDE_HANDOFF_NS);
        let incoming = hosted_page().unwrap();
        assert_eq!((incoming.key, incoming.display, displayed_page()), (124, outgoing.visit, outgoing.visit));
        filter_for_screen(0, false, host_sys::time::now_ns());
        assert_eq!(displayed_page(), incoming.display, "the menu still has its exit animation");
        filter_for_screen(0, true, host_sys::time::now_ns());
        let reopened = hosted_page().unwrap();
        assert_ne!(reopened.display, incoming.display);
        assert_eq!(displayed_page(), reopened.display);
        // A stock destination has no input visit, but the outgoing body can
        // still be visible on a cached reopen before the native handoff.
        host_sys::fake::advance(SLIDE_END_NS);
        let now = host_sys::time::now_ns();
        assert!(choose(screen, Tab::Page(Items), now));
        native_turn(screen, System, Items, now);
        filter_for_screen(0, false, now);
        assert_eq!(displayed_page(), reopened.display);
        filter_for_screen(0, true, now);
        assert_ne!(displayed_page(), reopened.display);
        assert_ne!(displayed_page(), 0);
        update_body_pose(Items, 0.5, now);
        assert_eq!(displayed_page(), 0);
        remove_page(123);
        remove_page(124);
        gone(screen);
        host_sys::fake::reset();
        assert_eq!(displayed_page(), 0);
    }

    #[test]
    fn a_cached_close_cancels_an_unread_turn_even_from_a_stock_page() {
        use super::super::header;
        use crate::layout::menus::PAUSE_BODY_VTABLE;

        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 7;
        let now = host_sys::time::now_ns().max(crate::player::seen_ns().unwrap_or_default());
        started(screen);
        header::scene_started(screen);
        header_ready(true);
        native(screen, Some(Items), Some(Items), None, now);
        assert!(add_page(121, "test", "pending", "Pending", 100.0, After(Items)));
        assert!(choose(screen, Tab::Custom(121), now));
        // The script frame observes a closed menu without any intervening controller read.
        assert_eq!(step_page(), None);
        header::update(&mut crate::call::OwnThread, screen, PAUSE_BODY_VTABLE, now);
        assert_eq!(step_page(), None);
        let word = filter_for_screen(0, true, now + 1);
        let destination = native_turn(screen, Items, System, now + 2);
        let custom = lock(&REGISTRY).scene.selected;
        remove_page(121);
        header::scene_gone(screen);
        gone(screen);
        assert_eq!((word, destination, custom), (0, System, None));
    }

    #[test]
    fn a_pickup_can_open_a_cached_mod_page_on_its_own_stock_category() {
        use super::super::carousel;
        use host_sys::fake;

        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 0x8000_0200;
        for page in [Items, Collection] {
            fake::reset();
            fake::map(0x8000_0000, 0x4000);
            carousel::tests::mount_body(screen, System);
            crate::menus::pause_scene_started(screen);
            assert!(carousel::initial_focus(screen, System));
            carousel::update(screen, 0);
            header_ready(true);
            assert!(add_page(135, "test", "notes", "Notes", 100.0, After(page)));
            assert!(choose(screen, Tab::Custom(135), 0));
            fake::advance(SLIDE_END_NS);
            carousel::update(screen, SLIDE_END_NS);
            assert_eq!(hosted_page().unwrap().key, 135);
            filter_for_screen(0, false, SLIDE_END_NS);

            // The game opens directly on the new item's category without a shoulder turn.
            fake::advance(SLIDE_END_NS);
            let now = host_sys::time::now_ns();
            carousel::tests::centre_body(page);
            carousel::initial_focus(screen, page);
            carousel::update(screen, now);
            filter_for_screen(0, true, now);
            assert_eq!(carousel::mouse_selection(screen), (Some(page), Some(page)));
            assert!(hosted_page().is_none());
            assert!(!custom_controls_active());
            assert_eq!(filter_for_screen(R, true, now), 0);
            assert_eq!(filter_for_screen(0, true, now), R);
            assert_eq!(native_turn(screen, page, if page == Items { System } else { Equipment }, now), System);
            assert_eq!(tabs().custom, Some(135), "the first shoulder turn visits the neighbouring mod tab");
            crate::menus::pause_scene_gone(screen);
            remove_page(135);
        }
        fake::reset();
    }

    #[test]
    fn a_cached_page_enters_only_when_the_reopening_body_is_visible() {
        use super::super::header;
        use crate::layout::menus::PAUSE_BODY_VTABLE;

        let _alone = lock(&crate::menus::PAUSE_TESTS);
        for (animated, pickup) in [(true, false), (false, false), (false, true)] {
            host_sys::fake::reset();
            let screen = 7;
            crate::menus::pause_scene_started(screen);
            header_ready(true);
            native(screen, Some(System), Some(System), None, 0);
            assert!(add_page(136, "test", "journal", "Journal", 100.0, After(Items)));
            assert!(choose(screen, Tab::Custom(136), 0));
            host_sys::fake::advance(crate::player::seen_ns().unwrap_or_default() + SLIDE_END_NS);
            let before = host_sys::time::now_ns();
            update_body_pose(System, 1.0, before);
            header::update(&mut crate::call::OwnThread, screen, PAUSE_BODY_VTABLE, before);
            assert_eq!(step_page().map(|(_, key)| key), Some(136));

            // Close without a player update. The old body must not count towards the reopen.
            host_sys::fake::advance(crate::menus::MENU_UP_NS);
            let now = host_sys::time::now_ns();
            assert_eq!(step_page(), None, "closed");

            // The first update still has the previous category. The next may replace it.
            native(screen, Some(System), Some(System), animated.then_some((0.0, 0.0)), now);
            header::update(&mut crate::call::OwnThread, screen, PAUSE_BODY_VTABLE, now);
            assert_eq!(step_page(), None);
            assert_eq!(active_page(), None);
            let next = if pickup { Collection } else { System };
            if pickup {
                refocus(screen, next);
            }
            update_body_pose(next, 1.0, now + 1);
            native(screen, Some(next), Some(next), animated.then_some((0.1, 0.0)), now + 1);
            header::update(&mut crate::call::OwnThread, screen, PAUSE_BODY_VTABLE, now + 1);
            assert_eq!(step_page().map(|(_, key)| key), (!pickup).then_some(136));
            assert_eq!(active_page(), step_page());
            crate::menus::pause_scene_gone(screen);
            remove_page(136);
            host_sys::fake::reset();
        }
    }

    #[test]
    fn a_page_detached_while_closed_returns_to_its_stock_origin_on_reopen() {
        use super::super::header;
        use crate::layout::menus::PAUSE_BODY_VTABLE;

        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 7;
        let now = host_sys::time::now_ns().max(crate::player::seen_ns().unwrap_or_default());
        let mut results = Vec::new();
        for leave_pending in [false, true] {
            started(screen);
            header::scene_started(screen);
            header_ready(true);
            native(screen, Some(Equipment), Some(Equipment), None, now);
            assert!(add_page(122, "test", "return", "Return", 100.0, After(Equipment)));
            assert!(choose(screen, Tab::Custom(122), now));
            assert_eq!(native_turn(screen, Equipment, Items, now), System);
            update_body_pose(System, 1.0, now);
            native(screen, Some(System), Some(System), None, now);
            if leave_pending {
                assert!(choose(screen, Tab::Page(Items), now));
            }
            assert_eq!(step_page(), None);
            // A page can hide itself in onExit. No synthetic shoulder should reach gameplay.
            set_page_visible(122, false);
            // A recently painted header can outlive the pause manager's close.
            let stale = filter_for_screen(1, true, now);
            let gameplay = filter_for_screen(0, false, now + 1);
            let reopen = now + REQUEST_NS * 2;
            native(screen, Some(System), Some(System), None, reopen);
            header::update(&mut crate::call::OwnThread, screen, PAUSE_BODY_VTABLE, reopen);
            assert_eq!(step_page(), None);
            let shoulder = filter_for_screen(0, true, reopen);
            let destination = native_turn(screen, System, Items, reopen + 1);
            let settled = filter_for_screen(0, true, reopen + REQUEST_NS);
            results.push((stale, gameplay, shoulder, destination, settled));
            remove_page(122);
            header::scene_gone(screen);
            gone(screen);
        }
        assert_eq!(results, [(1, 0, L, Equipment, 0); 2]);
    }

    #[test]
    fn inspector_follows_the_painted_body_across_stock_and_custom_handoffs() {
        use super::super::header;
        use crate::layout::menus::PAUSE_BODY_VTABLE;

        let _alone = lock(&crate::menus::PAUSE_TESTS);
        host_sys::fake::reset();
        let screen = 7;
        crate::menus::pause_scene_started(screen);
        let now = host_sys::time::now_ns().max(crate::player::seen_ns().unwrap_or_default());
        header::update(&mut crate::call::OwnThread, screen, PAUSE_BODY_VTABLE, now);
        assert!(add_page(135, "test", "notes", "Notes", 100.0, After(Equipment)));
        header_ready(true);
        native(screen, Some(Collection), Some(Collection), None, now);
        let active = || inspector::snapshot().pages.into_iter().filter(|p| p.active).map(|p| p.id).collect::<Vec<_>>();

        assert_eq!(native_turn(screen, Collection, Equipment, now), Equipment);
        update_body_pose(Collection, 0.49, now);
        assert_eq!(active(), ["collection"]);
        update_body_pose(Equipment, 0.5, now);
        assert_eq!(active(), ["equipment"]);
        native(screen, Some(Equipment), Some(Equipment), None, now);

        assert!(choose(screen, Tab::Custom(135), now));
        assert_eq!(native_turn(screen, Equipment, Items, now), System);
        update_body_pose(Equipment, 0.49, now);
        assert_eq!(active(), ["equipment"], "System is parked behind the registered page");
        update_body_pose(System, 0.5, now);
        assert_eq!(active(), ["notes"]);
        update_body_pose(System, 1.0, now);
        native(screen, Some(System), Some(System), None, now);

        assert!(choose(screen, Tab::Page(Items), now));
        assert_eq!(native_turn(screen, System, Items, now), Items);
        update_body_pose(System, 0.49, now);
        assert_eq!(active(), ["notes"]);
        update_body_pose(Items, 0.5, now);
        assert_eq!(active(), ["items"]);
        unbound(screen, Some(Equipment));
        assert_eq!(active(), ["equipment"], "a lost carousel cannot supply the painted page");
        remove_page(135);
        crate::menus::pause_scene_gone(screen);
        host_sys::fake::reset();
    }

    #[test]
    fn an_unbound_body_keeps_stock_navigation_even_after_a_native_turn() {
        use super::super::{carousel, header};
        use crate::layout::menus::PAUSE_BODY_VTABLE;

        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let screen = 7;
        host_sys::fake::reset();
        crate::menus::pause_scene_started(screen);
        let seen = host_sys::time::now_ns().max(crate::player::seen_ns().unwrap_or_default());
        header::update(&mut crate::call::OwnThread, screen, PAUSE_BODY_VTABLE, seen);
        assert!(add_page(134, "test", "extra", "Extra", 100.0, After(Equipment)));
        assert!(carousel::initial_focus(screen, Collection));
        carousel::update(screen, 0);
        assert_eq!(native_turn(screen, Collection, Equipment, 1), Equipment);
        carousel::turn(screen, Collection, Equipment, Collection, 1);
        let now = 1 + TURN_READY_NS;
        carousel::update(screen, now);
        header_ready(true);
        assert_eq!(tabs().order.len(), STOCK_PAGES.len());
        let fallback = inspector::snapshot();
        assert!(fallback.open && !fallback.supports_pages);
        assert!(fallback.pages.iter().any(|p| p.key == "134" && p.visible), "keep the registration");
        assert!(!choose(screen, Tab::Custom(134), now));
        assert!(!inspector::select_on_screen(screen, "134", now));
        assert!(!inspector::select_on_screen(screen, "items", now));
        filter_for_screen(0, true, now);
        assert_eq!(filter_for_screen(R, true, now), R);
        assert_eq!(native_turn(screen, Equipment, Items, now), Items);
        filter_for_screen(0, true, now);

        // A live body can accept another turn before the stock slide finishes.
        native(screen, Some(Items), None, None, now + TURN_READY_NS);
        header_ready(true);
        assert!(inspector::snapshot().supports_pages);
        assert!(choose(screen, Tab::Custom(134), now + TURN_READY_NS));
        assert_eq!(native_turn(screen, Items, System, now + TURN_READY_NS), System);
        assert!(custom_controls_active());
        carousel::turn(screen, Items, System, Items, now + TURN_READY_NS);
        carousel::update(screen, now + TURN_READY_NS);
        assert!(!custom_controls_active(), "losing the body mid-turn must release System");
        assert!(!inspector::snapshot().supports_pages);
        assert_eq!(displayed_page(), 0);
        assert_eq!(filter_for_screen(1, true, now + TURN_READY_NS), 1);
        filter_for_screen(0, true, now + TURN_READY_NS);
        remove_page(134);
        crate::menus::pause_scene_gone(screen);
    }

    #[test]
    fn detaching_during_a_native_slide_waits_for_the_next_turn() {
        let _alone = lock(&crate::menus::PAUSE_TESTS);
        let now = host_sys::time::now_ns();
        let screen = 7;
        started(screen);
        header_ready(true);
        native(screen, Some(Equipment), Some(Equipment), None, now);
        assert!(add_page(122, "test", "return", "Return", 100.0, After(Equipment)));
        assert!(choose(screen, Tab::Custom(122), now));
        assert_eq!(native_turn(screen, Equipment, Items, now), System);
        remove_page(122);
        let too_early = filter_for_screen(0, true, now + 1);
        let ready = filter_for_screen(0, true, now + TURN_READY_NS);
        let destination = native_turn(screen, System, Items, now + TURN_READY_NS);
        gone(screen);
        assert_eq!((too_early, ready, destination), (0, L, Equipment));
    }

    #[test]
    fn mixed_tabs_follow_their_stock_anchors_and_keep_registration_order_within_a_gap() {
        let pages = vec![
            page(10, After(System)),
            page(11, Before(Items)),
            page(12, After(Collection)),
            page(13, After(Equipment)),
            page(14, Before(System)),
            page(15, Before(Collection)),
        ];
        let order = order(&pages);
        assert_eq!(
            order.iter().map(|tab| tab.tab(&pages)).collect::<Vec<_>>(),
            [
                Tab::Custom(15),
                Tab::Page(Collection),
                Tab::Custom(12),
                Tab::Page(Equipment),
                Tab::Custom(11),
                Tab::Custom(13),
                Tab::Page(Items),
                Tab::Custom(14),
                Tab::Page(System),
                Tab::Custom(10),
            ],
        );
    }

    #[test]
    fn a_mod_page_waits_for_the_native_preview_category_to_leave() {
        for (from, right) in [(Collection, true), (Equipment, true), (Items, false)] {
            let pages = vec![page(12, Before(Items))];
            let mut r = Registry {
                order: Arc::new(order(&pages)),
                pages: Arc::new(pages),
                scene: Scene { screen: 5, native: Some(from), settled: true, ..Scene::default() },
                ..Registry::default()
            };
            let jump = r.navigate(Entry::Custom(0), right, 0).expect("a native turn retires the stock 3D preview");
            assert_eq!(jump.from, from);
            assert_eq!(jump.to, System);
            assert_eq!(r.scene.selected, None);
            r.scene.native_turn(from, System, 0);
            assert_eq!(r.scene.selected, Some(12));
            let motion = r.scene.motion.as_mut().unwrap();
            assert_eq!(motion.right, right);
            motion.clock = Clock::Native(0.49);
            assert_eq!(motion.pose(0, r.scene.visit).page, None);
            motion.clock = Clock::Native(0.5);
            assert_eq!(motion.pose(0, r.scene.visit).page, Some(12));
            assert_eq!(r.neighbour(true), Some(Entry::Stock(Items)));
            assert_eq!(r.neighbour(false), Some(Entry::Stock(Equipment)));
        }
    }

    #[test]
    fn the_neighbours_of_an_inserted_page_are_the_stock_pages_on_either_side() {
        let pages = vec![page(12, After(Equipment))];
        let mut r = Registry {
            order: Arc::new(order(&pages)),
            pages: Arc::new(pages),
            scene: Scene { screen: 5, native: Some(Equipment), settled: true, ..Scene::default() },
            ..Registry::default()
        };
        assert_eq!(r.neighbour(true), Some(Entry::Custom(0)));
        assert!(r.navigate(Entry::Custom(0), true, 0).is_some());
        r.scene.native_turn(Equipment, System, 0);
        assert_eq!(r.neighbour(false), Some(Entry::Stock(Equipment)));
        assert_eq!(r.neighbour(true), Some(Entry::Stock(Items)));
        assert_eq!(
            r.navigate(Entry::Stock(Items), true, TURN_READY_NS),
            Some(NativeJump {
                from: System,
                to: Items,
                custom: None,
                right: true,
                at: TURN_READY_NS,
                first_read: None
            })
        );
        r.scene.native_turn(System, Items, TURN_READY_NS);
        assert_eq!(r.neighbour(false), Some(Entry::Custom(0)));
        assert_eq!(r.neighbour(true), Some(Entry::Stock(System)));
        assert!(r.navigate(Entry::Custom(0), false, 2 * TURN_READY_NS).is_some());
        r.scene.native_turn(Items, System, 2 * TURN_READY_NS);
        assert_eq!(r.navigate(Entry::Stock(System), true, 3 * TURN_READY_NS), None);
        assert_eq!(r.scene.selected, None);
        assert!(r.scene.jump.is_none());
    }

    #[test]
    fn custom_controls_cover_entry_and_the_outgoing_page_until_the_handoff() {
        let mut scene = Scene::default();
        assert!(!scene.custom_controls_active(0));
        scene.change(Some(12), true, Clock::Timed, 0);
        assert!(scene.custom_controls_active(0));
        assert_eq!(scene.pose(0).page, None);
        scene.change(None, false, Clock::Timed, TURN_READY_NS);
        assert!(scene.custom_controls_active(TURN_READY_NS));
        assert!(!scene.custom_controls_active(TURN_READY_NS + SLIDE_HANDOFF_NS));
    }

    #[test]
    fn crossing_between_stock_and_mod_content_hands_off_during_one_native_turn() {
        let mut scene = Scene { native: Some(System), settled: true, ..Scene::default() };
        scene.change(Some(12), true, Clock::Timed, 0);
        assert_eq!(scene.selected, Some(12));
        assert_eq!(scene.pose(SLIDE_HANDOFF_NS / 2).page, None);
        assert_eq!(scene.pose(SLIDE_HANDOFF_NS).page, Some(12));

        scene.jump = Some(NativeJump {
            from: System,
            to: Items,
            custom: None,
            right: true,
            at: TURN_READY_NS,
            first_read: None,
        });
        scene.native_turn(System, Items, TURN_READY_NS);
        assert_eq!(scene.selected, None);
        assert!(scene.jump.is_none());
        let motion = scene.motion.as_mut().unwrap();
        motion.clock = Clock::Native(0.49);
        assert_eq!(motion.pose(0, scene.visit).page, Some(12));
        motion.clock = Clock::Native(0.5);
        assert_eq!(motion.pose(0, scene.visit).page, None);
    }

    #[test]
    fn another_turn_is_accepted_during_settling_and_preserves_the_outgoing_pose() {
        let mut scene = Scene { body_bound: true, ..Scene::default() };
        scene.native_turn(Items, System, 0);
        assert!(!scene.can_select(TURN_READY_NS - 1));
        assert!(scene.can_select(TURN_READY_NS));
        scene.change(Some(12), true, Clock::Timed, 0);
        assert!(!scene.can_turn(TURN_READY_NS - 1));
        assert!(scene.can_turn(TURN_READY_NS));
        let settling = scene.pose(TURN_READY_NS);
        assert_eq!(settling.page, Some(12));
        assert!(settling.slide > 0.0 && settling.opacity < 1.0);
        scene.change(None, false, Clock::Timed, TURN_READY_NS);
        let new_start = scene.pose(TURN_READY_NS);
        assert_eq!(new_start.page, settling.page);
        assert_eq!(new_start.slide, settling.slide);
        assert_eq!(new_start.opacity, settling.opacity);
        let handoff = scene.pose(TURN_READY_NS + SLIDE_HANDOFF_NS);
        assert_eq!(handoff.page, None);
        assert_eq!(handoff.opacity, 0.0);
    }
}
