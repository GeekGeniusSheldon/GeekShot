//! After a crash with ray tracing on, ray tracing is off at the next start: the Graphics mod's ray tracing rows and the
//! preset are taken out of the settings file (a setting at its default has no line, so Off is the absence of them).
//! The player turns it on again in the menu (docs/dev/reference/crash-window.md).

use std::path::Path;

/// The table the rows are in (`game/mods/graphics/mod.toml`).
const TABLE: &str = "[\"system/graphics\"]";
/// The settings that switch a part of ray tracing on (`game/crates/api/src/settings/ray_tracing.rs`'s PRESET and ROWS,
/// less the reflections' roughness, which does nothing alone).
const KEYS: [&str; 7] = [
    "ray_tracing_preset",
    "rt_ambient_occlusion",
    "rt_sun_shadows",
    "rt_lamp_shadows",
    "rt_global_illumination",
    "rt_lantern_lights",
    "rt_reflections",
];

/// The settings file's text without the ray tracing lines, None when it had none (a line whose value is the default's
/// (`off`, `false`, `0`) is left: the game writes none).
#[must_use]
pub fn without_ray_tracing(text: &str) -> Option<String> {
    let mut in_table = false;
    let mut out = String::with_capacity(text.len());
    let mut removed = false;
    for line in text.split_inclusive('\n') {
        let t = line.trim();
        if t.starts_with('[') {
            in_table = t.split('#').next().unwrap_or(t).trim() == TABLE;
        } else if in_table
            && let Some((k, v)) = t.split_once('=')
            && KEYS.contains(&k.trim().trim_matches('"'))
            && !matches!(v.split('#').next().unwrap_or("").trim().trim_matches('"'), "off" | "false" | "0")
        {
            removed = true;
            continue;
        }
        out.push_str(line);
    }
    removed.then_some(out)
}

/// The settings file at `path` with ray tracing off; true when it was on and the file was rewritten.
pub fn turn_off_ray_tracing(path: &Path) -> bool {
    let Some(text) = crate::store::read_text(path, 4 << 20) else { return false };
    let Some(new) = without_ray_tracing(&text) else { return false };
    crate::store::replace_text(path, &new)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_rows_and_the_preset_go_and_the_rest_stays() {
        let t = "[\"system/graphics\"]\nvsync = \"on\"\nray_tracing_preset = \"high\"\nrt_sun_shadows = true\n\
                 rt_reflections_roughness = \"max\"\nrt_ambient_occlusion = \"low\" # a\n[\"other\"]\nrt_sun_shadows = true\n";
        let n = without_ray_tracing(t).unwrap();
        assert_eq!(
            n,
            "[\"system/graphics\"]\nvsync = \"on\"\nrt_reflections_roughness = \"max\"\n[\"other\"]\nrt_sun_shadows = true\n"
        );
    }

    #[test]
    fn ray_tracing_off_or_absent_is_none() {
        assert!(without_ray_tracing("[\"system/graphics\"]\nvsync = \"on\"\nrt_sun_shadows = false\n").is_none());
        assert!(without_ray_tracing("").is_none());
    }
}
