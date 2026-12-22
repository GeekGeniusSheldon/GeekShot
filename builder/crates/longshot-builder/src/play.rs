//! Play: the program a player starts. In a version folder (build_driver::play: this program as `Longshot.exe` or
//! `Longshot`, its game folders in `builds/`, the default profile `profile/`), started with no arguments, or as
//! `longshot-builder play`, it brings the game folder up to date when it must and starts the game: one program players
//! start, which builds the game when it must and then runs it (RecompLauncher's DEVELOPERS.md, "Recomp Standards").
//! RecompLauncher's release zip carries it so.
//!
//! - The profile (`--profile <id or dir>`, else the launcher's chosen profile or a standalone profile):
//!   its profile.json holds the settings (the copy, the upscalers, the language, the accepted licences, the shaders'
//!   preparation); the game's saves are its `saves/`. An id (`default`, `p-<8 hex>`) is a launcher's managed profile,
//!   resolved through `launcher-instance.json` beside this program ([`resolve_profile`]).
//! - build_driver::play::ensure_built, as `build` runs it: current, the game at once; else a build first (its events
//!   on stdout as `build`'s are), quietly when it is short, with a box while it goes on when it is not.
//! - The game asks over its channel to be started again (`restart`, build_driver::channel: the menu's Restart now) and
//!   exits normally: the game again with the same arguments, through the fast check; built first when it asked for a
//!   build (a mod's code), a few builds in a row at most.
//! - No copy in the profile: a message (run Easy Setup, or `build --profile <dir> --game <file>` once), exit status
//!   [`NOT_BUILT`] (in the builder's windows, its setup asks for the copy and the modules instead: after.rs).
//!
//! The game starts in its folder with the game's arguments (every one but this program's own, all after a `--`), with
//! `LONGSHOT_PROFILE=<the profile>` and `LONGSHOT_BUILDER_CHANNEL` in its environment (its saves folder the
//! profile's; the profile's folders made and tried for writing first, `profile_unwritable`), and this program waits for it (SIGTERM and SIGINT sent to this program are passed on to it); its exit
//! status is this program's. A build or an update that fails, or a game that cannot start, is said on stderr and, with
//! the builder's windows (output.rs), in a message box (Windows; zenity or kdialog on Linux, when there), exit status
//! [`FAILED`]:
//! recomplauncher.json's `exit_codes` explain both, and the update's log is `logs/longshot_update.log` in the game
//! folder.

use build_core::report::Format;
use build_driver::BuildOptions;
use build_driver::Upscaler;
use build_driver::folder::Record;
use build_driver::modhook::{self, PlayRequest};
pub use build_driver::play::NAMES;
use build_driver::play::is_profile_id;
use build_driver::play::{self, Host, Played, Profile, RebuildReason};
pub use release::OLD_LINUX_NAME;
use std::path::{Path, PathBuf};

mod json_output;

/// Exit status: the game folder was never built, and no copy was given or chosen.
pub const NOT_BUILT: i32 = 120;
/// Exit status: the build or the update failed, or the game could not start.
pub const FAILED: i32 = 121;
/// The update's log, in the game folder's `logs/` beside the game's own.
pub const LOG: &str = "logs/longshot_update.log";
/// The messages' title.
const TITLE: &str = "Longshot";

/// The builder's commands: under a play name, a first word that is none of these starts the game with it. Every
/// command main.rs takes is here (main.rs's `every_command_it_takes_is_one_play_leaves_alone` checks it).
pub const COMMANDS: [&str; 22] = [
    "game",
    "sandbox-revoke",
    "build",
    "check",
    "extract-romfs",
    "verify",
    "steam-art",
    "perf-report",
    "dev",
    "play",
    "doctor",
    "from-source",
    "fetch",
    "runtimes",
    "info",
    "diagnostics",
    "mod",
    "panic-test",
    "--version",
    "--help",
    "-h",
    "help",
];

/// Whether this run plays, for the program at `exe` given `args`: `play`; `--profile` first; a play name ([`NAMES`])
/// and no builder command first; or no arguments at all in a version folder (a `builds/` or `profile/` beside the
/// program), by any name. The arguments it plays with.
pub fn wanted(exe: &Path, args: &[String]) -> Option<Vec<String>> {
    match args.first().map(String::as_str) {
        Some("play") => return Some(args[1..].to_vec()),
        Some(a) if a == "--profile" || a.starts_with("--profile=") => return Some(args.to_vec()),
        None if exe.parent().is_some_and(|d| play::builds_dir(d).is_dir() || play::default_profile(d).is_dir()) => {
            return Some(vec![]);
        }
        _ => {}
    }
    let name = exe.file_name()?.to_string_lossy();
    let named = NAMES
        .iter()
        .chain(&[OLD_LINUX_NAME])
        .any(|n| *n == name || (n.ends_with(".exe") && n.eq_ignore_ascii_case(&name)));
    (named && !args.first().is_some_and(|a| COMMANDS.contains(&a.as_str()))).then(|| args.to_vec())
}

/// A play's command line: its own option taken out of it.
#[derive(Debug, Default, PartialEq, Eq)]
struct PlayArgs {
    /// `--profile <id or dir>` overrides the default player profile.
    profile: Option<String>,
    modpack: Option<String>,
    builds_dir: Option<String>,
    /// The game's arguments: every other one, and all after a `--`.
    rest: Vec<String>,
}

/// Read the builder options before a `--`; pass every other argument to the game.
fn split_args(args: &[String]) -> PlayArgs {
    let mut p = PlayArgs::default();
    let mut it = args.iter();
    while let Some(a) = it.next() {
        if a == "--" {
            p.rest.extend(it.by_ref().cloned());
            break;
        }
        let mut option = |name: &str| match a.strip_prefix(name) {
            Some("") => Some(it.next().cloned().unwrap_or_default()),
            Some(v) if v.starts_with('=') => Some(v[1..].to_string()),
            _ => None,
        };
        if let Some(v) = option("--profile") {
            p.profile = Some(v);
        } else if let Some(v) = option("--modpack") {
            p.modpack = Some(v);
        } else if let Some(v) = option("--builds-dir") {
            p.builds_dir = Some(v);
        } else {
            p.rest.push(a.clone());
        }
    }
    p
}

/// A `--profile` resolved ([`resolve_profile`]).
#[derive(Debug, PartialEq, Eq)]
pub struct Resolved {
    /// The profile folder, absolute.
    pub dir: PathBuf,
    /// A managed profile's installation: its cache and its upscalers (`launcher-instance.json`'s).
    pub managed: Option<(PathBuf, Vec<Upscaler>)>,
}

impl Resolved {
    pub fn upscalers(&self, version: &Path) -> Option<Vec<Upscaler>> {
        play::installed_upscalers(version).or_else(|| self.managed.as_ref().map(|(_, modules)| modules.clone()))
    }
}

/// `--profile <value>` for the program at `exe`: a launcher's id ([`is_profile_id`]) when this program's folder has a
/// `launcher-instance.json`, its profile there (it must exist: never made); else a folder. None: the default profile
/// ([`places`]). The sentence for the player when it can't be resolved.
pub fn resolve_profile(exe: &Path, value: Option<&str>) -> Result<Resolved, String> {
    let version = exe.parent().unwrap_or(Path::new("."));
    match value {
        Some(id) if is_profile_id(id) && version.join("launcher-instance.json").is_file() => {
            let (dir, cache, ups) = managed_play(exe, id)?;
            Ok(Resolved { dir, managed: Some((cache, ups)) })
        }
        Some(d) => Ok(Resolved { dir: places(exe, Some(Path::new(d))).1, managed: None }),
        None => Ok(Resolved { dir: places(exe, None).1, managed: None }),
    }
}

/// Launcher-managed play uses the installation beside this executable. Resolve the
/// profile before starting update checks or creating any profile directories.
fn managed_play(exe: &Path, id: &str) -> Result<(PathBuf, PathBuf, Vec<Upscaler>), String> {
    if !is_profile_id(id) {
        return Err("Invalid launcher profile ID".into());
    }
    let file = exe.parent().ok_or("Missing installation folder")?.join("launcher-instance.json");
    let settings: serde_json::Value =
        serde_json::from_slice(&std::fs::read(&file).map_err(|e| format!("Cannot read {}: {e}", file.display()))?)
            .map_err(|e| e.to_string())?;
    if settings["format"] != 1 {
        return Err("Unsupported launcher instance settings".into());
    }
    let path = |key: &str| {
        settings[key]
            .as_str()
            .map(PathBuf::from)
            .filter(|p| p.is_absolute())
            .ok_or_else(|| format!("Missing absolute {key} path"))
    };
    let profile = path("profiles")?.join(id);
    if !profile.join("profile.json").is_file() {
        return Err(format!("Profile {id} is no longer installed"));
    }
    let names = settings["upscalers"]
        .as_array()
        .ok_or("Missing installation upscalers")?
        .iter()
        .map(|v| v.as_str().ok_or("Invalid installation upscaler"))
        .collect::<Result<Vec<_>, _>>()?;
    let modules = if names.is_empty() {
        Vec::new()
    } else {
        Upscaler::parse_list(&names.join(",")).map_err(|e| e.to_string())?
    };
    Ok((profile, path("cache")?, modules))
}

/// The version folder of the program at `exe` (its own folder) and the profile it plays: `--profile`'s (absolute),
/// else the default selected by the version layout.
pub(crate) fn places(exe: &Path, asked: Option<&Path>) -> (PathBuf, PathBuf) {
    let version = exe.parent().unwrap_or(Path::new(".")).to_path_buf();
    let profile = match asked {
        Some(d) => std::path::absolute(d).unwrap_or_else(|_| d.to_path_buf()),
        None => play::default_profile(&version),
    };
    (version, profile)
}

/// Said to the player: on stderr, and in a message box in the builder's windows (output.rs: never for a launcher, a terminal,
/// a job or RecompLauncher's Big Picture mode, whose `exit_codes` say it there). `wait`: until it is closed; else it
/// stays while the work goes on.
pub fn say(text: &str, error: bool, wait: bool) {
    if crate::output::chosen() == crate::output::Output::Json {
        if error {
            build_core::report::Reporter::stdout(Format::Json).warn("play_notice", text);
        } else {
            crate::output::log(text);
        }
        return;
    }
    // (the builder's windows: the builder's own error window, its Send report and Save diagnostics)
    if error && wait && crate::after::error_window(text) {
        eprintln!("longshot: {text}");
        return;
    }
    eprintln!("longshot: {text}");
    if !crate::output::chosen().windows() {
        return;
    }
    let text = text.to_string();
    let show = move || {
        if build_core::message_box(TITLE, &text, error) {
            return;
        }
        // (Linux: zenity, else kdialog, when the desktop has one)
        let kind = if error { "--error" } else { "--info" };
        let tries: [(&str, Vec<String>); 2] = [
            (
                "zenity",
                vec![kind.into(), "--title".into(), TITLE.into(), "--no-markup".into(), "--text".into(), text.clone()],
            ),
            (
                "kdialog",
                vec!["--title".into(), TITLE.into(), if error { "--error" } else { "--msgbox" }.into(), text.clone()],
            ),
        ];
        for (program, args) in tries {
            if let Ok(mut child) = quiet(program).args(args).spawn() {
                let _ = child.wait();
                return;
            }
        }
    };
    if wait {
        show();
    } else {
        std::thread::spawn(show);
    }
}

/// A helper program's command with no input and its output dropped.
fn quiet(program: &str) -> std::process::Command {
    let mut c = std::process::Command::new(program);
    c.stdin(std::process::Stdio::null()).stdout(std::process::Stdio::null()).stderr(std::process::Stdio::null());
    c
}

/// The settings `build` writes into a profile before it builds it (its `--game`, `--upscaler`, `--language`,
/// `--accept-licenses`, `--prepare-shaders` and `--streamline`): each given one replaces the profile's.
#[derive(Clone, Debug, Default)]
pub struct Settings {
    /// The copy.
    pub game: Option<PathBuf>,
    /// The upscalers.
    pub upscalers: Option<Vec<Upscaler>>,
    /// The language (`""`: none, the folder's or the system's).
    pub language: Option<String>,
    /// The vendors' licences accepted (kept for this builder's pins, added to those accepted before).
    pub licenses: Option<Vec<build_driver::runtimes::Vendor>>,
    /// Whether a build prepares the shaders.
    pub prepare_shaders: Option<bool>,
    /// Whether the player chose NVIDIA Streamline (its runtime also needs the licenses' receipt, a launcher's or the
    /// setup window's).
    pub streamline: Option<bool>,
    /// The player accepted Streamline's licenses (the setup window): their receipt written for this builder's pin.
    pub streamline_license: bool,
    /// Upscalers turned on or off one at a time (the setup window's edits), applied to the profile as it is under its
    /// lock, after `upscalers`: the others kept as they are.
    pub upscaler_edits: Vec<(Upscaler, bool)>,
}

/// What the setup window came to ([`profile_for`]'s `pick`).
pub enum SetUp {
    /// The player set it up: the copy, and the modules' settings.
    Chosen(Settings),
    /// The player closed it or pressed Cancel: nothing to say, the program ends.
    Cancelled,
    /// No window could ask (no desktop, `--output`): the message how to set it up.
    NoWindow,
}

/// Exit status of a run whose setup the player closed: nothing failed.
pub const CANCELLED: i32 = 0;

/// The profile at `dir`'s profile.json for this run: read; written first when `set` gives a setting (the rest kept; a
/// new one `{"v":1,"name":"Default"}`), or when it names no copy and the player sets it up (`pick`: the builder's own
/// setup window, its copy and its optional modules, each kept under what `set` gives). The exit status and message it
/// stops with otherwise.
pub fn profile_for(dir: &Path, set: &Settings, pick: &dyn Fn() -> SetUp) -> Result<Profile, (i32, String)> {
    let failed = |e: build_core::Error| (FAILED, e.to_string());
    let had = Profile::read(dir).map_err(failed)?;
    let mut set = set.clone();
    let copy = match (set.game.clone(), had.as_ref().and_then(|p| p.game.clone())) {
        (Some(g), _) => Some(g),
        (None, Some(_)) => None,
        (None, None) => {
            let chosen = match pick() {
                SetUp::Chosen(c) if c.game.is_some() => Some(c),
                SetUp::Cancelled => return Err((CANCELLED, String::new())),
                _ => None,
            };
            let chosen = chosen.ok_or_else(|| {
                (
                    NOT_BUILT,
                    format!(
                        "Longshot isn't set up yet: the profile {} names no game files. Set it up with your launcher \
                         (RecompLauncher's Easy Setup), which builds it from your copy of the game, or build it once \
                         with longshot-builder build --profile <this profile> --game <your .nup, .nx or dump folder>.",
                        dir.display()
                    ),
                )
            })?;
            set.upscalers = set.upscalers.or(chosen.upscalers);
            set.licenses = set.licenses.or(chosen.licenses);
            set.language = set.language.or(chosen.language);
            set.prepare_shaders = set.prepare_shaders.or(chosen.prepare_shaders);
            set.streamline = set.streamline.or(chosen.streamline);
            set.streamline_license |= chosen.streamline_license;
            set.upscaler_edits.extend(chosen.upscaler_edits);
            chosen.game
        }
    };
    let (upscalers, licenses) = (set.upscalers.as_deref(), set.licenses.as_deref());
    // (the edit lock for the change, taken after the picker, which can stay open for minutes: the profile is read again
    // under it, so what the launcher or a mod tool wrote meanwhile is kept; launcher-profile's edit.rs)
    let _lock = launcher_profile::edit_lock(dir).map_err(|e| (FAILED, e.to_string()))?;
    let had = Profile::read(dir).map_err(failed)?;
    let mut p = had.clone().unwrap_or_default();
    if let Some(copy) = copy {
        // (checked before it is written: a launcher's or the player's path said plainly)
        build_driver::GameSource::from_path(&copy).map_err(failed)?;
        let copy = std::path::absolute(&copy).unwrap_or(copy);
        p = match had.clone() {
            Some(mut p) => {
                p.game = Some(copy);
                p
            }
            None => Profile::new(copy),
        };
    }
    if let Some(u) = upscalers {
        p.upscalers = u.to_vec();
    }
    for (u, on) in &set.upscaler_edits {
        p.upscalers.retain(|x| x != u);
        if *on {
            p.upscalers.push(*u);
        }
    }
    if !set.upscaler_edits.is_empty() {
        p.upscalers.sort_by_key(|u| [Upscaler::Dlss, Upscaler::Fsr4, Upscaler::Xess].iter().position(|a| a == u));
    }
    if let Some(l) = licenses {
        p.accept(l);
    }
    if let Some(l) = &set.language {
        p.language = Some(l.clone()).filter(|l| !l.is_empty());
    }
    if let Some(on) = set.prepare_shaders {
        p.prepare_shaders = on;
    }
    if let Some(on) = set.streamline {
        p.streamline = on;
    }
    if set.streamline_license {
        p.accept_streamline();
    }
    if had.as_ref() != Some(&p) {
        std::fs::create_dir_all(dir).map_err(|e| failed(build_core::Error::io(dir, e)))?;
        p.write(dir).map_err(failed)?;
    }
    // (its settings' folder made, so a launcher can write its settings there before the game's first start:
    // RecompLauncher's launcher.ini, launcher_profile::SETTINGS_LAUNCHER, in launcher_profile::SETTINGS_DIR; a folder
    // that cannot be made is the first start's to make)
    let _ = std::fs::create_dir_all(dir.join("settings"));
    Ok(p)
}

/// Profile `dir`'s game from RecompLauncher's earlier profile ([`build_driver::play::former_profile`]) when `dir` names
/// none: the earlier profile.json's copy, when it is still there. A profile with a game already is kept as it is.
pub fn seed_from_former(dir: &Path, get: &dyn Fn(&str) -> Option<String>) {
    let Some(former) = build_driver::play::former_profile(get) else { return };
    if std::path::absolute(&former).ok() == std::path::absolute(dir).ok() {
        return;
    }
    let had = Profile::read(dir).ok().flatten();
    if had.as_ref().is_some_and(|p| p.game.is_some()) {
        return;
    }
    let Ok(Some(old)) = Profile::read(&former) else { return };
    let Some(game) = old.game_in(&former).filter(|g| g.exists()) else { return };
    let _lock = match launcher_profile::edit_lock(dir) {
        Ok(l) => l,
        Err(_) => return,
    };
    // (read again under the lock: a profile that got a game meanwhile is kept)
    let mut p = match Profile::read(dir) {
        Ok(Some(p)) if p.game.is_some() => return,
        Ok(Some(p)) => p,
        Ok(None) => Profile { game: None, ..old.clone() },
        Err(_) => return,
    };
    p.game = Some(game);
    if std::fs::create_dir_all(dir).is_ok() {
        let _ = p.write(dir);
    }
}

/// main.rs's build or update with options `o`, said in a format on stdout and in the logs, every event told to an
/// observer when one is given: the error's text when it stopped.
pub type RunBuild = fn(&BuildOptions, Format, Option<build_core::report::Observer>, bool) -> Result<(), String>;

/// [`RunBuild`] with options `o` in `format`, shown to a person (progress.rs's [`crate::progress::UserUi`]) when this
/// run shows the builder's windows (output.rs): `text` first (a long build's sentence, when it is one), then each step and how far. The
/// error's text when it stopped (said by the caller).
pub fn shown_build(
    o: &BuildOptions,
    run_build: RunBuild,
    format: Format,
    text: Option<&str>,
    launching: bool,
    full: bool,
) -> Result<(), String> {
    use std::sync::{Arc, Mutex};
    let windows = crate::output::chosen().windows();
    let ui = Arc::new(Mutex::new(crate::progress::open()));
    let view = Mutex::new((crate::progress::BuildView::new(full, launching), None::<std::time::Instant>));
    if format != Format::Json
        && let Some(t) = text
    {
        let mut v = view.lock().unwrap_or_else(|p| p.into_inner());
        v.0.observe(
            &build_core::report::Event::Stage { stage: build_core::report::Stage::Start, text: t.into() },
            std::time::Instant::now(),
        );
        let shown = v.0.view(std::time::Instant::now());
        ui.lock().unwrap_or_else(|p| p.into_inner()).show(&shown);
    }
    let shown = ui.clone();
    // (the upscalers the build left out, said once it is done: after::left_out)
    let left_out = Arc::new(Mutex::new(Vec::<String>::new()));
    let noted = left_out.clone();
    let observer: build_core::report::Observer = Arc::new(move |e| {
        crate::after::build_event(e);
        if let build_core::report::Event::Warning { code: "upscaler_left_out", text } = e {
            noted.lock().unwrap_or_else(|p| p.into_inner()).push(text.clone());
        }
        if !windows {
            return;
        }
        // (the view as the launcher's progress page has it; shown at most four times a second, and at each stage)
        let now = std::time::Instant::now();
        let mut v = view.lock().unwrap_or_else(|p| p.into_inner());
        let (view, last) = &mut *v;
        let stage = matches!(e, build_core::report::Event::Stage { .. } | build_core::report::Event::Done { .. });
        if view.observe(e, now) && (stage || last.is_none_or(|l| now.duration_since(l).as_millis() >= 250)) {
            *last = Some(now);
            let p = view.view(now);
            shown.lock().unwrap_or_else(|p| p.into_inner()).show(&p);
        }
    });
    let done = run_build(o, format, Some(observer), launching);
    if done.is_ok() {
        ui.lock().unwrap_or_else(|p| p.into_inner()).done();
        crate::after::left_out(&left_out.lock().unwrap_or_else(|p| p.into_inner()));
    }
    done
}

/// What the player is told while the game folder is updated for `why` (`new_release`: built by another release),
/// or nothing for an update that is quick.
fn update_text(why: RebuildReason, new_release: bool) -> Option<&'static str> {
    match why {
        RebuildReason::NotBuilt | RebuildReason::Game | RebuildReason::Profile => Some(
            "Longshot is building the game (10 to 20 minutes the first time, less after). It starts by itself \
             when it's done.",
        ),
        _ if new_release => Some(
            "Longshot is building the game for this release (10 to 20 minutes the first time, less after). It \
             starts by itself when it's done.",
        ),
        RebuildReason::GameRequested | RebuildReason::Mods => Some(
            "Longshot is building the game again for your changes (a few minutes). It starts by itself when it's \
             done.",
        ),
        // (NVIDIA Streamline's runtime tried again after a build that left it out: its download, said)
        RebuildReason::Streamline => Some(
            "Longshot is getting NVIDIA's files for DLSS Frame Generation (a few minutes). The game starts by \
             itself when it's done.",
        ),
        // (an upscaler a build left out, its files on this PC now: built in)
        RebuildReason::Upscaler => Some(
            "Longshot is adding the upscaler whose files you added (a few minutes). The game starts by itself when \
             it's done.",
        ),
        // (an update that only prepares the shaders again: a driver update, another GPU. Minutes, said)
        RebuildReason::Shaders => Some(
            "Longshot is preparing the shaders for your graphics driver (a few minutes). The game starts by \
             itself when it's done.",
        ),
        RebuildReason::NoStamp | RebuildReason::Builder | RebuildReason::Repair => None,
    }
}

/// play.rs's [`Host`]: the update through main.rs's `run_build`, said as it goes; the game started and waited for.
struct Player<'a> {
    run_build: RunBuild,
    release: Option<&'a str>,
    builder: &'a str,
    /// More variables for the game ([`PlayRequest::env`] and the dev mods').
    env: &'a [(std::ffi::OsString, std::ffi::OsString)],
    /// The version folder.
    version: &'a Path,
    /// Pass the foreground grant on to the next start after a window restart.
    foreground_restart: bool,
    /// The game log of the last start, when it had one.
    last_log: Option<PathBuf>,
    /// `--benchmark`'s switches, until the start that runs it takes them.
    benchmark: Option<Vec<(&'static str, String)>>,
    /// That start, once it ended (its result is read from its log).
    benchmark_ran: Option<crate::benchmark::Ran>,
}

impl Host for Player<'_> {
    fn log(&mut self, text: &str) {
        crate::output::log(text);
    }

    fn update(&mut self, o: &BuildOptions, why: RebuildReason) -> Result<(), String> {
        // (a game folder current but for its shaders: the game starts at once and prepares them behind its own loading
        // screen, as it does after a build that left them to it. A launcher's play (`--output json`) prepares them here,
        // as its progress page shows)
        if why == RebuildReason::Shaders && crate::output::chosen() != crate::output::Output::Json {
            crate::output::log("the shaders are left to the game's start, behind its loading screen");
            return Ok(());
        }
        let mut o = o.clone();
        o.log = Some(o.out.join(LOG));
        // (a build that takes long: said, while it goes on. An update by the release that built the folder is quick)
        let built_by = Record::read(&o.out).ok().map(|r| r.builder);
        let new_release = matches!((built_by.as_deref(), self.release), (Some(by), Some(this)) if by != this);
        let text = update_text(why, new_release);
        crate::output::log(format!("updating the game folder: {}", why.why()));
        let kind = match why {
            RebuildReason::NotBuilt => crash::build_report::FIRST_BUILD,
            RebuildReason::Builder
            | RebuildReason::Shaders
            | RebuildReason::NoStamp
            | RebuildReason::Repair
            | RebuildReason::Streamline => crash::build_report::UPDATE,
            _ => crash::build_report::REBUILD,
        };
        crate::after::build_began(&o, kind);
        // (a first build: the builder window's progress page, as the launcher's; a rebuild: the small window's bar)
        let full = why == RebuildReason::NotBuilt;
        let done = shown_build(&o, self.run_build, crate::output::chosen().format(), text, true, full);
        crate::after::build_ended(&done, self.release, self.builder);
        done
    }

    fn play_anyway(&mut self, text: &str) -> bool {
        say(&format!("{text}\n\nThe game wasn't updated: Longshot starts the version you had."), true, true);
        true
    }

    fn start(
        &mut self,
        program: &Path,
        args: &[String],
        profile: &Path,
        again: bool,
    ) -> std::io::Result<play::Started> {
        let foreground = std::mem::take(&mut self.foreground_restart);
        let mut c = std::process::Command::new(program);
        let format = crate::output::chosen().format();
        let indexed = program.parent().and_then(|folder| {
            Record::read(folder).ok().or_else(|| {
                (folder.file_name().is_some_and(|name| name == "bin"))
                    .then(|| folder.parent().and_then(|parent| Record::read(parent).ok()))
                    .flatten()
            })
        });
        // (--output json: a launcher reads the events and shows the start-up itself, so the game shows its start-up
        // screen in the launcher's place when it can; never headless)
        let managed = format == Format::Json
            && !build_driver::env("HOS_HEADLESS").is_some_and(|value| !value.is_empty() && value != "0")
            && indexed.is_some_and(|record| record.features.iter().any(|name| name == "launcher_startup"));
        build_driver::shaders::configure_store(&mut c);
        c.args(args)
            .current_dir(program.parent().unwrap_or(Path::new(".")))
            .env(play::PROFILE_VAR, profile)
            // (the mod store: the profile's mods from sources, read through their records; the sandbox reads it)
            .env(play::MOD_STORE_VAR, play::mod_store())
            .envs(self.env.iter().map(|(k, v)| (k, v)));
        play::game_profile(&mut c, profile);
        // (a restart the game asked for: not a Safe start again, nor --set's settings, which were the first start's; but
        // --set's Headset entry stays, so a play in the headset comes back in it: play::set_kept_on_restart)
        // (read as the game reads it, its bytes not Unicode replaced: another entry's cannot lose the Headset's)
        if again {
            let kept = build_core::game_env::real(&c)(play::SET_VAR)
                .and_then(|value| play::set_kept_on_restart(&value.to_string_lossy()));
            for var in play::ONE_OFF_VARS {
                c.env_remove(var);
            }
            if let Some(kept) = kept {
                c.env(play::SET_VAR, kept);
            }
        }
        // (the benchmark: --benchmark's at its first start, else the menu's request, at any start: this start alone runs
        // it; benchmark.rs)
        let prepare = args.iter().any(|a| a == "--prepare-shaders");
        let benchmark = crate::benchmark::arm(&mut c, &mut self.benchmark, profile, prepare);
        if managed {
            c.env("LONGSHOT_LAUNCHER_STARTUP", "1");
        } else {
            c.env_remove("LONGSHOT_LAUNCHER_STARTUP");
        }
        // (the shader caches in the builder's cache, shared by every build of this translator on this driver)
        if let Some(dir) =
            build_driver::shaders::shared_dir(program.parent().unwrap_or(Path::new(".")), build_driver::env)
        {
            // (its last use and whose, for the cache's budget)
            build_driver::shaders::note_user(&dir, &crate::after::folder_of(program));
            c.env(build_driver::shaders::SHADER_CACHE_VAR, dir);
        }
        // (Windows: out of the builder's job, which ends what is in it with the builder; Linux: SIGTERM and SIGINT
        // passed on to it. Its process and start for its crash records; its out-of-memory watch: after.rs)
        // (the progress window closes as the game starts; the game opens its own)
        crate::after::ui().done();
        let started = crash::store::now();
        // (the game's log file, the builder's at every start but a --prepare-shaders run: the runs before turned over,
        // everything the game writes to its stderr copied into it and to the builder's own stderr, each line without
        // the player's home folder and name: the game logs raw; build_core::game_log)
        let log_dir = build_core::game_layout::diagnostics(&crate::after::folder_of(program)).join("logs");
        // (its tail halves in the profile's builder/ folder, which nothing grants the game)
        let tails = launcher_profile::Layout::new(profile).builder_state().join("logs");
        let log = (!args.iter().any(|a| a == "--prepare-shaders"))
            .then(|| build_core::game_log::open(&log_dir, &tails))
            .flatten();
        self.last_log = log.as_ref().map(|(path, _)| path.clone());
        let nowhere = build_core::game_log::nowhere();
        // (with a log file or without one: every start's stderr goes through the redacting relay)
        let stderr_tee = redacting_tee(log.map(|(_, file)| file), &tails, nowhere);
        // (a benchmark start's result and stopped lines, from this child's own stream: the log file it shares with any
        // other start of the folder (another profile's) may be another run's by the time it is read)
        let benchmark_lines = stderr_tee.as_ref().filter(|_| benchmark).map(|t| t.keep_lines(crate::benchmark::TAG));
        let block = crash_block(crate::output::log);
        // (the channel to the builder: its game ends given to this one child, the builder's served on a thread)
        let mut channel = self.open_channel(&mut c, profile);
        let mut run = None;
        // (Linux: the screen saver held off and GameMode told, for the game, which has no session bus of its own)
        #[cfg(target_os = "linux")]
        let mut playing = None;
        let reporter = build_core::report::Reporter::stdout(format);
        let json_output = (format == Format::Json).then(|| json_output::Output::attach(&mut c)).transpose()?;
        if managed {
            // A child can report immediately, so establish the startup phase before spawn.
            reporter.send(build_core::report::Event::GameStarting);
        }
        let start = channel.as_ref().map(|ch| ch.passed.start.clone());
        let status = build_core::run_game_with(
            &mut c,
            &mut |pid| {
                if modhook::packs::parent(profile).is_some() {
                    let folder = crate::after::folder_of(program);
                    let stamp = folder.file_name().and_then(|s| s.to_str()).unwrap_or("default");
                    if let Err(e) = modhook::packs::remember(profile, self.version, stamp, true) {
                        tracing::warn!("could not record pack build: {e}");
                    }
                }
                if foreground {
                    build_core::allow_game_foreground(pid);
                }
                // (before the watch starts anything)
                if let Some(ch) = &mut channel {
                    ch.started(pid);
                }
                reporter.send(build_core::report::Event::GameStarted);
                run = Some((pid, crate::after::watch(pid)));
                #[cfg(target_os = "linux")]
                {
                    playing = build_core::session_bus::Playing::start(pid);
                }
            },
            block.as_ref(),
            start.as_ref(),
        );
        #[cfg(target_os = "linux")]
        drop(playing);
        let framegen_for_run = framegen_set_for_run(&c);
        drop(c);
        if let Some(output) = json_output {
            output.finish();
        }
        let status = match status {
            Ok(s) => s,
            Err(e) => {
                if let Some(ch) = channel {
                    ch.end();
                }
                return Err(e);
            }
        };
        let (restart, settled) = channel.map_or_else(|| (Default::default(), true), GameChannel::end_settled);
        self.foreground_restart = restart.foreground;
        // (the log finished: the crash record and its report read it whole)
        drop(stderr_tee);
        if let Some((pid, watch)) = run {
            let mut paths = crate::after::paths(&crate::after::folder_of(program), profile);
            paths.keep_settings = !settled;
            paths.framegen_for_run = framegen_for_run;
            let end = block.as_ref().map(build_core::crash_block::Block::end).unwrap_or_default();
            crate::after::after_game(&paths, pid, started, status, watch.oom(), end);
        }
        if benchmark {
            self.benchmark_ran = Some(crate::benchmark::Ran {
                log: self.last_log.clone(),
                lines: benchmark_lines.map(|k| k.text()),
                status: exit_status(status),
            });
        }
        Ok(play::Started { status: exit_status(status), restart: restart.action })
    }

    fn too_many_restarts(&mut self) {
        say(
            &format!(
                "The game asked to be built again {} times in a row. Longshot doesn't start it again: check your \
                 mods, then start Longshot again.",
                play::MAX_RESTARTS + 1
            ),
            true,
            true,
        );
    }
}

/// The crash block of one start: a crashing game writes its numbers there and waits; the builder reads the game from
/// outside and writes the record after the run (build_core::crash_block, crash::record). None when it can't be made,
/// said through `say`: a crash is then not recorded.
pub(crate) fn crash_block(say: impl FnOnce(String)) -> Option<build_core::crash_block::Block> {
    build_core::crash_block::Block::new()
        .map_err(|e| say(format!("the crash block could not be made ({e}): a crash is not recorded")))
        .ok()
}

/// The game's standard error relayed through the builder until dropped, each line without the player's home folder and
/// name (the game logs raw: build_core::game_log::StderrTee, crash::redact), into `file` when there is one: every start
/// of the game, `play`'s and `longshot-builder game`'s.
pub(crate) fn redacting_tee(
    file: Option<std::fs::File>,
    tails: &Path,
    nowhere: bool,
) -> Option<build_core::game_log::StderrTee> {
    let who = crash::redact::Who::here();
    build_core::game_log::StderrTee::new(file, tails, nowhere, Box::new(move |l| who.redact_bytes(l)))
}

/// The command line and the game's extra environment of `req` ([`PlayRequest`]): the profile, the game's arguments after
/// a `--` (the builder reads none of them), and [`play::DEV_MODS_VAR`] for the extra mod folders. The reason when a
/// folder or an argument can't be said.
pub fn request(req: PlayRequest) -> Result<(Vec<String>, modhook::Env), String> {
    let profile = req
        .profile
        .to_str()
        .ok_or_else(|| format!("the profile folder {} is not named in Unicode", req.profile.display()))?;
    let mut args = if let Some(parent) = modhook::packs::parent(&req.profile) {
        vec![
            "--profile".to_string(),
            parent.to_string_lossy().into_owned(),
            "--modpack".to_string(),
            req.profile.file_name().unwrap_or_default().to_string_lossy().into_owned(),
            "--".to_string(),
        ]
    } else {
        vec!["--profile".to_string(), profile.to_string(), "--".to_string()]
    };
    for a in req.game_args {
        args.push(a.into_string().map_err(|a| format!("the game's argument {a:?} is not Unicode"))?);
    }
    let mut env = req.env;
    if !req.extra_mod_dirs.is_empty() {
        env.retain(|(k, _)| k != play::DEV_MODS_VAR);
        env.push((play::DEV_MODS_VAR.into(), modhook::dev_mods_value(&req.extra_mod_dirs)?));
    }
    Ok((args, env))
}

/// [`build_driver::modhook::BuilderCx::confirm`] in this builder: the player asked in the builder's own window (`--output
/// user`), and true only when they accepted there. With no window possible it says why and declines.
pub fn confirm(c: &modhook::Confirmation) -> bool {
    let output = crate::output::chosen();
    let why = if !output.windows() {
        "a window is needed to ask the player (no --output, a desktop there)".to_string()
    } else {
        let facts: Vec<(&str, &str)> = c.facts.iter().map(|(k, v)| (k.as_str(), v.as_str())).collect();
        let lines = [c.body.as_str()];
        let asked = ui::Confirm { title: &c.title, lines: &lines, facts: &facts, accept: "Accept", decline: "Decline" };
        match crate::after::ui().confirm(&asked) {
            Ok(accepted) => return accepted,
            Err(e) => e.to_string(),
        }
    };
    crate::output::log(format!("\"{}\" declined: {why}", c.title));
    if output == crate::output::Output::Json {
        build_core::report::Reporter::stdout(Format::Json).warn("confirm_declined", format!("{}: {why}", c.title));
    }
    false
}

/// Whether the game `cmd` starts has frame generation set for this run alone, so that the settings file's rows are not
/// what it ran with: `RX_VK_FRAMEGEN=0` or `LONGSHOT_SET` in its environment, `--set` or a `--settings` file among its
/// arguments. Known from what the builder starts, whenever the game then stops.
fn framegen_set_for_run(cmd: &std::process::Command) -> bool {
    // (the entries read as the game reads them)
    let sets = |v: &str| {
        api::settings::run_entries::parse(v).0.keys().any(|(id, key)| {
            id == "system/graphics" && matches!(key.as_str(), "frame_generation" | "frame_generation_multiplier")
        })
    };
    let env = build_core::game_env::effective(cmd).into_iter().any(|(name, value)| {
        (build_core::game_env::same_name(&name, "RX_VK_FRAMEGEN") && value.trim() == "0")
            || (build_core::game_env::same_name(&name, "LONGSHOT_SET") && sets(&value))
    });
    if env {
        return true;
    }
    let cwd = build_core::game_env::cwd_of(cmd);
    // (a plain file only: a pipe would hold the builder after the game has ended)
    let file = |path: &str| {
        let path = cwd.join(path);
        std::fs::metadata(&path).is_ok_and(|m| m.is_file())
            && std::fs::read_to_string(&path).is_ok_and(|t| crash::names_frame_generation(&t))
    };
    let mut args = cmd.get_args().filter_map(std::ffi::OsStr::to_str);
    while let Some(a) = args.next() {
        let found = match a.split_once('=') {
            Some(("--set", v)) => sets(v),
            Some(("--settings", v)) => file(v),
            _ if a == "--set" => args.next().is_some_and(sets),
            _ if a == "--settings" => args.next().is_some_and(file),
            _ => false,
        };
        if found {
            return true;
        }
    }
    false
}

/// How long the serving thread's end is waited for, and how much longer while a write may still be going.
const SERVED_SOON: std::time::Duration = std::time::Duration::from_millis(500);
const SERVED_LATE: std::time::Duration = std::time::Duration::from_secs(10);

/// Whether the serving thread said its end within `soon`, or `late` after it.
fn wait_served<T>(served: &std::sync::mpsc::Receiver<T>, soon: std::time::Duration, late: std::time::Duration) -> bool {
    served.recv_timeout(soon).or_else(|_| served.recv_timeout(late)).is_ok()
}

/// The channel to the game being started, until it ends ([`open_channel`]).
pub(crate) struct GameChannel {
    /// The game's ends, until it is started.
    pub(crate) child: Option<build_core::channel::ChildEnd>,
    stop: std::sync::Arc<std::sync::atomic::AtomicBool>,
    /// Set by the serving thread at `restart` (read here, not from its end, which may not come).
    restart: build_driver::channel::RestartAsk,
    served: std::sync::mpsc::Receiver<build_driver::channel::Served>,
    /// The game's process id, set once it is started (the broker's `save_download` on Windows).
    pub(crate) passed: build_core::channel::Passed,
}

impl GameChannel {
    /// The game is started as `pid`: the builder's copies of its ends closed, so that the game's closing is the end of
    /// the stream, and its process id passed on.
    pub(crate) fn started(&mut self, pid: u32) {
        self.child = None;
        self.passed.pid.store(pid, std::sync::atomic::Ordering::SeqCst);
    }

    /// The game ended: nothing more is served. What it asked of its next start (`restart`).
    pub(crate) fn end(self) -> build_driver::channel::RestartRequest {
        self.end_settled().0
    }

    /// [`GameChannel::end`], and whether the serving thread ended: it writes the settings the game last gave as it does,
    /// so only then is the settings file the builder's alone.
    fn end_settled(self) -> (build_driver::channel::RestartRequest, bool) {
        self.stop.store(true, std::sync::atomic::Ordering::SeqCst);
        drop(self.child);
        // (the thread ends with the game's end of the pipe, which closed with it; one that something else holds open is
        // left, not waited for long. The restart is the shared flag's either way)
        let settled = wait_served(&self.served, SERVED_SOON, SERVED_LATE);
        let restart = self.restart.get();
        match restart.action {
            build_driver::channel::Restart::Build => crate::output::log("the game asked to be built again"),
            build_driver::channel::Restart::Start => crate::output::log("the game asked to be started again"),
            build_driver::channel::Restart::No => {}
        }
        (restart, settled)
    }
}

impl Player<'_> {
    /// [`open_channel`] for the game this play starts: only this builder's game's `hello` taken.
    fn open_channel(&self, cmd: &mut std::process::Command, profile: &Path) -> Option<GameChannel> {
        open_channel(cmd, profile, self.version, self.builder, false)
    }
}

/// A channel for the game `cmd` starts, served on a thread with every op the builder has (build_driver::channel::serve:
/// a play's and `longshot-builder game`'s alike, so a developer's run is served as a player's is): its ends in `cmd`'s
/// environment ([`build_core::channel`]). `profile` the profile the game plays, `version` the version folder, `builder`
/// this builder's stamp; `any_stamp`, any game's `hello` taken (`game`'s). None when the pipes can't be made (the game
/// plays without it).
pub(crate) fn open_channel(
    cmd: &mut std::process::Command,
    profile: &Path,
    version: &Path,
    builder: &str,
    any_stamp: bool,
) -> Option<GameChannel> {
    use std::sync::{Arc, atomic::AtomicBool};
    let (server, child) = match build_core::channel::open() {
        Ok(p) => p,
        Err(e) => {
            crate::output::log(format!("no channel to the game: {e}"));
            return None;
        }
    };
    child.prepare(cmd);
    // (the game's environment finished first: the file of switches' lines and the profile's start slot, from which the
    // control bridge's endpoint is read; the game reads no file of switches itself. Its notes on the builder's stderr,
    // which play's tee copies into the game's log)
    build_core::game_env::apply_said(cmd);
    let output = crate::output::chosen();
    let cfg = build_driver::channel::Config {
        profile: profile.to_path_buf(),
        version: version.to_path_buf(),
        cache: build_driver::layout::cache_root(build_driver::env_os),
        output,
        confirm: std::sync::Arc::new(confirm),
        builder: builder.to_string(),
        // (the game folder: the program's, or the one above its bin/)
        game: Path::new(cmd.get_program())
            .parent()
            .map(|d| if d.file_name().is_some_and(|n| n == "bin") { d.parent().unwrap_or(d) } else { d }.to_path_buf()),
        restart: build_driver::channel::RestartAsk::default(),
        passed: build_core::channel::Passed::default(),
        // (the control bridge's endpoint, the builder's: HOS_CONTROL as the game would be given it; the game takes
        // its clients on the channel and listens nowhere itself)
        control: build_core::control::take_over(cmd),
        // (what the game is started with, for the Bug report's switches: build_driver::bug_report)
        switches: build_core::game_env::effective(cmd),
        any_stamp,
    };
    // (what the builder decides before the sandbox, said in hello: the settings file; the sandbox adds its part when
    // it starts the game, build_core::run_game_with)
    *cfg.passed.start.lock().unwrap_or_else(std::sync::PoisonError::into_inner) = build_core::channel::Start::of(cmd);
    let restart = cfg.restart.clone();
    let passed = cfg.passed.clone();
    let stop = Arc::new(AtomicBool::new(false));
    let (tx, served) = std::sync::mpsc::channel();
    let s = stop.clone();
    // (Linux: an fd the game sends beside a request kept for the op that takes it; the builder's end, for one it
    // sends beside a message)
    #[cfg(unix)]
    {
        use std::os::fd::AsRawFd;
        passed.out_fd.store(server.writer.as_raw_fd(), std::sync::atomic::Ordering::SeqCst);
    }
    #[cfg(unix)]
    let reader = build_core::channel::PassReader::new(server.reader, passed.clone());
    #[cfg(not(unix))]
    let reader = server.reader;
    let spawned = std::thread::Builder::new().name("game-channel".into()).spawn(move || {
        let _ = tx.send(build_driver::channel::serve(cfg, reader, server.writer, &s));
    });
    spawned.ok()?;
    Some(GameChannel { child: Some(child), stop, restart, served, passed })
}

/// A process's exit status as a number: its code; on Linux 128 and the signal that ended it, as a shell says.
fn exit_status(s: std::process::ExitStatus) -> i32 {
    #[cfg(unix)]
    if let Some(sig) = std::os::unix::process::ExitStatusExt::signal(&s) {
        return 128 + sig;
    }
    s.code().unwrap_or(FAILED)
}

/// Plays with `args`, the program at `exe`: `run_build` builds or updates (main.rs's, said in its format on stdout and
/// in the logs; the error's text when it stopped), `release` is the release this program carries, `builder` its
/// stamp (main.rs's `builder_stamp`). The exit status (the game's, when it ran).
pub fn run(exe: &Path, args: &[String], run_build: RunBuild, release: Option<&str>, builder: &str) -> i32 {
    run_with(exe, args, run_build, release, builder, &[])
}

/// [`run`] with `env` given to the game besides its own (a dev run's: [`request`]).
pub fn run_with(
    exe: &Path,
    args: &[String],
    run_build: RunBuild,
    release: Option<&str>,
    builder: &str,
    env: &[(std::ffi::OsString, std::ffi::OsString)],
) -> i32 {
    let t = std::time::Instant::now();
    let mut args = args.to_vec();
    let json = crate::output::json_requested(&args);
    match crate::output::take(&mut args) {
        Ok(asked) => crate::output::set(asked),
        Err(why) => {
            let _ = crate::usage_error(why, json);
            return 2;
        }
    };
    crate::after::take_statistics(&mut args);
    // (an explicit file of switches (HOS_ENV_FILE) read now, before anything below can say an error in a window: its
    // HOS_HEADLESS counts from here; the profile's own file is read once the profile is known)
    {
        // (read for HOS_HEADLESS alone: the file's other switches are taken once the profile is known, below)
        let cwd = std::env::current_dir().unwrap_or_default();
        let early = build_core::game_env::resolve(&|k| std::env::var_os(k), &cwd, None).set;
        let from_file =
            |k: &str| early.iter().find(|(n, _)| build_core::game_env::same_name(n, k)).map(|(_, v)| v.clone());
        crate::output::headless_from_switches(&|k| std::env::var(k).ok().or_else(|| from_file(k)));
    }
    // (--safe-start: this play's game starts no mod, LONGSHOT_SAFE_START=1, the Mod API's game side)
    let mut env = env.to_vec();
    if crate::after::take_flag_before_dashes(&mut args, "--safe-start") {
        env.push((play::SAFE_START_VAR.into(), "1".into()));
    }
    // (--set <mod id>:<key>=<value>, repeated: those settings for this play alone, LONGSHOT_SET; a comma of a value as \,)
    let sets = crate::after::take_values_before_dashes(&mut args, "--set");
    if !sets.is_empty() {
        let joined = sets.iter().map(|s| s.replace(',', "\\,")).collect::<Vec<_>>().join(",");
        env.retain(|(k, _)| k != play::SET_VAR);
        env.push((play::SET_VAR.into(), joined.into()));
    }
    // (--benchmark [--passes N] [--preset P] [--benchmark-out FILE]: the game's built-in benchmark, LONGSHOT_BENCHMARK=cli; its result
    // read from the run's log after the game ends: benchmark.rs)
    let benchmark = match crate::benchmark::take_args(&mut args) {
        Ok(b) => b,
        Err(why) => {
            let _ = crate::usage_error(why, json);
            return 2;
        }
    };
    // (its switches given to its start alone, by Player::start: never to a restart)
    let benchmark_vars = benchmark.as_ref().map(|b| {
        let set = env
            .iter()
            .find(|(k, _)| k == play::SET_VAR)
            .map(|(_, v)| v.clone())
            .or_else(|| std::env::var_os(play::SET_VAR));
        crate::benchmark::vars("cli", b.passes, b.preset, set.as_deref())
    });
    // A directly launched portable version reads the same NFC tags as its launcher.
    if let Some((data, _)) = exe.parent().and_then(build_driver::layout::portable_launcher_folders)
        && !env.iter().any(|(k, _)| k == "LONGSHOT_NFC_DIR")
        && build_driver::env_os("LONGSHOT_NFC_DIR").is_none_or(|v| v.is_empty())
    {
        let old = data.join(".local/share/longshot/nfc");
        let tags = if cfg!(unix) && old.is_dir() { old } else { data.join("nfc") };
        env.push(("LONGSHOT_NFC_DIR".into(), tags.into_os_string()));
    }
    let env = env.as_slice();
    crate::after::set_builder(release, builder);
    let PlayArgs { profile, modpack, builds_dir, rest } = split_args(&args);
    if let Some(dir) = builds_dir {
        if dir.is_empty() {
            say("--builds-dir needs a directory.", true, true);
            return FAILED;
        }
        build_driver::set_flag(play::BUILDS_DIR_VAR, &dir);
    }
    let resolved = match resolve_profile(exe, profile.as_deref()) {
        Ok(r) => r,
        Err(error) => {
            say(&error, true, true);
            return FAILED;
        }
    };
    if let Some((cache, _)) = &resolved.managed {
        build_driver::set_flag("LONGSHOT_CACHE", &cache.to_string_lossy());
    }
    let version = exe.parent().unwrap_or(Path::new(".")).to_path_buf();
    let upscalers = resolved.upscalers(&version);
    let profile = resolved.dir;
    // (the file of switches is the builder's too: HOS_ENV_FILE's, else the profile's longshot_env.txt, answers the
    // builder's own switches, the build's included, as it answers the game's: build_driver::env)
    let real = |k: &str| match k {
        launcher_profile::SWITCH => Some(profile.clone().into_os_string()),
        _ => env.iter().find(|(n, _)| n == k).map(|(_, v)| v.clone()).or_else(|| std::env::var_os(k)),
    };
    build_driver::use_switches_file(&real, &std::env::current_dir().unwrap_or_default(), None);
    // (HOS_HEADLESS from that file too: no window for a run its switches say nobody looks at)
    crate::output::headless_from_switches(&|k| build_driver::env(k));
    // (one copy per profile: held while it builds and while the game runs; a second start, or a build of it, stops
    // here: single.rs)
    let _held = match crate::single::hold(&profile) {
        Ok(held) => held,
        Err(status) => return status,
    };
    // (a person looking: the builder's setup window, the player's .nup and the optional modules)
    let pick = || crate::after::setup(&version, upscalers.as_deref());
    // (RecompLauncher without Easy Setup starts the program with no prepare step: an install set up under the earlier
    // profile, `{config}/Longshot`, names its copy there only)
    seed_from_former(&profile, &|k| std::env::var(k).ok());
    let mut p = match profile_for(&profile, &Settings::default(), &pick) {
        Ok(p) => p,
        Err((CANCELLED, _)) => return CANCELLED,
        Err((status, text)) => {
            say(&text, true, true);
            return status;
        }
    };
    // (the copy the profile names gone (moved, renamed, its drive not there): said before anything reads it, and in
    // the builder's windows chosen again, the profile's other choices kept)
    if let Some(game) = p.game_in(&profile)
        && !game.exists()
    {
        match crate::after::game_missing(&version, &game, &p, upscalers.as_deref()) {
            SetUp::Chosen(set) => match profile_for(&profile, &set, &|| SetUp::NoWindow) {
                Ok(q) => p = q,
                Err((status, text)) => {
                    say(&text, true, true);
                    return status;
                }
            },
            SetUp::Cancelled => return CANCELLED,
            SetUp::NoWindow => {
                say(&crate::after::missing_text(&game), true, false);
                return FAILED;
            }
        }
    }
    if let Some(modules) = upscalers {
        p.upscalers = modules;
    }
    let profile = if let Some(name) = modpack {
        match modhook::packs::resolve(&profile, &name) {
            Ok(dir) => dir,
            Err(e) => {
                say(&e.to_string(), true, true);
                return FAILED;
            }
        }
    } else {
        profile
    };
    if modhook::packs::parent(&profile).is_some()
        && !env.iter().any(|(key, _)| key == play::SAFE_START_VAR)
        && let Err(why) = check_pack(&version, &profile)
    {
        say(&why, true, true);
        return FAILED;
    }
    // (a crash record of an earlier run nobody showed: shown first)
    for folder in crate::after::game_folders(&version) {
        crate::after::at_start(&crate::after::paths(&folder, &profile));
    }
    let mut host = Player {
        run_build,
        release,
        builder,
        env,
        version: &version,
        foreground_restart: false,
        last_log: None,
        benchmark: benchmark_vars,
        benchmark_ran: None,
    };
    let mut first = true;
    let mut checked = |stale: Option<RebuildReason>, took: std::time::Duration| {
        // (the first check's time from this program's start: longshot.json read and checked)
        let since = if std::mem::take(&mut first) { t.elapsed() } else { took };
        let said = stale.map_or("up to date", |s| s.why());
        let elapsed_ms = since.as_secs_f64() * 1000.0;
        tracing::info!(
            code = "fast_check",
            elapsed_ms,
            rebuild = stale.is_some(),
            reason = said,
            "fast check: {said} ({elapsed_ms:.1} ms)"
        );
        build_core::report::Reporter::stdout(crate::output::chosen().format())
            .send(build_core::report::Event::PlayPlan { rebuild: stale.map(RebuildReason::why) });
    };
    let mut played_through = false;
    let status = match play::play(&version, &profile, &p, builder, &rest, &build_driver::env, &mut host, &mut checked) {
        Played::Exited(status) => {
            played_through = true;
            status
        }
        Played::UpdateFailed(text) => {
            say(&text, true, true);
            FAILED
        }
        Played::ProfileUnusable(text) => {
            say(&text, true, true);
            if crate::output::chosen().format() != build_core::report::Format::Text {
                build_core::report::Reporter::stdout(crate::output::chosen().format())
                    .error(&build_core::Error::player("profile_unwritable", text.clone()));
            }
            FAILED
        }
        Played::SavesBusy(text) => {
            say(&text, true, true);
            if crate::output::chosen().format() != build_core::report::Format::Text {
                build_core::report::Reporter::stdout(crate::output::chosen().format())
                    .error(&build_core::Error::player("saves_busy", text.clone()));
            }
            FAILED
        }
        Played::StartFailed(why) => {
            say(&format!("Longshot could not start the game {why}."), true, true);
            FAILED
        }
    };
    // (the cache's budget, at most once an hour at play's end; a build's end prunes every time: build_driver::storage)
    let said = if crate::output::chosen() == crate::output::Output::Json {
        build_core::report::Reporter::stdout(Format::Json)
    } else {
        build_core::report::Reporter::to(Format::Text, Box::new(std::io::stderr()))
    };
    build_driver::storage::prune_if_due(&said);
    crate::after::wait_sent();
    // (the benchmark's result, from its start's log, in play's output format; a play that never ended a game had none)
    match &benchmark {
        Some(b) => crate::benchmark::report(
            b,
            host.benchmark_ran.as_ref().filter(|_| played_through),
            crate::output::chosen().format(),
            Box::new(std::io::stdout()),
        ),
        None => status,
    }
}

/// The same check as the launcher's version picker, using the selected builder and store.
pub(crate) fn check_pack(version: &Path, dir: &Path) -> Result<(), String> {
    let cx = modhook::BuilderCx::resolve(
        version,
        Some(dir),
        build_driver::layout::cache_root(build_driver::env_os),
        modhook::Output::Text,
        &|_| std::process::ExitCode::FAILURE,
        &|_| false,
    );
    build_driver::read::source_mods_whole(&cx.cache_dir, dir, &mut |line| eprintln!("{line}"))
        .map_err(|e| e.to_string())?;
    modhook::with_modtool(&cx, |m| modhook::packs::require_fit(m).map_err(|e| e.to_string()))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn words(s: &str) -> Vec<String> {
        s.split_whitespace().map(String::from).collect()
    }

    /// What the player reads while the game folder is updated: sentences, a space between their words, never a run of
    /// them (a string continued on the next line without its `\` keeps the indentation).
    #[test]
    fn the_update_s_text_has_one_space_between_its_words() {
        use RebuildReason as R;
        let every = [
            R::NotBuilt,
            R::NoStamp,
            R::Builder,
            R::Profile,
            R::Game,
            R::Mods,
            R::Shaders,
            R::GameRequested,
            R::Repair,
            R::Streamline,
        ];
        for why in every {
            for new_release in [false, true] {
                if let Some(text) = update_text(why, new_release) {
                    assert!(!text.contains("  ") && text.ends_with('.'), "{why:?}: {text:?}");
                }
            }
        }
    }

    /// A folder of the test's own, under the target folder.
    fn scratch(name: &str) -> PathBuf {
        // (whole, as the code under test makes a path: Windows' resolves the `..`, Unix's keeps it)
        let d = std::path::absolute(
            Path::new(env!("CARGO_MANIFEST_DIR"))
                .join("../../../target/test-scratch")
                .join(format!("play-{name}-{}", std::process::id())),
        )
        .unwrap();
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    #[test]
    fn it_plays_by_its_name_or_play_or_in_a_version_folder() {
        let named = Path::new("/i/Longshot.exe");
        assert_eq!(wanted(named, &[]), Some(vec![]), "no arguments: RecompLauncher's Play, a shortcut, Steam");
        assert_eq!(wanted(Path::new("/i/Longshot"), &words("--fullscreen")), Some(words("--fullscreen")));
        assert_eq!(wanted(Path::new("/i/longshot.EXE"), &[]), Some(vec![]), "Windows' names are any case");
        assert_eq!(wanted(Path::new("/i/Longshot.x86_64"), &[]), Some(vec![]), "an older install's Linux name");
        assert_eq!(wanted(named, &words("build --profile /p --game g")), None, "recomplauncher.json's prepare");
        assert_eq!(wanted(named, &words("--version")), None);
        assert_eq!(wanted(Path::new("/i/longshot-builder"), &[]), None, "the builder's own name: its usage");
        assert_eq!(wanted(Path::new("/i/longshot-builder"), &words("play --profile p")), Some(words("--profile p")));
        assert_eq!(wanted(Path::new("/i/Longshot/longshot"), &[]), None, "the game's program is not this");
        // (any name, in a version folder: no arguments plays; --profile plays anywhere)
        let d = scratch("wanted");
        let exe = d.join("longshot-builder");
        assert_eq!(wanted(&exe, &[]), None);
        std::fs::create_dir_all(d.join(play::BUILDS)).unwrap();
        assert_eq!(wanted(&exe, &[]), Some(vec![]));
        assert_eq!(wanted(&exe, &words("build --profile p")), None, "a command is still one");
        for line in ["--profile /p/ann -- -w", "--profile=/p/ann"] {
            assert_eq!(wanted(Path::new("/b/longshot-builder"), &words(line)), Some(words(line)), "{line}");
        }
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn its_own_options_are_taken_and_the_rest_goes_to_the_game() {
        let play = |profile: Option<&str>, rest: &str| PlayArgs {
            profile: profile.map(String::from),
            modpack: None,
            rest: words(rest),
            ..PlayArgs::default()
        };
        assert_eq!(split_args(&words("--profile /p/ann -w")), play(Some("/p/ann"), "-w"));
        assert_eq!(split_args(&words("-w --profile=p-0123abcd")), play(Some("p-0123abcd"), "-w"));
        assert_eq!(split_args(&words("--gamepad 1")), play(None, "--gamepad 1"));
        assert_eq!(split_args(&[]), PlayArgs::default());
        assert_eq!(
            split_args(&words("--builds-dir output -- -w")),
            PlayArgs { builds_dir: Some("output".into()), rest: words("-w"), ..PlayArgs::default() }
        );
        // (no settings of play's own: the profile's; a --game or --upscaler is the game's)
        assert_eq!(split_args(&words("--game g --upscaler dlss")), play(None, "--game g --upscaler dlss"));
        // (the game's hand-over: its arguments after --, any of them the game's)
        assert_eq!(
            split_args(&words("-- --fullscreen --game x --profile y --")),
            play(None, "--fullscreen --game x --profile y --")
        );
        let exe = Path::new("/v/Longshot.exe");
        assert_eq!(places(exe, None), (PathBuf::from("/v"), play::default_profile(Path::new("/v"))));
        assert!(places(exe, Some(Path::new("rel"))).1.is_absolute());
        // (an id is a folder's name without launcher-instance.json beside the program)
        assert!(is_profile_id("default") && is_profile_id("p-0123abcd"));
        assert!(!is_profile_id("p-0123ABCD") && !is_profile_id("../p-0123abcd") && !is_profile_id("p-123"));
        let r = resolve_profile(Path::new("/nowhere/longshot-builder"), Some("p-0123abcd")).unwrap();
        assert_eq!((r.dir.ends_with("p-0123abcd"), r.managed), (true, None));
    }

    #[test]
    fn a_play_request_is_the_profile_the_games_arguments_after_a_dash_dash_and_the_dev_mods_variable() {
        let req = PlayRequest {
            profile: "/p/ann".into(),
            extra_mod_dirs: vec!["/m/a".into(), "/m/b".into()],
            game_args: vec!["--fullscreen".into(), "--profile".into()],
            env: vec![("A".into(), "1".into()), (play::DEV_MODS_VAR.into(), "old".into())],
        };
        let (args, env) = request(req).unwrap();
        assert_eq!(args, words("--profile /p/ann -- --fullscreen --profile"));
        // (the game's own --profile stays the game's)
        assert_eq!(split_args(&args).rest, words("--fullscreen --profile"));
        let joined = modhook::dev_mods_value(&["/m/a".into(), "/m/b".into()]).unwrap();
        assert_eq!(env, vec![("A".into(), "1".into()), (play::DEV_MODS_VAR.into(), joined)]);
        let none = request(PlayRequest { profile: "/p".into(), ..PlayRequest::default() }).unwrap();
        assert_eq!(none, (words("--profile /p --"), vec![]), "no extras: no variable");
    }

    #[test]
    fn a_change_made_while_the_picker_is_open_is_kept() {
        // (the picker can stay open for minutes, and the launcher or a mod tool edits profile.json meanwhile under the
        // edit lock: what profile_for writes comes from the profile read again under that lock, not before the pick)
        let d = scratch("picker-meanwhile");
        let prof = d.join("profile");
        let nup = d.join("Game.nup");
        std::fs::write(&nup, b"nup").unwrap();
        std::fs::create_dir_all(&prof).unwrap();
        std::fs::write(prof.join(play::PROFILE_FILE), r#"{"v":1,"name":"Bo","mods":[]}"#).unwrap();
        let nvidia = build_driver::runtimes::Vendor::Nvidia;
        let meanwhile = || {
            let _lock = launcher_profile::edit_lock(&prof).unwrap();
            let mut p = Profile::read(&prof).unwrap().unwrap();
            p.accept(&[nvidia]);
            p.write(&prof).unwrap();
            SetUp::Chosen(Settings { game: Some(nup.clone()), ..Settings::default() })
        };
        let p = profile_for(&prof, &Settings::default(), &meanwhile).unwrap();
        assert_eq!(p.game.as_deref(), Some(nup.as_path()));
        assert_eq!(p.licenses(), [nvidia], "the licence accepted while the picker was open");
        assert_eq!(Profile::read(&prof).unwrap().unwrap().licenses(), [nvidia]);
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn a_first_run_writes_the_profile_from_the_copy_given_or_chosen() {
        let d = scratch("first-run");
        let prof = d.join("profile");
        let nup = d.join("Game.nup");
        std::fs::write(&nup, b"nup").unwrap();
        let none = || SetUp::NoWindow;
        // (nothing given, nothing chosen: not built, said)
        let (status, text) = profile_for(&prof, &Settings::default(), &none).unwrap_err();
        assert_eq!(status, NOT_BUILT);
        assert!(text.contains("Easy Setup") && text.contains("--game"), "{text}");
        let set = |game: Option<&Path>, ups: Option<&[Upscaler]>| Settings {
            game: game.map(Path::to_path_buf),
            upscalers: ups.map(<[Upscaler]>::to_vec),
            ..Settings::default()
        };
        assert!(!prof.join(play::PROFILE_FILE).exists());
        // (--game: written, a new profile's keys with it)
        let p = profile_for(&prof, &set(Some(&nup), Some(&[Upscaler::Fsr4])), &none).unwrap();
        assert_eq!((p.game.as_deref(), p.upscalers.as_slice()), (Some(nup.as_path()), &[Upscaler::Fsr4][..]));
        assert_eq!(p.file.name().as_deref(), Some("Default"));
        assert_eq!(Profile::read(&prof).unwrap(), Some(p.clone()));
        // (there: read as it is, the picker not asked)
        let never = || -> SetUp { panic!("not asked") };
        assert_eq!(profile_for(&prof, &Settings::default(), &never).unwrap(), p);
        // (--game again: the copy changed, the rest kept)
        let mut q = p.clone();
        q.file.set_string("name", Some("Ann"));
        q.write(&prof).unwrap();
        let other = d.join("Other.nup");
        std::fs::write(&other, b"nup").unwrap();
        let r = profile_for(&prof, &set(Some(&other), None), &none).unwrap();
        assert_eq!((r.game.as_deref(), r.upscalers.as_slice()), (Some(other.as_path()), &[Upscaler::Fsr4][..]));
        assert_eq!(r.file.name().as_deref(), Some("Ann"));
        // (--accept-licenses: kept in the profile for this builder's pins)
        let nvidia = build_driver::runtimes::Vendor::Nvidia;
        let l = profile_for(&prof, &Settings { licenses: Some(vec![nvidia]), ..Settings::default() }, &none).unwrap();
        assert_eq!(Profile::read(&prof).unwrap().unwrap().licenses(), [nvidia]);
        assert_eq!(l.licenses(), [nvidia]);
        // (a profile of the Mod API's with no copy: the picker's, the rest kept)
        std::fs::write(prof.join(play::PROFILE_FILE), r#"{"v":1,"name":"Bo","mods":[]}"#).unwrap();
        let chosen = || SetUp::Chosen(Settings { game: Some(nup.clone()), ..Settings::default() });
        let s = profile_for(&prof, &Settings::default(), &chosen).unwrap();
        assert_eq!((s.game.as_deref(), s.file.name().as_deref()), (Some(nup.as_path()), Some("Bo")));
        // (the setup's modules, licences and Streamline written with its copy; what the command line gave wins)
        std::fs::write(prof.join(play::PROFILE_FILE), r#"{"v":1,"name":"Bo","mods":[]}"#).unwrap();
        let setup = || {
            SetUp::Chosen(Settings {
                game: Some(nup.clone()),
                upscalers: Some(vec![Upscaler::Dlss, Upscaler::Xess]),
                licenses: Some(vec![nvidia]),
                streamline: Some(true),
                streamline_license: true,
                ..Settings::default()
            })
        };
        let given = Settings { upscalers: Some(vec![Upscaler::Fsr4]), ..Settings::default() };
        let m = profile_for(&prof, &given, &setup).unwrap();
        assert_eq!((m.game.as_deref(), m.upscalers.as_slice()), (Some(nup.as_path()), &[Upscaler::Fsr4][..]));
        assert!(m.licenses().contains(&nvidia) && m.streamline && m.streamline_accepted());
        let m = profile_for(&prof, &Settings::default(), &never).unwrap();
        assert_eq!(m.upscalers, [Upscaler::Fsr4], "set up once: not asked again");
        std::fs::write(prof.join(play::PROFILE_FILE), r#"{"v":1,"name":"Bo","mods":[]}"#).unwrap();
        let m = profile_for(&prof, &Settings::default(), &setup).unwrap();
        assert_eq!(m.upscalers, [Upscaler::Dlss, Upscaler::Xess]);
        // (the setup's edits: applied to the profile as it is, the modules nobody touched kept)
        std::fs::write(
            prof.join(play::PROFILE_FILE),
            r#"{"v":1,"name":"Bo","game":"/g.nup","upscalers":["fsr4","xess"]}"#,
        )
        .unwrap();
        let edits = Settings {
            game: Some(nup.clone()),
            upscaler_edits: vec![(Upscaler::Dlss, true), (Upscaler::Xess, false)],
            ..Settings::default()
        };
        let e = profile_for(&prof, &edits, &never).unwrap();
        assert_eq!(e.upscalers, [Upscaler::Dlss, Upscaler::Fsr4], "DLSS on, XeSS off, FSR 4 kept");
        // (the setup closed: not built, nothing written)
        std::fs::write(prof.join(play::PROFILE_FILE), r#"{"v":1,"name":"Bo","mods":[]}"#).unwrap();
        let empty = || SetUp::Chosen(Settings::default());
        assert_eq!(profile_for(&prof, &Settings::default(), &empty).unwrap_err().0, NOT_BUILT);
        // (closed or cancelled: ends quietly, nothing written)
        let closed = || SetUp::Cancelled;
        assert_eq!(profile_for(&prof, &Settings::default(), &closed).unwrap_err(), (CANCELLED, String::new()));
        assert_eq!(Profile::read(&prof).unwrap().unwrap().game, None);
        // (a copy that is not one: said, nothing written)
        std::fs::remove_file(prof.join(play::PROFILE_FILE)).unwrap();
        let (status, _) = profile_for(&prof, &set(Some(&d.join("missing.nup")), None), &none).unwrap_err();
        assert_eq!(status, FAILED);
        assert!(!prof.join(play::PROFILE_FILE).exists());
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn a_profile_with_no_game_takes_the_one_the_earlier_launcher_profile_names() {
        let root = std::env::temp_dir().join(format!("seed-former-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let (cfg, nup) = (root.join(".config/Longshot"), root.join("g.nup"));
        std::fs::create_dir_all(&cfg).unwrap();
        std::fs::write(&nup, b"x").unwrap();
        let home = root.to_string_lossy().into_owned();
        let get = |k: &str| match k {
            "HOME" | "APPDATA" => Some(home.clone()),
            _ => None,
        };
        if cfg!(windows) {
            return; // (APPDATA's Longshot: the Linux layout is the one the fixture makes)
        }
        Profile::new(nup.clone()).write(&cfg).unwrap();
        let (new, other) = (root.join("profile"), root.join("other"));
        seed_from_former(&new, &get);
        assert_eq!(Profile::read(&new).unwrap().unwrap().game, Some(nup.clone()));
        // (one that names a game already is kept)
        let kept = root.join("g2.nup");
        std::fs::write(&kept, b"y").unwrap();
        std::fs::create_dir_all(&other).unwrap();
        Profile::new(kept.clone()).write(&other).unwrap();
        seed_from_former(&other, &get);
        assert_eq!(Profile::read(&other).unwrap().unwrap().game, Some(kept));
        let _ = std::fs::remove_dir_all(&root);
    }
}

#[cfg(test)]
mod served_tests {
    use super::wait_served;
    use std::time::Duration;

    #[test]
    fn a_settings_write_still_going_is_waited_for_and_one_that_never_ends_is_said() {
        let ms = Duration::from_millis;
        let (done, served) = std::sync::mpsc::channel();
        let writer = std::thread::spawn(move || {
            std::thread::sleep(ms(100));
            done.send(()).unwrap();
        });
        assert!(wait_served(&served, ms(10), Duration::from_secs(10)), "past the first wait");
        writer.join().unwrap();
        let (_held, served) = std::sync::mpsc::channel::<()>();
        assert!(!wait_served(&served, ms(10), ms(10)));
    }
}

#[cfg(test)]
mod framegen_for_run_tests {
    use super::framegen_set_for_run;
    use std::process::Command;

    fn game(args: &[&str], env: &[(&str, &str)]) -> bool {
        let mut c = Command::new("game");
        c.env_remove("RX_VK_FRAMEGEN").env_remove("LONGSHOT_SET").args(args).envs(env.iter().copied());
        framegen_set_for_run(&c)
    }

    #[test]
    fn the_runs_own_frame_generation_is_known_from_what_it_is_started_with() {
        assert!(game(&[], &[("RX_VK_FRAMEGEN", "0")]));
        let long = format!("{},system/graphics:frame_generation=0", "system/graphics:vsync=1,".repeat(400));
        assert!(game(&[], &[("LONGSHOT_SET", &long)]));
        assert!(game(&["--set", "system/graphics:frame_generation_multiplier=2"], &[]));
        assert!(game(&["--set=system/graphics:frame_generation=0"], &[]));
        // (spaces the game's reader takes)
        assert!(game(&["--set", " system/graphics : frame_generation = 0"], &[]));
        assert!(game(&[], &[("LONGSHOT_SET", "system/graphics:frame_generation_multiplier =2")]));
        assert!(!game(&["--set", "someone/mod:frame_generation=0"], &[]));
        let file = std::env::temp_dir().join(format!("longshot-fg-run-{}.toml", std::process::id()));
        std::fs::write(&file, "[\"system/graphics\"]\nframe_generation = \"off\"\n").unwrap();
        assert!(game(&["--settings", file.to_str().unwrap()], &[]));
        std::fs::remove_file(&file).unwrap();
        assert!(!game(&["--set", "system/graphics:vsync=1"], &[("RX_VK_FRAMEGEN", "1")]));
        assert!(!game(&[], &[]));
    }
}
