//! Sole owner of legacy `.ini` / `settings.toml` / `launcher.ini` / `--set` resolution IDs (`0..=9`).
//!
//! Invoked strictly at external load/save boundaries so in-memory `OptionsDoc`, `LsSettings`, and C++ runtime code
//! always carry canonical monotonic twelfths (`0` = Dynamic, `4..=12` = `33%..=100%`).

use crate::scale_twelfth::{TWELFTH_DYNAMIC, is_valid_twelfth};

/// Number of legacy `resolution` stop IDs (`0..=9`).
pub const LEGACY_RES_COUNT: usize = 10;

/// Legacy disk/CLI `resolution` ID (`0..=9`) -> canonical twelfth (`0` or `4..=12`).
pub const LEGACY_RESOLUTION_TO_TWELFTH: [u8; LEGACY_RES_COUNT] = [0, 12, 9, 8, 6, 7, 4, 5, 10, 11];

/// Canonical twelfth (`0..=12`) -> legacy disk `resolution` ID (`0..=9`); invalid twelfths `1..=3` map to `0`.
pub const TWELFTH_TO_LEGACY_RESOLUTION: [i64; 13] = [0, 0, 0, 0, 6, 7, 4, 5, 3, 2, 8, 9, 1];

/// Convert a legacy `resolution` ID (`0..=9`) to its canonical twelfth (`0` or `4..=12`); out-of-range -> `0`.
#[must_use]
pub const fn twelfth_from_legacy_resolution(legacy_id: i64) -> u8 {
    if legacy_id >= 0 && (legacy_id as usize) < LEGACY_RES_COUNT {
        LEGACY_RESOLUTION_TO_TWELFTH[legacy_id as usize]
    } else {
        TWELFTH_DYNAMIC
    }
}

/// Convert a canonical twelfth (`0` or `4..=12`) to its legacy disk `resolution` ID (`0..=9`); invalid -> `0`.
#[must_use]
pub const fn legacy_resolution_from_twelfth(twelfth: i64) -> i64 {
    if is_valid_twelfth(twelfth) { TWELFTH_TO_LEGACY_RESOLUTION[twelfth as usize] } else { 0 }
}

/// Parse a `resolution` value from `settings.toml`, `--set`, or environment overrides.
///
/// Accepts legacy integers `"0".."9"` OR human strings `"auto"`, `"33%"`, `"42%"`, `"50%"`, `"58%"`, `"67%"`,
/// `"75%"`, `"83%"`, `"92%"`, `"100%"` (case-insensitive), returning a canonical twelfth (`0` or `4..=12`).
pub fn parse_resolution_override(text: &str) -> Result<u8, String> {
    let t = text.trim();
    if let Ok(n) = t.parse::<i64>() {
        if (0..LEGACY_RES_COUNT as i64).contains(&n) {
            return Ok(twelfth_from_legacy_resolution(n));
        }
        return Err(format!("resolution {n} is not in 0..=9 (or auto / 33%..100%)"));
    }
    match t.to_ascii_lowercase().as_str() {
        "auto" => Ok(0),
        "33%" => Ok(4),
        "42%" => Ok(5),
        "50%" => Ok(6),
        "58%" => Ok(7),
        "67%" => Ok(8),
        "75%" => Ok(9),
        "83%" => Ok(10),
        "92%" => Ok(11),
        "100%" => Ok(12),
        _ => Err(format!("\"{text}\" is not a resolution (auto, 33%..100%, or legacy 0..9)")),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::scale_twelfth::{RES_TWELFTHS, percent_of_twelfth};

    #[test]
    fn legacy_resolution_and_twelfth_form_an_exact_bijection() {
        for legacy in 0..LEGACY_RES_COUNT as i64 {
            let twelfth = twelfth_from_legacy_resolution(legacy);
            assert!(is_valid_twelfth(i64::from(twelfth)), "legacy {legacy} -> {twelfth}");
            assert_eq!(legacy_resolution_from_twelfth(i64::from(twelfth)), legacy, "round-trip legacy {legacy}");
        }
        for &twelfth in &RES_TWELFTHS {
            let legacy = legacy_resolution_from_twelfth(i64::from(twelfth));
            assert!((1..LEGACY_RES_COUNT as i64).contains(&legacy));
            assert_eq!(twelfth_from_legacy_resolution(legacy), twelfth, "round-trip twelfth {twelfth}");
        }
        assert_eq!(twelfth_from_legacy_resolution(-1), 0);
        assert_eq!(twelfth_from_legacy_resolution(10), 0);
        for bad in [-1, 1, 2, 3, 13] {
            assert_eq!(legacy_resolution_from_twelfth(bad), 0);
        }
    }

    #[test]
    fn parse_resolution_override_accepts_legacy_ints_and_percent_strings() {
        assert_eq!(parse_resolution_override("auto").unwrap(), 0);
        assert_eq!(parse_resolution_override("AUTO").unwrap(), 0);
        assert_eq!(parse_resolution_override("0").unwrap(), 0);
        for legacy in 1..LEGACY_RES_COUNT as i64 {
            let twelfth = twelfth_from_legacy_resolution(legacy);
            assert_eq!(parse_resolution_override(&legacy.to_string()).unwrap(), twelfth);
            let pct = format!("{}%", percent_of_twelfth(i64::from(twelfth)));
            assert_eq!(parse_resolution_override(&pct).unwrap(), twelfth);
        }
        assert!(parse_resolution_override("10").is_err());
        assert!(parse_resolution_override("-1").is_err());
        assert!(parse_resolution_override("66%").is_err());
        assert!(parse_resolution_override("auto-dynamic").is_err());
    }
}
