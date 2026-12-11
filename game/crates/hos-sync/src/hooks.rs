//! What a wait asks of the host (host/hos.h): the virtual cores, the scheduling trace, the thread's spin, and the log
//! line of a mutex wait that does not end; and what a lookup asks of it: a mutex's number stored in its guest word,
//! and the host's own object of an address ended when one is made here. The crate's own tests run with stand-ins.

/// `HOS_CHAIN`'s kinds (host/hos.h `HOS_CHAIN_*`).
#[derive(Clone, Copy)]
pub(crate) enum Chain {
    /// A wait that blocks begins.
    Wait = 1,
    /// It ends.
    Woke = 2,
    /// A signal that can end one.
    Signal = 3,
}

#[cfg(not(test))]
unsafe extern "C" {
    /// The calling thread's spin before a wait sleeps, in nanoseconds (host/hos_thread.c).
    fn hos_spin_ns() -> i64;
    /// A lock of the guest mutex `key` has waited 10 s: the log line naming the waiter and the holder `owner`
    /// (host/nn_os_sync_native_hle.h). `owner` is any number: the host names it only when it is one of its live
    /// threads' (hos_thread_name_live), and reads nothing through it until then.
    fn hos_sync_native_stuck(key: u64, owner: u64, waiters: u32);
    /// The mutex's number `id` stored in its guest word `word` and the word's page marked written
    /// (host/nn_os_sync_native_hle.h). `word` is the pointer the host gave the lookup for this call.
    fn hos_sync_native_store_word(word: *mut u32, id: u32);
    /// An object was made here at the guest address `key`: host/nn_os_sync.c's own object there, a queue, a timer, a
    /// multi-wait or a holder the game left without a Finalize, is ended (it takes that file's table lock).
    fn hos_sync_native_drop_c(key: u64);
}

/// The calling guest thread gives its virtual core up for a sleep: `true` when it held one.
pub(crate) fn vcore_away() -> bool {
    host_sys::sched::vcore_away()
}

/// It takes one back (this may wait).
pub(crate) fn vcore_back() {
    host_sys::sched::vcore_back();
}

/// An event of the scheduling trace, with the guest caller `lr` (0: the calling context's); one load unless
/// `HOS_CHAIN` records.
pub(crate) fn chain(kind: Chain, key: u64, lr: u64) {
    #[cfg(not(test))]
    {
        use core::sync::atomic::Ordering::Relaxed;
        // SAFETY: the host's int flag, read atomically.
        if unsafe { host_sys::ffi::hos_chain_on.load(Relaxed) } != 0 {
            // SAFETY: a value call.
            unsafe { host_sys::ffi::hos_chain_note(kind as i32, key, lr) };
        }
    }
    #[cfg(test)]
    let _ = (kind, key, lr);
}

/// The calling thread's spin before a wait sleeps, in nanoseconds; 0 or less: none.
pub(crate) fn spin_ns() -> i64 {
    #[cfg(not(test))]
    {
        // SAFETY: a call on the calling thread's own state.
        unsafe { hos_spin_ns() }
    }
    #[cfg(test)]
    {
        20_000
    }
}

/// A lock of the mutex `key` has waited 10 s for `owner`: the thread a lock gave as itself ([`crate::ffi`]), which
/// may have ended since with the mutex still its own. The host looks it up among its live threads before it names it.
pub(crate) fn stuck(key: u64, owner: u64, waiters: u32) {
    #[cfg(not(test))]
    // SAFETY: value arguments; the host takes `owner` as a number to look up, not as an address to read (the
    // declaration above).
    unsafe {
        hos_sync_native_stuck(key, owner, waiters);
    }
    #[cfg(test)]
    let _ = (key, owner, waiters);
}

/// A mutex's number goes in its guest word: the host stores it and marks the page written (`HOS_WRITTEN`), now, the
/// mutex not yet waited for, so a capture of the page taken during that wait has the store and the mark. The word is
/// guest memory, which the host's other threads may copy as bytes meanwhile (the GPU mirror's capture): nothing here
/// reads or writes through `word`, and no reference to it is made. It goes back to the host as it came.
pub(crate) fn store_word(word: *mut u32, id: u32) {
    #[cfg(not(test))]
    // SAFETY: `word` is the pointer the host gave this call for its own store (`ffi::hos_sync_mutex_lock`'s
    // contract); it is not read here.
    unsafe {
        hos_sync_native_store_word(word, id);
    }
    #[cfg(test)]
    testing::store_word(word, id);
}

/// An object was made at `key`, by its Initialize or on first use: the host ends its own object of that address
/// (host/nn_os_sync.c keeps the queues, the timers and the multi-wait: an address is one object's, as in its one
/// table). Called with the table's lock let go: the host takes its own.
pub(crate) fn made(key: u64) {
    #[cfg(not(test))]
    // SAFETY: a value call.
    unsafe {
        hos_sync_native_drop_c(key);
    }
    #[cfg(test)]
    let _ = key;
}

#[cfg(test)]
pub(crate) mod testing {
    /// Every word marked so far, by its address.
    static MARKS: std::sync::Mutex<Vec<usize>> = std::sync::Mutex::new(Vec::new());

    /// The host's store, stood in for: the tests' guest words are `AtomicU32`s of their own, alive for the call
    /// (tests.rs, `lock_word`).
    pub(super) fn store_word(word: *mut u32, id: u32) {
        // SAFETY: `word` came from a test's `AtomicU32::as_ptr`, and that atomic outlives the call.
        unsafe { &*word.cast::<std::sync::atomic::AtomicU32>() }.store(id, std::sync::atomic::Ordering::Relaxed);
        MARKS.lock().unwrap_or_else(|e| e.into_inner()).push(word as usize);
    }

    /// A word a test has just made: the marks of an earlier word that had its address (the allocator's reuse, or a
    /// stack's) are not its own.
    pub(crate) fn fresh(word: &std::sync::atomic::AtomicU32) {
        let at = word.as_ptr() as usize;
        MARKS.lock().unwrap_or_else(|e| e.into_inner()).retain(|w| *w != at);
    }

    /// How many times `word` was marked written.
    pub(crate) fn marks(word: &std::sync::atomic::AtomicU32) -> usize {
        let at = word.as_ptr() as usize;
        MARKS.lock().unwrap_or_else(|e| e.into_inner()).iter().filter(|w| **w == at).count()
    }
}
