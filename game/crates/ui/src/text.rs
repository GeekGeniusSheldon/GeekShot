//! Text: the fonts (parley's `FontContext` over a fontique collection of our own fonts, no system discovery), a
//! paragraph laid out ([`TextLayout`]: shaped by HarfRust, BiDi and line breaking by parley, at the target's own pixels),
//! painted into a draw list through the [`Atlas`], the editor of a `TextInput` ([`Editor`], over parley's
//! `PlainEditor`: the keys, the IME's composition, the caret and the selection), and the main thread's [`Measurer`].
//!
//! **Fonts.** Atkinson Hyperlegible Next (regular and bold, `third_party/fonts/atkinson-hyperlegible-next`, the
//! Launcher's body font) is built in and first, Libertinus Sans (regular and bold, `third_party/fonts/libertinus`) built
//! in after it for the letters it lacks. A font the host adds ([`Fonts::add`]: the game's menu font) joins the family
//! list after them, so a letter neither has is looked up in the next; a text whose style asks for [`TextFont::Game`]
//! has the host's fonts first instead (the game's menu fonts, the one nearest its weight first). The system's fonts for CJK, Arabic and Hebrew
//! ([`Fonts::add_system_fallbacks`], the paths `gpu/vk/vk_paint.cpp`'s `kScriptFonts` reads and a few more) are read
//! once, the first time a text needs them, and are fontique's fallbacks for their scripts only, tried after the family
//! list: for CJK every one found, the one of the text's language ([`Fonts::set_language`], the menu's) first.
//!
//! **Units.** A [`TextStyle`]'s size is virtual px; a layout is shaped at `size * scale` (the target's pixels a virtual
//! px), so its glyphs are rasterised at the size they are drawn, and its sizes are given back in virtual px.

use std::borrow::Cow;
use std::sync::Arc;

use parley::fontique::{Blob, Collection, CollectionOptions, FamilyId, Language, Script, SourceCache};
use parley::{
    Alignment, AlignmentOptions, BaseDirection, FontContext, FontFamily, FontFamilyName, FontFeatures, FontWeight,
    Layout, LayoutContext, LineHeight, OverflowWrap, PlainEditor, PositionedLayoutItem, StyleProperty, TextWrapMode,
};

use crate::atlas::Atlas;
use crate::draw::{DrawList, Quad, Texture, quad};

/// Atkinson Hyperlegible Next, regular: the body font.
const ATKINSON: &[u8] =
    include_bytes!("../../../../third_party/fonts/atkinson-hyperlegible-next/AtkinsonHyperlegibleNext-Regular.ttf");
/// Atkinson Hyperlegible Next, bold.
const ATKINSON_BOLD: &[u8] =
    include_bytes!("../../../../third_party/fonts/atkinson-hyperlegible-next/AtkinsonHyperlegibleNext-Bold.ttf");
/// The Longshot wordmark face, shared with the Builder's UI.
const LONGSHOT_DISPLAY: &[u8] = include_bytes!("../../../../builder/crates/ui/fonts/LongshotDisplay-Black.ttf");
/// Libertinus Sans, regular.
const LIBERTINUS: &[u8] = include_bytes!("../../../../third_party/fonts/libertinus/LibertinusSans-Regular.ttf");
/// Libertinus Sans, bold.
const LIBERTINUS_BOLD: &[u8] = include_bytes!("../../../../third_party/fonts/libertinus/LibertinusSans-Bold.ttf");

/// A CJK font's language: the shapes it gives a Han letter, and the scripts it is tried first for.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Cjk {
    ZhHans,
    ZhHant,
    Ja,
    Ko,
    /// One font for them all (Linux's).
    All,
}

/// The system's CJK fonts: Windows' one for each language, then Linux's one for them all (its usual places: Debian
/// and Ubuntu, Arch, Fedora), each read from the first usable file. All that are available are read: a letter the first
/// lacks is looked up in the next (#3075: Windows' Japanese Yu Gothic, alone, lacked Simplified Chinese letters and
/// every Hangul one).
const CJK_FONTS: &[(Cjk, &[&str])] = &[
    (Cjk::ZhHans, &["%WINDIR%\\Fonts\\msyh.ttc"]),
    (Cjk::ZhHant, &["%WINDIR%\\Fonts\\msjh.ttc"]),
    (Cjk::Ja, &["%WINDIR%\\Fonts\\YuGothM.ttc"]),
    (Cjk::Ko, &["%WINDIR%\\Fonts\\malgun.ttf"]),
    (
        Cjk::All,
        &[
            "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
            "/usr/share/fonts/adobe-source-han-sans/SourceHanSans.ttc",
        ],
    ),
];

/// Scripts by their ISO 15924 codes.
type Scripts = &'static [[u8; 4]];

/// The CJK fallbacks: the scripts, in a locale (none: the scripts' default; fontique's for Han is zh-CN), and the
/// language whose font is tried first. The text's locale is the menu's language ([`Fonts::set_language`]).
const CJK_FALLBACKS: &[(Scripts, Option<&str>, Cjk)] = &[
    (&[*b"Hani"], None, Cjk::ZhHans),
    (&[*b"Hani"], Some("zh-TW"), Cjk::ZhHant),
    (&[*b"Hani"], Some("ja"), Cjk::Ja),
    (&[*b"Hani"], Some("ko"), Cjk::Ko),
    (&[*b"Hira", *b"Kana"], None, Cjk::Ja),
    (&[*b"Hang"], None, Cjk::Ko),
    (&[*b"Bopo"], None, Cjk::ZhHant),
];

/// The system's fonts for the other scripts Libertinus lacks: each script's first usable file is read (Windows' own
/// folder first, then Linux's usual places: Debian and Ubuntu, Arch, Fedora).
const SYSTEM_FONTS: &[(&[[u8; 4]], &[&str])] = &[
    (
        &[*b"Arab"],
        &[
            "%WINDIR%\\Fonts\\segoeui.ttf",
            "/usr/share/fonts/truetype/noto/NotoSansArabic-Regular.ttf",
            "/usr/share/fonts/noto/NotoSansArabic-Regular.ttf",
            "/usr/share/fonts/google-noto/NotoSansArabic-Regular.ttf",
            "/usr/share/fonts/google-noto-vf/NotoSansArabic[wght].ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
            "/usr/share/fonts/TTF/DejaVuSans.ttf",
            "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        ],
    ),
    (
        &[*b"Hebr"],
        &[
            "%WINDIR%\\Fonts\\segoeui.ttf",
            "/usr/share/fonts/truetype/noto/NotoSansHebrew-Regular.ttf",
            "/usr/share/fonts/noto/NotoSansHebrew-Regular.ttf",
            "/usr/share/fonts/google-noto/NotoSansHebrew-Regular.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
            "/usr/share/fonts/TTF/DejaVuSans.ttf",
            "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        ],
    ),
];

/// The fallbacks for some scripts: in `locale` (none: the scripts' default), the system's font `files` in the order
/// they are tried.
#[derive(Debug, Clone, PartialEq, Eq)]
struct Fallback {
    scripts: Scripts,
    locale: Option<&'static str>,
    files: Vec<&'static str>,
}

/// The fallbacks the system's fonts give, `usable` saying which paths supply font families: for CJK
/// ([`CJK_FALLBACKS`]) every usable CJK font, the language's first; for the other scripts the first usable file.
fn fallback_plan(mut usable: impl FnMut(&'static str) -> bool) -> Vec<Fallback> {
    let found: Vec<(Cjk, &'static str)> = CJK_FONTS
        .iter()
        .filter_map(|(lang, paths)| paths.iter().copied().find(|p| usable(p)).map(|p| (*lang, p)))
        .collect();
    let mut plan = Vec::new();
    if !found.is_empty() {
        for (scripts, locale, first) in CJK_FALLBACKS {
            let (mine, others): (Vec<&(Cjk, &'static str)>, Vec<_>) = found.iter().partition(|(lang, _)| lang == first);
            let files = mine.into_iter().chain(others).map(|&(_, p)| p).collect();
            plan.push(Fallback { scripts, locale: *locale, files });
        }
    }
    plan.extend(SYSTEM_FONTS.iter().filter_map(|(scripts, paths)| {
        let first = paths.iter().copied().find(|p| usable(p))?;
        Some(Fallback { scripts, locale: None, files: vec![first] })
    }));
    plan
}

/// A system font's file by its path in [`CJK_FONTS`] or [`SYSTEM_FONTS`], read once for the process: the UI thread's
/// fonts and the main thread's [`Measurer`] share its bytes (the CJK ones are 13 to 21 MB each on Windows).
fn system_file(path: &str) -> Option<Blob<u8>> {
    static READ: std::sync::Mutex<Vec<(String, Option<Blob<u8>>)>> = std::sync::Mutex::new(Vec::new());
    let mut read = READ.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    if let Some((_, blob)) = read.iter().find(|(p, _)| p == path) {
        return blob.clone();
    }
    let blob = expand(path).and_then(|p| std::fs::read(p).ok()).map(|b| Blob::new(Arc::new(b)));
    read.push((path.to_owned(), blob.clone()));
    blob
}

/// A path of [`SYSTEM_FONTS`] for this system: `%WINDIR%` expanded on Windows, none of those elsewhere.
fn expand(path: &str) -> Option<String> {
    match path.strip_prefix("%WINDIR%") {
        Some(rest) if cfg!(windows) => {
            let w = std::env::var("WINDIR").unwrap_or_else(|_| "C:\\Windows".into());
            Some(format!("{w}{rest}"))
        }
        Some(_) => None,
        None if cfg!(windows) => None,
        None => Some(path.to_owned()),
    }
}

/// Whether `text` has a letter of a script only the system's fonts have (CJK, Arabic, Hebrew).
fn needs_system(text: &str) -> bool {
    text.chars().any(|c| {
        matches!(u32::from(c),
            0x0590..=0x05FF | 0x0600..=0x06FF | 0x0750..=0x077F | 0x08A0..=0x08FF | 0xFB1D..=0xFDFF | 0xFE70..=0xFEFF
            | 0x1100..=0x11FF | 0x2E80..=0x9FFF | 0xA960..=0xA97F | 0xAC00..=0xD7FF | 0xF900..=0xFAFF
            | 0xFF00..=0xFFEF | 0x20000..=0x3FFFF)
    })
}

/// The fonts, and parley's contexts over them.
pub struct Fonts {
    fcx: FontContext,
    lcx: LayoutContext<()>,
    /// The families in the order they are tried.
    families: Vec<String>,
    /// The family list every text is given.
    stack: FontFamily<'static>,
    /// The wordmark's first family, kept out of the ordinary UI's list. Outer `None` means registration is pending.
    display: Option<Option<String>>,
    /// The host's families ([`Fonts::add`]), as they came, with their fonts' weights: [`TextFont::Game`]'s.
    host: Vec<(String, Vec<f32>)>,
    /// How many of [`host_fonts`]' fonts were added ([`Fonts::sync_host`]).
    host_seen: usize,
    /// The system's fallbacks were read (or tried).
    system_read: bool,
    /// They may be read when a text needs them.
    system_auto: bool,
    /// The density of the root whose texts are laid out now: below 1, a text is kept readable ([`LEGIBLE_PX`]).
    density: f32,
    /// The language texts are in (the menu's), none unknown: which font draws a Han letter first.
    locale: Option<Language>,
}

/// The fonts the host gave ([`host_font`]), for every [`Fonts`] of the process: the UI thread's is given each by a
/// message, the main thread's [`Measurer`] reads them here ([`Fonts::sync_host`]).
static HOST_FONTS: std::sync::Mutex<Vec<Arc<Vec<u8>>>> = std::sync::Mutex::new(Vec::new());

/// A font the host gives (the game's menu font, `longshot-game`'s `game_ui_font`), kept for the [`Measurer`]s.
pub fn host_font(bytes: &[u8]) {
    HOST_FONTS.lock().unwrap_or_else(std::sync::PoisonError::into_inner).push(Arc::new(bytes.to_vec()));
}

/// The least size a root's density takes a text down to, pixels (a text smaller than it at density 1 stays as it is
/// there): its box wraps it, cuts it or scrolls instead.
pub const LEGIBLE_PX: f32 = 11.0;

impl std::fmt::Debug for Fonts {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Fonts").field("families", &self.families).finish_non_exhaustive()
    }
}

impl Default for Fonts {
    fn default() -> Self {
        Self::new()
    }
}

impl Fonts {
    /// Atkinson Hyperlegible Next, then Libertinus Sans, the system's fonts read when a text first needs them.
    #[must_use]
    pub fn new() -> Self {
        let collection = Collection::new(CollectionOptions { shared: false, system_fonts: false });
        let mut f = Self {
            fcx: FontContext { collection, source_cache: SourceCache::default() },
            lcx: LayoutContext::new(),
            families: Vec::new(),
            stack: FontFamily::List(Cow::Owned(Vec::new())),
            display: None,
            host: Vec::new(),
            host_seen: 0,
            system_read: false,
            system_auto: true,
            density: 1.0,
            locale: None,
        };
        f.register(Blob::new(Arc::new(ATKINSON)));
        f.register(Blob::new(Arc::new(ATKINSON_BOLD)));
        f.register(Blob::new(Arc::new(LIBERTINUS)));
        f.register(Blob::new(Arc::new(LIBERTINUS_BOLD)));
        f
    }

    /// Whether the system's fonts are read when a text first has a letter only they have (the default). Off, only
    /// [`Fonts::add_system_fallbacks`] reads them: the tests keep to the built-in font this way.
    pub fn set_system_auto(&mut self, on: bool) {
        self.system_auto = on;
    }

    /// The language texts are in from now on, a BCP 47 code (the menu's; one that does not parse: none): a Han letter
    /// is drawn by that language's font first. Whether it changed (texts laid out before are in the other's).
    pub fn set_language(&mut self, code: &str) -> bool {
        let locale = Language::parse(code).ok();
        let changed = locale != self.locale;
        self.locale = locale;
        changed
    }

    /// The density of the root whose texts are laid out next (1: as their styles say).
    pub fn set_density(&mut self, density: f32) {
        self.density = if density.is_finite() && density > 0.0 { density } else { 1.0 };
    }

    /// `size` (virtual px) as it is shaped at `scale`: no smaller than [`LEGIBLE_PX`] for the density's sake.
    fn legible(&self, size: f32, scale: f32) -> f32 {
        if self.density >= 1.0 { size } else { size.max((size / self.density).min(LEGIBLE_PX / scale)) }
    }

    /// The family names, in the order they are tried.
    #[must_use]
    pub fn families(&self) -> &[String] {
        &self.families
    }

    /// A font's bytes (a file: one font or a collection) registered, its families tried after those before, and
    /// first for a text in [`TextFont::Game`]. Its families' ids (none: no font in it).
    pub fn add(&mut self, bytes: Vec<u8>) -> Vec<FamilyId> {
        let ids = self.register(Blob::from(bytes));
        for &id in &ids {
            let Some(name) = self.fcx.collection.family_name(id).map(str::to_owned) else { continue };
            let weights: Vec<f32> = self
                .fcx
                .collection
                .family(id)
                .map(|f| f.fonts().iter().map(|x| x.weight().value()).collect())
                .unwrap_or_default();
            match self.host.iter_mut().find(|h| h.0 == name) {
                Some(h) => h.1.extend(weights),
                None => self.host.push((name, weights)),
            }
        }
        ids
    }

    /// The host's fonts ([`host_font`]) this has not added yet, added: the main thread's [`Measurer`] measures in the
    /// fonts the UI thread draws in.
    pub fn sync_host(&mut self) {
        let fonts: Vec<Arc<Vec<u8>>> = {
            let all = HOST_FONTS.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
            all.get(self.host_seen..).map(<[_]>::to_vec).unwrap_or_default()
        };
        for f in fonts {
            self.host_seen += 1;
            self.add(f.as_ref().clone());
        }
    }

    /// The family list of a text in `font` at `weight`. The game's families start with the one nearest the weight.
    fn stack_for(&mut self, font: TextFont, weight: f32) -> FontFamily<'static> {
        if font == TextFont::Display {
            if self.display.is_none() {
                let name = self
                    .register_fallback(Blob::new(Arc::new(LONGSHOT_DISPLAY)))
                    .first()
                    .and_then(|&id| self.fcx.collection.family_name(id).map(str::to_owned));
                self.display = Some(name);
            }
            return FontFamily::List(Cow::Owned(
                self.display
                    .iter()
                    .flatten()
                    .chain(&self.families)
                    .map(|name| FontFamilyName::Named(Cow::Owned(name.clone())))
                    .collect(),
            ));
        }
        if font == TextFont::Ui || self.host.is_empty() {
            return self.stack.clone();
        }
        let near = |w: &[f32]| w.iter().map(|x| (x - weight).abs()).fold(f32::INFINITY, f32::min);
        let mut host: Vec<&(String, Vec<f32>)> = self.host.iter().collect();
        host.sort_by(|a, b| near(&a.1).total_cmp(&near(&b.1))); // (stable: the host's order among equals)
        let mut names: Vec<FontFamilyName<'static>> =
            host.iter().map(|h| FontFamilyName::Named(Cow::Owned(h.0.clone()))).collect();
        names.extend(
            self.families
                .iter()
                .filter(|n| !self.host.iter().any(|h| &h.0 == *n))
                .map(|n| FontFamilyName::Named(Cow::Owned(n.clone()))),
        );
        FontFamily::List(Cow::Owned(names))
    }

    fn register(&mut self, blob: Blob<u8>) -> Vec<FamilyId> {
        let got = self.fcx.collection.register_fonts(blob, None);
        let mut ids = Vec::new();
        for (id, _) in got {
            if ids.contains(&id) {
                continue;
            }
            ids.push(id);
            if let Some(name) = self.fcx.collection.family_name(id).map(str::to_owned)
                && !self.families.contains(&name)
            {
                self.families.push(name);
            }
        }
        self.stack = FontFamily::List(Cow::Owned(
            self.families.iter().map(|n| FontFamilyName::Named(Cow::Owned(n.clone()))).collect(),
        ));
        ids
    }

    /// A font for the fallbacks alone: its families, not in the family list every text is given (that list is
    /// tried before any fallback, so a CJK font there would draw every language's Han letters, #3075).
    fn register_fallback(&mut self, blob: Blob<u8>) -> Vec<FamilyId> {
        let mut ids = Vec::new();
        for (id, _) in self.fcx.collection.register_fonts(blob, None) {
            if !ids.contains(&id) {
                ids.push(id);
            }
        }
        ids
    }

    /// The system's fonts for CJK, Arabic and Hebrew read (once: later calls do nothing) and set as their scripts'
    /// fallbacks. A script with no file found is left to the fonts there are (its letters
    /// drawn as the fonts' missing glyph).
    pub fn add_system_fallbacks(&mut self) {
        if self.system_read {
            return;
        }
        self.system_read = true;
        let there = |p: &str| expand(p).is_some_and(|p| std::path::Path::new(&p).is_file());
        self.fallbacks_from(&there, &system_file);
    }

    /// The system's fonts of [`fallback_plan`] (`there`: which paths can be read) read by `file` and set as their
    /// scripts' fallbacks: a file that can't be read or holds no font is passed over for its group's next one.
    fn fallbacks_from(&mut self, there: &dyn Fn(&str) -> bool, file: &dyn Fn(&str) -> Option<Blob<u8>>) {
        let mut read: Vec<(&str, Vec<FamilyId>)> = Vec::new();
        let plan = fallback_plan(|f| {
            if let Some((_, have)) = read.iter().find(|(q, _)| *q == f) {
                return !have.is_empty();
            }
            let got = if there(f) {
                file(f).map(|blob| self.register_fallback(blob)).unwrap_or_default()
            } else {
                Vec::new()
            };
            let usable = !got.is_empty();
            read.push((f, got));
            usable
        });
        for fb in plan {
            let mut ids = Vec::new();
            for f in &fb.files {
                if let Some((_, have)) = read.iter().find(|(q, _)| q == f) {
                    ids.extend(have.iter().copied());
                }
            }
            if ids.is_empty() {
                continue;
            }
            for s in fb.scripts {
                let script = Script::from_bytes(*s);
                match fb.locale {
                    None => self.fcx.collection.append_fallbacks(script, ids.iter().copied()),
                    Some(l) => self.fcx.collection.append_fallbacks((script, l), ids.iter().copied()),
                };
            }
        }
    }

    fn for_text(&mut self, text: &str) {
        if self.system_auto && !self.system_read && needs_system(text) {
            self.add_system_fallbacks();
        }
    }
}

/// A paragraph's lines across its box.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum TextAlign {
    /// The start (left in LTR, right in RTL).
    #[default]
    Start,
    /// The middle.
    Center,
    /// The end.
    End,
    /// Both edges (the last line at the start).
    Justify,
}

/// Which fonts a text is drawn in first (a style's `font`, a Canvas text's): the letters they lack from the rest, as
/// any text's.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum TextFont {
    /// The UI's own: Atkinson Hyperlegible Next, then Libertinus Sans, then the host's.
    #[default]
    Ui,
    /// The host's first ([`Fonts::add`]: the game's menu fonts, read from the player's own files), the one whose weight
    /// is nearest the text's first, then the UI's: the UI's alone when the host gave none.
    Game,
    /// The Longshot Display face first, for the engine's wordmark.
    Display,
}

/// How a text is laid out.
#[derive(Clone, Debug, PartialEq)]
pub struct TextStyle {
    /// Virtual px.
    pub size: f32,
    /// 100 to 900.
    pub weight: f32,
    /// A multiple of the size.
    pub line_height: f32,
    /// Its lines across its box.
    pub align: TextAlign,
    /// Lines wrap at the box's width; without, each line is one line, cut with an ellipsis where it passes it.
    pub wrap: bool,
    /// The paragraph's base direction is right to left.
    pub rtl: bool,
    /// At most this many lines, the last cut with an ellipsis.
    pub max_lines: Option<u32>,
    /// Italic (the font's, else synthesised).
    pub italic: bool,
    /// Between letters, virtual px.
    pub letter_spacing: f32,
    /// Between words, virtual px.
    pub word_spacing: f32,
    /// Which fonts first.
    pub font: TextFont,
    /// Its digits all one width: the font's tabular figures (OpenType `tnum`), where it has them.
    pub tabular: bool,
}

impl Default for TextStyle {
    fn default() -> Self {
        Self {
            size: 27.0,
            weight: 400.0,
            line_height: 1.3,
            align: TextAlign::Start,
            wrap: true,
            rtl: false,
            max_lines: None,
            italic: false,
            letter_spacing: 0.0,
            word_spacing: 0.0,
            font: TextFont::Ui,
            tabular: false,
        }
    }
}

/// The style's properties for parley.
fn props(fonts: &mut Fonts, style: &TextStyle) -> [StyleProperty<'static, ()>; 11] {
    let size = if style.size.is_finite() { style.size.clamp(1.0, 1024.0) } else { 27.0 };
    let weight = if style.weight.is_finite() { style.weight.clamp(1.0, 1000.0) } else { 400.0 };
    let lh = if style.line_height.is_finite() { style.line_height.clamp(0.1, 10.0) } else { 1.3 };
    [
        StyleProperty::FontFamily(fonts.stack_for(style.font, weight)),
        StyleProperty::FontSize(size),
        StyleProperty::FontWeight(FontWeight::new(weight)),
        StyleProperty::LineHeight(LineHeight::FontSizeRelative(lh)),
        StyleProperty::TextWrapMode(if style.wrap { TextWrapMode::Wrap } else { TextWrapMode::NoWrap }),
        StyleProperty::OverflowWrap(OverflowWrap::BreakWord),
        StyleProperty::FontStyle(if style.italic { parley::FontStyle::Italic } else { parley::FontStyle::Normal }),
        StyleProperty::LetterSpacing(if style.letter_spacing.is_finite() { style.letter_spacing } else { 0.0 }),
        StyleProperty::WordSpacing(if style.word_spacing.is_finite() { style.word_spacing } else { 0.0 }),
        StyleProperty::Locale(fonts.locale),
        StyleProperty::FontFeatures(if style.tabular { "\"tnum\" 1".into() } else { FontFeatures::empty() }),
    ]
}

fn alignment(a: TextAlign) -> Alignment {
    match a {
        TextAlign::Start => Alignment::Start,
        TextAlign::Center => Alignment::Center,
        TextAlign::End => Alignment::End,
        TextAlign::Justify => Alignment::Justify,
    }
}

/// `text` shaped with `style` at `scale`: parley's layout, not broken into lines yet.
fn shape(fonts: &mut Fonts, text: &str, style: &TextStyle, scale: f32) -> Layout<()> {
    fonts.for_text(text);
    let style = &TextStyle { size: fonts.legible(style.size, scale), ..style.clone() };
    let p = props(fonts, style);
    let Fonts { fcx, lcx, .. } = fonts;
    let mut b = lcx.ranged_builder(fcx, text, scale, true);
    for prop in p {
        b.push_default(prop);
    }
    b.set_base_direction(if style.rtl { BaseDirection::Rtl } else { BaseDirection::Ltr });
    let mut layout = b.build(text);
    layout.set_alignment(alignment(style.align), AlignmentOptions::default());
    layout
}

/// A paragraph laid out.
#[derive(Clone)]
pub struct TextLayout {
    layout: Layout<()>,
    /// The ellipsis, shaped as the text is.
    ellipsis: Layout<()>,
    style: TextStyle,
    scale: f32,
    /// The width it was last broken at (target px; `Some(None)`: no width), `None` never.
    broken: Option<Option<f32>>,
    /// The lines kept.
    kept: usize,
    /// Lines cut with an ellipsis: each its index and how much of it is kept from its start edge (target px).
    cuts: Vec<(usize, f32)>,
    /// Its size, target px.
    size: (f32, f32),
    /// Its min-content width, target px: its widest piece between two soft wrap opportunities (a word; a nowrap
    /// text's whole line), as CSS's min-content is: `overflow-wrap: break-word` breaks a word only in a box narrower
    /// than this, never to find this.
    min_content: f32,
}

impl std::fmt::Debug for TextLayout {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("TextLayout").field("size", &self.size).field("lines", &self.kept).finish_non_exhaustive()
    }
}

/// `text` laid out with `style`, shaped at `scale` target pixels a virtual px, not yet broken into lines
/// ([`TextLayout::break_lines`]; its [`TextLayout::size`] before that is the unbroken one).
pub fn layout(fonts: &mut Fonts, text: &str, style: &TextStyle, scale: f32) -> TextLayout {
    let scale = if scale.is_finite() && scale > 0.0 { scale } else { 1.0 };
    let layout = shape(fonts, text, style, scale);
    let mut ellipsis = shape(fonts, "\u{2026}", &TextStyle { max_lines: None, wrap: false, ..style.clone() }, scale);
    ellipsis.break_all_lines(None);
    if first_glyph(&ellipsis) == Some(0) {
        ellipsis = shape(fonts, "...", &TextStyle { max_lines: None, wrap: false, ..style.clone() }, scale);
        ellipsis.break_all_lines(None);
    }
    let mut t = TextLayout {
        layout,
        ellipsis,
        style: style.clone(),
        scale,
        broken: None,
        kept: 0,
        cuts: Vec::new(),
        size: (0.0, 0.0),
        min_content: 0.0,
    };
    t.min_content = t.layout.calculate_content_widths().min;
    t.break_lines(None);
    t
}

/// The id of a layout's first glyph (0: the font's missing glyph), `None` with none.
fn first_glyph(l: &Layout<()>) -> Option<u32> {
    let line = l.lines().next()?;
    for item in line.items() {
        if let PositionedLayoutItem::GlyphRun(g) = item
            && let Some(first) = g.glyphs().next()
        {
            return Some(first.id);
        }
    }
    None
}

/// How far past a width a line may run and still be whole (target px): half a pixel of rounding.
const SLACK: f32 = 0.5;

impl TextLayout {
    /// Its lines broken at `max_width` (virtual px; `None` or not finite: no width). The same width as last time
    /// does nothing.
    pub fn break_lines(&mut self, max_width: Option<f32>) {
        let w = max_width.filter(|w| w.is_finite() && *w >= 0.0).map(|w| w * self.scale);
        if self.broken == Some(w) {
            return;
        }
        self.broken = Some(w);
        // (a width taffy got from this text's own size can come back a rounding below it: the slack keeps such a
        // line whole, as `over` below does its ellipsis)
        self.layout.break_all_lines(if self.style.wrap { w.map(|w| w + SLACK) } else { None });
        let n = self.layout.len();
        let keep = self.style.max_lines.map_or(n, |m| n.min(usize::try_from(m.max(1)).unwrap_or(usize::MAX)));
        let ell = self.ellipsis.width();
        self.cuts.clear();
        let mut width: f32 = 0.0;
        for (i, line) in self.layout.lines().enumerate().take(keep) {
            let adv = line.metrics().advance - line.metrics().hanging_advance;
            let over = w.is_some_and(|w| adv > w + SLACK);
            let last_cut = i + 1 == keep && keep < n;
            if over || last_cut {
                let room = w.map_or(adv, |w| (w - ell).max(0.0));
                let limit = room.min(adv);
                self.cuts.push((i, limit));
                width = width.max(limit + ell);
            } else {
                width = width.max(adv);
            }
        }
        let height = if keep == 0 {
            self.layout.height()
        } else {
            self.layout.get(keep - 1).map_or(0.0, |l| l.metrics().block_max_coord)
        };
        self.kept = keep;
        self.size = (width, height);
    }

    /// Its min-content width, virtual px: the narrowest it lays out in without breaking a word (what a flex item's
    /// automatic minimum size and a min-content constraint read).
    #[must_use]
    pub fn min_content_width(&self) -> f32 {
        self.min_content / self.scale
    }

    /// Its size, virtual px.
    #[must_use]
    pub fn size(&self) -> (f32, f32) {
        (self.size.0 / self.scale, self.size.1 / self.scale)
    }

    /// Its first line's baseline from its top, virtual px.
    #[must_use]
    pub fn baseline(&self) -> f32 {
        self.layout.first_baseline().unwrap_or(0.0) / self.scale
    }

    /// The lines drawn.
    #[must_use]
    pub fn lines(&self) -> usize {
        self.kept
    }

    /// The scale it was shaped at.
    #[must_use]
    pub fn scale(&self) -> f32 {
        self.scale
    }

    /// The width its lines were aligned in (target px): the width it was broken at, else its longest line.
    fn align_width(&self) -> f32 {
        match self.broken {
            Some(Some(w)) if self.style.wrap => w,
            // (a line cut with an ellipsis is as wide as what is kept and the ellipsis, not its whole text: centred
            //  or at the end, it stays in its box)
            _ if !self.cuts.is_empty() => self.size.0,
            _ => self.layout.width(),
        }
    }

    /// How much of the extra room in a box `box_width` wide goes before its lines.
    fn align_shift(&self, box_width: f32) -> f32 {
        let rtl = self.layout.is_rtl();
        let k = match self.style.align {
            TextAlign::Start | TextAlign::Justify => {
                if rtl {
                    1.0
                } else {
                    0.0
                }
            }
            TextAlign::Center => 0.5,
            TextAlign::End => {
                if rtl {
                    0.0
                } else {
                    1.0
                }
            }
        };
        if box_width.is_finite() { (box_width - self.align_width()) * k } else { 0.0 }
    }
}

/// `layout` drawn with its top-left at `origin` (target px) in a box `box_width` wide (target px, for its alignment),
/// in `color` (linear, premultiplied), cut to `clip`: a quad a glyph, through the atlas.
pub fn paint(
    layout: &TextLayout,
    origin: [f32; 2],
    box_width: f32,
    color: [f32; 4],
    clip: u32,
    atlas: &mut Atlas,
    out: &mut DrawList,
) {
    let dx = layout.align_shift(box_width);
    paint_layout(
        &layout.layout,
        Some((&layout.ellipsis, layout.kept, &layout.cuts)),
        [origin[0] + dx, origin[1]],
        color,
        clip,
        atlas,
        out,
    );
}

/// A glyph of a run at `pen` (target px, on its baseline) into `out`.
#[allow(clippy::too_many_arguments)]
pub(crate) fn glyph_quad(
    atlas: &mut Atlas,
    out: &mut DrawList,
    font: &parley::FontData,
    coords: &[i16],
    bold: bool,
    size: f32,
    id: u32,
    pen: [f32; 2],
    color: [f32; 4],
    clip: u32,
) {
    if let Some((q, page)) = glyph_quad_of(atlas, font, coords, bold, size, id, pen, color, clip) {
        out.quad(q, page);
    }
}

/// [`glyph_quad`]'s quad and the page it samples, not drawn yet.
#[allow(clippy::too_many_arguments)]
pub(crate) fn glyph_quad_of(
    atlas: &mut Atlas,
    font: &parley::FontData,
    coords: &[i16],
    bold: bool,
    size: f32,
    id: u32,
    pen: [f32; 2],
    color: [f32; 4],
    clip: u32,
) -> Option<(Quad, Texture)> {
    let x0 = pen[0].floor();
    let g = atlas.glyph(font, coords, bold, id, size, pen[0] - x0)?;
    let x = x0 + g.offset[0];
    let y = pen[1].round() + g.offset[1];
    let q = Quad {
        rect: [x, y, x + g.size[0], y + g.size[1]],
        uv: g.uv,
        color: if g.colour { [color[3]; 4] } else { color },
        kind: if g.colour { quad::IMAGE } else { quad::MASK },
        clip,
        ..Quad::default()
    };
    Some((q, Texture::Page(g.page)))
}

/// What a layout cut to its lines draws instead: the ellipsis's layout, the lines kept, and each cut line's (index,
/// limit).
type Cut<'a> = (&'a Layout<()>, usize, &'a [(usize, f32)]);

/// Every glyph of `l`'s first `kept` lines (all with no cut list), the lines in `cuts` cut at their limit with the
/// ellipsis after.
fn paint_layout(
    l: &Layout<()>,
    cut: Option<Cut<'_>>,
    origin: [f32; 2],
    color: [f32; 4],
    clip: u32,
    atlas: &mut Atlas,
    out: &mut DrawList,
) {
    let rtl = l.is_rtl();
    let kept = cut.map_or(usize::MAX, |c| c.1);
    for (i, line) in l.lines().enumerate().take(kept) {
        let m = *line.metrics();
        let limit = cut.and_then(|c| c.2.iter().find(|(k, _)| *k == i).map(|(_, lim)| *lim));
        let start = if rtl { m.offset + m.advance } else { m.offset };
        let mut edge = start;
        for item in line.items() {
            let PositionedLayoutItem::GlyphRun(gr) = item else { continue };
            let run = gr.run();
            let font = run.font();
            let size = run.font_size();
            let bold = run.synthesis().embolden();
            let coords: Vec<i16> = run.normalized_coords().iter().map(|c| c.to_bits()).collect();
            for g in gr.positioned_glyphs() {
                if let Some(lim) = limit {
                    let keep = if rtl { g.x >= start - lim - 0.01 } else { g.x + g.advance <= start + lim + 0.01 };
                    if !keep {
                        continue;
                    }
                    edge = if rtl { edge.min(g.x) } else { edge.max(g.x + g.advance) };
                }
                let pen = [origin[0] + g.x, origin[1] + g.y];
                glyph_quad(atlas, out, font, &coords, bold, size, g.id, pen, color, clip);
            }
        }
        if let (Some(_), Some((ell, _, _))) = (limit, cut) {
            let x = if rtl { edge - ell.width() } else { edge };
            paint_ellipsis(ell, [origin[0] + x, origin[1] + m.baseline], color, clip, atlas, out);
        }
    }
}

/// The ellipsis's glyphs with its start at `at` (target px, on the baseline).
fn paint_ellipsis(ell: &Layout<()>, at: [f32; 2], color: [f32; 4], clip: u32, atlas: &mut Atlas, out: &mut DrawList) {
    let Some(line) = ell.lines().next() else { return };
    for item in line.items() {
        let PositionedLayoutItem::GlyphRun(gr) = item else { continue };
        let run = gr.run();
        let coords: Vec<i16> = run.normalized_coords().iter().map(|c| c.to_bits()).collect();
        let base = gr.baseline();
        for g in gr.positioned_glyphs() {
            let pen = [at[0] + g.x, at[1] + (g.y - base)];
            glyph_quad(
                atlas,
                out,
                run.font(),
                &coords,
                run.synthesis().embolden(),
                run.font_size(),
                g.id,
                pen,
                color,
                clip,
            );
        }
    }
}

/// A rect of a fill in `color` (target px: left, top, right, bottom).
fn fill_rect(out: &mut DrawList, r: [f32; 4], color: [f32; 4], clip: u32) {
    if r[2] > r[0] && r[3] > r[1] {
        out.quad(Quad { rect: r, color, kind: quad::SHAPE, clip, ..Quad::default() }, Texture::None);
    }
}

/// What a key did to an editor.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum EditOutcome {
    /// Not an editing key: nothing changed (the caller may use it: Up and Down move the focus in a field of one line).
    Ignored,
    /// The caret or the selection moved.
    Moved,
    /// The text changed.
    Changed,
    /// Enter in a field of one line: the text is sent.
    Submit,
}

/// A `TextInput`'s text being edited: parley's `PlainEditor` at `scale`, in virtual px outside.
pub struct Editor {
    editor: PlainEditor<()>,
    style: TextStyle,
    scale: f32,
    /// The text, the composition left out.
    text: String,
    max_length: Option<usize>,
    multiline: bool,
}

impl std::fmt::Debug for Editor {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Editor").field("text", &self.text).finish_non_exhaustive()
    }
}

impl Editor {
    /// An editor of `text` with `style` at `scale`, its caret at the end, one line (see [`Editor::set_multiline`]).
    pub fn new(fonts: &mut Fonts, text: &str, style: &TextStyle, scale: f32) -> Self {
        let scale = if scale.is_finite() && scale > 0.0 { scale } else { 1.0 };
        fonts.for_text(text);
        let style = &TextStyle { size: fonts.legible(style.size, scale), ..style.clone() };
        let mut editor = PlainEditor::new(style.size);
        editor.set_scale(scale);
        editor.set_quantize(true);
        editor.set_alignment(alignment(style.align));
        editor.set_base_direction(if style.rtl { BaseDirection::Rtl } else { BaseDirection::Ltr });
        {
            let set = editor.edit_styles();
            for p in props(fonts, &TextStyle { wrap: true, ..style.clone() }) {
                set.insert(p);
            }
        }
        editor.set_text(text);
        let mut e =
            Self { editor, style: style.clone(), scale, text: text.to_owned(), max_length: None, multiline: false };
        let Fonts { fcx, lcx, .. } = fonts;
        e.editor.driver(fcx, lcx).move_to_text_end();
        e
    }

    /// The text (an IME's composition being typed left out).
    #[must_use]
    pub fn text(&self) -> &str {
        &self.text
    }

    /// The selection's text (none while it is a caret, or composing).
    #[must_use]
    pub fn selected_text(&self) -> Option<&str> {
        if self.editor.is_composing() { None } else { self.editor.selected_text() }
    }

    /// Its style.
    #[must_use]
    pub fn style(&self) -> &TextStyle {
        &self.style
    }

    /// The text replaced (the caret kept where it can be; a composition ended).
    pub fn set_text(&mut self, fonts: &mut Fonts, text: &str) {
        fonts.for_text(text);
        self.editor.set_text(text);
        self.refresh(fonts);
    }

    /// The width its lines wrap at (virtual px; `None`: none).
    pub fn set_width(&mut self, fonts: &mut Fonts, width: Option<f32>) {
        let w = width.filter(|w| w.is_finite() && *w >= 0.0).map(|w| w * self.scale);
        self.editor.set_width(if self.multiline { w } else { None });
        self.refresh(fonts);
    }

    /// At most `bytes` of text (`None`: no limit), kept by what is typed.
    pub fn set_max_length(&mut self, bytes: Option<usize>) {
        self.max_length = bytes;
    }

    /// Enter makes a new line, Up and Down move between lines, and its lines wrap (else Enter submits).
    pub fn set_multiline(&mut self, on: bool) {
        self.multiline = on;
    }

    fn refresh(&mut self, fonts: &mut Fonts) {
        let Fonts { fcx, lcx, .. } = fonts;
        self.editor.refresh_layout(fcx, lcx);
        let s = self.editor.text();
        self.text = s.chars().collect();
    }

    /// A key (a Windows virtual-key code) with Shift and Ctrl as held.
    pub fn key(&mut self, fonts: &mut Fonts, vk: u16, shift: bool, ctrl: bool) -> EditOutcome {
        use crate::input::vk as k;
        let before = self.text.len();
        let before_text = (before <= 4096).then(|| self.text.clone());
        let sel_before = *self.editor.raw_selection();
        let multiline = self.multiline;
        let outcome = {
            let Fonts { fcx, lcx, .. } = &mut *fonts;
            let mut d = self.editor.driver(fcx, lcx);
            match vk {
                k::LEFT => {
                    match (shift, ctrl) {
                        (false, false) => d.move_left(),
                        (true, false) => d.select_left(),
                        (false, true) => d.move_word_left(),
                        (true, true) => d.select_word_left(),
                    }
                    EditOutcome::Moved
                }
                k::RIGHT => {
                    match (shift, ctrl) {
                        (false, false) => d.move_right(),
                        (true, false) => d.select_right(),
                        (false, true) => d.move_word_right(),
                        (true, true) => d.select_word_right(),
                    }
                    EditOutcome::Moved
                }
                k::HOME => {
                    match (shift, ctrl) {
                        (false, false) => d.move_to_line_start(),
                        (true, false) => d.select_to_line_start(),
                        (false, true) => d.move_to_text_start(),
                        (true, true) => d.select_to_text_start(),
                    }
                    EditOutcome::Moved
                }
                k::END => {
                    match (shift, ctrl) {
                        (false, false) => d.move_to_line_end(),
                        (true, false) => d.select_to_line_end(),
                        (false, true) => d.move_to_text_end(),
                        (true, true) => d.select_to_text_end(),
                    }
                    EditOutcome::Moved
                }
                k::UP if multiline => {
                    if shift {
                        d.select_up();
                    } else {
                        d.move_up();
                    }
                    EditOutcome::Moved
                }
                k::DOWN if multiline => {
                    if shift {
                        d.select_down();
                    } else {
                        d.move_down();
                    }
                    EditOutcome::Moved
                }
                k::BACK => {
                    if ctrl {
                        d.backdelete_word();
                    } else {
                        d.backdelete();
                    }
                    EditOutcome::Changed
                }
                k::DELETE => {
                    if ctrl {
                        d.delete_word();
                    } else {
                        d.delete();
                    }
                    EditOutcome::Changed
                }
                k::A if ctrl => {
                    d.select_all();
                    EditOutcome::Moved
                }
                k::RETURN if !multiline => EditOutcome::Submit,
                k::RETURN => EditOutcome::Changed,
                _ => EditOutcome::Ignored,
            }
        };
        if vk == k::RETURN && multiline {
            self.insert(fonts, "\n");
        } else {
            self.refresh(fonts);
        }
        match outcome {
            EditOutcome::Changed => {
                let same = self.text.len() == before && before_text.as_deref().is_some_and(|t| t == self.text);
                if same { EditOutcome::Moved } else { EditOutcome::Changed }
            }
            EditOutcome::Moved if *self.editor.raw_selection() == sel_before => EditOutcome::Ignored,
            o => o,
        }
    }

    /// Text typed at the caret (over the selection), a composition being typed ended first; cut to the room
    /// `max_length` leaves, and to one line unless it is multiline.
    pub fn insert(&mut self, fonts: &mut Fonts, s: &str) {
        let mut s: Cow<'_, str> = if self.multiline {
            Cow::Borrowed(s)
        } else {
            Cow::Owned(s.chars().filter(|c| *c != '\n' && *c != '\r').collect())
        };
        fonts.for_text(&s);
        {
            let Fonts { fcx, lcx, .. } = &mut *fonts;
            self.editor.driver(fcx, lcx).clear_compose();
        }
        if let Some(max) = self.max_length {
            let selected = self.editor.selected_text().map_or(0, str::len);
            let room = max.saturating_sub(self.editor.raw_text().len().saturating_sub(selected));
            if s.len() > room {
                let mut end = room;
                while end > 0 && !s.is_char_boundary(end) {
                    end -= 1;
                }
                s = Cow::Owned(s[..end].to_owned());
            }
        }
        if !s.is_empty() {
            let Fonts { fcx, lcx, .. } = &mut *fonts;
            self.editor.driver(fcx, lcx).insert_or_replace_selection(&s);
        }
        self.refresh(fonts);
    }

    /// The IME's composition now (`preedit`, its caret `caret` bytes into it; `None`: at its end), shown at the caret
    /// and not part of the text; an empty one ends it.
    pub fn set_compose(&mut self, fonts: &mut Fonts, preedit: &str, caret: Option<usize>) {
        if preedit.is_empty() {
            self.clear_compose(fonts);
            return;
        }
        fonts.for_text(preedit);
        let mut c = caret.unwrap_or(preedit.len()).min(preedit.len());
        while c > 0 && !preedit.is_char_boundary(c) {
            c -= 1;
        }
        {
            let Fonts { fcx, lcx, .. } = &mut *fonts;
            self.editor.driver(fcx, lcx).set_compose(preedit, Some((c, c)));
        }
        self.refresh(fonts);
    }

    /// The composition taken away (the IME gave up, or the field lost the focus).
    pub fn clear_compose(&mut self, fonts: &mut Fonts) {
        {
            let Fonts { fcx, lcx, .. } = &mut *fonts;
            self.editor.driver(fcx, lcx).clear_compose();
        }
        self.refresh(fonts);
    }

    /// A composition is being typed.
    #[must_use]
    pub fn is_composing(&self) -> bool {
        self.editor.is_composing()
    }

    /// A click at (`x`, `y`) in the field (virtual px from its top-left): the caret there, or the selection extended
    /// to there with Shift.
    pub fn click(&mut self, fonts: &mut Fonts, x: f32, y: f32, shift: bool) {
        let (x, y) = (x * self.scale, y * self.scale);
        {
            let Fonts { fcx, lcx, .. } = &mut *fonts;
            let mut d = self.editor.driver(fcx, lcx);
            if shift {
                d.shift_click_extension(x, y);
            } else {
                d.move_to_point(x, y);
            }
        }
        self.refresh(fonts);
    }

    /// The caret's box, virtual px from the field's top-left (left, top, right, bottom); zero when it is hidden.
    #[must_use]
    pub fn caret_rect(&self) -> [f32; 4] {
        let w = (1.5 * self.scale).max(1.0);
        self.editor.cursor_geometry(w).map_or([0.0; 4], |b| self.virt(b))
    }

    /// The selection's boxes, virtual px from the field's top-left.
    #[must_use]
    pub fn selection_rects(&self) -> Vec<[f32; 4]> {
        self.editor.selection_geometry().into_iter().map(|(b, _)| self.virt(b)).collect()
    }

    /// The text's size, virtual px.
    #[must_use]
    pub fn size(&self) -> (f32, f32) {
        self.editor.try_layout().map_or((0.0, 0.0), |l| (l.width() / self.scale, l.height() / self.scale))
    }

    #[allow(clippy::cast_possible_truncation)]
    fn virt(&self, b: parley::BoundingBox) -> [f32; 4] {
        let s = self.scale;
        [b.x0 as f32 / s, b.y0 as f32 / s, b.x1 as f32 / s, b.y1 as f32 / s]
    }

    /// The field drawn with its text box's top-left at `origin` in a box `box_width` wide (target px, for its
    /// alignment): the selection's boxes in `selection`, the text in `color`, and the caret in `caret` (`None`: not
    /// drawn, the blink's off half), all linear and premultiplied, cut to `clip`.
    #[allow(clippy::too_many_arguments)]
    pub fn paint(
        &self,
        origin: [f32; 2],
        box_width: f32,
        color: [f32; 4],
        caret: Option<[f32; 4]>,
        selection: [f32; 4],
        clip: u32,
        atlas: &mut Atlas,
        out: &mut DrawList,
    ) {
        let Some(l) = self.editor.try_layout() else { return };
        let s = self.scale;
        // (a field of one line has no width: its alignment is in the box)
        let k = match (self.style.align, l.is_rtl()) {
            (TextAlign::Center, _) => 0.5,
            (TextAlign::End, false) | (TextAlign::Start | TextAlign::Justify, true) => 1.0,
            _ => 0.0,
        };
        let dx = if self.multiline || !box_width.is_finite() { 0.0 } else { ((box_width - l.width()) * k).max(0.0) };
        let o = [origin[0] + dx, origin[1]];
        let at = |r: [f32; 4]| [o[0] + r[0] * s, o[1] + r[1] * s, o[0] + r[2] * s, o[1] + r[3] * s];
        for r in self.selection_rects() {
            fill_rect(out, at(r), selection, clip);
        }
        paint_layout(l, None, o, color, clip, atlas, out);
        if let Some(c) = caret {
            fill_rect(out, at(self.caret_rect()), c, clip);
        }
    }
}

/// The main thread's text measure (`native.measure`): fonts of its own, so the UI thread's are never shared.
#[derive(Debug, Default)]
pub struct Measurer {
    fonts: Fonts,
}

impl Measurer {
    /// A measurer with the built-in font.
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    /// Its fonts (to add the same ones as the UI thread's).
    pub fn fonts(&mut self) -> &mut Fonts {
        &mut self.fonts
    }

    /// `text`'s size with `style`, its lines broken at `max_width` (virtual px), as the UI thread lays it out at a
    /// scale of 1.
    pub fn measure(&mut self, text: &str, style: &TextStyle, max_width: Option<f32>) -> (f32, f32) {
        self.fonts.sync_host();
        let mut l = layout(&mut self.fonts, text, style, 1.0);
        l.break_lines(max_width);
        l.size()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use parley::fontique::FallbackKey;

    fn fonts() -> Fonts {
        let mut f = Fonts::new();
        f.set_system_auto(false);
        f
    }

    fn style() -> TextStyle {
        TextStyle { size: 20.0, ..TextStyle::default() }
    }

    #[test]
    fn atkinson_then_libertinus_are_built_in_and_a_layout_has_a_stable_size() {
        let mut f = fonts();
        assert_eq!(f.families(), ["Atkinson Hyperlegible Next", "Libertinus Sans"]);
        let a = layout(&mut f, "Hello, Hyrule", &style(), 1.0);
        let b = layout(&mut f, "Hello, Hyrule", &style(), 2.0);
        let (w, h) = a.size();
        assert!(w > 50.0 && w < 200.0, "{w}");
        assert!((h - 26.0).abs() < 2.0, "one line, 1.3 em: {h}");
        let (w2, h2) = b.size();
        assert!((w - w2).abs() < 2.0 && (h - h2).abs() < 1.0, "the same in virtual px at any scale");
        assert!(a.baseline() > 10.0 && a.baseline() < h);
    }

    /// A font the tests give as the host's (as the game's menu fonts are): Libertinus Serif Semibold, 600, not built in.
    const SERIF_600: &[u8] = include_bytes!("../../../../third_party/fonts/libertinus/LibertinusSerif-Semibold.ttf");

    #[test]
    fn the_game_font_is_the_host_s_first_the_one_nearest_the_weight_first() {
        let mut f = fonts();
        let bold = TextStyle { weight: 700.0, ..style() };
        let game = |s: &TextStyle| TextStyle { font: TextFont::Game, ..s.clone() };
        // (no host's font: the UI's)
        assert_eq!(run_families(&layout(&mut f, "Tune", &game(&bold), 1.0)).0, ["Atkinson Hyperlegible Next"]);
        f.add(SERIF_600.to_vec());
        assert_eq!(run_families(&layout(&mut f, "Tune", &bold, 1.0)).0, ["Atkinson Hyperlegible Next"], "the UI's");
        assert_eq!(
            run_families(&layout(&mut f, "Tune", &game(&bold), 1.0)).0,
            ["Libertinus Serif Semibold"],
            "the host's"
        );
        assert_eq!(
            run_families(&layout(&mut f, "Tune", &game(&style()), 1.0)).0,
            ["Libertinus Serif Semibold"],
            "any weight"
        );
        // (two of the host's: the one nearest the weight first, Libertinus Sans' 400 and 700 against the Serif's 600)
        f.add(LIBERTINUS.to_vec());
        let at =
            |f: &mut Fonts, w: f32| run_families(&layout(f, "Tune", &game(&TextStyle { weight: w, ..style() }), 1.0)).0;
        assert_eq!(at(&mut f, 400.0), ["Libertinus Sans"]);
        assert_eq!(at(&mut f, 600.0), ["Libertinus Serif Semibold"]);
        assert_eq!(at(&mut f, 700.0), ["Libertinus Sans"]);
        // (a letter the host's lack: from the UI's, as any text's; the rupee sign is Atkinson's alone)
        let (names, missing) = run_families(&layout(&mut f, "Tune \u{20b9}", &game(&bold), 1.0));
        assert!(!missing && names.contains(&"Atkinson Hyperlegible Next".to_string()), "{names:?}");
    }

    #[test]
    fn the_display_font_does_not_change_the_ui_font() {
        let mut f = fonts();
        assert!(f.display.is_none());
        assert_eq!(run_families(&layout(&mut f, "Longshot", &style(), 1.0)).0, ["Atkinson Hyperlegible Next"]);
        assert!(f.display.is_none(), "ordinary UI leaves the display face unregistered");
        let display = TextStyle { font: TextFont::Display, weight: 900.0, ..style() };
        let (families, missing) = run_families(&layout(&mut f, "Longshot", &display, 1.0));
        assert!(!missing);
        assert_eq!(families.len(), 1);
        assert!(families[0].starts_with("Longshot Display"), "{families:?}");
        assert_eq!(run_families(&layout(&mut f, "Longshot", &style(), 1.0)).0, ["Atkinson Hyperlegible Next"]);
    }

    #[test]
    fn tabular_digits_are_one_width() {
        let mut f = fonts();
        let bold = TextStyle { weight: 700.0, ..style() };
        let tab = TextStyle { tabular: true, ..bold.clone() };
        let w = |f: &mut Fonts, s: &TextStyle, t: &str| layout(f, t, s, 1.0).size().0;
        // (Atkinson's proportional "1" is two thirds of its "0"; its tabular ones are one width)
        assert!(w(&mut f, &bold, "1") < w(&mut f, &bold, "0") * 0.8);
        let widths: Vec<f32> = (0..10).map(|k| w(&mut f, &tab, &k.to_string())).collect();
        let (lo, hi) = widths.iter().fold((f32::MAX, 0.0f32), |(a, b), &x| (a.min(x), b.max(x)));
        assert!(hi - lo < 0.01, "{widths:?}");
        assert!((w(&mut f, &tab, "111") - w(&mut f, &tab, "888")).abs() < 0.01, "a number keeps its width");
    }

    #[test]
    fn a_measurer_measures_in_the_host_s_fonts_too() {
        let mut m = Measurer::new();
        m.fonts().set_system_auto(false);
        let game = TextStyle { font: TextFont::Game, weight: 600.0, ..style() };
        let before = m.measure("Hyrule Castle", &game, None);
        host_font(SERIF_600);
        let after = m.measure("Hyrule Castle", &game, None);
        assert!((before.0 - after.0).abs() > 1.0, "{before:?} {after:?}: measured in the host's font");
        assert_eq!(m.measure("Hyrule Castle", &game, None), after, "added once");
    }

    /// The family names of a layout's glyph runs, and whether any glyph is the missing glyph (id 0).
    fn run_families(l: &TextLayout) -> (Vec<String>, bool) {
        let (mut names, mut missing) = (Vec::new(), false);
        for line in l.layout.lines() {
            for item in line.items() {
                if let PositionedLayoutItem::GlyphRun(g) = item {
                    let font = g.run().font();
                    let name = skrifa::FontRef::from_index(font.data.data(), font.index)
                        .ok()
                        .and_then(|r| {
                            use skrifa::MetadataProvider as _;
                            r.localized_strings(skrifa::string::StringId::FAMILY_NAME).english_or_first()
                        })
                        .map(|s| s.chars().collect::<String>())
                        .unwrap_or_default();
                    if !names.contains(&name) {
                        names.push(name);
                    }
                    missing |= g.glyphs().any(|gl| gl.id == 0);
                }
            }
        }
        (names, missing)
    }

    #[test]
    fn atkinson_is_the_body_font_and_letters_it_lacks_fall_back() {
        let mut f = fonts();
        let (latin, missing) = run_families(&layout(&mut f, "Tune volume", &style(), 1.0));
        assert_eq!(latin, ["Atkinson Hyperlegible Next"]);
        assert!(!missing);
        let (bold, _) = run_families(&layout(&mut f, "Tune", &TextStyle { weight: 700.0, ..style() }, 1.0));
        assert_eq!(bold, ["Atkinson Hyperlegible Next"], "its own bold");
        // Cyrillic (the Russian strings): Atkinson has none, Libertinus has it
        let (cyr, missing) = run_families(&layout(&mut f, "Громкость", &style(), 1.0));
        assert_eq!(cyr, ["Libertinus Sans"]);
        assert!(!missing);
        // CJK: neither has it; the system's CJK font shapes it where the system has one
        f.add_system_fallbacks();
        let has_cjk = CJK_FONTS
            .iter()
            .flat_map(|(_, paths)| paths.iter().copied())
            .filter_map(expand)
            .any(|p| std::path::Path::new(&p).exists());
        let (cjk, missing) = run_families(&layout(&mut f, "音量", &style(), 1.0));
        if has_cjk {
            assert!(!missing, "CJK shaped by the system's font: {cjk:?}");
            assert!(!cjk.iter().any(|n| n == "Atkinson Hyperlegible Next" || n == "Libertinus Sans"), "{cjk:?}");
        }
    }

    /// The files tried first for `script` in `locale` (none: its default), by the plan.
    fn first(plan: &[Fallback], script: &[u8; 4], locale: Option<&str>) -> Option<&'static str> {
        plan.iter().find(|f| f.scripts.contains(script) && f.locale == locale).and_then(|f| f.files.first().copied())
    }

    #[test]
    fn each_cjk_script_and_language_is_drawn_by_its_own_windows_font_first_the_others_after_it() {
        // (#3075: Windows' Japanese Yu Gothic was the one font every CJK script had, read first and alone, so the
        //  Simplified Chinese menu's letters Yu Gothic lacks were boxes, and Korean's every letter)
        let plan = fallback_plan(|p| p.starts_with("%WINDIR%"));
        let windows = |name: &str| format!("%WINDIR%\\Fonts\\{name}");
        let is = |got: Option<&str>, name: &str| got.is_some_and(|g| g == windows(name));
        assert!(is(first(&plan, b"Hang", None), "malgun.ttf"), "Hangul: Malgun Gothic: {plan:#?}");
        assert!(is(first(&plan, b"Hira", None), "YuGothM.ttc"), "Kana: Yu Gothic: {plan:#?}");
        assert!(is(first(&plan, b"Hani", None), "msyh.ttc"), "Han, by default (zh-CN): Microsoft YaHei: {plan:#?}");
        assert!(is(first(&plan, b"Hani", Some("ja")), "YuGothM.ttc"), "Han in Japanese: {plan:#?}");
        assert!(is(first(&plan, b"Hani", Some("ko")), "malgun.ttf"), "Han in Korean: {plan:#?}");
        assert!(is(first(&plan, b"Hani", Some("zh-TW")), "msjh.ttc"), "Han in Traditional Chinese: {plan:#?}");
        // (a letter the first lacks is looked up in the others)
        for f in plan.iter().filter(|f| f.scripts.iter().any(|s| matches!(s, b"Hani" | b"Hira" | b"Hang"))) {
            for name in ["YuGothM.ttc", "msyh.ttc", "msjh.ttc", "malgun.ttf"] {
                assert!(f.files.iter().any(|g| *g == windows(name)), "{name} in {f:?}");
            }
        }
    }

    #[test]
    fn the_system_fonts_are_fallbacks_only_and_han_takes_its_language_s_first() {
        // (#3075: stand-ins for Windows' fonts, Atkinson for Microsoft YaHei and Libertinus Serif (not built in) for
        //  Yu Gothic: a font in every text's family list is tried before any fallback, whatever the text's language)
        const SERIF: &[u8] = include_bytes!("../../../../third_party/fonts/libertinus/LibertinusSerif-Semibold.ttf");
        let mut f = fonts();
        let before = f.families().to_vec();
        let there = |p: &str| p.ends_with("msyh.ttc") || p.ends_with("YuGothM.ttc");
        let file = |p: &str| {
            let bytes: &'static [u8] = match p {
                _ if p.ends_with("msyh.ttc") => ATKINSON,
                _ if p.ends_with("YuGothM.ttc") => SERIF,
                _ => return None,
            };
            Some(Blob::new(Arc::new(bytes)))
        };
        f.fallbacks_from(&there, &file);
        assert_eq!(f.families(), before, "the system's fonts are not in every text's family list");
        let mut first = |key: FallbackKey| {
            let id = f.fcx.collection.fallback_families(key).next();
            id.and_then(|id| f.fcx.collection.family_name(id).map(str::to_owned)).unwrap_or_default()
        };
        let (han, kana) = (Script::from_bytes(*b"Hani"), Script::from_bytes(*b"Hira"));
        assert_eq!(first(FallbackKey::new(han, None)), "Atkinson Hyperlegible Next", "Han: Microsoft YaHei's");
        assert!(first((han, "ja").into()).starts_with("Libertinus Serif"), "Han in Japanese: Yu Gothic's");
        assert!(first(FallbackKey::new(kana, None)).starts_with("Libertinus Serif"), "Kana: Yu Gothic's");
    }

    #[test]
    fn a_linux_cjk_font_serves_every_cjk_script_alone() {
        let noto = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc";
        let plan = fallback_plan(|p| p == noto);
        for script in [b"Hani", b"Hira", b"Hang"] {
            assert_eq!(first(&plan, script, None), Some(noto), "{script:?}: {plan:#?}");
        }
        // (in every language: the one file, read once)
        let cjk = plan.iter().filter(|f| f.scripts.iter().any(|s| matches!(s, b"Hani" | b"Hira" | b"Hang")));
        assert!(cjk.clone().count() > 0 && cjk.clone().all(|f| f.files == [noto]), "{plan:#?}");
    }

    #[test]
    fn fallback_tries_later_files_after_read_and_registration_failures() {
        let paths = CJK_FONTS.iter().find(|(lang, _)| *lang == Cjk::All).unwrap().1;
        let mut f = fonts();
        let there = |p: &str| paths[..3].contains(&p);
        let file = |p: &str| {
            if p == paths[0] {
                None
            } else if p == paths[1] {
                Some(Blob::from(vec![0u8; 4]))
            } else if p == paths[2] {
                Some(Blob::new(Arc::new(ATKINSON)))
            } else {
                None
            }
        };
        f.fallbacks_from(&there, &file);
        for script in [b"Hani", b"Hira", b"Hang"] {
            let id = f.fcx.collection.fallback_families(FallbackKey::new(Script::from_bytes(*script), None)).next();
            assert_eq!(id.and_then(|id| f.fcx.collection.family_name(id)), Some("Atkinson Hyperlegible Next"));
        }
    }

    #[test]
    fn a_narrow_box_wraps_and_the_same_width_twice_does_nothing() {
        let mut f = fonts();
        let mut l = layout(&mut f, "one two three four five six", &style(), 1.0);
        let (w, h) = l.size();
        l.break_lines(Some(w / 2.0));
        assert!(l.lines() >= 2);
        assert!(l.size().0 <= w / 2.0 + 1.0);
        assert!(l.size().1 > h * 1.5);
        let before = l.size();
        l.break_lines(Some(w / 2.0));
        assert_eq!(l.size(), before);
        let mut nowrap = layout(&mut f, "one two three four five six", &TextStyle { wrap: false, ..style() }, 1.0);
        nowrap.break_lines(Some(w / 2.0));
        assert_eq!(nowrap.lines(), 1, "no wrap: one line, cut");
        assert!(nowrap.size().0 <= w / 2.0 + 1.0);
    }

    #[test]
    fn min_content_is_the_widest_word_and_its_own_width_keeps_every_line_whole() {
        let mut f = fonts();
        let word = layout(&mut f, "Restart", &style(), 1.5);
        let (w, _) = word.size();
        assert!((word.min_content_width() - w).abs() < 0.01, "one word: its whole width, {w}");
        let mut l = layout(&mut f, "Press to save", &style(), 1.5);
        let min = l.min_content_width();
        let (all, _) = l.size();
        assert!(min > 1.0 && min < all, "the widest word, not a glyph: {min} of {all}");
        l.break_lines(Some(min));
        assert!((2..=3).contains(&l.lines()), "broken at its spaces alone: {} lines", l.lines());
        // (its own width given back a rounding short: still one line)
        let mut again = layout(&mut f, "Restart", &style(), 1.5);
        again.break_lines(Some(w - 0.1));
        assert_eq!(again.lines(), 1);
        let nowrap = layout(&mut f, "Tune it", &TextStyle { wrap: false, ..style() }, 1.0);
        assert!((nowrap.min_content_width() - nowrap.size().0).abs() < 0.01, "no wrap: the whole line");
    }

    #[test]
    fn max_lines_keeps_that_many_and_ends_with_an_ellipsis() {
        let mut f = fonts();
        let text = "one two three four five six seven eight nine ten eleven twelve";
        let mut l = layout(&mut f, text, &TextStyle { max_lines: Some(2), ..style() }, 1.0);
        l.break_lines(Some(80.0));
        assert_eq!(l.lines(), 2);
        assert!(l.size().0 <= 81.0);
        let mut out = DrawList::new();
        let mut atlas = Atlas::new();
        paint(&l, [0.0, 0.0], 80.0, [1.0; 4], 0, &mut atlas, &mut out);
        let mut all = layout(&mut f, text, &style(), 1.0);
        all.break_lines(Some(80.0));
        assert!(all.lines() > 2);
        let mut full = DrawList::new();
        paint(&all, [0.0, 0.0], 80.0, [1.0; 4], 0, &mut atlas, &mut full);
        assert!(out.quads.len() < full.quads.len());
        let bottom = out.quads.iter().map(|q| q.rect[3]).fold(0.0, f32::max);
        assert!(bottom <= l.size().1 + 6.0, "nothing past the second line");
    }

    #[test]
    fn a_cut_line_centred_stays_inside_its_box() {
        // (a Choice's long value: one line, no wrap, centred, cut with an ellipsis: drawn inside its box, not from
        //  left of it as its whole text centred would be)
        let mut f = fonts();
        let mut atlas = Atlas::new();
        let st = TextStyle { wrap: false, max_lines: Some(1), align: TextAlign::Center, ..style() };
        let mut l =
            layout(&mut f, "Ryzen HD Audio Controller Digital Stereo (IEC958) output of the long kind", &st, 1.0);
        l.break_lines(Some(120.0));
        assert!(l.size().0 <= 120.5);
        let mut out = DrawList::new();
        paint(&l, [100.0, 0.0], 120.0, [1.0; 4], 0, &mut atlas, &mut out);
        assert!(!out.quads.is_empty());
        let left = out.quads.iter().map(|q| q.rect[0]).fold(f32::INFINITY, f32::min);
        let right = out.quads.iter().map(|q| q.rect[2]).fold(0.0, f32::max);
        assert!(left >= 99.0, "starts inside the box: {left}");
        assert!(right <= 221.0, "ends inside the box: {right}");
    }

    #[test]
    fn an_rtl_paragraph_starts_at_the_right() {
        let mut f = fonts();
        let mut atlas = Atlas::new();
        let ltr = layout(&mut f, "abc", &style(), 1.0);
        let rtl = layout(&mut f, "abc", &TextStyle { rtl: true, ..style() }, 1.0);
        let mut a = DrawList::new();
        let mut b = DrawList::new();
        paint(&ltr, [0.0, 0.0], 300.0, [1.0; 4], 0, &mut atlas, &mut a);
        paint(&rtl, [0.0, 0.0], 300.0, [1.0; 4], 0, &mut atlas, &mut b);
        let left = |l: &DrawList| l.quads.iter().map(|q| q.rect[0]).fold(f32::MAX, f32::min);
        assert!(left(&a) < 10.0);
        assert!(left(&b) > 200.0, "start is the right edge: {}", left(&b));
    }

    #[test]
    fn painting_makes_a_mask_quad_a_glyph_on_whole_pixel_rows() {
        let mut f = fonts();
        let mut atlas = Atlas::new();
        let l = layout(&mut f, "Ab C", &style(), 1.5);
        let mut out = DrawList::new();
        paint(&l, [10.3, 20.6], 0.0, [1.0, 0.0, 0.0, 1.0], 0, &mut atlas, &mut out);
        assert_eq!(out.quads.len(), 3, "the space has no quad");
        for q in &out.quads {
            assert_eq!(q.kind, quad::MASK);
            assert!((q.rect[1] - q.rect[1].round()).abs() < 1e-3);
        }
        assert_eq!(out.batches.len(), 1);
    }

    #[test]
    fn the_editor_types_moves_deletes_and_submits() {
        let mut f = fonts();
        let mut e = Editor::new(&mut f, "abc", &style(), 1.0);
        e.insert(&mut f, "d");
        assert_eq!(e.text(), "abcd");
        assert_eq!(e.key(&mut f, 0x25, false, false), EditOutcome::Moved);
        assert_eq!(e.key(&mut f, 0x08, false, false), EditOutcome::Changed);
        assert_eq!(e.text(), "abd");
        assert_eq!(e.key(&mut f, 0x24, false, false), EditOutcome::Moved);
        assert_eq!(e.key(&mut f, 0x24, false, false), EditOutcome::Ignored, "already there");
        assert_eq!(e.key(&mut f, 0x2E, false, false), EditOutcome::Changed);
        assert_eq!(e.text(), "bd");
        assert_eq!(e.key(&mut f, 0x41, false, true), EditOutcome::Moved);
        e.insert(&mut f, "x\ny");
        assert_eq!(e.text(), "xy", "one line: the new line left out");
        assert_eq!(e.key(&mut f, 0x0D, false, false), EditOutcome::Submit);
        assert_eq!(e.key(&mut f, 0x26, false, false), EditOutcome::Ignored, "Up is the focus's in one line");
        e.set_multiline(true);
        assert_eq!(e.key(&mut f, 0x0D, false, false), EditOutcome::Changed);
        assert_eq!(e.text(), "xy\n");
        let c = e.caret_rect();
        assert!(c[3] > c[1]);
    }

    #[test]
    fn the_editor_keeps_max_length_and_a_composition_out_of_the_text() {
        let mut f = fonts();
        let mut e = Editor::new(&mut f, "", &style(), 1.0);
        e.set_max_length(Some(5));
        e.insert(&mut f, "abcdefgh");
        assert_eq!(e.text(), "abcde");
        e.key(&mut f, 0x08, false, false);
        e.insert(&mut f, "\u{e9}\u{e9}");
        assert_eq!(e.text(), "abcd", "two bytes left no room for a two-byte letter after one");
        let mut e = Editor::new(&mut f, "ab", &style(), 1.0);
        e.set_compose(&mut f, "ka", None);
        assert!(e.is_composing());
        assert_eq!(e.text(), "ab", "the composition is not the text");
        e.insert(&mut f, "K");
        assert!(!e.is_composing());
        assert_eq!(e.text(), "abK");
        e.set_compose(&mut f, "x", Some(1));
        e.clear_compose(&mut f);
        assert_eq!(e.text(), "abK");
    }

    #[test]
    fn the_measurer_measures_as_a_layout_does() {
        let mut m = Measurer::new();
        m.fonts().set_system_auto(false);
        let (w, h) = m.measure("Hello", &style(), None);
        let mut f = fonts();
        let l = layout(&mut f, "Hello", &style(), 1.0);
        assert_eq!((w, h), l.size());
    }
}
