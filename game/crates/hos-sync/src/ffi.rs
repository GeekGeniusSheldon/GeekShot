//! What host/nn_os_sync.c calls (host/nn_os_sync_native.h declares these): one function a nn::os call, each given the
//! guest address of the object and, where the kind has an owner, the calling thread (its `HosThread`'s address).
//! The host has run its virtual cores' checkpoint before each, and tells its multi-wait of a change after.
//!
//! # The calling thread (`me`)
//!
//! A function that takes `me` is `unsafe`, with one rule: `me` is the host's name for the calling thread, the address
//! of its `HosThread`, or 0 for a thread that has none: one name a thread, for as long as the thread lives. A mutex or
//! a reader/writer lock keeps it as its owner and tells its owner by it (two threads under one name hold a lock
//! together), and a mutex's owner goes back to the host as a thread, in the log line of a lock that has waited 10 s
//! (`hos_sync_native_stuck`). The host names it there only when it is one of its live threads' (host/hos_thread.c,
//! hos_thread_name_live): nothing is read through a number that is not, here or there. (The crate's tests are their
//! own host: their names are small numbers, and their stand-in for that line reads none.)
//!
//! # A mutex's guest word (`word`, `hint`)
//!
//! A mutex's number is kept in its guest `MutexType`, guest memory: the host reads it and writes it, with the atomic
//! accesses host/nn_os_sync.c's obj_by_word makes, and this crate never does. Other host threads copy guest pages as
//! plain bytes while the game runs (the GPU mirror's capture of a page marked written), which a Rust atomic made over
//! those bytes would not allow. LockMutex and UnlockMutex are given `hint`, the number the host read in the word just
//! before the call, and `word`, the word's address or null, which is only ever handed back to the host with the
//! number to store (`hos_sync_native_store_word`).

use crate::prim;
use crate::table::{self, Kind};

/// The host's switches for the run ([`crate::NO_HANDOFF`] ...), before the first object is made.
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_configure(flags: u32) {
    crate::configure(flags);
}

/// InitializeMutex, InitializeConditionVariable, InitializeReaderWriterLock: `key`'s object as new, of `kind`
/// (host/nn_os_sync.c's `K_MUTEX`, `K_COND`, `K_RWLOCK`).
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_init(key: u64, kind: u32) {
    if let Some(kind) = Kind::of(kind) {
        table::fresh(key, kind);
    }
}

/// Every Finalize: `key`'s object dead.
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_drop(key: u64) {
    table::kill(key);
}

/// LockMutex: recursive for `me`; 1 when the first attempt found the mutex owned by another thread. `word`: the
/// mutex's guest word, or null; `hint`: the number the host read in it (anything with a null `word`); `mode`:
/// `HOS_MUTEX_GUEST_ID`'s, 1 (the lookup cache before `hint`) or 2 (`hint` first). The host is asked to store the
/// mutex's number in the word where `hint` is not it (`hos_sync_native_store_word`), at once, before any wait. `lr` is
/// the guest caller, for the scheduling trace.
///
/// # Safety
/// `word` is null, or a pointer the host's `hos_sync_native_store_word` may be given back during the call (the
/// [module](self)'s word: it is not read or written here). `me` is the calling thread's (the [module](self)'s rule).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_sync_mutex_lock(key: u64, word: *mut u32, hint: u32, mode: i32, me: u64, lr: u64) -> i32 {
    let m = table::mutex(key, word, hint, mode == 1);
    i32::from(prim::mutex_lock(m, me, lr))
}

/// UnlockMutex; `word`, `hint` and `mode` as [`hos_sync_mutex_lock`]'s.
///
/// # Safety
/// `word` is null, or a pointer the host's `hos_sync_native_store_word` may be given back during the call (the
/// [module](self)'s word: it is not read or written here). `me` is the calling thread's (the [module](self)'s rule).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_sync_mutex_unlock(key: u64, word: *mut u32, hint: u32, mode: i32, me: u64) {
    let m = table::mutex(key, word, hint, mode == 1);
    prim::mutex_unlock(m, me);
}

/// TryLockMutex: 1 when `me` has it.
///
/// # Safety
/// `me` is the calling thread's (the [module](self)'s rule).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_sync_mutex_try_lock(key: u64, me: u64) -> i32 {
    i32::from(prim::mutex_try_lock(table::obj(key, Kind::Mutex), me))
}

/// IsMutexLockedByCurrentThread.
///
/// # Safety
/// `me` is the calling thread's (the [module](self)'s rule).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_sync_mutex_held(key: u64, me: u64) -> i32 {
    i32::from(prim::mutex_held(table::obj(key, Kind::Mutex), me))
}

/// SignalConditionVariable.
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_cv_signal(key: u64) {
    prim::cv_signal(table::obj(key, Kind::Cond));
}

/// BroadcastConditionVariable.
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_cv_broadcast(key: u64) {
    prim::cv_broadcast(table::obj(key, Kind::Cond));
}

/// WaitConditionVariable (`timeout_ns` under 0) and TimedWaitConditionVariable with the mutex at `mutex`, which `me`
/// holds: 0 when the time ran out with no signal, else 1.
///
/// # Safety
/// `me` is the calling thread's (the [module](self)'s rule).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_sync_cv_wait(key: u64, mutex: u64, me: u64, timeout_ns: i64) -> i32 {
    i32::from(prim::cv_wait(table::obj(key, Kind::Cond), key, table::obj(mutex, Kind::Mutex), me, timeout_ns))
}

/// InitializeEvent and the like: `key`'s event as new.
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_event_init(key: u64, signaled: i32, auto_clear: i32) {
    prim::event_init(table::fresh(key, Kind::Event), signaled != 0, auto_clear != 0);
}

/// SignalEvent: 1 when it was not signaled before (the host then pokes its multi-wait).
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_event_signal(key: u64) -> i32 {
    i32::from(prim::event_signal(table::obj(key, Kind::Event)))
}

/// ClearEvent.
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_event_clear(key: u64) {
    prim::event_clear(table::obj(key, Kind::Event));
}

/// WaitEvent (`timeout_ns` 0), TimedWaitEvent (over 0), TryWaitEvent (`try_only`): 1 when it was ready.
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_event_wait(key: u64, timeout_ns: i64, try_only: i32) -> i32 {
    i32::from(prim::event_wait(table::obj(key, Kind::Event), timeout_ns, try_only != 0))
}

/// WaitAny's poll of an event: 1 when ready, an auto-clear one's signal claimed.
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_event_peek(key: u64) -> i32 {
    i32::from(prim::event_peek(table::obj(key, Kind::Event)))
}

/// InitializeSemaphore: `key`'s semaphore as new, its count and its maximum (0: none).
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_sema_init(key: u64, initial: i32, max: i32) {
    prim::sema_init(table::fresh(key, Kind::Sema), initial, max);
}

/// AcquireSemaphore.
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_sema_acquire(key: u64) {
    prim::sema_acquire(table::obj(key, Kind::Sema));
}

/// TimedAcquireSemaphore, and TryAcquireSemaphore with `ns` 0 or less: 1 when it got one.
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_sema_acquire_for(key: u64, ns: i64) -> i32 {
    i32::from(prim::sema_acquire_for(table::obj(key, Kind::Sema), ns))
}

/// ReleaseSemaphore: `n` more (the host then pokes its multi-wait).
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_sema_release(key: u64, n: i32) {
    prim::sema_release(table::obj(key, Kind::Sema), n);
}

/// WaitAny's poll of a semaphore: 1 when its count is over 0.
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_sema_ready(key: u64) -> i32 {
    i32::from(prim::sema_ready(table::obj(key, Kind::Sema)))
}

/// AcquireReadLock, and TryAcquireReadLock with `try_only`: 1 when `me` has it.
///
/// # Safety
/// `me` is the calling thread's (the [module](self)'s rule).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_sync_rw_read(key: u64, me: u64, try_only: i32) -> i32 {
    i32::from(prim::rw_read(table::obj(key, Kind::RwLock), me, try_only != 0))
}

/// ReleaseReadLock.
#[unsafe(no_mangle)]
pub extern "C" fn hos_sync_rw_unread(key: u64) {
    prim::rw_unread(table::obj(key, Kind::RwLock));
}

/// AcquireWriteLock, and TryAcquireWriteLock with `try_only`: 1 when `me` has it.
///
/// # Safety
/// `me` is the calling thread's (the [module](self)'s rule).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_sync_rw_write(key: u64, me: u64, try_only: i32) -> i32 {
    i32::from(prim::rw_write(table::obj(key, Kind::RwLock), me, try_only != 0))
}

/// ReleaseWriteLock.
///
/// # Safety
/// `me` is the calling thread's (the [module](self)'s rule).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_sync_rw_unwrite(key: u64, me: u64) {
    prim::rw_unwrite(table::obj(key, Kind::RwLock), me);
}

/// IsWriteLockHeldByCurrentThread.
///
/// # Safety
/// `me` is the calling thread's (the [module](self)'s rule).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn hos_sync_rw_write_held(key: u64, me: u64) -> i32 {
    i32::from(prim::rw_write_held(table::obj(key, Kind::RwLock), me))
}
