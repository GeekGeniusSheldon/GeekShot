//! The widescreen picture's size, written once. The host's start (through `game_wide_picture`, the widescreen system
//! mod's [`picture`]), the renderer's picture when the start made none (`host/rx_backend.c`, [`ffi`]'s
//! `hos_wide_shown`), the host's Output resolution checks (`host/nn_applet.c`) and the Insert menu's Output resolution
//! (`api` services/output.rs) all take their sizes from here, so none can draw a picture another does not.
//!
//! A shape is a [`Ratio`], two whole numbers (a screen's width and height, an output's, or `HOS_ASPECT`'s `a:b`),
//! never a float: every size is exact. A picture's sides are whole multiples of 8, the width rounded to the nearest
//! (half up), so 1080 at a 3440 x 1440 screen's shape, 2580, is 2584 wherever it is worked out. (The host passed that
//! shape as a 32-bit float, 2.3888888, a hair under 3440/1440: its start drew 2576 while the menu said 2584.)
//!
//! Multiples of 8: the game's own sizes are, the scene its upscaler takes in is 3/4 of the picture in multiples of 8,
//! the render targets' pool is sized from the picture, and DLSS's working size is a multiple of 8.

pub mod ffi;
#[cfg(test)]
mod tests;

use core::cmp::Ordering;

/// A size, `(width, height)`.
pub type Size = (u32, u32);

/// A shape: width over height as two whole numbers, in lowest terms. [`Ratio::NONE`] (0 over 0) for none known.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Hash)]
pub struct Ratio {
    num: u32,
    den: u32,
}

const fn gcd(mut a: u32, mut b: u32) -> u32 {
    while b != 0 {
        let t = a % b;
        a = b;
        b = t;
    }
    a
}

impl Ratio {
    /// No shape known.
    pub const NONE: Ratio = Ratio { num: 0, den: 0 };
    /// 16:9, the game's own.
    pub const GAME: Ratio = Ratio { num: 16, den: 9 };
    /// 48:9 (16:3), the widest the picture takes: a triple-screen surround.
    pub const SURROUND: Ratio = Ratio { num: 16, den: 3 };
    /// 5:4, the narrowest the picture takes for a screen.
    pub const NARROWEST: Ratio = Ratio { num: 5, den: 4 };
    /// 3:4, the narrowest the picture takes for a headset (the VR Headset row on as the run starts): an eye is about
    /// square, most a little taller than wide, which no screen's picture is; 3:4 leaves room below the narrowest eyes.
    pub const HEADSET_NARROWEST: Ratio = Ratio { num: 3, den: 4 };

    /// `num` over `den` in lowest terms; [`Ratio::NONE`] when either is 0.
    #[must_use]
    pub const fn new(num: u32, den: u32) -> Ratio {
        if num == 0 || den == 0 {
            return Ratio::NONE;
        }
        let g = gcd(num, den);
        Ratio { num: num / g, den: den / g }
    }

    /// A size's shape.
    #[must_use]
    pub const fn of((w, h): Size) -> Ratio {
        Ratio::new(w, h)
    }

    /// The width part, in lowest terms (0: none known).
    #[must_use]
    pub const fn num(self) -> u32 {
        self.num
    }

    /// The height part, in lowest terms (0: none known).
    #[must_use]
    pub const fn den(self) -> u32 {
        self.den
    }

    /// Whether a shape is known.
    #[must_use]
    pub const fn is_known(self) -> bool {
        self.den != 0
    }

    /// The shape as a number (a camera's ratio, a log line), 0 for none known. Never for a size: those are exact.
    #[must_use]
    pub fn to_f64(self) -> f64 {
        if self.den == 0 { 0.0 } else { f64::from(self.num) / f64::from(self.den) }
    }

    /// How this shape compares with `n`/`d`.
    fn cmp_frac(self, n: u64, d: u64) -> Ordering {
        (u64::from(self.num) * d).cmp(&(n * u64::from(self.den)))
    }

    /// Wider than 16:9 by more than 1 %.
    #[must_use]
    pub fn wider_than_game(self) -> bool {
        // (num/den > 16/9 x 1.01 = 1616/900)
        self.is_known() && self.cmp_frac(1616, 900) == Ordering::Greater
    }

    /// Narrower than 16:9 by more than 1 %.
    #[must_use]
    pub fn narrower_than_game(self) -> bool {
        // (num/den < 16/9 x 0.99 = 1584/900)
        self.is_known() && self.cmp_frac(1584, 900) == Ordering::Less
    }

    /// A shape the picture takes for a screen: more than 1 % off 16:9, and wider than tall (a portrait screen keeps
    /// the game's 16:9).
    #[must_use]
    pub fn shaped(self) -> bool {
        self.shaped_for(false)
    }

    /// A shape the picture takes: [`Ratio::shaped`]'s, and for a `headset` any shape more than 1 % narrower than 16:9,
    /// square or taller too (an eye's).
    #[must_use]
    pub fn shaped_for(self, headset: bool) -> bool {
        self.wider_than_game() || ((headset || self.num > self.den) && self.narrower_than_game())
    }

    /// The shape as the picture takes it for a screen: 5:4 to 48:9 (within a ten-thousandth under 48:9 counts as 48:9,
    /// the rounded value commonly used for `HOS_ASPECT`).
    #[must_use]
    pub fn clamp(self) -> Ratio {
        self.clamp_for(false)
    }

    /// The shape as the picture takes it: [`Ratio::clamp`]'s, from 3:4 ([`Ratio::HEADSET_NARROWEST`]) for a `headset`
    /// (the C's `hos_wide_clamp(want, headset)` before it moved here).
    #[must_use]
    pub fn clamp_for(self, headset: bool) -> Ratio {
        let narrowest = if headset { Ratio::HEADSET_NARROWEST } else { Ratio::NARROWEST };
        if !self.is_known() {
            Ratio::NONE
        } else if self.cmp_frac(479_991, 90_000) != Ordering::Less {
            // (num/den >= 48/9 - 0.0001 = 479991/90000)
            Ratio::SURROUND
        } else if self.cmp_frac(u64::from(narrowest.num), u64::from(narrowest.den)) == Ordering::Less {
            narrowest
        } else {
            self
        }
    }

    /// Whether `size`'s shape is within `percent` % of this one, either way.
    #[must_use]
    pub fn near(self, size: Size, percent: u64) -> bool {
        if !self.is_known() || size.0 == 0 || size.1 == 0 {
            return false;
        }
        // (w/h <= r(1 + p) and r <= w/h (1 + p), as whole numbers: 128 bits, no size overflows them)
        let (w, h) = (u128::from(size.0), u128::from(size.1));
        let (n, d, p) = (u128::from(self.num), u128::from(self.den), u128::from(percent));
        w * d * 100 <= n * h * (100 + p) && n * h * 100 <= w * d * (100 + p)
    }

    /// `HOS_ASPECT`'s text: `a:b` or `a/b` (21:9, 3440:1440, blanks around the `:` too), or a number (2.3889,
    /// 2.388888...: its digits over their power of ten, as many as 32 bits hold, nine or ten; a whole part past them
    /// and an exponent, `24e-1` 2.4 and `24000000000e-10` too, as `atof` read them; past 32 bits the widest shape).
    /// Blanks and a `+` before it, and anything after it, are left out, as C's `atof` did; `None` for no shape (none
    /// written, 0, a negative, one under 32 bits' smallest).
    #[must_use]
    pub fn parse(text: &str) -> Option<Ratio> {
        let t = text.trim_start();
        let t = t.strip_prefix('+').unwrap_or(t);
        let digits = |s: &str| s.find(|c: char| !c.is_ascii_digit()).unwrap_or(s.len());
        let whole_end = digits(t);
        let rest = &t[whole_end..];
        if let Some(b) = rest.trim_start().strip_prefix([':', '/']).filter(|_| whole_end > 0) {
            let whole: u32 = t[..whole_end].parse().ok()?;
            let b = b.trim_start();
            let b_end = digits(b);
            let den: u32 = b[..b_end].parse().ok()?;
            let r = Ratio::new(whole, den);
            return r.is_known().then_some(r);
        }
        // (the number as atof reads it: its digits while they fit 32 bits, from the first that does not the rest a power
        //  of ten (a whole part's) or left out (a fraction's), then an exponent; 24000000000e-10 is 2.4,
        //  0.0000000024e9 2.4 too)
        let (mut sig, mut ten, mut full) = (0u64, 0i64, false);
        let mut take = |c: u8, fraction: bool| {
            let next = sig * 10 + u64::from(c - b'0');
            full |= next > u64::from(u32::MAX);
            if !full {
                sig = next;
                if fraction {
                    ten -= 1;
                }
            } else if !fraction {
                ten += 1;
            }
        };
        t[..whole_end].bytes().for_each(|c| take(c, false));
        let mut after = rest;
        if let Some(frac) = rest.strip_prefix('.') {
            let frac_end = digits(frac);
            if whole_end == 0 && frac_end == 0 {
                return None;
            }
            frac[..frac_end].bytes().for_each(|c| take(c, true));
            after = &frac[frac_end..];
        } else if whole_end == 0 {
            return None;
        }
        // (an exponent: `e` or `E`, a sign, digits; none written after the `e`, no exponent)
        if let Some(e) = after.strip_prefix(['e', 'E']) {
            let (neg, e) = match e.strip_prefix('-') {
                Some(e) => (true, e),
                None => (false, e.strip_prefix('+').unwrap_or(e)),
            };
            let e_end = digits(e);
            if e_end > 0 {
                let n = e[..e_end].parse::<i64>().unwrap_or(i64::MAX);
                ten = if neg { ten.saturating_sub(n) } else { ten.saturating_add(n) };
            }
        }
        // (bounded once the fraction's places are in: sig is under 10^10, so 10^-21 leaves none and 10^11 the widest)
        ten = ten.clamp(-21, 11);
        // (sig x 10^ten: past 32 bits the widest shape there is, under them a digit taken off sig while the power of
        //  ten does not fit the denominator, none once no digit is left)
        let (mut num, mut den) = (sig, 1u64);
        while ten > 0 && num != 0 {
            num = (num * 10).min(u64::from(u32::MAX));
            ten -= 1;
        }
        while ten < 0 && num != 0 {
            if den * 10 <= u64::from(u32::MAX) {
                den *= 10;
            } else {
                num /= 10;
            }
            ten += 1;
        }
        let (num, den) = (u32::try_from(num).ok()?, u32::try_from(den).ok()?);
        let r = Ratio::new(num, den);
        r.is_known().then_some(r)
    }
}

/// An output size of a shape of its own: more than 1 % off 16:9 (16:10, 4:3, 21:9, 32:9 ...). The picture then takes
/// that shape, over `HOS_ASPECT` and the Aspect ratio row, which only shape a 16:9 output.
#[must_use]
pub fn own_shape((w, h): Size) -> bool {
    let r = Ratio::new(w, h);
    r.wider_than_game() || r.narrower_than_game()
}

/// The most pixels the game draws: 7680 x 2160's, the largest output size the game accepts (a 32:9 monitor's native
/// size; 5120 x 2880 and every smaller size fit).
pub const MOST_PX: u64 = 7680 * 2160;

/// The narrowest picture the game draws: 640 wide (640 x 360, the smallest Output resolution).
pub const LEAST_W: u32 = 640;

/// Whether a custom output size is one the host and the menu accept: at least 640 x 360, at most [`MOST_PX`], from 5:4
/// to 48:9.
#[must_use]
pub fn output_size_valid((w, h): Size) -> bool {
    let (w, h) = (u64::from(w), u64::from(h));
    w >= u64::from(LEAST_W) && h >= 360 && w * h <= MOST_PX && w * 4 >= h * 5 && w * 9 <= h * 48
}

/// The Output resolution when none is chosen: the game's docked picture, 2560 x 1440, or the main screen's own size
/// (`screen`, each side rounded down to 8) where that has fewer pixels, so the game draws no more than the screen
/// shows. A screen not known (0 x 0), or of no size the game takes, gets 2560 x 1440.
#[must_use]
pub fn output_default(screen: Size) -> Size {
    let s = (screen.0 & !7, screen.1 & !7);
    if u64::from(s.0) * u64::from(s.1) < 2560 * 1440 && output_size_valid(s) { s } else { (2560, 1440) }
}

/// The most pixels a widescreen picture takes by default: 5120 x 2160's (a 21:9 screen at the 4K output; 7680 x 1440,
/// 48:9 at 1440, has as many). The game's render targets come from a pool scaled with the picture's pixels: 915 MB for
/// that, from the game's 305 MB for 2560 x 1440. (It was 3840 x 2160's: a 32:9 screen at the 4K output made a picture
/// whose pool ran out as Kokiri Forest loaded, issue 1031.)
pub const WIDE_MAX_PX: u64 = 5120 * 2160;

/// C's `atof` for decimal numbers: the longest number at the text's start (after spaces), 0 when there is none. (A hex
/// number, `0x...`, which `atof` reads, is 0 here: no budget's.)
fn leading_f64(s: &str) -> f64 {
    let t = s.trim_start();
    (1..=t.len()).rev().filter(|&n| t.is_char_boundary(n)).find_map(|n| t[..n].parse::<f64>().ok()).unwrap_or(0.0)
}

/// The fewest pixels a widening budget gives: 1920 x 360's, the game's 360 rows at the widest shape, 48:9 (a smaller
/// budget made pictures under 360 rows, 1024 x 288 at 32:9 from 300000, which the game does not draw).
pub const LEAST_PX: u64 = 1920 * 360;

/// The budget `HOS_WIDE_MAX_PX`'s value `v` sets (whole pixels): `None` when it sets none (under 640 x 360's pixels),
/// else from [`LEAST_PX`] to [`MOST_PX`], so every widened picture is one the game draws (a larger budget asked for
/// 6880 x 2880 at 21:9 from 5120 x 2880, past the game's sizes and its render targets' pool; [`max_capped`] says so
/// for the log).
#[must_use]
#[allow(
    clippy::cast_possible_truncation,
    clippy::cast_sign_loss,
    clippy::cast_precision_loss,
    reason = "a pixel count, floored within LEAST_PX..MOST_PX, both exact in an f64"
)]
pub fn max_of(v: f64) -> Option<u64> {
    (v >= 640.0 * 360.0).then(|| v.clamp(LEAST_PX as f64, MOST_PX as f64).floor() as u64)
}

/// Whether `HOS_WIDE_MAX_PX`'s text (`switch`) sets a budget [`max_of`] moves into [`LEAST_PX`] to [`MOST_PX`]: the
/// start logs it, so a budget set past them is not taken silently.
#[must_use]
#[allow(clippy::cast_precision_loss, reason = "LEAST_PX and MOST_PX are exact in an f64")]
pub fn max_capped(switch: Option<&str>) -> bool {
    let v = switch.map_or(0.0, leading_f64);
    v > MOST_PX as f64 || (v >= 640.0 * 360.0 && v < LEAST_PX as f64)
}

/// The budget `HOS_WIDE_MAX_PX`'s text (`switch`) sets, read as C's `atof` (host/hos_wide_size.h `hos_wide_max_env`):
/// [`max_of`]'s.
#[must_use]
pub fn max_switch(switch: Option<&str>) -> Option<u64> {
    max_of(switch.map_or(0.0, leading_f64))
}

/// The most pixels a widescreen picture takes: [`max_switch`]'s, else [`WIDE_MAX_PX`].
#[must_use]
pub fn max_pixels(switch: Option<&str>) -> u64 {
    max_switch(switch).unwrap_or(WIDE_MAX_PX)
}

/// `v`/`d` as a whole number of 8s, times 8: rounded to the nearest (half up) or down; the largest when past 32 bits.
fn eights(v: u64, d: u64, nearest: bool) -> u32 {
    let (v, d) = (u128::from(v), u128::from(d));
    let n = if nearest { (2 * v + 8 * d) / (16 * d) } else { v / (8 * d) };
    u32::try_from(n * 8).unwrap_or(!7)
}

/// The width of a picture `h` high at shape `r`, a whole multiple of 8, the nearest (half up); 0 for none known.
#[must_use]
pub fn width(h: u32, r: Ratio) -> u32 {
    if !r.is_known() {
        return 0;
    }
    eights(u64::from(h) * u64::from(r.num), u64::from(r.den), true)
}

/// The picture for an output height at shape `r` (5:4 to 48:9: [`Ratio::clamp`]'s; from 3:4 for a headset,
/// [`Ratio::clamp_for`]'s), at most `max_px` pixels with the shape kept: `(width, height)`, each side a whole multiple of 8 (at 48:9 the height of 24, which keeps both). A
/// narrower shape whose width at that height is under [`LEAST_W`] is that width, taller (640 x 360 at 5:4: 640 x 512,
/// not 448 x 360, which the game does not draw).
#[must_use]
pub fn wide_size(out_h: u32, r: Ratio, max_px: u64) -> Size {
    if !r.is_known() {
        return (0, out_h);
    }
    let (n, d) = (u64::from(r.num), u64::from(r.den));
    let w = within_shapes(width(out_h, r), out_h, r);
    if out_h != 0 && w < LEAST_W {
        // (the least height, a multiple of 8, whose width at that shape is LEAST_W or more: h >= LEAST_W x den / num)
        let h = u32::try_from((u64::from(LEAST_W) * d).div_ceil(8 * n) * 8).unwrap_or(out_h);
        return (within_shapes(width(h, r), h, r), h);
    }
    if u64::from(w) * u64::from(out_h) <= max_px {
        return (w, out_h);
    }
    // (the largest height, a multiple of the step, whose picture is within the budget at that shape: h^2 x r <= max;
    // a step shorter where keeping the width within the shapes took it past the budget)
    let step = if r == Ratio::SURROUND { 24 } else { 8 };
    let mut h = (max_px * d / n).isqrt() / step * step;
    loop {
        let w = within_shapes(eights(h * n, d, false), u32::try_from(h).unwrap_or(0), r);
        if u64::from(w) * h <= max_px || h <= step {
            return (w, u32::try_from(h).unwrap_or(0));
        }
        h -= step;
    }
}

/// A picture's width `w` at height `h` kept within the shapes the game draws, 5:4 to 48:9 ([`output_size_valid`]; a
/// headset's shape `r` narrower than 5:4 from 3:4), each bound a whole multiple of 8: rounding to 8 at a bound's shape
/// went past it (5:4 at 1800 high, 2250, is 2248, narrower than 5:4; 48:9 at 1000 high, 5333, is 5336).
fn within_shapes(w: u32, h: u32, r: Ratio) -> u32 {
    let h = u64::from(h);
    let lo = if r.cmp_frac(5, 4) == Ordering::Less { Ratio::HEADSET_NARROWEST } else { Ratio::NARROWEST };
    let (ln, ld) = (u64::from(lo.num), u64::from(lo.den));
    let least = u32::try_from((h * ln).div_ceil(ld * 8) * 8).unwrap_or(!7);
    let most = u32::try_from(h * 48 / (9 * 8) * 8).unwrap_or(!7);
    w.clamp(least.min(most), most)
}

/// The picture for an output of `out` drawn at shape `r` ([`Ratio::clamp`]'s), at most `max_px` pixels
/// ([`wide_size`]). An output that is already that shape (within 2 %) and a size the game accepts keeps its own
/// pixels when that is more than `max_px`: 7680 x 2160, so a 32:9 monitor's native mode is not scaled to 6256 x 1760.
/// Widening a smaller 16:9 output is a different shape from its output and stays on the budget. `max_set`: the budget
/// is an explicit `HOS_WIDE_MAX_PX`, which holds for a native output too.
#[must_use]
pub fn wide_picture(out: Size, r: Ratio, max_px: u64, max_set: bool) -> Size {
    let picture = wide_size(out.1, r, max_px);
    if max_set || out.1 == 0 || !output_size_valid(out) {
        return picture;
    }
    let more = u64::from(out.0) * u64::from(out.1) > u64::from(picture.0) * u64::from(picture.1);
    if r.near(out, 2) && more { out } else { picture }
}

/// The picture for a screen of shape `want` ([`Ratio::NONE`]: none known) at the Output resolution `output`, at most
/// `max_px` pixels: `None` for 16:9 (within 1 %, or a portrait screen), the game's own picture. An output of a shape
/// of its own (21:9, 16:10, 4:3, a 32:9 surround) asks for that shape, over `want`. `headset`: the VR Headset row on
/// as the run starts, which lets the picture be narrower than 5:4, down to 3:4, square or taller too (an eye's shape:
/// [`Ratio::shaped_for`], [`Ratio::clamp_for`]); every shape from 5:4 up is the same either way.
#[must_use]
pub fn picture(want: Ratio, output: Size, max_px: u64, max_set: bool, headset: bool) -> Option<Size> {
    let want = if own_shape(output) { Ratio::of(output) } else { want };
    want.shaped_for(headset).then(|| wide_picture(output, want.clamp_for(headset), max_px, max_set))
}

/// The scene the game's upscaler takes in for a picture of `out`: 3/4 of it, as shipped (1920 x 1080 of 2560 x 1440),
/// the width a whole multiple of 8, the nearest.
#[must_use]
pub fn scene(out: Size) -> Size {
    (eights(u64::from(out.0) * 3, 4, true), u32::try_from(u64::from(out.1) * 3 / 4).unwrap_or(0))
}

/// The picture an output of `out` shows, worked out without the start's ([`picture`]): its own shape when it has one,
/// else the screen's (`screen`, 0 x 0 not known) where the Aspect ratio follows it (`ultrawide`); otherwise the output
/// itself. `headset`: [`picture`]'s.
#[must_use]
pub fn shown(out: Size, ultrawide: bool, screen: Size, max_px: u64, max_set: bool, headset: bool) -> Size {
    let want = if ultrawide { Ratio::of(screen) } else { Ratio::NONE };
    picture(want, out, max_px, max_set, headset).unwrap_or(out)
}
