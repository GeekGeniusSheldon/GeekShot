use super::testing::{all_ops, linked, pair, wait};
use super::*;

#[test]
fn requests_are_matched_to_their_answers_by_id_and_events_are_kept() {
    let (link, mut b) = linked(&all_ops());
    let search = link.request("search", json!({"text": "grass"})).unwrap();
    let installed = link.request("installed", json!({})).unwrap();
    assert_ne!(search, installed);
    let (s, i) = (b.next(), b.next());
    assert_eq!(s, json!({"id": search, "op": "search", "args": {"text": "grass"}}));
    assert_eq!(i["op"], "installed");
    // (answered out of order, with a progress and the builder's events between)
    b.say(&json!({"event": "progress", "id": search, "fraction": 0.5, "text": "the repo"}));
    assert_eq!(wait(|| link.progress(search)), ("the repo".to_owned(), 0.5));
    b.say(&json!({"id": installed, "ok": true, "result": []}));
    b.say(&json!({"event": "done", "id": search}));
    b.say(&json!({"event": "profile_changed", "code_changed": true}));
    b.say(&json!({"id": search, "ok": false, "code": "network", "text": "the repo did not answer"}));
    b.say(&json!({"id": 999, "ok": true, "result": "nobody asked"}));
    let mut got = Vec::new();
    wait(|| {
        got.extend(link.take_answers());
        (got.len() >= 2).then_some(())
    });
    assert_eq!(got[0], Answer { id: installed, op: "installed".into(), result: Ok(json!([])) });
    assert_eq!(got[1].id, search);
    assert_eq!(got[1].result, Err(Refusal { code: "network".into(), text: "the repo did not answer".into() }));
    assert_eq!(link.take_profile_changed(), Some(true), "code_changed kept");
    assert_eq!(link.take_profile_changed(), None);
    assert!(!link.pending(search) && link.progress(search).is_none());
}

#[test]
fn an_install_is_only_of_a_release_the_builder_listed() {
    let (link, mut b) = linked(&all_ops());
    let release = json!({"id": "owner.grass", "source": "https://example.invalid/longshot-repo.json",
                         "version": "1.2.0", "sha256": "ab".repeat(32)});
    let refused = link.request("install", release.clone()).unwrap_err();
    assert_eq!(refused.code, "refused", "not listed yet: {refused}");

    let s = link.request("search", json!({})).unwrap();
    b.next();
    b.say(&json!({"id": s, "ok": true, "result": {"total": 1, "page": 0, "mods": [
        {"id": "owner.grass", "name": "Grass", "source": "https://example.invalid/longshot-repo.json",
         "latest": {"version": "1.2.0", "api": 55, "sha256": "ab".repeat(32)}}]}}));
    wait(|| (!link.take_answers().is_empty()).then_some(()));
    let id = link.request("install", release.clone()).expect("listed now");
    assert_eq!(b.next(), json!({"id": id, "op": "install", "args": release}));

    let mut other = release.clone();
    other["sha256"] = json!("cd".repeat(32));
    assert_eq!(link.request("install", other).unwrap_err().code, "refused", "another hash");
    let mut more = release;
    more["url"] = json!("https://elsewhere.invalid/x.lsmod");
    assert_eq!(link.request("update", more).unwrap_err().code, "refused", "a URL of the game's own");
}

#[test]
fn the_games_own_rules_refuse_before_anything_is_sent() {
    let none = HashSet::new();
    for (op, args) in [
        ("source_add", json!({"url": "https://example.invalid/r.json"})),
        ("store_gc", json!({})),
        ("import", json!({"path": "/x"})),
        ("remove", json!({"id": "a", "all_profiles": true})),
        ("set_mods", json!({"mods": [], "granted": ["unsafe"]})),
        ("search", json!({"source": "https://example.invalid/r.json"})),
        ("install", json!({"id": "a"})),
        ("search", json!([])),
    ] {
        let r = check(op, &args, &none).unwrap_err();
        assert_eq!(r.code, "refused", "{op} {args}");
    }
    assert!(check("set_mods", &json!({"mods": [{"id": "a", "on": false}]}), &none).is_ok());
    assert!(check("request_trust", &json!({"id": "a"}), &none).is_ok());
    assert!(check("search", &json!({"source": "Longshot's repo"}), &none).is_ok());
}

#[test]
fn a_refused_op_is_the_players_to_see_and_a_closed_channel_answers_what_waits() {
    let (link, mut b) = linked(&["hello", "set_mods", "remove"]);
    assert_eq!(link.request("search", json!({})).unwrap_err().code, "mod_tooling_missing");
    let r = link.request("remove", json!({"id": "owner.grass"})).unwrap();
    b.next();
    b.say(&json!({"id": r, "ok": false, "code": "refused", "text": "owner.grass is a system mod"}));
    let a = wait(|| link.take_answers().pop());
    assert_eq!(a.result.unwrap_err().text, "owner.grass is a system mod");
    let waiting = link.request("set_mods", json!({"mods": []})).unwrap();
    drop(b);
    let a = wait(|| link.take_answers().pop());
    assert_eq!((a.id, a.result.unwrap_err().code.as_str()), (waiting, "closed"));
    assert!(link.closed());
    assert_eq!(link.request("set_mods", json!({"mods": []})).unwrap_err().code, "closed");
}

#[test]
fn a_call_waits_for_its_own_answer() {
    let (link, mut b) = linked(&all_ops());
    let other = link.request("installed", json!({})).unwrap();
    let builder = std::thread::spawn(move || {
        b.next();
        let call = b.next();
        assert_eq!(call["op"], "restart_to_apply");
        b.say(&json!({"id": other, "ok": true, "result": []}));
        b.say(&json!({"id": call["id"], "ok": true, "result": {}}));
        b
    });
    assert_eq!(link.call("restart_to_apply", json!({})), Ok(json!({})));
    let _b = builder.join().unwrap();
    let left = link.take_answers();
    assert_eq!(left.iter().map(|a| a.id).collect::<Vec<_>>(), [other], "the page's answer is left for the page");
}

#[test]
fn a_builder_that_does_not_take_hello_is_no_channel() {
    let ((game_rd, game_wr), (builder_rd, mut builder_wr)) = pair();
    let t = std::thread::spawn(move || {
        frame::MessageReader::new(builder_rd, false).next_message().unwrap();
        let no = json!({"id": 1, "ok": false, "code": "refused", "text": "version 2"}).to_string();
        frame::write_message(&mut builder_wr, frame::BUILDER_JSON | frame::REPLY, no.as_bytes()).unwrap();
    });
    assert!(Link::connect(game_rd, game_wr).is_err());
    t.join().unwrap();
}

#[test]
fn a_broken_frame_closes_the_link() {
    let (link, mut b) = linked(&all_ops());
    let id = link.request("installed", json!({})).unwrap();
    b.next();
    // (a request where the builder's reply is wanted: the game's reader stops, and what waits is answered closed)
    let wrong = frame::put(frame::BUILDER_JSON, 0, b"{}").unwrap();
    std::io::Write::write_all(&mut b.to_game, &wrong).unwrap();
    wait(|| link.closed().then_some(()));
    let answers = link.take_answers();
    assert_eq!((answers[0].id, answers[0].result.clone().unwrap_err().code), (id, "closed".to_owned()));
}

#[test]
fn a_long_answer_comes_as_a_run_of_frames() {
    let (link, mut b) = linked(&all_ops());
    let id = link.request("installed", json!({})).unwrap();
    b.next();
    let big = "m".repeat(3 * frame::PAYLOAD_MAX);
    b.say(&json!({"id": id, "ok": true, "result": big}));
    let answer = wait(|| link.take_answers().pop());
    assert_eq!(answer.result, Ok(json!(big)));
}

#[test]
fn without_a_channel_the_mods_are_read_only() {
    assert!(link().is_none(), "the tests' host has no channel");
    assert_eq!(Refusal::read_only().code, "read_only");
}

#[cfg(unix)]
#[test]
fn the_settings_file_written_before_game_init_goes_through_the_builder() {
    use std::os::fd::IntoRawFd as _;
    // (in a process of its own: the run's channel it opens is the process's, which other tests look at)
    const ALONE: &str = "LONGSHOT_TEST_SETTINGS_WRITE_ALONE";
    if std::env::var_os(ALONE).is_none() {
        let name = "builder_link::tests::the_settings_file_written_before_game_init_goes_through_the_builder";
        let out = std::process::Command::new(std::env::current_exe().unwrap())
            .args(["--exact", name, "--test-threads=1"])
            .env(ALONE, "1")
            .output()
            .unwrap();
        let text = String::from_utf8_lossy(&out.stdout);
        assert!(out.status.success() && text.contains("1 passed"), "{text}{}", String::from_utf8_lossy(&out.stderr));
        return;
    }
    // (the run's channel not opened yet: the host's C opens the settings, and writes a settings.ini read once, before
    // game_init starts it; the confined game cannot write the profile's settings folder itself)
    let ((game_rd, game_wr), (builder_rd, builder_wr)) = pair();
    drop(game_wr);
    let fd = i64::from(game_rd.into_raw_fd());
    *super::testing::ENDS.lock().unwrap() = Some((fd, fd));
    let mut b =
        super::testing::FakeBuilder { from_game: frame::MessageReader::new(builder_rd, false), to_game: builder_wr };
    let builder = std::thread::spawn(move || {
        assert_eq!(b.next()["op"], "hello");
        b.say(&json!({"id": 1, "ok": true, "result": {"v": 1, "builder": "test", "ops": all_ops()}}));
        let w = b.next();
        b.say(&json!({"id": w["id"], "ok": true, "result": {}}));
        w
    });
    let profile = std::path::Path::new("/l87-no-such-profile");
    // SAFETY: this process runs this test alone.
    #[allow(unsafe_code)]
    unsafe {
        std::env::set_var("LONGSHOT_PROFILE", profile);
    }
    let file = profile.join("settings").join("settings.toml");
    let got = settings_write(&file, "vsync = 1\n");
    assert!(matches!(got, Some(Ok(()))), "written by the game itself, not the builder: {got:?}");
    let w = builder.join().unwrap();
    assert_eq!((w["op"].as_str(), w["args"]["text"].as_str()), (Some("settings_write"), Some("vsync = 1\n")));
}

/// The control bridge's hand-over end to end (dev.py ab's wait for ready=present): the real builder's channel
/// (build_driver::channel::serve over build_core::channel, as `longshot-builder game` and a play serve it) listening at
/// HOS_CONTROL, a real Unix client connecting there, this game's real receive path (PassReader, the channel's reader
/// thread, the control_client event) handing its socket to the bridge (the fake host's), which answers on it.
#[cfg(unix)]
#[test]
fn a_control_client_reaches_the_bridge_through_the_real_builder_channel() {
    use std::io::{BufRead as _, Write as _};
    use std::os::fd::{AsRawFd as _, FromRawFd as _};
    use std::os::unix::fs::PermissionsExt as _;
    let dir = std::env::temp_dir().join(format!("lsg-ctl-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(dir.join("profile")).unwrap();
    std::fs::set_permissions(&dir, std::fs::Permissions::from_mode(0o700)).unwrap();
    let sock = dir.join("control.sock");
    let (server, child) = build_core::channel::open().unwrap();
    let passed = build_core::channel::Passed::default();
    passed.out_fd.store(server.writer.as_raw_fd(), std::sync::atomic::Ordering::SeqCst);
    let cfg = build_driver::channel::Config {
        profile: dir.join("profile"),
        version: dir.clone(),
        cache: dir.join("cache"),
        output: build_driver::modhook::Output::Json,
        confirm: Arc::new(|_| false),
        builder: "test-builder".into(),
        game: None,
        restart: Arc::default(),
        passed: passed.clone(),
        control: Some(sock.clone()),
        any_stamp: true,
    };
    let reader = build_core::channel::PassReader::new(server.reader, passed);
    let writer = server.writer;
    std::thread::spawn(move || {
        let stop = std::sync::atomic::AtomicBool::new(false);
        build_driver::channel::serve(cfg, reader, writer, &stop)
    });
    let (r, w) = child.into_files().unwrap();
    // (the game's end as start() reads it: the fds beside the frames kept)
    let link = Link::connect(PassReader(r), w).expect("hello answered");
    assert!(link.serves("settings_write"));
    // (the builder listens from the hello: a client of this user's connects and asks)
    let client = wait(|| std::os::unix::net::UnixStream::connect(&sock).ok());
    (&client).write_all(b"{\"id\":1,\"cmd\":\"status\"}\n").unwrap();
    // (the bridge: the socket the game was handed, answered)
    let fd = wait(|| host_sys::builder::fake_adopted().pop());
    // SAFETY: the fake host's, handed to it alone.
    #[allow(unsafe_code)]
    let bridge = unsafe { std::os::unix::net::UnixStream::from_raw_fd(fd as i32) };
    bridge.set_nonblocking(false).unwrap();
    let mut line = String::new();
    std::io::BufReader::new(&bridge).read_line(&mut line).unwrap();
    assert_eq!(line, "{\"id\":1,\"cmd\":\"status\"}\n", "the client's first bytes reach the bridge");
    (&bridge).write_all(b"{\"id\":1,\"ok\":true}\n").unwrap();
    let mut answer = String::new();
    client.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
    std::io::BufReader::new(&client).read_line(&mut answer).unwrap();
    assert_eq!(answer, "{\"id\":1,\"ok\":true}\n");
    drop(link);
    let _ = std::fs::remove_dir_all(&dir);
}
