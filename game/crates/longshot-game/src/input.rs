//! The game side's hooks of the host's input and frame that are not the control bridge's: the flight shortcut, the
//! frame's numbers and the input movie's game hooks. (The input channel's `!cheat <n>` is `game_live_cheat`,
//! [`crate::cheats`].)

use core::ffi::c_int;
use game_core::debug::{self, movie, movie::Knob};
use std::collections::BTreeMap;
use std::sync::OnceLock;

// ---- input (host/nn_hid.c) ----

/// Whether the Debug tab's flight shortcut may act now: Link in play, no event and none of the game's menus up
/// (`game_core::debug::flight_shortcut_ready`).
#[unsafe(no_mangle)]
pub extern "C" fn game_flight_shortcut_ready() -> c_int {
    c_int::from(game_core::debug::flight_shortcut_ready())
}

/// Whether a screen of the game's menus is up, 1 or 0: its pause menu or a panel's page updated within 200 ms
/// ([`game_core::menus::up_now`]). There the flight cheat takes no buttons (`host/nn_hid.c` `flight_takes_input`) and
/// the free camera neither L, R nor the sticks (`npad_states`): the menu's Back (B with the game's Swap Jump Controls
/// on), page turns and stick are its own. Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_menu_screen_up() -> c_int {
    c_int::from(game_core::menus::up_now())
}

/// The game's Jump button in the controller word (host/nn_hid.c's flight cheat): X, or B with the game's own Swap Jump
/// Controls on (`game_core::controls`). Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_jump_button() -> u64 {
    game_core::controls::button(game_core::controls::Role::Jump)
}

/// The ocarina's note wait as the game's sites left it, for the note controls (`host/nn_hid.c`): 0 none, 1 for the
/// note buttons, 2 another way (the game's own). Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_note_wait() -> c_int {
    c_int::from(game_core::video::note_wait() as u8)
}

/// As [`game_note_wait`], read once a controller read (`oc_notes`): a wait for the buttons that nobody ticked for half
/// a second is over, and a change of the wait is logged. The input thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_note_wait_poll() -> c_int {
    c_int::from(game_core::video::note_wait_poll() as u8)
}

/// The input kind of the last note wait that began (2: the song lesson, whose own note buttons the note controls add
/// to, never replace). Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_note_kind() -> c_int {
    game_core::video::note_kind()
}

/// One controller read for the ocarina's songs (`host/nn_hid.c` `oc_track`): the five note buttons held in the word the
/// game reads, and whether the game listens on the microphone now ([`game_core::ocarina::notes`]). The input thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_ocarina_notes(held: u64, mic: c_int) {
    game_core::ocarina::notes(held, mic != 0);
}

/// Check a keyboard chord before the host translates Space to its ordinary controller binding.
#[unsafe(no_mangle)]
pub extern "C" fn game_pause_page_interactive() -> c_int {
    c_int::from(game_core::menus::pause_pages::active_visit().is_some())
}

/// The native buttons and whether the pause body owns the left stick for this read.
#[repr(C)]
pub struct GameMenuInput {
    buttons: u64,
    consume_left: c_int,
}

/// On the input thread, cancel pending wheel turns when a panel closes and route pause controls to
/// the active page. A playback cancellation can precede this pad, follow it, or both.
/// The stick direction uses the corresponding D-pad bit without changing the native button word.
#[unsafe(no_mangle)]
pub extern "C" fn game_menu_input(
    buttons: u64,
    playback: c_int,
    pause_cancel: c_int,
    left: u64,
    reorder: c_int,
) -> GameMenuInput {
    game_core::menus::buttons(buttons);
    let (buttons, consumed) = game_core::menus::pause_pages::filter_buttons(
        buttons,
        playback != 0,
        pause_cancel,
        left,
        reorder != 0,
        crate::menu_input::has_ui_ticks(),
    );
    let buttons = sysmod_save_slots::newsave::route_buttons(buttons, left);
    GameMenuInput { buttons, consume_left: c_int::from(consumed) }
}

// ---- the frame (host/nn_vi.c, host/hos_thread.c) ----

/// The host's `GetSystemTick` was called (`host/hos_thread.c`), returning to `lr` with `x19` as the caller left it:
/// the game side finds its graphics module at that module's frame-end clock read, for the real-time step. Any game
/// thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_clock_read(lr: u64, x19: u64) {
    game_core::video::clock_read(lr, x19);
}

/// The one return address [`game_clock_read`] looks for: the host compares it inline (once read), and calls only there.
#[unsafe(no_mangle)]
pub extern "C" fn game_clock_read_lr() -> u64 {
    game_core::video::CLOCK_READ_LR
}

/// When a movie player last updated, on the host's clock in nanoseconds (0: none yet): the host's movie pacing
/// (`host/nn_vi.c`'s `fps_refresh`) counts a movie as playing for a quarter second after it. Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_movie_seen_ns() -> i64 {
    game_core::video::movie_seen_ns().unwrap_or(0)
}

/// Whether a menu of the game's is up, 1 or 0: the title screen or the file select ([`game_core::menus::title_up`]),
/// the pause menu or the game over screen ([`game_core::pause::MENU_TYPES`]). The host runs and presents the pause menu
/// and game over at the cap, 60 at least, the display's refresh at most (`host/nn_vi.c`'s `fps_refresh`). Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_menu_up() -> i32 {
    let paused = game_core::pause::types().is_some_and(|held| held & game_core::pause::MENU_TYPES != 0);
    i32::from(paused || game_core::menus::title_up())
}

/// Whether the title screen or the file select is up, 1 or 0 ([`game_core::menus::title_up`]): a movie plays behind it,
/// so the host presents it at 60 a second under any cap (`host/nn_vi.c`'s `fps_refresh`). Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_title_up() -> i32 {
    i32::from(game_core::menus::title_up())
}

/// Whether a loading screen is up, 1 or 0: a map loads ([`game_core::session::loading`]) and the title screen is not up,
/// on which the game's flag stays set. The host presents a loading screen at 60 a second at most (`host/nn_vi.c`'s
/// `present_period`). Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_loading() -> i32 {
    i32::from(game_core::session::loading() && !game_core::menus::title_up())
}

/// The fast-forward multiplier the host wants this frame, in percent: 100 when the Fast-forward trigger is off or not
/// held, else the Fast-forward speed setting (150 to 400). The host calls it once per present, just before
/// `game_presented`, so the real-time step that frame reads the new speed (`game_core::video::set_fast_forward_percent`).
/// The present's thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_set_fast_forward(percent: i32) {
    game_core::video::set_fast_forward_percent(percent);
}

/// The game presented a frame, at `now_ns` on the host's clock, the host pacing at `cap` frames a second (after its
/// own `fps_refresh`): the real-time step's game part (`realtime_step`: the Camera and Game speed rows read, the
/// limiter, the engine's rate and the frame's seconds). The present's thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_presented(now_ns: i64, cap: u32) {
    game_core::video::presented(now_ns, cap);
    // (HOS_TEST_ALLOC_REFUSE's Rust allocation at the 600th present: one atomic add when the switch is off)
    host_sys::alloc::refuse_test();
}

// ---- the input movie (host/input_movie.c) ----

/// The settings an input movie may name by their old `HOS_OPT_*` number: the number to the setting's key, from the
/// native system mods' declarations.
fn legacy_keys() -> &'static BTreeMap<u16, String> {
    static KEYS: OnceLock<BTreeMap<u16, String>> = OnceLock::new();
    KEYS.get_or_init(|| {
        let mut m = BTreeMap::new();
        for man in crate::registry::NATIVE_MODS.iter().map(api::mods::NativeMod::manifest) {
            for d in man.settings.iter() {
                if let Some(n) = d.legacy_id {
                    m.insert(n, d.key.to_string());
                }
            }
        }
        m
    })
}

/// The Debug knob an input movie names by its old number (host/input_movie.c's `MOVIE_OPTION_IDS`), `None` for
/// another.
fn movie_knob(legacy_id: c_int) -> Option<Knob> {
    use sysmod_cheats::settings::legacy;
    match u16::try_from(legacy_id).ok()? {
        legacy::HEARTS => Some(Knob::Hearts),
        legacy::FLIGHT => Some(Knob::Flight),
        legacy::CAMERA => Some(Knob::Camera),
        legacy::SPEED => Some(Knob::Speed),
        _ => None,
    }
}

/// A Debug knob's value as the old renderer answered its number (`menu_heart_protection`, `menu_player_flight`,
/// `menu_free_camera`, `menu_link_speed`): a replay's while it holds it, else the game's now. Damage taken's 55 is no
/// knob since its mod is TypeScript (no `legacyId` of a native mod either): the clean break's movies set it by key.
fn knob_value(knob: Knob) -> c_int {
    if let Some(v) = movie::get(knob) {
        return v;
    }
    let tools = debug::tools_on();
    match knob {
        Knob::Hearts => c_int::from(debug::hearts_protected()),
        Knob::Flight if tools => c_int::from(debug::flight()),
        Knob::Flight => -1,
        Knob::Camera => c_int::from(debug::free_camera()),
        Knob::Speed => debug::speed_percent(),
    }
}

/// A setting's value now by its old number (`HOS_OPT_*`), for an input movie's recording of it: 1 with `*value`, 0 no
/// such setting. The Debug rows a movie holds are answered as the old renderer answered them ([`knob_value`]), so an
/// old recording and a new one hold the same values; another as `game_setting_get` reads it.
///
/// # Safety
///
/// `value` null or writable for one `int`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_movie_setting_value(legacy_id: c_int, value: *mut c_int) -> c_int {
    let v = if let Some(knob) = movie_knob(legacy_id) {
        knob_value(knob)
    } else {
        let Some(key) = u16::try_from(legacy_id).ok().and_then(|n| legacy_keys().get(&n)) else { return 0 };
        let Some(v) = crate::menu::get(key) else { return 0 };
        v
    };
    if !value.is_null() {
        // SAFETY: the caller's contract: one int.
        unsafe { *value = v };
    }
    1
}

/// A setting a movie recorded by its old number (`HOS_OPT_*`): 1 set, 0 no such setting. The Debug rows it holds
/// are given to the game as the knobs' values for the rest of the run (`game_core::debug::movie`), over the rows, without
/// touching the player's settings or asking for the replaying run's Debug tools, as the old replay answered them;
/// another is set by key as the menu sets it (at the next acquire phase).
#[unsafe(no_mangle)]
pub extern "C" fn game_movie_setting(legacy_id: c_int, value: c_int) -> c_int {
    // (the old option 34 is the Cheats mod's command, not a setting)
    if u16::try_from(legacy_id).ok().and_then(sysmod_cheats::command::by_legacy_id).is_some() {
        return crate::cheats::run_action(value);
    }
    if let Some(knob) = movie_knob(legacy_id) {
        movie::set(knob, Some(value));
        return 1;
    }
    let Some(key) = u16::try_from(legacy_id).ok().and_then(|n| legacy_keys().get(&n)) else { return 0 };
    c_int::from(crate::menu::set(key, value))
}

#[cfg(test)]
mod tests {
    use super::*;
    use game_core::debug;

    /// host/nn_hid.c's flight cheat takes off, lands and climbs on what this answers: the game's Jump, X, or B with
    /// its Swap Jump Controls on.
    #[test]
    fn the_flight_s_jump_is_the_game_s_with_its_swap_jump_controls() {
        use game_core::controls::{B, X};
        use host_sys::fake;
        let game = |swapped: Option<bool>| {
            fake::reset();
            game_core::locations::fake::reset();
            if let Some(on) = swapped {
                let swap = game_core::flags::hash(b"OptionData.IsChangeJumpButton");
                game_core::flags::fake_bools(0x8010_0000, &[(swap, on)]);
            }
        };
        game(Some(false));
        assert_eq!(game_jump_button(), X, "the swap off");
        game(Some(true));
        assert_eq!(game_jump_button(), B, "the swap on");
        game(None);
        assert_eq!(game_jump_button(), X, "no game data: the game's own layout");
    }

    fn value(legacy_id: c_int) -> Option<c_int> {
        let mut v = 0;
        // SAFETY: test: a local int.
        (unsafe { game_movie_setting_value(legacy_id, &raw mut v) } == 1).then_some(v)
    }

    /// An input movie names the Debug rows by their old numbers with the values the old renderer answered for them
    /// (host/input_movie.c's MOVIE_OPTION_IDS): 36 Link's speed in percent, 32 and 33 -1 while untouched or the tools
    /// off. A replay holds them for the run, whatever the replaying run's rows and Debug tools; a recording takes
    /// them as the game has them. (One test: the knobs are the process's.)
    #[test]
    fn an_old_movies_debug_rows_are_its_values_for_the_run() {
        debug::set_tools_on(false);
        debug::set_heart_protection(false);
        debug::set_flight(false);
        debug::set_free_camera(false);
        debug::set_speed_percent(100);
        // (every recording's first frame has the five: 55, Damage taken's, is refused now)
        assert_eq!(game_movie_setting(36, 100), 1);
        assert_eq!(debug::speed_percent(), 100, "36 is a percent: 100 is Link's own speed, not the 3x choice");
        assert_eq!(game_movie_setting(32, -1), 1);
        assert!(!debug::hearts_protected(), "-1: heart protection untouched, the run's own");
        assert_eq!(game_movie_setting(33, -1), 1);
        assert!(!debug::flight(), "-1: the tools were off, no flight");
        assert_eq!(game_movie_setting(35, 0), 1);
        assert_eq!(game_movie_setting(55, 1), 0, "Damage taken's old number: no setting since its mod is TypeScript");
        // (and later frames' changes, the replaying run's tools still off)
        assert_eq!(game_movie_setting(36, 200), 1);
        assert_eq!(debug::speed_percent(), 200);
        assert_eq!(game_movie_setting(33, 1), 1);
        assert!(debug::flight());
        assert_eq!(game_movie_setting(35, 1), 1);
        assert!(debug::free_camera());
        assert_eq!(game_movie_setting(32, 1), 1);
        assert!(debug::hearts_protected());
        // (what a recording of this run takes: the same values back, so the replay's own recording matches it)
        assert_eq!([32, 33, 35, 36, 55].map(value), [Some(1), Some(1), Some(1), Some(200), None]);
        assert_eq!(game_movie_setting(33, -1), 1);
        assert_eq!(value(33), Some(-1), "flight off as the old renderer answered it with the tools off");
        movie::clear();
        assert_eq!(value(36), Some(100), "the replay gone: the row's again");
    }
}
