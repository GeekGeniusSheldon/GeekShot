//! The glyph atlas: glyphs rasterised by zeno from skrifa's outlines (parley's own font reader) into pages the renderer keeps as textures (`docs/dev/reference/ui-draw-list.md`,
//! "Pages").
//!
//! - **Pages** are 1024 x 1024: R8 for coverage masks, RGBA8 (straight alpha, sRGB-encoded) for colour glyphs. A glyph
//!   goes on a shelf of a page of its format (a shelf packer: rows of glyphs of about one height), with a texel of room
//!   round it so sampling never bleeds. With no room for a new shelf, a glyph a little taller than the last shelf goes
//!   on it, the shelf grown down to its height.
//! - **Keys.** A glyph is rasterised once for its font (the font's blob and index), glyph id, size (in quarters of a
//!   pixel), sub-pixel x position (in quarters of a pixel: 4 buckets), faux bold, and the font's variation coordinates.
//!   Hinting is off: the glyphs keep their shapes at any size, as the layout measured them. Faux bold moves each
//!   contour's points out along their corners' bisectors (FreeType's `FT_Outline_EmboldenXY`, as swash did).
//! - **One font reader.** The outlines are skrifa's, the same version parley shapes with, so the binary carries one
//!   font reader. A colour glyph (COLR layers, a bitmap strike) is drawn as its outline glyph, a coverage mask in the
//!   text's colour: no font the game reads has colour glyphs, and the RGBA8 pages wait for one that does.
//! - **Eviction.** Each page remembers the frame it was last drawn from ([`Atlas::begin_frame`]). With every page of a
//!   format full and the cap of pages reached, the page drawn from longest ago, and not this frame, is cleared and taken
//!   again under a new id (the old id listed as dropped, so the renderer lets its texture go); its glyphs are forgotten
//!   and rasterised again when next drawn. When every page was drawn from this frame, a glyph that fits nowhere is
//!   skipped (counted in [`AtlasStats::skipped`]): a frame with more text than the atlas holds loses glyphs, never panics.
//! - **Repack.** A frame's glyphs go where there is room, on any page, so after many text sizes (a window dragged to
//!   many sizes) every page can hold one of the frame's glyphs among old ones and none can be evicted. When a glyph was
//!   skipped while a glyph not drawn in its frame held room, the next frame's [`Atlas::repack`] lets go of the pages of
//!   that format (all but those drawn from so far in that frame: an exit's, which cannot be painted again); every kept
//!   list is painted again, and what the frame draws is rasterised again, packed together on new pages. If a repack
//!   still skips glyphs while an exit holds pages of that format, it retries as those pages become available. A miss
//!   with exits holding pages and every resident glyph drawn also waits for a page to be released. A shown list that a
//!   miss left short keeps the glyphs it lacks (by their keys), painted again or not. A repack is due in the first
//!   frame in which glyphs not drawn hold the room of those the shown lists lack, each once (another mod's root gone
//!   at once); or in which the glyphs the frame draws and those lacked fit on new pages as the packer puts them (a
//!   glyph a little larger than one not drawn); or in which glyphs not drawn hold an eighth of the format's pages
//!   ([`REPACK_SHARE`]): text changing beside a list the atlas cannot hold brings no repack that gives no list its
//!   glyphs. A repack is painted in the lists' order, which can
//!   pack worse than that check: after a full repack that still skips glyphs, the same glyphs are not checked again,
//!   and repacks that do not wait for exits have a cooldown of [`REPACK_GAP`] UI ticks. A repack queued for a format
//!   that no shown list lacks room in is dropped.
//! - **Uploads.** What changed of a page since the last [`Atlas::take`] is one bounding rect, its texels copied into the
//!   frame; a page made since is fresh, and copied whole.

use std::collections::{HashMap, HashSet};

use skrifa::instance::{LocationRef, NormalizedCoord, Size};
use skrifa::outline::{DrawSettings, OutlinePen};
use skrifa::{GlyphId, MetadataProvider};
use zeno::{Format, Mask, Origin, Point, Scratch, Vector, Verb};

use crate::draw::{DrawList, PAGE_BIT, PageInfo, batch, format, quad};

/// A page's side, texels.
pub const PAGE_SIZE: u32 = 1024;
/// Texels of room round each glyph.
const PAD: u32 = 1;
/// Sub-pixel positions across a pixel.
pub const X_BUCKETS: u8 = 4;
/// R8 pages at most, by default.
pub const R8_PAGES: usize = 4;
/// RGBA8 pages at most, by default.
pub const RGBA_PAGES: usize = 2;
/// The largest glyph rasterised, pixels a side (a larger one is skipped: no shelf could take it).
pub(crate) const GLYPH_MAX: u32 = 512;
/// UI ticks a repack waits after a full repack whose own frame had no room either.
pub(crate) const REPACK_GAP: u64 = 60;
/// A repack that cannot give the shown lists all the glyphs they lack is due when glyphs not drawn hold one in this
/// many of the format's pages' texels.
pub(crate) const REPACK_SHARE: u64 = 8;
const FORMATS: [u32; 2] = [format::R8, format::RGBA8];

/// Where a glyph is in the atlas, and how it sits on its pen.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct GlyphQuad {
    /// Its page's id.
    pub page: u32,
    /// Its texels in the page, in fractions: u0, v0, u1, v1.
    pub uv: [f32; 4],
    /// Its bitmap's top-left from the pen on the baseline, pixels (y down).
    pub offset: [f32; 2],
    /// Its bitmap's size, pixels.
    pub size: [f32; 2],
    /// A colour glyph (an RGBA8 page: an IMAGE quad), else a coverage mask (R8: a MASK quad).
    pub colour: bool,
}

/// What the atlas holds and has done, for the metrics and the log.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct AtlasStats {
    /// Pages live.
    pub pages: usize,
    /// Glyphs placed on them.
    pub glyphs: usize,
    /// Glyphs that fitted nowhere (every page drawn from in their frame), since the atlas was made.
    pub skipped: u64,
    /// Pages cleared and taken again, or let go by a repack, since the atlas was made.
    pub evictions: u64,
    /// Repacks ([`Atlas::repack`]), since the atlas was made.
    pub repacks: u64,
}

/// A glyph's key.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
struct Key {
    blob: u64,
    index: u32,
    glyph: u32,
    /// Size in quarters of a pixel.
    size: u32,
    /// Sub-pixel bucket.
    x: u8,
    bold: bool,
    /// The variation coordinates' hash (0: none).
    coords: u64,
}

/// A glyph placed (or known to have no pixels).
#[derive(Debug, Clone, Copy)]
struct Entry {
    /// The page's id (0: an empty glyph, a space).
    page: u32,
    x: u32,
    y: u32,
    w: u32,
    h: u32,
    left: i32,
    top: i32,
    colour: bool,
}

/// A row of glyphs on a page.
#[derive(Debug, Clone, Copy)]
struct Shelf {
    y: u32,
    h: u32,
    /// Its next free x.
    x: u32,
}

/// A page's shelves.
#[derive(Debug, Default)]
struct Shelves {
    rows: Vec<Shelf>,
    /// The next shelf's top.
    next_y: u32,
}

impl Shelves {
    /// Room for a `w` x `h` glyph (its padding included): its top-left.
    fn place(&mut self, w: u32, h: u32) -> Option<(u32, u32)> {
        let (pw, ph) = (w + 2 * PAD, h + 2 * PAD);
        if pw > PAGE_SIZE || ph > PAGE_SIZE {
            return None;
        }
        // (the best shelf: tall enough, not much taller, with room left)
        let mut best: Option<usize> = None;
        for (i, s) in self.rows.iter().enumerate() {
            if s.h >= ph && s.h <= ph + ph / 4 + 2 && PAGE_SIZE - s.x >= pw && best.is_none_or(|b| self.rows[b].h > s.h)
            {
                best = Some(i);
            }
        }
        let i = match best {
            Some(i) => i,
            None => {
                if PAGE_SIZE - self.next_y < ph {
                    return None;
                }
                self.rows.push(Shelf { y: self.next_y, h: ph, x: 0 });
                self.next_y += ph;
                self.rows.len() - 1
            }
        };
        let s = &mut self.rows[i];
        let at = (s.x + PAD, s.y + PAD);
        s.x += pw;
        Some(at)
    }

    /// Room for a `w` x `h` glyph taller than the last shelf on it, grown down to its height (nothing is under the last
    /// shelf, and its glyphs stay where they are): for when [`Self::place`] found none.
    fn grow(&mut self, w: u32, h: u32) -> Option<(u32, u32)> {
        let (pw, ph) = (w + 2 * PAD, h + 2 * PAD);
        let s = self.rows.last_mut()?;
        if ph <= s.h || PAGE_SIZE - s.x < pw || PAGE_SIZE - s.y < ph {
            return None;
        }
        s.h = ph;
        self.next_y = s.y + ph;
        let at = (s.x + PAD, s.y + PAD);
        s.x += pw;
        Some(at)
    }
}

/// Whether glyphs of these sizes (texels, the room round them not included), placed in this order as
/// [`Atlas::glyph`] places them, fit on `pages` new pages.
fn fit(sizes: impl Iterator<Item = (u32, u32)>, pages: usize) -> bool {
    let mut packs: Vec<Shelves> = Vec::new();
    'glyphs: for (w, h) in sizes {
        for s in packs.iter_mut().rev() {
            if s.place(w, h).is_some() {
                continue 'glyphs;
            }
        }
        if packs.len() < pages {
            let mut s = Shelves::default();
            if s.place(w, h).is_none() {
                return false;
            }
            packs.push(s);
        } else if !packs.iter_mut().rev().any(|s| s.grow(w, h).is_some()) {
            return false;
        }
    }
    true
}

/// What a format's [`fit`] check reads: the pages it packs, the sizes of the glyphs drawn, in their order (FxHash's
/// step over them), and of those lacking room, in any order (a sum of each one's size, [`spread`]).
fn signature(pages: usize, drawn: &[(u32, u32)], lack: &[Miss]) -> u64 {
    let mut s: u64 = 0;
    let mut mix = |v: u64| s = (s.rotate_left(5) ^ v).wrapping_mul(0x517c_c1b7_2722_0a95);
    mix(pages as u64);
    for &(w, h) in drawn {
        mix(u64::from(w) << 32 | u64::from(h));
    }
    mix(lack.len() as u64);
    mix(lack.iter().fold(0, |t: u64, m| t.wrapping_add(spread(u64::from(m.w) << 32 | u64::from(m.h)))));
    spread(s)
}

/// SplitMix64's finaliser: each bit of `z` spread over the whole word.
fn spread(mut z: u64) -> u64 {
    z = (z ^ (z >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
    z = (z ^ (z >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
    z ^ (z >> 31)
}

/// One page.
#[derive(Debug)]
struct Page {
    id: u32,
    format: u32,
    pixels: Vec<u8>,
    shelves: Shelves,
    /// The frame it was last drawn from.
    used: u64,
    /// What changed since the last take: x0, y0, x1, y1.
    dirty: Option<[u32; 4]>,
    fresh: bool,
    glyphs: usize,
    /// Texels its glyphs hold, the room round each included ([`texels`]).
    area: u64,
}

impl Page {
    fn new(id: u32, format: u32, frame: u64) -> Self {
        let bpp = bytes_per_texel(format);
        Self {
            id,
            format,
            pixels: vec![0; (PAGE_SIZE * PAGE_SIZE * bpp) as usize],
            shelves: Shelves::default(),
            used: frame,
            dirty: None,
            fresh: true,
            glyphs: 0,
            area: 0,
        }
    }

    fn mark_dirty(&mut self, x0: u32, y0: u32, x1: u32, y1: u32) {
        self.dirty = Some(match self.dirty {
            Some(d) => [d[0].min(x0), d[1].min(y0), d[2].max(x1), d[3].max(y1)],
            None => [x0, y0, x1, y1],
        });
    }

    fn clear(&mut self, id: u32, frame: u64) {
        self.id = id;
        self.pixels.fill(0);
        self.shelves = Shelves::default();
        self.used = frame;
        self.dirty = None;
        self.fresh = true;
        self.glyphs = 0;
        self.area = 0;
    }
}

/// Texels a `w` x `h` glyph holds on a page, the room round it included.
fn texels(w: u32, h: u32) -> u64 {
    u64::from(w + 2 * PAD) * u64::from(h + 2 * PAD)
}

fn bytes_per_texel(format: u32) -> u32 {
    if format == format::RGBA8 { 4 } else { 1 }
}

#[derive(Default)]
struct Repack {
    pending: bool,
    /// Pages held by exits when the miss or the repack was resolved. Wait until at least one is released.
    blocked: Vec<u32>,
    retry_at: u64,
    attempted: bool,
    missed: bool,
    /// The [`signature`] of a full repack's own frame that still lacked room: not checked again.
    failed: Option<u64>,
    /// The last [`fit`] check: its signature and whether the glyphs fitted.
    checked: Option<(u64, bool)>,
}

/// A glyph that found no room: its key, its format (0 R8, 1 RGBA8) and its size in texels (the room round it not
/// included).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) struct Miss {
    key: Key,
    fmt: usize,
    w: u32,
    h: u32,
}

/// The glyph atlas.
pub struct Atlas {
    scratch: Scratch,
    outline: Outline,
    pages: Vec<Page>,
    glyphs: HashMap<Key, Entry>,
    dropped: Vec<u32>,
    next_id: u32,
    frame: u64,
    tick: u64,
    r8_cap: usize,
    rgba_cap: usize,
    skipped: u64,
    evictions: u64,
    repack: [Repack; FORMATS.len()],
    repacks: u64,
    /// The glyphs that found no room in this frame, each time one was looked up.
    misses: Vec<Miss>,
    /// The same, by key: a glyph that found no room in a frame finds none later in it (every page is drawn from in the
    /// frame, and fills), so it is not rasterised again.
    missing: HashMap<Key, Miss>,
}

impl std::fmt::Debug for Atlas {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Atlas").field("stats", &self.stats()).finish_non_exhaustive()
    }
}

impl Default for Atlas {
    fn default() -> Self {
        Self::new()
    }
}

impl Atlas {
    /// An empty atlas of the default caps ([`R8_PAGES`], [`RGBA_PAGES`]).
    #[must_use]
    pub fn new() -> Self {
        Self::with_pages(R8_PAGES, RGBA_PAGES)
    }

    /// An empty atlas of at most `r8` mask pages and `rgba` colour pages (each at least 1).
    #[must_use]
    pub fn with_pages(r8: usize, rgba: usize) -> Self {
        Self {
            scratch: Scratch::new(),
            outline: Outline::default(),
            pages: Vec::new(),
            glyphs: HashMap::new(),
            dropped: Vec::new(),
            next_id: 1,
            frame: 1,
            tick: 0,
            r8_cap: r8.max(1),
            rgba_cap: rgba.max(1),
            skipped: 0,
            evictions: 0,
            repack: Default::default(),
            repacks: 0,
            misses: Vec::new(),
            missing: HashMap::new(),
        }
    }

    /// Where the frame's misses are now: [`Self::misses_since`] it, after a list's paint, gives the glyphs it lacks.
    pub(crate) fn miss_mark(&self) -> usize {
        self.misses.len()
    }

    /// The glyphs that found no room since `mark` ([`Self::miss_mark`]) in this frame, each once: what a list painted
    /// since lacks ([`Self::finish_frame`]'s `short`).
    pub(crate) fn misses_since(&self, mark: usize) -> Vec<Miss> {
        let mut seen = HashSet::new();
        self.misses.get(mark..).unwrap_or_default().iter().filter(|m| seen.insert(m.key)).copied().collect()
    }

    /// A UI tick, even when the last painted frame stands.
    pub(crate) fn advance_tick(&mut self) {
        self.tick = self.tick.saturating_add(1);
    }

    /// A new frame: the glyphs looked up from now are this frame's (their pages are not evicted in it). A repack due is
    /// [`Self::repack`]'s, called next.
    pub fn begin_frame(&mut self) {
        self.frame = self.frame.saturating_add(1);
        for r in &mut self.repack {
            r.attempted = false;
            r.missed = false;
        }
        self.misses.clear();
        self.missing.clear();
    }

    /// Monotonic counter incremented whenever any atlas page is evicted or dropped by a repack.
    #[must_use]
    pub fn drop_epoch(&self) -> u64 {
        self.evictions
    }

    /// Page `page` marked drawn from this frame without a glyph looked up (a cached list that still samples it), so it
    /// is not evicted in this frame. An id no longer live does nothing.
    pub fn touch(&mut self, page: u32) {
        let frame = self.frame;
        if let Some(p) = self.pages.iter_mut().find(|p| p.id == page) {
            p.used = frame;
        }
    }

    /// Whether a repack needs a frame even if nothing else changed. Exits already produce frames while they play
    /// and when they end, so an exit-blocked repack can check for released pages in those frames.
    #[must_use]
    pub fn repack_due(&self) -> bool {
        self.repack.iter().any(|r| r.pending && r.blocked.is_empty() && self.tick >= r.retry_at)
    }

    /// When due, the pages of the format that had no room let go: all but those drawn from so far this frame (call it
    /// after [`Self::begin_frame`] and the touches of the lists that cannot be painted again, before any glyph of the
    /// frame is looked up). Their glyphs are forgotten and rasterised again, packed together, when next drawn. The ids
    /// let go (also listed by [`Self::take`]): every kept list must be painted again (one whose glyphs all found no
    /// room draws from no page). Nothing while it waits ([`REPACK_GAP`]).
    pub fn repack(&mut self) -> Vec<u32> {
        let frame = self.frame;
        let mut gone = Vec::new();
        for (fmt, r) in FORMATS.into_iter().zip(&mut self.repack) {
            if !r.pending || (r.blocked.is_empty() && self.tick < r.retry_at) {
                continue;
            }
            if !r.blocked.is_empty()
                && r.blocked.iter().all(|id| self.pages.iter().any(|p| p.id == *id && p.used == frame))
            {
                continue;
            }
            r.blocked.clear();
            let before = gone.len();
            for p in self.pages.iter().filter(|p| p.format == fmt) {
                if p.used == frame {
                    r.blocked.push(p.id);
                } else {
                    gone.push(p.id);
                }
            }
            r.attempted = gone.len() > before;
            r.pending = !r.attempted && !r.blocked.is_empty();
        }
        if gone.is_empty() {
            return gone;
        }
        self.pages.retain(|p| !gone.contains(&p.id));
        self.glyphs.retain(|_, e| !gone.contains(&e.page));
        self.dropped.extend_from_slice(&gone);
        self.evictions += gone.len() as u64;
        self.repacks += 1;
        gone
    }

    /// Resolve capacity misses after the final paint, including glyphs from cached lists and exits. Each glyph has
    /// a distinct atlas origin on its page, so the frame's quads give the glyphs it draws, each once.
    /// `short`: for each list shown in this frame, painted in it or before, the glyphs it lacks, each once
    /// ([`Self::misses_since`]). Their miss stands until there is room, also when no glyph is looked up again (a kept
    /// list, another mod's root gone at once). A repack is due when glyphs not drawn, on the pages it lets go, hold the
    /// room of those lacking it, each once; or when the glyphs drawn and those lacking room [`fit`] on the pages a
    /// repack makes (the format's cap, less the pages exits draw from); or when glyphs not drawn hold
    /// [`REPACK_SHARE`]'s share of the format's pages. A format that no shown list lacks room in has no repack due.
    pub(crate) fn finish_frame<'a>(
        &mut self,
        list: &DrawList,
        exit_pages: impl Iterator<Item = u32>,
        short: impl IntoIterator<Item = &'a [Miss]>,
    ) {
        // (each glyph lacking room once, by its key: a list lacks each once, so only several lists need a set)
        let lists: Vec<&[Miss]> = short.into_iter().filter(|s| !s.is_empty()).collect();
        let mut lack: [Vec<Miss>; FORMATS.len()] = Default::default();
        let mut seen = HashSet::new();
        for m in lists.iter().copied().flatten() {
            if lists.len() == 1 || seen.insert(m.key) {
                lack[m.fmt].push(*m);
            }
        }
        for (r, l) in self.repack.iter_mut().zip(&lack) {
            r.missed = !l.is_empty();
            if !r.missed {
                // (no shown list lacks room in it: a repack queued is not due, and a failed check is over)
                r.failed = None;
                if !r.attempted {
                    r.pending = false;
                    r.blocked.clear();
                }
            }
        }
        if !self.repack.iter().any(|r| r.missed || r.attempted) {
            return;
        }
        for r in &mut self.repack {
            if r.attempted {
                r.pending = r.missed && !r.blocked.is_empty();
                if !r.missed {
                    r.blocked.clear();
                } else if r.blocked.is_empty() {
                    r.retry_at = self.tick.saturating_add(REPACK_GAP);
                }
            }
        }
        if !self.repack.iter().any(|r| r.missed && r.blocked.is_empty()) {
            return;
        }
        let held: Vec<u32> = exit_pages.collect();
        // (each page's glyphs drawn, by their origins, and the texels they hold, from their uv rects: a glyph's quad
        //  keeps its entry's rect, whose sides in texels are exact in f32; and by format, in the list's order, the
        //  sizes of those a repack packs again: those on pages no exit draws from)
        let mut drawn = HashMap::<u32, (HashSet<_>, u64)>::new();
        let mut sizes: [Vec<(u32, u32)>; FORMATS.len()] = Default::default();
        for b in list.batches.iter().filter(|b| b.kind == batch::QUADS && b.texture & PAGE_BIT != 0) {
            let id = b.texture & !PAGE_BIT;
            let Some(page) = self.pages.iter().find(|p| p.id == id) else { continue };
            let (f, again) = (usize::from(page.format == format::RGBA8), !held.contains(&id));
            let (origins, area) = drawn.entry(id).or_default();
            let first = b.first as usize;
            for q in &list.quads[first..first + b.count as usize] {
                if matches!(q.kind, quad::MASK | quad::IMAGE) && origins.insert((q.uv[0].to_bits(), q.uv[1].to_bits()))
                {
                    #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss, clippy::cast_precision_loss)]
                    let side = |a: f32, b: f32| ((b - a) * PAGE_SIZE as f32).round() as u32;
                    let (w, h) = (side(q.uv[0], q.uv[2]), side(q.uv[1], q.uv[3]));
                    *area += texels(w, h);
                    if again {
                        sizes[f].push((w, h));
                    }
                }
            }
        }
        for (f, (fmt, r)) in FORMATS.into_iter().zip(&mut self.repack).enumerate() {
            if !r.missed || !r.blocked.is_empty() {
                continue;
            }
            let pages = self.pages.iter().filter(|p| p.format == fmt);
            let free: u64 = pages.clone().map(|p| p.area.saturating_sub(drawn.get(&p.id).map_or(0, |d| d.1))).sum();
            let cap = if fmt == format::RGBA8 { self.rgba_cap } else { self.r8_cap };
            let share = cap as u64 * u64::from(PAGE_SIZE * PAGE_SIZE) / REPACK_SHARE;
            let new_pages = cap.saturating_sub(pages.clone().filter(|p| held.contains(&p.id)).count());
            // (the room of the glyphs not drawn that a repack lets go: on the pages no exit draws from)
            let reclaim: u64 = pages
                .clone()
                .filter(|p| !held.contains(&p.id))
                .map(|p| p.area.saturating_sub(drawn.get(&p.id).map_or(0, |d| d.1)))
                .sum();
            // (no packing holds more than the pages' texels: the checks, and the signature, only when they might)
            let texels_of = |s: &[(u32, u32)]| s.iter().map(|&(w, h)| texels(w, h)).sum::<u64>();
            let need: u64 = lack[f].iter().map(|m| texels(m.w, m.h)).sum();
            let fits = texels_of(&sizes[f]) + need <= new_pages as u64 * u64::from(PAGE_SIZE * PAGE_SIZE) && {
                let sig = signature(new_pages, &sizes[f], &lack[f]);
                if r.attempted {
                    r.failed = Some(sig);
                }
                // (glyphs not drawn hold the room lacked: the repaint puts a lacked glyph where it is painted, which
                //  `fit`, packing it after those drawn, does not see)
                r.failed != Some(sig)
                    && (reclaim >= need
                        || match r.checked {
                            Some((s, fits)) if s == sig => fits,
                            _ => {
                                // (tallest first: the order of the lists' misses is not kept)
                                lack[f].sort_unstable_by_key(|m| std::cmp::Reverse((m.h, m.w)));
                                let all = sizes[f].iter().copied().chain(lack[f].iter().map(|m| (m.w, m.h)));
                                let fits = fit(all, new_pages);
                                r.checked = Some((sig, fits));
                                fits
                            }
                        })
            };
            r.pending = fits || free >= share;
            if !r.pending {
                // Every resident glyph is drawn, but an exit ending can make room for the missing glyphs.
                r.blocked.extend(pages.filter(|p| held.contains(&p.id)).map(|p| p.id));
                r.pending = !r.blocked.is_empty();
            }
        }
    }

    /// The pages let go since the last [`Self::take`].
    #[must_use]
    pub fn dropped(&self) -> &[u32] {
        &self.dropped
    }

    fn new_id(&mut self) -> u32 {
        let id = self.next_id;
        // (ids stay below the page bit and are never given again in a run)
        self.next_id = self.next_id.saturating_add(1).min(crate::draw::PAGE_BIT - 1);
        id
    }

    /// Glyph `glyph_id` of `font` (with its variation `coords`, faux bold when `bold`) at `size_px` pixels, its pen
    /// `x_fract` of a pixel past a whole one: where it is in the atlas, rasterised now if it was not. `None`: it has
    /// no pixels (a space), the font cannot be read, or it fits nowhere this frame.
    pub fn glyph(
        &mut self,
        font: &parley::FontData,
        coords: &[i16],
        bold: bool,
        glyph_id: u32,
        size_px: f32,
        x_fract: f32,
    ) -> Option<GlyphQuad> {
        if !(size_px.is_finite() && size_px > 0.0 && size_px < 4096.0) {
            return None;
        }
        let fract = if x_fract.is_finite() { x_fract.rem_euclid(1.0) } else { 0.0 };
        #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
        let key = Key {
            blob: font.data.id(),
            index: font.index,
            glyph: glyph_id,
            size: (size_px * 4.0).round() as u32,
            x: ((fract * f32::from(X_BUCKETS)) as u8).min(X_BUCKETS - 1),
            bold,
            coords: hash_coords(coords),
        };
        self.lookup(key, |a| a.rasterise(&key, font, coords))
    }

    /// Glyph `key`'s place in the atlas, put there by `make` when it is new (`None`: it has no pixels, or no room).
    fn lookup(&mut self, key: Key, make: impl FnOnce(&mut Self) -> Option<Entry>) -> Option<GlyphQuad> {
        let frame = self.frame;
        let e = match self.glyphs.get(&key) {
            Some(e) => *e,
            None => {
                if let Some(m) = self.missing.get(&key) {
                    self.skipped += 1;
                    self.misses.push(*m);
                    return None;
                }
                let e = make(self)?;
                self.glyphs.insert(key, e);
                e
            }
        };
        if e.page == 0 {
            return None;
        }
        let page = self.pages.iter_mut().find(|p| p.id == e.page)?;
        page.used = frame;
        #[allow(clippy::cast_precision_loss)]
        let (s, x, y, w, h) = (PAGE_SIZE as f32, e.x as f32, e.y as f32, e.w as f32, e.h as f32);
        #[allow(clippy::cast_precision_loss)]
        Some(GlyphQuad {
            page: e.page,
            uv: [x / s, y / s, (x + w) / s, (y + h) / s],
            offset: [e.left as f32, -(e.top as f32)],
            size: [w, h],
            colour: e.colour,
        })
    }

    /// The glyph rasterised and put on a page: its entry (`page` 0 when it has no pixels), `None` when it could not be
    /// (the font unreadable, the glyph too large, or no room).
    fn rasterise(&mut self, key: &Key, font: &parley::FontData, coords: &[i16]) -> Option<Entry> {
        let fref = skrifa::FontRef::from_index(font.data.data(), font.index).ok()?;
        let glyph = fref.outline_glyphs().get(GlyphId::new(key.glyph))?;
        #[allow(clippy::cast_precision_loss)]
        let size = key.size as f32 / 4.0;
        let coords: Vec<NormalizedCoord> = coords.iter().map(|&c| NormalizedCoord::from_bits(c)).collect();
        self.outline.clear();
        glyph.draw(DrawSettings::unhinted(Size::new(size), LocationRef::new(&coords)), &mut self.outline).ok()?;
        if key.bold {
            self.outline.embolden(size * 0.03);
        }
        let offset = Vector::new(f32::from(key.x) / f32::from(X_BUCKETS), 0.0);
        let (mask, placement) =
            Mask::with_scratch((&self.outline.points[..], &self.outline.verbs[..]), &mut self.scratch)
                .format(Format::Alpha)
                .origin(Origin::BottomLeft)
                .offset(offset)
                .render_offset(offset)
                // (zeno measures the mask here: without it a bottom-left origin's placement.top leaves the height
                //  out, which swash's own call of it knew)
                .inspect(|_, _, _| {})
                .render();
        let (w, h) = (placement.width, placement.height);
        if w == 0 || h == 0 {
            return Some(Entry { page: 0, x: 0, y: 0, w: 0, h: 0, left: 0, top: 0, colour: false });
        }
        if w > GLYPH_MAX || h > GLYPH_MAX {
            self.skipped += 1;
            return None;
        }
        let Some((pi, x, y)) = self.room(format::R8, w, h) else {
            self.miss(*key, format::R8, w, h);
            return None;
        };
        let page = &mut self.pages[pi];
        let row = w as usize;
        if mask.len() < row * h as usize {
            return None;
        }
        for r in 0..h as usize {
            let at = (y as usize + r) * PAGE_SIZE as usize + x as usize;
            page.pixels[at..at + row].copy_from_slice(&mask[r * row..(r + 1) * row]);
        }
        page.mark_dirty(x, y, x + w, y + h);
        page.glyphs += 1;
        page.area += texels(w, h);
        Some(Entry { page: page.id, x, y, w, h, left: placement.left, top: placement.top, colour: false })
    }

    /// A page of `fmt` with room for a `w` x `h` glyph: its index and the glyph's top-left. A new page while under
    /// the cap, else the page of that format drawn from longest ago and not this frame, cleared under a new id, else
    /// a last shelf grown to the glyph ([`Shelves::grow`]). `None` when every page of it was drawn from this frame and
    /// none has a shelf for it ([`Self::finish_frame`] decides whether a repack is due).
    fn room(&mut self, fmt: u32, w: u32, h: u32) -> Option<(usize, u32, u32)> {
        for (i, p) in self.pages.iter_mut().enumerate().rev() {
            if p.format == fmt
                && let Some((x, y)) = p.shelves.place(w, h)
            {
                return Some((i, x, y));
            }
        }
        let cap = if fmt == format::RGBA8 { self.rgba_cap } else { self.r8_cap };
        let have = self.pages.iter().filter(|p| p.format == fmt).count();
        let frame = self.frame;
        let i = if have < cap {
            let id = self.new_id();
            self.pages.push(Page::new(id, fmt, frame));
            self.pages.len() - 1
        } else {
            let Some((i, _)) = self
                .pages
                .iter()
                .enumerate()
                .filter(|(_, p)| p.format == fmt && p.used < frame)
                .min_by_key(|(_, p)| p.used)
            else {
                // (every page drawn from this frame: a glyph a little taller than a last shelf can still go on it)
                for (i, p) in self.pages.iter_mut().enumerate().rev() {
                    if p.format == fmt
                        && let Some((x, y)) = p.shelves.grow(w, h)
                    {
                        return Some((i, x, y));
                    }
                }
                return None;
            };
            let old = self.pages[i].id;
            self.glyphs.retain(|_, e| e.page != old);
            self.dropped.push(old);
            let id = self.new_id();
            self.pages[i].clear(id, frame);
            self.evictions += 1;
            i
        };
        let (x, y) = self.pages[i].shelves.place(w, h)?;
        Some((i, x, y))
    }

    /// Glyph `key`, a `w` x `h` glyph of `fmt`, found no room: skipped, and listed as a miss of this frame.
    fn miss(&mut self, key: Key, fmt: u32, w: u32, h: u32) {
        let m = Miss { key, fmt: usize::from(fmt == format::RGBA8), w, h };
        self.skipped += 1;
        self.missing.insert(key, m);
        self.misses.push(m);
    }

    /// Every page live, with what changed of it since the last take (its texels copied), and the pages let go since.
    pub fn take(&mut self) -> (Vec<PageInfo>, Vec<u32>) {
        let mut out = Vec::with_capacity(self.pages.len());
        for p in &mut self.pages {
            let bpp = bytes_per_texel(p.format) as usize;
            let rect = if p.fresh { Some([0, 0, PAGE_SIZE, PAGE_SIZE]) } else { p.dirty };
            let (dirty, pixels) = match rect {
                Some([x0, y0, x1, y1]) if x1 > x0 && y1 > y0 => {
                    let w = (x1 - x0) as usize;
                    let mut px = Vec::with_capacity(w * (y1 - y0) as usize * bpp);
                    for y in y0..y1 {
                        let at = (y as usize * PAGE_SIZE as usize + x0 as usize) * bpp;
                        px.extend_from_slice(&p.pixels[at..at + w * bpp]);
                    }
                    ([x0, y0, x1 - x0, y1 - y0], px)
                }
                _ => ([0; 4], Vec::new()),
            };
            out.push(PageInfo {
                id: p.id,
                format: p.format,
                width: PAGE_SIZE,
                height: PAGE_SIZE,
                whole: (!p.fresh && dirty[2] > 0).then(|| std::sync::Arc::from(p.pixels.as_slice())),
                dirty,
                pixels,
                fresh: p.fresh,
            });
            p.fresh = false;
            p.dirty = None;
        }
        (out, std::mem::take(&mut self.dropped))
    }

    /// A live page's texels, whole (a frame the renderer never took merged into the next sends it whole).
    #[must_use]
    pub fn page_pixels(&self, id: u32) -> Option<&[u8]> {
        self.pages.iter().find(|p| p.id == id).map(|p| p.pixels.as_slice())
    }

    /// The pages' memory, bytes (their CPU copies; the renderer's textures are as large again).
    #[must_use]
    pub fn bytes(&self) -> usize {
        self.pages.iter().map(|p| p.pixels.len()).sum()
    }

    /// What it holds and has done.
    #[must_use]
    pub fn stats(&self) -> AtlasStats {
        AtlasStats {
            pages: self.pages.len(),
            glyphs: self.pages.iter().map(|p| p.glyphs).sum(),
            skipped: self.skipped,
            evictions: self.evictions,
            repacks: self.repacks,
        }
    }
}

/// A glyph's outline as skrifa draws it (pixels, y up), in zeno's path form.
#[derive(Debug, Default)]
struct Outline {
    points: Vec<Point>,
    verbs: Vec<Verb>,
}

impl Outline {
    fn clear(&mut self) {
        self.points.clear();
        self.verbs.clear();
    }

    /// Every contour's points moved out by `strength` px (FreeType's `FT_Outline_EmboldenXY`, swash's port of it): the
    /// stems thicken by about twice that, the glyph's box grows by it.
    fn embolden(&mut self, strength: f32) {
        // (the winding is the sum of each contour's own area, as `FT_Outline_Get_Orientation`: the points as one
        // polygon add the jumps between contours, which can flip it and move every contour in)
        let contours = self.contours();
        let area: f32 = contours.iter().map(|r| signed_area(&self.points[r.clone()])).sum();
        let winding_out = area > 0.0;
        for r in contours {
            embolden_contour(&mut self.points[r], winding_out, strength);
        }
    }

    /// Each contour's points (a `MoveTo` starts one).
    fn contours(&self) -> Vec<std::ops::Range<usize>> {
        let (mut out, mut start, mut at) = (Vec::new(), 0, 0);
        for verb in &self.verbs {
            let n = match verb {
                Verb::MoveTo => {
                    if at > start {
                        out.push(start..at);
                    }
                    start = at;
                    1
                }
                Verb::LineTo => 1,
                Verb::QuadTo => 2,
                Verb::CurveTo => 3,
                Verb::Close => 0,
            };
            at += n;
        }
        if at > start && at <= self.points.len() {
            out.push(start..at);
        }
        out
    }
}

impl OutlinePen for Outline {
    fn move_to(&mut self, x: f32, y: f32) {
        self.points.push(Point::new(x, y));
        self.verbs.push(Verb::MoveTo);
    }

    fn line_to(&mut self, x: f32, y: f32) {
        self.points.push(Point::new(x, y));
        self.verbs.push(Verb::LineTo);
    }

    fn quad_to(&mut self, cx0: f32, cy0: f32, x: f32, y: f32) {
        self.points.extend([Point::new(cx0, cy0), Point::new(x, y)]);
        self.verbs.push(Verb::QuadTo);
    }

    fn curve_to(&mut self, cx0: f32, cy0: f32, cx1: f32, cy1: f32, x: f32, y: f32) {
        self.points.extend([Point::new(cx0, cy0), Point::new(cx1, cy1), Point::new(x, y)]);
        self.verbs.push(Verb::CurveTo);
    }

    fn close(&mut self) {
        self.verbs.push(Verb::Close);
    }
}

/// Twice a closed contour's signed area (positive counter-clockwise, y up).
fn signed_area(points: &[Point]) -> f32 {
    let Some(&last) = points.last() else { return 0.0 };
    let mut prev = last;
    let mut area = 0.0;
    for &p in points {
        area += (p.y - prev.y) * (p.x + prev.x);
        prev = p;
    }
    area
}

/// One closed contour emboldened (FreeType's algorithm): each run of points between two corners shifted along the
/// corner's bisector, held so a short edge is not crossed.
fn embolden_contour(points: &mut [Point], winding_out: bool, strength: f32) {
    let Some(last) = points.len().checked_sub(1) else { return };
    let next = |i: usize| if i < last { i + 1 } else { 0 };
    let (mut i, mut j, mut k) = (last, 0, usize::MAX);
    let (mut in_dir, mut in_len) = (Point::new(0.0, 0.0), 0.0f32);
    let (mut anchor, mut anchor_len) = (Point::new(0.0, 0.0), 0.0f32);
    while j != i && i != k {
        let (out, out_len) = if j == k {
            (anchor, anchor_len)
        } else {
            let d = Point::new(points[j].x - points[i].x, points[j].y - points[i].y);
            let len = d.x.hypot(d.y);
            if len == 0.0 {
                j = next(j);
                continue;
            }
            (Point::new(d.x / len, d.y / len), len)
        };
        if in_len == 0.0 {
            i = j;
        } else {
            if k == usize::MAX {
                k = i;
                anchor = in_dir;
                anchor_len = in_len;
            }
            let mut d = in_dir.x * out.x + in_dir.y * out.y;
            let shift = if d > -0.9396 {
                d += 1.0;
                let (mut sx, mut sy) = (in_dir.y + out.y, in_dir.x + out.x);
                if winding_out {
                    sy = -sy;
                } else {
                    sx = -sx;
                }
                let mut q = out.x * in_dir.y - out.y * in_dir.x;
                if !winding_out {
                    q = -q;
                }
                let l = in_len.min(out_len);
                let s = if strength * q <= l * d { strength / d } else { l / q };
                Point::new(sx * s, sy * s)
            } else {
                Point::new(0.0, 0.0)
            };
            while i != j {
                points[i].x += strength + shift.x;
                points[i].y += strength + shift.y;
                i = next(i);
            }
        }
        in_dir = out;
        in_len = out_len;
        j = next(j);
    }
}

/// FNV-1a over the coordinates' bits (0 for none).
fn hash_coords(coords: &[i16]) -> u64 {
    if coords.is_empty() {
        return 0;
    }
    let mut h: u64 = 0xcbf2_9ce4_8422_2325;
    for c in coords {
        for b in c.to_le_bytes() {
            h ^= u64::from(b);
            h = h.wrapping_mul(0x0100_0000_01b3);
        }
    }
    h | 1
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::draw::{Quad, Texture};

    fn libertinus() -> parley::FontData {
        let bytes: &'static [u8] =
            include_bytes!("../../../../third_party/fonts/libertinus/LibertinusSans-Regular.ttf");
        parley::FontData::new(parley::fontique::Blob::new(std::sync::Arc::new(bytes)), 0)
    }

    #[test]
    fn a_glyph_is_rasterised_once_and_packed() {
        let f = libertinus();
        let mut a = Atlas::new();
        let g = a.glyph(&f, &[], false, 36, 32.0, 0.0).expect("a glyph");
        assert!(g.size[0] > 0.0 && g.size[1] > 0.0 && !g.colour);
        assert_eq!(a.stats().glyphs, 1);
        let again = a.glyph(&f, &[], false, 36, 32.0, 0.1).unwrap();
        assert_eq!(g, again);
        assert_eq!(a.stats().glyphs, 1, "the same bucket");
        let other = a.glyph(&f, &[], false, 36, 32.0, 0.6).unwrap();
        assert_ne!(g.uv, other.uv, "another sub-pixel bucket, another glyph");
        assert_eq!(a.stats().glyphs, 2);
        assert_eq!(a.bytes(), (PAGE_SIZE * PAGE_SIZE) as usize);
    }

    #[test]
    fn take_copies_the_whole_fresh_page_then_only_the_dirty_rect() {
        let f = libertinus();
        let mut a = Atlas::new();
        a.glyph(&f, &[], false, 36, 20.0, 0.0).unwrap();
        let (pages, dropped) = a.take();
        assert!(dropped.is_empty());
        assert_eq!(pages.len(), 1);
        assert!(pages[0].fresh);
        assert_eq!(pages[0].dirty, [0, 0, PAGE_SIZE, PAGE_SIZE]);
        assert_eq!(pages[0].pixels.len(), (PAGE_SIZE * PAGE_SIZE) as usize);
        let (pages, _) = a.take();
        assert_eq!(pages[0].dirty, [0; 4], "nothing changed");
        assert!(pages[0].pixels.is_empty() && !pages[0].fresh);
        let g1 = a.glyph(&f, &[], false, 37, 20.0, 0.0).unwrap();
        let g2 = a.glyph(&f, &[], false, 38, 20.0, 0.0).unwrap();
        let (pages, _) = a.take();
        let d = pages[0].dirty;
        assert!(d[2] > 0 && d[3] > 0);
        assert_eq!(pages[0].pixels.len(), (d[2] * d[3]) as usize, "exactly the dirty rect's texels");
        // (the rect bounds both glyphs, which are on it)
        #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
        for g in [g1, g2] {
            let x = (g.uv[0] * PAGE_SIZE as f32).round() as u32;
            assert!(x >= d[0] && x + g.size[0] as u32 <= d[0] + d[2]);
        }
    }

    #[test]
    fn a_full_page_is_evicted_under_a_new_id_but_not_in_the_frame_it_is_used() {
        let f = libertinus();
        let mut a = Atlas::with_pages(1, 1);
        let (first, skipped) = full_page(&mut a, &f);
        assert_eq!(a.stats().evictions, 0);
        assert!(!a.repack_due(), "every glyph on it is this frame's: a repack frees nothing");
        a.begin_frame();
        let g = a.glyph(&f, &[], false, skipped, 300.0, 0.0).expect("the next frame evicts the page");
        assert_ne!(g.page, first.page, "a new id");
        let (pages, dropped) = a.take();
        assert_eq!(dropped, vec![first.page]);
        assert_eq!(pages.len(), 1);
        assert!(pages[0].fresh);
        assert_eq!(a.stats().evictions, 1);
        #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
        let room = texels(g.size[0] as u32, g.size[1] as u32);
        assert_eq!(a.pages[0].area, room, "the page cleared holds the new glyph's room alone");
    }

    fn push_glyph(list: &mut DrawList, g: GlyphQuad) {
        list.quad(Quad { uv: g.uv, kind: quad::MASK, ..Quad::default() }, Texture::Page(g.page));
    }

    /// A page of glyphs of 300 px drawn in one frame (its last glyph skipped): its first glyph's quad and the skipped
    /// glyph's id.
    fn full_page(a: &mut Atlas, f: &parley::FontData) -> (GlyphQuad, u32) {
        let first = a.glyph(f, &[], false, 36, 300.0, 0.0).unwrap();
        let mut list = DrawList::new();
        push_glyph(&mut list, first);
        let mut n = 37;
        while a.stats().skipped == 0 && n < 200 {
            if let Some(g) = a.glyph(f, &[], false, n, 300.0, 0.0) {
                push_glyph(&mut list, g);
            }
            n += 1;
        }
        assert!(a.stats().skipped > 0, "the page filled");
        let lacks = a.misses_since(0);
        a.finish_frame(&list, std::iter::empty(), [lacks.as_slice()]);
        (first, n - 1)
    }

    #[test]
    fn a_glyph_with_no_room_while_glyphs_not_drawn_hold_it_repacks_the_next_frame() {
        let f = libertinus();
        let mut a = Atlas::with_pages(1, 1);
        let (first, skipped) = full_page(&mut a, &f);
        a.take();
        // (the next frame draws one glyph of the page, and the one with no room: the page is this frame's, so not
        //  evicted, but the glyphs it did not draw hold its room)
        a.begin_frame();
        assert!(a.repack().is_empty(), "nothing due yet");
        let mut list = DrawList::new();
        push_glyph(&mut list, a.glyph(&f, &[], false, 36, 300.0, 0.0).unwrap());
        assert!(a.glyph(&f, &[], false, skipped, 300.0, 0.0).is_none(), "still no room in this frame");
        let lacks = a.misses_since(0);
        a.finish_frame(&list, std::iter::empty(), [lacks.as_slice()]);
        assert!(a.repack_due());
        a.begin_frame();
        assert_eq!(a.repack(), vec![first.page], "the page let go");
        assert!(!a.repack_due());
        let g = a.glyph(&f, &[], false, skipped, 300.0, 0.0).expect("room on a new page");
        let again = a.glyph(&f, &[], false, 36, 300.0, 0.0).expect("rasterised again");
        assert_eq!(g.page, again.page);
        assert_ne!(g.page, first.page);
        let (pages, dropped) = a.take();
        assert_eq!(dropped, vec![first.page]);
        assert_eq!(pages.len(), 1);
        assert!(pages[0].fresh);
        assert_eq!(a.stats().repacks, 1);
        assert_eq!(a.stats().glyphs, 2, "only what this frame drew");
    }

    /// A glyph of no font, `w` x `h` texels, put in as [`Atlas::glyph`] puts one (its texels left clear).
    fn fake(a: &mut Atlas, n: u32, w: u32, h: u32) -> Option<GlyphQuad> {
        let key = Key { blob: 0, index: 0, glyph: n, size: w << 16 | h, x: 0, bold: false, coords: 0 };
        a.lookup(key, |a| {
            let Some((pi, x, y)) = a.room(format::R8, w, h) else {
                a.miss(key, format::R8, w, h);
                return None;
            };
            let page = &mut a.pages[pi];
            page.mark_dirty(x, y, x + w, y + h);
            page.glyphs += 1;
            page.area += texels(w, h);
            Some(Entry { page: page.id, x, y, w, h, left: 0, top: 0, colour: false })
        })
    }

    /// One page, two shelves of three 328 x 358 glyphs drawn (330 x 360 texels with the room round them: 34 texels
    /// left at each shelf's end, 304 under them); then a frame that draws five of them, not the sixth: its list.
    fn five_of_six(a: &mut Atlas) -> DrawList {
        let mut list = DrawList::new();
        for n in 0..6 {
            push_glyph(&mut list, fake(a, n, 328, 358).expect("room"));
        }
        a.finish_frame(&list, std::iter::empty(), []);
        assert!(!a.repack_due());
        a.begin_frame();
        assert!(a.repack().is_empty());
        let mut list = DrawList::new();
        for n in 0..5 {
            push_glyph(&mut list, fake(a, n, 328, 358).expect("still there"));
        }
        list
    }

    #[test]
    fn a_glyph_a_little_larger_than_one_not_drawn_repacks_when_a_new_page_holds_it_with_those_drawn() {
        let mut a = Atlas::with_pages(1, 1);
        let list = five_of_six(&mut a);
        // (a glyph a texel wider and taller than the one not drawn: no shelf takes it, and that one holds less room than
        //  it, and less than an eighth of the page)
        assert!(fake(&mut a, 6, 329, 359).is_none(), "no room on the page");
        assert!(texels(328, 358) < texels(329, 359));
        assert!(texels(328, 358) < u64::from(PAGE_SIZE * PAGE_SIZE) / REPACK_SHARE);
        let lacks = a.misses_since(0);
        a.finish_frame(&list, std::iter::empty(), [lacks.as_slice()]);
        assert!(a.repack_due(), "a new page holds the five and the larger glyph");
        a.begin_frame();
        assert_eq!(a.repack().len(), 1);
        for n in 0..5 {
            fake(&mut a, n, 328, 358).expect("packed again");
        }
        assert!(fake(&mut a, 6, 329, 359).is_some(), "on the second shelf, grown to its height");
        assert_eq!(a.stats().skipped, 1);
    }

    #[test]
    fn a_glyph_looked_up_twice_with_no_room_is_lacked_once() {
        let mut a = Atlas::with_pages(1, 1);
        let list = five_of_six(&mut a);
        // (a glyph a little smaller than the one not drawn, twice in the frame: room for it once on a new page)
        assert!(fake(&mut a, 7, 327, 357).is_none());
        assert!(fake(&mut a, 7, 327, 357).is_none(), "no room later in the frame either");
        assert_eq!(a.stats().skipped, 2);
        let lacks = a.misses_since(0);
        assert_eq!(lacks.len(), 1, "a list lacks it once");
        // (and two lists that lack it)
        a.finish_frame(&list, std::iter::empty(), [lacks.as_slice(), lacks.as_slice()]);
        assert!(a.repack_due(), "a new page holds the five and the glyph, once");
        a.begin_frame();
        assert_eq!(a.repack().len(), 1);
        for n in 0..5 {
            fake(&mut a, n, 328, 358).expect("packed again");
        }
        assert!(fake(&mut a, 7, 327, 357).is_some());
        assert!(fake(&mut a, 7, 327, 357).is_some(), "drawn twice");
    }

    #[test]
    fn a_list_short_of_a_glyph_repacks_once_a_new_page_holds_it_though_the_glyph_is_not_looked_up_again() {
        let mut a = Atlas::with_pages(1, 1);
        let mut list = five_of_six(&mut a);
        // (the sixth glyph drawn too, by another list: the larger glyph a list lacks fits on no new page with them)
        push_glyph(&mut list, fake(&mut a, 5, 328, 358).unwrap());
        assert!(fake(&mut a, 6, 329, 359).is_none());
        let lacks = a.misses_since(0);
        a.finish_frame(&list, std::iter::empty(), [lacks.as_slice()]);
        assert!(!a.repack_due(), "the six drawn and the larger glyph do not fit on a page");
        // (the other list gone: the next frame draws five, and the list short of the glyph is not painted again)
        a.begin_frame();
        assert!(a.repack().is_empty());
        let mut list = DrawList::new();
        for n in 0..5 {
            push_glyph(&mut list, fake(&mut a, n, 328, 358).unwrap());
        }
        a.finish_frame(&list, std::iter::empty(), [lacks.as_slice()]);
        assert!(a.repack_due(), "a new page holds the five and the glyph the list lacks");
    }

    #[test]
    fn a_full_repack_whose_frame_still_lacks_a_glyph_brings_no_other_for_the_same_glyphs() {
        // (the check packs a glyph lacked after those drawn; a repack paints in the lists' order, so its frame can still
        //  lack it: then the same glyphs bring no repack again, after the cooldown too, until what is drawn or lacked
        //  changes)
        let mut a = Atlas::with_pages(1, 1);
        let list = five_of_six(&mut a);
        assert!(fake(&mut a, 6, 329, 359).is_none());
        let lacked = a.misses_since(0);
        a.finish_frame(&list, std::iter::empty(), [lacked.as_slice()]);
        assert!(a.repack_due());
        a.begin_frame();
        assert_eq!(a.repack().len(), 1);
        let mut list = DrawList::new();
        for n in 0..5 {
            push_glyph(&mut list, fake(&mut a, n, 328, 358).expect("packed again"));
        }
        // (its frame still lacks the glyph: a list not painted with it)
        a.finish_frame(&list, std::iter::empty(), [lacked.as_slice()]);
        for _ in 0..REPACK_GAP {
            a.advance_tick();
        }
        assert!(!a.repack_due(), "a new page would hold them, but this repack did not");
        a.begin_frame();
        assert!(a.repack().is_empty());
        let list = {
            let mut l = DrawList::new();
            for n in 0..5 {
                push_glyph(&mut l, fake(&mut a, n, 328, 358).unwrap());
            }
            l
        };
        a.finish_frame(&list, std::iter::empty(), [lacked.as_slice()]);
        assert!(!a.repack_due(), "the same glyphs: not checked again");
        // (one glyph fewer drawn: checked again, and due)
        a.begin_frame();
        let mut list = DrawList::new();
        for n in 0..4 {
            push_glyph(&mut list, fake(&mut a, n, 328, 358).unwrap());
        }
        a.finish_frame(&list, std::iter::empty(), [lacked.as_slice()]);
        assert!(a.repack_due(), "other glyphs drawn: checked again");
    }

    #[test]
    fn a_glyph_painted_among_those_drawn_repacks_when_a_glyph_not_drawn_holds_its_room() {
        // (BeanBot's F6: two shelves 350 texels high with the room round the glyphs, 340 340 340 and 510 510 wide; the
        //  next frame paints 340, a new 340, 510, 340, 510. In that order a new page holds them all; packed with the new
        //  glyph last, as `fit` packs it, it does not. The 340 not drawn holds its room, less than an eighth of the page)
        let mut a = Atlas::with_pages(1, 1);
        let mut list = DrawList::new();
        for (n, w) in [(0, 338), (1, 338), (2, 338), (3, 508), (4, 508)] {
            push_glyph(&mut list, fake(&mut a, n, w, 348).expect("room"));
        }
        a.finish_frame(&list, std::iter::empty(), []);
        a.begin_frame();
        assert!(a.repack().is_empty());
        let order = [(0, 338), (9, 338), (3, 508), (1, 338), (4, 508)];
        let mut list = DrawList::new();
        for (n, w) in order {
            if let Some(g) = fake(&mut a, n, w, 348) {
                push_glyph(&mut list, g);
            }
        }
        let lacks = a.misses_since(0);
        assert_eq!(lacks.len(), 1, "the new glyph has no room");
        assert!(!fit([(338, 348), (508, 348), (338, 348), (508, 348), (338, 348)].into_iter(), 1), "packed last");
        assert!(texels(338, 348) < u64::from(PAGE_SIZE * PAGE_SIZE) / REPACK_SHARE);
        a.finish_frame(&list, std::iter::empty(), [lacks.as_slice()]);
        assert!(a.repack_due(), "the glyph not drawn holds the room the new one lacks");
        a.begin_frame();
        assert_eq!(a.repack().len(), 1);
        for (n, w) in order {
            fake(&mut a, n, w, 348).expect("in paint order, a new page holds them all");
        }
        assert_eq!(a.stats().skipped, 1);
    }

    #[test]
    fn a_repack_keeps_the_pages_drawn_from_before_it() {
        let f = libertinus();
        let mut a = Atlas::with_pages(1, 1);
        let (first, skipped) = full_page(&mut a, &f);
        a.begin_frame();
        let mut list = DrawList::new();
        push_glyph(&mut list, a.glyph(&f, &[], false, 36, 300.0, 0.0).unwrap());
        assert!(a.glyph(&f, &[], false, skipped, 300.0, 0.0).is_none());
        let lacks = a.misses_since(0);
        a.finish_frame(&list, std::iter::empty(), [lacks.as_slice()]);
        assert!(a.repack_due());
        // (an exit's list draws from the page: kept, the repack due again)
        a.begin_frame();
        a.touch(first.page);
        assert!(a.repack().is_empty());
        assert!(!a.repack_due(), "the exit supplies frames while the page is held");
        assert_eq!(a.glyph(&f, &[], false, 36, 300.0, 0.0), Some(first), "its glyphs as they were");
        a.begin_frame();
        assert_eq!(a.repack(), vec![first.page]);
    }

    #[test]
    fn faux_bold_moves_a_glyphs_contours_out_when_its_contours_together_wind_the_other_way() {
        // (two contours wound clockwise, as TrueType's outer ones: a square, a long bar above it; read as one polygon,
        // the jumps between them wind it the other way, +1584 against the contours' -32 and -320)
        let contours: [[(f32, f32); 4]; 2] =
            [[(0.0, 0.0), (0.0, 4.0), (4.0, 4.0), (4.0, 0.0)], [(40.0, 44.0), (40.0, 40.0), (0.0, 40.0), (0.0, 44.0)]];
        let mut o = Outline::default();
        for c in &contours {
            o.move_to(c[0].0, c[0].1);
            for &(x, y) in &c[1..] {
                o.line_to(x, y);
            }
            o.close();
        }
        o.embolden(1.0);
        let size = |ps: &[Point]| {
            let (x0, x1) = ps.iter().fold((f32::MAX, f32::MIN), |(a, b), p| (a.min(p.x), b.max(p.x)));
            let (y0, y1) = ps.iter().fold((f32::MAX, f32::MIN), |(a, b), p| (a.min(p.y), b.max(p.y)));
            (x1 - x0, y1 - y0)
        };
        for (n, (c, ps)) in contours.iter().zip(o.points.chunks(4)).enumerate() {
            let was = size(&c.map(|(x, y)| Point::new(x, y)));
            let now = size(ps);
            assert!(now.0 > was.0 && now.1 > was.1, "contour {n} grows (moved out): {was:?} -> {now:?}");
        }
    }

    #[test]
    fn faux_bold_grows_a_glyph_and_shrinks_its_hole_whichever_contour_comes_first() {
        // (a hole wound counter-clockwise, +32, before its outer contour wound clockwise, -200: the glyph's winding
        //  is theirs together, -168, not the first's)
        let contours: [[(f32, f32); 4]; 2] =
            [[(3.0, 3.0), (7.0, 3.0), (7.0, 7.0), (3.0, 7.0)], [(0.0, 0.0), (0.0, 10.0), (10.0, 10.0), (10.0, 0.0)]];
        let mut o = Outline::default();
        for c in &contours {
            o.move_to(c[0].0, c[0].1);
            for &(x, y) in &c[1..] {
                o.line_to(x, y);
            }
            o.close();
        }
        o.embolden(1.0);
        let width = |ps: &[Point]| {
            let (x0, x1) = ps.iter().fold((f32::MAX, f32::MIN), |(a, b), p| (a.min(p.x), b.max(p.x)));
            x1 - x0
        };
        let (hole, outer) = (width(&o.points[..4]), width(&o.points[4..]));
        assert!(hole < 4.0, "the hole shrinks: {hole}");
        assert!(outer > 10.0, "the glyph grows: {outer}");
    }

    #[test]
    fn a_space_has_no_pixels_and_no_place() {
        let f = libertinus();
        let mut a = Atlas::new();
        // (glyph 3 is the space in most fonts; whichever it is, an empty glyph gives None and takes no page)
        let mut empties = 0;
        for g in 0..8 {
            if a.glyph(&f, &[], false, g, 20.0, 0.0).is_none() {
                empties += 1;
            }
        }
        assert!(empties > 0);
        assert!(a.glyph(&f, &[], false, 36, f32::NAN, 0.0).is_none());
    }
}
