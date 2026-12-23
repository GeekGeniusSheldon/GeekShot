//! What the renderer hands the UI each present (`MkwUiInput`, `gpu/vk/ui_draw.h`) and what the UI says back
//! (`MkwUiOutput`), and the same as plain Rust ([`Input`]) for the UI thread and the tests.

use std::sync::Arc;

/// `MKW_UI_NAV_*`: the menu's own actions, from the keys and the controller as the Insert menu reads them
/// (`gpu/vk/vk_ui_keys.h`): each bit set the present it was pressed (the renderer repeats a held one as the menu
/// does).
pub mod nav {
    /// Up (the arrow, the D-pad, the left stick).
    pub const UP: u32 = 1;
    /// Down.
    pub const DOWN: u32 = 2;
    /// Left.
    pub const LEFT: u32 = 4;
    /// Right.
    pub const RIGHT: u32 = 8;
    /// Confirm (Enter, the button A is bound to).
    pub const CONFIRM: u32 = 16;
    /// Back (Esc, B's button, a right click).
    pub const BACK: u32 = 32;
    /// The tab before (the left shoulder; Q and Home by the keys: `Core::menu_keys`).
    pub const TAB_PREV: u32 = 64;
    /// The tab after (the right shoulder; E and End).
    pub const TAB_NEXT: u32 = 128;
    /// Delete: an input's default asked for (`onReset`).
    pub const RESET: u32 = 256;
    /// Right Shift, the pad's Y: the hosted settings page's compact toggled (the Insert menu's: [`Output::compacts`]).
    pub const COMPACT: u32 = 512;
    /// Internal pause navigation after resolving the game's bindings and footer shortcuts.
    pub const REORDER: u32 = 1024;
}

/// `MKW_UI_IN_*`: the input's own switches.
pub mod flag {
    /// The Insert menu is open: it has every input, the UI none.
    pub const MENU_OPEN: u32 = 1;
    /// The pointer is over the window's client area.
    pub const POINTER_IN: u32 = 2;
    /// The last input was the controller's (prompts show its glyphs; the focus ring shows).
    pub const PAD: u32 = 4;
    /// Shift held.
    pub const SHIFT: u32 = 8;
    /// Ctrl (Command) held.
    pub const CTRL: u32 = 16;
    /// The input is the hosted page's (`host_*`): the Insert menu's keys, controller, typed text and pointer.
    pub const HOSTED: u32 = 64;
    /// `taken` holds the serial of the last frame whose texture changes the renderer took.
    pub const TAKEN: u32 = 128;
    /// The host can pop a window out of the game's picture into a window of the system's own ([`super::Input::popouts`]):
    /// each window's title bar has a pop-out box.
    pub const POPOUTS: u32 = 256;
    /// (version 16) [`super::InputC::wheel_at`] is where the wheel turned (else at the pointer).
    pub const WHEEL_AT: u32 = 512;
    /// The mouse did not move (over the window or not, [`POINTER_IN`]): a new [`super::Input::pointer`] is the window's
    /// doing (moved, resized, made fullscreen).
    pub const POINTER_STILL: u32 = 1024;
}

/// A window the host shows popped out, in a window of the system's own, this present.
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct Popout {
    /// Its root: its mod's serial << 32 | its root's id ([`PopoutAsk::key`]).
    pub key: u64,
    /// Its pixels per virtual px (the system window's: its monitor's scale; 1 at 96 dpi), laid out and painted at it.
    pub scale: f32,
    /// The player closed the system window: the window goes back in the game's picture.
    pub close: bool,
    /// The system window's size as the player last resized it (the desktop's edges, Alt+drag), virtual px; none while
    /// the player has not. The UI lays the window out at it and asks it back ([`PopoutAsk::size`]), so the host keeps
    /// it; the host says it again every present.
    pub size: Option<[f32; 2]>,
    /// That size's number: one more for every size the player gives the system window (the same size again too), 0
    /// none yet. A new one is the player's new size; the ask says the one it answers ([`PopoutAsk::size_gen`]).
    pub size_gen: u32,
}

/// A window the player popped out, as the UI wants it shown (every present while it is, in its own pixels' terms).
#[derive(Debug, Clone, PartialEq)]
pub struct PopoutAsk {
    /// Its root: its mod's serial << 32 | its root's id (its frame's `RootGroup::key`, `root::POPOUT`).
    pub key: u64,
    /// The system window's title.
    pub title: Arc<str>,
    /// Its size, virtual px: the system window's is this times the scale it gives ([`Popout::scale`]).
    pub size: [f32; 2],
    /// Its title bar but for its boxes, virtual px (left, top, right, bottom): a press there moves the system window,
    /// which the host does (the UI moves no popped-out window).
    pub drag: [f32; 4],
    /// Its mod's `popOutOnTop`: the system window asked to stay above ordinary windows ([`popout::ON_TOP`]; with
    /// a full-screen game the system decides); a change applies to the one open.
    pub on_top: bool,
    /// The player's resize its size answers (the newest [`Popout::size_gen`] the UI had): the host never sizes the
    /// system window to an ask answering an older one, which lags the player's drag.
    pub size_gen: u32,
}

/// `MKW_UI_POPOUT_*`: a popped-out window's flags ([`PopoutAskC::flags`]).
pub mod popout {
    /// The system window asked to stay above ordinary windows (Windows: topmost; SDL: always on top); with a
    /// full-screen game the system decides.
    pub const ON_TOP: u32 = 1;
}

/// `MKW_UI_OUT_*`: what the UI asks of the renderer after a present.
pub mod out {
    /// A window of the UI has the focus: the game and the old UI get no keys or controller (unless `PASS_INPUT`).
    pub const FOCUS: u32 = 1;
    /// A text field is being typed into: the window's text input (and the IME) on, `ime_rect` where.
    pub const TEXT: u32 = 2;
    /// The focused window leaves the game its keys and controller (`passInput`); its clicks are its own.
    pub const PASS_INPUT: u32 = 4;
    /// The pointer is over a window of the UI: a click there is the UI's.
    pub const POINTER_OVER: u32 = 8;
    /// Something animates (a caret, a drag, a scroll easing): tick again next present even with no input.
    pub const ANIMATING: u32 = 16;
    /// The player copied (Ctrl+C) or cut (Ctrl+X) a field's selection: `copy` goes on the system's clipboard. Once.
    pub const COPY: u32 = 32;
    /// The hosted page did not take Back (no `@back` or `@no` control): the host goes back itself (the menu closes).
    /// Once.
    pub const BACK: u32 = 64;
    /// A control of the hosted page whose `focusKey` is `@close` or starts `@close:` was pressed: the host closes (the
    /// menu, over a strip it opened). Once.
    pub const CLOSE: u32 = 128;
    /// The last input the player used was the pointer (moved, clicked, the wheel), not the keys or the controller: a
    /// host shows the pointer's look (its prompts hidden). Every present while it holds.
    pub const POINTER: u32 = 256;
    /// The last input the player used was the controller (`flag::PAD`, not the pointer since): a host shows the
    /// controller's look (the Insert menu's controller bar). Every present while it holds.
    pub const PAD: u32 = 512;
    /// A Choice is open as a dropdown: Up and Down move its cursor, Confirm chooses, Back closes it (a host's hints say
    /// so). Every present while it holds.
    pub const DROPDOWN: u32 = 1024;
    /// A Keybind listens for its key: the host sends every key (Shift, Ctrl, Alt and Caps Lock too, which it keeps for
    /// itself otherwise). Every present while it holds.
    pub const LISTENS: u32 = 2048;
    /// With [`LISTENS`]: the Keybind listening is a pad's, which takes the controller's buttons
    /// ([`super::Input::pad`]): none of them is the menu's meanwhile (the menu's Select and Start do not close it).
    /// Every present while it holds.
    pub const LISTENS_PAD: u32 = 4096;
    /// With [`FOCUS`]: the focused window is popped out, so it has the keys and the text of its own system window, and
    /// the game keeps its controller (but while a pad's Keybind listens in it: [`LISTENS_PAD`]). Every present while it
    /// holds.
    pub const LEAVES_PAD: u32 = 8192;
}

/// `MKW_UI_CURSOR_*`: the system cursor's shape the UI asks for ([`Output::cursor`]): what a click on what is under the
/// pointer would do. The host shows it while the pointer is over its window and shown, and the arrow otherwise.
pub mod cursor {
    /// The arrow: nothing under the pointer does anything on a click; also the keys' and the controller's mode, the
    /// pointer outside every window of the UI, and a disabled control.
    pub const DEFAULT: u32 = 0;
    /// A hand: a click does something (a Pressable, a Choice, a Slider, a Keybind, a Tabs' title, a List's item, a
    /// dropdown's option, a Window's close box).
    pub const POINTER: u32 = 1;
    /// An I-beam: a TextInput.
    pub const TEXT: u32 = 2;
    /// A circle struck through.
    pub const NOT_ALLOWED: u32 = 3;
    /// Left and right: a Compare's divider, a Slider's thumb while dragged.
    pub const EW_RESIZE: u32 = 4;
    /// Up and down.
    pub const NS_RESIZE: u32 = 5;
    /// Corner to corner: a resizable Window's grip.
    pub const NWSE_RESIZE: u32 = 6;
    /// Four ways: a Window dragged by its title bar.
    pub const MOVE: u32 = 7;
    /// A cross: aiming, drawing (a Canvas's).
    pub const CROSSHAIR: u32 = 8;
    /// None: the pointer hidden, over the pause map while the built-in map cursor is on (its reticle is the pointer
    /// there). The UI's own, not a `cursor` prop's.
    pub const NONE: u32 = 9;
    /// Each shape by its name in a `cursor` prop (CSS's names).
    pub const NAMES: [(&str, u32); 9] = [
        ("default", DEFAULT),
        ("pointer", POINTER),
        ("text", TEXT),
        ("not-allowed", NOT_ALLOWED),
        ("ew-resize", EW_RESIZE),
        ("ns-resize", NS_RESIZE),
        ("nwse-resize", NWSE_RESIZE),
        ("move", MOVE),
        ("crosshair", CROSSHAIR),
    ];
}

/// `MKW_UI_BUTTON_*`: the mouse's buttons.
pub mod button {
    /// The left one.
    pub const LEFT: u32 = 1;
    /// The right one.
    pub const RIGHT: u32 = 2;
    /// The middle one.
    pub const MIDDLE: u32 = 4;
    /// The first side button (Mouse 4, Windows' XBUTTON1).
    pub const X1: u32 = 8;
    /// The second side button (Mouse 5, Windows' XBUTTON2).
    pub const X2: u32 = 16;
}

/// `MkwUiInput`: one present's input, the renderer's.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct InputC {
    /// `MKW_UI_VERSION`.
    pub version: u32,
    /// [`flag`].
    pub flags: u32,
    /// The pointer, pixels of the target.
    pub pointer: [f32; 2],
    /// [`button`] held now.
    pub buttons: u32,
    /// Pressed since the last present.
    pub pressed: u32,
    /// Let go since the last present.
    pub released: u32,
    /// [`nav`] pressed (or repeated) this present.
    pub nav: u32,
    /// The wheel since the last present, lines (x, y; y up positive).
    pub wheel: [f32; 2],
    /// Seconds since the last present.
    pub dt: f32,
    /// Controller glyph family in the low byte (0 keyboard, 1 Xbox, 2 PlayStation,
    /// 3 Switch, 4 Steam Deck). Confirm, Back and Compact's one-based face
    /// positions occupy the next three nibbles. Zero keeps the family's default.
    pub glyphs: u32,
    /// Keys pressed this present, Windows virtual-key codes (a `Keybind` waiting, a text field's editing keys).
    pub keys: *const u16,
    /// Text typed this present, UTF-8 (`ntext` bytes; not NUL-terminated).
    pub text: *const u8,
    /// The IME's composition now, UTF-8 (`ncompose` bytes; 0 none).
    pub compose: *const u8,
    /// How many keys.
    pub nkeys: u32,
    /// Text bytes.
    pub ntext: u32,
    /// Composition bytes.
    pub ncompose: u32,
    /// The caret inside the composition, bytes (-1: at its end).
    pub compose_caret: i32,
    /// [`flag::TAKEN`]: the serial of the last frame whose texture changes the renderer took. Until then a frame's
    /// changes are handed over again (carried into newer frames), never dropped.
    pub taken: u64,
    /// This present's time on the host's clock (`hos_now_ns`, longshot/time's `now()`), ns; 0 none.
    pub now_ns: i64,
    /// (version 12, [`flag::POPOUTS`]) the windows the host shows popped out (`npopouts` of them).
    pub popouts: *const PopoutC,
    /// How many.
    pub npopouts: u32,
    /// (version 14) How many pop-out navigation repeats.
    pub nrepeat_keys: u32,
    /// The popped-out window the pointer is in (its key; 0: the game's picture): `pointer` is in its pixels then.
    pub pointer_in: u64,
    /// The popped-out window with the system's focus (its key; 0 none).
    pub focus_in: u64,
    /// (version 14) The focused pop-out's navigation repeats, Windows virtual-key codes.
    pub repeat_keys: *const u16,
    /// (version 16) [`flag::WHEEL_AT`]: where the wheel turned, pixels of the target.
    pub wheel_at: [f32; 2],
    /// (version 16) this present's number, rising ([`OutputC::seen`]).
    pub serial: u64,
}

/// `MkwUiPopoutIn`: a window the host shows popped out ([`Popout`]).
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct PopoutC {
    /// Its root's key.
    pub key: u64,
    /// Its system window's pixels per virtual px.
    pub scale: f32,
    /// 1: the player closed the system window.
    pub close: u32,
    /// (version 18) The system window's size as the player last resized it, virtual px; 0, 0 none.
    pub size: [f32; 2],
    /// (version 18) That size's number ([`Popout::size_gen`]).
    pub size_gen: u32,
}

/// `MkwUiPopoutAsk`: a window the UI wants popped out ([`PopoutAsk`]); its title lives until the next present.
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct PopoutAskC {
    /// Its root's key.
    pub key: u64,
    /// Its size, virtual px.
    pub size: [f32; 2],
    /// Its title bar but for its boxes, virtual px.
    pub drag: [f32; 4],
    /// Its title, UTF-8 (`ntitle` bytes).
    pub title: *const u8,
    /// Likewise.
    pub ntitle: u32,
    /// (version 15) [`popout`]: how the host shows it.
    pub flags: u32,
    /// (version 18) The player's resize its size answers ([`PopoutAsk::size_gen`]).
    pub size_gen: u32,
}

impl PopoutAsk {
    /// Its C view, its title pointing into it (valid while it lives unchanged).
    #[must_use]
    pub fn c(&self) -> PopoutAskC {
        PopoutAskC {
            key: self.key,
            size: self.size,
            drag: self.drag,
            title: self.title.as_ptr(),
            ntitle: u32::try_from(self.title.len()).unwrap_or(0),
            flags: if self.on_top { popout::ON_TOP } else { 0 },
            size_gen: self.size_gen,
        }
    }
}

/// `MkwUiOutput`: what the UI asks of the renderer, as of the last tick done. Its texts are UTF-8, not
/// NUL-terminated, and live until the renderer's next `game_ui_present` (the caller keeps them: [`Output`]).
#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct OutputC {
    /// [`out`].
    pub flags: u32,
    /// `copy`'s bytes.
    pub ncopy: u32,
    /// The caret's box while typing (for the IME's candidates), pixels: left, top, right, bottom.
    pub ime_rect: [f32; 4],
    /// [`out::COPY`]: the text for the clipboard (else null).
    pub copy: *const u8,
    /// The focused control's name (its `label`; null none): the Insert menu's help box's title.
    pub label: *const u8,
    /// Its help (null none).
    pub help: *const u8,
    /// `label`'s bytes.
    pub nlabel: u32,
    /// `help`'s bytes.
    pub nhelp: u32,
    /// The focused control's name for a host's status (the control bridge's `overlays.focus`; null none): its `label`,
    /// else a Tabs' shown title, else its `focusKey`.
    pub focus: *const u8,
    /// `focus`'s bytes.
    pub nfocus: u32,
    /// The system cursor's shape ([`cursor`]), every present.
    pub cursor: u32,
    /// (version 12) the windows popped out, as the host is to show them (`npopouts`; [`Output::popouts`]); set by the
    /// caller that keeps their C views ([`Output::c`] leaves it null).
    pub popouts: *const PopoutAskC,
    /// How many.
    pub npopouts: u32,
    /// (version 16) `hits`' rectangles.
    pub nhits: u32,
    /// (version 16) where a click in the game's picture is the UI's ([`Output::hits`]): `nhits` rectangles, pixels.
    pub hits: *const [f32; 4],
    /// (version 16) the newest input this answers ([`InputC::serial`]).
    pub seen: u64,
    /// (version 20) the keys at a US keyboard's W, A, S and D places on the Keyboard layout's keyboard (0: that letter):
    /// the hosted page's moves ([`Input::places`]), the held ones the renderer repeats. Set by the caller that knows the
    /// keyboard ([`Output::c`] leaves them 0).
    pub moves: [u8; 4],
}

impl Default for OutputC {
    fn default() -> Self {
        Self {
            flags: 0,
            ncopy: 0,
            ime_rect: [0.0; 4],
            copy: std::ptr::null(),
            label: std::ptr::null(),
            help: std::ptr::null(),
            nlabel: 0,
            nhelp: 0,
            focus: std::ptr::null(),
            nfocus: 0,
            cursor: cursor::DEFAULT,
            popouts: std::ptr::null(),
            npopouts: 0,
            nhits: 0,
            hits: std::ptr::null(),
            seen: 0,
            moves: [0; 4],
        }
    }
}

/// A navigation command the pause page leaves for the game.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PauseNavigation {
    /// A physical or recorded Back the body didn't consume.
    ControllerBack,
    /// The game's Back command from a right click or a hosted Back prompt.
    Back,
    /// A wheel notch to the next tab when true, the previous tab otherwise.
    Turn(bool),
}

/// The pause body and footer occupy the tail of the hit list, after independent windows.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct PauseHits {
    pub(crate) display: u64,
    pub(crate) visit: Option<u64>,
    pub(crate) first: usize,
}

/// What the UI asks of the renderer, as of the last tick done (its C view is [`OutputC`]).
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Output {
    /// Footer presses addressed by page visit and action input key.
    pub pause_actions: Vec<(u64, u64)>,
    /// Currently displayed footer actions fully covered by floating windows, by visit and input key.
    pub pause_covered_actions: Vec<(u64, u64)>,
    /// Display identity and the native footer window's growth in prompt gaps and extra rows.
    pub pause_footer_extent: Option<(u64, [f32; 2])>,
    /// The visit that received input and the navigation it requested.
    pub pause_navigation: Option<(u64, PauseNavigation)>,
    /// Live editor cancellation consumed outside the game's controller word, by visit.
    pub pause_cancelled: Option<u64>,
    /// Visit whose shared footer currently owns Confirm.
    pub pause_footer_focus: Option<u64>,
    /// [`out`].
    pub flags: u32,
    /// The caret's box while typing, pixels: left, top, right, bottom.
    pub ime_rect: [f32; 4],
    /// [`out::COPY`]'s text: given once.
    pub copy: Option<Arc<str>>,
    /// The `label` of the control whose help a host shows: the focused one's, or the one's under the pointer (its row's)
    /// while the pointer is the player's last input.
    pub label: Option<Arc<str>>,
    /// Its `help`.
    pub help: Option<Arc<str>>,
    /// The hints a mod gives the host's controller bar: the nearest `hints` from the focused control up to its root
    /// (the hosted page's root's when nothing is focused).
    pub hints: Option<Arc<[crate::ops::Hint]>>,
    /// The focused control's name for a host's status: its `label`, else a Tabs' shown title, else its `focusKey`.
    pub focus: Option<Arc<str>>,
    /// A control has the focus (in the window with it): the host's hint bar shows only then.
    pub focused: bool,
    /// The system cursor's shape for what is under the pointer ([`cursor`]).
    pub cursor: u32,
    /// How many times the player asked for the compact menu, or the full one ([`nav::COMPACT`]), since the start: its
    /// host toggles it once for each more (a count, so an output read twice asks once).
    pub compacts: u32,
    /// The windows the player popped out that are mounted ([`flag::POPOUTS`]): the host shows each in a window of the
    /// system's own (a new one opened, one no longer asked for closed, its size kept to the one asked).
    pub popouts: Vec<PopoutAsk>,
    /// How many times the player asked for Modern dark back from a mod's theme (F10 in the Insert menu, or the compact
    /// key or button five times), since the start: its host sets the Menu theme to 0 once for each more.
    pub theme_resets: u32,
    /// Where a click in the game's picture is the UI's, as drawn this tick, target px (left, top, right, bottom): the
    /// windows open there and an open dropdown's options. Its host tests each click at its own point against them, so a
    /// click never goes to the game as well (not the hosted page, whose host has the mouse while it shows; not a window
    /// popped out, which takes the clicks of its own system window).
    pub hits: Vec<[f32; 4]>,
    /// Which displayed page owns the pause rectangles in this worker output.
    pub pause_hits: Option<PauseHits>,
    /// Visit owning keyboard or text capture. An independent window has no pause visit.
    pub pause_capture: Option<u64>,
    /// The serial of the newest input ticked ([`Input::serial`]): a press given before it is answered here.
    pub seen: u64,
    /// What the pointer did over the pause map that no mod's control took ([`crate::map::CursorFeed`]), for its host
    /// to feed the built-in map cursor (`game_core::map::cursor_input`): given to one present only (two ticks before it
    /// add up), as `copy` is. Not in the C view: the game side's own.
    pub map_cursor: Option<crate::map::CursorFeed>,
}

impl Output {
    /// Apply the present's display and input ownership even when the worker is behind.
    pub fn retain_pause_hits(&mut self, display: u64, visit: Option<u64>) {
        // A stalled page can temporarily have no picture but keep its current edit.
        if self.pause_capture.is_some() && self.pause_capture != visit {
            self.flags &= !(out::FOCUS | out::TEXT | out::LISTENS);
            self.ime_rect = [0.0; 4];
            self.pause_capture = None;
        }
        if let Some(page) = self.pause_hits
            && (display == 0 || page.display != display || page.visit != visit)
        {
            self.hits.truncate(page.first);
            self.pause_hits = None;
        }
    }

    /// Its C view, pointing into it (valid while it lives unchanged).
    #[must_use]
    pub fn c(&self) -> OutputC {
        let view = |t: &Option<Arc<str>>| {
            t.as_ref().map_or((std::ptr::null(), 0), |t| (t.as_ptr(), u32::try_from(t.len()).unwrap_or(0)))
        };
        let (copy, ncopy) = view(&self.copy);
        let (label, nlabel) = view(&self.label);
        let (help, nhelp) = view(&self.help);
        let (focus, nfocus) = view(&self.focus);
        let flags = if self.copy.is_some() { self.flags | out::COPY } else { self.flags & !out::COPY };
        OutputC {
            flags,
            ncopy,
            ime_rect: self.ime_rect,
            copy,
            label,
            help,
            nlabel,
            nhelp,
            focus,
            nfocus,
            cursor: self.cursor,
            popouts: std::ptr::null(),
            npopouts: 0,
            nhits: u32::try_from(self.hits.len()).unwrap_or(0),
            hits: if self.hits.is_empty() { std::ptr::null() } else { self.hits.as_ptr() },
            seen: self.seen,
            moves: [0; 4],
        }
    }
}

/// The controls held in presents merged into one ([`Input::pad_trail`]), oldest first, each change once. At most
/// [`PadTrail::N`] changes: the UI's handoff keeps a present apart rather than fill it past them
/// ([`Input::pads_apart`]); past them (an `absorb` of its own) the last kept is the newest.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct PadTrail {
    held: [u32; PadTrail::N],
    n: u8,
}

impl PadTrail {
    /// The changes kept.
    pub const N: usize = 16;

    /// `pad` held after those kept (once while it does not change).
    pub fn push(&mut self, pad: u32) {
        let n = usize::from(self.n);
        if n > 0 && self.held[n - 1] == pad {
            return;
        }
        if n < Self::N {
            self.held[n] = pad;
            self.n += 1;
        } else {
            self.held[Self::N - 1] = pad;
        }
    }

    /// The changes kept.
    #[must_use]
    pub fn len(&self) -> usize {
        usize::from(self.n)
    }

    /// The controls held, oldest first.
    pub fn iter(&self) -> impl Iterator<Item = u32> + '_ {
        self.held[..usize::from(self.n)].iter().copied()
    }

    /// Nothing merged.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.n == 0
    }
}

/// The game's own icons of the controls, as its texts and hints draw them: what a `gameIcon` ButtonPrompt shows.
#[derive(Debug, Clone, PartialEq)]
pub struct PromptIcons {
    /// The game's icon font, as the game loaded it.
    pub font: parley::FontData,
    /// Each pad input's icon on the controller face the prompts show, by its `HOS_PAD_*` (`None`: the font has none).
    pub pad: Vec<Option<char>>,
    /// That face's D-pad icons of up and down, and of left and right, as its texts show them.
    pub dpad: [Option<char>; 2],
    /// Each key's icon, by its virtual-key code (`None`: the font has none).
    pub keys: Vec<Option<char>>,
}

/// One present's input, as the UI reads it.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Input {
    /// [`flag`].
    pub flags: u32,
    /// The pointer, pixels.
    pub pointer: [f32; 2],
    /// [`button`] held.
    pub buttons: u32,
    /// Pressed this present.
    pub pressed: u32,
    /// Let go this present.
    pub released: u32,
    /// [`nav`] this present.
    pub nav: u32,
    /// The wheel, lines.
    pub wheel: [f32; 2],
    /// Seconds since the last present.
    pub dt: f32,
    /// This present's time on the host's clock, ns (0: none): what a style's drift moves by.
    pub now_ns: i64,
    /// The controller's glyphs.
    pub glyphs: u32,
    /// The controllers' inputs held now, the buttons themselves whatever the game's controls are bound to (a bit a
    /// `HOS_PAD_*`, `hos_pad_raw`'s): what a pad Keybind takes. Not the renderer's: the game fills it (`longshot-game`
    /// `menu_input.rs`).
    pub pad: u32,
    /// Where the game's A, B, X and Y are now (`binds::chord::Faces`; `None`: the Switch's own layout): a pad Keybind
    /// names those inputs by their letters.
    pub pad_faces: Option<binds::chord::Faces>,
    /// The controls held in the earlier presents the UI did not take yet ([`Input::absorb`]), oldest first: so presses
    /// and let-gos between two ticks keep their order ([`Input::pad`] is the last present's).
    pub pad_trail: PadTrail,
    /// The game's window is not in front: the controller is not the player's here (not that every control was let go).
    /// The game says it (`longshot-game` `menu_input.rs`).
    pub pad_lost: bool,
    /// PlayStation positions from the gameplay bindings for prompts outside Insert.
    pub gameplay_glyphs: Option<u32>,
    /// The game's icons of the controls (`None`: none yet; a `gameIcon` ButtonPrompt shows its cap). Not the
    /// renderer's: the game fills it (`longshot-game` `menu_input.rs`).
    pub prompt_icons: Option<Arc<PromptIcons>>,
    /// Keys pressed, virtual-key codes.
    pub keys: Vec<u16>,
    /// The keys at a US keyboard's W, A, S, D, Q and R places, the Insert menu's moves and tabs (`Core::menu_keys`):
    /// the Keyboard layout's codes, where a letter key is its letter (Windows); 0 that letter.
    pub places: [u16; 6],
    /// Pop-out navigation repeats, kept apart from keys that a Keybind or text editor can take.
    pub repeat_keys: Vec<u16>,
    /// Text typed.
    pub text: String,
    /// The IME's composition (empty: none), and its caret in bytes.
    pub compose: String,
    /// Likewise.
    pub compose_caret: Option<usize>,
    /// The page the renderer hosts this present.
    pub host: Option<crate::core::Host>,
    /// Passive pause artwork, separate from the page's input.
    pub pause_overlay: crate::pause_tab_preview::Overlay,
    /// The serial of the last frame whose texture changes the renderer took (`None`: none yet), for
    /// [`crate::thread::UiThread::present`].
    pub taken: Option<u64>,
    /// The windows the host shows popped out now ([`flag::POPOUTS`]).
    pub popouts: Vec<Popout>,
    /// The popped-out window the pointer is in (its key; 0: the game's picture): `pointer` is in its pixels then.
    pub pointer_in: u64,
    /// The popped-out window with the system's focus (its key; 0: none): the keys and the text are its.
    pub focus_in: u64,
    /// What was typed while another system window had the focus, in presents merged into this one ([`Input::absorb`]),
    /// kept aside by that focus, in order: given back if a present merged later has that focus again, else never
    /// delivered. The UI reads only `nav`, `keys`, `repeat_keys` and `text`.
    pub parked: Vec<Typed>,
    /// Typing of presents merged into this one ([`Input::absorb`]) that came before this present's own press: the UI
    /// takes it first, so it reaches the field being typed into, not one this present's click moves the editing to.
    pub early: Typed,
    /// Where the wheel turned (`None`: at `pointer`): what it scrolls, wherever the pointer went since.
    pub wheel_at: Option<[f32; 2]>,
    /// The present's number ([`Output::seen`] says the newest one ticked).
    pub serial: u64,
}

/// Keys, text and navigation typed while one system window had the focus (`focus_in`).
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Typed {
    /// The system window that had the focus ([`Input::focus_in`]).
    pub focus_in: u64,
    /// Its navigation ([`Input::nav`]).
    pub nav: u32,
    /// Its keys, in order ([`Input::keys`]).
    pub keys: Vec<u16>,
    /// Its pop-out navigation repeats ([`Input::repeat_keys`]).
    pub repeat_keys: Vec<u16>,
    /// Its typed text ([`Input::text`]).
    pub text: String,
}

impl Typed {
    /// Nothing typed.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.nav == 0 && self.keys.is_empty() && self.repeat_keys.is_empty() && self.text.is_empty()
    }

    fn take(&mut self, g: Typed) {
        self.nav |= g.nav;
        self.keys.extend(g.keys);
        self.repeat_keys.extend(g.repeat_keys);
        self.text.push_str(&g.text);
    }
}

impl Input {
    pub(crate) fn pause_playback(&self) -> bool {
        self.host.as_ref().is_some_and(|h| h.pause_playback)
    }

    pub(crate) fn pause_stalled(&self) -> bool {
        self.host.as_ref().is_some_and(|h| h.pause_stalled)
    }

    /// A live pointer still belongs to independent windows while page input is suspended or recorded.
    pub(crate) fn pause_pointer_isolated(&self) -> bool {
        self.host.as_ref().is_some_and(|h| h.pause_playback || h.pause_stalled)
    }

    pub(crate) fn pause_visit(&self) -> Option<u64> {
        self.host.as_ref().and_then(|host| host.pause_input_page)
    }

    fn same_pause_input(&self, earlier: &Self) -> bool {
        self.pause_visit() == earlier.pause_visit() && self.pause_playback() == earlier.pause_playback()
    }

    /// Whether the player acted in this input (a key, a button, the wheel, the pointer moved from `pointer_was`): what
    /// it changes is what the player waits to see ([`crate::thread`]'s wait for its tick).
    pub(crate) fn acts(&self, pointer_was: [f32; 2]) -> bool {
        self.pressed != 0
            || self.released != 0
            || self.has_keys()
            || self.has_pause_navigation()
            || self.wheel != [0.0, 0.0]
            || self.pointer != pointer_was
    }

    /// The game's own controls routed to the hosted pause page (its tab turns, a Down, Back): the player is in its
    /// menu, though the UI reports `PASS_INPUT` rather than its focus then.
    pub(crate) fn has_pause_navigation(&self) -> bool {
        self.host.as_ref().is_some_and(|host| {
            host.pause_cancel || host.pause_nav.unwrap_or(0) != 0 || !host.pause_shortcuts.is_empty()
        })
    }

    fn has_keys(&self) -> bool {
        self.nav != 0
            || !self.keys.is_empty()
            || !self.repeat_keys.is_empty()
            || !self.text.is_empty()
            || !self.early.is_empty()
    }

    pub(crate) fn can_absorb(&self, earlier: &Self) -> bool {
        if self.wheels_apart(earlier) || self.pause_stalled() != earlier.pause_stalled() {
            return false;
        }
        // Only the worker knows whether a key in the game window belongs to a floating
        // window or the page. Keep it on its own tick, just like pending pointer edges.
        if !self.same_pause_input(earlier) {
            return earlier.pressed == 0
                && earlier.released == 0
                && !(earlier.focus_in == 0 && earlier.has_keys())
                && !(earlier.pause_playback() && earlier.has_pause_navigation());
        }
        // Keep the original pointer, action keys and layout for every pending edge.
        // Even an idle move could otherwise retarget a press or a release.
        self.pause_visit().is_none()
            || (earlier.pressed == 0 && earlier.released == 0 && !earlier.has_pause_navigation())
    }

    /// Add the effective Confirm, Back and Compact face-button positions for PlayStation prompts.
    /// Positions are south, east, west and north in order. An out-of-range value uses the prompt's default.
    pub fn set_playstation_action_buttons(&mut self, confirm: i32, back: i32, compact: i32) {
        if self.glyphs & 0xff == 2 {
            let slot = |position| u32::try_from(position).ok().filter(|p| *p <= 3).map_or(0, |p| p + 1);
            let gameplay = 2 | slot(confirm) << 8 | slot(back) << 12 | slot(compact) << 16;
            self.gameplay_glyphs = Some(gameplay);
            if self.glyphs == 2 {
                self.glyphs = gameplay;
            }
        }
    }

    /// This present's input over `earlier`, a present the UI did not take yet: what happened in that one (its presses,
    /// its moves, its keys and text, its wheel, its time) is kept in this one, never lost because the UI's thread was
    /// behind; the state (the pointer, the buttons held, the flags, the host) is this one's, the mouse still
    /// ([`flag::POINTER_STILL`]) only when it was in both. What went to another place than this one's does not reach this
    /// one's: keys, text and navigation typed while another system window had the focus (`focus_in`: a popped-out window's,
    /// or the game's) are parked by that focus (given back when a later merged present has it again: the focus away and
    /// back while the UI was behind loses nothing), and presses and the wheel over another pointer target (`pointer_in`)
    /// are left out. A release across pause visits ends its capture in a separate tick. An Esc pressed in a popped-out
    /// window as its mod brings it back is never a Back in the game's picture.
    pub fn absorb(&mut self, earlier: Input) {
        if !earlier.has(flag::POINTER_STILL) {
            self.flags &= !flag::POINTER_STILL;
        }
        // A tab can be replaced while the UI thread is behind, even with the same mod and page id.
        let same_page = self.same_pause_input(&earlier);
        if same_page
            && self.pause_visit().is_some()
            && self.focus_in == earlier.focus_in
            && !self.has_pause_navigation()
            && let (Some(host), Some(old)) = (&mut self.host, &earlier.host)
            && old.pause_nav.is_some()
        {
            host.pause_nav = old.pause_nav;
            host.pause_cancel = old.pause_cancel;
            host.pause_confirm = old.pause_confirm;
            host.pause_shortcuts.clone_from(&old.pause_shortcuts);
        }
        // A popped-out window owns its pointer independently of the game's pause selection.
        let same_pointer = earlier.pointer_in == self.pointer_in && (self.pointer_in != 0 || same_page);
        // (this present's own press: typing before it is taken before it, `early`; and the earlier present's own press,
        //  carried into this one: its own typing came after it and stays after it)
        let pressed_here = self.pressed;
        let pressed_earlier = same_pointer && earlier.pressed != 0;
        // (the wheel's point: the earlier one's when only it turned the wheel, over the same pointer target;
        //  wheels at two points are never taken as one: [`Self::wheels_apart`])
        if self.wheel == [0.0, 0.0] && earlier.wheel != [0.0, 0.0] && same_pointer {
            self.wheel_at = Some(earlier.wheel_point());
        }
        // (a release is kept across visits only as main's handoff allows: a press held must still end)
        if same_page || (same_pointer && self.pointer_in != 0) {
            self.released |= earlier.released;
        }
        // (the controls held in each present, in their order: a tap between two ticks is still taken, and a press after
        //  a let-go is not one chord with the press before it; the front lost in any of them is lost)
        let mut trail = earlier.pad_trail;
        trail.push(earlier.pad);
        for p in self.pad_trail.iter() {
            trail.push(p);
        }
        self.pad_trail = trail;
        self.pad_lost |= earlier.pad_lost;
        if same_pointer {
            self.pressed |= earlier.pressed;
            self.wheel = [self.wheel[0] + earlier.wheel[0], self.wheel[1] + earlier.wheel[1]];
        }
        self.dt += earlier.dt;
        if self.taken.is_none() {
            self.taken = earlier.taken;
        }
        // (the earlier present's own typing after what it had parked and what came before its own press: oldest first; no
        //  list made for it, as this runs under the UI handoff's lock)
        let before = Typed { focus_in: earlier.focus_in, ..earlier.early };
        let own = Typed {
            focus_in: earlier.focus_in,
            nav: earlier.nav,
            keys: earlier.keys,
            repeat_keys: earlier.repeat_keys,
            text: earlier.text,
        };
        let mut mine = Typed::default(); // (before the earlier present's own press, or all of it when it had none)
        let mut after = Typed::default(); // (the earlier present's own typing after its own press)
        for (g, is_own) in earlier.parked.into_iter().map(|g| (g, false)).chain([(before, false), (own, true)]) {
            // Typed input can run before the new page's first click, bypassing pause_nav.
            // Independent OS windows keep their queued events across a page turn.
            if g.is_empty() || (!same_page && g.focus_in == 0) {
                continue;
            }
            if g.focus_in == self.focus_in {
                if is_own && pressed_earlier { after.take(g) } else { mine.take(g) }
            } else if let Some(p) = self.parked.iter_mut().find(|p| p.focus_in == g.focus_in) {
                p.take(g);
            } else {
                self.parked.push(g);
            }
        }
        if pressed_here != 0 || pressed_earlier {
            // (typed before the presses now in this one, which may move the editing to another field: taken first)
            if !mine.is_empty() {
                let mut early = mine;
                early.take(std::mem::take(&mut self.early));
                self.early = early;
            }
        } else {
            self.prepend(mine);
        }
        // (typed after the earlier present's own press (a click on a field, then text there): after the presses, as its
        //  present had it, ahead of this present's own typing)
        self.prepend(after);
    }

    /// `g` ahead of this present's own keys and text.
    fn prepend(&mut self, mut g: Typed) {
        if g.is_empty() {
            return;
        }
        self.nav |= g.nav;
        g.keys.append(&mut self.keys);
        self.keys = g.keys;
        g.repeat_keys.append(&mut self.repeat_keys);
        self.repeat_keys = g.repeat_keys;
        self.text.insert_str(0, &g.text);
    }

    /// Where the wheel turned: [`Self::wheel_at`], else the pointer.
    #[must_use]
    pub fn wheel_point(&self) -> [f32; 2] {
        self.wheel_at.unwrap_or(self.pointer)
    }

    /// Taking `earlier` into this one ([`Self::absorb`]) could fill [`Self::pad_trail`] past [`PadTrail::N`]: they are
    /// two ticks, so no change of the controls (the let-go that ends a pad Keybind's chord) is written over.
    #[must_use]
    pub fn pads_apart(&self, earlier: &Input) -> bool {
        earlier.pad_trail.len() + 1 + self.pad_trail.len() > PadTrail::N
    }

    /// This one and `earlier` both turned the wheel, at two points: each scrolls what it turned over, so they are not
    /// taken as one ([`Self::absorb`]).
    #[must_use]
    pub fn wheels_apart(&self, earlier: &Input) -> bool {
        self.wheel != [0.0, 0.0] && earlier.wheel != [0.0, 0.0] && self.wheel_point() != earlier.wheel_point()
    }

    /// Held: a [`flag`].
    #[must_use]
    pub fn has(&self, f: u32) -> bool {
        self.flags & f != 0
    }
}

/// Windows' virtual-key codes the UI reads itself.
pub mod vk {
    /// Backspace.
    pub const BACK: u16 = 0x08;
    /// Tab.
    pub const TAB: u16 = 0x09;
    /// Enter.
    pub const RETURN: u16 = 0x0D;
    /// Esc.
    pub const ESCAPE: u16 = 0x1B;
    /// Page Up.
    pub const PRIOR: u16 = 0x21;
    /// Page Down.
    pub const NEXT: u16 = 0x22;
    /// End.
    pub const END: u16 = 0x23;
    /// Home.
    pub const HOME: u16 = 0x24;
    /// Left.
    pub const LEFT: u16 = 0x25;
    /// Up.
    pub const UP: u16 = 0x26;
    /// Right.
    pub const RIGHT: u16 = 0x27;
    /// Down.
    pub const DOWN: u16 = 0x28;
    /// Delete.
    pub const DELETE: u16 = 0x2E;
    /// A (with Ctrl: all).
    pub const A: u16 = 0x41;
    /// C (copy).
    pub const C: u16 = 0x43;
    /// V (paste).
    pub const V: u16 = 0x56;
    /// X (cut).
    pub const X: u16 = 0x58;
}
