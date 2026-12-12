//! The built-in benchmark's run (#2501, `longshot/benchmark`): whether this start is one, its own save profile, and its
//! end. The system mod `system/benchmark` (game/mods/benchmark) drives it: a new game, then each area of its script
//! (the Market, Hyrule Field from the Market's side), Link walked forward and stopped while the frames are measured.
//!
//! **Who starts one.** Longshot Builder, always: `play --benchmark` (`cli`), or at the start after the menu's button
//! wrote [`REQUEST_FILE`] beside the player's saves and asked for Restart now (`menu`; the builder takes the file and
//! deletes it, so a crash never starts the benchmark again). Either way it starts the game with [`FROM_VAR`],
//! [`PASSES_VAR`] and [`PRESET_VAR`], one start only, and a preset's settings in `LONGSHOT_SET` for that start alone
//! (the output resolution is read before any mod runs, so no mod could set it).
//!
//! **What a run changes**, armed at `game_init` ([`arm`]) before the save profile is chosen:
//!
//! - the saves: the profile [`PROFILE`] (`<saves>/save/.profiles/system~benchmark/`), emptied first, so the run plays a
//!   new game and the player's own saves are never opened;
//! - Link's hearts: protected for the whole run (`game_core::debug::set_benchmark_hearts`), over the Cheats row.
//!
//! **Its end** ([`finish`], [`stop`]): one line on the game's stderr, which the builder copies into the run's log and,
//! after `play --benchmark`, reads back: `benchmark: result <JSON>` or `benchmark: stopped: <why>` (on stderr itself, not
//! through the host's log, whose lines stop at 1 KB). Then the game quits (`cli`: 0, or [`STOPPED_EXIT`]) or starts
//! again into the player's own game (`menu`).

use std::path::{Path, PathBuf};
use std::sync::{Mutex, PoisonError};

/// Who asked for the run: `cli` or `menu` (none: no benchmark).
pub const FROM_VAR: &str = "LONGSHOT_BENCHMARK";
/// The passes over the areas, 1 to [`PASSES_MAX`].
pub const PASSES_VAR: &str = "LONGSHOT_BENCHMARK_PASSES";
/// The settings preset the run was started with (empty: the player's own settings).
pub const PRESET_VAR: &str = "LONGSHOT_BENCHMARK_PRESET";
/// The menu's request, in the base saves folder's `save/` (the builder's to take).
pub const REQUEST_FILE: &str = ".benchmark-request.json";
/// The run's save profile's folder (in `save/.profiles/`): as a profile of the mod's own would be named.
pub const PROFILE: &str = "system~benchmark";
/// The most passes.
pub const PASSES_MAX: u32 = 10;
/// The presets the builder knows.
pub const PRESETS: [&str; 4] = ["720p", "1080p", "1440p", "4k"];
/// The exit code of a command-line run that stopped.
pub const STOPPED_EXIT: i32 = 3;
/// The most the results take, as JSON.
pub const RESULT_BYTES: usize = 16 * 1024;
/// The marker of the results' line (`benchmark: result {...}`).
pub const RESULT_MARK: &str = "benchmark: result ";
/// The marker of a stopped run's line.
pub const STOPPED_MARK: &str = "benchmark: stopped: ";

/// Who asked for a run.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum From {
    /// `longshot-builder play --benchmark`: the results printed, the game ended.
    Cli,
    /// The menu's button: the game started again after it, the results shown in it.
    Menu,
}

impl From {
    /// Its name, as `benchmark.run()` gives it.
    #[must_use]
    pub fn name(self) -> &'static str {
        match self {
            From::Cli => "cli",
            From::Menu => "menu",
        }
    }
}

/// This start's benchmark run.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Run {
    /// Who asked.
    pub from: From,
    /// Passes over the areas.
    pub passes: u32,
    /// The settings preset, `None` for the player's own.
    pub preset: Option<String>,
}

#[derive(Debug, Default)]
struct State {
    run: Option<Run>,
    /// The base saves folder (not the run's profile): where a request is written.
    base: Option<PathBuf>,
    /// The end was taken.
    ended: bool,
    /// The launch options and overrides that went against the run's own settings ([`mark_conflict`]).
    conflicts: Vec<String>,
    /// A stop at the start, for the mod's first look at the run ([`stop_at_start`]).
    pending_stop: Option<String>,
    /// The run was stopped at its start ([`stop_at_start`]): the mod never drives it.
    stopped: bool,
}

static STATE: Mutex<State> = Mutex::new(State {
    run: None,
    base: None,
    ended: false,
    conflicts: Vec::new(),
    pending_stop: None,
    stopped: false,
});

fn lock() -> std::sync::MutexGuard<'static, State> {
    STATE.lock().unwrap_or_else(PoisonError::into_inner)
}

/// The run the switches say (`read`: a switch's value): `None` for none. Passes past the range are held to it; a preset
/// the builder does not know is none.
#[must_use]
pub fn run_of(read: impl Fn(&str) -> Option<String>) -> Option<Run> {
    let from = match read(FROM_VAR)?.trim() {
        "cli" | "1" => From::Cli,
        "menu" => From::Menu,
        _ => return None,
    };
    let passes = read(PASSES_VAR).and_then(|p| p.trim().parse::<u32>().ok()).unwrap_or(1).clamp(1, PASSES_MAX);
    let preset = read(PRESET_VAR).map(|p| p.trim().to_ascii_lowercase()).filter(|p| PRESETS.contains(&p.as_str()));
    Some(Run { from, passes, preset })
}

/// Arms this start's run, at `game_init` before the save profile is chosen: from the builder's switches. `base` is the
/// run's base saves folder. Logged; Link's hearts protected for the run. The run, if any.
pub fn arm(read: impl Fn(&str) -> Option<String>, base: Option<&Path>) -> Option<Run> {
    let run = run_of(read);
    let mut s = lock();
    s.base = base.map(Path::to_path_buf);
    s.run.clone_from(&run);
    s.ended = false;
    s.pending_stop = None;
    s.stopped = false;
    drop(s);
    if let Some(r) = &run {
        game_core::debug::set_benchmark_hearts(true);
        host_sys::log::info(&format!(
            "benchmark: this start is a benchmark run (asked from the {}, {} pass{}, {}): a new game in its own saves, \
             Link's hearts protected",
            r.from.name(),
            r.passes,
            if r.passes == 1 { "" } else { "es" },
            r.preset.as_deref().map_or_else(|| "the player's own settings".to_owned(), |p| format!("preset {p}"))
        ));
    }
    run
}

/// Marks this start's run as not clean: `why`, a launch option or an override against the run's own settings (said in
/// the log by the caller). Each said once; `benchmark.run()`'s `conflicts` lists them.
pub fn mark_conflict(why: &str) {
    let mut s = lock();
    if !s.conflicts.iter().any(|c| c == why) {
        s.conflicts.push(why.to_owned());
    }
}

/// What went against this start's run's own settings ([`mark_conflict`]).
#[must_use]
pub fn conflicts() -> Vec<String> {
    lock().conflicts.clone()
}

/// This start's run, if it is one.
#[must_use]
pub fn run() -> Option<Run> {
    lock().run.clone()
}

/// The request file in `base` (the base saves folder).
#[must_use]
pub fn request_path(base: &Path) -> PathBuf {
    base.join("save").join(REQUEST_FILE)
}

/// The request's text.
#[must_use]
pub fn request_text(passes: u32, preset: Option<&str>) -> String {
    serde_json::json!({ "format": 1, "passes": passes.clamp(1, PASSES_MAX), "preset": preset }).to_string()
}

/// Writes the menu's request beside the player's saves (`disk`), for the builder's next start. False with no saves
/// folder or when it could not be written.
pub fn write_request(disk: &dyn crate::disk::Disk, passes: u32, preset: Option<&str>) -> bool {
    let Some(base) = lock().base.clone() else { return false };
    let path = request_path(&base);
    if let Some(dir) = path.parent() {
        let _ = disk.make_dirs(dir);
    }
    disk.write_atomic(&path, request_text(passes, preset).as_bytes())
}

/// The file a route is written to, beside the request, to be played (the host plays a file).
pub const ROUTE_FILE: &str = ".benchmark-route.jsonl";
/// The benchmark mod's folder (`game/mods/benchmark`), whose `routes/` hold the routes a run plays.
const MOD_FOLDER: &str = "benchmark";

/// Whether `name` can name a route: 1 to 64 of `a`-`z`, `0`-`9` and `-`.
#[must_use]
pub fn route_name_ok(name: &str) -> bool {
    (1..=64).contains(&name.len()) && name.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'-')
}

/// A route of the benchmark mod's own (`routes/<name>.jsonl`): from its sources under `HOS_SYSTEM_MODS_DIR` when the
/// game reads them (`switch`), else as the build embedded it. `None`: no such route, or a name no route has.
#[must_use]
pub fn route_bytes(name: &str, switch: &dyn Fn(&str) -> Option<String>) -> Option<Vec<u8>> {
    if !route_name_ok(name) {
        return None;
    }
    let rel = format!("routes/{name}.jsonl");
    if let Some(dir) = crate::system::source_dir(switch) {
        return std::fs::read(dir.join(MOD_FOLDER).join(&rel)).ok();
    }
    crate::system_disk::built()
        .into_iter()
        .find(|(folder, _)| *folder == MOD_FOLDER)
        .and_then(|(_, files)| files.iter().find(|(p, _)| *p == rel).map(|(_, b)| b.to_vec()))
}

/// `bytes` written where a route is played from ([`ROUTE_FILE`] beside the request): its path, `None` when there is
/// no saves folder or it could not be written.
#[must_use]
pub fn write_route(bytes: &[u8]) -> Option<PathBuf> {
    let base = lock().base.clone()?;
    let path = base.join("save").join(ROUTE_FILE);
    if let Some(dir) = path.parent() {
        let _ = std::fs::create_dir_all(dir);
    }
    std::fs::write(&path, bytes).ok().map(|()| path)
}

/// The run's save profile's folder in `profiles_dir` (`<saves>/save/.profiles`), emptied: the run plays a new game.
/// What was left there by a run before is removed first. `Err`: why it could not be emptied (it is still there), and
/// the run must not go on in it ([`stop_at_start`]).
pub fn fresh_profile(profiles_dir: &Path) -> Result<PathBuf, String> {
    let dir = profiles_dir.join(PROFILE);
    if let Err(e) = std::fs::remove_dir_all(&dir)
        && e.kind() != std::io::ErrorKind::NotFound
    {
        return Err(format!("the last run's saves in {} could not be removed ({e})", dir.display()));
    }
    if dir.exists() {
        return Err(format!("the last run's saves in {} are still there after their removal", dir.display()));
    }
    Ok(dir)
}

/// A run that cannot start as a clean run (`why`), at `game_init`: a command-line run ends at once (its stopped line
/// on stderr, the game quits with [`STOPPED_EXIT`]); a menu's run ends at the mod's first `benchmark.run()`, when the
/// game can start again into the player's own game ([`take_pending_stop`]).
pub fn stop_at_start(why: &str) {
    host_sys::log::warn(&format!("benchmark: {why}: the run stops"));
    let from = {
        let mut s = lock();
        s.stopped = s.run.is_some();
        s.run.as_ref().map(|r| r.from)
    };
    match from {
        Some(From::Cli) => {
            if let Some((line, End::Quit(code))) = stop(why) {
                eprintln!("[benchmark] {line}");
                host_sys::run::quit(code);
            }
        }
        Some(From::Menu) => lock().pending_stop = Some(why.to_owned()),
        None => {}
    }
}

/// Whether this start's run was stopped at its start ([`stop_at_start`]): the mod sees no run to drive.
#[must_use]
pub fn stopped_at_start() -> bool {
    lock().stopped
}

/// The stop [`stop_at_start`] left for later, taken once.
#[must_use]
pub fn take_pending_stop() -> Option<String> {
    lock().pending_stop.take()
}

/// What an end does, once taken.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum End {
    /// The game quits with this code.
    Quit(i32),
    /// The game starts again (into the player's own game).
    Restart,
}

/// Takes the run's end: its line, and what the game does. `None` when this start is no benchmark or it ended already.
fn take_end(line: String, stopped: bool) -> Option<(String, End)> {
    let mut s = lock();
    let from = s.run.as_ref()?.from;
    if s.ended {
        return None;
    }
    s.ended = true;
    let end = match from {
        From::Cli => End::Quit(if stopped { STOPPED_EXIT } else { 0 }),
        From::Menu => End::Restart,
    };
    Some((line, end))
}

/// The results' line and the end, once (`result`: the results as JSON text, one line).
#[must_use]
pub fn finish(result: &str) -> Option<(String, End)> {
    take_end(format!("{RESULT_MARK}{result}"), false)
}

/// A stopped run's line and the end, once (`why`'s line breaks made spaces).
#[must_use]
pub fn stop(why: &str) -> Option<(String, End)> {
    let why: String = why.chars().map(|c| if c.is_control() { ' ' } else { c }).collect();
    take_end(format!("{STOPPED_MARK}{}", why.trim()), true)
}

/// Forgets the run (tests).
#[cfg(test)]
pub fn reset() {
    *lock() = State::default();
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeMap;

    /// The run's state is the process's: one test at a time arms it.
    static ARMED: Mutex<()> = Mutex::new(());

    fn switches(pairs: &[(&str, &str)]) -> impl Fn(&str) -> Option<String> {
        let m: BTreeMap<String, String> = pairs.iter().map(|(k, v)| ((*k).to_owned(), (*v).to_owned())).collect();
        move |k| m.get(k).cloned()
    }

    #[test]
    fn the_switches_say_the_run() {
        assert_eq!(run_of(switches(&[])), None);
        assert_eq!(run_of(switches(&[(FROM_VAR, "")])), None);
        assert_eq!(run_of(switches(&[(FROM_VAR, "yes")])), None, "an unknown asker is no run");
        assert_eq!(
            run_of(switches(&[(FROM_VAR, "cli")])),
            Some(Run { from: From::Cli, passes: 1, preset: None }),
            "one pass and the player's settings by default"
        );
        assert_eq!(
            run_of(switches(&[(FROM_VAR, "menu"), (PASSES_VAR, "3"), (PRESET_VAR, "1080P")])),
            Some(Run { from: From::Menu, passes: 3, preset: Some("1080p".into()) })
        );
        let r = run_of(switches(&[(FROM_VAR, "cli"), (PASSES_VAR, "99"), (PRESET_VAR, "8k")])).unwrap();
        assert_eq!((r.passes, r.preset), (PASSES_MAX, None), "held to the range; an unknown preset is none");
        assert_eq!(run_of(switches(&[(FROM_VAR, "cli"), (PASSES_VAR, "0")])).unwrap().passes, 1);
    }

    #[test]
    fn a_run_ends_once_as_its_asker_wants() {
        let _one = ARMED.lock().unwrap_or_else(PoisonError::into_inner);
        reset();
        assert_eq!(finish("{}"), None, "no run, no end");
        arm(switches(&[(FROM_VAR, "cli")]), None);
        assert_eq!(finish("{\"a\":1}"), Some(("benchmark: result {\"a\":1}".into(), End::Quit(0))));
        assert_eq!(finish("{}"), None, "once");
        assert_eq!(stop("again"), None);
        reset();
        arm(switches(&[(FROM_VAR, "cli")]), None);
        assert_eq!(
            stop(" Link fell\nout "),
            Some(("benchmark: stopped: Link fell out".into(), End::Quit(STOPPED_EXIT)))
        );
        reset();
        arm(switches(&[(FROM_VAR, "menu")]), None);
        assert_eq!(stop("Esc").map(|(_, e)| e), Some(End::Restart));
        reset();
    }

    #[test]
    fn the_profile_is_emptied_or_the_run_is_told_why_not() {
        let root = std::env::temp_dir().join(format!("longshot-bench-profile-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        // (none yet: fine)
        assert_eq!(fresh_profile(&root), Ok(root.join(PROFILE)));
        let dir = root.join(PROFILE);
        std::fs::create_dir_all(dir.join("slot0")).unwrap();
        std::fs::write(dir.join("slot0/save.bin"), b"old").unwrap();
        assert_eq!(fresh_profile(&root), Ok(dir.clone()));
        assert!(!dir.exists(), "the old run's saves are gone");
        // (a file where the folder is that cannot be removed as a folder: refused, with why)
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            std::fs::create_dir_all(dir.join("slot0")).unwrap();
            std::fs::write(dir.join("slot0/save.bin"), b"old").unwrap();
            std::fs::set_permissions(&dir, std::fs::Permissions::from_mode(0o500)).unwrap();
            let r = fresh_profile(&root);
            // (root may remove it anyway: then there is nothing to give back)
            let _ = std::fs::set_permissions(&dir, std::fs::Permissions::from_mode(0o700));
            if dir.exists() {
                let why = r.expect_err("not emptied: an error");
                assert!(why.contains("could not be removed"), "{why}");
            }
        }
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn a_menus_run_that_cannot_start_clean_stops_at_its_first_look() {
        let _one = ARMED.lock().unwrap_or_else(PoisonError::into_inner);
        reset();
        arm(switches(&[(FROM_VAR, "menu")]), None);
        stop_at_start("the saves could not be removed");
        assert_eq!(take_pending_stop().as_deref(), Some("the saves could not be removed"));
        assert_eq!(take_pending_stop(), None, "once");
        assert!(stopped_at_start(), "the mod never drives it");
        arm(switches(&[(FROM_VAR, "menu")]), None);
        assert!(!stopped_at_start(), "a new start's run is not stopped");
        reset();
    }

    #[test]
    fn the_request_is_beside_the_saves_and_says_the_run() {
        assert_eq!(request_path(Path::new("/p/saves")), Path::new("/p/saves/save/.benchmark-request.json"));
        let v: serde_json::Value = serde_json::from_str(&request_text(30, Some("4k"))).unwrap();
        assert_eq!(v, serde_json::json!({ "format": 1, "passes": PASSES_MAX, "preset": "4k" }));
        let v: serde_json::Value = serde_json::from_str(&request_text(2, None)).unwrap();
        assert_eq!(v["preset"], serde_json::Value::Null);
    }
}
