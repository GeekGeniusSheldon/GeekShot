//! The host's reads for a pad's own features: what a DualSense's R2 stands for and its light bar's colour
//! (host/pad_sdl.c's poll), and the Hookshot's optional controls on the game's buttons (host/nn_hid.c).

use core::ffi::c_int;
use game_core::triggers::{Assist, Give, Item, Read};
use std::sync::{Mutex, PoisonError};

/// The game's ZR and B in the controller word (host/nn_hid.c's `B_ZR`, `B_B`).
const ZR: u64 = 1 << 9;
const B: u64 = 1 << 1;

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
    static ASSIST: Mutex<Option<Assist>> = Mutex::new(None);
    let mut assist = ASSIST.lock().unwrap_or_else(PoisonError::into_inner);
    if blocked != 0 || (deep_fire == 0 && cancel == 0) {
        *assist = None;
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
    match assist.get_or_insert_with(Assist::default).apply(read) {
        Give::Own => buttons,
        Give::LetGo => buttons & !ZR,
        Give::CancelPress => buttons | ZR | B,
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
