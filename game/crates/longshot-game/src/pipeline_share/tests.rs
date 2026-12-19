use super::*;

fn list(magic: &[u8], size: u32, records: usize) -> Vec<u8> {
    let mut v = magic.to_vec();
    v.extend_from_slice(&size.to_le_bytes());
    v.resize(12 + size as usize * records, 0);
    v
}

#[test]
fn a_list_is_checked_before_it_is_shared() {
    assert_eq!(check_list(Some(&list(b"HKSTATE2", 552, 3))), Ok(3));
    assert_eq!(check_list(Some(&list(b"HKSTATE1", 528, 1))), Ok(1));
    assert!(check_list(None).unwrap_err().starts_with("No pipeline list yet"));
    assert!(check_list(Some(&list(b"HKSTATE1", 552, 1))).unwrap_err().contains("not a pipeline state list"));
    assert!(check_list(Some(b"short")).unwrap_err().contains("not a pipeline state list"));
    let mut cut = list(b"HKSTATE2", 552, 2);
    cut.truncate(cut.len() - 5);
    assert!(check_list(Some(&cut)).unwrap_err().contains("cut short (547 bytes"));
    assert!(check_list(Some(&list(b"HKSTATE2", 552, 0))).unwrap_err().contains("holds no pipelines yet"));
}

#[test]
fn compute_records_are_counted() {
    let mut l = list(b"HKSTATE2", 552, 3);
    l[12 + 552 + 544] = 1;
    assert_eq!(compute_count(&l), 1);
    assert_eq!(pipelines_text(3, true, 1), "3 (version 2, 1 of them compute programs)");
    assert_eq!(pipelines_text(3, false, 0), "3 (version 1)");
    assert_eq!(compute_count(&list(b"HKSTATE1", 528, 3)), 0);
}

#[test]
fn the_template_lines() {
    let mut values: [String; 8] = std::array::from_fn(|i| format!("v{i}"));
    values[6] = String::new();
    let lines = template_lines(&values);
    assert!(lines.starts_with("- Longshot version: v0\n- OS, GPU and driver: v1\n"));
    assert!(lines.contains("- Where you played (areas, dungeons, age, night/rain, ...):\n"));
    assert!(lines.ends_with("- Pipelines: v7\n"));
    assert_eq!(output_text(2048, 1152, false, true, false), "2048x1152 (the game's own)");
    assert_eq!(output_text(1536, 864, true, true, false), "1536x864 (Handheld profile)");
    // (the Handheld profile takes the Aspect ratio, as v4.1.0 did: its own size at the monitor's shape)
    assert_eq!(output_text(1536, 864, true, true, true), "1536x864 (Handheld profile, Ultrawide on)");
    assert_eq!(output_text(5120, 1440, false, false, true), "5120x1440 (Ultrawide on)");
    assert_eq!(output_text(3840, 2160, false, false, false), "3840x2160");
    assert_eq!(framegen_hdr_text(0, 0), "Off / Off");
    assert_eq!(framegen_hdr_text(3, 2), "Fixed / Native (the game's)");
}

/// Under the Handheld profile the report says Ultrawide on by the picture the run started with (the saved Aspect
/// ratio's or `HOS_ASPECT`'s shape), the Output resolution (docked only) asked nothing.
#[test]
fn ultrawide_on_follows_the_started_picture_under_the_handheld_profile() {
    let never = || -> bool { panic!("the Output resolution asked under the Handheld profile") };
    assert!(ultrawide_on(true, true, || true, never), "the game's own size: handheld draws the monitor's shape");
    assert!(ultrawide_on(true, false, || true, never));
    assert!(!ultrawide_on(true, false, || false, never), "a 16:9 picture: the saved 16:9, or HOS_ASPECT=16:9");
    assert!(ultrawide_on(false, false, || false, || true), "docked: the Output resolution's picture");
    assert!(!ultrawide_on(false, false, || true, || false));
    assert!(!ultrawide_on(false, true, || true, || true), "docked at the game's own size: its 16:9");
}

#[test]
fn the_upscaler_line() {
    assert_eq!(upscaler_text(1, 12, (3840, 2160)), "NVIDIA DLSS, Native (DLAA, 3840x2160)");
    assert_eq!(upscaler_text(1, 8, (2560, 1440)), "NVIDIA DLSS, Quality 67% (2560x1440)");
    assert_eq!(upscaler_text(1, 0, (0, 0)), "NVIDIA DLSS, Auto (dynamic)");
    assert_eq!(upscaler_text(7, 12, (1920, 1080)), "Off (no upscaling), 100% (1920x1080)");
}

#[test]
fn mods_are_the_folders_with_romfs_or_exefs() {
    let root = std::env::temp_dir().join(format!("longshot-share-mods-{}", std::process::id()));
    for d in ["b/romfs", "A/deep/exefs", "-off/romfs", "_off/romfs", "empty"] {
        std::fs::create_dir_all(root.join(d)).unwrap();
    }
    let mut found = Vec::new();
    find_mods(&root, "", 0, &mut found);
    std::fs::remove_dir_all(&root).unwrap();
    assert_eq!(mods_text(found), "A/deep, b");
    assert_eq!(mods_text(Vec::new()), "none");
}

#[test]
fn the_zip_holds_its_entries_stored() {
    let z = zip(&[("a.bin", b"123456789"), ("b.txt", b"x")], 0x5B84, 0x1234);
    assert_eq!(&z[..4], b"PK\x03\x04");
    // (CRC-32 of "123456789": the standard check value)
    assert_eq!(z[14..18], 0xCBF4_3926u32.to_le_bytes());
    assert_eq!(&z[30..35], b"a.bin");
    assert_eq!(&z[35..44], b"123456789");
    let end = &z[z.len() - 22..];
    assert_eq!(&end[..4], b"PK\x05\x06");
    assert_eq!(end[10..12], 2u16.to_le_bytes());
    let dir_at = u32::from_le_bytes(end[16..20].try_into().unwrap()) as usize;
    assert_eq!(&z[dir_at..dir_at + 4], b"PK\x01\x02");
}

#[test]
fn a_zip_replaces_the_one_before_and_follows_no_stray_part() {
    let dir = std::env::temp_dir().join(format!("longshot-share-zip-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let path = dir.join("x.zip");
    std::fs::write(dir.join("x.zip.new"), b"a run that stopped halfway").unwrap();
    write_zip(&path, b"one").unwrap();
    write_zip(&path, b"two").unwrap();
    assert_eq!(std::fs::read(&path).unwrap(), b"two");
    assert!(!dir.join("x.zip.new").exists());
    std::fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn the_download_folder_is_the_one_user_dirs_names() {
    use platform::xdg_download_dir;
    let named = |v: &str| xdg_download_dir(&format!("# c\nXDG_DOWNLOAD_DIR=\"{v}\"\n"), "/home/p");
    assert_eq!(named("$HOME/Incoming/"), Some("/home/p/Incoming".to_owned()));
    assert_eq!(named("/data/dl"), Some("/data/dl".to_owned()));
    assert_eq!(named("$HOME/"), None);
    assert_eq!(named("relative"), None);
    assert_eq!(xdg_download_dir("XDG_MUSIC_DIR=\"$HOME/M\"\n", "/home/p"), None);
}
