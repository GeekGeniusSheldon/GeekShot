//! The game side's runtime: the services, the loader and the script engine, made at the first acquire phase and run
//! once a phase on the game's main thread (game/DESIGN.md, "Threads").
//!
//! `game_init` (on the host's main thread) installs the core, scans the mods (the loader's finding part needs no main
//! thread: [`loader_config`], `Loader::scan`) and adds the acquire phase's callback; the runtime itself is made at that
//! callback's first run, since everything in it belongs to the main thread: its services keep their state in
//! `RefCell`s, its scripts in `Rc`s, and the loader's start of the mods needs the main thread's token, which only the
//! phase makes. From then on every call into it is made under the token, one at a time.

use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, OnceLock, PoisonError, TryLockError};

use api::loader::{Loader, LoaderConfig};
use api::manifest::Version;
use api::profiles;
use api::services::host::Hosts;
use api::services::{Services, ServicesConfig};
use api::storage::FlushHandle;
use game_sites::{MainThread, Phase};
use host_sys::paths::{self, Dir, switch_on};
use script::QuickJsHost;

/// The acquire phase's order of the mod runtime: after the engine's own steps (the retired tables' reclaim is 20) and
/// the control bridge's (40).
pub const ORDER: i32 = 50;

/// How long the game's close waits for the mods' stores to be written, at most.
const FLUSH_NS: i64 = 2_000_000_000;

/// The runtime, on the main thread.
pub struct Runtime {
    /// Every service.
    pub services: Services,
    /// The mods found (at `game_init`), started and switched.
    pub loader: Loader,
    /// The script engine.
    pub scripts: QuickJsHost,
    /// The control bridge's jobs that need the main thread.
    pub control: crate::control_mods::Jobs,
    last_ns: i64,
}

/// The runtime's slot: empty until the first acquire phase.
struct Slot(Option<Runtime>);

// SAFETY: the runtime is only reached under the main thread's token (the acquire phase's run, or a game.h entry the
// host calls there), one caller at a time through the lock: its Rc and RefCell values never see two threads at once.
unsafe impl Send for Slot {}

static RUNTIME: Mutex<Slot> = Mutex::new(Slot(None));
/// Set once the runtime could not be made: the game runs without mods.
static BROKEN: AtomicBool = AtomicBool::new(false);
/// The stores' flush, for the game's close (any thread).
static FLUSH: OnceLock<FlushHandle> = OnceLock::new();
/// `--mod-dev` on the command line (`game_mod_tool` reads it before anything starts).
#[cfg(not(test))]
static DEV_MODE: AtomicBool = AtomicBool::new(false);
// (the tests run in parallel and set it each their own way: one a thread, as the stand-in host's switches are)
#[cfg(test)]
thread_local! {
    static DEV_MODE: AtomicBool = const { AtomicBool::new(false) };
}

/// What the runtime is made with, worked out by `game_init` (any thread's values only).
pub struct Start {
    /// The host's parts the services use.
    pub hosts: Hosts,
    /// The game folder.
    pub game_dir: PathBuf,
    /// The loader, its scan made (the mods found and resolved, the tab's first rows, the layers published).
    pub loader: Loader,
    /// The save profile the run plays in ([`choose_saves`]).
    pub saves: profiles::Run,
}

static START: Mutex<Option<Start>> = Mutex::new(None);

/// The save profile the run plays in (spec 9.6, `api::profiles`), chosen from the mods that load before the game reads
/// a save: `game_init`, after the loader's scan, before the guest's first instruction. A profile of a mod's own
/// becomes the host's saves folder (`hos_saves_profile`, which ends the start when it cannot be used) and its record is
/// written; with none, the player's own saves, untouched.
#[must_use]
pub fn choose_saves(loader: &Loader) -> profiles::Run {
    let base = paths::dir(Dir::Saves);
    // (a benchmark run, armed here from the builder's switches: a new game in a profile of its own, emptied first,
    // whatever the player's mods are: api::benchmark)
    let benchmark = api::benchmark::arm(paths::switch, base.as_deref()).is_some() && {
        log_benchmark_settings();
        // (one that cannot be emptied stops the run: it would go on in the last run's saves; the start plays in the
        // player's own saves as any other until the stop ends it)
        match base.as_deref().map(|b| api::benchmark::fresh_profile(&profiles::profiles_dir(b))) {
            Some(Err(why)) => {
                api::benchmark::stop_at_start(&why);
                false
            }
            _ => true,
        }
    };
    let mods: Vec<profiles::ProfileMod> = if benchmark {
        vec![benchmark_profile_mod(loader)]
    } else {
        loader
            .rows()
            .iter()
            .filter(|r| !r.system && loader.loads(&r.id))
            .filter_map(|r| loader.manifest(&r.id))
            .map(|m| profiles::ProfileMod::of(&m))
            .collect()
    };
    let run = saves_in(&mods, base, &api::disk::OsDisk);
    if !benchmark && paths::modpack().is_some() {
        remember_pack_saves(&run, &api::disk::OsDisk);
    }
    *CHOSEN.lock().unwrap_or_else(PoisonError::into_inner) = Some(run.clone());
    if let (Some(folder), Some(base)) = (run.profile.folder.as_deref(), run.base.as_deref()) {
        // (the store's root as the services take it: <saves>/modstore, the user folder's when the saves are there)
        let (moved, kept) = profiles::move_mod_saves(&api::disk::OsDisk, base, &base.join("modstore"), folder);
        if moved + kept > 0 {
            host_sys::log::info(&format!(
                "saves: the profile {folder}'s mods' save data moved into the one per-save store ({moved} files{})",
                if kept > 0 {
                    format!("; {kept} left where they were, the store has them already")
                } else {
                    String::new()
                }
            ));
        }
    }
    run
}

/// The benchmark run's effective settings, in one log line at its start (the start's snapshot: the file's lines with
/// the run's own over them): the preset, the pacing (cap, V-Sync), the output and render sizes, the upscaler and frame
/// generation, and a launch option the host reads over them.
fn log_benchmark_settings() {
    let Some(run) = api::benchmark::run() else { return };
    let doc = crate::settings_now::open();
    let fps_max = paths::switch("HOS_FPS_MAX");
    host_sys::log::info(&benchmark_settings_line(
        run.preset.as_deref(),
        host_sys::features::output_size(),
        fps_max.as_deref(),
        |key| doc.run_line(key),
    ));
}

/// [`log_benchmark_settings`]'s line: `line`, a system/graphics key's options-file line in the run; a choice shown by
/// its option's label.
fn benchmark_settings_line(
    preset: Option<&str>,
    (w, h): (u32, u32),
    fps_max: Option<&str>,
    line: impl Fn(&str) -> Option<String>,
) -> String {
    let shown = |key: &str| line(key).map_or_else(|| "default".to_owned(), |v| graphics_choice_label(key, &v));
    let fps_max = fps_max.map_or(String::new(), |v| format!(" (HOS_FPS_MAX={v} over it)"));
    format!(
        "benchmark: run settings: preset {}; frame_rate_cap={}{fps_max}, vsync={}; output {w}x{h} (output_res={}); \
         resolution={}; upscaler (dlss)={}; window scaling filter (upscaling)={}; frame_generation={} ({}); \
         handheld_profile={}",
        preset.unwrap_or("none (the player's own)"),
        shown("frame_rate_cap"),
        shown("vsync"),
        shown("output_res"),
        shown("resolution"),
        shown("dlss"),
        shown("upscaling"),
        shown("frame_generation"),
        shown("frame_generation_multiplier"),
        shown("handheld_profile"),
    )
}

/// System/graphics's `key`'s options-file `value` as its row shows it: a choice's option label, else the value.
fn graphics_choice_label(key: &str, value: &str) -> String {
    use api::settings::decl::SettingKind;
    let decl = crate::registry::NATIVE_MODS
        .iter()
        .filter(|m| m.manifest().id.as_ref() as &str == "system/graphics")
        .flat_map(|m| m.manifest().settings.iter())
        .find(|d| d.key.as_ref() as &str == key);
    let label = decl.and_then(|d| match &d.kind {
        SettingKind::Choice { choices, .. } => {
            let n = value.trim().parse::<i64>().ok()?;
            if d.native.codec == api::settings::Codec::Resolution && n == 0 {
                return Some("Auto (dynamic)".to_owned());
            }
            let i = usize::try_from(d.native.read(n)).ok()?;
            choices.get(i).map(|c| (*c).to_owned())
        }
        _ => None,
    });
    label.unwrap_or_else(|| value.to_owned())
}

/// The benchmark's profile as a mod of its own would make it (`system~benchmark`, api::benchmark::PROFILE): the system
/// mod's version when it loads.
fn benchmark_profile_mod(loader: &Loader) -> profiles::ProfileMod {
    const ID: &str = "system/benchmark";
    profiles::ProfileMod {
        id: ID.to_owned(),
        version: loader.manifest(ID).map(|m| m.version).unwrap_or_default(),
        separate: true,
        save_flags: false,
    }
}

/// The title skip (`api::title_skip`), armed at `game_init` before the game reads its title: when a loading system
/// mod's `system.titleSkip` toggle is on for this start (the run's own value, else its options line, else its
/// default). The launcher's slot alone arms nothing.
pub fn arm_title_skip(loader: &Loader) {
    let options: Arc<dyn api::settings::OptionsFile> = crate::options::early_doc();
    // (none in a benchmark run: it starts a new game from the title)
    let on = api::benchmark::run().is_none()
        && loader.rows().iter().filter(|r| r.system && loader.loads(&r.id)).any(|r| {
            let Some(m) = loader.manifest(&r.id) else { return false };
            let Some(key) = m.system.as_ref().and_then(|s| s.title_skip.clone()) else { return false };
            let text = crate::mod_tests::setting_switch(&r.id, &key)
                .or_else(|| crate::run_set::get(&r.id, &key))
                .or_else(|| options.line(&key));
            match text.as_deref().map(str::trim) {
                Some(t) => matches!(t, "1" | "true" | "on"),
                None => m.settings.iter().any(|s| s.id == key && s.default == serde_json::Value::Bool(true)),
            }
        });
    api::title_skip::arm(on);
}

// The launcher cannot infer which mods actually loaded. Record the last run's choice,
// including the default after a separate-save mod has been switched off.
fn remember_pack_saves(run: &profiles::Run, disk: &dyn api::disk::Disk) {
    if let Some(base) = &run.base
        && (!disk.make_dirs(&base.join("modstore"))
            || !disk.write_atomic(
                &base.join("modstore/active-profile.txt"),
                run.profile.folder.as_deref().unwrap_or("").as_bytes(),
            ))
    {
        host_sys::log::warn("saves: could not record the pack's active save profile");
    }
}

fn saves_in(mods: &[profiles::ProfileMod], base: Option<PathBuf>, disk: &dyn api::disk::Disk) -> profiles::Run {
    let names = base.as_deref().map(|b| profiles::read_names(disk, b).0).unwrap_or_default();
    let profile = profiles::choose(mods, &names);
    let (Some(folder), Some(b)) = (profile.folder.as_deref(), base.as_deref()) else {
        if profile.folder.is_some() {
            // (no saves folder at all: no save is read either)
            host_sys::log::warn("saves: a mod plays in a profile of its own, but the run has no saves folder");
        }
        return profiles::Run { base, profile };
    };
    // (a whole path, as the host takes one: the user folder may be the game folder's relative "user")
    let dir = profiles::profiles_dir(b).join(folder);
    let dir = std::path::absolute(&dir).unwrap_or(dir);
    host_sys::paths::saves_profile(&dir);
    // (the host made it; made here too, so the record has its folder whatever made the run's saves)
    let _ = disk.make_dirs(&dir);
    let record = dir.join(profiles::RECORD_FILE);
    let before = disk.read(&record, profiles::NAMES_BYTES).map(|t| profiles::record_mods(&String::from_utf8_lossy(&t)));
    for c in profiles::changes(&before.unwrap_or_default(), mods) {
        host_sys::log::info(&format!("saves: the profile {folder} was last played with other mods: {c}"));
    }
    if !disk.write_atomic(&record, profiles::record_text(&profile, mods).as_bytes()) {
        host_sys::log::warn(&format!("saves: the profile {folder}'s record could not be written"));
    }
    host_sys::log::info(&format!(
        "saves: playing in the profile {folder} ({}), its saves in {}",
        if profile.vanilla_compatible {
            "vanilla-compatible"
        } else {
            "not vanilla-compatible: a mod adds flags to the save"
        },
        dir.display()
    ));
    profiles::Run { base, profile }
}

/// The game was started with `--mod-dev` (dev mode: `Longshot.exe mod run` passes it).
pub fn set_dev_mode(on: bool) {
    #[cfg(not(test))]
    DEV_MODE.store(on, Ordering::Relaxed);
    #[cfg(test)]
    DEV_MODE.with(|d| d.store(on, Ordering::Relaxed));
}

/// Whether the game runs in dev mode (`--mod-dev`, or a test run of mods).
#[must_use]
pub fn dev_mode() -> bool {
    #[cfg(not(test))]
    let on = DEV_MODE.load(Ordering::Relaxed);
    #[cfg(test)]
    let on = DEV_MODE.with(|d| d.load(Ordering::Relaxed));
    on || mod_tests()
}

/// Whether `HOS_MOD_TESTS` names a folder of mod tests: set, not empty, not `0` (a folder may be named `off`).
fn mod_tests() -> bool {
    paths::switch("HOS_MOD_TESTS").is_some_and(|v| !v.is_empty() && v != "0")
}

/// What the runtime will be made with, given once by `game_init`.
pub fn prepare(start: Start) {
    *START.lock().unwrap_or_else(PoisonError::into_inner) = Some(start);
}

/// The runtime under the token, made at the first call (the first acquire phase); `None` when it could not be made,
/// or when it is in use further up this thread (a game.h entry called from inside the frame).
pub fn with<R>(main: &MainThread, f: impl FnOnce(&MainThread, &mut Runtime) -> R) -> Option<R> {
    if BROKEN.load(Ordering::Relaxed) {
        return None;
    }
    let mut g = match RUNTIME.try_lock() {
        Ok(g) => g,
        Err(TryLockError::Poisoned(p)) => p.into_inner(),
        Err(TryLockError::WouldBlock) => return None,
    };
    if g.0.is_none() {
        let start = START.lock().unwrap_or_else(PoisonError::into_inner).take()?;
        match make(main, start) {
            Some(rt) => g.0 = Some(rt),
            None => {
                BROKEN.store(true, Ordering::Relaxed);
                return None;
            }
        }
    }
    g.0.as_mut().map(|rt| f(main, rt))
}

/// This Longshot's release from the host's version text (`"<release> (source <fingerprint>)"`, a `v` dropped).
#[must_use]
pub fn release_of(version: &str) -> Option<Version> {
    let r = version.split(" (").next().unwrap_or("").trim();
    Version::parse(r.strip_prefix('v').unwrap_or(r), false)
}

/// `"<major>.<minor>"` as two numbers.
#[must_use]
pub fn api_of(v: &str) -> (u32, u32) {
    let mut p = v.split('.').map(|n| n.trim().parse::<u32>().unwrap_or(0));
    (p.next().unwrap_or(0), p.next().unwrap_or(0))
}

/// A player's script may start: the game is confined, or its sandbox is off (the default: `HOS_SANDBOX` anything but
/// 1, on, true, yes or strict, as the host reads it: `host/sandbox_plan.h` `sbx_mode_of`).
fn confined() -> bool {
    crate::host::confined()
        || !paths::switch("HOS_SANDBOX")
            .is_some_and(|v| ["1", "on", "true", "yes", "strict"].iter().any(|w| v.eq_ignore_ascii_case(w)))
}

/// What the loader is given, at `game_init` (on the host's main thread, before the services are made): the folders,
/// the active pack or profile (its list, manual mods and trust file) and the development mods
/// (`LONGSHOT_DEV_MODS`), this Longshot's release and API, the game's build and features, the system mods, the
/// switches.
#[must_use]
pub fn loader_config(game_dir: &Path, hosts: &Hosts) -> LoaderConfig {
    let release = host_sys::info::version();
    let build = host_sys::info::build_id().to_ascii_lowercase();
    let groups = hosts.audio.as_ref().is_some_and(|a| a.groups_known());
    let no_mods = switch_on("HOS_NO_MODS");
    LoaderConfig {
        disk: disk(),
        packages: Arc::new(api::loader::ArchivePackages),
        game_dir: game_dir.to_path_buf(),
        profile: paths::mod_profile(),
        dev_mods: api::loader::dev_mods(paths::switch(api::loader::DEV_MODS_SWITCH).as_deref()),
        cache_dir: game_dir.join("modcache"),
        longshot: release_of(&release),
        nightly: api::loader::resolve::nightly_of(&release),
        api: api_of(api::bindings::API_VERSION),
        game_build: (!build.is_empty()).then_some(build),
        features: api::services::features::present(groups, crate::hosts::drawn()),
        system_table: api::system::table(),
        native: &crate::registry::NATIVE_MODS,
        // (the switch, or the Mods tab's Safe start asked for this start: taken, so the next start has its mods; a
        // benchmark preset's run too: no player mod in its numbers, their list untouched, the start after it has them)
        safe_start: crate::safe_start::take(no_mods) || no_mods || benchmark_without_mods(paths::switch),
        switch: paths::switch,
        confined,
        held_why: crate::host::held_why,
        sandboxed: crate::host::confined,
        trust_request: None,
        systems_off: systems_off(crate::settings_now::open().file_line("discord_status").as_deref()),
    }
}

/// Whether this start is a benchmark preset's run (`read`: a switch's value), which loads no player mod: the loader's
/// safe start (system mods alone, the player's list neither read for this start nor written), said in the log.
fn benchmark_without_mods(read: impl Fn(&str) -> Option<String>) -> bool {
    let preset = api::benchmark::run_of(read).is_some_and(|r| r.preset.is_some());
    if preset {
        host_sys::log::info(
            "benchmark: a preset's run: no player mods this start (as a safe start); the next has them",
        );
    }
    preset
}

/// The built-in mods an older build's options turned off: `discord_status=0` (the Discord status, before it was the
/// mod `system/discord`), so a player who opted out is not published again.
fn systems_off(discord_status: Option<&str>) -> Vec<String> {
    match discord_status.map(str::trim) {
        Some("0") => vec!["system/discord".to_owned()],
        _ => Vec::new(),
    }
}

/// The save profile the run chose ([`choose_saves`]), once it did.
static CHOSEN: Mutex<Option<profiles::Run>> = Mutex::new(None);

fn chosen() -> Option<profiles::Run> {
    CHOSEN.lock().unwrap_or_else(PoisonError::into_inner).clone()
}

/// The files the mods are read from: the system's, with the builder's mod store laid over them when the builder that
/// started the game names it (`LONGSHOT_MOD_STORE`: a profile's mods from sources, read through their records,
/// `api::store_disk`), and the script system mods embedded in the program over `<game>/system_mods`
/// (`api::system_disk`).
///
/// One for the whole run, made at its first use: the loader, the services, the workers' services and the script
/// runtime's reads of a mod's files (`script::files::use_disk`) all read a store mod through the same records.
fn disk() -> Arc<dyn api::disk::Disk> {
    static DISK: OnceLock<Arc<dyn api::disk::Disk>> = OnceLock::new();
    Arc::clone(DISK.get_or_init(|| {
        let os: Arc<dyn api::disk::Disk> = Arc::new(api::disk::OsDisk);
        let store = paths::switch(api::store_disk::SWITCH).filter(|s| !s.is_empty()).map(PathBuf::from);
        let under: Arc<dyn api::disk::Disk> = match &store {
            Some(store) => Arc::new(api::store_disk::StoreDisk::new(os, store)),
            None => os,
        };
        let game = paths::dir(Dir::Game).unwrap_or_else(|| PathBuf::from("."));
        let disk: Arc<dyn api::disk::Disk> = Arc::new(api::system_disk::SystemDisk::new(
            under,
            &api::system::embedded_dir(&game),
            api::system_disk::built(),
        ));
        // (the script runtime reads a store mod's modules and JSON through it too: its pin's folder is in no disk)
        if let Some(store) = &store {
            script::files::use_disk(Arc::clone(&disk), store);
        }
        disk
    }))
}

/// The one per-save store's root when the run keeps its saves in a launcher profile's `saves/` (`LONGSHOT_PROFILE`, the
/// host's `hos_saves_root`, not the user folder): `<saves>/modstore`, so it follows the saves; `None` otherwise (the
/// user folder's). The saves folder is the one the run started with: a mod's separate saves keep their game saves in
/// a tree of their own, never their mods' data (that is a flag of this store, `StorageConfig::save_profile`).
fn save_storage_root() -> Option<PathBuf> {
    save_storage_root_of(chosen())
}

/// [`save_storage_root`] for the run `run` chose (`None`: none chosen yet).
fn save_storage_root_of(run: Option<profiles::Run>) -> Option<PathBuf> {
    let saves = run.and_then(|r| r.base).or_else(|| paths::dir(Dir::Saves))?;
    (Some(&saves) != paths::dir(Dir::User).as_ref()).then(|| saves.join("modstore"))
}

/// The services over the game's places: the mods' stores, the options file, the settings' switches. The runtime's,
/// and the content stage's own.
fn services_config() -> ServicesConfig {
    services_with_options(crate::options::early_doc())
}

fn services_with_options(options: Arc<dyn api::settings::OptionsFile>) -> ServicesConfig {
    let user = paths::dir(Dir::User).unwrap_or_else(|| PathBuf::from("user"));
    let pack = paths::modpack();
    let profile = paths::mod_profile();
    ServicesConfig {
        disk: disk(),
        storage_root: pack.as_ref().unwrap_or(&user).join("modstore"),
        save_storage_root: save_storage_root(),
        save_profile: chosen().and_then(|r| r.profile.folder),
        launcher_profile: profile.is_some(),
        // A pack has only one list. Its own root already keeps the data separate. Use a stable profile key
        // so copying or moving the pack cannot strand its stored settings under a hash of the old path.
        mods_list: profile
            .filter(|_| pack.is_none())
            .map(|p| p.join(profile_mods::FILE).to_string_lossy().into_owned()),
        save_user: Box::new(crate::host::save_user),
        options,
        setting_switch: Box::new(|id, setting| {
            crate::mod_tests::setting_switch(id, setting).or_else(|| crate::run_set::get(id, setting))
        }),
    }
}

/// The content stage, at `game_init` (the host's main thread, before the guest's first instruction): each loading
/// mod's content module run in a runtime of its own, on services of the stage's own (`Loader::content_stage`). The
/// declarations reach the runtime's services through the loader at its start. The modules' sync reads read the game
/// through `rom` (`game_init`'s, which the layers are then made from). Nothing is made when no mod has a content module.
pub fn content_stage(loader: &mut Loader, saves: &profiles::Run, rom: &Arc<content::merge::HostRom>) {
    if !loader.has_content_modules() {
        return;
    }
    let mut services = stage_services(saves);
    let mut runner = script::ContentModules::new(script::NATIVES);
    let n = loader.content_stage(&mut services, &mut runner, Arc::clone(rom) as Arc<dyn content::merge::Rom>);
    host_sys::log::info(&format!("game: the content stage ran ({n} mods' content added)"));
}

/// The content stage's services: its own, with the Ogg Vorbis decoder (for a `bwav:` recipe's sound), and the run's
/// save profile (a `save.flags` mod declares saved flags only into its own profile that is not vanilla-compatible),
/// nothing else of the host.
fn stage_services(saves: &profiles::Run) -> Services {
    let services = Services::new(services_config());
    services.set_saves(saves.clone());
    services.set_dev_mode(dev_mode());
    services.set_hosts(api::services::host::Hosts {
        decode: Some(std::sync::Arc::new(crate::hosts::Ogg)),
        ..Default::default()
    });
    services
}

/// What hot reload's rebuild of the RomFS layers needs of the game (`api::loader::LayersHost`): the game's layers,
/// its RomFS and size table, and a mod's content stage run again on services of the stage's own.
#[derive(Debug)]
pub struct HotLayers {
    /// The player's game and the host's files, as `game_init` read them (the content stage's too).
    pub rom: Arc<content::merge::HostRom>,
    /// The run's save profile, as `game_init` chose it.
    pub saves: profiles::Run,
}

impl api::loader::LayersHost for HotLayers {
    fn layers(&self) -> &content::layers::Layers {
        &content::layers::LAYERS
    }
    fn rom(&self) -> &dyn content::merge::Rom {
        self.rom.as_ref()
    }
    fn stage_rom(&self) -> Arc<dyn content::merge::Rom> {
        Arc::clone(&self.rom) as Arc<dyn content::merge::Rom>
    }
    fn sizes(&self) -> Option<&dyn content::restbl::SizeHost> {
        Some(&content::restbl::HostSizes)
    }
    fn threaded(&self) -> bool {
        true // (a rebuild of a few hundred files takes long enough to be felt)
    }
    fn stage(&self, loader: &mut Loader, id: &str) -> bool {
        let mut services = stage_services(&self.saves);
        let mut runner = script::ContentModules::new(script::NATIVES);
        loader.content_stage_one(&mut services, &mut runner, Arc::clone(&self.rom) as Arc<dyn content::merge::Rom>, id)
    }
}

fn make(main: &MainThread, start: Start) -> Option<Runtime> {
    // (HOS_FRAME_COST=1: the acquire phase's steps and every site's hits, in the log every 10 s: game_sites::cost)
    if switch_on("HOS_FRAME_COST") {
        game_sites::cost::set_on(true);
        host_sys::log::info("game: HOS_FRAME_COST: the frame's cost counted, a report every 10 s");
    }
    let user = paths::dir(Dir::User).unwrap_or_else(|| PathBuf::from("user"));
    let services = Services::new(services_config());
    services.set_hosts(start.hosts);
    services.set_saves(start.saves);
    crate::hosts::set_mixer(services.audio_mixer());
    services.set_dev_mode(dev_mode());
    crate::menu::set_handle(services.settings.borrow().menu());
    let _ = FLUSH.set(services.storage.borrow().flush_handle());
    // (the game's save moments: the save trace's requests and the file system's slot notes)
    // A power menu save needs a receipt even when no mod has opened a store.
    services.storage.borrow().watch(main);
    crate::save_notes::set(services.storage.borrow().notes());
    let loader = start.loader;
    // (the mods' last lines: one set of rings, fed by the main thread's log, the workers' and the engine's faults)
    let rings = api::services::inspect::LogRings::new(mod_tests());
    let mut services = services;
    services.set_log_rings(rings.clone());
    let worker_rings = rings.clone();
    let worker_root = paths::modpack().unwrap_or(user).join("modstore");
    // (the workers' content.read: one reader of the RomFS the game is served, for every worker)
    let worker_reader: Arc<dyn api::services::host::ContentReader> = Arc::new(crate::reader::RomfsReader::default());
    // (and the mods' own items by id, as their mods' services name them)
    let worker_share = services.worker_share();
    let worker_services: script::worker::WorkerServices = Arc::new(move |id, root, grants| {
        // (a worker reaches longshot/log, longshot/files and content.read only: services of its own over the same
        // places, its mod's folder read through the game's disk, a store mod's too)
        let mut s = Services::new(ServicesConfig {
            disk: disk(),
            storage_root: worker_root.clone(),
            save_storage_root: None,
            save_profile: None,
            launcher_profile: false,
            mods_list: None,
            save_user: Box::new(|| None),
            options: Arc::new(api::settings::options::MemOptions::default()),
            setting_switch: Box::new(|_, _| None),
        });
        s.set_mod_root(id, Some(root.to_path_buf()));
        s.set_log_rings(worker_rings.clone());
        s.for_worker(id, Some(Arc::clone(&worker_reader)), worker_share.clone(), grants);
        Box::new(s) as Box<dyn api::bindings::ApiServices>
    });
    let scripts = QuickJsHost::new(script::NATIVES, worker_services);
    scripts.set_inspect_log(Box::new(move |id, level, line| {
        let level = match level {
            host_sys::log::Level::Error => api::services::LogLevel::Error,
            host_sys::log::Level::Warn => api::services::LogLevel::Warn,
            host_sys::log::Level::Debug | host_sys::log::Level::Trace => api::services::LogLevel::Debug,
            host_sys::log::Level::Info => api::services::LogLevel::Info,
        };
        rings.push(id, level, line);
    }));
    let mut rt = Runtime { services, loader, scripts, control: crate::control_mods::Jobs, last_ns: 0 };
    rt.loader.start(main, &mut rt.services);
    host_sys::log::info(&format!(
        "game: the mod runtime is made ({} native system mods, dev mode {})",
        crate::registry::NATIVE_MODS.len(),
        if dev_mode() { "on" } else { "off" }
    ));
    Some(rt)
}

/// The manifests a `mod:` import or a call links against, handed to the services: every mod the resolver chose that
/// loads, and every system mod of the build's that has a manifest (its exports are known while it is off).
///
/// Each frame: a frame where they are the same makes no list (the usual case).
fn resolved(loader: &Loader, services: &Services) {
    let mods = || {
        loader
            .rows()
            .iter()
            // (each row in hand: no look-up of its id among the rows, which made this a scan of scans each frame)
            .filter(|r| r.system || loader.row_loads(r))
            .filter_map(|r| loader.row_manifest(r).map(|m| (r.id.as_str(), m)))
    };
    if services.resolved_is(mods()) {
        return;
    }
    services.set_resolved(mods().map(|(id, m)| (api::ModId::new(id), m)).collect());
}

/// The acquire phase's step of the game side: the loader's frame (the Mods tab, starts, switches, the native mods'
/// frames), the services' frame (every event in its order, the together step with the workers' messages), and the
/// control bridge's jobs.
pub fn frame(main: &MainThread, frame: u64) {
    let t = game_sites::cost::begin();
    // (a snapshot the game owes the renderer: before the mods' frame)
    let fog_moved = game_sites::cost_step!("settings_now", crate::settings_now::frame());
    with(main, |main, rt| {
        let now = host_sys::time::now_ns();
        // (the frame's seconds as the game counts them, else the wall clock's, at most a tenth of a second)
        let dt = game_core::video::frame_seconds().map_or_else(
            || if rt.last_ns == 0 { 0.0 } else { ((now - rt.last_ns) as f64 / 1e9).clamp(0.0, 0.1) },
            f64::from,
        );
        rt.last_ns = now;
        // (what a mod: import or a call links against, before the loader starts a script this frame)
        game_sites::cost_step!("resolved", resolved(&rt.loader, &rt.services));
        game_sites::cost_step!("loader", rt.loader.frame(main, &mut rt.services, &mut rt.scripts));
        crate::reshade_presets::frame(&mut rt.loader);
        if rt.loader.take_textures_changed() {
            crate::textures::reload(rt.loader.texture_packs());
        }
        crate::mod_tests::frame(main, rt);
        // (what inspect() reads, made only while a mod that may read it runs)
        if rt.services.inspect_wanted() {
            let view = game_sites::cost_step!("inspect", crate::inspect::view(&rt.loader, &rt.scripts));
            rt.services.inspect_set_view(view);
        }
        if fog_moved {
            rt.services.refresh_menu_settings();
        }
        // (the maps' places are in the UI's target pixels, `ui.screen()`'s: before the services read the maps)
        if let Some([w, h]) = game_ui::core::picture() {
            #[allow(clippy::cast_precision_loss)]
            game_core::map::set_hud_size([w as f32, h as f32]);
        }
        // (the workers' messages are delivered at the services' together step)
        game_sites::cost_step!("services", rt.services.frame(main, Phase::Acquire, frame, dt, &mut rt.scripts));
        // (the Insert menu's fallback, engine code: shown only while the menu's system mods do not run)
        let t = game_sites::cost::begin();
        crate::menu_fallback::frame(main, &rt.services, || {
            crate::menu_fallback::down(&rt.loader, &|m| rt.services.runs_id(m))
        });
        game_sites::cost::end("menu_fallback", t);
        // (what a system mod asked of the loader: restart, setEnabled, reload)
        for ask in rt.services.inspect_take_asks() {
            crate::inspect::apply(main, ask, &mut rt.loader, &mut rt.services);
        }
        let Runtime { services, loader, scripts, control, .. } = rt;
        game_sites::cost_step!("control", control.frame(main, frame, services, loader, scripts));
    });
    start_marks();
    game_sites::cost::end("acquire", t);
    game_sites::cost::frame();
    // (the game's test mode ended: the game quits with its exit code, the runtime let go)
    if let Some(code) = crate::mod_tests::take_exit() {
        host_sys::run::quit(code);
    }
}

/// The start-up timeline's last marks: the runtime made and its mods started (its first frame), and the first frame in
/// play, which writes the timeline's line (`host/start_timeline.h`). And the files the builder served
/// (builder_link::files::counts) logged when the title is left for a load, at the first frame in play and after 60 s
/// of play: the start's opens, and none in play.
fn start_marks() {
    use game_core::state::Mode;
    use std::sync::atomic::{AtomicBool, Ordering};
    static STARTED: AtomicBool = AtomicBool::new(false);
    static LOADING: AtomicBool = AtomicBool::new(false);
    static PLAY: AtomicBool = AtomicBool::new(false);
    static PLAYED: std::sync::OnceLock<std::time::Instant> = std::sync::OnceLock::new();
    static PLAYED_LOGGED: AtomicBool = AtomicBool::new(false);
    if !STARTED.swap(true, Ordering::Relaxed) {
        host_sys::start::mark(c"mods_started");
    }
    let mode = game_core::state::read().map(|s| s.mode);
    if !LOADING.load(Ordering::Relaxed) && mode == Some(Mode::Loading) {
        LOADING.store(true, Ordering::Relaxed);
        log_files("the title left for a load");
    }
    if !PLAY.load(Ordering::Relaxed) && mode == Some(Mode::Play) {
        PLAY.store(true, Ordering::Relaxed);
        host_sys::start::mark(c"play");
        log_files("the first frame in play");
        let _ = PLAYED.set(std::time::Instant::now());
    }
    if let Some(t) = PLAYED.get()
        && !PLAYED_LOGGED.load(Ordering::Relaxed)
        && t.elapsed() >= std::time::Duration::from_secs(60)
    {
        PLAYED_LOGGED.store(true, Ordering::Relaxed);
        log_files("60 s after the first frame in play");
    }
}

/// `files: <n> served by the builder, <k> refused (<at>)`, when the builder serves this run's files.
fn log_files(at: &str) {
    if crate::builder_link::slots::has_files() {
        let (n, k) = crate::builder_link::files::counts();
        host_sys::log::info(&format!("files: {n} served by the builder, {k} refused ({at})"));
    }
}

/// The game's close: the mods' stores written, and the trust file's changes still being made finished or said not
/// kept (any thread; the mods themselves are not told: no main thread here).
pub fn shutdown() {
    if let Some(f) = FLUSH.get() {
        f.flush(FLUSH_NS, None);
    }
    // (a change waiting for the profile's edit lock waits no more; one being written is finished, never cut short)
    api::loader::trust_flush(std::time::Duration::from_secs(3));
}

/// The test runner's hooks over the travel bridge: teleports and ages for a live run's setup.
pub struct TravelHooks;

impl script::testing::TestHooks for TravelHooks {
    fn destination(&self, i: usize) -> Option<(Option<String>, Option<String>)> {
        game_core::travel::destination_maps(i).map(|(c, a)| (c.map(str::to_owned), a.map(str::to_owned)))
    }

    fn teleport(&self, index: i32) -> i32 {
        usize::try_from(index).ok().and_then(game_core::travel::ask_teleport).map_or(0, |t| t.0)
    }

    fn age(&self, adult: bool) -> i32 {
        game_core::travel::ask_age(adult).0
    }

    fn result(&self, ticket: i32) -> (i32, String, String) {
        crate::control::ticket_result(ticket)
    }
}

/// The hooks a live test run is given.
#[must_use]
pub fn test_hooks() -> Rc<dyn script::testing::TestHooks> {
    Rc::new(TravelHooks)
}

#[cfg(test)]
mod tests {
    #[test]
    fn an_old_discord_opt_out_keeps_the_discord_mod_off() {
        assert_eq!(super::systems_off(Some("0")), ["system/discord"]);
        assert!(super::systems_off(Some("1")).is_empty());
        assert!(super::systems_off(None).is_empty());
    }

    use super::*;

    #[test]
    fn a_switch_set_to_an_off_word_is_off() {
        host_sys::fake::reset();
        assert!(!switch_on("HOS_NO_MODS"), "unset");
        for off in ["", "0", "off", "OFF", "false", "No", " 0 "] {
            host_sys::fake::set_switch("HOS_NO_MODS", off);
            assert!(!switch_on("HOS_NO_MODS"), "HOS_NO_MODS={off:?}");
        }
        for on in ["1", "on", "yes", "2"] {
            host_sys::fake::set_switch("HOS_NO_MODS", on);
            assert!(switch_on("HOS_NO_MODS"), "HOS_NO_MODS={on:?}");
        }
    }

    #[test]
    fn mod_tests_takes_a_folder_named_off() {
        host_sys::fake::reset();
        assert!(!dev_mode());
        host_sys::fake::set_switch("HOS_MOD_TESTS", "off");
        assert!(dev_mode(), "a folder's name, not an off word");
    }

    #[test]
    fn the_benchmark_settings_line_says_each_setting_by_its_label() {
        let lines = |key: &str| {
            match key {
                "frame_rate_cap" => Some("6"), // (its line: index 8 Uncapped, first -2)
                "vsync" => Some("2"),
                "output_res" => Some("1920x1080"),
                "resolution" => Some("12"),
                "dlss" => Some("7"),
                "upscaling" => Some("0"),
                "frame_generation" => Some("0"),
                _ => None,
            }
            .map(str::to_owned)
        };
        let got = benchmark_settings_line(Some("1080p"), (1920, 1080), Some("60"), lines);
        assert_eq!(
            got,
            "benchmark: run settings: preset 1080p; frame_rate_cap=Uncapped (HOS_FPS_MAX=60 over it), vsync=Off; \
             output 1920x1080 (output_res=1920x1080); resolution=100%; upscaler (dlss)=Off (no upscaling); \
             window scaling filter (upscaling)=Off; frame_generation=Off (default); handheld_profile=default"
        );
        let dyn_got = benchmark_settings_line(None, (1920, 1080), None, |key| match key {
            "resolution" => Some("0".to_owned()),
            "dlss" => Some("0".to_owned()),
            _ => None,
        });
        assert!(
            dyn_got.contains("resolution=Auto (dynamic); upscaler (dlss)=Game's own;"),
            "Dynamic resolution logs Auto (dynamic): {dyn_got}"
        );
        let fixed_58 = benchmark_settings_line(None, (1920, 1080), None, |key| match key {
            "resolution" => Some("7".to_owned()),
            _ => None,
        });
        assert!(fixed_58.contains("resolution=58%;"), "7/12 logs 58%: {fixed_58}");
    }

    /// `p` as a whole path here: as it is on Unix, under a drive on Windows, where `/u` is only rooted and the
    /// profile's folder, made whole (`std::path::absolute`), takes the current drive.
    fn whole(p: &str) -> PathBuf {
        if cfg!(windows) { Path::new("C:\\").join(p.trim_start_matches('/')) } else { PathBuf::from(p) }
    }

    #[test]
    fn the_release_and_the_api_are_read_from_their_texts() {
        assert_eq!(release_of("0.9.3 (source abc123)"), Version::parse("0.9.3", false));
        assert_eq!(release_of("v1.2.0 (source x)"), Version::parse("1.2.0", false));
        assert_eq!(api_of("0.3"), (0, 3));
        assert_eq!(api_of("bad"), (0, 0));
    }

    #[test]
    fn a_pack_has_private_mods_and_private_storage_in_every_scope() {
        host_sys::fake::reset();
        host_sys::fake::set_dir(Dir::User, std::path::Path::new("/u"));
        host_sys::fake::set_switch("LONGSHOT_PROFILE", "/parent");
        assert_eq!(paths::mod_profile(), Some(PathBuf::from("/parent")));
        let pack = PathBuf::from("/parent/modpacks/local.test");
        host_sys::fake::set_switch("LONGSHOT_MODPACK", pack.to_str().unwrap());
        host_sys::fake::set_dir(Dir::Saves, &pack.join("saves"));
        assert_eq!(paths::mod_profile(), Some(pack.clone()));
        let cfg = services_with_options(Arc::new(api::settings::options::MemOptions::default()));
        assert_eq!(cfg.storage_root, pack.join("modstore"));
        assert_eq!(cfg.save_storage_root, Some(pack.join("saves/modstore")));
        assert_eq!(cfg.mods_list, None, "no absolute path in the pack's profile key");
        host_sys::fake::reset();
    }

    #[test]
    fn the_mods_save_data_follows_the_save_folder() {
        host_sys::fake::reset();
        host_sys::fake::set_dir(Dir::User, std::path::Path::new("/u"));
        assert_eq!(save_storage_root(), None, "no profile: the user folder's modstore, as before");
        host_sys::fake::set_dir(Dir::Saves, std::path::Path::new("/profiles/two"));
        assert_eq!(save_storage_root(), Some(PathBuf::from("/profiles/two/modstore")));
    }

    #[test]
    fn a_separate_mod_moves_the_saves_into_its_profile_and_records_it() {
        use api::disk::{Disk, MemDisk};
        use profiles::ProfileMod;
        host_sys::fake::reset();
        let user = whole("/u");
        let user = user.as_path();
        host_sys::fake::set_dir(Dir::User, user);
        let disk = MemDisk::new();
        let shared =
            ProfileMod { id: "b/shared".into(), version: Version::new(1, 0, 0), separate: false, save_flags: false };
        // (no mod of its own: the player's own saves, nothing written)
        let run = saves_in(std::slice::from_ref(&shared), Some(user.into()), &disk);
        assert_eq!(run.profile.id(), "default");
        assert_eq!(paths::dir(Dir::Saves).as_deref(), Some(user), "the saves where they were");
        assert!(disk.list(&user.join("save")).is_none());
        // (a separate mod with a seed's name: the saves and the mods' per-save data in its profile, its record there)
        let rando =
            ProfileMod { id: "a/rando".into(), version: Version::new(2, 1, 0), separate: true, save_flags: false };
        let names = std::collections::BTreeMap::from([("a/rando".to_owned(), "seed-3".to_owned())]);
        assert!(disk.make_dirs(&user.join("save/.profiles")));
        assert!(disk.write_atomic(&user.join("save/.profiles/names.json"), profiles::names_text(&names).as_bytes()));
        let run = saves_in(&[shared.clone(), rando], Some(user.into()), &disk);
        remember_pack_saves(&run, &disk);
        let marker = user.join("modstore/active-profile.txt");
        assert_eq!(disk.read(&marker, 128).unwrap(), b"a~rando@seed-3");
        remember_pack_saves(
            &profiles::Run { base: Some(user.into()), profile: profiles::Profile::default_profile() },
            &disk,
        );
        assert!(disk.read(&marker, 128).unwrap().is_empty());
        let dir = user.join("save/.profiles/a~rando@seed-3");
        assert_eq!(run.profile.id(), "a~rando@seed-3");
        assert_eq!(run.base.as_deref(), Some(user), "the names stay with the player's saves folder");
        assert_eq!(paths::dir(Dir::Saves), Some(dir.clone()));
        assert_eq!(
            save_storage_root_of(Some(run.clone())),
            None,
            "the mods' per-save data stays in the one store (the user folder's here), the profile a flag of it"
        );
        let record = disk.read(&dir.join("profile.json"), 1 << 16).expect("its record");
        let mods = profiles::record_mods(&String::from_utf8_lossy(&record));
        assert_eq!(mods.get("a/rando").map(String::as_str), Some("2.1.0"));
        assert_eq!(mods.get("b/shared").map(String::as_str), Some("1.0.0"));
    }

    /// A launcher's profile (its `saves/`: the run's saves folder) and a mod's own profile compose: the mod's is a
    /// folder inside the launcher's `save/`, the subtree the sandbox grants for the profile's saves
    /// (`host/sandbox_plan.h`: its `save`, `save-work` and `modstore`), never the user folder's.
    #[test]
    fn a_mods_profile_sits_inside_the_launchers_save_folder() {
        use api::disk::{Disk, MemDisk};
        use profiles::ProfileMod;
        host_sys::fake::reset();
        host_sys::fake::set_dir(Dir::User, &whole("/u"));
        let launcher = whole("/profiles/two");
        let launcher = launcher.as_path();
        host_sys::fake::set_dir(Dir::Saves, launcher);
        let disk = MemDisk::new();
        let rando =
            ProfileMod { id: "a/rando".into(), version: Version::new(1, 0, 0), separate: true, save_flags: true };
        let run = saves_in(&[rando], paths::dir(Dir::Saves), &disk);
        let dir = launcher.join("save/.profiles/a~rando");
        assert_eq!(run.base.as_deref(), Some(launcher), "the launcher's folder is the base");
        assert_eq!(paths::dir(Dir::Saves), Some(dir.clone()));
        assert!(dir.starts_with(launcher.join("save")), "inside the granted save subtree");
        assert!(!run.profile.vanilla_compatible, "a save.flags mod's profile");
        assert_eq!(save_storage_root(), Some(dir.join("modstore")));
        assert!(disk.read(&dir.join("profile.json"), 1 << 16).is_ok(), "its record, in the launcher's folder");
    }
}

#[cfg(test)]
mod benchmark_tests {
    use super::benchmark_without_mods;

    #[test]
    fn a_benchmark_presets_run_loads_no_player_mods() {
        let vars = |from: &'static str, preset: &'static str| {
            move |k: &str| match k {
                api::benchmark::FROM_VAR => Some(from.to_owned()),
                api::benchmark::PRESET_VAR => Some(preset.to_owned()),
                _ => None,
            }
        };
        assert!(benchmark_without_mods(vars("menu", "1080p")));
        assert!(benchmark_without_mods(vars("cli", "4k")));
        assert!(!benchmark_without_mods(vars("menu", "")), "the player's own settings: their mods too");
        assert!(!benchmark_without_mods(vars("", "1080p")), "no benchmark: the player's list");
    }
}
