//! A DualSense's light bar following Link (host/pad_sdl.c sends it): a short red flash when he is hit, a slow orange
//! breath at one heart or less, else the pad's own blue.
//!
//! Ported from RenHDrum's reference patch for Longshot (github.com/trzz1214/RenHDrum,
//! integrations/recomp-c/reference/longshot-reference.patch; GPL-3.0-or-later): its colours and timings.

/// One heart or less, in quarter hearts.
const LOW_LIFE: i64 = 4;
/// A hit's flash.
const HIT_NS: i64 = 150_000_000;
/// The pause after a flash before the next: at most two a second.
const HIT_GAP_NS: i64 = 350_000_000;
/// The low-life breath's length.
const BREATH_NS: i64 = 1_000_000_000;
/// SDL's colour for the first player's DualSense.
pub const BASE: [u8; 3] = [0, 0, 64];

/// The bar from one look to the next.
#[derive(Debug)]
pub struct Bar {
    life: Option<i64>,
    hit_at: Option<i64>,
}

impl Bar {
    /// A bar that has seen nothing.
    #[must_use]
    pub const fn new() -> Self {
        Self { life: None, hit_at: None }
    }

    /// The colour at `now_ns` for `life` (quarter hearts). A fall in life that leaves some starts a flash, which wins
    /// over the breath.
    pub fn colour(&mut self, life: i64, now_ns: i64) -> [u8; 3] {
        let fell = self.life.is_some_and(|before| life < before);
        let rested = self.hit_at.is_none_or(|at| now_ns - at >= HIT_NS + HIT_GAP_NS);
        if fell && life > 0 && rested {
            self.hit_at = Some(now_ns);
        }
        self.life = Some(life);
        if self.hit_at.is_some_and(|at| now_ns - at < HIT_NS) {
            return [255, 0, 0];
        }
        if life <= 0 || life > LOW_LIFE {
            return BASE;
        }
        let t = now_ns.rem_euclid(BREATH_NS) as f64 / BREATH_NS as f64;
        let k = 0.15 + 0.85 * (1.0 - (std::f64::consts::TAU * t).cos()) / 2.0;
        [(255.0 * k).round() as u8, (64.0 * k).round() as u8, 0]
    }
}

impl Default for Bar {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_hit_flashes_red_and_low_life_breathes_orange() {
        let mut b = Bar::new();
        assert_eq!(b.colour(12, 0), BASE);
        assert_eq!(b.colour(8, 1_000_000_000), [255, 0, 0]);
        assert_eq!(b.colour(8, 1_200_000_000), BASE);
        // at one heart: half a breath in, full orange
        b.colour(4, 3_000_000_000);
        assert_eq!(b.colour(4, 3_500_000_000), [255, 64, 0]);
        assert_eq!(b.colour(0, 5_000_000_000), BASE, "dead: no flash, no breath");
    }
}
