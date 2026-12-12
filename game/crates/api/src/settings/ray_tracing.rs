//! The Ray tracing preset (`game/mods/graphics/mod.toml`'s `ray_tracing_preset`, on the Graphics tab; the rows it sets on the
//! Ray tracing settings page, `gpu/vk/vk_rt*.cpp`'s parts): Off, Low, Medium and High, from the cheapest to the most GPU
//! time, each a set of the rows' values. The rules are the turf's ([`super::sim_turf`]): choosing a preset puts its values
//! in, a row moved by hand makes the preset the one the rows now match, else Custom, shown but never picked. The levels
//! are provisional until measured (docs/dev/reference/ray-tracing.md).

/// The preset row's key.
pub const PRESET: &str = "ray_tracing_preset";
/// The rows the preset sets, in its values' order: ambient occlusion (Off, Low, Medium, High, Ultra), sun shadows, lamp
/// shadows, global illumination, lantern lights, reflections (each off or on), the reflections' max roughness (Low,
/// Medium, High, Max).
pub const ROWS: [&str; 7] = [
    "rt_ambient_occlusion",
    "rt_sun_shadows",
    "rt_lamp_shadows",
    "rt_global_illumination",
    "rt_lantern_lights",
    "rt_reflections",
    "rt_reflections_roughness",
];
/// The rows' values.
pub type Values = [i64; 7];
/// The values with none set: every part off, the roughness at Medium (the Off preset's).
pub const DEFAULTS: Values = [0, 0, 0, 0, 0, 0, 1];
/// The presets by the preset row's values (`None`: the preset leaves that row as it is). Low: the cheapest parts, the AO at
/// its Low step and the sun's shadows. Medium: the AO at Medium, the bounce light and the reflections (rough ones keep the
/// game's map). High: the AO at High, every part, the reflections on duller surfaces too. The AO's Ultra and the
/// reflections' High and Max are the rows' own, past High.
pub const PRESETS: [(&str, [Option<i64>; 7]); 4] = [
    ("Off", [Some(0), Some(0), Some(0), Some(0), Some(0), Some(0), None]),
    ("Low", [Some(1), Some(1), Some(0), Some(0), Some(0), Some(0), None]),
    ("Medium", [Some(2), Some(1), Some(0), Some(1), Some(0), Some(1), Some(0)]),
    ("High", [Some(3), Some(1), Some(1), Some(1), Some(1), Some(1), Some(1)]),
];
/// The preset row's Custom: the rows match no preset (shown, never picked: `notPickable`).
pub const CUSTOM: i64 = 4;

/// The rows' values now, each by `get` (a row with no value: its default).
pub fn values(get: impl Fn(&str) -> Option<i64>) -> Values {
    let mut v = DEFAULTS;
    for (x, key) in v.iter_mut().zip(ROWS) {
        if let Some(n) = get(key) {
            *x = n;
        }
    }
    v
}

/// What preset `p` makes of the rows `now` (a value the preset leaves as it is).
#[must_use]
pub fn preset_values(p: usize, now: &Values) -> Values {
    let mut v = *now;
    for (x, set) in v.iter_mut().zip(PRESETS[p.min(PRESETS.len() - 1)].1) {
        if let Some(n) = set {
            *x = n;
        }
    }
    v
}

/// The preset row's value for the rows `v`: the first preset they match, else [`CUSTOM`].
#[must_use]
pub fn preset_of(v: &Values) -> i64 {
    (0..PRESETS.len()).find(|&p| preset_values(p, v) == *v).map_or(CUSTOM, |p| p as i64)
}

/// What follows from a change of `key` (its new value already in `get`): the lines to put, as `(key, text)`. Empty for a
/// key that is neither the preset nor one of its rows.
pub fn after(key: &str, get: impl Fn(&str) -> Option<i64>) -> Vec<(&'static str, String)> {
    let now = values(&get);
    if key == PRESET {
        let p = get(PRESET).unwrap_or(0);
        let Some(p) = usize::try_from(p).ok().filter(|&p| p < PRESETS.len()) else {
            return vec![(PRESET, preset_of(&now).to_string())];
        };
        let set = preset_values(p, &now);
        let mut out: Vec<_> = ROWS.iter().zip(set).map(|(k, v)| (*k, v.to_string())).collect();
        out.push((PRESET, preset_of(&set).to_string()));
        return out;
    }
    if ROWS.contains(&key) {
        return vec![(PRESET, preset_of(&now).to_string())];
    }
    Vec::new()
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeMap;

    fn change(lines: &mut BTreeMap<String, i64>, key: &str, v: i64) {
        lines.insert(key.into(), v);
        let get = |k: &str| lines.get(k).copied();
        for (k, t) in after(key, get) {
            lines.insert(k.into(), t.parse().unwrap());
        }
    }

    #[test]
    fn the_defaults_are_off_and_the_declarations() {
        assert_eq!(preset_of(&DEFAULTS), 0);
        let manifest = include_str!("../../../../mods/graphics/mod.toml");
        let table = mod_manifest::to_value(manifest.as_bytes()).expect("graphics mod.toml");
        let settings = table["settings"].as_array().expect("settings");
        let get =
            |key: &str| settings.iter().find(|s| s["id"].as_str() == Some(key)).unwrap_or_else(|| panic!("{key}"));
        for (key, d) in ROWS.iter().zip(DEFAULTS) {
            assert_eq!(get(key)["default"].as_i64().unwrap_or(0), d, "{key}'s default");
            assert_eq!(get(key)["place"]["tab"].as_str(), Some("ray_tracing_settings"), "{key} on the settings page");
        }
        let names: Vec<_> = PRESETS.iter().map(|p| p.0).chain(["Custom"]).collect();
        let options: Vec<_> = get(PRESET)["options"]
            .as_array()
            .unwrap()
            .iter()
            .map(|o| o.as_str().unwrap_or_else(|| o["label"].as_str().unwrap()))
            .collect();
        assert_eq!(options, names);
        assert_eq!(get(PRESET)["default"].as_i64(), Some(0));
        // (each preset's values are the rows' own: a choice's index, a toggle's 0 or 1)
        let top = |key: &str| get(key)["options"].as_array().map_or(1, |o| o.len() as i64 - 1);
        for (name, set) in PRESETS {
            for (key, v) in ROWS.iter().zip(set).filter_map(|(k, v)| v.map(|v| (k, v))) {
                assert!((0..=top(key)).contains(&v), "{name}: {key} = {v}");
            }
        }
    }

    #[test]
    fn the_levels_go_from_cheap_to_expensive() {
        // (each level has every part the one before has, at the same step or a higher one)
        for w in PRESETS.windows(2) {
            let (a, b) = (preset_values(0, &DEFAULTS), w[1].1);
            let before = preset_values(PRESETS.iter().position(|p| p.0 == w[0].0).unwrap_or(0), &a);
            for (i, x) in b.iter().enumerate().take(6) {
                assert!(x.unwrap_or(0) >= before[i], "{} below {} at {}", w[1].0, w[0].0, ROWS[i]);
            }
        }
    }

    #[test]
    fn a_preset_sets_its_rows_and_a_row_moved_shows_the_preset_it_matches() {
        let mut l = BTreeMap::new();
        change(&mut l, PRESET, 3);
        assert_eq!(ROWS.map(|k| l[k]), [3, 1, 1, 1, 1, 1, 1], "High");
        assert_eq!(l[PRESET], 3);
        change(&mut l, ROWS[0], 4);
        assert_eq!(l[PRESET], CUSTOM, "the AO at Ultra: no preset's");
        change(&mut l, PRESET, 0);
        assert_eq!(ROWS.map(|k| l[k]), [0, 0, 0, 0, 0, 0, 1], "Off turns every part off, the roughness kept");
        assert_eq!(l[PRESET], 0);
        change(&mut l, ROWS[0], 1);
        change(&mut l, ROWS[1], 1);
        assert_eq!(l[PRESET], 1, "the rows at Low's values: Low");
        change(&mut l, PRESET, CUSTOM);
        assert_eq!(
            (l[ROWS[0]], l[PRESET]),
            (1, 1),
            "Custom is never picked: the rows stay, the preset says what they match"
        );
    }
}
