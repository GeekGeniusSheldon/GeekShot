//! A laid-out root to its draw list (the renderer's contract, [`crate::draw`]): each node's shadow, fill, border and
//! corners, its kind's own look (a Text's glyphs, a Slider's track, a window's title bar ...), clips for what
//! scrolls and what asks to be cut, opacity carried down, all in target pixels. Beside the list, what the input acts on
//! next: each control's place ([`Hit`]), a List's items that show, the sizes `onLayout` asked for.

use std::sync::Arc;

use std::collections::HashMap;

use crate::anim::{Look, NodeAnim, prop};
use crate::atlas::Atlas;
use crate::doc::ModDoc;
use crate::draw::{DrawList, Quad, Texture, Transform, quad};
use crate::layout::{Laid, RootLayout, TAB_STRIP, TITLE_BAR, TextCache};
use crate::ops::{Action, Fit, Kind, NodeProps, want};
use crate::style::{Color, ColorToken, Direction, Theme};
use crate::text::{self, Editor, Fonts, TextAlign, TextStyle};
use crate::widgets::{Key, Widgets, list_range};

/// A control the input can reach, where it was drawn.
#[derive(Debug, Clone)]
pub struct Hit {
    /// Its mod's serial.
    pub serial: u32,
    /// Its mod's node id.
    pub id: u32,
    /// Its kind.
    pub kind: Kind,
    /// Its box, target px: left, top, right, bottom.
    pub rect: [f32; 4],
    /// What of it shows (its Scrolls' views): empty when none.
    pub visible: [f32; 4],
    /// Its props.
    pub props: Arc<NodeProps>,
    /// The Scrolls and Lists it scrolls in, innermost first (a slot filler's: then its slot's).
    pub scrollers: Vec<Key>,
}

/// A Slot as painted: its id, its box and what of it shows (pixels), and the Scrolls it is in.
pub type SlotPlace = (u32, [f32; 4], [f32; 4], Vec<Key>);

/// What a root painted, besides its list.
#[derive(Debug, Default)]
pub struct Painted {
    /// The draw list.
    pub list: DrawList,
    /// Its controls, the Scrolls and Lists and Canvases too, in paint order (the last on top).
    pub hits: Vec<Hit>,
    /// Each List's items that show: (its id, first, last).
    pub ranges: Vec<(u32, u32, u32)>,
    /// Each node with `onLayout`: its id and size, virtual px.
    pub sizes: Vec<(u32, [f32; 2])>,
    /// Each Scroll's and List's view and content heights, virtual px (to hold its offset to its ends).
    pub extents: Vec<(u32, [f32; 2], [f32; 2])>,
    /// Each Slot: its id, its box and what of it shows (pixels), and the Scrolls it is in.
    pub slots: Vec<SlotPlace>,
    /// The top Tabs' titles drawn in the host's banner (`PaintCx::bar`; empty: none), a list of their own.
    pub bar: DrawList,
}

/// What painting reads.
pub struct PaintCx<'a> {
    /// The theme.
    pub theme: &'a Theme,
    /// The fonts.
    pub fonts: &'a mut Fonts,
    /// The glyphs.
    pub atlas: &'a mut Atlas,
    /// The Texts' layouts.
    pub texts: &'a mut TextCache,
    /// Target px per virtual px.
    pub scale: f32,
    /// Where the root's top-left is, target px.
    pub origin: [f32; 2],
    /// The behaviour state.
    pub widgets: &'a Widgets,
    /// The control with the focus (its id), and whether its ring shows (the controller's, the keys').
    pub focus: Option<(u32, bool)>,
    /// The TextInput being typed into, and its editor.
    pub editor: Option<(u32, &'a mut Editor)>,
    /// The caret shows this present.
    pub caret_on: bool,
    /// The controller's glyphs (`MkwUiInput.glyphs`).
    pub glyphs: u32,
    /// The window's title (its mod's name with the window's), when the root is a window.
    pub title: Option<String>,
    /// The hosted page's top Tabs (its id) and the host's banner (target px): its titles are drawn there, into
    /// [`Painted::bar`], and its hit is the banner.
    pub bar: Option<(u32, [f32; 4])>,
    /// The nodes animating, by their keys: what each shows now.
    pub looks: &'a HashMap<Key, NodeAnim>,
}

fn fade(c: [f32; 4], a: f32) -> [f32; 4] {
    [c[0] * a, c[1] * a, c[2] * a, c[3] * a]
}

struct P<'a, 'b> {
    cx: &'b mut PaintCx<'a>,
    doc: &'b ModDoc,
    lay: &'b RootLayout,
    kids: Vec<Vec<usize>>,
    out: Painted,
}

fn rect(x0: f32, y0: f32, x1: f32, y1: f32) -> [f32; 4] {
    [x0, y0, x1, y1]
}

impl P<'_, '_> {
    /// A rounded rect: its fill, and its border (`border.0` the widths, left, top, right, bottom) inside its edge.
    fn shape(&mut self, r: [f32; 4], fill: [f32; 4], radii: [f32; 4], border: ([f32; 4], [f32; 4]), clip: u32) {
        if fill[3] <= 0.0 && (border.0.iter().all(|w| *w <= 0.0) || border.1[3] <= 0.0) {
            return;
        }
        self.out.list.quad(
            Quad {
                rect: r,
                color: fill,
                border_color: border.1,
                border: border.0,
                radii,
                kind: quad::SHAPE,
                clip,
                ..Quad::default()
            },
            Texture::None,
        );
    }

    #[allow(clippy::too_many_arguments)] // (a label's text, box, font, colour and clip: the widgets' one way to draw a line)
    fn label(&mut self, s: &str, r: [f32; 4], size: f32, weight: f32, color: [f32; 4], align: TextAlign, clip: u32) {
        if s.is_empty() || color[3] <= 0.0 {
            return;
        }
        let st = TextStyle {
            size,
            weight,
            line_height: 1.2,
            align,
            wrap: false,
            max_lines: Some(1),
            ..TextStyle::default()
        };
        let scale = self.cx.scale;
        let mut l = text::layout(self.cx.fonts, s, &st, scale);
        let w = (r[2] - r[0]) / scale;
        l.break_lines(Some(w.max(0.0)));
        let (_, h) = l.size();
        let y = r[1] + ((r[3] - r[1]) - h * scale) * 0.5;
        text::paint(&l, [r[0], y.round()], r[2] - r[0], color, clip, self.cx.atlas, &mut self.out.list);
    }

    /// A node and its children, moved and scaled as its `translate` and `scale` say (an animation's now, if it
    /// animates).
    fn node(&mut self, i: usize, shift: [f32; 2], alpha: f32, clip: u32, scrollers: &[Key]) {
        let Some(n) = self.lay.nodes.get(i) else { return };
        let look = self.cx.looks.get(&(self.doc.serial, n.id)).map(|a| a.out);
        let vis = &n.computed.visual;
        let (tr, sc) = look.map_or((vis.translate, vis.scale), |l| (l.translate(), l.scale()));
        if tr == [0.0, 0.0] && (sc - 1.0).abs() < 1e-6 {
            self.body(i, shift, alpha, clip, scrollers, look);
            return;
        }
        let (s, o, v) = (self.cx.scale, self.cx.origin, n.rect);
        let about = [o[0] + (v[0] - shift[0] + v[2] * 0.5) * s, o[1] + (v[1] - shift[1] + v[3] * 0.5) * s];
        let t = Transform { about, scale: sc, translate: [tr[0] * s, tr[1] * s], alpha: 1.0 };
        let (marks, hits) = (self.out.list.marks(), self.out.hits.len());
        self.body(i, shift, alpha, clip, scrollers, look);
        self.out.list.transform_since(marks, &t);
        for h in self.out.hits.iter_mut().skip(hits) {
            h.rect = t.rect(h.rect);
            h.visible = t.rect(h.visible);
        }
    }

    #[allow(clippy::too_many_lines)]
    fn body(&mut self, i: usize, shift: [f32; 2], alpha: f32, clip: u32, scrollers: &[Key], look: Option<Look>) {
        let Some(n) = self.lay.nodes.get(i).cloned() else { return };
        let Laid { id, kind, rect: v, computed: c, inh, props, border, padding, .. } = n;
        let value = |p: usize, own: [f32; 4]| look.map_or(own, |l| l.0[p]);
        if c.layout.display == taffy::style::Display::None {
            return;
        }
        let s = self.cx.scale;
        let o = self.cx.origin;
        let x0 = o[0] + (v[0] - shift[0]) * s;
        let y0 = o[1] + (v[1] - shift[1]) * s;
        let r = rect(x0, y0, x0 + v[2] * s, y0 + v[3] * s);
        let a = alpha * look.map_or(c.visual.opacity, |l| l.opacity());
        if a <= 0.0 {
            return;
        }
        let rtl = inh.direction == Direction::Rtl;
        let radii = c.visual.radius.map(|x| x * s);
        let theme = self.cx.theme;
        let key: Key = (self.doc.serial, id);
        if props.want & want::LAYOUT != 0 {
            self.out.sizes.push((id, [v[2], v[3]]));
        }
        // (its shadow, then its fill and border)
        if let Some((sh, col)) = c.visual.shadow {
            let dx = sh.x * s;
            let sp = sh.spread * s;
            self.out.list.quad(
                Quad {
                    rect: rect(r[0] + dx - sp, r[1] + sh.y * s - sp, r[2] + dx + sp, r[3] + sh.y * s + sp),
                    color: fade(col, a),
                    radii,
                    blur: sh.blur * 0.5 * s,
                    kind: quad::SHADOW,
                    clip,
                    ..Quad::default()
                },
                Texture::None,
            );
        }
        // (its border's widths, taffy's left, right, top, bottom, as the quad's left, top, right, bottom)
        let bw = [border[0] * s, border[2] * s, border[1] * s, border[3] * s];
        let (fill, edge) =
            (value(prop::BACKGROUND, c.visual.background), value(prop::BORDER_COLOR, c.visual.border_color));
        if let Some((g, centre)) = c.visual.gradient {
            // (its fill is the gradient's outer colour: one quad, then the border alone)
            let reach = (g.radius * s).max(1.0);
            self.out.list.quad(
                Quad {
                    rect: r,
                    uv: [r[0] + (r[2] - r[0]) * g.x, r[1] + (r[3] - r[1]) * g.y, reach, reach],
                    color: fade(fill, a),
                    border_color: fade(centre, a),
                    radii,
                    kind: quad::GRADIENT,
                    clip,
                    ..Quad::default()
                },
                Texture::None,
            );
            self.shape(r, [0.0; 4], radii, (bw, fade(edge, a)), clip);
        } else {
            self.shape(r, fade(fill, a), radii, (bw, fade(edge, a)), clip);
        }
        let ink = fade(value(prop::COLOR, inh.color), a);
        let accent = fade(c.visual.accent, a);
        let inside = rect(r[0] + bw[0], r[1] + bw[1], r[2] - bw[2], r[3] - bw[3]);
        let focused = self.cx.focus.is_some_and(|(f, _)| f == id);
        let col = |t: ColorToken| fade(theme.color(Color::Token(t)), a);
        if kind.focusable() || matches!(kind, Kind::Scroll | Kind::List | Kind::Canvas) {
            let mut visible = r;
            for sid in scrollers {
                if let Some(h) = self.out.hits.iter().find(|h| (h.serial, h.id) == *sid) {
                    visible = crate::draw::intersect(visible, h.visible);
                }
            }
            self.out.hits.push(Hit {
                serial: self.doc.serial,
                id,
                kind,
                rect: r,
                visible,
                props: Arc::clone(&props),
                scrollers: scrollers.to_vec(),
            });
        }
        let input = matches!(kind, Kind::Slider | Kind::Choice | Kind::Keybind | Kind::TextInput);
        // (an input with no fill or border of its own sits in a well: sunken, bordered, its border the focus colour
        // while it has the focus, so every input reads as one at a glance)
        let well = input && fill[3] <= 0.0 && bw.iter().all(|w| *w <= 0.0);
        if well {
            let wr = if radii.iter().all(|x| *x <= 0.0) {
                [theme.size(crate::style::SizeToken::Radius) * s; 4]
            } else {
                radii
            };
            let edge = col(if focused { ColorToken::Focus } else { ColorToken::Border });
            self.shape(r, col(ColorToken::SurfaceSunken), wr, ([2.0 * s; 4], edge), clip);
        }
        // (a control with the focus: its row's faint fill under its content, the ring over it)
        if focused && self.cx.focus.is_some_and(|(_, ring)| ring) && input {
            self.shape(r, col(ColorToken::Hover), radii, ([0.0; 4], [0.0; 4]), clip);
        }
        let bar =
            self.cx.bar.filter(|b| kind == Kind::Tabs && b.0 == id).map(|b| bar_span(b.1, props.options.len(), s));
        if let (Some(b), Some(h)) = (bar, self.out.hits.last_mut()) {
            (h.rect, h.visible) = (b, b);
        }
        match kind {
            Kind::Text => {
                if let Some(e) = self.cx.texts.get(&(self.doc.serial, id)) {
                    let padx = padding[0] * s;
                    let pady = padding[2] * s;
                    text::paint(
                        &e.layout,
                        [inside[0] + padx, (inside[1] + pady).round()],
                        inside[2] - inside[0] - (padding[0] + padding[1]) * s,
                        ink,
                        clip,
                        self.cx.atlas,
                        &mut self.out.list,
                    );
                }
            }
            Kind::Image | Kind::Icon if kind == Kind::Image || props.src.is_some() => {
                // (an Icon of an item: the game's picture of it, in the icon's square)
                let img = props.src.as_ref().and_then(|src| self.doc.images.get(src));
                let fit = if kind == Kind::Icon { Fit::Contain } else { props.fit };
                let tint = props.tint.map_or([a, a, a, a], |t| fade(theme.color(t), a));
                match img {
                    Some(im) if im.width > 0 && im.height > 0 => {
                        #[allow(clippy::cast_precision_loss)]
                        let (iw, ih) = (im.width as f32, im.height as f32);
                        let (bw, bh) = (r[2] - r[0], r[3] - r[1]);
                        let (dw, dh) = match fit {
                            Fit::Fill => (bw, bh),
                            Fit::None => (iw * s, ih * s),
                            Fit::Contain | Fit::Cover => {
                                let k =
                                    if fit == Fit::Contain { (bw / iw).min(bh / ih) } else { (bw / iw).max(bh / ih) };
                                (iw * k, ih * k)
                            }
                        };
                        let dx = r[0] + (bw - dw) * 0.5;
                        let dy = r[1] + (bh - dh) * 0.5;
                        let cut = self.out.list.clip(clip, r, radii);
                        self.out.list.quad(
                            Quad {
                                rect: rect(dx, dy, dx + dw, dy + dh),
                                uv: [0.0, 0.0, 1.0, 1.0],
                                color: tint,
                                radii,
                                kind: quad::IMAGE,
                                clip: cut,
                                ..Quad::default()
                            },
                            Texture::Image(im.id),
                        );
                    }
                    // (its place while it loads, or when it cannot be read; an item's icon an empty place)
                    _ if kind == Kind::Icon => {}
                    _ => self.shape(r, col(ColorToken::SurfaceSunken), radii, ([0.0; 4], [0.0; 4]), clip),
                }
            }
            Kind::Slot => {
                let mut visible = r;
                for sk in scrollers {
                    if let Some(h) = self.out.hits.iter().find(|h| (h.serial, h.id) == *sk) {
                        visible = crate::draw::intersect(visible, h.visible);
                    }
                }
                if let Some(c) = self.out.list.clips.get(clip as usize)
                    && clip != 0
                {
                    visible = crate::draw::intersect(visible, c.rect);
                }
                self.out.slots.push((id, r, visible, scrollers.to_vec()));
            }
            Kind::Icon => {
                if let Some(ix) = props.icon {
                    let ink = props.tint.map_or(ink, |t| fade(theme.color(t), a));
                    crate::icons::paint(usize::from(ix), r, ink, clip, &mut self.out.list);
                }
            }
            Kind::Slider => {
                let span = if props.max > props.min { props.max - props.min } else { 1.0 };
                let value = self.cx.widgets.pending.get(&key).copied().unwrap_or(props.value);
                #[allow(clippy::cast_possible_truncation)]
                let share = (((value - props.min) / span).clamp(0.0, 1.0)) as f32;
                let h = r[3] - r[1];
                let th = (h * 0.2).max(2.0);
                let mid = (r[1] + r[3]) * 0.5;
                let pad = h * 0.4;
                // (its value's text at its end: its own text of the step, or the number and its unit)
                let text = slider_text(&props, value);
                let room = if text.is_some() { (r[2] - r[0]) * 0.3 } else { 0.0 };
                let (tr0, tr1) = if rtl { (r[0] + pad + room, r[2] - pad) } else { (r[0] + pad, r[2] - pad - room) };
                if let Some(t) = &text {
                    let tb =
                        if rtl { rect(r[0], r[1], r[0] + room, r[3]) } else { rect(r[2] - room, r[1], r[2], r[3]) };
                    // (its end, so the values of the rows line up on their last digit)
                    let tb = if rtl {
                        rect(tb[0] + pad, tb[1], tb[2], tb[3])
                    } else {
                        rect(tb[0], tb[1], tb[2] - pad, tb[3])
                    };
                    self.label(
                        t,
                        tb,
                        inh.font_size,
                        400.0,
                        ink,
                        if rtl { TextAlign::Start } else { TextAlign::End },
                        clip,
                    );
                }
                let track = rect(tr0, mid - th * 0.5, tr1, mid + th * 0.5);
                let tw = track[2] - track[0];
                let at = if rtl { track[2] - tw * share } else { track[0] + tw * share };
                self.shape(track, col(ColorToken::Border), [th * 0.5; 4], ([0.0; 4], [0.0; 4]), clip);
                let fill =
                    if rtl { rect(at, track[1], track[2], track[3]) } else { rect(track[0], track[1], at, track[3]) };
                self.shape(fill, accent, [th * 0.5; 4], ([0.0; 4], [0.0; 4]), clip);
                let k = h * 0.22;
                self.shape(rect(at - k, mid - k, at + k, mid + k), accent, [k; 4], ([0.0; 4], [0.0; 4]), clip);
            }
            Kind::Choice => {
                #[allow(clippy::cast_possible_truncation)]
                let at = props.value as i64;
                let idx = usize::try_from(at).unwrap_or(0);
                let t = props.options.get(idx).map_or("", |o| &**o).to_string();
                let h = r[3] - r[1];
                self.label(
                    "\u{2039}",
                    rect(r[0], r[1] - 3.0 * s, r[0] + h, r[3] - 3.0 * s),
                    inh.font_size * 1.4,
                    700.0,
                    accent,
                    TextAlign::Center,
                    clip,
                );
                self.label(
                    "\u{203A}",
                    rect(r[2] - h, r[1] - 3.0 * s, r[2], r[3] - 3.0 * s),
                    inh.font_size * 1.4,
                    700.0,
                    accent,
                    TextAlign::Center,
                    clip,
                );
                self.label(
                    &t,
                    rect(r[0] + h, r[1], r[2] - h, r[3]),
                    inh.font_size,
                    inh.font_weight,
                    ink,
                    TextAlign::Center,
                    clip,
                );
            }
            Kind::Keybind => {
                let waiting = self.cx.widgets.listening == Some(key);
                let t =
                    if waiting { "Press a key".to_string() } else { props.text.as_deref().unwrap_or("-").to_string() };
                if !well {
                    self.shape(inside, col(ColorToken::SurfaceSunken), radii, ([0.0; 4], [0.0; 4]), clip);
                }
                self.label(
                    &t,
                    inside,
                    inh.font_size,
                    700.0,
                    if waiting { accent } else { ink },
                    TextAlign::Center,
                    clip,
                );
            }
            Kind::TextInput => {
                if !well {
                    self.shape(inside, col(ColorToken::SurfaceSunken), radii, ([0.0; 4], [0.0; 4]), clip);
                }
                let cut = self.out.list.clip(clip, inside, radii);
                let pad = 12.0 * s;
                let tr = rect(inside[0] + pad, inside[1], inside[2] - pad, inside[3]);
                let editing = matches!(&self.cx.editor, Some((e, _)) if *e == id);
                if editing {
                    let caret = if self.cx.caret_on { Some(accent) } else { None };
                    let sel = fade(theme.color(Color::Token(ColorToken::Selected)), 0.45 * a);
                    let top = tr[1] + ((tr[3] - tr[1]) - inh.font_size * 1.3 * s).max(0.0) * 0.5;
                    if let Some((_, ed)) = self.cx.editor.as_mut() {
                        ed.paint(
                            [tr[0], top.round()],
                            tr[2] - tr[0],
                            ink,
                            caret,
                            sel,
                            cut,
                            self.cx.atlas,
                            &mut self.out.list,
                        );
                    }
                } else {
                    let value = props.text.as_deref().unwrap_or("");
                    let (t, c2) = if value.is_empty() {
                        (props.placeholder.as_deref().unwrap_or(""), col(ColorToken::Muted))
                    } else {
                        (value, ink)
                    };
                    let t = t.to_string();
                    self.label(
                        &t,
                        tr,
                        inh.font_size,
                        inh.font_weight,
                        c2,
                        TextAlign::Center, // (editing, the caret's line starts at the start; at rest, a value is centred as a Choice's)
                        cut,
                    );
                }
            }
            Kind::ButtonPrompt => {
                let t = prompt_text(props.action, props.key_name.as_deref(), self.cx.glyphs);
                let cap = col(ColorToken::SurfaceRaised);
                let edge = col(ColorToken::Border);
                self.shape(r, cap, [(r[3] - r[1]) * 0.25; 4], ([1.0f32.max(s); 4], edge), clip);
                self.label(t, r, inh.font_size * 0.8, 700.0, ink, TextAlign::Center, clip);
            }
            Kind::Canvas => {
                if let Some(d) = self.doc.nodes.get(&id).and_then(|n| n.draw.clone()) {
                    let cut = self.out.list.clip(clip, r, radii);
                    let images = &self.doc.images;
                    let image = |src: &str| images.get(src).map(|i| (i.id, i.width, i.height));
                    crate::canvas::paint(
                        &d,
                        [r[0], r[1]],
                        s,
                        cut,
                        ink,
                        theme,
                        self.cx.fonts,
                        self.cx.atlas,
                        &image,
                        &mut self.out.list,
                    );
                }
            }
            Kind::Window => {
                let bar = rect(r[0], r[1], r[2], r[1] + TITLE_BAR * s);
                let top_radii = [radii[0], radii[1], 0.0, 0.0];
                self.shape(bar, col(ColorToken::SurfaceRaised), top_radii, ([0.0; 4], [0.0; 4]), clip);
                let pad = 18.0 * s;
                let title =
                    self.cx.title.clone().or_else(|| props.title.as_deref().map(str::to_string)).unwrap_or_default();
                let tb = rect(bar[0] + pad, bar[1], bar[2] - bar[3] + bar[1] - pad, bar[3]);
                self.label(&title, tb, 27.0, 700.0, col(ColorToken::InkBright), TextAlign::Start, clip);
                let close = rect(bar[2] - (bar[3] - bar[1]), bar[1], bar[2], bar[3]);
                self.label("\u{00D7}", close, 32.0, 400.0, col(ColorToken::Muted), TextAlign::Center, clip);
            }
            Kind::Tabs => {
                let tab = self.cx.widgets.tab_of(key, &props);
                let n = props.options.len().max(1);
                // (the hosted page's top Tabs: its titles across the host's banner, in a list of their own, unclipped)
                let (inside, strip, clip) = match bar {
                    Some(b) => (b, b[3] - b[1], 0),
                    None => (inside, TAB_STRIP * s, clip),
                };
                if let Some(b) = bar {
                    std::mem::swap(&mut self.out.list, &mut self.out.bar);
                    // (the tab keys' caps either side, as the menu's own banner shows them)
                    let caps = if self.cx.glyphs == 0 { ["Q", "E"] } else { ["LB", "RB"] };
                    let (cw, ch, room) = (40.0 * s, 32.0 * s, 16.0 * s);
                    let my = (b[1] + b[3]) * 0.5;
                    for (i, cap) in caps.into_iter().enumerate() {
                        let x = if i == 0 { b[0] - room - cw } else { b[2] + room };
                        let r = rect(x, my - ch * 0.5, x + cw, my + ch * 0.5);
                        self.shape(
                            r,
                            col(ColorToken::SurfaceRaised),
                            [6.0 * s; 4],
                            ([1.0f32.max(s); 4], col(ColorToken::Border)),
                            0,
                        );
                        self.label(cap, r, 18.0, 700.0, ink, TextAlign::Center, 0);
                    }
                }
                #[allow(clippy::cast_precision_loss)]
                let w = (inside[2] - inside[0]) / n as f32;
                for (k, t) in props.options.iter().enumerate() {
                    #[allow(clippy::cast_precision_loss)]
                    let kx = if rtl { inside[2] - (k as f32 + 1.0) * w } else { inside[0] + k as f32 * w };
                    let cell = rect(kx, inside[1], kx + w, inside[1] + strip);
                    let on = usize::try_from(tab).ok() == Some(k);
                    if on {
                        self.shape(
                            rect(cell[0], cell[3] - 3.0 * s, cell[2], cell[3]),
                            accent,
                            [0.0; 4],
                            ([0.0; 4], [0.0; 4]),
                            clip,
                        );
                    }
                    let tc = if on { col(ColorToken::InkBright) } else { col(ColorToken::Muted) };
                    let t = t.to_string();
                    self.label(&t, cell, 24.0, if on { 700.0 } else { 400.0 }, tc, TextAlign::Center, clip);
                }
                if bar.is_some() {
                    std::mem::swap(&mut self.out.list, &mut self.out.bar);
                }
            }
            _ => {}
        }
        // (the focus ring, over its fill, under its children)
        if focused && self.cx.focus.is_some_and(|(_, ring)| ring) {
            let g = 3.0 * s;
            let ring = rect(r[0] - g, r[1] - g, r[2] + g, r[3] + g);
            let rr = radii.map(|x| x + g);
            self.shape(ring, [0.0; 4], rr, ([2.0 * s; 4], col(ColorToken::Focus)), clip);
        }
        // (its children: cut to it when it scrolls or asks, moved by its scroll)
        let scrolls = matches!(kind, Kind::Scroll | Kind::List);
        let mut cut = clip;
        let mut shift2 = shift;
        let mut inner = scrollers.to_vec();
        if scrolls || c.clips() || kind == Kind::Window {
            cut = self.out.list.clip(clip, inside, crate::draw::inner_radii(radii, bw));
        }
        if scrolls {
            let off = self.cx.widgets.scroll.get(&key).copied().unwrap_or([0.0; 2]);
            shift2 = [shift[0] + off[0], shift[1] + off[1]];
            inner.insert(0, key);
            if let Some(h) = self.out.hits.iter_mut().rev().find(|h| h.id == id) {
                h.visible = crate::draw::intersect(h.visible, inside);
            }
            let content = if kind == Kind::List {
                #[allow(clippy::cast_precision_loss)]
                let all = props.count as f32 * props.item_size;
                [v[2], all]
            } else {
                self.lay.nodes.get(i).map_or([v[2], v[3]], |l| l.content)
            };
            self.out.extents.push((id, [v[2], v[3]], content));
            if kind == Kind::List {
                let (f, l) = list_range(&props, off[1], v[3], 4);
                self.out.ranges.push((id, f, l));
            }
        }
        let kids = self.kids.get(i).cloned().unwrap_or_default();
        if kind == Kind::Compare {
            // (before on the divider's start side, after on the other: each cut to its side; the divider over both)
            #[allow(clippy::cast_possible_truncation)]
            let at = inside[0] + (inside[2] - inside[0]) * (props.value.clamp(0.0, 1.0) as f32);
            let sides = [rect(inside[0], inside[1], at, inside[3]), rect(at, inside[1], inside[2], inside[3])];
            for (n, k) in kids.into_iter().take(2).enumerate() {
                let side = self.out.list.clip(cut, sides[n], [0.0; 4]);
                self.node(k, shift2, a, side, &inner);
            }
            let w = 2.0 * s;
            self.shape(
                rect(at - w * 0.5, inside[1], at + w * 0.5, inside[3]),
                accent,
                [0.0; 4],
                ([0.0; 4], [0.0; 4]),
                cut,
            );
            let k = 10.0 * s;
            let my = (inside[1] + inside[3]) * 0.5;
            self.shape(rect(at - k, my - k, at + k, my + k), accent, [k; 4], ([0.0; 4], [0.0; 4]), cut);
            return;
        }
        for k in kids {
            self.node(k, shift2, a, cut, &inner);
        }
    }
}

/// A Slider's value as it shows it: its `options`' text of the step it is at, else the number (times its `scale`, with
/// the scale's decimals) with its `unit`; none with neither.
#[must_use]
pub fn slider_text(p: &NodeProps, value: f64) -> Option<String> {
    if !p.options.is_empty() {
        let step = if p.step > 0.0 { p.step } else { 1.0 };
        #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
        let i = (((value - p.min) / step).round().max(0.0)) as usize;
        return p.options.get(i.min(p.options.len() - 1)).map(|t| t.to_string());
    }
    let unit = p.unit.as_deref()?;
    let n = match p.scale.and_then(|k| crate::ops::decimals(k).map(|d| (k, d))) {
        Some((k, d)) => format!("{:.d$}", value * k),
        None if (value - value.round()).abs() < 1e-9 => format!("{value:.0}"),
        None => format!("{value:.2}"),
    };
    Some(if unit.is_empty() { n } else { format!("{n} {unit}") })
}

/// What a ButtonPrompt shows for its action and the controller's glyphs (0 keyboard, 1 Xbox, 2 PlayStation, 3
/// Switch, 4 Steam Deck): a key cap's text until the glyph fonts are wired (game/DESIGN.md, open questions).
#[must_use]
pub fn prompt_text(a: Action, key: Option<&str>, glyphs: u32) -> &str {
    let pad = glyphs != 0;
    match a {
        Action::Confirm => {
            if !pad {
                "Enter"
            } else if glyphs == 2 {
                "\u{2715}"
            } else {
                "A"
            }
        }
        Action::Back => {
            if !pad {
                "Esc"
            } else if glyphs == 2 {
                "\u{25CB}"
            } else {
                "B"
            }
        }
        Action::UpDown => "\u{2195}",
        Action::LeftRight => "\u{2194}",
        Action::Tabs => {
            if pad {
                "LB RB"
            } else {
                "PgUp PgDn"
            }
        }
        Action::Key => key.unwrap_or("?"),
    }
}

/// Where a banner's `n` tab titles go: across its middle, each at most 280 virtual px wide, room left for the tab keys'
/// caps either side (target px; its hit too).
fn bar_span(b: [f32; 4], n: usize, s: f32) -> [f32; 4] {
    #[allow(clippy::cast_precision_loss)]
    let want = 280.0 * s * n.max(1) as f32;
    let w = want.min((b[2] - b[0] - 2.0 * 72.0 * s).max(0.0));
    let x = (b[0] + b[2] - w) * 0.5;
    [x, b[1], x + w, b[3]]
}

/// `lay` (a root of `doc`) painted.
pub fn paint_root(lay: &RootLayout, doc: &ModDoc, cx: &mut PaintCx<'_>) -> Painted {
    let mut kids = vec![Vec::new(); lay.nodes.len()];
    for (i, n) in lay.nodes.iter().enumerate() {
        if let Some(k) = kids.get_mut(n.parent) {
            k.push(i);
        }
    }
    let mut p =
        P { cx, doc, lay, kids, out: Painted { list: DrawList::new(), bar: DrawList::new(), ..Painted::default() } };
    if !lay.nodes.is_empty() {
        p.node(0, [0.0; 2], 1.0, 0, &[]);
    }
    p.out
}
