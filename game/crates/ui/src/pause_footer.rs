//! Selectable mod actions on the native pause footer's rows.

use std::{ops::Range, sync::Arc};

use skrifa::{
    FontRef, GlyphId, MetadataProvider,
    instance::{LocationRef, Size},
};

use crate::atlas::Atlas;
use crate::draw::{DrawList, Marks, Quad, Texture, Transform, quad};
use crate::input::{Input, button, nav};
use crate::text::{self, Fonts, TextFont, TextStyle};

/// The page's footer for this present.
#[derive(Debug, Clone, PartialEq)]
pub struct Spec {
    /// Current visit to the page. Reselecting the same page starts a new visit.
    pub page: u64,
    /// Available bottom row, bounded by the fitted menu and the right edge of Back.
    pub band: [f32; 4],
    /// Native Back button's padded horizontal bounds.
    pub back: [f32; 2],
    /// Horizontal bounds of the original Back-only window, when the layout supplies it.
    pub background: Option<[f32; 2]>,
    /// Claim Back clicks here when the native menu has no mouse handler.
    pub pointer_back: bool,
    /// Space between the original prompts, including both buttons' padding.
    pub entry_gap: f32,
    /// Top of the usable pane, below the native header.
    pub top_limit: f32,
    /// Action registration order, filling each row from right to left.
    pub actions: Arc<[Action]>,
    /// Original guide sizes, baselines, spacing and colors in target pixels.
    pub style: GuideStyle,
    /// The original guide's icon font, resolved from the game's loaded face.
    pub icon_font: Option<parley::FontData>,
    /// Opacity inherited from the active page.
    pub alpha: f32,
    /// Whether the current pause transition accepts input.
    pub interactive: bool,
}

/// Measurements of the native prompt in the render target.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct GuideStyle {
    /// Label to the left of the icon.
    pub label: GuideText,
    /// The original gamepad or keyboard glyph.
    pub icon: GuideText,
    /// Space between the two.
    pub gap: f32,
}

impl Default for GuideStyle {
    fn default() -> Self {
        Self {
            label: GuideText { size: 15.0, baseline: 6.25, color: [1.0; 4] },
            icon: GuideText { size: 31.875, baseline: 8.31, color: [1.0; 4] },
            gap: 2.2,
        }
    }
}

/// A caption or icon's native typography after scaling to pixels.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct GuideText {
    /// Font size in pixels.
    pub size: f32,
    /// Baseline distance below the row center.
    pub baseline: f32,
    /// Linear, premultiplied RGBA.
    pub color: [f32; 4],
}

/// An action and its current shortcut, if assigned.
#[derive(Debug, Clone, Eq, PartialEq)]
pub struct Action {
    /// Live input key. Hiding or disabling the action retires this key even when restored before the next tick.
    pub id: u64,
    /// Caption in the game font.
    pub label: String,
    /// Disabled actions retain their space and cover widgets underneath.
    pub enabled: bool,
    /// The shortcut's original glyph and text fallback.
    pub hint: Option<Hint>,
}

/// The shortcut's icon code and its name when no artwork is available.
#[derive(Debug, Clone, Eq, PartialEq)]
pub struct Hint {
    /// A fixed code point in the game's original button font.
    pub glyph: Option<char>,
    /// Text on builds or inputs without a glyph.
    pub name: String,
}

impl Spec {
    // Divide the original gap between the two button insets and the space between buttons.
    fn padding(&self) -> f32 {
        self.entry_gap / 3.0
    }

    fn row_height(&self) -> f32 {
        self.band[3] - self.band[1]
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
enum Target {
    Back,
    Previous,
    Next,
    Action(usize),
}

struct Measure {
    label: f32,
    icon: Option<(f32, Option<IconGlyph>)>,
}

#[derive(Clone, Copy)]
struct IconGlyph {
    id: GlyphId,
    // Font outlines use y-up coordinates. This places the ink center on the row center.
    baseline: f32,
}

impl Measure {
    fn hint_room(&self, gap: f32) -> f32 {
        self.icon.map_or(0.0, |(width, _)| width + gap)
    }
}

#[derive(Clone, Copy, PartialEq)]
struct Button {
    target: Target,
    rect: [f32; 4],
    hint: f32,
}

impl Button {
    fn new(target: Target, left: f32, right: f32, top: f32, height: f32, hint: f32) -> Self {
        // Match the native Back hit area, leaving a small gap between successive rows.
        let inset = height * 0.06;
        Self { target, rect: [left, top + inset, right, top + height - inset], hint }
    }
}

/// One screenful. The rectangles drive drawing, hover and activation together.
struct Group {
    actions: Range<usize>,
    buttons: Vec<Button>,
    // Pixels added to the left and above the native Back-only window.
    extra: [f32; 2],
}

impl Group {
    fn pack(spec: &Spec, measures: &[Measure], start: usize, next: bool) -> Self {
        let [left, mut top, right, _] = spec.band;
        let height = spec.row_height();
        let gap = spec.padding();
        let mut buttons = vec![Button::new(Target::Back, spec.back[0], spec.back[1], top, height, 0.0)];
        let mut x = (spec.back[0] - gap).min(right);
        let mut limit = left;
        for (enabled, target) in [(next, Target::Next), (start > 0, Target::Previous)] {
            if enabled {
                let edge = limit + height * 0.88;
                buttons.push(Button::new(target, limit, edge, top, height, 0.0));
                limit = edge + gap;
            }
        }
        let mut end = start;
        for (i, item) in measures.iter().enumerate().skip(start) {
            let hint = item.hint_room(spec.style.gap);
            let width = item.label + hint + 2.0 * gap;
            if width > x - limit {
                // A long caption gets a fresh row before we consider shortening it.
                if top - height >= spec.top_limit {
                    top -= height;
                    limit = left;
                    x = right;
                } else if end != start {
                    break;
                }
            }
            let fitted = width.min(x - limit);
            if fitted <= 2.0 * gap {
                break;
            }
            let hint =
                if fitted < width { hint.min((fitted - 2.0 * gap - spec.style.label.size).max(0.0)) } else { hint };
            buttons.push(Button::new(Target::Action(i), x - fitted, x, top, height, hint));
            end = i + 1;
            x -= fitted + gap;
        }
        let back = buttons[0].rect;
        let extra =
            buttons.iter().fold([0.0_f32; 2], |[w, h], b| [w.max(back[0] - b.rect[0]), h.max(back[1] - b.rect[1])]);
        Self { actions: start..end, buttons, extra }
    }

    fn layout(spec: &Spec, measures: &[Measure]) -> Vec<Self> {
        let mut groups = Vec::new();
        let mut start = 0;
        loop {
            let mut group = Self::pack(spec, measures, start, false);
            if group.actions.end < measures.len() {
                group = Self::pack(spec, measures, start, true);
            }
            let done = group.actions.is_empty() || group.actions.end == measures.len();
            start = group.actions.end;
            groups.push(group);
            if done {
                return groups;
            }
        }
    }
}

#[derive(Default)]
pub(crate) struct Footer {
    spec: Option<Spec>,
    measures: Vec<Measure>,
    groups: Vec<Group>,
    group: usize,
    covers: Vec<[f32; 4]>,
    focus: Option<usize>,
    hover: Option<Target>,
    pressed: Option<(usize, Target)>,
    picked: Vec<(u64, u64)>,
    pub(crate) back_visit: Option<u64>,
    pub(crate) dirty: bool,
}

impl Footer {
    pub(crate) fn invalidate_metrics(&mut self) {
        self.measures.clear();
    }

    pub(crate) fn sync(&mut self, spec: Option<&Spec>, fonts: &mut Fonts) {
        let spec = spec.filter(|s| s.band[2] > s.band[0] && s.band[3] > s.band[1] && s.back[1] > s.back[0]);
        if self.spec.as_ref() == spec && spec.is_none_or(|s| self.measures.len() == s.actions.len()) {
            return;
        }
        let Some(next) = spec else {
            *self = Self { dirty: true, picked: std::mem::take(&mut self.picked), ..Self::default() };
            return;
        };
        let old = self.spec.replace(next.clone());
        let same_page = old.as_ref().filter(|s| s.page == next.page);
        // A new input key can invalidate focus while the caption and its measured width stay the same.
        let actions_changed = same_page.is_none_or(|s| !Arc::ptr_eq(&s.actions, &next.actions));
        let measure = self.measures.len() != next.actions.len()
            || same_page.is_none_or(|s| {
                s.actions.len() != next.actions.len()
                    || s.style.label.size != next.style.label.size
                    || s.style.icon.size != next.style.icon.size
                    || s.icon_font != next.icon_font
                    || (actions_changed
                        && s.actions
                            .iter()
                            .zip(next.actions.iter())
                            .any(|(a, b)| a.label != b.label || a.hint != b.hint))
            });
        if measure {
            self.measure(next, fonts);
        }
        let reflow = measure
            || same_page.is_none_or(|s| {
                s.band != next.band
                    || s.back != next.back
                    || s.top_limit != next.top_limit
                    || s.entry_gap != next.entry_gap
                    || s.style.gap != next.style.gap
                    || (actions_changed && s.actions.iter().zip(next.actions.iter()).any(|(a, b)| a.id != b.id))
            });
        let find = |i: usize| {
            let id = same_page?.actions.get(i)?.id;
            next.actions.iter().position(|a| a.id == id)
        };
        if reflow {
            let current = self.groups.get(self.group).map_or(0, |g| g.actions.start);
            self.focus = self.focus.and_then(find);
            self.groups = Group::layout(next, &self.measures);
            self.group = self.group_for(self.focus.or_else(|| find(current)).unwrap_or(0));
        }
        self.focus = self.focus.filter(|&i| next.actions[i].enabled);
        if same_page.is_none() || !next.interactive || next.alpha <= 0.0 {
            self.cancel_pointer();
        } else if actions_changed || reflow || same_page.is_some_and(|s| s.pointer_back != next.pointer_back) {
            // A neighbouring caption can change every frame. Keep the same live target
            // in the visible group and still require the release to land on that button.
            self.pressed = self.pressed.and_then(|(group, target)| {
                let target = match target {
                    Target::Action(i) => Target::Action(find(i).filter(|&j| next.actions[j].enabled)?),
                    Target::Back if next.pointer_back => Target::Back,
                    Target::Previous | Target::Next if !reflow && group == self.group => target,
                    _ => return None,
                };
                self.buttons().any(|b| b.target == target).then_some((self.group, target))
            });
            self.hover = None;
        }
        self.dirty = true;
    }

    fn group_for(&self, action: usize) -> usize {
        self.groups.partition_point(|g| g.actions.end <= action).min(self.groups.len().saturating_sub(1))
    }

    fn measure(&mut self, spec: &Spec, fonts: &mut Fonts) {
        fonts.set_density(1.0);
        let style = spec.style;
        let font = spec.icon_font.as_ref().and_then(|f| FontRef::from_index(f.data.data(), f.index).ok());
        let charmap = font.as_ref().map(FontRef::charmap);
        let metrics = font.as_ref().map(|f| f.glyph_metrics(Size::new(style.icon.size), LocationRef::default()));
        self.measures = spec
            .actions
            .iter()
            .map(|action| {
                let label = label_layout(fonts, &action.label, style.label.size, None).size().0;
                let icon = action.hint.as_ref().map(|hint| {
                    let glyph = hint.glyph.and_then(|c| {
                        let id = charmap.as_ref()?.map(c)?;
                        let metrics = metrics.as_ref()?;
                        let width = metrics.advance_width(id)?;
                        let baseline = metrics.bounds(id).map_or(style.icon.baseline, |b| (b.y_min + b.y_max) * 0.5);
                        Some((width, Some(IconGlyph { id, baseline })))
                    });
                    glyph.unwrap_or_else(|| (label_layout(fonts, &hint.name, style.label.size, None).size().0, None))
                });
                Measure { label, icon }
            })
            .collect();
    }

    fn buttons(&self) -> impl Iterator<Item = &Button> {
        self.groups.get(self.group).into_iter().flat_map(|group| &group.buttons)
    }

    /// Reserve disabled prompts too so the game cannot act on a click through them.
    pub(crate) fn hit_rects(&self) -> impl Iterator<Item = [f32; 4]> {
        self.buttons()
            .filter(|b| {
                self.spec
                    .as_ref()
                    .is_some_and(|s| s.interactive && s.alpha > 0.0 && (b.target != Target::Back || s.pointer_back))
            })
            .map(|b| b.rect)
    }

    fn target_at(&self, p: [f32; 2]) -> Option<Target> {
        let spec = self.spec.as_ref().filter(|s| s.interactive && s.alpha > 0.0)?;
        let button = self.buttons().find(|b| inside(b.rect, p))?;
        match button.target {
            Target::Back if !spec.pointer_back => None,
            Target::Action(i) if !spec.actions[i].enabled => None,
            target => Some(target),
        }
    }

    pub(crate) fn hit(&self, p: [f32; 2]) -> bool {
        self.target_at(p).is_some()
    }

    /// Extra width in native gaps and height in rows, independent of the window's pixel density.
    pub(crate) fn extent(&self) -> Option<[f32; 2]> {
        let spec = self.spec.as_ref()?;
        spec.background?;
        let [w, h] = self.groups.get(self.group)?.extra;
        (spec.entry_gap > 0.0).then(|| [w / spec.entry_gap, h / spec.row_height()])
    }

    /// The entire native window covers the body, including gaps and space beside a short upper row.
    pub(crate) fn backgrounds(&self) -> impl Iterator<Item = [f32; 4]> {
        let visible = self.spec.as_ref().filter(|s| s.alpha > 0.0);
        let window = visible.and_then(|s| {
            let [left, right] = s.background?;
            let [w, h] = self.groups.get(self.group)?.extra;
            Some([left - w, s.band[1] - h, right, s.band[3]])
        });
        let fallback = visible.is_some() && window.is_none();
        window.into_iter().chain(self.buttons().take_while(move |_| fallback).map(|b| b.rect))
    }

    pub(crate) fn covers(&self, p: [f32; 2]) -> bool {
        self.backgrounds().any(|r| inside(r, p))
    }

    pub(crate) fn cancel_pointer(&mut self) {
        self.dirty |= self.hover.take().is_some();
        self.dirty |= self.pressed.take().is_some();
    }

    pub(crate) fn focus(&self) -> Option<(u64, &str)> {
        let spec = self.spec.as_ref()?;
        Some((spec.page, &spec.actions.get(self.focus?)?.label))
    }

    pub(crate) fn focus_key(&self) -> Option<u64> {
        Some(self.spec.as_ref()?.actions.get(self.focus?)?.id)
    }

    pub(crate) fn restore_focus(&mut self, key: Option<u64>) {
        if self.focus_key() == key {
            return;
        }
        self.blur();
        if let Some(key) = key
            && let Some(spec) = &self.spec
            && let Some(i) = spec.actions.iter().position(|a| a.id == key && a.enabled)
            && self.exposed(i)
        {
            self.focus = Some(i);
            self.group = self.group_for(i);
            self.dirty = true;
        }
    }

    pub(crate) fn blur(&mut self) {
        self.dirty |= self.focus.take().is_some();
    }

    // Pointer routing checks the actual point. A controller needs at least one visible
    // part of a button, including when a move would switch to another group.
    pub(crate) fn set_covers(&mut self, covers: Vec<[f32; 4]>) {
        self.covers = covers;
        if !self.covers.is_empty()
            && let Some((_, target)) = self.pressed
            && !self
                .buttons()
                .any(|b| b.target == target && crate::draw::uncovered(b.rect, self.covers.iter().copied()))
        {
            self.cancel_pointer();
        }
        if self.focus.is_some_and(|i| !self.exposed(i)) {
            self.blur();
        }
    }

    fn exposed(&self, i: usize) -> bool {
        self.covers.is_empty()
            || self.groups[self.group_for(i)]
                .buttons
                .iter()
                .find(|button| button.target == Target::Action(i))
                .is_some_and(|button| crate::draw::uncovered(button.rect, self.covers.iter().copied()))
    }

    /// Direct bindings remain global across groups. Only a drawn button hidden behind
    /// another window loses its binding, whether or not its shortcut has an icon.
    pub(crate) fn covered_actions(&self, covers: impl Iterator<Item = [f32; 4]> + Clone) -> Vec<(u64, u64)> {
        let Some(spec) = self.spec.as_ref().filter(|s| s.interactive && s.alpha > 0.0) else { return Vec::new() };
        if covers.clone().next().is_none() {
            return Vec::new();
        }
        self.buttons()
            .filter_map(|button| {
                let Target::Action(i) = button.target else { return None };
                (!crate::draw::uncovered(button.rect, covers.clone())).then_some((spec.page, spec.actions[i].id))
            })
            .collect()
    }

    pub(crate) fn enter(&mut self) -> bool {
        let Some(spec) = self.spec.as_ref().filter(|s| s.interactive && s.alpha > 0.0) else { return false };
        // A whole group can be disabled. Prefer the current one, then try the others.
        let start = self.groups[self.group].actions.start;
        let end = self.groups.last().map_or(0, |g| g.actions.end);
        let Some(i) = (start..end).chain(0..start).find(|&i| spec.actions[i].enabled && self.exposed(i)) else {
            return false;
        };
        self.focus = Some(i);
        self.group = self.group_for(i);
        self.dirty = true;
        true
    }

    /// Take pointer or controller input that belongs to the footer.
    pub(crate) fn input(&mut self, inp: &Input, over_footer: bool) -> bool {
        if !self.spec.as_ref().is_some_and(|s| s.interactive && s.alpha > 0.0) {
            return false;
        }
        let pointer = if over_footer { self.target_at(inp.pointer) } else { None };
        self.dirty |= self.hover != pointer;
        self.hover = pointer;
        let clicked = pointer.is_some() && inp.pressed & button::LEFT != 0;
        if inp.pressed & button::LEFT != 0 {
            self.blur();
            if clicked {
                self.pressed = pointer.map(|target| (self.group, target));
                self.dirty = true;
                if inp.released & button::LEFT == 0 {
                    return true;
                }
            }
        }
        if inp.released & button::LEFT != 0
            && let Some((group, press)) = self.pressed.take()
        {
            self.dirty = true;
            if group == self.group && Some(press) == pointer {
                match press {
                    Target::Back => self.back_visit = self.spec.as_ref().map(|s| s.page),
                    Target::Previous => self.group = self.group.saturating_sub(1),
                    Target::Next => self.group = (self.group + 1).min(self.groups.len() - 1),
                    Target::Action(i) => self.pick(i),
                }
                self.hover = None;
            }
            return true;
        }
        if clicked {
            return true;
        }
        self.navigate(inp.nav)
    }

    /// Recorded navigation can arrive while a different window owns the live pointer.
    pub(crate) fn navigate(&mut self, buttons: u32) -> bool {
        let Some(i) = self.focus else { return false };
        let Some(spec) = self.spec.as_ref().filter(|s| s.interactive && s.alpha > 0.0) else { return false };
        if buttons & nav::UP != 0 {
            self.blur();
            return true;
        }
        if buttons & nav::CONFIRM != 0 {
            self.pick(i);
            return true;
        }
        let step = i32::from(buttons & nav::LEFT != 0) - i32::from(buttons & nav::RIGHT != 0);
        if step != 0 {
            let next = if step > 0 {
                let end = self.groups.last().map_or(0, |g| g.actions.end);
                (i + 1..end).find(|&j| spec.actions[j].enabled && self.exposed(j))
            } else {
                (0..i).rev().find(|&j| spec.actions[j].enabled && self.exposed(j))
            };
            if let Some(next) = next {
                self.focus = Some(next);
                self.group = self.group_for(next);
                self.dirty = true;
            }
            return true;
        }
        buttons & nav::DOWN != 0
    }

    /// Direct bindings work across groups, including on hosts with no native
    /// footer artwork. The registry checks the input key again at dispatch.
    pub(crate) fn shortcut(&mut self, visit: u64, key: u64) {
        if key == 0 {
            return;
        }
        if let Some(spec) = &self.spec {
            if spec.page != visit || !spec.interactive || spec.alpha <= 0.0 {
                return;
            }
            let Some(i) = spec.actions.iter().position(|a| a.id == key && a.enabled) else { return };
            if self.group_for(i) == self.group && !self.exposed(i) {
                return;
            }
        }
        self.picked.push((visit, key));
    }

    fn pick(&mut self, i: usize) {
        if let Some(spec) = self.spec.as_ref()
            && let Some(action) = spec.actions.get(i).filter(|a| a.enabled)
        {
            self.picked.push((spec.page, action.id));
        }
    }

    pub(crate) fn take_presses(&mut self) -> Vec<(u64, u64)> {
        std::mem::take(&mut self.picked)
    }

    fn selected(&self, target: Target) -> bool {
        self.pressed == Some((self.group, target))
            || self.hover == Some(target)
            || matches!(target, Target::Action(i) if self.focus == Some(i))
    }

    /// Replacement layouts without the native windows still need readable prompts.
    /// Keep Back separate so a capture containing its native label can omit just that fill.
    pub(crate) fn paint_backgrounds(&self) -> (DrawList, DrawList) {
        let mut back = DrawList::new();
        let mut actions = DrawList::new();
        let Some(spec) = self.spec.as_ref().filter(|s| s.background.is_none() && s.alpha > 0.0) else {
            return (back, actions);
        };
        let row = spec.row_height();
        for button in self.buttons() {
            let out = if button.target == Target::Back { &mut back } else { &mut actions };
            out.quad(
                Quad {
                    rect: button.rect,
                    kind: quad::SHAPE,
                    color: crate::style::rgba8(26, 22, 16, 215).map(|v| v * spec.alpha),
                    radii: [row * 0.16; 4],
                    ..Quad::default()
                },
                Texture::None,
            );
        }
        (back, actions)
    }

    pub(crate) fn paint(&self, fonts: &mut Fonts, atlas: &mut Atlas) -> DrawList {
        let mut out = DrawList::new();
        let Some(spec) = &self.spec else { return out };
        fonts.set_density(1.0);
        for &Button { target, rect, hint } in self.buttons() {
            let selected = self.selected(target);
            if selected {
                out.quad(
                    Quad {
                        rect,
                        kind: quad::SHAPE,
                        color: crate::style::rgba8(206, 163, 99, 56),
                        radii: [spec.row_height() * 0.16; 4],
                        ..Quad::default()
                    },
                    Texture::None,
                );
            }
            if target == Target::Back {
                continue;
            }
            let [x, top, end, bottom] = rect;
            let y = f32::midpoint(top, bottom);
            let clip = out.clip(0, rect, [0.0; 4]);
            let mut draw = Caption { out: &mut out, fonts, atlas, y, clip };
            let mut style = spec.style;
            if let Target::Action(i) = target {
                let a = &spec.actions[i];
                if !a.enabled {
                    style.label.color = style.label.color.map(|v| v * 0.45);
                    style.icon.color = style.icon.color.map(|v| v * 0.45);
                }
                let end = end - spec.padding();
                let label_end = end - hint;
                if hint > 0.0
                    && let Some(shortcut) = &a.hint
                {
                    if let Some((width, Some(glyph))) = self.measures[i].icon
                        && let Some(font) = &spec.icon_font
                        && width <= hint
                    {
                        draw.icon(font, glyph, style.icon, end - width, selected);
                    } else {
                        draw.label(&shortcut.name, style.label, label_end + style.gap, end, selected);
                    }
                }
                draw.label(&a.label, style.label, x + spec.padding(), label_end, selected);
            } else {
                let arrow = if target == Target::Previous { "›" } else { "‹" };
                let layout = label_layout(draw.fonts, arrow, style.label.size, None);
                draw.paint(&layout, style.label, (x + end - layout.size().0) * 0.5, selected);
            }
        }
        out.transform_since(
            Marks::default(),
            &Transform { scale: 1.0, alpha: spec.alpha, about: [0.0; 2], translate: [0.0; 2] },
        );
        out
    }
}

fn inside(r: [f32; 4], [x, y]: [f32; 2]) -> bool {
    x >= r[0] && x < r[2] && y >= r[1] && y < r[3]
}

fn label_layout(fonts: &mut Fonts, value: &str, size: f32, width: Option<f32>) -> text::TextLayout {
    // The stock guide uses the game's regular face (Clarimo UD PE).
    let style = TextStyle {
        size,
        weight: 400.0,
        font: TextFont::Game,
        wrap: false,
        max_lines: Some(1),
        ..TextStyle::default()
    };
    let mut layout = text::layout(fonts, value, &style, 1.0);
    layout.break_lines(width);
    layout
}

fn tint(color: [f32; 4], selected: bool) -> [f32; 4] {
    if selected {
        let [r, g, b, a] = color;
        let brighten = |channel: f32| (channel * 1.18).min(a);
        [brighten(r), brighten(g), brighten(b), a]
    } else {
        color
    }
}

struct Caption<'a> {
    out: &'a mut DrawList,
    fonts: &'a mut Fonts,
    atlas: &'a mut Atlas,
    y: f32,
    clip: u32,
}

impl Caption<'_> {
    fn label(&mut self, value: &str, style: GuideText, left: f32, right: f32, selected: bool) {
        if right > left {
            let layout = label_layout(self.fonts, value, style.size, Some(right - left + 0.01));
            self.paint(&layout, style, (right - layout.size().0).max(left), selected);
        }
    }

    fn paint(&mut self, layout: &text::TextLayout, style: GuideText, x: f32, selected: bool) {
        let color = tint(style.color, selected);
        let top = self.y + style.baseline - layout.baseline();
        text::paint(layout, [x, top], layout.size().0, color, self.clip, self.atlas, self.out);
    }

    fn icon(&mut self, font: &parley::FontData, glyph: IconGlyph, style: GuideText, x: f32, selected: bool) {
        text::glyph_quad(
            self.atlas,
            self.out,
            font,
            &[],
            false,
            style.size,
            glyph.id.to_u32(),
            [x, self.y + glyph.baseline],
            tint(style.color, selected),
            self.clip,
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn example(count: u64) -> Spec {
        Spec {
            page: 1,
            band: [30.0, 170.0, 1190.0, 200.0],
            back: [1110.0, 1190.0],
            background: None,
            pointer_back: false,
            entry_gap: 24.0,
            top_limit: 80.0,
            style: GuideStyle::default(),
            icon_font: None,
            actions: (0..count).map(|id| Action { id, label: "Sort".into(), enabled: true, hint: None }).collect(),
            alpha: 1.0,
            interactive: true,
        }
    }

    #[test]
    fn a_native_window_tracks_the_widest_row_and_masks_the_space_between_buttons() {
        let mut footer = Footer::default();
        let mut fonts = Fonts::new();
        let mut spec = example(8);
        spec.background = Some([1080.0, 1200.0]);
        spec.band[0] = 900.0;
        footer.sync(Some(&spec), &mut fonts);
        let [gaps, rows] = footer.extent().unwrap();
        assert!(rows >= 1.0);
        let rects: Vec<_> = footer.hit_rects().collect();
        let left = rects.iter().map(|r| r[0]).reduce(f32::min).unwrap();
        assert!((spec.back[0] - gaps * spec.entry_gap - left).abs() < 0.001);
        let panel = footer.backgrounds().next().unwrap();
        assert!((panel[0] - (left - 30.0)).abs() < 0.001);
        assert_eq!(panel[1], spec.band[1] - rows * spec.row_height());
        assert!(footer.covers([1107.0, 185.0]) && !footer.hit([1107.0, 185.0]));
        assert!(footer.covers([1185.0, 170.0]));
        assert!(!footer.covers([left - 40.0, 185.0]));
        let (back, actions) = footer.paint_backgrounds();
        assert!(back.quads.is_empty() && actions.quads.is_empty());
        assert!(footer.enter());
        let draw = footer.paint(&mut fonts, &mut Atlas::new());
        let focus = draw.quads.iter().find(|q| q.kind == quad::SHAPE).unwrap();
        assert_eq!(focus.rect, rects[0]);
        assert_eq!(focus.border, [0.0; 4]);
        spec.actions = Arc::from([]);
        footer.sync(Some(&spec), &mut fonts);
        assert_eq!(footer.extent(), Some([0.0; 2]));
        assert_eq!(footer.backgrounds().next(), Some([1080.0, 170.0, 1200.0, 200.0]));
        assert!(!footer.covers([1185.0, 155.0]));
    }

    #[test]
    fn a_wide_footer_places_more_than_five_prompts_on_one_row() {
        let mut footer = Footer::default();
        footer.sync(Some(&example(8)), &mut Fonts::new());
        assert_eq!(footer.hit_rects().count(), 8);
        let (back, backgrounds) = footer.paint_backgrounds();
        assert_eq!(back.quads.len(), 1);
        assert_eq!(backgrounds.quads.len(), 8);
        let mut right = 1190.0;
        for q in back.quads.iter().chain(&backgrounds.quads) {
            assert_eq!(q.border, [0.0; 4]);
            assert_eq!(f32::midpoint(q.rect[1], q.rect[3]), 185.0);
            assert!((q.rect[2] - right).abs() < 0.001);
            right = q.rect[0] - 8.0;
        }
        assert!(!footer.hit([1150.0, 185.0]), "Back remains a native hit target");
        assert!(!footer.hit([1107.0, 185.0]), "the space between buttons is not a target");
        for (r, q) in footer.hit_rects().zip(&backgrounds.quads) {
            assert_eq!(r, q.rect);
        }
    }

    #[test]
    fn back_has_its_own_background_even_with_no_added_actions() {
        let mut footer = Footer::default();
        let mut spec = example(0);
        spec.alpha = 0.5;
        footer.sync(Some(&spec), &mut Fonts::new());
        let (background, actions) = footer.paint_backgrounds();
        assert!(actions.quads.is_empty());
        assert_eq!(background.quads.len(), 1);
        assert!(background.quads[0].color[3] < 0.5);
        assert_eq!(footer.hit_rects().count(), 0);
        assert!(!footer.enter());
        footer.sync(None, &mut Fonts::new());
        let (background, actions) = footer.paint_backgrounds();
        assert!(background.quads.is_empty() && actions.quads.is_empty());
    }

    #[test]
    fn a_shortcut_can_force_a_wrap_and_an_exact_fit_stays_on_the_row() {
        let mut spec = example(4);
        spec.band[0] = 1000.0;
        let mut measures = [30.0, 32.0, 80.0, 900.0].map(|label| Measure { label, icon: None });
        let group = Group::pack(&spec, &measures, 0, false);
        assert_eq!(group.buttons[2].rect[0], 1000.0);
        assert_eq!(group.buttons[3].rect[2], 1190.0);
        measures[1].icon = Some((17.0, None));
        let group = Group::pack(&spec, &measures, 0, false);
        assert_eq!(group.buttons[2].rect[2], 1190.0);
        assert!(group.buttons[2].rect[3] < group.buttons[1].rect[1]);
        assert_eq!(group.buttons[2].hint, 17.0 + spec.style.gap);
        assert_eq!(group.buttons[4].rect[0], 1000.0);
        assert_eq!(group.buttons[4].rect[2], 1190.0);
    }

    #[test]
    fn resizing_and_paging_keep_each_action_reachable_and_preserve_its_focus() {
        let mut footer = Footer::default();
        let mut fonts = Fonts::new();
        let mut spec = example(100);
        spec.band[0] = 895.0;
        spec.top_limit = 140.0;
        footer.sync(Some(&spec), &mut fonts);
        assert!(footer.groups.len() > 1);
        assert!(footer.enter());
        for i in 0..100 {
            assert!(footer.groups[footer.group].actions.contains(&i));
            assert_eq!(footer.focus, Some(i));
            assert!(footer.input(&Input { nav: nav::LEFT, ..Input::default() }, false));
        }
        assert_eq!(footer.group, footer.groups.len() - 1);
        footer.sync(Some(&example(100)), &mut fonts);
        assert!(footer.groups[footer.group].actions.contains(&99));
        assert!(footer.input(&Input { nav: nav::CONFIRM, ..Input::default() }, false));
        assert_eq!(footer.take_presses(), vec![(1, 99)]);
        assert!(footer.input(&Input { nav: nav::UP, ..Input::default() }, false));
        assert!(footer.focus().is_none());

        // Clicking an arrow changes the displayed group immediately, including its hit boxes.
        footer.sync(Some(&spec), &mut fonts);
        let previous = footer.buttons().find(|b| b.target == Target::Previous).unwrap().rect;
        let group = footer.group;
        let click = |r: [f32; 4]| Input {
            flags: crate::input::flag::POINTER_IN,
            pressed: button::LEFT,
            released: button::LEFT,
            pointer: [r[0] + 4.0, r[1] + 4.0],
            ..Input::default()
        };
        assert!(footer.input(&click(previous), true));
        assert_eq!(footer.group, group - 1);
        let first = footer.groups[footer.group].actions.start;
        let button = footer.buttons().find(|b| b.target == Target::Action(first)).unwrap().rect;
        assert!(footer.input(&click(button), true));
        assert_eq!(footer.take_presses(), vec![(1, first as u64)]);
    }

    #[test]
    fn another_actions_caption_does_not_cancel_a_held_button() {
        let mut footer = Footer::default();
        let mut fonts = Fonts::new();
        let mut spec = example(2);
        spec.pointer_back = true;
        footer.sync(Some(&spec), &mut fonts);
        for target in [Target::Action(0), Target::Back] {
            let rect = footer.buttons().find(|b| b.target == target).unwrap().rect;
            let pointer = [rect[0] + 4.0, rect[1] + 4.0];
            assert!(footer.input(&Input { pointer, pressed: button::LEFT, ..Input::default() }, true));
            Arc::make_mut(&mut spec.actions)[1].label.push('!');
            footer.sync(Some(&spec), &mut fonts);
            assert!(footer.input(&Input { pointer, released: button::LEFT, ..Input::default() }, true));
        }
        assert_eq!(footer.take_presses(), [(1, 0)]);
        assert_eq!(footer.back_visit, Some(1));
    }

    #[test]
    fn a_held_click_cannot_cross_a_restored_action_or_page_visit() {
        let mut footer = Footer::default();
        let mut fonts = Fonts::new();
        let mut spec = example(1);
        footer.sync(Some(&spec), &mut fonts);
        let rect = footer.hit_rects().next().unwrap();
        let pointer = [rect[0] + 4.0, rect[1] + 4.0];
        let press = Input { pointer, pressed: button::LEFT, ..Input::default() };
        let release = Input { pointer, released: button::LEFT, ..Input::default() };
        assert!(footer.input(&press, true));

        // The script disabled and restored the action between presents. Its label and position are unchanged.
        Arc::make_mut(&mut spec.actions)[0].id = 2;
        footer.sync(Some(&spec), &mut fonts);
        assert!(!footer.input(&release, true));
        assert!(footer.input(&press, true));
        spec.page = 3;
        footer.sync(Some(&spec), &mut fonts);
        assert!(!footer.input(&release, true));
        assert!(footer.take_presses().is_empty());
        assert!(footer.input(&press, true));
        assert!(footer.input(&release, true));
        assert_eq!(footer.take_presses(), [(3, 2)]);
    }

    #[test]
    fn disabled_actions_keep_their_space_but_cannot_be_pressed_or_focused() {
        let mut footer = Footer::default();
        let mut fonts = Fonts::new();
        let mut spec = example(1);
        footer.sync(Some(&spec), &mut fonts);
        let rect = footer.hit_rects().next().unwrap();
        let pointer = [rect[0] + 4.0, rect[1] + 4.0];
        let press = Input { pointer, pressed: button::LEFT, ..Input::default() };
        let release = Input { pointer, released: button::LEFT, ..Input::default() };
        assert!(footer.input(&press, true));

        Arc::make_mut(&mut spec.actions)[0].enabled = false;
        footer.sync(Some(&spec), &mut fonts);
        assert_eq!(footer.hit_rects().next(), Some(rect), "reserve this area against click-through");
        assert!(footer.covers(pointer));
        assert!(!footer.hit(pointer));
        assert!(!footer.input(&release, true));
        assert!(!footer.input(&press, true));
        assert!(!footer.enter());
        assert!(!footer.selected(Target::Action(0)));
        assert!(footer.take_presses().is_empty());

        Arc::make_mut(&mut spec.actions)[0].enabled = true;
        footer.sync(Some(&spec), &mut fonts);
        assert!(!footer.input(&release, true), "a disabled press cannot survive re-enabling");
        assert!(footer.input(&press, true));
        assert!(footer.input(&release, true));
        assert_eq!(footer.take_presses(), [(1, 0)]);
    }

    #[test]
    fn a_cover_only_blocks_shortcuts_in_the_displayed_footer_group() {
        let mut footer = Footer::default();
        let spec = example(100);
        footer.sync(Some(&spec), &mut Fonts::new());
        assert!(footer.groups.len() > 1);
        let cover = [spec.band[0], spec.top_limit, spec.band[2], spec.band[3]];
        for i in 0..footer.groups.len() {
            footer.group = i;
            let expected: Vec<_> = footer.groups[i].actions.clone().map(|j| (spec.page, spec.actions[j].id)).collect();
            assert_eq!(footer.covered_actions(std::iter::once(cover)), expected);
            assert!(footer.covered_actions(std::iter::empty()).is_empty());
        }
    }

    #[test]
    fn footer_navigation_skips_disabled_groups_and_tracks_the_focused_action_by_id() {
        let mut footer = Footer::default();
        let mut fonts = Fonts::new();
        let mut spec = example(100);
        spec.band[0] = 895.0;
        spec.top_limit = 140.0;
        for action in Arc::make_mut(&mut spec.actions) {
            action.enabled = matches!(action.id, 25 | 99);
        }
        footer.sync(Some(&spec), &mut fonts);
        assert!(footer.enter());
        assert_eq!(footer.focus, Some(25));
        assert!(footer.groups[footer.group].actions.contains(&25));
        assert!(footer.input(&Input { nav: nav::LEFT, ..Input::default() }, false));
        assert_eq!(footer.focus, Some(99));
        assert!(footer.groups[footer.group].actions.contains(&99));
        assert!(footer.input(&Input { nav: nav::RIGHT, ..Input::default() }, false));
        assert_eq!(footer.focus, Some(25));

        // Hiding earlier actions moves the same button to a new slot.
        spec.actions = Arc::from(&spec.actions[25..]);
        footer.sync(Some(&spec), &mut fonts);
        assert_eq!(footer.focus, Some(0));
        assert!(footer.input(&Input { nav: nav::CONFIRM, ..Input::default() }, false));
        assert_eq!(footer.take_presses(), [(1, 25)]);
        Arc::make_mut(&mut spec.actions)[0].enabled = false;
        footer.sync(Some(&spec), &mut fonts);
        assert_eq!(footer.focus(), None);
        assert!(!footer.input(&Input { nav: nav::CONFIRM, ..Input::default() }, false));
        assert!(footer.take_presses().is_empty());
        assert!(footer.enter());
        assert!(footer.input(&Input { nav: nav::CONFIRM, ..Input::default() }, false));
        assert_eq!(footer.take_presses(), [(1, 99)]);
    }

    #[test]
    fn shortcut_ink_is_centered_on_the_row() {
        let font = include_bytes!(
            "../../../../third_party/fonts/atkinson-hyperlegible-next/AtkinsonHyperlegibleNext-Regular.ttf"
        );
        let mut spec = Spec {
            page: 1,
            band: [30.0, 170.0, 310.0, 200.0],
            back: [254.0, 310.0],
            background: None,
            pointer_back: false,
            entry_gap: 28.0,
            top_limit: 100.0,
            style: GuideStyle::default(),
            icon_font: Some(parley::FontData::new(parley::fontique::Blob::from(font.to_vec()), 0)),
            actions: [Action {
                id: 1,
                label: "Sort".into(),
                enabled: true,
                hint: Some(Hint { glyph: Some('A'), name: "A".into() }),
            }]
            .into(),
            alpha: 1.0,
            interactive: true,
        };
        let mut footer = Footer::default();
        let mut fonts = Fonts::new();
        let mut atlas = Atlas::new();
        footer.sync(Some(&spec), &mut fonts);
        let frame = footer.paint(&mut fonts, &mut atlas);
        let icon = &frame.quads[0];
        let center = (icon.rect[1] + icon.rect[3]) * 0.5;
        assert!((center - 185.0).abs() <= 1.0, "icon ink center at {center}");

        Arc::make_mut(&mut spec.actions)[0].enabled = false;
        footer.sync(Some(&spec), &mut fonts);
        let dimmed = footer.paint(&mut fonts, &mut atlas);
        assert_eq!(dimmed.quads.len(), frame.quads.len());
        for (off, on) in dimmed.quads.iter().zip(&frame.quads) {
            assert_eq!(off.rect, on.rect);
            assert!(off.color[3] > 0.0 && off.color[3] < on.color[3]);
        }
    }
}
