use std::path::Path;

/// The most folders watched one by one by default (Linux), past which the mods folder is walked instead.
pub const MAX_DIRS: i32 = 8192;

/// One notice.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Notice {
    /// Something under the mods folder changed: its path under it, `/` between names (`""`: the folder itself).
    Root(String),
    /// The list file changed (made, written, moved over, deleted).
    List,
    /// Notices were lost: everything is to be looked at again, once.
    Overflow,
}

/// What a watch has (`ModWatchStats`).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct Stats {
    /// The mods folder is watched by notices (else it is walked).
    pub root_notify: bool,
    /// The list's folder is.
    pub list_notify: bool,
    /// Folders the system watches for us.
    pub dirs: i32,
    /// Times notices were lost.
    pub overflows: i32,
    /// Notices read.
    pub notices: i64,
    /// Returns from the system's wait.
    pub wakeups: i64,
    /// The memory the watch holds.
    pub bytes: usize,
}

/// An open watch of the mods folder and the list. [`ModWatch::wait`] and [`ModWatch::stats`] are one thread's at a
/// time (a lock keeps them so); [`ModWatch::wake`] is any thread's. Closed when dropped.
pub struct ModWatch {
    #[cfg(not(feature = "fake"))]
    raw: core::ptr::NonNull<crate::ffi::ModWatch>,
    #[cfg(not(feature = "fake"))]
    waiting: std::sync::Mutex<()>,
}

// SAFETY: the host's watch is made for one waiting thread and wakes from any: `mod_watch_wait` and
// `mod_watch_stats` are called under `waiting` (one thread at a time), `mod_watch_wake` writes an eventfd or sets
// an event, which any thread may do, and `mod_watch_close` runs once, at the drop, when no other reference is left.
#[cfg(not(feature = "fake"))]
unsafe impl Send for ModWatch {}
// SAFETY: as for Send.
#[cfg(not(feature = "fake"))]
unsafe impl Sync for ModWatch {}

#[cfg(not(feature = "fake"))]
fn c_path(p: &Path) -> std::ffi::CString {
    crate::c_string(&p.to_string_lossy())
}

#[cfg(not(feature = "fake"))]
unsafe extern "C" fn told(user: *mut core::ffi::c_void, what: core::ffi::c_int, rel: *const core::ffi::c_char) {
    // SAFETY: `user` is the `&mut &mut dyn FnMut` that `wait` passed, alive and not otherwise borrowed for the
    // whole wait, which is the only time the host calls this.
    let f = unsafe { &mut *user.cast::<&mut dyn FnMut(Notice)>() };
    let n = match what {
        crate::ffi::MOD_WATCH_LIST => Notice::List,
        crate::ffi::MOD_WATCH_OVERFLOW => Notice::Overflow,
        _ => Notice::Root(crate::host_str(rel).unwrap_or_default()),
    };
    f(n);
}

impl ModWatch {
    /// Watches `root` (the mods folder) and `list` (`profile.json`), each by the system's notices where it can be
    /// (else [`Stats`] says so, and the caller walks it): `None` only when out of memory, or in the stand-in host.
    /// `max_dirs`: the most folders watched one by one ([`MAX_DIRS`]); `force_poll`: no notices at all.
    #[must_use]
    pub fn open(root: &Path, list: Option<&Path>, max_dirs: i32, force_poll: bool) -> Option<ModWatch> {
        #[cfg(not(feature = "fake"))]
        {
            let root = c_path(root);
            let list = list.map(c_path);
            // SAFETY: NUL-terminated strings, copied by the host before it returns.
            let raw = unsafe {
                crate::ffi::mod_watch_open(
                    root.as_ptr(),
                    list.as_ref().map_or(core::ptr::null(), |l| l.as_ptr()),
                    max_dirs,
                    i32::from(force_poll),
                )
            };
            core::ptr::NonNull::new(raw).map(|raw| ModWatch { raw, waiting: std::sync::Mutex::new(()) })
        }
        #[cfg(feature = "fake")]
        {
            let _ = (root, list, max_dirs, force_poll);
            None
        }
    }

    /// Waits up to `timeout_ms` (-1: until a notice or a [`ModWatch::wake`]) and hands each notice to `f`, on this
    /// thread: how many were handed (0: the time ran out, or a wake).
    pub fn wait(&self, timeout_ms: i32, f: &mut dyn FnMut(Notice)) -> i32 {
        #[cfg(not(feature = "fake"))]
        {
            let _one = self.waiting.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
            let mut f = f;
            // SAFETY: the watch is open (closed only at the drop); `user` points at `f`, which outlives the call,
            // and `told` is the only reader of it, on this thread, during the call.
            unsafe { crate::ffi::mod_watch_wait(self.raw.as_ptr(), timeout_ms, told, (&raw mut f).cast()) }
        }
        #[cfg(feature = "fake")]
        {
            let _ = (timeout_ms, f);
            0
        }
    }

    /// The wait that runs (or the next) returns at once. Any thread.
    pub fn wake(&self) {
        #[cfg(not(feature = "fake"))]
        // SAFETY: the watch is open; a wake is any thread's.
        unsafe {
            crate::ffi::mod_watch_wake(self.raw.as_ptr());
        }
    }

    /// What the watch has now. Waits for a wait that runs on another thread: the waiting thread's, between its
    /// waits.
    #[must_use]
    pub fn stats(&self) -> Stats {
        #[cfg(not(feature = "fake"))]
        {
            let _one = self.waiting.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
            let mut raw = crate::ffi::ModWatchStats::default();
            // SAFETY: the watch is open; raw is a local the host writes whole.
            unsafe { crate::ffi::mod_watch_stats(self.raw.as_ptr(), &raw mut raw) };
            Stats {
                root_notify: raw.root_notify != 0,
                list_notify: raw.list_notify != 0,
                dirs: raw.dirs,
                overflows: raw.overflows,
                notices: raw.notices,
                wakeups: raw.wakeups,
                bytes: raw.bytes,
            }
        }
        #[cfg(feature = "fake")]
        {
            Stats::default()
        }
    }
}

#[cfg(not(feature = "fake"))]
impl Drop for ModWatch {
    fn drop(&mut self) {
        // SAFETY: the last reference: no wait runs (it would hold a borrow), and the host frees it once.
        unsafe { crate::ffi::mod_watch_close(self.raw.as_ptr()) };
    }
}

/// A folder's files as one number (each file's path under it, size and time of writing): not `.` names or
/// `node_modules`, and with `entry_top`, not `src` or `test` at the top unless it is `entry_top` (a script mod's:
/// the game loads what is built). At most `limit` files, 12 folders deep, never through a link. 0 in the stand-in.
#[must_use]
pub fn hash(dir: &Path, entry_top: Option<&str>, limit: usize) -> u64 {
    #[cfg(not(feature = "fake"))]
    {
        let dir = c_path(dir);
        let top = entry_top.map(crate::c_string);
        let limit = i32::try_from(limit).unwrap_or(i32::MAX);
        // SAFETY: NUL-terminated strings, read during the call only.
        unsafe {
            crate::ffi::mod_watch_hash(dir.as_ptr(), top.as_ref().map_or(core::ptr::null(), |t| t.as_ptr()), limit)
        }
    }
    #[cfg(feature = "fake")]
    {
        let _ = (dir, entry_top, limit);
        0
    }
}

/// A file's size and time of writing as one number, 0 when it is not there (and in the stand-in).
#[must_use]
pub fn file_sig(path: &Path) -> u64 {
    #[cfg(not(feature = "fake"))]
    {
        let path = c_path(path);
        // SAFETY: a NUL-terminated string, read during the call only.
        unsafe { crate::ffi::mod_watch_file_sig(path.as_ptr()) }
    }
    #[cfg(feature = "fake")]
    {
        let _ = path;
        0
    }
}
