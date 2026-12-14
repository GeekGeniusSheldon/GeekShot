//! The built-in map cursor, pure: where it is on the pause map, moved by the right stick (or the mouse), drawn to the
//! nearest target when the stick lets go and snapping is on, and what it is on.

use std::collections::BTreeMap;

use super::super::{CursorEvent, Target};

/// The stick's dead zone.
pub const DEAD_ZONE: f32 = 0.2;
/// The cursor's top speed at a full stick, HUD pixels a second.
pub const SPEED: f32 = 900.0;
/// How far a target draws the cursor in when the stick is let go, HUD pixels.
pub const SNAP_RADIUS: f32 = 48.0;
/// How near the cursor must be to a target to be on it, HUD pixels.
pub const FOCUS_RADIUS: f32 = 24.0;
/// The share of the way to a snapped target closed each 1/60 s.
const SNAP_EASE: f32 = 0.35;

/// What moves the cursor this frame.
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct Input {
    /// The right stick, -1 to 1 an axis, y up.
    pub stick: [f32; 2],
    /// The mouse's place, when it moved.
    pub mouse: Option<[f32; 2]>,
    /// Confirm pressed this frame (the controller's A, or a click).
    pub confirm: bool,
    /// The frame's time, seconds.
    pub dt: f32,
    /// Pixels a 1080-line screen's pixel is (the speed and the radii are a 1080-line screen's; 0 counts as 1).
    pub px: f32,
}

/// The cursor.
#[derive(Debug, Default)]
pub struct Cursor {
    wants: BTreeMap<u32, bool>,
    pos: Option<[f32; 2]>,
    focused: Option<Target>,
    events: Vec<CursorEvent>,
}

impl Cursor {
    /// A mod wants it on (with snapping) or no longer.
    pub fn want(&mut self, owner: u32, on: bool, snap: bool) {
        if on {
            self.wants.insert(owner, snap);
        } else {
            self.wants.remove(&owner);
        }
        if self.wants.is_empty() {
            self.hide();
        }
    }

    /// Whether any mod wants it.
    #[must_use]
    pub fn on(&self) -> bool {
        !self.wants.is_empty()
    }

    /// Whether any mod that wants it wants snapping.
    #[must_use]
    pub fn snap(&self) -> bool {
        self.wants.values().any(|s| *s)
    }

    /// Where it is, while shown.
    #[must_use]
    pub fn pos(&self) -> Option<[f32; 2]> {
        self.pos
    }

    /// The map closed (or the cursor turned off): it goes, and what it was on is let go.
    pub fn hide(&mut self) {
        self.pos = None;
        if self.focused.take().is_some() {
            self.events.push(CursorEvent::Focused(None));
        }
    }

    /// One frame on the open pause map, `clip` the map's area (the cursor kept in it), `nearest` the target nearest a
    /// point within a radius and where that target is.
    pub fn step(
        &mut self,
        input: Input,
        clip: super::super::Rect,
        nearest: &mut dyn FnMut([f32; 2], f32) -> Option<(Target, [f32; 2])>,
    ) {
        if !self.on() {
            return;
        }
        let px = if input.px > 0.0 { input.px } else { 1.0 };
        let mut p = self.pos.unwrap_or([clip.x + clip.w / 2.0, clip.y + clip.h / 2.0]);
        let s = input.stick;
        let held = s[0].hypot(s[1]) > DEAD_ZONE;
        if let Some(m) = input.mouse {
            p = m;
        } else if held {
            // (the stick's own curve: slow near its middle)
            let k = SPEED * px * input.dt.clamp(0.0, 0.1);
            p = [p[0] + s[0] * s[0].abs() * k, p[1] - s[1] * s[1].abs() * k];
        } else if self.snap()
            && let Some((_, at)) = nearest(p, SNAP_RADIUS * px)
        {
            let t = 1.0 - (1.0 - SNAP_EASE).powf((input.dt * 60.0).clamp(0.0, 6.0));
            p = [p[0] + (at[0] - p[0]) * t, p[1] + (at[1] - p[1]) * t];
        }
        p = [p[0].clamp(clip.x, clip.x + clip.w), p[1].clamp(clip.y, clip.y + clip.h)];
        self.pos = Some(p);
        let now = nearest(p, FOCUS_RADIUS * px).map(|(t, _)| t);
        let same = match (&now, &self.focused) {
            (Some(a), Some(b)) => same_target(a, b),
            (None, None) => true,
            _ => false,
        };
        if !same {
            self.events.push(CursorEvent::Focused(now.clone()));
        }
        // (the same target with its state changed, a chest opened: kept as it is now, told as focused only once)
        self.focused = now;
        if input.confirm
            && let Some(t) = &self.focused
        {
            self.events.push(CursorEvent::Chosen(t.clone()));
        }
    }

    /// The events since the last call.
    pub fn take_events(&mut self) -> Vec<CursorEvent> {
        std::mem::take(&mut self.events)
    }
}

/// Whether two targets are the same one: a marker by its layer and id, a game icon by its kind, placement and spot
/// (what it shows, whether it is done, aside).
#[must_use]
pub fn same_target(a: &Target, b: &Target) -> bool {
    match (a, b) {
        (Target::Marker { layer: la, id: ia }, Target::Marker { layer: lb, id: ib }) => {
            la.owner == lb.owner && la.name == lb.name && ia == ib
        }
        (Target::Game(x), Target::Game(y)) => x.kind == y.kind && x.placement == y.placement && x.spot == y.spot,
        _ => false,
    }
}

#[cfg(test)]
mod tests {
    use super::super::super::{LayerKey, Rect};
    use super::*;

    fn target(id: &str) -> Target {
        Target::Marker { layer: LayerKey { owner: 1, name: "l".into(), order: 0 }, id: id.into() }
    }

    const CLIP: Rect = Rect { x: 0.0, y: 0.0, w: 1000.0, h: 600.0 };

    #[test]
    fn the_stick_moves_it_and_a_target_draws_it_in() {
        let mut c = Cursor::default();
        let mut none = |_: [f32; 2], _: f32| None;
        c.step(Input { stick: [1.0, 0.0], dt: 1.0 / 60.0, ..Input::default() }, CLIP, &mut none);
        assert_eq!(c.pos(), None, "off until a mod wants it");
        c.want(3, true, true);
        c.step(Input { stick: [1.0, 1.0], dt: 1.0 / 60.0, ..Input::default() }, CLIP, &mut none);
        let p = c.pos().unwrap();
        assert!((p[0] - 515.0).abs() < 0.01 && (p[1] - 285.0).abs() < 0.01, "{p:?}");
        let at = [p[0] + 20.0, p[1]];
        let mut one = |q: [f32; 2], r: f32| ((q[0] - at[0]).hypot(q[1] - at[1]) <= r).then(|| (target("a"), at));
        for _ in 0..30 {
            c.step(Input { dt: 1.0 / 60.0, ..Input::default() }, CLIP, &mut one);
        }
        let p = c.pos().unwrap();
        assert!((p[0] - at[0]).abs() < 0.1, "{p:?}");
        c.step(Input { confirm: true, dt: 1.0 / 60.0, ..Input::default() }, CLIP, &mut one);
        assert_eq!(c.take_events(), [CursorEvent::Focused(Some(target("a"))), CursorEvent::Chosen(target("a"))]);
        c.step(Input { mouse: Some([5000.0, -3.0]), dt: 1.0 / 60.0, ..Input::default() }, CLIP, &mut one);
        assert_eq!(c.pos(), Some([1000.0, 0.0]), "kept in the map");
        assert_eq!(c.take_events(), [CursorEvent::Focused(None)]);
        c.want(3, false, false);
        assert_eq!(c.pos(), None);
    }

    #[test]
    fn a_target_whose_state_changes_is_focused_once() {
        use super::super::super::{GameIcon, GameIconKind, Spot};
        let icon = |done: bool| {
            Target::Game(GameIcon {
                kind: GameIconKind::Chest,
                placement: Some("00000000000000aa".into()),
                spot: Spot { page: "P".into(), xz: [0.0, 0.0], floor: None },
                shown: true,
                done,
            })
        };
        let mut c = Cursor::default();
        c.want(1, true, false);
        let mut closed = |_: [f32; 2], _: f32| Some((icon(false), [500.0, 300.0]));
        c.step(Input { dt: 1.0 / 60.0, ..Input::default() }, CLIP, &mut closed);
        assert_eq!(c.take_events(), [CursorEvent::Focused(Some(icon(false)))]);
        let mut opened = |_: [f32; 2], _: f32| Some((icon(true), [500.0, 300.0]));
        c.step(Input { dt: 1.0 / 60.0, ..Input::default() }, CLIP, &mut opened);
        assert_eq!(c.take_events(), [], "opening the chest is not a new focus");
        c.step(Input { confirm: true, dt: 1.0 / 60.0, ..Input::default() }, CLIP, &mut opened);
        assert_eq!(c.take_events(), [CursorEvent::Chosen(icon(true))], "chosen as it is now");
    }
}
