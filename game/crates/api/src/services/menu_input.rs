//! Whether the Insert menu is open, and every way it opens and closes: its keys (F1, Insert, and Esc where the Menu
//! shortcut row says), the controller's menu button (Home, a back button or the touchpad), Select with Start, the
//! hosted page's Back and `@close`, the restart question that holds a close, a mod's permission prompt, a mod's debug
//! page, the compact key and the test runs' script (`RX_VK_MENU_SCRIPT`). The renderer knows no menu: it asks what the
//! UI hosts and which keys are the game's ([`Menu::begin`]), hands over the present's input ([`Menu::present`]) and the
//! UI's answer ([`Menu::presented`]).
//!
//! One state behind one `Mutex` ([`with`]): the renderer's presents come one at a time (its present lock), the game's
//! thread asks to hold or close it and reads whether it is open, the control bridge's reads its status. Nothing under
//! the lock calls back into any of them.

use std::sync::{Mutex, PoisonError};

/// The UI's output flags this reads (`game_ui::input::out`, `gpu/vk/ui_draw.h` `MKW_UI_OUT_*`).
pub mod out {
    /// A window of the UI has the focus.
    pub const FOCUS: u32 = 1;
    /// A text field is typed into.
    pub const TEXT: u32 = 2;
    /// The focused window leaves the game its keys.
    pub const PASS_INPUT: u32 = 4;
    /// A Keybind listens.
    pub const LISTENS: u32 = 2048;
    /// The Keybind listening is a pad's: the controller's buttons are its own.
    pub const LISTENS_PAD: u32 = 4096;
}

/// `game_ui::input::nav`.
pub mod nav {
    /// Up.
    pub const UP: u32 = 1;
    /// Down.
    pub const DOWN: u32 = 2;
    /// Left.
    pub const LEFT: u32 = 4;
    /// Right.
    pub const RIGHT: u32 = 8;
    /// Confirm.
    pub const CONFIRM: u32 = 16;
    /// Back.
    pub const BACK: u32 = 32;
    /// The tab before.
    pub const TAB_PREV: u32 = 64;
    /// The tab after.
    pub const TAB_NEXT: u32 = 128;
    /// The compact menu, or the full one.
    pub const COMPACT: u32 = 512;
}

/// The gamepad's buttons by position (`gpu/vk/vk_api.h` `HOS_PAD_*`), as bits of `hos_pad_raw`.
pub mod pad {
    /// The bottom face button.
    pub const SOUTH: i32 = 0;
    /// The right one.
    pub const EAST: i32 = 1;
    /// The left one.
    pub const WEST: i32 = 2;
    /// The top one.
    pub const NORTH: i32 = 3;
    /// Select.
    pub const BACK: i32 = 4;
    /// Home.
    pub const GUIDE: i32 = 5;
    /// Start.
    pub const START: i32 = 6;
    /// The left stick's press.
    pub const LSTICK: i32 = 7;
    /// The right stick's press.
    pub const RSTICK: i32 = 8;
    /// The left shoulder button.
    pub const LSHOULDER: i32 = 9;
    /// The right shoulder button.
    pub const RSHOULDER: i32 = 10;
    /// The right paddle.
    pub const RPADDLE1: i32 = 17;
    /// The left paddle.
    pub const LPADDLE1: i32 = 18;
    /// A DualShock 4's or DualSense's touchpad click.
    pub const TOUCHPAD: i32 = 31;
}

/// Windows virtual-key codes.
pub mod vk {
    /// Esc.
    pub const ESCAPE: u16 = 0x1B;
    /// Insert.
    pub const INSERT: u16 = 0x2D;
    /// F1.
    pub const F1: u16 = 0x70;
}

/// The keys besides F1, Insert and Esc that are the menu's: the arrows, Enter, Delete, Backspace, Q, R, Tab, Page Up,
/// Page Down, Home, End and F10.
pub const LIST_KEYS: [u16; 15] =
    [0x26, 0x28, 0x25, 0x27, 0x0D, 0x2E, 0x08, 0x51, 0x52, 0x09, 0x21, 0x22, 0x24, 0x23, 0x79];

/// [`LIST_KEYS`] on the Keyboard layout's keyboard: the tab keys at Q's and R's places (`places` as [`menu_uses`]'s).
#[must_use]
pub fn list_keys(places: [u8; 6]) -> [u16; 15] {
    let at = |c: u16, p: u8| if p == 0 { c } else { u16::from(p) };
    LIST_KEYS.map(|k| match k {
        0x51 => at(k, places[4]),
        0x52 => at(k, places[5]),
        _ => k,
    })
}
/// The controller's inputs the open menu moves by: the face buttons, the shoulders and triggers, and the D-pad
/// (`HOS_PAD_LSHOULDER` to `HOS_PAD_RTRIGGER`). An Open menu chord of one of them alone does not close the menu, so the
/// menu still has it (Confirm bound to Open menu would close the menu before its row could be chosen).
const MENU_BUTTONS: u32 = 0b1111 | 0xFF << pad::LSHOULDER;

/// `MKW_VK_KEY_PRESS_BRIDGE`: a press the control bridge sent, taken whatever has the desktop's focus.
const PRESS_BRIDGE: i32 = 2;
/// The hosted page of the menu.
pub const MENU_MOD: &str = "system/menu";

/// Which gamepad buttons confirm and go back, by the positions the Switch's A and B are bound to (`-1` none): the menu
/// answers to A and B as the game does. A binding it cannot use (none, or not a face button) falls back to the bottom
/// button confirming and the right one going back.
#[must_use]
pub fn confirm_back(a: i32, b: i32) -> (i32, i32) {
    let face = |p: i32| (pad::SOUTH..=pad::NORTH).contains(&p);
    let confirm = if face(a) { a } else { pad::SOUTH };
    let back = if face(b) && b != confirm {
        b
    } else if confirm == pad::EAST {
        pad::SOUTH
    } else {
        pad::EAST
    };
    (confirm, back)
}

/// Menu-only physical face choices (0 follows bindings; 1..=4 are south,
/// east, west, north). An explicit choice takes priority over a default.
#[must_use]
pub fn menu_face_buttons(a: i32, b: i32, confirm_choice: i32, back_choice: i32) -> (i32, i32) {
    let choice = |value| (1..=4).contains(&value).then(|| value - 1);
    let chosen_confirm = choice(confirm_choice);
    let chosen_back = choice(back_choice);
    let confirm = chosen_confirm.unwrap_or_else(|| confirm_back(a, b).0);
    let back = chosen_back.unwrap_or_else(|| confirm_back(confirm, b).1);
    if confirm != back {
        (confirm, back)
    } else if chosen_confirm.is_none() && chosen_back.is_some() {
        (if back == pad::SOUTH { pad::EAST } else { pad::SOUTH }, back)
    } else {
        confirm_back(confirm, back)
    }
}

/// The button that pastes into a text field: the top face button, else the first of the left, the right and the bottom
/// that neither confirms nor goes back.
fn paste_button(confirm: i32, back: i32) -> i32 {
    [pad::NORTH, pad::WEST, pad::EAST, pad::SOUTH]
        .into_iter()
        .find(|&p| p != confirm && p != back)
        .unwrap_or(pad::NORTH)
}

/// The button that makes the menu compact and full again: the one Y is printed on (a Nintendo pad's left one, any
/// other's top one), or a spare one where it confirms or goes back.
#[must_use]
pub fn compact_button(nintendo: bool, confirm: i32, back: i32) -> i32 {
    let y = if nintendo { pad::WEST } else { pad::NORTH };
    if y != confirm && y != back { y } else { paste_button(confirm, back) }
}

/// Whether the menu has a job of its own for the virtual key `key`: the Compact menu key bound to one keeps that job and
/// makes nothing compact, so the menu is never left without a way to move, choose or close. `places`: the keys at a US
/// keyboard's W, A, S, D, Q and R places on the Keyboard layout's keyboard (0: that letter), the menu's moves and tabs.
#[must_use]
pub fn menu_uses(key: i32, places: [u8; 6]) -> bool {
    matches!(key, 0x01 | 0x08 | 0x09 | 0x0D | 0x1B | 0x20..=0x28 | 0x2D | 0x2E | 0x70)
        || b"WASDQR".iter().zip(places).any(|(&c, p)| i32::from(if p == 0 { c } else { p }) == key)
}

/// Whether `key` is the compact key `bound` or one of its sides (Shift bound: either Shift).
#[must_use]
pub fn same_key(key: i32, bound: i32) -> bool {
    key == bound
        || match bound {
            0x10 => key == 0xA0 || key == 0xA1,
            0x11 => key == 0xA2 || key == 0xA3,
            0x12 => key == 0xA4 || key == 0xA5,
            _ => false,
        }
}

/// A key or button that acts when let go, and only if it went down while it could (`can`, all the while) and nothing
/// else was pressed while it was held: the compact menu's key (Right Shift+Tab is Shift+Tab), and the Open menu
/// shortcut's one controller button (Start, then A, is a chord).
#[derive(Debug, Default, Clone, Copy)]
pub struct HeldAlone {
    held: bool,
    alone: bool,
}

impl HeldAlone {
    /// One present; whether it acts.
    pub fn tick(&mut self, down: bool, can: bool, other: bool) -> bool {
        if down && !self.held {
            self.alone = true;
        }
        if !can || other {
            self.alone = false;
        }
        let acts = self.held && !down && self.alone;
        self.held = down;
        acts
    }
}

/// The menu opened for a mod's permission prompt (the Mods tab draws it): once for each prompt, when its serial comes,
/// never again while it waits, so the player's close stands (the prompt waits in the Mods tab). It opened the menu
/// itself and the prompt is answered with the menu still open: the menu closes again.
#[derive(Debug, Default, Clone, Copy)]
pub struct PromptOpens {
    seen: u32,
    opened: bool,
}

/// What [`PromptOpens::tick`] asks.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Prompt {
    /// Open the menu.
    Open,
    /// Close it.
    Close,
    /// Neither.
    Leave,
}

impl PromptOpens {
    /// One present: `serial` the prompt waiting (0 none), `open` whether the menu is open.
    pub fn tick(&mut self, serial: u32, open: bool) -> Prompt {
        if !open {
            self.opened = false;
        }
        if serial != 0 && serial != self.seen {
            self.seen = serial;
            if open {
                return Prompt::Leave;
            }
            self.opened = true;
            return Prompt::Open;
        }
        if serial == 0 && self.seen != 0 {
            self.seen = 0;
            let close = self.opened && open;
            self.opened = false;
            return if close { Prompt::Close } else { Prompt::Leave };
        }
        Prompt::Leave
    }
}

/// The Menu size row's pixels per point and margin in a window `h` pixels high, and its share of Medium's: 1 Small, 3
/// Large (a wider margin), else Medium.
#[must_use]
pub fn unit(h: f32, size: i32) -> (f32, f32, f32) {
    let k = match size {
        1 => 0.78,
        3 => 1.2,
        _ => 0.9,
    };
    let margin = h * if size == 3 { 0.05 } else { 0.025 };
    let unit = h / 720.0 * k;
    let medium = h / 720.0 * 0.9;
    (unit, margin, if medium > 0.0 { unit / medium } else { 1.0 })
}

/// A test run's timed menu keys (`RX_VK_MENU_SCRIPT`): `<seconds>:<INS|UP|DOWN|LEFT|RIGHT|ESC|ENTER|TABL|TABR>,...`,
/// the pad's face buttons by position `PADS PADE PADW PADN`, `COMPACT`; `confirm:` before them counts from an Output
/// resolution preview's question.
#[derive(Debug, Default, Clone)]
pub struct Script {
    left: String,
    at_confirmation: bool,
    start_ns: Option<u64>,
}

impl Script {
    /// The script of `text`.
    #[must_use]
    pub fn new(text: &str) -> Self {
        let (at_confirmation, rest) = match text.strip_prefix("confirm:") {
            Some(rest) => (true, rest),
            None => (false, text),
        };
        Self { left: rest.to_owned(), at_confirmation, start_ns: None }
    }

    /// The key due now, with its time in the script; `preview`: an Output resolution preview's question is up.
    pub fn tick(&mut self, now_ns: u64, preview: bool) -> Option<(String, f64)> {
        if self.left.is_empty() {
            return None;
        }
        if self.start_ns.is_none() && (!self.at_confirmation || preview) {
            self.start_ns = Some(now_ns);
        }
        let start = self.start_ns?;
        let (at, rest) = self.left.split_once(':')?;
        let at: f64 = at.trim().parse().ok()?;
        let key: String = rest.chars().take_while(char::is_ascii_uppercase).take(7).collect();
        #[allow(clippy::cast_precision_loss, reason = "a script's seconds")]
        let elapsed = now_ns.saturating_sub(start) as f64 / 1e9;
        if key.is_empty() || elapsed < at {
            return None;
        }
        let after = &rest[key.len()..];
        self.left = after.strip_prefix(',').unwrap_or("").to_owned();
        Some((key, at))
    }

    /// Whether the run has a script (it never has the window's focus, and counts as focused for what needs it).
    #[must_use]
    pub fn env() -> Option<String> {
        static SCRIPT: std::sync::OnceLock<Option<String>> = std::sync::OnceLock::new();
        SCRIPT.get_or_init(|| std::env::var("RX_VK_MENU_SCRIPT").ok().filter(|v| !v.is_empty())).clone()
    }
}

/// The present's start, as the host has it.
#[derive(Debug, Default, Clone)]
pub struct Begin {
    /// A window of the game's is in front.
    pub front: bool,
    /// The menu's other keys held now and counting ([`list_keys`], a bit each): a press of one makes the prompts name
    /// keys, in play too.
    pub list_keys: u32,
    /// The menu's moves and tabs on the Keyboard layout's keyboard, as [`menu_uses`]'s `places`.
    pub places: [u8; 6],
    /// No window: a headless run.
    pub offscreen: bool,
    /// A clock, ns.
    pub now_ns: u64,
    /// The Open menu keybind's key (`menu_shortcut`: a virtual-key code, 0 none). F1 always opens it too.
    pub menu_key: i32,
    /// The Open menu keybind's controller chord (a bit a `HOS_PAD_*`, the controller's own inputs; 0 none). Select with
    /// Start always opens it too.
    pub menu_pad: u32,
    /// Esc opens the menu too (`menu_esc`).
    pub menu_esc: bool,
    /// The Command palette keybind's key (`command_palette_key`, 0 none): in play, the menu opens at the palette.
    pub palette_key: i32,
    /// The Command palette keybind's controller chord (0 none).
    pub palette_pad: u32,
    /// The mods' permission prompt waiting (0 none).
    pub prompt: u32,
    /// The pads' buttons now, by position.
    pub pad: u32,
    /// The pad positions the Switch's A and B are bound to.
    pub bound: (i32, i32),
    /// An Output resolution preview's question is up.
    pub preview: bool,
}

/// What the renderer needs to know before it takes a present's keys.
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct Shell {
    /// The menu is open: it holds the game's input, and the UI hosts its page.
    pub modal: bool,
    /// The menu closed, a mod's debug page is up in play.
    pub debug: bool,
    /// A key of the menu's was pressed: the prompts name keys.
    pub keys_used: bool,
    /// A controller's button was: they show its buttons.
    pub pad_used: bool,
    /// The keys that are the game's this present, a bit a virtual-key code: not the UI's to take or drop.
    pub reserved: [u32; 8],
}

impl Shell {
    fn reserve(&mut self, key: u16) {
        if let Some(word) = self.reserved.get_mut(usize::from(key >> 5)) {
            *word |= 1 << (key & 31);
        }
    }
}

/// What the UI hosts this present.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Hosted {
    /// The mod whose page it is.
    pub mod_id: String,
    /// 1 the menu's, 2 a debug page in play.
    pub surface: u32,
}

/// What the game changes in a present's input.
#[derive(Debug, Default, Clone, PartialEq, Eq)]
pub struct Present {
    /// The page hosted.
    pub host: Option<Hosted>,
    /// The menu has every input (`flag::MENU_OPEN`).
    pub menu_open: bool,
    /// The input is the hosted page's (`flag::HOSTED`).
    pub hosting: bool,
    /// Moves to add (`nav::*`).
    pub nav: u32,
    /// A key to take out of the present's keys (the compact menu's).
    pub swallow: Option<u16>,
    /// The UI is told the controller's buttons held (what a pad Keybind takes): only with the game in front (Controller
    /// in background feeds a pad that is not the player's here), and the menu open or a pad Keybind listening.
    pub pad_held: bool,
    /// The game's window is not in front (a window of its own, not headless): the controller is not the player's here,
    /// and a pad Keybind listening stops with no change rather than take a let-go that was never made.
    pub pad_lost: bool,
}

/// What a present's input says that the menu reads.
#[derive(Debug, Default, Clone, Copy)]
pub struct Input<'a> {
    /// The keys pressed.
    pub keys: &'a [u16],
    /// Whether text was typed.
    pub typed: bool,
    /// The mouse's buttons pressed (`HOS_MOUSE_RIGHT` is 2).
    pub pressed: u32,
    /// The Compact menu key's code (0 none).
    pub compact_key: i32,
    /// The Compact menu keybind's controller chord (a bit a `HOS_PAD_*`, 0 none): its press, the menu open, switches it.
    pub compact_pad: u32,
    /// The pads' buttons now.
    pub pad: u32,
    /// A popped-out window has focus.
    pub popout_focused: bool,
    /// The Insert menu’s Confirm and Back positions.
    pub bound: (i32, i32),
    /// A Nintendo pad's prompts.
    pub nintendo: bool,
    /// The keys at a US keyboard's W, A, S, D, Q and R places on the Keyboard layout's keyboard (0: that letter):
    /// the menu's moves and tabs, which the Compact menu key never takes ([`menu_uses`]).
    pub places: [u8; 6],
}

/// The menu's state.
#[derive(Debug, Default)]
pub struct Menu {
    open: bool,
    /// The game holds a close for its question ([`Menu::hold_close`]).
    held: bool,
    /// The player closed it while held.
    asked: bool,
    /// The game closes it.
    close_wanted: bool,
    /// The game opens it.
    open_wanted: bool,
    /// [`Begin::list_keys`] of the present before.
    list_keys: u32,
    /// A debug page was asked for from it: it closes.
    close_for_debug: bool,
    /// The mod whose debug page is up in play.
    debug: String,
    /// Each mod's debug page's key, and whether they are to be read again.
    debug_keys: Vec<(String, u16)>,
    debug_keys_read: bool,
    was_open: bool,
    prompt: PromptOpens,
    prompt_told: u32,
    pad_begin: u32,
    pad_present: u32,
    /// The Open menu's and the palette's keys of the present before (none before the first): a key just chosen has its
    /// press from before taken and dropped, so it is no press of the shortcut.
    keys_were: Option<[u16; 2]>,
    /// The palette's presses that opened the menu, numbered from 1 (0 none yet): the menu shows its palette at each.
    palette: u32,
    /// The last frame had the hosted page.
    hosted: bool,
    /// The last frame's [`out`] flags.
    flags: u32,
    /// The hosted page's mod and the focused control, for the control bridge.
    shown: String,
    focus: String,
    front: bool,
    offscreen: bool,
    script: Script,
    /// Moves the script made this present.
    script_nav: u32,
    compact: HeldAlone,
    /// The Open menu shortcut's controller button when it is one ([`Begin::menu_pad`], 0 otherwise), and its press:
    /// it opens or closes the menu as it is let go with no other button pressed meanwhile, so a chord that holds it
    /// with another (Start, then A) is that chord's.
    pad_alone: (u32, HeldAlone),
    /// The last present had the window behind (none before the first): the first back in front drops a press of it.
    pad_behind: bool,
    /// A chord took that button's press since the last [`Menu::begin`] (a mod's action, [`chorded`]; the Compact menu's
    /// chord): its let-go is the chord's, no tap.
    pub(super) pad_taken: bool,
    /// Opened by Esc this present: the window had let its captured mouse go already.
    esc_opened: bool,
    mouse_told: bool,
}

impl Menu {
    /// A menu, closed, with a test run's script.
    #[must_use]
    pub fn new(script: Option<&str>) -> Self {
        Self { script: script.map(Script::new).unwrap_or_default(), ..Self::default() }
    }

    /// Whether it is open.
    #[must_use]
    pub fn is_open(&self) -> bool {
        self.open
    }

    /// The Command palette keybind's presses that opened the menu, numbered from 1 (0: none yet): at each new one the
    /// menu shows the palette (the Mods tab's Commands page).
    #[must_use]
    pub fn palette_opened(&self) -> u32 {
        self.palette
    }

    /// A chord took the Open menu shortcut's one button: its let-go is the chord's, no tap ([`chorded`]).
    pub(crate) fn pad_chorded(&mut self) {
        self.pad_taken = true;
    }

    /// Whether the player closed it while the game holds the close.
    #[must_use]
    pub fn close_asked(&self) -> bool {
        self.asked
    }

    /// The game holds the menu's close for its question (`on`), or no longer.
    pub fn hold_close(&mut self, on: bool) {
        self.held = on;
        if !on {
            self.asked = false;
        }
    }

    /// The game closes the menu (its question answered).
    pub fn close(&mut self) {
        self.asked = false;
        self.close_wanted = true;
    }

    /// The game opens the menu, as its key opens it (`settingsHost.open`, the pause menu's button).
    pub fn open(&mut self) {
        self.open_wanted = true;
    }

    /// A mod's debug page opened in play: the menu closes.
    pub fn debug_open(&mut self, mod_id: &str) {
        mod_id.clone_into(&mut self.debug);
        self.close_for_debug = true;
    }

    fn shut(&mut self) {
        self.open = false;
    }

    /// The player closed it: the game's question first when it holds the close.
    fn player_close(&mut self) {
        if self.held {
            self.asked = true;
        } else {
            self.shut();
        }
    }

    fn window_has_input(&self) -> bool {
        self.flags & out::FOCUS != 0 && self.flags & out::PASS_INPUT == 0
    }

    fn owns_text(&self) -> bool {
        self.flags & out::TEXT != 0
    }

    /// Each mod's debug page by its key, the menu closed: the key opens the page, and closes it again. The keys are read
    /// again each time the menu closes (where the player sets one).
    fn debug_keys(&mut self, mod_keys: &dyn Fn() -> String, take: &mut dyn FnMut(u16) -> i32) {
        if (self.was_open && !self.open) || !self.debug_keys_read {
            self.debug_keys_read = true;
            // (a line a mod with a page: its UI id, its debug page's key's code, then its keybinds' codes)
            self.debug_keys = mod_keys()
                .lines()
                .filter_map(|line| {
                    let mut f = line.split('\t');
                    let id = f.next()?;
                    let key: u16 = f.next()?.parse().ok()?;
                    (key != 0).then(|| (id.to_owned(), key))
                })
                .collect();
        }
        self.was_open = self.open;
        if self.open || self.owns_text() {
            return;
        }
        for i in 0..self.debug_keys.len() {
            let (id, key) = &self.debug_keys[i];
            if take(*key) != 0 {
                self.debug = if self.debug == *id { String::new() } else { id.clone() };
            }
        }
    }

    /// A present's start: the menu's keys and buttons taken and acted on, before the renderer takes the UI's keys.
    /// `take`: one press of a key from the window's queue (0 none, `MKW_VK_KEY_PRESS_*`); `mod_keys`: the mods' keys
    /// as the game lists them.
    pub fn begin(&mut self, i: &Begin, take: &mut dyn FnMut(u16) -> i32, mod_keys: &dyn Fn() -> String) -> Shell {
        let was_front = !std::mem::replace(&mut self.pad_behind, !i.front);
        self.front = i.front;
        self.offscreen = i.offscreen;
        self.script_nav = 0;
        self.esc_opened = false;
        let was_open = self.open;
        let mut shell = Shell::default();
        let counts = |key: u16, take: &mut dyn FnMut(u16) -> i32| {
            let got = take(key);
            got == PRESS_BRIDGE || (got != 0 && i.front)
        };
        // (a shortcut's key: none, F1's own or Esc's (Esc opens it with menu_esc) is no key of its own)
        let key_of =
            |code: i32| u16::try_from(code).ok().filter(|k| *k != 0 && *k < 256 && *k != vk::F1 && *k != vk::ESCAPE);
        let (menu_key, palette_key) = (key_of(i.menu_key), key_of(i.palette_key));
        // (a key just chosen: a press it holds from before is no press of it)
        let keys = [menu_key.unwrap_or(0), palette_key.unwrap_or(0)];
        for (was, now) in self.keys_were.unwrap_or(keys).into_iter().zip(keys) {
            if was != now && now != 0 {
                take(now);
            }
        }
        self.keys_were = Some(keys);
        let menu_esc = i.menu_esc || i.menu_key == i32::from(vk::ESCAPE);
        // (open, a shortcut on one of the menu's own keys or buttons is the menu's: Enter bound to Open menu still
        // chooses a row, Confirm too; the palette's only opens it. Neither is taken, nor kept from the UI)
        let menu_key = menu_key.filter(|k| !self.open || !list_keys(i.places).contains(k));
        let palette_key = palette_key.filter(|_| !self.open);
        let menu_pad =
            if self.open && i.menu_pad.count_ones() == 1 && i.menu_pad & MENU_BUTTONS != 0 { 0 } else { i.menu_pad };
        let f1 = counts(vk::F1, take);
        let mut insert = menu_key.is_some_and(|k| counts(k, take));
        // (a UI text field has the keyboard: the shortcut's key neither opens nor closes the menu there (Insert with
        // Shift pastes, a letter is typed))
        if insert && self.owns_text() {
            insert = false;
        }
        let mut palette = !self.owns_text() && palette_key.is_some_and(|k| counts(k, take));
        // (Esc is the menu's when it may open it, or when the menu is open with no page of its own to hear it)
        // (a debug page in play that is up hears Esc itself; one asked for that nothing hosts does not)
        let debug_up = !self.open && !self.debug.is_empty() && self.hosted;
        let esc_ours =
            !debug_up && !self.window_has_input() && ((!self.open && menu_esc) || (self.open && !self.hosted));
        let mut esc = esc_ours && counts(vk::ESCAPE, take);
        let list_keys = if i.front { i.list_keys } else { 0 };
        let list_pressed = list_keys & !self.list_keys != 0;
        self.list_keys = list_keys;
        shell.keys_used = f1 || insert || esc || palette || list_pressed;

        let pads = if i.front { i.pad } else { 0 };
        let pressed = pads & !self.pad_begin;
        let chord = 1u32 << pad::BACK | 1 << pad::START;
        // (not while a pad Keybind listens: Minus with Plus, a paddle, are buttons it takes)
        let pad_free = self.flags & out::LISTENS_PAD == 0;
        // (a chord is pressed as its last input goes down with the others held; #2623: the touchpad's click only when a
        // chord names it, the game has no touchpad)
        let begin_was = self.pad_begin;
        let chord_hit = |mask: u32| pad_free && mask != 0 && pads & mask == mask && begin_was & mask != mask;
        let chord_now = chord_hit(chord);
        self.pad_begin = pads;
        shell.pad_used = pressed != 0;
        let hit = |p: i32| pad_free && pressed >> p & 1 != 0;
        palette |= !self.open && chord_hit(i.palette_pad);
        // (one button: as it is let go alone. Held as it became the shortcut, it waits for its next press)
        let one = if menu_pad.count_ones() == 1 { menu_pad } else { 0 };
        if self.pad_alone.0 != one {
            self.pad_alone = (one, HeldAlone { held: begin_was & one != 0, alone: false });
        }
        // (another button pressed meanwhile, the press that made Select with Start or the palette's chord, or a chord
        //  that took it (pad_taken): a stick turning is no button. A present behind, or the first back in front, drops
        //  the press: leaving is no let-go, and a press made or held behind is no tap)
        let taken = std::mem::take(&mut self.pad_taken);
        let other = pressed & !one & binds::chord::INPUTS != 0 || chord_now || palette || taken;
        let one_let_go = self.pad_alone.1.tick(pads & one != 0, pad_free && i.front && was_front, other);
        let mut toggle = f1 || insert || (one == 0 && chord_hit(menu_pad)) || one_let_go || chord_now || palette;
        let (confirm_button, back_button) = confirm_back(i.bound.0, i.bound.1);
        let mut back = self.open && hit(back_button);

        if let Some((key, at)) = self.script.tick(i.now_ns, i.preview) {
            let place = if self.hosted {
                "to the hosted page"
            } else if self.open {
                "the menu open, no hosted page yet"
            } else {
                "the menu closed"
            };
            host_sys::log::info(&format!("vk: menu script: {key} at {at:.1} s ({place})"));
            let position = match key.as_str() {
                "PADS" => Some(pad::SOUTH),
                "PADE" => Some(pad::EAST),
                "PADW" => Some(pad::WEST),
                "PADN" => Some(pad::NORTH),
                _ => None,
            };
            if self.hosted {
                let (confirm, back) = if self.open { (confirm_button, back_button) } else { (pad::SOUTH, pad::EAST) };
                self.script_nav |= match key.as_str() {
                    "UP" => nav::UP,
                    "DOWN" => nav::DOWN,
                    "LEFT" => nav::LEFT,
                    "RIGHT" => nav::RIGHT,
                    "ENTER" => nav::CONFIRM,
                    "ESC" => nav::BACK,
                    "TABL" => nav::TAB_PREV,
                    "TABR" => nav::TAB_NEXT,
                    "COMPACT" => nav::COMPACT,
                    _ if position == Some(confirm) => nav::CONFIRM,
                    _ if position == Some(back) => nav::BACK,
                    _ => 0,
                };
            }
            toggle |= key == "INS";
            esc |= key == "ESC";
            if let Some(position) = position
                && self.open
            {
                back |= position == back_button;
                shell.pad_used = true;
            }
        }
        // (#2501: a benchmark run takes no input: the menu's keys and buttons, taken above, do nothing, and no mod's
        // debug page opens)
        if crate::benchmark::run().is_some() && !self.open {
            toggle = false;
            esc = false;
            palette = false;
        } else {
            self.debug_keys(mod_keys, take);
        }

        match self.prompt.tick(i.prompt, self.open) {
            Prompt::Open => {
                self.open = true;
                host_sys::log::info(&format!(
                    "menu: opened for a mod's permission prompt (serial {}), on the Mods tab",
                    i.prompt
                ));
            }
            Prompt::Close => self.shut(),
            Prompt::Leave => {
                if i.prompt != 0 && !self.open && self.prompt_told != i.prompt {
                    self.prompt_told = i.prompt;
                    host_sys::log::info(&format!(
                        "menu: closed with a mod's permission prompt waiting (serial {}): it stays closed, the prompt \
                         waits in the Mods tab",
                        i.prompt
                    ));
                }
            }
        }
        if std::mem::take(&mut self.close_wanted) && self.open {
            self.shut();
        }
        // (nothing when it is open)
        toggle |= std::mem::take(&mut self.open_wanted) && !self.open;
        let esc_opens = menu_esc && esc && !self.open;
        if esc_opens {
            esc = false;
        }
        if toggle && self.open && self.held {
            self.asked = true;
        } else if toggle || esc_opens {
            self.open = !self.open;
            self.esc_opened = esc_opens;
        }
        if self.open {
            if self.hosted && was_open {
                // (the page has the input: Back is the menu's only when the page did not take it, Menu::presented)
                if std::mem::take(&mut self.close_for_debug) {
                    self.shut();
                }
            } else if was_open && (esc || back) {
                self.player_close();
            }
        }
        // (a debug page is up only while the menu is closed)
        shell.modal = self.open;
        shell.debug = !self.open && !self.debug.is_empty();
        // (the palette's press opened it: the menu shows the palette)
        if palette && self.open && !was_open {
            self.palette = self.palette.wrapping_add(1).max(1);
        }
        shell.reserve(vk::F1);
        for key in [menu_key, palette_key].into_iter().flatten() {
            shell.reserve(key);
        }
        if !self.open {
            for (_, key) in &self.debug_keys {
                shell.reserve(*key);
            }
        }
        shell
    }

    /// What the UI hosts now.
    #[must_use]
    pub fn hosted_page(&self) -> Option<Hosted> {
        if self.open {
            Some(Hosted { mod_id: MENU_MOD.to_owned(), surface: 1 })
        } else {
            (!self.debug.is_empty()).then(|| Hosted { mod_id: self.debug.clone(), surface: 2 })
        }
    }

    /// A present's input, as the menu changes it. `down`: whether a key is held; `counts`: whether the keyboard row lets
    /// a key count.
    pub fn present(&mut self, i: &Input<'_>, down: &dyn Fn(i32) -> bool, counts: &dyn Fn(i32) -> bool) -> Present {
        let host = self.hosted_page();
        let hosting = host.is_some() && self.hosted;
        let pad_held = self.front && (self.open || self.flags & out::LISTENS_PAD != 0);
        let mut p = Present {
            menu_open: self.open || (hosting && !self.offscreen),
            hosting,
            pad_held,
            pad_lost: !self.front && !self.offscreen,
            ..Present::default()
        };
        p.host = host;
        let pressed = i.pad & !self.pad_present;
        self.pad_present = i.pad;
        if self.offscreen {
            p.menu_open = self.open;
            p.hosting = self.open && hosting;
            if hosting {
                p.nav = self.script_nav;
            }
            return p;
        }
        // (a right click with no page to hear it is Back)
        if self.open && !hosting {
            self.compact = HeldAlone::default();
            if i.pressed & 2 != 0 {
                self.player_close();
            }
            return p;
        }
        if hosting {
            p.nav |= self.script_nav;
        }
        let passes = self.flags & out::PASS_INPUT != 0 && self.flags & out::TEXT == 0;
        if hosting && self.open && !passes && !i.popout_focused {
            let (confirm, back) = confirm_back(i.bound.0, i.bound.1);
            if pressed >> compact_button(i.nintendo, confirm, back) & 1 != 0 {
                p.nav |= nav::COMPACT;
            }
            // (the Compact menu keybind's chord: as its last input goes down, not while a pad Keybind listens)
            let m = i.compact_pad;
            if m != 0 && self.flags & out::LISTENS_PAD == 0 && i.pad & m == m && pressed & m != 0 {
                p.nav |= nav::COMPACT;
                // (a chord holding the menu's one button with others is no tap of it; the same button alone is both's)
                if m != self.pad_alone.0 && m & self.pad_alone.0 != 0 {
                    self.pad_chorded();
                }
            }
        }
        // (the compact key, when it is let go and nothing else was pressed meanwhile; not while a text field is typed
        // into or a Keybind listens)
        let bound = Some(i.compact_key).filter(|&k| k > 0 && k < 0xFF && !menu_uses(k, i.places)).unwrap_or(0);
        let typing = self.flags & (out::TEXT | out::LISTENS) != 0;
        let swallowed = u16::try_from(bound).ok().filter(|&k| k != 0 && !typing);
        p.swallow = swallowed;
        let held = |k: i32| self.front && down(k);
        let other = i.keys.iter().any(|&k| Some(k) != swallowed)
            || i.typed
            || [0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5].into_iter().any(|k| !same_key(k, bound) && held(k));
        let can = bound != 0 && self.front && hosting && self.open && self.flags & out::TEXT == 0 && counts(bound);
        if self.compact.tick(bound != 0 && held(bound), can, other) {
            p.nav |= nav::COMPACT;
        }
        p
    }

    /// The UI's answer to a present: `hosted` whether its frame has the hosted page, `flags` its [`out`] flags, `back`
    /// whether it asked to go back or close, `focus` the focused control. The mouse's change for the window, when it
    /// changed: let go (and whether Esc had let it go already), or taken back.
    pub fn presented(&mut self, hosted: bool, flags: u32, back: bool, focus: &str) -> Option<(bool, bool)> {
        let page = self.hosted_page();
        self.shown = page.as_ref().filter(|_| hosted).map(|h| h.mod_id.clone()).unwrap_or_default();
        self.hosted = hosted;
        self.flags = flags;
        focus.clone_into(&mut self.focus);
        if back {
            match page.map(|h| h.surface) {
                // (the debug page in play: Back, or its "@close", closes it)
                Some(2) => self.debug.clear(),
                Some(1) if hosted => self.player_close(),
                _ => {}
            }
        }
        let free = self.open || self.window_has_input();
        (free != self.mouse_told).then_some((free, self.open && self.esc_opened))
    }

    /// The window was told the mouse's state `free`.
    pub fn mouse_told(&mut self, free: bool) {
        self.mouse_told = free;
    }

    /// What is up, for the control bridge's status: a JSON object.
    #[must_use]
    pub fn control_state(&self) -> String {
        let text = |s: &str| if s.is_empty() { serde_json::Value::Null } else { s.into() };
        serde_json::json!({
            "menu_open": self.open,
            "hosted": text(&self.shown),
            "focus": text(&self.focus),
            "ui_focus": self.flags & out::FOCUS != 0,
        })
        .to_string()
    }
}

static MENU: Mutex<Option<Menu>> = Mutex::new(None);

/// The game's one menu.
pub fn with<R>(f: impl FnOnce(&mut Menu) -> R) -> R {
    let mut held = MENU.lock().unwrap_or_else(PoisonError::into_inner);
    f(held.get_or_insert_with(|| Menu::new(Script::env().as_deref())))
}

/// Offscreen captures fill their target, unlike a window present with bars around the picture.
pub(super) fn offscreen() -> bool {
    with(|m| m.offscreen)
}

/// A mod's action fired on a chord holding the Open menu shortcut's one button (the game's thread, `input.rs`): the
/// renderer's presents may have missed the other button's tap (a stall between two), so that button's let-go is the
/// chord's, never a tap of the menu's ([`Menu::pad_chorded`]).
pub(crate) fn chorded() {
    with(Menu::pad_chorded);
}

/// Whether the Insert menu is open. Any thread.
#[must_use]
pub fn is_open() -> bool {
    with(|m| m.is_open())
}

/// The Command palette keybind's presses that opened the menu, numbered from 1 (0: none yet; [`Menu::palette_opened`]).
/// Any thread.
#[must_use]
pub fn palette_opened() -> u32 {
    with(|m| m.palette_opened())
}

#[cfg(test)]
mod tests;
