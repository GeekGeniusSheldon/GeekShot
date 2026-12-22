//! `gfx.coat`: a coat over whatever faces the sky (snow, ash, sand), which the renderer draws inside the game's own lit
//! programs (`gpu/vk/vk_coat.cpp`). A mod says how much of it lies and its colour; what is worked out here is where
//! the sky is: a square of cells around the camera, each with the height of what is over it, by which the coat stays
//! out of rooms, caves and arches, and the height of the water, by which it stays off it.
//!
//! The heights are the game's own collision, seen straight down from above by the physics step in the time set for it
//! (`game_core::rays`'s columns): a tile of cells at a time, the nearest to the camera first, each kept while the map
//! stays. Not by a mod's own rays: a promise and its answer's text for each of 32,000 rays cost many times the rays.
//! What a mod knows for sure to be under a roof (`shelters`) is there from the first frame, before any ray.
//!
//! Nothing here runs while no coat lies: a frame costs one look at the table.

use std::collections::HashMap;

use game_core::rays::{self, Column};
use game_sites::MainThread;
use host_sys::log;
use serde_json::Value as J;

use crate::bindings::{CoatApi, HandleType};
use crate::call::{CallCx, ModId};
use crate::error::{ApiError, ApiResult};
use crate::journal::LiveKey;
use crate::value::{Handle, Json};

use super::Services;
use super::gfx_programs::{number, object};
use super::host::{CoatDraw, Shelter};
use super::slots::Slots;

/// The square's cells a side (`GAME_COAT_SIDE`).
pub const SIDE: usize = 128;
/// Metres a cell.
pub const CELL: f32 = 1.0;
/// Coats at once, every mod's: the last one made lies.
const COATS_MAX: usize = 16;
/// The shelters a coat names, at most.
const SHELTERS_MAX: usize = 512;
/// The longest fade, in seconds.
const FADE_MAX: f64 = 60.0;
/// The fade when none is given.
const FADE: f64 = 1.0;
/// Cells a side of a tile. The square moves by whole tiles.
const TILE: usize = 16;
const TILES: i32 = (SIDE / TILE) as i32;
/// How far over and under the camera a column goes.
const OVER: f32 = 250.0;
const UNDER: f32 = 250.0;
/// A height where there is nothing (from the square's base): far under every surface.
const NONE: f32 = -1000.0;
/// Seconds a tile's cells come in over once known.
const COMES_IN: f64 = 1.0;
/// Seconds between two squares handed to the renderer while tiles come in: each is 128 KB made and uploaded.
const EVERY: f64 = 0.2;
/// Seconds a tile's heights stand before it is looked at again (a gate opened, a wall gone); one with nothing under it at
/// some place, whose ground may only not be loaded yet, sooner. A look is [`FEW`] of its columns; as long as they say what
/// is known the next look is twice as far off, up to `AGAIN_MOST`, and one that does not has the whole tile cast.
const AGAIN: f64 = 30.0;
const AGAIN_BARE: f64 = 4.0;
const AGAIN_MOST: f64 = 240.0;
/// A look's columns: one of every four by four cells, another one each time.
const FEW: usize = TILE * TILE / 16;
/// The tiles cast whole in one batch.
const TOGETHER: usize = 4;
/// Heights nearer than this are the same.
const SAME: f32 = 0.1;
/// Tiles kept.
const TILES_KEPT: usize = 1024;

/// A coat as its mod asked for it.
#[derive(Debug, Clone, PartialEq)]
struct Asked {
    amount: f32,
    color: [f32; 3],
    fade: f64,
    shelters: Vec<Roof>,
}

/// A place under a roof: every cell whose middle is in the turned rectangle, up to `top`.
#[derive(Debug, Clone, Copy, PartialEq)]
struct Roof {
    at: [f32; 2],
    half: [f32; 2],
    /// Its yaw's sine and cosine: its own z axis is (sin, cos) on (x, z).
    turn: [f32; 2],
    top: f32,
}

impl Roof {
    fn over(&self, x: f32, z: f32) -> bool {
        let (dx, dz, [s, c]) = (x - self.at[0], z - self.at[1], self.turn);
        (dx * c - dz * s).abs() <= self.half[0] && (dx * s + dz * c).abs() <= self.half[1]
    }

    /// The square's cells it can be over, along x and along z, `from` the square's corner.
    fn span(&self, from: [f32; 2]) -> [std::ops::Range<usize>; 2] {
        let [s, c] = self.turn.map(f32::abs);
        let reach = [self.half[0] * c + self.half[1] * s, self.half[0] * s + self.half[1] * c];
        [0, 1].map(|i| {
            let cell = |v: f32| ((v - from[i]) / CELL).clamp(0.0, SIDE as f32);
            cell(self.at[i] - reach[i]).floor() as usize..cell(self.at[i] + reach[i]).ceil() as usize
        })
    }
}

struct Coat {
    asked: Asked,
    live: LiveKey,
}

#[derive(Debug, Clone, Copy, PartialEq)]
struct Cell {
    top: f32,
    water: f32,
}

impl Cell {
    const NOTHING: f32 = f32::NEG_INFINITY;

    fn of(c: &Column) -> Self {
        Self { top: c.top.unwrap_or(Self::NOTHING), water: c.water.unwrap_or(Self::NOTHING) }
    }

    fn same(self, o: Self) -> bool {
        // (nothing twice: equal)
        let near = |a: f32, b: f32| a == b || (a - b).abs() < SAME;
        near(self.top, o.top) && near(self.water, o.water)
    }
}

struct Tile {
    cells: Vec<Cell>,
    /// When it was first known, and when it is looked at next.
    first: f64,
    due: f64,
    /// The seconds from the last look to that, and the looks since it was cast whole.
    wait: f64,
    looks: usize,
    /// To be cast whole at the next look: a look found something else, or its map was loaded again.
    whole: bool,
}

impl Tile {
    /// The cells its next look is at.
    fn few(&self) -> impl Iterator<Item = usize> {
        // (a step of 5 through the sixteen places of a four by four: near ones are not looked at one after the other)
        let k = self.looks * 5 % 16;
        (0..FEW).map(move |i| (i / 4 * 4 + k / 4) * TILE + i % 4 * 4 + k % 4)
    }
}

/// What a batch of columns is of.
#[derive(Debug, Clone, PartialEq)]
enum Batch {
    /// Tiles cast whole.
    Whole(Vec<[i32; 2]>),
    /// A look at tiles that are known.
    Look(Vec<[i32; 2]>),
}

/// Who casts the columns: `game_core::rays`; a made-up map in the tests.
trait Caster {
    /// Whether there are any rays.
    fn casts(&self) -> bool;
    /// False: not taken, to be asked again.
    fn ask(&mut self, columns: Vec<Column>) -> bool;
    fn take(&mut self) -> Option<Vec<Column>>;
    /// The batch given up.
    fn cancel(&mut self);
    /// Nothing is waited for.
    fn idle(&mut self);
}

struct Physics<'a>(&'a MainThread);

impl Caster for Physics<'_> {
    fn casts(&self) -> bool {
        rays::supported()
    }
    fn ask(&mut self, columns: Vec<Column>) -> bool {
        rays::columns_ask(self.0, columns)
    }
    fn take(&mut self) -> Option<Vec<Column>> {
        rays::columns_take(self.0)
    }
    fn cancel(&mut self) {
        rays::columns_cancel(self.0);
    }
    fn idle(&mut self) {
        rays::idle(self.0);
    }
}

/// What is known of the map around the camera.
#[derive(Default)]
struct Field {
    map: String,
    tiles: HashMap<[i32; 2], Tile>,
    /// The columns being cast.
    waits: Option<Batch>,
    /// Nothing is to be cast before then, the square staying where it is.
    quiet_until: f64,
    /// Every tile kept is to be cast again: said once.
    aged: bool,
    /// The square's first tile, and its base height.
    corner: Option<([i32; 2], f32)>,
    /// When the square was last handed on, and until when it changes by itself (tiles coming in).
    sent: f64,
    moving_until: f64,
    dirty: bool,
    /// When the map was first asked about, until its square is known (one line in the log).
    began: Option<f64>,
}

fn tile_len() -> f32 {
    TILE as f32 * CELL
}

/// Where along an axis the square starts for a camera at `v`, keeping the one it has (`now`) until the camera is
/// three quarters of a tile off its middle: a camera on a tile's edge moves nothing.
fn start_of(v: f32, now: Option<i32>) -> i32 {
    let ideal = v / tile_len() - TILES as f32 / 2.0;
    match now {
        Some(n) if (ideal - n as f32).abs() < 0.75 => n,
        _ => ideal.round() as i32,
    }
}

/// Of each cell of a square `wide` cells a side and the eight around it, the highest (its rim's: of fewer).
fn highest_of_nine(v: &[f32], wide: usize) -> Vec<f32> {
    let mut rows = v.to_vec();
    for (to, from) in rows.chunks_exact_mut(wide).zip(v.chunks_exact(wide)) {
        for (t, k) in to[1..wide - 1].iter_mut().zip(from.windows(3)) {
            *t = k[0].max(k[1]).max(k[2]);
        }
    }
    let mut out = rows.clone();
    for z in 1..wide - 1 {
        let (up, own, down) =
            (&rows[(z - 1) * wide..][..wide], &rows[z * wide..][..wide], &rows[(z + 1) * wide..][..wide]);
        for (x, t) in out[z * wide..][..wide].iter_mut().enumerate() {
            *t = up[x].max(own[x]).max(down[x]);
        }
    }
    out
}

impl Field {
    /// Another map's: nothing known.
    fn reset(&mut self, map: &str, now: f64) {
        *self = Self { map: map.to_owned(), dirty: true, began: Some(now), ..Self::default() };
    }

    /// The map loads, or no coat lies: what is being cast may be of what was there before, and what is known stays only
    /// until it is cast again.
    fn age(&mut self, rays: &mut impl Caster) {
        if self.waits.take().is_some() {
            rays.cancel();
            rays.idle();
        }
        if !std::mem::replace(&mut self.aged, true) {
            for t in self.tiles.values_mut() {
                (t.whole, t.due) = (true, 0.0);
            }
            self.quiet_until = 0.0;
        }
    }

    /// The square put around the camera.
    fn centre(&mut self, eye: [f32; 3]) {
        let now = self.corner;
        let base = match now {
            Some((_, b)) if (eye[1] - b).abs() < 24.0 => b,
            _ => (eye[1] / 16.0).round() * 16.0,
        };
        let new = ([start_of(eye[0], now.map(|c| c.0[0])), start_of(eye[2], now.map(|c| c.0[1]))], base);
        if now != Some(new) {
            self.corner = Some(new);
            self.dirty = true;
            self.quiet_until = 0.0;
        }
    }

    /// What to cast next: the nearest tiles not known, else the nearest of those to be cast again, else a look at every
    /// tile whose time it is.
    fn next(&self, eye: [f32; 3], now: f64) -> Option<Batch> {
        let (corner, _) = self.corner?;
        let mut all: Vec<_> = (0..TILES * TILES).map(|i| [corner[0] + i % TILES, corner[1] + i / TILES]).collect();
        let far = |t: &[i32; 2]| {
            let d = |i: usize, e: f32| (t[i] as f32 + 0.5) * tile_len() - e;
            d(0, eye[0]).hypot(d(1, eye[2]))
        };
        let due = |t: &[i32; 2]| self.tiles.get(t).filter(|k| now >= k.due);
        let nearest = |mut of: Vec<[i32; 2]>| {
            of.sort_by(|a, b| far(a).total_cmp(&far(b)));
            of.truncate(TOGETHER);
            (!of.is_empty()).then_some(Batch::Whole(of))
        };
        let of = |pick: &dyn Fn(&[i32; 2]) -> bool| all.iter().copied().filter(pick).collect::<Vec<_>>();
        nearest(of(&|t| !self.tiles.contains_key(t)))
            .or_else(|| nearest(of(&|t| due(t).is_some_and(|k| k.whole))))
            .or_else(|| {
                all.retain(|t| due(t).is_some());
                (!all.is_empty()).then_some(Batch::Look(all))
            })
    }

    /// A batch's columns.
    fn columns(&self, batch: &Batch, eye: [f32; 3]) -> Vec<Column> {
        let column = |t: [i32; 2], i: usize| Column {
            at: [
                t[0] as f32 * tile_len() + ((i % TILE) as f32 + 0.5) * CELL,
                t[1] as f32 * tile_len() + ((i / TILE) as f32 + 0.5) * CELL,
            ],
            from: eye[1] + OVER,
            to: eye[1] - UNDER,
            ..Column::default()
        };
        match batch {
            Batch::Whole(tiles) => {
                tiles.iter().flat_map(|t| (0..TILE * TILE).map(move |i| (*t, i))).map(|(t, i)| column(t, i)).collect()
            }
            Batch::Look(tiles) => tiles
                .iter()
                .filter_map(|t| Some((*t, self.tiles.get(t)?)))
                .flat_map(|(t, k)| k.few().map(move |i| column(t, i)))
                .collect(),
        }
    }

    /// A batch's answers, its columns in the order they were asked in.
    fn learn(&mut self, batch: &Batch, columns: &[Column], now: f64) {
        match batch {
            Batch::Whole(tiles) => {
                for (t, c) in tiles.iter().zip(columns.as_chunks::<{ TILE * TILE }>().0) {
                    self.learn_whole(*t, c.iter().map(Cell::of).collect(), now);
                }
            }
            Batch::Look(tiles) => {
                for (t, c) in tiles.iter().zip(columns.as_chunks::<FEW>().0) {
                    let Some(k) = self.tiles.get_mut(t) else { continue };
                    if k.few().zip(c).all(|(i, c)| k.cells[i].same(Cell::of(c))) {
                        k.wait = (k.wait * 2.0).min(AGAIN_MOST);
                        (k.looks, k.due) = (k.looks + 1, now + k.wait);
                    } else {
                        (k.whole, k.due) = (true, now);
                    }
                }
            }
        }
    }

    fn learn_whole(&mut self, tile: [i32; 2], cells: Vec<Cell>, now: f64) {
        let bare = cells.iter().any(|c| c.top == Cell::NOTHING && c.water == Cell::NOTHING);
        let was = self.tiles.get(&tile);
        let first = was.map_or(now, |t| t.first);
        if was.is_none_or(|t| !t.cells.iter().zip(&cells).all(|(a, b)| a.same(*b))) {
            self.dirty = true;
            self.moving_until = self.moving_until.max(first + COMES_IN);
        }
        if self.tiles.len() >= TILES_KEPT
            && was.is_none()
            && let Some(old) = self.tiles.iter().min_by(|a, b| a.1.due.total_cmp(&b.1.due)).map(|(k, _)| *k)
        {
            self.tiles.remove(&old);
        }
        let wait = if bare { AGAIN_BARE } else { AGAIN };
        self.tiles.insert(tile, Tile { cells, first, due: now + wait, wait, looks: 0, whole: false });
    }

    /// A frame's share of the casting: what was cast taken, the next asked for.
    fn cast(&mut self, eye: [f32; 3], now: f64, rays: &mut impl Caster) {
        if !rays.casts() {
            return;
        }
        self.aged = false;
        if self.waits.is_none() && now < self.quiet_until {
            return;
        }
        if let Some(batch) = &self.waits {
            let Some(c) = rays.take() else { return };
            let batch = batch.clone();
            self.waits = None;
            self.learn(&batch, &c, now);
        }
        let Some(batch) = self.next(eye, now) else {
            if let Some(from) = self.began.take() {
                log::info(&format!(
                    "coat: what is over the {SIDE} m around the camera is known ({}), after {:.1} s",
                    self.map,
                    now - from
                ));
            }
            if let Some((corner, _)) = self.corner {
                let all =
                    (0..TILES * TILES).filter_map(|i| self.tiles.get(&[corner[0] + i % TILES, corner[1] + i / TILES]));
                self.quiet_until = all.map(|t| t.due).fold(f64::INFINITY, f64::min);
            }
            return rays.idle();
        };
        if rays.ask(self.columns(&batch, eye)) {
            self.waits = Some(batch);
        }
    }

    /// The square as the renderer reads it, when it changed and it is time.
    fn square(&mut self, roofs: &[Roof], now: f64) -> Option<Shelter> {
        let (corner, base) = self.corner?;
        if !(self.dirty || now < self.moving_until + EVERY) || (now - self.sent < EVERY && self.sent > 0.0) {
            return None;
        }
        (self.dirty, self.sent) = (false, now);
        // (with a cell more on each side, for the neighbours'. A cell not known: over nothing, no water, and not sure)
        const WIDE: usize = SIDE + 2;
        let n = TILE as i32;
        let mut top = vec![f32::INFINITY; WIDE * WIDE];
        let mut water = vec![Cell::NOTHING; WIDE * WIDE];
        let mut sure = vec![0.0_f32; WIDE * WIDE];
        for ti in -1..=TILES {
            for tj in -1..=TILES {
                let Some(t) = self.tiles.get(&[corner[0] + ti, corner[1] + tj]) else { continue };
                let share = (((now - t.first) / COMES_IN) as f32).clamp(0.0, 1.0);
                // (the tile's rows and columns that are in the square with its rim)
                let within = |t: i32| (0..n).filter(move |i| (0..WIDE as i32).contains(&(t * n + i + 1)));
                for z in within(tj) {
                    for x in within(ti) {
                        let at = (tj * n + z + 1) as usize * WIDE + (ti * n + x + 1) as usize;
                        let c = t.cells[(z * n + x) as usize];
                        (top[at], water[at], sure[at]) = (c.top, c.water, share);
                    }
                }
            }
        }
        // (a shore's cells have the water's height, by which the coat stops at it and not a cell away. The heights over a
        // place stay as they are: the renderer asks sixteen cells around it, by which a post shelters nothing)
        let high = highest_of_nine(&water, WIDE);
        let height = |v: f32| if v.is_finite() { (v - base).max(NONE) } else { NONE };
        let mut cells = Vec::with_capacity(SIDE * SIDE);
        for z in 0..SIDE {
            for x in 0..SIDE {
                let at = (z + 1) * WIDE + x + 1;
                if sure[at] == 0.0 {
                    cells.push([NONE, NONE, 0.0, 0.0]);
                    continue;
                }
                let water = if water[at] == Cell::NOTHING { high[at] } else { water[at] };
                // (what is known ends at the square's edge: it fades there, over the last cells)
                let edge = x.min(z).min(SIDE - 1 - x).min(SIDE - 1 - z) as f32;
                cells.push([height(top[at]), height(water), sure[at] * (edge / 6.0).min(1.0), 0.0]);
            }
        }
        // (a roof's own cells only: a map has tens of rooms, the square thousands of cells)
        let from = corner.map(|c| c as f32 * tile_len());
        for r in roofs {
            let [xs, zs] = r.span(from);
            for z in zs {
                for x in xs.clone() {
                    let mid = |i: usize, c: usize| from[i] + (c as f32 + 0.5) * CELL;
                    if r.over(mid(0, x), mid(1, z)) {
                        let out = &mut cells[z * SIDE + x];
                        (out[0], out[2]) = (out[0].max(height(r.top)), 1.0);
                    }
                }
            }
        }
        Some(Shelter { corner: [corner[0] as f32 * tile_len(), base, corner[1] as f32 * tile_len()], cells })
    }
}

/// The amount on its way: over `over` seconds from where it was, `gone` of them past.
#[derive(Default)]
struct Ease {
    from: f32,
    to: f32,
    over: f64,
    gone: f64,
}

impl Ease {
    fn step(&mut self, dt: f64) -> f32 {
        self.gone += dt;
        if self.gone >= self.over {
            return self.to;
        }
        self.from + (self.to - self.from) * (self.gone / self.over) as f32
    }
}

/// The coat service's state.
pub(crate) struct CoatService {
    coats: Slots<Coat>,
    /// The coat that lies: the last one made.
    top: Option<(ModId, Handle)>,
    /// What it asked, and whose it is (the last frame's).
    asked: Option<(Handle, Asked)>,
    ease: Ease,
    /// The shelters in the square: a coat's that fades out until it is gone.
    roofs: Vec<Roof>,
    draw: CoatDraw,
    field: Field,
    time: f64,
}

impl Default for CoatService {
    fn default() -> Self {
        Self {
            coats: Slots::new(HandleType::Coat, COATS_MAX),
            top: None,
            asked: None,
            ease: Ease::default(),
            roofs: Vec::new(),
            draw: CoatDraw::default(),
            field: Field::default(),
            time: 0.0,
        }
    }
}

/// A number of the options, in its range.
fn within(o: &serde_json::Map<String, J>, what: &str, key: &str, lo: f64, hi: f64) -> ApiResult<Option<f64>> {
    match number(o, what, key)? {
        Some(n) if !(lo..=hi).contains(&n) => {
            Err(ApiError::argument(format!("{what}.{key} is {lo} to {hi}, given {n}")))
        }
        n => Ok(n),
    }
}

fn roof_of(v: &J) -> ApiResult<Roof> {
    const FAR: f64 = 100_000.0;
    let what = "a shelter";
    let o = object(v, what, &["x", "z", "halfX", "halfZ", "yaw", "top"])?;
    let need = |key: &str, lo: f64, hi: f64| {
        let n = within(o, what, key, lo, hi)?;
        n.map(|n| n as f32).ok_or_else(|| ApiError::argument(format!("{what}.{key} is a number")))
    };
    let yaw = within(o, what, "yaw", -36_000.0, 36_000.0)?.unwrap_or(0.0).to_radians() as f32;
    Ok(Roof {
        at: [need("x", -FAR, FAR)?, need("z", -FAR, FAR)?],
        half: [need("halfX", 0.0, 1000.0)?, need("halfZ", 0.0, 1000.0)?],
        turn: [yaw.sin(), yaw.cos()],
        top: need("top", -FAR, FAR)?,
    })
}

/// The options over what the coat had.
fn asked_of(options: &J, was: Option<&Asked>) -> ApiResult<Asked> {
    let what = "options";
    let o = object(options, what, &["amount", "color", "fade", "shelters"])?;
    let mut a = was.cloned().unwrap_or(Asked { amount: 1.0, color: [1.0; 3], fade: FADE, shelters: Vec::new() });
    if let Some(v) = within(o, what, "amount", 0.0, 1.0)? {
        a.amount = v as f32;
    }
    if let Some(c) = o.get("color") {
        let text = c.as_str().unwrap_or_default();
        let c = super::gfx::color_of(text).filter(|_| text.len() == 7).ok_or_else(|| {
            ApiError::argument(format!(
                "options.color is \"#rrggbb\", given {:?}",
                text.chars().take(40).collect::<String>()
            ))
        })?;
        // (the renderer's is linear, as the game's own base colours are where the coat goes in)
        a.color = [24, 16, 8].map(|at| game_ui::style::srgb_to_linear((c >> at) as u8));
    }
    // (each amount's own: a coat laid at once does not make the next change sudden, and a colour changes no fade)
    match within(o, what, "fade", 0.0, FADE_MAX)? {
        Some(v) => a.fade = v,
        None if o.contains_key("amount") => a.fade = FADE,
        None => {}
    }
    if let Some(s) = o.get("shelters") {
        let s = s.as_array().filter(|s| s.len() <= SHELTERS_MAX).ok_or_else(|| {
            ApiError::argument(format!("options.shelters is a list of at most {SHELTERS_MAX} places"))
        })?;
        a.shelters = s.iter().map(roof_of).collect::<ApiResult<_>>()?;
    }
    Ok(a)
}

impl Services {
    /// `gfx.coat`.
    pub fn coat_make(&self, main: &MainThread, id: &ModId, options: &J) -> ApiResult<Handle> {
        if self.hosts().coat.is_none() {
            return Err(ApiError::not_available("gfx.coat (no renderer draws one)"));
        }
        let asked = asked_of(options, None)?;
        let live = self.live_key();
        let h = {
            let mut g = self.coat.borrow_mut();
            if g.coats.count_of(id) > 0 {
                return Err(ApiError::limit("the mod has a coat already: change it (Coat.set), or release it first"));
            }
            let h = g
                .coats
                .insert(id, Coat { asked, live })
                .ok_or_else(|| ApiError::limit(format!("the mods have {COATS_MAX} coats already")))?;
            g.top = Some((id.clone(), h));
            h
        };
        let owner = id.clone();
        self.live_hold(main, id, live, "a coat over the world".into(), move |s, _| {
            s.coat_drop(&owner, h);
        });
        Ok(h)
    }

    /// `Coat.set`.
    pub fn coat_set(&self, id: &ModId, h: Handle, options: &J) -> ApiResult<()> {
        let mut g = self.coat.borrow_mut();
        let c = g.coats.get_mut(id, h).ok_or_else(|| ApiError::stale("coat"))?;
        c.asked = asked_of(options, Some(&c.asked))?;
        Ok(())
    }

    fn coat_drop(&self, id: &ModId, h: Handle) -> Option<LiveKey> {
        let mut g = self.coat.borrow_mut();
        let k = g.coats.remove(id, h)?;
        if g.top.as_ref().is_some_and(|(_, t)| *t == h) {
            // (the one before it, by the order they were made in)
            g.top = g.coats.iter().max_by_key(|(h, _, _)| h.generation).map(|(h, o, _)| (o.clone(), h));
        }
        Some(k.live)
    }

    /// `Coat.release()`.
    pub fn coat_release(&self, id: &ModId, h: Handle) {
        self.live_end(self.coat_drop(id, h));
    }

    /// At the frame's end: the amount a step nearer to what is asked, the tiles cast taken and the next asked for, and
    /// what changed handed to the renderer.
    pub(crate) fn coat_step(&mut self, main: &MainThread, dt: f64) {
        {
            let g = self.coat.get_mut();
            if g.top.is_none() && g.draw.amount == 0.0 {
                return;
            }
        }
        let hosts = self.hosts();
        let Some(sink) = &hosts.coat else { return };
        let (eye, state) = (self.camera_eye(), game_core::state::read().unwrap_or_default());
        let place = Place { eye, map: state.map.as_deref().unwrap_or_default(), loading: state.loading == Some(true) };
        if let Some((draw, shelter)) = self.coat.get_mut().step(dt, &place, &mut Physics(main)) {
            sink.publish(&draw, shelter);
        }
    }
}

/// Where the camera is, this frame.
struct Place<'a> {
    eye: Option<[f32; 3]>,
    map: &'a str,
    loading: bool,
}

impl CoatService {
    /// A frame: the coat and, when it changed, the square, when the renderer is to be told.
    fn step(&mut self, dt: f64, at: &Place<'_>, rays: &mut impl Caster) -> Option<(CoatDraw, Option<Shelter>)> {
        self.time += dt.clamp(0.0, 0.25);
        let asked = self.top.as_ref().and_then(|(o, h)| Some((*h, &self.coats.get(o, *h)?.asked)));
        if asked != self.asked.as_ref().map(|(h, a)| (*h, a)) {
            let asked = asked.map(|(h, a)| (h, a.clone()));
            // (a fade on its way goes on, unless it is this that changed)
            let way = |a: &Option<(Handle, Asked)>| a.as_ref().map(|(h, a)| (*h, a.amount, a.fade));
            if way(&asked) != way(&self.asked) {
                let (to, over) = asked.as_ref().map_or((0.0, FADE), |(_, a)| (a.amount, a.fade));
                self.ease = Ease { from: self.draw.amount, to, over, gone: 0.0 };
            }
            if let Some((_, a)) = &asked
                && a.shelters != self.roofs
            {
                self.roofs.clone_from(&a.shelters);
                self.field.dirty = true;
            }
            self.asked = asked;
        }
        let before = self.draw.clone();
        self.draw.amount = self.ease.step(dt);
        if let Some((_, a)) = &self.asked {
            self.draw.color = a.color;
        }
        let mut shelter = None;
        if self.draw.amount == 0.0 || at.loading {
            self.field.age(rays);
        } else if let Some(eye) = at.eye
            && !at.map.is_empty()
        {
            if self.field.map != at.map {
                self.field.age(rays);
                self.field.reset(at.map, self.time);
            }
            self.field.centre(eye);
            self.field.cast(eye, self.time, rays);
            shelter = self.field.square(&self.roofs, self.time);
        }
        (self.draw != before || shelter.is_some()).then(|| (self.draw.clone(), shelter))
    }
}

impl CoatApi for Services {
    fn set(&self, cx: &mut CallCx<'_>, this: Handle, options: &Json) -> ApiResult<()> {
        self.coat_set(cx.mod_id, this, &options.to_value()?)
    }

    fn release(&self, cx: &mut CallCx<'_>, this: Handle) -> ApiResult<()> {
        self.coat_release(cx.mod_id, this);
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn eye(x: f32, z: f32) -> [f32; 3] {
        [x, 2.0, z]
    }

    /// Every tile of the square learnt from a made-up map, at `now`.
    fn fill(f: &mut Field, e: [f32; 3], now: f64, map: impl Fn(f32, f32) -> (Option<f32>, Option<f32>)) -> usize {
        f.centre(e);
        let mut n = 0;
        while let Some(t) = f.next(e, now) {
            let mut c = f.columns(&t, e);
            n += c.len();
            for k in &mut c {
                (k.top, k.water) = map(k.at[0], k.at[1]);
            }
            f.learn(&t, &c, now);
            assert!(n <= 64 * 256, "a tile asked for twice");
        }
        n / 256
    }

    fn at(s: &Shelter, x: f32, z: f32) -> [f32; 4] {
        let i = |v: f32, c: f32| ((v - c) / CELL).floor() as usize;
        s.cells[i(z, s.corner[2]) * SIDE + i(x, s.corner[0])]
    }

    #[test]
    fn the_nearest_tile_is_first_and_each_is_asked_once() {
        let mut f = Field::default();
        f.reset("A", 0.0);
        f.centre(eye(5.0, 5.0));
        let Some(Batch::Whole(t)) = f.next(eye(5.0, 5.0), 0.0) else { panic!("a tile not known is cast whole") };
        assert_eq!((t.len(), t[0]), (TOGETHER, [0, 0]));
        let c = f.columns(&Batch::Whole(t), eye(5.0, 5.0));
        assert_eq!((c.len(), c[0].at, c[17].at), (256 * TOGETHER, [0.5, 0.5], [1.5, 1.5]));
        assert_eq!(fill(&mut f, eye(5.0, 5.0), 0.0, |_, _| (Some(0.0), None)), 64);
        assert_eq!(f.next(eye(5.0, 5.0), AGAIN - 1.0), None);
    }

    #[test]
    fn what_stays_as_it_is_is_looked_at_ever_less_and_what_does_not_is_cast_again() {
        let mut f = Field::default();
        let e = eye(5.0, 5.0);
        f.reset("A", 0.0);
        fill(&mut f, e, 0.0, |_, _| (Some(0.0), None));
        let (mut now, mut cast, mut seen) = (0.0, 0, std::collections::HashSet::new());
        for wait in [30.0, 60.0, 120.0, 240.0, 240.0].into_iter().chain([AGAIN_MOST; 11]) {
            assert_eq!(f.next(e, now + wait - 0.1), None);
            now += wait;
            let look = f.next(e, now).unwrap();
            assert!(matches!(&look, Batch::Look(t) if t.len() == 64));
            let mut c = f.columns(&look, e);
            cast += c.len();
            seen.extend(c.iter().map(|c| c.at.map(f32::to_bits)));
            c.iter_mut().for_each(|c| c.top = Some(0.05));
            f.learn(&look, &c, now);
        }
        assert_eq!((cast, seen.len()), (16 * 64 * FEW, SIDE * SIDE), "sixteen looks see every cell once");
        assert!(f.square(&[], 3.0).is_some() && f.square(&[], 9.0).is_none(), "nothing changed since");
        // (a gate opens: its tile alone is cast, and starts over)
        now += AGAIN_MOST;
        let gate = |x: f32, z: f32| (Some(if x < 16.0 && x > 0.0 && z < 16.0 && z > 0.0 { 5.0 } else { 0.0 }), None);
        assert_eq!(fill(&mut f, e, now, gate), 64 / 16 + 1);
        assert_eq!((f.tiles[&[0, 0]].wait, f.tiles[&[1, 1]].wait), (AGAIN, AGAIN_MOST));
        assert!(f.dirty);
    }

    #[test]
    fn a_step_over_a_tiles_edge_moves_nothing_and_a_walk_asks_for_the_new_side_only() {
        let mut f = Field::default();
        f.reset("A", 0.0);
        fill(&mut f, eye(0.0, 0.0), 0.0, |_, _| (Some(0.0), None));
        let c = f.corner;
        for x in [7.9, -7.9, 11.0, -11.0] {
            f.centre(eye(x, 0.0));
            assert_eq!(f.corner, c, "{x}");
        }
        assert_eq!(fill(&mut f, eye(16.0, 0.0), 1.0, |_, _| (Some(0.0), None)), 8);
    }

    #[test]
    fn a_cell_has_what_is_over_it_and_a_shore_the_waters_height() {
        let mut f = Field::default();
        f.reset("A", 0.0);
        // (a roof 8 m wide at 6 m, a post one cell wide, water west of x -20 at 1 m)
        fill(&mut f, eye(0.0, 0.0), 0.0, |x, z| {
            let top = if (0.0..8.0).contains(&x) && (0.0..8.0).contains(&z) {
                6.0
            } else if (x - 20.5).abs() < 0.1 && (z - 0.5).abs() < 0.1 {
                9.0
            } else {
                0.0
            };
            (Some(top), (x < -20.0).then_some(1.0))
        });
        assert!(f.square(&[], 0.0).is_some_and(|s| s.cells.iter().all(|c| c[2] == 0.0)), "nothing is there at once");
        let s = f.square(&[], 5.0);
        assert!(s.is_none(), "settled long ago: nothing changes");
        f.dirty = true;
        let s = f.square(&[], 5.0).unwrap();
        assert_eq!((s.cells.len(), s.corner[1]), (SIDE * SIDE, 0.0));
        assert_eq!(at(&s, 4.5, 4.5), [6.0, NONE, 1.0, 0.0]);
        assert_eq!((at(&s, 0.5, 4.5)[0], at(&s, -0.5, 4.5)[0]), (6.0, 0.0), "to its edge");
        assert_eq!(at(&s, 20.5, 0.5)[0], 9.0, "a post is there: that it shelters nothing is the renderer's");
        assert_eq!((at(&s, -25.5, 0.5)[1], at(&s, -19.5, 0.5)[1], at(&s, -18.5, 0.5)[1]), (1.0, 1.0, NONE));
        assert_eq!(s.cells[0][2], 0.0, "it fades to the square's edge");
    }

    #[test]
    fn a_named_shelter_is_there_before_any_ray() {
        let mut f = Field::default();
        f.reset("A", 0.0);
        f.centre(eye(0.0, 0.0));
        // (turned a quarter: its own z lies along x)
        let o = json!({ "shelters": [{ "x": 10, "z": 0, "halfX": 1, "halfZ": 5, "yaw": 90, "top": 4 }] });
        let a = asked_of(&o, None).unwrap();
        let s = f.square(&a.shelters, 0.0).unwrap();
        assert_eq!(at(&s, 14.5, 0.5), [4.0, NONE, 1.0, 0.0]);
        assert_eq!(at(&s, 10.5, 2.5)[2], 0.0);
    }

    #[test]
    fn a_roof_covers_the_cells_its_turned_rectangle_is_over_and_no_other() {
        let mut f = Field::default();
        f.centre(eye(0.0, 0.0));
        let roofs: Vec<Roof> = (0..40)
            .map(|i| {
                let yaw = (i as f32 * 27.0).to_radians();
                // (some past the square's edges, one all outside it)
                let at = [(i % 7) as f32 * 23.3 - 70.0, (i / 7) as f32 * 29.1 - 80.0];
                Roof { at, half: [1.5 + (i % 5) as f32, 9.0], turn: [yaw.sin(), yaw.cos()], top: i as f32 }
            })
            .chain([Roof { at: [900.0, 0.0], half: [5.0, 5.0], turn: [0.0, 1.0], top: 99.0 }])
            .collect();
        let got = f.square(&roofs, 1.0).unwrap();
        for (i, cell) in got.cells.iter().enumerate() {
            let at = [0, 2].map(|k| got.corner[k] + ((if k == 0 { i % SIDE } else { i / SIDE }) as f32 + 0.5) * CELL);
            let top = roofs.iter().filter(|r| r.over(at[0], at[1])).map(|r| r.top - got.corner[1]).reduce(f32::max);
            assert_eq!((cell[0], cell[2]), top.map_or((NONE, 0.0), |t| (t, 1.0)), "the cell at {at:?}");
        }
    }

    #[test]
    fn the_options_are_checked_and_keep_what_is_left_out() {
        let a = asked_of(&json!({ "amount": 0.5, "color": "#ff0080", "fade": 0 }), None).unwrap();
        assert_eq!((a.amount, a.color[0], a.color[1], a.fade), (0.5, 1.0, 0.0, 0.0));
        assert!((a.color[2] - 0.2158).abs() < 1e-3);
        let b = asked_of(&json!({}), Some(&a)).unwrap();
        assert_eq!(b, a, "nothing given, nothing changed");
        assert_eq!(asked_of(&json!({ "amount": 1 }), Some(&a)).unwrap().fade, FADE, "each amount has its own fade");
        for bad in [
            json!(7),
            json!({ "amount": 1.1 }),
            json!({ "amount": "1" }),
            json!({ "color": "white" }),
            json!({ "color": "#ffffff80" }),
            json!({ "fade": -1 }),
            json!({ "colour": "#ffffff" }),
            json!({ "shelters": [{ "x": 0, "z": 0, "halfX": 1, "halfZ": 1 }] }),
            json!({ "shelters": [{ "x": 0, "z": 0, "halfX": -1, "halfZ": 1, "top": 0 }] }),
        ] {
            assert!(asked_of(&bad, None).is_err(), "{bad}");
        }
    }

    /// A made-up map's rays: flat ground at `ground`, each batch cast a frame after it was asked for.
    #[derive(Default)]
    struct Flat {
        ground: f32,
        none: bool,
        batch: Option<Vec<Column>>,
        asked: usize,
        idle: bool,
    }

    impl Caster for Flat {
        fn casts(&self) -> bool {
            !self.none
        }
        fn ask(&mut self, columns: Vec<Column>) -> bool {
            assert!(self.batch.is_none(), "one batch at a time");
            (self.asked, self.idle) = (self.asked + columns.len(), false);
            self.batch = Some(columns.into_iter().map(|c| Column { top: Some(self.ground), ..c }).collect());
            true
        }
        fn take(&mut self) -> Option<Vec<Column>> {
            self.batch.take()
        }
        fn cancel(&mut self) {
            self.batch = None;
        }
        fn idle(&mut self) {
            self.idle = self.batch.is_none();
        }
    }

    const FRAME: f64 = 0.05;
    const A: Place<'_> = Place { eye: Some([5.0, 2.0, 5.0]), map: "A", loading: false };

    /// A service with one mod's coat a set of options, and how to change it.
    fn laid(options: J) -> (CoatService, impl Fn(&mut CoatService, J)) {
        let mut g = CoatService::default();
        let id = ModId::new("a");
        let h = lay(&mut g, &id, options);
        (g, move |g: &mut CoatService, o: J| {
            let c = g.coats.get_mut(&id, h).unwrap();
            c.asked = asked_of(&o, Some(&c.asked)).unwrap();
        })
    }

    fn lay(g: &mut CoatService, id: &ModId, options: J) -> Handle {
        let h =
            g.coats.insert(id, Coat { asked: asked_of(&options, None).unwrap(), live: LiveKey::default() }).unwrap();
        g.top = Some((id.clone(), h));
        h
    }

    /// Frames for a while; the last square handed on.
    fn run(g: &mut CoatService, rays: &mut Flat, at: &Place<'_>, seconds: f64) -> Option<Shelter> {
        let mut last = None;
        for _ in 0..(seconds / FRAME).round() as usize {
            last = g.step(FRAME, at, rays).and_then(|(_, s)| s).or(last);
        }
        last
    }

    fn near(a: f32, b: f32) -> bool {
        (a - b).abs() < 1e-3
    }

    #[test]
    fn a_change_takes_the_seconds_it_is_given_from_where_the_amount_is() {
        let (mut g, set) = laid(json!({ "amount": 0.5, "fade": 0 }));
        let mut r = Flat::default();
        run(&mut g, &mut r, &A, FRAME);
        assert_eq!(g.draw.amount, 0.5);
        set(&mut g, json!({ "amount": 1, "fade": 4 }));
        run(&mut g, &mut r, &A, 2.0);
        assert!(near(g.draw.amount, 0.75), "{}", g.draw.amount);
        // (neither a colour nor a shelter, nor the same asked again, starts it over)
        set(&mut g, json!({ "color": "#ff0000" }));
        set(&mut g, json!({ "shelters": [] }));
        set(&mut g, json!({ "amount": 1, "fade": 4 }));
        run(&mut g, &mut r, &A, 1.0);
        assert!(near(g.draw.amount, 0.875) && g.draw.color == [1.0, 0.0, 0.0], "{:?}", g.draw);
        set(&mut g, json!({ "amount": 0 }));
        run(&mut g, &mut r, &A, 0.5);
        assert!(near(g.draw.amount, 0.4375), "{}", g.draw.amount);
        run(&mut g, &mut r, &A, 0.55);
        assert_eq!(g.draw.amount, 0.0);
    }

    #[test]
    fn a_coat_let_go_keeps_its_shelters_until_it_is_gone() {
        let roof = json!([{ "x": 0, "z": 0, "halfX": 3, "halfZ": 3, "top": 4 }]);
        let (mut g, _) = laid(json!({ "shelters": roof, "fade": 0 }));
        let mut r = Flat::default();
        assert_eq!(at(&run(&mut g, &mut r, &A, 5.0).unwrap(), 0.5, 0.5)[0], 4.0);
        let (id, h) = g.top.take().unwrap();
        g.coats.remove(&id, h);
        run(&mut g, &mut r, &A, 0.5);
        assert!(near(g.draw.amount, 0.5));
        g.field.dirty = true;
        assert_eq!(at(&run(&mut g, &mut r, &A, 0.4).unwrap(), 0.5, 0.5)[0], 4.0, "as long as any of it lies");
        run(&mut g, &mut r, &A, 1.0);
        assert_eq!(g.draw.amount, 0.0);
        assert!(g.step(FRAME, &A, &mut r).is_none() && r.idle, "then nothing is told and nothing is asked");
    }

    #[test]
    fn the_last_coat_made_lies_and_the_one_under_it_after() {
        let (mut g, _) = laid(json!({ "amount": 0.2, "fade": 0, "color": "#000000" }));
        let mut r = Flat::default();
        run(&mut g, &mut r, &A, FRAME);
        let under = g.top.clone();
        let h = lay(&mut g, &ModId::new("b"), json!({ "amount": 1, "fade": 1 }));
        run(&mut g, &mut r, &A, 0.5);
        assert!(near(g.draw.amount, 0.6) && g.draw.color == [1.0; 3], "from where the first was: {:?}", g.draw);
        g.coats.remove(&ModId::new("b"), h);
        g.top = under;
        run(&mut g, &mut r, &A, 1.0);
        assert_eq!((g.draw.amount, g.draw.color), (0.2, [0.0; 3]));
    }

    #[test]
    fn a_load_drops_what_is_being_cast_and_has_the_map_cast_again() {
        let (mut g, _) = laid(json!({ "fade": 0 }));
        let mut r = Flat::default();
        run(&mut g, &mut r, &A, 5.0);
        assert!(r.idle && r.asked == SIDE * SIDE);
        // (the same map again, its ground elsewhere: a batch asked before the load says the old one's)
        r.idle = false;
        g.field.waits = g.field.next(A.eye.unwrap(), 1e9);
        r.batch = g.field.waits.as_ref().map(|b| g.field.columns(b, A.eye.unwrap()));
        run(&mut g, &mut r, &Place { loading: true, ..A }, 1.0);
        assert!(g.field.waits.is_none() && r.batch.is_none() && r.idle);
        assert_eq!(g.field.tiles.len(), 64, "what is known stays until it is cast again");
        r.ground = 7.0;
        let s = run(&mut g, &mut r, &A, 5.0).unwrap();
        assert_eq!((at(&s, 5.5, 5.5)[0], r.asked), (7.0, 2 * SIDE * SIDE));
        // (another map: nothing of this one's)
        g.step(FRAME, &Place { map: "B", ..A }, &mut r);
        assert!(g.field.tiles.is_empty() && g.field.map == "B");
    }

    #[test]
    fn without_rays_the_named_shelters_are_all_there_is() {
        let roof = json!([{ "x": 0, "z": 0, "halfX": 3, "halfZ": 3, "top": 4 }]);
        let (mut g, _) = laid(json!({ "shelters": roof, "fade": 0 }));
        let mut r = Flat { none: true, ..Flat::default() };
        let s = run(&mut g, &mut r, &A, 1.0).unwrap();
        assert_eq!((at(&s, 0.5, 0.5)[0], at(&s, 9.5, 0.5)[2], r.asked), (4.0, 0.0, 0));
        assert!(g.step(FRAME, &A, &mut r).is_none(), "and nothing goes on");
    }

    #[test]
    fn a_coat_ends_let_go_or_with_its_mod() {
        struct Nowhere;
        impl super::super::host::CoatSink for Nowhere {
            fn publish(&self, _: &CoatDraw, _: Option<Shelter>) {}
        }
        let mut s = Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()));
        s.set_hosts(super::super::host::Hosts { coat: Some(std::sync::Arc::new(Nowhere)), ..Default::default() });
        s.live_handle_ends(
            |s, cx| s.coat_make(cx.main().unwrap(), cx.mod_id, &json!({})).unwrap(),
            |s, cx, h| s.coat_release(cx.mod_id, h),
            |s, id| s.coat.borrow().coats.count_of(id),
        );
    }
}
