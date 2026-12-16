//! The C function of the site runtime the host's frame calls (`game_phase_run`, `phases.h`).

use core::ffi::c_int;

use crate::phase::{self, Phase};

/// `game_phase_run`: the host at the phase's point, on its thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_phase_run(phase: c_int, frame: u64) {
    if phase == 0 {
        phase::run(Phase::Acquire, frame);
    }
}
