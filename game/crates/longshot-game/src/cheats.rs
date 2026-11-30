//! The Cheats system mod's actions that come from outside the menu: the live input file's `!cheat <n>` (test runs)
//! through `game_live_action`, and an input movie's replay of the old option 34 ([`run_action`]), each through the
//! mod's command so it is refused unless the mod runs with the Debug tools on. The Debug tab's own buttons are the
//! mod's rows (`game/mods/cheats`), drawn as any mod's.

use core::ffi::c_int;
use std::sync::atomic::{AtomicI32, Ordering};

use sysmod_cheats::command::{self, Origin};

/// An input movie's cheat action (the old option 34), taken at Link's next update: 1 taken, 0 refused or nothing.
pub fn run_action(code: c_int) -> c_int {
    run(code, Origin::Menu)
}

/// The live input file's `"!cheat <action>"` (test runs): `host/nn_hid.c` stores the action here, `game.h`'s
/// `extern volatile int game_live_action`, and the game side takes it at the next acquire phase ([`take_live`]). 0
/// none. (An `AtomicI32` is laid out as the C's `int`.)
#[unsafe(no_mangle)]
#[allow(non_upper_case_globals, reason = "game.h's name for the C's int")]
pub static game_live_action: AtomicI32 = AtomicI32::new(0);

/// The live action stored since the last call, run as `!cheat <n>`'s (the live slot, taken at Link's next update).
/// The acquire phase's.
pub fn take_live() {
    let a = game_live_action.swap(0, Ordering::Relaxed);
    if a != 0 {
        run(a, Origin::Live);
    }
}

fn run(code: c_int, from: Origin) -> c_int {
    match command::run(i64::from(code), from) {
        Ok(Some(_)) => 1,
        Ok(None) => 0,
        Err(e) => {
            host_sys::log::warn(&format!("cheats: the action {code} is refused: {e}"));
            0
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn no_live_action_runs_nothing() {
        game_live_action.store(0, Ordering::Relaxed);
        take_live();
        assert_eq!(game_live_action.load(Ordering::Relaxed), 0);
    }
}
