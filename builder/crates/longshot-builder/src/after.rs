//! What play shows besides the build's own output: the builder's windows when a person is looking (output.rs;
//! builder/crates/ui: the first run's setup, the progress window, the error window, the crash window), and after the game, whether it
//! crashed (builder/crates/crash), said as the output asks:
//!
//! - the windows (no `--output`, a person looking): the crash window (Report automatically, Report manually, Open the log folder, Save diagnostics, Close);
//!   `send=1` in longshot_crash.ini sends with no window. No window could open: said on stderr, and the record is kept
//!   for the next start.
//! - `text`, `recomplauncher`: what happened and where the record is, on stderr.
//! - `json`: a `crash` event (docs/dev/reference/build-events.md).
//!
//! Not a crash: a normal exit (0), a quit. A record nobody
//! showed is shown at play's start ([`at_start`]).
//!
//! A build that failed: the error window has Send report (its report shown in full first: crash's
//! build_report, Longshot-api's telemetry/build), Open the log folder and Save diagnostics; under `json` a
//! `build_report` event carries the report for a launcher. With `--send-build-statistics` (a launcher passes the
//! player's yes; never on by default) every build's end is sent on its own, with no log.

use crash::build_report as br;
use crash::flow::Page;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, OnceLock};

/// The process's windows (one Slint event loop a process): opened only when one is shown.
pub fn ui() -> &'static ui::Ui {
    static UI: OnceLock<ui::Ui> = OnceLock::new();
    UI.get_or_init(|| {
        ui::before_cancel_exit(stop_before_exit);
        ui::Ui::new()
    })
}

/// What a build cleans up on its way out, done before an exit that skips it (Cancel, a panic): the shader preparation
/// beside the compile stopped and its staging folder removed, waiting 5 s at most (what is left goes at the next
/// build's start).
pub fn stop_before_exit() {
    build_driver::shaders::stop_early_preparations(std::time::Duration::from_secs(5));
}

fn output() -> crate::output::Output {
    crate::output::chosen()
}

/// [`crate::progress::UserUi`] on the builder's windows: the progress window once a build has gone on for a moment
/// (none for a quick update), the error window. Without a window, text on stderr.
pub struct Windows;

impl crate::progress::UserUi for Windows {
    fn step(&mut self, text: &str, fraction: f64) {
        ui().step(text, fraction);
    }

    fn show(&mut self, p: &ui::Progress) {
        ui().progress(p);
    }

    fn error(&mut self, text: &str) {
        if !error_window(text) {
            crate::play::say(text, true, true);
        }
    }

    fn done(&mut self) {
        ui().done();
    }
}

/// Where a run's crash files are: the game folder's (`bug-reports/`, `logs/`, longshot_crash.ini), the profile's
/// settings file (`settings/settings.toml`) when there is one, and what the diagnostics bundle adds (the build's record,
/// profile.json, the update's log).
pub fn paths(folder: &Path, profile: &Path) -> crash::Paths {
    let mut p = crash::Paths::of_game(folder);
    let options = build_driver::play::settings(profile);
    p.options = options.is_file().then_some(options);
    p.extra = vec![
        folder.join(build_driver::folder::RECORD_FILE),
        folder.join(crate::play::LOG),
        profile.join(build_driver::play::PROFILE_FILE),
    ];
    p
}

/// The game folder of the game's program at `program` (its folder, or the one above its `bin/`).
pub fn folder_of(program: &Path) -> PathBuf {
    let dir = program.parent().unwrap_or(Path::new("."));
    if dir.file_name().is_some_and(|n| n == "bin") {
        dir.parent().unwrap_or(dir).to_path_buf()
    } else {
        dir.to_path_buf()
    }
}

/// Says a crash as the output asks; whether it was told (then listed as shown).
fn tell(s: &crash::Shown) -> bool {
    use crate::output::Output;
    match output() {
        Output::User => match ui().crash_window(s) {
            Ok(_) => true,
            Err(e) => {
                eprintln!("longshot: {}\nlongshot: ({e}: it is shown at the next start)", s.text());
                false
            }
        },
        Output::Json => {
            build_core::report::Reporter::stdout(build_core::report::Format::Json).send(
                build_core::report::Event::Crash {
                    record: s.record_path().map(|p| p.display().to_string()),
                    log: s.log.path.as_ref().map(|p| p.display().to_string()),
                    text: s.text(),
                },
            );
            true
        }
        Output::Text | Output::RecompLauncher => {
            eprintln!("longshot: {}", s.text());
            true
        }
    }
}

/// At play's start: a record of an earlier run nobody showed, shown.
pub fn at_start(paths: &crash::Paths) {
    if let Some(s) = crash::at_start(paths)
        && tell(&s)
    {
        crash::mark_shown(&s);
    }
}

/// The game the builder started has ended: a crash said, as the output asks. `pid`, `started` (seconds since 1970) and
/// `oom` are the run's ([`watch`]).
pub fn after_game(
    paths: &crash::Paths,
    pid: u32,
    started: i64,
    status: std::process::ExitStatus,
    oom: bool,
    end: build_core::crash_block::End,
) {
    let exit = crash::Exit { code: status.code().map(|c| c as u32) };
    let run = crash::Run { pid, started, exit, oom, end };
    if let Some(s) = crash::after_run(paths, &run) {
        // (sent with no window (send=1) when it can be, whatever the output)
        // (and still said when it changed the settings)
        if output() != crate::output::Output::User
            && crash::flow::send_quietly(&s, &mut crash::Desk::system())
            && s.turned_off_text("").is_empty()
        {
            crash::mark_shown(&s);
            return;
        }
        if tell(&s) {
            crash::mark_shown(&s);
        }
    }
}

/// The game started (its process `pid`): its out-of-memory watch (Linux: its cgroup's count, then the builder out
/// of the game's scope).
pub fn watch(pid: u32) -> crash::oom::Watch {
    crash::oom::Watch::start(pid)
}

/// The first run's setup window (a person looking: output.rs): the player's copy and the optional modules this
/// platform's builds take, each with what enabling it accepts (build_driver::runtimes); what they chose, as the profile's
/// settings: the modules, the licences their files need, Streamline's. `version`: the version folder, the game built
/// in its `builds/`.
/// `fixed`: the version's own modules (a launcher's installation, play.rs's `Resolved::upscalers`), shown and not chosen.
pub fn setup(version: &Path, fixed: Option<&[build_driver::Upscaler]>) -> crate::play::SetUp {
    setup_from(version, None, fixed, "")
}

/// [`setup`] opened on `current`'s choices (its modules on, Streamline's): a profile set up before; `note` said under
/// the copy.
fn setup_from(
    version: &Path,
    current: Option<&build_driver::play::Profile>,
    fixed: Option<&[build_driver::Upscaler]>,
    note: &str,
) -> crate::play::SetUp {
    use crate::play::SetUp;
    use build_driver::Upscaler;
    use build_driver::runtimes::{self, Vendor};
    if !output().windows() {
        return SetUp::NoWindow;
    }
    let windows = cfg!(windows);
    let module = |key: &str, name: &str, blurb: &str, vendor: Option<Vendor>| ui::Module {
        key: key.into(),
        name: name.into(),
        blurb: blurb.into(),
        licence: vendor.map(Vendor::notice).unwrap_or_default(),
        url: vendor.map(Vendor::license_url).unwrap_or_default(),
        on: false,
    };
    let mut modules = vec![module(
        "dlss",
        "NVIDIA DLSS",
        "NVIDIA's AI upscaler and DLSS Frame Generation, for GeForce RTX cards. The build fetches NVIDIA's runtimes into \
         the game folder.",
        Some(Vendor::Nvidia),
    )];
    modules.push(if windows {
        module(
            "fsr4",
            "AMD FSR 4",
            "AMD's AI upscaler, at its best on Radeon RX 9000; FSR 4's Lite network stands in on other GPUs. The build \
             fetches AMD's two DLLs into the game folder.",
            Some(Vendor::Amd),
        )
    } else {
        module(
            "fsr4",
            "AMD FSR 4",
            "AMD's AI upscaler. AMD publishes no Linux library: put a Vulkan FSR 4 library \
             (amd_fidelityfx_upscaler_vk.so) beside the game yourself; until then the game uses FSR 3.1.",
            None,
        )
    });
    if windows {
        modules.push(module(
            "xess",
            "Intel XeSS",
            "Intel's upscaler, for Intel Arc and Iris Xe GPUs and others whose Vulkan driver supports it. The build \
             fetches Intel's library into the game folder.",
            Some(Vendor::Intel),
        ));
    }
    let streamline = windows.then(|| {
        format!(
            "The build downloads NVIDIA Streamline 2.14.16's runtime (DLSS Frame Generation, Reflex) under NVIDIA's \
             licences, Streamline's, the NVIDIA RTX SDKs license and Reflex's \
             (https://github.com/NVIDIA-RTX/Streamline/tree/{}). Enabling it accepts them. The files stay on this PC.",
            runtimes::SL_PIN
        )
    });
    let builds = build_driver::play::builds_dir(version);
    let free = game_files::disk::free_bytes(&builds);
    let on: Option<&[Upscaler]> = fixed.or(current.map(|p| p.upscalers.as_slice()));
    if let Some(on) = on {
        for m in &mut modules {
            m.on = on.iter().any(|u| u.name() == m.key);
        }
    }
    let ask = ui::Setup {
        streamline_on: current.is_some_and(|p| p.streamline),
        modules_locked: fixed.is_some(),
        note: note.into(),
        check: Some(check_copy),
        goes_on: current.is_none(),
        modules,
        streamline,
        folder: builds.display().to_string(),
        free: free.map_or_else(|| "Unknown".into(), |b| format!("{:.1} GiB free", b as f64 / (1u64 << 30) as f64)),
        free_low: free.is_some_and(|b| b < FIRST_BUILD_BYTES),
        version: shown_version(),
    };
    let answer = match ui().setup(&ask) {
        Ok(Some(a)) => a,
        Ok(None) => return SetUp::Cancelled,
        Err(_) => return SetUp::NoWindow,
    };
    SetUp::Chosen(settings_of(&answer, fixed.is_some(), windows))
}

/// A copy the setup may take: the builder's own check of it (`longshot-builder check --game`: a .nup's package read,
/// its main module the supported build; a dump folder's romfs holding the game's files, game-files' checks), its
/// refusal said in the player's words.
fn check_copy(copy: &Path) -> Result<(), String> {
    let game = build_driver::GameSource::from_path(copy).map_err(|e| e.to_string())?;
    // (a dump folder: its romfs holding the game's files, and no link in it or its exefs, as the build reads them:
    // build-driver's read.rs)
    if let build_driver::GameSource::Folder { romfs, exefs } = &game {
        use game_files::checks;
        let said = |e: build_core::Error| e.to_string();
        checks::check_romfs_folder(romfs).map_err(said)?;
        checks::refuse_dump_links(romfs).map_err(said)?;
        checks::refuse_dump_links(exefs).map_err(said)?;
    }
    let c = build_driver::stages::Stages::real().game.check(&game).map_err(|e| e.to_string())?;
    if c.ok { Ok(()) } else { Err(c.text) }
}

/// The profile's settings from the setup's answer: the copy; each module the player turned on or off there, the
/// others left as the profile has them (all left when `locked`: the version's own); the licences only of the modules
/// the player accepted there and that need a download; Streamline only when changed there, its receipt only when
/// accepted there.
pub fn settings_of(answer: &ui::SetupAnswer, locked: bool, windows: bool) -> crate::play::Settings {
    use build_driver::{Upscaler, runtimes};
    let parse = |k: &str| Upscaler::parse_list(k).ok().and_then(|l| l.first().copied());
    let edits: Vec<(Upscaler, bool)> =
        if locked { Vec::new() } else { answer.edits.iter().filter_map(|(k, on)| Some((parse(k)?, *on))).collect() };
    let accepted: Vec<Upscaler> =
        edits.iter().filter(|(u, on)| *on && answer.accepted.iter().any(|k| k == u.name())).map(|(u, _)| *u).collect();
    let streamline = if locked { None } else { answer.streamline_edit };
    crate::play::Settings {
        game: Some(answer.game.clone()),
        licenses: (!accepted.is_empty()).then(|| runtimes::vendors(&accepted, windows, false)),
        streamline,
        streamline_license: streamline == Some(true) && answer.streamline_accepted,
        upscaler_edits: edits,
        ..crate::play::Settings::default()
    }
}

/// The profile's copy of the game is not where it names (`game`: moved, renamed, its drive not there): said in a window
/// that offers to choose it again (the setup, on the profile's choices), else in text. `version`: the version folder.
pub fn game_missing(
    version: &Path,
    game: &Path,
    current: &build_driver::play::Profile,
    fixed: Option<&[build_driver::Upscaler]>,
) -> crate::play::SetUp {
    use crate::play::SetUp;
    if !output().windows() {
        return SetUp::NoWindow;
    }
    let text = missing_text(game);
    let page = Page {
        title: "Longshot: your game file is missing",
        text: &text,
        block: None,
        buttons: &["Choose your game file", "Close"],
    };
    match ui().page(&page) {
        Ok(Some(0)) => setup_from(version, Some(current), fixed, ""),
        Ok(_) => SetUp::Cancelled,
        Err(_) => SetUp::NoWindow,
    }
}

/// After a build in the builder's windows that left an upscaler out (`texts`: each `upscaler_left_out` warning's,
/// which names the ZIP to add by hand): said before the game starts, which it does without them. Nothing without
/// windows (the warnings are in the output then) or with none left out.
pub fn left_out(texts: &[String]) {
    if texts.is_empty() || !output().windows() {
        return;
    }
    let text = texts.join("\n\n");
    let page = Page { title: "Longshot: an upscaler was left out", text: &text, block: None, buttons: &["Continue"] };
    let _ = ui().page(&page);
}

/// What the player is told when their copy is not at `game` any more.
pub fn missing_text(game: &Path) -> String {
    format!(
        "Longshot builds and runs the game from your own copy of it, and it isn't at {} any more. Move it back \
         there, or choose where it is now (if it is on a drive that isn't connected, connect it and start Longshot again).",
        game.display()
    )
}

// ---- a build's report ----

/// What the build in progress has shown so far, for its report: each step's id, how far, when it began, its time.
#[derive(Default)]
struct Seen {
    stages: Vec<(String, f64, f64, bool)>,
    began: Option<std::time::Instant>,
    kind: String,
    log: Option<PathBuf>,
    out: PathBuf,
    settings: String,
}

fn seen() -> &'static Mutex<Seen> {
    static SEEN: OnceLock<Mutex<Seen>> = OnceLock::new();
    SEEN.get_or_init(Mutex::default)
}

static STATISTICS: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);
static SENDING: Mutex<Vec<std::thread::JoinHandle<()>>> = Mutex::new(Vec::new());

/// `--send-build-statistics` taken out of `args`: the player's yes to statistics, which a launcher passes (off by
/// default).
pub fn take_statistics(args: &mut Vec<String>) {
    if take_flag_before_dashes(args, "--send-build-statistics") {
        STATISTICS.store(true, std::sync::atomic::Ordering::SeqCst);
    }
}

/// `flag` taken out of `args` before a `--` (what follows `--` is the game's own and left as it is): whether it was there.
pub fn take_flag_before_dashes(args: &mut Vec<String>, flag: &str) -> bool {
    let end = args.iter().position(|a| a == "--").unwrap_or(args.len());
    let before = args.len();
    let mut i = 0;
    args.retain(|a| {
        i += 1;
        !(i <= end && a == flag)
    });
    args.len() != before
}

/// Each `flag <value>` taken out of `args` before a `--`, in order: their values. A `flag` with no value after it is left
/// in `args` (the caller's usage then says what is wrong).
pub fn take_values_before_dashes(args: &mut Vec<String>, flag: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut i = 0;
    while i + 1 < args.len() && args[i] != "--" {
        if args[i] == flag && args[i + 1] != "--" {
            out.push(args.remove(i + 1));
            args.remove(i);
        } else {
            i += 1;
        }
    }
    out
}

/// A build begins with options `o`; `kind` is br's ([`br::FIRST_BUILD`], [`br::UPDATE`], [`br::REBUILD`]).
pub fn build_began(o: &build_driver::BuildOptions, kind: &str) {
    let mut s = seen().lock().unwrap_or_else(|e| e.into_inner());
    *s = Seen {
        began: Some(std::time::Instant::now()),
        kind: kind.into(),
        log: o.log.clone(),
        out: o.out.clone(),
        settings: format!(
            "upscalers={:?}; compile_shaders={:?}; prepare_shaders={}; update={}",
            o.upscalers, o.compile_shaders, o.prepare_shaders, o.update
        ),
        ..Seen::default()
    };
}

/// A build event, noted for the report: a step begins (its id), how far it is.
pub fn build_event(e: &build_core::report::Event) {
    use build_core::report::Event;
    let mut s = seen().lock().unwrap_or_else(|e| e.into_inner());
    let at = s.began.map_or(0.0, |b| b.elapsed().as_secs_f64());
    match e {
        Event::Stage { stage, .. } => {
            let id = serde_json::to_value(stage).ok().and_then(|v| v.as_str().map(String::from)).unwrap_or_default();
            if let Some(last) = s.stages.last_mut() {
                last.1 = 1.0;
                last.2 = at - last.2;
            }
            s.stages.push((id, 0.0, at, false));
        }
        Event::Progress { fraction, .. } => {
            if let Some(last) = s.stages.last_mut() {
                last.1 = fraction.clamp(0.0, 1.0);
            }
        }
        _ => {}
    }
}

fn channel_of(v: &str) -> &'static str {
    if v.starts_with("nightly-") {
        "nightly"
    } else if v.contains("-rc.") {
        "rc"
    } else if crash::facts::release_version(v) {
        "stable"
    } else {
        "source"
    }
}

/// The build's report as it stands, ended `outcome` (why: the error's text).
fn report(outcome: &str, why: &str, release: Option<&str>, builder: &str, auto: bool) -> br::Build {
    let s = seen().lock().unwrap_or_else(|e| e.into_inner());
    let at = s.began.map_or(0.0, |b| b.elapsed().as_secs_f64());
    let mut stages = s.stages.clone();
    if let Some(last) = stages.last_mut() {
        last.2 = at - last.2;
    }
    let log: Vec<String> = s
        .log
        .as_deref()
        .and_then(|l| std::fs::read_to_string(l).ok())
        .map(|t| t.lines().map(String::from).collect())
        .unwrap_or_default();
    let error = log.iter().rev().find(|l| l.to_ascii_lowercase().contains("error")).cloned();
    let version = release.unwrap_or("");
    let system = crash::report::system_text();
    br::Build {
        launcher: builder.into(),
        version: version.into(),
        channel: channel_of(version).into(),
        kind: s.kind.clone(),
        system: system.rsplit_once(", ").map_or(system.clone(), |(_, os)| os.to_string()),
        cpu: system.split(" (").next().unwrap_or("").into(),
        pc: system.clone(),
        settings: s.settings.clone(),
        why: why.into(),
        error,
        log,
        outcome: outcome.into(),
        stages,
        auto,
    }
}

/// A build ended (`Err`: why it stopped): its statistics sent on its own when the player said yes; under `json` a
/// failed build's report in a `build_report` event.
pub fn build_ended(result: &Result<(), String>, release: Option<&str>, builder: &str) {
    let (outcome, why) = match result {
        Ok(()) => (br::COMPLETED, ""),
        Err(w) => (br::FAILED, w.as_str()),
    };
    let who = crash::redact::Who::here();
    if STATISTICS.load(std::sync::atomic::Ordering::SeqCst) {
        let json = report(outcome, why, release, builder, true).json(&who.home, &[who.user.as_str()]);
        let payload = build_core::game_layout::diagnostics(&seen().lock().unwrap_or_else(|e| e.into_inner()).out)
            .join("logs")
            .join("build-statistics.json");
        let t = std::thread::spawn(move || {
            let _ = std::fs::create_dir_all(payload.parent().unwrap_or(Path::new(".")));
            let (_, said, _) = br::send(&json, &payload, br::ADDRESS);
            crate::output::log(format!("build statistics: {said}"));
        });
        SENDING.lock().unwrap_or_else(|e| e.into_inner()).push(t);
    }
    if result.is_err() && output() == crate::output::Output::Json {
        let json = report(outcome, why, release, builder, false).json(&who.home, &[who.user.as_str()]);
        build_core::report::Reporter::stdout(build_core::report::Format::Json)
            .send(build_core::report::Event::BuildReport { report: json, address: br::ADDRESS.into() });
    }
}

/// The statistics being sent, waited for (play's end).
pub fn wait_sent() {
    for t in std::mem::take(&mut *SENDING.lock().unwrap_or_else(|e| e.into_inner())) {
        let _ = t.join();
    }
}

static WHO_BUILT: Mutex<Option<(Option<String>, String)>> = Mutex::new(None);

/// The release and builder stamp the reports name (play's run).
pub fn set_builder(release: Option<&str>, builder: &str) {
    *WHO_BUILT.lock().unwrap_or_else(|e| e.into_inner()) = Some((release.map(String::from), builder.into()));
    if output().windows() {
        ui().set_version(&shown_version());
    }
}

/// What a first build with its shaders takes on the drive (docs/user/getting-started.md: about 15 GiB).
const FIRST_BUILD_BYTES: u64 = 15 << 30;

/// The builder's version as its windows show it: the release it is, else `dev`.
fn shown_version() -> String {
    let who = WHO_BUILT.lock().unwrap_or_else(|e| e.into_inner()).clone();
    who.and_then(|(release, _)| release).unwrap_or_else(|| "dev".into())
}

/// The error window (the builder's windows): the error, and Send report (a failed build's: its report shown in full
/// first), Open the log folder, Save diagnostics, Close. Whether a window showed it.
pub fn error_window(text: &str) -> bool {
    if !output().windows() {
        return false;
    }
    let ui = ui();
    let (out, log) = {
        let s = seen().lock().unwrap_or_else(|e| e.into_inner());
        (s.out.clone(), s.log.clone())
    };
    let built = !out.as_os_str().is_empty();
    let buttons: &[&str] =
        if built { &["Send report", "Open the log folder", "Save diagnostics", "Close"] } else { &["Close"] };
    let who = crash::redact::Who::here();
    loop {
        let hit = ui.page(&Page { title: "Longshot: the game could not be built", text, block: None, buttons });
        let Ok(hit) = hit else { return false };
        match hit.map(|h| buttons[h]) {
            Some("Send report") => {
                let (release, builder) =
                    WHO_BUILT.lock().unwrap_or_else(|e| e.into_inner()).clone().unwrap_or_default();
                let json =
                    report(br::FAILED, text, release.as_deref(), &builder, false).json(&who.home, &[who.user.as_str()]);
                let sent = ui.page(&Page {
                    title: "Longshot: send the report",
                    text: "This is what goes to the Longshot team, and nothing else: the build's settings, how far it got, \
                           your PC's system and the end of its log, with your home folder and user name taken out.",
                    block: Some(&json),
                    buttons: &["Send", "Cancel"],
                });
                if sent == Ok(Some(0)) {
                    let (_, said, _) = br::send(
                        &json,
                        &build_core::game_layout::diagnostics(&out).join("logs").join("build-report.json"),
                        br::ADDRESS,
                    );
                    let _ = ui.page(&Page {
                        title: "Longshot: send the report",
                        text: &said,
                        block: None,
                        buttons: &["Done"],
                    });
                }
            }
            Some("Open the log folder") => {
                crash::desk::open(&log.as_deref().and_then(Path::parent).unwrap_or(&out).display().to_string());
            }
            Some("Save diagnostics") => {
                let mut b = crash::diag::Bundle::default();
                for f in [log.clone().unwrap_or_default(), out.join(build_driver::folder::RECORD_FILE)] {
                    b.add(f);
                }
                let zip = build_core::game_layout::diagnostics(&out)
                    .join("bug-reports")
                    .join(format!("diagnostics-{}.zip", crash::names::utc(crash::store::now())));
                let said = match crash::diag::write(&b, &zip, &who) {
                    Ok(()) => {
                        crash::desk::open(&zip.parent().unwrap_or(&out).display().to_string());
                        format!(
                            "The diagnostics are saved as {}. Nothing was sent: attach it to an issue.",
                            zip.display()
                        )
                    }
                    Err(e) => format!("The diagnostics could not be saved: {e}."),
                };
                let _ = ui.page(&Page { title: "Longshot: diagnostics", text: &said, block: None, buttons: &["Done"] });
            }
            _ => return true,
        }
    }
}

/// `longshot-builder diagnostics --out <zip> [--profile <dir>] [--folder <game folder>]`: the diagnostics bundle, for
/// an issue: the game folder's logs (the update's too) and build record, and profile.json (never a save), redacted;
/// nothing sent. Without `--folder`, the version folder's (this program's) `builds/*`; without `--profile`, its
/// `profile/`. The exit status.
pub fn diagnostics(exe: &Path, args: &[String]) -> i32 {
    let mut args = args.to_vec();
    let requested_json = crate::output::json_requested(&args);
    let json = match crate::output::take(&mut args) {
        Ok(output) => output == Some(crate::output::Output::Json),
        Err(error) => {
            let _ = crate::usage_error(error, requested_json);
            return 2;
        }
    };
    let reporter = build_core::report::Reporter::stdout(build_core::report::Format::Json);
    let failed = |code, text: String, status| {
        if json {
            reporter.send(build_core::report::Event::Error { code, text });
        } else {
            eprintln!("longshot-builder diagnostics: {text}");
        }
        status
    };
    let (mut out, mut profile, mut folders) = (None, None, Vec::new());
    let mut it = args.iter();
    while let Some(a) = it.next() {
        match a.as_str() {
            "--out" => out = it.next().map(PathBuf::from),
            "--profile" => profile = it.next().map(PathBuf::from),
            "--folder" => folders.extend(it.next().map(PathBuf::from)),
            other => {
                return failed(
                    "usage",
                    format!("{other:?}: usage: diagnostics --out <zip> [--profile <dir>] [--folder <dir>]"),
                    2,
                );
            }
        }
    }
    let Some(out) = out else {
        return failed("usage", "--out <zip> is needed".into(), 2);
    };
    let version = exe.parent().unwrap_or(Path::new(".")).to_path_buf();
    let profile = profile.unwrap_or_else(|| build_driver::play::default_profile(&version));
    if folders.is_empty() {
        folders = game_folders(&version);
    }
    let mut b = crash::diag::Bundle::default();
    for f in &folders {
        let p = paths(f, &profile);
        for file in p.diagnostics(None).files {
            b.add(file);
        }
    }
    b.add(profile.join("profile.json"));
    match crash::diag::write(&b, &out, &crash::redact::Who::here()) {
        Ok(()) => {
            let text = format!("{}: {} files and system.txt (redacted; nothing sent)", out.display(), b.files.len());
            if json {
                reporter.log(text);
            } else {
                println!("{text}");
            }
            0
        }
        Err(e) => failed("diagnostics_failed", format!("{}: {e}", out.display()), 1),
    }
}

/// Every game folder of the version folder at `version` (`builds/*`), for the records nobody showed.
pub fn game_folders(version: &Path) -> Vec<PathBuf> {
    std::fs::read_dir(build_driver::play::builds_dir(version))
        .map(|d| d.filter_map(Result::ok).map(|e| e.path()).filter(|p| p.is_dir()).collect())
        .unwrap_or_default()
}

#[cfg(test)]
mod tests {
    use super::{take_flag_before_dashes, take_values_before_dashes};

    #[test]
    fn values_are_taken_before_the_dashes_alone() {
        let s = |v: &[&str]| v.iter().map(|a| a.to_string()).collect::<Vec<_>>();
        let mut a = s(&["--set", "system/a:b=1", "--profile", "p", "--set", "x/y:z=2", "--", "--set", "game"]);
        assert_eq!(take_values_before_dashes(&mut a, "--set"), ["system/a:b=1", "x/y:z=2"]);
        assert_eq!(a, s(&["--profile", "p", "--", "--set", "game"]), "the game's own arguments are its own");
        let mut last = s(&["--set"]);
        assert!(take_values_before_dashes(&mut last, "--set").is_empty());
        assert_eq!(last, s(&["--set"]), "no value: left for the usage");
    }

    #[test]
    fn a_flag_is_taken_before_a_double_dash_only() {
        let s = |v: &[&str]| v.iter().map(|a| a.to_string()).collect::<Vec<_>>();
        let mut a = s(&["--profile", "p", "--safe-start", "--", "--safe-start", "x"]);
        assert!(take_flag_before_dashes(&mut a, "--safe-start"));
        assert_eq!(a, s(&["--profile", "p", "--", "--safe-start", "x"]), "the game's own after -- kept");
        let mut b = s(&["--", "--safe-start"]);
        assert!(!take_flag_before_dashes(&mut b, "--safe-start"));
        assert_eq!(b, s(&["--", "--safe-start"]));
        let mut c = s(&["--send-build-statistics"]);
        assert!(take_flag_before_dashes(&mut c, "--send-build-statistics") && c.is_empty());
    }

    #[test]
    fn the_setup_writes_only_what_the_player_did_there() {
        use build_driver::Upscaler;
        use build_driver::runtimes::Vendor;
        let answer = |edits: &[(&str, bool)], accepted: &[&str]| ui::SetupAnswer {
            game: "/g.nup".into(),
            edits: edits.iter().map(|(k, on)| (k.to_string(), *on)).collect(),
            accepted: accepted.iter().map(|k| k.to_string()).collect(),
            ..ui::SetupAnswer::default()
        };
        // (nothing touched, say a missing copy chosen again: the profile's modules, licences and Streamline kept)
        let s = super::settings_of(&answer(&[], &[]), false, true);
        assert_eq!(s.game.as_deref(), Some(std::path::Path::new("/g.nup")));
        assert_eq!((s.upscalers, s.licenses, s.streamline, s.streamline_license), (None, None, None, false));
        assert!(s.upscaler_edits.is_empty());
        // (DLSS turned on in its dialog, FSR 4 on already and untouched: DLSS's edit and NVIDIA's licence alone)
        let s = super::settings_of(&answer(&[("dlss", true)], &["dlss"]), false, true);
        assert_eq!(s.upscaler_edits, [(Upscaler::Dlss, true)]);
        assert_eq!(s.licenses, Some(vec![Vendor::Nvidia]));
        // (a module turned off: that edit, nothing accepted)
        let s = super::settings_of(&answer(&[("fsr4", false)], &[]), false, true);
        assert_eq!((s.upscaler_edits, s.licenses), (vec![(Upscaler::Fsr4, false)], None));
        // (Streamline: written only when changed there, its receipt only when accepted there)
        let mut a = answer(&[], &[]);
        a.streamline = true;
        assert_eq!(super::settings_of(&a, false, true).streamline, None, "on already, untouched");
        a.streamline_edit = Some(true);
        a.streamline_accepted = true;
        let s = super::settings_of(&a, false, true);
        assert!(s.streamline_license && s.streamline == Some(true));
        // (a launcher's installation: its modules are its own, nothing of them written)
        let mut a = answer(&[("dlss", true)], &["dlss"]);
        a.streamline_edit = Some(true);
        a.streamline_accepted = true;
        let s = super::settings_of(&a, true, true);
        assert_eq!((s.upscaler_edits.len(), s.licenses, s.streamline, s.streamline_license), (0, None, None, false));
    }
}
