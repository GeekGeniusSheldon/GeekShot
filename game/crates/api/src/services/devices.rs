//! The host's devices the Insert menu's settings name and its buttons drive: the audio output and the microphone (and
//! its live test), the fullscreen monitor, the NFC tags, Test vibration, Restart and Quit. The choices are the game's
//! settings by their devices' IDs and names (`system/audio`, `system/graphics`, `system/gameplay`); this module tells
//! the host what they are as they change, lists the devices, and takes the buttons. What it knows goes into the
//! renderer link's capabilities and status ([`host_sys::settings_link::GamePart`]), where the settings service and the
//! menu mod read them. The output sizes and shapes are [`super::output`]'s, put in the same way.

use std::hash::{Hash as _, Hasher as _};
use std::sync::{Mutex, MutexGuard, PoisonError};

use host_sys::devices::{self as host, Monitor, Named};
use host_sys::settings_abi::LsSettings;
use host_sys::settings_link::{self as link, Action, LsCapabilities, LsRendererStatus, c_text};

use super::{menu_input, output};

/// The microphones listed, at most (the row's).
const MICS_MOST: usize = 64;
/// The NFC tags listed, at most.
const NFC_MOST: usize = 256;
/// The bytes of a microphone's name the options file keeps (cut at a character's start), so its line fits the host's
/// 80-byte readers; a name is matched by that much of it.
const MIC_NAME_KEPT: usize = 60;
/// The bytes an endpoint ID takes at most (`HOS_OUTPUT_ID_CAP`), and a monitor's, their NUL included.
const OUTPUT_ID_CAP: usize = 2048;
const MONITOR_ID_CAP: usize = 512;
/// `HOS_MONITOR_CURRENT`: the window's own screen.
const MONITOR_CURRENT: i32 = 1;
/// The frames between two listings of the monitors (one plugged in, or the window moved to another screen).
const MONITORS_EVERY: u32 = 30;
/// The microphone's row: Off, the default, then the microphones listed.
const MIC_OFF: i32 = 0;
const MIC_DEFAULT: i32 = 1;
const MIC_LISTED: i32 = 2;

/// An options file's device ID as the host takes it, or none (`""`): its line's end cut, no control characters, short
/// enough.
fn id_key(text: &str, cap: usize) -> String {
    let s = text.trim_end_matches(['\r', '\n']);
    if s.len() >= cap || s.bytes().any(|b| b < 0x20 || b == 0x7f) { String::new() } else { s.to_owned() }
}

/// A microphone's name as the options file keeps it: on one line, cut to [`MIC_NAME_KEPT`] bytes at a character's
/// start, no spaces at its end.
fn mic_key(name: &str) -> String {
    let mut k: String = name.chars().map(|c| if u32::from(c) < 0x20 || c == '\u{7f}' { ' ' } else { c }).collect();
    if k.len() > MIC_NAME_KEPT {
        let mut at = MIC_NAME_KEPT;
        while !k.is_char_boundary(at) {
            at -= 1;
        }
        k.truncate(at);
    }
    while k.ends_with(' ') {
        k.pop();
    }
    k
}

/// Whether `HOS_AUDIO_DEVICE` chooses the audio output for this run: the row is not changed.
fn output_forced() -> bool {
    // The environment is set before the game starts; status reads this each frame.
    static FORCED: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    *FORCED.get_or_init(|| std::env::var_os("HOS_AUDIO_DEVICE").is_some_and(|v| !v.is_empty()))
}

/// Whether the chosen device `want` (`""`: none) is not one of `ids` (two monitors of one ID: not known which).
fn missing<'a>(want: &str, ids: impl Iterator<Item = &'a str>, unique: bool) -> bool {
    if want.is_empty() {
        return false;
    }
    let found = ids.filter(|id| *id == want).count();
    found == 0 || (unique && found > 1)
}

/// The devices as last listed, and the choices as last taken from the settings.
#[derive(Debug, Default)]
struct Devices {
    started: bool,
    frames: u32,
    menu_was_open: bool,
    /// The page the menu shows ([`Action::Page`]).
    page: String,
    outputs: Vec<Named>,
    output_want: String,
    mics: Vec<String>,
    mic_want: String,
    mic: i32,
    /// The Microphone setting as last taken (`mic` is the row's place in the list).
    mic_setting: i32,
    mic_testing: bool,
    mic_state: i32,
    mic_levels: [i32; 2],
    monitors: Vec<Monitor>,
    monitor_want: String,
    nfc: Vec<String>,
    /// The NFC tag setting: 0 None, then `nfc`'s place plus one (the row lists None, then the tags).
    nfc_tag: i32,
    /// The Vibration strength as the frame before had it.
    rumble: Option<i32>,
}

impl Devices {
    fn refresh_outputs(&mut self) {
        self.outputs = host::outputs();
    }

    fn refresh_monitors(&mut self) {
        self.monitors = host::monitors()
            .into_iter()
            .map(|m| Monitor { id: id_key(&m.id, MONITOR_ID_CAP), name: m.name.replace(['\r', '\n'], " "), ..m })
            .filter(|m| !m.id.is_empty())
            .collect();
    }

    /// The microphones listed again, the row on the chosen name's: the one at the row's place when it still has that
    /// name (two of one name: the second stays chosen), else the first of that name, else its "(not connected)" entry.
    fn refresh_mics(&mut self) {
        self.mics = host::mics(MICS_MOST);
        let listed = i32::try_from(self.mics.len()).unwrap_or(0);
        if self.mic_want.is_empty() {
            self.mic = self.mic.min(MIC_DEFAULT);
        } else {
            let named = |i: usize| self.mics.get(i).is_some_and(|m| mic_key(m) == self.mic_want);
            let at = usize::try_from(self.mic - MIC_LISTED)
                .ok()
                .filter(|&i| named(i))
                .or_else(|| (0..self.mics.len()).find(|&i| named(i)));
            self.mic = MIC_LISTED + at.and_then(|i| i32::try_from(i).ok()).unwrap_or(listed);
        }
        self.tell_mic();
    }

    fn mic_missing(&self) -> bool {
        !self.mic_want.is_empty() && !self.mics.iter().any(|m| mic_key(m) == self.mic_want)
    }

    /// The row's choice to the host: off, the default, or a microphone by its whole name (the options file's cut is the
    /// file's alone), and its place; one unplugged by the kept name.
    fn tell_mic(&self) {
        if self.mic <= MIC_DEFAULT {
            host::select_mic(if self.mic <= MIC_OFF { 0 } else { 1 }, "", -1);
        } else if let Some(name) = usize::try_from(self.mic - MIC_LISTED).ok().and_then(|i| self.mics.get(i)) {
            host::select_mic(2, name, self.mic - MIC_LISTED);
        } else {
            host::select_mic(2, &self.mic_want, -1);
        }
    }

    fn refresh_nfc(&mut self) {
        self.nfc = host::nfc_tags(NFC_MOST);
    }

    /// The settings' choices told to the host where they moved. `start`: the run's first, every choice told.
    fn take(&mut self, s: &LsSettings, start: bool) {
        let output = id_key(&c_text(&s.output_device_id), OUTPUT_ID_CAP);
        if start || (output != self.output_want && !output_forced()) {
            self.output_want = output;
            host::select_output(&self.output_want);
            self.refresh_outputs();
        }
        let mic = mic_key(&c_text(&s.microphone_id));
        // (the row moved with the name kept: another microphone of the same name, told apart by its place alone)
        if start || mic != self.mic_want || self.mic_setting != s.microphone {
            self.mic_want = mic;
            self.mic = s.microphone;
            self.mic_setting = s.microphone;
            // (none listed, and so SDL's audio not started for it, until one is chosen by name or the menu opens)
            if self.mic_want.is_empty() {
                self.mic = self.mic.min(MIC_DEFAULT);
                self.tell_mic();
            } else {
                self.refresh_mics();
            }
        }
        let monitor = id_key(&c_text(&s.fullscreen_monitor_id), MONITOR_ID_CAP);
        if start || monitor != self.monitor_want {
            self.monitor_want = monitor;
            host::select_monitor(&self.monitor_want);
            self.refresh_monitors();
        }
        // (read as the tag is tapped, from the list the row shows: the folder is listed as the menu opens)
        self.nfc_tag = s.nfc_tag;
    }

    /// A game frame: the choices told, the lists made again as the menu opens, and the microphone test run: on only
    /// while the menu is open on its Audio tab, the window in front and the Microphone not Off. `true` when the
    /// monitors were listed again: the screens are to be followed.
    fn frame(&mut self, s: &LsSettings, menu_open: bool, focused: bool) -> bool {
        let start = !std::mem::replace(&mut self.started, true);
        self.take(s, start);
        if menu_open && !self.menu_was_open {
            self.refresh_mics();
            self.refresh_outputs();
            self.refresh_monitors();
            self.refresh_nfc();
        }
        self.menu_was_open = menu_open;
        // (the Vibration strength moved with the menu open, whatever moved it: the new strength felt at once, which also
        // shows that the controller vibrates)
        if self.rumble.replace(s.rumble_strength).is_some_and(|was| was != s.rumble_strength) && menu_open {
            host::rumble_test();
        }
        self.frames = self.frames.wrapping_add(1);
        let listed = start || self.frames.is_multiple_of(MONITORS_EVERY);
        if listed {
            self.refresh_monitors();
        }
        if !focused || !menu_open || self.page != "audio" || self.mic == MIC_OFF {
            self.mic_testing = false;
        }
        (self.mic_state, self.mic_levels) = host::mic_test(self.mic_testing, s.microphone_gain);
        if self.mic_state & 1 == 0 {
            self.mic_testing = false;
        }
        listed
    }

    /// The monitor the window is on, by its ID: none before there is a window.
    fn window_monitor(&self) -> Option<&str> {
        self.monitors.iter().find(|m| m.flags & MONITOR_CURRENT != 0).map(|m| m.id.as_str())
    }

    /// The tag the NFC tag row's `value` shows held: the row lists None, then the first CAPS_LIST tags, and a value past
    /// them is no tag it shows.
    fn tap_tag(&self, value: i32) {
        let listed = self.nfc.len().min(link::CAPS_LIST);
        if let Some(at) = usize::try_from(value.saturating_sub(1)).ok().filter(|&i| i < listed) {
            host::nfc_tap(Some(at));
        }
    }

    /// A button of the devices': `true` when `key` is one.
    fn press(&mut self, key: &str) -> bool {
        match key {
            "test_microphone" => {
                if self.mic != MIC_OFF {
                    self.mic_testing = !self.mic_testing;
                }
            }
            "tap_tag" => self.tap_tag(self.nfc_tag),
            "remove_tag" => host::nfc_tap(None),
            "scan_tag" => {
                host::nfc_scan(true);
            }
            "test_vibration" => host::rumble_test(),
            "recalibrate_gyro" => host::gyro_recalibrate(),
            "save_pipeline_list" => match SHARE.get() {
                Some(share) => (share.press)(),
                None => return false,
            },
            // (the Play recording page's empty state: Record one)
            "no_recordings" => {
                let recording = host_sys::movies::status().mode == host_sys::movies::RECORDING;
                host_sys::movies::record(!recording);
            }
            // (asked after the options file is written and the pipeline cache saved: settings-host's restart_now)
            "save" => game_core::save_now::ask(game_core::save_now::Intent::Save),
            "save_power" => game_core::save_now::ask(game_core::save_now::Intent::SaveThenExit),
            key if key.starts_with("cancel_save_power/") => {
                let Some(run) = key.strip_prefix("cancel_save_power/").and_then(|id| id.parse().ok()) else {
                    return false;
                };
                game_core::save_now::cancel_power(run);
            }
            "restart" => host::window_restart(),
            "quit" => host::window_quit(),
            _ => return false,
        }
        host_sys::log::info(&format!("menu: the button {key} pressed"));
        true
    }

    /// The device lists into the capabilities, each name beside the ID the settings keep (one too long for its field is
    /// not listed, never cut into another).
    fn capabilities(&self, c: &mut LsCapabilities) {
        let mut n = 0;
        let fits = c.output_ids[0].len();
        for o in self.outputs.iter().filter(|o| o.id.len() < fits).take(c.outputs.len()) {
            put(&mut c.output_ids[n], &o.id);
            put(&mut c.outputs[n], &o.name);
            n += 1;
        }
        c.n_outputs = u16::try_from(n).unwrap_or(0);
        let mut n = 0;
        for (field, mic) in c.mics.iter_mut().zip(&self.mics) {
            put(field, mic);
            n += 1;
        }
        c.n_mics = n;
        let mut n = 0;
        for m in self.monitors.iter().take(c.monitors.len()) {
            put(&mut c.monitor_ids[n], &m.id);
            put(&mut c.monitors[n], &m.name);
            n += 1;
        }
        c.n_monitors = u16::try_from(n).unwrap_or(0);
        let mut n = 0;
        for (field, tag) in c.nfc_tags.iter_mut().zip(&self.nfc) {
            put(field, tag);
            n += 1;
        }
        c.n_nfc_tags = n;
        // (the generation moves with the lists too: the game reads them again)
        let mut h = std::collections::hash_map::DefaultHasher::new();
        (c.generation, &self.mics, &self.nfc).hash(&mut h);
        for o in &self.outputs {
            (&o.id, &o.name).hash(&mut h);
        }
        for m in &self.monitors {
            (&m.id, &m.name, m.flags).hash(&mut h);
        }
        c.generation = h.finish();
    }

    fn status(&self, s: &mut LsRendererStatus) {
        for (bit, set) in [
            (link::ROW_OUTPUT_MISSING, missing(&self.output_want, self.outputs.iter().map(|o| o.id.as_str()), false)),
            (link::ROW_MONITOR_MISSING, missing(&self.monitor_want, self.monitors.iter().map(|m| m.id.as_str()), true)),
            (link::ROW_MIC_MISSING, self.mic_missing()),
            (link::ROW_OUTPUT_FORCED, output_forced()),
        ] {
            if set {
                s.row_bits |= bit;
            }
        }
        s.mic_state = self.mic_state;
        s.mic_levels = self.mic_levels.map(|l| l.clamp(0, 1000));
    }
}

/// A name into a fixed field, NUL-ended, cut at a character's end.
fn put(field: &mut [u8], name: &str) {
    let mut n = name.len().min(field.len().saturating_sub(1));
    while !name.is_char_boundary(n) {
        n -= 1;
    }
    field.fill(0);
    field[..n].copy_from_slice(&name.as_bytes()[..n]);
}

/// The run's start for the output sizes, from the snapshot it started with.
fn output_start(at_start: &LsSettings) -> output::Start {
    let side = |v: i32| u32::try_from(v).unwrap_or(0);
    output::Start {
        handheld: at_start.handheld_profile != 0,
        headset: at_start.headset != 0,
        ultrawide: at_start.ultrawide > 0,
        size: (side(at_start.output_res_w), side(at_start.output_res_h)),
        forced_modes: std::env::var("HOS_DISPLAY_MODES").ok(),
        // (read as the start reads it, `wide_size::max_switch`: only a budget of at least 640x360's pixels counts, held
        // within the pictures the game draws)
        max_pixels: wide_size::max_switch(host_sys::paths::switch("HOS_WIDE_MAX_PX").as_deref()),
        aspect_set: host_sys::paths::switch("HOS_ASPECT").is_some(),
    }
}

fn screens() -> output::Screens {
    let (window, main) = host::screen_sizes_fresh();
    output::Screens { modes: host::screen_modes(), window, main }
}

/// The window's screen followed after the monitors were listed (`monitor`: the one it is on, none before there is a
/// window). The sizes are read again once the window is there, since they were first made before it; after that its
/// modes are read only when a size or the monitor changed. The system is asked under neither lock.
fn follow_screen(monitor: Option<String>) {
    static FOLLOWED: Mutex<Option<String>> = Mutex::new(None);
    let Some((windowed, same_sizes)) = with_output(|o| {
        let (window, main) = host::screen_sizes();
        o.as_ref().map(|o| (o.windowed(), o.same_sizes(window, main)))
    }) else {
        return;
    };
    let first = !windowed && monitor.is_some();
    let moved = {
        let mut followed = FOLLOWED.lock().unwrap_or_else(PoisonError::into_inner);
        let moved = *followed != monitor;
        *followed = monitor;
        moved
    };
    if !first && !moved && same_sizes {
        return;
    }
    let now = screens();
    with_output(|o| {
        let Some(o) = o else { return };
        if first {
            o.relist(now);
            host_sys::log::info(&o.summary());
        } else {
            o.follow(now);
        }
    });
}

/// Whether the Aspect ratio is the shape of the monitor the run widened to, with the Output resolution `size` and
/// `ultrawide=` saved.
#[must_use]
pub fn follows_screen(size: output::Size, ultrawide: bool) -> bool {
    with_output(|o| o.as_ref().is_some_and(|o| o.follows_screen(size, ultrawide)))
}

/// The picture a 16:9 Output resolution draws with the Aspect ratio at the monitor's shape (`output::Output::widened_picture`);
/// `None` where it draws itself, or before the Output is made.
#[must_use]
pub fn widened_picture(size: output::Size) -> Option<output::Size> {
    with_output(|o| o.as_ref()?.widened_picture(size))
}

/// The shape of the monitor the run widened to (`output::Output::widened_ratio`), `Ratio::NONE` not known yet.
#[must_use]
pub fn widened_ratio() -> output::Ratio {
    with_output(|o| o.as_ref().map_or(output::Ratio::NONE, output::Output::widened_ratio))
}

/// The Output resolution the Aspect ratio set to `value` moves `size` to (`output::Output::aspect_output`).
#[must_use]
pub fn aspect_output(size: output::Size, value: i64) -> Option<output::Size> {
    with_output(|o| o.as_ref()?.aspect_output(size, value))
}

/// The Aspect ratio's value back to the picture `size` draws, where `value` names a shape it moves `size` to none
/// (`output::Output::aspect_kept`).
#[must_use]
pub fn aspect_kept(size: output::Size, value: i64) -> Option<i64> {
    with_output(|o| o.as_ref()?.aspect_kept(size, value))
}

/// The Aspect ratio's value an Output resolution of `size` shows, a shape of its own's (`output::Output::aspect_value`).
#[must_use]
pub fn aspect_value(size: output::Size) -> Option<i64> {
    with_output(|o| o.as_ref()?.aspect_value(size))
}

/// The Aspect ratio moved the Output resolution from `from` to `to`, applied: the way back returns it
/// (`output::Output::keep_move`).
pub fn keep_move(from: output::Size, to: output::Size) {
    with_output(|o| {
        if let Some(o) = o.as_mut() {
            o.keep_move(from, to);
        }
    });
}

/// The player chose the Output resolution (`output::Output::forget_move`).
pub fn forget_move() {
    with_output(|o| {
        if let Some(o) = o.as_mut() {
            o.forget_move();
        }
    });
}

/// Whether the Output is made (the first snapshot handed to the renderer): the monitor it widens to known.
#[must_use]
pub fn output_made() -> bool {
    with_output(|o| o.is_some())
}

/// The Aspect ratio an Output resolution of `size` draws (`output::Output::output_aspect`).
#[must_use]
pub fn output_aspect(size: output::Size) -> Option<bool> {
    with_output(|o| o.as_ref()?.output_aspect(size))
}

/// The output sizes and shapes: made with the first snapshot (the size the run started with among them).
static OUTPUT: Mutex<Option<output::Output>> = Mutex::new(None);

fn with_output<R>(f: impl FnOnce(&mut Option<output::Output>) -> R) -> R {
    f(&mut OUTPUT.lock().unwrap_or_else(PoisonError::into_inner))
}

/// (a test) The run's Output, as the first snapshot makes it (process-wide: nextest runs each test in its own process).
#[cfg(test)]
pub(crate) fn set_output_for_tests(o: Option<output::Output>) {
    with_output(|now| *now = o);
}

/// A snapshot handed to the renderer: the output sizes made with the first, a size chosen since added to the shapes.
fn applied_part(now: &LsSettings, at_start: &LsSettings) {
    let side = |v: i32| u32::try_from(v).unwrap_or(0);
    with_output(|o| {
        let o = o.get_or_insert_with(|| {
            let o = output::Output::new(output_start(at_start), screens());
            host_sys::log::info(&o.summary());
            o
        });
        o.chose((side(now.output_res_w), side(now.output_res_h)));
    });
    // (the microphone chosen, told before the guest runs and may open it; the host reads the saved output and monitor
    // itself. The first game frame lists the microphones and tells it again, by its whole name)
    static TOLD: std::sync::Once = std::sync::Once::new();
    TOLD.call_once(|| select_saved_mic(at_start));
}

/// The saved microphone told to the host without listing any: by the name the options file keeps.
fn select_saved_mic(s: &LsSettings) {
    let want = mic_key(&c_text(&s.microphone_id));
    if want.is_empty() {
        host::select_mic(if s.microphone <= MIC_OFF { 0 } else { 1 }, "", -1);
    } else {
        host::select_mic(2, &want, -1);
    }
}

static DEVICES: Mutex<Option<Devices>> = Mutex::new(None);

fn with<R>(f: impl FnOnce(&mut Devices) -> R) -> R {
    let mut held: MutexGuard<'_, Option<Devices>> = DEVICES.lock().unwrap_or_else(PoisonError::into_inner);
    f(held.get_or_insert_with(Devices::default))
}

/// A game frame, over the settings now (the acquire phase).
pub fn frame(s: &LsSettings) {
    let menu_open = menu_input::is_open();
    // (a test's script's runs never have the focus, headless or unfocused, and count as focused there: a scripted
    // Enter on Test microphone starts the test as a player's does)
    static SCRIPTED: std::sync::LazyLock<bool> = std::sync::LazyLock::new(|| menu_input::Script::env().is_some());
    let focused = *SCRIPTED || host::window_focused();
    let listed = with(|d| d.frame(s, menu_open, focused).then(|| d.window_monitor().map(str::to_owned)));
    if let Some(monitor) = listed {
        follow_screen(monitor);
    }
}

/// Tap tag held on the NFC tag row's `value` as it stands now (a queued edit applied, not the frame's cached copy).
pub fn tap_tag_at(value: i32) {
    with(|d| d.tap_tag(value));
}

/// The NFC folder listed now, as the menu's opening does.
#[cfg(test)]
pub(crate) fn list_nfc_for_tests() {
    with(Devices::refresh_nfc);
}

fn capabilities_part(c: &mut LsCapabilities) {
    super::renderer_reasons::capabilities(c);
    with(|d| d.capabilities(c));
    with_output(|o| match o {
        Some(o) => o.capabilities(c),
        // (asked before the first snapshot: the sizes the screen offers, no size of the player's own yet)
        None => output::Output::new(output::Start::default(), screens()).capabilities(c),
    });
}

fn status_part(s: &mut LsRendererStatus) {
    with(|d| d.status(s));
    if let Some(share) = SHARE.get() {
        s.pipeline_list = (share.state)();
    }
    menu_input::with(|m| {
        s.menu_open = u8::from(m.is_open());
        s.close_asked = u8::from(m.close_asked());
    });
    // (the scan's and the vibration's state as the host has them now)
    s.gyro_calibration = host::gyro_calibration();
    let scan = host::nfc_scan(false);
    s.nfc_scan = u8::try_from(scan.clamp(0, 255)).unwrap_or(0);
    put(&mut s.nfc_scan_name, &if scan == 2 { host::nfc_scan_name() } else { String::new() });
    s.vibration = u8::try_from(host::vibration_status().clamp(0, 255)).unwrap_or(0);
}

fn action_part(a: &Action<'_>) -> Option<i32> {
    match a {
        Action::Press(key) => with(|d| d.press(key)).then_some(1),
        // (the page shown: the microphone test runs on Audio's)
        Action::Page(page) => {
            with(|d| (*page).clone_into(&mut d.page));
            Some(1)
        }
        // (the menu's own: the renderer has no menu)
        Action::HoldClose(on) => {
            menu_input::with(|m| m.hold_close(*on));
            Some(1)
        }
        Action::Close => {
            menu_input::with(menu_input::Menu::close);
            Some(1)
        }
        Action::Open => {
            menu_input::with(menu_input::Menu::open);
            Some(1)
        }
        Action::Debug(mod_id) if !mod_id.is_empty() => {
            menu_input::with(|m| m.debug_open(mod_id));
            Some(1)
        }
        _ => None,
    }
}

/// Save my pipeline list's own (longshot-game `pipeline_share.rs`, which has the builder's channel): its press, and
/// the row's state (`LsRendererStatus.pipeline_list`).
struct Share {
    press: fn(),
    state: fn() -> u8,
}

static SHARE: std::sync::OnceLock<Share> = std::sync::OnceLock::new();

/// [`Share`], set once at the start.
pub fn set_share(press: fn(), state: fn() -> u8) {
    let _ = SHARE.set(Share { press, state });
}

/// The devices made the game's part of the renderer's link: once, at the start.
pub fn install() {
    link::set_game_part(link::GamePart {
        applied: applied_part,
        capabilities: capabilities_part,
        status: status_part,
        action: action_part,
    });
}

#[cfg(test)]
mod tests;
