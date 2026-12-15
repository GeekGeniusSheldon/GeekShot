//! What Save my pipeline list asks of the desktop: its name, its time, its Downloads folder, and (in a run no builder
//! serves) a folder shown and a link opened.

use std::path::PathBuf;

/// The local date and time.
pub(super) struct LocalTime {
    pub year: u16,
    pub month: u16,
    pub day: u16,
    pub hour: u16,
    pub minute: u16,
    pub second: u16,
}

/// The Downloads folder named in `user-dirs.dirs`' text (`XDG_DOWNLOAD_DIR="$HOME/Downloads"`), with `$HOME` as
/// `home`; `None` when it names none, or only the home folder.
#[cfg_attr(windows, allow(dead_code, reason = "Linux's; tested on both"))]
pub(super) fn xdg_download_dir(text: &str, home: &str) -> Option<String> {
    for line in text.lines() {
        if !line.trim_start_matches([' ', '\t']).starts_with("XDG_DOWNLOAD_DIR") {
            continue;
        }
        let (Some(q0), Some(q1)) = (line.find('"'), line.rfind('"')) else { continue };
        if q1 <= q0 {
            continue;
        }
        let mut d = line[q0 + 1..q1].to_owned();
        if let Some(rest) = d.strip_prefix("$HOME") {
            d = format!("{home}{rest}");
        }
        while d.len() > 1 && d.ends_with('/') {
            d.pop();
        }
        return (d.starts_with('/') && d != home).then_some(d);
    }
    None
}

#[cfg(not(windows))]
mod os {
    use super::*;
    use std::ffi::CStr;
    use std::os::unix::process::CommandExt as _;
    use std::path::Path;
    use std::process::{Command, Stdio};

    pub(crate) fn local_time() -> LocalTime {
        // SAFETY: time with null; localtime_r fills the zeroed tm it is given.
        let t = unsafe {
            let now = libc::time(std::ptr::null_mut());
            let mut t: libc::tm = std::mem::zeroed();
            libc::localtime_r(&raw const now, &raw mut t);
            t
        };
        let n = |v: i32| u16::try_from(v).unwrap_or(0);
        LocalTime {
            year: n(t.tm_year + 1900),
            month: n(t.tm_mon + 1),
            day: n(t.tm_mday),
            hour: n(t.tm_hour),
            minute: n(t.tm_min),
            second: n(t.tm_sec),
        }
    }

    pub(crate) fn os_text() -> String {
        let release = ["/etc/os-release", "/usr/lib/os-release"].iter().find_map(|p| std::fs::read_to_string(p).ok());
        let pretty = release
            .as_deref()
            .and_then(|t| t.lines().filter_map(|l| l.strip_prefix("PRETTY_NAME=")).next_back())
            .map(|v| v.trim().trim_matches('"').to_owned())
            .unwrap_or_default();
        // SAFETY: uname fills the zeroed utsname; its fields are NUL-terminated.
        let (system, kernel) = unsafe {
            let mut u: libc::utsname = std::mem::zeroed();
            libc::uname(&raw mut u);
            let text = |f: &[libc::c_char]| CStr::from_ptr(f.as_ptr()).to_string_lossy().into_owned();
            (text(&u.sysname), text(&u.release))
        };
        let pretty = if pretty.is_empty() { String::new() } else { format!("{pretty}, ") };
        format!("{system} ({pretty}kernel {kernel})")
    }

    /// The Downloads folder, else the home folder, else the game folder; the words for one that is not Downloads (the
    /// home folder's own name is the user's).
    pub(crate) fn downloads() -> (PathBuf, Option<&'static str>) {
        if let Some(home) = std::env::var("HOME").ok().filter(|h| !h.is_empty()) {
            let conf = std::env::var("XDG_CONFIG_HOME").ok().filter(|c| !c.is_empty());
            let conf = conf.unwrap_or_else(|| format!("{home}/.config"));
            let text = std::fs::read_to_string(format!("{conf}/user-dirs.dirs")).unwrap_or_default();
            if let Some(d) = xdg_download_dir(&text, &home).map(PathBuf::from).filter(|d| d.is_dir()) {
                return (d, None);
            }
            let d = Path::new(&home).join("Downloads");
            if d.is_dir() {
                return (d, None);
            }
            if Path::new(&home).is_dir() {
                return (PathBuf::from(home), Some("your home folder"));
            }
        }
        let game = host_sys::paths::dir(host_sys::paths::Dir::Game).unwrap_or_else(|| PathBuf::from("."));
        (game, Some("the game folder"))
    }

    /// `xdg-open` of `what`, not waited for (a run no builder serves alone: the sandbox's game starts no program).
    fn spawn(what: &std::ffi::OsStr) {
        // (macOS: `open`, its own opener)
        let mut c = Command::new(if cfg!(target_os = "macos") { "open" } else { "xdg-open" });
        c.arg(what).stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null());
        // SAFETY: one system call between fork and exec: a browser or file manager keeps none of the game's files.
        unsafe {
            c.pre_exec(|| {
                #[cfg(not(target_os = "macos"))]
                libc::syscall(libc::SYS_close_range, 3u32, u32::MAX, libc::CLOSE_RANGE_CLOEXEC);
                // (macOS: no close_range; each descriptor past the standard three set close-on-exec)
                #[cfg(target_os = "macos")]
                for fd in 3..libc::getdtablesize() {
                    libc::fcntl(fd, libc::F_SETFD, libc::FD_CLOEXEC);
                }
                Ok(())
            });
        }
        if let Ok(mut child) = c.spawn() {
            // (reaped whenever it ends)
            let _ = std::thread::Builder::new().spawn(move || child.wait());
        }
    }

    pub(crate) fn show_file(file: &Path) {
        if let Some(dir) = file.parent() {
            spawn(dir.as_os_str());
        }
    }

    pub(crate) fn open(link: &str) {
        spawn(link.as_ref());
    }
}

// (functions of shell32 and ole32, Windows' own: a run no builder serves, and the Downloads folder)
#[cfg(windows)]
mod os {
    use super::*;
    use std::ffi::{OsStr, OsString, c_void};
    use std::os::windows::ffi::{OsStrExt as _, OsStringExt as _};
    use std::path::Path;

    #[repr(C)]
    struct Guid(u32, u16, u16, [u8; 8]);
    /// `FOLDERID_Downloads`
    static DOWNLOADS: Guid = Guid(0x374D_E290, 0x123F, 0x4565, [0x91, 0x64, 0x39, 0xC4, 0x92, 0x5E, 0x46, 0x7B]);

    #[repr(C)]
    struct SystemTime {
        year: u16,
        month: u16,
        weekday: u16,
        day: u16,
        hour: u16,
        minute: u16,
        second: u16,
        milliseconds: u16,
    }

    #[repr(C)]
    struct OsVersion {
        size: u32,
        major: u32,
        minor: u32,
        build: u32,
        platform: u32,
        service_pack: [u16; 128],
        sp_major: u16,
        sp_minor: u16,
        suite: u16,
        product_type: u8,
        reserved: u8,
    }

    #[link(name = "kernel32", kind = "raw-dylib")]
    unsafe extern "system" {
        fn GetLocalTime(time: *mut SystemTime);
    }
    #[link(name = "ntdll", kind = "raw-dylib")]
    unsafe extern "system" {
        fn RtlGetVersion(version: *mut OsVersion) -> i32;
    }
    #[link(name = "shell32", kind = "raw-dylib")]
    unsafe extern "system" {
        fn SHGetKnownFolderPath(id: *const Guid, flags: u32, token: *mut c_void, path: *mut *mut u16) -> i32;
        fn ShellExecuteW(
            window: *mut c_void,
            operation: *const u16,
            file: *const u16,
            parameters: *const u16,
            directory: *const u16,
            show: i32,
        ) -> *mut c_void;
    }
    #[link(name = "ole32", kind = "raw-dylib")]
    unsafe extern "system" {
        fn CoInitializeEx(reserved: *mut c_void, flags: u32) -> i32;
        fn CoUninitialize();
        fn CoTaskMemFree(memory: *mut c_void);
    }

    fn wide(s: &OsStr) -> Vec<u16> {
        s.encode_wide().chain([0]).collect()
    }

    pub(crate) fn local_time() -> LocalTime {
        // SAFETY: GetLocalTime fills the zeroed structure.
        let t = unsafe {
            let mut t: SystemTime = std::mem::zeroed();
            GetLocalTime(&raw mut t);
            t
        };
        LocalTime { year: t.year, month: t.month, day: t.day, hour: t.hour, minute: t.minute, second: t.second }
    }

    pub(crate) fn os_text() -> String {
        // SAFETY: RtlGetVersion fills the structure whose size it is told.
        let v = unsafe {
            let mut v: OsVersion = std::mem::zeroed();
            v.size = u32::try_from(size_of::<OsVersion>()).unwrap_or(0);
            if RtlGetVersion(&raw mut v) != 0 {
                return "Windows".to_owned();
            }
            v
        };
        // (Windows 11 is still 10.0, from build 22000; a server says so instead: VER_NT_WORKSTATION is 1)
        let name = if v.product_type != 1 {
            "Windows Server"
        } else if v.major == 10 && v.build >= 22000 {
            "Windows 11"
        } else if v.major == 10 {
            "Windows 10"
        } else {
            "Windows"
        };
        format!("{name} ({}.{}.{})", v.major, v.minor, v.build)
    }

    pub(crate) fn downloads() -> (PathBuf, Option<&'static str>) {
        let mut p = std::ptr::null_mut();
        // SAFETY: the known folder's path, a NUL-terminated string freed with CoTaskMemFree (also when it failed).
        let found = unsafe {
            let ok = SHGetKnownFolderPath(&raw const DOWNLOADS, 0, std::ptr::null_mut(), &raw mut p) >= 0;
            let found = (ok && !p.is_null()).then(|| {
                let n = (0..).take_while(|&i| *p.add(i) != 0).count();
                PathBuf::from(OsString::from_wide(std::slice::from_raw_parts(p, n)))
            });
            CoTaskMemFree(p.cast());
            found
        };
        if let Some(d) = found.filter(|d| d.is_dir()) {
            return (d, None);
        }
        if let Some(home) = std::env::var_os("USERPROFILE").map(PathBuf::from).filter(|h| h.is_dir()) {
            return (home, Some("your home folder"));
        }
        let game = host_sys::paths::dir(host_sys::paths::Dir::Game).unwrap_or_else(|| PathBuf::from("."));
        (game, Some("the game folder"))
    }

    /// `ShellExecuteW` "open" of `file`, with COM on this thread as it wants (apartment-threaded, no OLE1 DDE).
    fn execute(file: &OsStr, parameters: Option<&OsStr>) {
        let (verb, file) = (wide("open".as_ref()), wide(file));
        let parameters = parameters.map(wide);
        // SAFETY: NUL-terminated strings that live for the call; CoUninitialize only after a CoInitializeEx that held.
        unsafe {
            let com = CoInitializeEx(std::ptr::null_mut(), 0x2 | 0x4) >= 0;
            let parameters = parameters.as_ref().map_or(std::ptr::null(), |p| p.as_ptr());
            ShellExecuteW(std::ptr::null_mut(), verb.as_ptr(), file.as_ptr(), parameters, std::ptr::null(), 1);
            if com {
                CoUninitialize();
            }
        }
    }

    /// The folder, the file chosen in it.
    pub(crate) fn show_file(file: &Path) {
        // (%WINDIR%\explorer.exe, not whichever explorer.exe the search path finds first; /select takes back slashes)
        let explorer = std::env::var_os("WINDIR")
            .map_or_else(|| PathBuf::from("explorer.exe"), |w| Path::new(&w).join("explorer.exe"));
        let file = file.to_string_lossy().replace('/', "\\");
        execute(explorer.as_os_str(), Some(format!("/select,\"{file}\"").as_ref()));
    }

    pub(crate) fn open(link: &str) {
        execute(link.as_ref(), None);
    }
}

pub(super) use os::{downloads, local_time, open, os_text, show_file};
