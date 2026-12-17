//! The Output resolution's sizes and the Aspect ratio's monitor's shape on this PC, put into the renderer link's
//! capabilities for the settings service and the menu mod: the game's own size (2048x1152), then the sizes the screen
//! offers (its display modes and its own size, each side rounded down to 8, those the game takes, with the common sizes
//! of their shapes), then the Custom entry: the player's own size when it is none of them (the one the run started
//! with, or one typed since), else empty (no size: the menu asks for one). Each with the picture it makes (a size of a
//! shape of its own takes that shape, a 16:9 one its own: the Aspect ratio's monitor's shape moves it to a size of that shape) and whether that is
//! the screen's own size. The shapes are those of the sizes, and of the sizes met while running (another monitor's, a
//! size previewed). The Aspect ratio offers the one the host widened to among them (the saved fullscreen monitor's,
//! when Fullscreen is on, else the main one's), its value 1 (`ultrawide=1`), after the game's 16:9, then the others
//! ([`Output::aspect_shapes`]), each a move of the Output resolution to a size of it.
//!
//! Each size is the picture it draws: the Aspect ratio and the Output resolution move each other so they stay one
//! picture ([`monitor_size`], [`game_size`]: 1920x1080 is the game's 16:9 and 2584x1080 the 3440x1440 monitor's shape at
//! that height; the game's own 2048x1152 and 2752x1152 likewise), and a file where they part takes the Aspect ratio its
//! size draws ([`pair_move`]): a 16:9 size with the monitor's shape is left to follow the monitor the run starts on.
//!
//! `HOS_DISPLAY_MODES=<w>x<h>,...` stands for the screen's modes for a run; `HOS_WIDE_MAX_PX` bounds a widened picture.
//! The size arithmetic is `wide_size`'s, the one the host starts the picture with: the menu's sizes are the picture's
//! to the pixel.

use std::hash::{Hash as _, Hasher as _};

use host_sys::settings_link::{CAPS_LIST, CAPS_SIZES, LsCapabilities};
pub use wide_size::Ratio;

/// A size in pixels, `(width, height)`.
pub type Size = (u32, u32);

/// The game's own reduced size: the Output resolution's choice 0.
pub const GAME: Size = (2048, 1152);
/// The most sizes listed after the game's own: with it and Custom, the menu's 64 choices (`CAPS_SIZES` holds them and
/// Custom). A size past them is the player's own (Custom) when it is the one chosen.
const LISTED: usize = CAPS_SIZES - 2;
/// The sizes offered where the screen's modes are not known.
const BEFORE: [Size; 5] = [(2560, 1440), (3840, 2160), (1920, 1080), (5120, 1440), (5120, 2880)];
/// Common sizes of each shape, beyond what a screen lists.
const COMMON: [Size; 28] = [
    (1280, 720),
    (1920, 1080),
    (2560, 1440),
    (3200, 1800),
    (3840, 2160),
    (5120, 2880),
    (1280, 800),
    (1920, 1200),
    (2560, 1600),
    (2880, 1800),
    (3840, 2400),
    (1024, 768),
    (1280, 960),
    (1440, 1080),
    (1600, 1200),
    (1920, 1440),
    (2048, 1536),
    (2880, 2160),
    (1280, 1024),
    (1920, 1280),
    (2160, 1440),
    (3000, 2000),
    (2560, 1080),
    (3440, 1440),
    (3840, 1600),
    (5120, 2160),
    (3840, 1080),
    (5120, 1440),
];
/// 16:9.
const WIDE: f64 = 16.0 / 9.0;

/// Whether the game can draw `size`: at least 640x360, at most 7680x2160's pixels, from 5:4 to 48:9
/// (`wide_size::output_size_valid`, the host's check too).
#[must_use]
pub fn valid(size: Size) -> bool {
    wide_size::output_size_valid(size)
}

fn ratio((w, h): Size) -> f64 {
    if h == 0 { 0.0 } else { f64::from(w) / f64::from(h) }
}

fn pixels((w, h): Size) -> u64 {
    u64::from(w) * u64::from(h)
}

fn rounded((w, h): Size) -> Size {
    (w & !7, h & !7)
}

/// The screen's modes as the game can take them: each side rounded down to 8, the ones it accepts, each size once, by
/// width then height.
fn offered(modes: &[Size]) -> Vec<Size> {
    let mut v: Vec<Size> = modes.iter().map(|&m| rounded(m)).filter(|&s| valid(s)).collect();
    v.sort_unstable();
    v.dedup();
    v
}

/// `sizes` and the common sizes of the shapes they have, and the common ultrawide sizes (21:9, 32:9) whatever the
/// screen: a picture wider than the screen draws its shape too, bars above and below (a 16:9 monitor's window or
/// fullscreen), so a player can choose one with no such monitor.
fn with_common(sizes: &[Size]) -> Vec<Size> {
    let have: Vec<String> = sizes.iter().map(|&s| shape(s)).collect();
    let mut all = sizes.to_vec();
    all.extend(COMMON.iter().copied().filter(|&c| have.contains(&shape(c)) || ratio(c) > WIDE * 1.01));
    offered(&all)
}

/// `"1920x1080,2560x1080"` (`HOS_DISPLAY_MODES`): the sizes in it.
fn parse_list(text: &str) -> Vec<Size> {
    text.split([',', ';', ' '])
        .filter_map(|p| {
            let (w, h) = p.split_once(['x', 'X'])?;
            let digits = |s: &str| s.chars().take_while(char::is_ascii_digit).collect::<String>().parse::<u32>().ok();
            Some((digits(w)?, digits(h.trim_start_matches(['x', 'X']))?))
        })
        .collect()
}

/// A shape's name, as screens are sold: 5:4, 4:3, 3:2, 16:10, 5:3, 16:9, 21:9, 32:9, 48:9, within 2 %; another by its
/// smallest whole numbers when they are small, else as its ratio to 1.
#[must_use]
pub fn shape(size: Size) -> String {
    let r = ratio(size);
    if (2.30..=2.45).contains(&r) {
        return "21:9".to_owned();
    }
    let named: [(&str, f64); 8] = [
        ("5:4", 5.0 / 4.0),
        ("4:3", 4.0 / 3.0),
        ("3:2", 3.0 / 2.0),
        ("16:10", 16.0 / 10.0),
        ("5:3", 5.0 / 3.0),
        ("16:9", WIDE),
        ("32:9", 32.0 / 9.0),
        ("48:9", 48.0 / 9.0),
    ];
    let mut best = None;
    let mut off = 0.02;
    // (a size the game draws at its own shape, past 1 % of 16:9 (`own_shape`), is not named 16:9: 1600x912 is
    //  1.75:1, so the Aspect ratio's choice of it is the shape its move makes)
    let own = own_shape(size);
    for (name, n) in named {
        if own && name == "16:9" {
            continue;
        }
        if (r / n - 1.0).abs() <= off {
            off = (r / n - 1.0).abs();
            best = Some(name);
        }
    }
    if let Some(name) = best {
        return name.to_owned();
    }
    let (mut a, mut b) = size;
    while b != 0 {
        (a, b) = (b, a % b);
    }
    if a != 0 && size.0 / a <= 64 && size.1 / a <= 64 {
        format!("{}:{}", size.0 / a, size.1 / a)
    } else {
        format!("{r:.2}:1")
    }
}

/// The shapes of `sizes`, each once, narrowest first (ordered by the first size of it seen).
fn shapes(sizes: &[Size]) -> Vec<String> {
    let mut v: Vec<(String, f64)> = Vec::new();
    for &s in sizes {
        let name = shape(s);
        if !v.iter().any(|(n, _)| *n == name) {
            v.push((name, ratio(s)));
        }
    }
    v.sort_by(|a, b| a.1.total_cmp(&b.1));
    v.into_iter().map(|(n, _)| n).collect()
}

/// An output size of a shape of its own: more than 1 % off 16:9. The picture takes it whatever the Aspect ratio says
/// (`wide_size::own_shape`).
#[must_use]
pub fn own_shape(size: Size) -> bool {
    wide_size::own_shape(size)
}

/// Whether `size` is the shape of a monitor `r` as the picture takes it (`Ratio::clamp`, 5:4 to 48:9: a 64:9 triple
/// screen's pictures are 48:9): the same name ([`shape`]), or within 2 %.
fn same_shape(size: Size, r: Ratio) -> bool {
    let r = r.clamp();
    r.is_known() && (shape(size) == shape((r.num(), r.den())) || r.near(size, 2))
}

/// A 16:9 size (the game's own too) at the shape of a monitor `r`, at the same height, past any budget: `None` on a
/// 16:9 monitor (or one not known, or portrait) or for a size of another shape.
fn twin(size: Size, r: Ratio) -> Option<Size> {
    if !r.shaped() || size.1 == 0 || own_shape(size) {
        return None;
    }
    Some((wide_size::width(size.1, r.clamp()), size.1))
}

/// The Output resolution of a 16:9 size (the game's own too) at the shape of a monitor `r`: the picture the host widens
/// it to (`wide_size::picture`, exact: 1080 at 3440x1440's is 2584 for both), so each size is the picture drawn. The
/// same height, the width at that shape in whole multiples of 8, the nearest (half up), up to the widening budget
/// (`max_px`, 5120x2160's pixels; `max_set` an explicit `HOS_WIDE_MAX_PX`); past it the shape at fewer pixels, as the
/// host draws it (3840x2160 on a 32:9 monitor: 6256x1760, not 7680x2160, which the player may still choose; 5120x2880
/// at 21:9: 5120x2144, not 6880x2880). `None` on a 16:9 monitor (or one not known, or portrait), for a size of another
/// shape, and for a picture the game does not draw (none, under a budget the switch sets: `wide_size::max_of`, and
/// the wide-size crate's test `every_16x9_size_has_a_picture_the_game_draws`).
#[must_use]
pub fn monitor_size(size: Size, r: Ratio, max_px: u64, max_set: bool) -> Option<Size> {
    twin(size, r)?;
    wide_size::picture(r, size, max_px, max_set, false).filter(|&p| valid(p))
}

/// The 16:9 Output resolution of a size of the shape of a monitor `r`, at its height: the way back from
/// [`monitor_size`] (2584x1080 to 1920x1080, 2752x1152 to the game's own 2048x1152). `None` for a size of another shape.
#[must_use]
pub fn game_size(size: Size, r: Ratio) -> Option<Size> {
    if !r.shaped() || !own_shape(size) || !same_shape(size, r) {
        return None;
    }
    Some((wide_size::width(size.1, Ratio::GAME), size.1))
}

/// The Output resolution an options line says (`output_res=`), as the host reads it (host/nn_applet.c
/// hos_output_parse, `sscanf("%u%*[xX]%u")` then `atoi`): a number, `x`s right after it, a number (blanks before each
/// number, anything after the second), each side rounded down to 8; else an older build's number, its size (1
/// 2560x1440, 2 3840x2160, 3 1920x1080, 4 5120x1440, 5 5120x2880); anything else, and a size the game cannot draw, the
/// game's own.
#[must_use]
pub fn line_size(text: &str) -> Size {
    // (a C %u: blanks skipped, a sign, then digits, wrapped to 32 bits as glibc does (-1 is 4294967295); the rest
    // after them. `None` for no digits, or a number past 64 bits)
    fn number(t: &str) -> Option<(u32, &str)> {
        let t = t.trim_start();
        let (minus, t) = match t.as_bytes().first() {
            Some(b'-') => (true, &t[1..]),
            Some(b'+') => (false, &t[1..]),
            _ => (false, t),
        };
        let end = t.find(|c: char| !c.is_ascii_digit()).unwrap_or(t.len());
        let n = t[..end].parse::<u64>().ok()? as u32;
        Some((if minus { n.wrapping_neg() } else { n }, &t[end..]))
    }
    let size = number(text).and_then(|(w, rest)| {
        let after = rest.trim_start_matches(['x', 'X']);
        (after.len() < rest.len()).then_some(())?;
        Some((w, number(after)?.0))
    });
    match size {
        Some(size) if valid(rounded(size)) => rounded(size),
        Some(_) => GAME,
        None => number(text)
            .and_then(|(n, _)| BEFORE.get(usize::try_from(n).ok()?.checked_sub(1)?).copied())
            .unwrap_or(GAME),
    }
}

/// The picture the Aspect ratio names: the game's 16:9, the monitor's shape, or a shape of its own (an Output
/// resolution of that shape draws it).
#[derive(Debug, Clone, PartialEq, Eq)]
enum Pick {
    Game,
    Monitor,
    Shape(String),
}

/// The Aspect ratio a file's (`ultrawide`; `saved` its Output resolution, `WxH`, one the game cannot draw its own
/// 2048x1152) takes so the two rows name the picture drawn at a monitor `r`: a size of the monitor's shape the
/// monitor's shape (`Some(true)`), drawn so whatever the line says; the game's own 2048x1152, which the host never
/// widens (host/hos_main.c), and a 16:9 size past what the game draws widened ([`monitor_size`] none: a budget past
/// the switch's range, `max_px`, `max_set` an explicit `HOS_WIDE_MAX_PX`; in a test) the game's 16:9 (`Some(false)`).
/// `None` for the rest: a 16:9 size with the monitor's shape follows the monitor the run starts on (the host widens it
/// there: 1920x1080 draws 2584x1080 on a 21:9 monitor and 1920x1080 on a 16:9 one), so the file keeps it; one picture
/// already, a 16:9 monitor, a size of a third shape (its own picture, which the Aspect ratio shows:
/// [`Output::aspect_value`]); for a `headset` (the VR Headset row as the run starts) at an eye's shape
/// ([`only_a_headsets`]), a 16:9 size with the monitor's shape, the game's own too: it draws the eye's picture.
#[must_use]
pub fn pair_move(saved: Size, r: Ratio, ultrawide: bool, headset: bool, max_px: u64, max_set: bool) -> Option<bool> {
    let size = if valid(rounded(saved)) { rounded(saved) } else { GAME };
    if !r.shaped() {
        return None;
    }
    if own_shape(size) {
        return (!ultrawide && same_shape(size, r)).then_some(true);
    }
    if !ultrawide || (headset && only_a_headsets(r)) {
        return None;
    }
    match monitor_size(size, r, max_px, max_set) {
        Some(_) if size != GAME => None,
        _ => Some(false),
    }
}

/// Whether a monitor's shape `r` is one only a headset's picture takes: narrower than 5:4 (square or taller too, an
/// eye's; 1.1 is its own for a headset, where a screen's is 5:4: `Ratio::clamp_for`). host/hos_wide_size.h
/// `hos_wide_eye` is its twin.
#[must_use]
pub fn only_a_headsets(r: Ratio) -> bool {
    r.shaped_for(true) && r.clamp_for(true) != r.clamp()
}

/// The Aspect ratio's value an Output resolution of `size` shows by the capabilities' lists alone, where the run's
/// [`Output`] is not made (the fake game's menu): a size of a shape of its own that is not the monitor's (the
/// `aspects`' first) its place among the shapes past it, 2 on ([`Output::aspect_value`], by the shapes' names);
/// `None` for another size.
#[must_use]
pub fn caps_aspect_value(c: &LsCapabilities, size: Size) -> Option<i64> {
    if !own_shape(size) {
        return None;
    }
    let name = shape(size);
    let list = c.aspects();
    if list.iter().any(|(n, own)| *own && *n == name) {
        return None;
    }
    let at = list.iter().filter(|(_, own)| !own).position(|(n, _)| *n == name)?;
    i64::try_from(at).ok().map(|i| i + 2)
}

/// The Output resolution when none is chosen: the game's 2560x1440, or the main screen's own size where that has fewer
/// pixels.
#[must_use]
pub fn default_size(screen: Option<Size>) -> Size {
    let s = rounded(screen.unwrap_or_default());
    if pixels(s) < 2560 * 1440 && valid(s) { s } else { (2560, 1440) }
}

/// What the screens are now.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Screens {
    /// The display modes of the monitor the window is on (none where they are not known: Linux).
    pub modes: Vec<Size>,
    /// That monitor's size.
    pub window: Option<Size>,
    /// The main monitor's size.
    pub main: Option<Size>,
}

/// How the run was started.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Start {
    /// The Profile is Handheld: the game's handheld size, whatever the Output resolution (docked only), its picture
    /// the game's 16:9 or the monitor's shape by the Aspect ratio's line (`ultrawide != 0`, host/hos_main.c), or
    /// `HOS_ASPECT`'s.
    pub handheld: bool,
    /// The VR Headset row is on: the picture may be narrower than 5:4, an eye's shape (`wide_size::picture`).
    pub headset: bool,
    /// The saved Aspect ratio follows the monitor (`ultrawide` not 0: 1, or a shape's 2 on, the host's same picture).
    pub ultrawide: bool,
    /// The Output resolution it started with (`(0, 0)` the game's own).
    pub size: Size,
    /// `HOS_DISPLAY_MODES`.
    pub forced_modes: Option<String>,
    /// `HOS_WIDE_MAX_PX`, when it is one that counts.
    pub max_pixels: Option<u64>,
    /// `HOS_ASPECT` chose the run's picture: no monitor's shape for a new install's size.
    pub aspect_set: bool,
}

/// The sizes and shapes of this PC.
#[derive(Debug, Default)]
pub struct Output {
    start: Start,
    /// The game's own, then the sizes offered: fixed once read.
    sizes: Vec<Size>,
    /// The player's own size, when it is none of them.
    custom: Option<Size>,
    /// Sizes met while running: their shapes are offered too.
    extras: Vec<Size>,
    /// The Output resolution chosen ([`Output::chose`]'s last, listed or not: the saved one, the run's own until it is
    /// changed, which takes a restart): its shape stays in the Aspect ratio's list when the list is cut
    /// ([`Output::aspect_shapes`]).
    current: Option<Size>,
    screens: Screens,
    /// The sizes were read once the game had a window: its monitor's, not the one guessed before there was one.
    windowed: bool,
    /// The monitor the host widened the picture to at the start: the window's as first read, before there was a window
    /// (the saved fullscreen monitor when Fullscreen is on, else the main one: `hos_monitor_screen_size`,
    /// host/hos_main.c), kept while the window moves.
    widened: Option<Size>,
    /// The player's last move by the Aspect ratio, `(from, to)` ([`Output::keep_move`]): the way back from `to` is
    /// `from`, where sizes share one picture (3200x1800 and 3840x2160 both 6256x1760 on a 32:9 monitor; 7680x2160 and
    /// 6256x1760 both 3840x2160 back).
    moved: Option<(Size, Size)>,
}

/// A screen's own size among the modes, and its shape at the most pixels a picture takes when the size itself is past
/// what the game accepts.
fn add_screen(modes: &mut Vec<Size>, screen: Size, max: u64) {
    modes.push(screen);
    if screen.1 != 0 && !valid(rounded(screen)) {
        let scaled = wide_size::wide_size(screen.1, Ratio::of(screen).clamp(), max);
        if shape(scaled) == shape(screen) {
            modes.push(scaled);
        }
    }
}

impl Output {
    /// The lists for a run started as `start`, the screens as they are.
    #[must_use]
    pub fn new(start: Start, screens: Screens) -> Self {
        let mut o = Output { start, screens, ..Output::default() };
        o.widened = o.screens.window.or(o.screens.main);
        let forced = o.start.forced_modes.as_deref().map(parse_list);
        let mut modes = forced.clone().unwrap_or_else(|| o.screens.modes.clone());
        if forced.is_none() {
            let (window, main) = (o.screens.window, o.main());
            // (no modes but a screen's size: the sizes offered before, with the screen's)
            if modes.is_empty() && (window.is_some() || main.is_some()) {
                modes.extend(BEFORE);
            }
            let max = o.max_pixels();
            for screen in [window, main].into_iter().flatten() {
                add_screen(&mut modes, screen, max);
            }
        }
        o.sizes.push(GAME);
        // (no size of the screen the game takes: the sizes offered before, and the common ones of their shapes; the
        //  common ultrawide ones alone would leave out every 16:9 size)
        let mut screen = offered(&modes);
        if screen.is_empty() {
            screen = offered(&BEFORE);
        }
        o.sizes.extend(with_common(&screen).into_iter().filter(|&s| s != GAME));
        // (past LISTED: the largest kept, in their order)
        if o.sizes.len() > 1 + LISTED {
            let mut by_size: Vec<Size> = o.sizes[1..].to_vec();
            by_size.sort_unstable_by_key(|&s| std::cmp::Reverse(pixels(s)));
            let cut = pixels(by_size[LISTED - 1]);
            let mut ties = LISTED - o.sizes[1..].iter().filter(|&&s| pixels(s) > cut).count();
            let mut kept = vec![GAME];
            for &s in &o.sizes[1..] {
                if pixels(s) > cut || (pixels(s) == cut && ties > 0) {
                    ties -= usize::from(pixels(s) == cut);
                    kept.push(s);
                }
            }
            o.sizes = kept;
        }
        let started = rounded(o.start.size);
        if valid(started) && !o.sizes.contains(&started) {
            o.custom = Some(started);
        }
        o
    }

    /// A line for the log: how many sizes, whose they are, and the shapes.
    #[must_use]
    pub fn summary(&self) -> String {
        let from = if self.start.forced_modes.is_some() { "HOS_DISPLAY_MODES" } else { "the screen's modes" };
        let own = if self.custom.is_some() { ", and one of the player's own" } else { "" };
        format!(
            "output: the Output resolution's sizes: {} ({from}, with the common sizes of their shapes, and the game's own){own}; shapes {}",
            self.sizes.len() + usize::from(self.custom.is_some()),
            shapes(&self.all()).join(", ")
        )
    }

    fn main(&self) -> Option<Size> {
        self.screens.main.or(self.screens.window)
    }

    /// The monitor the host widened the picture to ([`Output::widened`]), else the main one.
    fn widened_to(&self) -> Option<Size> {
        self.widened.or_else(|| self.main())
    }

    /// For a headset (the VR Headset row on as the run started) whose picture is not `HOS_ASPECT`'s, the monitor's shape
    /// where only a headset's picture takes it ([`only_a_headsets`]). A 16:9 size draws that shape there with the
    /// Aspect ratio at the monitor's shape (`wide_size::picture`'s headset), the game's 16:9 with it at the game's
    /// 16:9, as for a screen: the closed row asks [`Output::widened_picture`] with the row's value now. `None` otherwise.
    fn eye(&self) -> Option<Ratio> {
        let eye = self.widened_ratio();
        (self.start.headset && !self.start.aspect_set && !self.start.handheld && only_a_headsets(eye)).then_some(eye)
    }

    /// The picture `size` draws at a headset's `eye` ([`Output::eye`]), as the start makes it (host/hos_main.c): the
    /// game's own 2048x1152 from the 2560x1440 the host's output size is then (host/nn_applet.c hos_output_size), so
    /// 1296x1440 at 0.9, as host/rx_backend.c reports it.
    fn eye_picture(&self, eye: Ratio, size: Size) -> Option<Size> {
        let from = if size == GAME { (2560, 1440) } else { size };
        let (max, set) = self.budget();
        wide_size::picture(eye, from, max, set, true)
    }

    fn max_pixels(&self) -> u64 {
        self.start.max_pixels.unwrap_or(wide_size::WIDE_MAX_PX)
    }

    /// The widening budget as the start read it: its pixels, and whether `HOS_WIDE_MAX_PX` set it ([`monitor_size`]).
    #[must_use]
    pub fn budget(&self) -> (u64, bool) {
        (self.max_pixels(), self.start.max_pixels.is_some())
    }

    /// The picture a 16:9 Output resolution `size` draws with the Aspect ratio at the monitor's shape: the host's
    /// widening to the widened-to monitor ([`monitor_size`]: 2584x1080 from 1920x1080 on a 21:9 monitor); `None` where
    /// it draws itself (a size of its own shape, the game's own 2048x1152, a 16:9 monitor or one not known) or something
    /// else chooses the picture (the Handheld profile, which leaves the Output resolution; `HOS_ASPECT`'s shape).
    #[must_use]
    pub fn widened_picture(&self, size: Size) -> Option<Size> {
        if own_shape(size) || self.start.handheld || self.start.aspect_set {
            return None;
        }
        let (max, set) = self.budget();
        if let Some(eye) = self.eye() {
            // (a headset's: the eye's shape, the game's own size too: host/rx_backend.c hos_wide_reported)
            return self.eye_picture(eye, size).filter(|&to| to != size);
        }
        if size == GAME {
            return None;
        }
        monitor_size(size, self.widened_ratio(), max, set).filter(|&to| to != size)
    }

    fn all(&self) -> Vec<Size> {
        self.sizes.iter().copied().chain(self.custom).chain(self.extras.iter().copied()).collect()
    }

    /// A size chosen while running (previewed, or typed): one the list has not is the player's own from now on (the
    /// Custom entry), the one before kept for its shape. Its shape is offered from now on.
    pub fn chose(&mut self, size: Size) {
        let size = rounded(size);
        if valid(size) {
            self.current = Some(size);
        }
        if !valid(size) || self.sizes.contains(&size) {
            return;
        }
        if let Some(before) = self.custom.replace(size)
            && before != size
        {
            self.keep(before);
        }
        self.extras.retain(|&s| s != size);
    }

    /// A size whose shape is offered from now on.
    fn keep(&mut self, size: Size) {
        if valid(size) && !self.all().contains(&size) {
            self.extras.push(size);
        }
    }

    /// Whether `screens`' sizes are the ones last read.
    #[must_use]
    pub fn same_sizes(&self, window: Option<Size>, main: Option<Size>) -> bool {
        (self.screens.window, self.screens.main) == (window, main)
    }

    /// Whether the sizes were read once the game had a window.
    #[must_use]
    pub fn windowed(&self) -> bool {
        self.windowed
    }

    /// The window is there: the sizes read again, from its monitor. The sizes chosen since stay offered, the one chosen
    /// last too (listed before, it may be none of the new monitor's).
    pub fn relist(&mut self, screens: Screens) {
        let mut next = Output::new(std::mem::take(&mut self.start), screens);
        for &size in self.extras.iter().chain(&self.current) {
            next.keep(size);
        }
        if let Some(size) = self.custom {
            next.chose(size);
        }
        next.current = self.current.or(next.current);
        next.windowed = true;
        next.widened = self.widened.or(next.widened);
        next.moved = self.moved;
        *self = next;
    }

    /// The screens as they are now: the window moved to another monitor, or its size changed. Its sizes' shapes are
    /// offered from now on; the sizes listed stay as read.
    pub fn follow(&mut self, screens: Screens) {
        if screens == self.screens {
            return;
        }
        self.screens = screens;
        if self.start.forced_modes.is_some() {
            return;
        }
        let Some(window) = self.screens.window else { return };
        let mut modes = self.screens.modes.clone();
        add_screen(&mut modes, window, self.max_pixels());
        // (its shapes offered; Custom stays the player's own)
        for s in with_common(&offered(&modes)) {
            self.keep(s);
        }
    }

    /// The window's monitor's shape, when it is one offered.
    fn monitor_shape(&self, shapes: &[String]) -> Option<String> {
        let name = shape(self.screens.window.or(self.screens.main)?);
        shapes.contains(&name).then_some(name)
    }

    /// The shape of the monitor the host widened the picture to, when it is one offered.
    fn host_shape(&self, shapes: &[String]) -> Option<String> {
        let name = shape(self.widened_to()?);
        shapes.contains(&name).then_some(name)
    }

    /// The shape of the monitor the host widened the picture to ([`Output::widened`]), [`Ratio::NONE`] not known.
    #[must_use]
    pub fn widened_ratio(&self) -> Ratio {
        self.widened_to().map_or(Ratio::NONE, Ratio::of)
    }

    /// The Aspect ratio's shapes past its own two, its values 2 on: the shapes of the sizes ([`shapes`]), less the
    /// game's 16:9 (its value 0) and the widened-to monitor's (its value 1), narrowest first, as many as the
    /// capabilities hold after the monitor's. Choosing one moves the Output resolution to a size of it
    /// ([`Output::aspect_output`]): the picture is that size's own shape.
    /// Each is the shape of a size that draws one of its own ([`Output::pick_of`]): a size the monitor's choice draws
    /// is left out by the same test the move makes (a 7680x1080 triple screen's 5760x1080 is its 48:9, not a third
    /// shape), so a value picked is the value shown.
    /// None under the Handheld profile: it draws its own size whatever the Output resolution, the game's 16:9 or the
    /// monitor's shape, so a saved shape (`ultrawide=2` on, which the host reads as `!= 0`) shows as the monitor's
    /// ([`Output::aspect_value`] none: the line's, 1 at most, `settings::service`'s `options_value`).
    #[must_use]
    pub fn aspect_shapes(&self) -> Vec<String> {
        if self.start.handheld {
            return Vec::new();
        }
        let mut v: Vec<(String, f64)> = Vec::new();
        for s in self.all() {
            if let Pick::Shape(name) = self.pick_of(s)
                && !v.iter().any(|(n, _)| *n == name)
            {
                v.push((name, ratio(s)));
            }
        }
        v.sort_by(|a, b| a.1.total_cmp(&b.1));
        if v.len() > CAPS_LIST - 1 {
            // (more than the capabilities hold: the shapes of the size chosen, the start's and the player's own
            //  stay, so the Aspect ratio still shows the picture they draw; the widest others go)
            let keep: Vec<String> = [self.current, Some(self.start.size), self.custom]
                .into_iter()
                .flatten()
                .filter_map(|s| if let Pick::Shape(n) = self.pick_of(s) { Some(n) } else { None })
                .collect();
            v.sort_by_key(|(n, _)| !keep.contains(n));
            v.truncate(CAPS_LIST - 1);
            v.sort_by(|a, b| a.1.total_cmp(&b.1));
        }
        v.into_iter().map(|(n, _)| n).collect()
    }

    /// What an Output resolution of `size` draws, as the Aspect ratio names it: a 16:9 size (the game's own too) the
    /// game's 16:9, a size of the widened-to monitor's shape that shape, any other size its own shape.
    fn pick_of(&self, size: Size) -> Pick {
        let r = self.widened_ratio();
        if !own_shape(size) {
            Pick::Game
        } else if r.shaped() && same_shape(size, r) {
            Pick::Monitor
        } else {
            Pick::Shape(shape(size))
        }
    }

    /// The picture the Aspect ratio's `value` stands for: 0 the game's 16:9, 1 the monitor's shape (the game's 16:9 on
    /// a 16:9 monitor or one not known: one picture), 2 on a shape of [`Output::aspect_shapes`]; `None` past them.
    fn pick_value(&self, value: i64) -> Option<Pick> {
        match value {
            0 => Some(Pick::Game),
            1 => Some(if self.widened_ratio().shaped() { Pick::Monitor } else { Pick::Game }),
            v => self.aspect_shapes().get(usize::try_from(v.checked_sub(2)?).ok()?).cloned().map(Pick::Shape),
        }
    }

    /// The Aspect ratio's value an Output resolution of `size` shows: a size of a shape of its own (neither 16:9 nor
    /// the monitor's) its shape's, 2 on ([`Output::aspect_shapes`]); `None` for another size, and for every size under
    /// the Handheld profile, whose saved value shows (`ultrawide=`, 0 or 1).
    #[must_use]
    pub fn aspect_value(&self, size: Size) -> Option<i64> {
        let Pick::Shape(name) = self.pick_of(size) else { return None };
        let at = self.aspect_shapes().iter().position(|s| *s == name)?;
        i64::try_from(at).ok().map(|i| i + 2)
    }

    /// The 16:9 size a size stands for, the height the Aspect ratio keeps: a 16:9 size (the game's own too) itself; a
    /// size of the monitor's shape the listed 16:9 size that draws it, nearest it in pixels (1360x768 from 1832x768
    /// where 1368x768 is not listed; 3840x2160 from 5120x2144, a move's past the budget), else the 16:9 size at its
    /// height (6256x1760 to 3128x1760, which draws it again); a size of another shape the listed 16:9 size at its
    /// height (1920x1080 from 1440x1080), else the 16:9 width at it. Where the game takes no 16:9 size at that height
    /// (past its pixels: 5872x3304 from a 4:3 4400x3304), the largest listed 16:9 size under it; `None` when there is
    /// none, and the Aspect ratio moves nothing.
    fn game_twin(&self, size: Size) -> Option<Size> {
        if !own_shape(size) {
            return Some(size);
        }
        let at_height = Some((wide_size::width(size.1, Ratio::GAME), size.1)).filter(|&s| valid(s)).or_else(|| {
            self.all().into_iter().filter(|&s| !own_shape(s) && valid(s) && s.1 <= size.1).max_by_key(|&s| pixels(s))
        });
        if self.pick_of(size) == Pick::Monitor {
            let (r, (max, set)) = (self.widened_ratio(), self.budget());
            let listed = self
                .all()
                .into_iter()
                .filter(|&s| !own_shape(s) && valid(s) && monitor_size(s, r, max, set) == Some(size))
                .min_by_key(|&s| pixels(s).abs_diff(pixels(size)));
            return listed.or_else(|| game_size(size, r).filter(|&s| valid(s))).or(at_height);
        }
        self.all().into_iter().find(|&s| !own_shape(s) && valid(s) && s.1 == size.1).or(at_height)
    }

    /// A size of the shape `name` (one of [`Output::aspect_shapes`]) `h` high: the listed one (2560x1080 for 21:9 at
    /// 1080, 1440x1080 for 4:3), else that shape at `h` (`wide_size::wide_size`: whole multiples of 8, within the
    /// pixels the game draws, the shape of the listed size of it nearest in height) when it is still that shape by its
    /// name, else that listed size (a shape the rounding to 8 at `h` would make another).
    fn shape_size(&self, h: u32, name: &str) -> Option<Size> {
        let of_shape: Vec<Size> = self.all().into_iter().filter(|&s| valid(s) && shape(s) == name).collect();
        if let Some(&s) = of_shape.iter().find(|s| s.1 == h) {
            return Some(s);
        }
        let near = of_shape.iter().copied().min_by_key(|s| s.1.abs_diff(h))?;
        let at = wide_size::wide_size(h, Ratio::of(near).clamp(), wide_size::MOST_PX);
        Some(if valid(at) && shape(at) == name { at } else { near })
    }

    /// The Output resolution the Aspect ratio's `value` ([`Output::pick_value`]) moves `size` to, at the widened-to
    /// monitor's shape: `None` where there is none (that picture already, a value past the shapes, a size the game
    /// cannot draw). The game's 16:9: [`Output::game_twin`]. The monitor's shape: that twin widened to the picture
    /// the host draws for it ([`monitor_size`]). Another shape: a size of it at the twin's height
    /// ([`Output::shape_size`]: 4:3 from 1920x1080 or 2584x1080, 1440x1080). Either way a size comes back as it went:
    /// the player's last move ([`Output::keep_move`]) while the size is still where it went (3200x1800 back from
    /// 6256x1760 on a 32:9 monitor, which 3840x2160 draws too; 7680x2160 back from 3840x2160).
    #[must_use]
    pub fn aspect_output(&self, size: Size, value: i64) -> Option<Size> {
        let want = self.pick_value(value)?;
        if let Some((from, _)) =
            self.moved.filter(|&(from, to)| to == size && from != size && valid(from) && self.pick_of(from) == want)
        {
            return Some(from);
        }
        if self.pick_of(size) == want {
            return None;
        }
        let twin = self.game_twin(size)?;
        let (r, (max, set)) = (self.widened_ratio(), self.budget());
        let to = match want {
            Pick::Game => Some(twin),
            // (a headset's eye shape, narrower than 5:4: its 16:9 sizes draw it ([`Output::eye`]), so a 16:9 size stays
            // and a size of another shape moves to its 16:9 twin)
            Pick::Monitor if self.eye().is_some() => Some(twin),
            Pick::Monitor => monitor_size(twin, r, max, set),
            Pick::Shape(name) => self.shape_size(twin.1, &name),
        }?;
        (to != size && valid(to)).then_some(to)
    }

    /// The Aspect ratio's value for the picture `size` draws, where `value` names another shape and the Aspect ratio
    /// moves `size` to none ([`Output::aspect_output`] none: no size of that shape the game takes, 5872x3304 the 16:9
    /// one from a 4:3 4400x3304 with no listed 16:9 size under it): the game's 16:9 (0), the monitor's shape (1) or a
    /// shape of its own ([`Output::aspect_value`]). `None` when `value` names the picture `size` draws already.
    #[must_use]
    pub fn aspect_kept(&self, size: Size, value: i64) -> Option<i64> {
        let want = self.pick_value(value)?;
        // (a headset's eye: a 16:9 size draws the monitor's shape, none moved ([`Output::aspect_output`]), so the
        //  Aspect ratio stays as picked)
        if want == Pick::Monitor && self.eye().is_some() && !own_shape(size) {
            return None;
        }
        match self.pick_of(size) {
            has if has == want => None,
            Pick::Game => Some(0),
            Pick::Monitor => Some(1),
            Pick::Shape(_) => self.aspect_value(size),
        }
    }

    /// The player's Output resolution moved by the Aspect ratio from `from` to `to`, applied: the way back returns it
    /// ([`Output::aspect_output`]).
    pub fn keep_move(&mut self, from: Size, to: Size) {
        self.moved = Some((from, to));
    }

    /// The player chose the Output resolution: a move kept is no longer theirs.
    pub fn forget_move(&mut self) {
        self.moved = None;
    }

    /// The Aspect ratio an Output resolution of `size` draws: `Some(true)` the widened-to monitor's shape, `Some(false)`
    /// the game's 16:9 (a 16:9 size, the game's own); `None` for a third shape, on a 16:9 monitor or one not known.
    #[must_use]
    pub fn output_aspect(&self, size: Size) -> Option<bool> {
        let r = self.widened_ratio();
        if !r.shaped() {
            return None;
        }
        if !own_shape(size) {
            Some(false)
        } else if same_shape(size, r) {
            Some(true)
        } else {
            None
        }
    }

    /// Whether the Aspect ratio, with the Output resolution `size` and `ultrawide=` saved, is the widened-to monitor's
    /// shape (what the pipeline list's "Ultrawide on" says).
    #[must_use]
    pub fn follows_screen(&self, size: Size, ultrawide: bool) -> bool {
        self.follows(size, ultrawide, &shapes(&self.all()))
    }

    fn follows(&self, size: Size, ultrawide: bool, shapes: &[String]) -> bool {
        let host = self.host_shape(shapes);
        let monitor = self.monitor_shape(shapes);
        let named = |name: &str| {
            if shapes.iter().any(|s| s == name) { Some(name.to_owned()) } else { Some("16:9".to_owned()) }
        };
        let started = rounded(size);
        // (None: Monitor's shape, a value of its own where the monitor's is not known)
        let chosen = if valid(started) && own_shape(started) {
            named(&shape(started))
        } else if !ultrawide {
            named("16:9")
        } else {
            host.clone().or_else(|| monitor.clone())
        };
        let Some(chosen) = chosen else { return true };
        match host {
            Some(h) => chosen == h,
            None => monitor.is_some_and(|m| m == chosen),
        }
    }

    /// The picture a listed size makes, and whether it is the window's monitor's own size: a size of a shape of its own
    /// that shape, a 16:9 one itself (the Aspect ratio's monitor's shape is a size of its own, [`Output::aspect_output`]).
    fn picture(&self, size: Size) -> (Size, bool) {
        let mut out = size;
        if !self.start.handheld {
            // (a size of a shape of its own draws that shape: `wide_size::picture`, the host's start's. A 16:9 size
            // names itself, for a headset at an eye's shape too: what it draws follows the Aspect ratio, which the
            // closed row shows ([`Output::widened_picture`]), as for a screen's widening)
            let chosen = self.start.max_pixels.is_some();
            out = wide_size::picture(Ratio::NONE, out, self.max_pixels(), chosen, self.start.headset).unwrap_or(out);
        }
        let native =
            !self.start.handheld && self.screens.window.or(self.screens.main).is_some_and(|s| out == rounded(s));
        (out, native)
    }

    /// The sizes, the shapes and the default size into the capabilities.
    pub fn capabilities(&self, c: &mut LsCapabilities) {
        let shapes = shapes(&self.all());
        let side = |v: u32| u16::try_from(v).unwrap_or(u16::MAX);
        let mut n = 0;
        // (the last place the Custom entry's)
        let room = c.sizes.len().saturating_sub(1);
        for &size in self.sizes.iter().skip(1) {
            let Some(z) = c.sizes.get_mut(n).filter(|_| n < room) else { break };
            let (picture, native) = self.picture(size);
            *z = Default::default();
            (z.w, z.h) = (side(size.0), side(size.1));
            (z.picture_w, z.picture_h) = (side(picture.0), side(picture.1));
            z.native = u8::from(native);
            n += 1;
        }
        // (Custom: the player's own size, or none yet)
        if let Some(z) = c.sizes.get_mut(n) {
            *z = Default::default();
            if let Some(custom) = self.custom.filter(|s| !self.sizes.contains(s)) {
                (z.w, z.h) = (side(custom.0), side(custom.1));
                (z.picture_w, z.picture_h) = (z.w, z.h);
            }
            z.custom = 1;
            n += 1;
        }
        c.n_sizes = u16::try_from(n).unwrap_or(0);

        // (the Aspect ratio's values past its own Game's 16:9: first the shape of the monitor the host widened to,
        // `ultrawide=1`, the one other picture the host draws (the saved fullscreen monitor when Fullscreen is on, else
        // the main one, not the window's now; "" where it is not known or not offered, Monitor's shape), then the other
        // shapes of the sizes, 2 on, each a move of the Output resolution to a size of it (`Output::aspect_shapes`))
        let monitor = self.host_shape(&shapes).unwrap_or_default();
        for field in &mut c.aspects {
            field.fill(0);
        }
        let others = self.aspect_shapes();
        for (field, name) in c.aspects.iter_mut().zip(std::iter::once(&monitor).chain(&others)) {
            let at = name.len().min(field.len() - 1);
            field[..at].copy_from_slice(&name.as_bytes()[..at]);
        }
        c.n_aspects = u16::try_from(1 + others.len()).unwrap_or(1);
        c.aspect_monitors = 1;
        // (a new install's size, as the host started it: the default at the monitor's shape where the Aspect ratio
        // says so, the picture the host widened it to)
        let boot = default_size(self.main());
        // (a default of a shape of its own, a 16:10 main screen's 1280x800, draws itself: the host started it as it is)
        let boot = (self.start.ultrawide && !self.start.handheld && !self.start.aspect_set && !own_shape(boot))
            .then(|| self.aspect_output(boot, 1))
            .flatten()
            .unwrap_or(boot);
        (c.boot_output_w, c.boot_output_h) = boot;

        let mut h = std::collections::hash_map::DefaultHasher::new();
        (c.generation, c.aspects, c.aspect_monitors, c.boot_output_w, c.boot_output_h).hash(&mut h);
        for z in &c.sizes[..n] {
            (z.w, z.h, z.picture_w, z.picture_h, z.native, z.custom).hash(&mut h);
        }
        c.generation = h.finish();
    }
}

#[cfg(test)]
mod tests;
