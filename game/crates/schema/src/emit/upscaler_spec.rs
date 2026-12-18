//! Declarative upscaler specification (`game/upscalers.toml`) and its generated C++, Rust, and TypeScript tables.
//!
//! Validates the TOML contract (contiguous legacy IDs, sorted twelfth masks, capability parity against
//! `game/settings_caps.h` with zero Cargo cycle, and temporal invariants) and emits:
//! - [`paths::OUT_UPSCALER_SPEC_H`] (`gpu/vk/upscaler_spec.h`)
//! - [`paths::OUT_UPSCALER_SPEC_RS`] (`game/crates/host-sys/src/upscaler_spec.rs`)
//! - [`paths::OUT_UPSCALER_SPEC_TS`] (`game/mods/menu/src/upscaler_spec.ts`)

use std::collections::BTreeSet;
use std::fmt::Write as _;
use std::path::Path;

use serde::Deserialize;
use sha2::{Digest as _, Sha256};

use crate::emit::read_text;
use crate::error::{SchemaError, fail};
use crate::paths;

const MIN_TWELFTH: u8 = 4;
const MAX_TWELFTH: u8 = 12;
const MAX_DRS_MIN_TWELFTH: u8 = 9;

/// Parsed and validated `game/upscalers.toml`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct UpscalerTable {
    /// Hex SHA-256 of normalized `game/upscalers.toml`.
    pub hash: String,
    /// Validated engines in TOML declaration order.
    pub specs: Vec<Spec>,
}

/// One validated `[[upscaler]]` entry.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Spec {
    /// Stable lowercase identifier (`"game"`, `"dlss"`, ...).
    pub id: String,
    /// PascalCase enum variant name (`"Game"`, `"Dlss"`, ...).
    pub variant: String,
    /// Player-facing menu label (`"Game's own"`, `"NVIDIA DLSS"`, ...).
    pub label: String,
    /// Short log/HUD/report label (`"Built-in"`, `"DLSS"`, ...).
    pub short_name: String,
    /// Optional Native AA label (`"DLAA"`, `"FSR 4 Native AA"`, `"XeSS Native AA"`).
    pub native_aa_label: Option<String>,
    /// Optional capability name (`"dlss"`, `"fsr3"`, ...), validated against `game/settings_caps.h`.
    pub cap: Option<String>,
    /// Vendor family (`"none"`, `"dlss"`, `"fsr"`, `"xess"`).
    pub family: VendorFamily,
    /// Texture LOD bias policy.
    pub lod_bias_policy: LodBiasPolicy,
    /// Stop mode naming policy.
    pub mode_naming: ModeNaming,
    /// Bitmask of supported twelfths (`bit k = 1 << k`).
    pub supported_twelfths: u16,
    /// Bitmask of manual slider twelfths (`bit k = 1 << k`).
    pub manual_twelfths: u16,
    /// Bitmask of Auto (this PC) in-play tuning ladder twelfths (`bit k = 1 << k`).
    pub auto_tune_twelfths: u16,
    /// Derived DRS floor (`supported_twelfths[0]`).
    pub drs_min_twelfth: u8,
    /// Maximum twelfth `auto_tune` may step up to.
    pub auto_tune_max_twelfth: u8,
    /// Legacy `.ini` integer ID (`0..=10`).
    pub legacy_ini_id: u8,
    /// Legacy `settings.toml` choice name.
    pub legacy_toml_name: String,
    /// Optional legacy Native AA `.ini` integer ID (`2`, `5`, `8`).
    pub legacy_native_aa_ini_id: Option<u8>,
    /// Optional legacy Native AA `settings.toml` choice name.
    pub legacy_native_aa_toml_name: Option<String>,
    /// Temporal engine (`true` for DLSS/FSR3/FSR4/XeSS/GSR2; `false` for Game/MAKO/Off).
    pub temporal: bool,
    /// Validated for neural rendering.
    pub supports_neural_rendering: bool,
    /// Starts NVIDIA Streamline DLSS-G.
    pub supports_streamline_fg: bool,
}

/// Vendor family matching `LS_RUNNING_*` / `HOS_UPSCALER_*`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum VendorFamily {
    /// No vendor trademark line.
    None,
    /// NVIDIA DLSS.
    Dlss,
    /// AMD FSR (3.1 or 4).
    Fsr,
    /// Intel XeSS.
    Xess,
}

/// Texture LOD bias policy.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LodBiasPolicy {
    /// `min(0, log2(r / 0.75) + offset)`.
    TemporalOffset,
    /// `share > 0 ? min(0, log2(r / 0.75)) : 0`.
    TemporalZero,
    /// Always `0.0`.
    SpatialZero,
}

/// Stop mode naming scheme.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ModeNaming {
    /// No mode names.
    None,
    /// Quality / Balanced / Performance / Ultra Performance.
    Standard,
    /// XeSS Ultra Quality Plus / Ultra Quality / Balanced / Ultra Performance.
    Xess,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct RawFile {
    upscaler: Vec<RawUpscaler>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct RawUpscaler {
    id: String,
    label: String,
    short_name: String,
    temporal: bool,
    family: String,
    cap: String,
    supported_twelfths: Vec<u8>,
    manual_twelfths: Vec<u8>,
    auto_tune_twelfths: Vec<u8>,
    auto_tune_max_twelfth: u8,
    lod_bias_policy: String,
    mode_naming: String,
    supports_neural_rendering: bool,
    supports_streamline_fg: bool,
    legacy_ini_id: u8,
    legacy_toml_name: String,
    #[serde(default)]
    legacy_native_aa_ini_id: Option<u8>,
    #[serde(default)]
    legacy_native_aa_toml_name: Option<String>,
    #[serde(default)]
    native_aa_label: Option<String>,
}

/// Parse `LS_CAP_*` enumerators from `game/settings_caps.h`.
#[must_use]
pub fn parse_settings_caps(header_text: &str) -> BTreeSet<String> {
    let mut caps = BTreeSet::new();
    for line in header_text.lines() {
        let trimmed = line.trim();
        let Some(rest) = trimmed.strip_prefix("LS_CAP_") else {
            continue;
        };
        let name: String = rest.chars().take_while(|c| c.is_ascii_alphanumeric() || *c == '_').collect();
        if !name.is_empty() && rest[name.len()..].trim_start().starts_with('=') {
            caps.insert(name);
        }
    }
    caps
}

fn cap_to_ls_cap_suffix(cap: &str) -> String {
    let mut out = String::with_capacity(cap.len() + 4);
    for (i, ch) in cap.chars().enumerate() {
        if ch.is_ascii_uppercase() && i > 0 {
            out.push('_');
        }
        out.push(ch.to_ascii_uppercase());
    }
    out
}

fn pascal_case(id: &str) -> String {
    let mut out = String::with_capacity(id.len());
    let mut upper = true;
    for ch in id.chars() {
        if ch == '_' || ch == '-' {
            upper = true;
        } else if upper {
            out.push(ch.to_ascii_uppercase());
            upper = false;
        } else {
            out.push(ch);
        }
    }
    out
}

fn upper_snake_case(id: &str) -> String {
    id.chars().map(|c| if c == '-' { '_' } else { c.to_ascii_uppercase() }).collect()
}

fn parse_twelfth_mask(rel: &str, id: &str, field: &str, values: &[u8]) -> Result<u16, SchemaError> {
    if values.is_empty() {
        return fail(rel, format!("upscaler \"{id}\" has empty {field}"));
    }
    let mut mask = 0u16;
    let mut prev = 0u8;
    for &t in values {
        if !(MIN_TWELFTH..=MAX_TWELFTH).contains(&t) {
            return fail(rel, format!("upscaler \"{id}\" {field} value {t} is outside {MIN_TWELFTH}..={MAX_TWELFTH}"));
        }
        if t <= prev {
            return fail(rel, format!("upscaler \"{id}\" {field} must be strictly ascending"));
        }
        mask |= 1u16 << t;
        prev = t;
    }
    Ok(mask)
}

/// Parse and validate `game/upscalers.toml` against `game/settings_caps.h`.
pub fn parse_and_validate(toml_text: &str, caps_header: &str, rel: &str) -> Result<UpscalerTable, SchemaError> {
    let raw: RawFile = toml::from_str(toml_text).map_err(|e| SchemaError::invalid(rel, e.to_string()))?;
    if raw.upscaler.is_empty() {
        return fail(rel, "must declare at least one [[upscaler]]");
    }
    let known_caps = parse_settings_caps(caps_header);
    let mut seen_ids = BTreeSet::new();
    let mut seen_legacy_ids = BTreeSet::new();
    let mut seen_toml_names = BTreeSet::new();
    let mut specs = Vec::with_capacity(raw.upscaler.len());

    for u in raw.upscaler {
        if u.id.is_empty() || !u.id.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'_') {
            return fail(rel, format!("invalid upscaler id \"{}\"", u.id));
        }
        if !seen_ids.insert(u.id.clone()) {
            return fail(rel, format!("duplicate upscaler id \"{}\"", u.id));
        }
        if !seen_legacy_ids.insert(u.legacy_ini_id) {
            return fail(rel, format!("duplicate legacy_ini_id {} on \"{}\"", u.legacy_ini_id, u.id));
        }
        if !seen_toml_names.insert(u.legacy_toml_name.clone()) {
            return fail(rel, format!("duplicate legacy_toml_name \"{}\" on \"{}\"", u.legacy_toml_name, u.id));
        }

        let native_fields =
            (u.legacy_native_aa_ini_id.is_some(), u.legacy_native_aa_toml_name.is_some(), u.native_aa_label.is_some());
        if native_fields != (false, false, false) && native_fields != (true, true, true) {
            return fail(
                rel,
                format!(
                    "upscaler \"{}\" must set all or none of legacy_native_aa_ini_id, legacy_native_aa_toml_name, native_aa_label",
                    u.id
                ),
            );
        }
        if let Some(aa_id) = u.legacy_native_aa_ini_id
            && !seen_legacy_ids.insert(aa_id)
        {
            return fail(rel, format!("duplicate legacy_native_aa_ini_id {aa_id} on \"{}\"", u.id));
        }
        if let Some(ref aa_name) = u.legacy_native_aa_toml_name
            && !seen_toml_names.insert(aa_name.clone())
        {
            return fail(rel, format!("duplicate legacy_native_aa_toml_name \"{aa_name}\" on \"{}\"", u.id));
        }

        let supported_mask = parse_twelfth_mask(rel, &u.id, "supported_twelfths", &u.supported_twelfths)?;
        let manual_mask = parse_twelfth_mask(rel, &u.id, "manual_twelfths", &u.manual_twelfths)?;
        let auto_tune_mask = parse_twelfth_mask(rel, &u.id, "auto_tune_twelfths", &u.auto_tune_twelfths)?;
        let drs_min = u.supported_twelfths[0];
        if !(MIN_TWELFTH..=MAX_DRS_MIN_TWELFTH).contains(&drs_min) {
            return fail(
                rel,
                format!(
                    "upscaler \"{}\" supported_twelfths[0] ({drs_min}) must be in {MIN_TWELFTH}..={MAX_DRS_MIN_TWELFTH}",
                    u.id
                ),
            );
        }
        if (manual_mask & !supported_mask) != 0 {
            return fail(rel, format!("upscaler \"{}\" manual_twelfths must be a subset of supported_twelfths", u.id));
        }
        if (auto_tune_mask & !manual_mask) != 0 {
            return fail(rel, format!("upscaler \"{}\" auto_tune_twelfths must be a subset of manual_twelfths", u.id));
        }
        if !(MIN_TWELFTH..=MAX_TWELFTH).contains(&u.auto_tune_max_twelfth)
            || (auto_tune_mask & (1u16 << u.auto_tune_max_twelfth)) == 0
        {
            return fail(
                rel,
                format!(
                    "upscaler \"{}\" auto_tune_max_twelfth ({}) must be present in auto_tune_twelfths",
                    u.id, u.auto_tune_max_twelfth
                ),
            );
        }

        if (u.supports_neural_rendering || u.supports_streamline_fg) && !u.temporal {
            return fail(
                rel,
                format!(
                    "upscaler \"{}\" sets supports_neural_rendering or supports_streamline_fg while temporal = false",
                    u.id
                ),
            );
        }

        let cap = if u.cap.is_empty() {
            None
        } else {
            let suffix = cap_to_ls_cap_suffix(&u.cap);
            if !known_caps.contains(&suffix) {
                return fail(
                    rel,
                    format!(
                        "upscaler \"{}\" cap \"{}\" has no matching LS_CAP_{suffix} in {}",
                        u.id,
                        u.cap,
                        paths::SETTINGS_CAPS_H
                    ),
                );
            }
            Some(u.cap)
        };

        let family = match u.family.as_str() {
            "none" => VendorFamily::None,
            "dlss" => VendorFamily::Dlss,
            "fsr" => VendorFamily::Fsr,
            "xess" => VendorFamily::Xess,
            other => return fail(rel, format!("upscaler \"{}\" has unknown family \"{other}\"", u.id)),
        };
        let lod_bias_policy = match u.lod_bias_policy.as_str() {
            "temporal_offset" => LodBiasPolicy::TemporalOffset,
            "temporal_zero" => LodBiasPolicy::TemporalZero,
            "spatial_zero" => LodBiasPolicy::SpatialZero,
            other => return fail(rel, format!("upscaler \"{}\" has unknown lod_bias_policy \"{other}\"", u.id)),
        };
        let mode_naming = match u.mode_naming.as_str() {
            "none" => ModeNaming::None,
            "standard" => ModeNaming::Standard,
            "xess" => ModeNaming::Xess,
            other => return fail(rel, format!("upscaler \"{}\" has unknown mode_naming \"{other}\"", u.id)),
        };

        let variant = pascal_case(&u.id);
        specs.push(Spec {
            id: u.id,
            variant,
            label: u.label,
            short_name: u.short_name,
            native_aa_label: u.native_aa_label,
            cap,
            family,
            lod_bias_policy,
            mode_naming,
            supported_twelfths: supported_mask,
            manual_twelfths: manual_mask,
            auto_tune_twelfths: auto_tune_mask,
            drs_min_twelfth: drs_min,
            auto_tune_max_twelfth: u.auto_tune_max_twelfth,
            legacy_ini_id: u.legacy_ini_id,
            legacy_toml_name: u.legacy_toml_name,
            legacy_native_aa_ini_id: u.legacy_native_aa_ini_id,
            legacy_native_aa_toml_name: u.legacy_native_aa_toml_name,
            temporal: u.temporal,
            supports_neural_rendering: u.supports_neural_rendering,
            supports_streamline_fg: u.supports_streamline_fg,
        });
    }

    let expected_legacy: BTreeSet<u8> = (0..u8::try_from(seen_legacy_ids.len()).unwrap_or(0)).collect();
    if seen_legacy_ids != expected_legacy {
        return fail(
            rel,
            format!(
                "legacy IDs must cover 0..={} contiguously, got {:?}",
                seen_legacy_ids.len().saturating_sub(1),
                seen_legacy_ids
            ),
        );
    }

    let mut hasher = Sha256::new();
    hasher.update(toml_text.as_bytes());
    let hash = format!("{:x}", hasher.finalize());

    Ok(UpscalerTable { hash, specs })
}

/// Load and validate `game/upscalers.toml` from `root`.
pub fn load(root: &Path) -> Result<UpscalerTable, SchemaError> {
    let toml_path = root.join(paths::UPSCALERS_TOML);
    if !toml_path.exists() {
        return fail(paths::UPSCALERS_TOML, "is missing");
    }
    let caps_path = root.join(paths::SETTINGS_CAPS_H);
    if !caps_path.exists() {
        return fail(paths::SETTINGS_CAPS_H, "is missing");
    }
    let toml_text = read_text(&toml_path)?;
    let caps_text = read_text(&caps_path)?;
    parse_and_validate(&toml_text, &caps_text, paths::UPSCALERS_TOML)
}

fn quote_c(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 2);
    out.push('"');
    for ch in s.chars() {
        match ch {
            '\\' => out.push_str("\\\\"),
            '"' => out.push_str("\\\""),
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

fn header_comment(hash: &str) -> String {
    format!(
        "// Generated by {} from {}\n// sha256 {hash}\n// Do not edit: change {} and run {}.\n",
        paths::GENERATOR,
        paths::UPSCALERS_TOML,
        paths::UPSCALERS_TOML,
        paths::RUN,
    )
}

/// Emit `gpu/vk/upscaler_spec.h`.
#[must_use]
pub fn cpp(table: &UpscalerTable) -> String {
    let mut s = header_comment(&table.hash);
    s.push_str("#pragma once\n\n");
    s.push_str("#include <cstddef>\n");
    s.push_str("#include <cstdint>\n\n");
    s.push_str("#include \"scale_twelfth.h\"\n\n");
    s.push_str("namespace mkwvk::upscaler_spec {\n\n");

    s.push_str("enum class Upscaler : uint8_t {\n");
    for (idx, sp) in table.specs.iter().enumerate() {
        let _ = writeln!(s, "    {} = {idx},", sp.variant);
    }
    s.push_str("};\n");
    let _ = writeln!(s, "constexpr size_t kUpscalerCount = {};\n", table.specs.len());

    s.push_str("enum class VendorFamily : uint8_t {\n");
    s.push_str("    None = 0,\n    Dlss = 1,\n    Fsr = 2,\n    Xess = 3,\n};\n\n");

    s.push_str("enum class LodBiasPolicy : uint8_t {\n");
    s.push_str("    TemporalOffset = 0,\n    TemporalZero = 1,\n    SpatialZero = 2,\n};\n\n");

    s.push_str("enum class ModeNaming : uint8_t {\n");
    s.push_str("    None = 0,\n    Standard = 1,\n    Xess = 2,\n};\n\n");

    s.push_str(
        "struct UpscalerSpec {\n\
         \x20   const char* id;\n\
         \x20   const char* label;\n\
         \x20   const char* short_name;\n\
         \x20   const char* native_aa_label;\n\
         \x20   const char* cap;\n\
         \x20   VendorFamily family;\n\
         \x20   LodBiasPolicy lod_bias_policy;\n\
         \x20   ModeNaming mode_naming;\n\
         \x20   uint16_t supported_twelfths;\n\
         \x20   uint16_t manual_twelfths;\n\
         \x20   uint16_t auto_tune_twelfths;\n\
         \x20   uint8_t drs_min_twelfth;\n\
         \x20   uint8_t auto_tune_max_twelfth;\n\
         \x20   uint8_t legacy_ini_id;\n\
         \x20   int8_t legacy_native_aa_ini_id;\n\
         \x20   bool temporal;\n\
         \x20   bool supports_neural_rendering;\n\
         \x20   bool supports_streamline_fg;\n\
         };\n\n",
    );

    s.push_str("constexpr UpscalerSpec kSpecs[kUpscalerCount] = {\n");
    for sp in &table.specs {
        let native_lbl = sp.native_aa_label.as_deref().map_or_else(|| "nullptr".to_owned(), quote_c);
        let cap = sp.cap.as_deref().map_or_else(|| "nullptr".to_owned(), quote_c);
        let family = match sp.family {
            VendorFamily::None => "VendorFamily::None",
            VendorFamily::Dlss => "VendorFamily::Dlss",
            VendorFamily::Fsr => "VendorFamily::Fsr",
            VendorFamily::Xess => "VendorFamily::Xess",
        };
        let lod = match sp.lod_bias_policy {
            LodBiasPolicy::TemporalOffset => "LodBiasPolicy::TemporalOffset",
            LodBiasPolicy::TemporalZero => "LodBiasPolicy::TemporalZero",
            LodBiasPolicy::SpatialZero => "LodBiasPolicy::SpatialZero",
        };
        let naming = match sp.mode_naming {
            ModeNaming::None => "ModeNaming::None",
            ModeNaming::Standard => "ModeNaming::Standard",
            ModeNaming::Xess => "ModeNaming::Xess",
        };
        let aa_id: i32 = sp.legacy_native_aa_ini_id.map_or(-1, i32::from);
        let _ = writeln!(
            s,
            "    {{ {}, {}, {}, {}, {}, {}, {}, {}, 0x{:04x}u, 0x{:04x}u, 0x{:04x}u, {}u, {}u, {}u, {}, {}, {}, {} }},",
            quote_c(&sp.id),
            quote_c(&sp.label),
            quote_c(&sp.short_name),
            native_lbl,
            cap,
            family,
            lod,
            naming,
            sp.supported_twelfths,
            sp.manual_twelfths,
            sp.auto_tune_twelfths,
            sp.drs_min_twelfth,
            sp.auto_tune_max_twelfth,
            sp.legacy_ini_id,
            aa_id,
            sp.temporal,
            sp.supports_neural_rendering,
            sp.supports_streamline_fg,
        );
    }
    s.push_str("};\n\n");

    s.push_str(
        "constexpr uint16_t twelfth_bit(int twelfth) {\n\
         \x20   return scale_twelfth::is_fixed_twelfth(twelfth) ? static_cast<uint16_t>(1u << twelfth) : 0u;\n\
         }\n\n\
         constexpr bool has_twelfth(uint16_t mask, int twelfth) {\n\
         \x20   return (mask & twelfth_bit(twelfth)) != 0u;\n\
         }\n\n\
         constexpr const UpscalerSpec& spec_of(Upscaler u) {\n\
         \x20   const size_t idx = static_cast<size_t>(u);\n\
         \x20   return idx < kUpscalerCount ? kSpecs[idx] : kSpecs[0];\n\
         }\n\n\
         constexpr const UpscalerSpec& spec_of_legacy(int legacy_id) {\n\
         \x20   for (size_t i = 0; i < kUpscalerCount; ++i) {\n\
         \x20       if (static_cast<int>(kSpecs[i].legacy_ini_id) == legacy_id ||\n\
         \x20           (kSpecs[i].legacy_native_aa_ini_id >= 0 &&\n\
         \x20            static_cast<int>(kSpecs[i].legacy_native_aa_ini_id) == legacy_id)) {\n\
         \x20           return kSpecs[i];\n\
         \x20       }\n\
         \x20   }\n\
         \x20   return kSpecs[0];\n\
         }\n\n\
         constexpr int snap_twelfth(uint16_t mask, int twelfth) {\n\
         \x20   if (!scale_twelfth::is_fixed_twelfth(twelfth)) return 0;\n\
         \x20   if (has_twelfth(mask, twelfth)) return twelfth;\n\
         \x20   const int target_pct = scale_twelfth::percent_of_twelfth(twelfth);\n\
         \x20   int best = 0;\n\
         \x20   int best_d = 1000;\n\
         \x20   for (int t = scale_twelfth::kMinTwelfth; t <= scale_twelfth::kMaxTwelfth; ++t) {\n\
         \x20       if (!has_twelfth(mask, t)) continue;\n\
         \x20       const int p = scale_twelfth::percent_of_twelfth(t);\n\
         \x20       const int d = p > target_pct ? p - target_pct : target_pct - p;\n\
         \x20       if (d < best_d || (d == best_d && t > best)) {\n\
         \x20           best = t;\n\
         \x20           best_d = d;\n\
         \x20       }\n\
         \x20   }\n\
         \x20   return best;\n\
         }\n\n\
         constexpr int step_twelfth(uint16_t mask, int twelfth, int dir) {\n\
         \x20   int stops[10] = {0};\n\
         \x20   int n = 1;\n\
         \x20   for (int t = scale_twelfth::kMaxTwelfth; t >= scale_twelfth::kMinTwelfth; --t) {\n\
         \x20       if (has_twelfth(mask, t)) stops[n++] = t;\n\
         \x20   }\n\
         \x20   for (int i = 0; i < n; ++i) {\n\
         \x20       if (stops[i] == twelfth) return stops[(i + (dir > 0 ? 1 : n - 1)) % n];\n\
         \x20   }\n\
         \x20   const int clamped = scale_twelfth::is_fixed_twelfth(twelfth) ? twelfth : 0;\n\
         \x20   int pos = 1;\n\
         \x20   while (pos < n && stops[pos] > clamped) ++pos;\n\
         \x20   return dir > 0 ? stops[pos % n] : stops[pos - 1];\n\
         }\n\n\
         constexpr int effective_drs_min_twelfth(const UpscalerSpec& spec, int saved_min_twelfth) {\n\
         \x20   const int floor_t =\n\
         \x20       saved_min_twelfth > static_cast<int>(spec.drs_min_twelfth)\n\
         \x20           ? saved_min_twelfth\n\
         \x20           : static_cast<int>(spec.drs_min_twelfth);\n\
         \x20   for (int t = floor_t; t <= static_cast<int>(scale_twelfth::kMaxTwelfth); ++t) {\n\
         \x20       if (has_twelfth(spec.supported_twelfths, t)) return t;\n\
         \x20   }\n\
         \x20   return static_cast<int>(spec.drs_min_twelfth);\n\
         }\n\n\
         } // namespace mkwvk::upscaler_spec\n",
    );
    s
}

/// Emit `game/crates/host-sys/src/upscaler_spec.rs`.
#[must_use]
pub fn rust(table: &UpscalerTable) -> String {
    let mut s = header_comment(&table.hash);
    s.push_str("//! Declarative upscaler table generated from `game/upscalers.toml`.\n\n");
    s.push_str("use crate::scale_twelfth::{MAX_TWELFTH, MIN_TWELFTH, is_fixed_twelfth, percent_of_twelfth};\n\n");

    s.push_str("/// Upscaling engine identifier in `game/upscalers.toml` order.\n");
    s.push_str("#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]\n");
    s.push_str("#[repr(u8)]\n");
    s.push_str("pub enum Upscaler {\n");
    for (idx, sp) in table.specs.iter().enumerate() {
        let _ = writeln!(s, "    /// {}.", sp.label);
        let _ = writeln!(s, "    {} = {idx},", sp.variant);
    }
    s.push_str("}\n\n");

    let _ = writeln!(s, "/// Number of upscaling engines in [`UPSCALER_SPECS`].");
    let _ = writeln!(s, "pub const UPSCALER_COUNT: usize = {};\n", table.specs.len());

    s.push_str("/// Vendor family matching `LS_RUNNING_*`.\n");
    s.push_str("#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]\n");
    s.push_str("#[repr(u8)]\n");
    s.push_str("pub enum VendorFamily {\n");
    s.push_str("    /// No vendor family.\n    None = 0,\n");
    s.push_str("    /// NVIDIA DLSS.\n    Dlss = 1,\n");
    s.push_str("    /// AMD FSR.\n    Fsr = 2,\n");
    s.push_str("    /// Intel XeSS.\n    Xess = 3,\n");
    s.push_str("}\n\n");

    s.push_str("/// Texture LOD bias policy for an upscaling engine.\n");
    s.push_str("#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]\n");
    s.push_str("#[repr(u8)]\n");
    s.push_str("pub enum LodBiasPolicy {\n");
    s.push_str("    /// `min(0, log2(r / 0.75) + offset)`.\n    TemporalOffset = 0,\n");
    s.push_str("    /// `share > 0 ? min(0, log2(r / 0.75)) : 0`.\n    TemporalZero = 1,\n");
    s.push_str("    /// Always `0.0`.\n    SpatialZero = 2,\n");
    s.push_str("}\n\n");

    s.push_str("/// Stop mode naming policy.\n");
    s.push_str("#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]\n");
    s.push_str("#[repr(u8)]\n");
    s.push_str("pub enum ModeNaming {\n");
    s.push_str("    /// No mode labels.\n    None = 0,\n");
    s.push_str("    /// Quality / Balanced / Performance / Ultra Performance.\n    Standard = 1,\n");
    s.push_str("    /// Intel XeSS preset names.\n    Xess = 2,\n");
    s.push_str("}\n\n");

    s.push_str("/// Declarative specification of one upscaling engine.\n");
    s.push_str("#[derive(Debug, Clone, Copy, PartialEq, Eq)]\n");
    s.push_str("pub struct UpscalerSpec {\n");
    s.push_str("    /// Stable lowercase identifier.\n    pub id: &'static str,\n");
    s.push_str("    /// Player-facing menu label.\n    pub label: &'static str,\n");
    s.push_str("    /// Short HUD/report label.\n    pub short_name: &'static str,\n");
    s.push_str("    /// Native AA label when supported.\n    pub native_aa_label: Option<&'static str>,\n");
    s.push_str("    /// Capability name in `LsCapabilities.has`, or `None` when always available.\n    pub cap: Option<&'static str>,\n");
    s.push_str("    /// Vendor family.\n    pub family: VendorFamily,\n");
    s.push_str("    /// Texture LOD bias policy.\n    pub lod_bias_policy: LodBiasPolicy,\n");
    s.push_str("    /// Stop mode naming policy.\n    pub mode_naming: ModeNaming,\n");
    s.push_str("    /// Bitmask of supported twelfths (`1 << twelfth`).\n    pub supported_twelfths: u16,\n");
    s.push_str("    /// Bitmask of manual Render resolution stops (`1 << twelfth`).\n    pub manual_twelfths: u16,\n");
    s.push_str("    /// Bitmask of Auto (this PC) in-play tuning ladder stops (`1 << twelfth`).\n    pub auto_tune_twelfths: u16,\n");
    s.push_str("    /// Minimum DRS twelfth (`supported_twelfths[0]`).\n    pub drs_min_twelfth: u8,\n");
    s.push_str("    /// Highest twelfth `auto_tune` may raise to.\n    pub auto_tune_max_twelfth: u8,\n");
    s.push_str("    /// Legacy `.ini` integer ID.\n    pub legacy_ini_id: u8,\n");
    s.push_str("    /// Optional legacy Native AA `.ini` integer ID.\n    pub legacy_native_aa_ini_id: Option<u8>,\n");
    s.push_str("    /// Legacy `settings.toml` choice name.\n    pub legacy_toml_name: &'static str,\n");
    s.push_str("    /// Optional legacy Native AA `settings.toml` choice name.\n    pub legacy_native_aa_toml_name: Option<&'static str>,\n");
    s.push_str("    /// Temporal upscaling engine.\n    pub temporal: bool,\n");
    s.push_str("    /// Validated for neural rendering.\n    pub supports_neural_rendering: bool,\n");
    s.push_str("    /// Starts NVIDIA Streamline DLSS-G.\n    pub supports_streamline_fg: bool,\n");
    s.push_str("}\n\n");

    s.push_str("/// All upscaling engine specifications in `game/upscalers.toml` order.\n");
    s.push_str("pub const UPSCALER_SPECS: [UpscalerSpec; UPSCALER_COUNT] = [\n");
    for sp in &table.specs {
        let native_lbl = sp.native_aa_label.as_deref().map_or_else(|| "None".to_owned(), |v| format!("Some({v:?})"));
        let cap = sp.cap.as_deref().map_or_else(|| "None".to_owned(), |v| format!("Some({v:?})"));
        let aa_id = sp.legacy_native_aa_ini_id.map_or_else(|| "None".to_owned(), |v| format!("Some({v})"));
        let aa_toml =
            sp.legacy_native_aa_toml_name.as_deref().map_or_else(|| "None".to_owned(), |v| format!("Some({v:?})"));
        let family = match sp.family {
            VendorFamily::None => "VendorFamily::None",
            VendorFamily::Dlss => "VendorFamily::Dlss",
            VendorFamily::Fsr => "VendorFamily::Fsr",
            VendorFamily::Xess => "VendorFamily::Xess",
        };
        let lod = match sp.lod_bias_policy {
            LodBiasPolicy::TemporalOffset => "LodBiasPolicy::TemporalOffset",
            LodBiasPolicy::TemporalZero => "LodBiasPolicy::TemporalZero",
            LodBiasPolicy::SpatialZero => "LodBiasPolicy::SpatialZero",
        };
        let naming = match sp.mode_naming {
            ModeNaming::None => "ModeNaming::None",
            ModeNaming::Standard => "ModeNaming::Standard",
            ModeNaming::Xess => "ModeNaming::Xess",
        };
        let _ = writeln!(s, "    UpscalerSpec {{");
        let _ = writeln!(s, "        id: {:?},", sp.id);
        let _ = writeln!(s, "        label: {:?},", sp.label);
        let _ = writeln!(s, "        short_name: {:?},", sp.short_name);
        let _ = writeln!(s, "        native_aa_label: {native_lbl},");
        let _ = writeln!(s, "        cap: {cap},");
        let _ = writeln!(s, "        family: {family},");
        let _ = writeln!(s, "        lod_bias_policy: {lod},");
        let _ = writeln!(s, "        mode_naming: {naming},");
        let _ = writeln!(s, "        supported_twelfths: 0x{:04x},", sp.supported_twelfths);
        let _ = writeln!(s, "        manual_twelfths: 0x{:04x},", sp.manual_twelfths);
        let _ = writeln!(s, "        auto_tune_twelfths: 0x{:04x},", sp.auto_tune_twelfths);
        let _ = writeln!(s, "        drs_min_twelfth: {},", sp.drs_min_twelfth);
        let _ = writeln!(s, "        auto_tune_max_twelfth: {},", sp.auto_tune_max_twelfth);
        let _ = writeln!(s, "        legacy_ini_id: {},", sp.legacy_ini_id);
        let _ = writeln!(s, "        legacy_native_aa_ini_id: {aa_id},");
        let _ = writeln!(s, "        legacy_toml_name: {:?},", sp.legacy_toml_name);
        let _ = writeln!(s, "        legacy_native_aa_toml_name: {aa_toml},");
        let _ = writeln!(s, "        temporal: {},", sp.temporal);
        let _ = writeln!(s, "        supports_neural_rendering: {},", sp.supports_neural_rendering);
        let _ = writeln!(s, "        supports_streamline_fg: {},", sp.supports_streamline_fg);
        let _ = writeln!(s, "    }},");
    }
    s.push_str("];\n\n");

    s.push_str(
        "/// Bitmask entry for a fixed twelfth (`4..=12`), or `0` outside that range.\n\
         #[must_use]\n\
         pub const fn twelfth_bit(twelfth: i64) -> u16 {\n\
         \x20   if is_fixed_twelfth(twelfth) { 1u16 << twelfth } else { 0 }\n\
         }\n\n\
         /// Whether `mask` contains `twelfth`.\n\
         #[must_use]\n\
         pub const fn has_twelfth(mask: u16, twelfth: i64) -> bool {\n\
         \x20   (mask & twelfth_bit(twelfth)) != 0\n\
         }\n\n\
         /// Spec for a dense [`Upscaler`] engine.\n\
         #[must_use]\n\
         pub const fn spec_of(u: Upscaler) -> &'static UpscalerSpec {\n\
         \x20   &UPSCALER_SPECS[u as usize]\n\
         }\n\n\
         /// Spec for a legacy `.ini` upscaler ID (`0..=10`), mapping Native AA IDs to their parent engine.\n\
         #[must_use]\n\
         pub const fn spec_of_legacy(legacy_id: i64) -> &'static UpscalerSpec {\n\
         \x20   let mut i = 0;\n\
         \x20   while i < UPSCALER_COUNT {\n\
         \x20       let sp = &UPSCALER_SPECS[i];\n\
         \x20       if sp.legacy_ini_id as i64 == legacy_id {\n\
         \x20           return sp;\n\
         \x20       }\n\
         \x20       if let Some(aa) = sp.legacy_native_aa_ini_id\n\
         \x20           && aa as i64 == legacy_id\n\
         \x20       {\n\
         \x20           return sp;\n\
         \x20       }\n\
         \x20       i += 1;\n\
         \x20   }\n\
         \x20   &UPSCALER_SPECS[0]\n\
         }\n\n\
         /// Whether `legacy_id` is a legacy Native AA ID (`2`, `5`, `8`).\n\
         #[must_use]\n\
         pub const fn is_legacy_native_aa(legacy_id: i64) -> bool {\n\
         \x20   let mut i = 0;\n\
         \x20   while i < UPSCALER_COUNT {\n\
         \x20       if let Some(aa) = UPSCALER_SPECS[i].legacy_native_aa_ini_id\n\
         \x20           && aa as i64 == legacy_id\n\
         \x20       {\n\
         \x20           return true;\n\
         \x20       }\n\
         \x20       i += 1;\n\
         \x20   }\n\
         \x20   false\n\
         }\n\n\
         /// Nearest twelfth in `mask` by rounded display percent (larger twelfth on an exact tie); returns `0` for Auto or out-of-range input.\n\
         #[must_use]\n\
         pub const fn snap_twelfth(mask: u16, twelfth: i64) -> u8 {\n\
         \x20   if !is_fixed_twelfth(twelfth) {\n\
         \x20       return 0;\n\
         \x20   }\n\
         \x20   if has_twelfth(mask, twelfth) {\n\
         \x20       return twelfth as u8;\n\
         \x20   }\n\
         \x20   let target_pct = percent_of_twelfth(twelfth);\n\
         \x20   let mut best: u8 = 0;\n\
         \x20   let mut best_d: i64 = 1000;\n\
         \x20   let mut t = MIN_TWELFTH;\n\
         \x20   while t <= MAX_TWELFTH {\n\
         \x20       if has_twelfth(mask, t as i64) {\n\
         \x20           let d = (percent_of_twelfth(t as i64) - target_pct).abs();\n\
         \x20           if d < best_d || (d == best_d && t > best) {\n\
         \x20               best = t;\n\
         \x20               best_d = d;\n\
         \x20           }\n\
         \x20       }\n\
         \x20       t += 1;\n\
         \x20   }\n\
         \x20   best\n\
         }\n\n\
         /// Step `twelfth` along `{0}` + descending bits of `mask` (`dir > 0` lighter, `dir < 0` heavier).\n\
         #[must_use]\n\
         pub const fn step_twelfth(mask: u16, twelfth: i64, dir: i64) -> u8 {\n\
         \x20   let mut stops = [0u8; 10];\n\
         \x20   let mut n = 1usize;\n\
         \x20   let mut t = MAX_TWELFTH;\n\
         \x20   while t >= MIN_TWELFTH {\n\
         \x20       if has_twelfth(mask, t as i64) {\n\
         \x20           stops[n] = t;\n\
         \x20           n += 1;\n\
         \x20       }\n\
         \x20       t -= 1;\n\
         \x20   }\n\
         \x20   let mut i = 0usize;\n\
         \x20   while i < n {\n\
         \x20       if stops[i] as i64 == twelfth {\n\
         \x20           let next = if dir > 0 { (i + 1) % n } else { (i + n - 1) % n };\n\
         \x20           return stops[next];\n\
         \x20       }\n\
         \x20       i += 1;\n\
         \x20   }\n\
         \x20   let clamped = if is_fixed_twelfth(twelfth) { twelfth } else { 0 };\n\
         \x20   let mut pos = 1usize;\n\
         \x20   while pos < n && (stops[pos] as i64) > clamped {\n\
         \x20       pos += 1;\n\
         \x20   }\n\
         \x20   if dir > 0 { stops[pos % n] } else { stops[pos - 1] }\n\
         }\n\n\
         /// Effective DRS floor twelfth for `spec` given `saved_min_twelfth`.\n\
         #[must_use]\n\
         pub const fn effective_drs_min_twelfth(spec: &UpscalerSpec, saved_min_twelfth: i64) -> u8 {\n\
         \x20   let floor_t =\n\
         \x20       if saved_min_twelfth > spec.drs_min_twelfth as i64 { saved_min_twelfth } else { spec.drs_min_twelfth as i64 };\n\
         \x20   let mut t = floor_t;\n\
         \x20   while t <= MAX_TWELFTH as i64 {\n\
         \x20       if has_twelfth(spec.supported_twelfths, t) {\n\
         \x20           return t as u8;\n\
         \x20       }\n\
         \x20       t += 1;\n\
         \x20   }\n\
         \x20   spec.drs_min_twelfth\n\
         }\n",
    );
    s
}

/// Emit `game/mods/menu/src/upscaler_spec.ts`.
#[must_use]
pub fn typescript(table: &UpscalerTable) -> String {
    let mut s = header_comment(&table.hash);
    s.push_str("\nexport const UPSCALER = {\n");
    let mut legacy_entries: Vec<(u8, String)> = Vec::new();
    for sp in &table.specs {
        legacy_entries.push((sp.legacy_ini_id, upper_snake_case(&sp.id)));
        if let Some(aa_id) = sp.legacy_native_aa_ini_id {
            let aa_key = match sp.id.as_str() {
                "dlss" => "DLAA".to_owned(),
                other => format!("{}_AA", upper_snake_case(other)),
            };
            legacy_entries.push((aa_id, aa_key));
        }
    }
    legacy_entries.sort_by_key(|(id, _)| *id);
    for (id, key) in &legacy_entries {
        let _ = writeln!(s, "  {key}: {id},");
    }
    s.push_str("} as const;\n\n");

    s.push_str(
        "export interface UpscalerSpec {\n\
         \x20 readonly id: string;\n\
         \x20 readonly label: string;\n\
         \x20 readonly shortName: string;\n\
         \x20 readonly nativeAaLabel: string | null;\n\
         \x20 readonly cap: string | null;\n\
         \x20 readonly supportedTwelfths: number;\n\
         \x20 readonly manualTwelfths: number;\n\
         \x20 readonly autoTuneTwelfths: number;\n\
         \x20 readonly drsMinTwelfth: number;\n\
         \x20 readonly autoTuneMaxTwelfth: number;\n\
         \x20 readonly legacyIniId: number;\n\
         \x20 readonly legacyNativeAaIniId: number | null;\n\
         \x20 readonly temporal: boolean;\n\
         \x20 readonly supportsNeuralRendering: boolean;\n\
         \x20 readonly supportsStreamlineFg: boolean;\n\
         }\n\n",
    );

    s.push_str("export const UPSCALER_SPECS: readonly UpscalerSpec[] = [\n");
    for sp in &table.specs {
        let native_lbl = sp.native_aa_label.as_deref().map_or_else(|| "null".to_owned(), quote_c);
        let cap = sp.cap.as_deref().map_or_else(|| "null".to_owned(), quote_c);
        let aa_id = sp.legacy_native_aa_ini_id.map_or_else(|| "null".to_owned(), |v| v.to_string());
        let _ = writeln!(s, "  {{");
        let _ = writeln!(s, "    id: {},", quote_c(&sp.id));
        let _ = writeln!(s, "    label: {},", quote_c(&sp.label));
        let _ = writeln!(s, "    shortName: {},", quote_c(&sp.short_name));
        let _ = writeln!(s, "    nativeAaLabel: {native_lbl},");
        let _ = writeln!(s, "    cap: {cap},");
        let _ = writeln!(s, "    supportedTwelfths: 0x{:04x},", sp.supported_twelfths);
        let _ = writeln!(s, "    manualTwelfths: 0x{:04x},", sp.manual_twelfths);
        let _ = writeln!(s, "    autoTuneTwelfths: 0x{:04x},", sp.auto_tune_twelfths);
        let _ = writeln!(s, "    drsMinTwelfth: {},", sp.drs_min_twelfth);
        let _ = writeln!(s, "    autoTuneMaxTwelfth: {},", sp.auto_tune_max_twelfth);
        let _ = writeln!(s, "    legacyIniId: {},", sp.legacy_ini_id);
        let _ = writeln!(s, "    legacyNativeAaIniId: {aa_id},");
        let _ = writeln!(s, "    temporal: {},", sp.temporal);
        let _ = writeln!(s, "    supportsNeuralRendering: {},", sp.supports_neural_rendering);
        let _ = writeln!(s, "    supportsStreamlineFg: {},", sp.supports_streamline_fg);
        let _ = writeln!(s, "  }},");
    }
    s.push_str("] as const;\n\n");

    s.push_str(
        "export function twelfthBit(twelfth: number): number {\n\
         \x20 return twelfth >= 4 && twelfth <= 12 ? (1 << twelfth) : 0;\n\
         }\n\n\
         export function hasTwelfth(mask: number, twelfth: number): boolean {\n\
         \x20 return (mask & twelfthBit(twelfth)) !== 0;\n\
         }\n\n\
         export function twelfthsOf(mask: number): readonly number[] {\n\
         \x20 const out: number[] = [];\n\
         \x20 for (let t = 4; t <= 12; t++) {\n\
         \x20   if (hasTwelfth(mask, t)) out.push(t);\n\
         \x20 }\n\
         \x20 return out;\n\
         }\n\n\
         export function upscalerSpec(legacyId: number): UpscalerSpec {\n\
         \x20 for (const sp of UPSCALER_SPECS) {\n\
         \x20   if (sp.legacyIniId === legacyId || sp.legacyNativeAaIniId === legacyId)\n\
         \x20     return sp;\n\
         \x20 }\n\
         \x20 return UPSCALER_SPECS[0]!;\n\
         }\n\n\
         export function percentOfTwelfth(twelfth: number): number {\n\
         \x20 return twelfth >= 4 && twelfth <= 12 ? Math.floor((twelfth * 100 + 6) / 12) : 0;\n\
         }\n\n\
         export function snapTwelfth(mask: number, twelfth: number): number {\n\
         \x20 if (twelfth < 4 || twelfth > 12) return 0;\n\
         \x20 if (hasTwelfth(mask, twelfth)) return twelfth;\n\
         \x20 const targetPct = percentOfTwelfth(twelfth);\n\
         \x20 let best = 0;\n\
         \x20 let bestD = 1000;\n\
         \x20 for (let t = 4; t <= 12; t++) {\n\
         \x20   if (!hasTwelfth(mask, t)) continue;\n\
         \x20   const d = Math.abs(percentOfTwelfth(t) - targetPct);\n\
         \x20   if (d < bestD || (d === bestD && t > best)) {\n\
         \x20     best = t;\n\
         \x20     bestD = d;\n\
         \x20   }\n\
         \x20 }\n\
         \x20 return best;\n\
         }\n\n\
         export function effectiveDrsMinTwelfth(spec: UpscalerSpec, savedMinTwelfth: number): number {\n\
         \x20 const floorT = Math.max(savedMinTwelfth, spec.drsMinTwelfth);\n\
         \x20 for (let t = floorT; t <= 12; t++) {\n\
         \x20   if (hasTwelfth(spec.supportedTwelfths, t)) return t;\n\
         \x20 }\n\
         \x20 return spec.drsMinTwelfth;\n\
         }\n",
    );
    s
}

#[cfg(test)]
mod tests {
    use super::*;

    const SAMPLE_CAPS: &str = "enum {\n    LS_CAP_DLSS = 1u << 0,\n    LS_CAP_FSR3 = 1u << 2,\n};\n";

    fn base_toml() -> &'static str {
        r#"
[[upscaler]]
id = "game"
label = "Game's own"
short_name = "Built-in"
temporal = false
family = "none"
cap = ""
supported_twelfths = [6, 7, 8, 9, 10, 11, 12]
manual_twelfths = [6, 8, 9, 12]
auto_tune_twelfths = [6, 8, 9, 12]
auto_tune_max_twelfth = 12
lod_bias_policy = "spatial_zero"
mode_naming = "none"
supports_neural_rendering = false
supports_streamline_fg = false
legacy_ini_id = 0
legacy_toml_name = "game-s-own"

[[upscaler]]
id = "dlss"
label = "NVIDIA DLSS"
short_name = "DLSS"
temporal = true
family = "dlss"
cap = "dlss"
supported_twelfths = [4, 6, 7, 8, 9, 10, 11]
manual_twelfths = [4, 6, 7, 8, 9, 10, 11]
auto_tune_twelfths = [4, 6, 7, 8]
auto_tune_max_twelfth = 8
lod_bias_policy = "temporal_offset"
mode_naming = "standard"
supports_neural_rendering = true
supports_streamline_fg = true
legacy_ini_id = 1
legacy_toml_name = "nvidia-dlss"
legacy_native_aa_ini_id = 2
legacy_native_aa_toml_name = "nvidia-dlaa"
native_aa_label = "DLAA"
"#
    }

    #[test]
    fn parses_caps_header() {
        let caps = parse_settings_caps(SAMPLE_CAPS);
        assert!(caps.contains("DLSS"));
        assert!(caps.contains("FSR3"));
        assert!(!caps.contains("XESS"));
    }

    #[test]
    fn validates_good_spec_and_derives_drs_min() {
        let table = parse_and_validate(base_toml(), SAMPLE_CAPS, "game/upscalers.toml").expect("valid");
        assert_eq!(table.specs.len(), 2);
        assert_eq!(table.specs[0].drs_min_twelfth, 6);
        assert_eq!(table.specs[1].drs_min_twelfth, 4);
    }

    #[test]
    fn rejects_unknown_cap() {
        let bad = base_toml().replace("cap = \"dlss\"", "cap = \"unknownCap\"");
        let err = parse_and_validate(&bad, SAMPLE_CAPS, "game/upscalers.toml").unwrap_err();
        assert!(err.to_string().contains("LS_CAP_UNKNOWN_CAP"), "{err}");
    }

    #[test]
    fn rejects_non_temporal_streamline_fg() {
        let bad = base_toml().replace("supports_streamline_fg = false", "supports_streamline_fg = true");
        let err = parse_and_validate(&bad, SAMPLE_CAPS, "game/upscalers.toml").unwrap_err();
        assert!(err.to_string().contains("temporal = false"), "{err}");
    }

    #[test]
    fn rejects_auto_tune_max_outside_manual() {
        let bad = base_toml().replace("auto_tune_max_twelfth = 12", "auto_tune_max_twelfth = 10");
        let err = parse_and_validate(&bad, SAMPLE_CAPS, "game/upscalers.toml").unwrap_err();
        assert!(err.to_string().contains("auto_tune_max_twelfth"), "{err}");
    }

    #[test]
    fn rejects_non_ascending_twelfth_lists() {
        for (before, after, field) in [
            (
                "supported_twelfths = [6, 7, 8, 9, 10, 11, 12]",
                "supported_twelfths = [6, 8, 7, 9, 10, 11, 12]",
                "supported_twelfths",
            ),
            ("manual_twelfths = [6, 8, 9, 12]", "manual_twelfths = [6, 9, 8, 12]", "manual_twelfths"),
            ("auto_tune_twelfths = [6, 8, 9, 12]", "auto_tune_twelfths = [6, 8, 8, 12]", "auto_tune_twelfths"),
        ] {
            let bad = base_toml().replace(before, after);
            let err = parse_and_validate(&bad, SAMPLE_CAPS, "game/upscalers.toml").unwrap_err();
            assert!(err.to_string().contains("strictly ascending") && err.to_string().contains(field), "{err}");
        }
    }
}
