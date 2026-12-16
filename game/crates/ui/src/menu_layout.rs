//! Where the Insert menu's parts are, pixels of the window: its banner, the card its page is in, the help card beside
//! it and the controller bar, in the full size and in compact. One place for the menu's frame (`longshot-game`
//! `screens/menu_frame.rs` draws it), the hosted page's rects (`longshot-game` `ui.rs`) and the tests' fake game.

use crate::core::COMPACT_DENSITY;

/// What the layout is worked out from.
#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct Screen {
    /// The window, pixels.
    pub w: f32,
    /// Its height.
    pub h: f32,
    /// The menu's unit (pixels per point of a 720-line window, at its Menu size).
    pub unit: f32,
    /// The edge kept clear, pixels.
    pub safe: f32,
    /// The compact menu.
    pub compact: bool,
    /// The controller bar shows.
    pub bar: bool,
}

/// The Insert menu's one full-width header. Its engine frame and interactive page use
/// these same slots in window pixels, including during a live resize.
#[derive(Debug, Clone, Copy)]
pub struct Banner {
    /// Pixels per point, on the same scale as the hosted controls.
    pub unit: f32,
    /// Height of the whole row.
    pub height: f32,
    /// Side of the square logo.
    pub logo_size: f32,
    /// Room for the logo and wordmark inside the safe margin.
    pub brand_width: f32,
    /// Titles and both prompts, left, top, right, bottom.
    pub tabs: [f32; 4],
    /// Power menu, including its translated word and icon, left, top, right, bottom.
    pub action: [f32; 4],
    /// Right edge of the build text, with a gap before the action.
    pub build_right: f32,
}

/// Design px (virtual px of a 1080-line screen at the Medium Menu size) in pixels: the unit over its 1080p Medium
/// value (`ui::unit`, vk_paint.h: 1080 / 720 x 0.9).
#[must_use]
pub fn dp(unit: f32) -> f32 {
    unit.max(0.1) / 1.35
}

/// The room a banner action's word may take before its icon, design px: a word of about ten letters at its 20 px (the
/// power menu's "Exit" in every language the menu has: "Afsluiten" the longest).
const ACTION_WORD: f32 = 112.0;

/// Preferred span of the titles and both prompts at 1080 lines.
/// This preserves the 1,720 px allowance at 1440 lines as the window changes width.
const TAB_SPAN: f32 = 1290.0;

/// One key prompt and its spacing, in design pixels.
pub(crate) const TAB_PROMPT: f32 = 72.0;

/// The controller bar's height when it shows, pixels (vk_paint.h `prompt_bar_top`).
#[must_use]
pub fn bar_h(unit: f32) -> f32 {
    (48.0 * dp(unit)).round()
}

/// The least height a text of the frame is drawn at in compact, pixels (what it would be at the full size when that is
/// less): the page's own, [`crate::text::LEGIBLE_PX`].
#[must_use]
pub fn text_px(full: f32, compact: bool) -> f32 {
    if compact { (full * COMPACT_DENSITY).max(full.min(crate::text::LEGIBLE_PX)) } else { full }
}

impl Screen {
    /// What everything is scaled by: 1, or compact's.
    #[must_use]
    pub fn density(&self) -> f32 {
        if self.compact { COMPACT_DENSITY } else { 1.0 }
    }

    /// The page scales by width below 16:9. Keep the entire header on that scale,
    /// including the logo, ribbon and build text drawn by the frame.
    #[must_use]
    pub fn banner_unit(&self) -> f32 {
        let h = self.h.max(1.0);
        self.unit.max(0.1) * (crate::core::screen_scale(self.w.max(1.0), h) / (h / 1080.0))
    }

    /// The banner's height.
    #[must_use]
    pub fn banner_h(&self) -> f32 {
        let s = self.banner_unit() * self.density();
        (52.0 * s).max(self.safe.max(0.0) + 36.0 * s).round()
    }

    /// The room between the screen's edges (its left, its bottom, the banner, the controller bar) and the card.
    #[must_use]
    pub fn edge(&self) -> f32 {
        (24.0 * dp(self.unit)).max(self.safe).floor()
    }

    /// The card's width: two fifths of the window, at least 640 design px, at most 60% of it; compact: a quarter.
    #[must_use]
    pub fn card_w(&self) -> f32 {
        if self.compact {
            return (self.w * 0.25).floor();
        }
        (self.w * 0.4).max(640.0 * dp(self.unit)).min(self.w * 0.6).floor()
    }

    /// The card the page is in, `[left, top, width, height]`: under the banner at the left, to the controller bar or
    /// the screen's bottom; compact: half the screen high, at the bottom left, its bottom margin the left one's, pushed
    /// up above the controller bar while the bar shows (the frame eases it there and back).
    #[must_use]
    pub fn card(&self) -> [f32; 4] {
        let w = self.card_w();
        if self.compact {
            let tall = (self.h * 0.5).floor();
            return [self.edge(), self.h - self.bar_now() - self.edge() - tall, w, tall];
        }
        let top = self.banner_h() + (24.0 * dp(self.unit)).floor();
        [self.edge(), top, w, (self.h - self.bar_now() - self.edge() - top).max(0.0)]
    }

    /// The hosted page's rect in the card (left, top, right, bottom), the controller bar not shown (the UI makes room
    /// for the bar itself, eased with its slide: `Host::hint_bar`; compact, by moving the page up with its card,
    /// `Host::lift`).
    #[must_use]
    pub fn page(&self) -> [f32; 4] {
        let [x, y, w, h] = Screen { bar: false, ..*self }.card();
        let k = dp(self.unit) * self.density();
        let (px, py) = ((16.0 * k).floor(), (10.0 * k).floor());
        [x + px, y + py, x + w - px, y + h - py]
    }

    /// The help card's room `[left, top, width, height]`: at the card's right, their bottoms level;
    /// its height is its text's, up to this one, drawn from its bottom.
    #[must_use]
    pub fn help(&self) -> [f32; 4] {
        let (d, k) = (dp(self.unit), self.density());
        let [x, y, w, h] = self.card();
        let gap = (16.0 * d).floor();
        let left = x + w + gap;
        let width = (720.0 * d * k).min(self.w - self.edge() - left).max(0.0);
        let bottom = y + h;
        let tall = (self.h * 0.4).min(bottom - y).max(0.0);
        [left, bottom - tall, width, tall]
    }

    fn bar_now(&self) -> f32 {
        if self.bar { bar_h(self.unit) } else { 0.0 }
    }

    /// The controller bar `[left, top, width, height]` (0 high when it does not show).
    #[must_use]
    pub fn bar(&self) -> [f32; 4] {
        [0.0, self.h - self.bar_now(), self.w, self.bar_now()]
    }

    /// The page's hint bar's height as it takes room from the page (`Host::hint_bar`): the full size's page ends at its
    /// top; compact's moves up by it, with its card (`Host::lift`).
    #[must_use]
    pub fn hint_bar(&self) -> f32 {
        bar_h(self.unit)
    }

    /// Place the hosted page and its interactive controls in this frame. `share` is
    /// the player's Menu size relative to Medium.
    pub fn place_page(&self, host: &mut crate::core::Host, share: f32) {
        let pane = self.banner();
        host.rect = self.page();
        host.bar = Some(pane.tabs);
        host.action = Some(pane.action);
        // The banner's dialog sizes itself inside this room, aligned with the right edge of Exit.
        // Even in compact it stays below the header as the hints slide in at the bottom.
        let top = pane.height + (12.0 * dp(pane.unit) * self.density()).round();
        host.banner_dialog = Some([self.edge(), top, pane.action[2], self.h - self.edge()]);
        host.hint_bar = self.hint_bar();
        // In compact the hint bar pushes the whole card up.
        host.lift = self.compact;
        host.density = self.density() * share;
    }

    /// Centre the strip at its preferred width until one of the ends needs more
    /// space. Within that span the measured titles use only their natural width.
    #[must_use]
    pub fn banner(&self) -> Banner {
        let unit = self.banner_unit();
        let height = self.banner_h();
        let logo_size = 30.0 * unit * self.density();
        let side = (height * 0.7).round();
        let word = (ACTION_WORD * dp(unit) * self.density()).round();
        let right = self.w - self.safe;
        let y = ((height - side) * 0.5).round();
        let action = [right - side - word, y, right, y + side];
        let gap = 20.0 * dp(unit);
        let build_right = action[0] - gap;
        // Allow five em each for the Longshot wordmark and a short build ID,
        // plus the gap between the logo and wordmark. Longer run names wrap.
        let brand = logo_size + gap + 5.0 * text_px(24.0 * unit, self.compact);
        let build = 5.0 * text_px(15.0 * unit, self.compact);
        let ends = (self.safe + brand + gap).max(self.w - build_right + build);
        let preferred = TAB_SPAN * (self.h / 1080.0);
        // On very narrow screens give up build text, then wordmark space,
        // before losing the prompts and the selected title (ten em at 24 px).
        let minimum = (2.0 * TAB_PROMPT + 240.0) * dp(unit) * self.density();
        let width = preferred.min((self.w - 2.0 * ends).max(minimum));
        let right = ((self.w + width) * 0.5).min(build_right);
        let left = (right - width).max(self.safe + logo_size + gap);
        let tabs = [left, 0.0, right.max(left), height];
        let brand_width = (left - gap - self.safe).max(logo_size);
        Banner { unit, height, logo_size, brand_width, tabs, action, build_right }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn screens() -> impl Iterator<Item = Screen> {
        let sizes =
            [(1280.0, 720.0), (1280.0, 800.0), (1920.0, 1080.0), (2560.0, 1080.0), (2560.0, 1440.0), (3440.0, 1440.0)];
        sizes.into_iter().flat_map(|(w, h)| {
            [(0.78, 0.025), (0.9, 0.025), (1.2, 0.05)].into_iter().flat_map(move |(k, safe)| {
                [(false, false), (false, true), (true, false), (true, true)]
                    .into_iter()
                    .map(move |(compact, bar)| Screen { w, h, unit: h / 720.0 * k, safe: h * safe, compact, bar })
            })
        })
    }

    #[test]
    fn banner_keeps_its_span_until_the_ends_need_the_space() {
        let span = |w| {
            let m = Screen { w, h: 1440.0, unit: 1.8, safe: 36.0, ..Screen::default() };
            let [left, _, right, _] = m.banner().tabs;
            right - left
        };
        for w in [5120.0, 3440.0, 3000.0, 2560.0] {
            assert!((span(w) - 1720.0).abs() < 0.01, "window width {w}");
        }
        assert!(span(1920.0) < span(2560.0));
        assert!(span(1440.0) < span(1920.0));
    }

    #[test]
    fn narrow_banner_leaves_room_for_both_prompts_and_a_title_at_large_menu_size() {
        for w in [640.0, 480.0, 400.0] {
            let m = Screen { w, h: 1440.0, unit: 2.4, safe: 72.0, ..Screen::default() };
            let b = m.banner();
            let [left, _, right, _] = b.tabs;
            let scale = dp(b.unit);
            assert!(right - left >= (2.0 * 72.0 + 240.0) * scale - 0.01, "{w}: {b:?}");
            assert!(b.brand_width >= b.logo_size && m.safe + b.brand_width <= left);
            assert!(right <= b.build_right && b.build_right < b.action[0]);
            assert_eq!(b.action[2], w - m.safe);
        }
    }

    #[test]
    fn banner_preserves_the_logo_build_and_exit_at_every_size() {
        for mut m in screens() {
            for ratio in [32.0 / 9.0, 21.0 / 9.0, 16.0 / 9.0, 1.6, 4.0 / 3.0, 1.25, 1.0, 0.75] {
                m.w = m.h * ratio;
                let b = m.banner();
                let [left, _, right, _] = b.tabs;
                assert!(left >= m.safe + b.brand_width && right < b.build_right, "{m:?}");
                assert!(b.brand_width >= b.logo_size + 5.0 * text_px(24.0 * b.unit, m.compact), "{m:?}");
                assert!(b.build_right - right + 0.01 >= 5.0 * text_px(15.0 * b.unit, m.compact), "{m:?}");
                assert!(b.build_right < b.action[0] && (b.action[2] - (m.w - m.safe)).abs() < 0.01, "{m:?}");
                assert!(right - left <= TAB_SPAN * (m.h / 1080.0) + 0.01 && right > left, "{m:?}");
                assert!((left + right - m.w).abs() < 0.01);
            }
        }
    }

    #[test]
    fn nothing_overlaps_on_any_screen_and_menu_size() {
        for m in screens() {
            let at = format!("{m:?}");
            let [cx, cy, cw, ch] = m.card();
            assert!(cx >= m.edge() && cy > m.banner_h() && cw > 0.0 && ch > 0.0, "{at}");
            let [hx, hy, hw, hh] = m.help();
            let gap = hx - (cx + cw);
            assert!(gap > 0.0 && gap <= 24.0 * dp(m.unit), "the help card right beside the card: {at}");
            assert!(hw > 150.0 * dp(m.unit) && hx >= m.edge() - 0.5 && hx + hw <= m.w - m.edge() + 0.5, "{at}");
            assert!((hy + hh - (cy + ch)).abs() < 0.5, "their bottoms level: {at}");
            assert!(hy >= m.banner_h(), "{at}");
            let by = m.h - if m.bar { bar_h(m.unit) } else { 0.0 };
            assert!(cy + ch < by && hy + hh < by, "the controller bar over neither: {at}");
            let p = m.page();
            assert!(p[0] > cx && p[2] < cx + cw && p[1] >= cy, "the page inside the card: {at}");
            // (compact: the page moved up with its card by the bar; the full size's ends at the bar's top)
            let lift = if m.bar && m.compact { m.hint_bar() } else { 0.0 };
            let bottom = p[3] - if m.bar { m.hint_bar() } else { 0.0 };
            assert!(p[1] - lift >= cy && bottom <= cy + ch, "the page inside the card: {at}");
            let t = m.banner().action;
            assert!(t[3] <= m.banner_h() && t[2] <= m.w, "{at}");
        }
    }

    #[test]
    fn compact_is_half_the_height_and_a_quarter_of_the_width() {
        for m in screens().filter(|m| m.compact) {
            let [_, _, w, h] = m.card();
            assert!((w - m.w * 0.25).abs() < 1.0 && (h - m.h * 0.5).abs() < 1.0, "{m:?}");
            let [x, y, w2, h2] = m.card();
            assert!((x - m.edge()).abs() < 0.5 && x + w2 < m.w, "at the left, its margin kept: {m:?}");
            let bar = if m.bar { bar_h(m.unit) } else { 0.0 };
            assert!((y + h2 + m.edge() + bar - m.h).abs() < 0.5, "at the bottom margin, or above the bar: {m:?}");
            let other = Screen { bar: !m.bar, ..m }.card();
            assert!(((other[1] - y).abs() - bar_h(m.unit)).abs() < 0.5, "the bar pushes it up: {m:?}");
            assert!(other[0] == x && other[2] == w2 && other[3] == h2, "only its place moves: {m:?}");
            let full = Screen { compact: false, ..m };
            assert!(m.banner_h() < full.banner_h() && m.help()[2] < full.help()[2] + 0.5, "{m:?}");
        }
    }

    #[test]
    fn compacts_text_never_goes_under_the_readable_size() {
        assert!((text_px(21.0 * 720.0 / 1080.0, true) - crate::text::LEGIBLE_PX).abs() < 0.01, "720 lines");
        assert!((text_px(21.0, true) - 21.0 * COMPACT_DENSITY).abs() < 0.01, "1080 lines: scaled");
        assert!((text_px(9.0, true) - 9.0).abs() < 0.01, "never more than at the full size");
        assert!((text_px(21.0, false) - 21.0).abs() < 0.01);
    }
}
