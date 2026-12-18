use host_sys::devices::fake;

use super::*;

fn named(id: &str, name: &str) -> Named {
    Named { id: id.to_owned(), name: name.to_owned() }
}

fn monitor(id: &str, flags: i32) -> Monitor {
    Monitor { id: id.to_owned(), name: "Panel".to_owned(), flags }
}

fn field(out: &mut [u8], text: &str) {
    put(out, text);
}

fn asked() -> Vec<String> {
    fake::with(|f| std::mem::take(&mut f.asked))
}

#[test]
fn output_device_switch_is_cached_for_the_run() {
    const CHILD: &str = "LONGSHOT_TEST_OUTPUT_DEVICE_CHILD";
    if let Some(case) = std::env::var_os(CHILD) {
        let forced = case == "forced";
        let mut d = Devices::default();
        let mut s = LsSettings::new(0);
        d.frame(&s, false, true);
        asked();
        field(&mut s.output_device_id, "id-1");
        d.frame(&s, false, true);
        assert_eq!(d.output_want, if forced { "" } else { "id-1" });
        assert_eq!(asked(), if forced { vec![] } else { vec!["output id-1".to_owned()] });
        let mut status = LsRendererStatus::default();
        d.status(&mut status);
        assert_eq!(status.row_bits & link::ROW_OUTPUT_FORCED != 0, forced);
        return;
    }
    for case in ["unforced", "forced"] {
        let mut child = std::process::Command::new(std::env::current_exe().unwrap());
        child
            .args(["--exact", "services::devices::tests::output_device_switch_is_cached_for_the_run"])
            .env(CHILD, case);
        if case == "forced" {
            child.env("HOS_AUDIO_DEVICE", "7");
        } else {
            child.env_remove("HOS_AUDIO_DEVICE");
        }
        assert!(child.status().unwrap().success(), "{case} child failed");
    }
}

#[test]
fn a_saved_microphone_name_is_one_short_line() {
    assert_eq!(mic_key("Mic\r\nname=1  "), "Mic  name=1");
    let long = "é".repeat(40);
    assert_eq!(mic_key(&long), "é".repeat(30), "cut at a character's start, at most 60 bytes");
    assert_eq!(id_key("{0.0}.{abc}\r\n", OUTPUT_ID_CAP), "{0.0}.{abc}");
    assert_eq!(id_key("a\tb", OUTPUT_ID_CAP), "");
    assert_eq!(id_key(&"x".repeat(512), MONITOR_ID_CAP), "");
}

#[test]
fn the_choices_are_told_to_the_host_as_they_move_and_found_by_name() {
    fake::with(|f| {
        f.mics = vec!["A".into(), "B".into(), "B".into()];
        f.outputs = vec![named("one", "Speakers")];
        f.monitors = vec![monitor("M1", 1), monitor("M2", 0)];
    });
    let mut s = LsSettings::new(0);
    s.microphone = 1;
    let mut d = Devices::default();
    d.frame(&s, false, true);
    assert_eq!(asked(), ["output ", "mic 1  -1", "monitor "]);
    // (a microphone by its name: the first of it; the second stays chosen when it is the row's)
    field(&mut s.microphone_id, "B");
    d.frame(&s, false, true);
    assert_eq!((d.mic, asked()), (MIC_LISTED + 1, vec!["mic 2 B 1".to_owned()]));
    d.mic = MIC_LISTED + 2;
    d.refresh_mics();
    assert_eq!(d.mic, MIC_LISTED + 2);
    // (unplugged: its own last entry, told by the kept name; back: found again)
    asked();
    fake::with(|f| f.mics = vec!["A".into()]);
    d.refresh_mics();
    assert_eq!((d.mic, d.mic_missing(), asked()), (MIC_LISTED + 1, true, vec!["mic 2 B -1".to_owned()]));
    fake::with(|f| f.mics = vec!["B".into(), "A".into()]);
    d.refresh_mics();
    assert_eq!((d.mic, d.mic_missing()), (MIC_LISTED, false));
    // (the monitor: missing when gone, and when two have its ID)
    asked();
    field(&mut s.fullscreen_monitor_id, "M2");
    field(&mut s.output_device_id, "two");
    d.frame(&s, false, true);
    assert_eq!(asked()[..2], ["output two", "monitor M2"]);
    let mut status = LsRendererStatus::default();
    d.status(&mut status);
    assert_eq!(status.row_bits, link::ROW_OUTPUT_MISSING);
    fake::with(|f| f.monitors = vec![monitor("M2", 1), monitor("M2", 0)]);
    d.refresh_monitors();
    let mut status = LsRendererStatus::default();
    d.status(&mut status);
    assert_eq!(status.row_bits, link::ROW_OUTPUT_MISSING | link::ROW_MONITOR_MISSING);
}

#[test]
fn a_saved_monitor_is_found_however_the_system_lists_them() {
    fake::with(|f| f.monitors = vec![monitor("M1", 1), monitor("M2", 0), monitor("M3", 0)]);
    let mut s = LsSettings::new(0);
    field(&mut s.fullscreen_monitor_id, "M2");
    let mut d = Devices::default();
    d.frame(&s, false, true);
    // (listed again in another order: the same monitor, by its ID, at its new place; not missing, not told again)
    asked();
    fake::with(|f| f.monitors = vec![monitor("M3", 0), monitor("M1", 0), monitor("M2", 1)]);
    d.refresh_monitors();
    d.frame(&s, false, true);
    assert_eq!(asked(), Vec::<String>::new());
    let mut c = LsCapabilities::default();
    d.capabilities(&mut c);
    assert_eq!(c.monitor_ids(), ["M3", "M1", "M2"], "the settings find the row's place by the ID");
    let mut status = LsRendererStatus::default();
    d.status(&mut status);
    assert_eq!(status.row_bits & link::ROW_MONITOR_MISSING, 0);
}

#[test]
fn the_microphone_test_runs_only_on_the_audio_page_in_front_with_a_microphone() {
    fake::with(|f| (f.mic_state, f.mic_levels) = (1, [500, 2000]));
    let mut s = LsSettings::new(0);
    s.microphone = 1;
    let mut d = Devices { page: "audio".into(), ..Devices::default() };
    d.frame(&s, true, true);
    assert!(d.press("test_microphone"));
    d.frame(&s, true, true);
    let mut status = LsRendererStatus::default();
    d.status(&mut status);
    assert_eq!((status.mic_state, status.mic_levels), (1, [500, 1000]));
    for (open, focused, page) in [(false, true, "audio"), (true, false, "audio"), (true, true, "graphics")] {
        d.mic_testing = true;
        d.page = page.into();
        d.frame(&s, open, focused);
        assert!(!d.mic_testing, "{open} {focused} {page}");
    }
    // (Off: a press does nothing)
    s.microphone = 0;
    d.frame(&s, true, true);
    d.press("test_microphone");
    assert!(!d.mic_testing);
}

#[test]
fn the_lists_are_read_as_the_menu_opens_and_go_into_the_capabilities() {
    fake::with(|f| f.focused = true);
    let s = LsSettings::new(0);
    let mut d = Devices::default();
    d.frame(&s, false, true);
    fake::with(|f| {
        f.outputs = vec![named(&"x".repeat(600), "Too long"), named("one", "Speakers")];
        f.mics = vec!["Mic".into()];
        f.monitors = vec![monitor("M1", 1)];
        f.nfc_tags = vec!["a.bin".into(), "b.bin".into()];
    });
    d.frame(&s, true, true);
    let mut c = LsCapabilities { generation: 7, ..LsCapabilities::default() };
    d.capabilities(&mut c);
    assert_eq!((c.n_outputs, c.n_mics, c.n_monitors, c.n_nfc_tags), (1, 1, 1, 2));
    assert_eq!((c_text(&c.output_ids[0]), c_text(&c.outputs[0])), ("one".into(), "Speakers".into()));
    let first = c.generation;
    let mut again = LsCapabilities { generation: 7, ..LsCapabilities::default() };
    d.capabilities(&mut again);
    assert_eq!(again.generation, first);
    d.nfc.pop();
    let mut moved = LsCapabilities { generation: 7, ..LsCapabilities::default() };
    d.capabilities(&mut moved);
    assert_ne!(moved.generation, first);
}

#[test]
fn the_buttons_drive_the_host_and_others_are_left_to_the_renderer() {
    fake::with(|f| f.nfc_tags = vec!["a.bin".into(), "b.bin".into()]);
    let mut d = Devices::default();
    d.refresh_nfc();
    d.nfc_tag = 2;
    asked();
    for key in ["tap_tag", "remove_tag", "scan_tag", "test_vibration", "recalibrate_gyro", "restart", "quit"] {
        assert!(d.press(key), "{key}");
    }
    assert_eq!(asked(), ["tap 1", "tap -1", "scan", "rumble", "recalibrate", "restart", "quit"]);
    for key in ["bug_report", "reshade_rescan"] {
        assert!(!d.press(key), "{key}");
    }
}

#[test]
fn tap_tag_holds_the_tag_the_row_shows_and_none_for_none() {
    // (the NFC tag row lists None, then the folder's tags: its value 1 is the first tag)
    fake::with(|f| f.nfc_tags = vec!["a.bin".into(), "b.bin".into(), "c.bin".into()]);
    let mut s = LsSettings::new(0);
    s.nfc_tag = 3;
    let mut d = Devices::default();
    // (the saved choice is taken at the run's first frame, before the menu first lists the folder)
    d.frame(&s, false, true);
    d.frame(&s, true, true);
    asked();
    assert!(d.press("tap_tag"));
    assert_eq!(asked(), ["tap 2"], "the saved third tag, the game just started");
    for (value, tapped) in [(1, vec!["tap 0"]), (2, vec!["tap 1"]), (0, vec![]), (4, vec![])] {
        s.nfc_tag = value;
        s.generation += 1;
        d.frame(&s, true, true);
        asked();
        assert!(d.press("tap_tag"));
        assert_eq!(asked(), tapped, "the row's value {value}");
    }
    // (a folder of more tags than the row lists: a value past the row's is no tag it shows)
    fake::with(|f| f.nfc_tags = (0..20).map(|i| format!("t{i:02}.bin")).collect());
    d.frame(&s, false, true);
    d.frame(&s, true, true);
    for (value, tapped) in [(16, vec!["tap 15"]), (17, vec![])] {
        s.nfc_tag = value;
        s.generation += 1;
        d.frame(&s, true, true);
        asked();
        assert!(d.press("tap_tag"));
        assert_eq!(asked(), tapped, "the row's value {value} of 20 tags");
    }
}

#[test]
fn a_moved_vibration_strength_buzzes_with_the_menu_open() {
    let mut s = LsSettings::new(0);
    let mut d = Devices::default();
    d.frame(&s, true, true);
    asked();
    s.rumble_strength = 50;
    d.frame(&s, false, true);
    assert!(!asked().contains(&"rumble".to_owned()), "closed");
    s.rumble_strength = 60;
    d.frame(&s, true, true);
    assert!(asked().contains(&"rumble".to_owned()));
}

#[test]
fn a_long_list_of_microphones_is_cut_and_a_long_name_kept_short() {
    let long = "x".repeat(100);
    fake::with(|f| {
        f.mics = (0..70).map(|i| format!("Mic {i}")).collect();
        f.mics[0].clone_from(&long);
    });
    let mut d = Devices { mic: 1, ..Devices::default() };
    d.refresh_mics();
    assert_eq!(d.mics.len(), 64);
    d.mic = MIC_LISTED;
    d.mic_want = mic_key(&long);
    assert_eq!(d.mic_want.len(), MIC_NAME_KEPT);
    asked();
    d.refresh_mics();
    // (the whole name to the host; unplugged, the kept one)
    assert_eq!(asked(), [format!("mic 2 {long} 0")]);
    fake::with(|f| f.mics = vec!["Webcam".into()]);
    d.refresh_mics();
    assert_eq!(asked(), [format!("mic 2 {} -1", d.mic_want)]);
}

#[test]
fn the_screens_modes_are_read_only_when_the_window_comes_or_its_screen_changes() {
    let size = Some((1920, 1080));
    fake::with(|f| f.screens = (vec![(1920, 1080)], size, size));
    // (made before there was a window, as at the game's start)
    with_output(|o| *o = Some(output::Output::new(output::Start::default(), screens())));
    let reads = || fake::with(|f| f.mode_reads);
    let before = reads();
    follow_screen(None);
    follow_screen(None);
    assert_eq!(reads(), before, "no window yet");
    // (the window is on a bigger monitor than the one guessed: its modes are offered as sizes)
    fake::with(|f| f.screens = (vec![(2560, 1440), (3440, 1440)], Some((3440, 1440)), size));
    follow_screen(Some("M2".into()));
    assert_eq!(reads(), before + 1);
    let mut c = LsCapabilities::default();
    with_output(|o| o.as_ref().unwrap().capabilities(&mut c));
    assert!(c.sizes[..usize::from(c.n_sizes)].iter().any(|z| (z.w, z.h) == (3440, 1440)));
    follow_screen(Some("M2".into()));
    follow_screen(Some("M2".into()));
    assert_eq!(reads(), before + 1, "nothing changed");
    follow_screen(Some("M1".into()));
    assert_eq!(reads(), before + 2);
    with_output(|o| *o = None);
}

#[test]
fn a_microphone_setting_without_a_name_is_told_once() {
    let mut s = LsSettings::new(0);
    s.microphone = 3;
    let mut d = Devices::default();
    d.frame(&s, false, true);
    asked();
    d.frame(&s, false, true);
    d.frame(&s, false, true);
    assert_eq!(asked(), Vec::<String>::new());
}

#[test]
fn another_microphone_of_the_same_name_is_chosen_by_its_place() {
    fake::with(|f| f.mics = vec!["A".into(), "B".into(), "B".into()]);
    let mut s = LsSettings::new(0);
    field(&mut s.microphone_id, "B");
    s.microphone = MIC_LISTED + 1;
    let mut d = Devices::default();
    d.frame(&s, false, true);
    asked();
    s.microphone = MIC_LISTED + 2;
    d.frame(&s, false, true);
    assert_eq!((d.mic, asked()), (MIC_LISTED + 2, vec!["mic 2 B 2".to_owned()]));
    // (unchanged settings select nothing again)
    d.frame(&s, false, true);
    d.frame(&s, false, true);
    assert_eq!(asked(), Vec::<String>::new());
    s.microphone = MIC_LISTED + 1;
    d.frame(&s, false, true);
    assert_eq!((d.mic, asked()), (MIC_LISTED + 1, vec!["mic 2 B 1".to_owned()]));
    d.frame(&s, false, true);
    assert_eq!(asked(), Vec::<String>::new());
}

#[test]
fn the_saved_microphone_is_told_before_any_is_listed() {
    let mut s = LsSettings::new(0);
    field(&mut s.microphone_id, "Webcam");
    s.microphone = 2;
    select_saved_mic(&s);
    s.microphone_id.fill(0);
    s.microphone = 0;
    select_saved_mic(&s);
    assert_eq!(asked(), ["mic 2 Webcam -1", "mic 0  -1"]);
}
