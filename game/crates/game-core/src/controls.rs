//! The game's button for a role Longshot presses for the player: the game's own Swap Jump Controls option
//! (`OptionData.IsChangeJumpButton`) trades B's role (put away, cancel) and X's (jump) in its input decode; A's never
//! moves. Longshot's bindings come before this (a physical button to a game button); the option, after, is the game's.
//!
//! Read only where a role is pressed or watched (the Hookshot's let go to cancel, the flight cheat's Jump), never for
//! the player's own buttons: one bounded flag lookup, any thread.

use crate::flags::{FlagKind, GameData};

/// `OptionData.IsChangeJumpButton`'s hash (MurmurHash3), a Bool flag of the game's options.
pub const JUMP_SWAP: u32 = 0xef35_e764;
/// The game's B in the controller word (host/nn_hid.c's `B_B`).
pub const B: u64 = 1 << 1;
/// The game's X (`B_X`).
pub const X: u64 = 1 << 2;

/// A role the option moves.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Role {
    /// Put away, cancel: B, X with the option on.
    Cancel,
    /// Jump: X, B with the option on.
    Jump,
}

/// Whether the game's Swap Jump Controls is on, `None` when the game's flags cannot be read (no game data yet). Read
/// as the game's getters read it ([`GameData::number_as_game`]), like the Voice Language option.
#[must_use]
pub fn jump_swapped() -> Option<bool> {
    GameData::current()?.number_as_game(FlagKind::Bool, JUMP_SWAP).map(|v| v & 1 != 0)
}

/// The game's button for `role` with the option `swapped` or not.
#[must_use]
pub const fn button_with(role: Role, swapped: bool) -> u64 {
    match (role, swapped) {
        (Role::Cancel, false) | (Role::Jump, true) => B,
        (Role::Cancel, true) | (Role::Jump, false) => X,
    }
}

/// The game's button for `role` now: the game's own layout when the option cannot be read.
#[must_use]
pub fn button(role: Role) -> u64 {
    button_with(role, jump_swapped().unwrap_or(false))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_flag_hash_is_its_name() {
        assert_eq!(crate::flags::hash(b"OptionData.IsChangeJumpButton"), JUMP_SWAP);
    }

    #[test]
    fn the_option_trades_cancel_and_jump() {
        assert_eq!((button_with(Role::Cancel, false), button_with(Role::Jump, false)), (B, X));
        assert_eq!((button_with(Role::Cancel, true), button_with(Role::Jump, true)), (X, B));
    }

    #[test]
    fn no_game_data_is_the_game_s_own_layout() {
        host_sys::fake::reset();
        crate::locations::fake::reset();
        assert_eq!(jump_swapped(), None);
        assert_eq!((button(Role::Cancel), button(Role::Jump)), (B, X));
    }
}
