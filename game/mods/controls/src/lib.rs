//! Native input for the required Controls system mod. Down is sampled before the Toggle latch.
use game_core::hud::Element;
use std::sync::Mutex;

struct Controls;

api::native_mod!(Controls, keys: ["minimap_button", "minimap"]);

static PRESS: Mutex<Option<Press>> = Mutex::new(None);

impl api::Mod for Controls {
    fn start(&mut self, _cx: &mut api::ModCx<'_>) -> Result<(), api::ModError> {
        *PRESS.lock().unwrap_or_else(|e| e.into_inner()) = Some(Press::default());
        Ok(())
    }

    fn stop(&mut self, _cx: &mut api::ModCx<'_>) {
        *PRESS.lock().unwrap_or_else(|e| e.into_inner()) = None;
        Element::Minimap.preference(false, None);
    }
}

const DOWN: u64 = 1 << 15;
const SHOWN: i32 = 1;
const HIDDEN: i32 = 2;

#[derive(Default)]
struct Press {
    held: bool,
    since: Option<i64>,
    consumed: bool,
    tap_until: i64,
    queued: u8,
    gap_until: i64,
    source: i32,
}

impl Press {
    fn sample(&mut self, down: bool, playing: bool, now: i64, source: i32) -> (bool, bool) {
        // Losing keyboard focus or switching to exclusive input can drop a button without a release.
        if self.source != source {
            // A controller can report the same physical hold before and after focus changes.
            // Cancel pending taps and keep ownership of a hold only if the shortcut had taken it.
            let carried = down && self.held;
            let consumed = carried && (self.consumed || self.since.is_some());
            *self = Self { source, held: carried, consumed, ..Self::default() };
        }
        if source == 0 {
            // No reliable release sample while the host owns input.
            self.held = true;
            return (false, down);
        }
        self.step(down, playing, now)
    }

    // (toggle, pass through). Keep a tap visible across several controller reads.
    fn step(&mut self, down: bool, playing: bool, now: i64) -> (bool, bool) {
        if down && !self.held && playing {
            self.since = Some(now);
        }
        self.held = down;
        if !playing {
            self.since = None;
            self.queued = 0;
            self.tap_until = 0;
            self.gap_until = 0;
        }
        let fire = self.since.is_some_and(|start| now - start >= 350_000_000);
        if fire {
            self.since = None;
            self.consumed = down;
        }
        if !down {
            self.consumed = false;
            if self.since.take().is_some() {
                self.queued = self.queued.saturating_add(1);
            }
        }
        // Leave a release between queued taps long enough for a game frame to see it.
        if self.queued != 0 && now >= self.gap_until {
            self.queued -= 1;
            self.tap_until = now + 100_000_000;
            self.gap_until = self.tap_until + 50_000_000;
        }
        (fire, (down && self.since.is_none() && !self.consumed) || now < self.tap_until)
    }
}

/// The buttons to deliver and, on a hold, the new profile choice.
pub fn minimap_input(buttons: u64, enabled: bool, mode: i32, source: i32, now: i64) -> (u64, Option<i32>) {
    let Ok(mut slot) = PRESS.try_lock() else { return (buttons, None) };
    let Some(press) = slot.as_mut() else { return (buttons, None) };
    let map = Element::Minimap;
    let shown = match mode {
        SHOWN => Some(true),
        HIDDEN => Some(false),
        _ => None,
    };
    if !enabled {
        *press = Press::default();
        map.preference(enabled, shown);
        return (buttons, None);
    }
    let (fire, pass) = press.sample(buttons & DOWN != 0, map.playing(), now, source);
    let choice = fire.then(|| !shown.unwrap_or_else(|| map.visible()));
    map.preference(true, choice.or(shown));
    (if pass { buttons | DOWN } else { buttons & !DOWN }, choice.map(|v| if v { SHOWN } else { HIDDEN }))
}

#[cfg(test)]
mod tests {
    use super::Press;
    #[test]
    fn hold_fires_once_at_350_ms() {
        let mut p = Press::default();
        assert_eq!(p.step(true, true, 0), (false, false));
        assert_eq!(p.step(true, true, 349_999_999), (false, false));
        assert_eq!(p.step(true, true, 350_000_000), (true, false));
        assert_eq!(p.step(true, true, 900_000_000), (false, false));
        assert_eq!(p.step(false, true, 910_000_000), (false, false));
    }
    #[test]
    fn tap_and_interrupted_hold_reach_the_game() {
        let mut p = Press::default();
        p.step(true, true, 0);
        assert_eq!(p.step(false, true, 349_000_000), (false, true));
        assert_eq!(p.step(false, true, 449_000_000), (false, false));
        p.step(true, true, 500_000_000);
        assert_eq!(p.step(true, false, 600_000_000), (false, true));
        assert_eq!(p.step(true, true, 900_000_000), (false, true));
    }

    #[test]
    fn quick_taps_have_two_edges() {
        let mut p = Press::default();
        let mut edges = 0;
        let mut last = false;
        for ms in 0..300 {
            let (fire, pass) = p.step(ms < 20 || (40..60).contains(&ms), true, ms * 1_000_000);
            assert!(!fire);
            if pass && !last {
                edges += 1;
            }
            last = pass;
        }
        assert_eq!(edges, 2);
    }

    #[test]
    fn a_menu_cancels_the_tap_tail() {
        let mut p = Press::default();
        p.step(true, true, 0);
        assert_eq!(p.step(false, true, 10), (false, true));
        assert_eq!(p.step(false, false, 20), (false, false));
        assert_eq!(p.step(false, true, 30), (false, false));
    }

    #[test]
    fn release_sample_can_cross_the_threshold() {
        let mut p = Press::default();
        assert_eq!(p.step(true, true, 0), (false, false));
        assert_eq!(p.step(true, true, 349_000_000), (false, false));
        assert_eq!(p.step(false, true, 351_000_000), (true, false));
        assert_eq!(p.step(false, true, 355_000_000), (false, false));
    }

    #[test]
    fn changing_input_source_never_manufactures_a_release() {
        for next in [0, 2, 3] {
            let mut p = Press::default();
            p.sample(true, true, 0, 1);
            assert_eq!(p.sample(false, true, 100_000_000, next), (false, false));
            assert_eq!(p.sample(false, true, 110_000_000, 1), (false, false));
        }
    }

    #[test]
    fn continuous_down_across_focus_changes_needs_a_fresh_press() {
        let mut p = Press::default();
        assert_eq!(p.sample(true, true, 0, 1), (false, false));
        assert_eq!(p.sample(true, true, 350_000_000, 1), (true, false));
        assert_eq!(p.sample(true, true, 400_000_000, 2), (false, false));
        assert_eq!(p.sample(true, true, 800_000_000, 2), (false, false));
        assert_eq!(p.sample(true, true, 900_000_000, 1), (false, false));
        assert_eq!(p.sample(true, true, 1_300_000_000, 1), (false, false));
        assert_eq!(p.sample(false, true, 1_350_000_000, 1), (false, false));
        assert_eq!(p.sample(true, true, 1_400_000_000, 1), (false, false));
        assert_eq!(p.sample(true, true, 1_750_000_000, 1), (true, false));
    }

    #[test]
    fn a_down_passed_to_the_map_stays_down_across_focus_changes() {
        let mut p = Press::default();
        assert_eq!(p.sample(true, false, 0, 1), (false, true));
        assert_eq!(p.sample(true, false, 100_000_000, 2), (false, true));
        assert_eq!(p.sample(true, true, 500_000_000, 1), (false, true));
        assert_eq!(p.sample(true, true, 900_000_000, 1), (false, true));
        assert_eq!(p.sample(false, true, 910_000_000, 1), (false, false));
    }
}
