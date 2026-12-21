use std::path::Path;

/// A host file read and decoded whole (a `.zs` file of a mod's layer, with the game's dictionaries), at most
/// `limit` bytes decoded; `None` when it is missing, larger, or not zstd.
#[must_use]
pub fn zs_read(path: &Path, limit: usize) -> Option<Vec<u8>> {
    let p = crate::c_string(&path.to_string_lossy());
    let mut n = 0usize;
    // SAFETY: a NUL-terminated path and a local; the host returns null or a malloc'd buffer of n bytes.
    let data = unsafe { crate::host::hos_zs_read(p.as_ptr(), &mut n, limit) };
    if data.is_null() {
        return None;
    }
    // SAFETY: data holds n bytes the host allocated; copied, then freed with the host's free.
    let out = unsafe { core::slice::from_raw_parts(data, n) }.to_vec();
    // SAFETY: data came from the host's allocator and is not used again.
    unsafe { crate::mem::free_host(data.cast()) };
    Some(out)
}

/// The size a host `.zs` file decodes to, as its frame says (4 times its bytes when the frame does not say, its
/// bytes when it is no frame); 0 when there is no such file.
#[must_use]
pub fn zs_content_size(path: &Path) -> u64 {
    let p = crate::c_string(&path.to_string_lossy());
    // SAFETY: a NUL-terminated path; the host reads the file's head.
    unsafe { crate::host::hos_zs_content_size(p.as_ptr()) }
}

/// `data` written as a zstd frame (raw blocks, which the game's decoder reads without its dictionaries) whole or
/// not at all: `true` when written.
#[must_use]
pub fn zs_write(path: &Path, data: &[u8]) -> bool {
    // (a path that is not Unicode is not written: a lossy one would be another file)
    let Some(text) = path.to_str() else { return false };
    let p = crate::c_string(text);
    // SAFETY: a NUL-terminated path and a slice that outlives the call.
    unsafe { crate::host::hos_zs_write(p.as_ptr(), data.as_ptr(), data.len()) != 0 }
}

/// Inspect the active game save folder while other save changes wait.
pub fn with_save_root<T>(inspect: impl FnOnce(&Path) -> T) -> Option<T> {
    struct Held;
    impl Drop for Held {
        fn drop(&mut self) {
            // SAFETY: pairs with the successful lookup on this thread.
            unsafe { crate::host::hos_fs_save_end() };
        }
    }
    let mut buf = vec![0 as core::ffi::c_char; 4096];
    // SAFETY: buf is writable for its length.
    if unsafe { crate::host::hos_fs_game_save_root(buf.as_mut_ptr(), buf.len()) } == 0 {
        return None;
    }
    let _held = Held;
    // SAFETY: the host wrote a NUL-terminated path into buf.
    let root = unsafe { core::ffi::CStr::from_ptr(buf.as_ptr()) }.to_string_lossy().replace('\\', "/");
    Some(inspect(Path::new(&root)))
}

/// Generation of the active writable save mount. Zero means no mount has been identified.
#[must_use]
pub fn save_mount() -> u64 {
    // SAFETY: This reads the active generation without borrowing a host pointer.
    unsafe { crate::host::hos_fs_save_mount() }
}

/// The active save's user ID, also available during the final storage flush.
#[must_use]
pub fn save_user() -> Option<String> {
    let mut uid = [0 as core::ffi::c_char; 33];
    // SAFETY: The buffer holds the 32 ASCII digits and their NUL terminator.
    if unsafe { crate::host::hos_fs_save_user(uid.as_mut_ptr(), uid.len()) } == 0 {
        return None;
    }
    crate::host_str(uid.as_ptr())
}

/// The game's saves by number, one for each `progress.sav` opened for writing.
/// The power menu (#4036) uses the slot fields to reject a write to a different destination.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SaveProgress {
    /// The latest opened.
    pub begun: u64,
    /// The physical slot of the latest writer, or -1 when unknown.
    pub begun_slot: i32,
    /// A progress file is still open for writing or its close is being processed.
    pub writing: bool,
    /// Highest write number committed with its caption, or 0 before the first publication.
    pub done: u64,
    /// The physical slot of `done`, or -1 when unknown.
    pub done_slot: i32,
    /// When `done` was published on [`crate::time::now_ns`]'s clock. An older write may commit later.
    pub done_ns: i64,
}

impl Default for SaveProgress {
    fn default() -> Self {
        Self { begun: 0, begun_slot: -1, writing: false, done: 0, done_slot: -1, done_ns: 0 }
    }
}

/// The game's saves so far.
#[must_use]
pub fn save_progress() -> SaveProgress {
    let mut p = SaveProgress::default();
    // SAFETY: Each output points to a writable field for the duration of the call.
    p.writing = unsafe {
        crate::host::hos_fs_save_progress(
            &mut p.begun,
            &mut p.begun_slot,
            &mut p.done,
            &mut p.done_slot,
            &mut p.done_ns,
        )
    } != 0;
    p
}

/// The part of a host path under the RomFS folder the game is served from (to read with [`crate::romfs`]),
/// `None` when it is not in it.
#[must_use]
pub fn romfs_rel(path: &str) -> Option<String> {
    let p = crate::c_string(path);
    // SAFETY: a NUL-terminated path; the host returns null or a pointer into it, copied before p is dropped.
    crate::host_str(unsafe { crate::host::hos_fs_romfs_rel(p.as_ptr()) })
}

/// The host path the game's path (`content:/Tex/...`) is read from, with the mods', the overlay's and the mounted
/// game files' precedence; `None` for a mount the host does not know.
#[must_use]
pub fn resolve_read(guest: &str) -> Option<String> {
    let g = crate::c_string(guest);
    // (nn_fs.c's HOS_FS_PATH)
    let mut out = [0 as core::ffi::c_char; 1024];
    // SAFETY: a NUL-terminated path and a buffer of out.len() bytes.
    if unsafe { crate::host::hos_fs_resolve_read(g.as_ptr(), out.as_mut_ptr(), out.len()) } == 0 {
        return None;
    }
    // SAFETY: the host wrote a NUL-terminated path into out (zeroed, so it ends anyway).
    Some(unsafe { core::ffi::CStr::from_ptr(out.as_ptr()) }.to_string_lossy().into_owned())
}

/// The file written whole and moved over the old one, so a crash never leaves half of it: `true` when written.
#[must_use]
pub fn atomic_write(path: &Path, data: &[u8]) -> bool {
    let p = crate::c_string(&path.to_string_lossy());
    // SAFETY: a NUL-terminated path and a slice that outlives the call.
    unsafe { crate::host::hos_write_whole(p.as_ptr(), data.as_ptr().cast(), data.len()) != 0 }
}

/// What the builder made of a change of the trust file ([`trust_set`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TrustSet {
    /// Kept.
    Kept,
    /// Refused or failed (the builder keeps only a narrowing, a grant taken back), or the profile has no copy of the mod.
    Not,
    /// Not made: the builder finds another copy of the mod in the profile than the one named (the mod was replaced
    /// since), and left the file as it is.
    Replaced,
}

/// A change of the trust file (`trust.json`) asked of the builder, for a confined game that cannot write it, in the
/// entry of the mod's copy `from` (its `"from"`, the one the loader found): what came of it, `None` no builder (the
/// game writes the file itself). The builder binds it to the copy it finds itself, and makes it only when that is
/// `from`. Waits for the answer about 5 s from when the request is sent (`builder_link`'s `TRUST_CALL_WAIT`): a reply
/// already queued when the wait wakes is taken, even one queued just past the 5 s.
#[must_use]
pub fn trust_set(id: &str, key: &str, value: &str, from: &str) -> Option<TrustSet> {
    let (i, k, v, f) = (crate::c_string(id), crate::c_string(key), crate::c_string(value), crate::c_string(from));
    // SAFETY: four NUL-terminated strings that outlive the call.
    match unsafe { crate::host::hos_trust_set(i.as_ptr(), k.as_ptr(), v.as_ptr(), f.as_ptr()) } {
        r if r < 0 => None,
        1 => Some(TrustSet::Kept),
        2 => Some(TrustSet::Replaced),
        _ => Some(TrustSet::Not),
    }
}
