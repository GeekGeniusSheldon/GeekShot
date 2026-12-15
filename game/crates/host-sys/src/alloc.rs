//! The game's Rust allocations at the commit limit (Windows' RAM plus the page file full; Linux's RAM plus swap).
//!
//! Rust's own allocator gives up at once: the allocation fails, std prints `memory allocation of N bytes failed` and
//! the game aborts (exit 0xC0000409 on Windows), with no crash window and no out-of-memory notice. The host's C
//! allocations (`host/mkw_glue.c`'s `hos_alloc_failed`) and the renderer's C++ (`gpu/vk/vk_main.cpp`'s `new_refused`,
//! issue 1280) instead try again for up to 5 s while the renderer's textures give commit back, then show the notice
//! that says what to do and stop with a FATAL line. [`Waiting`](crate::alloc::Waiting), the game's global allocator
//! (longshot-rs), does the same for the Rust. On Linux its end shows no notice: there the notice is the builder's box,
//! shown through the game's own Rust, which would wait on the refused allocation's thread or lock; the crash window
//! says out of memory instead.
//!
//! The common path is the system allocator's call and one null test; everything else is out of line, so an allocation
//! that succeeds costs what it did.
//!
//! Every refusal waits, a fallible one too (`try_reserve`, and std's readers that reserve through it, as `fs::read`):
//! still refused after 5 s, the game stops rather than hand back the `Err`, as the host's and the renderer's do. A
//! caller whose fallback is meant for this asks with [`no_wait`](crate::alloc::no_wait): the Guide prompts' textures,
//! and a mod's own file read whole (the memory service's loads, the title-skip graph, a cheats file).

use core::alloc::{GlobalAlloc, Layout};
use core::ffi::CStr;
use std::alloc::System;

/// What the out-of-memory line and the FATAL name (and `HOS_TEST_ALLOC_REFUSE`'s text is matched against).
pub const WHAT: &CStr = c"the game's Rust allocations";
/// How many times a refused allocation is tried again, [`TRY_MS`] apart: 5 s, as the host's and the renderer's.
pub const TRIES: u32 = 100;
/// The wait before each try, in milliseconds.
pub const TRY_MS: u32 = 50;

/// The system allocator, with a refused allocation tried again for up to 5 s and then the host's out-of-memory line,
/// notice (Windows) and stop (`hos_alloc_gave_up_rust`), as the host's and the renderer's allocations do. The game's
/// `#[global_allocator]`.
pub struct Waiting;

// SAFETY: every call is the system allocator's, with the caller's layout and pointer as they came; a refused one is the
// same call again. A null returned at the end is what `GlobalAlloc` allows (the caller's `handle_alloc_error`).
unsafe impl GlobalAlloc for Waiting {
    #[inline]
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        // SAFETY: as the caller's contract.
        let p = unsafe { System.alloc(layout) };
        if p.is_null() {
            // SAFETY: as the caller's contract, the same call again.
            return refused(|| unsafe { System.alloc(layout) }, layout.size());
        }
        p
    }

    #[inline]
    unsafe fn alloc_zeroed(&self, layout: Layout) -> *mut u8 {
        // SAFETY: as the caller's contract.
        let p = unsafe { System.alloc_zeroed(layout) };
        if p.is_null() {
            // SAFETY: as the caller's contract, the same call again.
            return refused(|| unsafe { System.alloc_zeroed(layout) }, layout.size());
        }
        p
    }

    #[inline]
    unsafe fn dealloc(&self, ptr: *mut u8, layout: Layout) {
        // SAFETY: as the caller's contract: `ptr` came from this allocator, that is from `System`, with `layout`.
        unsafe { System.dealloc(ptr, layout) }
    }

    #[inline]
    unsafe fn realloc(&self, ptr: *mut u8, layout: Layout, new_size: usize) -> *mut u8 {
        // SAFETY: as the caller's contract.
        let p = unsafe { System.realloc(ptr, layout, new_size) };
        if p.is_null() {
            // SAFETY: as the caller's contract: a refused realloc left `ptr` as it was, so the same call again.
            return refused(|| unsafe { System.realloc(ptr, layout, new_size) }, new_size);
        }
        p
    }
}

/// An allocation of `size` bytes the system refused: [`wait_for`] over the real sleep, line and notice; in a
/// [`no_wait`] scope, the caller's null at once.
#[cold]
#[inline(never)]
fn refused(again: impl FnMut() -> *mut u8, size: usize) -> *mut u8 {
    if hands_back(size, NO_WAIT.try_with(core::cell::Cell::get).unwrap_or(false)) {
        return core::ptr::null_mut();
    }
    wait_for(again, size, &mut Real)
}

/// The size from which a [`no_wait`] scope hands a refusal back: a fallible caller's buffer. Below it the refusal
/// waits as anywhere: std's own small allocations in a fallible call (`fs::read`'s path, as Windows' UTF-16) are not
/// fallible, and a null handed back there would be std's abort.
pub const NO_WAIT_FROM: usize = 64 << 10;

/// Whether a refused allocation of `size` bytes is handed back at once: in a [`no_wait`] scope (`in_scope`), from
/// [`NO_WAIT_FROM`] bytes.
#[must_use]
pub fn hands_back(size: usize, in_scope: bool) -> bool {
    in_scope && size >= NO_WAIT_FROM
}

std::thread_local! {
    /// Whether this thread is in a [`no_wait`] scope. (Const, with no destructor: read with no allocation, at any time
    /// of the thread's life; only on the refused path.)
    static NO_WAIT: core::cell::Cell<bool> = const { core::cell::Cell::new(false) };
}

/// `f` with this thread's refused allocations of [`NO_WAIT_FROM`] bytes or more handed back as they are, with no wait
/// and no out-of-memory end: for a caller with a fallback of its own for the failure (`try_reserve`'s `Err`), as the
/// renderer's `NewNothrow` scope is for its C++. Only around a call whose large allocations are all fallible, as
/// `try_reserve_exact`: a large infallible one refused in it is std's abort (`fs::read` and `read_to_end` have one, for
/// a file that grew while read: a file goes through [`read_file`]). A fallible one under [`NO_WAIT_FROM`] waits, as
/// anywhere.
pub fn no_wait<R>(f: impl FnOnce() -> R) -> R {
    struct Restore(bool);
    impl Drop for Restore {
        fn drop(&mut self) {
            NO_WAIT.set(self.0);
        }
    }
    let _restore = Restore(NO_WAIT.replace(true));
    f()
}

/// A file read whole, for a caller with a fallback for a read refused at the commit limit: its buffer reserved (its
/// size now) in a [`no_wait`] scope, refused an `OutOfMemory` error at once (from [`NO_WAIT_FROM`] bytes; a smaller
/// one waits as anywhere, [`hands_back`]); the read after it out of the scope, so std's other allocations in it (a file
/// that grew since) wait as anywhere rather than abort.
///
/// # Errors
///
/// The file's open, size or read error, or `OutOfMemory` when its buffer was refused.
pub fn read_file(path: &std::path::Path) -> std::io::Result<Vec<u8>> {
    use std::io::Read;
    let mut f = std::fs::File::open(path)?;
    let len = usize::try_from(f.metadata()?.len()).unwrap_or(usize::MAX);
    let mut bytes = Vec::new();
    no_wait(|| bytes.try_reserve_exact(len)).map_err(|_| std::io::Error::from(std::io::ErrorKind::OutOfMemory))?;
    f.read_to_end(&mut bytes)?;
    Ok(bytes)
}

/// What [`wait_for`] does besides trying again: the system's in the game, a record in a test.
pub trait Hooks {
    /// Waits `ms` milliseconds.
    fn sleep(&mut self, ms: u32);
    /// The first refusal of an allocation of `size` bytes (to be said, at most a few times a run).
    fn refused(&mut self, size: usize);
    /// The allocation of `size` bytes came through after `ms` milliseconds of waiting.
    fn recovered(&mut self, size: usize, ms: u32);
    /// Still refused after the whole wait: the host's out-of-memory line, notice (Windows) and stop. In the game it
    /// does not return.
    fn gave_up(&mut self, size: usize);
}

/// A refused allocation of `size` bytes: `again` tried after each of up to [`TRIES`] waits of [`TRY_MS`], its pointer
/// returned once it gives one; still null after them all, [`Hooks::gave_up`], and null if that returns. Nothing here
/// allocates: the memory is what has run out.
pub fn wait_for(mut again: impl FnMut() -> *mut u8, size: usize, hooks: &mut impl Hooks) -> *mut u8 {
    hooks.refused(size);
    for i in 1..=TRIES {
        hooks.sleep(TRY_MS);
        let p = again();
        if !p.is_null() {
            hooks.recovered(size, i * TRY_MS);
            return p;
        }
    }
    hooks.gave_up(size);
    core::ptr::null_mut()
}

/// The game's hooks: the thread's sleep, the host's log and its out-of-memory end. No Rust allocation (the log lines
/// are printf-style calls with static formats); the host's C does allocate with its own malloc: the log's queue copies
/// each line (`_strdup`; refused, the line is written at once instead), and the notice needs a thread of its own
/// (refused, no notice: the line and the FATAL still). On Linux the end shows no notice (`hos_alloc_gave_up_rust`). In
/// a test or a `fake` build there is no host to call: no wait, no line, and the end only counted ([`GAVE_UP`]).
struct Real;

#[cfg(any(test, feature = "fake"))]
std::thread_local! {
    /// How many times this thread reached the out-of-memory end in a test or a `fake` build (in the game it does not
    /// return). Per thread: tests run side by side.
    static GAVE_UP: core::cell::Cell<u32> = const { core::cell::Cell::new(0) };
}

/// How many times this thread reached the out-of-memory end, in a test or a `fake` build.
#[cfg(any(test, feature = "fake"))]
#[must_use]
pub fn gave_up_here() -> u32 {
    GAVE_UP.get()
}

/// How many refusals and recoveries were said (each at most 8 times a run, as the host's and the renderer's).
static SAID_REFUSED: core::sync::atomic::AtomicU32 = core::sync::atomic::AtomicU32::new(0);
static SAID_RECOVERED: core::sync::atomic::AtomicU32 = core::sync::atomic::AtomicU32::new(0);

impl Hooks for Real {
    fn sleep(&mut self, ms: u32) {
        #[cfg(not(any(test, feature = "fake")))]
        std::thread::sleep(std::time::Duration::from_millis(u64::from(ms)));
        #[cfg(any(test, feature = "fake"))]
        let _ = ms;
    }

    fn refused(&mut self, size: usize) {
        if SAID_REFUSED.fetch_add(1, core::sync::atomic::Ordering::Relaxed) >= 8 {
            return;
        }
        #[cfg(not(any(test, feature = "fake")))]
        // SAFETY: a printf-style call: a static format whose one `%zu` is `size` and `%u` the seconds.
        unsafe {
            crate::ffi::hos_log_at(
                crate::log::Level::Warn as i32,
                c"mem: a Rust allocation of %zu bytes refused (at the commit limit?): tried again for up to %u s"
                    .as_ptr(),
                size,
                TRIES * TRY_MS / 1000,
            );
        }
        #[cfg(any(test, feature = "fake"))]
        let _ = size;
    }

    fn recovered(&mut self, size: usize, ms: u32) {
        let n = SAID_RECOVERED.fetch_add(1, core::sync::atomic::Ordering::Relaxed) + 1;
        if n > 8 && n & 255 != 0 {
            return;
        }
        #[cfg(not(any(test, feature = "fake")))]
        // SAFETY: a printf-style call: a static format, `%s` the static name, `%zu` the size, `%u` the time and count.
        unsafe {
            crate::ffi::hos_log_at(
                crate::log::Level::Info as i32,
                c"mem: %s: %zu bytes at the commit limit allocated after %u ms (%u so far)".as_ptr(),
                WHAT.as_ptr(),
                size,
                ms,
                n,
            );
        }
        #[cfg(any(test, feature = "fake"))]
        let _ = (size, ms, n);
    }

    fn gave_up(&mut self, size: usize) {
        #[cfg(not(any(test, feature = "fake")))]
        // SAFETY: the size and a static NUL-terminated name; the host says the line, shows the notice (Windows) and
        // stops.
        unsafe {
            crate::ffi::hos_alloc_gave_up_rust(size, WHAT.as_ptr());
        }
        #[cfg(any(test, feature = "fake"))]
        {
            let _ = size;
            GAVE_UP.set(GAVE_UP.get() + 1);
        }
        // (the host's end returned, which it never does: the caller's null, and std's abort)
    }
}

/// `HOS_TEST_ALLOC_REFUSE=<text>` whose text is in [`WHAT`]: at the 600th present, one Rust allocation of 1 PB, refused
/// on any PC, to see what a player sees at the commit limit (the wait, the line, the notice on Windows and the stop),
/// as the renderer's switch does for its C++. Called once a present (`game_presented`): one atomic add when off.
pub fn refuse_test() {
    use core::sync::atomic::{AtomicU32, Ordering};
    static PRESENTS: AtomicU32 = AtomicU32::new(0);
    if PRESENTS.fetch_add(1, Ordering::Relaxed) != 599 {
        return;
    }
    let on = crate::paths::switch("HOS_TEST_ALLOC_REFUSE")
        .is_some_and(|t| !t.is_empty() && WHAT.to_str().is_ok_and(|w| w.contains(t.as_str())));
    if !on {
        return;
    }
    crate::log::warn(
        "mem: HOS_TEST_ALLOC_REFUSE: one Rust allocation of 1 PB, refused on any PC, to see what a player sees at the \
         commit limit",
    );
    // (a Vec's, so the allocation is the global allocator's as any of the game's; kept from being left out by its use)
    let v: Vec<u8> = Vec::with_capacity(1 << 50);
    std::hint::black_box(&v);
}

#[cfg(test)]
mod tests {
    use super::*;

    /// What the hooks were asked, in order.
    #[derive(Default)]
    struct Record {
        slept: Vec<u32>,
        refused: Vec<usize>,
        recovered: Vec<(usize, u32)>,
        gave_up: Vec<usize>,
    }

    impl Hooks for Record {
        fn sleep(&mut self, ms: u32) {
            self.slept.push(ms);
        }
        fn refused(&mut self, size: usize) {
            self.refused.push(size);
        }
        fn recovered(&mut self, size: usize, ms: u32) {
            self.recovered.push((size, ms));
        }
        fn gave_up(&mut self, size: usize) {
            self.gave_up.push(size);
        }
    }

    /// What [`wait_for`] did with an allocation the system refuses for its first `refusals` tries again, then gives:
    /// whether it returned the system's pointer (else null), how many times it tried again, and what it asked the
    /// hooks. (The caller's own first try, refused, came before.)
    fn run(refusals: u32, size: usize) -> (bool, u32, Record) {
        let mut block = 0u8;
        let given: *mut u8 = &raw mut block;
        let mut tries = 0u32;
        let mut hooks = Record::default();
        let p = wait_for(
            || {
                tries += 1;
                if tries > refusals { given } else { core::ptr::null_mut() }
            },
            size,
            &mut hooks,
        );
        assert!(p.is_null() || p == given, "a pointer the system never gave");
        (p == given, tries, hooks)
    }

    #[test]
    fn a_refusal_that_passes_waits_for_it() {
        // (the log's case: 1 MiB + 16 refused at the commit limit, commit given back since; here after 3 more tries)
        let (given, tries, hooks) = run(3, 1_048_592);
        assert!(given, "the allocation came through on its 4th try again, but it was not returned");
        assert_eq!(tries, 4);
        assert_eq!(hooks.slept, vec![TRY_MS; 4], "a wait of {TRY_MS} ms before each try");
        assert_eq!(hooks.refused, vec![1_048_592]);
        assert_eq!(hooks.recovered, vec![(1_048_592, 4 * TRY_MS)]);
        assert!(hooks.gave_up.is_empty(), "the out-of-memory end after an allocation that came through");
    }

    #[test]
    fn a_refusal_that_lasts_ends_in_the_notice_after_5_s() {
        let (given, tries, hooks) = run(u32::MAX, 1_048_592);
        assert!(!given);
        assert_eq!(tries, TRIES, "tried again {TRIES} times");
        assert_eq!(hooks.slept.iter().sum::<u32>(), 5000, "the whole wait is 5 s, as the host's and the renderer's");
        assert!(hooks.recovered.is_empty());
        assert_eq!(hooks.gave_up, vec![1_048_592], "the host's out-of-memory end, once, with the size asked for");
    }

    #[test]
    fn the_last_try_still_counts() {
        // (commit back on the 100th try again: it comes through, with no notice)
        let (given, tries, hooks) = run(TRIES - 1, 64);
        assert!(given);
        assert_eq!(tries, TRIES);
        assert_eq!(hooks.recovered, vec![(64, TRIES * TRY_MS)]);
        assert!(hooks.gave_up.is_empty());
    }

    #[test]
    fn the_allocator_hands_out_and_takes_back_what_the_system_does() {
        // (the common path: allocations, zeroed ones, a grown and a shrunk realloc, through `Waiting`, as the game's)
        let a = Waiting;
        for (size, align) in [(1, 1), (24, 8), (4096, 64), (1 << 20, 16), (3 << 20, 4096)] {
            let layout = Layout::from_size_align(size, align).unwrap();
            // SAFETY: a non-zero layout; every pointer freed with the layout (and the size) it was last given.
            unsafe {
                let p = a.alloc(layout);
                assert!(!p.is_null() && (p as usize).is_multiple_of(align));
                p.write_bytes(0xA5, size);
                a.dealloc(p, layout);
                let z = a.alloc_zeroed(layout);
                assert!(!z.is_null() && (0..size).all(|i| *z.add(i) == 0), "alloc_zeroed's memory is not zero");
                z.write(7);
                let g = a.realloc(z, layout, size * 2);
                assert!(!g.is_null() && *g == 7, "realloc did not keep the contents");
                let grown = Layout::from_size_align(size * 2, align).unwrap();
                let s = a.realloc(g, grown, size.div_ceil(2));
                assert!(!s.is_null() && *s == 7);
                a.dealloc(s, Layout::from_size_align(size.div_ceil(2), align).unwrap());
            }
        }
    }

    /// More than any PC has: refused by the system on every try.
    const PB: usize = 1 << 50;

    /// The value, unknown to the optimiser: on Linux `System` is libc's `malloc`, which LLVM knows, and a `malloc`
    /// whose pointer is only tested for null is taken away and called not null (Windows' `HeapAlloc` is not).
    fn opaque<T>(v: T) -> T {
        core::hint::black_box(v)
    }

    #[test]
    fn a_refused_allocation_goes_through_the_wait_to_the_out_of_memory_end() {
        // (the allocator's wiring: alloc, alloc_zeroed and realloc each reach the wait and its end; the end returns in
        // a test, so the caller gets null, as std's handle_alloc_error would then see)
        let a = Waiting;
        let huge = Layout::from_size_align(PB, 1).unwrap();
        let small = Layout::from_size_align(64, 8).unwrap();
        let ends = gave_up_here;
        // SAFETY: non-zero layouts; the one pointer given is freed with its layout, the refused realloc having left it.
        unsafe {
            let before = ends();
            assert!(opaque(a.alloc(opaque(huge))).is_null());
            assert!(ends() > before, "a refused alloc did not reach the out-of-memory end");
            let before = ends();
            assert!(opaque(a.alloc_zeroed(opaque(huge))).is_null());
            assert!(ends() > before, "a refused alloc_zeroed did not reach the out-of-memory end");
            let p = a.alloc(small);
            assert!(!p.is_null());
            p.write(9);
            let before = ends();
            assert!(opaque(a.realloc(p, small, opaque(PB))).is_null());
            assert!(ends() > before, "a refused realloc did not reach the out-of-memory end");
            assert_eq!(*p, 9, "a refused realloc must leave the block as it was");
            a.dealloc(p, small);
        }
    }

    #[test]
    fn no_wait_hands_a_refusal_back_at_once() {
        // (try_reserve's caller has a fallback, its Err: no wait and no out-of-memory end; the scope ends with f)
        let huge = Layout::from_size_align(PB, 1).unwrap();
        let before = gave_up_here();
        // SAFETY: a non-zero layout; nothing is given, so nothing is freed.
        assert!(no_wait(|| opaque(unsafe { Waiting.alloc(opaque(huge)) })).is_null());
        assert_eq!(gave_up_here(), before, "in the scope a refusal reached the out-of-memory end");
        assert!(!NO_WAIT.get(), "the scope was left on");
        let nested = no_wait(|| no_wait(|| NO_WAIT.get()) && NO_WAIT.get());
        assert!(nested && !NO_WAIT.get(), "a nested scope must restore the outer one's state");
        // SAFETY: as above.
        assert!(opaque(unsafe { Waiting.alloc(opaque(huge)) }).is_null());
        assert_eq!(gave_up_here(), before + 1, "outside the scope a refusal still waits and ends");
    }

    #[test]
    fn read_file_reads_the_file_whole_and_says_when_there_is_none() {
        let dir = std::env::temp_dir().join(format!("host-sys-read-file-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("part.bin");
        let bytes: Vec<u8> = (0..200_000u32).map(|i| (i % 251) as u8).collect(); // (past NO_WAIT_FROM)
        std::fs::write(&path, &bytes).unwrap();
        assert_eq!(read_file(&path).unwrap(), bytes);
        std::fs::write(&path, b"").unwrap();
        assert!(read_file(&path).unwrap().is_empty());
        assert_eq!(read_file(&dir.join("none")).unwrap_err().kind(), std::io::ErrorKind::NotFound);
        std::fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn no_wait_hands_back_only_a_buffers_refusal() {
        // (std's small allocations in a fallible call are not fallible: a null there would be its abort, so they wait)
        assert!(hands_back(NO_WAIT_FROM, true) && hands_back(PB, true));
        assert!(!hands_back(NO_WAIT_FROM - 1, true), "a small refusal in the scope must wait");
        assert!(!hands_back(PB, false), "outside the scope every refusal waits");
    }
}
