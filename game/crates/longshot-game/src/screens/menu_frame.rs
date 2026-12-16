//! The Insert menu's frame around the page it hosts (`system/menu`'s, or the engine's fallback page while the menu's
//! system mods do not run): the banner with the logo and the build's name, the card the page is in, the focused
//! control's help card beside it, and the prompt bar. Built here on UI (an engine screen, under the hosted page, which
//! the renderer draws over it), so the menu needs no drawing of the renderer's own and its frame shows whether the
//! script runtime runs or not. Where each part is, full size and compact, is `game_ui::menu_layout` (the hosted page's
//! rects too: `crate::ui`), from the window's size, the menu's unit and its margin (`MkwUiInput.menu_unit`,
//! `menu_safe`). A change of the player's input mode, of compact or of a text restyles the parts as they are, so their
//! transitions run (docs/dev/reference/settings-declarations.md).

use std::sync::Arc;

use api::json::string as js;
use game_ui::canvas::{CanvasList, Cmd};
use game_ui::core::Msg;
use game_ui::menu_layout::{Screen, dp, text_px};
use game_ui::ops::{Change, Surface};
use game_ui::shadow::{Grants, Shadow};
use game_ui::style::{SizeToken, Theme};

/// The engine tree's id.
pub const ID: &str = "engine:menu-frame";
/// Its UI serial (past any mod's, beside the start-up screen's).
pub const SERIAL: u32 = api::services::ui::SERIAL_BIT | 0x7fff_ff01;
/// The engine tree of its line while it hosts no page, "The menu is starting." (UI shows it only in a tick that hosts
/// no page: `Host::unhosted`).
pub const LINE_ID: &str = "engine:menu-starting";
/// Its UI serial.
pub const LINE_SERIAL: u32 = api::services::ui::SERIAL_BIT | 0x7fff_ff02;
/// An image's width, height and RGBA bytes.
type Pixels = (u32, u32, Arc<[u8]>);

/// Logo `i`'s pixels, decoded once a run (the menu sends them again each time it opens, and the present that opens it
/// is where they are sent: a PNG decoded there each time held that present up).
fn logo_pixels(i: usize) -> Option<Pixels> {
    static DECODED: [std::sync::OnceLock<Option<Pixels>>; 2] = [std::sync::OnceLock::new(), std::sync::OnceLock::new()];
    DECODED
        .get(i)?
        .get_or_init(|| {
            let img = content::assets::png::decode_rgba(LOGOS.get(i)?.2, 1024).ok()?;
            Some((img.width, img.height, Arc::from(img.rgba)))
        })
        .clone()
}

/// The legacy mark and the Modern dark mark. Separate ids keep both valid across theme changes.
const LOGOS: [(u32, &str, &[u8]); 2] = [
    (0x7fff_ff01, "longshot.png", include_bytes!("../../../../../assets/longshot.png")),
    (0x7fff_ff02, "longshot-standalone.png", include_bytes!(concat!(env!("OUT_DIR"), "/longshot-standalone.png"))),
];
const MODERN_DARK: i32 = 0;
const RIBBON: [[u8; 3]; 5] =
    [[0xa2, 0x46, 0x28], [0xf6, 0xc4, 0x53], [0xe6, 0xc9, 0xa0], [0x7c, 0xc2, 0x43], [0x50, 0x65, 0x2d]];

/// What the frame is drawn from.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct FrameIn {
    /// The window, pixels.
    pub w: f32,
    /// Its height.
    pub h: f32,
    /// The menu's unit (pixels per point) and margin, pixels.
    pub unit: f32,
    /// The margin.
    pub safe: f32,
    /// The hosted page shows (its help box with it).
    pub hosted: bool,
    /// The focused control's name and help.
    pub label: String,
    /// Its help.
    pub help: String,
    /// A text field is typed into.
    pub typing: bool,
    /// The build's name and a run's.
    pub version: String,
    /// A development run's name.
    pub run_name: String,
    /// The menu's language.
    pub lang: String,
    /// The last input was the keys or the pad, not the pointer (`out::POINTER` clear): the controller bar shows its
    /// hints (the keys' caps or the pad's glyphs, as the renderer's glyphs say) and slides in; the pointer's hides it.
    pub keys: bool,
    /// The player's menu is compact (the Compact menu row).
    pub compact: bool,
    /// The Menu theme, for its cards' corners (drawn at the menu's size).
    pub theme: i32,
    /// That theme's card corners where it is not a built-in one's by its number (`None`: [`Theme::by_number`]'s).
    pub card_radius: Option<f32>,
    /// The compact key as its cap shows it (the Compact menu key row's: `"Right Shift"`, `"F3"`): `None` with no key
    /// bound, its hint then the pad's alone (`pad`).
    pub compact_key: Option<String>,
    /// The controller's look (`out::PAD`): its hints are its buttons', the compact one its Y whatever key is bound.
    pub pad: bool,
    /// A dropdown of the page is open (`out::DROPDOWN`): its hints.
    pub dropdown: bool,
    /// The page's own hints (`hints` on its nodes, the focus's nearest): action ("confirm", "back", "updown",
    /// "leftright", "tabs", "key"), label, and a key's name; shown first, the built-in ones of other actions after.
    pub hints: Vec<(String, String, String)>,
}

impl FrameIn {
    fn branded(&self) -> bool {
        self.theme == MODERN_DARK
    }

    /// Where the frame's parts are.
    #[must_use]
    pub fn screen(&self) -> Screen {
        Screen {
            w: self.w.max(1.0),
            h: self.h.max(1.0),
            unit: self.unit.max(0.1),
            safe: self.safe.max(0.0),
            compact: self.compact,
            bar: self.keys,
        }
    }
}

/// A node of the frame: its parent, kind, style, the rest of its props and its text.
#[derive(Debug, Clone, PartialEq)]
struct Node {
    parent: u32,
    ty: &'static str,
    def: String,
    extra: String,
    text: Option<String>,
}

/// The frame's nodes, each one's id its place and 1.
#[derive(Debug, Clone, Default)]
struct Tree {
    nodes: Vec<Node>,
}

impl Tree {
    /// A node of `ty` under `parent` (0: a root) in its own style `def`.
    fn node(&mut self, parent: u32, ty: &'static str, def: &str, extra: &str) -> u32 {
        self.nodes.push(Node { parent, ty, def: def.to_owned(), extra: extra.to_owned(), text: None });
        u32::try_from(self.nodes.len()).unwrap_or(u32::MAX)
    }

    fn text(&mut self, parent: u32, def: &str, t: &str) -> u32 {
        let id = self.node(parent, "Text", def, "");
        if let Some(n) = self.nodes.last_mut() {
            n.text = Some(t.to_owned());
        }
        id
    }

    /// A text of at most `lines` lines, the last ellipsised when it is longer.
    fn text_lines(&mut self, parent: u32, def: &str, t: &str, lines: u32) -> u32 {
        let id = self.text(parent, def, t);
        if let Some(n) = self.nodes.last_mut() {
            n.extra = format!(",\"maxLines\":{lines}");
        }
        id
    }

    /// The whole batch: every node made, its style its id.
    fn ops(&self) -> String {
        let mut ops = vec!["[\"reset\"]".to_owned()];
        for (i, n) in self.nodes.iter().enumerate() {
            let (id, Node { parent, ty, def, extra, text }) = (i + 1, n);
            ops.push(format!("[\"style\",{id},{{{def}}}]"));
            ops.push(format!("[\"create\",{id},\"{ty}\",{{\"style\":{id}{extra}}}]"));
            if *parent != 0 {
                ops.push(format!("[\"insert\",{parent},{id},0]"));
            }
            if let Some(t) = text {
                ops.push(format!("[\"text\",{id},{}]", js(t)));
            }
        }
        format!("[{}]", ops.join(","))
    }

    /// The batch that makes `was`, shown now, this one, its nodes' styles and texts alone changed (`styles`: each
    /// node's style id; `next`: the first one never used); none when their nodes differ otherwise.
    fn restyle(&self, was: &Tree, styles: &mut [u32], next: &mut u32) -> Option<String> {
        let same = |a: &Node, b: &Node| {
            a.parent == b.parent && a.ty == b.ty && a.extra == b.extra && a.text.is_some() == b.text.is_some()
        };
        if self.nodes.len() != was.nodes.len() || styles.len() != self.nodes.len() {
            return None;
        }
        if !self.nodes.iter().zip(&was.nodes).all(|(a, b)| same(a, b)) {
            return None;
        }
        let mut ops = Vec::new();
        let mut old = Vec::new();
        for (i, (now, was)) in self.nodes.iter().zip(&was.nodes).enumerate() {
            let id = i + 1;
            if now.def != was.def
                && let Some(s) = styles.get_mut(i)
            {
                ops.push(format!("[\"style\",{next},{{{}}}]", now.def));
                ops.push(format!("[\"set\",{id},{{\"style\":{next}}}]"));
                old.push(std::mem::replace(s, *next));
                *next += 1;
            }
            if let Some(t) = now.text.as_ref().filter(|_| now.text != was.text) {
                ops.push(format!("[\"text\",{id},{}]", js(t)));
            }
        }
        ops.extend(old.into_iter().map(|s| format!("[\"unstyle\",{s}]")));
        Some(format!("[{}]", ops.join(",")))
    }
}

/// `[left, top, width, height]` in virtual px as a style's absolute place.
fn place(r: [f32; 4]) -> String {
    format!(
        "\"position\":\"absolute\",\"inset\":{{\"left\":{:.1},\"top\":{:.1}}},\"size\":{{\"width\":{:.1},\"height\":{:.1}}}",
        r[0],
        r[1],
        r[2].max(0.0),
        r[3].max(0.0)
    )
}

/// How the parts ease from one place to another: the page's own easing (`game_ui::core::DENSITY_EASE`).
const EASE: &str = "{\"duration\":0.18,\"easing\":\"ease-out\"}";

/// A card's style (the page's, the help's): the theme's card colour over the game, the theme's corners and its soft shadow.
fn card_style(f: &FrameIn, v: &dyn Fn(f32) -> f32) -> String {
    let d = dp(f.unit);
    format!(
        "\"background\":\"{}\",\"borderRadius\":{:.1},\"boxShadow\":{{\"x\":0,\"y\":{:.1},\"blur\":{:.1},\"color\":\"$shade\"}}",
        if f.compact { "$cardCompact" } else { "$card" },
        v(f.card_radius.unwrap_or_else(|| Theme::by_number(f.theme, 0).size(SizeToken::RadiusCard))
            * d
            * f.screen().density()),
        v(6.0 * d),
        v(24.0 * d),
    )
}

/// The page's card: its place by its translate and its size, so both ease.
fn page_card_style(f: &FrameIn, v: &dyn Fn(f32) -> f32) -> String {
    let [x, y, w, h] = f.screen().card();
    format!(
        "\"position\":\"absolute\",\"inset\":{{\"left\":0,\"top\":0}},\"size\":{{\"width\":{:.1},\"height\":{:.1}}},\"translate\":{{\"x\":{:.1},\"y\":{:.1}}},{},\"transition\":{{\"size\":{EASE},\"translate\":{EASE},\"background\":{EASE}}}",
        v(w),
        v(h),
        v(x),
        v(y),
        card_style(f, v)
    )
}

/// The controller bar's style: its height eases in and out (0.18 s ease-out). Solid black, the whole width, its hints
/// from the card's content's start.
fn bar_style(f: &FrameIn, v: &dyn Fn(f32) -> f32) -> String {
    let m = f.screen();
    format!(
        "\"position\":\"absolute\",\"inset\":{{\"left\":0,\"bottom\":0}},\"size\":{{\"width\":\"100%\",\"height\":{:.1}}},\"flexDirection\":\"row\",\"alignItems\":\"center\",\"gap\":{:.1},\"padding\":{{\"left\":{:.1}}},\"background\":\"$backdrop\",\"overflow\":\"hidden\",\"transition\":{{\"size\":{EASE}}}",
        v(m.bar()[3]),
        v(24.0 * dp(m.unit)),
        v(m.edge()),
    )
}

/// The help card's style: beside the page's card, their bottoms level, as tall as its text (up to its room); its place
/// by its translate, so it eases as the page's card does.
fn help_style(f: &FrameIn, v: &dyn Fn(f32) -> f32) -> String {
    let m = f.screen();
    let [x, y, w, h] = m.help();
    let k = dp(m.unit) * m.density();
    let (pad, p2) = (v(24.0 * k), v(20.0 * k));
    format!(
        "\"position\":\"absolute\",\"inset\":{{\"left\":0,\"bottom\":0}},\"size\":{{\"width\":{:.1}}},\"maxSize\":{{\"height\":{:.1}}},\"flexDirection\":\"column\",\"gap\":{:.1},\"padding\":{{\"left\":{pad:.1},\"right\":{pad:.1},\"top\":{p2:.1},\"bottom\":{p2:.1}}},{},\"overflow\":\"hidden\",\"translate\":{{\"x\":{:.1},\"y\":{:.1}}},\"transition\":{{\"size\":{EASE},\"translate\":{EASE},\"background\":{EASE}}}",
        v(w),
        v(h),
        v(8.0 * k),
        card_style(f, v),
        v(x),
        v(y + h - m.h),
    )
}

/// What [`build`] makes: the frame's nodes, its root, and its prompts' root (drawn over the hosted page).
#[derive(Debug, Clone, Default)]
struct Built {
    tree: Tree,
    root: u32,
    cards: u32,
    over: u32,
    ribbon: Option<u32>,
}

/// The ribbon's size in target pixels.
#[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss, reason = "bounded window sizes in pixels")]
fn ribbon_size(f: &FrameIn) -> [u32; 2] {
    [f.w.max(1.0) as u32, (4.0 * dp(f.screen().banner_unit())).round().clamp(1.0, f.h.max(1.0)) as u32]
}

fn ribbon_draw([width, height]: [u32; 2]) -> CanvasList {
    // (nearest whole-pixel fifths, including 0 and the target's full width)
    let edge = |i: u32| i * (width / 5) + (i * (width % 5) + 2) / 5;
    let cmds = (0..5)
        .zip(RIBBON)
        .map(|(i, color)| Cmd::PixelRect { rect: [edge(i), 0, edge(i + 1), height], color })
        .collect();
    CanvasList { cmds, ..CanvasList::default() }
}

/// Pixels to virtual px for `f`'s window.
fn virtual_px(f: &FrameIn) -> impl Fn(f32) -> f32 {
    #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss, reason = "a window's size, at least 1")]
    let (scale, _) = game_ui::core::screen_for(f.w.max(1.0) as u32, f.h.max(1.0) as u32);
    move |px: f32| px / scale.max(1e-3)
}

/// The frame for `f`.
#[allow(clippy::too_many_lines, reason = "one frame, top to bottom")]
fn build(f: &FrameIn) -> Built {
    let tr = |en: &str| crate::engine_text::text_in(&f.lang, en);
    let v = virtual_px(f);
    let m = f.screen();
    let d = dp(m.unit);
    let k = d * m.density();
    let size = |full: f32| v(text_px(full, f.compact));
    let mut t = Tree::default();
    // (no backdrop of its own: the game stays visible round the cards; the root is clear and draws at full opacity)
    let root = t.node(0, "Box", r#""size":{"width":"100%","height":"100%"}"#, "");
    // The UI can hide both cards in the same tick a banner dialog replaces the page.
    let cards = t.node(0, "Box", r#""size":{"width":"100%","height":"100%"}"#, "");
    t.node(cards, "Box", &page_card_style(f, &v), "");
    // (the banner: the logo and its name at the left, the build's name at the right; the page's tabs between, drawn
    // by the renderer from the hosted page's bar)
    // A window resize takes effect on this present, just like the hosted tab and
    // action slots. Easing the pane's size would leave the frame behind its controls.
    let pane = m.banner();
    let banner_size = |points: f32| size(points * pane.unit);
    let banner_dp = dp(pane.unit);
    let banner = t.node(
        root,
        "Box",
        &format!(
            r#""position":"absolute","inset":{{"left":0,"top":0}},"size":{{"width":"100%","height":{:.1}}},"background":"$backdrop","flexDirection":"row","alignItems":"center","justifyContent":"spaceBetween","padding":{{"left":{p:.1},"right":{p:.1}}}"#,
            v(pane.height),
            p = v(m.safe)
        ),
        "",
    );
    let ribbon = f.branded().then(|| {
        let ribbon = t.node(banner, "Box", r#""position":"absolute","inset":{"left":0,"top":0}"#, r#","inert":true"#);
        // (the canvas clip encloses the pixel rectangles even after layout rounds the virtual dimensions)
        let w = v(m.w).ceil() + 1.0;
        let h = v(4.0 * banner_dp + 1.0).ceil() + 1.0;
        t.node(ribbon, "Canvas", &format!(r#""size":{{"width":{w:.1},"height":{h:.1}}}"#), "")
    });
    let side = v(pane.brand_width);
    let gap =
        if f.branded() { banner_dp * if f.compact { 17.0 } else { 19.0 } } else { 10.0 * pane.unit * m.density() };
    let left = t.node(
        banner,
        "Box",
        &format!(
            "\"flexDirection\":\"row\",\"alignItems\":\"center\",\"gap\":{:.1},\"maxSize\":{{\"width\":{side:.1}}},\"overflow\":\"hidden\"",
            v(gap)
        ),
        "",
    );
    let lh = v(pane.logo_size);
    t.node(
        left,
        "Image",
        &format!("\"size\":{{\"width\":{lh:.1},\"height\":{lh:.1}}},\"flexShrink\":0"),
        &format!(",\"src\":{},\"fit\":\"contain\"", js(LOGOS[usize::from(f.branded())].1)),
    );
    let word_size = banner_size(24.0);
    let word_style = if f.branded() {
        format!(
            r#""fontSize":{word_size:.1},"font":"display","fontWeight":900,"letterSpacing":{:.3},"color":"$ink""#,
            -0.015 * word_size
        )
    } else {
        format!(r#""fontSize":{word_size:.1},"fontWeight":"bold","color":"$ink""#)
    };
    t.text(left, &word_style, "Longshot");
    // (left of the banner's action, the page's power menu, and right of the tabs' room while a page is hosted: the
    //  action's word makes it wider than its icon alone)
    let (name_w, name_margin) = if f.hosted {
        (v((pane.build_right - pane.tabs[2]).max(0.0)), v(pane.action[2] - pane.build_right))
    } else {
        (side, 0.0)
    };
    let right = t.node(
        banner,
        "Box",
        &format!(
            "\"flexDirection\":\"column\",\"alignItems\":\"end\",\"overflow\":\"hidden\",\"maxSize\":{{\"width\":{name_w:.1}}},\"margin\":{{\"right\":{name_margin:.1}}}"
        ),
        "",
    );
    // (one line of the version and two of the run's name at most, ellipsised: the banner's height holds them)
    t.text_lines(right, &format!("\"fontSize\":{:.1},\"color\":\"$muted\"", banner_size(15.0)), &f.version, 1);
    if !f.run_name.is_empty() {
        t.text_lines(
            right,
            &format!("\"fontSize\":{:.1},\"color\":\"$muted\",\"opacity\":0.8", banner_size(13.0)),
            &f.run_name,
            2,
        );
    }
    // (the help card: the focused control's name and help, and how a text field is typed into)
    let hint = f.typing.then(|| tr("Type it: Enter sets it, Esc puts it back."));
    if f.hosted && (!f.label.is_empty() || !f.help.is_empty() || hint.is_some()) {
        let b = t.node(cards, "Box", &help_style(f, &v), "");
        if !f.label.is_empty() {
            t.text(
                b,
                &format!("\"fontSize\":{:.1},\"fontWeight\":\"bold\",\"color\":\"$ink\"", size(21.0 * d)),
                &f.label,
            );
        }
        if !f.help.is_empty() {
            for para in f.help.split("\n\n").filter(|p| !p.is_empty()) {
                if let Some(body) = para.strip_prefix("! ") {
                    let row = t.node(
                        b,
                        "Box",
                        &format!("\"flexDirection\":\"row\",\"gap\":{:.1},\"alignItems\":\"stretch\"", v(12.0 * k)),
                        "",
                    );
                    t.node(
                        row,
                        "Box",
                        &format!(
                            "\"size\":{{\"width\":{:.1}}},\"background\":\"$warn\",\"borderRadius\":1",
                            v(2.5 * k).max(1.0)
                        ),
                        "",
                    );
                    t.text(
                        row,
                        &format!(
                            "\"flexShrink\":1,\"fontSize\":{:.1},\"color\":\"$warn\",\"lineHeight\":1.35",
                            size(21.0 * d)
                        ),
                        body,
                    );
                } else if let Some(body) = para.strip_prefix("> ") {
                    let row = t.node(
                        b,
                        "Box",
                        &format!("\"flexDirection\":\"row\",\"gap\":{:.1},\"alignItems\":\"stretch\"", v(12.0 * k)),
                        "",
                    );
                    t.node(
                        row,
                        "Box",
                        &format!(
                            "\"size\":{{\"width\":{:.1}}},\"background\":\"$accent\",\"borderRadius\":1",
                            v(2.5 * k).max(1.0)
                        ),
                        "",
                    );
                    t.text(
                        row,
                        &format!(
                            "\"flexShrink\":1,\"fontSize\":{:.1},\"color\":\"$ink\",\"lineHeight\":1.35",
                            size(21.0 * d)
                        ),
                        body,
                    );
                } else {
                    t.text(
                        b,
                        &format!("\"fontSize\":{:.1},\"color\":\"$muted\",\"lineHeight\":1.35", size(21.0 * d)),
                        para,
                    );
                }
            }
        }
        if let Some(h) = &hint {
            let row = t.node(
                b,
                "Box",
                &format!("\"flexDirection\":\"row\",\"gap\":{:.1},\"alignItems\":\"stretch\"", v(12.0 * k)),
                "",
            );
            t.node(
                row,
                "Box",
                &format!(
                    "\"size\":{{\"width\":{:.1}}},\"background\":\"$accent\",\"borderRadius\":1",
                    v(2.5 * k).max(1.0)
                ),
                "",
            );
            t.text(
                row,
                &format!("\"flexShrink\":1,\"fontSize\":{:.1},\"color\":\"$muted\",\"lineHeight\":1.3", size(19.0 * d)),
                h,
            );
        }
    }
    // (the controller bar, a root of its own the host draws over its page (Surface::ScreenOverHost). With the keys and
    //  the pad (their caps or glyphs, the renderer's glyphs), as the Launcher's hints; none with the pointer. Each hint
    //  its key cap, then its label)
    // (the compact hint with the key bound, or the pad's Y; none with the keys' look and no key bound)
    let compact =
        (f.pad || f.compact_key.is_some()).then(|| ("compact", tr(if f.compact { "Full size" } else { "Compact" })));
    let builtin: Vec<(&str, String)> = if !f.hosted {
        vec![("back", tr("Close"))]
    } else if f.typing {
        vec![("confirm", tr("Set")), ("back", tr("Put back"))]
    } else if f.dropdown {
        [Some(("updown", tr("Choose"))), Some(("confirm", tr("Select"))), Some(("back", tr("Back"))), compact]
            .into_iter()
            .flatten()
            .collect()
    } else {
        [
            Some(("updown", tr("Choose"))),
            Some(("leftright", tr("Change"))),
            Some(("confirm", tr("Select"))),
            Some(("tabs", tr("Tabs"))),
            Some(("back", tr("Back"))),
            compact,
        ]
        .into_iter()
        .flatten()
        .collect()
    };
    // (the page's own first (not while a text field is typed into or a dropdown is open: theirs are the engine's), then
    //  the built-in ones of the other actions)
    let own: &[(String, String, String)] = if f.typing || f.dropdown || !f.hosted { &[] } else { &f.hints };
    let mut prompts: Vec<(String, String, String)> = own.to_vec();
    for (a, l) in builtin {
        if !own.iter().any(|h| h.0 == a) {
            let key = if a == "compact" { f.compact_key.clone().unwrap_or_default() } else { String::new() };
            prompts.push((a.to_owned(), l, key));
        }
    }
    let over = t.node(0, "Box", r#""size":{"width":"100%","height":"100%"}"#, "");
    let strip = t.node(over, "Box", &bar_style(f, &v), "");
    for (action, label, key) in &prompts {
        let p = t.node(
            strip,
            "Box",
            &format!("\"flexDirection\":\"row\",\"alignItems\":\"center\",\"gap\":{:.1},\"flexShrink\":0", v(8.0 * d)),
            "",
        );
        t.node(
            p,
            "ButtonPrompt",
            &format!(
                "\"fontSize\":{:.1},\"fontWeight\":\"bold\",\"color\":\"$sandInk\",\"background\":\"$sand\",\"borderRadius\":\"$radius\",\"size\":{{\"height\":{h:.1}}},\"minSize\":{{\"width\":{h:.1}}},\"padding\":{{\"left\":{:.1},\"right\":{:.1}}},\"alignItems\":\"center\",\"justifyContent\":\"center\"",
                v(16.0 * d),
                v(6.0 * d),
                v(6.0 * d),
                h = v(30.0 * d)
            ),
            &if key.is_empty() {
                format!(",\"action\":\"{action}\"")
            } else {
                format!(",\"action\":\"{action}\",\"keyName\":{}", serde_json::Value::from(key.as_str()))
            },
        );
        t.text(p, &format!("\"fontSize\":{:.1},\"color\":\"$sand\"", v(19.0 * d)), label);
    }
    Built { tree: t, root, cards, over, ribbon }
}

/// The batch of the frame's line while it hosts no page, "The menu is starting." in the column, its root's id with it
/// (a tree of its own: UI leaves it out of a tick that hosts a page, so it is never drawn over one).
#[must_use]
pub fn build_line(f: &FrameIn) -> (String, u32) {
    let v = virtual_px(f);
    let m = f.screen();
    // (in the card, as the page is)
    let [x0, y0, x1, _] = m.page();
    let k = dp(m.unit) * m.density();
    let mut t = Tree::default();
    let root = t.node(0, "Box", r#""size":{"width":"100%","height":"100%"}"#, "");
    t.text(
        root,
        &format!(
            "{},\"fontSize\":{:.1},\"color\":\"$muted\"",
            place([v(x0 + 16.0 * k), v(y0 + 24.0 * k), v(x1 - x0 - 32.0 * k), v(40.0 * k)]),
            v(text_px(21.0 * dp(m.unit), f.compact))
        ),
        &crate::engine_text::text_in(&f.lang, "The menu is starting."),
    );
    (t.ops(), root)
}

/// How many presents the menu's page may take to show and to take the focus, at most: until then the frame shows as it
/// will (the page hosted, the keys' mode).
const OPENING: u32 = 30;

/// The frame's state between presents.
#[derive(Default)]
pub struct MenuFrame {
    shadow: Shadow,
    line: Shadow,
    shown: Option<FrameIn>,
    logo_sent: [bool; LOGOS.len()],
    /// The nodes shown, each one's style id, and the first style id never used.
    tree: Tree,
    styles: Vec<u32>,
    next_style: u32,
    /// The presents left of the menu's opening ([`OPENING`]).
    opening: u32,
}

impl MenuFrame {
    /// Whether the frame shows the page hosted, and the controller bar, at this present. The UI's asks are the last
    /// tick's, and older ones while the menu opens: the menu opens by a key or a button with its page ready, in the
    /// keys' mode (`Core`'s `host_page`), so its frame shows that from its first present, until the page has the focus.
    /// After, the bar only when it has something to say: the keys' or the pad's mode, a control focused.
    pub fn settle(&mut self, open: bool, hosted: bool, pointer: bool, focused: bool) -> (bool, bool) {
        if !open {
            self.opening = OPENING;
            return (false, false);
        }
        if hosted && focused {
            self.opening = 0;
        }
        if self.opening > 0 {
            self.opening -= 1;
            return (true, true);
        }
        (hosted, !pointer && focused)
    }

    /// One present: the frame for `now` (`None`: the menu is closed) made the UI's, its messages handed to `send`.
    pub fn tick(&mut self, now: Option<FrameIn>, send: &mut dyn FnMut(Msg)) {
        if now == self.shown {
            return;
        }
        let Some(f) = now else {
            self.shown = None;
            self.shadow = Shadow::default();
            self.line = Shadow::default();
            self.tree = Tree::default();
            for (sent, (_, src, _)) in self.logo_sent.into_iter().zip(LOGOS) {
                if sent {
                    send(Msg::ImageGone { mod_serial: SERIAL, src: Arc::from(src) });
                }
            }
            self.logo_sent = [false; LOGOS.len()];
            send(Msg::Gone(SERIAL));
            send(Msg::Gone(LINE_SERIAL));
            return;
        };
        let built = build(&f);
        // (the same nodes: their styles and texts changed alone, so what eases eases on)
        let mut mount = None;
        let mut ops = None;
        if self.shown.is_some() {
            ops = built.tree.restyle(&self.tree, &mut self.styles, &mut self.next_style);
        }
        if ops.is_none() {
            mount = Some((built.root, built.cards, built.over));
            let n = u32::try_from(built.tree.nodes.len()).unwrap_or(u32::MAX);
            self.styles = (1..=n).collect();
            self.next_style = n.saturating_add(1);
            ops = Some(built.tree.ops());
        }
        self.tree = built.tree;
        let Some(batch) = ops.and_then(|o| serde_json::from_str::<serde_json::Value>(&o).ok()) else { return };
        let mut changes = match self.shadow.commit(&batch, Grants::default(), &|_| Ok(())) {
            Ok(c) => c,
            Err(e) => {
                host_sys::log::warn(&format!("mods: UI: the menu's frame was refused: {e}"));
                self.shown = Some(f);
                return;
            }
        };
        if let Some(ribbon) = built.ribbon {
            let size = ribbon_size(&f);
            if mount.is_some() || self.shown.as_ref().map(ribbon_size) != Some(size) {
                changes.push(Change::Draw(ribbon, Arc::new(ribbon_draw(size))));
            }
        }
        if let Some((root, cards, over)) = mount {
            changes.push(Change::Mount(cards, Surface::MenuCards));
            changes.push(Change::Mount(root, Surface::Screen));
            changes.push(Change::Mount(over, Surface::ScreenOverHost));
        }
        if !changes.is_empty() {
            send(Msg::Batch { mod_serial: SERIAL, id: Arc::from(ID), name: Arc::from("Longshot"), changes });
        }
        let logo = usize::from(f.branded());
        if !self.logo_sent[logo] {
            self.logo_sent[logo] = true;
            let (id, src, _) = LOGOS[logo];
            if let Some((width, height, rgba)) = logo_pixels(logo) {
                send(Msg::Image { mod_serial: SERIAL, src: Arc::from(src), id, width, height, rgba });
            }
        }
        // (its line, laid out by the window, the unit, compact and the language alone: not sent again for the rest)
        let lined = |x: &FrameIn| (x.w, x.h, x.unit, x.safe, x.compact, x.lang.clone());
        if self.shown.as_ref().map(lined) != Some(lined(&f)) {
            let (ops, root) = build_line(&f);
            if let Ok(batch) = serde_json::from_str::<serde_json::Value>(&ops) {
                match self.line.commit(&batch, Grants::default(), &|_| Ok(())) {
                    Ok(mut changes) => {
                        changes.push(Change::Mount(root, Surface::Screen));
                        let (id, name) = (Arc::from(LINE_ID), Arc::from("Longshot"));
                        send(Msg::Batch { mod_serial: LINE_SERIAL, id, name, changes });
                    }
                    Err(e) => host_sys::log::warn(&format!("mods: UI: the menu's line was refused: {e}")),
                }
            }
        }
        self.shown = Some(f);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn input(hosted: bool, typing: bool, w: f32) -> FrameIn {
        FrameIn {
            w,
            h: 1080.0,
            unit: 1080.0 / 720.0 * 0.9,
            safe: 27.0,
            hosted,
            label: "Output resolution".into(),
            help: "The size of the picture.".into(),
            typing,
            version: "v3.0.0".into(),
            run_name: "a run's \"name\"".into(),
            lang: "en".into(),
            keys: false,
            compact: false,
            theme: 0,
            card_radius: None,
            compact_key: Some("Right Shift".into()),
            pad: false,
            dropdown: false,
            hints: Vec::new(),
        }
    }

    #[test]
    fn every_frame_is_a_batch_ui_takes() {
        for (hosted, typing, w) in
            [(false, false, 1920.0), (true, false, 1920.0), (true, true, 2560.0), (true, false, 900.0)]
        {
            for (pad, dropdown, compact) in
                [(false, false, false), (true, false, false), (true, true, false), (true, false, true)]
            {
                let f = FrameIn { keys: pad, dropdown, compact, ..input(hosted, typing, w) };
                for ops in [build(&f).tree.ops(), build_line(&f).0] {
                    let v: serde_json::Value = serde_json::from_str(&ops).unwrap();
                    Shadow::default().commit(&v, Grants::default(), &|_| Ok(())).unwrap();
                }
            }
        }
    }

    #[test]
    fn the_bar_and_the_page_show_as_they_will_from_the_frame_the_menu_opens() {
        let mut m = MenuFrame::default();
        assert_eq!(m.settle(false, false, true, false), (false, false), "closed");
        // (the asks still of before: the pointer's mode, no page, no focus)
        assert_eq!(m.settle(true, false, true, false), (true, true), "frame 0: the bar, the page's hints");
        assert_eq!(m.settle(true, true, true, false), (true, true), "until the page has the focus: no flash");
        assert_eq!(m.settle(true, true, false, true), (true, true), "the keys' mode: it stays");
        assert_eq!(m.settle(true, true, true, true), (true, false), "the pointer moved: it goes");
        assert_eq!(m.settle(false, true, true, true), (false, false));
        for _ in 0..OPENING {
            assert!(m.settle(true, false, true, false).1);
        }
        assert_eq!(m.settle(true, false, true, false), (false, false), "no page came: as it is");
        // (and drawn at its height at once: the first batch makes it so)
        let f = FrameIn { keys: true, ..input(true, false, 1920.0) };
        assert!(build(&f).tree.ops().contains("\"height\":48.0"));
    }

    #[test]
    fn a_pages_hints_come_first_and_replace_the_bars_own_of_their_action() {
        let f = FrameIn {
            keys: true,
            hints: vec![
                ("confirm".into(), "Change".into(), String::new()),
                ("key".into(), "Reset all".into(), "R".into()),
            ],
            ..input(true, false, 1920.0)
        };
        let ops = build(&f).tree.ops();
        let at = |t: &str| ops.find(t).unwrap_or_else(|| panic!("{t} in the bar"));
        assert!(at("\"Change\"") < at("\"Reset all\"") && at("\"Reset all\"") < at("\"Choose\""), "theirs first");
        assert!(!ops.contains("\"Select\""), "their confirm replaces the bar's");
        assert!(ops.contains("\"keyName\":\"R\""));
    }

    #[test]
    fn the_ribbon_and_display_wordmark_are_confined_to_the_modern_dark_header() {
        use game_ui::{core::Core, draw::batch, input::Input, style::rgba8};

        for compact in [false, true] {
            let f = FrameIn { compact, h: 810.0, unit: 1.0125, ..input(true, false, 1442.0) };
            let built = build(&f);
            assert!(built.ribbon.is_some());
            let nodes = &built.tree.nodes;
            assert_eq!(nodes.iter().filter(|n| n.def.contains(r#""font":"display""#)).count(), 1);

            let mut core = Core::new();
            MenuFrame::default().tick(Some(f.clone()), &mut |m| core.apply(m));
            let frame = core.tick(&Input::default(), 1442, 810).unwrap();
            let list = &frame.list;
            let mesh = list.batches.iter().find(|b| b.kind == batch::MESH).expect("the ribbon mesh");
            let clip = &list.clips[mesh.clip as usize].rect;
            assert!(clip[0] <= 0.0 && clip[1] <= 0.0 && clip[2] >= 1442.0 && clip[3] >= 3.0);
            assert_eq!(mesh.count, 30, "two triangles per colour");
            let edges = [0.0, 288.0, 577.0, 865.0, 1154.0, 1442.0];
            for (i, ([r, g, b], span)) in RIBBON.into_iter().zip(edges.windows(2)).enumerate() {
                let (l, r_edge) = (span[0], span[1]);
                let corners = [[l, 0.0], [r_edge, 0.0], [r_edge, 3.0], [l, 3.0]];
                for (j, corner) in [0, 1, 2, 0, 2, 3].into_iter().enumerate() {
                    let index = list.indices[mesh.first as usize + i * 6 + j] as usize;
                    let vertex = list.vertices[index];
                    assert_eq!(vertex.pos, corners[corner]);
                    assert_eq!(vertex.color, rgba8(r, g, b, 255));
                }
            }
            let other = build(&FrameIn { theme: 1, ..f });
            assert!(other.ribbon.is_none());
            let other = other.tree.ops();
            assert!(!other.contains(r#""font":"display""#));
            assert!(other.contains(LOGOS[0].1));
        }
    }

    #[test]
    fn only_a_banner_dialog_replaces_the_page_cards() {
        use game_ui::{
            core::{Core, Host},
            draw::root,
            input::Input,
        };

        let mut core = Core::new();
        let f = input(true, false, 1920.0);
        let mut host = Host { mod_id: "test".into(), surface: 1, ..Host::default() };
        f.screen().place_page(&mut host, 1.0);
        let tick = Input { host: Some(host), ..Input::default() };
        let frame = build(&f);
        MenuFrame::default().tick(Some(f), &mut |m| core.apply(m));
        let mut shadow = Shadow::default();
        let grants = Grants { settings: true, ..Grants::default() };
        for (dialog, batch) in [
            (false, serde_json::json!([["create", 1, "Box", null], ["mount", 1, "settings", null]])),
            (true, serde_json::json!([["set", 1, {"banner":true}]])),
            (false, serde_json::json!([["set", 1, {"banner":false}]])),
            (
                false,
                serde_json::json!([
                    ["unmount", 1],
                    ["create", 2, "Choice", {"banner":true, "name":"power", "label":"Exit", "options":["Quit"]}],
                    ["mount", 2, "settings", null]
                ]),
            ),
        ] {
            let changes = shadow.commit(&batch, grants, &|_| Ok(())).unwrap();
            core.apply(Msg::Batch { mod_serial: 1, id: Arc::from("test"), name: Arc::from("Test"), changes });
            let drawn = core.tick(&tick, 1920, 1080).unwrap();
            // Vulkan draws SCREEN first, then HOSTED and OVER_HOSTED, regardless of the roots' list order.
            let group = |id| drawn.roots.iter().find(|r| r.key == (u64::from(SERIAL) << 32 | u64::from(id)));
            assert!(drawn.roots.iter().any(|r| r.kind == root::HOSTED));
            assert_eq!(group(frame.root).unwrap().kind, root::SCREEN);
            assert_eq!(group(frame.over).unwrap().kind, root::OVER_HOSTED);
            assert_eq!(core.layout_of(SERIAL, frame.cards).is_some(), !dialog);
            if dialog {
                assert!(group(frame.cards).is_none());
            } else {
                let cards = group(frame.cards).unwrap();
                assert_eq!(cards.kind, root::SCREEN);
                assert!(cards.count > 0);
            }
        }
    }

    #[test]
    fn banner_tracks_the_host_on_each_resize_without_a_settling_frame() {
        use game_ui::{
            core::{Core, Host},
            draw::root,
            input::{Input, flag},
        };

        let page = serde_json::json!([
            ["create", 1, "Box", null],
            ["create", 2, "Tabs", {"titles":["Display", "Graphics", "Gameplay", "Audio"]}],
            ["create", 3, "Choice", {"banner":true, "name":"power", "label":"Exit", "options":["Quit"]}],
            ["insert", 1, 2, 0], ["insert", 1, 3, 0], ["mount", 1, "settings", null]
        ]);

        for compact in [false, true] {
            let mut core = Core::new();
            let mut frame = MenuFrame::default();
            let grants = Grants { settings: true, ..Grants::default() };
            let changes = Shadow::default().commit(&page, grants, &|_| Ok(())).unwrap();
            core.apply(Msg::Batch { mod_serial: 1, id: Arc::from("test"), name: Arc::from("Test"), changes });
            // Reverse direction several times while the same menu stays open.
            for w in [2560_u16, 1920, 1440, 1080, 1600, 3440, 1280, 2560] {
                let f = FrameIn { compact, ..input(true, false, f32::from(w)) };
                let m = f.screen();
                let pane = m.banner();
                let v = virtual_px(&f);
                frame.tick(Some(f.clone()), &mut |msg| core.apply(msg));
                let mut host = Host { mod_id: "test".into(), surface: 1, ..Host::default() };
                m.place_page(&mut host, 1.0);
                let tick = Input {
                    dt: 1.0 / 60.0,
                    flags: flag::MENU_OPEN | flag::HOSTED,
                    host: Some(host),
                    ..Input::default()
                };
                let drawn = core.tick(&tick, u32::from(w), 1080).unwrap();
                let bar = drawn.roots.iter().find(|r| r.kind == root::HOSTED_BAR).unwrap();
                assert_eq!(bar.rect, pane.tabs);
                let [tx, ty] = core.middle_of((1, 2)).unwrap();
                assert!(
                    (tx - m.w * 0.5).abs() <= 1.0 && (ty - pane.height * 0.5).abs() <= 1.0,
                    "tabs at {tx}, {ty} for {w}"
                );
                let [ex, ey] = core.middle_of((1, 3)).unwrap();
                assert!(
                    (pane.action[0]..pane.action[2]).contains(&ex) && (ey - pane.height * 0.5).abs() <= 1.0,
                    "Exit at {ex}, {ey} for {w}"
                );
                let nodes = &frame.tree.nodes;
                let layout = |id| core.layout_of(SERIAL, id).unwrap();
                let name = nodes.iter().find(|n| n.text.as_deref() == Some(f.version.as_str())).unwrap().parent;
                let image = nodes.iter().position(|n| n.ty == "Image").unwrap();
                let logo = nodes[image].parent;
                let banner = nodes[usize::try_from(name - 1).unwrap()].parent;
                assert_eq!(banner, nodes[usize::try_from(logo - 1).unwrap()].parent);
                let [_, _, width, height] = layout(banner);
                assert!((width - v(m.w)).abs() <= 1.0, "banner width {width} at {w}");
                assert!((height - v(pane.tabs[3])).abs() <= 1.0);
                let [_, _, icon, _] = layout(u32::try_from(image + 1).unwrap());
                assert!((icon - v(pane.logo_size)).abs() <= 1.0, "logo width {icon} at {w}");
                let [x, _, brand, _] = layout(logo);
                assert!((x - v(m.safe)).abs() <= 1.0 && x + brand <= v(pane.tabs[0]) + 1.0);
                let [x, _, text, _] = layout(name);
                assert!(x >= v(pane.tabs[2]) - 1.0, "build overlaps the tabs at {w}");
                assert!(
                    (x + text - v(pane.build_right)).abs() <= 1.0,
                    "build at {x} + {text} detached from Exit at {w}"
                );
            }
        }
    }

    #[test]
    fn the_builds_name_stays_right_of_the_tabs_and_in_the_banner() {
        // (the banner's right box, the build's name: at its right end, as wide as it may be, left of its margin)
        for w in [900.0, 1251.0, 1442.0, 1920.0, 2560.0, 3440.0, 5120.0] {
            for compact in [false, true] {
                let f = FrameIn {
                    compact,
                    run_name: "#3552 0e57297a2: Dynamic res. target in Upscaling".into(),
                    ..input(true, false, w)
                };
                let (v, m) = (virtual_px(&f), f.screen());
                let built = build(&f);
                let def = |n: &str| -> serde_json::Value { serde_json::from_str(&format!("{{{n}}}")).unwrap() };
                let right = built
                    .tree
                    .nodes
                    .iter()
                    .map(|n| def(&n.def))
                    .find(|d| d["alignItems"] == "end" && d["flexDirection"] == "column")
                    .expect("the build's name's box");
                let (most, margin) =
                    (right["maxSize"]["width"].as_f64().unwrap(), right["margin"]["right"].as_f64().unwrap());
                #[allow(clippy::cast_possible_truncation, reason = "virtual px")]
                let left = v(m.w) - v(m.safe) - margin as f32 - most as f32;
                assert!(
                    left >= v(m.banner().tabs[2]) - 0.5,
                    "{w} wide, compact {compact}: its left {left} in the tabs' room"
                );
                let at = built.tree.ops();
                assert!(at.contains("\"maxLines\":2"), "the run's name in two lines at most: {at}");
            }
        }
    }

    #[test]
    fn the_cards_colours_shape_and_text_in_both_sizes() {
        let ops = |compact| build(&FrameIn { compact, ..input(true, false, 1920.0) }).tree.ops();
        let (full, compact) = (ops(false), ops(true));
        assert_eq!(full.matches("\"background\":\"$card\"").count(), 2, "the page's card and the help's");
        assert_eq!(compact.matches("\"background\":\"$cardCompact\"").count(), 2);
        for (theme, r) in [(0, "19.0"), (1, "8.0"), (2, "19.0")] {
            let ops = build(&FrameIn { theme, ..input(true, false, 1920.0) }).tree.ops();
            assert_eq!(ops.matches(&format!("\"borderRadius\":{r}")).count(), 2, "theme {theme}: its corners");
        }
        assert!(full.contains("\"width\":768.0"), "two fifths: {full}");
        assert!(compact.contains("\"width\":480.0,\"height\":540.0"), "a quarter, half the height: {compact}");
        assert!(full.contains("\"fontSize\":21.0") && compact.contains("\"fontSize\":13.1"), "the help's text smaller");
    }

    #[test]
    fn the_hint_says_the_other_size() {
        let ops = |compact| build(&FrameIn { keys: true, compact, ..input(true, false, 1920.0) }).tree.ops();
        assert!(ops(false).contains("\"action\":\"compact\"") && ops(false).contains("\"Compact\""));
        assert!(ops(true).contains("\"Full size\""));
    }

    #[test]
    fn the_compact_hint_shows_the_key_bound_and_the_pads_y_with_none() {
        let ops = |compact_key: Option<&str>, pad| {
            let f =
                FrameIn { keys: true, compact_key: compact_key.map(str::to_owned), pad, ..input(true, false, 1920.0) };
            build(&f).tree.ops()
        };
        assert!(ops(Some("F3"), false).contains("\"action\":\"compact\",\"keyName\":\"F3\""), "the key bound");
        assert!(!ops(None, false).contains("\"action\":\"compact\""), "no key bound: no compact hint for the keys");
        assert!(ops(None, true).contains("\"action\":\"compact\""), "the pad's Y still makes it compact");
    }

    #[test]
    fn the_mode_compact_and_a_text_alone_restyle_the_frame() {
        let mut m = MenuFrame::default();
        let mut sent = Vec::new();
        let base = || input(true, false, 1920.0);
        m.tick(Some(base()), &mut |x| sent.push(x));
        for f in [
            FrameIn { keys: true, ..base() },
            FrameIn { keys: true, compact: true, ..base() },
            FrameIn { keys: true, compact: true, help: "Another.".into(), ..base() },
            FrameIn { keys: true, ..base() },
            base(),
        ] {
            sent.clear();
            m.tick(Some(f), &mut |x| sent.push(x));
            let frame = sent.iter().find_map(|x| match x {
                Msg::Batch { mod_serial: SERIAL, changes, .. } => Some(changes),
                _ => None,
            });
            assert!(frame.is_some_and(|c| !c.iter().any(|c| matches!(c, Change::Reset))), "no reset: what eases eases");
        }
    }

    #[test]
    fn warning_help_paragraphs_render_as_amber_callout_rows() {
        let mut f = input(true, false, 1920.0);
        f.help = "4 generated frames between each real frame.\n[Real]  +  +  +  +  [Real]\n\n! 60 x 5 = 300 FPS exceeds your 120 Hz display.\n\n> 40 -> 120 FPS (3x): even pacing.".into();
        let ops = build(&f).tree.ops();
        let v: serde_json::Value = serde_json::from_str(&ops).unwrap();
        Shadow::default().commit(&v, Grants::default(), &|_| Ok(())).unwrap();
        assert!(ops.contains("\"$warn\""), "warning callout should use $warn token");
        assert!(ops.contains("\"$accent\""), "info callout should use $accent token");
        assert!(ops.contains("[Real]  +  +  +  +  [Real]"), "cadence line preserved");
        assert!(ops.contains("60 x 5 = 300 FPS exceeds"), "warning body preserved");
        assert!(!ops.contains("! 60 x 5"), "leading '! ' prefix should be stripped");
        assert!(ops.contains("40 -> 120 FPS (3x): even pacing."), "info body preserved");
        assert!(!ops.contains("> 40 -> 120"), "leading '> ' prefix should be stripped");
    }

    #[test]
    fn the_frame_is_sent_again_only_on_a_change_and_goes_when_the_menu_closes() {
        let mut m = MenuFrame::default();
        let mut sent = Vec::new();
        m.tick(Some(input(true, false, 1920.0)), &mut |x| sent.push(x));
        assert_eq!(sent.len(), 3, "the frame, its logo and its line");
        sent.clear();
        m.tick(Some(input(true, false, 1920.0)), &mut |x| sent.push(x));
        assert!(sent.is_empty());
        m.tick(Some(FrameIn { theme: 1, ..input(true, false, 1920.0) }), &mut |x| sent.push(x));
        assert!(sent.iter().any(|msg| matches!(msg, Msg::Image { src, .. } if src.as_ref() == LOGOS[0].1)));
        sent.clear();
        m.tick(Some(input(true, false, 1920.0)), &mut |x| sent.push(x));
        assert!(!sent.iter().any(|msg| matches!(msg, Msg::Image { .. })));
        sent.clear();
        m.tick(None, &mut |x| sent.push(x));
        assert!(matches!(&sent[..], [
            Msg::ImageGone { mod_serial: SERIAL, src: legacy },
            Msg::ImageGone { mod_serial: SERIAL, src: modern },
            Msg::Gone(SERIAL), Msg::Gone(LINE_SERIAL),
        ] if legacy.as_ref() == LOGOS[0].1 && modern.as_ref() == LOGOS[1].1));
    }
}
