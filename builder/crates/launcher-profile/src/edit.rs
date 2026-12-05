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
    _file: File,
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
        let path = profile.join(EDIT_LOCK);
        let file = OpenOptions::new()
            .create(true)
            .truncate(false)
            .read(true)
            .write(true)
            .open(&path)
            .map_err(LockError::Io)?;
        let deadline = Instant::now() + wait;
        loop {
            match file.try_lock() {
                Ok(()) => return Ok(EditGuard { _file: file }),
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
        let first = OpenOptions::new()
            .create(true)
            .truncate(false)
            .read(true)
            .write(true)
            .open(d.join(EDIT_LOCK))
            .unwrap();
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
