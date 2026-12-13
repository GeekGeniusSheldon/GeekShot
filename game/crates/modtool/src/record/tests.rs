use super::*;
use crate::profile::Profile;
use crate::testing::Scratch;

const MANIFEST: &str = "id = \"a/hearts\"\nname = \"Hearts\"\nversion = \"1.0.0\"\napi = \"0.3\"\n";

fn copy_in(s: &Scratch) {
    s.write("mods/grass/romfs/x.bin", "x");
    s.write("mods/hearts/mod.toml", MANIFEST);
}

fn record(s: &Scratch) -> Vec<String> {
    record_mods(s.path(), &s.path().join("cache")).expect("record")
}

/// Each entry's id, switch and whether it is marked as copied in.
fn entries(s: &Scratch) -> Vec<(String, bool, bool)> {
    let mut all: Vec<_> =
        Profile::read(s.path()).expect("profile").mods().iter().map(|e| (e.id(), e.on(), e.copied())).collect();
    all.sort();
    all
}

fn row(id: &str, on: bool, copied: bool) -> (String, bool, bool) {
    (id.to_owned(), on, copied)
}

#[test]
fn the_first_writing_keeps_what_each_mod_did_and_later_copies_start_off() {
    let s = Scratch::new("record-first");
    copy_in(&s);
    // (nothing says whether this profile was played: no save, no setting, no build)
    s.write("profile.json", "{\"v\": 1, \"name\": \"Ana\", \"mods\": []}");
    record(&s);
    assert_eq!(entries(&s), [row("a/hearts", false, true), row("local/grass", true, false)]);
    let text = std::fs::read_to_string(s.path().join("profile.json")).unwrap();
    assert!(text.contains("\"mods_recorded\": 1") && text.contains("\"name\": \"Ana\""), "{text}");
    assert!(text.contains("\"path\": \"mods/grass\""), "{text}");

    s.write("mods/trees/romfs/y.bin", "y");
    assert_eq!(record(&s), ["local/trees"]);
    assert_eq!(entries(&s)[2], row("local/trees", false, true));
    assert!(record(&s).is_empty(), "written down once");
}

#[test]
fn a_profile_without_mods_is_marked_too() {
    let s = Scratch::new("record-empty");
    record(&s);
    s.write("mods/grass/romfs/x.bin", "x");
    record(&s);
    assert_eq!(entries(&s), [row("local/grass", false, true)]);
}

#[test]
fn an_unreadable_list_is_left_as_it_is() {
    let s = Scratch::new("record-bad");
    copy_in(&s);
    s.write("profile.json", "{\"mods\": 3}");
    assert!(record_mods(s.path(), &s.path().join("cache")).is_err());
    assert_eq!(std::fs::read_to_string(s.path().join("profile.json")).unwrap(), "{\"mods\": 3}");
}

/// The builder's `set_mods` takes the switch of a mod written down, the change takes the mark out, and the next start
/// reads it.
#[test]
fn a_copied_mods_switch_through_set_mods_is_kept() {
    let s = Scratch::new("record-set-mods");
    record(&s);
    s.write("mods/grass/romfs/x.bin", "x");
    let layout = launcher_profile::Layout::new(s.path());
    let wanted = serde_json::json!([{"id": "local/grass", "on": true}]);
    let mut p = layout.read().expect("read");
    assert!(launcher_profile::set_mods(&mut p, &wanted).is_err(), "not named yet: refused");
    record(&s);
    let mut p = layout.read().expect("read");
    launcher_profile::set_mods(&mut p, &wanted).expect("set_mods");
    p.write(&layout.file()).expect("write");
    assert_eq!(entries(&s), [row("local/grass", true, false)]);
    let cx_cache = s.path().join("cache");
    let state = read(&s, &cx_cache);
    assert_eq!(state, [("local/grass".to_owned(), true)]);
}

/// The player's rows as the game's loader reads the profile.
fn read(s: &Scratch, cache: &Path) -> Vec<(String, bool)> {
    let play = |_: PlayRequest| std::process::ExitCode::FAILURE;
    let no = |_: &crate::cx::Confirmation| false;
    let cx = BuilderCx {
        profile_dir: Some(s.path().to_path_buf()),
        game_input: None,
        version_dir: None,
        builds_dir: None,
        release: None,
        cache_dir: cache.to_path_buf(),
        output: OutputMode::Text,
        play: &play,
        confirm: &no,
    };
    let state = crate::mods_state::read_with(&cx, cx.profile_dir.clone(), &[]);
    state.loader.rows().iter().filter(|r| !r.system).map(|r| (r.id.clone(), r.enabled)).collect()
}
