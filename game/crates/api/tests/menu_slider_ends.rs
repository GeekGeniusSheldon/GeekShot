//! Which settings of the Insert menu stop at their ends and which go round (#1633, #2434 f: the mods' declarations): at
//! its last value a choice goes round, and a scale stops there (a slider unless it says "wraps", or a setting with
//! "stopsAtEnds"). Sharpness is the slider that goes round; the rows that stop are those that stopped before the menu
//! was a model, the controller speaker's sliders, the Frame generation multiplier and the Simulated turf page's (#2772).
//! (That the settings service hands both flags to the menu: settings_host.rs's decls_hand_the_menu_wraps_and_stops_at_ends.)
mod common;
use std::collections::BTreeSet;

const STOPS: [&str; 30] = [
    "microphone_gain",
    "pad_speaker_volume",
    "pad_speaker_sync",
    "pad_speaker_headphone_volume",
    "ultrawide",
    "mouse_sensitivity",
    "mouse_aim_sensitivity",
    "rumble_strength",
    "motion_sensitivity_x",
    "motion_sensitivity_y",
    "horizontal_sensitivity",
    "vertical_sensitivity",
    "gyro_dead_zone",
    "gyro_tightening",
    "volume",
    "camera_speed",
    "field_of_view",
    "frame_generation_multiplier",
    "sim_turf_actor_blades",
    "sim_turf_actor_reach",
    "sim_turf_actor_fade_start",
    "dlss5_resolution",
    "dlss5_detail",
    "dlss5_colour",
    "dlss5_intensity",
    "dlss5_local_structure",
    "dlss5_local_tone",
    "dlss5_skin",
    "dlss5_highlight",
    "stick_range",
];
const WRAPS: [&str; 1] = ["sharpness"];

#[test]
fn sliders_stop_at_their_ends_and_sharpness_goes_round() {
    let mut decls = std::collections::BTreeMap::new();
    for (_, m) in common::manifests() {
        for s in common::settings(&m) {
            decls.insert(s["id"].as_str().unwrap().to_owned(), s);
        }
    }
    let missing: Vec<&str> = STOPS.iter().chain(&WRAPS).copied().filter(|k| !decls.contains_key(*k)).collect();
    assert!(missing.is_empty(), "no mod declares {missing:?}");
    let truthy = |s: &serde_json::Value, k: &str| {
        s.get(k).is_some_and(|v| !matches!(v, serde_json::Value::Null | serde_json::Value::Bool(false)))
    };
    let slider = |s: &serde_json::Value| common::str_of(s, "type") == Some("slider");
    let stops: BTreeSet<&str> = decls
        .iter()
        .filter(|(_, s)| (slider(s) && !truthy(s, "wraps")) || truthy(s, "stopsAtEnds"))
        .map(|(k, _)| k.as_str())
        .collect();
    let wraps: BTreeSet<&str> =
        decls.iter().filter(|(_, s)| slider(s) && truthy(s, "wraps")).map(|(k, _)| k.as_str()).collect();
    let round: Vec<&str> = STOPS.iter().copied().filter(|k| !stops.contains(k)).collect();
    assert!(round.is_empty(), "settings that stopped at their ends go round now: {round:?}");
    assert_eq!(wraps, WRAPS.into_iter().collect(), "the sliders that go round");
}
