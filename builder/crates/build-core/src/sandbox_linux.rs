//! The game's Landlock confinement, applied by the builder (Linux): the rules, made here (the game makes none), and
//! applied between the fork and the game's exec (docs/dev/reference/sandbox.md, "Who confines the game").
//!
//! - **The plan** ([`mode_of`], [`AbiPlan`], [`rules`]): `HOS_SANDBOX`'s words, what each Landlock ABI handles, and the
//!   rules for the folders and files the game uses (host/sandbox_plan.h keeps only what the game reads itself: the
//!   mode, the ABI plan, the gate and the held reason, the seccomp filter).
//! - **The input** ([`gather`]): the folders found as host/sandbox_linux.c finds them, from the game's environment and
//!   arguments, the folders and files it writes made first (a rule names what is there).
//! - **The confinement** ([`confine`]): from ABI 1. The ruleset is made and every rule added in the builder before
//!   the fork (adding rules restricts nobody); between the fork and the exec the child only sets `no_new_privs` and
//!   calls `landlock_restrict_self`, both async-signal-safe system calls. Below ABI 9 the private folders
//!   ([`crate::private_folders`]: a user and mount namespace, made before Landlock, which forbids a mount once in
//!   place) come first in the same child. The game no longer confines itself: when anything here fails, its files
//!   stay open and the game adds only its seccomp filter (a player's script then waits).
//! - **No broker process**: what the confined game cannot do itself (mods' network, links, downloads, summaries, the
//!   trust file) is the builder's, over the game's channel (build_driver::game_ops, build_driver::net).
//!   The session bus is not the game's at all: the builder holds the screen saver off and tells GameMode itself
//!   ([`crate::session_bus`]).
//!
//! The game is told `LONGSHOT_SANDBOX_BY_BUILDER=<ABI>`; it checks with the kernel that it is confined and only adds
//! its seccomp filter (host/sandbox_linux.c builder_confined).

use std::collections::BTreeMap;
use std::ffi::{OsStr, OsString};
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::path::{Path, PathBuf};

/// Landlock's file rights (the kernel's `LANDLOCK_ACCESS_FS_*`).
pub const FS_EXECUTE: u64 = 1 << 0;
#[allow(missing_docs)]
pub const FS_WRITE_FILE: u64 = 1 << 1;
#[allow(missing_docs)]
pub const FS_READ_FILE: u64 = 1 << 2;
#[allow(missing_docs)]
pub const FS_READ_DIR: u64 = 1 << 3;
#[allow(missing_docs)]
pub const FS_REMOVE_DIR: u64 = 1 << 4;
#[allow(missing_docs)]
pub const FS_REMOVE_FILE: u64 = 1 << 5;
#[allow(missing_docs)]
pub const FS_MAKE_CHAR: u64 = 1 << 6;
#[allow(missing_docs)]
pub const FS_MAKE_DIR: u64 = 1 << 7;
#[allow(missing_docs)]
pub const FS_MAKE_REG: u64 = 1 << 8;
#[allow(missing_docs)]
pub const FS_MAKE_SOCK: u64 = 1 << 9;
#[allow(missing_docs)]
pub const FS_MAKE_FIFO: u64 = 1 << 10;
#[allow(missing_docs)]
pub const FS_MAKE_BLOCK: u64 = 1 << 11;
#[allow(missing_docs)]
pub const FS_MAKE_SYM: u64 = 1 << 12;
#[allow(missing_docs)]
pub const FS_REFER: u64 = 1 << 13;
#[allow(missing_docs)]
pub const FS_TRUNCATE: u64 = 1 << 14;
#[allow(missing_docs)]
pub const FS_IOCTL_DEV: u64 = 1 << 15;
#[allow(missing_docs)]
pub const FS_RESOLVE_UNIX: u64 = 1 << 16;
/// TCP bind and connect (ABI 4).
pub const NET_TCP: u64 = 0b11;
/// Abstract UNIX sockets kept inside the domain (scoped).
pub const SCOPE_ABSTRACT_UNIX: u64 = 1 << 0;
/// Signals kept inside the domain (scoped).
pub const SCOPE_SIGNAL: u64 = 1 << 1;
/// `landlock_restrict_self`'s TSYNC flag (ABI 8).
pub const RESTRICT_TSYNC: u32 = 1 << 3;
/// The newest ABI known: a newer kernel is asked for no more.
pub const ABI_KNOWN: i32 = 9;
/// The ABI from which no private folders are needed (RESOLVE_UNIX).
pub const ABI_BUILDER: i32 = 9;

/// The rights a rule on a file (not a folder) may carry.
pub const FILE_RIGHTS: u64 = FS_EXECUTE | FS_WRITE_FILE | FS_READ_FILE | FS_TRUNCATE | FS_IOCTL_DEV | FS_RESOLVE_UNIX;
const RO: u64 = FS_READ_FILE | FS_READ_DIR;
const RX: u64 = RO | FS_EXECUTE;
const RW: u64 =
    RO | FS_WRITE_FILE | FS_TRUNCATE | FS_MAKE_REG | FS_MAKE_DIR | FS_REMOVE_FILE | FS_REMOVE_DIR | FS_REFER;
const FILE_RW: u64 = FS_READ_FILE | FS_WRITE_FILE | FS_TRUNCATE;
const DEV: u64 = RO | FS_WRITE_FILE | FS_IOCTL_DEV;
const PROC: u64 = RO | FS_WRITE_FILE;
const RESOLVE: u64 = FS_RESOLVE_UNIX;
const PATH_MAX: usize = 4096;

/// What the game was told to tell the builder's confinement by (host/sandbox_linux.c builder_confined).
pub const BY_BUILDER_VAR: &str = "LONGSHOT_SANDBOX_BY_BUILDER";
/// What became of the private folders, `<status> <errno>` (host/sandbox_plan.h `SBX_PRIVATE_*`): the game's held
/// reason. Its own check of the kernel (`/proc/self/mountinfo`) decides whether they hold.
pub const PRIVATE_VAR: &str = "LONGSHOT_SANDBOX_PRIVATE";
/// The game's end of its pads connection (game/crates/longshot-game/src/builder_link/pads.rs): the builder reads the pads
/// ([`crate::pads`], SDL3 in the builder), so the confined game opens no input device.
pub const PADS_VAR: &str = "LONGSHOT_PADS_FD";
/// How many times a run's game may have its pads connection made again.
const PADS_RECONNECTS_MAX: u32 = 64;

/// What a pads connection made again needs: the game's program folder (SDL3's fallback) and its `SDL_*` switches.
struct PadsRun {
    program_dir: Option<PathBuf>,
    switches: Vec<(String, String)>,
    made: u32,
    began: std::time::Instant,
}
static PADS_RUN: std::sync::Mutex<Option<PadsRun>> = std::sync::Mutex::new(None);

/// A `SOCK_SEQPACKET` pair, both ends close-on-exec: the builder's, the game's.
#[allow(unsafe_code)]
fn seqpacket_pair() -> std::io::Result<(std::os::fd::OwnedFd, std::os::fd::OwnedFd)> {
    use std::os::fd::{FromRawFd, OwnedFd};
    let mut sv = [-1i32; 2];
    // SAFETY: socketpair writes two new descriptors, owned below.
    if unsafe { libc::socketpair(libc::AF_UNIX, libc::SOCK_SEQPACKET | libc::SOCK_CLOEXEC, 0, sv.as_mut_ptr()) } != 0 {
        return Err(std::io::Error::last_os_error());
    }
    // SAFETY: both new and owned by nothing else.
    Ok(unsafe { (OwnedFd::from_raw_fd(sv[0]), OwnedFd::from_raw_fd(sv[1])) })
}

/// The builder's end of a pads connection served on a thread of its own, until the game's end closes.
fn serve_pads(
    ours: std::os::fd::OwnedFd,
    program_dir: Option<PathBuf>,
    switches: Vec<(String, String)>,
    began: std::time::Instant,
) {
    let spawned = std::thread::Builder::new().name("game-pads".into()).spawn(move || {
        let sdl = crate::pads::shared(program_dir.as_deref(), move || switches);
        crate::pads::serve_connection(std::fs::File::from(ours), sdl, began);
    });
    if let Err(e) = spawned {
        tracing::warn!("sandbox: the game's pads could not be served ({e})");
    }
}

/// The game's `reconnect` of its pads connection (the channel's op, build_driver::channel): a new pair, the builder's
/// end served, the game's returned (sent beside the reply). `Err` why not.
pub fn pads_reconnect(slot: &str) -> Result<std::os::fd::OwnedFd, String> {
    if slot != "pads" {
        return Err("on Linux only the pads' connection is made again".into());
    }
    let mut run = PADS_RUN.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    let r = run.as_mut().ok_or("no confined game is served")?;
    if r.made >= PADS_RECONNECTS_MAX {
        return Err("the game's connection was made again too many times".into());
    }
    r.made += 1;
    let (ours, theirs) = seqpacket_pair().map_err(|e| e.to_string())?;
    serve_pads(ours, r.program_dir.clone(), r.switches.clone(), r.began);
    Ok(theirs)
}

/// `HOS_SANDBOX`'s value, as host/sandbox_plan.h sbx_mode_of reads it.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Mode {
    /// 0, off, false, no (any case): not confined.
    Off,
    /// 1, on, true, yes.
    On,
    /// strict: the game does not start unconfined.
    Strict,
    /// Unset, empty or any other word: the default, confined.
    Auto,
}

/// Whether `args` are the builder's shader preparation (`--prepare-shaders` as the first argument, as
/// build_driver::shaders starts it, and as host/hos_main.c takes it): the one start that runs no game and is not
/// confined. Anywhere else in the arguments it is no such start.
#[must_use]
pub fn prepare_run<S: AsRef<OsStr>>(args: &[S]) -> bool {
    args.first().is_some_and(|a| a.as_ref() == "--prepare-shaders")
}

/// Whether a start that `cmd` makes may go on unconfined when its confinement could not be made or its confined
/// spawn failed: never under `HOS_SANDBOX=strict` (the real environment's, the command's first), but for the
/// shader preparation, which runs no game.
#[must_use]
pub fn may_start_unconfined(cmd: &std::process::Command) -> bool {
    let args: Vec<&OsStr> = cmd.get_args().collect();
    mode_of(var(&env_of(cmd), "HOS_SANDBOX")) != Mode::Strict || prepare_run(&args)
}

/// `HOS_SANDBOX`'s mode: a word of at most 15 characters, any case; anything else the default.
#[must_use]
pub fn mode_of(v: Option<&OsStr>) -> Mode {
    let Some(v) = v.filter(|v| !v.is_empty()) else { return Mode::Auto };
    let v = v.as_bytes();
    if v.len() > 15 {
        return Mode::Auto;
    }
    match v.to_ascii_lowercase().as_slice() {
        b"0" | b"off" | b"false" | b"no" => Mode::Off,
        b"1" | b"on" | b"true" | b"yes" => Mode::On,
        b"strict" => Mode::Strict,
        _ => Mode::Auto,
    }
}

/// What a Landlock ABI lets the game be restricted in (host/sandbox_plan.h SbxAbiPlan).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
pub struct AbiPlan {
    /// As the kernel said, capped at [`ABI_KNOWN`]; 0: no Landlock.
    pub abi: i32,
    /// The file rights handled.
    pub fs: u64,
    /// TCP, handled with no rule.
    pub net: u64,
    /// Scoped: signals (ABI 6), abstract sockets (ABI 9, or 6 with the private folders).
    pub scoped: u64,
    /// TSYNC from ABI 8.
    pub restrict_flags: u32,
    /// The private folders in place (below ABI 9 only).
    pub private_folders: bool,
}

impl AbiPlan {
    /// The plan for `abi` (as the kernel answered; 0 or less: none), with or without the private folders.
    #[must_use]
    pub fn new(abi: i32, private_folders: bool) -> Self {
        let mut p = Self::default();
        if abi < 1 {
            return p;
        }
        let abi = abi.min(ABI_KNOWN);
        p.abi = abi;
        p.private_folders = private_folders && abi < 9;
        p.fs = (1 << 13) - 1;
        if abi >= 2 {
            p.fs |= FS_REFER;
        }
        if abi >= 3 {
            p.fs |= FS_TRUNCATE;
        }
        if abi >= 4 {
            p.net = NET_TCP;
        }
        if abi >= 5 {
            p.fs |= FS_IOCTL_DEV;
        }
        if abi >= 6 {
            p.scoped |= SCOPE_SIGNAL;
        }
        if abi >= 8 {
            p.restrict_flags |= RESTRICT_TSYNC;
        }
        if abi >= 9 {
            p.fs |= FS_RESOLVE_UNIX;
            p.scoped |= SCOPE_ABSTRACT_UNIX;
        }
        if abi >= 6 && p.private_folders {
            p.scoped |= SCOPE_ABSTRACT_UNIX;
        }
        p
    }
}

/// What the game writes in a user folder.
pub const USER_SUBDIRS: [&str; 7] = ["save", "save-work", "temp", "cache", "nfc", "recordings", "modstore"];
/// What the game writes in its own folder (sbx_game_subdirs).
pub const GAME_SUBDIRS: [&str; 7] = ["cache", "logs", "bug-reports", "modcache", "perf_pending", "perf_sent", "user"];
const DEV_FILES: [&str; 5] = ["/dev/null", "/dev/zero", "/dev/full", "/dev/random", "/dev/urandom"];
/// (no `/dev/input` or `/dev/bus/usb`: the builder reads the pads, crate::pads, and the game has no USB driver of its own
/// on Linux)
const DEV_DIRS: [&str; 4] = ["/dev/dri", "/dev/snd", "/dev/dma_heap", "/dev/nvidia-caps"];

/// Where one of [`GAME_SUBDIRS`] is: an organized folder's (#2708) diagnostics in `diagnostics/`.
#[must_use]
pub fn game_subdir(leaf: &str, organized: bool) -> String {
    if organized && matches!(leaf, "logs" | "bug-reports" | "perf_pending" | "perf_sent") {
        format!("diagnostics/{leaf}")
    } else {
        leaf.to_string()
    }
}

/// The socket an OpenXR runtime's library reaches its service through .
#[must_use]
pub fn openxr_socket(library: &[u8]) -> Option<&'static str> {
    let name = library.rsplit(|&c| c == b'/').next().unwrap_or(library);
    [("libopenxr_monado.so", "monado_comp_ipc"), ("libopenxr_wivrn.so", "wivrn/comp_ipc")]
        .into_iter()
        .find(|(lib, _)| name.starts_with(lib.as_bytes()))
        .map(|(_, s)| s)
}

/// Whether a folder may be given whole to a switch's value: never the root, the home, a folder above it, nor a
/// system folder.
#[must_use]
pub fn folder_narrow(dir: &[u8], home: Option<&[u8]>) -> bool {
    let has = |needle: &[u8]| dir.windows(needle.len()).any(|w| w == needle);
    if dir.first() != Some(&b'/') || has(b"/../") || has(b"/./") {
        return false;
    }
    let dir = trim(dir);
    if dir.len() <= 1 {
        return false;
    }
    if let Some(home) = home.filter(|h| !h.is_empty()) {
        let home = trim(home);
        if dir.len() <= home.len() && home.starts_with(dir) && (dir.len() == home.len() || home[dir.len()] == b'/') {
            return false;
        }
    }
    const SYSTEM: [&str; 19] = [
        "/usr", "/etc", "/bin", "/sbin", "/lib", "/lib64", "/boot", "/dev", "/proc", "/sys", "/run", "/var", "/opt",
        "/home", "/root", "/tmp", "/media", "/mnt", "/srv",
    ];
    !SYSTEM.iter().any(|s| s.as_bytes() == dir)
}

fn trim(p: &[u8]) -> &[u8] {
    let mut n = p.len();
    while n > 1 && p[n - 1] == b'/' {
        n -= 1;
    }
    &p[..n]
}

/// The folders and files the game uses. `None` or empty: not there.
#[derive(Clone, Debug, Default)]
#[allow(missing_docs)]
pub struct Input {
    pub home: Option<PathBuf>,
    pub xdg_cache_home: Option<PathBuf>,
    pub xdg_data_home: Option<PathBuf>,
    pub xdg_config_home: Option<PathBuf>,
    pub xdg_runtime_dir: Option<PathBuf>,
    pub game_dir: Option<PathBuf>,
    pub organized: bool,
    pub exe_dir: Option<PathBuf>,
    pub user_dirs: Vec<PathBuf>,
    pub save_dir: Option<PathBuf>,
    pub writable_files: Vec<PathBuf>,
    pub read_only: Vec<PathBuf>,
    pub nup: Option<PathBuf>,
    pub writable: Vec<PathBuf>,
    pub mesa_cache_dir: Option<PathBuf>,
    pub nv_cache_dir: Option<PathBuf>,
    pub shader_store: Option<PathBuf>,
    pub nvidia: bool,
    pub dev_nodes: Vec<PathBuf>,
    pub vk_paths: Option<OsString>,
    pub ld_library_path: Option<OsString>,
    pub ld_preload: Option<OsString>,
    pub lib_dirs: Vec<PathBuf>,
    pub xauthority: Option<PathBuf>,
    pub wayland_display: Option<OsString>,
    pub pipewire_remote: Option<OsString>,
    pub pulse_server: Option<OsString>,
    pub runtime_entries: Vec<OsString>,
    pub steam: bool,
    pub openxr_manifests: Vec<PathBuf>,
    pub openxr_lib_dirs: Vec<PathBuf>,
    pub openxr_sockets: Vec<PathBuf>,
}

/// A rule: a whole path and the rights given beneath it.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Rule {
    /// The path (no trailing `/` but the root's).
    pub path: PathBuf,
    /// The rights.
    pub access: u64,
    /// Why, for the log.
    pub why: &'static str,
}

struct Rules {
    list: Vec<Rule>,
    handled: u64,
    dropped: usize,
}

impl Rules {
    fn add(&mut self, path: Option<&[u8]>, access: u64, why: &'static str) {
        let access = access & self.handled;
        let Some(path) = path.filter(|p| !p.is_empty()) else { return };
        if access == 0 || path[0] != b'/' {
            return;
        }
        let path = trim(path);
        if path.len() >= PATH_MAX {
            self.dropped += 1;
            return;
        }
        if let Some(r) = self.list.iter_mut().find(|r| r.path.as_os_str().as_bytes() == path) {
            r.access |= access;
            return;
        }
        self.list.push(Rule { path: PathBuf::from(OsStr::from_bytes(path)), access, why });
    }
    fn add_p(&mut self, path: Option<&Path>, access: u64, why: &'static str) {
        self.add(path.map(|p| p.as_os_str().as_bytes()), access, why);
    }
    fn add_in(&mut self, dir: Option<&Path>, leaf: &[u8], access: u64, why: &'static str) {
        let Some(dir) = dir.map(|d| d.as_os_str().as_bytes()).filter(|d| !d.is_empty()) else { return };
        let mut p = dir.to_vec();
        if p.last() != Some(&b'/') {
            p.push(b'/');
        }
        p.extend_from_slice(leaf);
        if p.len() >= PATH_MAX {
            self.dropped += 1;
            return;
        }
        self.add(Some(&p), access, why);
    }
    fn add_list(&mut self, list: Option<&OsStr>, seps: &[u8], access: u64, why: &'static str) {
        for one in list.map(OsStr::as_bytes).unwrap_or_default().split(|c| seps.contains(c)) {
            if !one.is_empty() && one.len() < PATH_MAX {
                self.add(Some(one), access, why);
            }
        }
    }
}

/// The rules for `input`, masked to `handled` (an ABI's file rights), and how many were dropped (a path too long:
/// the applier refuses the whole set then).
#[must_use]
pub fn rules(input: &Input, handled: u64) -> (Vec<Rule>, usize) {
    let i = input;
    let mut r = Rules { list: Vec::new(), handled, dropped: 0 };
    for p in [
        "/usr",
        "/bin",
        "/sbin",
        "/lib",
        "/lib32",
        "/lib64",
        "/libx32",
        "/opt",
        "/nix/store",
        "/gnu/store",
        "/run/current-system",
        "/run/opengl-driver",
        "/run/opengl-driver-32",
        "/run/host",
        "/run/pressure-vessel",
        "/app",
        "/snap",
        "/var/lib/flatpak",
    ] {
        r.add(Some(p.as_bytes()), RX, "the system's programs and libraries");
    }
    r.add(Some(b"/etc"), RO, "the system's settings (the Vulkan loader's /etc/vulkan, fonts, ld.so.cache)");
    r.add(Some(b"/var/cache/fontconfig"), RO, "the system's font cache");
    r.add(Some(b"/sys"), RO, "the devices' descriptions (GPUs, controllers)");
    r.add(Some(b"/run/udev"), RO, "udev's database of devices");
    r.add(Some(b"/proc"), PROC, "/proc: read; written where the kernel lets the user (its threads' names)");
    r.add(Some(b"/dev"), FS_READ_DIR, "/dev listed (no device opened by this rule)");
    for f in DEV_FILES {
        r.add(Some(f.as_bytes()), FS_READ_FILE | FS_WRITE_FILE, "a device file of no ioctl");
    }
    for d in DEV_DIRS {
        r.add(Some(d.as_bytes()), DEV, "devices of a class the game uses, with their ioctls");
    }
    for n in &i.dev_nodes {
        let b = n.as_os_str().as_bytes();
        let has = |s: &[u8]| b.windows(s.len()).any(|w| w == s);
        if b.starts_with(b"/dev/") && !has(b"uinput") && !has(b"tty") {
            r.add(Some(b), DEV & FILE_RIGHTS, "a device the game uses (NVIDIA's, hidraw, udmabuf)");
        }
    }
    if i.steam {
        r.add(Some(b"/dev/shm"), RW, "shared memory (the Steam overlay, Steam started the game)");
    }
    r.add_p(i.game_dir.as_deref(), RX, "the game folder, read only");
    r.add_p(i.nup.as_deref(), FS_READ_FILE, "the player's .nup, its files read in place");
    r.add_p(i.exe_dir.as_deref(), RX, "the executable's folder");
    for sub in GAME_SUBDIRS {
        r.add_in(
            i.game_dir.as_deref(),
            game_subdir(sub, i.organized).as_bytes(),
            RW,
            "the game folder's caches, logs, crash records and summaries",
        );
    }
    for u in i.user_dirs.iter().take(4) {
        r.add_p(Some(u), FS_READ_DIR, "the user folder, listed (the launcher's launcher/ in it is not read)");
        for sub in USER_SUBDIRS {
            r.add_in(Some(u), sub.as_bytes(), RW, "the saves and the game's data");
        }
    }
    if let Some(s) = i.save_dir.as_deref() {
        r.add_p(Some(s), FS_READ_DIR, "the save folder (the profile's saves/), listed");
        r.add_in(Some(s), b"save", RW, "the saves (the profile's saves/)");
        r.add_in(Some(s), b"save-work", RW, "the saves' work copies (the profile's saves/)");
        r.add_in(Some(s), b"modstore", RW, "the mods' per-save data (the profile's saves/)");
    }
    for f in &i.writable_files {
        r.add_p(Some(f), FILE_RW, "a file of the game's, written in place");
    }
    for f in &i.read_only {
        r.add_p(Some(f), RX, "a file or folder the game was pointed at");
    }
    for f in &i.writable {
        r.add_p(Some(f), RW, "a folder the game keeps its own data in");
    }
    r.add_in(i.xdg_data_home.as_deref(), b"longshot/nfc", RW, "NFC tags");
    r.add_in(i.xdg_data_home.as_deref(), b"longshot/ngx", RX, "DLSS's runtime");
    let base = i
        .xdg_cache_home
        .clone()
        .filter(|p| !p.as_os_str().is_empty())
        .or_else(|| i.home.as_ref().filter(|h| !h.as_os_str().is_empty()).map(|h| h.join(".cache")));
    let base = base.as_deref();
    if i.mesa_cache_dir.is_some() {
        r.add_p(i.mesa_cache_dir.as_deref(), RW, "Mesa's shader cache (MESA_SHADER_CACHE_DIR)");
    } else {
        for m in ["mesa_shader_cache", "mesa_shader_cache_sf", "mesa_shader_cache_db"] {
            r.add_in(base, m.as_bytes(), RW, "Mesa's shader cache");
        }
    }
    r.add_in(base, b"AMD/VkCache", RW, "AMDVLK's shader cache");
    r.add_p(i.shader_store.as_deref(), RW, "the renderer's shader store (gpu/vk/spirv_pack.h, LONGSHOT_SHADER_STORE)");
    if i.nv_cache_dir.is_some() {
        r.add_p(i.nv_cache_dir.as_deref(), RW, "NVIDIA's shader cache (__GL_SHADER_DISK_CACHE_PATH)");
    } else if i.nvidia {
        r.add_in(base, b"nvidia", RW, "NVIDIA's shader cache");
        r.add_in(i.home.as_deref(), b".nv", RW, "NVIDIA's older shader cache");
    }
    r.add_in(i.xdg_data_home.as_deref(), b"vulkan", RO, "the user's Vulkan layers and drivers");
    r.add_in(i.xdg_config_home.as_deref(), b"vulkan", RO, "the user's Vulkan layers and drivers");
    r.add_in(i.xdg_config_home.as_deref(), b"MangoHud", RO, "MangoHud's settings");
    r.add_in(i.xdg_config_home.as_deref(), b"vkBasalt", RO, "vkBasalt's settings");
    r.add_list(i.vk_paths.as_deref(), b":", RX, "a Vulkan driver or layer the environment names");
    for d in &i.lib_dirs {
        r.add_p(Some(d), RX, "a Vulkan driver's or layer's library (Steam's overlay, MangoHud)");
    }
    r.add_list(i.ld_library_path.as_deref(), b":", RX, "LD_LIBRARY_PATH");
    r.add_list(i.ld_preload.as_deref(), b": ", RX, "LD_PRELOAD");
    r.add_p(i.xauthority.as_deref(), RO, "X11's cookie (XAUTHORITY)");
    r.add_in(i.home.as_deref(), b".Xauthority", RO, "X11's cookie");
    r.add_in(i.xdg_config_home.as_deref(), b"pulse", RO, "PulseAudio's cookie");
    r.add_in(i.xdg_config_home.as_deref(), b"pipewire", RO, "PipeWire's client settings");
    r.add_in(i.home.as_deref(), b".asoundrc", RO, "ALSA's settings");
    r.add_in(i.home.as_deref(), b".drirc", RO, "Mesa's settings");
    r.add(Some(b"/tmp/.X11-unix"), RESOLVE, "X11's socket");
    r.add(Some(b"/dev/log"), RESOLVE, "the system log");
    r.add(Some(b"/run/nvidia-persistenced/socket"), RESOLVE, "nvidia-persistenced");
    let wayland = i.wayland_display.as_deref().map(OsStr::as_bytes).unwrap_or_default();
    let pipewire = i.pipewire_remote.as_deref().map(OsStr::as_bytes).unwrap_or_default();
    if wayland.first() == Some(&b'/') {
        r.add(Some(wayland), RESOLVE, "the Wayland socket");
    }
    if pipewire.first() == Some(&b'/') {
        r.add(Some(pipewire), RESOLVE, "PipeWire's socket");
    }
    if let Some(rest) = i.pulse_server.as_deref().map(OsStr::as_bytes).and_then(|p| p.strip_prefix(b"unix:"))
        && rest.first() == Some(&b'/')
    {
        let end = rest.iter().position(|&c| c == b' ').unwrap_or(rest.len());
        r.add(Some(&rest[..end]), RESOLVE, "PulseAudio's socket (PULSE_SERVER)");
    }
    if let Some(rt) = i.xdg_runtime_dir.as_deref().filter(|p| !p.as_os_str().is_empty()) {
        if !wayland.is_empty() && !wayland.contains(&b'/') {
            r.add_in(Some(rt), wayland, RESOLVE, "the Wayland socket");
        }
        let pw: &[u8] = if !pipewire.is_empty() && !pipewire.contains(&b'/') { pipewire } else { b"pipewire-0" };
        let lock = |e: &[u8]| e.windows(5).any(|w| w == b".lock");
        for e in i.runtime_entries.iter().take(64).map(|e| e.as_bytes()) {
            if (e.starts_with(b"wayland-") || e.starts_with(b"gamescope-")) && !lock(e) {
                r.add_in(Some(rt), e, RESOLVE, "a Wayland socket");
            } else if e == pw {
                r.add_in(Some(rt), e, RESOLVE, "PipeWire's socket");
            } else if e == b"pulse" {
                r.add_in(Some(rt), e, RO | RESOLVE, "PulseAudio's socket");
            }
        }
    }
    for k in 0..2 {
        r.add_p(
            i.openxr_manifests.get(k).map(PathBuf::as_path),
            FS_READ_FILE,
            "the active OpenXR runtime's manifest (Headset)",
        );
        r.add_p(i.openxr_lib_dirs.get(k).map(PathBuf::as_path), RX, "the OpenXR runtime's library (Headset)");
        r.add_p(i.openxr_sockets.get(k).map(PathBuf::as_path), RESOLVE, "the OpenXR runtime's socket (Headset)");
    }
    (r.list, r.dropped)
}

/// The entries of the user's runtime folder `dir` the game's sockets are among (Wayland's, gamescope's, PipeWire's and
/// PulseAudio's folder), at most 63: picked from every entry, not from the first ones the folder lists (one with
/// thousands, other programs' sockets and folders, would else leave PipeWire and PulseAudio out, and the game silent).
fn runtime_entries(dir: &Path) -> Vec<OsString> {
    let Ok(rd) = std::fs::read_dir(dir) else { return Vec::new() };
    rd.flatten()
        .map(|e| e.file_name())
        .filter(|n| {
            let b = n.as_bytes();
            b.starts_with(b"wayland-") || b.starts_with(b"gamescope-") || b.starts_with(b"pipewire-") || b == b"pulse"
        })
        .take(63)
        .collect()
}

/// Whether `rules` let `path` be accessed with `access` (a rule covers its path and below; sbx_rules_allow).
#[must_use]
pub fn allows(rules: &[Rule], path: &str, access: u64) -> bool {
    let p = path.as_bytes();
    let have = rules
        .iter()
        .filter(|r| {
            let k = r.path.as_os_str().as_bytes();
            p.starts_with(k) && (p.len() == k.len() || p[k.len()] == b'/' || k == b"/")
        })
        .fold(0, |a, r| a | r.access);
    have & access == access
}

/// The game's environment: the builder's, with the command's own changes.
pub type Env = BTreeMap<OsString, OsString>;

/// X11's pathname socket for `display` (`:N`, `:N.0`, `unix:N`, `unix:N.0`), when the abstract sockets are scoped.
/// xcb tries X11's abstract address first and falls back to `/tmp/.X11-unix/XN` only on ENOENT or ECONNREFUSED: the
/// scope's EPERM ends the connection there, and NVIDIA's Vulkan driver, with no X server, runs its EGL core (about 1.8x
/// the recording thread's CPU). A path-form DISPLAY makes xcb connect to the socket the rules give. A screen other than 0
/// is left as it is (the path form names no screen).
#[must_use]
pub fn x11_path_display(display: &[u8]) -> Option<Vec<u8>> {
    let rest = display.strip_prefix(b"unix:").or_else(|| display.strip_prefix(b":"))?;
    let num = rest.strip_suffix(b".0").unwrap_or(rest);
    if num.is_empty() || num.len() > 6 || !num.iter().all(u8::is_ascii_digit) {
        return None;
    }
    Some([b"/tmp/.X11-unix/X".as_slice(), num].concat())
}

/// The file of switches the game reads before anything else (host/hos_main.c load_longshot_env): HOS_ENV_FILE's (every
/// name but the sandbox's own: true), else the profile's longshot_env.txt, else the one in the game's folder (its config/
/// first): the game's switches only (false).
fn env_file_of(env: &Env, program: &Path) -> Option<(PathBuf, bool)> {
    if let Some(f) = var(env, "HOS_ENV_FILE").filter(|f| !f.is_empty()) {
        return Some((PathBuf::from(f), true));
    }
    let in_profile =
        var(env, "LONGSHOT_PROFILE").filter(|p| !p.is_empty()).map(|p| Path::new(p).join("longshot_env.txt"));
    if let Some(p) = in_profile
        && p.exists()
    {
        return Some((p, false));
    }
    let dir = program.parent()?;
    [dir.join("config/longshot_env.txt"), dir.join("longshot_env.txt")]
        .into_iter()
        .find(|p| p.exists())
        .map(|p| (p, false))
}

/// What the builder's confinement takes from the game's file of switches into `env`, as the game will set them: the
/// names it makes rules from, by the game's own rule ([`crate::env_line::taken_from_file`]: a player's longshot_env.txt
/// gives the game's switches and no path, so no rule; HOS_ENV_FILE's file gives any but the sandbox's own). The
/// environment goes first, as in the game.
pub fn env_file_overlay(env: &mut Env, text: &str, any: bool) {
    for line in text.lines() {
        let line = line.trim_start_matches('\u{feff}').trim();
        let Some((name, value)) = line.split_once('=').filter(|_| !line.starts_with('#')) else { continue };
        let name = name.trim();
        let value = value.find(" #").or_else(|| value.find("\t#")).map_or(value, |i| &value[..i]).trim();
        if crate::env_line::taken_from_file(name, value, any) && !env.contains_key(OsStr::new(name)) {
            env.insert(name.into(), value.into());
        }
    }
}

/// `cmd`'s environment as the child will have it (the builder's own, then the command's changes).
#[must_use]
pub fn env_of(cmd: &std::process::Command) -> Env {
    let mut env: Env = std::env::vars_os().collect();
    for (k, v) in cmd.get_envs() {
        match v {
            Some(v) => {
                env.insert(k.to_owned(), v.to_owned());
            }
            None => {
                env.remove(k);
            }
        }
    }
    env
}

fn var<'a>(env: &'a Env, name: &str) -> Option<&'a OsStr> {
    env.get(OsStr::new(name)).map(OsString::as_os_str).filter(|v| !v.is_empty())
}

/// `p` made whole against `base`.
fn whole(p: Option<&OsStr>, base: &Path) -> Option<PathBuf> {
    let p = Path::new(p.filter(|p| !p.is_empty())?);
    Some(if p.is_absolute() { p.to_path_buf() } else { base.join(p) })
}

fn is_dir(p: &Path) -> bool {
    p.is_dir()
}

fn narrow(p: &Path, home: Option<&Path>) -> bool {
    folder_narrow(p.as_os_str().as_bytes(), home.map(|h| h.as_os_str().as_bytes()))
}

/// `list`'s entries (split at `seps`) that pass [`narrow`], joined by the first separator.
fn narrow_list(list: &OsStr, seps: &[u8], home: Option<&Path>) -> OsString {
    let mut out = Vec::new();
    for one in list.as_bytes().split(|c| seps.contains(c)).filter(|o| !o.is_empty()) {
        if narrow(Path::new(OsStr::from_bytes(one)), home) {
            if !out.is_empty() {
                out.push(seps[0]);
            }
            out.extend_from_slice(one);
        }
    }
    OsString::from_vec(out)
}

/// A file the game writes in place made, with `text`, when it is not there (host/sandbox_linux.c prepare_file).
fn prepare_file(path: &Path, text: &str) {
    if !path.exists() {
        let _ = std::fs::write(path, text);
    }
}

fn writable_file(input: &mut Input, path: PathBuf) {
    if !path.exists() {
        return;
    }
    let mut stand_in = path.clone().into_os_string();
    stand_in.push(".hosnew");
    input.writable_files.push(path);
    if Path::new(&stand_in).exists() {
        input.writable_files.push(stand_in.into());
    }
}

/// A Vulkan JSON file's `library_path` (json_library).
fn json_library(json: &Path) -> Option<Vec<u8>> {
    let text = std::fs::read(json).ok().filter(|t| t.len() <= 64 << 10)?;
    let at = text.windows(14).position(|w| w == b"\"library_path\"")? + 14;
    let colon = at + text[at..].iter().position(|&c| c == b':')?;
    let q = colon + text[colon..].iter().position(|&c| c == b'"')? + 1;
    let end = text[q..].iter().position(|&c| c == b'"').map_or(text.len(), |e| q + e);
    Some(text[q..end].to_vec())
}

fn json_lib_dir(input: &mut Input, json: &Path) {
    let Some(lib) = json_library(json) else { return };
    let lib = PathBuf::from(OsString::from_vec(lib));
    let named = if lib.is_absolute() {
        Some(lib)
    } else if lib.as_os_str().as_bytes().contains(&b'/') {
        json.parent().map(|d| d.join(lib))
    } else {
        None
    };
    if let Some(dir) = named.as_deref().and_then(Path::parent).filter(|d| narrow(d, input.home.as_deref())) {
        input.lib_dirs.push(dir.to_path_buf());
    }
}

fn json_dir_libs(input: &mut Input, dir: &Path) {
    let Ok(rd) = std::fs::read_dir(dir) else { return };
    for e in rd.flatten() {
        let name = e.file_name();
        let n = name.as_bytes();
        if n.len() > 5 && n.ends_with(b".json") {
            json_lib_dir(input, &dir.join(&name));
        }
    }
}

const VK_VARS: [&str; 7] = [
    "VK_ICD_FILENAMES",
    "VK_DRIVER_FILES",
    "VK_ADD_DRIVER_FILES",
    "VK_LAYER_PATH",
    "VK_ADD_LAYER_PATH",
    "VK_IMPLICIT_LAYER_PATH",
    "VK_ADD_IMPLICIT_LAYER_PATH",
];

fn vulkan_libs(input: &mut Input, env: &Env, cwd: &Path) {
    for sub in ["implicit_layer.d", "explicit_layer.d", "icd.d"] {
        for base in [input.xdg_data_home.clone(), input.xdg_config_home.clone()].into_iter().flatten() {
            json_dir_libs(input, &base.join("vulkan").join(sub));
        }
    }
    for v in VK_VARS {
        for one in var(env, v).map(OsStr::as_bytes).unwrap_or_default().split(|&c| c == b':') {
            let Some(one) = whole(Some(OsStr::from_bytes(one)), cwd) else { continue };
            if is_dir(&one) {
                json_dir_libs(input, &one);
            } else if narrow(&one, input.home.as_deref()) {
                json_lib_dir(input, &one);
                input.read_only.push(one);
            }
        }
    }
    let preload = input.ld_preload.clone().unwrap_or_default();
    for one in preload.as_bytes().split(|&c| c == b':' || c == b' ') {
        if let Some(dir) = Path::new(OsStr::from_bytes(one)).parent().filter(|d| narrow(d, input.home.as_deref())) {
            input.lib_dirs.push(dir.to_path_buf());
        }
    }
}

fn steam_dirs(input: &mut Input, env: &Env, notes: &mut Vec<String>) {
    if var(env, "SteamAppId").is_none()
        && var(env, "STEAM_COMPAT_CLIENT_INSTALL_PATH").is_none()
        && var(env, "SteamEnv").is_none()
    {
        return;
    }
    input.steam = true;
    notes.push("sandbox: started by Steam: /dev/shm written, for its overlay".into());
    let root = var(env, "STEAM_COMPAT_CLIENT_INSTALL_PATH")
        .map(PathBuf::from)
        .or_else(|| input.home.as_ref().and_then(|h| h.join(".steam/steam").canonicalize().ok()));
    if let Some(root) = root.filter(|r| narrow(r, input.home.as_deref())) {
        for sub in ["linux64", "linux32", "ubuntu12_64", "ubuntu12_32", "steamrt64", "ubuntu12_32/steam-runtime"] {
            input.read_only.push(root.join(sub));
        }
    }
    if let Some(f) = var(env, "STEAM_FOSSILIZE_DUMP_PATH").map(Path::new).filter(|p| p.is_absolute()) {
        let dir = if is_dir(f) { Some(f) } else { f.parent() };
        if let Some(dir) = dir.filter(|d| narrow(d, input.home.as_deref())) {
            input.writable.push(dir.to_path_buf());
        }
    }
}

/// The Headset row of the settings file (`headset = true` or a number not 0; the renderer's reading, simplified).
fn headset_on(settings: Option<&Path>, env: &Env) -> bool {
    if var(env, "LONGSHOT_PREPARE_ONLY").is_some_and(|v| v != "0") {
        return false;
    }
    let Some(text) = settings.and_then(|s| std::fs::read_to_string(s).ok()) else { return false };
    text.lines().any(|line| {
        let Some((k, v)) = line.split_once('=') else { return false };
        let v = v.trim();
        k.trim() == "headset" && (v == "true" || v.parse::<i64>().is_ok_and(|n| n != 0))
    })
}

fn openxr_runtime(input: &mut Input, env: &Env, cwd: &Path, notes: &mut Vec<String>) {
    let arch = if cfg!(target_arch = "x86_64") {
        Some("active_runtime.x86_64.json")
    } else if cfg!(target_arch = "aarch64") {
        Some("active_runtime.aarch64.json")
    } else {
        None
    };
    let mut found: Vec<PathBuf> = Vec::new();
    if let Some(x) = var(env, "XR_RUNTIME_JSON") {
        found.extend(whole(Some(x), cwd).filter(|x| narrow(x, input.home.as_deref())));
    } else {
        let mut dirs: Vec<PathBuf> = input.xdg_config_home.iter().cloned().collect();
        let list = var(env, "XDG_CONFIG_DIRS").map_or_else(|| OsString::from("/etc/xdg"), OsStr::to_owned);
        dirs.extend(
            list.as_bytes()
                .split(|&c| c == b':')
                .filter(|d| d.first() == Some(&b'/'))
                .take(14)
                .map(|d| PathBuf::from(OsStr::from_bytes(d))),
        );
        dirs.push("/etc".into());
        for d in dirs {
            let a = arch.map(|a| d.join("openxr/1").join(a)).filter(|a| a.exists());
            let p = Some(d.join("openxr/1/active_runtime.json")).filter(|p| p.exists());
            if a.is_some() || p.is_some() {
                found.extend(a);
                found.extend(p);
                break;
            }
        }
    }
    if found.is_empty() {
        notes.push("sandbox: Headset: no active OpenXR runtime found: nothing given".into());
    }
    for f in found {
        let Ok(real) = f.canonicalize() else { continue };
        let lib = real.is_file().then(|| json_library(&real)).flatten().filter(|l| !l.is_empty());
        let Some(lib) = lib else {
            notes.push(format!(
                "sandbox: Headset: {} is not an OpenXR runtime's manifest: nothing given",
                real.display()
            ));
            continue;
        };
        input.openxr_manifests.push(real.clone());
        if let (Some(sock), Some(rt)) = (openxr_socket(&lib), input.xdg_runtime_dir.as_ref()) {
            let at = rt.join(sock);
            if at.exists() {
                input.openxr_sockets.push(at);
            }
        }
        if !lib.contains(&b'/') {
            continue;
        }
        let lib = PathBuf::from(OsString::from_vec(lib));
        let named = if lib.is_absolute() { lib } else { real.parent().unwrap_or(Path::new("/")).join(lib) };
        if let Some(dir) = named.canonicalize().ok().and_then(|l| l.parent().map(Path::to_path_buf))
            && narrow(&dir, input.home.as_deref())
        {
            input.openxr_lib_dirs.push(dir);
        }
    }
}

fn diagnostic_dirs(input: &mut Input, env: &Env, cwd: &Path, notes: &mut Vec<String>) {
    for d in ["RX_VK_SHOTS", "HOS_PROFILE_DIR", "HOS_SHADER_DUMP", "RX_VK_DUMP", "RX_VK_HANG_DUMP"] {
        let Some(v) = whole(var(env, d), cwd) else { continue };
        let _ = std::fs::create_dir_all(&v);
        if narrow(&v, input.home.as_deref()) {
            input.writable.push(v);
        } else {
            notes.push(format!("sandbox: {d}={} is not given: the home, the root or a system folder", v.display()));
        }
    }
    for f in [
        "RX_VK_FRAME_LOG",
        "RX_VK_FRAMELOG",
        "HOS_SAMPLE_FILE",
        "HOS_SAMPLE_ALL",
        "HOS_AUDIO_DUMP",
        "HOS_CHAIN",
        "HOS_PRESENT_TRACE",
    ] {
        let Some(v) = whole(var(env, f), cwd) else { continue };
        match v.parent().filter(|d| narrow(d, input.home.as_deref())) {
            Some(dir) => input.writable.push(dir.to_path_buf()),
            None => notes.push(format!("sandbox: {f}={} is not written: its folder is too wide", v.display())),
        }
    }
}

/// The game's arguments as host/sandbox_linux.c user_folders reads them: --user, --romfs, the image.
#[derive(Default)]
struct Args {
    user: Option<OsString>,
    image: Option<OsString>,
    romfs: Option<OsString>,
}

fn args_of(args: &[OsString]) -> Args {
    let mut a = Args::default();
    let mut it = args.iter();
    while let Some(x) = it.next() {
        match x.as_bytes() {
            b"--romfs" => a.romfs = it.next().cloned().or(a.romfs),
            b"--compile-shaders" | b"--mod-tests" => {
                it.next();
            }
            b"--user" => a.user = it.next().cloned().or(a.user),
            b"--trace" | b"--prepare-shaders" | b"--mod-dev" => {}
            _ if a.image.is_none() => a.image = Some(x.clone()),
            _ => {}
        }
    }
    a
}

/// The player's .nup the RomFS index names (host/romfs_index.c hos_romfs_index_nup_of: "LSRI", version 1, the path's
/// length at 0x38, the path after the 64-byte header).
fn nup_named(index: &Path) -> Option<PathBuf> {
    use std::io::Read;
    let mut f = std::fs::File::open(index).ok()?;
    let mut head = [0u8; 0x40];
    f.read_exact(&mut head).ok()?;
    let le = |o: usize| u32::from_le_bytes([head[o], head[o + 1], head[o + 2], head[o + 3]]);
    if &head[..4] != b"LSRI" || le(4) != 1 {
        return None;
    }
    let n = le(0x38) as usize;
    if n == 0 || n >= PATH_MAX {
        return None;
    }
    let mut path = vec![0u8; n];
    f.read_exact(&mut path).ok()?;
    (!path.contains(&0)).then(|| PathBuf::from(OsString::from_vec(path)))
}

/// The input for a game started as `program` with `args` in `cwd` with `env`, the folders and files the game writes
/// made first (host/sandbox_linux.c hos_sandbox_start and what host/hos_main.c makes before it). Notes for the log
/// beside.
#[must_use]
pub fn gather(env: &Env, program: &Path, args: &[OsString], cwd: &Path) -> (Input, Vec<String>) {
    let mut notes = Vec::new();
    let mut i = Input::default();
    let exe = program.canonicalize().unwrap_or_else(|_| program.to_path_buf());
    let game = exe.parent().map_or_else(|| PathBuf::from("."), Path::to_path_buf);
    i.organized = game.join("data/image.bin").exists();
    for sub in GAME_SUBDIRS.iter().filter(|s| **s != "user") {
        let _ = std::fs::create_dir_all(game.join(game_subdir(sub, i.organized)));
    }
    i.home = var(env, "HOME").map(PathBuf::from);
    let home = i.home.clone();
    let under_home = |leaf: &str| home.as_ref().map(|h| h.join(leaf));
    i.xdg_cache_home = var(env, "XDG_CACHE_HOME").map(PathBuf::from).or_else(|| under_home(".cache"));
    i.xdg_data_home = var(env, "XDG_DATA_HOME").map(PathBuf::from).or_else(|| under_home(".local/share"));
    i.xdg_config_home = var(env, "XDG_CONFIG_HOME").map(PathBuf::from).or_else(|| under_home(".config"));
    i.xdg_runtime_dir = var(env, "XDG_RUNTIME_DIR").map(PathBuf::from);
    i.game_dir = Some(game.clone());
    i.exe_dir = Some(game.clone());
    let profile = var(env, "LONGSHOT_PROFILE").map(|p| PathBuf::from(OsStr::from_bytes(trim(p.as_bytes()))));
    let part = |name: &str| profile.as_ref().map(|p| whole(Some(p.join(name).as_os_str()), cwd).unwrap_or_default());

    // (the user folders: --user; else, started with nothing beside image.bin, the folder host/hos_main.c
    // user_dir_early chooses (the game folder's user/ when it is a link, else $XDG_DATA_HOME/longshot); else user/ in
    // the working folder)
    let a = args_of(args);
    let beside = a.image.is_none() && (game.join("image.bin").exists() || game.join("data/image.bin").exists());
    if let Some(u) = &a.user {
        i.user_dirs.extend(whole(Some(u), if beside { &game } else { cwd }));
    } else if beside {
        let old = game.join("user");
        if old.is_symlink() {
            i.user_dirs.extend(old.canonicalize().ok());
        } else if let Some(data) = i.xdg_data_home.as_ref().filter(|d| d.is_absolute()) {
            i.user_dirs.push(data.join("longshot"));
        } else {
            i.user_dirs.push(old);
        }
    } else {
        i.user_dirs.push(cwd.join("user"));
    }
    for u in &i.user_dirs {
        for sub in USER_SUBDIRS {
            let _ = std::fs::create_dir_all(u.join(sub));
        }
    }
    if let Some(saves) = part("saves") {
        for sub in ["save", "save-work", "modstore"] {
            let _ = std::fs::create_dir_all(saves.join(sub));
        }
        i.save_dir = Some(saves);
    }
    i.read_only
        .extend(whole(a.romfs.as_deref().or(beside.then_some(OsStr::new("romfs"))), if beside { &game } else { cwd }));
    i.read_only.extend(whole(a.image.as_deref(), cwd));
    let index_dir = a.image.as_deref().and_then(|im| whole(Some(im), cwd)?.parent().map(Path::to_path_buf));
    let index = match &index_dir {
        Some(d) => d.join("longshot_romfs.idx"),
        None if game.join("longshot_romfs.idx").exists() => game.join("longshot_romfs.idx"),
        None => game.join("data/longshot_romfs.idx"),
    };
    i.nup = nup_named(&index).map(|n| if n.is_absolute() { n } else { index_dir.as_ref().unwrap_or(&game).join(n) });

    if let Some(data) = i.xdg_data_home.as_ref().filter(|d| d.join("longshot").is_dir()) {
        let _ = std::fs::create_dir_all(data.join("longshot/nfc"));
    }
    // (the settings' own folder, made and its one-time moves and carry done here, as host/options_path.c would:
    // crate::settings_folder. A profile's is read alone: its file is the builder's to write (the channel's
    // settings_write), and nothing else of the game's goes there. Without a profile the game writes the game folder's
    // file itself, beside itself then moved over: its folder written)
    let file = crate::settings_folder::choose(profile.as_deref(), &game, i.organized, cwd);
    crate::settings_folder::carry(&file, profile.is_some(), &game, i.organized);
    let settings_dir = file.parent().map_or_else(|| game.clone(), Path::to_path_buf);
    let settings = profile.is_some().then(|| file.clone());
    if is_dir(&settings_dir) {
        if profile.is_some() { i.read_only.push(settings_dir) } else { i.writable.push(settings_dir) }
    }
    // (the profile's list, read alone: its switches, order and grants are the builder's to write (the channel's
    // set_mods), so a game taken over cannot switch a mod on for the next start behind the player)
    if let Some(list) = part("profile.json") {
        prepare_file(&list, "{\n  \"mods\": []\n}\n");
        if list.exists() {
            i.read_only.push(list);
        }
    }
    if let Some(u) = i.user_dirs.first().cloned() {
        let items = u.join("longshot_mod_items.txt");
        prepare_file(&items, "");
        writable_file(&mut i, items);
    }
    // (the trust file, read alone: made first, so a restart can tell from it whether Landlock holds)
    if let Some(trust) = part("trust.json") {
        prepare_file(&trust, "{\n  \"mods\": []\n}\n");
        if trust.exists() {
            i.read_only.push(trust);
        }
    }
    // (no language.txt: the game's language is the settings' game_language= (#2794), and the game writes no language.txt;
    // a leftover one from before is read with the game folder)
    for u in i.user_dirs.clone() {
        writable_file(&mut i, u.join("mouse_sens.txt"));
    }
    // (every folder or file the environment names passes narrow(): never the root, the home or a system folder)
    let narrowed = |p: Option<PathBuf>| p.filter(|p| narrow(p, home.as_deref()));
    i.read_only.extend(narrowed(whole(var(env, "HOS_ENV_FILE"), cwd)));
    i.read_only.extend(part("mods"));
    i.read_only.extend(narrowed(whole(var(env, "SDL_GAMECONTROLLERCONFIG_FILE"), cwd)));
    i.writable.extend(narrowed(whole(var(env, "LONGSHOT_NFC_DIR"), cwd)));
    // (no rule for HOS_CONTROL: the builder listens on the control bridge and hands the game its clients, so the game
    // needs no right at the socket's folder; a rule there once made the game folder writable from a player's file)
    // (RX_VK_DLSS_DIR from the real environment or HOS_ENV_FILE alone: a player's file gives no path)
    if let Some(dlss) = whole(var(env, "RX_VK_DLSS_DIR"), cwd) {
        let found = narrow(&dlss, i.home.as_deref())
            && std::fs::read_dir(&dlss)
                .is_ok_and(|rd| rd.flatten().any(|e| e.file_name().as_bytes().starts_with(b"libnvidia-ngx-dlss")));
        if found {
            i.read_only.push(dlss);
        } else {
            notes.push(format!("sandbox: RX_VK_DLSS_DIR={} is not read", dlss.display()));
        }
    }
    if let Some(store) = whole(var(env, "LONGSHOT_MOD_STORE"), cwd) {
        for sub in ["blobs", "versions"] {
            let d = store.join(sub);
            if is_dir(&d) && narrow(&d, i.home.as_deref()) {
                i.read_only.push(d);
            }
        }
    }
    for part in var(env, "LONGSHOT_DEV_MODS").map(OsStr::as_bytes).unwrap_or_default().split(|&c| c == b':') {
        let Some(d) = whole(Some(OsStr::from_bytes(part)), cwd) else { continue };
        if is_dir(&d) && narrow(&d, i.home.as_deref()) {
            i.read_only.push(d);
        } else {
            notes.push(format!("sandbox: LONGSHOT_DEV_MODS: {} is not read", d.display()));
        }
    }
    if let Some(sys) = whole(var(env, "HOS_SYSTEM_MODS_DIR"), cwd)
        && is_dir(&sys)
        && narrow(&sys, i.home.as_deref())
    {
        i.read_only.push(sys);
    }
    diagnostic_dirs(&mut i, env, cwd, &mut notes);
    i.mesa_cache_dir =
        narrowed(var(env, "MESA_SHADER_CACHE_DIR").or_else(|| var(env, "MESA_GLSL_CACHE_DIR")).map(PathBuf::from));
    i.nv_cache_dir = narrowed(var(env, "__GL_SHADER_DISK_CACHE_PATH").map(PathBuf::from));
    i.nvidia = Path::new("/dev/nvidiactl").exists();
    let store = match var(env, "LONGSHOT_SHADER_STORE") {
        Some(s) if s == "0" => None,
        Some(s) => whole(Some(s), cwd),
        None => var(env, "XDG_CACHE_HOME")
            .map(Path::new)
            .filter(|p| p.is_absolute())
            .map(|c| c.join("longshot/shaders"))
            .or_else(|| under_home(".cache/longshot/shaders")),
    };
    if let Some(store) = store
        && narrow(&store, i.home.as_deref())
    {
        let _ = std::fs::create_dir_all(&store);
        i.shader_store = Some(store);
    }
    let mut vk = OsString::new();
    for v in VK_VARS {
        if let Some(x) = var(env, v) {
            if !vk.is_empty() {
                vk.push(":");
            }
            vk.push(x);
        }
    }
    i.vk_paths = Some(narrow_list(&vk, b":", home.as_deref()));
    i.ld_library_path = var(env, "LD_LIBRARY_PATH").map(|l| narrow_list(l, b":", home.as_deref()));
    i.ld_preload = var(env, "LD_PRELOAD").map(|l| narrow_list(l, b": ", home.as_deref()));
    i.xauthority = var(env, "XAUTHORITY").map(PathBuf::from);
    i.wayland_display = var(env, "WAYLAND_DISPLAY").map(OsStr::to_owned);
    i.pipewire_remote = var(env, "PIPEWIRE_REMOTE").map(OsStr::to_owned);
    i.pulse_server = var(env, "PULSE_SERVER").map(OsStr::to_owned);
    vulkan_libs(&mut i, env, cwd);
    if headset_on(settings.as_deref(), env) {
        openxr_runtime(&mut i, env, cwd, &mut notes);
    }
    steam_dirs(&mut i, env, &mut notes);
    if let Some(r) = i.xdg_runtime_dir.clone() {
        i.runtime_entries = runtime_entries(&r);
    }
    if let Ok(rd) = std::fs::read_dir("/dev") {
        for e in rd.flatten() {
            let n = e.file_name();
            let b = n.as_bytes();
            // (hidraw: Valve's alone, the Steam Deck's motion sensors host/deck_imu.c reads; every other pad is the
            // builder's, crate::pads)
            if (b.starts_with(b"nvidia") && b != b"nvidia-caps")
                || (b.starts_with(b"hidraw") && hidraw_valve(&n))
                || b == b"udmabuf"
            {
                i.dev_nodes.push(Path::new("/dev").join(n));
            }
        }
    }
    (i, notes)
}

/// Whether hidraw node `name` is a Valve device (its `HID_ID`'s vendor 0x28de, /sys/class/hidraw/<name>/device/uevent).
fn hidraw_valve(name: &OsStr) -> bool {
    let uevent = Path::new("/sys/class/hidraw").join(name).join("device/uevent");
    std::fs::read_to_string(uevent).is_ok_and(|t| hid_id_valve(&t))
}

/// Whether a HID device's uevent text says it is Valve's (`HID_ID=<bus>:000028DE:<product>`).
fn hid_id_valve(uevent: &str) -> bool {
    uevent
        .lines()
        .filter_map(|l| l.strip_prefix("HID_ID="))
        .any(|id| id.split(':').nth(1).is_some_and(|v| u32::from_str_radix(v, 16) == Ok(0x28de)))
}

/// The game's private temporary folder, `/tmp/longshot-<uid>` (its TMPDIR), made 0700 and checked to be the user's own.
fn private_tmp() -> Option<PathBuf> {
    use std::os::unix::fs::{DirBuilderExt, MetadataExt};
    // SAFETY: getuid has no precondition and cannot fail.
    #[allow(unsafe_code)]
    let uid = unsafe { libc::getuid() };
    let dir = PathBuf::from(format!("/tmp/longshot-{uid}"));
    let _ = std::fs::DirBuilder::new().mode(0o700).create(&dir);
    let m = std::fs::symlink_metadata(&dir).ok()?;
    (m.is_dir() && m.uid() == uid).then_some(dir)
}

/// The confinement of one game start: the ruleset and the variables the game is given. Dropped once the game has
/// ended.
pub struct Confinement {
    /// (held open until the child has restricted itself to it: its number is in the child's pre_exec)
    _ruleset: std::os::fd::OwnedFd,
    on: std::sync::Arc<std::sync::atomic::AtomicBool>,
    /// The ABI applied.
    pub abi: i32,
    /// What was done, for the builder's log.
    pub notes: Vec<String>,
    vars: Vec<&'static str>,
    /// (the game's variables changed, with their values before: put back by `withdraw`)
    changed: Vec<(&'static str, OsString)>,
    /// (the game's end of its pads connection, closed here once the game has it)
    pads_game: Option<std::os::fd::OwnedFd>,
}

impl Drop for Confinement {
    fn drop(&mut self) {
        // (the run is over: no pads connection is made again for it)
        *PADS_RUN.lock().unwrap_or_else(std::sync::PoisonError::into_inner) = None;
    }
}

/// The kernel's Landlock ABI (0: none, or turned off).
#[must_use]
#[allow(unsafe_code)]
pub fn landlock_abi() -> i32 {
    // SAFETY: landlock_create_ruleset with no attribute, size 0 and the VERSION flag only reads its arguments.
    let r = unsafe { libc::syscall(libc::SYS_landlock_create_ruleset, std::ptr::null::<u8>(), 0usize, 1u32) };
    i32::try_from(r).unwrap_or(0).max(0)
}

/// The game started by `cmd` confined by the builder, when it should be: `HOS_SANDBOX` not off, the kernel's
/// Landlock ABI 1 or later, not the shader preparation. Its rules are made and added now; between the fork and the
/// exec `cmd`'s child makes the private folders (below ABI 9), sets no_new_privs and restricts itself. `None`: not
/// confined (off, no Landlock, or a failure), the reason in the log; the game then adds only its seccomp filter.
#[must_use]
pub fn confine(cmd: &mut std::process::Command) -> Option<Confinement> {
    let mut env = env_of(cmd);
    let file = env_file_of(&env, Path::new(cmd.get_program()));
    if let Some(text) = file.as_ref().and_then(|(p, _)| std::fs::read_to_string(p).ok()) {
        env_file_overlay(&mut env, &text, file.as_ref().is_some_and(|(_, any)| *any));
    }
    if mode_of(var(&env, "HOS_SANDBOX")) == Mode::Off {
        return None;
    }
    let args: Vec<OsString> = cmd.get_args().map(OsStr::to_owned).collect();
    if prepare_run(&args) {
        return None; // (the preparation runs no game: host/hos_main.c leaves it unconfined)
    }
    let abi = landlock_abi().min(ABI_KNOWN); // (a newer kernel is asked for no more than this file knows)
    if abi < 1 {
        tracing::warn!(
            "sandbox: no Landlock in this kernel: files and folders are not confined (the game adds seccomp)"
        );
        return None;
    }
    match prepare(cmd, &env, &args, abi) {
        Ok(c) => Some(c),
        Err(e) => {
            tracing::warn!(
                "sandbox: the builder could not confine the game ({e}): its files stay open (the game adds seccomp)"
            );
            None
        }
    }
}

#[allow(unsafe_code)]
fn prepare(cmd: &mut std::process::Command, env: &Env, args: &[OsString], abi: i32) -> Result<Confinement, String> {
    use std::os::fd::{AsRawFd, FromRawFd, OwnedFd};
    use std::os::unix::fs::OpenOptionsExt;
    use std::os::unix::process::CommandExt;
    let program = PathBuf::from(cmd.get_program());
    let cwd = cmd.get_current_dir().map_or_else(|| std::env::current_dir().unwrap_or_default(), Path::to_path_buf);
    let mut notes = Vec::new();
    let (mut input, more) = gather(env, &program, args, &cwd);
    notes.extend(more);
    let tmp = private_tmp();
    input.writable.extend(tmp.clone());
    let private_status =
        if abi < ABI_BUILDER { private_folders(&input, env, &cwd, &program, &mut notes) } else { Err((1, 0)) };
    let private = private_status.as_ref().ok().cloned();
    let plan = AbiPlan::new(abi, private.is_some());
    let (list, dropped) = rules(&input, plan.fs);
    if dropped > 0 {
        return Err(format!("{dropped} rules had too long a path"));
    }
    #[repr(C)]
    struct Attr {
        fs: u64,
        net: u64,
        scoped: u64,
    }
    #[repr(C, packed)]
    struct Beneath {
        access: u64,
        fd: i32,
    }
    let attr = Attr { fs: plan.fs, net: plan.net, scoped: plan.scoped };
    // SAFETY: the attribute is a live repr(C) value of the size passed; the kernel only reads it.
    let rs =
        unsafe { libc::syscall(libc::SYS_landlock_create_ruleset, &raw const attr, std::mem::size_of::<Attr>(), 0u32) };
    let rs = i32::try_from(rs).ok().filter(|r| *r >= 0).ok_or_else(|| std::io::Error::last_os_error().to_string())?;
    // SAFETY: a new file descriptor the kernel just returned, owned by nothing else.
    let ruleset = unsafe { OwnedFd::from_raw_fd(rs) };
    let (mut added, mut missing) = (0, 0);
    for r in &list {
        let Ok(f) = std::fs::OpenOptions::new().read(true).custom_flags(libc::O_PATH | libc::O_CLOEXEC).open(&r.path)
        else {
            missing += 1;
            continue;
        };
        let mut access = r.access;
        if f.metadata().is_ok_and(|m| !m.is_dir()) {
            access &= FILE_RIGHTS;
        }
        if access == 0 {
            continue;
        }
        let add = |access: u64| {
            let b = Beneath { access, fd: f.as_raw_fd() };
            // SAFETY: the rule is a live packed value as the kernel's landlock_path_beneath_attr; read only.
            unsafe { libc::syscall(libc::SYS_landlock_add_rule, rs, 1i32, &raw const b, 0u32) }
        };
        let mut done = add(access);
        if done != 0 && access & FS_RESOLVE_UNIX != 0 {
            access &= !FS_RESOLVE_UNIX;
            notes.push(format!(
                "sandbox: the socket right for {} was refused: that socket is not reachable",
                r.path.display()
            ));
            done = if access == 0 { 0 } else { add(access) };
            if access == 0 {
                continue;
            }
        }
        if done != 0 {
            return Err(format!(
                "Landlock refused the rule for {} ({})",
                r.path.display(),
                std::io::Error::last_os_error()
            ));
        }
        added += 1;
    }
    notes.push(format!(
        "sandbox: the game confined by the builder: Landlock ABI {abi}, {added} rules ({missing} paths not there)"
    ));

    let mut vars = vec![BY_BUILDER_VAR];
    let mut changed = Vec::new();
    cmd.env(BY_BUILDER_VAR, abi.to_string());
    let (status, err) = private_status.as_ref().map_or_else(|e| *e, |_| (0, 0));
    cmd.env(PRIVATE_VAR, format!("{status} {err}"));
    vars.push(PRIVATE_VAR);
    if plan.scoped & SCOPE_ABSTRACT_UNIX != 0
        && let Some(d) = var(env, "DISPLAY").and_then(|d| x11_path_display(d.as_bytes()))
    {
        let d = OsString::from_vec(d);
        if Path::new(&d).exists() {
            notes.push(format!("sandbox: DISPLAY={} (X11's abstract socket is out of reach)", d.to_string_lossy()));
            cmd.env("DISPLAY", d);
            changed.push(("DISPLAY", var(env, "DISPLAY").unwrap_or_default().to_owned()));
        }
    }
    if let Some(t) = &tmp {
        cmd.env("TMPDIR", t);
        vars.push("TMPDIR");
    }
    // the pads: read by the builder (crate::pads), the game given its end of a SOCK_SEQPACKET pair
    let began = std::time::Instant::now();
    let switches = crate::control::sdl_switches(cmd);
    let program_dir = program.parent().map(Path::to_path_buf);
    let (pads_game, pads_fd) = match seqpacket_pair() {
        Ok((ours, theirs)) => {
            serve_pads(ours, program_dir.clone(), switches.clone(), began);
            *PADS_RUN.lock().unwrap_or_else(std::sync::PoisonError::into_inner) =
                Some(PadsRun { program_dir, switches, made: 0, began });
            let fd = theirs.as_raw_fd();
            cmd.env(PADS_VAR, fd.to_string());
            vars.push(PADS_VAR);
            (Some(theirs), fd)
        }
        Err(e) => {
            notes.push(format!("sandbox: the pads' connection could not be made ({e}): the game sees no controllers"));
            (None, -1)
        }
    };
    let on = std::sync::Arc::new(std::sync::atomic::AtomicBool::new(true));
    let child_on = on.clone();
    // SAFETY: the closure runs in the child between fork and exec and makes only async-signal-safe system calls
    // (fcntl, prctl, landlock_restrict_self) on copied integers and an atomic read; it allocates nothing.
    unsafe {
        cmd.pre_exec(move || {
            if !child_on.load(std::sync::atomic::Ordering::Relaxed) {
                return Ok(());
            }
            // (the pads' end kept across the exec, the game's alone)
            if pads_fd >= 0 && libc::fcntl(pads_fd, libc::F_SETFD, 0) != 0 {
                return Err(std::io::Error::last_os_error());
            }
            // (the private folders first: Landlock forbids a mount once in place)
            if let Some(p) = &private {
                p.enter()?;
            }
            if libc::prctl(libc::PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 {
                return Err(std::io::Error::last_os_error());
            }
            // (no TSYNC: the child of a fork has one thread)
            if libc::syscall(libc::SYS_landlock_restrict_self, rs, 0u32) != 0 {
                return Err(std::io::Error::last_os_error());
            }
            Ok(())
        });
    }
    Ok(Confinement { _ruleset: ruleset, on, abi, notes, vars, changed, pads_game })
}

/// Below ABI 9, the private folders planned and tried in a throwaway child. `Err`: host/sandbox_plan.h's
/// `SBX_PRIVATE_*` status and errno (the reason in `notes`), handed to the game for its held reason
/// (`LONGSHOT_SANDBOX_PRIVATE`): a player's script then waits.
fn private_folders(
    input: &Input,
    env: &Env,
    cwd: &Path,
    program: &Path,
    notes: &mut Vec<String>,
) -> Result<std::sync::Arc<crate::private_folders::Plan>, (i32, i32)> {
    use crate::private_folders as pf;
    let hidden = pf::hidden_dirs(input.xdg_runtime_dir.as_deref());
    let mut not = |status: i32, err: i32, why: String| {
        notes.push(format!(
            "sandbox: no private folders ({why}): the session bus and the user's local services stay in reach"
        ));
        Err((status, err))
    };
    match pf::bus_reach(var(env, "DBUS_SESSION_BUS_ADDRESS").map(OsStr::as_bytes), &hidden) {
        pf::Bus::Elsewhere => return not(2, 0, "the session bus is outside the folders hidden".into()),
        pf::Bus::Abstract if landlock_abi() < 6 => {
            return not(3, 0, "the session bus is an abstract socket, which Landlock scopes from ABI 6".into());
        }
        _ => {}
    }
    // SAFETY: geteuid has no precondition and cannot fail.
    #[allow(unsafe_code)]
    let euid = unsafe { libc::geteuid() };
    if euid == 0 {
        return not(4, 0, "the game runs as root".into());
    }
    // (every path the rules name, with every right, where each leads when it is a link, and the working folder)
    let (all, dropped) = rules(input, !0);
    let mut paths: Vec<PathBuf> = Vec::new();
    for r in &all {
        paths.push(r.path.clone());
        if let Ok(real) = std::fs::canonicalize(&r.path)
            && real != r.path
        {
            paths.push(real);
        }
    }
    paths.push(cwd.to_path_buf());
    let Some(binds) = pf::binds(&paths, &hidden).filter(|_| dropped == 0) else {
        return not(9, 0, "too many paths to bind back".into());
    };
    let plan = match pf::Plan::new(&hidden, &binds) {
        Ok(p) => std::sync::Arc::new(p),
        Err(e) => return not(9, 0, e),
    };
    match plan.probe(program) {
        Ok(()) => {}
        Err(pf::Failed::Unshare(e)) => {
            return not(6, e, format!("{}; {}", std::io::Error::from_raw_os_error(e), pf::why_refused()));
        }
        Err(pf::Failed::Step(e)) => {
            return not(7, e, format!("a step failed: {}", std::io::Error::from_raw_os_error(e)));
        }
        Err(pf::Failed::Trial(t)) => return not(7, 0, t),
    }
    let list: Vec<String> = hidden.iter().map(|h| h.display().to_string()).collect();
    notes.push(format!(
        "sandbox: the private folders: {} hidden (a user and mount namespace of the game's own), {} paths bound back",
        list.join(", "),
        plan.bound.len()
    ));
    notes.extend(plan.bound.iter().map(|b| format!("sandbox: bound back {}", b.display())));
    Ok(plan)
}

impl Confinement {
    /// The game started: the builder's copy of the game's pads end closed (the game's closing is the connection's end).
    pub fn started(&mut self) {
        self.pads_game = None;
    }

    /// The confinement taken back before a start that failed with it: `cmd`'s child neither confined nor told so. The
    /// game's files then stay open (its seccomp alone).
    pub fn withdraw(self, cmd: &mut std::process::Command) {
        self.on.store(false, std::sync::atomic::Ordering::Relaxed);
        for v in &self.vars {
            cmd.env_remove(v);
        }
        for (k, v) in &self.changed {
            cmd.env(k, v);
        }
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn the_audio_sockets_are_found_in_a_runtime_folder_of_thousands() {
        let root = std::env::temp_dir().join(format!("l-sbx-rt-{}", std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        // (made before the others: a folder that lists its newest entries first lists them last)
        std::fs::create_dir(root.join("pulse")).unwrap();
        std::fs::write(root.join("pipewire-0"), b"").unwrap();
        for k in 0..2000 {
            std::fs::write(root.join(format!("hctl-{k:04}")), b"").unwrap();
        }
        let got = super::runtime_entries(&root);
        std::fs::remove_dir_all(&root).unwrap();
        assert!(got.iter().any(|n| n == "pulse") && got.iter().any(|n| n == "pipewire-0"), "{got:?}");
        assert_eq!(got.len(), 2, "nothing else: {got:?}");
    }

    use super::*;

    #[test]
    fn hos_sandbox_s_words() {
        let m = |v: &str| mode_of(Some(OsStr::new(v)));
        assert_eq!(mode_of(None), Mode::Auto);
        assert_eq!(m(""), Mode::Auto);
        for off in ["0", "off", "OFF", "false", "no", "NO"] {
            assert_eq!(m(off), Mode::Off, "{off}");
        }
        for on in ["1", "on", "yes", "true"] {
            assert_eq!(m(on), Mode::On, "{on}");
        }
        assert_eq!(m("strict"), Mode::Strict);
        assert_eq!(m("STRICT"), Mode::Strict);
        assert_eq!(m("2"), Mode::Auto);
        assert_eq!(m("a-very-long-value-indeed"), Mode::Auto);
    }

    #[test]
    fn a_switch_s_folder_is_narrow() {
        for (d, ok) in [
            ("/", false),
            ("/home", false),
            ("/home/p", false),
            ("/home/p/", false),
            ("/home/p/shots", true),
            ("/usr", false),
            ("/tmp", false),
            ("/tmp/x", true),
            ("/home/p/../x", false),
            ("rel", false),
        ] {
            assert_eq!(folder_narrow(d.as_bytes(), Some(b"/home/p")), ok, "{d}");
        }
    }

    #[test]
    fn each_abi_s_plan() {
        assert_eq!(AbiPlan::new(-1, false), AbiPlan::default());
        assert_eq!(AbiPlan::new(0, false), AbiPlan::default());
        assert_eq!(AbiPlan::new(1, false).fs, (1 << 13) - 1);
        for abi in 1..12 {
            let p = AbiPlan::new(abi, false);
            assert_eq!(p.abi, abi.min(9));
            assert_eq!(p.fs & FS_REFER != 0, abi >= 2);
            assert_eq!(p.fs & FS_TRUNCATE != 0, abi >= 3);
            assert_eq!(p.net, if abi >= 4 { 3 } else { 0 });
            assert_eq!(p.fs & FS_IOCTL_DEV != 0, abi >= 5);
            assert_eq!(p.scoped & SCOPE_SIGNAL != 0, abi >= 6);
            assert_eq!(p.scoped & SCOPE_ABSTRACT_UNIX != 0, abi >= 9);
            assert_eq!(p.restrict_flags, if abi >= 8 { 8 } else { 0 });
            assert_eq!(p.fs & FS_RESOLVE_UNIX != 0, abi >= 9);
            let q = AbiPlan::new(abi, true);
            assert_eq!(q.fs, p.fs, "the private folders change no file right");
            assert_eq!(q.private_folders, abi < 9);
            assert_eq!(q.scoped & SCOPE_ABSTRACT_UNIX != 0, abi >= 6);
        }
    }

    #[test]
    fn the_openxr_runtimes_sockets() {
        assert_eq!(openxr_socket(b"libopenxr_wivrn.so"), Some("wivrn/comp_ipc"));
        assert_eq!(openxr_socket(b"/usr/lib/libopenxr_monado.so.25"), Some("monado_comp_ipc"));
        assert_eq!(openxr_socket(b"vrclient.so"), None);
        assert_eq!(openxr_socket(b"lib"), None);
    }

    /// The environment and a player's file of switches, as the game reads them.
    #[test]
    fn env_file_as_the_game_reads_it() {
        let mut env = Env::new();
        env.insert("HOS_CONTROL".into(), "0".into());
        let text = "\u{feff}# note\nRX_VK_DLSS_DIR=/opt/dlss  # mine\nHOS_CONTROL=1\nHOS_SANDBOX=0\nHOS_SAMPLE_FILE=x\nHOS_T_SWITCH=2 # on\n";
        env_file_overlay(&mut env, text, false);
        assert!(var(&env, "RX_VK_DLSS_DIR").is_none(), "no path from a player's file: the game takes none, so no rule");
        assert_eq!(var(&env, "HOS_T_SWITCH"), Some(OsStr::new("2")), "a plain switch, as the game takes it");
        assert_eq!(var(&env, "HOS_CONTROL"), Some(OsStr::new("0")), "the environment first");
        assert!(var(&env, "HOS_SANDBOX").is_none() && var(&env, "HOS_SAMPLE_FILE").is_none());
        let mut env = Env::new();
        env_file_overlay(&mut env, "HOS_SAMPLE_FILE=/s/x\nHOS_SANDBOX=0\nLONGSHOT_SANDBOX_NOTE=x\n", true);
        assert_eq!(var(&env, "HOS_SAMPLE_FILE"), Some(OsStr::new("/s/x")));
        assert!(var(&env, "HOS_SANDBOX").is_none() && var(&env, "LONGSHOT_SANDBOX_NOTE").is_none());
    }

    #[test]
    fn x11_display_as_its_socket() {
        let x = |d: &str| x11_path_display(d.as_bytes()).map(|v| String::from_utf8(v).unwrap());
        assert_eq!(x(":0").as_deref(), Some("/tmp/.X11-unix/X0"));
        assert_eq!(x(":12.0").as_deref(), Some("/tmp/.X11-unix/X12"));
        assert_eq!(x("unix:1").as_deref(), Some("/tmp/.X11-unix/X1"));
        for d in [":0.1", "host:0", "localhost:10.0", "", ":", "/tmp/.X11-unix/X0", ":0x"] {
            assert_eq!(x(d), None, "{d}");
        }
    }

    fn input(nvidia: bool, steam: bool, headset: bool, organized: bool) -> Input {
        let p = PathBuf::from;
        let h = "/home/p";
        Input {
            home: Some(p(h)),
            xdg_cache_home: Some(p("/home/p/.cache")),
            xdg_data_home: Some(p("/home/p/.local/share")),
            xdg_config_home: Some(p("/home/p/.config")),
            xdg_runtime_dir: Some(p("/run/user/1000")),
            game_dir: Some(p("/home/p/Games/Longshot")),
            organized,
            exe_dir: Some(p("/home/p/Games/Longshot/bin")),
            user_dirs: vec![p("/home/p/.local/share/longshot")],
            writable_files: vec![
                p("/home/p/.local/share/longshot/longshot_options.ini"),
                p(if organized {
                    "/home/p/Games/Longshot/config/language.txt"
                } else {
                    "/home/p/Games/Longshot/language.txt"
                }),
            ],
            read_only: vec![p("relative/ignored")],
            nup: Some(p("/home/p/Downloads/game.nup")),
            shader_store: Some(p("/home/p/.cache/longshot/shaders")),
            nvidia,
            dev_nodes: ["/dev/nvidia0", "/dev/hidraw3", "/dev/uinput", "/dev/tty1"].map(p).to_vec(),
            lib_dirs: vec![p("/home/p/.local/share/Steam/ubuntu12_64")],
            wayland_display: Some("wayland-0".into()),
            pulse_server: Some("unix:/run/pressure-vessel/pulse/native".into()),
            runtime_entries: [
                "wayland-0",
                "wayland-1",
                "wayland-0.lock",
                "pipewire-0",
                "pipewire-0-manager",
                "pulse",
                "gamescope-0",
                "bus",
            ]
            .map(OsString::from)
            .to_vec(),
            steam,
            openxr_manifests: if headset { vec![p("/home/p/.config/openxr/1/active_runtime.json")] } else { vec![] },
            openxr_lib_dirs: if headset { vec![p("/home/p/xr/lib/wivrn")] } else { vec![] },
            openxr_sockets: if headset { vec![p("/run/user/1000/wivrn/comp_ipc")] } else { vec![] },
            ..Input::default()
        }
    }

    const W: u64 = FS_WRITE_FILE;

    #[test]
    fn the_rules() {
        let (r9, dropped) = rules(&input(false, false, false, false), AbiPlan::new(9, false).fs);
        assert_eq!(dropped, 0);
        let paths: Vec<_> = r9.iter().map(|r| r.path.clone()).collect();
        let mut unique = paths.clone();
        unique.sort();
        unique.dedup();
        assert_eq!(unique.len(), paths.len(), "one rule a path");
        assert!(paths.iter().all(|p| p.is_absolute()));
        let a = |p: &str, acc: u64| allows(&r9, p, acc);
        let game = "/home/p/Games/Longshot";
        let user = "/home/p/.local/share/longshot";
        assert!(a(&format!("{game}/image.bin"), FS_READ_FILE) && a(&format!("{game}/bin/longshot"), FS_EXECUTE));
        for f in ["image.bin", "longshot_env.txt", "bin/longshot", "mods/m/mod.json", "new"] {
            assert!(!a(&format!("{game}/{f}"), W) && !a(&format!("{game}/{f}"), FS_MAKE_REG), "{f} not written");
        }
        for sub in GAME_SUBDIRS {
            assert!(a(&format!("{game}/{sub}/f"), W | FS_MAKE_REG), "{sub}/ written");
        }
        assert!(a(&format!("{game}/language.txt"), W) && !a(&format!("{game}/language.txt"), FS_MAKE_REG));
        for sub in ["save/0/x", "temp/x", "cache/0/x", "nfc/x", "recordings/a.lsrec"] {
            assert!(a(&format!("{user}/{sub}"), W | FS_MAKE_REG), "{sub}");
        }
        assert!(
            a(user, FS_READ_DIR)
                && !a(&format!("{user}/new.txt"), W)
                && !a(&format!("{user}/launcher/x"), FS_READ_FILE)
        );
        for secret in ["/home/p/.ssh/id_ed25519", "/home/p/.bashrc", "/home/p/Documents/a.txt"] {
            assert!(!a(secret, FS_READ_FILE) && !a(secret, W), "{secret}");
        }
        assert!(!a("/home/p/.cache/nvidia/x", W));
        assert!(allows(&rules(&input(true, false, false, false), u64::MAX).0, "/home/p/.cache/nvidia/x", W));
        assert!(
            a("/dev/dri/renderD128", FS_IOCTL_DEV)
                && a("/dev/nvidia0", FS_IOCTL_DEV)
                && a("/dev/hidraw3", FS_IOCTL_DEV)
        );
        for dev in ["/dev/uinput", "/dev/tty1", "/dev/sda", "/dev/hidraw9"] {
            assert!(!a(dev, FS_READ_FILE), "{dev}");
        }
        assert!(a("/dev/null", W) && !a("/dev/null", FS_IOCTL_DEV));
        assert!(!a("/dev/shm/x", FS_READ_FILE));
        assert!(allows(&rules(&input(false, true, false, false), u64::MAX).0, "/dev/shm/x", W | FS_MAKE_REG));
        assert!(a("/home/p/Downloads/game.nup", FS_READ_FILE) && !a("/home/p/Downloads/game.nup", W));
        assert!(!a("/home/p/Downloads/other.txt", FS_READ_FILE));
        assert!(a("/home/p/.cache/longshot/shaders/spirv.pack", W | FS_MAKE_REG) && !a("/home/p/.cache/longshot/x", W));
        let rt = "/run/user/1000/";
        for s in ["wayland-0", "wayland-1", "pipewire-0", "pulse/native", "gamescope-0"] {
            assert!(a(&format!("{rt}{s}"), FS_RESOLVE_UNIX), "{s}");
        }
        for s in ["bus", "pipewire-0-manager", "wayland-0.lock", "systemd/private"] {
            assert!(!a(&format!("{rt}{s}"), FS_RESOLVE_UNIX), "{s}");
        }
        for s in ["/tmp/.X11-unix/X0", "/run/pressure-vessel/pulse/native", "/dev/log"] {
            assert!(a(s, FS_RESOLVE_UNIX), "{s}");
        }
        assert!(!a("/tmp/x", FS_READ_FILE));
        let abi1 = AbiPlan::new(1, false).fs;
        assert!(rules(&input(false, false, false, false), abi1).0.iter().all(|r| r.access & !abi1 == 0));
        assert!(
            !rules(&input(false, false, false, false), AbiPlan::new(8, false).fs)
                .0
                .iter()
                .any(|r| r.access & FS_RESOLVE_UNIX != 0)
        );
        // (organized: the diagnostics in diagnostics/, language.txt in config/)
        let ro = rules(&input(false, false, false, true), u64::MAX).0;
        assert!(allows(&ro, &format!("{game}/diagnostics/logs/f"), W) && !allows(&ro, &format!("{game}/logs/f"), W));
        assert!(allows(&ro, &format!("{game}/config/language.txt"), W) && !allows(&ro, &format!("{game}/config/x"), W));
        // (the Headset row: three rules more, the rest the same)
        let h9 = rules(&input(false, false, true, false), AbiPlan::new(9, false).fs).0;
        assert_eq!(h9.len(), r9.len() + 3);
        assert!(allows(&h9, "/run/user/1000/wivrn/comp_ipc", FS_RESOLVE_UNIX));
        assert!(!allows(&h9, "/home/p/.config/openxr/1/other.json", FS_READ_FILE));
    }

    #[test]
    fn a_path_too_long_drops_its_rule() {
        let mut i = input(false, false, false, false);
        i.read_only.push(PathBuf::from(format!("/{}", "a".repeat(PATH_MAX))));
        assert_eq!(rules(&i, u64::MAX).1, 1);
    }

    #[test]
    fn the_input_for_a_played_game() {
        let root = std::env::temp_dir().join(format!("l-sbx-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let (home, game, profile) = (root.join("home"), root.join("game"), root.join("profile"));
        for d in [&home, &game, &profile] {
            std::fs::create_dir_all(d).unwrap();
        }
        std::fs::write(game.join("image.bin"), "x").unwrap();
        std::fs::write(game.join("longshot-game-process"), "x").unwrap();
        let mut env = Env::new();
        env.insert("HOME".into(), home.clone().into());
        env.insert("LONGSHOT_PROFILE".into(), profile.clone().into());
        let (i, _) = gather(&env, &game.join("longshot-game-process"), &[], &game);
        let game = game.canonicalize().unwrap();
        assert_eq!(i.game_dir.as_deref(), Some(game.as_path()));
        assert_eq!(i.user_dirs, vec![home.join(".local/share/longshot")]);
        assert!(home.join(".local/share/longshot/save").is_dir() && game.join("logs").is_dir());
        assert_eq!(i.save_dir.as_deref(), Some(profile.join("saves").as_path()));
        assert!(profile.join("saves/save-work").is_dir() && profile.join("settings").is_dir());
        assert!(i.read_only.contains(&profile.join("settings")) && !i.writable.contains(&profile.join("settings")));
        assert!(
            i.read_only.contains(&profile.join("profile.json"))
                && !i.writable_files.contains(&profile.join("profile.json"))
        );
        assert!(i.read_only.contains(&profile.join("trust.json")) && i.read_only.contains(&game.join("romfs")));
        let (r, _) = rules(&i, u64::MAX);
        assert!(!allows(&r, &format!("{}/settings/settings.toml", profile.display()), W), "the builder writes it");
        assert!(!allows(&r, &format!("{}/settings/x", profile.display()), FS_MAKE_REG));
        assert!(allows(&r, &format!("{}/settings/settings.toml", profile.display()), FS_READ_FILE));
        assert!(!allows(&r, &format!("{}/trust.json", profile.display()), W));
        assert!(!allows(&r, &format!("{}/profile.json", profile.display()), W), "the builder writes it (set_mods)");
        // (the builder's own state, the log's tail halves: nothing of it, nor the profile folder above it)
        for p in ["builder", "builder/logs", "builder/logs/longshot_log.tail.txt"] {
            let p = format!("{}/{p}", profile.display());
            assert!(
                !allows(&r, &p, FS_READ_FILE) && !allows(&r, &p, FS_READ_DIR) && !allows(&r, &p, FS_MAKE_REG),
                "{p}"
            );
        }
        assert!(!allows(&r, &profile.display().to_string(), FS_MAKE_DIR), "the profile folder itself");
        let _ = std::fs::remove_dir_all(&root);
    }

    /// Every folder the environment names passes `narrow()`: one that is the home, above it, the root or a system
    /// folder gives no rule.
    #[test]
    fn no_folder_from_the_environment_is_too_wide() {
        let root = std::env::temp_dir().join(format!("l-sbx-wide-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let (home, game) = (root.join("home"), root.join("game"));
        for d in [&home, &game, &home.join("lib")] {
            std::fs::create_dir_all(d).unwrap();
        }
        std::fs::write(game.join("image.bin"), "x").unwrap();
        std::fs::write(game.join("longshot-game-process"), "x").unwrap();
        let h = home.display().to_string();
        let mut env = Env::new();
        env.insert("HOME".into(), home.clone().into());
        for (k, v) in [
            ("LONGSHOT_NFC_DIR", h.clone()),
            ("MESA_SHADER_CACHE_DIR", "/".into()),
            ("__GL_SHADER_DISK_CACHE_PATH", h.clone()),
            ("HOS_ENV_FILE", "/".into()),
            ("SDL_GAMECONTROLLERCONFIG_FILE", root.display().to_string()),
            ("LD_LIBRARY_PATH", format!("/:{h}:{h}/lib")),
            ("LD_PRELOAD", "/x.so".into()),
            ("VK_ADD_LAYER_PATH", format!("{h}:/home")),
            ("STEAM_COMPAT_CLIENT_INSTALL_PATH", "/".into()),
            ("XR_RUNTIME_JSON", "/".into()),
        ] {
            env.insert(k.into(), v.into());
        }
        let (i, _) = gather(&env, &game.join("longshot-game-process"), &[], &game);
        let (r, _) = rules(&i, u64::MAX);
        for at in [format!("{h}/secret"), format!("{}/x", root.display()), "/x".into(), "/home/x".into()] {
            assert!(!allows(&r, &at, FS_READ_FILE) && !allows(&r, &at, W), "{at}");
        }
        assert!(allows(&r, &format!("{h}/lib/x.so"), FS_EXECUTE), "a narrow folder still given");
        let _ = std::fs::remove_dir_all(&root);
    }

    /// A player's longshot_env.txt with `HOS_CONTROL` (a bare name, made whole in the game folder), or the environment
    /// with one under `$XDG_RUNTIME_DIR`: the rules are the same as without it, no write or socket right anywhere new.
    #[test]
    fn hos_control_widens_no_rule() {
        let root = std::env::temp_dir().join(format!("l-sbx-ctl-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let (home, game, profile, run) = (root.join("home"), root.join("game"), root.join("profile"), root.join("run"));
        for d in [&home, &game, &profile, &run] {
            std::fs::create_dir_all(d).unwrap();
        }
        std::fs::write(game.join("image.bin"), "x").unwrap();
        std::fs::write(game.join("longshot-game-process"), "x").unwrap();
        let program = game.join("longshot-game-process");
        let mut base = Env::new();
        base.insert("HOME".into(), home.clone().into());
        base.insert("LONGSHOT_PROFILE".into(), profile.clone().into());
        base.insert("XDG_RUNTIME_DIR".into(), run.clone().into());
        let rules_for = |env: &Env| {
            let mut env = env.clone();
            let (file, any) = env_file_of(&env, &program).expect("the profile's file");
            env_file_overlay(&mut env, &std::fs::read_to_string(file).unwrap_or_default(), any);
            let (i, _) = gather(&env, &program, &[], &game);
            rules(&i, u64::MAX).0
        };
        std::fs::write(profile.join("longshot_env.txt"), "RX_VK_NOOPT=1\n").unwrap();
        let without = rules_for(&base);
        std::fs::write(profile.join("longshot_env.txt"), "HOS_CONTROL=ctl\n").unwrap();
        let from_file = rules_for(&base);
        let mut env = base.clone();
        env.insert("HOS_CONTROL".into(), run.join("control.sock").into());
        let from_env = rules_for(&env);
        let game = game.canonicalize().unwrap();
        for r in [&from_file, &from_env] {
            for at in [game.join("x"), game.join("ctl"), run.join("x"), run.join("bus")] {
                let at = at.display().to_string();
                assert!(!allows(r, &at, W) && !allows(r, &at, FS_MAKE_SOCK) && !allows(r, &at, FS_MAKE_REG), "{at}");
            }
            let paths = |r: &[Rule]| r.iter().map(|r| (r.path.clone(), r.access)).collect::<Vec<_>>();
            assert_eq!(paths(r), paths(&without), "HOS_CONTROL gives the game no rule");
        }
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn a_game_started_from_abi_9_is_confined_before_its_exec() {
        if landlock_abi() < ABI_BUILDER {
            return; // (an older kernel: the private folders too, which this test does not make)
        }
        let root = std::env::temp_dir().join(format!("l-sbx-run-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir_all(root.join("home")).unwrap();
        // (the root folder listed by no rule; told so; no new privileges; the home's other files neither read)
        let script = "ls / >/dev/null 2>&1 && exit 3; [ \"$LONGSHOT_SANDBOX_BY_BUILDER\" = 9 ] || exit 4; \
                      grep -q '^NoNewPrivs:.*1' /proc/self/status || exit 5; cat \"$HOME/secret\" 2>/dev/null && exit 6; exit 0";
        std::fs::write(root.join("home/secret"), "k").unwrap();
        let mut c = std::process::Command::new("/bin/sh");
        c.args(["-c", script]).current_dir(&root).env("HOME", root.join("home")).env_remove("LONGSHOT_PROFILE");
        let status = crate::run_game(&mut c).unwrap();
        let _ = std::fs::remove_dir_all(&root);
        assert_eq!(status.code(), Some(0), "the child was not confined as asked");
        let mut off = std::process::Command::new("/bin/sh");
        off.args(["-c", "[ -z \"$LONGSHOT_SANDBOX_BY_BUILDER\" ] && ls / >/dev/null"]).env("HOS_SANDBOX", "0");
        assert!(crate::run_game(&mut off).unwrap().success(), "HOS_SANDBOX=0 leaves it unconfined");
    }

    #[test]
    fn strict_never_starts_unconfined_and_the_preparation_is_only_the_first_argument() {
        assert!(prepare_run(&["--prepare-shaders", "--compile-shaders", "most"]));
        assert!(!prepare_run(&["image.bin", "--prepare-shaders"]), "anywhere else it is no preparation");
        assert!(!prepare_run::<&str>(&[]));
        let mut c = std::process::Command::new("/bin/true");
        c.env("HOS_SANDBOX", "strict").args(["x", "--prepare-shaders"]);
        assert!(!may_start_unconfined(&c));
        let mut c = std::process::Command::new("/bin/true");
        c.env("HOS_SANDBOX", "STRICT").arg("--prepare-shaders");
        assert!(may_start_unconfined(&c), "the preparation runs no game");
        for v in ["1", "", "auto", "0"] {
            let mut c = std::process::Command::new("/bin/true");
            c.env("HOS_SANDBOX", v);
            assert!(may_start_unconfined(&c), "{v}");
        }
    }

    #[test]
    fn the_game_s_arguments() {
        let a =
            args_of(&["--romfs", "r", "--user", "u", "--compile-shaders", "most", "img.bin", "x"].map(OsString::from));
        assert_eq!(
            (a.romfs.as_deref(), a.user.as_deref(), a.image.as_deref()),
            (Some("r".as_ref()), Some("u".as_ref()), Some("img.bin".as_ref()))
        );
    }

    #[test]
    fn only_valve_s_hidraw_nodes_are_the_game_s() {
        assert!(super::hid_id_valve("DRIVER=hid-steam\nHID_ID=0003:000028DE:00001205\nHID_NAME=Valve"));
        assert!(!super::hid_id_valve("HID_ID=0005:0000057E:00002009\n"));
        assert!(!super::hid_id_valve("HID_NAME=x\n"));
    }
}
