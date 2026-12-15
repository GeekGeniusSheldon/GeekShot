//! The host's devices the Insert menu's settings name and its buttons drive (`host/game_host.h`): playback devices,
//! microphones, monitors, NFC tags, the controller's vibration and the window. What they mean is the game's
//! (`api::services::devices`); the fake host's are what a test gives them ([`fake`]).

/// A device by the ID the settings keep and the name the menu shows.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Named {
    /// Its preference ID.
    pub id: String,
    /// Its name, as the system gives it.
    pub name: String,
}

/// A monitor.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Monitor {
    /// Its preference ID.
    pub id: String,
    /// Its name.
    pub name: String,
    /// `HOS_MONITOR_*` bits (1: the window's own screen).
    pub flags: i32,
}

/// A screen's size or a display mode, `(width, height)`.
pub type ScreenSize = (u32, u32);

/// The display modes read, at most.
#[cfg(not(feature = "fake"))]
const MODES_MOST: i32 = 4096;

/// The monitor the window is on's size, and the main one's, kept for 100 ms per thread.
#[must_use]
pub fn screen_sizes() -> (Option<ScreenSize>, Option<ScreenSize>) {
    #[cfg(not(feature = "fake"))]
    {
        SCREEN_SIZES.with(|cache| {
            if let Some((at, sizes)) = *cache.borrow() {
                if at.elapsed() < std::time::Duration::from_millis(100) {
                    return sizes;
                }
            }
            screen_sizes_fresh()
        })
    }
    #[cfg(feature = "fake")]
    {
        screen_sizes_fresh()
    }
}

#[cfg(not(feature = "fake"))]
thread_local! {
    static SCREEN_SIZES: std::cell::RefCell<Option<(std::time::Instant, (Option<ScreenSize>, Option<ScreenSize>))>> =
        const { std::cell::RefCell::new(None) };
}

/// Read the sizes again when the window's monitor changes, and refresh this thread's cache.
#[must_use]
pub fn screen_sizes_fresh() -> (Option<ScreenSize>, Option<ScreenSize>) {
    #[cfg(not(feature = "fake"))]
    {
        let size =
            |w: i32, h: i32| Some((u32::try_from(w).ok()?, u32::try_from(h).ok()?)).filter(|s| s.0 > 0 && s.1 > 0);
        let (mut w, mut h) = (0, 0);
        // SAFETY: two writable ints.
        let window = (unsafe { crate::ffi::hos_monitor_screen_size(&raw mut w, &raw mut h) } != 0).then(|| size(w, h));
        let (mut pw, mut ph) = (0, 0);
        // SAFETY: two writable ints.
        let main = (unsafe { crate::ffi::hos_screen_primary(&raw mut pw, &raw mut ph) } != 0).then(|| size(pw, ph));
        let (window, main) = (window.flatten(), main.flatten());
        let sizes = (window.or(main), main);
        SCREEN_SIZES.with(|cache| *cache.borrow_mut() = Some((std::time::Instant::now(), sizes)));
        sizes
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| (f.screens.1, f.screens.2))
    }
}

/// The display modes of the monitor the window is on (none where they are not known). Slow: the system is asked once a
/// mode, hundreds of them on Windows, so only when the screen changed.
#[must_use]
pub fn screen_modes() -> Vec<ScreenSize> {
    #[cfg(not(feature = "fake"))]
    {
        let mut modes = Vec::new();
        for i in 0..MODES_MOST {
            let (mut w, mut h) = (0, 0);
            // SAFETY: two writable ints.
            if unsafe { crate::ffi::hos_screen_mode(i, &raw mut w, &raw mut h) } == 0 {
                break;
            }
            if let (Ok(w @ 1..), Ok(h @ 1..)) = (u32::try_from(w), u32::try_from(h)) {
                modes.push((w, h));
            }
        }
        modes.dedup();
        modes
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| {
            f.mode_reads += 1;
            f.screens.0.clone()
        })
    }
}

/// The monitors listed, at most.
const MONITORS_MOST: i32 = 64;

#[cfg(not(feature = "fake"))]
fn text(p: *const core::ffi::c_char) -> String {
    if p.is_null() {
        return String::new();
    }
    // SAFETY: a NUL-ended string of the host's, copied before its next call.
    unsafe { core::ffi::CStr::from_ptr(p) }.to_string_lossy().into_owned()
}

#[cfg(not(feature = "fake"))]
fn field(b: &[u8]) -> String {
    crate::settings_link::c_text(b)
}

#[cfg(not(feature = "fake"))]
fn c_name(s: &str) -> std::ffi::CString {
    std::ffi::CString::new(s.replace('\0', " ")).unwrap_or_default()
}

/// The playback devices now.
#[must_use]
pub fn outputs() -> Vec<Named> {
    #[cfg(not(feature = "fake"))]
    {
        // (host/audio_output_devices.h: HOS_OUTPUT_ID_CAP, HOS_OUTPUT_NAME_CAP)
        let (mut id, mut name) = ([0u8; 2048], [0u8; 1024]);
        // SAFETY: a value call.
        let n = unsafe { crate::ffi::hos_audio_output_count() };
        (0..n.max(0))
            .filter_map(|i| {
                // SAFETY: each buffer is its length's, which the host NUL-ends.
                let ok = unsafe {
                    crate::ffi::hos_audio_output_info(i, id.as_mut_ptr().cast(), 2048, name.as_mut_ptr().cast(), 1024)
                };
                (ok != 0).then(|| Named { id: field(&id), name: field(&name) })
            })
            .collect()
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.outputs.clone())
    }
}

/// The playback device chosen (`""` the default).
pub fn select_output(id: &str) {
    #[cfg(not(feature = "fake"))]
    {
        let id = c_name(id);
        // SAFETY: the string lives for the call.
        unsafe { crate::ffi::hos_audio_output_select(id.as_ptr()) };
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.asked.push(format!("output {id}")));
    }
}

/// The microphones' names, listed again, at most `most`.
#[must_use]
pub fn mics(most: usize) -> Vec<String> {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call.
        let n = usize::try_from(unsafe { crate::ffi::hos_mic_count() }).unwrap_or(0).min(most);
        // SAFETY: each name is copied before the next call.
        (0..n).map(|i| text(unsafe { crate::ffi::hos_mic_name(i32::try_from(i).unwrap_or(0)) })).collect()
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.mics.iter().take(most).cloned().collect())
    }
}

/// The microphone chosen: `mode` 0 off, 1 the default, 2 `name` at place `index` (-1 while unplugged).
pub fn select_mic(mode: i32, name: &str, index: i32) {
    #[cfg(not(feature = "fake"))]
    {
        let name = c_name(name);
        // SAFETY: the string lives for the call.
        unsafe { crate::ffi::hos_mic_select(mode, name.as_ptr(), index) };
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.asked.push(format!("mic {mode} {name} {index}")));
    }
}

/// The microphone test on or off at `gain` percent: its state and its incoming and adjusted levels.
#[must_use]
pub fn mic_test(on: bool, gain: i32) -> (i32, [i32; 2]) {
    #[cfg(not(feature = "fake"))]
    {
        let mut levels = [0i32; 2];
        // SAFETY: levels is the two entries the host writes.
        let state = unsafe { crate::ffi::hos_mic_test(i32::from(on), gain, levels.as_mut_ptr()) };
        (state, levels)
    }
    #[cfg(feature = "fake")]
    {
        let _ = gain;
        fake::with(|f| (if on { f.mic_state } else { 0 }, f.mic_levels))
    }
}

/// The monitors now.
#[must_use]
pub fn monitors() -> Vec<Monitor> {
    #[cfg(not(feature = "fake"))]
    {
        // (host/vk_api.h MkwVkMonitor's id and name)
        let (mut id, mut name, mut flags) = ([0u8; 512], [0u8; 256], 0i32);
        // SAFETY: a value call.
        let n = unsafe { crate::ffi::hos_monitor_count() }.clamp(0, MONITORS_MOST);
        (0..n)
            .filter_map(|i| {
                // SAFETY: each buffer is its length's, which the host NUL-ends, and flags is writable.
                let ok = unsafe {
                    crate::ffi::hos_monitor_get(
                        i,
                        id.as_mut_ptr().cast(),
                        512,
                        name.as_mut_ptr().cast(),
                        256,
                        &raw mut flags,
                    )
                };
                (ok != 0).then(|| Monitor { id: field(&id), name: field(&name), flags })
            })
            .collect()
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.monitors.iter().take(usize::try_from(MONITORS_MOST).unwrap_or(0)).cloned().collect())
    }
}

/// The fullscreen monitor chosen (`""` the window's own screen).
pub fn select_monitor(id: &str) {
    #[cfg(not(feature = "fake"))]
    {
        let id = c_name(id);
        // SAFETY: the string lives for the call.
        unsafe { crate::ffi::hos_monitor_select(id.as_ptr()) };
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.asked.push(format!("monitor {id}")));
    }
}

/// The player's NFC tags' file names, listed again, at most `most`.
#[must_use]
pub fn nfc_tags(most: usize) -> Vec<String> {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call.
        let n = usize::try_from(unsafe { crate::ffi::hos_nfc_count() }).unwrap_or(0).min(most);
        // SAFETY: each name is copied before the next call.
        (0..n).map(|i| text(unsafe { crate::ffi::hos_nfc_name(i32::try_from(i).unwrap_or(0)) })).collect()
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.nfc_tags.iter().take(most).cloned().collect())
    }
}

/// Tag `index` held to the reader (`None`: taken away).
pub fn nfc_tap(index: Option<usize>) {
    let index = index.and_then(|i| i32::try_from(i).ok()).unwrap_or(-1);
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call.
        let _ = unsafe { crate::ffi::hos_nfc_tap(index) };
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.asked.push(format!("tap {index}")));
    }
}

/// A scan with a controller's reader asked for (`start`), and its state (`host/nn_nfp.c` `SCAN_*`).
pub fn nfc_scan(start: bool) -> i32 {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call.
        unsafe { crate::ffi::hos_nfc_scan(i32::from(start)) }
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| {
            if start {
                f.asked.push("scan".to_owned());
            }
            f.nfc_scan
        })
    }
}

/// The scanned tag's file name.
#[must_use]
pub fn nfc_scan_name() -> String {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: copied before the next call.
        text(unsafe { crate::ffi::hos_nfc_scan_name() })
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.nfc_scan_name.clone())
    }
}

/// A short rumble on the controller used last.
pub fn rumble_test() {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call, any thread's.
        unsafe { crate::ffi::hos_sdl_rumble_test() };
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.asked.push("rumble".to_owned()));
    }
}

/// What plays the controller used last (its kind times 16 plus what it says).
#[must_use]
pub fn vibration_status() -> i32 {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call.
        unsafe { crate::ffi::hos_vibration_status() }
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.vibration)
    }
}

/// One press of the virtual key `vk` taken from the window's queue: 0 none, 1 the window's own, 2 the control bridge's.
pub fn take_key_press(vk: u16) -> i32 {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call, any thread's.
        unsafe { crate::ffi::hos_vk_take_key_press(i32::from(vk)) }
    }
    #[cfg(feature = "fake")]
    {
        let _ = vk;
        0
    }
}

/// The pads' buttons now, by position.
#[must_use]
pub fn pad_raw() -> u32 {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call.
        unsafe { crate::ffi::hos_pad_raw() }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::pad_raw()
    }
}

/// What the mods' chords read, as the game's input took it at the last read (`host/nn_hid.c` `hos_pad_raw_player`).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ChordSource {
    /// The pads' own inputs (`HOS_PAD_*` bits): they were the game's input.
    Pads(u32),
    /// A replay's word given to the game: the Switch's buttons, a bit each in the HID's order.
    Given(u32),
    /// Neither (an exclusive source's input, the control bridge's or a script's, or the pads behind left out): the
    /// buttons the mods' controller read has.
    Game,
}

/// What the mods' chords read now ([`ChordSource`]).
#[must_use]
pub fn pad_raw_player() -> ChordSource {
    #[cfg(not(feature = "fake"))]
    {
        let mut kind = 0;
        // SAFETY: kind lives for the call.
        let v = unsafe { crate::ffi::hos_pad_raw_player(&raw mut kind) };
        match kind {
            1 => ChordSource::Pads(v),
            2 => ChordSource::Given(v),
            _ => ChordSource::Game,
        }
    }
    #[cfg(feature = "fake")]
    {
        crate::fake::pad_raw_player()
    }
}

/// Whether the key is down, whoever's the input is.
#[must_use]
pub fn key_held(vk: i32) -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call.
        unsafe { crate::ffi::hos_key_held(vk) != 0 }
    }
    #[cfg(feature = "fake")]
    {
        let _ = vk;
        false
    }
}

/// Whether the Keyboard row lets this key count.
#[must_use]
pub fn keyboard_counts(vk: i32) -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call.
        unsafe { crate::ffi::hos_keyboard_counts(vk) != 0 }
    }
    #[cfg(feature = "fake")]
    {
        let _ = vk;
        true
    }
}

/// The prompts' face in use (`HOS_PROMPT_*`; 0 the Switch's).
#[must_use]
pub fn prompts_face() -> i32 {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call.
        unsafe { crate::ffi::hos_prompts_face() }
    }
    #[cfg(feature = "fake")]
    {
        -1
    }
}

/// The window told to let the mouse go or take it back; `false` with no window yet.
pub fn menu_mouse(free: bool, esc_opened: bool) -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call, any thread's.
        unsafe { crate::ffi::hos_window_menu_mouse(i32::from(free), i32::from(esc_opened)) != 0 }
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.asked.push(format!("mouse {free} {esc_opened}")));
        true
    }
}

/// Whether a window of the game's is in front.
#[must_use]
pub fn window_focused() -> bool {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call.
        unsafe { crate::ffi::hos_window_focused() != 0 }
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.focused)
    }
}

/// The window closed and the game started again by the builder.
pub fn window_restart() {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call, any thread's.
        unsafe { crate::ffi::hos_window_restart() };
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.asked.push("restart".to_owned()));
    }
}

/// The window closed, as the player would.
pub fn window_quit() {
    #[cfg(not(feature = "fake"))]
    {
        // SAFETY: a value call, any thread's.
        unsafe { crate::ffi::hos_window_quit() };
    }
    #[cfg(feature = "fake")]
    {
        fake::with(|f| f.asked.push("quit".to_owned()));
    }
}

/// Insert this displayed page's body before the native picture drawing in this guest frame.
pub fn mark_pause_header_draw(frame: u64, page: u64) {
    #[cfg(not(feature = "fake"))]
    // SAFETY: the host checks the frame address against this thread's guest stack before walking it.
    unsafe {
        crate::ffi::hos_nvn_pause_body_before(frame, page);
    }
    #[cfg(feature = "fake")]
    let _ = (frame, page);
}

/// (the stand-in host) The devices a test gives, and what was asked of them: each thread's own.
#[cfg(feature = "fake")]
pub mod fake {
    use std::cell::RefCell;

    use super::{Monitor, Named};

    /// The stand-in's devices.
    #[derive(Debug, Default)]
    pub struct Devices {
        /// The screens: the window monitor's modes and size, and the main one's size.
        pub screens: (Vec<super::ScreenSize>, Option<super::ScreenSize>, Option<super::ScreenSize>),
        /// The playback devices.
        pub outputs: Vec<Named>,
        /// The microphones.
        pub mics: Vec<String>,
        /// The microphone test's state while on.
        pub mic_state: i32,
        /// Its levels.
        pub mic_levels: [i32; 2],
        /// The monitors.
        pub monitors: Vec<Monitor>,
        /// The NFC tags.
        pub nfc_tags: Vec<String>,
        /// The scan's state.
        pub nfc_scan: i32,
        /// The scanned tag's name.
        pub nfc_scan_name: String,
        /// What plays the controller.
        pub vibration: i32,
        /// Whether the window is in front.
        pub focused: bool,
        /// What was asked, in order.
        pub asked: Vec<String>,
        /// The times the display modes were read.
        pub mode_reads: usize,
    }

    thread_local! {
        static DEVICES: RefCell<Devices> = RefCell::new(Devices::default());
    }

    /// The stand-in's devices, read or set.
    pub fn with<R>(f: impl FnOnce(&mut Devices) -> R) -> R {
        DEVICES.with(|d| f(&mut d.borrow_mut()))
    }
}
