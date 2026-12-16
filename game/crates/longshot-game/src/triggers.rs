//! The host's reads for a pad's own features: what a DualSense's R2 stands for and its light bar's colour
//! (host/pad_sdl.c's poll), and the Hookshot's optional controls on the game's buttons (host/nn_hid.c).

use core::ffi::c_int;
use game_core::controls::{self, Role};
use game_core::triggers::{Assist, Give, Item, Read};
use std::sync::{Mutex, PoisonError};

/// The game's ZR in the controller word (host/nn_hid.c's `B_ZR`).
const ZR: u64 = 1 << 9;

/// `game_hookshot_input(buttons, pull, deep_fire, cancel, blocked)`: the controller word the game is given, with the
/// Hookshot's "squeeze to fire" and "let go to cancel" applied while it is on ZR. `pull` is R2's, 0 to 1000;
/// `blocked` (the Insert menu, the game's input held) leaves the word alone and forgets what was under way.
#[unsafe(no_mangle)]
pub extern "C" fn game_hookshot_input(
    buttons: u64,
    pull: c_int,
    deep_fire: c_int,
    cancel: c_int,
    blocked: c_int,
) -> u64 {
    // (the assist, and the cancel's button while a cancel presses it)
    static ASSIST: Mutex<Option<(Assist, Option<u64>)>> = Mutex::new(None);
    let mut state = ASSIST.lock().unwrap_or_else(PoisonError::into_inner);
    if blocked != 0 || (deep_fire == 0 && cancel == 0) {
        *state = None;
        return buttons;
    }
    let read = Read {
        now_ns: host_sys::time::now_ns(),
        hookshot: game_core::triggers::read().is_some_and(|a| a.item == Item::AimTool),
        pull: pull.clamp(0, 1000).unsigned_abs(),
        zr: buttons & ZR != 0,
        deep_fire: deep_fire != 0,
        cancel: cancel != 0,
    };
    let (assist, pressing) = state.get_or_insert_with(|| (Assist::default(), None));
    let give = assist.apply(read);
    if give != Give::CancelPress {
        *pressing = None;
    }
    match give {
        Give::Own => buttons,
        Give::LetGo => buttons & !ZR,
        // (the game's own cancel: B, or X with its Swap Jump Controls on; read once as the cancel begins, so one
        // cancel presses one button)
        Give::CancelPress => buttons | ZR | *pressing.get_or_insert_with(|| controls::button(Role::Cancel)),
        Give::CancelEnd => buttons | ZR,
    }
}

/// `game_pad_light(rgb)`: 0 when Link's life is not known, else 1 with the light bar's colour in `rgb`'s three bytes.
///
/// # Safety
/// `rgb` is null or three bytes, writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_pad_light(rgb: *mut u8) -> c_int {
    static BAR: Mutex<game_core::pad_light::Bar> = Mutex::new(game_core::pad_light::Bar::new());
    if rgb.is_null() {
        return 0;
    }
    let Some(life) = game_core::player::read().life else { return 0 };
    let colour = BAR.lock().unwrap_or_else(PoisonError::into_inner).colour(life, host_sys::time::now_ns());
    // SAFETY: the caller's contract.
    unsafe { std::ptr::copy_nonoverlapping(colour.as_ptr(), rgb, 3) };
    1
}

/// `game_trigger_state(item, ammo, hits)`: 0 when both triggers are to be let go (no Link in play: a load, the title screen;
/// the pause menu or a panel page; or a wait for the ocarina's notes); else 1, with RenHDrum's `RENHDRUM_ITEM_*` of what Link holds on ZR in
/// `item` and its ammunition in `ammo` (-1: it has none, or it was not read). `hits` is set, when 1, to how many times
/// Link has been hit in play so far. Any thread.
///
/// # Safety
/// `item`, `ammo` and `hits` are each null or writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_trigger_state(item: *mut c_int, ammo: *mut c_int, hits: *mut c_int) -> c_int {
    static HITS: Mutex<game_core::triggers::Hits> = Mutex::new(game_core::triggers::Hits::new());
    let mut seen = HITS.lock().unwrap_or_else(PoisonError::into_inner);
    let Some(aim) = game_core::triggers::read() else {
        // (a menu keeps the life he had; no Link at all forgets it)
        if game_core::player::actor().is_none() {
            seen.note(None);
        }
        return 0;
    };
    let count = seen.note(game_core::player::read().life);
    // SAFETY: the caller's contract.
    unsafe {
        if let Some(item) = item.as_mut() {
            *item = aim.item as c_int;
        }
        if let Some(ammo) = ammo.as_mut() {
            *ammo = aim.ammo.and_then(|n| c_int::try_from(n).ok()).filter(|n| *n >= 0).unwrap_or(-1);
        }
        if let Some(hits) = hits.as_mut() {
            *hits = c_int::try_from(count & 0x7fff_ffff).unwrap_or(0);
        }
    }
    1
}

#[cfg(test)]
mod tests {
    use super::*;
    use game_core::controls::{B, X};
    use game_core::locations::{Location, fake as locations};
    use host_sys::fake;

    const LINK: u64 = 0x8000_0000;
    const COMPONENTS: u64 = 0x8001_0000;
    const MOVEMENT: u64 = 0x8002_0000;
    const VTABLE: u64 = 0x8003_0000;
    const PLAYER: u64 = 0x8004_0000;
    const FLAGS: u64 = 0x8010_0000;
    /// The game's Swap Jump Controls option.
    const JUMP_SWAP: &[u8] = b"OptionData.IsChangeJumpButton";

    /// Link in play with `item` on ZR, and the game's options: Swap Jump Controls `swapped` (`None`: no flags).
    fn game(item: u32, swapped: Option<bool>) {
        fake::reset();
        locations::reset();
        for a in [LINK, COMPONENTS, MOVEMENT, VTABLE, PLAYER] {
            fake::map(a, 0x1000);
        }
        locations::set(Location::actors_vtable, VTABLE);
        fake::write_u64(LINK, VTABLE);
        fake::write_u64(LINK + 624, COMPONENTS);
        fake::write_u64(COMPONENTS + 800, MOVEMENT);
        fake::write_u64(MOVEMENT + 24, LINK);
        fake::write_u64(COMPONENTS + 0x358, PLAYER);
        fake::write_u32(PLAYER + 0x7d0, item);
        if let Some(on) = swapped {
            game_core::flags::fake_bools(FLAGS, &[(game_core::flags::hash(JUMP_SWAP), on)]);
        }
        // (far from any other test's clock: a menu another test saw is long gone)
        fake::set_now(1 << 50);
    }

    /// ZR held 400 ms with the aim, then let go, "let go to cancel" on: what the game is given as it is let go.
    fn let_go() -> u64 {
        game_hookshot_input(0, 0, 0, 1, 1);
        game_core::player::seen(LINK);
        assert_eq!(game_hookshot_input(ZR, 500, 0, 1, 0), ZR, "held: the player's own");
        fake::advance(400_000_000);
        game_core::player::seen(LINK);
        game_hookshot_input(0, 0, 0, 1, 0)
    }

    #[test]
    fn let_go_to_cancel_presses_the_game_s_cancel_button_with_its_jump_swap() {
        // (the Hookshot and the Longshot)
        for item in [0x05, 0x06] {
            game(item, Some(true));
            assert_eq!(let_go(), ZR | X, "Swap Jump Controls on: X cancels, B jumps ({item:#x})");
            game(item, Some(false));
            assert_eq!(let_go(), ZR | B, "off: B ({item:#x})");
            game(item, None);
            assert_eq!(let_go(), ZR | B, "no flags read: the game's own layout ({item:#x})");
        }
        // one cancel presses one button: the option read as it begins, not again during its press
        game(0x05, Some(true));
        assert_eq!(let_go(), ZR | X);
        let entry = game_core::flags::GameData::current()
            .and_then(|g| g.entry(game_core::flags::FlagKind::Bool, game_core::flags::hash(JUMP_SWAP)))
            .expect("the option's entry");
        fake::write(entry + game_core::flags::FlagKind::Bool.container().value, &[0]);
        fake::advance(20_000_000);
        game_core::player::seen(LINK);
        assert_eq!(game_hookshot_input(0, 0, 0, 1, 0), ZR | X, "still the button it began with");
        fake::advance(200_000_000);
        game_core::player::seen(LINK);
        assert_eq!(game_hookshot_input(0, 0, 0, 1, 0), 0, "over: the player's own");
    }
}
