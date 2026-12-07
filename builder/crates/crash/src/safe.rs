//! After a crash with ray tracing on, ray tracing is off at the next start: the Graphics mod's ray tracing rows and the
//! preset are taken out of the settings file (a setting at its default has no line, so Off is the absence of them).
//! The same for fast frame generation (Fixed at 3x or more) after a crash or an end during the start: a card that
//! cannot take the multiplier would otherwise stop every start, with no menu to turn it off in.
//! The player turns either on again in the menu (docs/dev/reference/crash-window.md).

use std::path::Path;
use toml_edit::DocumentMut;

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

/// The frame generation row (Off, Auto, Fixed: its default, Off) and its multiplier row (2 to 8, default 2).
const FG_MODE: &str = "frame_generation";
const FG_MULTIPLIER: &str = "frame_generation_multiplier";
/// The lowest Fixed multiplier taken out after a crash at the start: 2x is what every card that has frame generation
/// is expected to make, and Auto picks its own.
const FG_FAST: i64 = 3;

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

/// The settings file's text without the frame generation rows and the multiplier it had, None unless it has frame
/// generation Fixed at 3x or more (or is not TOML). Read as the game reads it (longshot-game settings_file.rs): a
/// setting is known by its key under any table, a choice by its name, a number also as text, and a value that is none
/// of its setting's is left out. Both rows go, so the next time it is turned on it starts at 2x. The rest of the file
/// is kept as written.
#[must_use]
pub fn without_fast_frame_generation(text: &str) -> Option<(String, i64)> {
    let mut doc: DocumentMut = text.parse().ok()?;
    let (mut fixed, mut multiplier) = (false, 2);
    for table in doc.iter().filter_map(|(_, item)| item.as_table_like()) {
        if let Some(mode) = table.get(FG_MODE).and_then(|v| v.as_str()).map(api::settings::choice_name)
            && matches!(mode.as_str(), "off" | "auto" | "fixed")
        {
            fixed = mode == "fixed";
        }
        if let Some(v) = table.get(FG_MULTIPLIER)
            && let Some(n) = v.as_integer().or_else(|| v.as_str()?.trim().parse().ok())
            && (2..=8).contains(&n)
        {
            multiplier = n;
        }
    }
    if !fixed || multiplier < FG_FAST {
        return None;
    }
    for (_, item) in doc.iter_mut() {
        if let Some(table) = item.as_table_like_mut() {
            table.remove(FG_MODE);
            table.remove(FG_MULTIPLIER);
        }
    }
    Some((doc.to_string(), multiplier))
}

/// Whether a settings file's text names a frame generation row, under any table.
#[must_use]
pub fn names_frame_generation(text: &str) -> bool {
    text.parse::<DocumentMut>().is_ok_and(|doc| {
        doc.iter()
            .filter_map(|(_, item)| item.as_table_like())
            .any(|t| t.get(FG_MODE).is_some() || t.get(FG_MULTIPLIER).is_some())
    })
}

/// What became of a settings file's frame generation.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Reset {
    /// Left as it was: not Fixed at 3x or more, or not a file the game reads.
    Kept,
    /// Turned off; it was Fixed at this multiplier.
    TurnedOff(i64),
    /// Fixed at this multiplier, and the file could not be rewritten.
    Failed(i64),
}

/// The settings file at `path` with fast frame generation off. The file is read whole (never a part of it written
/// back) and replaced as the builder replaces it for the game, a rename Windows refuses for a moment retried.
/// `found` is told the multiplier before the file is touched.
pub fn turn_off_fast_frame_generation(path: &Path, found: impl FnOnce(i64)) -> Reset {
    let Ok(text) = std::fs::read_to_string(path) else { return Reset::Kept };
    let Some((new, multiplier)) = without_fast_frame_generation(&text) else { return Reset::Kept };
    found(multiplier);
    match build_core::fsx::write_atomic(path, new.as_bytes()) {
        Ok(()) => Reset::TurnedOff(multiplier),
        Err(_) => Reset::Failed(multiplier),
    }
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

    fn graphics(body: &str) -> String {
        format!("[\"system/graphics\"]\n{body}")
    }

    #[test]
    fn fast_fixed_frame_generation_goes_and_the_rest_stays_as_written() {
        let t = graphics("vsync = \"on\" # kept\nframe_generation = ' Fixed '\nframe_generation_multiplier = 0x8\n");
        assert_eq!(without_fast_frame_generation(&t).unwrap(), (graphics("vsync = \"on\" # kept\n"), 8));
        let from_3x = graphics("frame_generation = \"fixed\"\nframe_generation_multiplier = \"3\"\n");
        assert_eq!(without_fast_frame_generation(&from_3x).unwrap(), (graphics(""), 3));
        // (the game knows a setting by its key under any table; a line inside a text is no setting)
        let t = "[other]\nframe_generation = \"fixed\"\nframe_generation_multiplier = 4\n\
                 note = \"\"\"\nframe_generation = 1\n\"\"\"\n";
        assert_eq!(
            without_fast_frame_generation(t).unwrap(),
            ("[other]\nnote = \"\"\"\nframe_generation = 1\n\"\"\"\n".to_owned(), 4)
        );
    }

    #[test]
    fn frame_generation_that_is_off_auto_or_2x_is_none() {
        for body in [
            "frame_generation = \"fixed\"\n",
            "frame_generation = \"fixed\"\nframe_generation_multiplier = 2\n",
            "frame_generation = \"fixed\"\nframe_generation_multiplier = 9\n",
            "frame_generation = \"auto\"\nframe_generation_multiplier = 8\n",
            "frame_generation_multiplier = 8\n",
            "frame_generation = \"fixed\"\nframe_generation_multiplier = \n",
        ] {
            assert!(without_fast_frame_generation(&graphics(body)).is_none(), "{body}");
        }
        assert!(without_fast_frame_generation("").is_none());
    }

    #[test]
    fn ray_tracing_off_or_absent_is_none() {
        assert!(without_ray_tracing("[\"system/graphics\"]\nvsync = \"on\"\nrt_sun_shadows = false\n").is_none());
        assert!(without_ray_tracing("").is_none());
    }
}
