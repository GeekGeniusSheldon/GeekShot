//! Pure runtime render-scale math in exact twelfths of output resolution (`gpu/vk/scale_twelfth.h`).
//!
//! `0` = Dynamic (Auto / host DRS), `4..=12` = fixed `33%..=100%` (`twelfth / 12` per axis).
//! Legacy `.ini` / `settings.toml` / `--set` resolution IDs live separately in [`crate::upscaler_legacy_codec`].

/// Render scale in exact twelfths of output resolution (`0` = Dynamic, `4..=12` = `33%..=100%`).
pub type ScaleTwelfth = u8;

/// Dynamic resolution (`Auto`).
pub const TWELFTH_DYNAMIC: u8 = 0;
/// Lowest fixed twelfth (`4/12` = `33%`).
pub const MIN_TWELFTH: u8 = 4;
/// Highest fixed twelfth (`12/12` = `100%`).
pub const MAX_TWELFTH: u8 = 12;
/// Default fixed twelfth (`8/12` = `67%`) when Dynamic resolution turns off with no prior fixed stop.
pub const DEFAULT_FIXED_TWELFTH: u8 = 8;
/// Every fixed render-resolution twelfth in ascending order (`33%` through `100%`).
pub const RES_TWELFTHS: [u8; 9] = [4, 5, 6, 7, 8, 9, 10, 11, 12];

/// Whether `twelfth` is a fixed scale (`4..=12`).
#[must_use]
pub const fn is_fixed_twelfth(twelfth: i64) -> bool {
    twelfth >= MIN_TWELFTH as i64 && twelfth <= MAX_TWELFTH as i64
}

/// Whether `twelfth` is valid in memory (`0` Dynamic or `4..=12` fixed).
#[must_use]
pub const fn is_valid_twelfth(twelfth: i64) -> bool {
    twelfth == TWELFTH_DYNAMIC as i64 || is_fixed_twelfth(twelfth)
}

/// Exact rounded display percent for `twelfth` (`{4:33, 5:42, 6:50, 7:58, 8:67, 9:75, 10:83, 11:92, 12:100}`), `0` otherwise.
#[must_use]
pub const fn percent_of_twelfth(twelfth: i64) -> i64 {
    if is_fixed_twelfth(twelfth) { (twelfth * 100 + 6) / 12 } else { 0 }
}

/// Exact `1/10000` render scale for `twelfth` (`{4:3333, 5:4167, ..., 12:10000}`), `0` otherwise.
#[must_use]
pub const fn scale_ten_thousandths(twelfth: i64) -> i32 {
    if is_fixed_twelfth(twelfth) { ((twelfth * 10_000 + 6) / 12) as i32 } else { 0 }
}

/// Render size in pixels for `twelfth` at output `ow x oh` (both axes rounded up, matching C++ `share_size`).
#[must_use]
pub const fn size_of_twelfth(ow: u32, oh: u32, twelfth: i64) -> (u32, u32) {
    if !is_fixed_twelfth(twelfth) {
        return (0, 0);
    }
    let k = twelfth as u32;
    ((ow * k).div_ceil(12), (oh * k).div_ceil(12))
}

/// `drs_min_scale` option (`0..=5`) as a twelfth (`4..=9`); out-of-range falls back to `6` (`50%` default).
#[must_use]
pub const fn drs_min_twelfth_from_option(option: i64) -> u8 {
    if option >= 0 && option <= 5 { (option + MIN_TWELFTH as i64) as u8 } else { 6 }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn twelfth_math_matches_expected_percents_scales_and_sizes() {
        let want_pct = [33, 42, 50, 58, 67, 75, 83, 92, 100];
        let want_scale = [3333, 4167, 5000, 5833, 6667, 7500, 8333, 9167, 10000];
        for ((&t, &p), &s) in RES_TWELFTHS.iter().zip(&want_pct).zip(&want_scale) {
            assert!(is_fixed_twelfth(i64::from(t)));
            assert!(is_valid_twelfth(i64::from(t)));
            assert_eq!(percent_of_twelfth(i64::from(t)), p);
            assert_eq!(scale_ten_thousandths(i64::from(t)), s);
        }
        assert!(is_valid_twelfth(0) && !is_fixed_twelfth(0));
        assert!(!is_valid_twelfth(3) && !is_valid_twelfth(13) && !is_valid_twelfth(-1));
        assert_eq!(percent_of_twelfth(0), 0);
        assert_eq!(size_of_twelfth(4416, 1864, 4), (1472, 622));
        assert_eq!(size_of_twelfth(3840, 2160, 8), (2560, 1440));
        assert_eq!(size_of_twelfth(3840, 2160, 0), (0, 0));
        assert_eq!(drs_min_twelfth_from_option(0), 4);
        assert_eq!(drs_min_twelfth_from_option(5), 9);
        assert_eq!(drs_min_twelfth_from_option(-1), 6);
        assert_eq!(drs_min_twelfth_from_option(6), 6);
    }

    #[test]
    fn snap_twelfth_matches_main_rounded_percent_for_every_upscaler_and_twelfth() {
        use crate::upscaler_spec::{UPSCALER_SPECS, has_twelfth, snap_twelfth};

        // Main's exact rounded-percent snapping rule: nearest rounded display percent, larger twelfth on exact tie.
        let main_snap = |mask: u16, twelfth: i64| -> u8 {
            if !is_fixed_twelfth(twelfth) {
                return 0;
            }
            if has_twelfth(mask, twelfth) {
                return twelfth as u8;
            }
            let target = percent_of_twelfth(twelfth);
            let mut best = 0u8;
            let mut best_d = i64::MAX;
            for t in MIN_TWELFTH..=MAX_TWELFTH {
                if !has_twelfth(mask, i64::from(t)) {
                    continue;
                }
                let d = (percent_of_twelfth(i64::from(t)) - target).abs();
                if d < best_d || (d == best_d && t > best) {
                    best = t;
                    best_d = d;
                }
            }
            best
        };

        for spec in UPSCALER_SPECS {
            assert_eq!(snap_twelfth(spec.manual_twelfths, 0), 0, "{} Auto stays 0", spec.id);
            for t in MIN_TWELFTH..=MAX_TWELFTH {
                assert_eq!(
                    snap_twelfth(spec.manual_twelfths, i64::from(t)),
                    main_snap(spec.manual_twelfths, i64::from(t)),
                    "{} manual snap mismatch at twelfth {t}",
                    spec.id
                );
            }
        }
        // Key regression: Game's own at 58% (7/12) snaps to 50% (6/12, |58-50|=8), not 67% (8/12, |58-67|=9);
        // manual 83% (10/12) is kept and 92% (11/12) snaps to 100% (12/12).
        let game = UPSCALER_SPECS.iter().find(|s| s.id == "game").unwrap();
        assert_eq!(snap_twelfth(game.manual_twelfths, 7), 6);
        assert_eq!(snap_twelfth(game.manual_twelfths, 10), 10);
        assert_eq!(snap_twelfth(game.manual_twelfths, 11), 12);
        assert_eq!(game.legacy_toml_name, "game-s-own");
    }
}
