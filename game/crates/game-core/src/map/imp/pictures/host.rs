//! A mod's PNG as a marker's picture (`Picture::Texture`): its pixels made textures by the host
//! (`host_sys::textures::ui_texture_make`, guest memory the renderer reads as the game's own textures, registered in
//! the game's texture pool), then bound on the place icon's panes as a game texture is.
//!
//! The services hand a PNG's pixels over once they are decoded ([`set`], the main thread's frame end), and let it go
//! when its mod needs the room for another or stops; a mod has at most [`MAX_PICTURES_PER_MOD`] at once (a key's high
//! half is its mod's). They are made square, at most [`SIDE`] pixels (the game's own icons are 192), with a shadow of
//! their own (the picture's outline blurred and darkened, one channel, as the game's shadows are:
//! `MapIconTreasureSh_00`) and a done copy (a tick drawn over its lower right corner, as the game's checked icons have:
//! a done marker with no done picture of its own), on a thread of their own ([`prepare`] is a blur: never on the main
//! thread nor the game's). Each texture is made at the first icon update that binds it once prepared ([`found`], the
//! game's thread), in one of the host's slots kept until the picture is let go or rests (no layer names it: [`rest`],
//! its pixels kept and its textures made again when a marker names it); a slot let go is made again for the next
//! picture. A texture the host could not make is tried again [`RETRY_NS`] later.
//!
//! A look names a PNG by its key ([`look`], [`done_look`]): names no texture of the game's has (theirs are letters,
//! digits and `_`), so the pictures' bind finds them here and the game's own by its find.

use std::collections::HashMap;
use std::sync::{Arc, Mutex};

use host_sys::textures::{self as tx, UiFormat};

use super::{Found, Look};
use crate::lock;

/// A picture's side at most, in pixels: a larger PNG is made smaller to fit.
pub const SIDE: u32 = tx::UI_TEXTURE_SIDE;
/// The PNGs a mod has at once, its markers' and those the services hold for it (each three of the host's textures):
/// past them, [`set`] refuses the next and its markers show the game's place icon.
pub const MAX_PICTURES_PER_MOD: usize = 16;
/// A texture the host could not make is tried again this long after (ns).
pub const RETRY_NS: i64 = 2_000_000_000;
/// What a PNG's look names start with.
const PREFIX: &str = "<png>";
/// The shadow's darkness, of the picture's opacity (as the button prompts' shadow).
const SHADOW_ALPHA: f32 = 0.7;
/// The shadow's blur (a Gaussian's sigma), of the side.
const SHADOW_BLUR: f32 = 1.0 / 24.0;
/// The done copy's tick, in the side's fractions: its three points, its stroke's width and its outline's.
const TICK: [[f32; 2]; 3] = [[0.56, 0.76], [0.70, 0.90], [0.95, 0.58]];
const TICK_WIDTH: f32 = 0.075;
const TICK_OUTLINE: f32 = 0.04;

/// A PNG's three textures.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Kind {
    Picture = 0,
    Shadow = 1,
    Done = 2,
}

impl Kind {
    const ALL: [Kind; 3] = [Kind::Picture, Kind::Shadow, Kind::Done];

    /// What its name ends with.
    fn suffix(self) -> &'static str {
        match self {
            Kind::Picture => "",
            Kind::Shadow => "Sh",
            Kind::Done => "Done",
        }
    }
}

fn name(key: u64, kind: Kind) -> String {
    format!("{PREFIX}{key:016x}{}", kind.suffix())
}

/// The look of a PNG by its texture key: the picture and its own shadow.
#[must_use]
pub fn look(key: u64) -> Look {
    Look { picture: name(key, Kind::Picture), shadows: vec![name(key, Kind::Shadow)] }
}

/// The look of a done marker whose picture is a PNG with no done picture: the PNG with a tick, its own shadow.
#[must_use]
pub fn done_look(key: u64) -> Look {
    Look { picture: name(key, Kind::Done), shadows: vec![name(key, Kind::Shadow)] }
}

/// The tick's own picture's key: the owner past every mod's ([`set`]'s count of a mod's pictures never reaches it).
pub const TICK_KEY: u64 = 0xffff_ffff_0000_0000;
/// The tick's picture's side, in pixels (a clear square; its done copy is the tick alone).
const TICK_SIDE: u32 = 128;

/// The look of a done badge over a marker whose picture is the game's with no checked picture of its own: the tick
/// alone (the done copy of a clear square: the PNG's done copy's tick, the same size and place), no shadow. Its
/// pixels handed to [`set`] the first time one is asked for.
#[must_use]
pub fn tick_look() -> Look {
    static MADE: std::sync::Once = std::sync::Once::new();
    MADE.call_once(|| set(TICK_KEY, Some((TICK_SIDE, TICK_SIDE, &vec![0u8; (TICK_SIDE * TICK_SIDE * 4) as usize]))));
    Look { picture: name(TICK_KEY, Kind::Done), shadows: Vec::new() }
}

/// A look's name as a PNG's: its key and which texture. `None`: a game texture's name.
fn parse(name: &str) -> Option<(u64, Kind)> {
    let rest = name.strip_prefix(PREFIX)?;
    let hex = rest.get(..16)?;
    let kind = Kind::ALL.into_iter().find(|k| &rest[16..] == k.suffix())?;
    hex.bytes().all(|b| b.is_ascii_hexdigit()).then(|| u64::from_str_radix(hex, 16).ok()).flatten().map(|k| (k, kind))
}

/// A PNG made ready for the host: square, its side's pixels RGBA8, its shadow (one channel) and its done copy.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Prepared {
    /// Its side, in pixels.
    pub side: u32,
    /// Its pixels, RGBA8, rows top first.
    pub rgba: Vec<u8>,
    /// Its shadow's, one byte each.
    pub shadow: Vec<u8>,
    /// Its done copy's, RGBA8: a tick over its lower right corner.
    pub done: Vec<u8>,
}

impl Prepared {
    fn texture(&self, kind: Kind) -> (UiFormat, &[u8]) {
        match kind {
            Kind::Picture => (UiFormat::Rgba8Srgb, &self.rgba),
            Kind::Shadow => (UiFormat::R8, &self.shadow),
            Kind::Done => (UiFormat::Rgba8Srgb, &self.done),
        }
    }
}

/// `w` x `h` pixels of RGBA8 (rows top first) made ready: made smaller to fit [`SIDE`] (each new pixel the average of
/// those it covers, weighted by their opacity), centred on a clear square, its shadow and done copy made. `None` for
/// no pixels or a length that is not theirs.
#[must_use]
pub fn prepare(w: u32, h: u32, rgba: &[u8]) -> Option<Prepared> {
    if w == 0 || h == 0 || rgba.len() != (w as usize) * (h as usize) * 4 {
        return None;
    }
    let big = w.max(h);
    let (nw, nh) = if big > SIDE {
        let f = |v: u32| ((u64::from(v) * u64::from(SIDE) + u64::from(big) / 2) / u64::from(big)).max(1) as u32;
        (f(w), f(h))
    } else {
        (w, h)
    };
    let small = if (nw, nh) == (w, h) { rgba.to_vec() } else { shrink(w, h, rgba, nw, nh) };
    let side = nw.max(nh);
    let (ox, oy) = ((side - nw) / 2, (side - nh) / 2);
    let mut out = vec![0u8; (side * side * 4) as usize];
    for y in 0..nh {
        let from = (y * nw * 4) as usize;
        let to = (((y + oy) * side + ox) * 4) as usize;
        out[to..to + (nw * 4) as usize].copy_from_slice(&small[from..from + (nw * 4) as usize]);
    }
    let shadow = shadow_of(side, &out);
    let done = ticked(side, &out);
    Some(Prepared { side, rgba: out, shadow, done })
}

/// The distance from `p` to the segment `a`-`b`.
fn to_segment(p: [f32; 2], a: [f32; 2], b: [f32; 2]) -> f32 {
    let (dx, dy) = (b[0] - a[0], b[1] - a[1]);
    let t = (((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / (dx * dx + dy * dy)).clamp(0.0, 1.0);
    ((p[0] - a[0] - t * dx).powi(2) + (p[1] - a[1] - t * dy).powi(2)).sqrt()
}

/// A square picture with a tick over its lower right corner: white, outlined dark, its edges smoothed.
fn ticked(side: u32, rgba: &[u8]) -> Vec<u8> {
    let mut out = rgba.to_vec();
    let s = side as f32;
    let pts = TICK.map(|[x, y]| [x * s, y * s]);
    let (half, outline) = (TICK_WIDTH * s / 2.0, (TICK_OUTLINE * s).max(1.0));
    for y in 0..side {
        for x in 0..side {
            let p = [x as f32 + 0.5, y as f32 + 0.5];
            let d = to_segment(p, pts[0], pts[1]).min(to_segment(p, pts[1], pts[2]));
            let cover = |r: f32| (r + 0.5 - d).clamp(0.0, 1.0);
            let (ink, edge) = (cover(half), cover(half + outline));
            if edge <= 0.0 {
                continue;
            }
            let o = ((y * side + x) * 4) as usize;
            // (the outline over the picture, then the white over the outline: straight alpha, "over")
            for (colour, a) in [(30.0f32, edge), (255.0f32, ink)] {
                let da = f32::from(out[o + 3]) / 255.0;
                let na = a + da * (1.0 - a);
                for c in 0..3 {
                    let v = (colour * a + f32::from(out[o + c]) * da * (1.0 - a)) / na.max(1e-6);
                    out[o + c] = v.round().clamp(0.0, 255.0) as u8;
                }
                out[o + 3] = (na * 255.0).round().clamp(0.0, 255.0) as u8;
            }
        }
    }
    out
}

/// `rgba` (`w` x `h`) made `nw` x `nh`, smaller: each pixel the area average of the source's, the colours weighted by
/// opacity (no dark fringe round a clear edge).
fn shrink(w: u32, h: u32, rgba: &[u8], nw: u32, nh: u32) -> Vec<u8> {
    let mut out = vec![0u8; (nw * nh * 4) as usize];
    let (sx, sy) = (f64::from(w) / f64::from(nw), f64::from(h) / f64::from(nh));
    for y in 0..nh {
        let (y0, y1) = (f64::from(y) * sy, f64::from(y + 1) * sy);
        for x in 0..nw {
            let (x0, x1) = (f64::from(x) * sx, f64::from(x + 1) * sx);
            let mut acc = [0f64; 4];
            let mut area = 0f64;
            for py in y0.floor() as u32..(y1.ceil() as u32).min(h) {
                let wy = (f64::from(py + 1).min(y1) - f64::from(py).max(y0)).max(0.0);
                for px in x0.floor() as u32..(x1.ceil() as u32).min(w) {
                    let wx = (f64::from(px + 1).min(x1) - f64::from(px).max(x0)).max(0.0);
                    let a = wx * wy;
                    let i = ((py * w + px) * 4) as usize;
                    let alpha = f64::from(rgba[i + 3]);
                    for (c, v) in acc.iter_mut().take(3).enumerate() {
                        *v += a * alpha * f64::from(rgba[i + c]);
                    }
                    acc[3] += a * alpha;
                    area += a;
                }
            }
            let o = ((y * nw + x) * 4) as usize;
            if acc[3] > 0.0 {
                for c in 0..3 {
                    out[o + c] = (acc[c] / acc[3]).round().clamp(0.0, 255.0) as u8;
                }
            }
            out[o + 3] = if area > 0.0 { (acc[3] / area).round().clamp(0.0, 255.0) as u8 } else { 0 };
        }
    }
    out
}

/// A square picture's shadow: its opacity blurred (a Gaussian, [`SHADOW_BLUR`] of the side) and darkened
/// ([`SHADOW_ALPHA`]), one byte a pixel.
fn shadow_of(side: u32, rgba: &[u8]) -> Vec<u8> {
    let n = side as usize;
    let sigma = (side as f32 * SHADOW_BLUR).max(0.5);
    let r = (sigma * 3.0).ceil() as isize;
    let kernel: Vec<f32> = (-r..=r).map(|i| (-((i * i) as f32) / (2.0 * sigma * sigma)).exp()).collect();
    let sum: f32 = kernel.iter().sum();
    let blur = |src: &[f32], step: usize, stride: usize| -> Vec<f32> {
        let mut out = vec![0f32; n * n];
        for line in 0..n {
            for i in 0..n {
                let mut v = 0f32;
                for (k, w) in kernel.iter().enumerate() {
                    let j = i as isize + k as isize - r;
                    if (0..n as isize).contains(&j) {
                        v += w * src[line * stride + j as usize * step];
                    }
                }
                out[line * stride + i * step] = v / sum;
            }
        }
        out
    };
    let alpha: Vec<f32> = rgba.as_chunks::<4>().0.iter().map(|p| f32::from(p[3])).collect();
    let across = blur(&alpha, 1, n);
    let down = blur(&across, n, 1);
    down.iter().map(|v| (v * SHADOW_ALPHA).round().clamp(0.0, 255.0) as u8).collect()
}

/// One PNG: its pixels once prepared, and its textures once made.
struct Entry {
    /// `None` while its thread prepares it.
    pic: Option<Arc<Prepared>>,
    /// Which [`set`] of the key this is (a prepared picture of an earlier one is dropped).
    serial: u64,
    /// Its textures' slots (by [`Kind`]), held until it is let go.
    slots: [Option<u32>; 3],
    /// Its textures as made.
    made: [Option<Found>; 3],
    /// When a texture last could not be made (the host's clock), tried again [`RETRY_NS`] after.
    failed_at: [Option<i64>; 3],
}

#[derive(Default)]
struct Store {
    entries: HashMap<u64, Entry>,
    /// Slots let go, made again for the next picture.
    free: Vec<u32>,
    /// Slots never used from here on.
    next: u32,
    /// The slots ran out (said once).
    said_full: bool,
    /// The last [`set`]'s serial.
    serial: u64,
}

impl Store {
    fn slot(&mut self) -> Option<u32> {
        self.free.pop().or_else(|| {
            (self.next < tx::UI_TEXTURES).then(|| {
                self.next += 1;
                self.next - 1
            })
        })
    }
}

static STORE: Mutex<Option<Store>> = Mutex::new(None);

/// The host makes these textures in this build.
#[must_use]
pub fn available() -> bool {
    true
}

/// A PNG's pixels for its key (RGBA8, `w` x `h`, rows top first), or `None`: let go (its slots made again for the next).
/// Pixels given again for a key are made again. They are prepared on a thread of their own; until then (or past its
/// mod's [`MAX_PICTURES_PER_MOD`]) its markers show the game's place icon.
pub fn set(key: u64, pixels: Option<(u32, u32, &[u8])>) {
    let mut g = lock(&STORE);
    let s = g.get_or_insert_with(Store::default);
    let slots = s.entries.remove(&key).map_or([None; 3], |e| e.slots);
    let Some((w, h, px)) = pixels else {
        s.free.extend(slots.into_iter().flatten());
        return;
    };
    let owner = key >> 32;
    if s.entries.keys().filter(|k| *k >> 32 == owner).count() >= MAX_PICTURES_PER_MOD {
        s.free.extend(slots.into_iter().flatten());
        host_sys::log::warn(&format!(
            "map: a mod's picture {key:#x} refused: a mod has at most {MAX_PICTURES_PER_MOD} pictures at once"
        ));
        return;
    }
    s.serial += 1;
    let serial = s.serial;
    s.entries.insert(key, Entry { pic: None, serial, slots, made: [None; 3], failed_at: [None; 3] });
    drop(g);
    let px = px.to_vec();
    let work = move || {
        let pic = prepare(w, h, &px);
        if pic.is_none() {
            host_sys::log::warn(&format!("map: a mod's picture {key:#x} has no pixels ({w}x{h}, {} bytes)", px.len()));
        }
        let mut g = lock(&STORE);
        let s = g.get_or_insert_with(Store::default);
        match (s.entries.get_mut(&key), pic) {
            (Some(e), Some(pic)) if e.serial == serial => e.pic = Some(Arc::new(pic)),
            (Some(e), None) if e.serial == serial => {
                let e = s.entries.remove(&key).expect("looked up above");
                s.free.extend(e.slots.into_iter().flatten());
            }
            _ => {}
        }
    };
    if cfg!(test) || std::thread::Builder::new().name("map picture".into()).spawn(work.clone()).is_err() {
        work();
    }
}

/// A picture no layer names now, held for the next naming: its textures' slots let go for other pictures, its pixels
/// kept, so a marker naming it again has its textures made from them at once ([`found`]).
pub fn rest(key: u64) {
    let mut g = lock(&STORE);
    let s = g.get_or_insert_with(Store::default);
    let Some(e) = s.entries.get_mut(&key) else { return };
    let slots = std::mem::take(&mut e.slots);
    (e.made, e.failed_at) = ([None; 3], [None; 3]);
    s.free.extend(slots.into_iter().flatten());
}

/// A look's name: a PNG's texture (made now when it is not yet), `Some(None)` when it cannot be; `None` when the name
/// is a game texture's. The game's thread, at an icon update.
pub(super) fn found(name: &str) -> Option<Option<Found>> {
    let (key, kind) = parse(name)?;
    let k = kind as usize;
    let mut g = lock(&STORE);
    let s = g.get_or_insert_with(Store::default);
    let Some(e) = s.entries.get(&key) else { return Some(None) };
    if let Some(made) = e.made[k] {
        return Some(Some(made));
    }
    let Some(p) = e.pic.clone() else { return Some(None) };
    let now = host_sys::time::now_ns();
    if e.failed_at[k].is_some_and(|at| now - at < RETRY_NS) {
        return Some(None);
    }
    let slot = match e.slots[k] {
        Some(sl) => Some(sl),
        None => s.slot(),
    };
    if slot.is_none() && !s.said_full {
        s.said_full = true;
        host_sys::log::warn("map: the host's textures for mods' pictures ran out: more show the game's icon");
    }
    let e = s.entries.get_mut(&key).expect("looked up above");
    e.slots[k] = slot;
    let made = slot.and_then(|sl| {
        let (format, px) = p.texture(kind);
        tx::ui_texture_make(sl, format, p.side, p.side, px).map(|id| Found {
            handle: u64::from(id),
            width: p.side,
            height: p.side,
        })
    });
    host_sys::log::info(&format!(
        "map: a mod's picture {key:#x} ({kind:?}) made {}x{}: texture {:?}",
        p.side,
        p.side,
        made.map(|f| f.handle)
    ));
    e.made[k] = made;
    e.failed_at[k] = made.is_none().then_some(now);
    Some(made)
}

/// Every picture let go (the tests').
#[cfg(test)]
pub(super) fn clear() {
    *lock(&STORE) = None;
}

#[cfg(test)]
mod tests {
    use super::*;

    fn solid(w: u32, h: u32, px: [u8; 4]) -> Vec<u8> {
        px.iter().copied().cycle().take((w * h * 4) as usize).collect()
    }

    #[test]
    fn a_looks_name_is_a_pngs_or_the_games() {
        let l = look(0x0000_0003_0000_0007);
        assert_eq!(parse(&l.picture), Some((0x0000_0003_0000_0007, Kind::Picture)));
        assert_eq!(parse(&l.shadows[0]), Some((0x0000_0003_0000_0007, Kind::Shadow)));
        let d = done_look(0x0000_0003_0000_0007);
        assert_eq!(parse(&d.picture), Some((0x0000_0003_0000_0007, Kind::Done)));
        assert_eq!(d.shadows, l.shadows, "the done copy keeps the picture's shadow");
        for game in [
            "MapIconTreasure_00",
            "MapIconTreasureSh_00",
            "<png>12",
            "<png>zzzzzzzzzzzzzzzz",
            "<png>0000000300000007Other",
        ] {
            assert_eq!(parse(game), None, "{game}");
        }
    }

    #[test]
    fn a_picture_is_made_square_and_small_enough() {
        let p = prepare(4, 2, &solid(4, 2, [10, 20, 30, 255])).expect("pixels");
        assert_eq!(p.side, 4);
        let row = |y: u32| &p.rgba[(y * 16) as usize..((y + 1) * 16) as usize];
        assert!(row(0).iter().all(|&b| b == 0) && row(3).iter().all(|&b| b == 0), "clear above and below");
        assert_eq!(&row(1)[..4], &[10, 20, 30, 255], "centred");
        assert_eq!(p.shadow.len(), 16);

        let big = prepare(1024, 512, &solid(1024, 512, [200, 100, 50, 255])).expect("pixels");
        assert_eq!(big.side, SIDE);
        let mid = ((SIDE / 2 * SIDE + SIDE / 2) * 4) as usize;
        assert_eq!(&big.rgba[mid..mid + 4], &[200, 100, 50, 255], "the average of one colour is that colour");
        assert_eq!(prepare(2, 2, &[0; 3]), None);
        assert_eq!(prepare(0, 2, &[]), None);
    }

    #[test]
    fn shrinking_weighs_colour_by_opacity() {
        // (a red pixel beside a clear black one: red, half as opaque, not a dark red)
        let px = [255, 0, 0, 255, 0, 0, 0, 0];
        assert_eq!(shrink(2, 1, &px, 1, 1), vec![255, 0, 0, 128]);
    }

    #[test]
    fn the_shadow_is_the_outline_blurred_and_darkened() {
        let mut px = vec![0u8; 48 * 48 * 4];
        for y in 12..36 {
            for x in 12..36 {
                px[((y * 48 + x) * 4 + 3) as usize] = 255;
            }
        }
        let p = prepare(48, 48, &px).expect("pixels");
        let at = |x: u32, y: u32| p.shadow[(y * 48 + x) as usize];
        assert_eq!(at(24, 24), (255.0 * SHADOW_ALPHA).round() as u8, "dark inside");
        assert!(at(11, 24) > 0 && at(11, 24) < at(24, 24), "soft past the edge");
        assert_eq!(at(0, 0), 0, "clear far away");
    }

    #[test]
    fn a_picture_is_made_at_its_first_bind_and_its_slots_go_back() {
        host_sys::fake::reset();
        clear();
        let key = 0x0000_0001_0000_0002;
        assert_eq!(found(&look(key).picture), Some(None), "no pixels yet");
        assert_eq!(found("MapIconTreasure_00"), None, "a game texture's");
        set(key, Some((2, 2, &solid(2, 2, [1, 2, 3, 255]))));
        assert!(host_sys::fake::ui_textures().is_empty(), "made at the bind, not before");
        let pic = found(&look(key).picture).flatten().expect("made");
        let sh = found(&look(key).shadows[0]).flatten().expect("made");
        assert_eq!((pic.width, pic.height), (2, 2));
        assert_ne!(pic.handle, sh.handle);
        let made = host_sys::fake::ui_textures();
        assert_eq!(made.len(), 2);
        assert!(made.values().any(|t| t.format == UiFormat::Rgba8Srgb && t.pixels == solid(2, 2, [1, 2, 3, 255])));
        assert!(made.values().any(|t| t.format == UiFormat::R8 && t.pixels.len() == 4));
        assert_eq!(found(&look(key).picture), Some(Some(pic)), "made once");
        assert!(host_sys::fake::ui_textures().values().all(|t| t.made == 1));
        let done = found(&done_look(key).picture).flatten().expect("made when a done marker binds it");
        assert!(![pic.handle, sh.handle].contains(&done.handle));
        assert_eq!(host_sys::fake::ui_textures().len(), 3);

        set(key, None);
        assert_eq!(found(&look(key).picture), Some(None), "let go");
        let other = 0x0000_0001_0000_0003;
        set(other, Some((1, 1, &[9, 9, 9, 255])));
        let again = found(&look(other).picture).flatten().expect("made");
        assert!([pic.handle, sh.handle, done.handle].contains(&again.handle), "a slot let go is made again");

        // (a picture at rest: its slot taken by another mod's, its own made again from its pixels at its next bind)
        rest(other);
        let third = 0x0000_0002_0000_0001;
        set(third, Some((1, 1, &[7, 7, 7, 255])));
        let theirs = found(&look(third).picture).flatten().expect("made");
        assert_eq!(theirs.handle, again.handle, "the rested picture's slot taken");
        let woken = found(&look(other).picture).flatten().expect("made again, no pixels handed");
        assert_ne!(woken.handle, theirs.handle);
        clear();
    }

    #[test]
    fn the_done_copy_has_a_tick_over_its_corner() {
        let p = prepare(64, 64, &solid(64, 64, [0, 0, 255, 255])).expect("pixels");
        let at = |px: &[u8], x: f32, y: f32| {
            let o = (((y * 64.0) as usize) * 64 + (x * 64.0) as usize) * 4;
            [px[o], px[o + 1], px[o + 2], px[o + 3]]
        };
        assert_eq!(at(&p.done, TICK[1][0], TICK[1][1] - 0.01), [255, 255, 255, 255], "white on the tick");
        assert_eq!(at(&p.done, 0.25, 0.25), [0, 0, 255, 255], "the picture elsewhere");
        assert_eq!(p.rgba, solid(64, 64, [0, 0, 255, 255]), "the picture itself untouched");
        // (on a clear corner the tick is drawn opaque, its outline dark)
        let clear = prepare(64, 64, &vec![0; 64 * 64 * 4]).expect("pixels");
        assert_eq!(at(&clear.done, TICK[2][0] - 0.02, TICK[2][1] + 0.01)[3], 255);
        assert_eq!(at(&clear.done, 0.1, 0.1), [0, 0, 0, 0]);
    }
}
