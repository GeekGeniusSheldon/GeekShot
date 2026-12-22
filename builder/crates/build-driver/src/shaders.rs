//! The shaders prepared now, under the builder's progress bar, not at the game's first start behind a black window
//! (minutes on some GPUs): `longshot --prepare-shaders` (host/hos_main.c, gpu/vk/vk_main.cpp), the same work as that
//! first start, in the game's folder and environment. It never fails a build: a PC whose Vulkan can't, a run silent
//! for 15 minutes (then stopped), or any other failure leaves the work to the first start, said as a warning. A run
//! that dies or hangs inside the driver's compiler is started again without that shader ([`crate::supervisor`]).
//!
//! The caches it makes (the prepared programs, the pipeline cache, the pipeline notes, the preparation's record) are in
//! the shader cache folder: for a game folder built for a profile (play's), `<cache>/shaders/<translator stamp>/<driver>/`
//! ([`shared_dir`]), shared by every build and version of that translator on this PC's drivers and told to the game in
//! [`SHADER_CACHE_VAR`] (gpu/vk/vk_paths.h cache_path); for any other (a developer's, the Test Farm's), the game folder's
//! `cache/`, where a game started by itself keeps them.

use crate::options::CompileShaders;
use build_core::report::{Reporter, ShaderStatus, Stage};
use std::io::BufRead;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::mpsc;
use std::time::Duration;

#[path = "shader_cache.rs"]
mod shader_cache;
pub use shader_cache::{LEGACY_STORE, cache_for};
#[path = "shader_receipt.rs"]
mod shader_receipt;
pub(crate) use shader_receipt::{preparation_lease, preparation_lock_path};

/// How long the game may print nothing before it is stopped. Not its whole length: that is 25 minutes on some AMD
/// GPUs, and the driver's own step near the end can sit at 99 % for minutes.
pub const SILENCE: Duration = Duration::from_secs(15 * 60);

/// The variable the game is told its shader cache folder in (gpu/vk/vk_paths.h cache_path; the switch's row in
/// gpu/vk/switches.def): set for the game play starts and for the preparation, never read from longshot_env.txt.
pub const SHADER_CACHE_VAR: &str = "LONGSHOT_SHADER_CACHE";
/// The shader cache folders' folder in the builder's cache: `<cache>/shaders/<translator stamp>/<driver>/`.
pub const SHADERS: &str = "shaders";

/// The shader cache folder of the translator of stamp `translator` (`longshot-builder stamps`' second, the game folder's
/// `translator_stamp=`) on drivers `driver` ([`driver_id`]) in the builder's cache `cache`: `<cache>/shaders/<translator
/// stamp>/<the drivers' key>/`. What the caches in it are made from and for: a new translator or another driver (an
/// update, another GPU) is another folder, the old one let go by the cache's budget (crate::storage). `None` for a stamp
/// that is not one (it names a folder).
pub fn cache_dir(cache: &Path, translator: &str, driver: &str) -> Option<PathBuf> {
    let ok = !translator.is_empty() && translator.len() <= 128 && translator.bytes().all(|b| b.is_ascii_alphanumeric());
    ok.then(|| cache.join(SHADERS).join(translator).join(&build_base::key::sha1_hex(driver.as_bytes())[..16]))
}

/// The shared SPIR-V store's folder in the builder's cache ([`shader_store`]).
pub const SHADER_STORE: &str = "shader-store";

/// The folder in a shared shader cache folder that notes the game folders using it ([`note_user`]).
const USERS: &str = ".users";
/// The file in [`USERS`] that says every user is noted: the shader cache folder had nothing in it at its first note. One
/// an earlier builder made has users of whom nothing is known.
const ALL_NOTED: &str = ".all";
/// How much later than its last note a shader cache folder's last use may be and still be the noted user's: the coarsest
/// file time (FAT's).
const NOTE_SLACK: Duration = Duration::from_secs(2);

/// Shared shader cache folder `dir` ([`shared_dir`]) marked used now, by game folder `game`, noted in it as a user, so
/// the cache's budget lets `dir` go once no game folder uses it ([`in_use_by_a_game_folder`]). Called before anything is
/// made in `dir`, and at each use, in place of [`crate::storage::mark_used`]: a mark with no note after it is an earlier
/// builder's, and `dir` then has a user that is not known from there on. A file for each game folder ([`note_text`]): its path, its path from `dir`, which still holds once a
/// portable folder is moved, and its drive when it is not `dir`'s ([`drive_of`]). Best effort: an unnoted one is kept
/// longer.
pub fn note_user(dir: &Path, game: &Path) {
    let (Ok(dir), Ok(game)) = (std::path::absolute(dir), std::path::absolute(game)) else { return };
    let users = dir.join(USERS);
    let new = !users.is_dir()
        && std::fs::read_dir(&dir).map_or(true, |d| d.flatten().all(|e| e.file_name() == crate::sources::USED));
    if !new && used_unnoted(&dir) {
        let _ = std::fs::remove_file(users.join(ALL_NOTED));
    }
    if std::fs::create_dir_all(&users).is_err() {
        return;
    }
    crate::storage::mark_used(&dir); // (before the note, which is then the later)
    let drive = drive_of(&game).filter(|d| drive_of(&dir).as_ref() != Some(d)).unwrap_or_default();
    let note = note_text(&[&game, &path_from(&dir, &game).unwrap_or_default(), &drive]);
    let name = &build_base::key::sha1_hex(&note_text(&[&game]))[..16];
    // (written each time: its time is this user's last use)
    if build_base::fsx::write_atomic(&users.join(name), &note).is_ok() && new {
        let _ = std::fs::write(users.join(ALL_NOTED), b"");
    }
}

/// Whether shared shader cache folder `dir` was used after its last note: by an earlier builder, which marks a use and
/// notes no one.
fn used_unnoted(dir: &Path) -> bool {
    let time = |p: &Path| std::fs::metadata(p).and_then(|m| m.modified()).ok();
    let notes = std::fs::read_dir(dir.join(USERS)).into_iter().flatten().flatten().map(|e| e.path());
    let last = notes.filter(|p| is_note(p)).filter_map(|p| time(&p)).max();
    time(&dir.join(crate::sources::USED)).is_some_and(|used| last.is_none_or(|noted| used > noted + NOTE_SLACK))
}

/// Whether file `p` of [`USERS`] is a note by its name: not [`ALL_NOTED`], nor what a stopped write left.
fn is_note(p: &Path) -> bool {
    let name = p.file_name().and_then(|n| n.to_str());
    name.is_some_and(|n| n.len() == 16 && n.bytes().all(|b| b.is_ascii_hexdigit()))
}

/// `paths` as a note's bytes, each ended by a zero, which no path has: as the system spells them (Unix: their bytes;
/// Windows: their UTF-16, little endian), so any path is read back as it was ([`note_paths`]).
fn note_text(paths: &[&Path]) -> Vec<u8> {
    let mut out = Vec::new();
    for p in paths {
        #[cfg(not(windows))]
        {
            out.extend_from_slice(std::os::unix::ffi::OsStrExt::as_bytes(p.as_os_str()));
            out.push(0);
        }
        #[cfg(windows)]
        for unit in std::os::windows::ffi::OsStrExt::encode_wide(p.as_os_str()).chain([0]) {
            out.extend(unit.to_le_bytes());
        }
    }
    out
}

/// A [`note_user`] note's three paths, `None` for bytes that are not one.
fn note_paths(note: &[u8]) -> Option<[PathBuf; 3]> {
    #[cfg(not(windows))]
    let (units, path) =
        (note.to_vec(), |p: &[u8]| PathBuf::from(<std::ffi::OsStr as std::os::unix::ffi::OsStrExt>::from_bytes(p)));
    #[cfg(windows)]
    let (units, path) = {
        let (pairs, []) = note.as_chunks::<2>() else { return None };
        (pairs.iter().map(|b| u16::from_le_bytes(*b)).collect::<Vec<u16>>(), |p: &[u16]| {
            PathBuf::from(<std::ffi::OsString as std::os::windows::ffi::OsStringExt>::from_wide(p))
        })
    };
    let paths: Vec<PathBuf> = units.strip_suffix(&[0])?.split(|u| *u == 0).map(path).collect();
    paths.try_into().ok().filter(|p: &[PathBuf; 3]| p[0].is_absolute())
}

/// Path `to` as seen from folder `from` (`../..` and down again), when they are on one drive.
fn path_from(from: &Path, to: &Path) -> Option<PathBuf> {
    let (a, b): (Vec<_>, Vec<_>) = (from.components().collect(), to.components().collect());
    let same = a.iter().zip(&b).take_while(|(x, y)| x == y).count();
    (same > 0).then(|| {
        std::iter::repeat_n(std::path::Component::ParentDir, a.len() - same).chain(b[same..].iter().copied()).collect()
    })
}

/// Whether folder `p` is where a drive is mounted: `/`, or a folder on another file system than the one it is in.
#[cfg(unix)]
fn is_mounted(p: &Path) -> bool {
    use std::os::unix::fs::MetadataExt;
    let dev = |p: &Path| std::fs::metadata(p).ok().map(|m| m.dev());
    dev(p).is_some_and(|d| p.parent().is_none_or(|up| dev(up) != Some(d)))
}

/// Whether drive `p` (`X:\`, `\\server\share\`) is there.
#[cfg(not(unix))]
fn is_mounted(p: &Path) -> bool {
    p.exists()
}

/// The drive absolute path `p` is on: on Unix the folder it is mounted at, elsewhere the path's root.
fn drive_of(p: &Path) -> Option<PathBuf> {
    let mut up = p.ancestors();
    if cfg!(unix) { up.find(|a| is_mounted(a)) } else { up.last() }.map(Path::to_path_buf)
}

/// Whether game folder `game` uses the shader cache folders named `stamp`: those of its build's translator, or, a
/// runtime's, of its translator and program cache format (crate::dev_runtime's `CacheStamp`). `None`: it can't be read.
fn is_of_stamp(game: &Path, stamp: &str) -> Option<bool> {
    use std::io::ErrorKind::{NotADirectory, NotFound};
    match std::fs::metadata(game.join("longshot_version.txt")) {
        Err(e) if matches!(e.kind(), NotFound | NotADirectory) => return Some(false),
        Err(_) => return None,
        Ok(_) => {}
    }
    let translator = translator_of(game)?;
    let runtime = program_cache_format_of(game).is_some_and(|f| format!("{translator}f{f}") == stamp);
    Some(translator == stamp || runtime)
}

/// Whether a game folder noted in shared shader cache folder `dir` ([`note_user`]) still uses it: it is there, and its
/// build is of `dir`'s stamp. One on a drive that is not there now counts as using it. `None`: not known, as `dir` may
/// have users that are not noted (an earlier builder made it, or used it since the last note), or a note or a game
/// folder can't be read.
pub fn in_use_by_a_game_folder(dir: &Path) -> Option<bool> {
    let stamp = dir.parent()?.file_name()?.to_str()?;
    let users = dir.join(USERS);
    let mut known = users.join(ALL_NOTED).is_file() && !used_unnoted(dir);
    let mut noted = false;
    for e in std::fs::read_dir(&users).ok()? {
        let Ok(e) = e else {
            known = false;
            continue;
        };
        if !is_note(&e.path()) {
            continue;
        }
        noted = true;
        let Some([game, from_dir, drive]) = std::fs::read(e.path()).ok().and_then(|n| note_paths(&n)) else {
            known = false;
            continue;
        };
        if !drive.as_os_str().is_empty() && !is_mounted(&drive) {
            return Some(true);
        }
        let moved = (!from_dir.as_os_str().is_empty()).then(|| dir.join(from_dir));
        for at in std::iter::once(game).chain(moved) {
            match is_of_stamp(&at, stamp) {
                Some(true) => return Some(true),
                Some(false) => {}
                None => known = false,
            }
        }
    }
    (known && noted).then_some(false)
}

/// The translator stamp a build wrote in game folder `folder`'s `longshot_version.txt` (`translator_stamp=`).
pub fn translator_of(folder: &Path) -> Option<String> {
    let text = std::fs::read_to_string(folder.join("longshot_version.txt")).ok()?;
    text.lines().find_map(|l| l.trim().strip_prefix("translator_stamp=")).map(|v| v.trim().to_string())
}

/// The program cache format a build wrote in game folder `folder`'s `longshot_version.txt` (`program_cache_format=`,
/// crate::tools::program_cache_format): `None` for a folder built before it was written, or from a tree without one.
pub fn program_cache_format_of(folder: &Path) -> Option<u32> {
    let text = std::fs::read_to_string(folder.join("longshot_version.txt")).ok()?;
    text.lines().find_map(|l| l.trim().strip_prefix("program_cache_format=")).and_then(|v| v.trim().parse().ok())
}

/// The shader cache folder of the game in `dir` (its game folder, or the `bin/` in it an old build has), shared by
/// every build ([`cache_dir`]), in the builder's cache: only for a game folder built for a profile (its record's
/// `stamp`: play's), whose translator stamp is known and on a PC whose drivers are ([`driver_id`], `get` the
/// environment). `None` otherwise: the game keeps its caches in its own folder's `cache/`, as one started by itself
/// does (a developer's `build --out`, the Test Farm's).
pub fn shared_dir(dir: &Path, get: impl Fn(&str) -> Option<String>) -> Option<PathBuf> {
    let folder = if dir.join(crate::folder::RECORD_FILE).is_file() { dir } else { dir.parent()? };
    crate::folder::Record::read(folder).ok()?.stamp?;
    let translator = translator_of(folder)?;
    cache_for(&crate::layout::cache_root(crate::env_os), &translator, get)
}

/// Where the game run in `dir` keeps its shader caches: [`shared_dir`], else `dir`'s `cache/`.
pub fn cache_of(dir: &Path, get: impl Fn(&str) -> Option<String>) -> PathBuf {
    shared_dir(dir, get).unwrap_or_else(|| dir.join("cache"))
}

/// Why the build leaves the shaders to the game's first start, or `None`: it prepares them.
pub fn skipped(asked: bool, windows_game: bool, get: impl Fn(&str) -> Option<String>) -> Option<&'static str> {
    if !asked {
        return Some("not asked for (--no-prepare-shaders)");
    }
    if get("LONGSHOT_NO_PREPARE").is_some_and(|v| v != "0") {
        return Some("LONGSHOT_NO_PREPARE is set");
    }
    if windows_game && !cfg!(windows) {
        // (it can't run here, and under Wine it would prepare for this PC's GPU, not the one that plays it)
        return Some("a Windows game built on Linux prepares them on the PC it runs on");
    }
    None
}

/// Preparation and play share one SPIR-V store, including when a release is started directly.
pub fn configure_store(cmd: &mut Command) {
    #[cfg(any(target_os = "linux", windows))]
    {
        let selected = shader_store(cfg!(windows), crate::env_os);
        let path =
            if selected == Path::new("0") { selected } else { std::path::absolute(&selected).unwrap_or(selected) };
        cmd.env("LONGSHOT_SHADER_STORE", path);
    }
    #[cfg(not(any(target_os = "linux", windows)))]
    let _ = cmd;
}

pub(crate) fn shader_store(windows: bool, get: impl Fn(&str) -> Option<std::ffi::OsString>) -> PathBuf {
    if let Some(selected) = get("LONGSHOT_SHADER_STORE").filter(|s| !s.is_empty()) {
        return PathBuf::from(selected);
    }
    let absolute = |key| get(key).map(PathBuf::from).filter(|p| p.is_absolute());
    if get("LONGSHOT_CACHE").is_none_or(|s| s.is_empty()) {
        let old = if windows {
            absolute("LOCALAPPDATA").map(|p| p.join("Longshot/shaders"))
        } else {
            absolute("XDG_CACHE_HOME")
                .or_else(|| absolute("HOME").map(|p| p.join(".cache")))
                .map(|p| p.join("longshot/shaders"))
        };
        if let Some(previous) =
            old.filter(|p| ["spirv.zpack", "spirv.zidx", "spirv.pack", "spirv.idx"].iter().any(|n| p.join(n).is_file()))
        {
            return previous;
        }
    }
    crate::layout::cache_root_for(windows, get).join(SHADER_STORE)
}

/// The environment the game runs in when the builder starts it: without what the launcher (an AppImage's own
/// variables) and the tools put there (their libraries first on the search path, Python's settings, the build's
/// switches), so it loads its own SDL and the system's Vulkan, as when the player starts it. The shader store's
/// switch stays: prepared in one store and played with another, the game folder's cache would start over. And the
/// drivers' shader cache folders are play's (Linux: Longshot's own, build_core::driver_caches, which
/// build_core::run_game names for play): prepared into the shared `~/.cache/nvidia` and played from
/// `~/.cache/longshot/nvidia`, the play process's NVIDIA driver finds none of what the preparation compiled, and Mesa's
/// the same with `~/.cache/mesa_shader_cache` and `~/.cache/longshot/mesa`. This covers the early preparation too
/// ([`Early`], through [`supervised`]).
pub fn game_env(cmd: &mut Command) {
    const DROP: [&str; 6] = ["LONGSHOT_", "PYTHON", "APPDIR", "APPIMAGE", "ARGV0", "OWD"];
    for (k, _) in std::env::vars_os() {
        let k = k.to_string_lossy().into_owned();
        if k == "LD_LIBRARY_PATH" || (k != "LONGSHOT_SHADER_STORE" && DROP.iter().any(|d| k.starts_with(d))) {
            cmd.env_remove(&k);
        }
    }
    configure_store(cmd);
    build_core::driver_caches::apply(cmd);
}

fn progress_of(line: &str) -> Option<f64> {
    line.strip_prefix("@@progress ").and_then(|v| v.trim().parse::<f64>().ok()).filter(|f| (0.0..=1.0).contains(f))
}

/// The game's `@@counts programs|predicted|noted <done> <total>` (the shader programs prepared, the predicted pipelines
/// built, the noted ones built: their real counts, not the weighted bar's) and `@@phase <words>` (a phase with no total yet),
/// for RecompLauncher's text. A game that says neither (an older one) has its `@@progress` alone, and its step's words stay.
fn status_of(line: &str) -> Option<ShaderStatus> {
    if let Some(words) = line.strip_prefix("@@phase ") {
        let words = words.trim();
        return (!words.is_empty()).then(|| ShaderStatus::Phase(words.to_string()));
    }
    let mut parts = line.strip_prefix("@@counts ")?.split_whitespace();
    let (which, done, total) = (parts.next()?, parts.next()?.parse::<u64>().ok()?, parts.next()?.parse::<u64>().ok()?);
    if parts.next().is_some() || total == 0 {
        return None;
    }
    let done = done.min(total);
    match which {
        "programs" => Some(ShaderStatus::Programs { done, total }),
        "predicted" => Some(ShaderStatus::Predicted { done, total }),
        "noted" => Some(ShaderStatus::Noted { done, total }),
        _ => None,
    }
}

/// A line of the game's own: its `@@progress <0..1>` the stage's progress, its `@@counts` and `@@phase` what it has
/// counted ([`status_of`]), its other lines the log.
fn said(r: &Reporter, stream: Option<&'static str>, line: &str) {
    if let Some(f) = progress_of(line) {
        r.progress(f);
    } else if let Some(status) = status_of(line) {
        r.shader_status(status);
    } else if let Some(rest) = line.strip_prefix("@@stage ") {
        r.log(format!("shaders: {}", rest.split_once(' ').map_or(rest, |x| x.1)));
    } else {
        let text = line.strip_prefix("@@").unwrap_or(line);
        if let Some(stream) = stream {
            r.trace(|| tracing::info!(source = "game", stream, code = "shader_output", "{text}"));
        } else {
            r.log(text);
        }
    }
}

/// The preparation, run: the game at `exe` in `folder`, on at most `jobs` CPUs' worth of its pools (its own
/// `LONGSHOT_JOBS`), supervised ([`crate::supervisor`]): a run that dies or hangs
/// inside the driver's compiler is started again without that shader, which a crash also puts in the game's list of
/// programs that driver is not asked for (`cache/longshot_driver_faults.txt`). Whether the shaders were prepared.
pub fn prepare(exe: &Path, folder: &Path, level: CompileShaders, jobs: usize, r: &Reporter) -> bool {
    let cache = cache_of(folder, crate::env);
    let _lock = if cache != folder.join("cache") {
        match shader_receipt::lock(&cache, true) {
            Ok(file) => Some(file),
            Err(e) => return not_prepared(r, &format!("the shared shader cache is unavailable: {e}")),
        }
    } else {
        None
    };
    prepare_in(exe, folder, &cache, None, level, jobs, r)
}

fn prepare_in(
    exe: &Path,
    folder: &Path,
    cache: &Path,
    profile: Option<&Path>,
    level: CompileShaders,
    jobs: usize,
    r: &Reporter,
) -> bool {
    r.stage(Stage::Shaders, "Preparing the shaders");
    if cache != folder.join("cache") {
        note_user(cache, folder);
    }
    match supervised(
        exe,
        folder,
        cache,
        profile,
        level,
        jobs,
        None,
        &|stream, line| said(r, stream, line),
        &|_| {},
        &|| false,
    ) {
        Ok(()) => {
            r.progress(1.0);
            true
        }
        Err(e) => not_prepared(r, &e.why),
    }
}

/// How a preparation that did not get to its end ended: what an early one's choice goes by ([`early_gives_way`]).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum End {
    /// The build stopped it.
    Stopped,
    /// The program could not start or load: not started at all, or the loader's exit status ([`could_not_load`]).
    Unstarted,
    /// No usable Vulkan on this PC (exit status 3): the same on another try.
    NoVulkan,
    /// Silent for [`SILENCE`], or its own watchdog's stuck driver (exit status 4): minutes, and again on another try.
    Stuck,
    /// Anything else: a crash, the supervisor's bounds, a shader cache it could not use.
    Failed,
}

/// Why [`supervised`] did not prepare the shaders: how it ended, and the words for the build's warning.
#[derive(Clone, Debug, PartialEq, Eq)]
struct NotPrepared {
    end: End,
    why: String,
}

/// Whether exit status `code` is the loader's, the program never running its own code: on Linux 127 (the dynamic
/// loader: a library it needs is missing); on Windows (`windows`) an NTSTATUS of the image loader: a DLL not found
/// (0xC0000135), an ordinal (0xC0000138) or entry point (0xC0000139) not found in one, a DLL's initialization failed
/// (0xC0000142), an image of another format (0xC000007B).
fn could_not_load(code: i32, windows: bool) -> bool {
    if windows {
        [0xC000_0135u32, 0xC000_0138, 0xC000_0139, 0xC000_0142, 0xC000_007B].contains(&(code as u32))
    } else {
        code == 127
    }
}

/// Whether an early preparation that ended so gives way to the preparation after the build, in the game folder, with
/// the game itself, rather than leave the shaders to the first start. A program that could not start or load: yes,
/// its driver is the early one's own. No usable Vulkan, or a run stuck for minutes: no, another try ends the same.
/// Any other failure: on Windows (`windows`), whose driver (its stand-ins among the host's own code) no Windows PC ran
/// before, yes; on Linux, as the preparation after the build would, no.
fn early_gives_way(end: End, windows: bool) -> bool {
    match end {
        End::Unstarted => true,
        End::Failed => windows,
        End::Stopped | End::NoVulkan | End::Stuck => false,
    }
}

/// How many programs a run added to the driver faults list at `path` (gpu/vk/driver_faults.h: the programs a driver is
/// never asked again), which was `before` as it began: an early run on Windows that added any gives way. Its list is
/// its own, in its staging folder's caches, seeded from the shader cache folder's ([`Early::start`]), and never put
/// back there: a stand-in reached while a driver call is open would be taken for that program's fault, and left out
/// for good on that driver. The preparation after the build, with the game itself, decides.
fn new_faults(path: &Path, before: &str) -> usize {
    let Ok(now) = std::fs::read_to_string(path) else { return 0 };
    let had: std::collections::HashSet<&str> = before.lines().collect();
    now.lines().filter(|l| !l.trim().is_empty() && !l.starts_with('#') && !had.contains(l)).count()
}

/// Whether a line is the renderer's word that the RGBA16F scene's pipelines are in its cache. Two wordings: a game folder
/// built before the renderer stopped naming the tone mapper is prepared by this builder too (`dev prepare`)
fn says_scene_ready(message: &str) -> bool {
    ["RGBA16F scene cache", "PsychoV35 cache"]
        .iter()
        .any(|cache| message.trim_end().ends_with(&format!("vk: preparation: {cache} ready for the noted pipelines")))
}

/// [`prepare`]'s runs under the supervisor, each line of theirs (and the supervisor's) given to `line`, each run's
/// game process given to `started` as it starts (the memory gate's ticket then counts what it holds, not its whole
/// need on top), until `stop` says the build stopped: `Err` says why the shaders were not prepared. `cache`: the shader
/// cache folder the game keeps them in ([`cache_of`]: told to it in [`SHADER_CACHE_VAR`] when it is not `folder`'s
/// `cache/`), where the supervisor's files are too. `room_mb`: the room the build's memory gate holds for it beside other
/// work ([`prepare_need_mb`]), told to the game in [`ROOM_VAR`]; `None` when nothing else runs beside it.
#[allow(clippy::too_many_arguments)]
fn supervised(
    exe: &Path,
    folder: &Path,
    cache: &Path,
    profile: Option<&Path>,
    level: CompileShaders,
    jobs: usize,
    room_mb: Option<u64>,
    line: &dyn Fn(Option<&'static str>, &str),
    started: &dyn Fn(u32),
    stop: &dyn Fn() -> bool,
) -> std::result::Result<(), NotPrepared> {
    let _ = std::fs::create_dir_all(cache);
    let shared = (cache != folder.join("cache")).then_some(cache);
    let limit = crate::supervisor::entry_limit(crate::env);
    let cache_unavailable = std::cell::Cell::new(false);
    // The renderer reports coverage of RGBA16F pipelines only when scene expansion was requested.
    let psycho_expected = scene_preparation_mode(folder, profile, &crate::env) == Some(PreparationMode::CurveRgba16f);
    let psycho_ready = std::cell::Cell::new(false);
    let report = |stream, message: &str| {
        if says_scene_ready(message) {
            psycho_ready.set(true);
        }
        if message.contains("vk: program cache ")
            && (message.contains("another Longshot is using it: this one runs without it")
                || message.contains("did not open: this run without the cache"))
        {
            cache_unavailable.set(true);
        }
        line(stream, message);
    };
    let unstarted = std::cell::Cell::new(false);
    let start = |extra: &[String]| {
        cache_unavailable.set(false);
        psycho_ready.set(false);
        let ran = run_once(exe, folder, shared, profile, level, jobs, room_mb, extra, &report, started, stop);
        if ran.as_ref().is_err_and(|e| e.kind() != std::io::ErrorKind::Interrupted) {
            unstarted.set(true);
        }
        ran
    };
    let say = |text: String| line(None, &text);
    let not = |end, why: String| Err(NotPrepared { end, why });
    match crate::supervisor::supervise(start, cache, say, limit, crate::supervisor::Policy::default()) {
        Err(e) if e.kind() == std::io::ErrorKind::Interrupted => not(End::Stopped, e.to_string()),
        Err(e) if unstarted.get() => not(End::Unstarted, format!("the game could not start: {e}")),
        Err(e) => not(End::Failed, e.to_string()),
        Ok((_, d)) if d.action == crate::supervisor::Action::Done && cache_unavailable.get() => {
            not(End::Failed, "the renderer could not use its shader cache".into())
        }
        Ok((_, d)) if d.action == crate::supervisor::Action::Done && psycho_expected && !psycho_ready.get() => {
            not(End::Failed, "PsychoV35 pipeline coverage was not confirmed; the cache needs refresh".into())
        }
        Ok((_, d)) if d.action == crate::supervisor::Action::Done => Ok(()),
        Ok((Some(c), _)) if could_not_load(c, cfg!(windows)) => not(
            End::Unstarted,
            if cfg!(windows) {
                format!("the game could not load (status {:#010X})", c as u32)
            } else {
                format!("the game could not load (exit status {c})")
            },
        ),
        // (the supervisor's own reasons: its bounds, a shader of the renderer's own)
        Ok((_, d)) if d.why.is_some() => not(End::Failed, d.why.unwrap_or_default()),
        Ok((None, _)) => not(End::Stuck, "the game printed nothing for 15 minutes and was stopped".into()),
        Ok((Some(3), _)) => not(End::NoVulkan, "no usable Vulkan here".into()),
        // (gpu/vk/vk_main.cpp prepare_watchdog: nothing moved for minutes, the driver stuck after a fault in it)
        Ok((Some(4), _)) => not(End::Stuck, "the GPU driver stopped responding".into()),
        Ok((Some(c), _)) if c < 0 && cfg!(unix) => not(End::Failed, format!("the game was stopped by signal {}", -c)),
        Ok((Some(c), _)) => not(End::Failed, format!("the game stopped with exit status {c}")),
    }
}

/// How often a run's waiter looks at the game besides its lines: whether it ended, whether the build stopped it.
const POLL: Duration = Duration::from_millis(200);

/// How long the lines still in the game's pipes are read once it has ended: a process it started that holds them
/// open (a driver's helper) does not keep the build waiting.
const DRAIN: Duration = Duration::from_secs(2);

/// One run of the game's preparation with `extra` after its own arguments, its lines said as they come: its exit
/// status (a signal's number negated), or `None` when it printed nothing for [`SILENCE`] and was stopped. Ended when
/// `stop` says so (an `Interrupted` error): the build it was for has stopped. The game's process id is given to
/// `started` once it runs.
#[allow(clippy::too_many_arguments)]
fn run_once(
    exe: &Path,
    folder: &Path,
    shared: Option<&Path>,
    profile: Option<&Path>,
    level: CompileShaders,
    jobs: usize,
    room_mb: Option<u64>,
    extra: &[String],
    line: &dyn Fn(Option<&'static str>, &str),
    started: &dyn Fn(u32),
    stop: &dyn Fn() -> bool,
) -> std::io::Result<Option<i32>> {
    let mut cmd = build_core::child::command(exe);
    cmd.args(["--prepare-shaders", "--compile-shaders", level.name()]).args(extra).current_dir(folder);
    game_env(&mut cmd);
    if let Some(profile) = profile {
        crate::play::game_profile(&mut cmd, profile);
    }
    cmd.env("LONGSHOT_JOBS", jobs.to_string());
    if let Some(mb) = room_mb {
        cmd.env(ROOM_VAR, mb.to_string());
    }
    if let Some(dir) = shared {
        cmd.env(SHADER_CACHE_VAR, dir);
    }
    cmd.stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
    // (the game runs only with the builder's channel; this run asks it nothing)
    let passed = build_core::channel::Passed::default();
    let ends = build_core::channel::hello_only(&mut cmd, &passed)?;
    let child = build_core::child::spawn(&mut cmd)?;
    drop(ends);
    passed.pid.store(child.id(), std::sync::atomic::Ordering::SeqCst);
    started(child.id());
    wait_for_child(child, line, stop)
}

/// The chosen device's vendor, device and UUID, in the byte order of a Vulkan cache header.
pub(crate) type PipelineCacheIdentity = [u8; 24];

/// The builder's private subcommand for its Windows pipeline cache probe.
#[cfg(windows)]
pub const PIPELINE_CACHE_PROBE_ARG: &str = "--probe-pipeline-cache-devices";

/// Ask the system Vulkan driver from a bounded subprocess of the builder. Only GPU settings and switches are read
/// from the game folder. The probe starts with the builder's own working directory and environment.
#[cfg(windows)]
pub(crate) fn pipeline_cache_identity(game: &Path, profile: Option<&Path>) -> Option<PipelineCacheIdentity> {
    let exe = std::env::current_exe().ok()?.canonicalize().ok()?;
    let cwd = exe.parent()?;
    if exe.starts_with(game.canonicalize().ok()?) {
        return None;
    }
    let profile = profile.map(|p| game.join(p));
    let get = |key: &str| match key {
        "LONGSHOT_PROFILE" => profile.as_ref().map(|p| p.as_os_str().to_owned()),
        "LONGSHOT_SET" => None, // game_env drops the inherited value before applying the preparation's switches file
        _ => std::env::var_os(key),
    };
    let switches = build_core::game_env::resolve(&get, game, Some(game));
    // Loader manifest overrides can point into the runtime. Skip publication if selecting the same device would
    // require using an override that can load code, or applying the runtime's switches to the loader.
    const LOADER_PATHS: [&str; 8] = [
        "VK_DRIVER_FILES",
        "VK_ICD_FILENAMES",
        "VK_ADD_DRIVER_FILES",
        "VK_LAYER_PATH",
        "VK_ADD_LAYER_PATH",
        "VK_IMPLICIT_LAYER_PATH",
        "VK_ADD_IMPLICIT_LAYER_PATH",
        "VK_LOADER_SETTINGS_PATH",
    ];
    if LOADER_PATHS.iter().any(|key| get(key).is_some_and(|v| !v.is_empty()))
        || switches.set.iter().any(|(key, _)| key.starts_with("VK_") || key == "PATH")
    {
        return None;
    }
    let switch =
        |key: &str| get(key).map(|s| s.to_string_lossy().into_owned()).or_else(|| switches.get(key).map(str::to_owned));
    let validation = switch("RX_VK_VALIDATION")
        .is_some_and(|v| !matches!(v.trim().to_ascii_lowercase().as_str(), "" | "0" | "false" | "off" | "no"));
    let mut cmd = build_core::child::command(&exe);
    cmd.args([PIPELINE_CACHE_PROBE_ARG, if validation { "1" } else { "0" }]).current_dir(cwd);
    cmd.stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped());
    let child = build_core::child::spawn(&mut cmd).ok()?;
    let result = std::cell::Cell::new(None);
    let start = std::time::Instant::now();
    let exit = wait_for_child(
        child,
        &|stream, line| {
            if stream == Some("stdout")
                && let Ok(devices) = serde_json::from_str::<build_core::vulkan::Vulkan>(line)
            {
                result.set(Some(devices));
            }
        },
        &|| start.elapsed() >= Duration::from_secs(10),
    );
    if !matches!(exit, Ok(Some(0))) {
        return None;
    }
    let devices = result.into_inner()?;
    let raw = switch("RX_VK_DEVICE");
    let (mut menu, card) = if raw.is_none() { gpu_settings(game, profile.as_deref()) } else { (0, String::new()) };
    if let Some(value) = switch("LONGSHOT_SET") {
        let (entries, _) = api::settings::run_entries::parse(&value);
        if let Some(value) = entries.get(&("system/graphics".to_owned(), "gpu_device".to_owned()))
            && let Ok(n) = value.trim().trim_matches('"').parse::<i64>()
            && n >= 0
        {
            menu = usize::try_from(n.min(i64::from(i32::MAX))).unwrap_or_default();
        }
    }
    selected_pipeline_cache_identity(&devices.gpus, raw.as_deref(), menu, &card)
}

/// The game's GPU row from settings.toml or an older settings file, and its saved card ID (gpu_choice.h).
#[cfg(any(windows, test))]
fn gpu_settings(game: &Path, profile: Option<&Path>) -> (usize, String) {
    let path = crate::folder::settings_path(profile, game);
    let dir = path.parent().expect("settings folder").to_path_buf();
    let mut menu = 0;
    let mut card = String::new();
    let mut launcher_read = String::new();
    let ini = |text: &str, key: &str| {
        text.lines().rev().filter_map(|line| line.split_once('=')).find(|&(k, _)| k == key).map(|(_, v)| v.to_owned())
    };
    // Look in the old locations the builder would move or copy at game startup. Give-back only reads them.
    let path = if profile.is_none() && !dir.join("settings.toml").exists() && game.join("settings.toml").is_file() {
        game.join("settings.toml")
    } else if path.extension().is_some_and(|ext| ext != "toml") && !dir.join("settings.ini").exists() {
        let old = profile.unwrap_or(game).join("settings.ini");
        if old.is_file() {
            old
        } else if !path.exists() {
            let game_dir = build_core::settings_folder::game_folder_dir(game, build_core::game_layout::organized(game));
            [game_dir.join("settings.ini"), game.join("longshot_options.ini")]
                .into_iter()
                .find(|p| p.is_file())
                .unwrap_or(path)
        } else {
            path
        }
    } else {
        path
    };
    if let Ok(text) = std::fs::read_to_string(&path) {
        if path.extension().is_some_and(|ext| ext == "toml") {
            if let Ok(doc) = text.parse::<toml::Table>() {
                for table in doc.values().filter_map(toml::Value::as_table) {
                    if let Some(value) = table.get("gpu_device")
                        && let Some(n) = value.as_integer().or_else(|| value.as_str()?.trim().parse().ok())
                        && n >= 0
                    {
                        menu = n.min(i64::from(i32::MAX)) as usize;
                    }
                    if let Some(value) = table.get("gpu_device_id").and_then(toml::Value::as_str) {
                        card = value.to_owned();
                    }
                    if let Some(value) = table.get("launcher_read").and_then(toml::Value::as_str) {
                        launcher_read = value.to_owned();
                    }
                }
            }
        } else {
            menu = ini(&text, "gpu_device").map_or(0, |s| atoi(&s).max(0) as usize);
            card = ini(&text, "gpu_device_id").unwrap_or_default();
            launcher_read = ini(&text, "launcher_read").unwrap_or_default();
        }
    }
    if let Ok(text) = std::fs::read_to_string(dir.join(launcher_profile::SETTINGS_LAUNCHER))
        && let Some(value) = ini(&text, "gpu_device")
    {
        let n = atoi(&value).max(0) as usize;
        if !launcher_read
            .split(';')
            .filter_map(|s| s.split_once('='))
            .any(|(key, value)| key == "gpu_device" && atoi(value).max(0) as usize == n)
        {
            menu = n;
        }
    }
    (menu, card)
}

#[cfg(any(windows, test))]
fn atoi(value: &str) -> i32 {
    let value = value.trim_start_matches([' ', '\t', '\n', '\r', '\x0b', '\x0c']);
    let sign_len = usize::from(value.starts_with(['+', '-']));
    let digits = value[sign_len..].bytes().take_while(u8::is_ascii_digit).count();
    if digits == 0 {
        return 0;
    }
    value[..sign_len + digits].parse().unwrap_or(if value.starts_with('-') { i32::MIN } else { i32::MAX })
}

/// Match vk_main.cpp's pick_device: raw index, saved card (or one-based menu index), then score and driver version.
#[cfg(any(windows, test))]
fn selected_pipeline_cache_identity(
    devices: &[build_core::vulkan::Gpu],
    raw: Option<&str>,
    menu: usize,
    card: &str,
) -> Option<PipelineCacheIdentity> {
    let valid = |gpu: &&build_core::vulkan::Gpu| gpu.api >= build_core::vulkan::version(1, 3);
    let usable = || devices.iter().filter(valid);
    let card = card.split([' ', '\t', '\r', '\n', '\0']).next().unwrap_or_default();
    let preferred = match raw {
        Some(raw) => (!raw.is_empty())
            .then(|| atoi(raw))
            .and_then(|n| usize::try_from(n).ok())
            .and_then(|n| devices.get(n))
            .filter(valid),
        None if card.is_empty() => menu.checked_sub(1).and_then(|n| usable().nth(n)),
        None => {
            let mut fields = card.split(':');
            let hex = |s: &str| u32::from_str_radix(s.trim_start_matches("0x"), 16).ok();
            let ids = fields.next().and_then(hex).zip(fields.next().and_then(hex));
            let nth = fields.next().and_then(|s| s.parse::<usize>().ok());
            match (ids, nth, fields.next()) {
                (Some((vendor, device)), Some(nth), None) => {
                    let mut matching = usable().filter(|g| g.vendor == vendor && g.device == device);
                    let mut last = matching.next();
                    for gpu in matching.take(nth) {
                        last = Some(gpu);
                    }
                    last
                }
                _ => None,
            }
        }
    };
    // max_by_key prefers the last equal element. The renderer keeps the first.
    let gpu = preferred.or_else(|| {
        usable().rev().max_by_key(|g| {
            let score = match g.kind {
                2 => 2,
                1 => 1,
                _ => 0,
            };
            (score, g.driver_version)
        })
    })?;
    let mut identity = [0; 24];
    identity[..4].copy_from_slice(&gpu.vendor.to_le_bytes());
    identity[4..8].copy_from_slice(&gpu.device.to_le_bytes());
    identity[8..].copy_from_slice(&gpu.cache_uuid?);
    Some(identity)
}

fn wait_for_child(
    mut child: std::process::Child,
    line: &dyn Fn(Option<&'static str>, &str),
    stop: &dyn Fn() -> bool,
) -> std::io::Result<Option<i32>> {
    let (tx, rx) = mpsc::channel();
    for (stream, pipe) in [
        ("stdout", Box::new(child.stdout.take().expect("piped")) as Box<dyn std::io::Read + Send>),
        ("stderr", Box::new(child.stderr.take().expect("piped")) as _),
    ] {
        let tx = tx.clone();
        std::thread::spawn(move || {
            for line in std::io::BufReader::new(pipe).lines().map_while(std::result::Result::ok) {
                if tx.send((stream, line)).is_err() {
                    break;
                }
            }
        });
    }
    drop(tx);
    let mut heard = std::time::Instant::now();
    let status = loop {
        match rx.recv_timeout(POLL) {
            Ok((stream, l)) => {
                heard = std::time::Instant::now();
                line(Some(stream), &l);
            }
            Err(mpsc::RecvTimeoutError::Disconnected) => std::thread::sleep(POLL),
            Err(mpsc::RecvTimeoutError::Timeout) => {}
        }
        if stop() || heard.elapsed() >= SILENCE {
            let _ = child.kill();
            let _ = child.wait();
            if stop() {
                return Err(std::io::Error::new(std::io::ErrorKind::Interrupted, "the build stopped"));
            }
            return Ok(None);
        }
        if let Some(s) = child.try_wait()? {
            // (ended: what is left in its pipes read, for a moment at most)
            let until = std::time::Instant::now() + DRAIN;
            while let Some(left) = until.checked_duration_since(std::time::Instant::now()) {
                match rx.recv_timeout(left) {
                    Ok((stream, l)) => line(Some(stream), &l),
                    Err(_) => break,
                }
            }
            break s;
        }
    };
    #[cfg(unix)]
    if let Some(sig) = std::os::unix::process::ExitStatusExt::signal(&status) {
        return Ok(Some(-sig));
    }
    Ok(Some(status.code().unwrap_or(-1)))
}

/// The preparation started early, beside the game's compile: as soon as the renderer and the preparation's driver are
/// linked (build_compile's [`RendererReady`](build_compile::RendererReady)) and the finish's assets are made, in a
/// staging folder of the work folder (`<work>/prepare/`: the assets, the renderer, fetched files and the driver named
/// as the game, `longshot`, linked in), once the build's one memory gate has its room beside the compile's jobs. Its
/// lines wait in a channel until the build reaches its shader step ([`Early::finish`]), so its progress never shows as
/// the compile's; from there they are said as they come, and its output is moved into the game folder once it ends. A
/// build that stops before its shader step stops it too ([`Early::stop`]). Only for a game folder whose caches the
/// preparation would make from nothing (a first build, or one whose caches were deleted): the staging folder has none
/// of the folder's own, which a preparation there adds to.
///
/// On Windows (a Windows game built there) the driver is `longshot-game.exe`, the game's own link (its manifest and
/// resources), the renderer is copied in rather than linked (a loaded file can't be replaced there), and it goes into
/// the gate only once its room fits ([`prepare_need_mb`]: every worker the game would give it after the build), never
/// for the gate being empty, as Windows' floor of compilers would come in beside it whatever they need; no room by the
/// shader step, and it gives way to the preparation there.
///
/// The staging folder is the work folder's, not the game folder's: what it is made of (the finish's assets, the
/// renderer, the driver) is the work folder's and is hard-linked in (but Windows' renderer); only what the preparation
/// made crosses to the game folder at the end, copied when the two are on different drives ([`move_into`]). A game
/// folder built for a profile has its caches in the shared shader cache folder ([`shared_dir`]): the preparation writes them
/// there itself, and nothing crosses.
pub struct Early {
    /// The game is Windows' (built on Windows: [`skipped`] leaves one built elsewhere to the PC it runs on).
    windows: bool,
    staging: PathBuf,
    /// Held while the shader step takes what the run made ([`Early::finish`]): a stop then waits for it.
    collecting: std::sync::Mutex<()>,
    cache_lock: std::sync::Mutex<Option<std::fs::File>>,
    /// The shared shader cache folder the game folder's caches are in ([`cache_dir`]), or `None`: its own `cache/`.
    shared: Option<PathBuf>,
    profile: Option<PathBuf>,
    /// The finish's assets' folder, and the files fetched for the game folder (source, its place there).
    finish: PathBuf,
    out: PathBuf,
    fetched: Vec<(PathBuf, PathBuf)>,
    root: PathBuf,
    level: CompileShaders,
    jobs: usize,
    /// The build's memory gate, the compile's too: one `LONGSHOT_MEM_LIMIT_GB` holds both.
    gate: std::sync::Arc<build_core::memory::Gate>,
    stopped: std::sync::atomic::AtomicBool,
    /// The build is at its shader step ([`Early::finish`]): a Windows preparation still waiting for its room gives way
    /// to the one there.
    due: std::sync::atomic::AtomicBool,
    assets: (std::sync::Mutex<Option<bool>>, std::sync::Condvar),
    progress: std::sync::Mutex<Option<f64>>,
    scene_mode: std::sync::Mutex<Option<PreparationMode>>,
    started: std::sync::Mutex<Option<(std::thread::JoinHandle<Prepared>, mpsc::Receiver<ShaderLine>)>>,
}

type ShaderLine = (Option<&'static str>, String);

/// What an early preparation came to: whether it got to its end (its lines went through [`Early::start`]'s channel).
struct Prepared {
    result: std::result::Result<(), String>,
    seconds: f64,
    /// The preparation after the build, in the game folder, does it instead, as without it: its staging folder could
    /// not be made, its driver could not start or load, or on Windows its room in memory did not come before the shader
    /// step, its run failed ([`early_gives_way`]) or the driver faulted on programs ([`new_faults`]).
    gave_way: bool,
}

/// The memory a preparation takes at most (9.3 GB measured on this PC, an RTX 3090: the drivers' compilers on every
/// CPU), asked of the memory gate before it starts. Told it in [`ROOM_VAR`], the game on the segment heap gives its
/// translation a worker past half the CPUs only for each 768 MB past this much (`gpu/vk/prepare_workers.h`, whose
/// `kBaseMB` is this number), so with this much the counts it was measured at.
pub const PREPARE_MB: u64 = 9_500;

/// The variable that tells the game the room the build's memory gate holds for its preparation, in MB: the memory free
/// is not all its own then, since the compilers the gate let in grow into it.
pub const ROOM_VAR: &str = "LONGSHOT_PREPARE_MB";

/// What a worker of the preparation's first part past half the CPUs holds more (gpu/vk/prepare_workers.h
/// kPerWorkerMB), and the most workers it runs (kMaxWorkers).
const PER_WORKER_MB: u64 = 768;
const MAX_WORKERS: usize = 32;

/// The memory the preparation asks the gate for on `cpus` CPUs, which it is told in [`ROOM_VAR`]: [`PREPARE_MB`], and on
/// Windows a worker's more ([`PER_WORKER_MB`]) for each it may run past half the CPUs, up to every CPU ([`MAX_WORKERS`]
/// at most). The game's translation takes a worker past half the CPUs for each 768 MB both of the room past 9,500 MB
/// and of the memory free past 4 GB at its start (gpu/vk/prepare_workers.h count), and counts once: with less room it
/// would keep fewer for its whole run than after the build (6 against 12 on a 12-thread Ryzen 5 5600 took 1,466 s
/// against 904 s). On Windows, where its compiles run side by side on the segment heap, this room is every worker's:
/// let in only once it fits whole with the floor's compilers beside it
/// ([`build_core::memory::Gate::enter_beside_with_room`]), never cut to `LONGSHOT_MEM_LIMIT_GB`, the free memory it
/// finds is past its own 4 GB by every worker's 768 MB and more. On Linux, where every pool keeps its count (half the
/// CPUs for the translation), it asks [`PREPARE_MB`] alone, which the gate holds to the limit, and it is told that
/// ([`Early::start`]: the ticket's need), so it keeps to fewer.
pub fn prepare_need_mb(windows: bool, cpus: usize) -> u64 {
    if !windows {
        return PREPARE_MB;
    }
    let half = (cpus / 2).clamp(1, MAX_WORKERS);
    PREPARE_MB + cpus.min(MAX_WORKERS).saturating_sub(half) as u64 * PER_WORKER_MB
}

impl Early {
    /// An early preparation for game folder `out` (its assets made in `finish`; its caches in `shared`, the shared
    /// shader cache folder, or its own `cache/`), staged in `staging`, let in by the build's memory `gate`, or `None`
    /// when the preparation is not for now ([`skipped`]: a Windows game built on Linux among them), is not from nothing
    /// (the caches have their program cache), or `LONGSHOT_PREPARE_EARLY=0` (after the finish, as before).
    #[allow(clippy::too_many_arguments)]
    pub fn new(
        asked: bool,
        windows: bool,
        get: impl Fn(&str) -> Option<String>,
        out: &Path,
        shared: Option<&Path>,
        finish: &Path,
        staging: &Path,
        fetched: &[(PathBuf, PathBuf)],
        profile: Option<&Path>,
        root: &Path,
        level: CompileShaders,
        jobs: usize,
        gate: &std::sync::Arc<build_core::memory::Gate>,
    ) -> Option<std::sync::Arc<Early>> {
        // (one an earlier build left, stopped outright (Ctrl+C, a kill, the PC off) before it could remove it)
        remove_staging(staging);
        let off = get("LONGSHOT_PREPARE_EARLY").is_some_and(|v| v == "0");
        let caches = shared.map_or_else(|| out.join("cache"), Path::to_path_buf);
        if off || skipped(asked, windows, &get).is_some() || caches.join("longshot_programs.bin").exists() {
            return None;
        }
        let cache_lock = match shared {
            Some(cache) => Some(shader_receipt::lock(cache, false).ok()?),
            None => None,
        };
        if let Some(cache) = shared {
            note_user(cache, out); // (before anything is made in it)
        }
        let early = std::sync::Arc::new(Early {
            windows,
            due: Default::default(),
            collecting: Default::default(),
            cache_lock: std::sync::Mutex::new(cache_lock),
            staging: staging.to_path_buf(),
            profile: profile.map(Path::to_path_buf),
            shared: shared.map(Path::to_path_buf),
            finish: finish.to_path_buf(),
            out: out.to_path_buf(),
            fetched: fetched.to_vec(),
            root: root.to_path_buf(),
            level,
            jobs,
            gate: gate.clone(),
            stopped: Default::default(),
            assets: Default::default(),
            progress: Default::default(),
            scene_mode: Default::default(),
            started: Default::default(),
        });
        let mut running = RUNNING.lock().unwrap_or_else(|e| e.into_inner());
        running.retain(|e| e.strong_count() > 0);
        running.push(std::sync::Arc::downgrade(&early));
        Some(early)
    }

    /// The finish's assets are made (`ok`: all of the ones the preparation reads), or could not be.
    pub fn assets_made(&self, ok: bool) {
        *self.assets.0.lock().unwrap_or_else(|e| e.into_inner()) = Some(ok);
        self.assets.1.notify_all();
    }

    fn stopping(&self) -> bool {
        self.stopped.load(std::sync::atomic::Ordering::SeqCst)
    }

    /// The build stopped before its shader step: the preparation stopped (its game killed, its wait for the assets or
    /// the gate ended) and its thread joined, its staging folder let go. Once [`Early::finish`] took it (an exit
    /// during the shader step, [`stop_early_preparations`]), waited for there: its game is killed the same, and the
    /// shader step removes the staging folder. Nothing to do when it never started.
    pub fn stop(&self) {
        self.stopped.store(true, std::sync::atomic::Ordering::SeqCst);
        {
            // (under the lock, so a thread about to wait sees the flag or is woken)
            let _made = self.assets.0.lock().unwrap_or_else(|e| e.into_inner());
            self.assets.1.notify_all();
        }
        let _collected = self.collecting.lock().unwrap_or_else(|e| e.into_inner());
        let started = self.started.lock().unwrap_or_else(|e| e.into_inner()).take();
        if let Some((handle, _lines)) = started {
            let _ = handle.join();
            remove_staging(&self.staging);
        }
    }

    /// The staging folder made: the assets, the fetched files and the two linked files, each a hard link where it can be
    /// (what the preparation writes, under `cache/`, copied). A staging folder an earlier build left that can't be
    /// removed is an error (the preparation would add to its caches): the shader step prepares in the game folder.
    fn stage(&self, module: &Path, driver: &Path) -> std::io::Result<()> {
        if !remove_staging(&self.staging) {
            return Err(std::io::Error::other("an earlier one is there and could not be removed"));
        }
        std::fs::create_dir_all(&self.staging)?;
        let link = |from: &Path, to: &Path| -> std::io::Result<()> {
            if let Some(d) = to.parent() {
                std::fs::create_dir_all(d)?;
            }
            std::fs::hard_link(from, to).or_else(|_| std::fs::copy(from, to).map(|_| ()))
        };
        if self.finish.is_dir() {
            for rel in build_base::fsx::files_under(&self.finish).map_err(|e| std::io::Error::other(e.to_string()))? {
                let (from, to) = (self.finish.join(&rel), self.staging.join(&rel));
                if rel.starts_with("cache") {
                    // (copied: the preparation writes there, and the finish's own copy is the assets' cache)
                    std::fs::create_dir_all(to.parent().unwrap_or(&self.staging))?;
                    std::fs::copy(&from, &to)?;
                } else {
                    link(&from, &to)?;
                }
            }
        }
        for (from, to) in &self.fetched {
            if let Ok(rel) = to.strip_prefix(&self.out) {
                link(from, &self.staging.join(rel))?;
            }
        }
        let module_at = self.staging.join(module.file_name().unwrap_or_default());
        if self.windows {
            // (a copy: Windows refuses to replace a file a running program has loaded, and a link of the build's own
            // renderer would hold it while the preparation runs, should the link after the compile write it again)
            std::fs::copy(module, &module_at)?;
            // (what the driver imports beside it: a shared FFmpeg's DLLs, build_compile::link_prepare)
            for e in std::fs::read_dir(driver.parent().unwrap_or(Path::new(".")))?.flatten() {
                let dll = Path::new(&e.file_name()).extension().is_some_and(|x| x.eq_ignore_ascii_case("dll"));
                if dll && e.file_type().is_ok_and(|t| t.is_file()) {
                    link(&e.path(), &self.staging.join(e.file_name()))?;
                }
            }
        } else {
            link(module, &module_at)?;
        }
        link(driver, &self.staging.join(build_core::game_layout::program_name(self.windows)))?;
        if self.windows {
            // (its caches its own, in the staging folder, whatever the game folder's are: they start as the shader
            // cache folder's files (its driver faults list among them), the finish's own first)
            let caches = self.shared.clone().unwrap_or_else(|| self.out.join("cache"));
            let own = self.staging.join("cache");
            std::fs::create_dir_all(&own)?;
            for e in std::fs::read_dir(&caches).into_iter().flatten().flatten() {
                let to = own.join(e.file_name());
                if e.file_type().is_ok_and(|t| t.is_file()) && !to.exists() {
                    std::fs::copy(e.path(), &to)?;
                }
            }
        }
        Ok(())
    }

    /// Last reported progress while the preparation runs beside the compile.
    pub fn progress(&self) -> Option<f64> {
        *self.progress.lock().unwrap_or_else(|e| e.into_inner())
    }

    /// The renderer and the driver are linked: the preparation starts on a thread of its own, once the assets are
    /// made and the memory gate has room.
    pub fn start(self: &std::sync::Arc<Self>, module: &Path, driver: &Path) {
        if self.stopping() {
            return;
        }
        let (me, module, driver) = (self.clone(), module.to_path_buf(), driver.to_path_buf());
        let (tx, rx) = mpsc::channel();
        let handle = std::thread::spawn(move || {
            let stopped = || Prepared { result: Err("the build stopped".into()), seconds: 0.0, gave_way: false };
            let give_way = |why: String| Prepared { result: Err(why), seconds: 0.0, gave_way: true };
            let ok = {
                let mut made = me.assets.0.lock().unwrap_or_else(|e| e.into_inner());
                while made.is_none() && !me.stopping() {
                    made = me.assets.1.wait(made).unwrap_or_else(|e| e.into_inner());
                }
                made.unwrap_or(false)
            };
            if me.stopping() {
                return stopped();
            }
            if !ok {
                return Prepared { result: Err("the shader list was not made".into()), seconds: 0.0, gave_way: false };
            }
            if let Err(e) = me.stage(&module, &driver) {
                return give_way(format!("its staging folder: {e}"));
            }
            let quiet = Reporter::to(build_core::report::Format::Text, Box::new(std::io::sink()));
            // (Linux, a game folder for a profile: made in the shared shader cache folder itself; else in the staging
            // folder's, moved in at the shader step: always on Windows, whose driver faults list stays its own)
            let cache = match &me.shared {
                Some(shared) if !me.windows => shared.clone(),
                _ => me.staging.join("cache"),
            };
            let _ = build_assets::seed_pipelines_in(&me.root, &cache, None, &quiet);
            let need = prepare_need_mb(me.windows, build_core::jobs::cpus());
            let room = if me.windows {
                // (Windows' floor lets up to 4 compilers in whatever room is left: let in only with room for its whole
                // need and theirs beside it, a C++ unit's each, the largest mem_need estimates without a measure. Its
                // room not come by the shader step, it gives way to the preparation there, after the build)
                let due = || me.due.load(std::sync::atomic::Ordering::SeqCst);
                me.gate.enter_beside_with_room(need, build_compile::compile::CXX_MB, &|| me.stopping() || due())
            } else {
                me.gate.enter_beside(need, &|| me.stopping())
            };
            let Some(room) = room else {
                if me.stopping() {
                    return stopped();
                }
                return give_way("its room in memory beside the compile did not come".into());
            };
            if me.stopping() {
                return stopped();
            }
            let t = std::time::Instant::now();
            let exe = me.staging.join(build_core::game_layout::program_name(me.windows));
            let scene = scene_preparation_mode(&me.staging, me.profile.as_deref(), &crate::env);
            // (each line kept in the channel for the shader step: none lost if the build never gets there)
            let set_progress = |fraction| *me.progress.lock().unwrap_or_else(|e| e.into_inner()) = fraction;
            set_progress(Some(0.0));
            let line = |stream, l: &str| {
                if let Some(fraction) = progress_of(l) {
                    set_progress(Some(fraction));
                }
                let _ = tx.send((stream, l.to_string()));
            };
            // (Windows: its own driver faults list as it began, new_faults)
            let faults = cache.join(crate::supervisor::FAULTS);
            let before = me.windows.then(|| std::fs::read_to_string(&faults).unwrap_or_default());
            // (each run's game given to the ticket: the gate then counts what it holds as it grows, and only the rest
            // of its need on top, not its whole need on top of the memory it already took from the free)
            let started = |pid| room.started(pid);
            let result = supervised(
                &exe,
                &me.staging,
                &cache,
                me.profile.as_deref(),
                me.level,
                me.jobs,
                // (the room the gate holds, as it let it in (on Linux a limit holds it to the limit): its workers
                // sized to it, not to the memory free)
                Some(room.need()),
                &line,
                &started,
                &|| me.stopping(),
            );
            if scene == scene_preparation_mode(&me.staging, me.profile.as_deref(), &crate::env) {
                *me.scene_mode.lock().unwrap_or_else(|e| e.into_inner()) = scene;
            }
            let left_out = before.map_or(0, |b| new_faults(&faults, &b));
            let (result, gave_way) = match result {
                _ if me.stopping() => (Err("the build stopped".to_string()), false),
                Ok(()) if left_out > 0 => (
                    Err(format!("its GPU driver faulted on {left_out} programs, which the game itself tries again")),
                    true,
                ),
                Ok(()) => (Ok(()), false),
                Err(e) => {
                    let give = early_gives_way(e.end, me.windows) || (left_out > 0 && e.end == End::Failed);
                    (Err(e.why), give)
                }
            };
            set_progress(result.is_ok().then_some(1.0));
            Prepared { result, seconds: t.elapsed().as_secs_f64(), gave_way }
        });
        *self.started.lock().unwrap_or_else(|e| e.into_inner()) = Some((handle, rx));
    }

    /// At the shader step: the early preparation's lines said, those from before the step first (its log in order,
    /// its progress the latest only) and then each as it comes until it ends, and what it made moved into the game
    /// folder's cache. `None`: it never started, it gave way ([`Prepared::gave_way`]), or what it made could not be moved
    /// into the game folder (the preparation then runs there now, as without it); else whether the shaders are
    /// prepared.
    pub fn finish(&self, r: &Reporter) -> Option<bool> {
        self.due.store(true, std::sync::atomic::Ordering::SeqCst);
        let result = self.collect(r);
        if let Some(shared) = &self.shared {
            note_user(shared, &self.out);
        }
        if result == Some(true) {
            let cache = self.shared.clone().unwrap_or_else(|| self.out.join("cache"));
            let scene = *self.scene_mode.lock().unwrap_or_else(|e| e.into_inner());
            if scene.is_some() && scene == scene_preparation_mode(&self.out, self.profile.as_deref(), &crate::env) {
                remember_in(&self.out, &cache, self.profile.as_deref(), self.windows, self.level, crate::env);
            }
        }
        self.cache_lock.lock().unwrap_or_else(|e| e.into_inner()).take();
        result
    }

    fn collect(&self, r: &Reporter) -> Option<bool> {
        let _collecting = self.collecting.lock().unwrap_or_else(|e| e.into_inner());
        let (handle, rx) = self.started.lock().unwrap_or_else(|e| e.into_inner()).take()?;
        r.stage(Stage::Shaders, "Preparing the shaders");
        let t = std::time::Instant::now();
        let (mut last, mut status) = (None, None);
        for (stream, l) in rx.try_iter() {
            match (progress_of(&l), status_of(&l)) {
                (Some(f), _) => last = Some(f),
                // (the latest only, like the progress: what the preparation had counted when the compile ended)
                (None, Some(s)) => status = Some(s),
                (None, None) => said(r, stream, &l),
            }
        }
        if let Some(s) = status {
            r.shader_status(s);
        }
        if let Some(f) = last {
            r.progress(f);
        }
        // (until the thread lets its sender go: at its end, or a panic's; a run silent for SILENCE is stopped)
        for (stream, l) in rx.iter() {
            said(r, stream, &l);
        }
        let Ok(p) = handle.join() else { return Some(not_prepared(r, "its thread stopped")) };
        if p.gave_way {
            let why = p.result.err().unwrap_or_default();
            r.log(format!(
                "shaders: not prepared beside the compile ({why}): they are prepared in the game folder now"
            ));
            remove_staging(&self.staging);
            return None;
        }
        r.log(format!(
            "shaders: prepared beside the compile in {:.0} s; {:.0} s more waited for here",
            p.seconds,
            t.elapsed().as_secs_f64()
        ));
        if let Err(why) = p.result {
            remove_staging(&self.staging);
            return Some(not_prepared(r, &why));
        }
        if self.shared.is_some() && !self.windows {
            // (made in the shared shader cache folder itself: nothing to move)
            remove_staging(&self.staging);
            r.progress(1.0);
            return Some(true);
        }
        let caches = self.shared.clone().unwrap_or_else(|| self.out.join("cache"));
        let own_faults = self.staging.join("cache").join(crate::supervisor::FAULTS);
        // (Windows: its own driver faults list never crosses, new_faults; one that can't be taken out, nothing does)
        if self.windows && std::fs::remove_file(&own_faults).is_err() && own_faults.exists() {
            remove_staging(&self.staging);
            r.log("shaders: not moved from beside the compile (its driver faults list held): they are prepared now");
            return None;
        }
        let moved = move_into(&self.staging.join("cache"), &caches);
        remove_staging(&self.staging);
        if let Err(e) = moved {
            r.log(format!(
                "shaders: what the preparation beside the compile made could not be moved into its shader cache \
                 folder ({e}): they are prepared there now"
            ));
            return None;
        }
        r.progress(1.0);
        Some(true)
    }
}

/// The early preparation's staging folder removed: whether it is gone (or was never there). On Windows a file in it
/// can be held a moment after the preparation's game ended (the loader letting its image go, an antivirus scanning the
/// new executable): tried again for about two seconds, backing off, as build_base::fsx::rename does.
fn remove_staging(dir: &Path) -> bool {
    let mut wait = Duration::from_millis(10);
    for _ in 0..8 {
        match std::fs::remove_dir_all(dir) {
            Ok(()) => return true,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return true,
            Err(_) if cfg!(windows) => {
                std::thread::sleep(wait);
                wait *= 2;
            }
            Err(_) => break,
        }
    }
    std::fs::symlink_metadata(dir).is_err()
}

/// This process's early preparations, for an exit that runs no destructor ([`stop_early_preparations`]).
static RUNNING: std::sync::Mutex<Vec<std::sync::Weak<Early>>> = std::sync::Mutex::new(Vec::new());

/// Every early preparation of this process stopped, its game ended and its staging folder removed, waiting `within` at
/// most: for an exit that runs no destructor (the progress window's Cancel and close, `std::process::exit`), where the
/// build's own stop ([`Early::stop`], on its way out) never comes. Whether all of it was done in time; what is not
/// ends with the process (its game, build_core::child) or at the next build's start (its staging folder,
/// [`Early::new`]).
pub fn stop_early_preparations(within: Duration) -> bool {
    stop_early_where(within, &|_| true)
}

/// [`stop_early_preparations`] for those whose staging folder `which` picks (a test's own, beside the others').
fn stop_early_where(within: Duration, which: &dyn Fn(&Path) -> bool) -> bool {
    // (tried, not waited for: a panic's hook can come while this thread holds it, in Early::new)
    let t = std::time::Instant::now();
    let running: Vec<std::sync::Arc<Early>> = loop {
        match RUNNING.try_lock() {
            Ok(r) => break r.iter().filter_map(std::sync::Weak::upgrade).filter(|e| which(&e.staging)).collect(),
            Err(std::sync::TryLockError::Poisoned(r)) => {
                break r
                    .into_inner()
                    .iter()
                    .filter_map(std::sync::Weak::upgrade)
                    .filter(|e| which(&e.staging))
                    .collect();
            }
            Err(std::sync::TryLockError::WouldBlock) if t.elapsed() < within => {
                std::thread::sleep(Duration::from_millis(10))
            }
            Err(std::sync::TryLockError::WouldBlock) => return false,
        }
    };
    if running.is_empty() {
        return true;
    }
    let (tx, rx) = mpsc::channel();
    std::thread::spawn(move || {
        for e in running {
            e.stop();
            remove_staging(&e.staging);
        }
        let _ = tx.send(());
    });
    rx.recv_timeout(within.saturating_sub(t.elapsed())).is_ok()
}

/// Each entry of folder `from` (a file or a folder) moved into folder `to`, in place of the one of its name there:
/// first beside it under a name of its own (renamed, or copied where `from` is on another drive, then removed from
/// `from`), and only then renamed to its name (an old folder there renamed aside first, and removed once the new one is
/// in). A failure leaves the old one where it was, never neither.
pub fn move_into(from: &Path, to: &Path) -> std::io::Result<()> {
    move_into_with(from, to, &|a, b| build_base::fsx::rename(a, b))
}

/// [`move_into`], its renames made by `rename` (a test's other drive).
fn move_into_with(from: &Path, to: &Path, rename: &dyn Fn(&Path, &Path) -> std::io::Result<()>) -> std::io::Result<()> {
    std::fs::create_dir_all(to)?;
    for e in std::fs::read_dir(from)? {
        let e = e?;
        let (src, dst) = (e.path(), to.join(e.file_name()));
        let beside = build_base::fsx::temporary(&dst);
        let placed = match rename(&src, &beside) {
            Err(err) if err.kind() == std::io::ErrorKind::CrossesDevices => copy_any(&src, &beside),
            other => other,
        };
        if let Err(err) = placed {
            let _ = remove_any(&beside);
            return Err(err);
        }
        let _ = remove_any(&src);
        // (a folder can't be renamed over another: the old one renamed aside first, the new one in, and only then the
        // old one removed; the new one refused, the old one is put back. Never neither)
        let old = (dst.is_dir() && !dst.is_symlink()).then(|| {
            let mut aside = beside.as_os_str().to_os_string();
            aside.push(".old");
            PathBuf::from(aside)
        });
        if let Some(old) = &old {
            let _ = remove_any(old);
            if let Err(err) = rename(&dst, old) {
                let _ = remove_any(&beside);
                return Err(err);
            }
        }
        if let Err(err) = rename(&beside, &dst) {
            if let Some(old) = &old {
                let _ = rename(old, &dst);
            }
            let _ = remove_any(&beside);
            return Err(err);
        }
        if let Some(old) = &old {
            let _ = remove_any(old);
        }
    }
    Ok(())
}

/// A file or a folder's tree copied to `to`.
fn copy_any(from: &Path, to: &Path) -> std::io::Result<()> {
    if from.is_dir() {
        build_base::fsx::copy_tree(from, to).map_err(|e| std::io::Error::other(e.to_string()))
    } else {
        std::fs::copy(from, to).map(|_| ())
    }
}

/// A file or a folder's tree removed; nothing there, nothing to do.
fn remove_any(p: &Path) -> std::io::Result<()> {
    match std::fs::symlink_metadata(p) {
        Ok(m) if m.is_dir() => std::fs::remove_dir_all(p),
        Ok(_) => std::fs::remove_file(p),
        Err(_) => Ok(()),
    }
}

/// The HDR mod selects its curve independently of the scene-format override.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PreparationMode {
    /// No curve patch.
    Standard,
    /// PsychoV35 with the original scene format.
    Curve,
    /// PsychoV35 with additional RGBA16F scene pipelines.
    CurveRgba16f,
}

/// The curve and scene format of the settings the preparation child actually reads.
fn scene_preparation_mode(
    folder: &Path,
    profile: Option<&Path>,
    get: &impl Fn(&str) -> Option<String>,
) -> Option<PreparationMode> {
    // play::game_profile gives an installed pack the parent profile's settings and switches.
    let profile = profile.map(|p| modtool::packs::parent(p).unwrap_or(p));
    let read = |path: &Path| match std::fs::read(path) {
        Ok(bytes) => Some(Some(bytes)),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Some(None),
        Err(_) => None,
    };
    // (the switch as the preparation child gets it: the environment's, else its file of switches', as
    // build_core::game_env gives it the child, with the profile it is given)
    let real = |k: &str| {
        if k == launcher_profile::SWITCH {
            profile.map(|p| p.as_os_str().to_owned())
        } else {
            get(k).map(std::ffi::OsString::from)
        }
    };
    let switch = get("HOS_SCENE_RGBA16F").or_else(|| {
        build_core::game_env::resolve(&real, folder, Some(folder)).get("HOS_SCENE_RGBA16F").map(str::to_owned)
    });
    let enabled = switch.is_none_or(|v| {
        !matches!(
            v.trim_matches(|c| matches!(c, ' ' | '\t' | '\r' | '\n')).to_ascii_lowercase().as_str(),
            "" | "0" | "false" | "off" | "no"
        )
    });
    let mode = |hdr: i64, tone: i64| match (hdr, tone, enabled) {
        (2, 1, true) => PreparationMode::CurveRgba16f,
        (2, 1, false) => PreparationMode::Curve,
        _ => PreparationMode::Standard,
    };
    // (#2434: the settings folder's settings.toml, the game's, its hdr system mod's table; while it holds none, the older file
    // beside it the game reads into it once: a profile's settings/settings.ini, the game folder's settings/ or config/ one.
    // The preparation child opens the profile's path even when it is missing. Gameplay carries the old settings later)
    let dir = match profile {
        Some(p) => p.join(launcher_profile::SETTINGS_DIR),
        None => build_core::settings_folder::game_folder_dir(folder, build_core::game_layout::organized(folder)),
    };
    let mut hdr = 0i64;
    let mut tone = 0i64;
    if let Some(text) = read(&dir.join(launcher_profile::SETTINGS))?.filter(|b| !b.iter().all(u8::is_ascii_whitespace))
    {
        let text = String::from_utf8_lossy(&text);
        let mut table = String::new();
        for line in text.lines().map(str::trim) {
            if let Some(name) = line.strip_prefix('[').and_then(|l| l.strip_suffix(']')) {
                name.trim().trim_matches('"').clone_into(&mut table);
                continue;
            }
            let Some((key, value)) = line.split_once('=').filter(|_| table == "system/hdr") else { continue };
            let value = value.trim().trim_matches('"');
            // (a choice by its label's name, settings_file's name_of, or its number)
            let (setting, n) = match key.trim() {
                "hdr" => (
                    &mut hdr,
                    match value {
                        "off" => 0,
                        "expanded" => 1,
                        "native-the-game-s" => 2,
                        v => v.parse().unwrap_or(0),
                    },
                ),
                "hdr_tone_mapper" => (
                    &mut tone,
                    match value {
                        "vanilla" => 0,
                        "psychov35" => 1,
                        v => v.parse().unwrap_or(0),
                    },
                ),
                _ => continue,
            };
            *setting = n;
        }
        return Some(mode(hdr, tone));
    }
    let old = ["settings.ini", "longshot_options.ini"].map(|n| dir.join(n));
    let bytes = match old.iter().find(|p| p.is_file()) {
        Some(p) => read(p)?,
        None => None,
    };
    if let Some(bytes) = bytes {
        // menu_load ignores lines longer than its 4096-byte buffer, and atoi reads a decimal prefix.
        for line in bytes.split_inclusive(|b| *b == b'\n') {
            if line.len() >= 4095 && !line.ends_with(b"\n") || line.len() > 4095 {
                continue;
            }
            let Some(eq) = line.iter().position(|b| *b == b'=') else { continue };
            let (setting, max) = match &line[..eq] {
                b"hdr" => (&mut hdr, 2),
                b"hdr_tone_mapper" => (&mut tone, 1),
                _ => continue,
            };
            let value = String::from_utf8_lossy(&line[eq + 1..]);
            let v = value.trim_start_matches(|c: char| c.is_ascii_whitespace());
            let n = v
                .bytes()
                .enumerate()
                .take_while(|(i, b)| b.is_ascii_digit() || (*i == 0 && (*b == b'-' || *b == b'+')))
                .count();
            let number =
                if n == 0 || &v[..n] == "+" || &v[..n] == "-" { 0 } else { v[..n].parse::<i32>().ok()? as i64 };
            *setting = number.clamp(0, max);
        }
    }
    Some(mode(hdr, tone))
}

/// Whether [`prepare_unless_kept`] would run the preparation in game folder `folder` now (its last one's key is not
/// this one's, or it has none), read with no Vulkan call and nothing run: a launcher says a wait is coming.
pub fn would_prepare(
    folder: &Path,
    profile: Option<&Path>,
    windows: bool,
    level: CompileShaders,
    get: impl Fn(&str) -> Option<String>,
) -> bool {
    if skipped(true, windows, &get).is_some() {
        return false;
    }
    let cache = cache_of(folder, &get);
    match Preparation::check(folder, &cache, profile, windows, level, &get) {
        Some(p) if p.reuse.is_some() => false,
        // (tried for these very inputs and failed: not again at each start, which rebuilt the folder each time to
        // fail the same way. The game prepares what it needs at its first start; a new driver or renderer tries again)
        Some(p) => !failed_before(folder, &p.record.key),
        None => true,
    }
}

/// The key of the last preparation that failed in a game folder ([`note_failed`]), beside [`PREPARED_KEY`].
pub const FAILED_KEY: &str = "cache/longshot_prepare_failed_key.txt";

/// Whether game folder `folder`'s last preparation failed for `key`.
fn failed_before(folder: &Path, key: &str) -> bool {
    !key.is_empty() && std::fs::read_to_string(folder.join(FAILED_KEY)).is_ok_and(|k| k.trim() == key)
}

/// A preparation of game folder `folder` that failed, noted with its inputs' key (best effort), so the fast check
/// ([`would_prepare`]) does not build again for it until a driver, the renderer, the shader list or the level changes.
pub fn note_failed(
    folder: &Path,
    profile: Option<&Path>,
    windows: bool,
    level: CompileShaders,
    get: impl Fn(&str) -> Option<String>,
) {
    let cache = cache_of(folder, &get);
    if let Some(p) = Preparation::check(folder, &cache, profile, windows, level, &get) {
        let path = folder.join(FAILED_KEY);
        if let Some(dir) = path.parent() {
            let _ = std::fs::create_dir_all(dir);
        }
        let _ = build_base::fsx::write_if_changed(&path, p.record.key.as_bytes());
    }
}

/// [`prepare`], unless the game folder's last preparation was made from the same renderer, shader list, pipeline
/// states, level and drivers ([`Record`], [`driver_id`]): then it would only load and check what it made (13 s on this PC), and the
/// game's first start does that check itself anyway. Whether the shaders are prepared.
#[allow(clippy::too_many_arguments)]
pub fn prepare_unless_kept(
    exe: &Path,
    folder: &Path,
    profile: Option<&Path>,
    windows: bool,
    level: CompileShaders,
    jobs: usize,
    get: impl Fn(&str) -> Option<String>,
    r: &Reporter,
) -> bool {
    let cache = cache_of(folder, &get);
    let _lock = if cache != folder.join("cache") {
        match shader_receipt::lock(&cache, true) {
            Ok(file) => Some(file),
            Err(e) => return not_prepared(r, &format!("the shared shader cache is unavailable: {e}")),
        }
    } else {
        None
    };
    let checked = Preparation::check(folder, &cache, profile, windows, level, &get);
    r.shaders_cached(checked.as_ref().is_some_and(|p| p.reuse.is_some()));
    if let Some(p) = &checked
        && let Some(reuse) = p.reuse
    {
        p.record.write(folder);
        if cache != folder.join("cache") {
            note_user(&cache, folder);
        }
        if matches!(reuse, Reuse::Legacy) {
            // Its historical key describes this installation. Another instance needs a
            // confirmed run against the current cache before it can skip preparation.
            shader_cache::remember_legacy(&cache, &p.driver, &get);
        }
        r.stage(Stage::Shaders, "Preparing the shaders");
        if p.mode != PreparationMode::Standard {
            r.log("shaders: PsychoV35 preparation receipt matches this renderer, shader lists, driver and cache: kept");
        } else {
            r.log("shaders: prepared before from the same renderer, shader list, pipeline lists and drivers: kept");
        }
        r.progress(1.0);
        return true;
    }
    if checked.as_ref().is_some_and(|p| p.mode != PreparationMode::Standard) {
        r.log("shaders: PsychoV35 preparation needs refresh: no matching cache receipt");
    }
    Record::forget(folder);
    let done = prepare_in(exe, folder, &cache, profile, level, jobs, r);
    if let (true, Some(p)) = (done, checked)
        && let Some(now) = Preparation::check(folder, &cache, profile, windows, level, &get)
        && now.record.key == p.record.key
    {
        p.remember(folder, &cache, &get);
    }
    done
}

/// The renderer's early link told to `early` ([`Early::start`]).
pub fn renderer_hook(early: &std::sync::Arc<Early>) -> build_compile::EarlyRenderer {
    struct Hook(std::sync::Arc<Early>);
    impl build_compile::RendererReady for Hook {
        fn ready(&self, module: &Path, driver: &Path) {
            self.0.start(module, driver);
        }
    }
    build_compile::EarlyRenderer(std::sync::Arc::new(Hook(early.clone())))
}

/// The game folder's record of a preparation that got to its end ([`Record`]), for one made elsewhere ([`Early`]).
pub fn remember(
    folder: &Path,
    profile: Option<&Path>,
    windows: bool,
    level: CompileShaders,
    get: impl Fn(&str) -> Option<String>,
) {
    remember_in(folder, &cache_of(folder, &get), profile, windows, level, get);
}

fn remember_in(
    folder: &Path,
    cache: &Path,
    profile: Option<&Path>,
    windows: bool,
    level: CompileShaders,
    get: impl Fn(&str) -> Option<String>,
) {
    if let Some(p) = Preparation::check(folder, cache, profile, windows, level, &get) {
        p.remember(folder, cache, &get);
    }
}

#[derive(Clone, Copy)]
enum Reuse {
    Shared,
    Legacy,
}

struct Preparation {
    record: Record,
    driver: String,
    mode: PreparationMode,
    reuse: Option<Reuse>,
}

impl Preparation {
    fn check(
        folder: &Path,
        cache: &Path,
        profile: Option<&Path>,
        windows: bool,
        level: CompileShaders,
        get: &impl Fn(&str) -> Option<String>,
    ) -> Option<Self> {
        let driver = driver_id(get)?;
        let mode = scene_preparation_mode(folder, profile, get)?;
        let local = Record::read(folder, cache);
        let record = Record::of(folder, windows, level, &driver, mode, &local)?;
        let reuse = shader_cache::store_bounds(cache, get).and_then(|bounds| {
            if shader_receipt::matches(cache, &record.key, &bounds) {
                return Some(Reuse::Shared);
            }
            if bounds.revision != 0 || local.key.is_empty() || !shader_receipt::can_adopt_legacy(cache) {
                return None;
            }
            let matches = local.key == record.key
                || shader_cache::legacy_driver(cache, &driver, get)
                    .and_then(|d| Record::of(folder, windows, level, &d, mode, &record))
                    .is_some_and(|old| old.key == local.key);
            matches.then_some(Reuse::Legacy)
        });
        Some(Self { record, driver, mode, reuse })
    }

    fn remember(&self, folder: &Path, cache: &Path, get: &impl Fn(&str) -> Option<String>) {
        self.record.write(folder);
        if let Some(bounds) = shader_cache::store_bounds(cache, get) {
            shader_receipt::publish(cache, &self.record.key, &bounds);
            shader_cache::remember_legacy(cache, &self.driver, get);
        }
    }
}

/// The record of the last preparation that got to its end, in the game folder's cache (deleted with the caches it
/// describes): the key it was made for.
pub const PREPARED_KEY: &str = "cache/longshot_prepared_key.txt";

/// Inputs common to every preparation: the renderer, the shader list and the shipped pipeline states.
pub fn key_files(windows: bool) -> [&'static str; 3] {
    let renderer = if windows { "longshot_vk.dll" } else { "longshot_vk.so" };
    [renderer, "longshot_shaders.bin", "longshot_pipeline_states_shipped.bin"]
}

/// The caches a preparation leaves in the shader cache folder ([`cache_of`]; gpu/vk: the program cache and its record,
/// the pipeline cache): with one of them gone, the record says nothing.
pub(crate) const LEFT: [&str; 3] = ["longshot_prepared.bin", "longshot_programs.bin", "longshot_vk_pipelines.bin"];

/// Whether shader cache folder `cache` holds what a preparation leaves there ([`LEFT`]).
pub fn has_prepared_outputs(cache: &Path) -> bool {
    LEFT.iter().all(|file| cache.join(file).is_file())
}

/// A preparation's record: each key file's name, size, write time (ns) and SHA-1, and the key.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Record {
    /// Each key file: its name in the game folder, size, write time (ns since 1970) and SHA-1.
    pub files: Vec<(String, u64, u128, String)>,
    /// The key: every file's SHA-1, the level, the drivers, the scene format and any active curve.
    pub key: String,
}

impl Record {
    /// The record of a preparation of the game folder `folder` (a Windows game's: `windows`) at `level` with this PC's
    /// drivers (`driver`: [`driver_id`]), or `None` if a common input ([`key_files`]) or the active curve's
    /// fingerprint is unavailable. A file's SHA-1 is
    /// taken again only when its size or write time is not the one the last record (`last`) holds.
    pub fn of(
        folder: &Path,
        windows: bool,
        level: CompileShaders,
        driver: &str,
        mode: PreparationMode,
        last: &Record,
    ) -> Option<Record> {
        let mut rec = Record::default();
        let mut k = build_base::key::Key::new();
        // Older Psycho receipts can describe a run that read current settings before loading the startup profile.
        let scene = mode == PreparationMode::CurveRgba16f;
        k.text("level", level.name()).text("driver", driver).text("scene rgba16f", if scene { "on-v3" } else { "off" });
        let mut curve_binary = None;
        if mode != PreparationMode::Standard {
            k.text("hdr curve", "psychov35");
            let version = std::fs::read_to_string(folder.join("longshot_version.txt")).unwrap_or_default();
            let stamp = version.lines().find_map(|line| line.strip_prefix("hdr_curve_stamp="));
            if let Some(hash) = stamp.filter(|s| s.len() == 40 && s.bytes().all(|b| b.is_ascii_hexdigit())) {
                k.text("hdr curve stamp", hash);
            } else {
                // Older builds have no stamp. The executable contains the system mod that supplies the patch.
                curve_binary = Some(build_core::game_layout::program_name(windows));
            }
        }
        for name in key_files(windows).into_iter().chain(curve_binary) {
            let path = if name.starts_with("longshot_vk.") || Some(name) == curve_binary {
                folder.join(name)
            } else {
                build_core::game_layout::data(folder).join(name)
            };
            let meta = std::fs::metadata(&path).ok()?;
            let time = meta.modified().ok()?.duration_since(std::time::UNIX_EPOCH).ok()?.as_nanos();
            let size = meta.len();
            let sha = match last.files.iter().find(|f| f.0 == name && f.1 == size && f.2 == time) {
                Some(f) => f.3.clone(),
                None => build_base::key::file_sha1(&path).ok()?,
            };
            k.text(name, &sha);
            rec.files.push((name.to_string(), size, time, sha));
        }
        rec.key = k.hex();
        Some(rec)
    }

    /// The record of the folder's last preparation (an empty one when there is none, or its caches, in `cache`, the
    /// shader cache folder ([`cache_of`]), are gone).
    pub fn read(folder: &Path, cache: &Path) -> Record {
        if !has_prepared_outputs(cache) {
            return Record::default();
        }
        let text = std::fs::read_to_string(folder.join(PREPARED_KEY)).unwrap_or_default();
        let mut rec = Record::default();
        for line in text.lines() {
            match line.split(' ').collect::<Vec<_>>()[..] {
                ["key", key] => rec.key = key.to_string(),
                ["file", name, size, time, sha] => {
                    if let (Ok(size), Ok(time)) = (size.parse(), time.parse()) {
                        rec.files.push((name.to_string(), size, time, sha.to_string()));
                    }
                }
                _ => {}
            }
        }
        rec
    }

    /// Kept in the game folder (best effort: without it the next build prepares again).
    pub fn write(&self, folder: &Path) {
        let mut text: String = self.files.iter().map(|f| format!("file {} {} {} {}\n", f.0, f.1, f.2, f.3)).collect();
        text.push_str(&format!("key {}\n", self.key));
        let path = folder.join(PREPARED_KEY);
        let _ = build_base::fsx::write_if_changed(&path, text.as_bytes());
        // (prepared: an earlier failure's note no longer stands)
        let _ = std::fs::remove_file(folder.join(FAILED_KEY));
    }

    /// The record let go before a preparation starts: one stopped half-way must not count.
    pub fn forget(folder: &Path) {
        let _ = std::fs::remove_file(folder.join(PREPARED_KEY));
    }
}

/// This PC's Vulkan drivers and GPUs, as far as they decide whether the caches a preparation left are still good (a
/// driver update or another GPU makes the driver's own cache, and with it the pipeline cache, start over), read with
/// no Vulkan call: on Linux [`linux_drivers`], on Windows [`windows_drivers`]. `None` elsewhere: the preparation then
/// always runs.
pub fn driver_id(get: impl Fn(&str) -> Option<String>) -> Option<String> {
    if cfg!(windows) {
        Some(windows_drivers(build_core::machine_registry, &get))
    } else if cfg!(target_os = "linux") {
        Some(linux_drivers(&get))
    } else {
        None
    }
}

/// Linux: what the PC has, not what one environment points the loader at: each driver manifest of the system's
/// folders (and the player's own) with its library's size and write time, NVIDIA's version, and each GPU's vendor,
/// device and kernel driver (with its module's version). No VK_DRIVER_FILES, VK_ICD_FILENAMES, VK_ADD_DRIVER_FILES or
/// XDG_DATA_DIRS: an AppImage, Flatpak or Steam runtime that sets them gave another id, so starts from two of them
/// prepared in turn.
fn linux_drivers(get: &impl Fn(&str) -> Option<String>) -> String {
    let mut id = String::new();
    let data_home = get("HOME").map(PathBuf::from).filter(|p| p.is_absolute()).map(|p| p.join(".local/share"));
    let dirs = ["/etc", "/usr/local/share", "/usr/share"].into_iter().map(PathBuf::from).chain(data_home);
    let search: Vec<PathBuf> =
        ["/usr/lib", "/usr/lib64", "/usr/lib/x86_64-linux-gnu", "/lib/x86_64-linux-gnu", "/usr/local/lib"]
            .iter()
            .map(PathBuf::from)
            .collect();
    for dir in dirs.map(|d| Path::new(&d).join("vulkan/icd.d")) {
        let Ok(rd) = std::fs::read_dir(&dir) else { continue };
        let mut manifests: Vec<PathBuf> = rd.flatten().map(|e| e.path()).collect();
        manifests.sort();
        for m in manifests {
            id.push_str(&manifest_stamp(&m, &search));
        }
    }
    if let Ok(v) = std::fs::read_to_string("/proc/driver/nvidia/version") {
        id.push_str(v.lines().next().unwrap_or(""));
        id.push('\n');
    }
    if let Ok(rd) = std::fs::read_dir("/sys/class/drm") {
        let card =
            |n: &str| n.strip_prefix("card").is_some_and(|d| !d.is_empty() && d.bytes().all(|b| b.is_ascii_digit()));
        let mut gpus: Vec<String> = rd
            .flatten()
            .filter(|e| card(&e.file_name().to_string_lossy()))
            .filter_map(|e| {
                let dev = e.path().join("device");
                let read = |f: &str| std::fs::read_to_string(dev.join(f)).map(|s| s.trim().to_string()).ok();
                let driver = std::fs::read_link(dev.join("driver"))
                    .ok()
                    .and_then(|l| l.file_name().map(|n| n.to_string_lossy().into_owned()))
                    .unwrap_or_default();
                let version = std::fs::read_to_string(format!("/sys/module/{driver}/version"))
                    .map(|v| v.trim().to_string())
                    .unwrap_or_default();
                Some(format!("{}:{}:{driver}:{version}", read("vendor")?, read("device")?))
            })
            .collect();
        gpus.sort();
        id.push_str(&format!("gpus {}\n", gpus.join(" ")));
    }
    // Disabling the store embeds SPIR-V in program records. Moving an enabled
    // store preserves its format and generation; its path is not a driver input.
    if get("LONGSHOT_SHADER_STORE").as_deref() == Some("0") {
        id.push_str("LONGSHOT_SHADER_STORE=0\n");
    }
    id
}

/// The loader's list of drivers (each value's name a manifest's path).
const WINDOWS_DRIVERS: &str = r"SOFTWARE\Khronos\Vulkan\Drivers";
/// The display adapters' class: one subkey per adapter (0000, 0001, ...), with the manifest its driver names.
const WINDOWS_ADAPTERS: &str = r"SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}";

/// Windows, from HKEY_LOCAL_MACHINE (`reg`: [`build_core::machine_registry`], a test's stand-in) with no Vulkan call:
/// the loader's driver list and each adapter's driver (its name, device, `DriverVersion` and the manifests its
/// `VulkanDriverName` names, as NVIDIA's, AMD's and Intel's drivers register them), each manifest with its library's
/// size and write time; then the shader store's switch.
fn windows_drivers(
    reg: impl Fn(&str) -> (Vec<(String, String)>, Vec<String>),
    get: &impl Fn(&str) -> Option<String>,
) -> String {
    let system = get("SystemRoot").unwrap_or_else(|| r"C:\Windows".into());
    let search = [Path::new(&system).join("System32")];
    let mut id = String::new();
    let (mut listed, _) = reg(WINDOWS_DRIVERS);
    listed.sort();
    for (manifest, on) in listed {
        id.push_str(&format!("listed {on} "));
        id.push_str(&manifest_stamp(Path::new(&manifest), &search));
    }
    let (_, mut adapters) = reg(WINDOWS_ADAPTERS);
    adapters.sort();
    for a in adapters.iter().filter(|a| !a.is_empty() && a.bytes().all(|b| b.is_ascii_digit())) {
        let (values, _) = reg(&format!(r"{WINDOWS_ADAPTERS}\{a}"));
        let value = |k: &str| values.iter().find(|v| v.0.eq_ignore_ascii_case(k)).map(|v| v.1.as_str());
        let Some(manifests) = value("VulkanDriverName") else { continue };
        id.push_str(&format!(
            "adapter {a} {} {} {}\n",
            value("DriverDesc").unwrap_or(""),
            value("MatchingDeviceId").unwrap_or(""),
            value("DriverVersion").unwrap_or("")
        ));
        for m in manifests.lines().filter(|m| !m.is_empty()) {
            id.push_str(&manifest_stamp(Path::new(m), &search));
        }
    }
    // (whether the drivers' shader cache folders were there is no longer read: the sandbox makes them before each
    // confined start (build_core::sandbox_windows::plan::DRIVER_CACHES), so the id changed after the first one and the
    // next start prepared every shader again in another, empty cache folder. The lines stay as they read once the
    // sandbox made the folders, so a cache folder named after that keeps its name)
    if get("LOCALAPPDATA").is_some() {
        for (vendor, cache) in [("NVIDIA", "DXCache"), ("NVIDIA", "GLCache"), ("AMD", "VkCache")] {
            id.push_str(&format!("{vendor}/{cache} true\n"));
        }
    }
    if get("LONGSHOT_SHADER_STORE").as_deref() == Some("0") {
        id.push_str("LONGSHOT_SHADER_STORE=0\n");
    }
    id
}

/// A driver manifest's line: its path, size and write time, then its library's (`"library_path"`: a path with a folder
/// in it is the manifest's folder's when relative, as the loader takes it; a bare name is looked for in `search`).
fn manifest_stamp(manifest: &Path, search: &[PathBuf]) -> String {
    let mut line = format!("{} {}\n", manifest.display(), file_stamp(manifest));
    let lib = std::fs::read_to_string(manifest).ok().and_then(|t| manifest_library(&t));
    if let Some(lib) = lib {
        let named = Path::new(&lib);
        let at: Vec<PathBuf> = if named.is_absolute() {
            vec![named.to_path_buf()]
        } else if lib.contains(['/', '\\']) {
            // (either separator, as the loader on Windows takes them: `.\nvoglv64.dll`)
            let rel: PathBuf = lib.split(['/', '\\']).collect();
            vec![manifest.parent().unwrap_or(Path::new("")).join(rel)]
        } else {
            search.iter().map(|d| d.join(named)).collect()
        };
        let stamp = at.iter().map(|p| file_stamp(p)).find(|s| s != "missing").unwrap_or_else(|| "missing".into());
        line.push_str(&format!("  {lib} {stamp}\n"));
    }
    line
}

/// A driver manifest's `"library_path"`.
fn manifest_library(text: &str) -> Option<String> {
    let v: serde_json::Value = serde_json::from_str(text).ok()?;
    v.get("ICD")?.get("library_path")?.as_str().map(str::to_string)
}

/// A file's size and write time (ns since 1970), or "missing".
fn file_stamp(path: &Path) -> String {
    match std::fs::metadata(path) {
        Ok(m) => {
            let t = m
                .modified()
                .ok()
                .and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok())
                .map_or(0, |d| d.as_nanos());
            format!("{} {t}", m.len())
        }
        Err(_) => "missing".into(),
    }
}

/// The shaders left to the first start, said: always `false`.
pub fn not_prepared(r: &Reporter, why: &str) -> bool {
    r.warn(
        "shaders_not_prepared",
        format!("The shaders were not prepared now ({why}): the game prepares them at its first start."),
    );
    false
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The preparation's process names every driver shader cache folder that play's does (build_core::run_game's
    /// driver_caches::apply), so what the preparation's driver compiled is in the cache play asks. Linux: before, the
    /// preparation named none, its NVIDIA and Mesa caches the shared ones, play's Longshot's own. Both read this process's
    /// environment, which may name the folders already (a player's, Steam's, a test queue's): so the check runs in a child
    /// of this test program with an environment of its own, which names none and has a cache home in a scratch folder.
    #[test]
    fn the_preparation_names_the_driver_caches_play_does() {
        use std::ffi::OsString;
        const NAMES: [&str; 3] = ["MESA_SHADER_CACHE_DIR", "MESA_GLSL_CACHE_DIR", "__GL_SHADER_DISK_CACHE_PATH"];
        const CHILD: &str = "SHADERS_TEST_DRIVER_CACHES_CHILD";
        if std::env::var_os(CHILD).is_some() {
            let named = |cmd: &Command| -> Vec<(OsString, OsString)> {
                let mut v: Vec<_> =
                    cmd.get_envs().filter_map(|(k, v)| Some((k.to_os_string(), v?.to_os_string()))).collect();
                v.retain(|(k, _)| NAMES.iter().any(|n| k == n));
                v.sort();
                v
            };
            let mut play = Command::new("longshot");
            build_core::driver_caches::apply(&mut play);
            let mut prepare = Command::new("longshot");
            game_env(&mut prepare);
            assert_eq!(named(&prepare), named(&play));
            if cfg!(target_os = "linux") {
                // (no folder named and a cache home that can be written: Longshot's own Mesa folder, for both)
                assert!(
                    named(&prepare).iter().any(|(k, v)| k == "MESA_SHADER_CACHE_DIR" && !v.is_empty()),
                    "the preparation names no Mesa folder of Longshot's own"
                );
            }
            return;
        }
        let home = crate::scratch("driver-caches");
        let mut child = Command::new(std::env::current_exe().unwrap());
        child
            .args(["--exact", "shaders::tests::the_preparation_names_the_driver_caches_play_does", "--test-threads=1"])
            .env(CHILD, "1")
            .env("XDG_CACHE_HOME", &home)
            .env_remove("LONGSHOT_CACHE");
        for n in NAMES {
            child.env_remove(n);
        }
        let out = child.output().unwrap();
        let _ = std::fs::remove_dir_all(&home);
        let said = String::from_utf8_lossy(&out.stdout);
        assert!(out.status.success() && said.contains("1 passed"), "{said}{}", String::from_utf8_lossy(&out.stderr));
    }

    #[test]
    fn pipeline_cache_probe_selects_the_same_gpu_as_the_renderer() {
        use build_core::vulkan::{Gpu, version};
        let gpu = |minor, kind, driver_version, uuid| Gpu {
            api: version(1, minor),
            kind,
            driver_version,
            vendor: 0x8086,
            device: 0x56a0,
            cache_uuid: Some([uuid; 16]),
            ..Gpu::default()
        };
        let devices = [gpu(2, 2, 100, 0), gpu(3, 1, 50, 1), gpu(3, 2, 20, 2), gpu(3, 2, 20, 3)];
        let selected = |raw, menu, card| selected_pipeline_cache_identity(&devices, raw, menu, card).unwrap();
        let mut integrated = [1; 24];
        integrated[..8].copy_from_slice(&[0x86, 0x80, 0, 0, 0xa0, 0x56, 0, 0]);
        assert_eq!(selected(Some("1"), 2, "8086:56a0:1"), integrated);
        assert_eq!(selected(None, 1, ""), integrated);
        assert_eq!(selected(None, 2, "8086:56a0:0"), integrated);
        assert_eq!(selected(None, 1, "8086:56a0:5")[8], 3, "last matching card");
        assert_eq!(selected(None, 1, "10de:1:0")[8], 2, "missing saved card falls back to Auto");
        assert_eq!(selected(Some("0"), 1, "")[8], 2, "raw index without Vulkan 1.3 falls back to Auto");
        assert_eq!(selected(Some(""), 1, "")[8], 2, "an empty RX_VK_DEVICE overrides the menu");
    }

    #[test]
    fn pipeline_cache_probe_reads_gpu_preferences_from_settings() {
        let game = crate::scratch("pipeline-cache-gpu-settings");
        let dir = game.join("settings");
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(game.join("longshot_options.ini"), "gpu_device=2\ngpu_device_id=8086:56a0:0\n").unwrap();
        assert_eq!(gpu_settings(&game, None), (2, "8086:56a0:0".into()));
        std::fs::write(
            dir.join("settings.toml"),
            "[\"system/graphics\"]\ngpu_device = 1\ngpu_device_id = \"8086:56a0:1\"\n[lines]\nlauncher_read = \"gpu_device=2\"\n",
        )
        .unwrap();
        std::fs::write(dir.join("launcher.ini"), "gpu_device=2\n").unwrap();
        assert_eq!(gpu_settings(&game, None), (1, "8086:56a0:1".into()));
        std::fs::write(dir.join("launcher.ini"), "gpu_device=3\n").unwrap();
        assert_eq!(gpu_settings(&game, None), (3, "8086:56a0:1".into()));
        std::fs::remove_dir_all(game).unwrap();
    }

    #[test]
    fn scene_mode_follows_profile_and_switch_sources() {
        use PreparationMode::{Curve, CurveRgba16f, Standard};

        let d = crate::scratch("shader-scene-mode");
        let profile = d.join("profile");
        std::fs::create_dir_all(profile.join("settings")).unwrap();
        std::fs::create_dir_all(d.join("settings")).unwrap();
        std::fs::write(d.join("settings/longshot_options.ini"), "hdr=2\nhdr_tone_mapper=1\n").unwrap();
        let mode = |get: &dyn Fn(&str) -> Option<String>| scene_preparation_mode(&d, Some(&profile), &get);
        assert_eq!(mode(&|_| None), Some(Standard), "preparation uses defaults for a profile without settings");
        assert_eq!(
            scene_preparation_mode(&d, None, &|_| None),
            Some(CurveRgba16f),
            "unprofiled preparation uses the game folder's"
        );
        std::fs::write(profile.join("settings/settings.ini"), "hdr=2\nhdr_tone_mapper=0\n").unwrap();
        assert_eq!(mode(&|_| None), Some(Standard));
        // (#2434: settings.toml, the hdr mod's table, by the choices' names, over the older file)
        std::fs::write(
            profile.join("settings/settings.toml"),
            "[\"system/hdr\"]\nhdr = \"native-the-game-s\"\nhdr_tone_mapper = \"psychov35\"\n",
        )
        .unwrap();
        assert_eq!(mode(&|_| None), Some(CurveRgba16f));
        assert_eq!(mode(&|k| (k == "HOS_SCENE_RGBA16F").then(|| "0".into())), Some(Curve));
        std::fs::remove_file(profile.join("settings/settings.toml")).unwrap();
        std::fs::write(profile.join("settings/settings.ini"), "hdr=2\nhdr_tone_mapper=1\n").unwrap();
        std::fs::write(profile.join("longshot_env.txt"), "HOS_SCENE_RGBA16F=off # disabled\n").unwrap();
        assert_eq!(mode(&|_| None), Some(Curve));
        assert_eq!(mode(&|k| (k == "HOS_SCENE_RGBA16F").then(|| "on".into())), Some(CurveRgba16f));
        std::fs::write(profile.join("longshot_env.txt"), "HOS_SCENE_RGBA16F=on\n").unwrap();
        assert_eq!(mode(&|_| None), Some(CurveRgba16f));
        std::fs::remove_dir_all(d).unwrap();
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn vulkan_manifest_search_ignores_relative_xdg_data_locations() {
        let d = crate::scratch("icd-xdg-home");
        let manifest_dir = d.join(".local/share/vulkan/icd.d");
        std::fs::create_dir_all(&manifest_dir).unwrap();
        let manifest = manifest_dir.join("synthetic-driver.json");
        let get = |key: &str| match key {
            "HOME" => Some(d.display().to_string()),
            "XDG_DATA_HOME" | "XDG_DATA_DIRS" => Some("relative".into()),
            _ => None,
        };
        let before = linux_drivers(&get);
        std::fs::write(&manifest, r#"{"ICD":{"library_path":"test-library"}}"#).unwrap();
        assert_ne!(linux_drivers(&get), before, "the driver in the default user data folder is included");
        std::fs::remove_dir_all(d).unwrap();
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn linux_shader_store_reuses_existing_indices_and_respects_explicit_choices() {
        let d = crate::scratch("xdg-shader-store");
        let get = |key: &str| (key == "XDG_CACHE_HOME").then(|| d.as_os_str().to_owned());
        assert_eq!(shader_store(false, get), d.join("longshot/longshot-builder/shader-store"));
        let earlier = d.join("longshot/shaders");
        std::fs::create_dir_all(&earlier).unwrap();
        std::fs::write(earlier.join("spirv.idx"), b"fixture").unwrap();
        assert_eq!(shader_store(false, get), earlier);
        let isolated = d.join("my portable cache");
        let paths = |k: &str| if k == "LONGSHOT_CACHE" { Some(isolated.as_os_str().to_owned()) } else { get(k) };
        assert_eq!(shader_store(false, paths), isolated.join("shader-store"), "portable cache owns its shader store");
        assert_eq!(shader_store(false, |k| (k == "LONGSHOT_SHADER_STORE").then(|| "0".into())), Path::new("0"));
        std::fs::remove_dir_all(d).unwrap();
    }

    #[test]
    fn a_profile_s_game_folder_keeps_its_shaders_in_the_shared_folder_of_its_translator_and_drivers() {
        let d = crate::scratch("shared-shaders");
        let cache = Path::new("/c");
        let dir = cache_dir(cache, "abc123", "driver one").unwrap();
        assert_eq!(dir.parent().unwrap(), cache.join(SHADERS).join("abc123"));
        assert_eq!(dir.file_name().unwrap().len(), 16);
        assert_ne!(cache_dir(cache, "abc123", "driver two").unwrap(), dir, "another driver: another folder");
        assert!(cache_dir(cache, "../x", "d").is_none() && cache_dir(cache, "", "d").is_none(), "no stamp: none");
        // (a game folder built for no profile, or of no known translator: its own cache/)
        let game = crate::GameSource::Nup(d.join("g.nup"));
        let mut rec = crate::folder::Record::new("v1", &game, &[]);
        rec.write(&d).unwrap();
        std::fs::write(d.join("longshot_version.txt"), "version=v1\ntranslator_stamp=abc123\n").unwrap();
        assert_eq!(translator_of(&d).as_deref(), Some("abc123"));
        assert_eq!(shared_dir(&d, |_| None), None, "built for no profile");
        assert_eq!(cache_of(&d, |_| None), d.join("cache"));
        // (the preparation's record is the game folder's, its cache/ made for it when the caches are elsewhere)
        let rec_key = Record { files: vec![], key: "k".into() };
        rec_key.write(&d);
        assert!(d.join(PREPARED_KEY).is_file());
        rec.stamp =
            Some(crate::folder::Stamp { builder: "b".into(), profile: "p".into(), game: "g".into(), mods: None });
        rec.write(&d).unwrap();
        if let Some(driver) = driver_id(|_| None) {
            let want = cache_dir(&crate::layout::cache_root(crate::env_os), "abc123", &driver);
            assert_eq!(shared_dir(&d, |_| None), want, "a profile's");
            assert_eq!(shared_dir(&d.join("bin"), |_| None), want, "from an old build's bin/ too");
        }
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn when_the_preparation_is_left_to_the_game() {
        assert_eq!(skipped(true, cfg!(windows), |_| None), None);
        assert!(skipped(false, false, |_| None).is_some());
        assert!(skipped(true, false, |k| (k == "LONGSHOT_NO_PREPARE").then(|| "1".into())).is_some());
        assert_eq!(skipped(true, false, |k| (k == "LONGSHOT_NO_PREPARE").then(|| "0".into())), None);
    }

    /// A game folder (a Windows game's: `windows`) with the key files and the caches a preparation leaves.
    fn prepared_folder(name: &str, windows: bool) -> PathBuf {
        let d = crate::scratch(name);
        std::fs::create_dir_all(d.join("cache")).unwrap();
        for f in key_files(windows) {
            std::fs::write(d.join(f), f.as_bytes()).unwrap();
        }
        let cache = d.join("cache");
        std::fs::write(cache.join(LEFT[0]), [1; 48]).unwrap();
        let mut programs = [0; 17];
        programs[..4].copy_from_slice(b"HSP1");
        std::fs::write(cache.join(LEFT[1]), programs).unwrap();
        std::fs::write(cache.join(LEFT[2]), b"pipelines").unwrap();
        d
    }

    #[test]
    fn a_preparation_is_kept_only_while_its_inputs_and_drivers_and_caches_are_the_same() {
        use PreparationMode::Standard;

        for (windows, renderer) in [(false, "longshot_vk.so"), (true, "longshot_vk.dll")] {
            let d = prepared_folder(&format!("shaders-key-{windows}"), windows);
            let none = Record::default();
            let first = Record::of(&d, windows, CompileShaders::Most, "driver 1", Standard, &none).unwrap();
            assert_eq!(first.files[0].0, renderer, "the game's own renderer");
            assert_eq!(
                Record::of(&d, !windows, CompileShaders::Most, "driver 1", Standard, &none),
                None,
                "the other's missing"
            );
            first.write(&d);
            let read = Record::read(&d, &d.join("cache"));
            assert_eq!(read, first);
            let of = |level, driver: &str| Record::of(&d, windows, level, driver, Standard, &read);
            // (the same: the same key, the hashes taken from the record)
            assert_eq!(of(CompileShaders::Most, "driver 1").unwrap().key, first.key);
            // (another level, another driver)
            assert_ne!(of(CompileShaders::All, "driver 1").unwrap().key, first.key);
            assert_ne!(of(CompileShaders::Most, "driver 2").unwrap().key, first.key);
            // (a renderer of other bytes, though the record's size and time may be the same: written again, its time
            // moves)
            std::thread::sleep(std::time::Duration::from_millis(20));
            std::fs::write(d.join(renderer), b"longshot_vk.sx").unwrap();
            assert_ne!(of(CompileShaders::Most, "driver 1").unwrap().key, first.key);
        }
        let d = prepared_folder("shaders-key", false);
        let first = Record::of(&d, false, CompileShaders::Most, "driver 1", Standard, &Record::default()).unwrap();
        first.write(&d);
        let read = Record::read(&d, &d.join("cache"));
        // (a key file missing: no key)
        std::fs::remove_file(d.join("longshot_shaders.bin")).unwrap();
        assert_eq!(Record::of(&d, false, CompileShaders::Most, "driver 1", Standard, &read), None);
        // (a cache it made gone, or the record forgotten: nothing kept)
        std::fs::remove_file(d.join("cache/longshot_vk_pipelines.bin")).unwrap();
        assert_eq!(Record::read(&d, &d.join("cache")), Record::default());
        std::fs::write(d.join("cache/longshot_vk_pipelines.bin"), b"made").unwrap();
        assert_eq!(Record::read(&d, &d.join("cache")), first);
        Record::forget(&d);
        assert_eq!(Record::read(&d, &d.join("cache")).key, "");
    }

    /// A memory gate that lets everything in at once (a test's).
    #[cfg(unix)]
    fn gate() -> std::sync::Arc<build_core::memory::Gate> {
        std::sync::Arc::new(build_core::memory::Gate::with_probes(0, None, 1, || None, |_| None))
    }

    /// A game folder to be, its assets made in `finish/`, and a preparation's driver: a script that makes a program
    /// cache and adds to the notes, as `--prepare-shaders` does, in the folder it runs in.
    #[cfg(unix)]
    fn early_folder(name: &str, exit: i32) -> (PathBuf, PathBuf, PathBuf, PathBuf) {
        use std::os::unix::fs::PermissionsExt;
        let d = crate::scratch(name);
        let (out, finish) = (d.join("game"), d.join("work/finish"));
        std::fs::create_dir_all(finish.join("cache")).unwrap();
        std::fs::create_dir_all(&out).unwrap();
        std::fs::write(finish.join("longshot_shaders.bin"), b"shaders").unwrap();
        std::fs::write(finish.join("cache/longshot_pipelines.bin"), b"notes").unwrap();
        let module = d.join("build/longshot_vk.so");
        std::fs::create_dir_all(module.parent().unwrap()).unwrap();
        std::fs::write(&module, b"renderer").unwrap();
        let driver = d.join("build/prepare/longshot");
        std::fs::create_dir_all(driver.parent().unwrap()).unwrap();
        std::fs::write(
            &driver,
            format!(
                "#!/bin/sh\n[ \"$(basename \"$0\")\" = longshot-game ] && [ -f longshot_vk.so ] && [ -f longshot_shaders.bin ] || exit 9\n\
                 echo '@@progress 0.5'\necho made > cache/longshot_programs.bin\necho ' more' >> cache/longshot_pipelines.bin\n\
                 echo '@@done shaders'\nexit {exit}\n"
            ),
        )
        .unwrap();
        std::fs::set_permissions(&driver, std::fs::Permissions::from_mode(0o755)).unwrap();
        (out, finish, module, driver)
    }

    #[test]
    fn the_scene_is_ready_in_todays_words_and_an_older_renderers() {
        for cache in ["RGBA16F scene cache", "PsychoV35 cache"] {
            let line = |end: &str| format!("[hos host] vk: preparation: {cache} {end}\r\n");
            assert!(says_scene_ready(&line("ready for the noted pipelines")), "{cache}");
            assert!(!says_scene_ready(&line("needs refresh (scene pipelines were not recorded)")), "{cache}");
        }
        assert!(!says_scene_ready("vk: preparation: ready for the noted pipelines"));
    }

    #[cfg(unix)]
    #[test]
    fn an_early_preparation_runs_in_its_staging_folder_and_its_caches_are_moved_into_the_game_folder() {
        let (out, finish, module, driver) = early_folder("shaders-early", 0);
        let profile = out.parent().unwrap().join("selected profile");
        std::fs::create_dir_all(profile.join("settings")).unwrap();
        std::fs::write(profile.join("settings/settings.ini"), "hdr=2\nhdr_tone_mapper=1\n").unwrap();
        let fixture = std::fs::read_to_string(&driver).unwrap();
        let fixture = fixture.replace(
            "echo made > cache/longshot_programs.bin",
            r#"cat "${LONGSHOT_PROFILE:?}/settings/settings.ini" > cache/longshot_programs.bin || exit 10"#,
        );
        let fixture = fixture.replace(
            "echo '@@done shaders'",
            "echo 'vk: preparation: RGBA16F scene cache ready for the noted pipelines'\necho '@@done shaders'",
        );
        std::fs::write(&driver, fixture).unwrap();
        let staging = out.parent().unwrap().join("work/prepare");
        let r = Reporter::to(build_core::report::Format::Text, Box::new(std::io::sink()));
        let new = |asked: bool, windows: bool| {
            Early::new(
                asked,
                windows,
                |_| None,
                &out,
                None,
                &finish,
                &staging,
                &[],
                Some(&profile),
                &out,
                CompileShaders::Most,
                2,
                &gate(),
            )
        };
        assert!(new(false, false).is_none(), "not asked for");
        assert!(new(true, true).is_none(), "a Windows game built on Linux");
        let early = new(true, false).unwrap();
        assert_eq!(early.finish(&r), None, "never started: the preparation runs at the end, as before");
        early.start(&module, &driver);
        early.assets_made(true);
        assert_eq!(early.finish(&r), Some(true));
        assert_eq!(std::fs::read(out.join("cache/longshot_programs.bin")).unwrap(), b"hdr=2\nhdr_tone_mapper=1\n");
        assert_eq!(std::fs::read(out.join("cache/longshot_pipelines.bin")).unwrap(), b"notes more\n");
        assert_eq!(
            std::fs::read(finish.join("cache/longshot_pipelines.bin")).unwrap(),
            b"notes",
            "the assets' own kept"
        );
        assert!(!staging.exists(), "the staging folder let go");
        // (now the folder has its program cache: a preparation there adds to it, after the finish)
        assert!(new(true, false).is_none());
    }

    #[cfg(unix)]
    #[test]
    fn an_early_preparation_that_fails_or_has_no_shader_list_leaves_the_game_folder_as_it_was() {
        let (out, finish, module, driver) = early_folder("shaders-early-fails", 1);
        let staging = out.parent().unwrap().join("work/prepare");
        let r = Reporter::to(build_core::report::Format::Text, Box::new(std::io::sink()));
        let early = Early::new(
            true,
            false,
            |_| None,
            &out,
            None,
            &finish,
            &staging,
            &[],
            None,
            &out,
            CompileShaders::Most,
            2,
            &gate(),
        )
        .unwrap();
        early.start(&module, &driver);
        early.assets_made(true);
        assert_eq!(early.finish(&r), Some(false));
        assert!(!out.join("cache/longshot_programs.bin").exists());
        let early = Early::new(
            true,
            false,
            |_| None,
            &out,
            None,
            &finish,
            &staging,
            &[],
            None,
            &out,
            CompileShaders::Most,
            2,
            &gate(),
        )
        .unwrap();
        early.start(&module, &driver);
        early.assets_made(false);
        assert_eq!(early.finish(&r), Some(false));
        // (its staging folder not made (here a file is where its folder would be): it never ran, so the shader
        // step prepares in the game folder, as without it)
        let blocked = out.parent().unwrap().join("work/blocked");
        std::fs::write(&blocked, b"a file").unwrap();
        let early = Early::new(
            true,
            false,
            |_| None,
            &out,
            None,
            &finish,
            &blocked.join("prepare"),
            &[],
            None,
            &out,
            CompileShaders::Most,
            2,
            &gate(),
        )
        .unwrap();
        early.start(&module, &driver);
        early.assets_made(true);
        assert_eq!(early.finish(&r), None);
        // (a driver that could not load (the loader's 127: a library missing) gives way to the preparation in the game
        // folder; one that ran and failed, as without Vulkan, is not tried again there: another try ends the same)
        for (exit, then) in [(127, None), (3, Some(false))] {
            std::fs::write(&driver, format!("#!/bin/sh\necho 'a line'\nexit {exit}\n")).unwrap();
            let early = Early::new(
                true,
                false,
                |_| None,
                &out,
                None,
                &finish,
                &staging,
                &[],
                None,
                &out,
                CompileShaders::Most,
                2,
                &gate(),
            )
            .unwrap();
            early.start(&module, &driver);
            early.assets_made(true);
            assert_eq!(early.finish(&r), then, "exit {exit}");
            assert!(!staging.exists() && !out.join("cache/longshot_programs.bin").exists());
        }
    }

    /// The game is told the room the gate let it in for, not the room it asked: under `LONGSHOT_MEM_LIMIT_GB` the
    /// gate holds a need above the limit to the limit, and the game would take what it was never given.
    #[cfg(unix)]
    #[test]
    fn an_early_preparation_is_told_the_room_it_was_let_in_for() {
        let (out, finish, module, driver) = early_folder("shaders-early-room", 0);
        let told = out.parent().unwrap().join("told.txt");
        let fixture = std::fs::read_to_string(&driver).unwrap().replace(
            "echo '@@progress 0.5'",
            &format!("echo \"${{{ROOM_VAR}:-none}}\" > '{}'\necho '@@progress 0.5'", told.display()),
        );
        std::fs::write(&driver, fixture).unwrap();
        let staging = out.parent().unwrap().join("work/prepare");
        let r = Reporter::to(build_core::report::Format::Text, Box::new(std::io::sink()));
        let limited = std::sync::Arc::new(build_core::memory::Gate::with_probes(0, Some(6_000), 1, || None, |_| None));
        let early = Early::new(
            true,
            false,
            |_| None,
            &out,
            None,
            &finish,
            &staging,
            &[],
            None,
            &out,
            CompileShaders::Most,
            2,
            &limited,
        )
        .unwrap();
        early.start(&module, &driver);
        early.assets_made(true);
        assert_eq!(early.finish(&r), Some(true));
        assert_eq!(std::fs::read_to_string(&told).unwrap(), "6000\n", "the limit's 6 GB, not its 9.5 GB");
    }

    /// [`early_folder`]'s preparation as a Windows game's (on Linux, where [`Early::new`] refuses one: its parts made
    /// the same, the flag set after), let in by `gate`, its caches in `shared` or its own.
    #[cfg(unix)]
    fn windows_early(
        out: &Path,
        finish: &Path,
        staging: &Path,
        shared: Option<&Path>,
        gate: &std::sync::Arc<build_core::memory::Gate>,
    ) -> std::sync::Arc<Early> {
        let early = Early::new(
            true,
            false,
            |_| None,
            out,
            shared,
            finish,
            staging,
            &[],
            None,
            out,
            CompileShaders::Most,
            2,
            gate,
        );
        let mut early = std::sync::Arc::try_unwrap(early.unwrap()).ok().unwrap();
        early.windows = true;
        std::sync::Arc::new(early)
    }

    /// A Windows game's early preparation: its driver named as the game is there (`longshot-game.exe`), with the DLLs
    /// beside it that it imports and a copy of the renderer, let in only once its room fits; with no room by the shader
    /// step, it gives way to the preparation there.
    #[cfg(unix)]
    #[test]
    fn a_windows_early_preparation_waits_for_its_room_and_gives_way_at_the_shader_step() {
        let (out, finish, module, driver) = early_folder("shaders-early-windows", 0);
        let fixture = std::fs::read_to_string(&driver).unwrap();
        let fixture = fixture.replace("= longshot-game ]", "= longshot-game.exe ] && [ -f avcodec-61.dll ]").replace(
            "[ -f longshot_vk.so ]",
            "[ -f longshot_vk.so ] && [ ! longshot_vk.so -ef ../../build/longshot_vk.so ]",
        );
        std::fs::write(&driver, fixture).unwrap();
        std::fs::write(driver.with_file_name("avcodec-61.dll"), b"ffmpeg").unwrap();
        std::fs::write(driver.with_file_name("objs.rsp"), b"not a library").unwrap();
        let staging = out.parent().unwrap().join("work/prepare");
        let r = Reporter::to(build_core::report::Format::Text, Box::new(std::io::sink()));
        // (4 GB free, floor of 4: the gate empty, but no room)
        let small = std::sync::Arc::new(build_core::memory::Gate::with_probes(0, None, 4, || Some(4_000), |_| None));
        let early = windows_early(&out, &finish, &staging, None, &small);
        early.start(&module, &driver);
        early.assets_made(true);
        assert_eq!(early.finish(&r), None, "no room by the shader step: prepared there");
        assert!(!staging.exists() && !out.join("cache/longshot_programs.bin").exists());
        // (an 8 GB limit, nothing else in: not let in for less than its whole 9.5 GB and the floor's compilers)
        let limited = std::sync::Arc::new(build_core::memory::Gate::with_probes(0, Some(8_192), 4, || None, |_| None));
        let early = windows_early(&out, &finish, &staging, None, &limited);
        early.start(&module, &driver);
        early.assets_made(true);
        std::thread::sleep(Duration::from_millis(500));
        assert_eq!(early.progress(), None, "never let in");
        assert_eq!(early.finish(&r), None);
        // (room: it runs, and its caches go into the game folder)
        let big = std::sync::Arc::new(build_core::memory::Gate::with_probes(0, None, 4, || Some(64_000), |_| None));
        let early = windows_early(&out, &finish, &staging, None, &big);
        early.start(&module, &driver);
        early.assets_made(true);
        let_in(&early);
        assert_eq!(early.finish(&r), Some(true));
        assert_eq!(std::fs::read(out.join("cache/longshot_programs.bin")).unwrap(), b"made\n");
        assert!(!staging.exists());
    }

    /// Until `early` is let into the gate and runs: a test's preparation that must start before the shader step, which
    /// a Windows one past it never does.
    #[cfg(unix)]
    fn let_in(early: &Early) {
        let t = std::time::Instant::now();
        while early.progress().is_none() {
            assert!(t.elapsed() < Duration::from_secs(30), "never let in");
            std::thread::sleep(Duration::from_millis(10));
        }
    }

    /// A Windows game's early run that fails once it ran, or whose driver faulted on a program, gives way to the
    /// preparation after the build, with the game itself. Its driver faults list is its own, in its staging folder,
    /// seeded from the shader cache folder's: what it lists never reaches the game folder's or the shared folder's, not
    /// while it runs (a builder killed then leaves it there) and not by the move at the shader step.
    #[cfg(unix)]
    #[test]
    fn a_windows_early_run_that_fails_or_faults_gives_way_and_lists_no_fault_but_its_own() {
        let (out, finish, module, driver) = early_folder("shaders-early-windows-faults", 0);
        let fixture = std::fs::read_to_string(&driver).unwrap().replace("= longshot-game ]", "= longshot-game.exe ]");
        let staging = out.parent().unwrap().join("work/prepare");
        let shared = out.parent().unwrap().join("shared");
        let faults = crate::supervisor::FAULTS;
        let r = Reporter::to(build_core::report::Format::Text, Box::new(std::io::sink()));
        let big = std::sync::Arc::new(build_core::memory::Gate::with_probes(0, None, 4, || Some(64_000), |_| None));
        let run = |script: String, shared: Option<&Path>| {
            std::fs::write(&driver, script).unwrap();
            let early = windows_early(&out, &finish, &staging, shared, &big);
            early.start(&module, &driver);
            early.assets_made(true);
            let_in(&early);
            early.finish(&r)
        };
        // (it ran and said its progress, then failed: as the stand-in reached)
        assert_eq!(run(fixture.replace("exit 0", "exit 1"), None), None, "prepared after the build");
        // (a fault of its own listed, the shared folder's list seen (it is seeded with it), and a pause in which the
        // shared folder's list is looked at: as a builder killed then would leave it)
        std::fs::create_dir_all(&shared).unwrap();
        let listed = "# Longshot: head\n1002 800161 6eaa646d07ea4e43\n";
        std::fs::write(shared.join(faults), listed).unwrap();
        let mid = out.parent().unwrap().join("mid");
        let faulted = fixture.replace(
            "echo '@@done shaders'",
            &format!(
                "grep -q 6eaa646d07ea4e43 cache/{faults} || exit 8\necho '10de 1 5fa56485a6b07619' >> cache/{faults}\n\
                 touch '{}'\nsleep 1\necho '@@done shaders'",
                mid.display()
            ),
        );
        std::fs::write(&driver, faulted.clone()).unwrap();
        let early = windows_early(&out, &finish, &staging, Some(&shared), &big);
        early.start(&module, &driver);
        early.assets_made(true);
        let t = std::time::Instant::now();
        while !mid.exists() {
            assert!(t.elapsed() < Duration::from_secs(30), "the run never listed its fault");
            std::thread::sleep(Duration::from_millis(10));
        }
        assert_eq!(std::fs::read_to_string(shared.join(faults)).unwrap(), listed, "not while it runs");
        assert_eq!(early.finish(&r), None, "a fault listed: prepared after the build");
        assert_eq!(std::fs::read_to_string(shared.join(faults)).unwrap(), listed, "nor after it");
        assert!(!staging.exists() && !shared.join("longshot_programs.bin").exists(), "nothing of it moved in");
        // (no fault and no failure: done, its caches moved into the shared folder, its list not, which a game played
        // meanwhile added to)
        let played = format!("{listed}10de 2 00000000000000aa\n");
        let meanwhile = fixture.replace(
            "echo '@@done shaders'",
            &format!("printf '%s' '{played}' > '{}'\necho '@@done shaders'", shared.join(faults).display()),
        );
        assert_eq!(run(meanwhile, Some(&shared)), Some(true));
        assert_eq!(std::fs::read(shared.join("longshot_programs.bin")).unwrap(), b"made\n");
        assert_eq!(std::fs::read_to_string(shared.join(faults)).unwrap(), played, "its own copy not moved over it");
        // (the game folder's caches: a list there before stays as it was too)
        std::fs::create_dir_all(out.join("cache")).unwrap();
        std::fs::write(out.join("cache").join(faults), listed).unwrap();
        assert_eq!(run(faulted.replace(&format!("touch '{}'\n", mid.display()), ""), None), None);
        assert_eq!(std::fs::read_to_string(out.join("cache").join(faults)).unwrap(), listed);
        assert!(!out.join("cache/longshot_programs.bin").exists());
    }

    /// The progress window's Cancel ends the builder with `std::process::exit`, which runs no destructor: the build's
    /// own stop never comes, so the early preparation is stopped first (its game ended, its staging folder removed), and
    /// a staging folder left by a builder stopped outright goes at the next build's start.
    #[cfg(unix)]
    #[test]
    fn an_exit_stops_the_early_preparation_and_a_staging_folder_left_goes_at_the_next_build() {
        let (out, finish, module, driver) = early_folder("shaders-early-exit", 0);
        let pid_file = out.parent().unwrap().join("pid");
        let script = std::fs::read_to_string(&driver).unwrap().replace(
            "echo '@@progress 0.5'",
            &format!("echo '@@progress 0.5'\necho $$ > '{}'\nexec sleep 60", pid_file.display()),
        );
        std::fs::write(&driver, script).unwrap();
        let staging = out.parent().unwrap().join("work/prepare");
        let early = Early::new(
            true,
            false,
            |_| None,
            &out,
            None,
            &finish,
            &staging,
            &[],
            None,
            &out,
            CompileShaders::Most,
            2,
            &gate(),
        )
        .unwrap();
        early.start(&module, &driver);
        early.assets_made(true);
        let t = std::time::Instant::now();
        while !pid_file.exists() || std::fs::read_to_string(&pid_file).unwrap().trim().is_empty() {
            assert!(t.elapsed() < Duration::from_secs(30), "the stand-in never ran");
            std::thread::sleep(Duration::from_millis(10));
        }
        let pid: i32 = std::fs::read_to_string(&pid_file).unwrap().trim().parse().unwrap();
        assert!(stop_early_where(Duration::from_secs(10), &|s| s == staging), "done in time");
        assert!(!staging.exists(), "its staging folder removed");
        assert!(!Path::new(&format!("/proc/{pid}")).exists(), "its game ended");
        drop(early);
        // (the same exit once the shader step waits for the run: its game ended before the staging folder goes)
        std::fs::remove_file(&pid_file).unwrap();
        let early = Early::new(
            true,
            false,
            |_| None,
            &out,
            None,
            &finish,
            &staging,
            &[],
            None,
            &out,
            CompileShaders::Most,
            2,
            &gate(),
        )
        .unwrap();
        early.start(&module, &driver);
        early.assets_made(true);
        let t = std::time::Instant::now();
        while !pid_file.exists() || std::fs::read_to_string(&pid_file).unwrap().trim().is_empty() {
            assert!(t.elapsed() < Duration::from_secs(30), "the stand-in never ran");
            std::thread::sleep(Duration::from_millis(10));
        }
        let pid: i32 = std::fs::read_to_string(&pid_file).unwrap().trim().parse().unwrap();
        std::thread::scope(|s| {
            let step =
                s.spawn(|| early.finish(&Reporter::to(build_core::report::Format::Text, Box::new(std::io::sink()))));
            while early.started.lock().unwrap().is_some() {
                std::thread::sleep(Duration::from_millis(5)); // (until the shader step has taken it)
            }
            assert!(stop_early_where(Duration::from_secs(10), &|s| s == staging), "done in time");
            assert!(!Path::new(&format!("/proc/{pid}")).exists(), "its game ended, not only its folder removed");
            assert!(!staging.exists());
            assert_eq!(step.join().unwrap(), Some(false), "not prepared: the build stopped");
        });
        drop(early);
        // (a builder stopped outright left one: the next build's start removes it, early preparation or not)
        std::fs::create_dir_all(staging.join("cache")).unwrap();
        std::fs::write(staging.join("cache/longshot_driver_faults.txt"), b"10de 1 5fa56485a6b07619\n").unwrap();
        let next = Early::new(
            true,
            false,
            |k| (k == "LONGSHOT_PREPARE_EARLY").then(|| "0".to_string()),
            &out,
            None,
            &finish,
            &staging,
            &[],
            None,
            &out,
            CompileShaders::Most,
            2,
            &gate(),
        );
        assert!(next.is_none() && !staging.exists());
    }

    #[test]
    fn a_windows_preparation_is_let_in_with_the_room_for_every_worker_it_gets() {
        assert_eq!(prepare_need_mb(false, 24), PREPARE_MB, "Linux: the base counts, whatever is free");
        // (12 threads: 6 workers, and 6 more with the segment heap at 768 MB each)
        assert_eq!(prepare_need_mb(true, 12), PREPARE_MB + 6 * 768);
        assert_eq!(prepare_need_mb(true, 1), PREPARE_MB);
        // (at most 32 workers: 48 threads give 24, and 8 more; 64 give 32 and none more)
        assert_eq!(prepare_need_mb(true, 48), PREPARE_MB + 8 * 768);
        assert_eq!(prepare_need_mb(true, 64), PREPARE_MB);
    }

    /// The early preparation's lines from before the shader step wait for it (its progress would show as the
    /// compile's), and from the step on are said as they come, not when it ends: a stand-in that says progress and a
    /// line, then waits to be let go before saying more and ending.
    #[cfg(unix)]
    #[test]
    fn an_early_preparation_says_its_progress_at_the_shader_step_as_it_goes() {
        use std::os::unix::fs::PermissionsExt;
        let (out, finish, module, driver) = early_folder("shaders-early-live", 0);
        let d = out.parent().unwrap().to_path_buf();
        let (began, go) = (d.join("began"), d.join("go"));
        std::fs::write(
            &driver,
            format!(
                "#!/bin/sh\necho '@@progress 0.25'\necho 'first line'\ntouch '{}'\n\
                 while [ ! -f '{}' ]; do sleep 0.02; done\n\
                 echo '@@progress 0.75'\necho 'last line'\necho made > cache/longshot_programs.bin\nexit 0\n",
                began.display(),
                go.display()
            ),
        )
        .unwrap();
        std::fs::set_permissions(&driver, std::fs::Permissions::from_mode(0o755)).unwrap();
        let staging = d.join("work/prepare");
        let early = Early::new(
            true,
            false,
            |_| None,
            &out,
            None,
            &finish,
            &staging,
            &[],
            None,
            &out,
            CompileShaders::Most,
            2,
            &gate(),
        )
        .unwrap();
        let said = Said::default();
        let r = std::sync::Arc::new(Reporter::to(build_core::report::Format::Json, Box::new(said.clone())));
        r.stage(Stage::Compile, "Compiling the game");
        early.start(&module, &driver);
        early.assets_made(true);
        let wait_for = |what: &dyn Fn() -> bool, why: &str| {
            let t = std::time::Instant::now();
            while !what() {
                assert!(t.elapsed() < Duration::from_secs(30), "{why}");
                std::thread::sleep(Duration::from_millis(10));
            }
        };
        wait_for(&|| began.exists(), "the stand-in never began");
        std::thread::sleep(Duration::from_millis(100));
        let text = || String::from_utf8_lossy(&said.0.lock().unwrap()).into_owned();
        assert!(!text().contains(r#""fraction":0.25"#), "no progress before the shader step: {}", text());
        assert!(!text().contains("first line"), "kept for the shader step: {}", text());
        let waiting = {
            let (early, r) = (early.clone(), r.clone());
            std::thread::spawn(move || early.finish(&r))
        };
        let progress = r#""type":"progress","stage":"shaders","fraction":0.25"#;
        wait_for(&|| text().contains(progress), "the progress from before the step, said at the step");
        assert!(!waiting.is_finished(), "said while the preparation still runs");
        let now = text();
        let at = |s: &str| now.find(s).unwrap_or_else(|| panic!("{s:?} in {now}"));
        assert!(at(r#""stage":"shaders","text""#) < at("first line") && at("first line") < at(progress), "{now}");
        assert!(!now.contains("last line"), "{now}");
        std::fs::write(&go, b"").unwrap();
        assert_eq!(waiting.join().unwrap(), Some(true));
        let now = text();
        let at = |s: &str| now.find(s).unwrap_or_else(|| panic!("{s:?} in {now}"));
        assert!(at(r#""fraction":0.75"#) < at("last line") && at("last line") < at("prepared beside the compile"));
        assert_eq!(std::fs::read(out.join("cache/longshot_programs.bin")).unwrap(), b"made\n");
    }

    #[test]
    fn the_games_counts_and_phases_are_read_and_a_game_with_neither_is_fraction_only() {
        assert_eq!(
            status_of("@@counts programs 5000 65000"),
            Some(ShaderStatus::Programs { done: 5000, total: 65000 })
        );
        assert_eq!(status_of("@@counts predicted 0 40"), Some(ShaderStatus::Predicted { done: 0, total: 40 }));
        assert_eq!(status_of("@@counts noted 7 9"), Some(ShaderStatus::Noted { done: 7, total: 9 }));
        assert_eq!(
            status_of("@@counts programs 70 65"),
            Some(ShaderStatus::Programs { done: 65, total: 65 }),
            "never past its total"
        );
        assert_eq!(
            status_of("@@phase Saving the pipeline cache"),
            Some(ShaderStatus::Phase("Saving the pipeline cache".into()))
        );
        for other in [
            "@@progress 0.5",
            "@@counts programs 5 0",
            "@@counts programs five 9",
            "@@counts programs 5",
            "@@counts programs 5 9 1",
            "@@counts libraries 5 9",
            "@@phase ",
            "@@stage shaders Preparing shaders",
            "counts programs 5 9",
        ] {
            assert_eq!(status_of(other), None, "{other}");
        }
        // (the fraction alone, as an older game says it: the step's words, no counts)
        let out = Said::default();
        let r = Reporter::to(build_core::report::Format::Lines, Box::new(out.clone()));
        r.stage(Stage::Shaders, "Preparing the shaders");
        said(&r, Some("stdout"), "@@progress 0.500");
        let text = String::from_utf8_lossy(&out.0.lock().unwrap()).into_owned();
        assert_eq!(
            text.lines().collect::<Vec<_>>(),
            ["progress 0.900 Preparing the shaders", "progress 0.950 Preparing the shaders"]
        );
    }

    #[test]
    fn the_games_counts_reach_recomplauncher_s_text_as_they_come() {
        let out = Said::default();
        let r = Reporter::to(build_core::report::Format::Lines, Box::new(out.clone()));
        r.stage(Stage::Shaders, "Preparing the shaders");
        said(&r, Some("stdout"), "@@phase Reading the game's shaders");
        said(&r, Some("stdout"), "@@counts programs 5000 65000");
        said(&r, Some("stdout"), "@@progress 0.014");
        said(&r, Some("stdout"), "@@counts predicted 1 2");
        let text = String::from_utf8_lossy(&out.0.lock().unwrap()).into_owned();
        assert_eq!(
            text.lines().collect::<Vec<_>>(),
            [
                "progress 0.900 Preparing the shaders",
                "progress 0.900 Reading the game's shaders",
                "progress 0.900 Preparing shaders \u{b7} 5,000 of 65,000 programs",
                "progress 0.901 Preparing shaders \u{b7} 5,000 of 65,000 programs",
                "progress 0.901 Building predicted pipelines \u{b7} 1 of 2 pipelines",
            ]
        );
    }

    /// The counts the early preparation made beside the compile are not lost with it: of the lines that waited for
    /// the shader step, the latest counts (and not the ones before) are said at the step, and from there each as it
    /// comes, in the compile's progress never.
    #[cfg(unix)]
    #[test]
    fn an_early_preparation_keeps_its_latest_counts_for_the_shader_step() {
        use std::os::unix::fs::PermissionsExt;
        let (out, finish, module, driver) = early_folder("shaders-early-counts", 0);
        let d = out.parent().unwrap().to_path_buf();
        let (began, go) = (d.join("began"), d.join("go"));
        std::fs::write(
            &driver,
            format!(
                "#!/bin/sh\necho '@@progress 0.10'\necho '@@counts programs 100 1000'\necho '@@counts programs 250 1000'\n\
                 echo '@@progress 0.12'\ntouch '{}'\n\
                 while [ ! -f '{}' ]; do sleep 0.02; done\n\
                 echo '@@counts predicted 5 50'\necho '@@progress 0.90'\necho made > cache/longshot_programs.bin\nexit 0\n",
                began.display(),
                go.display()
            ),
        )
        .unwrap();
        std::fs::set_permissions(&driver, std::fs::Permissions::from_mode(0o755)).unwrap();
        let early = Early::new(
            true,
            false,
            |_| None,
            &out,
            None,
            &finish,
            &d.join("work/prepare"),
            &[],
            None,
            &out,
            CompileShaders::Most,
            2,
            &gate(),
        )
        .unwrap();
        let said = Said::default();
        let r = std::sync::Arc::new(Reporter::to(build_core::report::Format::Lines, Box::new(said.clone())));
        r.stage(Stage::Compile, "Compiling the game");
        early.start(&module, &driver);
        early.assets_made(true);
        let wait_for = |what: &dyn Fn() -> bool, why: &str| {
            let t = std::time::Instant::now();
            while !what() {
                assert!(t.elapsed() < Duration::from_secs(30), "{why}");
                std::thread::sleep(Duration::from_millis(10));
            }
        };
        wait_for(&|| began.exists(), "the stand-in never began");
        std::thread::sleep(Duration::from_millis(100));
        let text = || String::from_utf8_lossy(&said.0.lock().unwrap()).into_owned();
        assert!(!text().contains("programs"), "no counts on the compile's bar: {}", text());
        let waiting = {
            let (early, r) = (early.clone(), r.clone());
            std::thread::spawn(move || early.finish(&r))
        };
        let now = {
            wait_for(&|| text().contains("250 of 1,000 programs"), "the latest counts, said at the step");
            text()
        };
        assert!(!now.contains("100 of 1,000"), "only the latest: {now}");
        assert!(!waiting.is_finished(), "said while the preparation still runs");
        std::fs::write(&go, b"").unwrap();
        assert_eq!(waiting.join().unwrap(), Some(true));
        assert!(text().contains("Building predicted pipelines \u{b7} 5 of 50 pipelines"), "{}", text());
    }

    /// A build that stops before its shader step stops its early preparation: the game it runs killed, the thread
    /// joined, the staging folder gone; and one still waiting for its assets is let go too.
    #[cfg(unix)]
    #[test]
    fn a_build_that_stops_stops_its_early_preparation() {
        use std::os::unix::fs::PermissionsExt;
        let (out, finish, module, driver) = early_folder("shaders-early-stop", 0);
        let d = out.parent().unwrap().to_path_buf();
        let pid_file = d.join("pid");
        std::fs::write(&driver, format!("#!/bin/sh\necho $$ > '{}'\nexec sleep 600\n", pid_file.display())).unwrap();
        std::fs::set_permissions(&driver, std::fs::Permissions::from_mode(0o755)).unwrap();
        let staging = d.join("work/prepare");
        let new = || {
            Early::new(
                true,
                false,
                |_| None,
                &out,
                None,
                &finish,
                &staging,
                &[],
                None,
                &out,
                CompileShaders::Most,
                2,
                &gate(),
            )
            .unwrap()
        };
        let early = new();
        early.start(&module, &driver);
        early.assets_made(true);
        let t = std::time::Instant::now();
        while !pid_file.exists() {
            assert!(t.elapsed() < Duration::from_secs(30), "the stand-in never began");
            std::thread::sleep(Duration::from_millis(10));
        }
        std::thread::sleep(Duration::from_millis(50));
        let pid = std::fs::read_to_string(&pid_file).unwrap().trim().to_string();
        let t = std::time::Instant::now();
        early.stop();
        assert!(t.elapsed() < Duration::from_secs(10), "stop waited for the game");
        let alive = std::fs::read_to_string(format!("/proc/{pid}/stat"))
            .is_ok_and(|st| !st.rsplit(')').next().is_some_and(|r| r.trim_start().starts_with('Z')));
        assert!(!alive, "the game outlived the build");
        assert!(!staging.exists(), "the staging folder let go");
        assert_eq!(early.finish(&Reporter::to(build_core::report::Format::Text, Box::new(std::io::sink()))), None);
        // (stopped while it still waits for the finish's assets: it never starts the game)
        let waiting = new();
        waiting.start(&module, &driver);
        let _ = std::fs::remove_file(&pid_file);
        waiting.stop();
        assert!(!pid_file.exists());
    }

    #[test]
    fn a_preparation_s_caches_move_across_drives_and_the_old_ones_go_only_once_the_new_are_in() {
        let d = crate::scratch("shaders-move");
        let (from, to) = (d.join("work/prepare/cache"), d.join("game/cache"));
        std::fs::create_dir_all(from.join("store")).unwrap();
        std::fs::write(from.join("longshot_programs.bin"), b"new programs").unwrap();
        std::fs::write(from.join("store/a"), b"new a").unwrap();
        std::fs::create_dir_all(to.join("store")).unwrap();
        std::fs::write(to.join("store/old"), b"old").unwrap();
        std::fs::write(to.join("longshot_driver_faults.txt"), b"kept").unwrap();
        // (another drive: a rename out of the staging folder refused, as EXDEV)
        let other_drive = |a: &Path, b: &Path| {
            if a.starts_with(d.join("work")) {
                return Err(std::io::Error::from(std::io::ErrorKind::CrossesDevices));
            }
            std::fs::rename(a, b)
        };
        move_into_with(&from, &to, &other_drive).unwrap();
        assert_eq!(std::fs::read(to.join("longshot_programs.bin")).unwrap(), b"new programs");
        assert_eq!(std::fs::read(to.join("store/a")).unwrap(), b"new a");
        assert!(!to.join("store/old").exists(), "the old folder replaced whole");
        assert_eq!(std::fs::read(to.join("longshot_driver_faults.txt")).unwrap(), b"kept");
        assert_eq!(std::fs::read_dir(&from).unwrap().count(), 0, "moved, not left");
        assert_eq!(std::fs::read_dir(&to).unwrap().count(), 3, "no temporary left");
        // (a copy that fails part way: the game folder's own stays)
        std::fs::create_dir_all(from.join("store")).unwrap();
        std::fs::write(from.join("store/b"), b"b").unwrap();
        let full = |_: &Path, _: &Path| Err(std::io::Error::other("no room"));
        assert!(move_into_with(&from, &to, &full).is_err());
        assert_eq!(std::fs::read(to.join("store/a")).unwrap(), b"new a");
        assert_eq!(std::fs::read_dir(&to).unwrap().count(), 3, "no temporary left");
        // (the new folder's last rename into its name refused: the old folder is put back, not lost with it)
        let last_refused = |a: &Path, b: &Path| {
            if b == to.join("store") && !a.to_string_lossy().ends_with(".old") {
                return Err(std::io::Error::other("held"));
            }
            std::fs::rename(a, b)
        };
        assert!(move_into_with(&from, &to, &last_refused).is_err());
        assert_eq!(std::fs::read(to.join("store/a")).unwrap(), b"new a", "the old folder kept");
        assert_eq!(std::fs::read_dir(&to).unwrap().count(), 3, "no temporary left");
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn windows_drivers_are_read_from_the_registry_with_their_files() {
        let d = crate::scratch("shaders-windows");
        let (icd, lib) = (d.join("nv-vk64.json"), d.join("nvoglv64.dll"));
        std::fs::write(&icd, r#"{"file_format_version": "1.0.0", "ICD": {"library_path": ".\\nvoglv64.dll"}}"#)
            .unwrap();
        std::fs::write(&lib, b"driver").unwrap();
        let version = std::cell::Cell::new("32.0.15.6094");
        let icd_text = icd.display().to_string();
        let reg = |path: &str| -> (Vec<(String, String)>, Vec<String>) {
            match path {
                WINDOWS_DRIVERS => (vec![(icd_text.clone(), "0".into())], vec![]),
                WINDOWS_ADAPTERS => (vec![], vec!["0000".into(), "Configuration".into()]),
                p if p == format!(r"{WINDOWS_ADAPTERS}\0000") => (
                    vec![
                        ("DriverDesc".into(), "NVIDIA GeForce RTX 3090".into()),
                        ("DriverVersion".into(), version.get().into()),
                        ("VulkanDriverName".into(), icd_text.clone()),
                    ],
                    vec![],
                ),
                _ => (vec![], vec![]),
            }
        };
        let env = |k: &str| (k == "LOCALAPPDATA").then(|| d.display().to_string());
        let first = windows_drivers(reg, &env);
        assert!(first.contains("NVIDIA GeForce RTX 3090") && first.contains("32.0.15.6094"), "{first}");
        assert!(!first.contains("missing"), "the library beside its manifest: {first}");
        assert_eq!(windows_drivers(reg, &env), first);
        // (a driver update: its version, or its library's bytes)
        version.set("32.0.15.7000");
        assert_ne!(windows_drivers(reg, &env), first);
        version.set("32.0.15.6094");
        std::fs::write(&lib, b"driver 2.1").unwrap();
        let updated = windows_drivers(reg, &env);
        assert_ne!(updated, first);
    }

    /// The Windows sandbox makes the drivers' shader cache folders in `%LOCALAPPDATA%` before each confined start
    /// (build_core::sandbox_windows::plan::DRIVER_CACHES, those of the PC's GPUs). The drivers' id, which
    /// names the shader cache folder and keys the preparation, is the same before and after: else the start after the
    /// first confined one found another, empty cache folder and prepared every shader again.
    #[test]
    fn windows_drivers_are_the_same_once_the_sandbox_made_the_drivers_cache_folders() {
        let d = crate::scratch("shaders-windows-sandbox-caches");
        let local = d.join("Local");
        std::fs::create_dir_all(&local).unwrap();
        let reg = |_: &str| -> (Vec<(String, String)>, Vec<String>) { (vec![], vec![]) };
        let env = |k: &str| (k == "LOCALAPPDATA").then(|| local.display().to_string());
        let before = windows_drivers(reg, &env);
        for c in build_core::sandbox_windows::plan::DRIVER_CACHES {
            // (the list is written with Windows' separator; this test runs on Linux too)
            std::fs::create_dir_all(c.split('\\').fold(local.clone(), |d, part| d.join(part))).unwrap();
        }
        assert_eq!(windows_drivers(reg, &env), before, "the sandbox's folders changed the drivers' id");
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn the_drivers_are_known_on_linux_and_where_their_caches_are_is_no_part_of_them() {
        let id = driver_id(|_| None);
        assert_eq!(id.is_some(), cfg!(any(windows, target_os = "linux")));
        if let Some(id) = id
            && cfg!(target_os = "linux")
        {
            for var in [
                "__GL_SHADER_DISK_CACHE_PATH",
                "MESA_SHADER_CACHE_DIR",
                "XDG_CACHE_HOME",
                "LONGSHOT_SHADER_STORE",
                "VK_DRIVER_FILES",
                "VK_ICD_FILENAMES",
                "VK_ADD_DRIVER_FILES",
                "XDG_DATA_DIRS",
            ] {
                assert_eq!(driver_id(|k| (k == var).then(|| "/elsewhere".into())).unwrap(), id, "{var}");
            }
            assert_ne!(driver_id(|k| (k == "LONGSHOT_SHADER_STORE").then(|| "0".into())).unwrap(), id);
        }
    }

    #[test]
    fn a_preparation_is_coming_when_its_key_moved() {
        let d = prepared_folder("shaders-would", false);
        assert!(would_prepare(&d, None, false, CompileShaders::Most, |_| None), "no record yet");
        remember(&d, None, false, CompileShaders::Most, |_| None);
        assert_eq!(would_prepare(&d, None, false, CompileShaders::Most, |_| None), driver_id(|_| None).is_none());
        assert!(would_prepare(&d, None, false, CompileShaders::All, |_| None), "another level");
        assert!(
            !would_prepare(&d, None, false, CompileShaders::Most, |k| (k == "LONGSHOT_NO_PREPARE").then(|| "1".into()))
        );
    }

    #[test]
    fn a_large_unrelated_profile_setting_does_not_prevent_reuse() {
        let d = prepared_folder("shaders-large-setting", false);
        let profile = d.join("profile");
        std::fs::create_dir_all(profile.join("settings")).unwrap();
        std::fs::write(profile.join("settings/settings.ini"), "hdr=2\nauto_for=9876543210abcdef\nhdr_tone_mapper=1\n")
            .unwrap();
        let none = |_: &str| None;
        std::fs::write(d.join(build_core::game_layout::program_name(false)), b"game with curve").unwrap();
        assert_eq!(scene_preparation_mode(&d, Some(&profile), &none), Some(PreparationMode::CurveRgba16f));
        assert!(would_prepare(&d, Some(&profile), false, CompileShaders::Most, none));
        remember(&d, Some(&profile), false, CompileShaders::Most, none);
        assert_eq!(would_prepare(&d, Some(&profile), false, CompileShaders::Most, none), driver_id(none).is_none());
        std::fs::remove_dir_all(d).unwrap();
    }

    /// A preparation that failed is not tried again at each start for the same inputs (each start rebuilt the folder
    /// for it, to fail again), and is again once they change or it succeeds.
    #[test]
    fn a_failed_preparation_is_not_retried_for_the_same_inputs() {
        let d = prepared_folder("shaders-failed", false);
        let none = |_: &str| None;
        assert!(would_prepare(&d, None, false, CompileShaders::Most, none), "never prepared");
        note_failed(&d, None, false, CompileShaders::Most, none);
        // (no driver id on this system: nothing to key it by, and it is coming as before)
        assert_eq!(would_prepare(&d, None, false, CompileShaders::Most, none), driver_id(none).is_none());
        assert!(would_prepare(&d, None, false, CompileShaders::All, none), "another level: tried again");
        remember(&d, None, false, CompileShaders::Most, none);
        assert!(!d.join(FAILED_KEY).exists(), "prepared: the failure's note gone");
    }

    /// A buffer a test's reporter writes to.
    #[derive(Clone, Default)]
    struct Said(std::sync::Arc<std::sync::Mutex<Vec<u8>>>);

    impl std::io::Write for Said {
        fn write(&mut self, b: &[u8]) -> std::io::Result<usize> {
            self.0.lock().unwrap().extend_from_slice(b);
            Ok(b.len())
        }
        fn flush(&mut self) -> std::io::Result<()> {
            Ok(())
        }
    }

    /// The build's preparation, supervised, with a stand-in game: its first run dies inside the driver compiling one
    /// program; the second, started past it and told to leave it out, finishes. The build says the culprit, lists it
    /// in the game's faults file, and the shaders are prepared (#2323).
    #[cfg(unix)]
    #[test]
    fn a_shader_that_kills_the_preparation_costs_that_shader_and_the_build_prepares_the_rest() {
        use std::os::unix::fs::PermissionsExt;
        let folder = crate::scratch("shaders-supervised");
        let exe = folder.join(build_core::game_layout::program_name(false));
        std::fs::write(
            &exe,
            r#"#!/bin/sh
journal=; from=0; skip=
while [ $# -gt 0 ]; do
  case "$1" in --prepare-journal) journal=$2; shift ;; --prepare-from) from=$2; shift ;; --prepare-skip) skip=$2; shift ;; esac
  shift
done
echo '@@stage shaders Preparing shaders'
[ "$(cat "$journal.pending")" = LSJ1+ ] || exit 7
printf 'run 10de 0a0b0c0d %x\n' "$from" >> "$journal"
if [ "$from" = 0 ]; then
  printf 'b 1 compute 10de 0a0b0c0d 00000000000000aa 0000000000000000\n' >> "$journal"
  kill -9 $$
fi
n=$((from + 1))
printf 'b %x graphics 10de 0a0b0c0d 00000000000000bb 0000000000000000\ne %x 0 1\n' $n $n >> "$journal"
echo "asked $(cat "$skip")"
echo '@@done shaders'
"#,
        )
        .unwrap();
        std::fs::set_permissions(&exe, std::fs::Permissions::from_mode(0o755)).unwrap();
        let said = Said::default();
        let r = Reporter::to(build_core::report::Format::Text, Box::new(said.clone()));
        assert!(
            prepare(&exe, &folder, CompileShaders::Most, 1, &r),
            "{}",
            String::from_utf8_lossy(&said.0.lock().unwrap())
        );
        let text = String::from_utf8_lossy(&said.0.lock().unwrap()).into_owned();
        assert!(text.contains("asked skip 00000000000000aa") && text.contains("done shaders"), "{text}");
        assert!(text.contains("compute pipeline of program 00000000000000aa") && text.contains("left out"), "{text}");
        assert!(!text.contains("shaders were not prepared"), "{text}");
        let cache = folder.join("cache");
        let faults = std::fs::read_to_string(cache.join(crate::supervisor::FAULTS)).unwrap();
        assert!(faults.ends_with("10de 0a0b0c0d 00000000000000aa\n") && faults.lines().count() == 3, "{faults:?}");
        let mut left: Vec<String> =
            std::fs::read_dir(&cache).unwrap().map(|e| e.unwrap().file_name().to_string_lossy().into_owned()).collect();
        left.sort();
        assert_eq!(left, [crate::supervisor::FAULTS, crate::supervisor::RESULTS]);
        let _ = std::fs::remove_dir_all(&folder);
    }
}

#[cfg(all(test, unix))] // (its stand-in game is a shell script)
#[path = "shaders_outcome_tests.rs"]
mod outcome_tests;
