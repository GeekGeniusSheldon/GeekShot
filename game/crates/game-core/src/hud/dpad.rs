//! Visual overrides of the four shortcut pictures in the player's D-pad layout.
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Mutex, MutexGuard};

use game_sites::{Handler, SiteCx, SiteId};

use crate::layout::menus::{
    LAYOUT_COUNT, LAYOUT_PANES, LAYOUT_RES, PANE_LAYOUT, PANE_SIZE, PANE_X, PANE_Y, RES_NAME, RES_PANE_NAMES,
};
use crate::mem;

const DRAW: &str = "hud.dpadIcon";
const GUIDE: &[u8] = b"PaGuideCross_00\0";
const VISIBLE: u32 = 1;
const DIRECTION_MASK: u64 = 0xf;

/// A position around the gameplay D-pad.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Direction {
    /// Headgear.
    Up,
    /// Boots.
    Down,
    /// Ocarina.
    Left,
    /// Navi.
    Right,
}

impl Direction {
    const ALL: [Self; 4] = [Self::Up, Self::Down, Self::Left, Self::Right];
    const fn pane(self) -> &'static [u8] {
        match self {
            Self::Up => b"N_Up_00\0",
            Self::Down => b"N_Down_00\0",
            Self::Left => b"N_Ocarina_00\0",
            Self::Right => b"N_Navi_00\0",
        }
    }

    // The top and bottom parts are offset inside their animation groups. Navi's visible drawing is also
    // offset inside its group. The ocarina group's origin is centred on its artwork.
    const fn picture(self) -> (u64, &'static [u8]) {
        match self {
            Self::Up => (1, b"Pa_Up_00\0"),
            Self::Down => (1, b"Pa_Down_00\0"),
            Self::Left => (0, self.pane()),
            Self::Right => (3, b"P_Navi_01\0"),
        }
    }

    /// Find a direction by its public HUD element name.
    pub const fn parse(name: &str) -> Option<Self> {
        match name.as_bytes() {
            b"dpadUp" => Some(Self::Up),
            b"dpadDown" => Some(Self::Down),
            b"dpadLeft" => Some(Self::Left),
            b"dpadRight" => Some(Self::Right),
            _ => None,
        }
    }
}

#[derive(Clone, Copy)]
struct Anchor {
    xy: [f32; 2],
    drawn_ns: i64,
}

struct Overrides {
    // The low four bits are the hidden slots. The high bits change whenever a slot's visibility changes.
    request: AtomicU64,
    anchors: Mutex<[Option<Anchor>; 4]>,
}

impl Overrides {
    const fn new() -> Self {
        Self { request: AtomicU64::new(0), anchors: Mutex::new([None; 4]) }
    }

    fn anchors(&self) -> MutexGuard<'_, [Option<Anchor>; 4]> {
        self.anchors.lock().unwrap_or_else(std::sync::PoisonError::into_inner)
    }

    // Report the first hide or final release so the main thread can attach or detach the draw hook.
    fn set_visible(&self, direction: Direction, visible: bool) -> Option<bool> {
        let mut anchors = self.anchors();
        let request = self.request.load(Ordering::Relaxed);
        let before = request & DIRECTION_MASK;
        let bit = 1 << direction as u8;
        let after = if visible { before & !bit } else { before | bit };
        if before == after {
            return None;
        }
        let generation = (request & !DIRECTION_MASK).wrapping_add(DIRECTION_MASK + 1);
        self.request.store(generation | after, Ordering::Relaxed);
        anchors[direction as usize] = None;
        ((before != 0) != (after != 0)).then_some(after != 0)
    }

    fn publish(&self, direction: Direction, request: u64, anchor: Option<Anchor>) {
        let mut anchors = self.anchors();
        // A draw already in flight must not refill a cleared anchor, even if the same slot is hidden again.
        if self.request.load(Ordering::Relaxed) == request {
            anchors[direction as usize] = anchor;
        }
    }

    fn anchor(&self, direction: Direction) -> Option<Anchor> {
        if self.request.load(Ordering::Relaxed) & (1 << direction as u8) == 0 {
            return None;
        }
        self.anchors()[direction as usize]
    }

    fn draw_flags(&self, pane: u64, flags: u32) -> u32 {
        let request = self.request.load(Ordering::Relaxed);
        let mask = (request & DIRECTION_MASK) as u8;
        if mask == 0 {
            return flags;
        }
        let Some((direction, picture)) = shortcut_at(pane, mask) else { return flags };
        let anchor = if flags & VISIBLE != 0
            && !super::player_hidden()
            && !crate::pause::hud_hidden()
            && let Some(picture) = picture
            && let (Some(x), Some(y)) = (PANE_X.read(picture), PANE_Y.read(picture))
            && x.is_finite()
            && y.is_finite()
        {
            Some(Anchor { xy: [x, y], drawn_ns: host_sys::time::now_ns() })
        } else {
            None
        };
        self.publish(direction, request, anchor);
        flags & !VISIBLE
    }
}

static OVERRIDES: Overrides = Overrides::new();
static PROJECTION: AtomicU64 = AtomicU64::new(0x3f80_0000_3f80_0000);

/// Whether the game's build places the draw hook.
pub fn available() -> bool {
    game_sites::placed(DRAW)
}

/// Publish the newest request for this direction. Install the hot site's owner only while an icon is hidden.
pub fn visible(direction: Direction, visible: bool) {
    if let Some(active) = OVERRIDES.set_visible(direction, visible)
        && let Some(site) = SiteId::by_name(DRAW)
    {
        let _ = game_sites::chain::set_owner(site, active.then_some(Handler::Fn(on_draw)));
    }
}

/// The gameplay HUD projection the last present set up, as multiples of the game's stock scale.
pub fn projection(x: f32, y: f32) {
    let scale = |v| if v > 0.0 { v } else { 1.0 };
    let packed = u64::from(scale(x).to_bits()) | (u64::from(scale(y).to_bits()) << 32);
    PROJECTION.store(packed, Ordering::Relaxed);
}

/// The last drawn centre as fractions of the native picture, measured from its top left.
pub fn anchor(direction: Direction) -> Option<[f32; 2]> {
    if super::player_hidden() || crate::pause::hud_hidden() || crate::menus::up_now() {
        return None;
    }
    let a = OVERRIDES.anchor(direction)?;
    if host_sys::time::now_ns().saturating_sub(a.drawn_ns) > 100_000_000 {
        return None;
    }
    let packed = PROJECTION.load(Ordering::Relaxed);
    let qx = f32::from_bits(packed as u32);
    let qy = f32::from_bits((packed >> 32) as u32);
    Some([0.5 + a.xy[0] * qx / 3840.0, 0.5 - a.xy[1] * qy / 2160.0])
}

fn name_is(ptr: u64, name: &[u8]) -> bool {
    let mut bytes = [0; GUIDE.len()];
    let bytes = &mut bytes[..name.len()];
    mem::read_bytes(ptr, 0, bytes) && bytes == name
}

fn shortcut_at(pane: u64, mask: u8) -> Option<(Direction, Option<u64>)> {
    let layout = PANE_LAYOUT.read_ptr(pane)?;
    let resource = LAYOUT_RES.read_ptr(layout)?;
    if !name_is(RES_NAME.read_ptr(resource)?, GUIDE) {
        return None;
    }
    let panes = LAYOUT_PANES.read_ptr(layout)?;
    let offset = pane.checked_sub(panes)?;
    let index = offset / PANE_SIZE;
    let count = u64::from(LAYOUT_COUNT.read(layout)?);
    if !offset.is_multiple_of(PANE_SIZE) || index >= count {
        return None;
    }
    let names = RES_PANE_NAMES.read_ptr(resource)?;
    let name = mem::read_ptr(names, index * 8)?;
    let direction = Direction::ALL.into_iter().find(|&d| mask & (1 << d as u8) != 0 && name_is(name, d.pane()))?;
    let (after, picture) = direction.picture();
    let at = index + after;
    let anchor = (at < count)
        .then(|| mem::read_ptr(names, at * 8))
        .flatten()
        .filter(|&ptr| name_is(ptr, picture))
        .map(|_| panes + at * PANE_SIZE);
    Some((direction, anchor))
}

/// The native draw iterator will skip an invisible pane's entire subtree. Change the tested register alone, so
/// releasing a request reveals the current native state, including changes made while the picture was hidden.
fn on_draw(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    let before = g.w(8);
    let after = OVERRIDES.draw_flags(g.x(0), before);
    if before != after {
        g.set_w(8, after);
    }
    cx.next()
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::fake;

    #[test]
    fn hud_dpad_only_hides_the_requested_pane_of_the_shortcut_layout() {
        let layout = 0x9106_0000;
        fake::map(layout, 0x5000);
        let resource = layout + 0x1000;
        let names = layout + 0x2000;
        let panes = layout + 0x3000;
        let layout_name = layout + 0x4000;
        fake::write(layout_name, GUIDE);
        assert!(LAYOUT_PANES.write(layout, panes));
        assert!(LAYOUT_COUNT.write(layout, 5));
        assert!(LAYOUT_RES.write(layout, resource));
        assert!(RES_NAME.write(resource, layout_name));
        assert!(RES_PANE_NAMES.write(resource, names));
        for (index, direction) in Direction::ALL.into_iter().enumerate() {
            let i = index as u64;
            let name = layout_name + 0x100 + 32 * i;
            let pane = panes + PANE_SIZE * i;
            fake::write(name, direction.pane());
            fake::write_u64(names + i * 8, name);
            assert!(PANE_LAYOUT.write(pane, layout));
            let bit = 1 << (direction as u8);
            assert_eq!(shortcut_at(pane, bit).map(|(direction, _)| direction), Some(direction));
            assert_eq!(shortcut_at(pane, !bit), None);
        }
        let glyph = panes + PANE_SIZE * 4;
        let glyph_name = layout_name + 0x200;
        assert!(PANE_LAYOUT.write(glyph, layout));
        fake::write(glyph_name, b"T_ShortCutUD_00\0");
        fake::write_u64(names + 4 * 8, glyph_name);
        assert_eq!(shortcut_at(glyph, 0xf), None);
        fake::write(glyph_name, Direction::Right.picture().1);
        assert!(LAYOUT_COUNT.write(layout, 7));
        fake::write_u64(names + 6 * 8, glyph_name);
        let right = panes + PANE_SIZE * 3;
        assert_eq!(shortcut_at(right, 0xf), Some((Direction::Right, Some(panes + PANE_SIZE * 6))));
        let picture = panes + PANE_SIZE * 6;
        assert!(PANE_X.write(picture, -320.0));
        assert!(PANE_Y.write(picture, 240.0));
        let overrides = Overrides::new();
        assert_eq!(overrides.set_visible(Direction::Right, false), Some(true));
        assert_eq!(overrides.draw_flags(right, 0b111), 0b110, "only the visible bit is cleared");
        assert_eq!(overrides.draw_flags(glyph, 0b111), 0b111);
        assert_eq!(overrides.draw_flags(panes, 0b111), 0b111);
        assert_eq!(overrides.anchor(Direction::Right).map(|a| a.xy), Some([-320.0, 240.0]));
        assert_eq!(overrides.draw_flags(right, 0b110), 0b110);
        assert!(overrides.anchor(Direction::Right).is_none(), "the game hid the shortcut");
        assert_eq!(overrides.draw_flags(right, 0b111), 0b110);
        assert!(overrides.anchor(Direction::Right).is_some());

        assert!(crate::hud::toggle_gameplay());
        overrides.draw_flags(right, 0b111);
        let hidden = overrides.anchor(Direction::Right);
        assert!(!crate::hud::toggle_gameplay());
        assert!(hidden.is_none(), "a collapsed projection still traverses visible panes");
        assert!(overrides.anchor(Direction::Right).is_none());
        assert!(PANE_X.write(picture, -240.0));
        overrides.draw_flags(right, 0b111);
        assert_eq!(overrides.anchor(Direction::Right).map(|a| a.xy), Some([-240.0, 240.0]));
        assert_eq!(overrides.set_visible(Direction::Right, true), Some(false));
        assert_eq!(overrides.draw_flags(right, 0b111), 0b111);
        assert!(overrides.anchor(Direction::Right).is_none());
        fake::write(layout_name, b"AnotherLayout_0\0");
        assert_eq!(shortcut_at(panes, 0xf), None);
    }

    #[test]
    fn a_late_draw_cannot_publish_an_anchor_for_a_new_hide() {
        let overrides = Overrides::new();
        let direction = Direction::Down;
        assert_eq!(overrides.set_visible(Direction::Up, false), Some(true));
        let other_request = overrides.request.load(Ordering::Relaxed);
        let other = Anchor { xy: [5.0, 10.0], drawn_ns: 0 };
        overrides.publish(Direction::Up, other_request, Some(other));

        assert_eq!(overrides.set_visible(direction, false), None);
        let first = overrides.request.load(Ordering::Relaxed);
        assert_eq!(overrides.set_visible(direction, true), None);
        assert_eq!(overrides.set_visible(direction, false), None);

        let stale = Anchor { xy: [12.0, 24.0], drawn_ns: 1 };
        overrides.publish(direction, first, Some(stale));
        assert!(overrides.anchor(direction).is_none());

        let current = overrides.request.load(Ordering::Relaxed);
        let fresh = Anchor { xy: [36.0, 48.0], drawn_ns: 2 };
        overrides.publish(direction, current, Some(fresh));
        overrides.publish(direction, first, Some(stale));
        assert_eq!(overrides.anchor(direction).map(|a| a.xy), Some(fresh.xy));
        assert_eq!(overrides.anchor(Direction::Up).map(|a| a.xy), Some(other.xy));
    }
}
