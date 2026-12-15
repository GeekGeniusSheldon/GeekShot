//! The controls' inputs as the Insert menu's Controls grid reads and binds them: the game's bindings (`longshot-game`'s
//! `binds`, `game.h`'s `game_binding`, `game_rebind_control`, `game_binding_is_default`) and the host's button prompts
//! face (`host/prompts.c` `hos_prompts_face`). A control is its `bind_<name>` setting (`game/mods/controls/mod.toml`),
//! its button the host's number for it (`HOS_SW_*`, then `HOS_KEY_*`: [`NAMES`]' order). The names of the inputs are
//! the old Controls page's (`gpu/vk/settings/` `pad_name`, `key_name`), in English: keys of the menu's translations.

/// The controls by their host number, each its setting's name after `bind_` (the one table: `binds`).
pub use binds::NAMES;

/// The controls' names by host number, as the Controls page names them (each its setting's label).
pub const LABELS: [&str; 32] = [
    "A",
    "B",
    "X",
    "Y",
    "Left stick press",
    "Right stick press",
    "L",
    "R",
    "ZL",
    "ZR",
    "Plus",
    "Minus",
    "D-pad left",
    "D-pad up",
    "D-pad right",
    "D-pad down",
    "Move forward",
    "Move back",
    "Move left",
    "Move right",
    "Camera up",
    "Camera down",
    "Camera left",
    "Camera right",
    "Ocarina note (L)",
    "Ocarina note (R)",
    "Ocarina note (A)",
    "Ocarina note (Y)",
    "Ocarina note (X)",
    "Walk",
    "Toggle HUD",
    "Sprint",
];

/// Whether a control takes gamepad inputs: all but the stick's and the camera's directions and Walk (keys only).
#[must_use]
pub fn has_pad(button: i32) -> bool {
    (0..32).contains(&button) && !(16..=23).contains(&button) && button != 29
}

/// Whether a control has a Toggle column: the Switch's buttons but Plus and Minus, and Sprint.
#[must_use]
pub fn has_toggle(button: i32) -> bool {
    ((0..16).contains(&button) && button != 10 && button != 11) || button == SPRINT
}

/// Sprint's host number (`HOS_KEY_SPRINT`): its Toggle is on by default, the buttons' off.
pub const SPRINT: i32 = 31;

/// The gamepad's inputs a control can take (`HOS_PAD_N`): 0 to `PAD_N - 1`.
pub const PAD_N: i32 = 21;
/// The first paddle (`HOS_PAD_RPADDLE1`).
pub const PADDLE: i32 = 17;
/// The keyboard's prompts (`HOS_PROMPT_KEYBOARD`): no controller of its own.
const PROMPT_KEYBOARD: i32 = 5;

/// A set of inputs (`HOS_BIND_*`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Set {
    /// The gamepad's (`HOS_BIND_PAD`): a `HOS_PAD_*` code, -1 none.
    Pad = 0,
    /// The keyboard's and the mouse's (`HOS_BIND_KEY`): a Windows key code, 0 none.
    Key = 1,
}
/// `HOS_REBIND_PROBE`: only the conflicts are reported.
const REBIND_PROBE: u64 = 1 << 62;

/// The host number of the control `key` (`bind_jump`'s `jump`), `None` for one that is not a control.
#[must_use]
pub fn button_of(key: &str) -> Option<i32> {
    let name = key.strip_prefix("bind_")?;
    NAMES.iter().position(|n| *n == name).and_then(|i| i32::try_from(i).ok())
}

/// The name of a control's host number, its setting's after `bind_`.
#[must_use]
pub fn name_of(button: i32) -> Option<&'static str> {
    usize::try_from(button).ok().and_then(|i| NAMES.get(i)).copied()
}

/// The input bound to a control's slot (0 or 1): a gamepad's code (-1 none), a key's (0 none).
#[must_use]
pub fn binding(set: Set, button: i32, slot: i32) -> i32 {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: the game's own reader, any value allowed (out of range: none).
        unsafe { ffi::game_binding(set as i32, button, slot) }
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.binds.get(&(set as i32, button, slot)).copied()).unwrap_or(match set {
            Set::Pad => -1,
            Set::Key => 0,
        })
    }
}

/// A gamepad slot's input for the chords' faces and controls: [`binding`]'s, but in the fake a slot no test bound is
/// at its default (the Switch's own layout), as the game's table starts.
fn pad_slot(button: usize, slot: usize) -> i32 {
    let (b, s) = (i32::try_from(button).unwrap_or(-1), i32::try_from(slot).unwrap_or(-1));
    #[cfg(feature = "fake")]
    if fake::with(|f| !f.binds.contains_key(&(Set::Pad as i32, b, s))) {
        return binds::Table::default().binding(binds::Set::Pad, button, slot);
    }
    binding(Set::Pad, b, s)
}

/// A control's gamepad input (its first slot's, else its second's; -1 none), as [`faces`] reads them.
#[cfg(feature = "fake")]
pub(crate) fn pad_input(control: usize) -> i32 {
    [pad_slot(control, 0), pad_slot(control, 1)].into_iter().find(|&p| p >= 0).unwrap_or(-1)
}

/// Every control's gamepad inputs (`HOS_PAD_*`, -1 none), by control (`HOS_SW_*`, then the game's own) and slot, from
/// one read of the bindings the game published (`game_binds_read`): what the chords resolve against, so an edit made
/// between two slots' reads never shows an input on two controls or on none.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct PadSlots(pub [[i32; 2]; binds::N]);

impl PadSlots {
    /// The bindings now.
    #[must_use]
    pub fn now() -> Self {
        #[cfg(not(feature = "fake"))]
        {
            let mut b =
                ffi::GameBinds { pad: [[-1; 2]; 32], key: [[0; 2]; 32], sprint_resets: 0, sprint: 0, sprint_toggle: 0 };
            // SAFETY: b lives for the call and is a whole GameBinds (game/game.h).
            unsafe { ffi::game_binds_read(&raw mut b) };
            Self(b.pad.map(|s| s.map(i32::from)))
        }
        #[cfg(feature = "fake")]
        {
            Self(std::array::from_fn(|c| [pad_slot(c, 0), pad_slot(c, 1)]))
        }
    }

    fn slot(&self, control: usize, slot: usize) -> i32 {
        self.0.get(control).and_then(|s| s.get(slot)).copied().unwrap_or(-1)
    }

    /// Where the game's A, B, X and Y are (`binds::Table::faces`): what a chord's `a`, `b`, `x` and `y` name.
    #[must_use]
    pub fn faces(&self) -> binds::chord::Faces {
        binds::faces_of(|c, s| self.slot(c, s))
    }

    /// The Switch's buttons the gamepads' inputs `raw` (`hos_pad_raw`'s bits) press, a bit each in the HID's order
    /// (`binds::Table::controls_pressed`).
    #[must_use]
    pub fn controls_pressed(&self, raw: u32) -> u32 {
        binds::controls_pressed_of(raw, |c, s| self.slot(c, s))
    }

    /// The gamepad inputs that press the Switch's buttons `hid` (a bit each in the HID's order): each one's first
    /// input, else its second. What a game's word given by a replay or the control bridge holds of the controller.
    #[must_use]
    pub fn inputs_pressing(&self, hid: u32) -> u32 {
        (0..binds::SWITCH_N)
            .filter(|c| hid >> c & 1 != 0)
            .filter_map(|c| [self.slot(c, 0), self.slot(c, 1)].into_iter().find(|&p| (0..32).contains(&p)))
            .fold(0, |all, p| all | 1u32 << p)
    }
}

/// Where the game's A, B, X and Y are now ([`PadSlots::faces`]): what a chord's `a`, `b`, `x` and `y` name.
#[must_use]
pub fn faces() -> binds::chord::Faces {
    PadSlots::now().faces()
}

/// Moves on when the bindings change.
#[must_use]
pub fn generation() -> u32 {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: the game's own reader.
        unsafe { ffi::game_binds_generation() }
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.generation)
    }
}

/// Whether a control's inputs are its defaults.
#[must_use]
pub fn is_default(button: i32) -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: the game's own reader, any value allowed.
        unsafe { ffi::game_binding_is_default(button) != 0 }
    }
    #[cfg(feature = "fake")]
    {
        !fake::with(|f| f.changed.contains(&button))
    }
}

/// The controls (a bit each, by host number) that use `code` already, which binding it to a control's slot would take
/// it from; 0 none (or an input the slot cannot take).
#[must_use]
pub fn conflicts(set: Set, button: i32, slot: i32, code: i32) -> u64 {
    #[cfg(not(feature = "fake"))]
    {
        let mut out = 0u64;
        // SAFETY: out lives for the call; PROBE changes nothing.
        unsafe { ffi::game_rebind_control(set as i32, button, slot, code, REBIND_PROBE, &raw mut out) };
        out
    }
    #[cfg(feature = "fake")]
    {
        let _ = (REBIND_PROBE, slot);
        fake::with(|f| {
            f.binds
                .iter()
                .filter(|((s, b, _), c)| *s == set as i32 && *b != button && **c == code)
                .fold(0u64, |m, ((_, b, _), _)| {
                    u32::try_from(*b).ok().and_then(|b| 1u64.checked_shl(b)).map_or(m, |bit| m | bit)
                })
        })
    }
}

/// A binding's slots and the values that name them (the Controls grid's): slot 0 and 1 the gamepad's,
/// 2 and 3 the keys, 4 the Toggle.
pub mod slot {
    /// The gamepad's first and second inputs.
    pub const PAD: [u16; 2] = [0, 1];
    /// The first and second keys.
    pub const KEY: [u16; 2] = [2, 3];
    /// The Toggle (a code: 0 off, 1 on).
    pub const TOGGLE: u16 = 4;
    /// Or'd into a value: the question to ask first when another control uses the input.
    pub const ASK: i32 = 1 << 25;
    /// Or'd into a value: the player said Rebind.
    pub const SWAP: i32 = 1 << 24;

    /// The value that binds `code` to `slot` (`None`: clears the slot).
    #[must_use]
    pub fn value(slot: u16, code: Option<u16>) -> i32 {
        (i32::from(slot) << 16) | i32::from(code.unwrap_or(0xFFFF))
    }
}

/// `HOS_REBIND_ONE_KEY`: a key binds that slot alone.
const REBIND_ONE_KEY: u64 = 1 << 61;
/// `HOS_REBIND_SWAP`: each control that used the input gets the slot's old one.
const REBIND_SWAP: u64 = 1 << 63;

/// What a bind did: bound, refused (an input the slot cannot take), or in use by others (nothing changed: ask first).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Bound {
    /// Bound.
    Done,
    /// An input this slot cannot take.
    Refused,
    /// Another control uses it: nothing changed.
    Taken,
}

/// `code` bound to a control's `slot` (0 or 1 of its set) when no other control uses it, or `swap` (the player said
/// Rebind): each that did gets the slot's old input, as the Controls page's `binding_take` did. `None` clears the slot.
#[must_use]
pub fn bind(set: Set, button: i32, slot: i32, code: Option<i32>, swap: bool) -> Bound {
    let Some(code) = code.filter(|c| match set {
        Set::Pad => *c >= 0,
        Set::Key => *c > 0,
    }) else {
        clear(set, button, slot);
        return Bound::Done;
    };
    let one = if set == Set::Key { REBIND_ONE_KEY } else { 0 };
    let (done, conflicts) = rebind(set, button, slot, code, one);
    if done {
        return Bound::Done;
    }
    if conflicts == 0 {
        return Bound::Refused;
    }
    if !swap {
        return Bound::Taken;
    }
    if rebind(set, button, slot, code, conflicts | one | REBIND_SWAP).0 { Bound::Done } else { Bound::Taken }
}

/// A control's inputs back to its defaults, its gamepad's and its keys' (`game_binding_reset`: the Controls grid's Reset
/// on its row); an input another control holds moves as a rebind moves it.
pub fn reset(button: i32) {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: the game checks the button.
        unsafe { ffi::game_binding_reset(button) };
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| {
            f.binds.retain(|(_, b, _), _| *b != button);
            f.changed.remove(&button);
        });
    }
}

/// `game_rebind_control`: whether it bound, and the controls that use the input.
fn rebind(set: Set, button: i32, slot: i32, code: i32, approved: u64) -> (bool, u64) {
    #[cfg(not(feature = "fake"))]
    {
        let mut out = 0u64;
        // SAFETY: out lives for the call; the game checks every value.
        let done = unsafe { ffi::game_rebind_control(set as i32, button, slot, code, approved, &raw mut out) } != 0;
        (done, out)
    }
    #[cfg(feature = "fake")]
    {
        let c = conflicts(set, button, slot, code);
        let mine = approved & !(REBIND_ONE_KEY | REBIND_SWAP | REBIND_PROBE);
        if c != 0 && c != mine {
            return (false, c);
        }
        fake::with(|f| {
            // (the others lose it; Rebind gives them the slot's old one)
            let old = f.binds.get(&(set as i32, button, slot)).copied();
            for v in f.binds.iter_mut().filter(|((s, b, _), v)| *s == set as i32 && *b != button && **v == code) {
                *v.1 = if approved & REBIND_SWAP != 0 { old.unwrap_or(-1) } else { -1 };
            }
            f.binds.insert((set as i32, button, slot), code);
            f.changed.insert(button);
        });
        (true, c)
    }
}

/// A control's slot cleared (`game_bind` with no input).
fn clear(set: Set, button: i32, slot: i32) {
    let none = if set == Set::Pad { -1 } else { 0 };
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: the game's own entry, any value allowed.
        unsafe { ffi::game_bind(set as i32, button, slot, none) };
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.binds.insert((set as i32, button, slot), none));
    }
}

/// The controller whose names the gamepad's inputs take (`HOS_PROMPT_*`): the Button prompts setting's (`prompts`: 0
/// Auto, else its controller + 1), Auto the face the host shows; -1 none known (by their places).
#[must_use]
pub fn prompt_face(prompts: i64) -> i32 {
    if prompts > 0 {
        return i32::try_from(prompts - 1).unwrap_or(-1);
    }
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: the host's own reader.
        unsafe { ffi::hos_prompts_face() }
    }
    #[cfg(feature = "fake")]
    {
        -1
    }
}

/// Whether the controller used last is a Switch 2 Pro Controller.
#[must_use]
pub fn switch2_pro_used() -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: the host reads its controller snapshot under a lock.
        unsafe { ffi::hos_sdl_pad_used_is_switch2_pro() != 0 }
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.switch2_pro)
    }
}

/// A gamepad input's name on the prompt `face` ([`prompt_face`]), else by its place; `"None"` for none.
/// The paddles are named for the controller used last ([`switch2_pro_used`]), not for `face`.
#[must_use]
pub fn pad_name(code: i32, face: i32, switch2_pro: bool) -> &'static str {
    const PADDLES: [&str; 4] = ["R4", "L4", "R5", "L5"];
    // (a Switch 2 Pro Controller's back buttons, as the Controller menu button row names them; it has no second pair)
    const SWITCH_PADDLES: [&str; 4] = ["GR", "GL", "R5", "L5"];
    const BY: [[&str; 17]; 6] = [
        [
            "Bottom button",
            "Right button",
            "Left button",
            "Top button",
            "Select / Back",
            "Home",
            "Start",
            "L3",
            "R3",
            "L1 / LB",
            "R1 / RB",
            "D-pad up",
            "D-pad down",
            "D-pad left",
            "D-pad right",
            "L2 / LT",
            "R2 / RT",
        ],
        [
            "B",
            "A",
            "Y",
            "X",
            "Minus",
            "Home",
            "Plus",
            "L3",
            "R3",
            "L",
            "R",
            "D-pad up",
            "D-pad down",
            "D-pad left",
            "D-pad right",
            "ZL",
            "ZR",
        ],
        [
            "A",
            "B",
            "X",
            "Y",
            "View",
            "Xbox",
            "Menu",
            "L3",
            "R3",
            "LB",
            "RB",
            "D-pad up",
            "D-pad down",
            "D-pad left",
            "D-pad right",
            "LT",
            "RT",
        ],
        [
            "Cross",
            "Circle",
            "Square",
            "Triangle",
            "Share",
            "PS",
            "Options",
            "L3",
            "R3",
            "L1",
            "R1",
            "D-pad up",
            "D-pad down",
            "D-pad left",
            "D-pad right",
            "L2",
            "R2",
        ],
        [
            "Cross",
            "Circle",
            "Square",
            "Triangle",
            "Create",
            "PS",
            "Options",
            "L3",
            "R3",
            "L1",
            "R1",
            "D-pad up",
            "D-pad down",
            "D-pad left",
            "D-pad right",
            "L2",
            "R2",
        ],
        [
            "A",
            "B",
            "X",
            "Y",
            "View",
            "Steam",
            "Menu",
            "L3",
            "R3",
            "L1",
            "R1",
            "D-pad up",
            "D-pad down",
            "D-pad left",
            "D-pad right",
            "L2",
            "R2",
        ],
    ];
    if !(0..PAD_N).contains(&code) {
        return "None";
    }
    if code >= PADDLE {
        let names = if switch2_pro { SWITCH_PADDLES } else { PADDLES };
        return usize::try_from(code - PADDLE).ok().and_then(|i| names.get(i)).copied().unwrap_or("None");
    }
    let row = if (0..PROMPT_KEYBOARD).contains(&face) { usize::try_from(face + 1).unwrap_or(0) } else { 0 };
    usize::try_from(code).ok().and_then(|i| BY[row].get(i)).copied().unwrap_or("None")
}

/// A key's name as the Controls grid shows it (`"F7"`, `"Page Up"`, `"Left click"`), `None` for a key with no name of
/// its own (shown `Key %d`, its number): `key_names::shown`, the one table.
#[must_use]
pub fn key_name(vk: i32) -> Option<String> {
    key_names::shown(u16::try_from(vk).ok()?)
}

#[cfg(not(feature = "fake"))]
mod ffi {
    /// The bindings as the game publishes them (game/game.h `GameBinds`, longshot-game's binds.rs).
    #[repr(C)]
    pub struct GameBinds {
        pub pad: [[i8; 2]; 32],
        pub key: [[u8; 2]; 32],
        pub sprint_resets: u32,
        pub sprint: u8,
        pub sprint_toggle: u8,
    }
    const _: () = assert!(size_of::<GameBinds>() == 136);

    unsafe extern "C" {
        pub fn game_binds_generation() -> u32;
        pub fn game_binds_read(out: *mut GameBinds);
        pub fn game_binding(set: i32, button: i32, slot: i32) -> i32;
        pub fn game_binding_is_default(button: i32) -> i32;
        pub fn game_binding_reset(button: i32);
        pub fn game_rebind_control(
            set: i32,
            button: i32,
            slot: i32,
            code: i32,
            approved: u64,
            conflicts: *mut u64,
        ) -> i32;
        pub fn hos_prompts_face() -> i32;
        pub fn hos_sdl_pad_used_is_switch2_pro() -> i32;
        pub fn game_bind(set: i32, button: i32, slot: i32, code: i32);
    }
}

/// (the stand-in host) The controls' inputs a test gives.
#[cfg(feature = "fake")]
pub mod fake {
    use std::cell::RefCell;
    use std::collections::{BTreeMap, BTreeSet};

    use super::Set;

    #[derive(Default)]
    pub(super) struct Binds {
        pub(super) binds: BTreeMap<(i32, i32, i32), i32>,
        pub(super) changed: BTreeSet<i32>,
        pub(super) generation: u32,
        pub(super) switch2_pro: bool,
    }

    thread_local! {
        static BINDS: RefCell<Binds> = RefCell::new(Binds::default());
    }

    pub(super) fn with<R>(f: impl FnOnce(&mut Binds) -> R) -> R {
        BINDS.with(|b| f(&mut b.borrow_mut()))
    }

    /// The controller used last is a Switch 2 Pro Controller, or another.
    pub fn use_switch2_pro(yes: bool) {
        with(|b| b.switch2_pro = yes);
    }

    /// No control has inputs, every one at its defaults.
    pub fn reset() {
        with(|b| *b = Binds::default());
    }

    /// The bindings moved.
    pub fn moved() {
        with(|b| b.generation = b.generation.wrapping_add(1));
    }

    /// A control's slot bound to `code`.
    pub fn bind(set: Set, button: i32, slot: i32, code: i32) {
        with(|b| b.binds.insert((set as i32, button, slot), code));
    }

    /// Whether a control's inputs are its defaults (true until said).
    pub fn set_default(button: i32, default: bool) {
        with(|b| if default { b.changed.remove(&button) } else { b.changed.insert(button) });
    }
}

#[cfg(all(test, feature = "fake"))]
mod tests {
    use super::*;

    #[test]
    fn controls_and_names_are_the_old_pages() {
        assert_eq!(button_of("bind_sprint"), Some(SPRINT));
        assert!(has_pad(SPRINT) && !has_pad(button_of("bind_walk").expect("walk")));
        assert!(has_toggle(0) && !has_toggle(10) && has_toggle(SPRINT) && !has_toggle(30));
        assert_eq!(LABELS[usize::try_from(button_of("bind_ls").expect("ls")).expect("i")], "Left stick press");
        assert_eq!(button_of("bind_jump"), None);
        assert_eq!(name_of(4), Some("ls"));
        assert_eq!(pad_name(0, -1, false), "Bottom button");
        assert_eq!(pad_name(0, 0, true), "B", "the Switch's");
        assert_eq!(pad_name(15, 2, false), "L2", "a PlayStation 4's");
        assert_eq!((pad_name(17, 0, true), pad_name(18, 0, true)), ("GR", "GL"));
        assert_eq!((pad_name(17, 1, true), pad_name(18, 1, true)), ("GR", "GL"), "Pro Controller with Xbox prompts");
        assert_eq!((pad_name(17, 0, false), pad_name(18, 0, false)), ("R4", "L4"), "Xbox Elite with Switch prompts");
        assert_eq!(pad_name(18, -1, false), "L4", "no controller known: a paddle's usual name");
        assert_eq!((pad_name(19, 0, true), pad_name(20, 0, true)), ("R5", "L5"), "a second pair");
        assert_eq!(pad_name(-1, 1, false), "None");
        assert_eq!(pad_name(0, PROMPT_KEYBOARD, false), "Bottom button", "the keyboard's: by place");
        assert_eq!(key_name(0x76).as_deref(), Some("F7"));
        assert_eq!(key_name(0x21).as_deref(), Some("Page Up"));
        assert_eq!(key_name(0x63).as_deref(), Some("Num 3"));
        assert_eq!(key_name(0xFF), None);
    }
}
