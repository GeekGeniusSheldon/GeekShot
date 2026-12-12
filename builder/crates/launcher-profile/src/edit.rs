//! The profile's edit lock: held for the moment of a change to `profile.json` or `trust.json` (the mods' list, a name,
//! the copy, the licences), so the builder serving a playing game's channel, the launcher and `mod` commands never
//! write the file over each other. Not the playing lock (`.longshot.lock`, held while the game runs): a profile that
//! plays can be edited.
//!
//! It is an operating-system advisory lock on the lock file (`std::fs::File::try_lock`, as build-core's locks are):
//! one holder at a time, freed when the holder drops the guard or its process ends however it ends, so a crashed edit
//! never leaves a file that keeps the next one out. [`edit_lock`] waits up to [`WAIT`] for a held lock, then
//! [`LockError::Busy`].

use std::fs::{File, OpenOptions, TryLockError};
use std::path::Path;
use std::time::{Duration, Instant};

/// The lock's file in a profile folder.
pub const EDIT_LOCK: &str = ".longshot-edit.lock";

/// How long [`edit_lock`] waits for another edit to finish.
pub const WAIT: Duration = Duration::from_secs(2);

/// Why the lock was not taken.
#[derive(Debug)]
pub enum LockError {
    /// Another edit held it for the whole wait.
    Busy,
    /// The folder or the lock's file could not be used.
    Io(std::io::Error),
}

impl std::fmt::Display for LockError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            LockError::Busy => f.write_str("another change to the profile is going on"),
            LockError::Io(e) => write!(f, "the profile's edit lock could not be made: {e}"),
        }
    }
}

impl std::error::Error for LockError {}

/// The profile's edit lock, held until this is dropped (the operating system frees it then, or when the process ends).
#[derive(Debug)]
pub struct EditGuard {
    file: File,
}

/// The profile `profile`'s edit lock for the moment of a change to it, waiting up to [`WAIT`]: every edit of a
/// profile's `profile.json` or `trust.json` (the builder's, the launcher's, a mod tool's) takes it first, and lets it
/// go (drop) when done.
///
/// # Errors
/// [`LockError::Busy`] when another edit held it for the whole wait, [`LockError::Io`] when the file can't be made.
pub fn edit_lock(profile: &Path) -> Result<EditGuard, LockError> {
    EditGuard::take(profile, WAIT)
}

impl EditGuard {
    /// The profile `profile`'s edit lock, waiting up to `wait` for another edit to finish (the folder made when
    /// missing).
    ///
    /// # Errors
    /// [`LockError::Busy`] when it stayed held, [`LockError::Io`] when the file can't be made.
    pub fn take(profile: &Path, wait: Duration) -> Result<EditGuard, LockError> {
        std::fs::create_dir_all(profile).map_err(LockError::Io)?;
        Self::wait(Self::open(&profile.join(EDIT_LOCK))?, wait)
    }

    /// Lock an existing directory without recreating a removed profile.
    ///
    /// # Errors
    /// As [`Self::take`], also [`LockError::Io`] if the directory or lock was replaced while waiting.
    pub fn take_existing(profile: &Path, wait: Duration) -> Result<EditGuard, LockError> {
        let path = profile.join(EDIT_LOCK);
        Self::acquire(&path, Self::open(&path)?, wait)
    }

    fn open(path: &Path) -> Result<File, LockError> {
        OpenOptions::new().create(true).truncate(false).read(true).write(true).open(path).map_err(LockError::Io)
    }

    fn acquire(path: &Path, file: File, wait: Duration) -> Result<EditGuard, LockError> {
        let guard = Self::wait(file, wait)?;
        // Removal holds this same lock across the rename. A waiter can win the old lock
        // after a new pack has already taken the folder name, complete with its own lock.
        if !same_lock(&guard.file, path).map_err(LockError::Io)? {
            return Err(LockError::Io(std::io::Error::other("the profile changed while waiting for its edit lock")));
        }
        Ok(guard)
    }

    fn wait(file: File, wait: Duration) -> Result<EditGuard, LockError> {
        let deadline = Instant::now() + wait;
        loop {
            match file.try_lock() {
                Ok(()) => return Ok(EditGuard { file }),
                Err(TryLockError::WouldBlock) => {
                    if Instant::now() >= deadline {
                        return Err(LockError::Busy);
                    }
                    std::thread::sleep(Duration::from_millis(10));
                }
                Err(TryLockError::Error(e)) => return Err(LockError::Io(e)),
            }
        }
    }
}

#[cfg(unix)]
fn same_lock(file: &File, path: &Path) -> std::io::Result<bool> {
    use std::os::unix::fs::MetadataExt;
    let held = file.metadata()?;
    let current = std::fs::metadata(path)?;
    Ok(held.dev() == current.dev() && held.ino() == current.ino())
}

#[cfg(windows)]
#[allow(unsafe_code)]
fn same_lock(file: &File, path: &Path) -> std::io::Result<bool> {
    use std::os::windows::io::{AsRawHandle, RawHandle};

    // FILE_ID_INFO, as in build-core's file_id. Keep the full 128-bit id for ReFS.
    #[repr(C)]
    #[derive(Default, PartialEq)]
    struct FileId {
        volume: u64,
        id: [u8; 16],
    }
    fn identity(file: &File) -> std::io::Result<FileId> {
        const FILE_ID_INFO: i32 = 18;
        #[link(name = "kernel32")]
        unsafe extern "system" {
            fn GetFileInformationByHandleEx(file: RawHandle, class: i32, info: *mut FileId, size: u32) -> i32;
        }
        let mut info = FileId::default();
        // SAFETY: file owns a live handle and info is writable FILE_ID_INFO storage of the given size.
        let ok = unsafe {
            GetFileInformationByHandleEx(file.as_raw_handle(), FILE_ID_INFO, &mut info, size_of::<FileId>() as u32)
        };
        if ok == 0 {
            return Err(std::io::Error::last_os_error());
        }
        Ok(info)
    }
    Ok(identity(file)? == identity(&File::open(path)?)?)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    fn scratch(name: &str) -> PathBuf {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../target");
        let d = root.join("test-scratch").join(format!("edit-lock-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    #[test]
    fn one_edit_at_a_time_and_the_lock_frees_when_dropped() {
        let d = scratch("one");
        let first = EditGuard::take(&d, Duration::ZERO).unwrap();
        // (a second taker, a separate hold on the same lock file, is kept out while the first holds it)
        assert!(matches!(EditGuard::take(&d, Duration::from_millis(30)), Err(LockError::Busy)));
        drop(first);
        // (freed when the first is dropped: the next taker gets it, and the lock file is left in place)
        drop(EditGuard::take(&d, Duration::ZERO).unwrap());
        assert!(d.join(EDIT_LOCK).exists());
        // (a profile not there yet: made)
        drop(EditGuard::take(&d.join("new"), Duration::ZERO).unwrap());
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn a_taker_opening_an_empty_lock_file_shares_the_same_lock() {
        let d = scratch("publishing");
        // Pause the first taker after opening the new, empty file and before locking it.
        let first =
            OpenOptions::new().create(true).truncate(false).read(true).write(true).open(d.join(EDIT_LOCK)).unwrap();
        assert_eq!(first.metadata().unwrap().len(), 0);
        let second = EditGuard::take(&d, Duration::ZERO).unwrap();
        assert!(matches!(first.try_lock(), Err(TryLockError::WouldBlock)));
        drop(second);
        first.try_lock().expect("the first taker can lock the same file after the second releases it");
        assert!(matches!(EditGuard::take(&d, Duration::ZERO), Err(LockError::Busy)));
        drop(first);
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn a_waiter_on_a_removed_pack_cannot_edit_its_replacement() {
        let root = scratch("reinstall");
        let dir = root.join("modpacks/local.practice");
        let removing = EditGuard::take(&dir, Duration::ZERO).unwrap();
        // Pause the editor after it opened the old lock, before its first successful try_lock.
        let path = dir.join(EDIT_LOCK);
        let waiting = OpenOptions::new().read(true).write(true).open(&path).unwrap();
        assert!(matches!(waiting.try_lock(), Err(TryLockError::WouldBlock)));
        // (Windows moves no folder with a file open in it, whatever its sharing: there a pack's removal takes the held
        // lock's name away first, both handles staying open, then moves the folder)
        #[cfg(windows)]
        std::fs::remove_file(&path).unwrap();
        std::fs::rename(&dir, root.join("removed")).unwrap();
        drop(removing);
        let replacement = EditGuard::take(&dir, Duration::ZERO).unwrap();
        for name in ["modpack.json", "profile.json"] {
            std::fs::write(dir.join(name), b"{}").unwrap();
        }
        let stale = EditGuard::acquire(&path, waiting, Duration::ZERO);
        assert!(matches!(stale, Err(LockError::Io(_))), "acquired the removed pack's lock: {stale:?}");
        drop(replacement);
        EditGuard::take_existing(&dir, Duration::ZERO).expect("the replacement has a working lock");
        std::fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn a_waiting_taker_gets_it_the_moment_the_holder_lets_go() {
        // (the lock is the operating system's, not this process's: a taker in another thread blocks on the real lock
        // and takes it as soon as the first drops, with no stale-file reasoning in between)
        let d = scratch("wait");
        let held = EditGuard::take(&d, Duration::ZERO).unwrap();
        let dir = d.clone();
        let taker = std::thread::spawn(move || EditGuard::take(&dir, Duration::from_secs(5)).map(|_| ()));
        std::thread::sleep(Duration::from_millis(100));
        drop(held);
        assert!(taker.join().unwrap().is_ok(), "the waiting taker got the lock once the holder let go");
        std::fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn a_lock_file_left_by_a_dead_holder_does_not_keep_the_next_one_out() {
        // (a run that ended without dropping the guard, a crash or a kill, leaves the lock file but holds no lock on
        // it: the operating system freed it. The next edit takes it at once -- no "is it stale?" wait, which is where
        // the old by-hand reasoning had its races)
        let d = scratch("leftover");
        std::fs::write(d.join(EDIT_LOCK), b"a leftover from before").unwrap();
        EditGuard::take(&d, Duration::ZERO).expect("a lock file with no live holder is free");
        std::fs::remove_dir_all(&d).unwrap();
    }
}
