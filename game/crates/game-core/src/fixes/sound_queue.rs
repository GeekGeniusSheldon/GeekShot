//! The sound stop queue's adder runs under the queue's own lock (sound.stopQueueAdd, a wrap of f_833316a0).
//!
//! A module of the sound manager keeps a queue of sounds to stop: the count of nodes queued (+0x128), the queue's
//! room (+0x12c), the array of queued nodes (+0x130) and a list of free nodes (+0x138), under the module's nn::os
//! mutex (+0x30). Its update (f_83330fc0 on the music manager's +0x2f8, through the manager's vt+0x38 f_83376460,
//! which the sound job's phase 0 calls in its third module loop, on a worker thread or the main thread) locks the
//! mutex, stops each queued sound, puts the nodes back on the free list and empties the queue; the module's other users
//! (f_833315a0, f_83331770, f_83331f10) lock it too. The adder, f_833316a0 (a sound to stop, from an actor's teardown
//! through f_83376f60, on the same manager's +0x2f8), takes a node off the free list, writes it and appends it with no
//! lock at all. Run on another thread while the update walks the queue or rebuilds the free list, the update read a
//! node the adder had not written yet (null: the read of guest 0 with the update's return 0x83331040 on top of the
//! stack, issues #2442 and #3455, entering adult Lost Woods), or the free list lost a node and the adder took a null
//! one (the write at guest 0 after 0x833316e8). Seen since v3.0.0 (6 virtual cores then), on every vendor's cards and
//! at a frame rate cap of 60.
//!
//! The wrap runs the whole adder with the module's mutex held, as the update and the other users run, its immediate
//! stop through f_83331480 included (the update calls that under the lock too). The mutex is recursive for its
//! thread (the game's and the host's), so an adder reached from inside the update cannot block itself.
//!
//! An adder whose lock found the mutex owned by another thread (the update, or another user of the queue, running at
//! that moment) is the overlap the game's adder ran into unguarded: those are counted with the longest wait, and the
//! log says so at the 1st, 10th, 100th ... of them (`sound queue: ...`), once the mutex is given back.
//!
//! `HOS_SOUND_QUEUE_LOCK=0` turns it off (a kill switch, read once): the adder runs with no lock, as the game shipped.

use core::sync::atomic::{AtomicI32, Ordering};
use std::sync::{Mutex, PoisonError};
use std::time::Instant;

use crate::layout::fixes::sound_queue as layout;

/// The locked adds so far: the log line gives one snapshot of all three.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Stats {
    adds: u64,
    /// The adds whose lock found the mutex owned by another thread.
    waits: u64,
    /// The longest of those waits, in microseconds.
    longest_us: u64,
}

impl Stats {
    const ZERO: Stats = Stats { adds: 0, waits: 0, longest_us: 0 };
}

/// The game's counts (a test counts into its own [`Stats`], so tests running at once can't move each other's).
static STATS: Mutex<Stats> = Mutex::new(Stats::ZERO);
/// `HOS_SOUND_QUEUE_LOCK` as read: -1 not yet, 0 off, 1 on.
static MODE: AtomicI32 = AtomicI32::new(-1);

/// Whether `HOS_SOUND_QUEUE_LOCK` asks for the lock, read now: on unless it is an off value (`0`, `off` ...).
fn switch_on() -> bool {
    !host_sys::paths::switch("HOS_SOUND_QUEUE_LOCK").is_some_and(|v| crate::fixes::high_fps::value_off(&v))
}

/// Whether the adder takes the queue's lock: [`switch_on`], read once.
#[must_use]
pub fn on() -> bool {
    let mut m = MODE.load(Ordering::Acquire);
    if m < 0 {
        let want = i32::from(switch_on());
        if MODE.compare_exchange(-1, want, Ordering::Release, Ordering::Acquire).is_ok() && want == 0 {
            host_sys::log::info(
                "sound queue: HOS_SOUND_QUEUE_LOCK=0: the stop queue's adder runs with no lock, as shipped",
            );
        }
        m = MODE.load(Ordering::Acquire);
    }
    m == 1
}

/// Runs `body` (the adder) with the stop queue's mutex of `module` held: `lock` takes the mutex at its guest address
/// (the game's own LockMutex's way: `true` when another thread owned it and it waited), `unlock` gives it back. The
/// caller supplies both (the host's, `hos_sound_stop_queue_add` in longshot-game: a guest thread and a mutex the game
/// initialised are its to vouch for). A null module, or the switch off ([`on`]), runs `body` alone, as the game would.
pub fn add_locked(module: u64, lock: impl FnOnce(u64) -> bool, unlock: impl FnOnce(u64), body: impl FnOnce()) {
    add_with(module, on(), &STATS, lock, unlock, body);
}

/// [`add_locked`] with the switch and the counts given: `on` false runs `body` alone.
fn add_with(
    module: u64,
    on: bool,
    stats: &Mutex<Stats>,
    lock: impl FnOnce(u64) -> bool,
    unlock: impl FnOnce(u64),
    body: impl FnOnce(),
) {
    if module == 0 || !on {
        body();
        return;
    }
    let mutex = module + layout::MUTEX;
    let start = Instant::now();
    let waited = lock(mutex);
    let wait = start.elapsed();
    body();
    unlock(mutex);
    // (counted and logged after the unlock: nothing of it inside the queue's critical section; the line is formatted
    // and written from a snapshot, after the counters' own lock is given back)
    let waited = waited.then(|| u64::try_from(wait.as_micros()).unwrap_or(u64::MAX));
    if let Some(Stats { adds, waits, longest_us }) = count(stats, waited) {
        host_sys::log::info(&format!(
            "sound queue: the stop queue's adder found its lock owned by another thread {waits} times in {adds} adds, \
             the longest wait {longest_us} us (the queue's update or another user running then): it waited, where the \
             game's own adder ran on (#3455)"
        ));
    }
}

/// Counts a locked add into `stats` (`waited`: its wait in microseconds when another thread owned the mutex), all three
/// counters under one lock; the snapshot to log when this add's wait is the 1st, 10th, 100th ... counted.
fn count(stats: &Mutex<Stats>, waited: Option<u64>) -> Option<Stats> {
    let mut s = stats.lock().unwrap_or_else(PoisonError::into_inner);
    s.adds += 1;
    let us = waited?;
    s.waits += 1;
    s.longest_us = s.longest_us.max(us);
    is_power_of_ten(s.waits).then_some(*s)
}

/// Whether `n` is 1, 10, 100 ...
fn is_power_of_ten(mut n: u64) -> bool {
    while n >= 10 && n.is_multiple_of(10) {
        n /= 10;
    }
    n == 1
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::fake;
    use std::cell::RefCell;

    /// A made-up queue module in guest memory.
    const MODULE: u64 = 0x10_0000_1000;

    /// The calls in order: `lock <addr>`, `body`, `unlock <addr>`.
    fn run(module: u64, on: bool, waited: bool) -> Vec<String> {
        let calls = RefCell::new(Vec::new());
        add_with(
            module,
            on,
            &Mutex::new(Stats::ZERO),
            |m| {
                calls.borrow_mut().push(format!("lock {m:#x}"));
                waited
            },
            |m| calls.borrow_mut().push(format!("unlock {m:#x}")),
            || calls.borrow_mut().push("body".to_owned()),
        );
        calls.into_inner()
    }

    #[test]
    fn the_adder_runs_between_the_lock_and_the_unlock_of_the_modules_mutex() {
        let mutex = format!("{:#x}", MODULE + 0x30);
        assert_eq!(run(MODULE, true, false), [format!("lock {mutex}"), "body".to_owned(), format!("unlock {mutex}")]);
    }

    /// What `stats` holds now.
    fn read(stats: &Mutex<Stats>) -> Stats {
        *stats.lock().unwrap_or_else(PoisonError::into_inner)
    }

    #[test]
    fn an_adder_that_waited_for_the_lock_is_counted_after_the_unlock() {
        // (its own counts: no other test can move them between the reads)
        let stats = Mutex::new(Stats::ZERO);
        let counted_inside = RefCell::new(None);
        add_with(
            MODULE,
            true,
            &stats,
            |_| true,
            |_| {
                counted_inside.replace(Some(read(&stats)));
            },
            || {},
        );
        assert_eq!(counted_inside.into_inner(), Some(Stats::ZERO), "nothing is counted or logged before the unlock");
        let after = read(&stats);
        assert_eq!((after.adds, after.waits), (1, 1), "a wait for the lock is counted, after the unlock");
    }

    #[test]
    fn a_logged_snapshot_is_taken_under_one_lock() {
        let stats = Mutex::new(Stats::ZERO);
        assert_eq!(count(&stats, None), None, "an add that did not wait logs nothing");
        let logged: Vec<Stats> = [5, 700, 30].into_iter().filter_map(|us| count(&stats, Some(us))).collect();
        assert_eq!(
            logged,
            [Stats { adds: 2, waits: 1, longest_us: 5 }],
            "the 1st wait is logged, with the counts as they were at it"
        );
        assert_eq!(read(&stats), Stats { adds: 4, waits: 3, longest_us: 700 }, "the longest wait is kept");
    }

    #[test]
    fn the_switch_reads_off_values_and_is_on_otherwise() {
        fake::reset();
        assert!(switch_on(), "unset: on");
        for off in ["0", "off"] {
            fake::set_switch("HOS_SOUND_QUEUE_LOCK", off);
            assert!(!switch_on(), "HOS_SOUND_QUEUE_LOCK={off}: off");
        }
        fake::set_switch("HOS_SOUND_QUEUE_LOCK", "1");
        assert!(switch_on(), "HOS_SOUND_QUEUE_LOCK=1: on");
    }

    #[test]
    fn the_switch_off_runs_the_adder_with_no_lock_as_shipped() {
        // (add_locked itself, its switch read afresh from the fake host's switches; no other test reads the switch)
        fake::reset();
        fake::set_switch("HOS_SOUND_QUEUE_LOCK", "0");
        MODE.store(-1, Ordering::Release);
        let calls = RefCell::new(Vec::new());
        add_locked(
            MODULE,
            |m| {
                calls.borrow_mut().push(format!("lock {m:#x}"));
                false
            },
            |m| calls.borrow_mut().push(format!("unlock {m:#x}")),
            || calls.borrow_mut().push("body".to_owned()),
        );
        MODE.store(-1, Ordering::Release);
        assert_eq!(calls.into_inner(), ["body"], "HOS_SOUND_QUEUE_LOCK=0: no lock around the adder");
        assert!(
            fake::log_lines().iter().any(|(_, l)| l.contains("HOS_SOUND_QUEUE_LOCK=0")),
            "the log says the adder runs with no lock"
        );
    }

    #[test]
    fn a_null_module_runs_the_adder_alone() {
        assert_eq!(run(0, true, false), ["body"]);
    }

    #[test]
    fn the_log_line_comes_at_powers_of_ten() {
        let at: Vec<u64> = (1..=1000).filter(|&n| is_power_of_ten(n)).collect();
        assert_eq!(at, vec![1, 10, 100, 1000]);
    }
}
