//! The CPU's level, found once: which build of a kernel a call runs.
//!
//! The game's Rust is one archive for every CPU, compiled at Rust's baseline (`scripts/longshot_builder.py`), so a
//! loop the compiler could write eight or sixteen samples wide is written four wide. Each kernel `ffi` exports is
//! therefore compiled once a level ([`Tier`]'s), from the one source, and a call takes the highest the CPU has:
//!
//! | level | the CPU has (`is_x86_feature_detected!`) | as of |
//! | --- | --- | --- |
//! | [`Tier::BASELINE`] | x86-64 alone (SSE2), or it is not an x86-64 | every CPU |
//! | [`Tier::SSE41`] | `sse4.1` | x86-64-v2: Nehalem, Bulldozer, Jaguar |
//! | [`Tier::AVX2`] | and `avx2`, `fma` | x86-64-v3: Haswell, Zen (the Steam Deck's Zen 2) |
//!
//! There is no AVX-512 level: a CPU that has it takes AVX2's. Nothing here could test a build for it, and AVX2's whole
//! gain over the baseline is about half a microsecond an audio frame.
//!
//! Every level gives the same IEEE bits for every finite and infinite sample (signed zero included) and identical NaN
//! class for NaN inputs (scalar and vector operations may produce distinct NaN signs/payloads). A build differs from
//! another in how many samples an instruction takes and in nothing a sample can show: each operation is IEEE's,
//! rounded once, at any width, and no level joins a multiply to an add (`fma` is among a level's features so that the
//! level is x86-64-v3's, but Rust contracts nothing: a fused multiply-add is written `mul_add`, and no kernel has
//! one). `tests.rs` holds every level the CPU has to the baseline, kernel by kernel
//! (`all_supported_isa_tiers_match_baseline`).

use core::sync::atomic::{AtomicU8, Ordering};

/// A level the CPU this runs on has. One is made only here, and only of a level whose features the CPU has reported
/// (with every level's below it): that is what makes a call into a build compiled for the level sound.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Tier(u8);

/// The level found (a [`Tier`]'s number), 0 until the first call asks.
static FOUND: AtomicU8 = AtomicU8::new(0);

#[cfg(test)]
thread_local! {
    /// The level this thread's calls run at instead of the CPU's highest ([`Tier::run_at`]).
    static FORCED: core::cell::Cell<Option<Tier>> = const { core::cell::Cell::new(None) };
}

impl Tier {
    /// x86-64 alone, and every other architecture: the crate as compiled.
    pub const BASELINE: u8 = 1;
    /// `sse4.1`.
    pub const SSE41: u8 = 2;
    /// `avx2` and `fma`, with [`Tier::SSE41`]'s.
    pub const AVX2: u8 = 3;

    /// The level's number: [`Tier::BASELINE`] to [`Tier::AVX2`].
    pub fn level(self) -> u8 {
        self.0
    }

    /// The level's name, as the mixer's log line says it (`hos_audio_dsp_tier_name`).
    pub fn name(self) -> &'static core::ffi::CStr {
        match self.0 {
            Tier::SSE41 => c"sse4.1",
            Tier::AVX2 => c"avx2",
            _ => c"baseline",
        }
    }

    /// The highest level the CPU has: asked of the CPU once (`find`), then one load a call, with no lock.
    #[inline(always)]
    pub fn current() -> Tier {
        #[cfg(test)]
        if let Some(tier) = FORCED.get() {
            return tier;
        }
        match FOUND.load(Ordering::Relaxed) {
            0 => Tier(find()),
            level => Tier(level),
        }
    }

    /// Holds the calls from here on to `level` at most, and gives the level they take: never one above the CPU's
    /// (a build still runs only where its features are), never one below the baseline. A level at or above the
    /// CPU's is the CPU's again. The fixture's (`host/tests/audio/native_dsp.c`): the mixer compared and timed at
    /// each level the CPU has; the game never asks.
    pub fn cap(level: u8) -> Tier {
        let level = level.clamp(Tier::BASELINE, detect());
        FOUND.store(level, Ordering::Relaxed);
        Tier(level)
    }

    /// Every level the CPU has, from the baseline up.
    #[cfg(test)]
    pub fn supported() -> impl Iterator<Item = Tier> {
        (Tier::BASELINE..=detect()).map(Tier)
    }

    /// `f` with this thread's kernels at this level (the tests': each level against the baseline).
    #[cfg(test)]
    pub fn run_at<R>(self, f: impl FnOnce() -> R) -> R {
        let before = FORCED.replace(Some(self));
        let result = f();
        FORCED.set(before);
        result
    }
}

/// The CPU's level, asked and kept for the calls after. Uses `compare_exchange` from `0` so first-use detection
/// cannot overwrite a concurrent [`Tier::cap`] call.
#[cold]
#[inline(never)]
fn find() -> u8 {
    let level = detect();
    match FOUND.compare_exchange(0, level, Ordering::Relaxed, Ordering::Relaxed) {
        Ok(_) => level,
        Err(existing) => existing,
    }
}

/// The highest level whose features, and every lower level's, the CPU and the system have (the system: the wide
/// registers kept across a switch of threads, which `is_x86_feature_detected!` asks too).
fn detect() -> u8 {
    #[cfg(target_arch = "x86_64")]
    {
        use std::arch::is_x86_feature_detected as has;
        if !has!("sse4.1") {
            return Tier::BASELINE;
        }
        if !(has!("avx2") && has!("fma")) {
            return Tier::SSE41;
        }
        Tier::AVX2
    }
    #[cfg(not(target_arch = "x86_64"))]
    Tier::BASELINE
}
