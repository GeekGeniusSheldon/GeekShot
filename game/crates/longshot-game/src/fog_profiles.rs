//! Custom fog profiles in the game's settings document. Each area keeps its own values while the
//! named presets and the master switch apply everywhere.

use std::fmt::Write as _;

use crate::options_store::OptionsDoc;

pub(crate) const GLOBAL: &str = "fog_use_global_settings";
pub(crate) const PRESET: &str = "fog_preset";
pub(crate) const CUSTOM: &str = "5";
const PREVIOUS_VALUES: [(&str, &str); 4] = [
    ("fog_ground_scattering", "fog_ground_scattering_percent"),
    ("fog_ground_emission", "fog_ground_emission_percent"),
    ("fog_sky_scattering", "fog_sky_scattering_percent"),
    ("fog_sky_emission", "fog_sky_emission_percent"),
];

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
    /// Round saved values to the slider's stops, including the Game's position.
    pub(crate) fn normalized(self, value: i64) -> String {
        if value < 0 {
            return if self.min == -11 && value > self.min { "0" } else { self.default }.to_owned();
        }
        let held = value.clamp(self.min, self.max);
        let offset = held - self.min;
        (self.min + ((offset + self.step / 2) / self.step) * self.step).to_string()
    }
}

pub(crate) const GROUND: [Field; 9] = [
    field("fog_ground_enabled", "-1", -1, 1, 1),
    field("fog_ground_near_density", "-10", -10, 2000, 10),
    field("fog_ground_far_density", "-10", -10, 2000, 10),
    field("fog_ground_noise", "-1", -1, 300, 1),
    field("fog_ground_scattering_percent", "-10", -10, 500, 10),
    field("fog_ground_absorption", "-11", -11, 30, 1),
    field("fog_ground_emission_percent", "-10", -10, 500, 10),
    field("fog_ground_scattering", "-1", -1, 50, 1),
    field("fog_ground_emission", "-1", -1, 50, 1),
];
pub(crate) const SKY: [Field; 9] = [
    field("fog_sky_enabled", "-1", -1, 1, 1),
    field("fog_sky_near_density", "-10", -10, 2000, 10),
    field("fog_sky_far_density", "-10", -10, 2000, 10),
    field("fog_sky_noise", "-1", -1, 300, 1),
    field("fog_sky_scattering_percent", "-10", -10, 500, 10),
    field("fog_sky_absorption", "-11", -11, 30, 1),
    field("fog_sky_emission_percent", "-10", -10, 500, 10),
    field("fog_sky_scattering", "-1", -1, 50, 1),
    field("fog_sky_emission", "-1", -1, 50, 1),
];

pub(crate) fn percent_key(previous: &str) -> Option<&'static str> {
    PREVIOUS_VALUES.iter().find_map(|&(old, new)| (old == previous).then_some(new))
}

pub(crate) fn previous_key(percent: &str) -> Option<&'static str> {
    PREVIOUS_VALUES.iter().find_map(|&(old, new)| (new == percent).then_some(old))
}

/// A percent edit replaces the old absolute value only in the profile being edited.
pub(crate) fn discard_previous(doc: &mut OptionsDoc, prefix: &str, percent: &str) -> bool {
    previous_key(percent).is_some_and(|old| doc.remove(&format!("{prefix}{old}")))
}

/// A saved percentage, including an explicit Game's stop, takes precedence over the old value.
pub(crate) fn discard_replaced(doc: &mut OptionsDoc) -> bool {
    let replaced: Vec<String> = doc
        .keys()
        .into_iter()
        .filter(|key| {
            PREVIOUS_VALUES.iter().any(|&(old, new)| {
                key.strip_suffix(old).is_some_and(|prefix| {
                    let area = prefix.strip_prefix("fog_area_").and_then(|p| p.strip_suffix('_'));
                    let scoped = area.is_some_and(|a| {
                        !a.is_empty() && a.len().is_multiple_of(2) && a.bytes().all(|b| b.is_ascii_hexdigit())
                    });
                    (prefix.is_empty() || scoped) && doc.value_text(&format!("{prefix}{new}")).is_some()
                })
            })
        })
        .map(str::to_owned)
        .collect();
    for key in &replaced {
        doc.remove(key);
    }
    !replaced.is_empty()
}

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
