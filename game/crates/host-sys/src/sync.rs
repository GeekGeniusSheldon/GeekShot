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
