use core::sync::atomic::AtomicU32;

/// Whether this system has the wait (an old Windows may not: then [`wait_on`] and [`wake_all`] do nothing).
#[must_use]
pub fn available() -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call.
        unsafe { crate::ffi::hos_wait_bound() != 0 }
    }
    #[cfg(feature = "fake")]
    {
        true
    }
}

/// Waits while `word` holds `expected`, until a [`wake_all`] on it or `ms` milliseconds (it may also return early).
pub fn wait_on(word: &AtomicU32, expected: u32, ms: u32) {
    #[cfg(not(feature = "fake"))]
    // SAFETY: word is a live atomic for the call; the host only reads it (and waits on its address).
    unsafe {
        crate::ffi::hos_wait_on(word.as_ptr(), expected, ms);
    }
    #[cfg(feature = "fake")]
    let _ = (word, expected, ms);
}

/// Locks the guest nn::os mutex at `mutex` as the game's LockMutex does: recursive for the calling thread, waiting
/// while another thread holds it. `lr` the guest return address of the code that asks, for the host's
/// `HOS_MUTEX_WATCH` lines. `true` when the lock's first attempt found the mutex owned by another thread (it waited).
///
/// # Safety
///
/// The calling thread is a guest thread of the game (the host keys the owner and the virtual core by it), and `mutex`
/// is the guest address of an nn::os `MutexType` the game initialised and has not finalised: the host looks its
/// object up by that address and keeps a word of it (`HOS_MUTEX_GUEST_ID`), which on any other memory would be
/// written over.
pub unsafe fn guest_mutex_lock(mutex: u64, lr: u64) -> bool {
    #[cfg(not(feature = "fake"))]
    // SAFETY: the caller's contract: a guest thread, a live guest mutex.
    unsafe {
        crate::ffi::hos_guest_mutex_lock(mutex, lr) != 0
    }
    #[cfg(feature = "fake")]
    {
        let _ = lr;
        crate::fake::guest_mutex_locked(mutex)
    }
}

/// Unlocks the guest nn::os mutex at `mutex`, as the game's UnlockMutex does; `lr` as for [`guest_mutex_lock`].
///
/// # Safety
///
/// As for [`guest_mutex_lock`], and the calling thread holds the mutex (a [`guest_mutex_lock`] of it not yet
/// unlocked).
pub unsafe fn guest_mutex_unlock(mutex: u64, lr: u64) {
    #[cfg(not(feature = "fake"))]
    // SAFETY: the caller's contract: a guest thread that holds this live guest mutex.
    unsafe {
        crate::ffi::hos_guest_mutex_unlock(mutex, lr);
    }
    #[cfg(feature = "fake")]
    {
        let _ = lr;
        crate::fake::guest_mutex_unlocked(mutex);
    }
}

/// Wakes every [`wait_on`] on `word`.
pub fn wake_all(word: &AtomicU32) {
    #[cfg(not(feature = "fake"))]
    // SAFETY: the address of a live atomic; the host does not write it.
    unsafe {
        crate::ffi::hos_wake_all(word.as_ptr());
    }
    #[cfg(feature = "fake")]
    let _ = word;
}
