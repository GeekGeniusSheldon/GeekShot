//! The game's controllers, read by the builder (docs/dev/reference/sandbox.md, "Windows"): the confined game cannot
//! open a pad's device itself, so the builder holds SDL3 and serves the game one session of up to eight gamepads on
//! the pads connection (type 12; the game's client is game/crates/longshot-game/src/builder_link/pads.rs): a bounded snapshot each poll, and the ordinary
//! motor and motion-sensor commands. No path, device handle, raw report, keyboard or mouse crosses it. The game keeps
//! host/pad_sdl.c's mapping, dead zones, motion filtering and input merge.
//!
//! The Windows pads' service: [`Request`] and [`State`] are its wire
//! structures (fixed width, little-endian), [`Session`] its one session (the devices it opened, closed when the
//! session ends), over [`Devices`]: [`Sdl`], SDL3 loaded at run time (`SDL3.dll` beside the builder, else beside the
//! game's program; no SDL video, only gamepads, joysticks and their events), or a test's fakes.

/// The most pads a snapshot holds.
pub const PADS_MAX: usize = 8;
/// A pad's state on the wire (`sizeof(BrokerPadState)`).
pub const STATE_BYTES: usize = 224;
/// A request on the wire (`sizeof(BrokerPadRequest)`).
pub const REQUEST_BYTES: usize = 196;
/// A pad's buttons (SDL's gamepad buttons, 26) and axes (6).
const BUTTONS: u32 = 26;
const AXES: usize = 6;

/// One pad's command (`BrokerPadCommand`): flags 1 the ordinary motors, 4 the accelerometer, 8 the gyroscope;
/// `enabled` bit 0 the accelerometer, bit 1 the gyroscope, changed only when its flag is set.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Command {
    /// The pad's wire id (0: an empty slot).
    pub id: u32,
    /// What it asks.
    pub flags: u32,
    /// The motors' strengths, 0 to 65535.
    pub low: u32,
    /// As `low`.
    pub high: u32,
    /// For how long, at most 1000 ms.
    pub ms: u32,
    /// The sensors wanted on.
    pub enabled: u32,
}

/// A poll's request (`BrokerPadRequest`).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Request {
    /// The commands, one a pad.
    pub pads: [Command; PADS_MAX],
}

impl Request {
    /// A request's bytes read and checked whole before anything is done (`broker_pad_request_valid`): `None` when
    /// they are not one.
    #[must_use]
    pub fn parse(b: &[u8]) -> Option<Self> {
        if b.len() != REQUEST_BYTES {
            return None;
        }
        let u = |i: usize| u32::from_le_bytes([b[i], b[i + 1], b[i + 2], b[i + 3]]);
        if u(0) != 1 {
            return None;
        }
        let mut r = Request::default();
        for (i, c) in r.pads.iter_mut().enumerate() {
            let at = 4 + i * 24;
            *c = Command {
                id: u(at),
                flags: u(at + 4),
                low: u(at + 8),
                high: u(at + 12),
                ms: u(at + 16),
                enabled: u(at + 20),
            };
            if c.flags & !13 != 0
                || c.enabled > 3
                || (c.flags != 0 && c.id == 0)
                || c.low > 65535
                || c.high > 65535
                || c.ms > 1000
            {
                return None;
            }
        }
        Some(r)
    }

    /// Its bytes (the game's side's form; for tests).
    #[must_use]
    pub fn put(&self) -> Vec<u8> {
        let mut out = 1u32.to_le_bytes().to_vec();
        for c in &self.pads {
            for v in [c.id, c.flags, c.low, c.high, c.ms, c.enabled] {
                out.extend_from_slice(&v.to_le_bytes());
            }
        }
        out
    }
}

/// One pad's state (`BrokerPadState`).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct State {
    /// Its wire id: SDL's instance id + 1 (0 is an empty slot).
    pub id: u32,
    /// A bit a button.
    pub buttons: u32,
    /// The axes.
    pub axes: [i32; AXES],
    /// SDL's gamepad type.
    pub ty: u32,
    /// The USB vendor and product.
    pub vendor: u32,
    /// As `vendor`.
    pub product: u32,
    /// 1 wireless, 0 wired, -1 unknown.
    pub wireless: i32,
    /// Its Steam Input handle (not 0: Steam's stand-in pad).
    pub steam: u64,
    /// The sensors it has (bit 0 accelerometer, bit 1 gyroscope).
    pub sensors: u32,
    /// The sensors whose `motion` is this poll's.
    pub valid: u32,
    /// The sensors on.
    pub enabled: u32,
    /// Whether it is a virtual pad.
    pub virtual_pad: bool,
    /// The accelerometer's three values, then the gyroscope's.
    pub motion: [f32; 6],
    /// Its name, at most 127 bytes of UTF-8 cut at a character's start.
    pub name: String,
}

impl State {
    fn put(&self, out: &mut Vec<u8>) {
        let start = out.len();
        for v in [self.id, self.buttons] {
            out.extend_from_slice(&v.to_le_bytes());
        }
        for a in self.axes {
            out.extend_from_slice(&a.to_le_bytes());
        }
        for v in [self.ty, self.vendor, self.product] {
            out.extend_from_slice(&v.to_le_bytes());
        }
        out.extend_from_slice(&self.wireless.to_le_bytes());
        for v in [
            self.steam as u32,
            (self.steam >> 32) as u32,
            self.sensors,
            self.valid,
            self.enabled,
            u32::from(self.virtual_pad),
        ] {
            out.extend_from_slice(&v.to_le_bytes());
        }
        for m in self.motion {
            out.extend_from_slice(&m.to_le_bytes());
        }
        let mut name = [0u8; 128];
        let n = cut(&self.name, 127);
        name[..n.len()].copy_from_slice(n.as_bytes());
        out.extend_from_slice(&name);
        debug_assert_eq!(out.len() - start, STATE_BYTES);
    }
}

/// `s` cut to at most `max` bytes at a character's start.
fn cut(s: &str, max: usize) -> &str {
    let s = s.split('\0').next().unwrap_or("");
    if s.len() <= max {
        return s;
    }
    let mut n = max;
    while !s.is_char_boundary(n) {
        n -= 1;
    }
    &s[..n]
}

/// A snapshot's bytes, the reply's data: the count, then the pads (`BrokerPadSnapshot`, its populated slots alone).
#[must_use]
pub fn snapshot(pads: &[State]) -> Vec<u8> {
    let mut out = (pads.len() as u32).to_le_bytes().to_vec();
    for p in pads.iter().take(PADS_MAX) {
        p.put(&mut out);
    }
    out
}

/// What a pad says of itself each poll.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Info {
    /// A bit a button pressed.
    pub buttons: u32,
    /// The axes.
    pub axes: [i16; AXES],
    /// SDL's gamepad type.
    pub ty: u32,
    /// The USB vendor.
    pub vendor: u16,
    /// The USB product.
    pub product: u16,
    /// 1 wireless, 0 wired, -1 unknown.
    pub wireless: i32,
    /// Its Steam Input handle.
    pub steam: u64,
    /// Its name.
    pub name: String,
}

/// The pads' devices: SDL3 ([`Sdl`]) or a test's.
pub trait Devices {
    /// Their library started (once; later calls say whether it was).
    fn start(&self) -> bool;
    /// Their states read again.
    fn update(&self);
    /// The pads there now, by SDL's instance id.
    fn list(&self) -> Vec<u32>;
    /// One opened (an opaque handle, never 0).
    fn open(&self, id: u32) -> Option<usize>;
    /// One closed.
    fn close(&self, pad: usize);
    /// Whether it is still there.
    fn connected(&self, pad: usize) -> bool;
    /// Its instance id.
    fn id(&self, pad: usize) -> u32;
    /// Whether the pad of instance `id` is a virtual one.
    fn is_virtual(&self, id: u32) -> bool;
    /// Its motors run.
    fn rumble(&self, pad: usize, low: u16, high: u16, ms: u32);
    /// Whether it has sensor `t` (1 accelerometer, 2 gyroscope).
    fn has_sensor(&self, pad: usize, t: i32) -> bool;
    /// Sensor `t` turned on or off: whether it was.
    fn sensor_enable(&self, pad: usize, t: i32, on: bool) -> bool;
    /// Sensor `t`'s three values.
    fn sensor(&self, pad: usize, t: i32) -> Option<[f32; 3]>;
    /// What it says of itself.
    fn info(&self, pad: usize) -> Info;
}

/// The one session at a time (`occupied`).
static OCCUPIED: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

/// One connection's session: the pads it opened, closed when it ends (`PadSession`).
pub struct Session<'a, D: Devices> {
    dev: &'a D,
    pads: [Option<usize>; PADS_MAX],
    enabled: [u32; PADS_MAX],
    virtual_pad: [bool; PADS_MAX],
    scan: Option<u64>,
    holds: bool,
}

/// The replies' results this serves (builder_link's slots.rs `result`).
pub use crate::files_rules::result::{BUSY, FAILED, FRAME, OK};

impl<'a, D: Devices> Session<'a, D> {
    /// A session over `dev`, holding nothing until its first request.
    pub fn new(dev: &'a D) -> Self {
        Self {
            dev,
            pads: [None; PADS_MAX],
            enabled: [0; PADS_MAX],
            virtual_pad: [false; PADS_MAX],
            scan: None,
            holds: false,
        }
    }

    /// One request at `now_ms`: the result and the snapshot's bytes (empty but on [`OK`]).
    pub fn serve(&mut self, bytes: &[u8], now_ms: u64) -> (i32, Vec<u8>) {
        let Some(req) = Request::parse(bytes) else { return (FRAME, Vec::new()) };
        if !self.holds {
            if OCCUPIED.swap(true, std::sync::atomic::Ordering::SeqCst) {
                return (BUSY, Vec::new());
            }
            if !self.dev.start() {
                OCCUPIED.store(false, std::sync::atomic::Ordering::SeqCst);
                return (FAILED, Vec::new());
            }
            self.holds = true;
        }
        let dev = self.dev;
        dev.update();
        for i in 0..PADS_MAX {
            if let Some(p) = self.pads[i]
                && !dev.connected(p)
            {
                dev.close(p);
                self.pads[i] = None;
                self.enabled[i] = 0;
            }
        }
        if self.scan.is_none_or(|s| now_ms.saturating_sub(s) >= 1000) {
            self.scan = Some(now_ms);
            for id in dev.list().into_iter().take(32) {
                let exists = self.pads.iter().flatten().any(|&p| dev.id(p) == id);
                let Some(slot) = self.pads.iter().position(Option::is_none) else { break };
                if exists {
                    continue;
                }
                if let Some(p) = dev.open(id) {
                    self.pads[slot] = Some(p);
                    self.virtual_pad[slot] = dev.is_virtual(id);
                }
            }
        }
        let mut out = Vec::new();
        for i in 0..PADS_MAX {
            let Some(p) = self.pads[i] else { continue };
            let id = dev.id(p).wrapping_add(1);
            for c in req.pads.iter().filter(|c| c.id == id) {
                // (the game caps them too; the builder holds to them whatever it sent)
                if c.flags & 1 != 0 {
                    dev.rumble(p, c.low as u16, c.high as u16, c.ms.min(1000));
                }
                for t in 1..=2 {
                    let bit = 1u32 << (t - 1);
                    if c.flags & (bit << 2) != 0 && dev.sensor_enable(p, t, c.enabled & bit != 0) {
                        if c.enabled & bit != 0 {
                            self.enabled[i] |= bit;
                        } else {
                            self.enabled[i] &= !bit;
                        }
                    }
                }
            }
            let info = dev.info(p);
            let mut s = State {
                id,
                buttons: info.buttons & ((1 << BUTTONS) - 1),
                ty: info.ty,
                vendor: u32::from(info.vendor),
                product: u32::from(info.product),
                wireless: info.wireless,
                steam: info.steam,
                virtual_pad: self.virtual_pad[i],
                name: cut(&info.name, 127).to_owned(),
                ..State::default()
            };
            for (a, v) in s.axes.iter_mut().zip(info.axes) {
                *a = i32::from(v);
            }
            for t in 1..=2 {
                let bit = 1u32 << (t - 1);
                if dev.has_sensor(p, t) {
                    s.sensors |= bit;
                }
            }
            // (only what it has can be on)
            s.enabled = self.enabled[i] & s.sensors;
            for t in 1..=2usize {
                let bit = 1u32 << (t - 1);
                if s.enabled & bit != 0
                    && let Some(v) = dev.sensor(p, t as i32)
                    && v.iter().all(|x| x.is_finite())
                {
                    s.motion[(t - 1) * 3..t * 3].copy_from_slice(&v);
                    s.valid |= bit;
                }
            }
            out.push(s);
        }
        (OK, snapshot(&out))
    }
}

impl<D: Devices> Drop for Session<'_, D> {
    fn drop(&mut self) {
        for p in self.pads.iter().flatten() {
            self.dev.close(*p);
        }
        if self.holds {
            OCCUPIED.store(false, std::sync::atomic::Ordering::SeqCst);
        }
    }
}

/// SDL3 for the game's pads, loaded once a builder's life (the first confined run's game program folder its fallback,
/// its `SDL_*` switches set when it starts).
pub fn shared(fallback: Option<&std::path::Path>, switches: impl FnOnce() -> Vec<(String, String)>) -> &'static Sdl {
    static SDL: std::sync::OnceLock<Sdl> = std::sync::OnceLock::new();
    SDL.get_or_init(|| Sdl::load(fallback, switches()))
}

/// One pads connection served until its peer goes (Linux's, a `SOCK_SEQPACKET` socket: one message a read and a
/// write): its first message the pads' greeting (`HELLO` with `PADS`), every one after a `PADS`
/// request; anything else ends it. `began` the clock of the device scans.
pub fn serve_connection<C: std::io::Read + std::io::Write, D: Devices>(
    mut conn: C,
    dev: &D,
    began: std::time::Instant,
) {
    use crate::files_rules::result;
    use crate::frame;
    const HELLO: u16 = 1;
    const T_PADS: u16 = 12;
    let mut buf = vec![0u8; frame::RECV_CAP];
    let mut session: Option<Session<'_, D>> = None;
    let mut greeted = false;
    loop {
        let n = match conn.read(&mut buf) {
            Ok(0) | Err(_) => break,
            Ok(n) => n,
        };
        let Ok(f) = frame::parse(&buf[..n], n >= buf.len(), false) else { break };
        let (r, data, last) = match (f.ty, greeted) {
            (HELLO, false) => {
                let p = f.payload;
                let le = |i: usize| u32::from_le_bytes([p[i], p[i + 1], p[i + 2], p[i + 3]]);
                if p.len() != 8 || le(0) != 1 || le(4) != u32::from(T_PADS) {
                    (result::FRAME, Vec::new(), true)
                } else {
                    greeted = true;
                    let mut back = 1u32.to_le_bytes().to_vec();
                    back.extend_from_slice(&(1u32 << HELLO | 1 << T_PADS).to_le_bytes());
                    (result::OK, back, false)
                }
            }
            (T_PADS, true) => {
                let ms = began.elapsed().as_millis() as u64;
                let (r, d) = session.get_or_insert_with(|| Session::new(dev)).serve(f.payload, ms);
                (r, d, false)
            }
            _ => (result::POLICY, Vec::new(), true),
        };
        let mut payload = r.to_le_bytes().to_vec();
        payload.extend_from_slice(&data);
        let Some(bytes) = frame::put(f.ty | frame::REPLY, 0, &payload) else { break };
        if !conn.write(&bytes).is_ok_and(|w| w == bytes.len()) || last {
            break;
        }
    }
}

/// Valve's USB vendor id and the Steam Deck's built-in controls' product (host/steam_pads.h).
const VALVE: u64 = 0x28de;
const DECK: u64 = 0x1205;

/// SDL's ignore list (`0xVVVV/0xPPPP` entries split by commas) without Valve's entries but the Steam Deck's
/// (`steam_pads_without_valve`): the list and how many came out; `None` when it should stay as it is (a list SDL
/// reads from a file, `@path`).
#[must_use]
pub fn steam_pads_without_valve(list: &str) -> Option<(String, usize)> {
    let t = list.trim_start_matches([' ', '\t']);
    if t.starts_with('@') {
        return None;
    }
    fn hex(s: &str) -> Option<(u64, &str)> {
        let s = s.trim_start();
        let (neg, s) = match s.strip_prefix('-') {
            Some(r) => (true, r),
            None => (false, s.strip_prefix('+').unwrap_or(s)),
        };
        let s2 = s
            .strip_prefix("0x")
            .or_else(|| s.strip_prefix("0X"))
            .filter(|r| r.starts_with(|c: char| c.is_ascii_hexdigit()))
            .unwrap_or(s);
        let n = s2.find(|c: char| !c.is_ascii_hexdigit()).unwrap_or(s2.len());
        if n == 0 {
            return None;
        }
        let v = u64::from_str_radix(&s2[..n], 16).unwrap_or(u64::MAX);
        Some((if neg { v.wrapping_neg() } else { v }, &s2[n..]))
    }
    let mut kept: Vec<&str> = Vec::new();
    let mut dropped = 0;
    for entry in t.split(',') {
        let valve = hex(entry).is_some_and(|(vendor, rest)| {
            let product = rest.strip_prefix('/').and_then(hex).map_or(0, |(p, _)| p);
            vendor == VALVE && product != DECK
        });
        if valve {
            dropped += 1;
        } else if !entry.is_empty() {
            kept.push(entry);
        }
    }
    Some((kept.join(","), dropped))
}

pub use sdl::Sdl;

/// SDL3's simple message box, loaded as [`Sdl::load`] finds it ([`crate::message_box::show`]'s).
pub(crate) fn sdl_message_box(title: &str, text: &str) -> bool {
    sdl::message_box(title, text)
}

#[allow(unsafe_code)]
mod sdl {
    use super::{AXES, BUTTONS, Devices, Info};
    use std::ffi::{CStr, CString, c_char, c_int, c_void};

    /// The library's file name.
    #[cfg(windows)]
    const FILE: &str = "SDL3.dll";
    #[cfg(unix)]
    const FILE: &str = "libSDL3.so.0";

    /// A library loaded by its whole path (never by a search of the current folder or PATH; Linux: the system's
    /// own search when `path` is a bare name): its handle.
    #[cfg(windows)]
    fn open(path: &std::path::Path) -> Option<*mut c_void> {
        use std::os::windows::ffi::OsStrExt;
        use windows_sys::Win32::System::LibraryLoader::{LOAD_WITH_ALTERED_SEARCH_PATH, LoadLibraryExW};
        let w: Vec<u16> = path.as_os_str().encode_wide().chain([0]).collect();
        // SAFETY: a NUL-ended whole path; the library stays loaded for the builder's life.
        let m = unsafe { LoadLibraryExW(w.as_ptr(), std::ptr::null_mut(), LOAD_WITH_ALTERED_SEARCH_PATH) };
        (!m.is_null()).then_some(m)
    }
    #[cfg(unix)]
    fn open(path: &std::path::Path) -> Option<*mut c_void> {
        use std::os::unix::ffi::OsStrExt;
        let c = CString::new(path.as_os_str().as_bytes()).ok()?;
        // SAFETY: a NUL-ended path; the library stays loaded for the builder's life.
        let m = unsafe { libc::dlopen(c.as_ptr(), libc::RTLD_NOW | libc::RTLD_LOCAL) };
        (!m.is_null()).then_some(m)
    }
    /// An export's address.
    fn symbol(m: *mut c_void, name: &CStr) -> Option<*const c_void> {
        #[cfg(windows)]
        // SAFETY: a module this loaded and a NUL-ended name.
        let p = unsafe { windows_sys::Win32::System::LibraryLoader::GetProcAddress(m, name.as_ptr().cast()) }
            .map(|f| f as *const c_void);
        #[cfg(unix)]
        // SAFETY: as above.
        let p = Some(unsafe { libc::dlsym(m, name.as_ptr()) }.cast_const()).filter(|p| !p.is_null());
        p
    }

    /// `title` and `text` in SDL3's simple message box (SDL_MESSAGEBOX_WARNING), loaded as [`Sdl::load`] finds it.
    pub fn message_box(title: &str, text: &str) -> bool {
        let (Ok(t), Ok(x)) = (CString::new(title), CString::new(text)) else { return false };
        let beside = std::env::current_exe().ok().and_then(|e| e.parent().map(|d| d.join(FILE)));
        let mut at: Vec<std::path::PathBuf> = beside.into_iter().collect();
        if cfg!(unix) {
            at.push(FILE.into());
        }
        let Some(show) = at.iter().find_map(|p| open(p).and_then(|m| symbol(m, c"SDL_ShowSimpleMessageBox"))) else {
            return false;
        };
        // SAFETY: SDL3's export of this signature; NUL-ended strings living across the call; no parent window.
        unsafe {
            let show = std::mem::transmute::<
                *const c_void,
                unsafe extern "C" fn(u32, *const c_char, *const c_char, *mut c_void) -> bool,
            >(show);
            show(0x20, t.as_ptr(), x.as_ptr(), std::ptr::null_mut())
        }
    }

    /// SDL3's `SDL_INIT_GAMEPAD` (with the joysticks and the events it brings).
    const INIT_GAMEPAD: u32 = 0x2000;
    /// `SDL_HINT_OVERRIDE`.
    const HINT_OVERRIDE: c_int = 2;

    macro_rules! calls {
        ($($field:ident : $name:literal : fn($($a:ty),*) $(-> $r:ty)?;)*) => {
            /// SDL3's calls the builder makes.
            #[allow(non_snake_case)]
            struct Calls { $($field: unsafe extern "C" fn($($a),*) $(-> $r)?,)* }
            impl Calls {
                fn load(m: *mut c_void) -> Option<Self> {
                    // SAFETY: NUL-ended names of SDL3's exports, each of the signature SDL3's headers give it.
                    unsafe {
                        Some(Self { $($field: std::mem::transmute::<*const c_void, unsafe extern "C" fn($($a),*) $(-> $r)?>(
                            symbol(m, CStr::from_bytes_with_nul(concat!($name, "\0").as_bytes()).ok()?)?),)* })
                    }
                }
            }
        };
    }
    calls! {
        set_hint: "SDL_SetHint": fn(*const c_char, *const c_char) -> bool;
        set_hint_priority: "SDL_SetHintWithPriority": fn(*const c_char, *const c_char, c_int) -> bool;
        init: "SDL_InitSubSystem": fn(u32) -> bool;
        update: "SDL_UpdateGamepads": fn();
        pump: "SDL_PumpEvents": fn();
        flush: "SDL_FlushEvents": fn(u32, u32);
        get_gamepads: "SDL_GetGamepads": fn(*mut c_int) -> *mut u32;
        free: "SDL_free": fn(*mut c_void);
        open: "SDL_OpenGamepad": fn(u32) -> *mut c_void;
        close: "SDL_CloseGamepad": fn(*mut c_void);
        connected: "SDL_GamepadConnected": fn(*mut c_void) -> bool;
        id: "SDL_GetGamepadID": fn(*mut c_void) -> u32;
        is_virtual: "SDL_IsJoystickVirtual": fn(u32) -> bool;
        button: "SDL_GetGamepadButton": fn(*mut c_void, c_int) -> bool;
        axis: "SDL_GetGamepadAxis": fn(*mut c_void, c_int) -> i16;
        name: "SDL_GetGamepadName": fn(*mut c_void) -> *const c_char;
        ty: "SDL_GetGamepadType": fn(*mut c_void) -> c_int;
        vendor: "SDL_GetGamepadVendor": fn(*mut c_void) -> u16;
        product: "SDL_GetGamepadProduct": fn(*mut c_void) -> u16;
        steam: "SDL_GetGamepadSteamHandle": fn(*mut c_void) -> u64;
        joystick: "SDL_GetGamepadJoystick": fn(*mut c_void) -> *mut c_void;
        connection: "SDL_GetJoystickConnectionState": fn(*mut c_void) -> c_int;
        rumble: "SDL_RumbleGamepad": fn(*mut c_void, u16, u16, u32) -> bool;
        has_sensor: "SDL_GamepadHasSensor": fn(*mut c_void, c_int) -> bool;
        sensor_enable: "SDL_SetGamepadSensorEnabled": fn(*mut c_void, c_int, bool) -> bool;
        sensor: "SDL_GetGamepadSensorData": fn(*mut c_void, c_int, *mut f32, c_int) -> bool;
    }

    /// SDL3, loaded at run time: `SDL3.dll` (Linux `libSDL3.so.0`) beside the builder, else in `fallback` (the game's
    /// program folder); Windows never from the current folder or PATH, Linux then the system's.
    pub struct Sdl {
        calls: Option<Calls>,
        started: std::sync::OnceLock<bool>,
        switches: Vec<(String, String)>,
    }

    impl Sdl {
        /// SDL3 found and its calls looked up (`None` inside when it is not there or lacks one); `switches` the
        /// game's `SDL_*` ones (crate::control::sdl_switches), set as hints when it starts, over the builder's own.
        pub fn load(fallback: Option<&std::path::Path>, switches: Vec<(String, String)>) -> Self {
            let beside = std::env::current_exe().ok().and_then(|e| e.parent().map(std::path::Path::to_owned));
            let mut at: Vec<std::path::PathBuf> =
                [beside.as_deref(), fallback].into_iter().flatten().map(|d| d.join(FILE)).collect();
            if cfg!(unix) {
                at.push(FILE.into());
            }
            let calls = at.iter().find_map(|p| open(p).and_then(Calls::load));
            if calls.is_none() {
                tracing::warn!("pads: no SDL3 beside the builder or the game: the confined game sees no controllers");
            }
            Self { calls, started: std::sync::OnceLock::new(), switches }
        }

        /// Whether SDL3 was found, with every call the builder makes.
        #[must_use]
        pub fn available(&self) -> bool {
            self.calls.is_some()
        }

        fn hint(&self, name: &str, value: &str, over: bool) {
            let (Some(c), Ok(n), Ok(v)) = (&self.calls, CString::new(name), CString::new(value)) else { return };
            // SAFETY: NUL-ended strings; SDL copies them.
            unsafe {
                if over {
                    (c.set_hint_priority)(n.as_ptr(), v.as_ptr(), HINT_OVERRIDE);
                } else {
                    (c.set_hint)(n.as_ptr(), v.as_ptr());
                }
            }
        }
    }

    // SAFETY: SDL3's gamepad calls take its own locks; the pads are a session's, served on one thread at a time.
    unsafe impl Send for Sdl {}
    // SAFETY: as above.
    unsafe impl Sync for Sdl {}

    fn p(pad: usize) -> *mut c_void {
        pad as *mut c_void
    }

    impl Devices for Sdl {
        fn start(&self) -> bool {
            *self.started.get_or_init(|| {
                let Some(c) = &self.calls else { return false };
                self.hint("SDL_NO_SIGNAL_HANDLERS", "1", false);
                self.hint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1", false);
                self.hint("SDL_JOYSTICK_HIDAPI_PS4_RUMBLE", "1", false);
                self.hint("SDL_JOYSTICK_HIDAPI_PS5_RUMBLE", "1", false);
                self.hint("SDL_GAMECONTROLLER_USE_BUTTON_LABELS", "0", false);
                // (Valve's real pads opened beside Steam Input's stand-ins, for their motion: host/steam_pads.h)
                if let Ok(list) = std::env::var("SDL_GAMECONTROLLER_IGNORE_DEVICES")
                    && let Some((kept, dropped)) = super::steam_pads_without_valve(&list)
                    && dropped > 0
                {
                    self.hint("SDL_GAMECONTROLLER_IGNORE_DEVICES", &kept, true);
                }
                for (k, v) in &self.switches {
                    self.hint(k, v, false);
                }
                // SAFETY: plain call.
                let ok = unsafe { (c.init)(INIT_GAMEPAD) };
                if !ok {
                    tracing::warn!("pads: SDL3's gamepads could not be started: the confined game sees no controllers");
                }
                ok
            })
        }
        fn update(&self) {
            let Some(c) = &self.calls else { return };
            // SAFETY: plain calls; the events are dropped (the builder reads the states, not the queue).
            unsafe {
                (c.pump)();
                (c.flush)(0, u32::MAX);
                (c.update)();
            }
        }
        fn list(&self) -> Vec<u32> {
            let Some(c) = &self.calls else { return Vec::new() };
            let mut n: c_int = 0;
            // SAFETY: SDL gives an array of n ids, freed with SDL_free.
            unsafe {
                let got = (c.get_gamepads)(&raw mut n);
                if got.is_null() {
                    return Vec::new();
                }
                let ids = std::slice::from_raw_parts(got, usize::try_from(n).unwrap_or(0)).to_vec();
                (c.free)(got.cast());
                ids
            }
        }
        fn open(&self, id: u32) -> Option<usize> {
            let c = self.calls.as_ref()?;
            // SAFETY: plain call.
            let g = unsafe { (c.open)(id) };
            (!g.is_null()).then_some(g as usize)
        }
        fn close(&self, pad: usize) {
            if let Some(c) = &self.calls {
                // SAFETY: a pad this opened, closed once.
                unsafe { (c.close)(p(pad)) };
            }
        }
        fn connected(&self, pad: usize) -> bool {
            // SAFETY: a pad this opened.
            self.calls.as_ref().is_some_and(|c| unsafe { (c.connected)(p(pad)) })
        }
        fn id(&self, pad: usize) -> u32 {
            // SAFETY: as above.
            self.calls.as_ref().map_or(0, |c| unsafe { (c.id)(p(pad)) })
        }
        fn is_virtual(&self, id: u32) -> bool {
            // SAFETY: plain call.
            self.calls.as_ref().is_some_and(|c| unsafe { (c.is_virtual)(id) })
        }
        fn rumble(&self, pad: usize, low: u16, high: u16, ms: u32) {
            if let Some(c) = &self.calls {
                // SAFETY: a pad this opened.
                unsafe { (c.rumble)(p(pad), low, high, ms) };
            }
        }
        fn has_sensor(&self, pad: usize, t: i32) -> bool {
            // SAFETY: as above.
            self.calls.as_ref().is_some_and(|c| unsafe { (c.has_sensor)(p(pad), t) })
        }
        fn sensor_enable(&self, pad: usize, t: i32, on: bool) -> bool {
            // SAFETY: as above.
            self.calls.as_ref().is_some_and(|c| unsafe { (c.sensor_enable)(p(pad), t, on) })
        }
        fn sensor(&self, pad: usize, t: i32) -> Option<[f32; 3]> {
            let c = self.calls.as_ref()?;
            let mut v = [0f32; 3];
            // SAFETY: a buffer of the three floats asked.
            unsafe { (c.sensor)(p(pad), t, v.as_mut_ptr(), 3) }.then_some(v)
        }
        fn info(&self, pad: usize) -> Info {
            let Some(c) = &self.calls else { return Info::default() };
            let g = p(pad);
            // SAFETY: a pad this opened; the name is SDL's, copied before the next call.
            unsafe {
                let mut buttons = 0;
                for b in 0..BUTTONS {
                    if (c.button)(g, b as c_int) {
                        buttons |= 1 << b;
                    }
                }
                let mut axes = [0i16; AXES];
                for (i, a) in axes.iter_mut().enumerate() {
                    *a = (c.axis)(g, i as c_int);
                }
                let name = (c.name)(g);
                let j = (c.joystick)(g);
                let state = if j.is_null() { -1 } else { (c.connection)(j) };
                Info {
                    buttons,
                    axes,
                    ty: u32::try_from((c.ty)(g)).unwrap_or(0),
                    vendor: (c.vendor)(g),
                    product: (c.product)(g),
                    wireless: if state < 1 { -1 } else { i32::from(state == 2) },
                    steam: (c.steam)(g),
                    name: if name.is_null() {
                        String::new()
                    } else {
                        CStr::from_ptr(name).to_string_lossy().into_owned()
                    },
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::RefCell;

    /// The tests that hold the one session, one at a time.
    fn serial() -> std::sync::MutexGuard<'static, ()> {
        static ONE: std::sync::Mutex<()> = std::sync::Mutex::new(());
        ONE.lock().unwrap_or_else(std::sync::PoisonError::into_inner)
    }

    #[derive(Default)]
    struct Fake {
        present: RefCell<Vec<u32>>,
        opened: RefCell<Vec<u32>>,
        closes: RefCell<usize>,
        rumbles: RefCell<Vec<(u16, u16, u32)>>,
        sensors_on: RefCell<u32>,
        enable_ok: RefCell<bool>,
    }
    impl Devices for Fake {
        fn start(&self) -> bool {
            true
        }
        fn update(&self) {}
        fn list(&self) -> Vec<u32> {
            self.present.borrow().clone()
        }
        fn open(&self, id: u32) -> Option<usize> {
            self.opened.borrow_mut().push(id);
            Some(id as usize + 100)
        }
        fn close(&self, _: usize) {
            *self.closes.borrow_mut() += 1;
        }
        fn connected(&self, pad: usize) -> bool {
            self.present.borrow().contains(&((pad - 100) as u32))
        }
        fn id(&self, pad: usize) -> u32 {
            (pad - 100) as u32
        }
        fn is_virtual(&self, id: u32) -> bool {
            id == 1
        }
        fn rumble(&self, _: usize, low: u16, high: u16, ms: u32) {
            self.rumbles.borrow_mut().push((low, high, ms));
        }
        fn has_sensor(&self, pad: usize, _: i32) -> bool {
            pad == 100
        }
        fn sensor_enable(&self, _: usize, t: i32, on: bool) -> bool {
            if !*self.enable_ok.borrow() {
                return false;
            }
            let bit = 1 << (t - 1);
            let mut s = self.sensors_on.borrow_mut();
            if on {
                *s |= bit
            } else {
                *s &= !bit
            }
            true
        }
        fn sensor(&self, _: usize, t: i32) -> Option<[f32; 3]> {
            Some([t as f32, 2.0, 3.0])
        }
        fn info(&self, pad: usize) -> Info {
            Info {
                buttons: if pad == 100 { 1 | 1 << 31 } else { 0 },
                axes: [if pad == 100 { 24000 } else { -16000 }, 0, 0, 0, 0, 0],
                name: "é".repeat(80),
                ..Info::default()
            }
        }
    }

    fn count(b: &[u8]) -> u32 {
        u32::from_le_bytes(b[..4].try_into().unwrap())
    }
    fn pad_at(b: &[u8], i: usize) -> &[u8] {
        &b[4 + i * STATE_BYTES..4 + (i + 1) * STATE_BYTES]
    }
    fn u(b: &[u8], at: usize) -> u32 {
        u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
    }

    #[test]
    fn the_wire_sizes_are_the_c_structures() {
        assert_eq!(Request::default().put().len(), REQUEST_BYTES);
        assert_eq!(snapshot(&[State::default()]).len(), 4 + STATE_BYTES);
        assert_eq!(snapshot(&[]).len(), 4);
    }

    #[test]
    fn a_request_is_refused_whole_before_any_device_is_touched() {
        let ok = Request::default().put();
        assert!(Request::parse(&ok).is_some());
        assert!(Request::parse(&ok[..REQUEST_BYTES - 1]).is_none());
        let mut v2 = ok.clone();
        v2[0] = 2;
        assert!(Request::parse(&v2).is_none());
        for bad in [
            Command { id: 1, flags: 2, ..Command::default() },
            Command { id: 0, flags: 1, ..Command::default() },
            Command { id: 1, enabled: 4, ..Command::default() },
            Command { id: 1, flags: 1, low: 65536, ..Command::default() },
            Command { id: 1, flags: 1, ms: 1001, ..Command::default() },
        ] {
            let mut r = Request::default();
            r.pads[7] = bad;
            assert!(Request::parse(&r.put()).is_none(), "{bad:?}");
        }
        let fake = Fake::default();
        fake.present.borrow_mut().push(0);
        let mut s = Session::new(&fake);
        assert_eq!(s.serve(&v2, 1).0, FRAME);
        assert!(fake.opened.borrow().is_empty());
    }

    #[test]
    fn a_session_opens_the_pads_and_closes_them_at_its_end_and_only_one_holds_them() {
        let _one = serial();
        let fake = Fake::default();
        *fake.enable_ok.borrow_mut() = true;
        fake.present.borrow_mut().extend([0, 1]);
        let req = Request::default().put();
        {
            let mut s = Session::new(&fake);
            let (r, b) = s.serve(&req, 1);
            assert_eq!(r, OK);
            assert_eq!(count(&b), 2);
            let a = pad_at(&b, 0);
            assert_eq!(u(a, 0), 1, "SDL's id 0 is wire id 1");
            assert_eq!(u(a, 4), 1, "buttons past the 26th dropped");
            assert_eq!(u(a, 8) as i32, 24000);
            assert_eq!(u(pad_at(&b, 1), 68), 1, "the second is virtual");
            let name = &a[96..224];
            let n = name.iter().position(|&c| c == 0).unwrap();
            assert_eq!(n, 126, "cut at a character's start");
            assert!(std::str::from_utf8(&name[..n]).is_ok());
            let mut other = Session::new(&fake);
            assert_eq!(other.serve(&req, 1).0, BUSY);
            // motors, held to their limits; sensors only on a pad that has them
            let mut r = Request::default();
            r.pads[0] = Command { id: 1, flags: 1 | 4, low: 123, high: 456, ms: 1000, enabled: 1 };
            r.pads[1] = Command { id: 2, flags: 8, enabled: 2, ..Command::default() };
            let (_, b) = s.serve(&r.put(), 2);
            assert_eq!(*fake.rumbles.borrow(), [(123, 456, 1000)]);
            let a = pad_at(&b, 0);
            assert_eq!((u(a, 56), u(a, 60), u(a, 64)), (3, 1, 1), "sensors, valid, enabled");
            assert_eq!(f32::from_le_bytes(a[72..76].try_into().unwrap()), 1.0);
            assert_eq!(u(pad_at(&b, 1), 64), 0, "a pad with no sensors has none on");
            // a pad gone is closed, and found again at the next scan
            fake.present.borrow_mut().retain(|&i| i != 0);
            let (_, b) = s.serve(&req, 3);
            assert_eq!(count(&b), 1);
            assert_eq!(*fake.closes.borrow(), 1);
            fake.present.borrow_mut().push(0);
            assert_eq!(count(&s.serve(&req, 500).1), 1, "not scanned again within a second");
            assert_eq!(count(&s.serve(&req, 1003).1), 2);
        }
        assert_eq!(*fake.closes.borrow(), 3, "the session's end closes what it held");
        assert_eq!(Session::new(&fake).serve(&req, 5000).0, OK, "and lets another hold them");
    }

    #[test]
    fn valve_s_pads_come_out_of_steam_s_ignore_list_but_the_deck_s() {
        assert_eq!(
            steam_pads_without_valve("0x28de/0x1102,0x045e/0x028e,0x28de/0x1205"),
            Some(("0x045e/0x028e,0x28de/0x1205".into(), 1))
        );
        assert_eq!(steam_pads_without_valve("  @C:\\list.txt"), None);
        assert_eq!(steam_pads_without_valve(""), Some((String::new(), 0)));
        assert_eq!(steam_pads_without_valve("0x28de/0x11ff,,0x28DE"), Some((String::new(), 2)));
    }

    /// A connection of messages kept in order, for [`serve_connection`].
    struct Messages {
        to_read: std::collections::VecDeque<Vec<u8>>,
        written: Vec<Vec<u8>>,
    }
    impl std::io::Read for Messages {
        fn read(&mut self, buf: &mut [u8]) -> std::io::Result<usize> {
            let Some(m) = self.to_read.pop_front() else { return Ok(0) };
            buf[..m.len()].copy_from_slice(&m);
            Ok(m.len())
        }
    }
    impl std::io::Write for Messages {
        fn write(&mut self, buf: &[u8]) -> std::io::Result<usize> {
            self.written.push(buf.to_vec());
            Ok(buf.len())
        }
        fn flush(&mut self) -> std::io::Result<()> {
            Ok(())
        }
    }

    #[test]
    fn a_connection_is_the_pads_greeting_then_pads_requests_alone() {
        let _one = serial();
        let fake = Fake::default();
        fake.present.borrow_mut().push(0);
        let msg = |ty: u16, p: &[u8]| crate::frame::put(ty, 0, p).unwrap();
        let mut hello = 1u32.to_le_bytes().to_vec();
        hello.extend_from_slice(&12u32.to_le_bytes());
        let result = |m: &Vec<u8>| i32::from_le_bytes(m[8..12].try_into().unwrap());
        let mut c = Messages {
            to_read: [msg(1, &hello), msg(12, &Request::default().put()), msg(13, &[0; 4]), msg(12, &[])].into(),
            written: Vec::new(),
        };
        serve_connection(&mut c, &fake, std::time::Instant::now());
        assert_eq!(c.written.len(), 3, "the third message (not the pads') ends it");
        assert_eq!(result(&c.written[0]), OK);
        assert_eq!(result(&c.written[1]), OK);
        assert_eq!(result(&c.written[2]), crate::files_rules::result::POLICY);
        assert_eq!(*fake.closes.borrow(), 1, "the session's pads closed at its end");
        // (a request before the greeting)
        let mut c = Messages { to_read: [msg(12, &Request::default().put())].into(), written: Vec::new() };
        serve_connection(&mut c, &fake, std::time::Instant::now());
        assert_eq!(result(&c.written[0]), crate::files_rules::result::POLICY);
    }
}
