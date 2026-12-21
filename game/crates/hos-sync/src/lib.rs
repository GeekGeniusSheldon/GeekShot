//! `HOS_NATIVE_SYNC_FAST`: the game's nn::os mutexes, condition variables, events, semaphores and reader/writer locks
//! on host code. On by default; `HOS_NATIVE_SYNC_FAST=0` keeps host/nn_os_sync.c's own objects for them.
//!
//! host/nn_os_sync.c stands in for nn::os's synchronization: every guest object is a host object found by the guest
//! address of its nn::os struct. This crate is those objects for the five kinds the game uses all the time, and
//! nn_os_sync.c's functions for them call it (host/nn_os_sync_native.h, [`ffi`]); message queues, timers and multi-wait
//! stay there, found through that file's own lookup and its cache a thread (a thread that touches one still has it,
//! beside the cache here), and WaitAny's one loop reads an event or a semaphore here when a holder watches one.
//!
//! - [`table`]: the objects, 256 bytes each with what a lock, a signal or a wait that does not block reads in the first
//!   64, in chunks that are never freed, so a number always names an object's memory; and their lookup by guest address:
//!   one cache of 1024 sets of eight for every thread (64 KiB, a set one cache line, an entry a tag and a number), over
//!   an ordered map behind a reader/writer lock. A mutex is found by its number kept in the guest's own `MutexType`,
//!   in `HOS_MUTEX_GUEST_ID`'s order (the word before the cache, or with =1 the cache first). An entry or a number is
//!   a hint: the object is taken only while its identity word says it is still that address's object of that kind. A
//!   finalized object keeps one record until its memory goes to another address, however often its address is
//!   finalized and initialized again.
//! - [`prim`]: the five kinds. Each takes its state with a compare-and-swap where nothing has to wait (a mutex's
//!   owner, an event's flag, a semaphore's count, a reader/writer lock's readers and writer in one word) and sleeps
//!   on the object's own `std` lock and condition variable where it does, the guest thread's virtual core given up
//!   for the sleep.
//!   nn::os's rules are host/nn_os_sync.c's, one for one: mutexes recursive for their owner, a condition variable's
//!   signal reserving the mutex for the waiter it wakes, auto-clear events claimed by one waiter, a semaphore's count
//!   held to its maximum, a write owner free to read and to relock.
//!
//! What a wait reports is the same too: `HOS_CHAIN`'s wait, woke and signal notes, the virtual cores' away and back
//! around every sleep, and the log line of a mutex wait of over 10 s. The diagnostics that print from inside
//! nn_os_sync.c's own waits (`HOS_MUTEX_WATCH`, `HOS_WAIT_LOG` ...), when one is on, and a Tracy build keep that
//! file's objects.

#[allow(unsafe_code)]
pub mod ffi;
#[allow(unsafe_code)]
mod hooks;
mod prim;
mod table;
#[cfg(test)]
#[allow(unsafe_code)]
mod tests;

use std::sync::atomic::{AtomicU32, Ordering};

/// [`configure`]: `HOS_NO_HANDOFF`, a signal reserves no mutex for the waiter it wakes.
pub const NO_HANDOFF: u32 = 1;
/// [`configure`]: `HOS_CV_SIGNAL_ALWAYS`, a signal with no waiter takes the lock and wakes all the same.
pub const SIGNAL_ALWAYS: u32 = 2;
/// [`configure`]: `HOS_SPIN_ALWAYS`, every wait spins first, whatever its object's last spins came to.
pub const SPIN_ALWAYS: u32 = 4;
/// [`configure`]: `HOS_KEEP_DEAD_OBJECTS`, a finalized object's memory is never given to another address.
pub const KEEP_DEAD: u32 = 8;

static CONFIG: AtomicU32 = AtomicU32::new(0);

/// The host's switches for the run (`NO_HANDOFF` ...), set once before the first object is made.
pub fn configure(flags: u32) {
    CONFIG.store(flags, Ordering::Relaxed);
    #[cfg(target_arch = "x86_64")]
    prim::calibrate_tsc(); // (here, not in a wait: a spin only reads the rate)
}

fn config(flag: u32) -> bool {
    CONFIG.load(Ordering::Relaxed) & flag != 0
}
