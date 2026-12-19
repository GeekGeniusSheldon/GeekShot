//! Sole owner of legacy `.ini` / `settings.toml` / `launcher.ini` / `--set` upscaler (`0..=10`) and resolution
//! (`0..=9`) IDs.
//!
//! Invoked strictly at external load/save boundaries so in-memory `OptionsDoc`, `LsSettings`, and C++ runtime code
//! always carry canonical dense engines (`0..=7`) and monotonic twelfths (`0` = Dynamic, `4..=12` = `33%..=100%`).

use crate::scale_twelfth::{MAX_TWELFTH, TWELFTH_DYNAMIC, is_valid_twelfth};
use crate::upscaler_spec::{UPSCALER_COUNT, UPSCALER_SPECS, Upscaler, spec_of};

/// Number of legacy `resolution` stop IDs (`0..=9`).
pub const LEGACY_RES_COUNT: usize = 10;

/// Number of legacy `dlss` upscaler IDs (`0..=10`).
pub const LEGACY_UPSCALER_COUNT: usize = 11;

/// Legacy disk/CLI `resolution` ID (`0..=9`) -> canonical twelfth (`0` or `4..=12`).
pub const LEGACY_RESOLUTION_TO_TWELFTH: [u8; LEGACY_RES_COUNT] = [0, 12, 9, 8, 6, 7, 4, 5, 10, 11];

/// Canonical twelfth (`0..=12`) -> legacy disk `resolution` ID (`0..=9`); invalid twelfths `1..=3` map to `0`.
pub const TWELFTH_TO_LEGACY_RESOLUTION: [i64; 13] = [0, 0, 0, 0, 6, 7, 4, 5, 3, 2, 8, 9, 1];

/// Convert a runtime upscaler index (`0..=7`) to its [`Upscaler`] enum; out-of-range -> [`Upscaler::Game`].
#[must_use]
pub const fn upscaler_from_runtime(v: i64) -> Upscaler {
    match v {
        0 => Upscaler::Game,
        1 => Upscaler::Dlss,
        2 => Upscaler::Fsr3,
        3 => Upscaler::Fsr4,
        4 => Upscaler::Xess,
        5 => Upscaler::Sgsr2,
        6 => Upscaler::Mako,
        7 => Upscaler::Off,
        _ => Upscaler::Game,
    }
}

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

/// Decode a legacy `.ini` upscaler ID (`0..=10`) into `(engine, is_native_aa)`. Out-of-range -> `(Game, false)`.
#[must_use]
pub const fn decode_legacy_upscaler(legacy_dlss: i64) -> (Upscaler, bool) {
    let mut i = 0usize;
    while i < UPSCALER_COUNT {
        let sp = &UPSCALER_SPECS[i];
        if sp.legacy_ini_id as i64 == legacy_dlss {
            return (upscaler_from_runtime(i as i64), false);
        }
        if let Some(aa_id) = sp.legacy_native_aa_ini_id
            && aa_id as i64 == legacy_dlss
        {
            return (upscaler_from_runtime(i as i64), true);
        }
        i += 1;
    }
    (Upscaler::Game, false)
}

/// Decode a coupled legacy `(dlss, resolution)` pair (`0..=10`, `0..=9`) into canonical `(Upscaler, twelfth)`.
///
/// Legacy Native AA IDs (`2` = DLAA, `5` = FSR 4 Native AA, `8` = XeSS Native AA) always decode to `(engine, 12)`,
/// ignoring any stale leftover `legacy_res`.
#[must_use]
pub const fn decode_legacy_pair(legacy_dlss: i64, legacy_res: i64) -> (Upscaler, u8) {
    let (engine, is_aa) = decode_legacy_upscaler(legacy_dlss);
    if is_aa { (engine, MAX_TWELFTH) } else { (engine, twelfth_from_legacy_resolution(legacy_res)) }
}

/// Encode canonical `(Upscaler, twelfth)` into a coupled legacy `(dlss, resolution)` disk pair (`0..=10`, `0..=9`).
///
/// When `twelfth == 12` on an engine with a legacy Native AA ID (`Dlss`/`Fsr4`/`Xess`), emits `(aa_id, 1)`.
#[must_use]
pub const fn encode_legacy_pair(upscaler: Upscaler, twelfth: u8) -> (i64, i64) {
    let sp = spec_of(upscaler);
    if twelfth == MAX_TWELFTH
        && let Some(aa_id) = sp.legacy_native_aa_ini_id
    {
        return (aa_id as i64, 1);
    }
    (sp.legacy_ini_id as i64, legacy_resolution_from_twelfth(twelfth as i64))
}

/// Legacy `settings.toml` choice name for canonical `(Upscaler, twelfth)`.
#[must_use]
pub const fn legacy_toml_name_for(upscaler: Upscaler, twelfth: u8) -> &'static str {
    let sp = spec_of(upscaler);
    if twelfth == MAX_TWELFTH
        && let Some(aa_name) = sp.legacy_native_aa_toml_name
    {
        return aa_name;
    }
    sp.legacy_toml_name
}

/// Normalize a choice label/slug to lowercase ASCII with `-` separators (matching `settings_file::name_of`).
fn slug_of(label: &str) -> String {
    let mut out = String::new();
    for ch in label.chars() {
        if ch.is_ascii_alphanumeric() {
            out.push(ch.to_ascii_lowercase());
        } else if !out.is_empty() && !out.ends_with('-') {
            out.push('-');
        }
    }
    while out.ends_with('-') {
        out.pop();
    }
    out
}

/// Parse an `upscaler` (`dlss`) value from `settings.toml`, `--set`, or environment overrides.
///
/// Accepts all 11 historical TOML names (case-insensitive, label or slug) and optionally legacy integers `"0".."10"`.
/// Returns `(Upscaler, is_native_aa)`.
pub fn parse_upscaler_name(text: &str) -> Result<(Upscaler, bool), String> {
    let slug = slug_of(text.trim());
    // Accept both historical choice_name("Game's own") = "game-s-own" and the "games-own" alias.
    if slug == "games-own" {
        return Ok((Upscaler::Game, false));
    }
    for (i, sp) in UPSCALER_SPECS.iter().enumerate() {
        if sp.legacy_toml_name == slug {
            return Ok((upscaler_from_runtime(i as i64), false));
        }
        if sp.legacy_native_aa_toml_name == Some(slug.as_str()) {
            return Ok((upscaler_from_runtime(i as i64), true));
        }
    }
    let names: Vec<&str> = UPSCALER_SPECS.iter().map(|s| s.legacy_toml_name).collect();
    Err(format!("\"{text}\" is not one of its choices ({})", names.join(", ")))
}

/// Parse an `upscaler` (`dlss`) override accepting either legacy integer `"0".."10"` or any of the 11 TOML names.
pub fn parse_upscaler_override(text: &str) -> Result<(Upscaler, bool), String> {
    let t = text.trim();
    if let Ok(n) = t.parse::<i64>() {
        if (0..LEGACY_UPSCALER_COUNT as i64).contains(&n) {
            return Ok(decode_legacy_upscaler(n));
        }
        return Err(format!("upscaler {n} is not in 0..=10 (or a choice name)"));
    }
    parse_upscaler_name(t)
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
    fn coupled_legacy_pair_round_trips_all_11_by_10_combinations() {
        // Every legacy (dlss 0..=10, res 0..=9) decodes cleanly and re-encodes stably.
        for legacy_dlss in 0..LEGACY_UPSCALER_COUNT as i64 {
            for legacy_res in 0..LEGACY_RES_COUNT as i64 {
                let (engine, twelfth) = decode_legacy_pair(legacy_dlss, legacy_res);
                let (enc_dlss, enc_res) = encode_legacy_pair(engine, twelfth);
                assert_eq!(decode_legacy_pair(enc_dlss, enc_res), (engine, twelfth));
                let name = legacy_toml_name_for(engine, twelfth);
                let (parsed_engine, parsed_aa) = parse_upscaler_name(name).unwrap();
                assert_eq!(parsed_engine, engine);
                if parsed_aa {
                    assert_eq!(twelfth, MAX_TWELFTH);
                }
            }
        }
        // Native AA legacy IDs ignore stale leftover resolution and encode to (aa_id, 1).
        for (aa_id, expected_engine, expected_name) in [
            (2, Upscaler::Dlss, "nvidia-dlaa"),
            (5, Upscaler::Fsr4, "amd-fsr-4-native-aa"),
            (8, Upscaler::Xess, "intel-xess-native-aa"),
        ] {
            assert_eq!(decode_legacy_pair(aa_id, 3), (expected_engine, 12));
            assert_eq!(encode_legacy_pair(expected_engine, 12), (aa_id, 1));
            assert_eq!(legacy_toml_name_for(expected_engine, 12), expected_name);
            assert_eq!(parse_upscaler_override(expected_name).unwrap(), (expected_engine, true));
            assert_eq!(parse_upscaler_override(&aa_id.to_string()).unwrap(), (expected_engine, true));
        }
        // Legacy dlss=6 maps to Off (7), not Mako (6).
        assert_eq!(parse_upscaler_override("6").unwrap(), (Upscaler::Off, false));
        assert_eq!(parse_upscaler_override("off-no-upscaling").unwrap(), (Upscaler::Off, false));
        assert_eq!(parse_upscaler_override("10").unwrap(), (Upscaler::Mako, false));
        // Historical Game's own slug ("game-s-own"), label ("Game's own"), and alias ("games-own") all parse cleanly.
        assert_eq!(legacy_toml_name_for(Upscaler::Game, 12), "game-s-own");
        assert_eq!(parse_upscaler_name("game-s-own").unwrap(), (Upscaler::Game, false));
        assert_eq!(parse_upscaler_name("Game's own").unwrap(), (Upscaler::Game, false));
        assert_eq!(parse_upscaler_name("games-own").unwrap(), (Upscaler::Game, false));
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
