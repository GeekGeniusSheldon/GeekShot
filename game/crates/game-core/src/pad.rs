//! The controller between the player and the game, for mods: what the player holds each time the game reads the
//! controller, and what the game is to read instead or as well.
//!
//! The game reads the controller through the host (its `nn::hid` reads, on whichever thread reads: the game reads it
//! from its job workers too), and the host records and changes that read itself, under its own sequence counts: this
//! service hands it what the mods want, at the acquire phase (docs/dev/reference/mods-input.md):
//!
//! - a replacement of the whole read (the mods' filters, `input.pad.intercept`) and buttons kept from it (an action's
//!   `consume`): [`set`]. What is set lapses [`SET_LIVE_NS`] after it was set: the acquire phase sets it again every
//!   frame while a mod wants it, so if the phase stops, the player's own controller is back;
//! - buttons held for the game until a time (`input.press`), added to what it reads after the replacement:
//!   [`press`], [`press_set`];
//! - the mouse's movement taken from the game's mouse look while a mod captures the pointer: [`pointer_hold`];
//! - a transform of what the game reads (`input.pad.transform`): its sticks, its motion sensor and the native mouse
//!   camera's motion, at every read, with no frame of delay: [`transform`]. It holds until set again; [`in_play`] is
//!   the moments a transform of play is for.
//!
//! With nothing watched, set or pressed (no mod uses input), the host's read costs one load (host/pad_mods.c).
//!
//! Buttons here are the API's order ([`Button`]); `host_sys::input` turns them into the controller's own bits. The
//! sticks are -1 to 1 an axis, y up.

pub use host_sys::ffi::HosPadTransform as Transform;
pub use host_sys::input::{Device, Motion, Pad, PadRead};

/// How long what [`set`] set holds without being set again (ns of the host's clock).
pub const SET_LIVE_NS: i64 = 250_000_000;

/// How many buttons a pad has.
pub const BUTTONS: u32 = 16;

/// A button, in the mod API's order (its bit in [`Pad::buttons`] is `1 << button as u32`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord)]
pub enum Button {
    /// A.
    A = 0,
    /// B.
    B,
    /// X.
    X,
    /// Y.
    Y,
    /// L.
    L,
    /// R.
    R,
    /// ZL.
    Zl,
    /// ZR.
    Zr,
    /// Plus.
    Plus,
    /// Minus.
    Minus,
    /// The left stick's press.
    Ls,
    /// The right stick's press.
    Rs,
    /// The d-pad's left.
    DpadLeft,
    /// The d-pad's up.
    DpadUp,
    /// The d-pad's right.
    DpadRight,
    /// The d-pad's down.
    DpadDown,
}

impl Button {
    /// Every button, in the API's order.
    pub const ALL: [Button; BUTTONS as usize] = [
        Button::A,
        Button::B,
        Button::X,
        Button::Y,
        Button::L,
        Button::R,
        Button::Zl,
        Button::Zr,
        Button::Plus,
        Button::Minus,
        Button::Ls,
        Button::Rs,
        Button::DpadLeft,
        Button::DpadUp,
        Button::DpadRight,
        Button::DpadDown,
    ];

    /// The button of that number in the API's order, `None` past the last.
    #[must_use]
    pub fn from_index(i: u32) -> Option<Self> {
        Self::ALL.get(i as usize).copied()
    }

    /// Its bit in a pad's buttons.
    #[must_use]
    pub const fn bit(self) -> u32 {
        1 << self as u32
    }
}

/// The input service's watch, and the map cursor's ([`watch_for_map`]): the host records while either wants it.
static WATCH_SERVICE: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);
static WATCH_MAP: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

fn watch_apply() {
    use std::sync::atomic::Ordering::Relaxed;
    host_sys::input::pad_watch(WATCH_SERVICE.load(Relaxed) || WATCH_MAP.load(Relaxed));
}

/// Records (`true`) or stops recording what the player holds at each read (`hos_pad_watch`): the input service's
/// want (the map cursor keeps its own, [`watch_for_map`]).
pub fn watch(on: bool) {
    WATCH_SERVICE.store(on, std::sync::atomic::Ordering::Relaxed);
    watch_apply();
}

/// The map cursor's want of the player's reads ([`crate::map::cursor_want`]): its right stick and A.
pub fn watch_for_map(on: bool) {
    if WATCH_MAP.swap(on, std::sync::atomic::Ordering::Relaxed) != on {
        watch_apply();
    }
}

/// The player's controller at the game's last read since watching, before any mod (`hos_pad_last`): read, not read
/// yet, or torn by reads on other threads (the caller keeps what it had).
#[must_use]
pub fn last() -> PadRead {
    host_sys::input::pad_read()
}

/// The controller's motion as the game is handed it now (`hos_pad_motion`), `None` while it is handed a controller
/// lying still. Any thread.
#[must_use]
pub fn motion() -> Option<Motion> {
    host_sys::input::pad_motion()
}

/// The kind of controller the player plays with (`hos_pad_device`). Any thread.
#[must_use]
pub fn device() -> Device {
    host_sys::input::pad_device()
}

/// What the game reads from now on (`hos_pad_set`): `replace` in place of the player's read, all of it (a
/// replacement is a connected controller; its sticks are held to -1 to 1, a stick that is no number read as 0), and
/// the buttons in `consume` taken away either way. `None` and 0: the player's own.
pub fn set(replace: Option<&Pad>, consume: u32) {
    let pad = replace.map(|p| Pad { connected: 1, buttons: p.buttons & 0xffff, stick: p.stick.map(stick_value) });
    host_sys::input::pad_publish(pad.as_ref(), consume & 0xffff);
}

/// A stick's axis as the game may read it: -1 to 1, 0 for a value that is no number.
fn stick_value(v: f32) -> f32 {
    if v.is_nan() { 0.0 } else { v.clamp(-1.0, 1.0) }
}

/// A button held for the game until `until_ns` (the host's clock), added to what it reads after the replacement: the
/// later of this and what it was held until (`hos_pad_press`).
pub fn press(button: Button, until_ns: i64) {
    host_sys::input::pad_press(button as u32, until_ns, false);
}

/// A button held for the game until exactly `until_ns` (0 or before: not held), as when a mod stops
/// (`hos_pad_press_set`).
pub fn press_set(button: Button, until_ns: i64) {
    host_sys::input::pad_press(button as u32, until_ns.max(0), true);
}

/// What the game reads transformed from now on, at every read (`hos_pad_transform`): `None` (or the identity), as
/// read. It holds until set again: the caller hands it over when it changes, not every frame.
pub fn transform(t: Option<&Transform>) {
    host_sys::input::pad_transform(t.filter(|t| **t != Transform::default()));
}

/// Whether Link is in play: his update ran in the last quarter second, and none of the game's menus (the pause menu,
/// its pages), the title screen, the file select or the ocarina's wait for its notes is up. A transform of play's
/// (`input.pad.transform`'s `when: "play"`) applies then and only then, so the screens drawn over the world (the pause
/// menu, the title, the ocarina's staff) keep their own left and right.
#[must_use]
pub fn in_play() -> bool {
    // (his update's own record, `game_player_seen`: a fake game's is its thread's)
    let updated =
        crate::player::seen_ns().is_some_and(|t| host_sys::time::now_ns() - t < crate::session::PLAYER_SEEN_NS);
    play_of(updated, crate::menus::up_now(), crate::menus::title_up(), crate::video::note_wait())
}

/// [`in_play`] of what it reads: Link's update recent, and no game menu, title or ocarina staff up.
fn play_of(updated: bool, menu: bool, title: bool, note_wait: crate::video::NoteWait) -> bool {
    updated && !menu && !title && note_wait != crate::video::NoteWait::Buttons
}

/// A mod takes the mouse's movement (`input.pointer.capture`): the game's mouse look leaves it while held
/// (`hos_pointer_hold`).
pub fn pointer_hold(on: bool) {
    host_sys::input::pointer_hold(on);
}

/// The Windows virtual key of a key's name as a keybind gives it (`"F6"`, `"A"`, `"Num1"`, `"Space"`), `None` for a
/// name that is none (`game_pad_key_vk`): the host's table, [`host_sys::input::key_vk`], which its key reads use too.
#[must_use]
pub fn key_vk(name: &str) -> Option<u32> {
    host_sys::input::key_vk(name)
}

#[cfg(test)]
mod tests {
    use super::*;
    use host_sys::fake;

    #[test]
    fn keys_by_name() {
        assert_eq!(key_vk("A"), Some(0x41));
        assert_eq!(key_vk("7"), Some(0x37));
        assert_eq!(key_vk("a"), None, "a letter is upper case");
        assert_eq!(key_vk("F1"), Some(0x70));
        assert_eq!(key_vk("F12"), Some(0x7B));
        assert_eq!(key_vk("F24"), Some(0x87));
        assert_eq!(key_vk("F25"), None);
        assert_eq!(key_vk("F0"), None);
        assert_eq!(key_vk("F1x"), None);
        assert_eq!(key_vk("Num4"), Some(0x64));
        assert_eq!(key_vk("Num*"), Some(0x6A));
        assert_eq!(key_vk("Space"), Some(0x20));
        assert_eq!(key_vk("RAlt"), Some(0xA5));
        assert_eq!(key_vk("/"), Some(0xBF));
        assert_eq!(key_vk(""), None);
        assert_eq!(key_vk("Nothing"), None);
    }

    /// In play: Link's update recent, and none of the screens drawn over the world up (the pause menu and its pages,
    /// the title and the file select, the ocarina's staff waiting for its buttons), each one alone enough to leave it.
    #[test]
    fn in_play_is_link_updated_with_no_menu_title_or_staff_up() {
        use crate::video::NoteWait;
        assert!(play_of(true, false, false, NoteWait::Off));
        assert!(play_of(true, false, false, NoteWait::Other), "a dialogue's wait is no staff of buttons");
        assert!(!play_of(false, false, false, NoteWait::Off), "Link not updated");
        assert!(!play_of(true, true, false, NoteWait::Off), "a game menu up");
        assert!(!play_of(true, false, true, NoteWait::Off), "the title or the file select up");
        assert!(!play_of(true, false, false, NoteWait::Buttons), "the ocarina's staff up");
        // (and what in_play reads: the screens the game noted)
        let _alone = crate::lock(&crate::menus::PAUSE_TESTS);
        crate::menus::forget_screens();
        fake::reset();
        fake::set_now(1);
        crate::player::seen(0);
        assert!(in_play(), "Link updated, nothing up");
        crate::menus::note_screen(crate::layout::menus::PAUSE_SCREEN_VTABLE);
        assert!(!in_play(), "the pause menu up");
        crate::menus::forget_screens();
        crate::menus::note_screen(crate::layout::menus::TITLE_SCREEN_VTABLE);
        assert!(!in_play(), "the title up");
        crate::menus::forget_screens();
        assert!(in_play());
    }

    #[test]
    fn buttons_are_the_apis_order() {
        assert_eq!(Button::from_index(0), Some(Button::A));
        assert_eq!(Button::from_index(15), Some(Button::DpadDown));
        assert_eq!(Button::from_index(16), None);
        for (i, b) in Button::ALL.iter().enumerate() {
            assert_eq!(*b as usize, i);
        }
        assert_eq!(Button::Plus.bit(), 1 << 8);
    }

    #[test]
    fn a_replacement_is_connected_and_its_sticks_held_in_range() {
        fake::reset();
        let p = Pad { connected: 0, buttons: 0x1_0003, stick: [2.0, -3.0, f32::NAN, 0.5] };
        set(Some(&p), Button::B.bit());
        // (the host's record: the HID's bits, A and B being 0 and 1 there too, and sticks of +-32767)
        let (pad, consume) = fake::published_pad().expect("published");
        let host = host_sys::ffi::HosPad { connected: 1, buttons: 0x3, stick: [32767, -32767, 0, 16383] };
        assert_eq!(pad, Some(host));
        assert_eq!(consume, 2);
        set(None, 0);
        assert_eq!(fake::published_pad(), Some((None, 0)), "the player's own back");
    }
}
