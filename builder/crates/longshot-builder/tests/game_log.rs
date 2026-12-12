//! The log of a game `play --output json` starts, with a script in the game's place (Linux): its lines are in
//! `longshot_log.txt`, and the log is whole before the crash record is written from it.

#![cfg(unix)]

use build_driver::{GameSource, Upscaler, folder::Record, play};
use serde_json::json;
use std::{fs, os::unix::fs::PermissionsExt, path::Path, process::Command};

#[test]
fn a_launchers_game_is_in_its_log_to_its_last_line_when_its_crash_record_is_written() {
    let home = Path::new(env!("CARGO_TARGET_TMPDIR")).join("game-log");
    let _ = fs::remove_dir_all(&home);
    let profile = home.join("profiles/default");
    fs::create_dir_all(&profile).unwrap();
    let game = home.join("game.nup");
    fs::write(&game, b"test").unwrap();
    let settings = json!({"v":1,"game":game,"upscalers":["xess"],"prepare_shaders":false});
    fs::write(profile.join("profile.json"), settings.to_string()).unwrap();

    let version = home.join("versions/xess");
    let build = version.join("builds/default");
    fs::create_dir_all(&build).unwrap();
    let builder = version.join("Longshot");
    fs::hard_link(env!("CARGO_BIN_EXE_longshot-builder"), &builder).unwrap();
    let record = json!({"format":1,"id":"xess","version":"nightly-1-aabbccdd","dlss":false,"fsr":false,"xess":true});
    fs::write(version.join("version.json"), record.to_string()).unwrap();
    // (the last line has no end: it is held back until the log is finished)
    let program = play::game_program(&build);
    fs::write(&program, "#!/bin/sh\necho '[hos host] the first line' >&2\nprintf 'FATAL: the last line' >&2\nexit 1\n")
        .unwrap();
    fs::set_permissions(&program, fs::Permissions::from_mode(0o755)).unwrap();
    let meta = fs::metadata(&builder).unwrap();
    let mtime = meta.modified().unwrap().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos();
    let stamp = format!("dev {} {} {mtime}", env!("CARGO_PKG_VERSION"), meta.len());
    let mut effective = play::Profile::read(&profile).unwrap().unwrap();
    effective.upscalers = vec![Upscaler::Xess];
    let mut built = Record::new("test", &GameSource::from_path(&game).unwrap(), &[Upscaler::Xess]);
    built.stamp = Some(play::stamp(&profile, &effective, &stamp));
    built.write(&build).unwrap();

    let out = Command::new(&builder)
        .args(["play", "--output", "json", "--profile"])
        .arg(&profile)
        // The stand-in games must not inhibit the developer's screen saver or register with GameMode.
        .env("DBUS_SESSION_BUS_ADDRESS", "unix:path=/dev/null")
        .env("LONGSHOT_LAUNCHER_HOME", &home)
        .env("LONGSHOT_CACHE", home.join("cache"))
        .env("HOS_HEADLESS", "1")
        .output()
        .unwrap();
    assert_eq!(out.status.code(), Some(1), "the game's own status: {out:?}");
    let log = fs::read_to_string(build.join("logs/longshot_log.txt")).unwrap();
    assert!(log.contains("[hos host] the first line\n"), "the game's lines are in its log: {log:?}");
    assert!(log.ends_with("FATAL: the last line"), "its last line too: {log:?}");
    let pending = build.join("bug-reports/pending");
    let records: Vec<String> = fs::read_dir(&pending)
        .unwrap()
        .map(|e| e.unwrap().path())
        .filter(|p| p.file_name().unwrap().to_string_lossy().starts_with("unclean-"))
        .map(|p| fs::read_to_string(p).unwrap())
        .collect();
    assert_eq!(records.len(), 1, "one record of the unclean end: {records:?}");
    assert!(
        records[0].lines().any(|l| l == "log_tail_fatal: yes"),
        "the record was written from the whole log: {}",
        records[0]
    );
    fs::remove_dir_all(&home).unwrap();
}
