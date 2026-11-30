//! Everything the UI thread does, synchronously: the main thread's changes applied ([`Core::apply`]), and once a
//! present ([`Core::tick`]) the input acted on, what changed laid out and painted, and the frame assembled. The tests
//! and `mod test` drive it directly; [`crate::thread::UiThread`] runs it on its own thread.
//!
//! **What an idle tree costs.** A root is laid out and painted again only when it changed (its tree, a style or
//! state of its nodes, the screen), and its draw list is kept until then; a present with no change and no input
//! returns `None` (the renderer draws its last frame again, uploading nothing).

use std::collections::{BTreeMap, HashMap, HashSet};
use std::sync::Arc;

use crate::anim::{Group, Look, Motion, NodeAnim, prop};
use crate::atlas::Atlas;
use crate::doc::{ImageRef, ModDoc};
use crate::draw::{DrawList, Frame, ImageInfo, RootGroup, Texture, Transform, root};
use crate::events::{Event, Kind as Ev, Payload};
use crate::input::{Input, Output, button, flag, nav as navb, out, vk};
use crate::layout::{self, LayoutCx, RootLayout, TITLE_BAR, TextCache};
use crate::nav::{self, Dir, Item};
use crate::ops::{Change, Kind, Surface, want};
use crate::paint::{self, Hit, PaintCx, Painted};
use crate::style::{Direction, Theme, state};
use crate::text::{EditOutcome, Editor, Fonts};
use crate::widgets::{Drag, Key, Place, Widgets, choice_value, key_name, slider_value};

/// What the main thread sends the UI thread.
#[derive(Debug, Clone)]
pub enum Msg {
    /// A batch a mod committed and the main thread kept.
    Batch {
        /// The mod's UI's serial.
        mod_serial: u32,
        /// Its mod's id.
        id: Arc<str>,
        /// Its name (its windows' title bars).
        name: Arc<str>,
        /// What changed.
        changes: Vec<Change>,
    },
    /// A mod's UI gone (it stopped).
    Gone(u32),
    /// An image a mod's tree names is ready.
    Image {
        /// The mod's.
        mod_serial: u32,
        /// Its src.
        src: Arc<str>,
        /// Its id, never used again in a run.
        id: u32,
        /// Texels across.
        width: u32,
        /// Down.
        height: u32,
        /// RGBA8, straight alpha, sRGB-encoded.
        rgba: Arc<[u8]>,
    },
    /// An image no longer named.
    ImageGone {
        /// The mod's.
        mod_serial: u32,
        /// Its src.
        src: Arc<str>,
    },
    /// The Menu theme (0 Modern dark, 1 Classic).
    Theme(i32),
    /// A font for the fallbacks.
    Font(Vec<u8>),
    /// The game hides its HUD (the mods' HUD roots hide with it).
    HudHidden(bool),
    /// A mod's action pressed while the player's input is taken: it closes the mod's focused Window whose `closeOn`
    /// names it, and does nothing else.
    CloseOn {
        /// The mod's UI's serial.
        mod_serial: u32,
        /// The action's id.
        action: Arc<str>,
    },
    /// A World root placed for this frame by the main thread (none: hidden).
    World {
        /// Its mod's.
        mod_serial: u32,
        /// Its root's id.
        id: u32,
        /// Where (none: not shown: behind the camera, off the picture, too far, its actor gone).
        place: Option<WorldPlace>,
    },
    /// Where the player put a HUD root (the Mods tab's HUD layout): another region, or hidden.
    HudPlace {
        /// Its mod's.
        mod_serial: u32,
        /// Its root's id.
        id: u32,
        /// Its region (none: the mod's own).
        region: Option<u8>,
        /// Hidden.
        hidden: bool,
    },
}

/// Where a World root is this frame (the main thread's projection of its point).
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct WorldPlace {
    /// Its point on the game's picture, 0 to 1 across.
    pub fx: f32,
    /// Likewise, 0 its top.
    pub fy: f32,
    /// Metres along the view.
    pub depth: f32,
    /// Its fade by its distance, 0 to 1.
    pub alpha: f32,
    /// Its `metres` as virtual px at its point (0: its own size).
    pub metres_px: f32,
    /// Its point, metres.
    pub point: [f32; 3],
}

/// A page the renderer hosts this present (`MkwUiInput.host_*`): a mod's settings or debug root laid into a rect.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Host {
    /// Where, pixels: left, top, right, bottom.
    pub rect: [f32; 4],
    /// Whose (its mod id).
    pub mod_id: String,
    /// Which: 1 its settings page, 2 its debug page.
    pub surface: u32,
    /// The host's banner, pixels (left, top, right, bottom): the page's top Tabs' titles go there.
    pub bar: Option<[f32; 4]>,
    /// A tree hosted in `mod_id`'s place while it has a root of the surface (the engine's fallback menu page,
    /// `engine:menu-fallback`, in `system/menu`'s while a menu system mod does not run).
    pub fallback: Option<String>,
}

/// Where a slot's fillers go: its painted box and what of it shows (pixels), and the Scrolls it is in.
#[derive(Debug, Clone, Default, PartialEq)]
struct SlotAt {
    rect: [f32; 4],
    visible: [f32; 4],
    scrollers: Vec<Key>,
}

#[derive(Debug, Default)]
struct Root {
    surface: Option<Surface>,
    /// Its taffy tree, kept between layouts.
    tree: layout::RootTree,
    layout: RootLayout,
    painted: Painted,
    /// Where its top-left is, virtual px.
    at: [f32; 2],
    dirty: bool,
    /// Painted again this tick, not laid out (an animation steps).
    repaint: bool,
    shown: bool,
}

/// A root gone that plays its exit: its last list, faded, moved and scaled as the exit says, until it ends.
#[derive(Debug)]
struct Ghost {
    key: Key,
    /// A HUD root's (else a window's): drawn after the HUD roots, else after the windows.
    hud: bool,
    list: DrawList,
    /// Its box as painted, pixels.
    rect: [f32; 4],
    /// Its layout, for `mod test`'s look.
    layout: RootLayout,
    start: f64,
    exit: Motion,
    /// What the exit does now.
    now: Group,
    /// The images its list draws, held until it ends.
    images: Vec<u32>,
}

#[derive(Debug)]
struct Img {
    width: u32,
    height: u32,
    rgba: Arc<[u8]>,
    uploaded: bool,
    users: u32,
}

/// The UI, synchronous.
pub struct Core {
    theme: Theme,
    fonts: Fonts,
    atlas: Atlas,
    texts: TextCache,
    mods: BTreeMap<u32, ModDoc>,
    roots: HashMap<Key, Root>,
    /// Windows front last.
    z: Vec<Key>,
    window_focus: Option<Key>,
    focus: Option<Key>,
    ring: bool,
    hover: Option<Key>,
    /// The Canvas with `onPointer` the pointer is over: told "move" as the pointer moves over it, "leave" as it goes.
    canvas_over: Option<Key>,
    press: Option<Key>,
    editor: Option<(Key, Editor, Arc<str>)>,
    widgets: Widgets,
    events: Vec<Event>,
    /// Events dropped past the cap.
    pub dropped: u64,
    images: BTreeMap<u32, Img>,
    image_drops: Vec<u32>,
    /// A shown root went with its mod ([`Msg::Gone`]) since the last tick: a frame without it is owed.
    roots_gone: bool,
    size: [u32; 2],
    scale: f32,
    screen: [f32; 2],
    serial: u64,
    hud_hidden: bool,
    last: Input,
    caret_t: f32,
    out: Output,
    /// A field's selection copied or cut, for the next output.
    copied: Option<Arc<str>>,
    /// The hosted page's asks for the next output, once: [`out::BACK`], [`out::CLOSE`].
    host_asks: u32,
    cascade: u32,
    /// The windows (and the hosted page) that asked for the focus as they opened, and whether each took the window's
    /// focus already: one painted with no control yet (a page still loading) keeps its ask until a control shows.
    want_focus: Vec<(Key, bool)>,
    /// The World roots' places.
    world: HashMap<Key, WorldPlace>,
    /// The player's places for HUD roots: (region, hidden).
    hud_places: HashMap<Key, (Option<u8>, bool)>,
    /// The root the renderer hosts now, and its rect (virtual px: x, y, width, height).
    hosted: Option<(Key, [f32; 4])>,
    /// The host's banner (target px), where the hosted page's top Tabs' titles go.
    hosted_bar: Option<[f32; 4]>,
    /// Each slot node's place, as its owner last painted it.
    slot_at: HashMap<Key, SlotAt>,
    /// Each slot node's fillers' size, virtual px (what it measures).
    slot_size: HashMap<Key, [f32; 2]>,
    /// Each filler root's slot this tick.
    filler_of: HashMap<Key, Key>,
    /// The Scrolls and Lists that follow their end the player scrolled away from it.
    unfollowed: std::collections::HashSet<Key>,
    /// Each Scroll's `selected` child last scrolled into view.
    revealed: HashMap<Key, u32>,
    /// Layouts and paints done (the metrics).
    pub work: Work,
    /// The animations' clock: the presents' seconds added up.
    clock: f64,
    /// The nodes with a transition or an enter, by key.
    anims: HashMap<Key, NodeAnim>,
    /// The roots with some of those.
    moving: HashSet<Key>,
    /// The roots animating now, and whether a size of theirs is (laid out again each tick, else painted again).
    animating: HashMap<Key, bool>,
    /// The roots gone that play their exits.
    ghosts: Vec<Ghost>,
    /// The roots mounted `for` seconds: when each goes, on the clock.
    lifetimes: HashMap<Key, f64>,
    /// The roots whose time ran out, their exit playing, until their mod unmounts them.
    expired: HashSet<Key>,
}

/// What a tick did, for the metrics and the tests.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct Work {
    /// Roots laid out.
    pub layouts: u64,
    /// Roots painted.
    pub paints: u64,
    /// Frames made.
    pub frames: u64,
    /// Ticks that changed nothing.
    pub idle: u64,
}

impl Default for Core {
    fn default() -> Self {
        Self::new()
    }
}

/// The virtual screen for a target of `w` x `h` px: px per virtual px, and its size (1080 high, wider on wide
/// screens; 1920 wide, taller on narrow ones), as the old UI's `screen_for`.
#[must_use]
pub fn screen_for(w: u32, h: u32) -> (f32, [f32; 2]) {
    #[allow(clippy::cast_precision_loss)]
    let (w, h) = (w.max(1) as f32, h.max(1) as f32);
    let scale = if w / h >= 16.0 / 9.0 { h / 1080.0 } else { w / 1920.0 };
    (scale, [w / scale, h / scale])
}

/// A focused control's name for a host's status: its `label`, else a Tabs' shown title, else its `focusKey`.
fn focus_name(p: &crate::ops::NodeProps) -> Option<Arc<str>> {
    p.label
        .clone()
        .or_else(|| p.selected_index.and_then(|i| p.options.get(usize::try_from(i).ok()?).cloned()))
        .or_else(|| p.focus_key.clone())
}

/// The way a navigation's bits move the focus, if they do.
fn nav_dir(nav: u32) -> Option<Dir> {
    if nav & navb::UP != 0 {
        Some(Dir::Up)
    } else if nav & navb::DOWN != 0 {
        Some(Dir::Down)
    } else if nav & navb::LEFT != 0 {
        Some(Dir::Left)
    } else if nav & navb::RIGHT != 0 {
        Some(Dir::Right)
    } else {
        None
    }
}

/// A laid-out node's values that animate, as its style gives them.
fn look_of(l: &crate::layout::Laid) -> Look {
    let v = &l.computed.visual;
    let size = l.computed.layout.size;
    let mut k = Look::default();
    k.0[prop::OPACITY][0] = v.opacity;
    k.0[prop::BACKGROUND] = v.background;
    k.0[prop::COLOR] = l.inh.color;
    k.0[prop::BORDER_COLOR] = v.border_color;
    k.0[prop::TRANSLATE] = [v.translate[0], v.translate[1], 0.0, 0.0];
    k.0[prop::SCALE][0] = v.scale;
    k.0[prop::SIZE] =
        [size.width.into_option().unwrap_or(f32::NAN), size.height.into_option().unwrap_or(f32::NAN), 0.0, 0.0];
    k
}

fn inside(r: [f32; 4], p: [f32; 2]) -> bool {
    p[0] >= r[0] && p[0] < r[2] && p[1] >= r[1] && p[1] < r[3]
}

impl Core {
    /// An empty UI, the Modern dark theme, the bundled fonts.
    #[must_use]
    pub fn new() -> Self {
        Self {
            theme: Theme::default(),
            fonts: Fonts::new(),
            atlas: Atlas::new(),
            texts: TextCache::new(),
            mods: BTreeMap::new(),
            roots: HashMap::new(),
            z: Vec::new(),
            window_focus: None,
            focus: None,
            ring: false,
            hover: None,
            canvas_over: None,
            press: None,
            editor: None,
            widgets: Widgets::default(),
            events: Vec::new(),
            dropped: 0,
            images: BTreeMap::new(),
            image_drops: Vec::new(),
            roots_gone: false,
            size: [0, 0],
            scale: 1.0,
            screen: [1920.0, 1080.0],
            serial: 0,
            hud_hidden: false,
            last: Input::default(),
            caret_t: 0.0,
            out: Output::default(),
            copied: None,
            host_asks: 0,
            cascade: 0,
            want_focus: Vec::new(),
            world: HashMap::new(),
            hud_places: HashMap::new(),
            hosted: None,
            hosted_bar: None,
            slot_at: HashMap::new(),
            slot_size: HashMap::new(),
            filler_of: HashMap::new(),
            unfollowed: std::collections::HashSet::new(),
            revealed: HashMap::new(),
            work: Work::default(),
            clock: 0.0,
            anims: HashMap::new(),
            moving: HashSet::new(),
            animating: HashMap::new(),
            ghosts: Vec::new(),
            lifetimes: HashMap::new(),
            expired: HashSet::new(),
        }
    }

    /// The fonts (the metrics add the system's).
    pub fn fonts(&mut self) -> &mut Fonts {
        &mut self.fonts
    }

    /// The atlas (the metrics read its size).
    #[must_use]
    pub fn atlas(&self) -> &Atlas {
        &self.atlas
    }

    /// What the UI asks of the renderer, as of the last tick (a copy, Back and close asked once: taken here).
    pub fn output(&mut self) -> Output {
        let mut o = self.out.clone();
        o.copy = self.out.copy.take();
        self.out.flags &= !(out::BACK | out::CLOSE);
        o
    }

    /// The events posted since the last call.
    pub fn take_events(&mut self) -> Vec<Event> {
        std::mem::take(&mut self.events)
    }

    fn post(&mut self, mod_serial: u32, node: u32, kind: Ev, payload: Payload) {
        if self.events.len() >= crate::caps::EVENTS {
            self.dropped += 1;
            return;
        }
        self.events.push(Event { mod_serial, node, kind, payload });
    }

    fn props_want(&self, k: Key, w: u32) -> bool {
        self.mods.get(&k.0).and_then(|m| m.nodes.get(&k.1)).is_some_and(|n| n.props.want & w != 0)
    }

    fn post_if(&mut self, k: Key, w: u32, kind: Ev, payload: Payload) {
        if self.props_want(k, w) {
            self.post(k.0, k.1, kind, payload);
        }
    }

    fn dirty_root_of(&mut self, k: Key) {
        if let Some(m) = self.mods.get_mut(&k.0) {
            m.touch(k.1);
        }
    }

    /// Root `k` unmounted or removed: its exit plays, if its style has one and it shows (a HUD root's, a window's),
    /// unless its time ran out and it plays already.
    fn leave(&mut self, k: Key) {
        self.lifetimes.remove(&k);
        if self.expired.remove(&k) {
            return;
        }
        self.ghost(k, self.clock);
    }

    /// Root `k`'s exit started at `start` (on the clock), from its last list.
    fn ghost(&mut self, k: Key, start: f64) {
        // (one exit a root: an unmount and a remove in one commit both end it, and it leaves once)
        if self.ghosts.iter().any(|g| g.key == k) {
            return;
        }
        let Some(r) = self.roots.get(&k).filter(|r| r.shown && !r.painted.list.is_empty()) else { return };
        let hud = match r.surface {
            Some(Surface::Hud { .. }) => true,
            Some(Surface::Window { .. }) => false,
            _ => return,
        };
        if self.widgets.closed.get(&k).copied().unwrap_or(false) {
            return;
        }
        let Some(exit) = r.layout.nodes.first().and_then(|n| n.computed.exit) else { return };
        let s = self.scale;
        let rect = [r.at[0] * s, r.at[1] * s, (r.at[0] + r.layout.size[0]) * s, (r.at[1] + r.layout.size[1]) * s];
        let images: Vec<u32> = r
            .painted
            .list
            .textures
            .iter()
            .filter_map(|t| if let Texture::Image(i) = t { Some(*i) } else { None })
            .collect();
        let g = Ghost {
            key: k,
            hud,
            list: r.painted.list.clone(),
            rect,
            layout: r.layout.clone(),
            start,
            exit,
            now: exit.at(self.clock - start).0,
            images,
        };
        for i in &g.images {
            if let Some(img) = self.images.get_mut(i) {
                img.users += 1;
            }
        }
        self.ghosts.push(g);
        self.serial += 1;
    }

    /// The images an exit held let go of.
    fn release_images(&mut self, ids: &[u32]) {
        for id in ids {
            if let Some(img) = self.images.get_mut(id) {
                img.users = img.users.saturating_sub(1);
                if img.users == 0 {
                    self.images.remove(id);
                    self.image_drops.push(*id);
                }
            }
        }
    }

    /// The clock moved on by `dt`: the roots whose time ran out play their exits (their mods told to unmount them),
    /// the exits step (those over end), and the roots animating are painted again (or laid out again, a size
    /// animating). True when the frame changes for it.
    fn step_clock(&mut self, dt: f32) -> bool {
        self.clock += f64::from(dt.max(0.0));
        let now = self.clock;
        let mut changed = false;
        if !self.lifetimes.is_empty() {
            let due: Vec<(Key, f64)> =
                self.lifetimes.iter().filter(|(_, at)| **at <= now).map(|(k, at)| (*k, *at)).collect();
            for (k, at) in due {
                self.lifetimes.remove(&k);
                // (from when it ran out: a long present is part of its exit)
                self.ghost(k, at);
                self.expired.insert(k);
                // (heard whatever the mod's handlers: the reconciler unmounts it)
                self.post(k.0, k.1, Ev::Expire, Payload::None);
                self.serial += 1;
                changed = true;
            }
        }
        if !self.ghosts.is_empty() {
            let mut over = Vec::new();
            for (i, g) in self.ghosts.iter_mut().enumerate() {
                let (now_g, done) = g.exit.at(now - g.start);
                g.now = now_g;
                if done {
                    over.push(i);
                }
            }
            for i in over.into_iter().rev() {
                let g = self.ghosts.remove(i);
                self.release_images(&g.images);
            }
            changed = true;
        }
        // (stepped before they are laid out: a size animating is laid out at this present's)
        let keys: Vec<(Key, bool)> = self.animating.iter().map(|(k, s)| (*k, *s)).collect();
        for (k, sizing) in keys {
            self.step_root(k);
            if let Some(r) = self.roots.get_mut(&k) {
                if sizing {
                    r.dirty = true;
                } else {
                    r.repaint = true;
                }
            }
        }
        changed
    }

    /// Root `k` laid out again: each node of it that animates has its style's values now (a new one's enter starts),
    /// and those no longer in it are let go of. True when a size began to animate (laid out again, from its start).
    fn retarget(&mut self, k: Key) -> bool {
        let Some(r) = self.roots.get(&k) else { return false };
        if !self.moving.contains(&k) && !r.layout.nodes.iter().any(|l| l.computed.animates()) {
            return false;
        }
        let mut resize = false;
        let now = self.clock;
        let mut seen = HashSet::new();
        for l in &r.layout.nodes {
            let c = &l.computed;
            if !c.animates() {
                continue;
            }
            let target = look_of(l);
            seen.insert(l.id);
            match self.anims.entry((k.0, l.id)) {
                std::collections::hash_map::Entry::Vacant(e) => {
                    e.insert(NodeAnim::new(k.1, target, c.enter.as_ref(), now));
                }
                std::collections::hash_map::Entry::Occupied(mut e) => {
                    let a = e.get_mut();
                    a.root = k.1;
                    let was = a.sizing().is_some();
                    a.retarget(target, c.transition.as_ref(), now);
                    resize |= !was && a.sizing().is_some();
                }
            }
        }
        self.anims.retain(|key, a| key.0 != k.0 || a.root != k.1 || seen.contains(&key.1));
        if seen.is_empty() {
            self.moving.remove(&k);
            self.animating.remove(&k);
        } else {
            self.moving.insert(k);
        }
        resize
    }

    /// Root `k`'s animations at the clock's now: whether it still animates.
    fn step_root(&mut self, k: Key) {
        let now = self.clock;
        let (mut running, mut sizing) = (false, false);
        for (key, a) in &mut self.anims {
            if key.0 == k.0 && a.root == k.1 {
                let (r, s) = a.step(now);
                running |= r;
                sizing |= s;
            }
        }
        if running {
            self.animating.insert(k, sizing);
        } else {
            self.animating.remove(&k);
        }
    }

    /// One message of the main thread's.
    pub fn apply(&mut self, m: Msg) {
        match m {
            Msg::Batch { mod_serial, id, name, changes } => self.apply_batch(mod_serial, id, name, changes),
            Msg::Gone(s) => self.mod_gone(s),
            Msg::Image { mod_serial, src, id, width, height, rgba } => {
                let img =
                    self.images.entry(id).or_insert_with(|| Img { width, height, rgba, uploaded: false, users: 0 });
                img.users += 1;
                if let Some(d) = self.mods.get_mut(&mod_serial) {
                    d.images.insert(src, ImageRef { id, width, height });
                    d.all_dirty = true;
                }
            }
            Msg::ImageGone { mod_serial, src } => {
                if let Some(r) = self.mods.get_mut(&mod_serial).and_then(|d| d.images.remove(&src))
                    && let Some(img) = self.images.get_mut(&r.id)
                {
                    img.users = img.users.saturating_sub(1);
                    if img.users == 0 {
                        self.images.remove(&r.id);
                        self.image_drops.push(r.id);
                    }
                }
            }
            Msg::Theme(n) => {
                let generation = self.theme.generation + 1;
                self.theme = Theme::by_number(n, generation);
                for d in self.mods.values_mut() {
                    d.all_dirty = true;
                }
            }
            Msg::Font(bytes) => {
                self.fonts.add(bytes);
                self.texts.clear();
                for d in self.mods.values_mut() {
                    d.all_dirty = true;
                }
            }
            Msg::CloseOn { mod_serial, action } => {
                if let Some(w) = self.window_focus.filter(|w| w.0 == mod_serial)
                    && self
                        .mods
                        .get(&w.0)
                        .and_then(|d| d.nodes.get(&w.1))
                        .is_some_and(|n| n.props.close_on.as_deref() == Some(&*action))
                {
                    self.close_window(w);
                }
            }
            Msg::HudHidden(h) => {
                if h != self.hud_hidden {
                    self.hud_hidden = h;
                    self.serial += 1;
                }
            }
            Msg::World { mod_serial, id, place } => self.set_world((mod_serial, id), place),
            Msg::HudPlace { mod_serial, id, region, hidden } => {
                let k = (mod_serial, id);
                if self.hud_places.get(&k) != Some(&(region, hidden)) {
                    if region.is_none() && !hidden {
                        self.hud_places.remove(&k);
                    } else {
                        self.hud_places.insert(k, (region, hidden));
                    }
                    self.serial += 1;
                }
            }
        }
    }

    /// A mod's batch of changes: its name and id, then each change, seen here (`note_change`) and then by its document.
    fn apply_batch(&mut self, mod_serial: u32, id: Arc<str>, name: Arc<str>, changes: Vec<Change>) {
        let doc = self.mods.entry(mod_serial).or_insert_with(|| ModDoc::new(mod_serial, Arc::clone(&name)));
        doc.name = name;
        doc.id = id;
        for c in changes {
            self.note_change(mod_serial, &c);
            let Some(doc) = self.mods.get_mut(&mod_serial) else { continue };
            doc.apply(c);
        }
    }

    /// What a change of a mod's means here before its document takes it: a window mounted is raised (and focused
    /// when it asks), a root gone leaves, a reset forgets the mod's lifetimes and windows; a mount is no longer
    /// expired.
    fn note_change(&mut self, mod_serial: u32, c: &Change) {
        match c {
            Change::Mount(id, Surface::Window { focus }) => {
                let k = (mod_serial, *id);
                self.widgets.closed.remove(&k);
                self.z.retain(|x| *x != k);
                self.z.push(k);
                if *focus {
                    self.want_focus.retain(|w| w.0 != k);
                    self.want_focus.push((k, false));
                }
            }
            Change::Mount(id, _) => {
                self.widgets.closed.remove(&(mod_serial, *id));
            }
            Change::Lifetime(id, secs) => {
                self.lifetimes.insert((mod_serial, *id), self.clock + f64::from(*secs));
            }
            Change::Unmount(id) | Change::Remove(id) => {
                let k = (mod_serial, *id);
                self.leave(k);
                self.z.retain(|x| *x != k);
                if self.window_focus == Some(k) {
                    self.window_focus = None;
                }
            }
            Change::Reset => {
                self.lifetimes.retain(|k, _| k.0 != mod_serial);
                self.expired.retain(|k| k.0 != mod_serial);
                self.z.retain(|x| x.0 != mod_serial);
                if self.window_focus.is_some_and(|k| k.0 == mod_serial) {
                    self.window_focus = None;
                }
            }
            _ => {}
        }
        if let Change::Mount(id, _) = c {
            self.expired.remove(&(mod_serial, *id));
            self.lifetimes.remove(&(mod_serial, *id));
        }
    }

    /// A mod stopped: everything of its goes at once, its exits too.
    fn mod_gone(&mut self, s: u32) {
        self.mods.remove(&s);
        let gone: Vec<Ghost> = self.ghosts.extract_if(.., |g| g.key.0 == s).collect();
        for g in gone {
            self.release_images(&g.images);
        }
        self.anims.retain(|k, _| k.0 != s);
        self.moving.retain(|k| k.0 != s);
        self.animating.retain(|k, _| k.0 != s);
        self.lifetimes.retain(|k, _| k.0 != s);
        self.expired.retain(|k| k.0 != s);
        self.world.retain(|k, _| k.0 != s);
        self.hud_places.retain(|k, _| k.0 != s);
        self.slot_at.retain(|k, _| k.0 != s);
        self.slot_size.retain(|k, _| k.0 != s);
        let shown = self.roots.len();
        self.roots.retain(|k, _| k.0 != s);
        self.roots_gone |= self.roots.len() != shown;
        self.texts.retain(|k, _| k.0 != s);
        self.z.retain(|k| k.0 != s);
        self.widgets.forget_mod(s);
        for k in [&mut self.window_focus, &mut self.focus, &mut self.hover, &mut self.press] {
            if k.is_some_and(|x| x.0 == s) {
                *k = None;
            }
        }
        if self.editor.as_ref().is_some_and(|(k, _, _)| k.0 == s) {
            self.editor = None;
        }
        self.serial += 1;
    }

    /// Root `k`'s place in the world, `None` none (on the HUD).
    fn set_world(&mut self, k: Key, place: Option<WorldPlace>) {
        let had = self.world.get(&k).copied();
        if had != place {
            match place {
                Some(p) => self.world.insert(k, p),
                None => self.world.remove(&k),
            };
            // (moved: painted again where it is now; shown or hidden: the frame changes)
            if let Some(r) = self.roots.get_mut(&k) {
                r.dirty = true;
            }
            self.serial += u64::from(had.is_some() != place.is_some());
        }
    }

    /// A root's Scrolls and Lists that follow their end kept there (unless the player scrolled away from it), and each
    /// Scroll's `selected` child scrolled into view when it changed. True when one moved.
    fn keep_in_view(&mut self, k: Key) -> bool {
        let Some(r) = self.roots.get(&k) else { return false };
        let Some(d) = self.mods.get(&k.0) else { return false };
        let mut moves: Vec<(Key, f32)> = Vec::new();
        for (id, view, content) in &r.painted.extents {
            let Some(n) = d.nodes.get(id) else { continue };
            let sk = (k.0, *id);
            let off = self.widgets.scroll.get(&sk).map_or(0.0, |o| o[1]);
            let most = (content[1] - view[1]).max(0.0);
            if n.props.follow_end && !self.unfollowed.contains(&sk) && (off - most).abs() > 0.5 {
                moves.push((sk, most));
                continue;
            }
            if n.kind == Kind::Scroll
                && let Some(sel) = n.props.selected_index
                && self.revealed.get(&sk) != Some(&sel)
                && let Some(si) = r.layout.index.get(id).copied()
                && let Some(child) = r.layout.nodes.iter().filter(|c| c.parent == si).nth(sel as usize)
            {
                let me = r.layout.nodes[si].rect;
                let top = child.rect[1] - me[1];
                let to = (off + nav::reveal_delta(top, child.rect[3], off, view[1])).clamp(0.0, most);
                moves.push((sk, to));
                self.revealed.insert(sk, sel);
            }
        }
        let moved = !moves.is_empty();
        for (sk, to) in moves {
            self.widgets.scroll.entry(sk).or_insert([0.0; 2])[1] = to;
        }
        moved
    }

    /// A World root's group for the renderer (its box as painted).
    fn world_group(&self, k: Key, at: [f32; 2], size: [f32; 2]) -> RootGroup {
        let s = self.scale;
        let p = self.world.get(&k).copied().unwrap_or_default();
        let w = self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)).map(|n| n.props.world).unwrap_or_default();
        #[allow(clippy::cast_precision_loss)]
        let (tw, th) = (self.size[0] as f32, self.size[1] as f32);
        RootGroup {
            kind: root::WORLD,
            occlude: u32::from(w.occlude),
            key: u64::from(k.0) << 32 | u64::from(k.1),
            anchor: [p.fx * tw, p.fy * th],
            frac: [p.fx, p.fy],
            rect: [at[0] * s, at[1] * s, (at[0] + size[0]) * s, (at[1] + size[1]) * s],
            point: p.point,
            metres: w.metres,
            scale: if p.metres_px > 0.0 && size[1] > 0.0 { p.metres_px / size[1] } else { 1.0 },
            alpha: p.alpha.clamp(0.0, 1.0),
            depth: p.depth,
            ..RootGroup::default()
        }
    }

    /// The fillers of the slots in `k` (a root shown, or a filler), each slot's in mount order, and theirs after them.
    fn fillers_in(&self, k: Key, depth: usize, out: &mut Vec<(Key, Key)>) {
        if depth > 3 {
            return;
        }
        let mut mine: Vec<(Key, Key)> = self
            .filler_of
            .iter()
            .filter(|(_, slot)| slot.0 == k.0 && self.mods.get(&k.0).is_some_and(|d| d.root_of(slot.1) == k.1))
            .map(|(f, s)| (*f, *s))
            .collect();
        mine.sort_unstable();
        for (f, s) in mine {
            out.push((f, s));
            self.fillers_in(f, depth + 1, out);
        }
    }

    /// The box of a node as last laid out: x, y, width, height, virtual px of the screen (for `mod test`).
    #[must_use]
    pub fn layout_of(&self, mod_serial: u32, id: u32) -> Option<[f32; 4]> {
        for (k, r) in &self.roots {
            if k.0 != mod_serial || !r.shown {
                continue;
            }
            if let Some(i) = r.layout.index.get(&id) {
                let l = r.layout.nodes.get(*i)?;
                return Some([r.at[0] + l.rect[0], r.at[1] + l.rect[1], l.rect[2], l.rect[3]]);
            }
        }
        None
    }

    /// How a node is drawn as last laid out, for `mod test` (`game.ui.look`): its text's colour, its background (each
    /// linear light, premultiplied, as [`Core::color`] gives one), its text's size and weight, and its opacity.
    #[must_use]
    pub fn look_of(&self, mod_serial: u32, id: u32) -> Option<serde_json::Value> {
        let live = self
            .roots
            .iter()
            .filter(|(k, r)| k.0 == mod_serial && r.shown && !self.expired.contains(k))
            .find_map(|(_, r)| r.layout.index.get(&id).and_then(|i| r.layout.nodes.get(*i)));
        // (a root gone that plays its exit: as its exit has it now, its opacity and scale multiplied)
        let (l, group) = match live {
            Some(l) => (l, Group::NONE),
            None => self
                .ghosts
                .iter()
                .rev()
                .filter(|g| g.key.0 == mod_serial)
                .find_map(|g| g.layout.index.get(&id).and_then(|i| g.layout.nodes.get(*i)).map(|l| (l, g.now)))?,
        };
        let look = self.anims.get(&(mod_serial, id)).map_or_else(|| look_of(l), |a| a.out).with(group);
        Some(serde_json::json!({ "color": look.0[prop::COLOR], "background": look.0[prop::BACKGROUND],
            "fontSize": l.inh.font_size, "fontWeight": l.inh.font_weight, "opacity": look.opacity(),
            "translate": look.translate(), "scale": look.scale(), "leaving": live.is_none() }))
    }

    /// A colour's text (`"#rrggbb"`, `"#rrggbbaa"`, `"$token"`) as the theme draws it: linear light, premultiplied.
    #[must_use]
    pub fn color(&self, text: &str) -> Option<[f32; 4]> {
        crate::style::parse_color(text).ok().map(|c| self.theme.color(c))
    }

    /// The window with the focus, and the control with it.
    #[must_use]
    pub fn focused(&self) -> (Option<Key>, Option<Key>) {
        (self.window_focus, self.focus)
    }

    /// One present: the input acted on, what changed laid out and painted; a new frame, or `None` when the last one
    /// stands.
    pub fn tick(&mut self, input: &Input, w: u32, h: u32) -> Option<Frame> {
        if [w, h] != self.size {
            self.size = [w, h];
            let (scale, screen) = screen_for(w, h);
            self.scale = scale;
            self.screen = screen;
            for d in self.mods.values_mut() {
                d.all_dirty = true;
            }
        }
        let hosted = self.host_page(input);
        let clocked = self.step_clock(input.dt);
        let before = (self.hover, self.focus, self.press, self.window_focus, self.serial);
        if !input.has(flag::MENU_OPEN) || (hosted.is_some() && input.has(flag::HOSTED)) {
            self.input(input);
        }
        self.caret_t += input.dt.max(0.0);
        let blink_was = self.caret_on_at(self.caret_t - input.dt.max(0.0));
        if blink_was != self.caret_on()
            && let Some(k) = self.editor.as_ref().map(|e| e.0)
        {
            self.dirty_root_of(k);
        }
        let after = (self.hover, self.focus, self.press, self.window_focus, self.serial);
        if before != after {
            // (a state moved: the roots it is in are laid out again, its style may change their sizes)
            for k in [before.0, before.1, before.2, after.0, after.1, after.2].into_iter().flatten() {
                self.dirty_root_of(k);
            }
            for k in [before.3, after.3].into_iter().flatten() {
                self.dirty_root_of(k);
            }
        }
        let (mut order, hud_end) = self.shown_order(hosted);
        self.find_filler_slots(hosted);
        let mut fillers: Vec<(Key, Key)> = Vec::new();
        for k in &order {
            self.fillers_in(*k, 0, &mut fillers);
        }
        // (a filler whose slot was not painted yet waits a tick)
        fillers.retain(|(_, slot)| self.slot_at.contains_key(slot));
        order.extend(fillers.iter().map(|f| f.0));
        let hidden = self.mark_dirty(&order);
        let any_dirty = self.roots.values().any(|r| r.dirty || r.repaint);
        let shown_changed = hidden
            || clocked
            || before.4 != after.4
            || !self.image_drops.is_empty()
            || self.images.values().any(|i| !i.uploaded);
        if !any_dirty && !shown_changed && self.serial_frame_ok() {
            self.work.idle += 1;
            self.finish_output(input);
            self.last = input.clone();
            return None;
        }
        self.touch_kept_pages();
        self.place_and_paint(&order, &fillers, hosted);
        let (pages, dropped_pages) = self.take_pages();
        self.events_after_paint();
        let f = self.build_frame(w, h, &order, &fillers, hud_end, hosted, pages, dropped_pages);
        self.work.frames += 1;
        self.finish_output(input);
        self.last = input.clone();
        Some(f)
    }

    /// The page the renderer hosts this tick (its root, laid into its rect), and what changes with it: its bar, the
    /// window focus, a debug page's onOpen and onClose; the menu's input is its own while it says so.
    fn host_page(&mut self, input: &Input) -> Option<Key> {
        let was_hosted = self.hosted.map(|h| h.0);
        self.hosted = input.host.as_ref().and_then(|h| {
            let want = if h.surface == 2 { Surface::Debug } else { Surface::Settings };
            let root_of = |id: &str| {
                let (s, d) = self.mods.iter().find(|(_, d)| &*d.id == id)?;
                let r = d.roots.iter().find(|r| d.nodes.get(r).and_then(|n| n.mount) == Some(want))?;
                Some((*s, *r))
            };
            let (s, r) = h.fallback.as_deref().and_then(root_of).or_else(|| root_of(&h.mod_id))?;
            let v = |i: usize| h.rect[i] / self.scale.max(1e-3);
            Some(((s, r), [v(0), v(1), (v(2) - v(0)).max(0.0), (v(3) - v(1)).max(0.0)]))
        });
        let hosted = self.hosted.map(|h| h.0);
        let bar = input.host.as_ref().and_then(|h| h.bar).filter(|_| hosted.is_some());
        if bar != self.hosted_bar {
            self.hosted_bar = bar;
            if let Some(h) = hosted {
                self.dirty_root_of(h);
            }
        }
        if hosted != was_hosted {
            if let Some(w) = was_hosted
                && self.window_focus == Some(w)
            {
                self.window_focus = None;
            }
            // (a debug page opened and closed by its host: the player's, as its onOpen and onClose hear it)
            let debug = |c: &Self, k: Key| {
                c.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)).and_then(|n| n.mount) == Some(Surface::Debug)
            };
            if let Some(w) = was_hosted
                && debug(self, w)
            {
                self.post_if(w, want::CLOSE, Ev::Close, Payload::None);
            }
            if let Some(h) = hosted
                && debug(self, h)
            {
                self.post_if(h, want::OPEN, Ev::Open, Payload::None);
            }
            if let Some(h) = hosted {
                self.want_focus.retain(|w| w.0 != h);
                self.want_focus.push((h, false));
                self.widgets.closed.remove(&h);
            }
            self.serial += 1;
        }
        if let Some(h) = hosted
            && input.has(flag::HOSTED)
            && self.window_focus != Some(h)
        {
            self.window_focus = Some(h);
        }
        hosted
    }

    /// The roots shown, in order: World roots far to near, HUD roots by mod and mount, then windows back to front,
    /// then the hosted page, then the engine's screens; and where the HUD roots end.
    fn shown_order(&self, hosted: Option<Key>) -> (Vec<Key>, usize) {
        let mut order: Vec<Key> = Vec::new();
        let mut worlds: Vec<(Key, f32)> = Vec::new();
        for (s, d) in &self.mods {
            for r in &d.roots {
                if d.nodes.get(r).and_then(|n| n.mount) == Some(Surface::World)
                    && !self.hud_hidden
                    && !self.expired.contains(&(*s, *r))
                    && let Some(p) = self.world.get(&(*s, *r))
                {
                    worlds.push(((*s, *r), p.depth));
                }
            }
        }
        worlds.sort_by(|a, b| b.1.total_cmp(&a.1));
        order.extend(worlds.iter().map(|w| w.0));
        for (s, d) in &self.mods {
            for r in &d.roots {
                let surf = d.nodes.get(r).and_then(|n| n.mount);
                if let Some(Surface::Hud { alone, .. }) = surf
                    && (!self.hud_hidden || alone)
                    && !self.hud_places.get(&(*s, *r)).is_some_and(|p| p.1)
                    && !self.expired.contains(&(*s, *r))
                {
                    order.push((*s, *r));
                }
            }
        }
        let hud_end = order.len();
        for k in &self.z {
            if !self.widgets.closed.get(k).copied().unwrap_or(false)
                && !self.expired.contains(k)
                && self.mods.get(&k.0).is_some_and(|d| d.roots.contains(&k.1))
            {
                order.push(*k);
            }
        }
        if let Some(h) = hosted {
            order.push(h);
        }
        // (the engine's screens over everything: the start-up screen)
        for (s, d) in &self.mods {
            for r in &d.roots {
                if d.nodes.get(r).and_then(|n| n.mount) == Some(Surface::Screen) {
                    order.push((*s, *r));
                }
            }
        }
        (order, hud_end)
    }

    /// Each filler root's slot: a slot of its name, or a ModPage's of its mod's settings page.
    fn find_filler_slots(&mut self, hosted: Option<Key>) {
        self.filler_of.clear();
        {
            let mut named: HashMap<u64, Key> = HashMap::new();
            let mut pages: HashMap<Arc<str>, Key> = HashMap::new();
            for (s, d) in &self.mods {
                let (n, p) = d.slots();
                for (h, id) in n {
                    named.entry(h).or_insert((*s, id));
                }
                for (of, id) in p {
                    pages.entry(of).or_insert((*s, id));
                }
            }
            for (s, d) in &self.mods {
                for r in &d.roots {
                    let slot = match d.nodes.get(r).and_then(|n| n.mount) {
                        Some(Surface::Slot { hash }) => named.get(&hash).copied(),
                        Some(Surface::Settings) if Some((*s, *r)) != hosted => pages.get(&d.id).copied(),
                        _ => None,
                    };
                    // (never into a slot inside itself)
                    if let Some(slot) = slot
                        && !(slot.0 == *s && d.root_of(slot.1) == *r)
                    {
                        self.filler_of.insert((*s, *r), slot);
                    }
                }
            }
        }
    }

    /// Marks the roots to lay out and paint again: those of the documents that changed, and those newly shown; forgets
    /// those no longer shown. True when the frame changes though nothing is dirty (a root hidden).
    fn mark_dirty(&mut self, order: &[Key]) -> bool {
        let mut dirty: Vec<Key> = Vec::new();
        for (s, d) in &mut self.mods {
            let all = std::mem::take(&mut d.all_dirty);
            for r in &d.roots {
                if all || d.dirty.contains(r) {
                    dirty.push((*s, *r));
                }
            }
            d.dirty.clear();
        }
        for k in order {
            let r = self.roots.entry(*k).or_default();
            if !r.shown {
                r.dirty = true;
            }
        }
        for k in &dirty {
            self.roots.entry(*k).or_default().dirty = true;
        }
        let was_shown = self.roots.len();
        self.roots.retain(|k, _| order.contains(k));
        // (a root no longer shown, a HUD root hidden with the game's HUD: the frame changes though nothing is dirty)
        let hidden = std::mem::take(&mut self.roots_gone) || self.roots.len() != was_shown;
        for r in self.roots.values_mut() {
            r.shown = true;
        }
        if hidden && !self.anims.is_empty() {
            let roots = &self.roots;
            self.anims.retain(|k, a| roots.contains_key(&(k.0, a.root)));
            self.moving.retain(|k| roots.contains_key(k));
            self.animating.retain(|k, _| roots.contains_key(k));
        }
        hidden
    }

    /// The atlas pages every kept list (and every exit's) draws from: this frame's too.
    fn touch_kept_pages(&mut self) {
        self.atlas.begin_frame();
        for r in self.roots.values() {
            if !r.dirty {
                for t in &r.painted.list.textures {
                    if let Texture::Page(p) = t {
                        self.atlas.touch(*p);
                    }
                }
            }
        }
        for g in &self.ghosts {
            for t in &g.list.textures {
                if let Texture::Page(p) = t {
                    self.atlas.touch(*p);
                }
            }
        }
    }

    /// Each shown root laid out, placed and painted where it must be, in order.
    fn place_and_paint(&mut self, order: &[Key], fillers: &[(Key, Key)], hosted: Option<Key>) {
        let mut cascade = self.cascade;
        let mut hud_stack: HashMap<u8, f32> = HashMap::new();
        for k in order {
            let Some(r) = self.roots.get(k) else { continue };
            let surface = self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)).and_then(|n| n.mount);
            let was_dirty = r.dirty;
            self.layout_root(*k, surface, was_dirty, fillers, hosted, &mut cascade);
            self.position_root(k, surface, &mut hud_stack);
            self.paint_root(k, fillers);
        }
        self.cascade = cascade;
    }

    /// Lays root `k` out again where it must be: a filler in its slot, the hosted page in its rect, an engine screen
    /// or a fullscreen window over the whole screen, any other dirty root where it was.
    fn layout_root(
        &mut self,
        k: Key,
        surface: Option<Surface>,
        was_dirty: bool,
        fillers: &[(Key, Key)],
        hosted: Option<Key>,
        cascade: &mut u32,
    ) {
        let filler = fillers.iter().find(|f| f.0 == k).map(|f| f.1);
        if let Some(slot) = filler {
            // (in its slot: as wide as it, where its owner painted it)
            let sa = self.slot_at.get(&slot).cloned().unwrap_or_default();
            let s = self.scale.max(1e-3);
            let at = [sa.rect[0] / s, sa.rect[1] / s];
            let width = ((sa.rect[2] - sa.rect[0]) / s).max(0.0);
            let r = self.roots.entry(k).or_default();
            if was_dirty || r.at != at || (r.layout.size[0] - width).abs() > 0.5 {
                self.relayout_in(k, surface, [Some(width), None]);
                let r = self.roots.entry(k).or_default();
                r.at = at;
                r.dirty = true;
                let size = r.layout.size;
                if self.slot_size.get(&slot) != Some(&size) {
                    self.slot_size.insert(slot, size);
                    self.dirty_root_of(slot); // (its owner measures it again, next tick)
                }
            }
        } else if Some(k) == hosted {
            let rect = self.hosted.map(|h| h.1).unwrap_or_default();
            let r = self.roots.entry(k).or_default();
            if was_dirty || r.at != [rect[0], rect[1]] || r.layout.size != [rect[2], rect[3]] {
                self.relayout_in(k, surface, [Some(rect[2]), Some(rect[3])]);
                let r = self.roots.entry(k).or_default();
                r.at = [rect[0], rect[1]];
                r.layout.size = [rect[2], rect[3]];
                r.dirty = true;
            }
        } else if surface == Some(Surface::Screen) {
            // (an engine screen: the whole screen, laid out again when it changes or the screen does)
            let r = self.roots.entry(k).or_default();
            if was_dirty || r.layout.size != self.screen {
                self.relayout_in(k, surface, [Some(self.screen[0]), Some(self.screen[1])]);
                let r = self.roots.entry(k).or_default();
                r.at = [0.0, 0.0];
                r.layout.size = self.screen;
                r.dirty = true;
            }
        } else if was_dirty
            && matches!(surface, Some(Surface::Window { .. }))
            && self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)).is_some_and(|n| n.props.fullscreen)
        {
            // (a fullscreen window: the whole screen, where nothing moves it)
            self.relayout_in(k, surface, [Some(self.screen[0]), Some(self.screen[1])]);
            if let Some(r) = self.roots.get_mut(&k) {
                r.at = [0.0, 0.0];
                r.layout.size = self.screen;
            }
        } else if was_dirty {
            self.relayout(k, surface, cascade);
        }
    }

    /// Root `k` placed on the screen: a World root centred above its point, as the main thread placed it; HUD roots of
    /// a region stacked (`hud_stack`), the player's region for it first.
    fn position_root(&mut self, k: &Key, surface: Option<Surface>, hud_stack: &mut HashMap<u8, f32>) {
        // (a World root: centred above its point, as the main thread placed it)
        if surface == Some(Surface::World)
            && let Some(p) = self.world.get(k).copied()
            && let Some(r) = self.roots.get_mut(k)
        {
            let size = r.layout.size;
            let at = [p.fx * self.screen[0] - size[0] * 0.5, p.fy * self.screen[1] - size[1]];
            if r.at != at {
                r.at = at;
                r.dirty = true;
            }
        }
        // (HUD roots of a region stacked; the player's region for it first)
        if let Some(Surface::Hud { region, anchor, margin, .. }) = surface
            && let Some(r) = self.roots.get_mut(k)
        {
            let region = self.hud_places.get(k).and_then(|p| p.0).filter(|r| *r < 9).unwrap_or(region);
            let size = r.layout.size;
            let m = f32::from(margin);
            let col = f32::from(anchor.unwrap_or(region % 3));
            let row = region / 3;
            let x = m + (self.screen[0] - 2.0 * m - size[0]) * col * 0.5;
            let used = hud_stack.entry(region).or_insert(0.0);
            let y = match row {
                0 => m + *used,
                1 => (self.screen[1] - size[1]) * 0.5 + *used,
                _ => self.screen[1] - m - size[1] - *used,
            };
            *used += size[1] + 12.0;
            if r.at != [x, y] {
                r.at = [x, y];
                r.dirty = true;
            }
        }
    }

    /// Paints root `k` again when it is dirty, and marks dirty the fillers of its slots that moved.
    fn paint_root(&mut self, k: &Key, fillers: &[(Key, Key)]) {
        if self.roots.get(k).is_some_and(|r| r.dirty || r.repaint) {
            if self.moving.contains(k) {
                self.step_root(*k);
            }
            self.repaint(*k);
            if self.keep_in_view(*k) {
                self.repaint(*k); // (a Scroll moved to its end, or to its selected child)
            }
            // (its slots where they are now: their fillers follow)
            let slots = self.roots.get(k).map(|r| r.painted.slots.clone()).unwrap_or_default();
            for (id, rect, visible, scrollers) in slots {
                let sk = (k.0, id);
                let now = SlotAt { rect, visible, scrollers };
                if self.slot_at.get(&sk) != Some(&now) {
                    self.slot_at.insert(sk, now);
                    for (f, s) in fillers {
                        if *s == sk
                            && let Some(fr) = self.roots.get_mut(f)
                        {
                            fr.dirty = true;
                        }
                    }
                }
            }
        }
    }

    /// The atlas's new and evicted pages; an evicted page a kept list still draws from: those roots painted again
    /// (and the pages that takes added).
    fn take_pages(&mut self) -> (Vec<crate::draw::PageInfo>, Vec<u32>) {
        let (pages, dropped_pages) = self.atlas.take();
        if !dropped_pages.is_empty() {
            let again: Vec<Key> = self
                .roots
                .iter()
                .filter(|(_, r)| {
                    r.painted.list.textures.iter().any(|t| matches!(t, Texture::Page(p) if dropped_pages.contains(p)))
                })
                .map(|(k, _)| *k)
                .collect();
            for k in again {
                self.repaint(k);
            }
        }
        let (mut pages, dropped_pages) = if dropped_pages.is_empty() {
            (pages, dropped_pages)
        } else {
            let (more, also) = self.atlas.take();
            let mut p = pages;
            for m in more {
                if let Some(x) = p.iter_mut().find(|x| x.id == m.id) {
                    *x = m;
                } else {
                    p.push(m);
                }
            }
            let mut d = dropped_pages;
            d.extend(also);
            (p, d)
        };
        pages.retain(|p| !dropped_pages.contains(&p.id));
        (pages, dropped_pages)
    }

    /// The frame: each shown root's lists and group (the exits of HUD roots after the HUD roots, the windows' last),
    /// the atlas pages and the images.
    #[allow(clippy::too_many_arguments)]
    fn build_frame(
        &mut self,
        w: u32,
        h: u32,
        order: &[Key],
        fillers: &[(Key, Key)],
        hud_end: usize,
        hosted: Option<Key>,
        pages: Vec<crate::draw::PageInfo>,
        dropped_pages: Vec<u32>,
    ) -> Frame {
        self.serial += 1;
        let mut f = Frame { width: w, height: h, serial: self.serial, ..Frame::default() };
        f.list = DrawList::new();
        let mut ghosts_hud = false;
        for (at, k) in order.iter().enumerate() {
            if at == hud_end {
                self.push_ghosts(&mut f, true);
                ghosts_hud = true;
            }
            if fillers.iter().any(|x| x.0 == *k) {
                continue; // (in its owner's group)
            }
            self.push_root(&mut f, k, hosted);
        }
        if !ghosts_hud {
            self.push_ghosts(&mut f, true);
        }
        self.push_ghosts(&mut f, false);
        f.pages = pages;
        f.dropped_pages = dropped_pages;
        for (id, img) in &mut self.images {
            f.images.push(ImageInfo {
                id: *id,
                width: img.width,
                height: img.height,
                fresh: if img.uploaded { None } else { Some(Arc::clone(&img.rgba)) },
            });
            img.uploaded = true;
        }
        f.dropped_images = std::mem::take(&mut self.image_drops);
        f
    }

    /// Root `k`'s lists in the frame (its fillers' inside it) and its group, and the hosted page's bar its own.
    fn push_root(&self, f: &mut Frame, k: &Key, hosted: Option<Key>) {
        let Some(r) = self.roots.get(k) else { return };
        let first = u32::try_from(f.list.batches.len()).unwrap_or(u32::MAX);
        f.push_list(&r.painted.list);
        let mut inside = Vec::new();
        self.fillers_in(*k, 0, &mut inside);
        for (fk, slot) in inside {
            if let (Some(fr), Some(sa)) = (self.roots.get(&fk), self.slot_at.get(&slot)) {
                f.push_list_in(&fr.painted.list, Some(sa.visible));
            }
        }
        let count = u32::try_from(f.list.batches.len()).unwrap_or(u32::MAX) - first;
        let surface = self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)).and_then(|n| n.mount);
        let mut g = if surface == Some(Surface::World) {
            self.world_group(*k, r.at, r.layout.size)
        } else {
            let s = self.scale;
            RootGroup {
                kind: if Some(*k) == hosted { root::HOSTED } else { root::SCREEN },
                key: u64::from(k.0) << 32 | u64::from(k.1),
                rect: [r.at[0] * s, r.at[1] * s, (r.at[0] + r.layout.size[0]) * s, (r.at[1] + r.layout.size[1]) * s],
                scale: 1.0,
                alpha: 1.0,
                ..RootGroup::default()
            }
        };
        g.first = first;
        g.count = count;
        f.roots.push(g);
        // (the hosted page's top Tabs' titles: a group of their own, which its host draws in its banner)
        if Some(*k) == hosted
            && let Some(b) = self.hosted_bar
            && !r.painted.bar.is_empty()
        {
            let first = u32::try_from(f.list.batches.len()).unwrap_or(u32::MAX);
            f.push_list(&r.painted.bar);
            let count = u32::try_from(f.list.batches.len()).unwrap_or(u32::MAX) - first;
            f.roots.push(RootGroup {
                kind: root::HOSTED_BAR,
                key: u64::from(k.0) << 32 | u64::from(k.1),
                rect: b,
                scale: 1.0,
                alpha: 1.0,
                first,
                count,
                ..RootGroup::default()
            });
        }
    }

    /// The exits playing of HUD roots (`hud`) or of windows, each its last list as its exit has it now.
    fn push_ghosts(&self, f: &mut Frame, hud: bool) {
        let s = self.scale;
        for g in self.ghosts.iter().filter(|g| g.hud == hud && !(hud && self.hud_hidden)) {
            let about = [(g.rect[0] + g.rect[2]) * 0.5, (g.rect[1] + g.rect[3]) * 0.5];
            let t = Transform {
                about,
                scale: g.now.scale,
                translate: [g.now.translate[0] * s, g.now.translate[1] * s],
                alpha: g.now.opacity,
            };
            let mut list = g.list.clone();
            list.transform_since(crate::draw::Marks::default(), &t);
            let first = u32::try_from(f.list.batches.len()).unwrap_or(u32::MAX);
            f.push_list(&list);
            let count = u32::try_from(f.list.batches.len()).unwrap_or(u32::MAX) - first;
            f.roots.push(RootGroup {
                kind: root::SCREEN,
                key: u64::from(g.key.0) << 32 | u64::from(g.key.1),
                rect: t.rect(g.rect),
                scale: 1.0,
                alpha: 1.0,
                first,
                count,
                ..RootGroup::default()
            });
        }
    }

    fn serial_frame_ok(&self) -> bool {
        self.work.frames > 0
    }

    fn caret_on_at(&self, t: f32) -> bool {
        let _ = self;
        (t * 2.0).floor().rem_euclid(2.0) < 1.0
    }

    fn caret_on(&self) -> bool {
        self.caret_on_at(self.caret_t)
    }

    fn finish_output(&mut self, input: &Input) {
        let mut f = 0;
        let over = self.window_at(input.pointer).is_some();
        if over && input.has(flag::POINTER_IN) {
            f |= out::POINTER_OVER;
        }
        if let Some(k) = self.window_focus {
            let pass = self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)).is_some_and(|n| n.props.pass_input);
            f |= if pass { out::PASS_INPUT } else { out::FOCUS };
        }
        let mut ime = [0.0; 4];
        if let Some((k, e, _)) = &self.editor {
            f |= out::TEXT | out::ANIMATING;
            if let Some(h) = self.hit(*k) {
                let c = e.caret_rect();
                let s = self.scale;
                ime = [h.rect[0] + c[0] * s, h.rect[1] + c[1] * s, h.rect[0] + c[2] * s, h.rect[1] + c[3] * s];
            }
        }
        if self.widgets.drag.is_some()
            || !self.animating.is_empty()
            || !self.ghosts.is_empty()
            || !self.lifetimes.is_empty()
        {
            f |= out::ANIMATING;
        }
        // (the focused control's name and help, for a host that shows them: the Insert menu's help box)
        let props = self
            .window_focus
            .and(self.focus)
            .and_then(|k| self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)))
            .map(|n| Arc::clone(&n.props));
        let copy = self.copied.take().or_else(|| self.out.copy.take());
        f |= std::mem::take(&mut self.host_asks) | (self.out.flags & (out::BACK | out::CLOSE));
        self.out = Output {
            flags: f,
            ime_rect: ime,
            copy,
            label: props.as_ref().and_then(|p| p.label.clone()),
            help: props.as_ref().and_then(|p| p.help.clone()),
            focus: props.as_ref().and_then(|p| focus_name(p)),
        };
    }

    /// A root laid out in `avail` (virtual px; a filler, the hosted page), its place left as it is.
    fn relayout_in(&mut self, k: Key, surface: Option<Surface>, avail: [Option<f32>; 2]) {
        let at = self.roots.get(&k).map_or([0.0; 2], |r| r.at);
        self.relayout_avail(k, surface, &mut 0, avail);
        if let Some(r) = self.roots.get_mut(&k) {
            r.at = at;
        }
    }

    fn relayout(&mut self, k: Key, surface: Option<Surface>, cascade: &mut u32) {
        self.relayout_avail(k, surface, cascade, [None, None]);
    }

    fn relayout_avail(&mut self, k: Key, surface: Option<Surface>, cascade: &mut u32, avail: [Option<f32>; 2]) {
        let bar_tabs = self.bar_of(k).map(|b| b.0);
        let Some(doc) = self.mods.get_mut(&k.0) else { return };
        let serial = doc.serial;
        let hover = self.hover;
        let focus = if self.window_focus.is_some() { self.focus } else { None };
        let press = self.press;
        let widgets = &self.widgets;
        let state = move |id: u32| {
            let key = (serial, id);
            let mut s = 0;
            if hover == Some(key) {
                s |= state::HOVER;
            }
            if focus == Some(key) {
                s |= state::FOCUS;
            }
            if press == Some(key) {
                s |= state::PRESS;
            }
            s
        };
        let tab = |id: u32, p: &crate::ops::NodeProps| widgets.tab_of((serial, id), p);
        let sizes = &self.slot_size;
        let slot = |id: u32| sizes.get(&(serial, id)).copied();
        let anims = &self.anims;
        let sizing = |id: u32| anims.get(&(serial, id)).and_then(NodeAnim::sizing);
        let mut cx = LayoutCx {
            theme: &self.theme,
            fonts: &mut self.fonts,
            texts: &mut self.texts,
            scale: self.scale,
            state: &state,
            tab: &tab,
            slot: &slot,
            bar_tabs,
            sizing: &sizing,
        };
        let rt = &mut self.roots.entry(k).or_default().tree;
        let lay = layout::layout_root(doc, k.1, avail, &mut cx, rt);
        self.work.layouts += 1;
        let at = match surface {
            Some(Surface::Window { .. }) => {
                let p = doc.nodes.get(&k.1).map(|n| Arc::clone(&n.props));
                let size = lay.size;
                let place = self.widgets.places.get(&k).copied();
                let mut at = [(self.screen[0] - size[0]) * 0.5, (self.screen[1] - size[1]) * 0.5];
                if let Some(p) = &p {
                    if let Some(d) = p.dock {
                        let rtl = lay.nodes.first().is_some_and(|n| n.inh.direction == Direction::Rtl);
                        at = match (d, rtl) {
                            (crate::ops::Dock::Top, _) => [at[0], 24.0],
                            (crate::ops::Dock::Bottom, _) => [at[0], self.screen[1] - size[1] - 24.0],
                            (crate::ops::Dock::Start, false) | (crate::ops::Dock::End, true) => [24.0, at[1]],
                            _ => [self.screen[0] - size[0] - 24.0, at[1]],
                        };
                    } else if p.x.is_some() || p.y.is_some() {
                        at = [p.x.unwrap_or(at[0]), p.y.unwrap_or(at[1])];
                    } else {
                        let slot = self.roots.get(&k).map_or_else(
                            || {
                                *cascade = (*cascade + 1) % 6;
                                *cascade
                            },
                            |_| 0,
                        );
                        #[allow(clippy::cast_precision_loss)]
                        let off = slot as f32 * 40.0;
                        at = [at[0] + off, at[1] + off];
                    }
                    if let Some(pl) = place
                        && pl.against == [p.x, p.y, p.width, p.height]
                    {
                        at = [pl.x, pl.y];
                    }
                }
                [
                    at[0].clamp(0.0, (self.screen[0] - 80.0).max(0.0)),
                    at[1].clamp(0.0, (self.screen[1] - TITLE_BAR).max(0.0)),
                ]
            }
            _ => self.roots.get(&k).map_or([0.0, 0.0], |r| r.at),
        };
        let r = self.roots.entry(k).or_default();
        r.layout = lay;
        r.at = at;
        r.surface = surface;
        if self.retarget(k) {
            // (laid out at the size it eases from, not at the one it eases to)
            self.relayout_avail(k, surface, cascade, avail);
        }
    }

    fn repaint(&mut self, k: Key) {
        let bar = self.bar_of(k);
        let Some(doc) = self.mods.get(&k.0) else { return };
        let Some(r) = self.roots.get(&k) else { return };
        let s = self.scale;
        let focus = self.focus.filter(|f| f.0 == k.0 && self.window_focus == Some(k)).map(|f| (f.1, self.ring));
        let caret_on = self.caret_on();
        let editor = match &mut self.editor {
            Some((ek, e, _)) if ek.0 == k.0 => Some((ek.1, e)),
            _ => None,
        };
        let title = match r.surface {
            Some(Surface::Window { .. }) => {
                let t = doc.nodes.get(&k.1).and_then(|n| n.props.title.clone());
                Some(match t {
                    Some(t) => format!("{}: {t}", doc.name),
                    None => doc.name.to_string(),
                })
            }
            _ => None,
        };
        let mut cx = PaintCx {
            theme: &self.theme,
            fonts: &mut self.fonts,
            atlas: &mut self.atlas,
            texts: &mut self.texts,
            scale: s,
            origin: [r.at[0] * s, r.at[1] * s],
            widgets: &self.widgets,
            focus,
            editor,
            caret_on,
            glyphs: self.last.glyphs,
            title,
            bar,
            looks: &self.anims,
        };
        let painted = paint::paint_root(&r.layout, doc, &mut cx);
        self.work.paints += 1;
        // (a List takes the focus as the window's first does: an autoFocus table drawn a flush after the window opened)
        let auto_of =
            |h: &paint::Hit| h.props.auto_focus && !h.props.disabled && (h.kind.focusable() || h.kind == Kind::List);
        let mut was_auto: Vec<u32> = Vec::new();
        if let Some(r) = self.roots.get_mut(&k) {
            was_auto = r.painted.hits.iter().filter(|h| auto_of(h)).map(|h| h.id).collect();
            r.painted = painted;
            r.dirty = false;
            r.repaint = false;
        }
        // (a root that stays open: the focused control gone (a page swapped for a question in the same hosted page),
        //  or an autoFocus control new in it while the focus is the root's (a link Back came to, a question's
        //  default): that autoFocus control takes the focus, as it would have as the window opened)
        let ours = match self.focus {
            Some(f) => f.0 == k.0,
            None => self.window_focus == Some(k) || self.hosted.is_some_and(|h| h.0 == k),
        };
        let lost = match self.focus {
            Some(f) => ours && self.hit(f).is_none(),
            None => ours,
        };
        if ours && !self.want_focus.iter().any(|w| w.0 == k) {
            let auto = self.roots.get(&k).and_then(|r| {
                let hits = &r.painted.hits;
                hits.iter()
                    .find(|h| auto_of(h) && !was_auto.contains(&h.id))
                    .or_else(|| if lost { hits.iter().find(|h| auto_of(h)) } else { None })
                    // (none asks: its first control past a tab strip, the new page's first row after a tab switch)
                    .or_else(|| {
                        if lost && self.focus.is_some() {
                            hits.iter().find(|h| h.kind.focusable() && !h.props.disabled && h.kind != Kind::Tabs)
                        } else {
                            None
                        }
                    })
                    .map(|h| h.id)
            });
            if let Some(id) = auto
                && self.focus != Some((k.0, id))
            {
                self.set_focus(Some((k.0, id)));
            }
        }
        // (a window that asked for the focus as it opened takes it now it has controls; painted with none yet, as the
        //  menu's "Loading…" is, it takes the window's focus and keeps its ask for the first control that shows, unless
        //  the focus went elsewhere meanwhile)
        if let Some(i) = self.want_focus.iter().position(|w| w.0 == k) {
            let took = self.want_focus[i].1;
            if took && (self.window_focus != Some(k) || self.focus.is_some_and(|f| f.0 == k.0 && self.hit(f).is_some()))
            {
                self.want_focus.remove(i);
                return;
            }
            self.window_focus = Some(k);
            let first = self.roots.get(&k).and_then(|r| {
                let hits = &r.painted.hits;
                hits.iter()
                    .find(|h| h.props.auto_focus && !h.props.disabled && (h.kind.focusable() || h.kind == Kind::List))
                    .or_else(|| {
                        // (a List takes the focus as the D-pad's walk does: its rows are its own)
                        hits.iter().find(|h| (h.kind.focusable() && !h.props.disabled) || h.kind == Kind::List)
                    })
                    .map(|h| h.id)
            });
            match first {
                Some(id) => {
                    self.want_focus.remove(i);
                    self.set_focus(Some((k.0, id)));
                }
                None => self.want_focus[i].1 = true,
            }
        }
    }

    fn events_after_paint(&mut self) {
        let mut posts = Vec::new();
        for (k, r) in &self.roots {
            for (id, size) in &r.painted.sizes {
                let key = (k.0, *id);
                if self.widgets.sizes.get(&key) != Some(size) {
                    posts.push((key, Ev::Layout, Payload::Size(size[0], size[1]), Some(*size), None));
                }
            }
            for (id, f, l) in &r.painted.ranges {
                let key = (k.0, *id);
                if self.widgets.range.get(&key) != Some(&(*f, *l)) {
                    posts.push((key, Ev::Range, Payload::Range(*f, *l), None, Some((*f, *l))));
                }
            }
        }
        for (key, kind, p, size, range) in posts {
            if let Some(sz) = size {
                self.widgets.sizes.insert(key, sz);
                self.post_if(key, want::LAYOUT, kind, p);
            } else if let Some(rg) = range {
                self.widgets.range.insert(key, rg);
                self.post_if(key, want::RANGE, kind, p);
            }
        }
    }

    // ---- input ----

    /// The hosted page's top Tabs (the first Tabs down its Boxes from its root) and the host's banner, when `k` is the
    /// hosted page and its host has a banner: those titles are drawn there.
    fn bar_of(&self, k: Key) -> Option<(u32, [f32; 4])> {
        let bar = self.hosted_bar.filter(|_| self.hosted.is_some_and(|h| h.0 == k))?;
        let d = self.mods.get(&k.0)?;
        let mut at = vec![(k.1, 0usize)];
        while let Some((id, depth)) = at.pop() {
            let Some(n) = d.nodes.get(&id) else { continue };
            match n.kind {
                Kind::Tabs => return Some((id, bar)),
                Kind::Box | Kind::Window if depth < crate::caps::DEPTH => {
                    at.extend(n.children.iter().rev().map(|c| (*c, depth + 1)));
                }
                _ => {}
            }
        }
        None
    }

    fn window_frame(&self, k: Key) -> Option<[f32; 4]> {
        let r = self.roots.get(&k)?;
        let s = self.scale;
        Some([r.at[0] * s, r.at[1] * s, (r.at[0] + r.layout.size[0]) * s, (r.at[1] + r.layout.size[1]) * s])
    }

    fn window_at(&self, p: [f32; 2]) -> Option<Key> {
        if let Some(h) = self.hosted.map(|h| h.0)
            && self.last.has(flag::HOSTED)
        {
            let over = self.window_frame(h).is_some_and(|f| inside(f, p))
                || self.hosted_bar.is_some_and(|b| inside(b, p) && self.bar_of(h).is_some());
            return over.then_some(h);
        }
        self.z.iter().rev().copied().find(|k| {
            !self.widgets.closed.get(k).copied().unwrap_or(false) && self.window_frame(*k).is_some_and(|f| inside(f, p))
        })
    }

    fn hit(&self, k: Key) -> Option<&Hit> {
        self.roots.iter().filter(|(rk, _)| rk.0 == k.0).find_map(|(_, r)| r.painted.hits.iter().find(|h| h.id == k.1))
    }

    /// A window's (or the hosted page's) controls, and those of its slots' fillers after their slot's, in its Scrolls
    /// and cut to its view.
    fn hits_of(&self, w: Key) -> Vec<Hit> {
        let mut out = self.roots.get(&w).map(|r| r.painted.hits.clone()).unwrap_or_default();
        let mut inside = Vec::new();
        self.fillers_in(w, 0, &mut inside);
        for (f, slot) in inside {
            let (Some(r), Some(sa)) = (self.roots.get(&f), self.slot_at.get(&slot)) else { continue };
            for h in &r.painted.hits {
                let mut h = h.clone();
                h.visible = crate::draw::intersect(h.visible, sa.visible);
                h.scrollers.extend(sa.scrollers.iter().copied());
                out.push(h);
            }
        }
        out
    }

    fn top_hit(&self, w: Key, p: [f32; 2], pred: &dyn Fn(&Hit) -> bool) -> Option<Hit> {
        self.hits_of(w).into_iter().rev().find(|h| pred(h) && inside(h.visible, p))
    }

    /// The control a click at `p` on its row's name means: the nearest enabled focusable control to the right of `p`
    /// on the same line (`p` within its height), within half the window's width (a Field's label and its control).
    fn labelled_at(&self, w: Key, p: [f32; 2]) -> Option<Key> {
        let frame = self.window_frame(w).unwrap_or_default();
        let reach = (frame[2] - frame[0]) * 0.5;
        self.hits_of(w)
            .into_iter()
            .filter(|h| h.kind.focusable() && !h.props.disabled)
            .filter(|h| p[1] >= h.visible[1] && p[1] < h.visible[3] && h.visible[0] > p[0])
            .filter(|h| h.visible[0] - p[0] <= reach)
            .min_by(|a, b| a.visible[0].total_cmp(&b.visible[0]))
            .map(|h| (h.serial, h.id))
    }

    fn set_focus(&mut self, to: Option<Key>) {
        if self.focus == to {
            return;
        }
        if let Some(was) = self.focus {
            self.post_if(was, want::BLUR, Ev::Blur, Payload::None);
            self.dirty_root_of(was);
        }
        self.focus = to;
        if let Some(now) = to {
            self.post_if(now, want::FOCUS, Ev::Focus, Payload::None);
            self.dirty_root_of(now);
            self.reveal(now);
        }
    }

    /// The focused control kept in view in its Scrolls (the least scroll that shows it).
    fn reveal(&mut self, k: Key) {
        let Some(h) = self.hit(k).cloned() else { return };
        let s = self.scale;
        for sc in &h.scrollers {
            let sk = *sc;
            let Some(view) = self.hit(sk).map(|x| x.visible) else { continue };
            let d = nav::reveal_delta(h.rect[1], h.rect[3] - h.rect[1], view[1], view[3] - view[1]) / s;
            if d != 0.0 {
                let o = self.widgets.scroll.entry(sk).or_insert([0.0; 2]);
                o[1] = (o[1] + d).max(0.0);
                self.dirty_root_of(sk);
            }
        }
    }

    fn scroll_by(&mut self, k: Key, dy: f32) {
        let ext = self.roots.values().flat_map(|r| r.painted.extents.iter()).find(|e| e.0 == k.1).map(|e| (e.1, e.2));
        let most = ext.map_or(f32::INFINITY, |(view, content)| (content[1] - view[1]).max(0.0));
        let o = self.widgets.scroll.entry(k).or_insert([0.0; 2]);
        let next = (o[1] + dy).clamp(0.0, most);
        if (next - o[1]).abs() > f32::EPSILON {
            o[1] = next;
            // (a follower scrolled back from its end stays there, until it is scrolled to its end again)
            if next < most - 0.5 {
                self.unfollowed.insert(k);
            } else {
                self.unfollowed.remove(&k);
            }
            self.dirty_root_of(k);
        }
    }

    fn close_window(&mut self, w: Key) {
        // (the hosted page's close box: its host closes it, as its "@close" control asks)
        if self.hosted.is_some_and(|h| h.0 == w) {
            self.host_asks |= out::CLOSE;
        }
        self.widgets.closed.insert(w, true);
        self.post(w.0, w.1, Ev::Close, Payload::None);
        if self.window_focus == Some(w) {
            self.window_focus = None;
        }
        self.editor = None;
        self.widgets.listening = None;
        self.serial += 1;
    }

    fn end_edit(&mut self, keep: bool) {
        if let Some((k, e, before)) = self.editor.take() {
            if !keep {
                self.post_if(k, want::CHANGE, Ev::Change, Payload::Text(before.to_string()));
            }
            let _ = e;
            self.dirty_root_of(k);
        }
    }

    fn begin_edit(&mut self, k: Key) {
        let Some(n) = self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)) else { return };
        if n.props.disabled {
            return;
        }
        let text: Arc<str> = n.props.text.clone().unwrap_or_else(|| Arc::from(""));
        let lay = self.roots.values().find_map(|r| r.layout.index.get(&k.1).and_then(|i| r.layout.nodes.get(*i)));
        let ts = lay.map_or_else(
            || crate::text::TextStyle { wrap: false, ..crate::text::TextStyle::default() },
            |l| layout::text_style(&l.inh, &n.props),
        );
        let multiline = n.props.multiline;
        let width = lay.map(|l| l.rect[2] - 24.0);
        let max = n.props.max_length.and_then(|m| usize::try_from(m).ok());
        let mut e = Editor::new(&mut self.fonts, &text, &crate::text::TextStyle { wrap: multiline, ..ts }, self.scale);
        e.set_multiline(multiline);
        e.set_max_length(max);
        e.set_width(&mut self.fonts, if multiline { width } else { None });
        self.editor = Some((k, e, text));
        self.caret_t = 0.0;
        self.dirty_root_of(k);
    }

    /// A Canvas with `onPointer` told the pointer's moves over it, the left button let go over it, and its leaving
    /// (moved off it, onto a window or a control above it, or out of the picture).
    fn canvas_pointer(&mut self, inp: &Input, over_window: Option<Key>) {
        let p = inp.pointer;
        let s = self.scale;
        let now = over_window.filter(|_| inp.has(flag::POINTER_IN)).and_then(|w| {
            self.top_hit(w, p, &|h| h.kind.focusable() || matches!(h.kind, Kind::Canvas | Kind::List))
                .filter(|h| h.kind == Kind::Canvas && h.props.want & want::POINTER != 0)
        });
        let key = now.as_ref().map(|h| (h.serial, h.id));
        if let Some(was) = self.canvas_over.filter(|w| Some(*w) != key) {
            let at = self.hit(was).map_or([0.0; 2], |h| [(p[0] - h.rect[0]) / s, (p[1] - h.rect[1]) / s]);
            self.post(was.0, was.1, Ev::Pointer, Payload::Pointer(at[0], at[1], "leave"));
        }
        if let Some(h) = &now
            && (p != self.last.pointer || self.canvas_over != key)
        {
            self.post(
                h.serial,
                h.id,
                Ev::Pointer,
                Payload::Pointer((p[0] - h.rect[0]) / s, (p[1] - h.rect[1]) / s, "move"),
            );
        }
        if let Some(h) = now.filter(|_| inp.released & button::LEFT != 0) {
            self.post(
                h.serial,
                h.id,
                Ev::Pointer,
                Payload::Pointer((p[0] - h.rect[0]) / s, (p[1] - h.rect[1]) / s, "up"),
            );
        }
        self.canvas_over = key;
    }

    /// The player's input this tick: the pointer (hover, drags, presses, the wheel), then the keys and the controller
    /// for the window with the focus.
    fn input(&mut self, inp: &Input) {
        let p = inp.pointer;
        // (the pointer: hover, drags, presses)
        if inp.pointer != self.last.pointer || inp.pressed != 0 || inp.released != 0 {
            self.ring = false;
        }
        let over_window = self.window_at(p);
        let hover = over_window
            .and_then(|w| self.top_hit(w, p, &|h| h.kind.focusable() && !h.props.disabled))
            .map(|h| (h.serial, h.id));
        self.hover = hover;
        self.canvas_pointer(inp, over_window);
        self.drag_to(p);
        if inp.pressed & button::LEFT != 0 {
            self.left_press(inp, over_window);
        }
        if inp.released & button::LEFT != 0 {
            self.left_release(p);
        }
        if inp.wheel[1] != 0.0
            && let Some(w) = over_window
            && let Some(h) = self.top_hit(w, p, &|h| matches!(h.kind, Kind::Scroll | Kind::List))
        {
            self.scroll_by((h.serial, h.id), -inp.wheel[1] * 48.0);
        }
        // (the keys and the controller: only for the window with the focus)
        let Some(w) = self.window_focus else { return };
        let pass = self.mods.get(&w.0).and_then(|d| d.nodes.get(&w.1)).is_some_and(|n| n.props.pass_input);
        if pass {
            return;
        }
        if inp.nav != 0 {
            self.ring = true;
        }
        if let Some(k) = self.widgets.listening {
            self.listen_key(k, inp);
            return;
        }
        // (a text being typed takes the keys and the text)
        if let Some(k) = self.editor.as_ref().map(|e| e.0) {
            self.edit_keys(k, inp);
            return;
        }
        self.nav_input(w, inp);
    }

    /// A drag goes on: a window moved, a Compare's or a Slider's value followed.
    fn drag_to(&mut self, p: [f32; 2]) {
        let s = self.scale;
        match self.widgets.drag {
            Some(Drag::Move(k, grab)) => {
                let pl = self.widgets.places.entry(k).or_default();
                pl.x = (p[0] - grab[0]) / s;
                pl.y = (p[1] - grab[1]) / s;
                if let Some(n) = self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)) {
                    pl.against = [n.props.x, n.props.y, n.props.width, n.props.height];
                }
                if let Some(r) = self.roots.get_mut(&k) {
                    r.at = [pl.x, pl.y];
                    r.dirty = true;
                }
            }
            Some(Drag::Compare(k)) => {
                if let Some(h) = self.hit(k).cloned() {
                    let v = f64::from(((p[0] - h.rect[0]) / (h.rect[2] - h.rect[0]).max(1.0)).clamp(0.0, 1.0));
                    if (v - h.props.value).abs() > 1e-3 {
                        self.post_if(k, want::CHANGE, Ev::Change, Payload::Number(v));
                    }
                }
            }
            Some(Drag::Slider(k)) => {
                if let (Some(h), Some(n)) = (
                    self.hit(k).cloned(),
                    self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)).map(|n| Arc::clone(&n.props)),
                ) {
                    let rtl = false;
                    let share = f64::from(((p[0] - h.rect[0]) / (h.rect[2] - h.rect[0]).max(1.0)).clamp(0.0, 1.0));
                    let v = slider_value(&n, n.value, 0, Some(if rtl { 1.0 - share } else { share }));
                    if n.commit_on_release {
                        self.widgets.pending.insert(k, v);
                        self.dirty_root_of(k);
                    } else if (v - n.value).abs() > f64::EPSILON {
                        self.post_if(k, want::CHANGE, Ev::Change, Payload::Number(v));
                    }
                }
            }
            _ => {}
        }
    }

    /// The left button pressed: a window raised and given the focus, then its close box, its title bar (a move), its
    /// grip (a resize) or the control under the pointer; outside every window, the input back to the game.
    fn left_press(&mut self, inp: &Input, over_window: Option<Key>) {
        let p = inp.pointer;
        let s = self.scale;
        match over_window {
            Some(w) => {
                self.z.retain(|x| *x != w);
                self.z.push(w);
                self.window_focus = Some(w);
                let frame = self.window_frame(w).unwrap_or_default();
                let bar = [frame[0], frame[1], frame[2], frame[1] + TITLE_BAR * s];
                let close = [frame[2] - TITLE_BAR * s, frame[1], frame[2], bar[3]];
                let grip = [frame[2] - 28.0 * s, frame[3] - 28.0 * s, frame[2], frame[3]];
                let resizable = self.mods.get(&w.0).and_then(|d| d.nodes.get(&w.1)).is_some_and(|n| n.props.resizable);
                if inside(close, p) {
                    self.close_window(w);
                } else if inside(bar, p)
                    && !self.mods.get(&w.0).and_then(|d| d.nodes.get(&w.1)).is_some_and(|n| n.props.fullscreen)
                {
                    self.widgets.drag = Some(Drag::Move(w, [p[0] - frame[0], p[1] - frame[1]]));
                } else if resizable && inside(grip, p) {
                    self.widgets.drag = Some(Drag::Resize(w, p));
                } else if let Some(h) =
                    self.top_hit(w, p, &|h| h.kind.focusable() || matches!(h.kind, Kind::Canvas | Kind::List))
                {
                    let k = (h.serial, h.id);
                    if h.kind == Kind::Canvas {
                        if h.props.want & want::POINTER != 0 {
                            self.post(
                                k.0,
                                k.1,
                                Ev::Pointer,
                                Payload::Pointer((p[0] - h.rect[0]) / s, (p[1] - h.rect[1]) / s, "down"),
                            );
                        }
                    } else if !h.props.disabled {
                        self.press_control(inp, k, &h);
                    }
                } else if let Some(k) = self.labelled_at(w, p) {
                    // (a click on a row's name, a Field's label: its control takes the focus, as an HTML label's)
                    self.set_focus(Some(k));
                }
            }
            None => {
                // (a click outside every window gives the input back to the game; the windows stay open)
                self.window_focus = None;
                self.end_edit(true);
            }
        }
    }

    /// A control pressed with the pointer (`h`, not disabled): it takes the press and the focus, and what its kind does.
    fn press_control(&mut self, inp: &Input, k: Key, h: &Hit) {
        let p = inp.pointer;
        let s = self.scale;
        self.press = Some(k);
        if self.editor.as_ref().is_some_and(|e| e.0 != k) {
            self.end_edit(true);
        }
        self.set_focus(Some(k));
        match h.kind {
            Kind::Slider => self.widgets.drag = Some(Drag::Slider(k)),
            Kind::Compare => self.widgets.drag = Some(Drag::Compare(k)),
            Kind::List => {
                // (the row under the pointer selected; pressed when let go over the list)
                let off = self.widgets.scroll.get(&k).map_or(0.0, |o| o[1]);
                let y = (p[1] - h.rect[1]) / s + off;
                if h.props.item_size > 0.0 && y >= 0.0 {
                    #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
                    let row = (y / h.props.item_size).floor() as u32;
                    if row < h.props.count && self.widgets.selected_of(k, &h.props) != Some(row) {
                        self.widgets.list.insert(k, (row, h.props.selected_index));
                        self.post_if(k, want::CHANGE, Ev::Change, Payload::Number(f64::from(row)));
                        self.dirty_root_of(k);
                    }
                }
            }
            Kind::TextInput => {
                if self.editor.is_none() {
                    self.begin_edit(k);
                }
                let fonts = &mut self.fonts;
                if let Some((_, e, _)) = &mut self.editor {
                    e.click(fonts, (p[0] - h.rect[0]) / s - 12.0, (p[1] - h.rect[1]) / s, inp.has(flag::SHIFT));
                }
            }
            Kind::Keybind => self.widgets.listening = Some(k),
            Kind::Choice => {
                let left = p[0] < (h.rect[0] + h.rect[2]) * 0.5;
                let v = choice_value(&h.props, if left { -1 } else { 1 });
                self.post_if(k, want::CHANGE, Ev::Change, Payload::Number(v));
            }
            Kind::Tabs => {
                let n = h.props.options.len().max(1);
                #[allow(clippy::cast_precision_loss, clippy::cast_possible_truncation, clippy::cast_sign_loss)]
                let t = (((p[0] - h.rect[0]) / (h.rect[2] - h.rect[0]).max(1.0)) * n as f32) as u32;
                self.choose_tab(k, h, t);
            }
            _ => {}
        }
    }

    /// The left button let go: a press over its control, a drag's end.
    fn left_release(&mut self, p: [f32; 2]) {
        if let Some(k) = self.press.take() {
            let still = self.hit(k).is_some_and(|h| inside(h.visible, p));
            let kind = self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)).map(|n| n.kind);
            if still && kind == Some(Kind::Pressable) {
                self.post_if(k, want::PRESS, Ev::Press, Payload::None);
            }
            // (a List's row: the one selected as it was pressed)
            if still
                && kind == Some(Kind::List)
                && let Some(props) = self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)).map(|n| Arc::clone(&n.props))
                && let Some(n) = self.widgets.selected_of(k, &props)
            {
                self.post_if(k, want::PRESS, Ev::Press, Payload::Number(f64::from(n)));
            }
        }
        match self.widgets.drag.take() {
            Some(Drag::Move(k, _)) => {
                if let Some(pl) = self.widgets.places.get(&k).copied() {
                    self.post_if(k, want::MOVE, Ev::Move, Payload::Point(pl.x, pl.y));
                }
            }
            Some(Drag::Resize(k, _)) => {
                if let Some(r) = self.roots.get(&k) {
                    let size = r.layout.size;
                    self.post_if(k, want::RESIZE, Ev::Resize, Payload::Size(size[0], size[1] - TITLE_BAR));
                }
            }
            Some(Drag::Slider(k)) => {
                if let Some(v) = self.widgets.pending.remove(&k) {
                    self.post_if(k, want::CHANGE, Ev::Change, Payload::Number(v));
                    self.dirty_root_of(k);
                }
            }
            _ => {}
        }
    }

    /// A Keybind waiting (`k`) takes the first key; Back stops it.
    fn listen_key(&mut self, k: Key, inp: &Input) {
        if inp.nav & navb::BACK != 0 {
            self.widgets.listening = None;
            self.dirty_root_of(k);
            return;
        }
        if let Some(name) = inp.keys.iter().filter(|v| **v != vk::ESCAPE).find_map(|v| key_name(*v)) {
            self.widgets.listening = None;
            self.post_if(k, want::CHANGE, Ev::Change, Payload::Text(name));
            self.dirty_root_of(k);
        }
    }

    /// A text being typed (`k`) takes the keys and the text.
    fn edit_keys(&mut self, k: Key, inp: &Input) {
        if inp.nav & navb::BACK != 0 {
            self.end_edit(false);
            return;
        }
        let mut changed = false;
        let mut submit = false;
        let fonts = &mut self.fonts;
        if let Some((_, e, _)) = &mut self.editor {
            for key in &inp.keys {
                // (Ctrl+C and Ctrl+X: the selection to the clipboard, the renderer's to write; X then deletes it)
                if inp.has(flag::CTRL) && (*key == vk::C || *key == vk::X) {
                    if let Some(t) = e.selected_text().filter(|t| !t.is_empty()) {
                        self.copied = Some(Arc::from(t));
                        if *key == vk::X && e.key(fonts, vk::DELETE, false, false) == EditOutcome::Changed {
                            changed = true;
                        }
                    }
                    continue;
                }
                match e.key(fonts, *key, inp.has(flag::SHIFT), inp.has(flag::CTRL)) {
                    EditOutcome::Changed => changed = true,
                    EditOutcome::Submit => submit = true,
                    _ => {}
                }
            }
            if !inp.text.is_empty() {
                e.insert(fonts, &inp.text);
                changed = true;
            }
            if inp.compose != self.last.compose {
                if inp.compose.is_empty() {
                    e.clear_compose(fonts);
                } else {
                    e.set_compose(fonts, &inp.compose, inp.compose_caret);
                }
            }
        }
        let text = self.editor.as_ref().map(|e| e.1.text().to_string()).unwrap_or_default();
        if changed {
            self.post_if(k, want::CHANGE, Ev::Change, Payload::Text(text.clone()));
            self.caret_t = 0.0;
        }
        if changed || inp.compose != self.last.compose || !inp.keys.is_empty() {
            self.dirty_root_of(k);
        }
        if submit {
            self.post_if(k, want::SUBMIT, Ev::Submit, Payload::Text(text));
            self.end_edit(true);
        }
    }

    /// The controller's and the keys' navigation in window `w`: Back, the control with the focus, Tabs, the focus moved.
    fn nav_input(&mut self, w: Key, inp: &Input) {
        let hits = self.hits_of(w);
        if inp.nav & navb::BACK != 0 {
            if self.hosted.is_some_and(|h| h.0 == w) {
                // (the hosted page: its "@back" or "@no" control pressed, else the host goes back)
                let to = ["@back", "@no"].iter().find_map(|fk| {
                    hits.iter().find(|h| h.props.focus_key.as_deref() == Some(*fk) && !h.props.disabled)
                });
                match to {
                    Some(h) => {
                        let k = (h.serial, h.id);
                        self.post_if(k, want::PRESS, Ev::Press, Payload::None);
                    }
                    None => self.host_asks |= out::BACK,
                }
                return;
            }
            self.close_window(w);
            return;
        }
        let cur = self.focus.and_then(|f| hits.iter().find(|h| (h.serial, h.id) == f)).cloned();
        let rtl = cur.as_ref().and_then(|h| {
            self.roots
                .get(&w)
                .and_then(|r| r.layout.index.get(&h.id).and_then(|i| r.layout.nodes.get(*i)))
                .map(|l| l.inh.direction == Direction::Rtl)
        }) == Some(true);
        if let Some(h) = &cur
            && self.nav_control(w, inp, h, rtl)
        {
            return;
        }
        if inp.nav & (navb::TAB_PREV | navb::TAB_NEXT) != 0
            && let Some(t) = hits.iter().find(|h| h.kind == Kind::Tabs)
        {
            let k = (t.serial, t.id);
            let cur = self.widgets.tab_of(k, &t.props);
            let n = u32::try_from(t.props.options.len()).unwrap_or(1).max(1);
            let next = if inp.nav & navb::TAB_PREV != 0 { (cur + n - 1) % n } else { (cur + 1) % n };
            let t = t.clone();
            self.choose_tab(k, &t, next);
            return;
        }
        if let Some(dir) = nav_dir(inp.nav) {
            self.move_focus(&hits, cur.as_ref(), dir);
        }
    }

    /// The navigation of the control with the focus (`h`): a value stepped, a confirm or a reset. True when it took it.
    fn nav_control(&mut self, w: Key, inp: &Input, h: &Hit, rtl: bool) -> bool {
        let s = self.scale;
        let lr = |b: u32| -> i32 {
            let d = if b & navb::LEFT != 0 {
                -1
            } else if b & navb::RIGHT != 0 {
                1
            } else {
                0
            };
            if rtl { -d } else { d }
        };
        let k = (h.serial, h.id);
        let p = Arc::clone(&h.props);
        let horiz = lr(inp.nav);
        match h.kind {
            Kind::Slider if horiz != 0 => {
                let v = slider_value(&p, p.value, horiz, None);
                self.post_if(k, want::CHANGE, Ev::Change, Payload::Number(v));
                return true;
            }
            Kind::Choice if horiz != 0 => {
                self.post_if(k, want::CHANGE, Ev::Change, Payload::Number(choice_value(&p, horiz)));
                return true;
            }
            Kind::Compare if horiz != 0 => {
                let v = (p.value + 0.05 * f64::from(horiz)).clamp(0.0, 1.0);
                self.post_if(k, want::CHANGE, Ev::Change, Payload::Number(v));
                return true;
            }
            Kind::Tabs if horiz != 0 => {
                let t = self.widgets.tab_of(k, &p);
                let n = u32::try_from(p.options.len()).unwrap_or(1).max(1);
                let next = if horiz < 0 { (t + n - 1) % n } else { (t + 1) % n };
                self.choose_tab(k, h, next);
                return true;
            }
            Kind::List if inp.nav & (navb::UP | navb::DOWN) != 0 => {
                let step = if inp.nav & navb::UP != 0 { -1 } else { 1 };
                let sel = self.widgets.selected_of(k, &p);
                if let Some(n) = nav::list_step(sel, p.count, step) {
                    self.widgets.list.insert(k, (n, p.selected_index));
                    self.post_if(k, want::CHANGE, Ev::Change, Payload::Number(f64::from(n)));
                    // (the item reached scrolled into view, whether it is rendered yet or not)
                    let view = h.rect[3] - h.rect[1];
                    #[allow(clippy::cast_precision_loss)]
                    let top = n as f32 * p.item_size * s;
                    let off = self.widgets.scroll.get(&k).map_or(0.0, |o| o[1]) * s;
                    let d = nav::reveal_delta(top, p.item_size * s, off, view) / s;
                    if d != 0.0 {
                        self.scroll_by(k, d);
                    }
                    self.dirty_root_of(k);
                    return true;
                }
            }
            _ => {}
        }
        if inp.nav & navb::CONFIRM != 0 {
            match h.kind {
                Kind::Pressable => {
                    self.post_if(k, want::PRESS, Ev::Press, Payload::None);
                    // (a hosted page's "@close" control: pressed, then the host closes, as Back closes it)
                    let fk = p.focus_key.as_deref().unwrap_or("");
                    if self.hosted.is_some_and(|h| h.0 == w) && (fk == "@close" || fk.starts_with("@close:")) {
                        self.host_asks |= out::CLOSE;
                    }
                }
                Kind::List => {
                    if let Some(n) = self.widgets.selected_of(k, &p) {
                        self.post_if(k, want::PRESS, Ev::Press, Payload::Number(f64::from(n)));
                    }
                }
                Kind::TextInput => self.begin_edit(k),
                Kind::Keybind => {
                    self.widgets.listening = Some(k);
                    self.dirty_root_of(k);
                }
                Kind::Choice => self.post_if(k, want::CHANGE, Ev::Change, Payload::Number(choice_value(&p, 1))),
                _ => {}
            }
            return true;
        }
        if inp.nav & navb::RESET != 0 {
            self.post_if(k, want::RESET, Ev::Reset, Payload::None);
            return true;
        }
        false
    }

    /// The focus moved `dir` from `cur` among window's controls `hits` (and its Lists).
    fn move_focus(&mut self, hits: &[Hit], cur: Option<&Hit>, dir: Dir) {
        let focusable: Vec<&Hit> =
            hits.iter().filter(|h| h.kind.focusable() && !h.props.disabled || h.kind == Kind::List).collect();
        let items: Vec<Item> = focusable
            .iter()
            // (a control scrolled out of its Scroll's view is reached too, and the focus reveals it, so Down walks
            // a scrolling page to its end; not a List's rows, which the List walks itself)
            .map(|h| {
                let in_scroll = h
                    .scrollers
                    .first()
                    .is_some_and(|sc| hits.iter().any(|x| (x.serial, x.id) == *sc && x.kind == Kind::Scroll));
                let shows = h.visible[2] > h.visible[0] && h.visible[3] > h.visible[1];
                Item { rect: h.rect, shown: shows || in_scroll }
            })
            .collect();
        let at = cur.and_then(|c| focusable.iter().position(|h| (h.serial, h.id) == (c.serial, c.id)));
        if let Some(to) = nav::nav_focus(&items, at, dir).and_then(|i| focusable.get(i)) {
            let k = (to.serial, to.id);
            self.set_focus(Some(k));
        }
    }

    fn choose_tab(&mut self, k: Key, h: &Hit, t: u32) {
        let n = u32::try_from(h.props.options.len()).unwrap_or(0);
        if t >= n {
            return;
        }
        if h.props.selected_index.is_none() {
            self.widgets.tab.insert(k, t);
            self.dirty_root_of(k);
        }
        self.post_if(k, want::CHANGE, Ev::Change, Payload::Number(f64::from(t)));
    }

    /// Every mod's mounted trees as plain data, for `mod test` (`game.ui.tree()`): `[{mod, root, surface, node}]`,
    /// each node `{id, kind, text?, value?, props?, children}`: `value` a Keybind's or a TextInput's text, a Slider's,
    /// a Choice's or a Compare's number; `props` what a test finds a control by and reads, those given (focusKey,
    /// label, help, title, options, selected, disabled, autoFocus, name, of, unit, dock, passInput).
    #[must_use]
    pub fn tree(&self) -> serde_json::Value {
        fn node(d: &ModDoc, id: u32, depth: usize) -> serde_json::Value {
            let Some(n) = d.nodes.get(&id) else { return serde_json::Value::Null };
            let mut o = serde_json::Map::new();
            o.insert("id".into(), id.into());
            o.insert("kind".into(), n.kind.name().into());
            if n.kind == Kind::Text {
                o.insert("text".into(), (*n.text).into());
            }
            let p = &n.props;
            if let Some(t) = &p.text {
                o.insert("value".into(), (**t).into());
            } else if matches!(n.kind, Kind::Slider | Kind::Choice | Kind::Compare) {
                o.insert("value".into(), p.value.into());
            }
            let mut props = serde_json::Map::new();
            let texts = [
                ("focusKey", &p.focus_key),
                ("label", &p.label),
                ("help", &p.help),
                ("title", &p.title),
                ("name", &p.slot),
                ("of", &p.slot_of),
                ("unit", &p.unit),
            ];
            for (k, v) in texts {
                if let Some(v) = v {
                    props.insert(k.into(), (**v).into());
                }
            }
            if !p.options.is_empty() {
                props.insert("options".into(), p.options.iter().map(|t| serde_json::Value::from(&**t)).collect());
            }
            if let Some(i) = p.selected_index {
                props.insert("selected".into(), i.into());
            } else if p.selected {
                props.insert("selected".into(), true.into());
            }
            for (k, on) in [("disabled", p.disabled), ("autoFocus", p.auto_focus), ("passInput", p.pass_input)] {
                if on {
                    props.insert(k.into(), true.into());
                }
            }
            if let Some(dock) = p.dock {
                props.insert("dock".into(), dock.name().into());
            }
            if let Some(k) = p.scale {
                props.insert("displayScale".into(), k.into());
            }
            if !props.is_empty() {
                o.insert("props".into(), props.into());
            }
            if depth < crate::caps::DEPTH {
                let kids: Vec<serde_json::Value> = n.children.iter().map(|c| node(d, *c, depth + 1)).collect();
                o.insert("children".into(), kids.into());
            }
            o.into()
        }
        let mut out = Vec::new();
        for (s, d) in &self.mods {
            for r in &d.roots {
                let surface = match d.nodes.get(r).and_then(|n| n.mount) {
                    Some(Surface::Hud { .. }) => "hud",
                    Some(Surface::Window { .. }) => "window",
                    Some(Surface::Settings) => "settings",
                    Some(Surface::Debug) => "debug",
                    Some(Surface::World) => "world",
                    Some(Surface::Slot { .. }) => "slot",
                    Some(Surface::Screen) => "screen",
                    None => continue,
                };
                let closed =
                    self.widgets.closed.get(&(*s, *r)).copied().unwrap_or(false) || self.expired.contains(&(*s, *r));
                out.push(serde_json::json!({ "mod": s, "modId": &*d.id, "root": r, "surface": surface,
                    "closed": closed, "node": node(d, *r, 1) }));
            }
        }
        out.into()
    }

    /// The node a test names: by id, or the first Text whose text is `text` (or holds it), then the nearest control
    /// it is inside (for `press`).
    #[must_use]
    pub fn find(&self, text: &str) -> Option<Key> {
        for (s, d) in &self.mods {
            let mut ids: Vec<&u32> = d.nodes.keys().collect();
            ids.sort_unstable();
            for id in ids {
                let n = &d.nodes[id];
                if n.kind == Kind::Text && (&*n.text == text || n.text.contains(text)) {
                    let mut at = *id;
                    let mut steps = 0;
                    while let Some(x) = d.nodes.get(&at) {
                        if x.kind.focusable() || steps > crate::caps::DEPTH {
                            return Some((*s, at));
                        }
                        if x.parent == 0 {
                            break;
                        }
                        at = x.parent;
                        steps += 1;
                    }
                    return Some((*s, *id));
                }
            }
        }
        None
    }

    /// The player gives a control a value at once, as its own input would (for `mod test`, `game.ui.change`): a
    /// Slider's or a Choice's number, a Tabs' tab, a List's row, a TextInput's text, a Keybind's key; heard as its
    /// change at the mod's next frame. False when it is no such control, is disabled or hears no change.
    pub fn change(&mut self, k: Key, payload: Payload) -> bool {
        let Some(n) = self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)) else { return false };
        let (kind, p) = (n.kind, Arc::clone(&n.props));
        if p.disabled || !self.props_want(k, want::CHANGE) {
            return false;
        }
        let index = match &payload {
            Payload::Number(v) if *v >= 0.0 && v.fract() == 0.0 => u32::try_from(*v as u64).ok(),
            _ => None,
        };
        match (kind, &payload) {
            (Kind::Tabs, _) => {
                let Some(t) = index.filter(|t| (*t as usize) < p.options.len()) else { return false };
                if p.selected_index.is_none() {
                    self.widgets.tab.insert(k, t);
                    self.dirty_root_of(k);
                }
            }
            (Kind::List, _) => {
                let Some(i) = index.filter(|i| *i < p.count) else { return false };
                self.widgets.list.insert(k, (i, p.selected_index));
                self.dirty_root_of(k);
            }
            (Kind::Slider | Kind::Choice | Kind::Compare, Payload::Number(_))
            | (Kind::TextInput | Kind::Keybind, Payload::Text(_)) => {}
            _ => return false,
        }
        self.post(k.0, k.1, Ev::Change, payload);
        true
    }

    /// The player acts on a control at once, as its own input would (for `mod test`: `game.ui.activate`, `submit`,
    /// `reset`): a Pressable pressed (its confirm), a TextInput's text submitted (its Enter), a control's default asked
    /// for (Delete); heard at the mod's next frame. False when it is disabled or hears no such event.
    pub fn act(&mut self, k: Key, kind: Ev, payload: Payload) -> bool {
        let w = match kind {
            Ev::Press => want::PRESS,
            Ev::Submit => want::SUBMIT,
            Ev::Reset => want::RESET,
            _ => return false,
        };
        let disabled = self.mods.get(&k.0).and_then(|d| d.nodes.get(&k.1)).is_none_or(|n| n.props.disabled);
        if disabled || !self.props_want(k, w) {
            return false;
        }
        self.post(k.0, k.1, kind, payload);
        true
    }

    /// Where a node was drawn, target px (its middle), for a test's click.
    #[must_use]
    pub fn middle_of(&self, k: Key) -> Option<[f32; 2]> {
        if let Some(h) = self.hit(k) {
            return Some([(h.rect[0] + h.rect[2]) * 0.5, (h.rect[1] + h.rect[3]) * 0.5]);
        }
        let r = self.layout_of(k.0, k.1)?;
        Some([(r[0] + r[2] * 0.5) * self.scale, (r[1] + r[3] * 0.5) * self.scale])
    }

    /// The input of a present with nothing pressed, for the tests: the pointer at `p`.
    #[must_use]
    pub fn pointer_input(p: [f32; 2]) -> Input {
        Input { flags: flag::POINTER_IN, pointer: p, ..Input::default() }
    }

    /// A place a window was dragged to, as the player left it (the tests).
    #[must_use]
    pub fn place_of(&self, k: Key) -> Option<Place> {
        self.widgets.places.get(&k).copied()
    }

    /// Every window mounted, back to front, for `mod test` (`game.ui.windows()`): `{mod, root, title, open, focused,
    /// x, y, width, height}`, its frame in target px (its title bar included; 0 until it is first drawn). Closed by
    /// the player is `open: false`; closed by its mod, it is not mounted.
    #[must_use]
    pub fn windows(&self) -> serde_json::Value {
        let list: Vec<serde_json::Value> = self
            .z
            .iter()
            .filter_map(|k| {
                let n = self.mods.get(&k.0)?.nodes.get(&k.1)?;
                let f = self.window_frame(*k).unwrap_or_default();
                Some(serde_json::json!({
                    "mod": k.0, "root": k.1, "title": n.props.title.as_deref().unwrap_or(""),
                    "open": !self.widgets.closed.get(k).copied().unwrap_or(false),
                    "focused": self.window_focus == Some(*k),
                    "x": f[0], "y": f[1], "width": f[2] - f[0], "height": f[3] - f[1],
                }))
            })
            .collect();
        list.into()
    }

    /// Where the player presses on a window, target px: its title bar's middle, its close box's and its resize
    /// grip's (what `game.ui.close`, `move` and `resize` press); none until it is drawn.
    #[must_use]
    pub fn window_handles(&self, k: Key) -> Option<[[f32; 2]; 3]> {
        let f = self.window_frame(k)?;
        let (s, bar) = (self.scale, TITLE_BAR * self.scale);
        Some([
            [(f[0] + f[2] - bar) * 0.5, f[1] + bar * 0.5],
            [f[2] - bar * 0.5, f[1] + bar * 0.5],
            [f[2] - 14.0 * s, f[3] - 14.0 * s],
        ])
    }

    /// A point of the target that no open window (nor the hosted page) covers, for a test's click outside them all.
    #[must_use]
    pub fn outside_windows(&self) -> Option<[f32; 2]> {
        let (w, h) = (self.screen[0] * self.scale, self.screen[1] * self.scale);
        let hosted = self.hosted.and_then(|x| self.window_frame(x.0));
        (0..=16u8)
            .flat_map(|i| (0..=9u8).map(move |j| [w * f32::from(i) / 16.0, h * f32::from(j) / 9.0]))
            .map(|p| [p[0].clamp(1.0, (w - 1.0).max(1.0)), p[1].clamp(1.0, (h - 1.0).max(1.0))])
            .find(|p| self.window_at(*p).is_none() && hosted.is_none_or(|f| !inside(f, *p)))
    }

    /// The page the renderer hosts now (its root), for the tests.
    #[must_use]
    pub fn hosted(&self) -> Option<Key> {
        self.hosted.map(|h| h.0)
    }

    /// A Canvas's draw list as its mod sent it, checked, for `mod test` (`game.ui.canvas()`): each command an object
    /// (`rect` x y w h fill stroke lineWidth radius, `line` x1 y1 x2 y2 color lineWidth, `circle` x y r fill stroke
    /// lineWidth, `path` points fill stroke lineWidth closed, `text` x y text color size align bold, `image` src x y w
    /// h tint fit, `clip` x y w h, `unclip`), its colours as [`Core::color`] gives one (null: none, or the ink). None:
    /// no Canvas of that key.
    #[must_use]
    pub fn canvas_of(&self, k: Key) -> Option<serde_json::Value> {
        use crate::canvas::{Cmd, Fit};
        use crate::text::TextAlign;
        use serde_json::json;
        let n = self.mods.get(&k.0)?.nodes.get(&k.1).filter(|n| n.kind == Kind::Canvas)?;
        let Some(list) = n.draw.as_deref() else { return Some(json!([])) };
        let c = |c: &Option<crate::style::Color>| c.map(|c| self.theme.color(c));
        let wh = |r: &[f32; 4]| (r[0], r[1], r[2] - r[0], r[3] - r[1]);
        let out: Vec<serde_json::Value> = list
            .cmds
            .iter()
            .map(|cmd| match cmd {
                Cmd::Rect { rect, fill, stroke, line, radius } => {
                    let (x, y, w, h) = wh(rect);
                    json!({ "op": "rect", "x": x, "y": y, "w": w, "h": h, "fill": c(fill), "stroke": c(stroke),
                        "lineWidth": line, "radius": radius })
                }
                Cmd::Line { a, b, color, line } => json!({ "op": "line", "x1": a[0], "y1": a[1], "x2": b[0],
                    "y2": b[1], "color": c(color), "lineWidth": line }),
                Cmd::Circle { c: at, r, fill, stroke, line } => json!({ "op": "circle", "x": at[0], "y": at[1],
                    "r": r, "fill": c(fill), "stroke": c(stroke), "lineWidth": line }),
                Cmd::Path { first, count, fill, stroke, line, closed } => {
                    let pts = list.points.get(*first..first.saturating_add(*count)).unwrap_or_default();
                    json!({ "op": "path", "points": pts, "fill": c(fill), "stroke": c(stroke), "lineWidth": line,
                        "closed": closed })
                }
                Cmd::Text { at, first, len, color, size, align, bold } => {
                    let text = list.text.get(*first..first.saturating_add(*len)).unwrap_or_default();
                    let align = match align {
                        TextAlign::Center => "center",
                        TextAlign::End => "end",
                        _ => "start",
                    };
                    json!({ "op": "text", "x": at[0], "y": at[1], "text": text, "color": c(color), "size": size,
                        "align": align, "bold": bold })
                }
                Cmd::Image { src, rect, tint, fit } => {
                    let fit = match fit {
                        Fit::Contain => "contain",
                        Fit::Cover => "cover",
                        Fit::Fill => "fill",
                        Fit::None => "none",
                    };
                    let (x, y, w, h) = wh(rect);
                    json!({ "op": "image", "src": list.images.get(*src), "x": x, "y": y, "w": w, "h": h,
                        "tint": c(tint), "fit": fit })
                }
                Cmd::Clip { rect } => {
                    let (x, y, w, h) = wh(rect);
                    json!({ "op": "clip", "x": x, "y": y, "w": w, "h": h })
                }
                Cmd::Unclip => json!({ "op": "unclip" }),
            })
            .collect();
        Some(out.into())
    }

    /// The image an Image node shows, for `mod test`: its src, and its pixels' size once the UI thread has them.
    #[must_use]
    pub fn image_of(&self, k: Key) -> Option<(Arc<str>, Option<[u32; 2]>)> {
        let d = self.mods.get(&k.0)?;
        let src = d.nodes.get(&k.1).filter(|n| n.kind == Kind::Image)?.props.src.clone()?;
        let size = d.images.get(&src).map(|i| [i.width, i.height]);
        Some((src, size))
    }
}

#[cfg(test)]
mod tests;
