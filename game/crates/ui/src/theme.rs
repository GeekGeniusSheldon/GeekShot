//! Themes: the values of the `$` tokens (colours, corners, sizes), as data. A theme is a `*.theme.toml` file of a mod
//! (docs/modding/themes.md): a `name` and the tables `[colors]`, `[corners]` and `[sizes]`; what it leaves out comes
//! from Modern dark. The three built-in ones are the menu system mod's files (`game/mods/menu/themes`), compiled in
//! here too, so there are themes whatever the disk holds, and the permission prompt and the mods' warnings have one no
//! mod can change ([`Theme::builtin`]).

use std::sync::OnceLock;

use serde_json::{Map, Value};

use crate::style::{Color, ColorToken, SizeToken, parse_color};

/// The theme files' ending.
pub const SUFFIX: &str = ".theme.toml";
/// Bytes of a theme file, at most.
pub const FILE_MAX: usize = 64 << 10;
/// Bytes of a theme's name, at most.
pub const NAME_MAX: usize = 48;

/// The built-in themes' ids (their files' names), in the Menu theme setting's order: its values 0, 1 and 2, as
/// players' files hold them.
pub const BUILTIN_IDS: [&str; 3] = ["modern-dark", "classic", "modern-blue"];

/// The built-in themes' files, the menu system mod's, in [`BUILTIN_IDS`]' order.
const BUILTIN_FILES: [&str; 3] = [
    include_str!("../../../mods/menu/themes/modern-dark.theme.toml"),
    include_str!("../../../mods/menu/themes/classic.theme.toml"),
    include_str!("../../../mods/menu/themes/modern-blue.theme.toml"),
];

/// A theme's tokens' values. `generation` changes with it; 0 is [`Theme::builtin`]'s alone, which never changes.
#[derive(Debug, Clone, PartialEq)]
pub struct Theme {
    /// One more each time it changes.
    pub generation: u64,
    colors: [[f32; 4]; 28],
    corners: Corners,
    sizes: Sizes,
}

/// A theme's corners, virtual px: the `$radius` tokens' values.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
struct Corners {
    small: f32,
    radius: f32,
    tab: f32,
    card: f32,
    pill: f32,
}

/// A theme's sizes, virtual px.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
struct Sizes {
    /// `$text.small`, `.body`, `.large`, `.title`.
    text: [f32; 4],
    /// `$space.0` to `$space.8`.
    space: [f32; 9],
    row: f32,
    tab: f32,
    icon: f32,
    /// The menu's language writes long words: `text` is scaled ([`Theme::for_language`]).
    long_words: bool,
}

/// The menu languages whose words are long, so that labels often do not fit their rows at the theme's sizes.
const LONG_WORDS: [&str; 9] = ["de", "es", "es-419", "fr", "it", "nl", "pl", "pt-BR", "ru"];
/// What every text size is multiplied by in one of them.
const LONG_WORDS_SCALE: f32 = 0.9;

/// A theme as its file says it.
#[derive(Debug, Clone, PartialEq)]
pub struct Parsed {
    /// Its name on the Menu theme setting.
    pub name: String,
    /// Its values.
    pub theme: Theme,
}

/// A number of a theme within its bounds: past them a menu could not be used.
#[allow(clippy::cast_possible_truncation)]
fn number(v: &Value, what: &str, lo: f64, hi: f64) -> Result<f32, String> {
    match v.as_f64() {
        Some(n) if n.is_finite() && (lo..=hi).contains(&n) => Ok(n as f32),
        _ => Err(format!("{what} is a number from {lo} to {hi}")),
    }
}

fn table<'a>(v: &'a Value, what: &str) -> Result<&'a Map<String, Value>, String> {
    v.as_object().ok_or_else(|| format!("{what} is a table"))
}

/// What a file's text sets, set in `theme`; its name.
fn apply(text: &str, theme: &mut Theme) -> Result<String, String> {
    if text.len() > FILE_MAX {
        return Err(format!("it is larger than the {FILE_MAX} bytes a theme may be"));
    }
    let root: Value = toml::from_str(text).map_err(|e| e.to_string().trim_end().to_owned())?;
    let root = table(&root, "a theme")?;
    let mut name = None;
    for (key, v) in root {
        match key.as_str() {
            "name" => {
                name = v
                    .as_str()
                    .filter(|n| !n.trim().is_empty() && n.len() <= NAME_MAX && !n.chars().any(char::is_control))
                    .map(str::to_owned);
                if name.is_none() {
                    return Err(format!("\"name\" is a name of 1 to {NAME_MAX} bytes, on one line"));
                }
            }
            "colors" => {
                let colors = table(v, "[colors]")?;
                for (token, v) in colors {
                    let t = ColorToken::by_name(token)
                        .ok_or_else(|| format!("[colors] has no \"{token}\" (\"ink\", \"accent\", \"surface\" ...)"))?;
                    let c = v.as_str().filter(|s| !s.starts_with('$')).and_then(|s| parse_color(s).ok());
                    let Some(Color::Rgba(c)) = c else {
                        return Err(format!("colors.{token} is \"#rrggbb\", \"#rrggbbaa\" or \"transparent\""));
                    };
                    theme.colors[t.index()] = c;
                }
                // (a theme older than these two: near its own colours, not Modern dark's)
                for (new, like, from) in
                    [("active", "surfaceRaised", ColorToken::SurfaceRaised), ("rowAlt", "surface", ColorToken::Surface)]
                {
                    if let (false, true, Some(t)) =
                        (colors.contains_key(new), colors.contains_key(like), ColorToken::by_name(new))
                    {
                        theme.colors[t.index()] = theme.colors[from.index()];
                    }
                }
            }
            "corners" => {
                for (key, v) in table(v, "[corners]")? {
                    let c = &mut theme.corners;
                    let to = match key.as_str() {
                        "small" => &mut c.small,
                        "radius" => &mut c.radius,
                        "tab" => &mut c.tab,
                        "card" => &mut c.card,
                        "pill" => &mut c.pill,
                        _ => return Err(format!("[corners] has no \"{key}\" (small, radius, tab, card, pill)")),
                    };
                    *to = number(v, &format!("corners.{key}"), 0.0, 999.0)?;
                }
            }
            "sizes" => sizes(table(v, "[sizes]")?, &mut theme.sizes)?,
            _ => return Err(format!("a theme has no \"{key}\" (name, colors, corners, sizes)")),
        }
    }
    name.ok_or_else(|| "it has no \"name\"".to_owned())
}

fn sizes(t: &Map<String, Value>, s: &mut Sizes) -> Result<(), String> {
    for (key, v) in t {
        match key.as_str() {
            "row" => s.row = number(v, "sizes.row", 32.0, 96.0)?,
            "tab" => s.tab = number(v, "sizes.tab", 36.0, 96.0)?,
            "icon" => s.icon = number(v, "sizes.icon", 12.0, 48.0)?,
            "space" => {
                let list = v.as_array().filter(|l| l.len() == s.space.len());
                let list = list.ok_or("sizes.space is nine numbers, $space.0 to $space.8")?;
                for (i, (to, v)) in s.space.iter_mut().zip(list).enumerate() {
                    *to = number(v, &format!("sizes.space[{i}]"), 0.0, 96.0)?;
                }
            }
            "text" => {
                for (key, v) in table(v, "[sizes.text]")? {
                    let i = ["small", "body", "large", "title"]
                        .iter()
                        .position(|n| n == key)
                        .ok_or_else(|| format!("[sizes.text] has no \"{key}\" (small, body, large, title)"))?;
                    s.text[i] = number(v, &format!("sizes.text.{key}"), 12.0, 48.0)?;
                }
            }
            _ => return Err(format!("[sizes] has no \"{key}\" (row, tab, icon, space, text)")),
        }
    }
    Ok(())
}

/// The built-in themes, read once. Modern dark's file sets every value (checked by this module's tests), so it is read
/// over nothing and the others over it.
fn builtins() -> &'static [Parsed; 3] {
    static B: OnceLock<[Parsed; 3]> = OnceLock::new();
    B.get_or_init(|| {
        let nothing =
            Theme { generation: 1, colors: [[0.0; 4]; 28], corners: Corners::default(), sizes: Sizes::default() };
        let read = |i: usize, over: &Theme| {
            let mut theme = over.clone();
            // (the files are compiled in and read by the tests: never refused)
            let name = apply(BUILTIN_FILES[i], &mut theme).unwrap_or_else(|why| panic!("{}: {why}", BUILTIN_IDS[i]));
            Parsed { name, theme }
        };
        let dark = read(0, &nothing);
        let (classic, blue) = (read(1, &dark.theme), read(2, &dark.theme));
        [dark, classic, blue]
    })
}

/// A theme file's text read, what it leaves out from Modern dark; why not when it is no theme.
///
/// # Errors
///
/// The text is not TOML, or a key or a value is not a theme's.
pub fn parse(text: &str) -> Result<Parsed, String> {
    let mut theme = Theme::modern_dark();
    let name = apply(text, &mut theme)?;
    Ok(Parsed { name, theme })
}

impl Theme {
    /// The theme as the menu shows it in the language `code`: its `$text.*` sizes (and the engine's own texts, by
    /// [`Theme::text_scale`]) a little smaller where the words are long.
    #[must_use]
    pub fn for_language(mut self, code: &str) -> Theme {
        if LONG_WORDS.contains(&code) && !self.sizes.long_words {
            self.sizes.long_words = true;
            for t in &mut self.sizes.text {
                *t *= LONG_WORDS_SCALE;
            }
        }
        self
    }

    /// What the language multiplies text sizes by: for a text whose size is not a `$text.*` token's.
    #[must_use]
    pub fn text_scale(&self) -> f32 {
        if self.sizes.long_words { LONG_WORDS_SCALE } else { 1.0 }
    }

    /// Modern dark as compiled in, generation 0: what the permission prompt and the mods' warnings are drawn in, which
    /// no mod's theme or file changes.
    #[must_use]
    pub fn builtin() -> &'static Theme {
        static T: OnceLock<Theme> = OnceLock::new();
        T.get_or_init(|| Theme { generation: 0, ..Theme::modern_dark() })
    }

    /// Modern dark.
    #[must_use]
    pub fn modern_dark() -> Self {
        builtins()[0].theme.clone()
    }

    /// Classic.
    #[must_use]
    pub fn classic() -> Self {
        builtins()[1].theme.clone()
    }

    /// Modern blue.
    #[must_use]
    pub fn modern_blue() -> Self {
        builtins()[2].theme.clone()
    }

    /// The built-in themes as compiled in, in [`BUILTIN_IDS`]' order.
    #[must_use]
    pub fn built_in() -> Vec<Theme> {
        builtins().iter().map(|p| p.theme.clone()).collect()
    }

    /// A built-in theme by the Menu theme's number (0 Modern dark, 1 Classic, 2 Modern blue; else Modern dark), its
    /// generation `generation`.
    #[must_use]
    pub fn by_number(n: i32, generation: u64) -> Self {
        let i = usize::try_from(n).ok().filter(|i| *i < 3).unwrap_or(0);
        Theme { generation, ..builtins()[i].theme.clone() }
    }

    /// Whether the two give every token the same value, whatever their generations.
    #[must_use]
    pub fn same_values(&self, other: &Theme) -> bool {
        (self.colors, self.corners, self.sizes) == (other.colors, other.corners, other.sizes)
    }

    /// A colour's value.
    #[must_use]
    pub fn color(&self, c: Color) -> [f32; 4] {
        match c {
            Color::Rgba(v) => v,
            Color::Token(t) => self.colors[t.index()],
        }
    }

    /// A size token's virtual px.
    #[must_use]
    pub fn size(&self, t: SizeToken) -> f32 {
        let s = &self.sizes;
        match t {
            SizeToken::TextSmall => s.text[0],
            SizeToken::TextBody => s.text[1],
            SizeToken::TextLarge => s.text[2],
            SizeToken::TextTitle => s.text[3],
            SizeToken::Space(n) => s.space.get(usize::from(n)).copied().unwrap_or(0.0),
            SizeToken::Radius => self.corners.radius,
            SizeToken::RadiusSmall => self.corners.small,
            SizeToken::RadiusPill => self.corners.pill,
            SizeToken::RadiusCard => self.corners.card,
            SizeToken::RadiusTab => self.corners.tab,
            SizeToken::Tab => s.tab,
            SizeToken::Row => s.row,
            SizeToken::Icon => s.icon,
        }
    }
}

impl Default for Theme {
    fn default() -> Self {
        Self::modern_dark()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::style::rgba8;

    #[test]
    fn modern_darks_file_sets_every_token() {
        let nothing =
            Theme { generation: 1, colors: [[-1.0; 4]; 28], corners: Corners::default(), sizes: Sizes::default() };
        let mut t = nothing.clone();
        assert_eq!(apply(BUILTIN_FILES[0], &mut t).unwrap(), "Modern dark");
        assert!(t.colors.iter().all(|c| c[0] >= 0.0), "every colour set");
        let c = t.corners;
        assert!([c.small, c.radius, c.tab, c.card, c.pill].iter().all(|v| *v > 0.0));
        let s = t.sizes;
        assert!(s.text.iter().chain(&s.space[1..]).chain([&s.row, &s.tab, &s.icon]).all(|v| *v > 0.0));
    }

    #[test]
    fn the_built_in_themes_are_the_values_players_know() {
        let t = |n| Theme::by_number(n, 1);
        assert_eq!(t(0).color(Color::Token(ColorToken::Ink)), rgba8(242, 227, 198, 255));
        assert_eq!(t(1).color(Color::Token(ColorToken::Border)), rgba8(122, 98, 64, 170));
        assert_eq!(t(2).color(Color::Token(ColorToken::Surface)), rgba8(21, 23, 30, 250));
        assert_eq!(t(2).color(Color::Token(ColorToken::Focus)), rgba8(110, 148, 250, 255));
        assert_eq!(t(9), t(0), "an unknown number: the default");
        assert!((t(0).size(SizeToken::Row) - 52.0).abs() < f32::EPSILON);
        for token in [SizeToken::RadiusSmall, SizeToken::Radius, SizeToken::RadiusTab, SizeToken::RadiusCard] {
            let (d, c, b) = (t(0).size(token), t(1).size(token), t(2).size(token));
            assert!((d - b).abs() < f32::EPSILON && c > 0.0 && c < d, "{token:?}: {d} {c} {b}");
        }
        assert_eq!(Theme::builtin().generation, 0);
        assert!(Theme::builtin().same_values(&Theme::modern_dark()));
    }

    #[test]
    fn what_a_theme_leaves_out_is_modern_darks() {
        let p =
            parse("name = \"Mine\"\n[colors]\nink = \"#ff0000\"\n[sizes]\nrow = 40\ntext = { body = 20 }\n").unwrap();
        assert_eq!(p.name, "Mine");
        assert_eq!(p.theme.color(Color::Token(ColorToken::Ink)), rgba8(255, 0, 0, 255));
        assert!((p.theme.size(SizeToken::Row) - 40.0).abs() < f32::EPSILON);
        assert!((p.theme.size(SizeToken::TextBody) - 20.0).abs() < f32::EPSILON);
        let dark = Theme::modern_dark();
        assert_eq!(p.theme.color(Color::Token(ColorToken::Accent)), dark.color(Color::Token(ColorToken::Accent)));
        assert!((p.theme.size(SizeToken::TextTitle) - 36.0).abs() < f32::EPSILON);
        assert!(parse("name = \"Empty\"").unwrap().theme.same_values(&dark));
    }

    #[test]
    fn what_is_no_theme_is_refused_with_why() {
        for (text, why) in [
            ("[colors]\nink = \"#fff000\"", "no \"name\""),
            ("name = \"\"", "\"name\""),
            ("name = \"A\"\nfont = \"x\"", "no \"font\""),
            ("name = \"A\"\n[colors]\ntext = \"#ffffff\"", "no \"text\""),
            ("name = \"A\"\n[colors]\nink = \"$accent\"", "colors.ink"),
            ("name = \"A\"\n[colors]\nink = \"red\"", "colors.ink"),
            ("name = \"A\"\n[corners]\nradius = -1", "corners.radius"),
            ("name = \"A\"\n[sizes]\nrow = 2", "sizes.row"),
            ("name = \"A\"\n[sizes]\nspace = [1, 2]", "nine numbers"),
            ("name = \"A\"\n[sizes.text]\nbody = 200", "sizes.text.body"),
            ("name = ", "expected"),
        ] {
            let e = parse(text).unwrap_err();
            assert!(e.contains(why), "{text:?}: {e}");
        }
    }

    #[test]
    fn long_worded_languages_get_smaller_text() {
        let plain = Theme::default();
        let body = plain.size(SizeToken::TextBody);
        let german = plain.clone().for_language("de");
        assert!(
            (german.size(SizeToken::TextBody) - body * 0.9).abs() < 0.01 && (german.text_scale() - 0.9).abs() < 0.01
        );
        assert!(german.clone().for_language("de") == german, "once, however often asked");
        assert!(
            plain.clone().for_language("en") == plain && plain.for_language("ja").size(SizeToken::TextBody) == body
        );
    }

    #[test]
    fn a_theme_without_the_chosen_colour_takes_its_own_raised_one() {
        let of = |text: &str, t| parse(text).unwrap().theme.color(Color::Token(t));
        let own = "name = \"A\"\n[colors]\nsurfaceRaised = \"#102030\"\nsurface = \"#203040\"";
        assert_eq!(of(own, ColorToken::Active), rgba8(16, 32, 48, 255));
        assert_eq!(of(own, ColorToken::RowAlt), rgba8(32, 48, 64, 255));
        let given = format!("{own}\nactive = \"#405060\"");
        assert_eq!(of(&given, ColorToken::Active), rgba8(64, 80, 96, 255));
        assert_eq!(of("name = \"A\"", ColorToken::Active), rgba8(0x3b, 0x2c, 0x20, 255), "none of them: Modern dark's");
    }
}
