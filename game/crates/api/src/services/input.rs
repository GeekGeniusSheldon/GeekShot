//! `longshot/input` (input.c, services_input.c): actions on a keybind setting's key or controller chord, the
//! player's controller as the game last read it, presses held for the game, rumble, the mouse's movement captured,
//! the filter `input.pad.intercept`, whose draft is what the game reads until the next frame, and the transforms of
//! `input.pad.transform`, applied by the host at every read with no frame of delay.
//!
//! Everything runs on the main thread at the acquire phase. With no mod holding an input permission and none of these
//! in use, the frame's step looks at the running mods' grants and returns: the game reads its controller as it always
//! did. An action, a capture and a press are a mod's own; its stop takes them back (the journal's live effects).

use std::collections::{BTreeMap, BTreeSet};

use game_sites::MainThread;

use crate::bindings::{
    ActionApi, ActionEvent, ActionOptions, AxisFactors, EventId, FilterId, HandleType, InputApi, InputPadApi,
    InputPointerApi, PadButton, PadButtons, PadDevice, PadGyro, PadState, PadTransformApi, PadTransformOptions,
    PadTransformWhen, Permission, PointerCaptureApi, PointerMoved, PressOptions, RumbleOptions, Stick, Vec3,
};
use crate::call::{CallCx, ModId};
use crate::error::{ApiError, ApiResult, ErrorClass};
use crate::journal::LiveKey;
use crate::script::ScriptHost;
use crate::value::{FromValue, Handle, ToValue};

use super::Services;
use super::slots::Slots;

/// Actions of all mods at once.
pub const ACTIONS: usize = 1024;
/// Actions of one mod at once.
pub const ACTIONS_A_MOD: usize = 128;
/// Pointer captures of all mods at once (its own pool: not the actions').
pub const CAPTURES: usize = 64;
/// Pad transforms of all mods at once (their own pool).
pub const TRANSFORMS: usize = 64;
/// Pad transforms of one mod at once.
pub const TRANSFORMS_A_MOD: usize = 8;
/// The largest factor of a transform's axis, either way.
pub const TRANSFORM_FACTOR: f64 = 4.0;
/// Presses held at once, all mods together.
pub const PRESS_RECORDS: usize = 256;
/// `input.press` calls of one mod in one frame.
pub const PRESSES_A_FRAME: u32 = 64;
/// Rumbles of one mod in one second (more are dropped, not refused).
pub const RUMBLES_A_SECOND: u32 = 10;

/// What of an action was held from while the input was not the game's: no press by it until let go.
#[derive(Clone, Copy, Default)]
struct Waits {
    key: bool,
    pad: bool,
}

struct Action {
    key: String,
    /// Its controller chord as the setting keeps it (`binds::chord`'s text; `""` none).
    pad: String,
    /// `pad` resolved with the game's faces as they were at `chord_of` (the bindings' generation): empty for none or
    /// one that can never be held; `None` until resolved.
    chord: binds::chord::Chord,
    chord_of: Option<u32>,
    /// The inputs its chord held at the last step (`Chord::pressing`): what its consume keeps from the game.
    pressing: u32,
    /// Its chord holds the Insert menu's own button (or Plus and Minus, Select with Start): said once in the log.
    menu_said: bool,
    consume: bool,
    held: bool,
    by_pad: bool,
    wait_up: Waits,
    pressed_once: bool,
    /// Its key or chord held at the last step, taken or not (a press while taken: its edge).
    down: bool,
    setting: String,
    live: LiveKey,
}

/// A mod's transform of the controller's reads (`input.pad.transform`).
struct Transform {
    tf: game_core::pad::Transform,
    /// Only while Link is in play (`when: "play"`).
    play: bool,
    live: LiveKey,
}

struct Press {
    owner: ModId,
    button: game_core::pad::Button,
    until: i64,
}

#[derive(Default)]
struct Count {
    frame: i64,
    presses: u32,
    second: i64,
    rumbles: u32,
}

/// The controller as the API reads it: buttons in `PadButton`'s order, sticks -1 to 1, and what a filter cannot change
/// (the kind of controller, its motion).
#[derive(Debug, Clone, Copy, Default, PartialEq)]
struct ApiPad {
    connected: bool,
    buttons: u32,
    stick: [f32; 4],
    device: game_core::pad::Device,
    motion: Option<game_core::pad::Motion>,
}

/// The input service's state.
pub(crate) struct InputService {
    actions: Slots<Action>,
    captures: Slots<LiveKey>,
    transforms: Slots<Transform>,
    /// The transforms together as last handed to the host: `None` none.
    transform_now: Option<game_core::pad::Transform>,
    presses: Vec<Press>,
    counts: BTreeMap<ModId, Count>,
    pad_watching: bool,
    camera_watching: bool,
    published: bool,
    pointer_on: bool,
    pad_frame: i64,
    pad_now: Option<ApiPad>,
    rumble: Option<(ModId, i64)>,
    /// The mods with a window of their own open (the UI's), which a pointer capture needs.
    pub(crate) windows: BTreeSet<ModId>,
}

impl Default for InputService {
    fn default() -> Self {
        Self {
            actions: Slots::new(HandleType::Action, ACTIONS),
            captures: Slots::new(HandleType::PointerCapture, CAPTURES),
            transforms: Slots::new(HandleType::PadTransform, TRANSFORMS),
            transform_now: None,
            presses: Vec::new(),
            counts: BTreeMap::new(),
            pad_watching: false,
            camera_watching: false,
            published: false,
            pointer_on: false,
            pad_frame: -1,
            pad_now: None,
            rumble: None,
            windows: BTreeSet::new(),
        }
    }
}

pub(super) const PAD_BUTTONS: [PadButton; 16] = [
    PadButton::A,
    PadButton::B,
    PadButton::X,
    PadButton::Y,
    PadButton::L,
    PadButton::R,
    PadButton::Zl,
    PadButton::Zr,
    PadButton::Plus,
    PadButton::Minus,
    PadButton::Ls,
    PadButton::Rs,
    PadButton::DpadLeft,
    PadButton::DpadUp,
    PadButton::DpadRight,
    PadButton::DpadDown,
];

pub(super) fn button_index(b: PadButton) -> u32 {
    PAD_BUTTONS.iter().position(|x| *x == b).map_or(0, |i| i as u32)
}

/// Whether a keybind's `pad` is no chord or one (`binds::chord`: names joined with `+`, any case).
fn chord_ok(text: &str) -> bool {
    text.is_empty() || binds::chord::valid(text)
}

impl Action {
    /// Its chord with the game's faces now (`slots`, one read of the bindings): resolved again when the bindings moved
    /// (`generation`).
    fn chord_now(&mut self, generation: u32, slots: &host_sys::bindings::PadSlots) -> binds::chord::Chord {
        if self.chord_of != Some(generation) {
            self.chord = if self.pad.is_empty() {
                binds::chord::Chord::default()
            } else {
                binds::chord::parse(&self.pad, slots.faces()).unwrap_or_default()
            };
            self.chord_of = Some(generation);
        }
        self.chord
    }
}

/// The Insert menu's own chord (`HOS_PAD_*` bits): the Open menu shortcut's controller chord (Controls > Bindings,
/// `menu_input.rs`; Home before the settings are read). Several inputs: a chord needing all of them is the menu's, never
/// an action's, the menu opens on it. One input: the menu opens as it is let go alone, so a chord holding it with
/// another (Start, then A) is an action's; it alone is the menu's, and it is taken out of a face's alternatives
/// ([`as_fired`]).
pub(crate) fn menu_button_inputs() -> u32 {
    host_sys::settings_link::now().map_or(1 << 5, |s| s.menu_shortcut_pad.cast_unsigned())
}

/// Plus and Minus (`HOS_PAD_START`, `HOS_PAD_BACK`): held together, Select with Start, the menu's always.
const MENU_PAIR: u32 = 1 << 6 | 1 << 4;

/// A chord as an action fires it, with the Insert menu's own chord `own` ([`menu_button_inputs`]): a face on its one
/// input and on another held by the other; `None` for none, or the menu's (its one input alone, all of its inputs when
/// it is several, or Plus and Minus together). Its one input with another is the action's: the menu opens as that
/// input is let go alone (`menu_input.rs`). The action step and the Keybinds page's clashes both read it, so they agree.
pub(crate) fn as_fired(chord: &binds::chord::Chord, own: u32) -> Option<binds::chord::Chord> {
    if chord.is_empty() {
        return None;
    }
    // (the Open menu chord: one input is taken out of the faces, and held with others it is theirs; several are the
    //  menu's when all held, as Plus and Minus)
    let (one, chorded) = if own.count_ones() == 1 { (own, 0) } else { (0, own) };
    let held = chord.all & one;
    let rest = binds::chord::Chord { all: chord.all & !one, ..*chord }.without(one)?;
    if rest.is_empty() {
        return None;
    }
    Some(binds::chord::Chord { all: rest.all | held, ..rest })
        .filter(|c| [MENU_PAIR, chorded].iter().all(|&m| m == 0 || c.all & m != m))
}

fn buttons_record(b: u32) -> PadButtons {
    let on = |i: u32| b >> i & 1 != 0;
    PadButtons {
        a: on(0),
        b: on(1),
        x: on(2),
        y: on(3),
        l: on(4),
        r: on(5),
        zl: on(6),
        zr: on(7),
        plus: on(8),
        minus: on(9),
        ls: on(10),
        rs: on(11),
        dpad_left: on(12),
        dpad_up: on(13),
        dpad_right: on(14),
        dpad_down: on(15),
    }
}

fn buttons_bits(p: &PadButtons) -> u32 {
    let all = [
        p.a,
        p.b,
        p.x,
        p.y,
        p.l,
        p.r,
        p.zl,
        p.zr,
        p.plus,
        p.minus,
        p.ls,
        p.rs,
        p.dpad_left,
        p.dpad_up,
        p.dpad_right,
        p.dpad_down,
    ];
    all.iter().enumerate().fold(0, |acc, (i, on)| if *on { acc | 1 << i } else { acc })
}

fn device_of(d: game_core::pad::Device) -> PadDevice {
    match d {
        game_core::pad::Device::Switch => PadDevice::Nintendo,
        game_core::pad::Device::Xbox => PadDevice::Xbox,
        game_core::pad::Device::Ps4 => PadDevice::Ps4,
        game_core::pad::Device::Ps5 => PadDevice::Ps5,
        game_core::pad::Device::SteamDeck => PadDevice::SteamDeck,
        game_core::pad::Device::Keyboard => PadDevice::Keyboard,
    }
}

/// The host's motion as the API's: turns a second as degrees a second; a reading that is no number, none.
fn gyro_of(m: &game_core::pad::Motion) -> Option<PadGyro> {
    let v = |a: [f32; 3], scale: f64| Vec3 {
        x: f64::from(a[0]) * scale,
        y: f64::from(a[1]) * scale,
        z: f64::from(a[2]) * scale,
    };
    m.accel
        .iter()
        .chain(&m.gyro)
        .all(|x| x.is_finite())
        .then(|| PadGyro { rate: v(m.gyro, 360.0), accel: v(m.accel, 1.0) })
}

/// The record a mod sees: the controller read (none: not watched, or not read yet: nothing held, and the kind of
/// controller asked of the host).
fn state_of(frame: i64, p: Option<ApiPad>) -> PadState {
    let device = p.map_or_else(game_core::pad::device, |p| p.device);
    let p = p.unwrap_or_default();
    PadState {
        frame,
        connected: p.connected,
        buttons: buttons_record(p.buttons),
        left: Stick { x: f64::from(p.stick[0]), y: f64::from(p.stick[1]) },
        right: Stick { x: f64::from(p.stick[2]), y: f64::from(p.stick[3]) },
        device: device_of(device),
        gyro: p.motion.as_ref().and_then(gyro_of),
    }
}

/// The kind of controller now, as [`state_of`] gives it (`pad.device`, which needs no permission): the frame's read's
/// while the pad is watched, else the host's.
fn device_now(i: &mut InputService, frame: i64) -> PadDevice {
    device_of(i.pad_read(frame).map_or_else(game_core::pad::device, |p| p.device))
}

/// What the map's cursor takes from the game while it is shown: A (its choice). Its right stick is taken by
/// [`map_kept`].
const MAP_TAKES: u32 = game_core::pad::Button::A.bit();

/// The controller as the game reads it while the map's cursor is shown (`map`): its right stick at rest.
fn map_kept(p: ApiPad, map: bool) -> ApiPad {
    if map { ApiPad { stick: [p.stick[0], p.stick[1], 0.0, 0.0], ..p } } else { p }
}

fn host_pad(p: &ApiPad) -> game_core::pad::Pad {
    game_core::pad::Pad { connected: i32::from(p.connected), buttons: p.buttons, stick: p.stick }
}

/// A transform's options read: its factors checked (finite, within [`TRANSFORM_FACTOR`] either way), each part left
/// out as read.
fn transform_of(o: &PadTransformOptions) -> ApiResult<(game_core::pad::Transform, bool)> {
    fn factor(v: Option<f64>, what: &str) -> ApiResult<f32> {
        let Some(v) = v else { return Ok(1.0) };
        if !v.is_finite() || v.abs() > TRANSFORM_FACTOR {
            return Err(ApiError::argument(format!("{what} must be a number from -4 to 4, not {v}")));
        }
        #[allow(clippy::cast_possible_truncation)] // (within -4 to 4)
        Ok(v as f32)
    }
    fn pair(a: Option<&AxisFactors>, what: &str) -> ApiResult<[f32; 2]> {
        Ok([
            factor(a.and_then(|a| a.x), &format!("options.{what}.x"))?,
            factor(a.and_then(|a| a.y), &format!("options.{what}.y"))?,
        ])
    }
    let [lx, ly] = pair(o.left.as_ref(), "left")?;
    let [rx, ry] = pair(o.right.as_ref(), "right")?;
    let mouse = pair(o.mouse.as_ref(), "mouse")?;
    let m = o.motion.as_ref();
    let motion = u32::from(m.and_then(|m| m.x) == Some(true))
        | u32::from(m.and_then(|m| m.y) == Some(true)) << 1
        | u32::from(m.and_then(|m| m.z) == Some(true)) << 2;
    let tf = game_core::pad::Transform { stick: [lx, ly, rx, ry], mouse, motion, reserved: 0 };
    Ok((tf, o.when == Some(PadTransformWhen::Play)))
}

/// Transforms one after the other: their factors multiplied (in f64, so 64 of them neither overflow nor turn a 0 into
/// NaN), the product held to -4 to 4 as each one is; an axis of the motion reversed twice is as read.
fn transforms_then<'a>(all: impl Iterator<Item = &'a game_core::pad::Transform>) -> game_core::pad::Transform {
    let (mut factors, mut motion) = ([1.0f64; 6], 0);
    for t in all {
        for (f, x) in factors.iter_mut().zip(t.stick.iter().chain(&t.mouse)) {
            *f *= f64::from(*x);
        }
        motion ^= t.motion;
    }
    let f = factors.map(|f| f.clamp(-TRANSFORM_FACTOR, TRANSFORM_FACTOR) as f32);
    game_core::pad::Transform { stick: [f[0], f[1], f[2], f[3]], mouse: [f[4], f[5]], motion, reserved: 0 }
}

impl InputService {
    /// The player's controller in this frame, read once a frame (a torn read keeps the last).
    fn pad_read(&mut self, frame: i64) -> Option<ApiPad> {
        if self.pad_frame != frame {
            self.pad_frame = frame;
            if !self.pad_watching {
                self.pad_now = None;
            } else {
                match game_core::pad::last() {
                    game_core::pad::PadRead::Read(p) => {
                        self.pad_now = Some(ApiPad {
                            connected: p.connected != 0,
                            buttons: p.buttons & 0xffff,
                            stick: p.stick,
                            device: game_core::pad::device(),
                            motion: game_core::pad::motion(),
                        });
                    }
                    game_core::pad::PadRead::NotYet => self.pad_now = None,
                    game_core::pad::PadRead::Torn => {}
                }
            }
        }
        self.pad_now
    }

    /// With no action nor filter: while the map's cursor is shown (`map`), the game reads the player's controller with
    /// its right stick at rest and without A; else what was published for it is let go.
    fn map_take(&mut self, pad: Option<ApiPad>, map: bool) {
        if map {
            let kept = pad.filter(|p| p.connected).map(|p| map_kept(p, true));
            game_core::pad::set(kept.as_ref().map(host_pad).as_ref(), MAP_TAKES);
            self.published = true;
        } else if self.published && self.consumed() == 0 {
            game_core::pad::set(None, 0);
            self.published = false;
        }
    }

    /// The buttons the actions keep from the game, in the API's order: those a consuming action's chord presses by the
    /// bindings now, while the chord holds it.
    fn consumed(&self) -> u32 {
        let inputs = self
            .actions
            .iter()
            .filter(|(_, _, a)| a.consume && a.held && a.by_pad)
            .fold(0, |c, (_, _, a)| c | a.pressing);
        if inputs == 0 {
            0
        } else {
            host_sys::input::api_from_hid(host_sys::bindings::PadSlots::now().controls_pressed(inputs))
        }
    }

    /// A button's end over every mod's presses still held.
    fn press_end(&self, button: game_core::pad::Button, now: i64) -> i64 {
        self.presses.iter().filter(|p| p.button == button && p.until > now).map(|p| p.until).max().unwrap_or(0)
    }
}

impl Services {
    /// A mod's window of its own opened or closed (the UI's): a pointer capture applies only while it is open.
    pub fn set_window_open(&self, id: &ModId, open: bool) {
        let mut i = self.input.borrow_mut();
        if open {
            i.windows.insert(id.clone())
        } else {
            i.windows.remove(id)
        };
    }

    fn input_settle(&mut self, filters: usize) {
        // (a camera rig looking by the right stick reads the controller too, and a pad filter takes it as its draft:
        // the test runner's holds input.write only while its setup subscribes; an action's chord, which needs no
        // permission, reads its buttons)
        let chords = self.input.get_mut().actions.iter().any(|(_, _, a)| !a.pad.is_empty());
        let want_pad = filters > 0
            || chords
            || self.map_cursor_wanted()
            || self.held_by_any_p(Permission::InputRead)
            || self.held_by_any_p(Permission::InputWrite)
            || self.camera.get_mut().wants_stick();
        // (the UI's world roots and placed sounds use the view too)
        let want_camera = [Permission::StateRead, Permission::CameraWrite, Permission::UiHud, Permission::Audio]
            .into_iter()
            .any(|p| self.held_by_any_p(p));
        let i = self.input.get_mut();
        if want_pad != i.pad_watching {
            game_core::pad::watch(want_pad);
            i.pad_watching = want_pad;
            i.pad_frame = -1;
            i.pad_now = None;
        }
        if want_camera != i.camera_watching {
            game_core::camera::watch(want_camera);
            i.camera_watching = want_camera;
        }
        // (nothing of a mod's left: the game reads the controller as it always did, and its mouse look has the mouse)
        if i.published && filters == 0 && i.consumed() == 0 {
            game_core::pad::set(None, 0);
            i.published = false;
        }
        if i.pointer_on && i.captures.len() == 0 {
            game_core::pad::pointer_hold(false);
            i.pointer_on = false;
        }
    }

    /// The input's frame, after `update`: actions' pressed and released, the pointer's moves, then the filters on a
    /// draft of the controller.
    pub(crate) fn input_step(&mut self, main: &MainThread, scripts: &mut dyn ScriptHost) {
        // (the host's key presses taken every frame, actions or none: a press is never kept for an action made later)
        let presses = host_sys::input::key_take_presses();
        let filters = scripts.filter_subscribed(FilterId::InputPadIntercept as u16);
        self.input_settle(filters);
        // (a transform of play's on or off as Link's play starts and ends: the host applies it at every read)
        self.transform_publish();
        self.hud_step(main);
        let frame = self.frame_no();
        let (live, pad) = {
            let i = self.input.get_mut();
            (i.actions.len() + i.captures.len(), i.pad_read(frame))
        };
        // (a camera rig looking by the right stick turns by the player's own, before any filter)
        let stick = pad.filter(|p| p.connected).map(|p| [p.stick[2], p.stick[3]]);
        self.camera.get_mut().turn_step(stick, host_sys::time::now_ns());
        // (a colliding rig's ray answered and the next asked)
        self.camera.get_mut().collide_step(main, frame);
        // (an actor a rig follows gone: the game's view)
        self.camera.get_mut().follow_step(main);
        // (the map's cursor shown on the pause map: the right stick and A are its, kept from the game, whose right
        //  stick would change the floor under it; the floor goes by the wheel and `map.setFloor`)
        let map = self.map_cursor_shown();
        if live == 0 && filters == 0 {
            self.input.get_mut().map_take(pad, map);
            return;
        }
        // (a chord is the controllers' own inputs, whatever the game's controls are bound to (binds::chord), as the game's
        // input took them: while an exclusive source or a replay gives the game its input, the inputs that press the
        // buttons of its word, not the player's pads; one read of the bindings for all of it)
        let generation = host_sys::bindings::generation();
        let slots = host_sys::bindings::PadSlots::now();
        let source = host_sys::devices::pad_raw_player();
        // (the menu samples the player's pads: only a chord fired from them tells it, not a replay's or a bridge's)
        let live = matches!(source, host_sys::devices::ChordSource::Pads(_));
        let raw = match source {
            host_sys::devices::ChordSource::Pads(raw) => raw,
            host_sys::devices::ChordSource::Given(word) => slots.inputs_pressing(word),
            host_sys::devices::ChordSource::Game => slots
                .inputs_pressing(pad.filter(|p| p.connected).map_or(0, |p| host_sys::input::hid_from_api(p.buttons))),
        } & binds::chord::INPUTS;
        let mut menu_inputs = None;
        // (a popped-out window with the keyboard leaves the controllers to the game: each has its own)
        let taken = host_sys::input::input_taken();
        let pads_taken = host_sys::input::pads_taken();
        // (Shift+F8 reloads every folder mod: an action on F8 is not held while Shift is)
        let shift = host_sys::input::key_down("Shift") == Some(true);
        let mut fired: Vec<(EventId, Handle)> = Vec::new();
        let mut close_on: Vec<(ModId, String)> = Vec::new();
        for (h, owner, a) in self.input.get_mut().actions.iter_mut() {
            // (taken: a press of its key or chord goes to the UI thread, which closes the mod's focused Window if
            // that Window's closeOn names this action; the action itself waits until it is let go. The key read as
            // it is (key_held: key_down reads every key up while the input is taken), and a press latched by the host
            // (a tap between two frames, the control bridge's) counts as one)
            let f8_shifted = a.key == "F8" && shift;
            let tapped = !a.key.is_empty() && presses.has(&a.key) && !f8_shifted;
            let held_key = !a.key.is_empty() && host_sys::input::key_held(&a.key) == Some(true) && !f8_shifted;
            let chord = a.chord_now(generation, &slots);
            // (the menu's own button is the menu's: a face on it and on another input is held by the other; it alone, all
            // of the menu's chord, or Plus and Minus together, is the menu's, never an action's)
            let own = *menu_inputs.get_or_insert_with(menu_button_inputs);
            let usable = as_fired(&chord, own);
            let menu = !chord.is_empty() && usable.is_none();
            if menu && !a.menu_said {
                a.menu_said = true;
                host_sys::log::warn(&format!(
                    "mods: {owner}: action {}'s pad {:?} holds the Insert menu's own button: the menu takes it, never \
                     the action",
                    a.setting, a.pad
                ));
            }
            let by_chord = usable.is_some_and(|c| c.held(raw));
            a.pressing = usable.map_or(0, |c| c.pressing(raw));
            let down = held_key || by_chord;
            if (tapped || held_key) && !a.down {
                host_sys::log::info(&format!(
                    "mods: {owner}: action {}'s key {} seen (a tap {tapped}, held {held_key}, the input taken {taken}; \
                     the action held {}, waiting for a let-go {})",
                    a.setting, a.key, a.held, a.wait_up.key
                ));
            }
            let down_taken = (taken && held_key) || (pads_taken && by_chord);
            if !a.down && (down_taken || (taken && tapped)) {
                host_sys::log::info(&format!(
                    "mods: {owner}: action {} pressed while the input is taken: its window's closeOn asked",
                    a.setting
                ));
                close_on.push((owner.clone(), a.setting.clone()));
            }
            a.down = down;
            let by_key = !taken && held_key;
            let by_pad = !pads_taken && by_chord;
            // (only a key or chord held while taken waits for its let-go: a scripted run's unfocused window reads
            // taken at every frame no bridge key is held, and an action whose key was up all that while fires at once)
            // (each by itself: a key held in a popped-out window never keeps the chord from the controller)
            a.wait_up.key = held_key && (taken || a.wait_up.key);
            a.wait_up.pad = by_chord && (pads_taken || a.wait_up.pad);
            a.by_pad = by_pad && !a.wait_up.pad;
            let held = (by_key && !a.wait_up.key) || a.by_pad;
            // (a tap no frame saw held: pressed and released at once, both this frame)
            if !taken && tapped && !held && !a.held && !a.wait_up.key {
                log_first(a, owner, true);
                fired.push((EventId::ActionPressed, h));
                fired.push((EventId::ActionReleased, h));
                continue;
            }
            if held == a.held {
                continue;
            }
            a.held = held;
            if held {
                log_first(a, owner, by_key);
                // (its chord holds the menu's one button (Start, then A): that button's let-go is this chord's, not
                //  a tap of the menu's, even if no present saw the other press)
                if live && a.by_pad && own.count_ones() == 1 && usable.is_some_and(|c| c.all & own != 0) {
                    super::menu_input::chorded();
                }
            }
            fired.push((if held { EventId::ActionPressed } else { EventId::ActionReleased }, h));
        }
        for (id, action) in close_on {
            self.ui_close_on(&id, &action);
        }
        for (ev, h) in fired {
            scripts.fire_handle(main, self, ev as u16, h, &ActionEvent { frame }.to_value());
        }
        // (the pointer: only for a mod with an open window or the camera; the game's mouse look leaves it meanwhile)
        let holder = self.claims.get_mut().holder("camera").map(ModId::new);
        let capture = {
            let i = self.input.get_mut();
            i.captures.iter().find(|(_, o, _)| i.windows.contains(*o) || holder.as_ref() == Some(*o)).map(|(h, _, _)| h)
        };
        if let Some(h) = capture
            && let Some((dx, dy)) = host_sys::input::pointer_take()
            && (dx != 0.0 || dy != 0.0)
        {
            scripts.fire_handle(
                main,
                self,
                EventId::PointerCaptureMoved as u16,
                h,
                &PointerMoved { frame, dx, dy }.to_value(),
            );
        }
        {
            let i = self.input.get_mut();
            if capture.is_some() != i.pointer_on {
                game_core::pad::pointer_hold(capture.is_some());
                i.pointer_on = capture.is_some();
            }
        }
        // (the filters, on a draft of the player's controller; what they leave the game reads until the next frame)
        let consume = self.input.get_mut().consumed() | if map { MAP_TAKES } else { 0 };
        if filters > 0
            && let Some(p) = pad
        {
            let draft = state_of(frame, Some(p));
            let out = match scripts.filter(main, self, FilterId::InputPadIntercept as u16, draft.to_value()) {
                Some(v) => match PadState::from_value(&v, "the draft") {
                    Ok(d) => ApiPad {
                        connected: true,
                        buttons: buttons_bits(&d.buttons),
                        stick: [d.left.x as f32, d.left.y as f32, d.right.x as f32, d.right.y as f32],
                        ..p
                    },
                    Err(_) => p,
                },
                // (cancelled: no button, the sticks at rest, the controller still there)
                None => ApiPad { buttons: 0, stick: [0.0; 4], ..p },
            };
            // (a filter's mod stopped in this round: what it left is not the game's)
            let still = scripts.filter_subscribed(FilterId::InputPadIntercept as u16) > 0;
            let i = self.input.get_mut();
            if still {
                game_core::pad::set(Some(&host_pad(&map_kept(out, map))), consume);
                i.published = true;
            } else if map {
                game_core::pad::set(Some(&host_pad(&map_kept(p, true))), consume);
                i.published = true;
            } else if consume != 0 || i.published {
                game_core::pad::set(None, consume);
                i.published = consume != 0;
            }
        } else {
            let i = self.input.get_mut();
            if map {
                let kept = pad.filter(|p| p.connected).map(|p| map_kept(p, true));
                game_core::pad::set(kept.as_ref().map(host_pad).as_ref(), consume);
                i.published = true;
            } else if consume != 0 {
                game_core::pad::set(None, consume);
                i.published = true;
            } else if i.published {
                game_core::pad::set(None, 0);
                i.published = false;
            }
        }
    }

    fn action_drop(&self, id: &ModId, h: Handle) -> Option<LiveKey> {
        self.input.borrow_mut().actions.remove(id, h).map(|a| a.live)
    }

    fn capture_drop(&self, id: &ModId, h: Handle) -> Option<LiveKey> {
        self.input.borrow_mut().captures.remove(id, h)
    }

    fn transform_drop(&self, id: &ModId, h: Handle) -> Option<LiveKey> {
        let live = self.input.borrow_mut().transforms.remove(id, h).map(|t| t.live);
        self.transform_publish();
        live
    }

    /// Mod `id`'s transforms given back, as its `release` would (the player took back its `input.write`: what a mod may
    /// no longer do it must not keep doing).
    pub(crate) fn transforms_withdrawn(&self, id: &ModId) {
        let held: Vec<Handle> =
            self.input.borrow().transforms.iter().filter(|(_, o, _)| *o == id).map(|(h, _, _)| h).collect();
        for h in held {
            self.live_end(self.transform_drop(id, h));
        }
    }

    /// The mods' transforms one after the other, handed to the host when that changes:
    /// those of play's only while Link is in play ([`game_core::pad::in_play`]).
    fn transform_publish(&self) {
        let mut i = self.input.borrow_mut();
        if i.transforms.len() == 0 && i.transform_now.is_none() {
            return;
        }
        let mut play = None;
        let all = transforms_then(
            i.transforms
                .iter()
                .filter(|(_, _, t)| !t.play || *play.get_or_insert_with(game_core::pad::in_play))
                .map(|(_, _, t)| &t.tf),
        );
        let next = (all != game_core::pad::Transform::default()).then_some(all);
        if next != i.transform_now {
            game_core::pad::transform(next.as_ref());
            i.transform_now = next;
        }
    }

    /// A stopped mod's presses taken back (each button held until the other mods' end) and its rumble ended.
    pub(crate) fn input_gone(&self, id: &ModId) {
        let mut i = self.input.borrow_mut();
        i.counts.remove(id);
        let now = host_sys::time::now_ns();
        let mut touched = Vec::new();
        i.presses.retain(|p| {
            if &p.owner == id {
                if p.until > now && !touched.contains(&p.button) {
                    touched.push(p.button);
                }
                false
            } else {
                true
            }
        });
        for b in touched {
            game_core::pad::press_set(b, i.press_end(b, now));
        }
        if i.rumble.as_ref().is_some_and(|(m, _)| m == id) {
            if i.rumble.as_ref().is_some_and(|(_, until)| now < *until) {
                host_sys::input::rumble(0.0, 0);
            }
            i.rumble = None;
        }
    }

    /// A keybind setting of `id` changed (the Mods tab's rebind, a reset, the mod's own set): its actions on it take its
    /// key and chord now, as `input.action` read them when it made them.
    pub(crate) fn actions_rebind(&mut self, id: &ModId, setting: &str) {
        if !self.input.get_mut().actions.iter_mut().any(|(_, o, a)| o == id && a.setting == setting) {
            return;
        }
        let Some(m) = self.manifest(id.as_str()) else { return };
        let found = self.settings.get_mut().keybind(self.storage.get_mut(), id.as_str(), &m, setting);
        let Ok(Some((key, pad))) = found else { return };
        let (key, pad) = (key.unwrap_or_default(), pad.unwrap_or_default());
        if !chord_ok(&pad) {
            host_sys::log::warn(&format!("mods: {id}: action {setting}'s pad {pad:?} is no chord: it keeps its last"));
            return;
        }
        for (_, owner, a) in self.input.get_mut().actions.iter_mut() {
            if owner == id && a.setting == setting {
                a.key.clone_from(&key);
                a.pad.clone_from(&pad);
                a.chord_of = None;
                a.menu_said = false;
            }
        }
        host_sys::log::info(&format!("mods: {id}: action {setting} now on key {key:?} and pad {pad:?}"));
    }
}

impl InputApi for Services {
    fn action(&self, cx: &mut CallCx<'_>, setting: &str, options: &ActionOptions) -> ApiResult<Handle> {
        let main = cx.main()?;
        let m = self.manifest_of(cx)?;
        let id = cx.mod_id.clone();
        let found = self.settings.borrow().keybind(&self.storage.borrow(), id.as_str(), &m, setting);
        let (key, pad) = match found {
            Ok(Some(kp)) => kp,
            Ok(None) => {
                return Err(ApiError::new(
                    ErrorClass::UnknownName,
                    format!("no setting {setting:?} in mod.toml's \"settings\""),
                ));
            }
            Err(crate::settings::NotKeybind) => {
                return Err(ApiError::argument(format!(
                    "the setting {setting:?} is not a keybind (its \"type\" is not \"keybind\")"
                )));
            }
        };
        let (key, pad) = (key.unwrap_or_default(), pad.unwrap_or_default());
        if !chord_ok(&pad) {
            return Err(ApiError::argument(format!(
                "the setting {setting:?}'s \"pad\" is {pad:?}: controller button names joined with +, such as \"l+r\""
            )));
        }
        let consume = options.consume == Some(true);
        if consume && !self.holds_p(&id, Permission::InputWrite) {
            return Err(ApiError::permission("input.write").with_field(0, "input.write"));
        }
        let live = self.live_key();
        let h = {
            let mut i = self.input.borrow_mut();
            if i.actions.count_of(&id) >= ACTIONS_A_MOD {
                return Err(ApiError::limit(format!("a mod may have {ACTIONS_A_MOD} actions at once")));
            }
            let a = Action {
                key: key.clone(),
                pad: pad.clone(),
                chord: binds::chord::Chord::default(),
                chord_of: None,
                pressing: 0,
                menu_said: false,
                consume,
                held: false,
                by_pad: false,
                wait_up: Waits::default(),
                pressed_once: false,
                down: false,
                setting: setting.to_owned(),
                live,
            };
            i.actions
                .insert(&id, a)
                .ok_or_else(|| ApiError::limit(format!("the mods have {ACTIONS} actions at once already")))?
        };
        match (key.is_empty(), pad.is_empty()) {
            (false, false) => host_sys::log::info(&format!("mods: {id}: action {setting} on key {key} and pad {pad}")),
            (false, true) => host_sys::log::info(&format!("mods: {id}: action {setting} on key {key}")),
            (true, false) => host_sys::log::info(&format!("mods: {id}: action {setting} on pad {pad}")),
            (true, true) => {
                host_sys::log::info(&format!("mods: {id}: action {setting} on no key and no pad: nothing holds it"))
            }
        }
        if !key.is_empty() && host_sys::input::key_down(&key).is_none() {
            host_sys::log::warn(&format!(
                "mod runtime: {id}: the action {setting:?}'s key {key:?} is not a key Longshot knows: only its controller buttons hold it"
            ));
        }
        let owner = id.clone();
        self.live_hold(main, &id, live, format!("the action {setting}"), move |s, _| {
            s.action_drop(&owner, h);
        });
        Ok(h)
    }

    fn press(&self, cx: &mut CallCx<'_>, button: PadButton, options: &PressOptions) -> ApiResult<()> {
        let seconds = options.seconds.unwrap_or(0.1);
        if !(0.01..=60.0).contains(&seconds) {
            return Err(ApiError::argument(format!("seconds is from 0.01 to 60, given {seconds}")));
        }
        let frame = self.frame_no();
        let mut i = self.input.borrow_mut();
        let c = i.counts.entry(cx.mod_id.clone()).or_default();
        if c.frame != frame {
            c.frame = frame;
            c.presses = 0;
        }
        c.presses += 1;
        if c.presses > PRESSES_A_FRAME {
            return Err(ApiError::limit(format!("a mod may press {PRESSES_A_FRAME} times a frame")));
        }
        let now = host_sys::time::now_ns();
        let until = now + (seconds * 1e9) as i64;
        i.presses.retain(|p| p.until > now);
        if i.presses.len() >= PRESS_RECORDS {
            return Err(ApiError::limit(format!("the mods hold {PRESS_RECORDS} presses at once already")));
        }
        let Some(b) = game_core::pad::Button::from_index(button_index(button)) else { return Ok(()) };
        i.presses.push(Press { owner: cx.mod_id.clone(), button: b, until });
        game_core::pad::press(b, until);
        Ok(())
    }

    fn rumble(&self, cx: &mut CallCx<'_>, options: &RumbleOptions) -> ApiResult<()> {
        let strength = options.strength.unwrap_or(0.5);
        let seconds = options.seconds.unwrap_or(0.2);
        if !(0.0..=1.0).contains(&strength) {
            return Err(ApiError::argument(format!("strength is from 0 to 1, given {strength}")));
        }
        if !(0.01..=2.0).contains(&seconds) {
            return Err(ApiError::argument(format!("seconds is from 0.01 to 2, given {seconds}")));
        }
        let now = host_sys::time::now_ns();
        let mut i = self.input.borrow_mut();
        let c = i.counts.entry(cx.mod_id.clone()).or_default();
        if c.second != now / 1_000_000_000 {
            c.second = now / 1_000_000_000;
            c.rumbles = 0;
        }
        c.rumbles += 1;
        if c.rumbles > RUMBLES_A_SECOND {
            return Ok(()); // (dropped, not refused: the guide says so)
        }
        i.rumble = Some((cx.mod_id.clone(), now + (seconds * 1e9) as i64));
        host_sys::input::rumble(strength, (seconds * 1000.0) as i32);
        Ok(())
    }
}

impl InputPadApi for Services {
    fn state(&self, _cx: &mut CallCx<'_>) -> ApiResult<PadState> {
        let frame = self.frame_no();
        let p = self.input.borrow_mut().pad_read(frame);
        Ok(state_of(frame, p))
    }

    fn device(&self, _cx: &mut CallCx<'_>) -> ApiResult<PadDevice> {
        Ok(device_now(&mut self.input.borrow_mut(), self.frame_no()))
    }

    fn transform(&self, cx: &mut CallCx<'_>, options: &PadTransformOptions) -> ApiResult<Handle> {
        let main = cx.main()?;
        let (tf, play) = transform_of(options)?;
        let id = cx.mod_id.clone();
        let live = self.live_key();
        let h = {
            let mut i = self.input.borrow_mut();
            if i.transforms.count_of(&id) >= TRANSFORMS_A_MOD {
                return Err(ApiError::limit(format!("the mod has {TRANSFORMS_A_MOD} pad transforms at once already")));
            }
            i.transforms
                .insert(&id, Transform { tf, play, live })
                .ok_or_else(|| ApiError::limit(format!("the mods have {TRANSFORMS} pad transforms at once already")))?
        };
        let owner = id.clone();
        self.live_hold(main, &id, live, "a pad transform".into(), move |s, _| {
            s.transform_drop(&owner, h);
        });
        self.transform_publish();
        Ok(h)
    }
}

impl InputPointerApi for Services {
    fn capture(&self, cx: &mut CallCx<'_>) -> ApiResult<Handle> {
        let main = cx.main()?;
        let id = cx.mod_id.clone();
        let live = self.live_key();
        let h = {
            let mut i = self.input.borrow_mut();
            if i.captures.count_of(&id) > 0 {
                return Err(ApiError::context("the mod has a pointer capture already: release it first"));
            }
            i.captures
                .insert(&id, live)
                .ok_or_else(|| ApiError::limit(format!("the mods have {CAPTURES} pointer captures at once already")))?
        };
        let owner = id.clone();
        self.live_hold(main, &id, live, "a pointer capture".into(), move |s, _| {
            s.capture_drop(&owner, h);
        });
        Ok(h)
    }
}

impl ActionApi for Services {
    fn held(&self, cx: &mut CallCx<'_>, this: Handle) -> ApiResult<bool> {
        self.input.borrow().actions.get(cx.mod_id, this).map(|a| a.held).ok_or_else(|| ApiError::stale("action"))
    }

    fn release(&self, cx: &mut CallCx<'_>, this: Handle) -> ApiResult<()> {
        self.live_end(self.action_drop(cx.mod_id, this));
        Ok(())
    }
}

impl PadTransformApi for Services {
    fn set(&self, cx: &mut CallCx<'_>, this: Handle, options: &PadTransformOptions) -> ApiResult<()> {
        let (tf, play) = transform_of(options)?;
        {
            let mut i = self.input.borrow_mut();
            let t = i.transforms.get_mut(cx.mod_id, this).ok_or_else(|| ApiError::stale("pad transform"))?;
            (t.tf, t.play) = (tf, play);
        }
        self.transform_publish();
        Ok(())
    }

    fn release(&self, cx: &mut CallCx<'_>, this: Handle) -> ApiResult<()> {
        self.live_end(self.transform_drop(cx.mod_id, this));
        Ok(())
    }
}

impl PointerCaptureApi for Services {
    fn release(&self, cx: &mut CallCx<'_>, this: Handle) -> ApiResult<()> {
        self.live_end(self.capture_drop(cx.mod_id, this));
        Ok(())
    }
}

/// The action's first press this run, said once.
fn log_first(a: &mut Action, owner: &ModId, by_key: bool) {
    if a.pressed_once {
        return;
    }
    a.pressed_once = true;
    host_sys::log::info(&format!(
        "mods: {owner}: action {} pressed, its first time (by {})",
        a.setting,
        if by_key { format!("key {}", a.key) } else { "its pad chord".into() }
    ));
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_pointer_capture_ends_given_back_or_with_its_mod() {
        services().live_handle_ends(
            |s, cx| InputPointerApi::capture(s, cx).unwrap(),
            |s, cx, h| PointerCaptureApi::release(s, cx, h).unwrap(),
            |s, id| s.input.borrow().captures.count_of(id),
        );
    }

    #[test]
    fn chords_read_button_names_in_any_case() {
        assert!(chord_ok("l+R") && chord_ok("dpadUp") && chord_ok("Home") && chord_ok(""));
        assert!(!chord_ok("l+") && !chord_ok("q"));
    }

    #[test]
    fn buttons_round_trip_through_the_record() {
        let b = 0b1010_0000_0000_0101;
        assert_eq!(buttons_bits(&buttons_record(b)), b);
    }
    fn services() -> Services {
        host_sys::fake::reset();
        Services::for_tests(std::sync::Arc::new(crate::disk::MemDisk::new()))
    }

    #[test]
    fn the_players_pad_is_read_in_the_apis_order_and_a_torn_read_keeps_the_last() {
        use host_sys::fake;
        let s = services();
        let mut i = s.input.borrow_mut();
        assert_eq!(i.pad_read(1), None, "not watched: none");
        i.pad_watching = true;
        // (the host's record: L is the HID's bit 6, the left stick's press its bit 4)
        fake::set_pad(Some(host_sys::ffi::HosPad { connected: 1, buttons: 1 << 6 | 1 << 4, stick: [0, 32767, 0, 0] }));
        let p = i.pad_read(2).expect("a read");
        assert!(p.connected);
        assert_eq!(p.buttons, 1 << 4 | 1 << 10, "L (API 4) and the left stick's press (API 10)");
        assert_eq!(p.buttons, 1 << button_index(PadButton::L) | 1 << button_index(PadButton::Ls));
        assert_eq!(p.stick, [0.0, 1.0, 0.0, 0.0]);
        fake::set_pad(None);
        assert_eq!(i.pad_read(2), Some(p), "read once a frame");
        fake::set_pad_torn(true);
        assert_eq!(i.pad_read(3), Some(p), "torn: the last kept");
        fake::set_pad_torn(false);
        assert_eq!(i.pad_read(4), None, "none since watching began");
    }

    #[test]
    fn the_state_has_the_kind_of_controller_and_its_motion_in_degrees() {
        use host_sys::fake;
        let s = services();
        let mut i = s.input.borrow_mut();
        // (not watched: no read, the kind still asked of the host; host 5 is the keyboard)
        fake::set_pad_device(5);
        let st = state_of(1, i.pad_read(1));
        assert_eq!((st.device, st.gyro), (PadDevice::Keyboard, None));
        i.pad_watching = true;
        fake::set_pad(Some(host_sys::ffi::HosPad { connected: 1, buttons: 0, stick: [0; 4] }));
        fake::set_pad_device(3);
        fake::set_pad_motion(Some(game_core::pad::Motion { accel: [0.0, 0.0, -1.0], gyro: [0.5, -0.25, 0.0] }));
        let st = state_of(2, i.pad_read(2));
        assert_eq!(st.device, PadDevice::Ps5);
        let g = st.gyro.expect("motion");
        assert_eq!((g.rate.x, g.rate.y, g.rate.z), (180.0, -90.0, 0.0), "turns a second as degrees");
        assert_eq!((g.accel.x, g.accel.y, g.accel.z), (0.0, 0.0, -1.0), "G as it is");
        // (a controller lying still, and a reading that is no number: none)
        fake::set_pad_motion(None);
        assert_eq!(state_of(3, i.pad_read(3)).gyro, None);
        fake::set_pad_motion(Some(game_core::pad::Motion { accel: [f32::NAN; 3], gyro: [0.0; 3] }));
        assert_eq!(state_of(4, i.pad_read(4)).gyro, None);
        // (every kind by the host's number, an unknown one the keyboard)
        let kinds = [0, 1, 2, 3, 4, 5, 9].map(|n| device_of(game_core::pad::Device::from_host(n)));
        assert_eq!(
            kinds,
            [
                PadDevice::Nintendo,
                PadDevice::Xbox,
                PadDevice::Ps4,
                PadDevice::Ps5,
                PadDevice::SteamDeck,
                PadDevice::Keyboard,
                PadDevice::Keyboard
            ]
        );
    }

    #[test]
    fn a_filter_cannot_change_the_kind_of_controller_or_its_motion() {
        let spec = crate::bindings::FILTERS
            .iter()
            .find(|f| matches!(f.id, FilterId::InputPadIntercept))
            .expect("the pad's filter");
        assert_eq!(spec.readonly, ["frame", "connected", "device", "gyro"]);
    }

    #[test]
    fn a_stopped_mods_presses_are_let_go_to_the_others_end_and_its_rumble_ended() {
        use game_core::pad::Button;
        use host_sys::fake;
        let s = services();
        fake::set_now(1_000);
        let (a, b) = (ModId::new("a"), ModId::new("b"));
        {
            let mut i = s.input.borrow_mut();
            for (owner, button, until) in [(&a, Button::L, 5_000), (&b, Button::L, 3_000), (&a, Button::A, 4_000)] {
                i.presses.push(Press { owner: owner.clone(), button, until });
                game_core::pad::press(button, until);
            }
            i.rumble = Some((a.clone(), 2_000));
        }
        // (the host's presses by the HID's bits: A 0, L 6)
        assert_eq!(fake::pad_presses()[6], 5_000);
        assert_eq!(fake::pad_presses()[0], 4_000);
        s.input_gone(&a);
        assert_eq!(fake::pad_presses()[6], 3_000, "L held to b's end");
        assert_eq!(fake::pad_presses()[0], 0, "A let go");
        assert_eq!(fake::rumbles(), vec![(0.0, 0)], "its rumble ended");
        let i = s.input.borrow();
        assert_eq!(i.presses.len(), 1);
        assert!(i.rumble.is_none());
    }

    /// The engine's side of an action's frame: the handles' events fired, in order.
    #[derive(Default)]
    struct Fired(Vec<(u16, Handle)>);

    impl ScriptHost for Fired {
        fn start(
            &mut self,
            _: &MainThread,
            _: &mut Services,
            _: &crate::script::ScriptMod,
        ) -> Result<(), crate::script::StartError> {
            Ok(())
        }
        fn frame_begin(&mut self, _: &MainThread, _: u64) {}
        fn fire(&mut self, _: &MainThread, _: &mut Services, _: u16, _: &crate::value::Value, _: Option<&ModId>) {}
        fn settle(&mut self, _: &MainThread, _: &mut Services) {}
        fn frame_end(&mut self, _: &MainThread) {}
        fn stop(&mut self, _: &MainThread, _: &ModId, _: &str) {}
        fn reap(&mut self, _: &MainThread) -> Vec<(ModId, crate::script::Stop)> {
            Vec::new()
        }
        fn fire_handle(
            &mut self,
            _: &MainThread,
            _: &mut Services,
            event: u16,
            handle: Handle,
            _: &crate::value::Value,
        ) {
            self.0.push((event, handle));
        }
    }

    #[test]
    fn a_key_pressed_after_the_input_was_taken_with_the_key_up_fires_its_action() {
        // (a scripted run's window has no focus: the input reads taken at every frame the control bridge holds no key,
        // so the action's key, up all that while, must not wait for a let-go when the bridge presses it)
        use host_sys::fake;
        let main = MainThread::for_tests();
        let mut s = services();
        let h = s
            .input
            .get_mut()
            .actions
            .insert(
                &ModId::new("system/mod-inspector"),
                Action {
                    key: "F8".into(),
                    pad: String::new(),
                    chord: binds::chord::Chord::default(),
                    chord_of: None,
                    pressing: 0,
                    menu_said: false,
                    consume: false,
                    held: false,
                    by_pad: false,
                    wait_up: Waits::default(),
                    pressed_once: false,
                    down: false,
                    setting: "open".into(),
                    live: LiveKey::default(),
                },
            )
            .expect("an action");
        let mut e = Fired::default();
        fake::set_key("F8", false);
        fake::set_input_taken(true);
        s.input_step(&main, &mut e);
        s.input_step(&main, &mut e);
        assert!(e.0.is_empty());
        // (the bridge presses F8: held, a tap latched, the input the game's while it is held)
        fake::set_input_taken(false);
        fake::set_key("F8", true);
        fake::tap_key("F8");
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [(EventId::ActionPressed as u16, h)], "pressed");
        fake::set_key("F8", false);
        fake::set_input_taken(true);
        s.input_step(&main, &mut e);
        assert_eq!(e.0.len(), 2, "let go");
        // (a key held while the input was taken still waits for its let-go)
        fake::set_key("F8", true);
        s.input_step(&main, &mut e);
        fake::set_input_taken(false);
        s.input_step(&main, &mut e);
        assert_eq!(e.0.len(), 2, "held from while taken: no press");
        fake::set_key("F8", false);
        s.input_step(&main, &mut e);
        fake::set_key("F8", true);
        s.input_step(&main, &mut e);
        assert_eq!(e.0.len(), 3, "pressed again after its let-go");
    }

    /// An action on `key` of `owner`, as `input.action` makes one.
    fn action_on(s: &mut Services, owner: &str, setting: &str, key: &str) -> Handle {
        s.input
            .get_mut()
            .actions
            .insert(
                &ModId::new(owner),
                Action {
                    key: key.into(),
                    pad: String::new(),
                    chord: binds::chord::Chord::default(),
                    chord_of: None,
                    pressing: 0,
                    menu_said: false,
                    consume: false,
                    held: false,
                    by_pad: false,
                    wait_up: Waits::default(),
                    pressed_once: false,
                    down: false,
                    setting: setting.into(),
                    live: LiveKey::default(),
                },
            )
            .expect("an action")
    }

    #[test]
    fn a_press_from_before_an_action_was_made_does_not_fire_it() {
        // (an F typed minutes ago, into a text field, with no action on it: the host's latch must not keep it)
        use host_sys::fake;
        let main = MainThread::for_tests();
        let mut s = services();
        let mut e = Fired::default();
        fake::tap_key("F");
        s.input_step(&main, &mut e);
        s.input_step(&main, &mut e);
        action_on(&mut s, "a/b", "go", "F");
        s.input_step(&main, &mut e);
        assert!(e.0.is_empty(), "no press of its own: {:?}", e.0);
    }

    #[test]
    fn one_press_of_a_key_fires_every_action_on_it() {
        use host_sys::fake;
        let main = MainThread::for_tests();
        let mut s = services();
        let a = action_on(&mut s, "a/one", "go", "F");
        let b = action_on(&mut s, "a/two", "go", "F");
        let mut e = Fired::default();
        fake::tap_key("F");
        s.input_step(&main, &mut e);
        let pressed = EventId::ActionPressed as u16;
        assert!(e.0.contains(&(pressed, a)) && e.0.contains(&(pressed, b)), "both pressed: {:?}", e.0);
    }

    /// An action on the controller chord `pad` of `owner`, as `input.action` makes one.
    fn action_on_pad(s: &mut Services, owner: &str, setting: &str, pad: &str) -> Handle {
        s.input
            .get_mut()
            .actions
            .insert(
                &ModId::new(owner),
                Action {
                    key: String::new(),
                    pad: pad.into(),
                    chord: binds::chord::Chord::default(),
                    chord_of: None,
                    pressing: 0,
                    menu_said: false,
                    consume: false,
                    held: false,
                    by_pad: false,
                    wait_up: Waits::default(),
                    pressed_once: false,
                    down: false,
                    setting: setting.into(),
                    live: LiveKey::default(),
                },
            )
            .expect("an action")
    }

    #[test]
    fn a_chord_is_the_controllers_own_buttons_with_sprint_on_the_left_stick() {
        // (#4083: Sprint on takes the left stick's press from the game's LS, so the game reads the right stick's press
        // alone while the player holds both; Progress's "ls+rs" must still be pressed)
        use host_sys::bindings::{Set, fake as binds};
        use host_sys::fake;
        const LSTICK: i32 = 7;
        const RSTICK: i32 = 8;
        let main = MainThread::for_tests();
        let mut s = services();
        binds::bind(Set::Pad, host_sys::bindings::SPRINT, 0, LSTICK);
        binds::bind(Set::Pad, 4, 0, -1);
        binds::bind(Set::Pad, 5, 0, RSTICK);
        let h = action_on_pad(&mut s, "system/progress", "progress_open", "ls+rs");
        // (Progress runs and holds input.read: the player's reads are watched)
        let progress = ModId::new("system/progress");
        s.perms.get_mut().started(progress.as_str(), crate::perms::Grants::from_names(["input.read"]));
        s.running.get_mut().insert(progress, true);
        fake::set_pad_raw(Some(1 << LSTICK | 1 << RSTICK));
        // (the game's read: the right stick's press, HID bit 5; the left stick's went to Sprint)
        fake::set_pad(Some(host_sys::ffi::HosPad { connected: 1, buttons: 1 << 5, stick: [0; 4] }));
        let mut e = Fired::default();
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [(EventId::ActionPressed as u16, h)], "both sticks' presses held: pressed");
    }

    #[test]
    fn a_popped_out_window_with_the_keyboard_leaves_the_actions_their_chords_not_their_keys() {
        use host_sys::bindings::{Set, fake as binds};
        use host_sys::fake;
        let main = MainThread::for_tests();
        let mut s = services();
        for slot in [4, 5] {
            binds::bind(Set::Pad, slot, 0, slot + 3);
        }
        running(&mut s, "system/progress");
        let chord = action_on_pad(&mut s, "system/progress", "progress_open", "ls+rs");
        let key = action_on(&mut s, "system/progress", "progress_mark", "P");
        // (the chord's action on P too: the key held in the window does not keep the chord from it)
        for (h, _, a) in s.input.get_mut().actions.iter_mut() {
            if h == chord {
                a.key = "P".into();
            }
        }
        fake::set_ui_focus(true);
        fake::set_popout_focus(true);
        fake::set_key("P", true);
        let mut e = Fired::default();
        s.input_step(&main, &mut e);
        assert!(e.0.is_empty(), "P typed in the window: its own");
        fake::set_pad_raw(Some(1 << 7 | 1 << 8));
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [(EventId::ActionPressed as u16, chord)], "the controller's chord: pressed");
        fake::set_key("P", false);
        s.input_step(&main, &mut e);
        fake::set_ui_focus(false);
        fake::set_popout_focus(false);
        fake::set_key("P", true);
        s.input_step(&main, &mut e);
        assert_eq!(e.0.last(), Some(&(EventId::ActionPressed as u16, key)), "the game's window in front: its key");
    }

    /// A mod that runs and holds `input.read`, so the player's reads are watched.
    fn running(s: &mut Services, owner: &str) {
        let id = ModId::new(owner);
        s.perms.get_mut().started(id.as_str(), crate::perms::Grants::from_names(["input.read"]));
        s.running.get_mut().insert(id, true);
    }

    #[test]
    fn a_face_letter_is_held_by_either_of_its_inputs_alone_or_in_a_chord() {
        // (the game's Y on the left face button and, its second slot, a back paddle: a saved "y" fires from either)
        use host_sys::bindings::{Set, fake as binds};
        use host_sys::fake;
        const WEST: i32 = 2;
        const LPADDLE1: i32 = 18;
        let main = MainThread::for_tests();
        let mut s = services();
        running(&mut s, "me/photo");
        binds::bind(Set::Pad, 3, 0, WEST);
        binds::bind(Set::Pad, 3, 1, LPADDLE1);
        let y = action_on_pad(&mut s, "me/photo", "shoot", "y");
        let chord = action_on_pad(&mut s, "me/photo", "zoom", "y+minus");
        fake::set_pad(Some(host_sys::ffi::HosPad { connected: 1, buttons: 0, stick: [0; 4] }));
        let mut e = Fired::default();
        fake::set_pad_raw(Some(1 << LPADDLE1));
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [(EventId::ActionPressed as u16, y)], "the paddle alone: y");
        e.0.clear();
        fake::set_pad_raw(Some(1 << LPADDLE1 | 1 << 4));
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [(EventId::ActionPressed as u16, chord)], "the paddle with Minus: y+minus");
    }

    /// The menu's state is the process's: the tests that read its taken flag run one at a time.
    static MENU_FLAG: std::sync::Mutex<()> = std::sync::Mutex::new(());

    #[test]
    fn the_menus_own_button_alone_is_the_menus_and_with_another_a_chord() {
        let _one = MENU_FLAG.lock().unwrap_or_else(std::sync::PoisonError::into_inner); // (its chord tells the menu)
        // (the Controller menu button's default, Home, alone, and Plus with Minus open the Insert menu: no action takes
        // them. Home with L is a chord: the menu opens as Home is let go with nothing else pressed, menu_input.rs)
        use host_sys::fake;
        let main = MainThread::for_tests();
        let mut s = services();
        running(&mut s, "me/m");
        let home = action_on_pad(&mut s, "me/m", "home", "home");
        let home_l = action_on_pad(&mut s, "me/m", "home_l", "home+l");
        let pair = action_on_pad(&mut s, "me/m", "pair", "plus+minus");
        let l = action_on_pad(&mut s, "me/m", "l", "l");
        fake::set_pad(Some(host_sys::ffi::HosPad { connected: 1, buttons: 0, stick: [0; 4] }));
        fake::set_pad_raw(Some(1 << 5 | 1 << 9 | 1 << 6 | 1 << 4));
        let mut e = Fired::default();
        s.input_step(&main, &mut e);
        assert_eq!(
            e.0,
            [(EventId::ActionPressed as u16, home_l), (EventId::ActionPressed as u16, l)],
            "Home with L, and L; never {home:?} or {pair:?}"
        );
    }

    #[test]
    fn a_chord_holding_the_menus_one_button_tells_the_menu() {
        let _one = MENU_FLAG.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        // (Home with L fired: Home's let-go is the chord's, so the menu, which a stalled present may have left blind to
        // L, does not open on it)
        use host_sys::fake;
        let main = MainThread::for_tests();
        let mut s = services();
        running(&mut s, "me/m");
        action_on_pad(&mut s, "me/m", "home_l", "home+l");
        fake::set_pad(Some(host_sys::ffi::HosPad { connected: 1, buttons: 0, stick: [0; 4] }));
        fake::set_pad_raw(Some(1 << 5 | 1 << 9));
        super::super::menu_input::with(|m| m.pad_taken = false); // (a neighbour's step may have left it set)
        s.input_step(&main, &mut Fired::default());
        assert!(super::super::menu_input::with(|m| std::mem::take(&mut m.pad_taken)), "the menu told");
    }

    #[test]
    fn a_replayed_chord_on_the_menus_button_leaves_the_players_tap_alone() {
        let _one = MENU_FLAG.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        // (Home held alone on the player's pad while a replay's word fires home+l: the action fires from the replay, and
        // the menu, which samples the player's pads, still takes Home's let-go as a tap)
        use host_sys::bindings::{Set, fake as binds};
        use host_sys::fake;
        let main = MainThread::for_tests();
        let mut s = services();
        running(&mut s, "me/m");
        binds::bind(Set::Pad, 3, 0, 5); // (the game's Y on Home, so the replay's Y presses it)
        binds::bind(Set::Pad, 6, 0, 9); // (L on the left shoulder)
        let chord = action_on_pad(&mut s, "me/m", "home_l", "home+l");
        fake::set_pad(Some(host_sys::ffi::HosPad { connected: 1, buttons: 0, stick: [0; 4] }));
        fake::set_pad_raw(Some(1 << 5));
        fake::set_pad_given(Some(1 << 3 | 1 << 6));
        super::super::menu_input::with(|m| m.pad_taken = false);
        let mut e = Fired::default();
        s.input_step(&main, &mut e);
        fake::set_pad_given(None);
        assert_eq!(e.0, [(EventId::ActionPressed as u16, chord)], "the replay's chord fires");
        assert!(!super::super::menu_input::with(|m| std::mem::take(&mut m.pad_taken)), "the menu not told");
    }

    #[test]
    fn a_face_also_on_the_menus_button_is_held_by_its_other_input() {
        // (the game's Y on the left face button and on Home, the Controller menu button: "y" is the left face button's,
        // and Home stays the menu's)
        use host_sys::bindings::{Set, fake as binds};
        use host_sys::fake;
        const WEST: i32 = 2;
        const GUIDE: i32 = 5;
        let main = MainThread::for_tests();
        let mut s = services();
        running(&mut s, "me/m");
        binds::bind(Set::Pad, 3, 0, WEST);
        binds::bind(Set::Pad, 3, 1, GUIDE);
        let y = action_on_pad(&mut s, "me/m", "y", "y");
        fake::set_pad(Some(host_sys::ffi::HosPad { connected: 1, buttons: 0, stick: [0; 4] }));
        let mut e = Fired::default();
        fake::set_pad_raw(Some(1 << GUIDE));
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [], "Home: the menu's");
        fake::set_pad_raw(Some(1 << WEST));
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [(EventId::ActionPressed as u16, y)], "the left face button: y");
    }

    #[test]
    fn a_replays_word_holds_the_chords() {
        // (a replay gives the game its recorded buttons: they hold the chords, as the inputs bound to them, not the pads)
        use host_sys::fake;
        let main = MainThread::for_tests();
        let mut s = services();
        running(&mut s, "me/m");
        let sticks = action_on_pad(&mut s, "me/m", "sticks", "ls+rs");
        fake::set_pad_raw(Some(1 << 7 | 1 << 8));
        fake::set_pad_given(Some(0));
        fake::set_pad(Some(host_sys::ffi::HosPad { connected: 1, buttons: 0, stick: [0; 4] }));
        let mut e = Fired::default();
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [], "the player's sticks held, none recorded: nothing");
        fake::set_pad_given(Some(1 << 4 | 1 << 5)); // (the recording's LS and RS, the HID's bits 4 and 5)
        fake::set_pad_raw(Some(0));
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [(EventId::ActionPressed as u16, sticks)], "the recording's LS and RS: pressed");
        fake::set_pad_given(None);
    }

    #[test]
    fn while_an_exclusive_source_drives_the_game_its_word_holds_the_chords_not_the_pads() {
        // (the control bridge's exclusive sequence or a replay: the player's pads are not the game's input, so a chord
        // they hold does nothing, and one the game's word presses fires)
        use host_sys::fake;
        let main = MainThread::for_tests();
        let mut s = services();
        running(&mut s, "me/m");
        let sticks = action_on_pad(&mut s, "me/m", "sticks", "ls+rs");
        fake::set_pad_excluded(true);
        fake::set_pad_raw(Some(1 << 7 | 1 << 8));
        fake::set_pad(Some(host_sys::ffi::HosPad { connected: 1, buttons: 0, stick: [0; 4] }));
        let mut e = Fired::default();
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [], "the player's sticks held: nothing");
        // (the game's word: LS and RS, HID bits 4 and 5, which the sticks' presses are bound to)
        fake::set_pad(Some(host_sys::ffi::HosPad { connected: 1, buttons: 1 << 4 | 1 << 5, stick: [0; 4] }));
        s.frame_no.set(s.frame_no.get() + 1); // (the next frame: the pad is read once a frame)
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [(EventId::ActionPressed as u16, sticks)], "the source's LS and RS: pressed");
        fake::set_pad_excluded(false);
    }

    #[test]
    fn a_face_letter_is_where_the_games_face_is_and_a_shoulder_its_own_button() {
        use host_sys::bindings::{Set, fake as binds};
        use host_sys::fake;
        const SOUTH: i32 = 0;
        const LSHOULDER: i32 = 9;
        const LTRIGGER: i32 = 15;
        let main = MainThread::for_tests();
        let mut s = services();
        let me = ModId::new("me/photo");
        s.perms.get_mut().started(me.as_str(), crate::perms::Grants::from_names(["input.read"]));
        s.running.get_mut().insert(me, true);
        // (the Xbox / PC preset: the game's A at the bottom; and the player moved the game's L to the left trigger)
        binds::bind(Set::Pad, 0, 0, SOUTH);
        binds::bind(Set::Pad, 6, 0, LTRIGGER);
        let a = action_on_pad(&mut s, "me/photo", "shoot", "a");
        let l = action_on_pad(&mut s, "me/photo", "zoom", "l");
        let mut e = Fired::default();
        let pressed = EventId::ActionPressed as u16;
        fake::set_pad_raw(Some(1 << SOUTH));
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [(pressed, a)], "the bottom button is the game's A now");
        fake::set_pad_raw(Some(1 << LTRIGGER));
        s.input_step(&main, &mut e);
        assert!(!e.0.contains(&(pressed, l)), "the left trigger is the game's L, not the controller's L");
        fake::set_pad_raw(Some(1 << LSHOULDER));
        s.input_step(&main, &mut e);
        assert!(e.0.contains(&(pressed, l)), "the controller's own L: {:?}", e.0);
    }

    #[test]
    fn a_consuming_chord_keeps_from_the_game_the_buttons_its_inputs_press() {
        use host_sys::bindings::{Set, fake as binds};
        use host_sys::fake;
        const LTRIGGER: i32 = 15;
        const RTRIGGER: i32 = 16;
        let main = MainThread::for_tests();
        let mut s = services();
        let me = ModId::new("me/turbo");
        s.perms.get_mut().started(me.as_str(), crate::perms::Grants::from_names(["input.read", "input.write"]));
        s.running.get_mut().insert(me, true);
        // (the player moved the game's ZR to the left trigger and ZL to the right one)
        binds::bind(Set::Pad, 8, 0, RTRIGGER);
        binds::bind(Set::Pad, 9, 0, LTRIGGER);
        let h = action_on_pad(&mut s, "me/turbo", "turbo", "zl");
        s.input.get_mut().actions.iter_mut().for_each(|(_, _, a)| a.consume = true);
        let mut e = Fired::default();
        fake::set_pad_raw(Some(1 << LTRIGGER));
        s.input_step(&main, &mut e);
        assert_eq!(e.0, [(EventId::ActionPressed as u16, h)]);
        assert_eq!(s.input.get_mut().consumed(), 1 << button_index(PadButton::Zr), "the game's ZR, on that trigger");
    }

    #[test]
    fn an_action_and_the_kind_of_controller_need_no_permission() {
        // (#4048: a mod reacts to its own declared keys, and shows the glyphs of the controller the player uses,
        // without input.read; reading the controller itself still needs it)
        let spec = |path: &str| {
            crate::bindings::FUNCTIONS.iter().find(|f| f.path == path).unwrap_or_else(|| panic!("{path}")).permission
        };
        assert!(spec("input.action").is_none(), "action");
        assert!(spec("input.pad.device").is_none(), "pad.device");
        assert!(spec("input.pad.state") == Some(Permission::InputRead), "pad.state");
        assert!(spec("input.pointer.capture") == Some(Permission::InputRead), "pointer.capture");
        assert!(spec("input.press") == Some(Permission::InputWrite), "press");
    }

    #[test]
    fn the_kind_of_controller_is_the_hosts_with_the_pad_not_watched() {
        use host_sys::fake;
        let s = services();
        fake::set_pad_device(3);
        assert_eq!(device_now(&mut s.input.borrow_mut(), 1), PadDevice::Ps5);
        fake::set_pad_device(5);
        assert_eq!(device_now(&mut s.input.borrow_mut(), 2), PadDevice::Keyboard);
    }

    #[test]
    fn an_actions_chord_is_read_with_no_mod_holding_input_read() {
        // (an action needs no permission: its chord's buttons are read for it all the same)
        use host_sys::fake;
        let main = MainThread::for_tests();
        let mut s = services();
        // (the controller's left trigger: input 15)
        const LTRIGGER: i32 = 15;
        let h = action_on_pad(&mut s, "a/b", "note", "zl");
        fake::set_pad_raw(Some(1 << LTRIGGER));
        let mut e = Fired::default();
        s.input_step(&main, &mut e);
        assert!(s.input.get_mut().pad_watching, "the pad is watched for the chord");
        assert_eq!(e.0, [(EventId::ActionPressed as u16, h)], "pressed by its chord");
    }

    #[test]
    fn another_mods_rumble_is_not_ended() {
        use host_sys::fake;
        let s = services();
        fake::set_now(1_000);
        s.input.borrow_mut().rumble = Some((ModId::new("b"), 2_000));
        s.input_gone(&ModId::new("a"));
        assert!(fake::rumbles().is_empty());
        assert!(s.input.borrow().rumble.is_some());
    }

    fn mirrored() -> PadTransformOptions {
        let x = Some(AxisFactors { x: Some(-1.0), y: None });
        PadTransformOptions {
            left: x.clone(),
            right: x.clone(),
            mouse: x,
            motion: Some(crate::bindings::MotionAxes { x: Some(true), y: None, z: None }),
            when: None,
        }
    }

    fn transform(s: &Services, id: &ModId, o: &PadTransformOptions) -> ApiResult<Handle> {
        let main = MainThread::for_tests();
        let mut host = super::super::together::tests::Host::new();
        let mut cx = CallCx::on_main(&main, id, &mut host);
        InputPadApi::transform(s, &mut cx, o)
    }

    #[test]
    fn a_pad_transform_ends_given_back_or_with_its_mod() {
        let mut s = services();
        s.live_handle_ends(
            |s, cx| InputPadApi::transform(s, cx, &mirrored()).unwrap(),
            |s, cx, h| PadTransformApi::release(s, cx, h).unwrap(),
            |s, id| s.input.borrow().transforms.count_of(id),
        );
        assert_eq!(host_sys::fake::published_transform(), None, "none left: the game reads its controller as read");
    }

    #[test]
    fn a_pad_transform_ends_when_the_player_takes_back_input_write() {
        use crate::manifest::Reader;
        use crate::perms::Grants;
        let main = MainThread::for_tests();
        let mut s = services();
        let m = super::super::together::tests::manifest(
            r#"{"id":"app/flip","name":"Flip","version":"1.0.0","api":"0.1","runtime":"js","entry":"main.js","permissions":["input.write"]}"#,
            Reader::Player,
        );
        let id = ModId::new("app/flip");
        s.perms.get_mut().listed("app/flip", Some(r#"["input.write"]"#), false);
        s.mod_starting(&main, &id, &m, &Grants::from_names(["input.write"]), false);
        transform(&s, &id, &mirrored()).unwrap();
        assert!(host_sys::fake::published_transform().is_some());
        // (the player's switch in the Mods tab: the mod keeps running, its transform does not)
        assert!(s.perms.get_mut().switch("app/flip", "input.write", false, false).is_some());
        s.perms.get_mut().frame(&main);
        assert!(!s.holds_p(&id, Permission::InputWrite));
        s.changed_events(&main);
        assert_eq!(host_sys::fake::published_transform(), None, "the controller as read again");
        assert_eq!(s.input.borrow().transforms.count_of(&id), 0);
    }

    #[test]
    fn a_pad_transform_is_handed_to_the_host_at_once_and_the_mods_multiply() {
        use host_sys::fake;
        let s = services();
        let a = ModId::new("a");
        let h = transform(&s, &a, &mirrored()).unwrap();
        let t = fake::published_transform().expect("handed over at the call");
        assert_eq!((t.stick, t.mouse, t.motion), ([-1.0, 1.0, -1.0, 1.0], [-1.0, 1.0], 1));

        // (another mod's, one after the other: mirrored twice is as read, and its own doubling stays)
        let mut twice = mirrored();
        twice.right = Some(AxisFactors { x: Some(-1.0), y: Some(2.0) });
        let hb = transform(&s, &ModId::new("b"), &twice).unwrap();
        let t = fake::published_transform().unwrap();
        assert_eq!((t.stick, t.mouse, t.motion), ([1.0, 1.0, 1.0, 2.0], [1.0, 1.0], 0));

        // (set replaces: what it leaves out is as read)
        let main = MainThread::for_tests();
        let mut host = super::super::together::tests::Host::new();
        let mut cx = CallCx::on_main(&main, &a, &mut host);
        let left = PadTransformOptions { left: Some(AxisFactors { x: None, y: Some(0.0) }), ..Default::default() };
        PadTransformApi::set(&s, &mut cx, h, &left).unwrap();
        let t = fake::published_transform().unwrap();
        assert_eq!((t.stick, t.mouse, t.motion), ([-1.0, 0.0, -1.0, 2.0], [-1.0, 1.0], 1));

        // (the other's released: the first's alone; then the identity hands over none)
        s.live_end(s.transform_drop(&ModId::new("b"), hb));
        let t = fake::published_transform().unwrap();
        assert_eq!((t.stick, t.mouse, t.motion), ([1.0, 0.0, 1.0, 1.0], [1.0, 1.0], 0));
        PadTransformApi::set(&s, &mut cx, h, &PadTransformOptions::default()).unwrap();
        assert_eq!(fake::published_transform(), None);
        let stale = PadTransformApi::set(&s, &mut cx, Handle { generation: h.generation + 1, ..h }, &left);
        assert_eq!(stale.unwrap_err().class, ErrorClass::StaleHandle);

        // (however many multiply, the product is held to -4 to 4, and a 0 among them stays 0)
        let big = PadTransformOptions {
            left: Some(AxisFactors { x: Some(4.0), y: Some(0.0) }),
            mouse: Some(AxisFactors { x: Some(-4.0), y: Some(4.0) }),
            ..Default::default()
        };
        for m in 0..7 {
            for _ in 0..8 {
                transform(&s, &ModId::new(format!("m{m}")), &big).unwrap();
            }
        }
        let t = fake::published_transform().unwrap();
        assert_eq!((t.stick, t.mouse), ([4.0, 0.0, 1.0, 1.0], [4.0, 4.0]));
    }

    #[test]
    fn a_pad_transform_takes_factors_from_minus_four_to_four_and_eight_a_mod() {
        let s = services();
        let a = ModId::new("a");
        for bad in [4.5, -4.01, f64::NAN, f64::INFINITY] {
            let o = PadTransformOptions { mouse: Some(AxisFactors { x: None, y: Some(bad) }), ..Default::default() };
            assert_eq!(transform(&s, &a, &o).unwrap_err().class, ErrorClass::Argument, "{bad}");
        }
        for _ in 0..TRANSFORMS_A_MOD {
            transform(&s, &a, &mirrored()).unwrap();
        }
        assert_eq!(transform(&s, &a, &mirrored()).unwrap_err().class, ErrorClass::Limit);
        transform(&s, &ModId::new("b"), &mirrored()).expect("another mod's own eight");
    }

    #[test]
    fn a_pad_transform_of_play_holds_only_while_link_is_in_play() {
        use host_sys::fake;
        let s = services();
        // (long after any Link seen)
        fake::set_now(1_000_000_000_000_000);
        let play = PadTransformOptions { when: Some(PadTransformWhen::Play), ..mirrored() };
        transform(&s, &ModId::new("a"), &play).unwrap();
        assert_eq!(fake::published_transform(), None, "Link not seen: not in play");
        game_core::player::seen(0);
        s.transform_publish();
        assert_eq!(fake::published_transform().map(|t| t.motion), Some(1), "in play");
        fake::advance(1_000_000_000);
        s.transform_publish();
        assert_eq!(fake::published_transform(), None, "his update a second gone: out of play");
        // (another mod's of always: it holds out of play, the play one's part comes back with him; what makes play,
        // the menus, the title and the ocarina's staff, is game_core::pad's test)
        let always = PadTransformOptions { left: Some(AxisFactors { x: Some(2.0), y: None }), ..Default::default() };
        transform(&s, &ModId::new("b"), &always).unwrap();
        let t = fake::published_transform().expect("always: held out of play");
        assert_eq!((t.stick, t.motion), ([2.0, 1.0, 1.0, 1.0], 0));
        game_core::player::seen(0);
        s.transform_publish();
        let t = fake::published_transform().unwrap();
        assert_eq!((t.stick, t.motion), ([-2.0, 1.0, -1.0, 1.0], 1), "in play again: both");
    }
}
