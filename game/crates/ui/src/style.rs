//! Styles: typed definitions (a mod's `styles({...})`, the `["style", sid, def]` op), the theme's tokens, and the
//! resolver that turns a node's style ids and its state into one cached resolved style.
//!
//! A resolved style ([`Computed`]) is taffy's `Style`, parley's text properties and a small [`Visual`] of what is
//! painted: a definition's keys are those fields' own names (camelCase), so there is no layout or text model of our
//! own between a mod's style and the libraries that use it. The resolver merges three things only: the base
//! properties, the state variants that apply (hover, focus, press, selected, disabled, keys, in that order) and the theme's
//! tokens, and caches the result by (the node's style ids, its state bits). Direction is taffy's own (`direction`,
//! inherited as CSS's is): RTL runs a row from the right; the sides of `padding`, `margin`, `inset` and `border` are
//! taffy's physical ones.

use std::collections::HashMap;
use std::rc::Rc;
use std::sync::Arc;

use parley::{Alignment, FontStyle, FontWeight, LineHeight, TextWrapMode};
use serde_json::Value;
use taffy::prelude::*;
use taffy::style::Overflow;

use crate::anim::{self, Motion, Transitions};
use crate::caps;
use crate::ops::pick;
use crate::text::TextFont;

/// The states a style block can be for (`MKW_UI_STATE_*` as bits), in the order their blocks apply.
pub mod state {
    /// The pointer is over it.
    pub const HOVER: u8 = 1;
    /// It (or the Pressable it is inside) has the focus.
    pub const FOCUS: u8 = 2;
    /// It is held down.
    pub const PRESS: u8 = 4;
    /// It is the selected one (`selected`, a List's item, a Tab's title).
    pub const SELECTED: u8 = 8;
    /// It is disabled.
    pub const DISABLED: u8 = 16;
    /// The player is using the keys or the controller, not the pointer: a mode of the whole UI (a Choice shows its
    /// arrows, the focus its ring).
    pub const KEYS: u8 = 32;
    /// The blocks' names, by bit order.
    pub const NAMES: [&str; 6] = ["hover", "focus", "press", "selected", "disabled", "keys"];
}

/// A colour token of the theme.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum ColorToken {
    /// The text's own.
    Ink,
    /// Text that stands out.
    InkBright,
    /// Text that stays back.
    Muted,
    /// The accent.
    Accent,
    /// Text over the accent.
    AccentInk,
    /// A danger's red.
    Danger,
    /// A warning's amber.
    Warn,
    /// A good value's green.
    Good,
    /// A box over the game.
    Surface,
    /// A box over a surface.
    SurfaceRaised,
    /// A well inside a surface.
    SurfaceSunken,
    /// A box's edge.
    Border,
    /// The focus ring.
    Focus,
    /// The game behind a window, dimmed.
    Shade,
    /// A selected value's fill.
    Selected,
    /// A row under the pointer or with the focus: the accent, faint.
    Hover,
    /// A full screen's own ground (the start-up screen's).
    Backdrop,
    /// The soft light on it, at its centre.
    BackdropGlow,
    /// The Longshot wordmark's.
    Wordmark,
    /// A card over the live game (the Insert menu's, its help card): the theme's card colour at 90%.
    Card,
    /// The same at 70%, for a compact one.
    CardCompact,
    /// Soft ink: a tab's title, a Choice's chevrons, a key cap.
    Sand,
    /// The selected tab's fill.
    Tab,
    /// A tab's under the pointer.
    TabHover,
    /// What is chosen on a page (a row, a button, one of its tabs): a quiet fill, its mark in `Selected`.
    Active,
    /// Every other row of a striped list.
    RowAlt,
    /// A raised box's soft shadow (a card's, a list's).
    Shadow,
    /// Text on sand (a key cap's).
    SandInk,
}

impl ColorToken {
    const ALL: [(&'static str, ColorToken); 28] = [
        ("ink", ColorToken::Ink),
        ("inkBright", ColorToken::InkBright),
        ("muted", ColorToken::Muted),
        ("accent", ColorToken::Accent),
        ("accentInk", ColorToken::AccentInk),
        ("danger", ColorToken::Danger),
        ("warn", ColorToken::Warn),
        ("good", ColorToken::Good),
        ("surface", ColorToken::Surface),
        ("surfaceRaised", ColorToken::SurfaceRaised),
        ("surfaceSunken", ColorToken::SurfaceSunken),
        ("border", ColorToken::Border),
        ("focus", ColorToken::Focus),
        ("shade", ColorToken::Shade),
        ("selected", ColorToken::Selected),
        ("hover", ColorToken::Hover),
        ("backdrop", ColorToken::Backdrop),
        ("backdropGlow", ColorToken::BackdropGlow),
        ("wordmark", ColorToken::Wordmark),
        ("card", ColorToken::Card),
        ("cardCompact", ColorToken::CardCompact),
        ("sand", ColorToken::Sand),
        ("tab", ColorToken::Tab),
        ("tabHover", ColorToken::TabHover),
        ("active", ColorToken::Active),
        ("rowAlt", ColorToken::RowAlt),
        ("shadow", ColorToken::Shadow),
        ("sandInk", ColorToken::SandInk),
    ];

    /// By its name without the `$`.
    #[must_use]
    pub fn by_name(s: &str) -> Option<Self> {
        Self::ALL.iter().find(|(n, _)| *n == s).map(|(_, t)| *t)
    }

    pub(crate) fn index(self) -> usize {
        Self::ALL.iter().position(|(_, t)| *t == self).unwrap_or(0)
    }
}

/// A size token of the theme.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum SizeToken {
    /// Small text.
    TextSmall,
    /// The body's.
    TextBody,
    /// Large text.
    TextLarge,
    /// A title's.
    TextTitle,
    /// A step of the spacing scale, 0 to 8.
    Space(u8),
    /// A box's corners.
    Radius,
    /// A small control's (a checkbox's).
    RadiusSmall,
    /// A bar's ends, a badge's: round all the way, or the theme's small corners.
    RadiusPill,
    /// A card's over the live game.
    RadiusCard,
    /// A tab's.
    RadiusTab,
    /// A header tab's height.
    Tab,
    /// An input's row.
    Row,
    /// A control's icon (a chevron, a check).
    Icon,
}

impl SizeToken {
    /// By its name without the `$`.
    #[must_use]
    pub fn by_name(s: &str) -> Option<Self> {
        Some(match s {
            "text.small" => SizeToken::TextSmall,
            "text.body" => SizeToken::TextBody,
            "text.large" => SizeToken::TextLarge,
            "text.title" => SizeToken::TextTitle,
            "radius" => SizeToken::Radius,
            "radius.small" => SizeToken::RadiusSmall,
            "radius.pill" => SizeToken::RadiusPill,
            "radius.card" => SizeToken::RadiusCard,
            "radius.tab" => SizeToken::RadiusTab,
            "tab" => SizeToken::Tab,
            "row" => SizeToken::Row,
            "icon" => SizeToken::Icon,
            _ => {
                let n = s.strip_prefix("space.")?;
                let n: u8 = n.parse().ok()?;
                if n > 8 {
                    return None;
                }
                SizeToken::Space(n)
            }
        })
    }
}

/// A colour as a style or a draw command gives it.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Color {
    /// Linear light, premultiplied.
    Rgba([f32; 4]),
    /// The theme's.
    Token(ColorToken),
}

/// An sRGB byte as linear light.
#[must_use]
pub fn srgb_to_linear(b: u8) -> f32 {
    let c = f32::from(b) / 255.0;
    if c <= 0.040_45 { c / 12.92 } else { ((c + 0.055) / 1.055).powf(2.4) }
}

/// `#rrggbbaa` bytes (sRGB, straight alpha) as linear premultiplied.
#[must_use]
pub fn rgba8(r: u8, g: u8, b: u8, a: u8) -> [f32; 4] {
    let a = f32::from(a) / 255.0;
    [srgb_to_linear(r) * a, srgb_to_linear(g) * a, srgb_to_linear(b) * a, a]
}

/// A colour's text: `"#rrggbb"`, `"#rrggbbaa"` or `"$token"`.
pub fn parse_color(s: &str) -> Result<Color, String> {
    if s == "transparent" {
        return Ok(Color::Rgba([0.0; 4]));
    }
    if let Some(t) = s.strip_prefix('$') {
        return ColorToken::by_name(t)
            .map(Color::Token)
            .ok_or_else(|| format!("\"{s}\" is no colour token (\"$ink\", \"$accent\", \"$surface\" ...)"));
    }
    let hex =
        s.strip_prefix('#').filter(|h| (h.len() == 6 || h.len() == 8) && h.bytes().all(|b| b.is_ascii_hexdigit()));
    let Some(hex) = hex else {
        return Err(format!(
            "\"{s}\" is no colour: \"#rrggbb\", \"#rrggbbaa\", \"transparent\" or a token such as \"$accent\""
        ));
    };
    let byte = |i: usize| hex.get(i..i + 2).and_then(|p| u8::from_str_radix(p, 16).ok()).unwrap_or(0);
    let a = if hex.len() == 8 { byte(6) } else { 255 };
    Ok(Color::Rgba(rgba8(byte(0), byte(2), byte(4), a)))
}

/// A length as a style gives it: virtual px (of the 1920 x 1080 screen), a fraction of the parent's, `auto`, or a
/// size token.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub enum Length {
    /// Virtual px.
    Px(f32),
    /// A fraction (`"50%"` is 0.5).
    Percent(f32),
    /// The layout's own.
    #[default]
    Auto,
    /// The theme's.
    Token(SizeToken),
}

impl Length {
    /// Its px, a token's too (`Percent` and `Auto`: 0).
    #[must_use]
    pub fn px(self, theme: &Theme) -> f32 {
        match self {
            Length::Px(v) => v,
            Length::Token(t) => theme.size(t),
            _ => 0.0,
        }
    }

    fn with_auto<T: FromLength + FromPercent + TaffyAuto>(self, theme: &Theme) -> T {
        match self {
            Length::Px(v) => T::from_length(v),
            Length::Token(t) => T::from_length(theme.size(t)),
            Length::Percent(p) => T::from_percent(p),
            Length::Auto => T::AUTO,
        }
    }

    fn no_auto<T: FromLength + FromPercent>(self, theme: &Theme) -> T {
        match self {
            Length::Percent(p) => T::from_percent(p),
            l => T::from_length(l.px(theme)),
        }
    }
}

/// A box's shadow.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Shadow {
    /// Its offset, virtual px.
    pub x: f32,
    /// Likewise, down.
    pub y: f32,
    /// Its blur radius, virtual px (sigma is half of it).
    pub blur: f32,
    /// How much larger than the box.
    pub spread: f32,
    /// Its colour.
    pub color: Color,
}

/// A box's radial gradient: `color` at its centre fading to the box's background `radius` away.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Gradient {
    /// Its centre across, a fraction of the box's width.
    pub x: f32,
    /// And down, of its height.
    pub y: f32,
    /// How far it reaches, virtual px.
    pub radius: f32,
    /// Its colour at the centre.
    pub color: Color,
}

/// A grid's tracks.
#[derive(Debug, Clone, PartialEq)]
pub enum Tracks {
    /// So many equal ones (`1fr` each).
    Count(u16),
    /// Each its own.
    List(Arc<[Track]>),
}

/// One grid track.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Track {
    /// Virtual px.
    Px(f32),
    /// A share of the free room.
    Fr(f32),
    /// Its content's.
    Auto,
}

/// A grid line placement: a line's index, or a span.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Place {
    /// The grid's own.
    Auto,
    /// A line (1 the first; negative from the end).
    Line(i16),
    /// So many tracks.
    Span(u16),
}

/// A side of a rect property: `[left, right, top, bottom]` as taffy's `Rect` holds them; `None` keeps what was there.
pub type Sides = [Option<Length>; 4];

/// A style's definition: its base properties, and those of each state, in the order given.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct StyleDef {
    /// Always.
    pub base: Vec<Prop>,
    /// While the node is in that state ([`state::NAMES`]'s order).
    pub states: [Option<Vec<Prop>>; 6],
}

// ---- reading a definition ----

type R<T> = Result<T, String>;

#[allow(clippy::cast_possible_truncation)]
fn num(v: &Value, what: &str, lo: f64, hi: f64) -> R<f32> {
    match v.as_f64() {
        Some(n) if n.is_finite() && (lo..=hi).contains(&n) => Ok(n as f32),
        _ => Err(format!("{what} is a number from {lo} to {hi}")),
    }
}

/// A length: a number of virtual px, `"n%"`, `"auto"` (when `auto`) or `"$token"`.
pub fn length(v: &Value, what: &str, auto: bool) -> R<Length> {
    let bad = || {
        format!(
            "{what} is a number of virtual px (-{0} to {0}), \"n%\"{1} or a size token such as \"$space.2\"",
            caps::LENGTH,
            if auto { ", \"auto\"" } else { "" }
        )
    };
    match v {
        Value::Number(_) => num(v, what, -f64::from(caps::LENGTH), f64::from(caps::LENGTH)).map(Length::Px),
        Value::String(s) if auto && s == "auto" => Ok(Length::Auto),
        Value::String(s) if s.starts_with('$') => {
            s.strip_prefix('$').and_then(SizeToken::by_name).map(Length::Token).ok_or_else(bad)
        }
        Value::String(s) => {
            let p = s
                .strip_suffix('%')
                .and_then(|n| n.parse::<f32>().ok())
                .filter(|p| p.is_finite() && (0.0..=1000.0).contains(p));
            p.map(|p| Length::Percent(p / 100.0)).ok_or_else(bad)
        }
        _ => Err(bad()),
    }
}

fn color(v: &Value, what: &str) -> R<Color> {
    v.as_str()
        .ok_or_else(|| format!("{what} is a colour (\"#rrggbb\", \"#rrggbbaa\" or \"$accent\")"))
        .and_then(parse_color)
}

/// `{left, right, top, bottom}` (each optional) or one length for all four.
fn sides(v: &Value, what: &str, auto: bool) -> R<Sides> {
    match v {
        Value::Object(o) => {
            let mut out = [None; 4];
            for (k, x) in o {
                let i = ["left", "right", "top", "bottom"]
                    .iter()
                    .position(|n| n == k)
                    .ok_or_else(|| format!("{what} has no \"{k}\" (left, right, top, bottom)"))?;
                out[i] = Some(length(x, &format!("{what}.{k}"), auto)?);
            }
            Ok(out)
        }
        _ => Ok([Some(length(v, what, auto)?); 4]),
    }
}

/// A width and a height; `None` keeps what was there.
type Pair = (Option<Length>, Option<Length>);

/// `{width, height}` (each optional) or one length for both.
fn size(v: &Value, what: &str, auto: bool) -> R<Pair> {
    match v {
        Value::Object(o) => {
            let mut w = None;
            let mut h = None;
            for (k, x) in o {
                match k.as_str() {
                    "width" => w = Some(length(x, &format!("{what}.width"), auto)?),
                    "height" => h = Some(length(x, &format!("{what}.height"), auto)?),
                    _ => return Err(format!("{what} has no \"{k}\" (width, height)")),
                }
            }
            Ok((w, h))
        }
        _ => {
            let l = length(v, what, auto)?;
            Ok((Some(l), Some(l)))
        }
    }
}

// (the properties that are one of some words: each word and its value, in the order a refusal names them)
const DISPLAYS: [(&str, Display); 4] =
    [("flex", Display::Flex), ("grid", Display::Grid), ("block", Display::Block), ("none", Display::None)];
const ALIGN_ITEMS: [(&str, AlignItems); 7] = [
    ("start", AlignItems::START),
    ("end", AlignItems::END),
    ("flexStart", AlignItems::FLEX_START),
    ("flexEnd", AlignItems::FLEX_END),
    ("center", AlignItems::CENTER),
    ("baseline", AlignItems::BASELINE),
    ("stretch", AlignItems::STRETCH),
];
const ALIGN_CONTENT: [(&str, AlignContent); 9] = [
    ("start", AlignContent::START),
    ("end", AlignContent::END),
    ("flexStart", AlignContent::FLEX_START),
    ("flexEnd", AlignContent::FLEX_END),
    ("center", AlignContent::CENTER),
    ("stretch", AlignContent::STRETCH),
    ("spaceBetween", AlignContent::SPACE_BETWEEN),
    ("spaceAround", AlignContent::SPACE_AROUND),
    ("spaceEvenly", AlignContent::SPACE_EVENLY),
];
const OVERFLOWS: [(&str, Overflow); 4] = [
    ("visible", Overflow::Visible),
    ("clip", Overflow::Clip),
    ("hidden", Overflow::Hidden),
    ("scroll", Overflow::Scroll),
];
const FLEX_DIRECTIONS: [(&str, FlexDirection); 4] = [
    ("row", FlexDirection::Row),
    ("column", FlexDirection::Column),
    ("rowReverse", FlexDirection::RowReverse),
    ("columnReverse", FlexDirection::ColumnReverse),
];
const GRID_FLOWS: [(&str, GridAutoFlow); 4] = [
    ("row", GridAutoFlow::Row),
    ("column", GridAutoFlow::Column),
    ("rowDense", GridAutoFlow::RowDense),
    ("columnDense", GridAutoFlow::ColumnDense),
];
const TEXT_ALIGNS: [(&str, Alignment); 6] = [
    ("start", Alignment::Start),
    ("end", Alignment::End),
    ("left", Alignment::Left),
    ("right", Alignment::Right),
    ("center", Alignment::Center),
    ("justify", Alignment::Justify),
];

/// One overflow for both axes, or `{x, y}` (each optional).
fn overflow(v: &Value, what: &str) -> R<(Option<Overflow>, Option<Overflow>)> {
    match v {
        Value::Object(o) => {
            let ax = |a: &str| o.get(a).map(|x| pick(x, &format!("{what}.{a}"), &OVERFLOWS)).transpose();
            Ok((ax("x")?, ax("y")?))
        }
        _ => pick(v, what, &OVERFLOWS).map(|o| (Some(o), Some(o))),
    }
}

fn tracks(v: &Value, what: &str) -> R<Tracks> {
    if let Some(n) = v.as_u64() {
        return u16::try_from(n)
            .ok()
            .filter(|n| (1..=caps::GRID_TRACKS).contains(n))
            .map(Tracks::Count)
            .ok_or_else(|| format!("{what} is a count from 1 to {}, or an array of tracks", caps::GRID_TRACKS));
    }
    let Some(list) = v.as_array().filter(|l| !l.is_empty() && l.len() <= usize::from(caps::GRID_TRACKS)) else {
        return Err(format!(
            "{what} is a count, or an array of 1 to {} tracks (n, \"nfr\", \"auto\")",
            caps::GRID_TRACKS
        ));
    };
    let mut out = Vec::with_capacity(list.len());
    for (i, t) in list.iter().enumerate() {
        let at = format!("{what}[{i}]");
        out.push(match t {
            Value::Number(_) => Track::Px(num(t, &at, 0.0, f64::from(caps::LENGTH))?),
            Value::String(s) if s == "auto" => Track::Auto,
            Value::String(s) => {
                let fr = s
                    .strip_suffix("fr")
                    .and_then(|n| n.parse::<f32>().ok())
                    .filter(|f| f.is_finite() && (0.0..=1000.0).contains(f));
                Track::Fr(fr.ok_or_else(|| format!("{at} is a number of px, \"nfr\" or \"auto\""))?)
            }
            _ => return Err(format!("{at} is a number of px, \"nfr\" or \"auto\"")),
        });
    }
    Ok(Tracks::List(out.into()))
}

/// `{start, end}` lines, or `{span}`.
fn placement(v: &Value, what: &str) -> R<(Place, Place)> {
    let Some(o) = v.as_object() else { return Err(format!("{what} is {{start, end}} or {{span}}")) };
    let one = |k: &str| -> R<Place> {
        match o.get(k) {
            None => Ok(Place::Auto),
            Some(x) => {
                #[allow(clippy::cast_possible_truncation)]
                let n = num(x, &format!("{what}.{k}"), -64.0, 64.0)? as i16;
                Ok(Place::Line(n))
            }
        }
    };
    for k in o.keys() {
        if !["start", "end", "span"].contains(&k.as_str()) {
            return Err(format!("{what} has no \"{k}\" (start, end, span)"));
        }
    }
    if let Some(s) = o.get("span") {
        #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
        let n = num(s, &format!("{what}.span"), 1.0, f64::from(caps::GRID_TRACKS))? as u16;
        return Ok((one("start")?, Place::Span(n)));
    }
    Ok((one("start")?, one("end")?))
}

fn shadow(v: &Value, what: &str) -> R<Option<Shadow>> {
    if v.is_null() {
        return Ok(None);
    }
    let Some(o) = v.as_object() else {
        return Err(format!("{what} is {{x, y, blur, spread, color}} or null"));
    };
    for k in o.keys() {
        if !["x", "y", "blur", "spread", "color"].contains(&k.as_str()) {
            return Err(format!("{what} has no \"{k}\" (x, y, blur, spread, color)"));
        }
    }
    let n = |k: &str, lo: f64| o.get(k).map_or(Ok(0.0), |v| num(v, &format!("{what}.{k}"), lo, 512.0));
    Ok(Some(Shadow {
        x: n("x", -512.0)?,
        y: n("y", -512.0)?,
        blur: n("blur", 0.0)?,
        spread: n("spread", -512.0)?,
        color: o.get("color").map_or(Ok(Color::Token(ColorToken::Shade)), |c| color(c, &format!("{what}.color")))?,
    }))
}

fn gradient(v: &Value, what: &str) -> R<Option<Gradient>> {
    if v.is_null() {
        return Ok(None);
    }
    let Some(o) = v.as_object() else {
        return Err(format!("{what} is {{x, y, radius, color}} or null"));
    };
    for k in o.keys() {
        if !["x", "y", "radius", "color"].contains(&k.as_str()) {
            return Err(format!("{what} has no \"{k}\" (x, y, radius, color)"));
        }
    }
    let n = |k: &str, d: f32, lo: f64, hi: f64| o.get(k).map_or(Ok(d), |v| num(v, &format!("{what}.{k}"), lo, hi));
    let Some(c) = o.get("color") else { return Err(format!("{what} needs a \"color\"")) };
    Ok(Some(Gradient {
        x: n("x", 0.5, -4.0, 4.0)?,
        y: n("y", 0.5, -4.0, 4.0)?,
        radius: n("radius", 0.0, 0.0, 4096.0)?,
        color: color(c, &format!("{what}.color"))?,
    }))
}

/// A `fontSize`: px from [`caps::TEXT_PX_MIN`] to [`caps::TEXT_PX_MAX`], or a token.
fn font_size(v: &Value, what: &str) -> R<Length> {
    let l = length(v, what, false)?;
    if let Length::Px(px) = l
        && !(caps::TEXT_PX_MIN..=caps::TEXT_PX_MAX).contains(&px)
    {
        return Err(format!("fontSize is from {} to {} virtual px, or a token", caps::TEXT_PX_MIN, caps::TEXT_PX_MAX));
    }
    if matches!(l, Length::Percent(_)) {
        return Err("fontSize is virtual px or a token such as \"$text.body\"".into());
    }
    Ok(l)
}

/// `{topLeft, topRight, bottomRight, bottomLeft}` (each optional) or one length for all four.
fn corners(v: &Value, what: &str) -> R<[Option<Length>; 4]> {
    let Value::Object(o) = v else { return Ok([Some(length(v, what, false)?); 4]) };
    let mut r = [None; 4];
    for (key, x) in o {
        let i = ["topLeft", "topRight", "bottomRight", "bottomLeft"]
            .iter()
            .position(|n| n == key)
            .ok_or_else(|| format!("{what} has no \"{key}\" (topLeft, topRight, bottomRight, bottomLeft)"))?;
        r[i] = Some(length(x, &format!("{what}.{key}"), false)?);
    }
    Ok(r)
}

/// Each style property once: its key, its [`Prop`] and what that holds, how its value is read (`v`, the key `k`), and
/// how it goes into a [`Computed`] (`c`, under `theme`). It makes `Prop`, `property` and `Computed::apply`.
macro_rules! properties {
    (|$k:ident, $v:ident| |$c:ident, $theme:ident|
     $($name:literal => $var:ident($ty:ty) = $read:expr, |$x:pat_param| $apply:expr;)*) => {
        /// One property of a style, as read: the key's own field of taffy's `Style`, of parley's text properties, or
        /// of [`Visual`], with its value still holding tokens.
        #[allow(missing_docs)]
        #[derive(Debug, Clone, PartialEq)]
        pub enum Prop {
            $($var($ty),)*
        }

        /// One property read.
        fn property($k: &str, $v: &Value) -> R<Prop> {
            Ok(match $k {
                $($name => Prop::$var($read),)*
                _ => return Err(format!("a style has no property \"{}\"", $k)),
            })
        }

        impl Computed {
            fn apply(&mut self, p: &Prop, $theme: &Theme) {
                let $c = self;
                match p {
                    $(Prop::$var($x) => $apply,)*
                }
            }
        }
    };
}

properties! { |k, v| |c, theme|
    // (taffy::Style's)
    "display" => Display(Display) = pick(v, k, &DISPLAYS)?, |d| c.layout.display = *d;
    "boxSizing" => BoxSizing(BoxSizing) =
        pick(v, k, &[("borderBox", BoxSizing::BorderBox), ("contentBox", BoxSizing::ContentBox)])?,
        |b| c.layout.box_sizing = *b;
    "position" => Position(Position) =
        pick(v, k, &[("relative", Position::Relative), ("absolute", Position::Absolute)])?,
        |p| c.layout.position = *p;
    "direction" => Direction(taffy::style::Direction) =
        pick(v, k, &[("ltr", taffy::style::Direction::Ltr), ("rtl", taffy::style::Direction::Rtl)])?,
        |d| {
            c.layout.direction = *d;
            c.direction_set = true;
        };
    "overflow" => Overflow((Option<Overflow>, Option<Overflow>)) = overflow(v, k)?, |(x, y)| {
        if let Some(x) = x {
            c.layout.overflow.x = *x;
        }
        if let Some(y) = y {
            c.layout.overflow.y = *y;
        }
    };
    "inset" => Inset(Sides) = sides(v, k, true)?, |s| onto(&mut c.layout.inset, s, |l| l.with_auto(theme));
    "margin" => Margin(Sides) = sides(v, k, true)?, |s| onto(&mut c.layout.margin, s, |l| l.with_auto(theme));
    "padding" => Padding(Sides) = sides(v, k, false)?, |s| {
        onto(&mut c.layout.padding, s, |l| l.no_auto(theme));
        c.padding_set = true;
    };
    "border" => Border(Sides) = sides(v, k, false)?, |s| onto(&mut c.layout.border, s, |l| l.no_auto(theme));
    "size" => Size(Pair) = size(v, k, true)?, |s| onto2(&mut c.layout.size, s, |l| l.with_auto(theme));
    "minSize" => MinSize(Pair) = size(v, k, true)?, |s| onto2(&mut c.layout.min_size, s, |l| l.with_auto(theme));
    "maxSize" => MaxSize(Pair) = size(v, k, true)?, |s| onto2(&mut c.layout.max_size, s, |l| l.with_auto(theme));
    "aspectRatio" => AspectRatio(Option<f32>) = if v.is_null() { None } else { Some(num(v, k, 0.01, 100.0)?) },
        |a| c.layout.aspect_ratio = *a;
    "alignItems" => AlignItems(AlignItems) = pick(v, k, &ALIGN_ITEMS)?, |a| c.layout.align_items = *a;
    "alignSelf" => AlignSelf(Option<AlignItems>) =
        if *v == "auto" { None } else { Some(pick(v, k, &ALIGN_ITEMS)?) },
        |a| c.layout.align_self = *a;
    "justifyItems" => JustifyItems(AlignItems) = pick(v, k, &ALIGN_ITEMS)?, |a| c.layout.justify_items = *a;
    "justifySelf" => JustifySelf(Option<AlignItems>) =
        if *v == "auto" { None } else { Some(pick(v, k, &ALIGN_ITEMS)?) },
        |a| c.layout.justify_self = *a;
    "alignContent" => AlignContent(AlignContent) = pick(v, k, &ALIGN_CONTENT)?, |a| c.layout.align_content = *a;
    "justifyContent" => JustifyContent(AlignContent) = pick(v, k, &ALIGN_CONTENT)?,
        |a| c.layout.justify_content = *a;
    "gap" => Gap(Pair) = size(v, k, false)?, |g| onto2(&mut c.layout.gap, g, |l| l.no_auto(theme));
    "flexDirection" => FlexDirection(FlexDirection) = pick(v, k, &FLEX_DIRECTIONS)?, |d| {
        c.layout.flex_direction = *d;
        c.flex_direction_set = true;
    };
    "flexWrap" => FlexWrap(FlexWrap) =
        pick(v, k, &[("noWrap", FlexWrap::NoWrap), ("wrap", FlexWrap::Wrap), ("wrapReverse", FlexWrap::WrapReverse)])?,
        |w| c.layout.flex_wrap = *w;
    "flexBasis" => FlexBasis(Length) = length(v, k, true)?, |b| c.layout.flex_basis = b.with_auto(theme);
    "flexGrow" => FlexGrow(f32) = num(v, k, 0.0, 64.0)?, |g| c.layout.flex_grow = *g;
    "flexShrink" => FlexShrink(f32) = num(v, k, 0.0, 64.0)?, |g| c.layout.flex_shrink = *g;
    "gridTemplateRows" => GridTemplateRows(Tracks) = tracks(v, k)?, |t| c.layout.grid_template_rows = track_list(t);
    "gridTemplateColumns" => GridTemplateColumns(Tracks) = tracks(v, k)?,
        |t| c.layout.grid_template_columns = track_list(t);
    "gridAutoFlow" => GridAutoFlow(GridAutoFlow) = pick(v, k, &GRID_FLOWS)?, |f| c.layout.grid_auto_flow = *f;
    "gridRow" => GridRow((Place, Place)) = placement(v, k)?, |p| c.layout.grid_row = grid_line(*p);
    "gridColumn" => GridColumn((Place, Place)) = placement(v, k)?, |p| c.layout.grid_column = grid_line(*p);
    // (parley's)
    "color" => Color(Color) = color(v, k)?, |x| c.text.color = Some(theme.color(*x));
    "fontSize" => FontSize(Length) = font_size(v, k)?, |l| c.text.font_size = Some(l.px(theme));
    "fontWeight" => FontWeight(f32) = match v {
        Value::String(s) if s == "normal" => 400.0,
        Value::String(s) if s == "bold" => 700.0,
        _ => num(v, k, 100.0, 900.0).map_err(|_| "fontWeight is 100 to 900, \"normal\" or \"bold\"".to_string())?,
    }, |w| c.text.font_weight = Some(FontWeight::new(*w));
    "fontStyle" => FontStyle(FontStyle) =
        pick(v, k, &[("normal", FontStyle::Normal), ("italic", FontStyle::Italic)])?,
        |f| c.text.font_style = Some(*f);
    "lineHeight" => LineHeight(LineHeight) = match v {
        Value::Object(o) if o.len() == 1 && o.contains_key("px") => {
            LineHeight::Absolute(num(&o["px"], "lineHeight.px", 1.0, 512.0)?)
        }
        _ => LineHeight::FontSizeRelative(
            num(v, k, 0.5, 4.0).map_err(|_| "lineHeight is a multiple of the size (0.5 to 4) or {px}".to_string())?,
        ),
    }, |l| c.text.line_height = Some(*l);
    "letterSpacing" => LetterSpacing(f32) = num(v, k, -64.0, 64.0)?, |x| c.text.letter_spacing = Some(*x);
    "wordSpacing" => WordSpacing(f32) = num(v, k, -64.0, 64.0)?, |x| c.text.word_spacing = Some(*x);
    // (the digits all one width: the font's tabular figures, OpenType tnum)
    "fontVariantNumeric" => Tabular(bool) = pick(v, k, &[("normal", false), ("tabular", true)])?,
        |t| c.text.tabular = Some(*t);
    // (the fonts tried first: the UI's, the game's, or the engine's display face)
    "font" => Font(TextFont) =
        pick(v, k, &[("ui", TextFont::Ui), ("game", TextFont::Game), ("display", TextFont::Display)])?,
        |f| c.text.font = Some(*f);
    "textAlign" => TextAlign(Alignment) = pick(v, k, &TEXT_ALIGNS)?, |a| c.text.align = Some(*a);
    "textWrapMode" => TextWrapMode(TextWrapMode) =
        pick(v, k, &[("wrap", TextWrapMode::Wrap), ("noWrap", TextWrapMode::NoWrap)])?,
        |w| c.text.wrap = Some(*w);
    // ([`Visual`]'s)
    "background" => Background(Color) = color(v, k)?, |x| c.visual.background = theme.color(*x);
    "borderColor" => BorderColor(Color) = color(v, k)?, |x| c.visual.border_color = theme.color(*x);
    "borderRadius" => BorderRadius([Option<Length>; 4]) = corners(v, k)?, |r| {
        for (to, l) in c.visual.radius.iter_mut().zip(r) {
            if let Some(l) = l {
                *to = l.px(theme);
            }
        }
    };
    "boxShadow" => BoxShadow(Option<Shadow>) = shadow(v, k)?,
        |s| c.visual.shadow = s.map(|s| (s, theme.color(s.color)));
    "radialGradient" => RadialGradient(Option<Gradient>) = gradient(v, k)?,
        |g| c.visual.gradient = g.map(|g| (g, theme.color(g.color)));
    "opacity" => Opacity(f32) = num(v, k, 0.0, 1.0)?, |o| c.visual.opacity = *o;
    "accent" => Accent(Color) = color(v, k)?, |x| c.visual.accent = theme.color(*x);
    "translate" => Translate([f32; 2]) = anim::point(v, k)?, |t| c.visual.translate = *t;
    "scale" => Scale(f32) = num(v, k, 0.0, 16.0)?, |s| c.visual.scale = *s;
    "rotate" => Rotate(f32) = num(v, k, -360.0, 360.0)?, |d| c.visual.rotate = *d;
    // (animation's: [`crate::anim`])
    "transition" => Transition(Transitions) = anim::transitions(v, k)?,
        |t| c.transition.get_or_insert_with(Transitions::default).merge(t);
    "enter" => Enter(Motion) = anim::motion(v, k, false)?, |m| c.enter = Some(*m);
    "exit" => Exit(Motion) = anim::motion(v, k, true)?, |m| c.exit = Some(*m);
    "drift" => Drift(anim::Drift) = anim::drift(v, k)?, |d| c.drift = Some(*d);
}

/// A definition's base properties, and each state's block (hover, focus, press, selected, disabled, keys).
type Blocks = (Vec<Prop>, [Option<Vec<Prop>>; 6]);

fn block(v: &Value, what: &str, states: bool) -> R<Blocks> {
    let Some(o) = v.as_object() else {
        return Err(format!("{what} is an object of properties"));
    };
    if o.len() > caps::STYLE_PROPS {
        return Err(format!("{what} has more than {} properties", caps::STYLE_PROPS));
    }
    let mut base = Vec::with_capacity(o.len());
    let mut st: [Option<Vec<Prop>>; 6] = Default::default();
    for (k, x) in o {
        if x.is_null() && !["boxShadow", "radialGradient", "aspectRatio"].contains(&k.as_str()) {
            continue; // (null: the property not given)
        }
        if let Some(i) = state::NAMES.iter().position(|n| n == k) {
            if !states {
                return Err(format!("{what}: a state block ({k}) holds properties only, not another state"));
            }
            st[i] = Some(block(x, &format!("{what}.{k}"), false)?.0);
            continue;
        }
        base.push(property(k, x).map_err(|e| format!("{what}: {e}"))?);
    }
    Ok((base, st))
}

/// A definition read: a `["style", sid, def]` op's `def`.
pub fn parse_def(v: &Value) -> R<StyleDef> {
    let (base, states) = block(v, "the style", true)?;
    Ok(StyleDef { base, states })
}

// ---- the theme ----

// (the tokens' values: crate::theme)
pub use crate::theme::Theme;

// ---- resolving ----

/// What a style paints that is neither layout nor text: the box's fill, its border's colour (its widths are the
/// layout's `border`), its corners, its shadow, its opacity, and a widget's accent. Values made concrete.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct Visual {
    /// Linear, premultiplied (transparent: none).
    pub background: [f32; 4],
    /// Likewise.
    pub border_color: [f32; 4],
    /// Corners, virtual px: top-left, top-right, bottom-right, bottom-left.
    pub radius: [f32; 4],
    /// Its shadow and its colour.
    pub shadow: Option<(Shadow, [f32; 4])>,
    /// Its radial gradient and that one's centre colour (linear, premultiplied).
    pub gradient: Option<(Gradient, [f32; 4])>,
    /// 0 to 1: the node and what is under it.
    pub opacity: f32,
    /// A widget's fill, thumb, caret and selection.
    pub accent: [f32; 4],
    /// Its move as painted (and its children's), virtual px: no place in the layout.
    pub translate: [f32; 2],
    /// Its scale as painted (and its children's), about its middle (1 none).
    pub scale: f32,
    /// An Icon's turn about its middle, degrees clockwise.
    pub rotate: f32,
}

/// The text's properties a style gives (parley's), each `None` when it gives none: a Text inherits those from its
/// parent ([`Inherited::child`]).
#[allow(missing_docs)]
#[derive(Debug, Clone, PartialEq, Default)]
pub struct TextProps {
    pub color: Option<[f32; 4]>,
    pub font_size: Option<f32>,
    pub font_weight: Option<FontWeight>,
    pub font_style: Option<FontStyle>,
    pub line_height: Option<LineHeight>,
    pub letter_spacing: Option<f32>,
    pub word_spacing: Option<f32>,
    pub font: Option<crate::text::TextFont>,
    pub tabular: Option<bool>,
    pub align: Option<Alignment>,
    pub wrap: Option<TextWrapMode>,
}

/// A node's style resolved: taffy's `Style`, parley's text properties, and [`Visual`] (game/DESIGN.md, "Styles").
#[derive(Debug, Clone)]
pub struct Computed {
    /// The layout, as taffy takes it.
    pub layout: Style,
    /// The text's.
    pub text: TextProps,
    /// The paint's.
    pub visual: Visual,
    /// The style gives `direction` (else it is the parent's).
    pub direction_set: bool,
    /// The style gives `flexDirection` (else a Window's and a Scroll's children run down, a Box's across).
    pub flex_direction_set: bool,
    /// The style gives `padding`, 0 included (else a Window has its own, `WINDOW_PAD` each side).
    pub padding_set: bool,
    /// Its `transition`s, property by property.
    pub transition: Option<Transitions>,
    /// Its `enter`: played as it first shows.
    pub enter: Option<Motion>,
    /// Its `exit`: played as it goes (a HUD root's, a window's).
    pub exit: Option<Motion>,
    /// Its `drift`: a move at a constant speed, every present.
    pub drift: Option<anim::Drift>,
}

impl Default for Computed {
    fn default() -> Self {
        Self {
            layout: Style { position: Position::Relative, ..Style::default() },
            text: TextProps::default(),
            visual: Visual { opacity: 1.0, scale: 1.0, ..Visual::default() },
            direction_set: false,
            flex_direction_set: false,
            padding_set: false,
            transition: None,
            enter: None,
            exit: None,
            drift: None,
        }
    }
}

fn track_list(t: &Tracks) -> Vec<GridTemplateComponent<String>> {
    match t {
        Tracks::Count(n) => evenly_sized_tracks(*n),
        Tracks::List(l) => l
            .iter()
            .map(|t| match *t {
                Track::Px(v) => GridTemplateComponent::from_length(v),
                Track::Fr(f) => GridTemplateComponent::from_fr(f),
                Track::Auto => GridTemplateComponent::AUTO,
            })
            .collect(),
    }
}

fn grid_line(lines: (Place, Place)) -> taffy::geometry::Line<GridPlacement<String>> {
    let place = |p| match p {
        Place::Auto => GridPlacement::Auto,
        Place::Line(i) => line(i),
        Place::Span(n) => span(n),
    };
    taffy::geometry::Line { start: place(lines.0), end: place(lines.1) }
}

/// The sides `v` gives over `r`'s, each made a `T` by `f`.
fn onto<T>(r: &mut taffy::geometry::Rect<T>, v: &Sides, f: impl Fn(Length) -> T) {
    for (to, l) in [&mut r.left, &mut r.right, &mut r.top, &mut r.bottom].into_iter().zip(v) {
        if let Some(l) = l {
            *to = f(*l);
        }
    }
}

/// The width and height `v` gives over `s`'s, each made a `T` by `f`.
fn onto2<T>(s: &mut taffy::geometry::Size<T>, v: &Pair, f: impl Fn(Length) -> T) {
    if let Some(w) = v.0 {
        s.width = f(w);
    }
    if let Some(h) = v.1 {
        s.height = f(h);
    }
}

impl Computed {
    /// It animates (a transition or an enter).
    #[must_use]
    pub fn animates(&self) -> bool {
        self.transition.is_some() || self.enter.is_some() || self.drift.is_some()
    }

    /// It cuts what is under it (`overflow` other than visible).
    #[must_use]
    pub fn clips(&self) -> bool {
        self.layout.overflow.x != Overflow::Visible || self.layout.overflow.y != Overflow::Visible
    }
}

/// What a node inherits from its parent, made concrete.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Inherited {
    /// The text's colour.
    pub color: [f32; 4],
    /// Its size, virtual px.
    pub font_size: f32,
    /// Its weight.
    pub font_weight: f32,
    /// Italic.
    pub italic: bool,
    /// Its lines' height, a multiple of its size.
    pub line_height: f32,
    /// Between letters, virtual px.
    pub letter_spacing: f32,
    /// Between words, virtual px.
    pub word_spacing: f32,
    /// The fonts tried first.
    pub font: crate::text::TextFont,
    /// Its digits one width (tabular figures).
    pub tabular: bool,
    /// Its lines across.
    pub align: Alignment,
    /// It wraps.
    pub wrap: bool,
    /// The direction.
    pub direction: Direction,
}

impl Inherited {
    /// At a root: the theme's ink at the body's size, left to right.
    #[must_use]
    pub fn root(theme: &Theme) -> Self {
        Self {
            color: theme.color(Color::Token(ColorToken::Ink)),
            font_size: theme.size(SizeToken::TextBody),
            font_weight: 400.0,
            italic: false,
            line_height: 1.3,
            letter_spacing: 0.0,
            word_spacing: 0.0,
            font: crate::text::TextFont::Ui,
            tabular: false,
            align: Alignment::Start,
            wrap: true,
            direction: Direction::Ltr,
        }
    }

    /// A child's, with its own style's.
    #[must_use]
    pub fn child(&self, c: &Computed) -> Self {
        let t = &c.text;
        let font_size = t.font_size.unwrap_or(self.font_size);
        Self {
            color: t.color.unwrap_or(self.color),
            font_size,
            font_weight: t.font_weight.map_or(self.font_weight, FontWeight::value),
            italic: t.font_style.map_or(self.italic, |s| s != FontStyle::Normal),
            line_height: match t.line_height {
                Some(LineHeight::FontSizeRelative(m) | LineHeight::MetricsRelative(m)) => m,
                Some(LineHeight::Absolute(px)) if font_size > 0.0 => px / font_size,
                _ => self.line_height,
            },
            letter_spacing: t.letter_spacing.unwrap_or(self.letter_spacing),
            word_spacing: t.word_spacing.unwrap_or(self.word_spacing),
            font: t.font.unwrap_or(self.font),
            tabular: t.tabular.unwrap_or(self.tabular),
            align: t.align.unwrap_or(self.align),
            wrap: t.wrap.map_or(self.wrap, |w| w == TextWrapMode::Wrap),
            direction: if c.direction_set {
                if c.layout.direction.is_rtl() { Direction::Rtl } else { Direction::Ltr }
            } else {
                self.direction
            },
        }
    }
}

/// Which way the text and the inline axis run.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Direction {
    /// Left to right.
    #[default]
    Ltr,
    /// Right to left.
    Rtl,
}

/// What a resolved style is cached by: the style ids, the state bits, whether in the built-in theme.
type CacheKey = (Arc<[u32]>, u8, bool);

/// A mod's styles by id, and the cache of resolved ones by (its style ids, the state bits that matter).
#[derive(Debug, Default)]
pub struct Resolver {
    defs: HashMap<u32, Arc<StyleDef>>,
    /// By (the style ids, the state bits, whether in the built-in theme: generation 0, a `builtinTheme` Box's).
    cache: HashMap<CacheKey, Rc<Computed>>,
    theme_generation: u64,
    /// Resolutions done (not found in the cache), for the metrics.
    pub misses: u64,
}

impl Resolver {
    /// A style defined.
    pub fn define(&mut self, sid: u32, def: Arc<StyleDef>) {
        self.defs.insert(sid, def);
    }

    /// Whether style `sid` is defined.
    #[must_use]
    pub fn has(&self, sid: u32) -> bool {
        self.defs.contains_key(&sid)
    }

    /// A style let go, and the resolutions that named it.
    pub fn undefine(&mut self, sid: u32) {
        if self.defs.remove(&sid).is_some() {
            self.cache.retain(|(ids, ..), _| !ids.contains(&sid));
        }
    }

    /// Every style and every resolution gone (a reset).
    pub fn clear(&mut self) {
        self.defs.clear();
        self.cache.clear();
    }

    /// Styles defined.
    #[must_use]
    pub fn len(&self) -> usize {
        self.defs.len()
    }

    /// None.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.defs.is_empty()
    }

    /// Whether any style has a block for state `bit` (one of [`state`]'s).
    #[must_use]
    pub fn uses(&self, bit: u8) -> bool {
        self.defs.values().any(|d| d.states.iter().enumerate().any(|(b, s)| s.is_some() && bit & (1 << b) != 0))
    }

    /// Whether `ids` say `display: "none"`, whatever the state (the last of them that says).
    #[must_use]
    pub fn gone(&self, ids: &[u32]) -> bool {
        let of = |id: &u32| self.defs.get(id).into_iter().flat_map(|d| d.base.iter());
        let mut display = ids.iter().flat_map(of).filter_map(|p| match p {
            Prop::Display(d) => Some(*d),
            _ => None,
        });
        display.next_back() == Some(Display::None)
    }

    /// `ids` in `state` under `theme`: the base properties of each in order, then each state's that applies (hover,
    /// focus, press, selected, disabled), the tokens made values; cached until the theme changes.
    pub fn resolve(&mut self, ids: &Arc<[u32]>, state: u8, theme: &Theme) -> Rc<Computed> {
        let builtin = theme.generation == 0;
        if !builtin && self.theme_generation != theme.generation {
            self.theme_generation = theme.generation;
            self.cache.clear();
        }
        // (only the states some block of these styles is for matter: a node hovered with no hover block shares the
        //  plain one)
        let used = ids.iter().filter_map(|i| self.defs.get(i)).fold(0u8, |m, d| {
            d.states.iter().enumerate().fold(m, |m, (b, s)| if s.is_some() { m | (1 << b) } else { m })
        });
        let state = state & used;
        if let Some(c) = self.cache.get(&(Arc::clone(ids), state, builtin)) {
            return Rc::clone(c);
        }
        self.misses += 1;
        let mut c = Computed::default();
        c.visual.accent = theme.color(Color::Token(ColorToken::Accent));
        for i in ids.iter() {
            if let Some(d) = self.defs.get(i) {
                for p in &d.base {
                    c.apply(p, theme);
                }
            }
        }
        for b in 0..state::NAMES.len() {
            if state & (1 << b) == 0 {
                continue;
            }
            for i in ids.iter() {
                if let Some(Some(s)) = self.defs.get(i).map(|d| &d.states[b]) {
                    for p in s {
                        c.apply(p, theme);
                    }
                }
            }
        }
        // (an Rc: taffy's Style is neither Send nor Sync, and the resolver and the layouts are the UI thread's alone)
        let c = Rc::new(c);
        if self.cache.len() >= caps::STYLE_CACHE {
            self.cache.clear();
        }
        self.cache.insert((Arc::clone(ids), state, builtin), Rc::clone(&c));
        c
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn colours_are_linear_and_premultiplied() {
        let Color::Rgba(c) = parse_color("#ffffff80").unwrap() else { panic!() };
        assert!((c[3] - 128.0 / 255.0).abs() < 1e-6);
        assert!((c[0] - c[3]).abs() < 1e-6);
        let Color::Rgba(g) = parse_color("#808080").unwrap() else { panic!() };
        assert!((g[0] - 0.2158).abs() < 1e-3);
        assert_eq!(parse_color("$accent"), Ok(Color::Token(ColorToken::Accent)));
        assert!(parse_color("$nope").is_err());
        assert!(parse_color("red").is_err());
        assert_eq!(parse_color("transparent"), Ok(Color::Rgba([0.0; 4])));
        assert_eq!(parse_color("$shadow"), Ok(Color::Token(ColorToken::Shadow)));
    }

    #[test]
    fn a_definitions_keys_are_taffys_parleys_and_the_visuals() {
        let d = parse_def(&json!({
            "padding": {"left": 8, "top": 4}, "size": {"width": "50%"}, "flexDirection": "row",
            "fontSize": "$text.title", "borderRadius": "$radius", "background": "$surface",
            "focus": { "background": "$accent" }, "disabled": { "opacity": 0.5 }
        }))
        .unwrap();
        assert_eq!(d.base.len(), 6);
        assert!(d.states[1].is_some() && d.states[4].is_some() && d.states[0].is_none());
        assert!(parse_def(&json!({ "focus": { "hover": {} } })).is_err());
        assert!(parse_def(&json!({ "colour": "#fff" })).unwrap_err().contains("no property \"colour\""));
        assert!(parse_def(&json!({ "fontSize": 200 })).is_err());
        assert!(parse_def(&json!({ "padding": {"start": 1} })).is_err());
    }

    #[test]
    fn the_resolver_merges_in_order_and_caches_by_the_states_that_matter() {
        let mut r = Resolver::default();
        r.define(
            1,
            Arc::new(parse_def(&json!({ "background": "#ff0000", "focus": { "background": "#00ff00" } })).unwrap()),
        );
        r.define(2, Arc::new(parse_def(&json!({ "border": 2, "padding": {"left": 6} })).unwrap()));
        let t = Theme::default();
        let ids: Arc<[u32]> = Arc::from([1, 2]);
        let plain = r.resolve(&ids, 0, &t);
        let hover = r.resolve(&ids, state::HOVER, &t);
        assert!(Rc::ptr_eq(&plain, &hover), "no hover block: the plain one");
        let focus = r.resolve(&ids, state::FOCUS, &t);
        assert_eq!(focus.visual.background, rgba8(0, 255, 0, 255));
        assert_eq!(plain.layout.border.left, LengthPercentage::length(2.0));
        assert_eq!(plain.layout.padding.left, LengthPercentage::length(6.0));
        assert_eq!(plain.layout.padding.top, LengthPercentage::length(0.0));
        assert_eq!(r.misses, 2);
        let again = r.resolve(&ids, 0, &Theme::by_number(1, 2));
        assert!(!Rc::ptr_eq(&plain, &again), "a new theme resolves again");
    }

    #[test]
    fn text_and_direction_are_inherited() {
        let t = Theme::default();
        let mut r = Resolver::default();
        r.define(1, Arc::new(parse_def(&json!({ "fontSize": "$text.title", "direction": "rtl" })).unwrap()));
        let c = r.resolve(&Arc::from([1]), 0, &t);
        let root = Inherited::root(&t);
        let k = root.child(&c);
        assert_eq!(k.font_size, 36.0);
        assert_eq!(k.direction, Direction::Rtl);
        assert_eq!(k.color, root.color);
        assert_eq!(k.child(&Computed::default()).direction, Direction::Rtl);
    }

    #[test]
    fn a_font_is_the_ui_s_or_the_game_s_and_is_inherited() {
        let t = Theme::default();
        let mut r = Resolver::default();
        r.define(1, Arc::new(parse_def(&json!({ "font": "game" })).unwrap()));
        r.define(2, Arc::new(parse_def(&json!({ "font": "ui" })).unwrap()));
        assert!(parse_def(&json!({ "font": "Comic Sans" })).is_err(), "a name of its own: not a font");
        let root = Inherited::root(&t);
        assert_eq!(root.font, crate::text::TextFont::Ui, "the UI's by default");
        let game = root.child(&r.resolve(&Arc::from([1]), 0, &t));
        assert_eq!(game.font, crate::text::TextFont::Game);
        assert_eq!(game.child(&Computed::default()).font, crate::text::TextFont::Game, "inherited");
        assert_eq!(game.child(&r.resolve(&Arc::from([2]), 0, &t)).font, crate::text::TextFont::Ui);
    }

    #[test]
    fn tabular_digits_are_a_style_s_and_inherited() {
        let t = Theme::default();
        let mut r = Resolver::default();
        r.define(1, Arc::new(parse_def(&json!({ "fontVariantNumeric": "tabular" })).unwrap()));
        assert!(parse_def(&json!({ "fontVariantNumeric": "oldstyle" })).is_err());
        let k = Inherited::root(&t).child(&r.resolve(&Arc::from([1]), 0, &t));
        assert!(k.tabular && k.child(&Computed::default()).tabular && !Inherited::root(&t).tabular);
    }
}
