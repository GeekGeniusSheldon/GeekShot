//! After a run, with no game and no window: the records the builder writes (a crash it read from the game's crash
//! block, an unclean end), the window's pages through a stand-in, Report automatically's post through a stand-in for curl, `send=1`,
//! and a record nobody showed at the next start (as tests/test_crash_dialog.py ran the C helper).

#![allow(missing_docs)]

use build_core::crash_block::{End, Head, SIZE, Seen, Source, parse_maps};
use crash::flow::{self, Choice, Desk, Page, Pages};
use crash::{Exit, Paths, Run, Verdict, names, store};
use std::cell::RefCell;
use std::path::{Path, PathBuf};
use std::rc::Rc;

const RUN: &str = "0123456789abcdef0123456789abcdef";

fn folder(name: &str) -> PathBuf {
    let d = Path::new(env!("CARGO_TARGET_TMPDIR")).join("crash-after-run").join(name);
    let _ = std::fs::remove_dir_all(&d);
    std::fs::create_dir_all(d.join("bug-reports/pending")).unwrap();
    std::fs::create_dir_all(d.join("logs")).unwrap();
    d
}

fn log(game: &Path, extra: &[&str]) {
    let mut lines = vec![
        "[hos host] longshot v3.1.0 (source 1234abcd)".to_string(),
        format!("[hos host] run_id: {RUN}"),
        "[hos host] report: os TestOS".into(),
        "[hos host] report: cpu TestCPU (8 threads), 16 GB".into(),
        "[hos Main] map: Kokiri Forest".into(),
    ];
    lines.extend(extra.iter().map(|s| s.to_string()));
    std::fs::write(game.join("logs/longshot_log.txt"), lines.join("\n") + "\n").unwrap();
}

fn crash_record(game: &Path, pid: u32, started: i64) -> String {
    let name = format!("crash-{}.txt", names::utc(started + 5));
    let text = format!(
        "Longshot crash record 1\nversion: v3.1.0\nrun_id: {RUN}\nwhen: {}\nuptime_s: 5\nreason: unhandled exception\n\
         module_offset: longshot-game+0x10\npid: {pid}\nstarted: {}\nexception: 0xc0000005\nrecord_complete: yes\n",
        names::utc(started + 5),
        names::utc(started)
    );
    std::fs::write(game.join("bug-reports/pending").join(&name), text).unwrap();
    name
}

/// A crash as the builder read it while the game waited: an unhandled exception in longshot-game+0x10.
fn crashed(started: i64) -> End {
    let mut b = vec![0u8; SIZE];
    b[..8].copy_from_slice(b"LSCRASH1");
    b[16] = 2; // (claimed: whole)
    b[24] = 1; // (unhandled exception)
    b[28..32].copy_from_slice(&0xc000_0005u32.to_le_bytes());
    b[48..56].copy_from_slice(&0x1010u64.to_le_bytes());
    b[352..384].copy_from_slice(RUN.as_bytes());
    b[392..398].copy_from_slice(b"v3.1.0");
    let seen = Seen {
        maps: parse_maps("1000-2000 r-xp 00000000 08:01 1 /opt/longshot/longshot-game\n"),
        block: b.clone(),
        source: Source::Process,
        when: started + 5,
        ..Seen::default()
    };
    End { head: Head::parse(&b), seen: Some(seen) }
}

/// A run whose block was mapped and left: no clean end (`quit`: the player had asked to quit).
fn left(quit: bool) -> End {
    End {
        head: Head { mapped: true, quit, run_id: RUN.into(), version: "v3.1.0".into(), ..Head::default() },
        seen: None,
    }
}

/// A clean end.
fn clean() -> End {
    End { head: Head { mapped: true, ended: true, run_id: RUN.into(), ..Head::default() }, seen: None }
}

/// Presses the buttons named, in turn (None: closes the window); records each page's title.
struct Script {
    press: Vec<Option<&'static str>>,
    seen: Rc<RefCell<Vec<String>>>,
}

impl Pages for Script {
    fn page(&mut self, p: &Page) -> Option<usize> {
        self.seen.borrow_mut().push(format!("{}|{}", p.title, p.buttons.join(",")));
        let want = if self.press.is_empty() { None } else { self.press.remove(0) }?;
        Some(p.buttons.iter().position(|b| *b == want).unwrap_or_else(|| panic!("no {want} in {:?}", p.buttons)))
    }
}

fn desk(posted: Rc<RefCell<Vec<String>>>, status: u16) -> Desk {
    Desk {
        clipboard: Box::new(|_| names::Copied::Kept),
        open: Box::new(|_| true),
        post: Box::new(move |p, a| {
            posted.borrow_mut().push(format!("{a}\n{}", std::fs::read_to_string(p).unwrap()));
            (status, "{}".into())
        }),
    }
}

#[test]
fn a_crash_is_shown_reported_and_sent_once() {
    let game = folder("crash");
    let pid = 4242;
    let started = store::now() - 60;
    log(
        &game,
        &[
            "[hos Main] CRASH: exception 0xc0000005 (read 0x8) at /home/someone/longshot-game+0x10",
            "[hos Main] CRASH:   x0 0000000000000001",
        ],
    );
    std::fs::write(
        game.join("longshot_version.txt"),
        "source=1234abcd\ncrash_reports=https://d.example/telemetry/crash\n",
    )
    .unwrap();
    let paths = Paths::of_game(&game);
    let s = crash::after_run(
        &paths,
        &Run { pid, started, exit: Exit { code: Some(139) }, oom: false, end: crashed(started) },
    )
    .expect("a crash");
    let name = s.record_name.clone().expect("the builder's record");
    assert!(name.starts_with("crash-"));
    assert_eq!(s.verdict, Verdict::Crash);
    let text = s.record.as_deref().unwrap();
    assert!(text.contains("module_offset: longshot-game+0x10") && text.contains("stack_source: read by the builder"));
    assert!(s.send_offered());
    let (json, shown) = s.build_report().unwrap();
    assert!(
        json.contains("\"client\": \"Longshot\"")
            && json.contains("\"release\": true")
            && json.contains("at longshot-game+0x10")
    );
    assert!(!json.contains("x0 0000") && !json.contains("someone"), "no memory rows, no home: {json}");
    assert!(shown.contains("Map: Kokiri Forest"));
    let seen = Rc::new(RefCell::new(Vec::new()));
    let posted = Rc::new(RefCell::new(Vec::new()));
    let mut ui = Script {
        press: vec![Some("Report automatically"), Some("Send"), Some("Done"), Some("Close")],
        seen: seen.clone(),
    };
    assert_eq!(flow::show(&s, &mut ui, &mut desk(posted.clone(), 201)), Choice::Sent);
    assert_eq!(posted.borrow().len(), 1);
    assert!(posted.borrow()[0].starts_with("https://d.example/telemetry/crash\n{"));
    assert!(store::sent_already(&paths, &name), "its answer kept");
    assert!(
        seen.borrow()[3].starts_with("Longshot closed unexpectedly|Report manually"),
        "not offered again: {:?}",
        seen.borrow()
    );
    crash::mark_shown(&s);
    assert!(crash::at_start(&paths).is_none(), "shown: not again at the next start");
}

#[test]
fn the_report_keeps_drained_lines_in_its_bounded_lead_up() {
    const NEXT_RUN: &str = "fedcba9876543210fedcba9876543210";
    let game = folder("crash-drained-context");
    let next_run_line = format!("[hos host] run_id: {NEXT_RUN}");
    let mut lines = vec!["[hos Main] old context"; store::TAIL_LINES - 1];
    lines.extend([
        "[hos Main] last written before the crash",
        "[hos Main] CRASH: exception 0xc0000005 (read 0x8) at longshot-game+0x10",
        "[hos Main] CRASH: host backtrace: longshot-game+0x10",
        "[longshot pre-crash] [hos audio] queued diagnostic",
        "[longshot pre-crash] continued diagnostic",
        "[longshot pre-crash] [hos Main] CRASH: [x19+0x10] 00 11 22",
        "[hos Main] CRASH: [x19+0x10] 00 11 22",
        "[hos Main] logged after the crash",
        "[hos host] longshot v3.1.0 (source 1234abcd)",
        &next_run_line,
        "[hos Main] CRASH: exception 0xc0000005 (read 0x8) at longshot-game+0x20",
        "[longshot pre-crash] [hos Main] another run's diagnostic",
    ]);
    log(&game, &lines);
    let paths = Paths::of_game(&game);
    let started = store::now() - 60;
    let shown = crash::after_run(
        &paths,
        &Run { pid: 4243, started, exit: Exit { code: Some(139) }, oom: false, end: crashed(started) },
    )
    .expect("a crash");
    let (crash, tail) = shown.log.crash_lines().unwrap();
    assert_eq!(crash.len(), 2);
    assert_eq!(tail.len(), store::TAIL_LINES);
    assert_eq!(
        tail[tail.len() - 3..],
        ["[hos Main] last written before the crash", "[hos audio] queued diagnostic", "continued diagnostic"],
    );
    let (json, _) = shown.build_report().unwrap();
    let (_, log_tail) = json.split_once("\"log_tail\":").unwrap();
    assert!(log_tail.contains("[hos audio] queued diagnostic"));
    assert!(!log_tail.contains("logged after the crash") && !log_tail.contains("[longshot pre-crash]"));
    assert!(!log_tail.contains("another run's diagnostic") && !log_tail.contains("[x19+0x10]"));

    let next = store::RunLog::find(paths.log.as_deref(), Some(NEXT_RUN), &shown.who);
    let (crash, tail) = next.crash_lines().unwrap();
    assert_eq!(crash.len(), 1);
    assert!(crash[0].ends_with("longshot-game+0x20"));
    assert_eq!(tail.len(), 3);
    assert_eq!(tail[2], "[hos Main] another run's diagnostic");
}

#[test]
fn send_1_sends_with_no_window() {
    let game = folder("send1");
    let started = store::now() - 60;
    log(&game, &["[hos Main] CRASH: exception 0xc0000005 (read 0x8) at longshot-game+0x10"]);
    std::fs::write(game.join("longshot_version.txt"), "crash_reports=https://d.example/c\n").unwrap();
    std::fs::write(game.join("longshot_crash.ini"), "send=1\n").unwrap();
    let paths = Paths::of_game(&game);
    let s =
        crash::after_run(&paths, &Run { pid: 7, started, exit: Exit::default(), oom: false, end: crashed(started) })
            .unwrap();
    let name = s.record_name.clone().unwrap();
    let posted = Rc::new(RefCell::new(Vec::new()));
    let mut ui = Script { press: vec![], seen: Rc::new(RefCell::new(Vec::new())) };
    assert_eq!(flow::show(&s, &mut ui, &mut desk(posted.clone(), 201)), Choice::Sent);
    assert!(ui.seen.borrow().is_empty(), "no window");
    assert!(game.join("bug-reports/sent").join(name.replace(".txt", ".json")).is_file(), "a copy of what went");
    assert!(
        std::fs::read_to_string(game.join("logs/longshot_log.txt"))
            .unwrap()
            .contains("sent on its own (longshot_crash.ini): Sent.")
    );
    // (a report that can't be sent shows the window after all)
    let game = folder("send1-fails");
    log(&game, &["[hos Main] CRASH: exception 0xc0000005 (read 0x8) at longshot-game+0x10"]);
    std::fs::write(game.join("longshot_version.txt"), "crash_reports=https://d.example/c\n").unwrap();
    std::fs::write(game.join("longshot_crash.ini"), "send=1\n").unwrap();
    let s = crash::after_run(
        &Paths::of_game(&game),
        &Run { pid: 7, started, exit: Exit::default(), oom: false, end: crashed(started) },
    )
    .unwrap();
    let mut ui = Script { press: vec![None], seen: Rc::new(RefCell::new(Vec::new())) };
    flow::show(&s, &mut ui, &mut desk(Rc::new(RefCell::new(Vec::new())), 0));
    assert_eq!(ui.seen.borrow().len(), 1, "the window");
}

#[test]
fn a_run_with_no_clean_end_is_an_unclean_end_and_a_quit_is_none() {
    let game = folder("marker");
    let started = store::now() - 60;
    log(&game, &[]);
    let paths = Paths::of_game(&game);
    let s = crash::after_run(&paths, &Run { pid: 99, started, exit: Exit { code: None }, oom: true, end: left(false) })
        .expect("an unclean end");
    assert_eq!((s.verdict, s.cause), (Verdict::Unclean, crash::Cause::Memory));
    let text = s.record.as_deref().unwrap();
    assert!(
        text.starts_with("Longshot unclean record 1\n")
            && text.contains("oom_kill: yes")
            && text.contains(&format!("run_id: {RUN}"))
    );
    // (killed before the game set its block up: still an unclean end, said so)
    let s = crash::after_run(
        &paths,
        &Run { pid: 100, started, exit: Exit { code: None }, oom: false, end: End::default() },
    )
    .expect("an unclean end");
    assert!(s.record.as_deref().unwrap().contains("crash_handler: not observed (the game ended before it was set up)"));
    assert!(!s.is_crash_record() && !s.send_offered(), "an unclean end has no crash to send");

    let game = folder("quit");
    log(&game, &[]);
    let paths = Paths::of_game(&game);
    assert!(
        crash::after_run(&paths, &Run { pid: 98, started, exit: Exit { code: Some(1) }, oom: false, end: left(true) })
            .is_none(),
        "a quit is no crash"
    );
    let ledger = std::fs::read_to_string(paths.ledger()).unwrap();
    assert!(ledger.starts_with("unclean-"), "said nothing: listed as shown");
}

#[test]
fn a_normal_exit_says_nothing() {
    let game = folder("quiet");
    let started = store::now() - 60;
    let paths = Paths::of_game(&game);
    assert!(
        crash::after_run(&paths, &Run { pid: 11, started, exit: Exit { code: Some(0) }, oom: false, end: left(false) })
            .is_none()
    );
    assert!(
        crash::after_run(&paths, &Run { pid: 12, started, exit: Exit { code: Some(1) }, oom: false, end: clean() })
            .is_none(),
        "a clean end with a code is no crash"
    );
    assert!(store::run_record(&paths, 12, started).is_none(), "and no record of it");
    // (a start that failed and ended cleanly: no record, its log says why)
    std::fs::write(
        game.join("logs/longshot_log.txt"),
        format!("[hos host] longshot v3.1.0\n[hos host] run_id: {RUN}\ncannot open /g/image.bin\n"),
    )
    .unwrap();
    let s = crash::after_run(&paths, &Run { pid: 13, started, exit: Exit { code: Some(1) }, oom: false, end: clean() })
        .unwrap();
    assert_eq!((s.verdict, s.cause), (Verdict::Start, crash::Cause::Files));
}

#[test]
fn a_crash_nobody_showed_is_shown_at_the_next_start() {
    let game = folder("at-start");
    let paths = Paths::of_game(&game);
    log(&game, &["[hos Main] CRASH: exception 0xc0000005 (read 0x8) at longshot-game+0x10"]);
    let old = crash_record(&game, 5, store::now() - 7200);
    assert!(crash::at_start(&paths).is_none(), "the first start with a ledger: what was pending is not news");
    assert!(store::ledger_add(&paths, None, false));
    let _ = std::fs::remove_file(paths.pending().join(&old));
    let name = crash_record(&game, 6, store::now() - 60);
    let s = crash::at_start(&paths).expect("shown at the next start");
    assert_eq!(s.record_name.as_deref(), Some(name.as_str()));
    assert!(s.text().contains(&name));
    crash::mark_shown(&s);
    assert!(crash::at_start(&paths).is_none());
}

#[test]
fn report_manually_saves_and_says_so() {
    let game = folder("manual");
    let started = store::now() - 60;
    log(&game, &["[hos Main] CRASH: exception 0xc0000005 (read 0x8) at longshot-game+0x10"]);
    // (the game folder's settings file, as the builder chooses it without a profile: build_core::settings_folder)
    std::fs::create_dir_all(game.join("settings")).unwrap();
    std::fs::write(
        game.join("settings/settings.toml"),
        "# a comment\n[\"system/graphics\"]\nultrawide = 1\n\n[lines]\nkey_a = 30\nmicrophone_device = \"My Mic\"\n",
    )
    .unwrap();
    std::fs::write(game.join("longshot_defaults.ini"), "ultrawide=0\n").unwrap();
    let paths = Paths::of_game(&game);
    let s =
        crash::after_run(&paths, &Run { pid: 8, started, exit: Exit::default(), oom: false, end: crashed(started) })
            .unwrap();
    let seen = Rc::new(RefCell::new(Vec::new()));
    let mut ui = Script { press: vec![Some("Report manually"), Some("Done")], seen: seen.clone() };
    assert_eq!(flow::show(&s, &mut ui, &mut desk(Rc::new(RefCell::new(Vec::new())), 0)), Choice::Reported);
    let saved: Vec<String> = store::names(&paths.pending()).into_iter().filter(|n| n.starts_with("report-")).collect();
    assert_eq!(saved.len(), 1);
    let text = std::fs::read_to_string(paths.pending().join(&saved[0])).unwrap();
    assert!(
        text.contains("Version: v3.1.0")
            && text.contains("ultrawide=1")
            && !text.contains("key_a")
            && !text.contains("My Mic")
    );
    assert!(seen.borrow()[1].starts_with("Longshot: report ready|Open the report,Done"));
    let diag = Rc::new(RefCell::new(Vec::new()));
    let mut ui = Script { press: vec![Some("Save diagnostics"), Some("Done"), None], seen: diag };
    flow::show(&s, &mut ui, &mut desk(Rc::new(RefCell::new(Vec::new())), 0));
    assert!(store::names(&paths.reports).iter().any(|n| n.starts_with("diagnostics-") && n.ends_with(".zip")));
}

#[test]
fn the_builders_record_names_its_dump_and_old_records_go() {
    let game = folder("by-builder");
    let started = store::now() - 60;
    log(&game, &[]);
    let local = game.join("bug-reports/local-only");
    std::fs::create_dir_all(&local).unwrap();
    std::fs::write(local.join("97.dmp"), "MDMP").unwrap();
    std::fs::write(local.join("97.outcome.txt"), "written locally\n").unwrap();
    let pending = game.join("bug-reports/pending");
    for k in 0..20 {
        std::fs::write(pending.join(format!("unclean-2000010{}T0000{k:02}Z.txt", k % 9 + 1)), "old\n").unwrap();
    }
    let paths = Paths::of_game(&game);
    let s = crash::after_run(
        &paths,
        &Run { pid: 97, started, exit: Exit { code: None }, oom: false, end: crashed(started) },
    )
    .unwrap();
    let name = s.record_name.unwrap();
    let stem = name.strip_suffix(".txt").unwrap();
    assert!(local.join(format!("{stem}.dmp")).exists() && local.join(format!("{stem}.outcome.txt")).exists());
    assert!(!local.join("97.dmp").exists());
    let kept: Vec<String> = store::names(&pending).into_iter().filter(|n| names::record_name(n).is_some()).collect();
    assert_eq!(kept.len(), store::PENDING_KEEP, "the newest 15 kept");
    assert!(kept.contains(&name));
}

/// A log of a run that had not loaded a map yet: a crash in it is "during the start".
fn start_log(game: &Path) {
    let lines = [
        "[hos host] longshot v3.1.0 (source 1234abcd)".to_string(),
        format!("[hos host] run_id: {RUN}"),
        "[hos host] report: os TestOS".into(),
        "[hos host] report: cpu TestCPU (8 threads), 16 GB".into(),
    ];
    std::fs::write(game.join("logs/longshot_log.txt"), lines.join("\n") + "\n").unwrap();
}

const SETTINGS_8X: &str = "[\"system/graphics\"]\nvsync = \"on\"\nframe_generation = \"fixed\"\nframe_generation_multiplier = 8\n\
                           sharpness = 40\n[lines]\npad_a = \"1,2\"\n";
const SETTINGS_KEPT: &str = "[\"system/graphics\"]\nvsync = \"on\"\nsharpness = 40\n[lines]\npad_a = \"1,2\"\n";

/// A game folder whose profile settings file holds `settings`, and its paths.
fn with_settings(name: &str, settings: &str) -> (Paths, PathBuf) {
    let game = folder(name);
    let file = game.join("profile/settings/settings.toml");
    std::fs::create_dir_all(file.parent().unwrap()).unwrap();
    std::fs::write(&file, settings).unwrap();
    let mut paths = Paths::of_game(&game);
    paths.options = Some(file.clone());
    (paths, file)
}

/// A stand-in window that keeps each page's text and closes.
struct Texts(Rc<RefCell<Vec<String>>>);

impl Pages for Texts {
    fn page(&mut self, p: &Page) -> Option<usize> {
        self.0.borrow_mut().push(p.text.to_string());
        None
    }
}

#[test]
fn a_crash_at_the_start_with_fast_frame_generation_turns_it_off_for_the_next_start() {
    let started = store::now() - 60;
    let (paths, file) = with_settings("fg-crash", SETTINGS_8X);
    start_log(&paths.game);
    let s = crash::after_run(
        &paths,
        &Run { pid: 21, started, exit: Exit { code: None }, oom: false, end: crashed(started) },
    )
    .expect("a crash");
    assert_eq!(s.verdict, Verdict::Crash);
    assert_eq!(
        std::fs::read_to_string(&file).unwrap(),
        SETTINGS_KEPT,
        "frame generation Off, 2x: no lines; the rest kept"
    );
    assert!(s.text().contains("Frame generation is turned off"), "the player is told: {}", s.text());
    let shown = Rc::new(RefCell::new(Vec::new()));
    flow::show(&s, &mut Texts(shown.clone()), &mut desk(Rc::default(), 200));
    assert!(shown.borrow()[0].contains("Frame generation is turned off"), "in the window too: {}", shown.borrow()[0]);

    // (an end with no crash handler, the game killed during the start: the same)
    let (paths, file) = with_settings("fg-unclean", SETTINGS_8X);
    start_log(&paths.game);
    let s =
        crash::after_run(&paths, &Run { pid: 22, started, exit: Exit { code: None }, oom: false, end: left(false) })
            .expect("an unclean end");
    assert_eq!(s.verdict, Verdict::Unclean);
    assert_eq!(std::fs::read_to_string(&file).unwrap(), SETTINGS_KEPT);

    // (the next start crashes again, with it already off: nothing more is changed or said)
    let s = crash::after_run(
        &paths,
        &Run { pid: 23, started, exit: Exit { code: None }, oom: false, end: crashed(started) },
    )
    .expect("a crash");
    assert_eq!(std::fs::read_to_string(&file).unwrap(), SETTINGS_KEPT);
    assert!(!s.text().contains("turned off"), "{}", s.text());
}

#[test]
fn frame_generation_stays_where_it_cannot_be_the_cause() {
    let started = store::now() - 60;
    // (a crash while the player played: the game ran with it)
    let (paths, file) = with_settings("fg-play", SETTINGS_8X);
    log(&paths.game, &[]);
    crash::after_run(&paths, &Run { pid: 31, started, exit: Exit { code: None }, oom: false, end: crashed(started) })
        .expect("a crash");
    assert_eq!(std::fs::read_to_string(&file).unwrap(), SETTINGS_8X);

    // (2x, Auto, and Fixed with no multiplier line (2x): no more than the game can do on any card)
    for (name, settings) in [
        ("fg-2x", "[\"system/graphics\"]\nframe_generation = \"fixed\"\nframe_generation_multiplier = 2\n"),
        ("fg-default-2x", "[\"system/graphics\"]\nframe_generation = \"fixed\"\n"),
        ("fg-auto", "[\"system/graphics\"]\nframe_generation = \"auto\"\n"),
    ] {
        let (paths, file) = with_settings(name, settings);
        start_log(&paths.game);
        crash::after_run(
            &paths,
            &Run { pid: 32, started, exit: Exit { code: None }, oom: false, end: crashed(started) },
        )
        .expect("a crash");
        assert_eq!(std::fs::read_to_string(&file).unwrap(), settings, "{name}");
    }

    // (out of memory, a quit and a normal exit are not frame generation's doing)
    let (paths, file) = with_settings("fg-oom", SETTINGS_8X);
    start_log(&paths.game);
    crash::after_run(&paths, &Run { pid: 33, started, exit: Exit { code: None }, oom: true, end: left(false) });
    assert_eq!(std::fs::read_to_string(&file).unwrap(), SETTINGS_8X, "out of memory");
    crash::after_run(&paths, &Run { pid: 34, started, exit: Exit { code: Some(1) }, oom: false, end: left(true) });
    assert_eq!(std::fs::read_to_string(&file).unwrap(), SETTINGS_8X, "a quit");
    crash::after_run(&paths, &Run { pid: 35, started, exit: Exit { code: Some(0) }, oom: false, end: clean() });
    assert_eq!(std::fs::read_to_string(&file).unwrap(), SETTINGS_8X, "a normal exit");
}

/// A crash (the builder read it) during the start, over `settings`, with the log's extra lines: the file after, and what
/// was shown.
fn crash_at_start(name: &str, settings: &str, extra: &[&str], end: End) -> (String, Option<crash::Shown>, Paths) {
    let started = store::now() - 60;
    let (paths, file) = with_settings(name, settings);
    start_log(&paths.game);
    let log = paths.game.join("logs/longshot_log.txt");
    let mut text = std::fs::read_to_string(&log).unwrap();
    for line in extra {
        text.push_str(line);
        text.push('\n');
    }
    std::fs::write(&log, text).unwrap();
    let s = crash::after_run(&paths, &Run { pid: 41, started, exit: Exit { code: None }, oom: false, end });
    (std::fs::read_to_string(&file).unwrap(), s, paths)
}

#[test]
fn what_the_run_did_not_get_from_the_file_or_could_not_cause_is_kept() {
    let now = store::now() - 60;
    for (name, line) in [
        ("fg-windows-memory", "[hos host] mem: Windows is out of memory"),
        ("fg-commit", "[hos host] mem: commit of 64 MB failed (error 1455)"),
        (
            "fg-set",
            "[hos host] game: settings this run from --set, --settings or LONGSHOT_SET, not saved: vsync, frame_generation",
        ),
        ("fg-switch", "[hos host] vk: switches set (1): RX_VK_FRAMEGEN=0 (player)"),
    ] {
        let (after, ..) = crash_at_start(name, SETTINGS_8X, &[line], crashed(now));
        assert_eq!(after, SETTINGS_8X, "{name}");
    }
    // (the player was quitting when it faulted)
    let mut end = crashed(now);
    end.head.quit = true;
    let (after, ..) = crash_at_start("fg-quit-crash", SETTINGS_8X, &[], end);
    assert_eq!(after, SETTINGS_8X, "a crash while quitting");
}

#[test]
fn the_file_is_read_as_the_game_reads_it_and_never_cut_short() {
    let now = store::now() - 60;
    let other = "[\"system/gameplay\"]\nframe_generation = 'fixed'\nframe_generation_multiplier = 0x8\n";
    let (after, ..) = crash_at_start("fg-forms", other, &[], crashed(now));
    assert_eq!(after, "[\"system/gameplay\"]\n");
    let long = "# a long comment line of a large settings file\n".repeat(100_000);
    let (after, ..) = crash_at_start("fg-large", &format!("{SETTINGS_8X}{long}"), &[], crashed(now));
    assert!(after == format!("{SETTINGS_KEPT}{long}"), "{} bytes left", after.len());
}

#[test]
fn a_crash_while_the_shaders_are_prepared_is_before_any_map_too() {
    let line = "[hos host] vk: start-up: shaders from the game's own files";
    let (after, ..) = crash_at_start("fg-preparing", SETTINGS_8X, &[line], crashed(store::now() - 60));
    assert_eq!(after, SETTINGS_KEPT);
}

#[test]
fn the_reports_keep_the_settings_the_run_had() {
    let line = "[hos Main] CRASH: exception 0xc0000005 (read 0x8) at longshot-game+0x10";
    let (after, s, _) = crash_at_start("fg-report", SETTINGS_8X, &[line], crashed(store::now() - 60));
    assert_eq!(after, SETTINGS_KEPT);
    let (json, _) = s.unwrap().build_report().unwrap();
    assert!(json.contains("frame_generation_multiplier=8"), "{json}");
}

#[test]
fn it_is_recovered_when_the_record_cannot_be_written() {
    let started = store::now() - 60;
    let (paths, file) = with_settings("fg-no-record", SETTINGS_8X);
    start_log(&paths.game);
    std::fs::remove_dir_all(&paths.reports).unwrap();
    std::fs::write(&paths.reports, "a file where the folder goes").unwrap();
    let s = crash::after_run(
        &paths,
        &Run { pid: 51, started, exit: Exit { code: None }, oom: false, end: crashed(started) },
    );
    assert_eq!(std::fs::read_to_string(&file).unwrap(), SETTINGS_KEPT);
    assert!(s.expect("still said").text().contains("Frame generation is turned off"));
}

#[test]
fn what_was_turned_off_is_told_with_send_1_and_at_the_next_start() {
    let line = "[hos Main] CRASH: exception 0xc0000005 (read 0x8) at longshot-game+0x10";
    let (_, s, paths) = crash_at_start("fg-notice", SETTINGS_8X, &[line], crashed(store::now() - 60));
    let s = s.unwrap();
    // (not shown: the next start's builder tells it; an empty ledger, as a PC with earlier starts has one)
    std::fs::write(paths.ledger(), "").unwrap();
    let again = crash::at_start(&paths).expect("the record nobody showed");
    assert!(again.text().contains("Frame generation is turned off"), "{}", again.text());
    // (sent with no window: the notice is still a page)
    std::fs::write(paths.game.join("longshot_version.txt"), "crash_reports=https://d.example/c\n").unwrap();
    std::fs::write(paths.game.join("longshot_crash.ini"), "send=1\n").unwrap();
    let mut s = s;
    s.address = Some("https://d.example/c".into());
    let shown = Rc::new(RefCell::new(Vec::new()));
    let sent = flow::show(&s, &mut Texts(shown.clone()), &mut desk(Rc::default(), 201));
    assert_eq!(sent, Choice::Sent);
    assert!(shown.borrow()[0].starts_with("Frame generation is turned off"), "{:?}", shown.borrow());
}

#[test]
fn a_settings_file_that_may_still_be_written_is_left() {
    let started = store::now() - 60;
    let (mut paths, file) = with_settings("fg-unsettled", SETTINGS_8X);
    paths.keep_settings = true;
    start_log(&paths.game);
    crash::after_run(&paths, &Run { pid: 61, started, exit: Exit { code: None }, oom: false, end: crashed(started) })
        .expect("a crash");
    assert_eq!(std::fs::read_to_string(&file).unwrap(), SETTINGS_8X);
}

#[cfg(unix)]
#[test]
fn a_file_that_cannot_be_rewritten_is_said_with_what_to_do() {
    // (a settings file whose name is as long as a name may be (250 bytes; 255 is the most): the rewrite's temporary
    // name beside it, `<name>.<pid>-<n>.tmp`, is longer still, so writing it fails (ENAMETOOLONG) for any user, root
    // in the CI container included, where a read-only folder would not stop it)
    let started = store::now() - 60;
    let (mut paths, short) = with_settings("fg-locked", SETTINGS_8X);
    let file = short.with_file_name(format!("{}.toml", "s".repeat(245)));
    assert_eq!(file.file_name().unwrap().len(), 250);
    std::fs::rename(&short, &file).unwrap();
    paths.options = Some(file.clone());
    start_log(&paths.game);
    let s = crash::after_run(
        &paths,
        &Run { pid: 62, started, exit: Exit { code: None }, oom: false, end: crashed(started) },
    );
    assert_eq!(std::fs::read_to_string(&file).unwrap(), SETTINGS_8X);
    let text = s.expect("a crash").text();
    assert!(text.contains("could not be turned off") && text.contains("by hand"), "{text}");
    let left: Vec<_> = std::fs::read_dir(file.parent().unwrap()).unwrap().map(|e| e.unwrap().file_name()).collect();
    assert_eq!(left, [file.file_name().unwrap().to_owned()], "nothing left beside it");
}

#[test]
fn a_mode_written_as_the_game_also_reads_it_is_recovered() {
    let spaced = "[\"system/graphics\"]\nframe_generation = \" Fixed \"\nframe_generation_multiplier = 8\n";
    let (after, ..) = crash_at_start("fg-spaced", spaced, &[], crashed(store::now() - 60));
    assert_eq!(after, "[\"system/graphics\"]\n");
}

#[test]
fn an_unclean_end_the_settings_were_changed_for_is_told_at_the_next_start() {
    let (after, s, paths) = crash_at_start("fg-unclean-notice", SETTINGS_8X, &[], left(false));
    assert_eq!(after, SETTINGS_KEPT);
    assert_eq!(s.expect("an unclean end").verdict, Verdict::Unclean);
    std::fs::write(paths.ledger(), "").unwrap();
    let again = crash::at_start(&paths).expect("not shown yet");
    assert!(again.text().contains("Frame generation is turned off"), "{}", again.text());
    crash::mark_shown(&again);
    assert!(crash::at_start(&paths).is_none(), "once");
}

#[test]
fn a_new_game_folders_first_start_still_tells_what_was_turned_off() {
    let (after, s, paths) = crash_at_start("fg-first-start", SETTINGS_8X, &[], crashed(store::now() - 60));
    assert_eq!(after, SETTINGS_KEPT);
    assert!(s.is_some());
    assert!(!paths.ledger().exists(), "nothing was shown yet");
    let again = crash::at_start(&paths).expect("told, with no ledger");
    assert!(again.text().contains("Frame generation is turned off"), "{}", again.text());
    // (not delivered, a window that could not open: the next start tries again)
    let retry = crash::at_start(&paths).expect("told again until shown");
    crash::mark_shown(&retry);
    assert!(crash::at_start(&paths).is_none(), "once shown, not again");
}
