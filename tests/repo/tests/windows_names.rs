//! Every tracked path checks out on Windows: no file or folder is named after a device Windows reserves (CON, PRN, AUX,
//! NUL, COM0-COM9, LPT0-LPT9, any case, with or without an extension), which Git for Windows refuses to write (#3838:
//! host/tests/audio/aux.c stopped `dev.py base` and every checkout of main there).
use repo_checks::tracked;

fn reserved(part: &str) -> bool {
    let stem = part.split('.').next().unwrap_or(part).trim_end_matches(' ').to_ascii_lowercase();
    matches!(stem.as_str(), "con" | "prn" | "aux" | "nul")
        || ((stem.starts_with("com") || stem.starts_with("lpt"))
            && stem.len() == 4
            && stem.as_bytes()[3].is_ascii_digit())
}

#[test]
fn the_names_windows_reserves() {
    for (name, want) in [
        ("aux.c", true),
        ("AUX", true),
        ("nul.txt", true),
        ("com1.h", true),
        ("lpt9", true),
        ("audio_aux.c", false),
        ("auxiliary.c", false),
        ("com10.c", false),
        ("console.c", false),
    ] {
        assert_eq!(reserved(name), want, "{name}");
    }
}

#[test]
fn no_tracked_path_is_a_windows_device_name() {
    let bad: Vec<String> = tracked().into_iter().filter(|p| p.split('/').any(reserved)).collect();
    assert!(bad.is_empty(), "paths Windows can't check out (a reserved device name): {bad:?}");
}
