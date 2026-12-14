//! A restart the game asks for (the menu's Restart now) through `play`, with this test's own program in the game's
//! place (Linux): the restarted game is given the run's `--set` Headset entry alone, the rest being the first start's;
//! from an inherited `LONGSHOT_SET` too, though another of its entries is not Unicode (the game reads it lossily).

#![cfg(target_os = "linux")]

use build_driver::{GameSource, Upscaler, folder::Record, play};
use serde_json::{Value, json};
use std::{
    ffi::OsStr,
    fs,
    io::{Read, Write},
    os::unix::{ffi::OsStrExt, fs::PermissionsExt},
    path::Path,
    process::Command,
};

const TEST: &str = "a_restart_keeps_the_runs_headset_set_entry_alone";
/// Set for the stand-in game: the file each start writes its `LONGSHOT_SET` to, a line each.
const STARTS_VAR: &str = "LONGSHOT_TEST_RESTART_STARTS";
/// Set for the stand-in game: the builder's stamp, which its `hello` gives.
const STAMP_VAR: &str = "LONGSHOT_TEST_RESTART_STAMP";

#[test]
fn a_restart_keeps_the_runs_headset_set_entry_alone() {
    if let Some(starts) = std::env::var_os(STARTS_VAR) {
        return stand_in_game(Path::new(&starts));
    }
    assert_eq!(
        restarted("restart-set", &["system/graphics:headset=on", "system/cheats:debug_tools=1"], None),
        ["system/graphics:headset=on,system/cheats:debug_tools=1", "system/graphics:headset=1"],
        "the first start has the run's --set; the restart its Headset entry alone, as a toggle the game takes"
    );
    // (a LONGSHOT_SET the builder inherited, another of its entries not Unicode: the Headset's is still kept)
    let mut inherited = b"system/graphics:headset=1,system/cheats:name=".to_vec();
    inherited.push(0xff);
    assert_eq!(
        restarted("restart-set-inherited", &[], Some(OsStr::from_bytes(&inherited))),
        ["system/graphics:headset=1,system/cheats:name=\u{fffd}", "system/graphics:headset=1"],
        "the restart keeps the Headset entry of an inherited value with bytes that are not Unicode"
    );
}

/// `play` of a profile with the stand-in in the game's place, in the home `name`, with `--set` of each of `sets` and the
/// builder's own `LONGSHOT_SET` `inherited`: each start's `LONGSHOT_SET` (lossily), in order.
fn restarted(name: &str, sets: &[&str], inherited: Option<&OsStr>) -> Vec<String> {
    let home = Path::new(env!("CARGO_TARGET_TMPDIR")).join(name);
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
    // (the game: this test again, as the stand-in; its stdout, the test harness's, kept off the builder's JSON)
    let program = play::game_program(&build);
    let me = std::env::current_exe().unwrap();
    // (the path single-quoted for the shell, an apostrophe in it as '\'')
    let me = me.display().to_string().replace('\'', "'\\''");
    let script = format!("#!/bin/sh\nexec '{me}' --exact {TEST} --quiet --test-threads=1 >&2\n");
    fs::write(&program, script).unwrap();
    fs::set_permissions(&program, fs::Permissions::from_mode(0o755)).unwrap();
    let meta = fs::metadata(&builder).unwrap();
    let mtime = meta.modified().unwrap().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos();
    let stamp = format!("dev {} {} {mtime}", env!("CARGO_PKG_VERSION"), meta.len());
    let mut effective = play::Profile::read(&profile).unwrap().unwrap();
    effective.upscalers = vec![Upscaler::Xess];
    let mut built = Record::new("test", &GameSource::from_path(&game).unwrap(), &[Upscaler::Xess]);
    built.stamp = Some(play::stamp(&profile, &effective, &stamp));
    built.write(&build).unwrap();

    let starts = home.join("starts.txt");
    let mut cmd = Command::new(&builder);
    cmd.args(["play", "--output", "json", "--profile"]).arg(&profile);
    for set in sets {
        cmd.args(["--set", set]);
    }
    match inherited {
        Some(value) => cmd.env(play::SET_VAR, value),
        None => cmd.env_remove(play::SET_VAR),
    };
    let out = cmd
        // The stand-in games must not inhibit the developer's screen saver or register with GameMode.
        .env("DBUS_SESSION_BUS_ADDRESS", "unix:path=/dev/null")
        .env("LONGSHOT_LAUNCHER_HOME", &home)
        .env("LONGSHOT_CACHE", home.join("cache"))
        .env("HOS_HEADLESS", "1")
        .env_remove("HOS_SANDBOX")
        .env_remove("HOS_ENV_FILE")
        .env(STARTS_VAR, &starts)
        .env(STAMP_VAR, &stamp)
        .output()
        .unwrap();
    assert_eq!(out.status.code(), Some(0), "the game's own status: {out:?}");
    let starts: Vec<String> = fs::read_to_string(&starts).unwrap().lines().map(str::to_owned).collect();
    fs::remove_dir_all(&home).unwrap();
    starts
}

/// The game: its `LONGSHOT_SET` written down; at its first start, `hello` and `restart` over its channel to the builder,
/// then a normal exit, so the builder starts it again; at the next, a normal exit.
#[allow(unsafe_code)]
fn stand_in_game(starts: &Path) {
    let first = !starts.exists();
    let set = std::env::var_os(play::SET_VAR).map_or_else(|| "<none>".into(), |v| v.to_string_lossy().into_owned());
    let mut file = fs::OpenOptions::new().create(true).append(true).open(starts).unwrap();
    writeln!(file, "{set}").unwrap();
    if !first {
        return;
    }
    let fd: std::os::fd::RawFd = std::env::var(build_core::channel::ENV).unwrap().parse().unwrap();
    // SAFETY: the channel's socket, inherited for this process alone (build_core::channel::ChildEnd::prepare), owned
    // by nothing else here.
    let mut channel = unsafe { <fs::File as std::os::fd::FromRawFd>::from_raw_fd(fd) };
    let stamp = std::env::var(STAMP_VAR).unwrap();
    let hello = json!({"id":1,"op":"hello","v":build_core::channel::VERSION,"stamp":stamp});
    assert_eq!(ask(&mut channel, &hello)["ok"], true, "hello");
    assert_eq!(ask(&mut channel, &json!({"id":2,"op":"restart","args":{}}))["ok"], true, "restart");
}

/// `request` sent as one frame (a datagram of the socket), and its answer: the builder's reply with its id, the events
/// before it passed over.
fn ask(channel: &mut fs::File, request: &Value) -> Value {
    use build_core::frame;
    let payload = request.to_string().into_bytes();
    let mut message = frame::BUILDER_JSON.to_le_bytes().to_vec();
    message.extend(0u16.to_le_bytes());
    message.extend(u32::try_from(payload.len()).unwrap().to_le_bytes());
    message.extend(payload);
    assert_eq!(channel.write(&message).unwrap(), message.len());
    let mut buf = vec![0; frame::RECV_CAP];
    loop {
        let n = channel.read(&mut buf).unwrap();
        assert!(n >= frame::HEADER, "the channel closed");
        // (a message in more than one frame is an event, never these short replies: passed over)
        if u16::from_le_bytes([buf[2], buf[3]]) & frame::MORE != 0 {
            continue;
        }
        let reply: Value = serde_json::from_slice(&buf[frame::HEADER..n]).unwrap();
        if reply["id"] == request["id"] {
            return reply;
        }
    }
}
