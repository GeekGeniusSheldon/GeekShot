//! Custom fog profiles in the game's settings document. Each area keeps its own values while the
//! named presets and the master switch apply everywhere.

use std::fmt::Write as _;

use crate::options_store::OptionsDoc;

pub(crate) const GLOBAL: &str = "fog_use_global_settings";
pub(crate) const PRESET: &str = "fog_preset";
pub(crate) const CUSTOM: &str = "5";

#[derive(Clone, Copy)]
pub(crate) struct Field {
    pub key: &'static str,
    pub default: &'static str,
    min: i64,
    max: i64,
    step: i64,
}

const fn field(key: &'static str, default: &'static str, min: i64, max: i64, step: i64) -> Field {
    Field { key, default, min, max, step }
}

impl Field {
    /// Round saved values to the slider's stops. Density is stored in hundredths and displayed in tenths.
    pub(crate) fn normalized(self, value: i64) -> String {
        // Negative values select the game's value, apart from absorption values between its default and zero.
        if value < 0 {
            return if self.min == -11 && value > self.min { "0" } else { self.default }.to_owned();
        }
        let held = value.clamp(self.min, self.max);
        let offset = held - self.min;
        (self.min + ((offset + self.step / 2) / self.step) * self.step).to_string()
    }
}

pub(crate) const GROUND: [Field; 8] = [
    field("fog_ground_enabled", "-1", -1, 1, 1),
    field("fog_ground_near_density", "-10", -10, 2000, 10),
    field("fog_ground_far_density", "-10", -10, 2000, 10),
    field("fog_ground_noise", "-1", -1, 300, 1),
    field("fog_ground_scattering", "-1", -1, 50, 1),
    field("fog_ground_rayleigh", "-1", -1, 50, 1),
    field("fog_ground_absorption", "-11", -11, 30, 1),
    field("fog_ground_emission", "-1", -1, 50, 1),
];
pub(crate) const SKY: [Field; 8] = [
    field("fog_sky_enabled", "-1", -1, 1, 1),
    field("fog_sky_near_density", "-10", -10, 2000, 10),
    field("fog_sky_far_density", "-10", -10, 2000, 10),
    field("fog_sky_noise", "-1", -1, 300, 1),
    field("fog_sky_scattering", "-1", -1, 50, 1),
    field("fog_sky_rayleigh", "-1", -1, 50, 1),
    field("fog_sky_absorption", "-11", -11, 30, 1),
    field("fog_sky_emission", "-1", -1, 50, 1),
];

pub(crate) fn fields() -> impl Iterator<Item = Field> {
    GROUND.into_iter().chain(SKY)
}

pub(crate) fn get(key: &str) -> Option<Field> {
    fields().find(|f| f.key == key)
}

pub(crate) fn area_prefix(area: &str) -> String {
    if area.is_empty() {
        return String::new();
    }
    let mut prefix = String::from("fog_area_");
    for byte in area.bytes() {
        let _ = write!(prefix, "{byte:02x}");
    }
    prefix.push('_');
    prefix
}

pub(crate) fn area_value(doc: &OptionsDoc, prefix: &str, field: Field) -> String {
    if prefix.is_empty() {
        return field.default.to_owned();
    }
    doc.value_text(&format!("{prefix}{}", field.key))
        .and_then(|value| value.trim().parse().ok())
        .map_or_else(|| field.default.to_owned(), |value| field.normalized(value))
}
