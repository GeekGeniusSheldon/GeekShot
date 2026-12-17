//! The confined game's controllers through the builder, both systems (docs/dev/reference/sandbox.md, "What the builder
//! does for the game"): the builder holds SDL3 and the devices (build_core::pads), the game a snapshot each poll over
//! its pads connection ([`super::slots::GAME_BUILDER_PADS_SLOT`]: Windows' pipe, Linux's SOCK_SEQPACKET socket). The game keeps
//! host/pad_sdl.c's mapping, dead zones, motion filtering and input merge: host/hos_sdl.c's pad calls come here when
//! [`game_builder_pads_remote`] says so.
//!
//! The wire (fixed width, little-endian, no padding; the request's codec is wire::pads's, both sides', the state's
//! build_core::pads `State`): a request is `u32 version` (4), eight commands of `u32 id, flags, low, high, ms,
//! enabled` (flags: 1 the ordinary motors, 4 the accelerometer's enable, 8 the gyroscope's; `enabled` bit 0
//! accelerometer, bit 1 gyroscope), then the motion read from a controller's HID device ([`MotionWant`]): `u32
//! motion` the families wanted (bit 0 the Steam Deck, 1 the Steam Controller, 2 the DualSense; 0 none, the builder's
//! reader stopped), `u32 options` (bit 0: a Steam Controller's
//! sensors may be turned on), `u32 prefer` (the Steam Input stand-in pad used last, `vendor << 16 | product`, or 0),
//! 208 bytes. A reply's data is `u32 count`, that many states of 232 bytes ([`STATE_BYTES`]): `u32 id, buttons`, six
//! `i32` axes, `u32 type, vendor, product`, `i32 wireless`, the Steam handle's two `u32`, `u32 sensors, valid,
//! enabled, virtual`, six `f32` (accelerometer, gyroscope), a 128-byte NUL-ended name, `u32` battery (its percent
//! plus 1 while on it, else 0), `u32` touch (the first finger across the touchpad, 0 to 1000, plus 1, else 0); then the
//! motion
//! ([`MOTION_BYTES`]): `u32 read` (0 or 1), `u32 family` (0 the Deck, 1 the Steam Controller, 2 the DualSense), `u32
//! serial`, `u32 input_age_ms` (`u32::MAX` never), `u32 device` (the device's id, the same while it stays plugged in,
//! never 0 when read), `u32 pad` (the id of the pad SDL opened on the same node, the same controller; 0 none), six
//! `f32`, 48 bytes, all 0 when none was read (build_core::hid_imu reads the controller in the
//! builder, so the game opens no hidraw node).
//!
//! A pad's other outputs are messages of their own ([`PAD_OUT`], build_core::pads `Out`), sent at once and answered
//! at once: `u32 version` (1), the pad's id, the op, three `u32` arguments, then at most [`OUT_DATA_MAX`] bytes. SDL's
//! effect call (a Switch pad's HD rumble packet, a DualSense's effects block), an Xbox pad's trigger motors, a
//! DualSense's Bluetooth haptics reports and a Steam Controller (2026)'s grip reports (the builder writes them on its
//! own handle, off its connection's thread: the reply comes before the write), a DualSense's headphone jack and its
//! device container. The builder checks each against the pad's kind. No paths, device handles, report reads, keyboard
//! or mouse input cross it.
//!
//! Snapshots, handles and commands belong to pad_sdl.c's one poll thread; the vibration's writer threads
//! (host/rumble_renhdrum.c) send outputs too, one message under the lock at a time. Nothing here allocates: the
//! snapshot and the connection's buffers are the client's own. A lost connection gives neutral input and a reconnect
//! after a second, then two, four, up to thirty while it keeps failing.

use super::slots::{
    self, Conn, GAME_BUILDER_E_BUSY, GAME_BUILDER_E_FAILED, GAME_BUILDER_OK, GAME_BUILDER_PADS_SLOT, PAD_OUT, PADS,
    SWITCH2,
};
use core::ffi::{c_char, c_int, c_void};
use std::sync::atomic::{AtomicU8, Ordering};
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::time::{Duration, Instant};

use wire::pads::{
    Command, FAMILIES_ALL, MOTION_BYTES, MotionWant, NAME_BYTES, OPTIONS_ALL, OUT_DATA_MAX, OUT_HEADER, OUT_VERSION,
    PADS_MAX, REQUEST_BYTES, Request, STATE_BYTES, op,
};

/// One pad's state (the wire's).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Pad {
    /// Its SDL instance id (never 0).
    pub id: u32,
    /// SDL's gamepad buttons, a bit each (26).
    pub buttons: u32,
    /// The six axes, SDL's range.
    pub axes: [i32; 6],
    /// SDL's gamepad type.
    pub ty: u32,
    /// The USB vendor.
    pub vendor: u32,
    /// The USB product.
    pub product: u32,
    /// 1 wireless, 0 a cable, -1 not known.
    pub wireless: i32,
    /// Its Steam Input handle (not 0: Steam's stand-in pad).
    pub steam: u64,
    /// The sensors it has: bit 0 accelerometer, bit 1 gyroscope.
    pub sensors: u32,
    /// The sensors whose data is this snapshot's.
    pub valid: u32,
    /// The sensors on.
    pub enabled: u32,
    /// A virtual pad.
    pub virtual_pad: bool,
    /// The accelerometer's three values, then the gyroscope's.
    pub motion: [f32; 6],
    /// Its name, NUL-ended.
    pub name: [u8; NAME_BYTES],
    /// Its battery while it runs on it: the percent plus 1; else 0.
    pub battery: u32,
    /// The first finger across its touchpad, 0 to 1000, plus 1; 0 none.
    pub touch: u32,
}

impl Pad {
    /// No pad.
    pub const NONE: Pad = Pad {
        id: 0,
        buttons: 0,
        axes: [0; 6],
        ty: 0,
        vendor: 0,
        product: 0,
        wireless: 0,
        steam: 0,
        sensors: 0,
        valid: 0,
        enabled: 0,
        virtual_pad: false,
        motion: [0.0; 6],
        name: [0; NAME_BYTES],
        battery: 0,
        touch: 0,
    };

    /// One state's bytes (exactly [`STATE_BYTES`]) read: `None` when it breaks the rules (an id 0, an axis past
    /// SDL's range, motion not finite, a name with no NUL, a button past the 26th, sensor bits that do not nest).
    fn parse(b: &[u8]) -> Option<Pad> {
        let u = |i: usize| u32::from_le_bytes([b[i], b[i + 1], b[i + 2], b[i + 3]]);
        let mut p = Pad::NONE;
        p.id = u(0);
        p.buttons = u(4);
        for (a, v) in p.axes.iter_mut().enumerate() {
            *v = u(8 + 4 * a) as i32;
        }
        (p.ty, p.vendor, p.product, p.wireless) = (u(32), u(36), u(40), u(44) as i32);
        p.steam = u64::from(u(48)) | u64::from(u(52)) << 32;
        (p.sensors, p.valid, p.enabled) = (u(56), u(60), u(64));
        let virtual_pad = u(68);
        for (m, v) in p.motion.iter_mut().enumerate() {
            *v = f32::from_bits(u(72 + 4 * m));
        }
        p.name.copy_from_slice(&b[96..96 + NAME_BYTES]);
        (p.battery, p.touch) = (u(224), u(228));
        let ok = virtual_pad <= 1
            && p.id != 0
            && p.name.contains(&0)
            && p.buttons >> 26 == 0
            && p.sensors & !3 == 0
            && p.enabled & !p.sensors == 0
            && p.valid & !p.enabled == 0
            && p.axes.iter().all(|a| (-32768..=32767).contains(a))
            && p.motion.iter().all(|m| m.is_finite())
            && p.battery <= 101
            && p.touch <= 1001;
        p.virtual_pad = virtual_pad == 1;
        ok.then_some(p)
    }
}

/// A controller's own sensors this poll, read by the builder from its HID device (the snapshot's trailer).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Motion {
    /// Its family: 0 the Steam Deck's built-in controls, 1 the Steam Controller, 2 the DualSense.
    pub family: u32,
    /// Which opening of a device is read: another value each time the one read changes.
    pub serial: u32,
    /// Since when its own buttons or sticks last changed, at the reply, ms; `u32::MAX` never.
    pub input_age_ms: u32,
    /// Which device is read: the same across its openings while it stays plugged in, another for the next device on its
    /// node (what its learned gyroscope bias is kept by), never 0.
    pub device: u32,
    /// The id of the pad SDL opened on the same node: the same controller, SDL reading it too; 0 none (another
    /// controller than every pad).
    pub pad: u32,
    /// The accelerometer then the gyroscope, SDL's frame and units (m/s², rad/s).
    pub m: [f32; 6],
}

/// A snapshot: the pads the builder holds now.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Snapshot {
    /// How many of `pads` are.
    pub count: u32,
    /// The pads.
    pub pads: [Pad; PADS_MAX],
    /// A controller's own sensors this poll, when read.
    pub motion: Option<Motion>,
}

impl Snapshot {
    /// None.
    pub const EMPTY: Snapshot = Snapshot { count: 0, pads: [Pad::NONE; PADS_MAX], motion: None };

    /// A reply's data read into `self`: `false` (and `self` left as it may be) when it is not a whole snapshot by the
    /// rules (a count past eight, bytes that are not exactly its states and the motion's, a state that breaks them, an
    /// id twice, the motion's word past 1, a family past the DualSense, a device 0 or values not finite, or any of it
    /// present when not read).
    pub fn read(&mut self, b: &[u8]) -> bool {
        if b.len() < 4 {
            return false;
        }
        let count = u32::from_le_bytes([b[0], b[1], b[2], b[3]]) as usize;
        if count > PADS_MAX || b.len() != 4 + count * STATE_BYTES + MOTION_BYTES {
            return false;
        }
        let d = &b[4 + count * STATE_BYTES..];
        let u = |i: usize| u32::from_le_bytes([d[4 * i], d[1 + 4 * i], d[2 + 4 * i], d[3 + 4 * i]]);
        let m: [f32; 6] = std::array::from_fn(|i| f32::from_bits(u(6 + i)));
        let (family, serial, input_age_ms, device, pad) = (u(1), u(2), u(3), u(4), u(5));
        let motion = match u(0) {
            0 if family == 0
                && serial == 0
                && input_age_ms == 0
                && device == 0
                && pad == 0
                && m.iter().all(|v| *v == 0.0) =>
            {
                None
            }
            1 if family <= 2 && device != 0 && m.iter().all(|v| v.is_finite()) => {
                Some(Motion { family, serial, input_age_ms, device, pad, m })
            }
            _ => return false,
        };
        for i in 0..count {
            let Some(p) = Pad::parse(&b[4 + i * STATE_BYTES..4 + (i + 1) * STATE_BYTES]) else { return false };
            if self.pads[..i].iter().any(|q| q.id == p.id) {
                return false;
            }
            self.pads[i] = p;
        }
        // (the pad named is one of these)
        if motion.is_some_and(|m| m.pad != 0 && !self.pads[..count].iter().any(|p| p.id == m.pad)) {
            return false;
        }
        self.count = count as u32;
        self.motion = motion;
        true
    }

    fn find(&self, id: u32) -> Option<&Pad> {
        self.pads[..self.count as usize].iter().find(|p| p.id == id)
    }
}

/// Where a poll's request goes and its snapshot comes from: the builder's pads connection, or a test's script.
pub trait Exchange {
    /// `req` sent and the snapshot it answered read into `out`: `false` when there was none (no connection, no
    /// answer, or one that broke the rules).
    fn exchange(&mut self, req: &Request, out: &mut Snapshot) -> bool;
    /// One pad output's bytes sent: its result, and its data in `back` (their count, at most `back`'s); `None` when
    /// there was no answer.
    fn out(&mut self, payload: &[u8], back: &mut [u8]) -> Option<(i32, usize)>;
}

/// The game's side of the pads: pad_remote.c's, the C client that came before.
pub struct Client<X> {
    x: X,
    latest: Snapshot,
    /// The pads the game opened, by slot (a handle is its slot + 1); a pad gone keeps its slot with neutral input.
    handles: [Pad; PADS_MAX],
    pending: Request,
    /// The motion wanted of the builder's HID reader, asked again each poll until [`Client::hid_imu`] says otherwise.
    motion_wanted: MotionWant,
}

impl<X: Exchange> Client<X> {
    /// A client over `x`, with no pads yet.
    pub const fn new(x: X) -> Self {
        Self {
            x,
            latest: Snapshot::EMPTY,
            handles: [Pad::NONE; PADS_MAX],
            pending: Request::NONE,
            motion_wanted: MotionWant { families: 0, options: 0, prefer: 0 },
        }
    }

    /// A controller's own sensors wanted of the builder from the next poll on (`want`, its bits past those the builder
    /// knows dropped: it would refuse the request whole; no family, the builder stops reading them, a Deck's setting
    /// put back), and the last poll's reading.
    pub fn hid_imu(&mut self, want: MotionWant) -> Option<Motion> {
        self.motion_wanted =
            MotionWant { families: want.families & FAMILIES_ALL, options: want.options & OPTIONS_ALL, ..want };
        if self.motion_wanted.families != 0 { self.latest.motion } else { None }
    }

    /// The poll: the commands since the last sent, the builder's snapshot taken. None (a lost connection): no pads,
    /// and the handles' input neutral; a new session can reuse SDL's ids, but not their sensors' state.
    pub fn update(&mut self) {
        let mut got = Snapshot::EMPTY;
        self.pending.motion = self.motion_wanted;
        if !self.x.exchange(&self.pending, &mut got) {
            got = Snapshot::EMPTY;
            self.handles = [Pad::NONE; PADS_MAX];
        }
        self.pending = Request::NONE;
        self.latest = got;
        for h in &mut self.handles {
            if h.id == 0 {
                continue;
            }
            if let Some(p) = self.latest.find(h.id) {
                *h = *p;
            } else {
                (h.buttons, h.valid, h.axes, h.motion, h.touch) = (0, 0, [0; 6], [0.0; 6], 0);
            }
        }
    }

    /// The pads' ids into `ids` (and `opens`, what [`Client::open`] takes: the same): how many.
    pub fn list(&self, ids: &mut [i32], opens: &mut [c_int]) -> usize {
        let n = (self.latest.count as usize).min(ids.len()).min(opens.len());
        for i in 0..n {
            ids[i] = self.latest.pads[i].id as i32;
            opens[i] = self.latest.pads[i].id as c_int;
        }
        n
    }

    /// Whether pad `id` is a virtual one.
    pub fn is_virtual(&self, id: i32) -> bool {
        self.latest.find(id as u32).is_some_and(|p| p.virtual_pad)
    }

    /// Pad `id` opened: its slot.
    pub fn open(&mut self, id: c_int) -> Option<usize> {
        let p = *self.latest.find(id as u32)?;
        let slot = self.handles.iter().position(|h| h.id == 0)?;
        self.handles[slot] = p;
        Some(slot)
    }

    /// The pad in `slot` closed, its commands not yet sent dropped.
    pub fn close(&mut self, slot: usize) {
        let Some(h) = self.handles.get_mut(slot) else { return };
        let id = h.id;
        for c in &mut self.pending.pads {
            if c.id == id {
                *c = Command::default();
            }
        }
        *h = Pad::NONE;
    }

    /// The pad in `slot`, open or not.
    pub fn pad(&self, slot: usize) -> Option<&Pad> {
        self.handles.get(slot)
    }

    /// Whether the pad in `slot` is in the last snapshot.
    pub fn connected(&self, slot: usize) -> bool {
        self.pad(slot).is_some_and(|h| h.id != 0 && self.latest.find(h.id).is_some())
    }

    /// Axis `axis` of the pad in `slot` (0 for none).
    pub fn axis(&self, slot: usize, axis: c_int) -> i16 {
        let a = usize::try_from(axis).ok().filter(|&a| a < 6);
        self.pad(slot).zip(a).map_or(0, |(h, a)| h.axes[a] as i16)
    }

    /// Button `button` of the pad in `slot`.
    pub fn button(&self, slot: usize, button: c_int) -> bool {
        (0..26).contains(&button) && self.pad(slot).is_some_and(|h| h.buttons & (1 << button) != 0)
    }

    /// Whether the pad in `slot` has sensor `ty` (1 accelerometer, 2 gyroscope).
    pub fn has_sensor(&self, slot: usize, ty: c_int) -> bool {
        (1..=2).contains(&ty) && self.pad(slot).is_some_and(|h| h.sensors & (1 << (ty - 1)) != 0)
    }

    /// The pending command for pad `id` (a free one when it has none): `None` when all eight are others'.
    fn command(&mut self, id: u32) -> Option<&mut Command> {
        let c = self.pending.pads.iter_mut().find(|c| c.id == 0 || c.id == id)?;
        c.id = id;
        Some(c)
    }

    /// Sensor `ty` of the pad in `slot` turned on or off, and whether the builder did: a snapshot is taken now, as
    /// pad_sdl.c's motion_poll rolls both sensors back at once when either fails to enable.
    pub fn sensor_enable(&mut self, slot: usize, ty: c_int, on: bool) -> bool {
        if !self.has_sensor(slot, ty) {
            return false;
        }
        let bit = 1u32 << (ty - 1);
        let id = self.handles[slot].id;
        let Some(c) = self.command(id) else { return false };
        c.flags |= bit << 2;
        if on {
            c.enabled |= bit;
        } else {
            c.enabled &= !bit;
        }
        self.update();
        self.connected(slot) && (self.handles[slot].enabled & bit != 0) == on
    }

    /// Sensor `ty`'s values of the pad in `slot` into `data` (at most 3): whether this snapshot has them.
    pub fn sensor(&self, slot: usize, ty: c_int, data: &mut [f32]) -> bool {
        if !self.has_sensor(slot, ty) || data.len() > 3 {
            return false;
        }
        let h = &self.handles[slot];
        let at = (ty - 1) as usize * 3;
        if h.valid & (1 << (ty - 1)) == 0 {
            return false;
        }
        data.copy_from_slice(&h.motion[at..at + data.len()]);
        true
    }

    /// One output to the pad in `slot` (build_core::pads `Out`), sent now: its result and its data's count in `back`.
    /// `None` with no pad there, data past [`OUT_DATA_MAX`], or no answer.
    pub fn out(&mut self, slot: usize, op: u32, args: [u32; 3], data: &[u8], back: &mut [u8]) -> Option<(i32, usize)> {
        let id = self.pad(slot).map(|h| h.id).filter(|&id| id != 0)?;
        if data.len() > OUT_DATA_MAX {
            return None;
        }
        let mut msg = [0u8; OUT_HEADER + OUT_DATA_MAX];
        for (k, v) in [OUT_VERSION, id, op, args[0], args[1], args[2]].into_iter().enumerate() {
            msg[k * 4..k * 4 + 4].copy_from_slice(&v.to_le_bytes());
        }
        msg[OUT_HEADER..OUT_HEADER + data.len()].copy_from_slice(data);
        self.x.out(&msg[..OUT_HEADER + data.len()], back)
    }

    /// The motors of the pad in `slot` set for `ms` (at most 1000), sent with the next poll.
    pub fn rumble(&mut self, slot: usize, low: u16, high: u16, ms: u32) {
        let Some(id) = self.pad(slot).map(|h| h.id).filter(|&id| id != 0) else { return };
        if let Some(c) = self.command(id) {
            c.flags |= 1;
            (c.low, c.high, c.ms) = (u32::from(low), u32::from(high), ms.min(1000));
        }
    }
}

/// The builder's pads connection: made at the first poll (or the first [`game_builder_pads_remote`] on Linux, whose
/// greeting says whether the builder serves them), made again at most once a second after it dropped.
pub struct Builder {
    conn: Conn,
    retry: Option<Instant>,
    warned: bool,
    /// How many times in a row the connection has failed (its next try waits longer each time).
    fails: u32,
}

/// What a greeting on the pads' connection found.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Greeting {
    /// The builder serves the pads.
    Served,
    /// It answered, and serves none (no SDL3 of its own): the game reads its own.
    NotServed,
    /// No pads slot: no builder gave one.
    NoSlot,
    /// The slot was there, but the greeting got no answer (a builder busy for three seconds): its end closed, a new
    /// one asked of the builder at the next try.
    NoAnswer,
}

impl Greeting {
    /// Whether the pads are the builder's (game_builder_pads_remote). A builder that gave the slot serves the pads on
    /// every start it makes, unless it says it has no SDL3, which it says at once: a greeting that got no answer
    /// still makes them the builder's, so the game's own SDL never opens a pad the builder may hold, and the
    /// connection is made again (a new end from the builder) as for any lost one.
    #[must_use]
    pub fn remote(self) -> bool {
        matches!(self, Greeting::Served | Greeting::NoAnswer)
    }
}

/// How long after `fails` failures in a row the connection is tried again: a second, then twice as long each time,
/// thirty at most (the builder hands out a new end each time, a bounded number a run).
#[must_use]
pub fn backoff(fails: u32) -> Duration {
    Duration::from_secs((1u64 << fails.saturating_sub(1).min(5)).min(30))
}

impl Builder {
    const fn new() -> Self {
        Self { conn: Conn::new(), retry: None, warned: false, fails: 0 }
    }

    /// The connection made and greeted: what the greeting found.
    fn greet(&mut self) -> Greeting {
        if self.conn.is_open() {
            return Greeting::Served;
        }
        let Some(raw) = slots::slot_end(GAME_BUILDER_PADS_SLOT) else { return Greeting::NoSlot };
        self.conn.adopt(raw);
        let g = match self.conn.hello(true, 3000) {
            Some(caps) if caps & 1 << PADS != 0 => Greeting::Served,
            Some(_) => Greeting::NotServed,
            None => Greeting::NoAnswer,
        };
        if g != Greeting::Served {
            self.conn.close();
        }
        g
    }

    /// The connection made and greeted: whether the builder serves the pads on it.
    fn connect(&mut self) -> bool {
        self.greet() == Greeting::Served
    }

    /// Whether the connection waits before its next try.
    fn waiting(&self) -> bool {
        self.retry.is_some_and(|t| Instant::now() < t)
    }

    /// The connection lost or not made: closed, and tried again after [`backoff`].
    fn failed(&mut self) {
        self.conn.close();
        self.fails = self.fails.saturating_add(1);
        self.retry = Some(Instant::now() + backoff(self.fails));
    }

    /// The connection worked.
    fn worked(&mut self) {
        self.fails = 0;
        self.retry = None;
    }
}

impl Builder {
    /// One Switch 2 reader message to the builder (build_core::switch2 `Asker`), answered at once: a command (`OK`
    /// when taken: 0), or, `payload` empty, its answer (its bytes in `into`, their count). -2 no controller (or none
    /// asked), -3 the answer still worked out (or the last command), -1 refused, or the connection lost (then not
    /// made again for a second).
    fn switch2(&mut self, payload: &[u8], into: &mut [u8]) -> i32 {
        if self.waiting() {
            return -1;
        }
        if !self.connect() {
            self.failed();
            return -1;
        }
        let Some(to) = self.conn.payload_mut().get_mut(..payload.len()) else { return -1 };
        to.copy_from_slice(payload);
        #[cfg(windows)]
        let reply = self.conn.transact(SWITCH2, payload.len());
        #[cfg(not(windows))]
        let reply = self.conn.ask(SWITCH2, payload.len(), 3000);
        match reply {
            Some((r, d)) if r == GAME_BUILDER_OK => {
                let n = d.len().min(into.len());
                into[..n].copy_from_slice(&d[..n]);
                i32::try_from(n).unwrap_or(-1)
            }
            Some((r, _)) if r == GAME_BUILDER_E_BUSY => -3,
            Some((r, d)) if r == GAME_BUILDER_E_FAILED && matches!(d.first(), Some(1 | 3)) => -2,
            Some(_) => -1,
            None => {
                self.failed();
                -1
            }
        }
    }
}

/// A Switch 2 reader's command asked of the builder through `ask` (one message, its lock taken and let go each time,
/// so the pads' polls go on between): the command sent, then its answer asked every 2 ms until it comes, 4 s at most.
fn switch2_command(mut ask: impl FnMut(&[u8], &mut [u8]) -> i32, cmd: &[u8], into: &mut [u8]) -> i32 {
    let mut sent = ask(cmd, &mut []);
    let t = Instant::now();
    while sent == -3 && t.elapsed() < Duration::from_secs(4) {
        // (the last command's answer not yet taken: another reader's ask, or one given up on)
        std::thread::sleep(Duration::from_millis(2));
        let _ = ask(&[], &mut [0u8; 256]);
        sent = ask(cmd, &mut []);
    }
    if sent < 0 {
        return sent;
    }
    loop {
        let got = ask(&[], into);
        if got != -3 {
            return got;
        }
        if t.elapsed() >= Duration::from_secs(4) {
            return -1;
        }
        std::thread::sleep(Duration::from_millis(2));
    }
}

impl Exchange for Builder {
    fn out(&mut self, payload: &[u8], back: &mut [u8]) -> Option<(i32, usize)> {
        if self.waiting() {
            return None;
        }
        if !self.connect() {
            self.failed();
            return None;
        }
        self.conn.payload_mut().get_mut(..payload.len())?.copy_from_slice(payload);
        #[cfg(windows)]
        let reply = self.conn.transact(PAD_OUT, payload.len());
        #[cfg(not(windows))]
        let reply = self.conn.ask(PAD_OUT, payload.len(), 3000);
        let Some((r, d)) = reply else {
            // (made again after the backoff, as the poll's: the vibration's writers send many a second, and the
            // builder hands out a bounded number of new ends a run)
            self.failed();
            return None;
        };
        let n = d.len().min(back.len());
        back[..n].copy_from_slice(&d[..n]);
        Some((r, n))
    }

    fn exchange(&mut self, req: &Request, out: &mut Snapshot) -> bool {
        if self.waiting() {
            return false;
        }
        // (opening Bluetooth devices can take several 100 ms exchanges, and the builder's device scan as long: a new
        // device is not torn down before its first snapshot)
        let ok = self.connect() && {
            req.put(self.conn.payload_mut());
            // (Windows: one TransactNamedPipe, woken by the reply itself. The pipe's ends are not overlapped, so a wait
            // with a timeout could only poll, and polling in 2 ms sleeps added up to 2 ms of input latency to each
            // poll (15.6 ms without timeBeginPeriod). As for the game's files, a builder that stopped answering leaves
            // this thread, the input thread, waiting: the builder is the game's only way to its files and devices.)
            #[cfg(windows)]
            let reply = self.conn.transact(PADS, REQUEST_BYTES);
            #[cfg(not(windows))]
            let reply = self.conn.ask(PADS, REQUEST_BYTES, 5000);
            reply.is_some_and(|(r, d)| r == GAME_BUILDER_OK && out.read(d))
        };
        if !ok {
            self.failed();
            if !self.warned {
                host_sys::log::info("hid: the builder's controller request failed; retrying");
                self.warned = true;
            }
            return false;
        }
        if self.warned {
            host_sys::log::info("hid: the builder's controllers recovered");
            self.warned = false;
        }
        self.worked();
        true
    }
}

static PADS_CLIENT: Mutex<Client<Builder>> = Mutex::new(Client::new(Builder::new()));

fn client() -> MutexGuard<'static, Client<Builder>> {
    PADS_CLIENT.lock().unwrap_or_else(PoisonError::into_inner)
}

/// A handle's slot (a handle is its slot + 1).
fn slot_of(pad: *mut c_void) -> Option<usize> {
    (pad as usize).checked_sub(1).filter(|&s| s < PADS_MAX)
}

/// game/game.h `game_builder_pads_remote`: whether the pads are the builder's: its pads slot is there and the
/// builder does not say it serves none, confined or not (the builder gives every start it makes the slot,
/// build_core::sandbox_linux pads_slot, sandbox_windows pipes_unconfined). Then the game's own SDL opens no
/// controller, so none is read twice. A greeting that got no answer does not make them the game's: the connection is
/// made again with a new end, after [`backoff`] ([`Greeting::remote`]). Decided at the first ask and kept. Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pads_remote() -> c_int {
    static REMOTE: AtomicU8 = AtomicU8::new(0); // (0 not decided, 1 no, 2 yes)
    let mut s = REMOTE.load(Ordering::Acquire);
    if s == 0 {
        let mut c = client();
        let g = c.x.greet();
        if g == Greeting::NoAnswer {
            c.x.failed();
            host_sys::log::info("hid: the builder's controllers did not answer; retrying");
        }
        s = if g.remote() { 2 } else { 1 };
        REMOTE.store(s, Ordering::Release);
    }
    c_int::from(s == 2)
}

/// game/game.h `game_builder_switch2`: a command of the Switch 2 Pro Controller's NFC reader (host/nn_nfp.c), asked
/// of the builder, which holds the controller (build_core::switch2): the answer's length in `inp` (at most `cap`), -2
/// no controller (or the builder serves no pads), -1 refused or no answer. Any thread but the pads' poll: it waits
/// for the controller's answer, the pads' lock taken only for each message.
///
/// # Safety
/// `out` holds `n` bytes and `inp` has room for `cap` (either may be null when its count is 0).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_builder_switch2(out: *const u8, n: usize, inp: *mut u8, cap: usize) -> c_int {
    if out.is_null() || (inp.is_null() && cap > 0) || !(8..=64).contains(&n) {
        return -1;
    }
    if game_builder_pads_remote() == 0 {
        return -2;
    }
    // SAFETY: the caller's buffers, of the counts given.
    let (cmd, into) = unsafe {
        (
            core::slice::from_raw_parts(out, n),
            if cap == 0 { &mut [][..] } else { core::slice::from_raw_parts_mut(inp, cap) },
        )
    };
    switch2_command(|p, into| client().x.switch2(p, into), cmd, into)
}

/// game/game.h `game_builder_pads_update`: the poll. The poll thread alone, as every pad call below.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pads_update() {
    client().update();
}

/// game/game.h `game_builder_pads_list`: the pads' ids in `ids` and what `game_builder_pad_open` takes in `opens`, at
/// most `max`: how many.
///
/// # Safety
///
/// `ids` and `opens` each point at `max` writable values (or `max` is 0).
#[unsafe(no_mangle)]
#[allow(unsafe_code)]
pub unsafe extern "C" fn game_builder_pads_list(ids: *mut i32, opens: *mut c_int, max: c_int) -> c_int {
    let max = usize::try_from(max).unwrap_or(0);
    if max == 0 || ids.is_null() || opens.is_null() {
        return 0;
    }
    // SAFETY: the caller's contract.
    let (ids, opens) =
        unsafe { (core::slice::from_raw_parts_mut(ids, max), core::slice::from_raw_parts_mut(opens, max)) };
    client().list(ids, opens) as c_int
}

/// game/game.h `game_builder_pad_virtual`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_virtual(id: i32) -> c_int {
    c_int::from(client().is_virtual(id))
}

/// game/game.h `game_builder_pad_open`: a handle, NULL none.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_open(id: c_int) -> *mut c_void {
    client().open(id).map_or(core::ptr::null_mut(), |s| (s + 1) as *mut c_void)
}

/// game/game.h `game_builder_pad_close`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_close(pad: *mut c_void) {
    if let Some(s) = slot_of(pad) {
        client().close(s);
    }
}

/// game/game.h `game_builder_pad_connected`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_connected(pad: *mut c_void) -> c_int {
    c_int::from(slot_of(pad).is_some_and(|s| client().connected(s)))
}

/// game/game.h `game_builder_pad_axis`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_axis(pad: *mut c_void, axis: c_int) -> i16 {
    slot_of(pad).map_or(0, |s| client().axis(s, axis))
}

/// game/game.h `game_builder_pad_button`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_button(pad: *mut c_void, button: c_int) -> c_int {
    c_int::from(slot_of(pad).is_some_and(|s| client().button(s, button)))
}

/// game/game.h `game_builder_pad_has_sensor`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_has_sensor(pad: *mut c_void, ty: c_int) -> c_int {
    c_int::from(slot_of(pad).is_some_and(|s| client().has_sensor(s, ty)))
}

/// game/game.h `game_builder_pad_sensor_enable`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_sensor_enable(pad: *mut c_void, ty: c_int, on: c_int) -> c_int {
    c_int::from(slot_of(pad).is_some_and(|s| client().sensor_enable(s, ty, on != 0)))
}

/// game/game.h `game_builder_pad_sensor`: `n` (at most 3) values into `data`.
///
/// # Safety
///
/// `data` points at `n` writable floats (or is null).
#[unsafe(no_mangle)]
#[allow(unsafe_code)]
pub unsafe extern "C" fn game_builder_pad_sensor(pad: *mut c_void, ty: c_int, data: *mut f32, n: c_int) -> c_int {
    let (Some(s), Ok(n)) = (slot_of(pad), usize::try_from(n)) else { return 0 };
    if data.is_null() || n > 3 {
        return 0;
    }
    let mut v = [0f32; 3];
    let ok = client().sensor(s, ty, &mut v[..n]);
    if ok {
        // SAFETY: the caller's contract: n writable floats.
        unsafe { core::ptr::copy_nonoverlapping(v.as_ptr(), data, n) };
    }
    c_int::from(ok)
}

/// game/game.h `game_builder_pad_rumble`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_rumble(pad: *mut c_void, low: u16, high: u16, ms: u32) {
    if let Some(s) = slot_of(pad) {
        client().rumble(s, low, high, ms);
    }
}

/// One output to the pad behind `pad`: its result and the reply's data in `back` (`None` with no answer).
fn pad_out(pad: *mut c_void, op: u32, args: [u32; 3], data: &[u8], back: &mut [u8]) -> Option<(i32, usize)> {
    client().out(slot_of(pad)?, op, args, data, back)
}

/// `size` bytes at `data` (an empty slice for a null or a size past [`OUT_DATA_MAX`]: refused there).
///
/// # Safety
/// `data` holds `size` bytes, or is null.
unsafe fn bytes<'a>(data: *const c_void, size: c_int) -> Option<&'a [u8]> {
    let n = usize::try_from(size).ok().filter(|&n| n > 0 && n <= OUT_DATA_MAX)?;
    if data.is_null() {
        return None;
    }
    // SAFETY: the caller's contract.
    Some(unsafe { core::slice::from_raw_parts(data.cast::<u8>(), n) })
}

/// game/game.h `game_builder_pad_effect`: SDL's effect call on the builder's side (a Switch pad's HD rumble packet, a
/// DualSense's effects block): 1 when its driver took it, 0 when refused (or not that kind of pad), or no answer.
///
/// # Safety
/// `data` holds `size` bytes, or is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_builder_pad_effect(pad: *mut c_void, data: *const c_void, size: c_int) -> c_int {
    // SAFETY: the caller's contract.
    let Some(d) = (unsafe { bytes(data, size) }) else { return 0 };
    c_int::from(pad_out(pad, op::EFFECT, [0; 3], d, &mut []).is_some_and(|(r, _)| r == GAME_BUILDER_OK))
}

/// game/game.h `game_builder_pad_rumble_triggers`: an Xbox One or Series pad's trigger motors for `ms` (at most
/// 1000): 1 when sent.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_rumble_triggers(pad: *mut c_void, left: u16, right: u16, ms: u32) -> c_int {
    let args = [u32::from(left), u32::from(right), ms.min(1000)];
    c_int::from(pad_out(pad, op::TRIGGERS, args, &[], &mut []).is_some_and(|(r, _)| r == GAME_BUILDER_OK))
}

/// game/game.h `game_builder_pad_hid_write`: one output report to the pad's HID device, written by the builder off
/// its connection's thread: `size` when queued and the pad's writes before it went through, -1 when one of them
/// failed (a failure is heard of one write late), the queue was full, or the report is not one the pad takes.
/// 0 for a Switch pad's rumble (0x10) not taken because its last write is under way.
///
/// # Safety
/// `data` holds `size` bytes, or is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_builder_pad_hid_write(pad: *mut c_void, data: *const c_void, size: c_int) -> c_int {
    // SAFETY: the caller's contract.
    let Some(d) = (unsafe { bytes(data, size) }) else { return -1 };
    let mut back = [0u8; 4];
    match pad_out(pad, op::HID_WRITE, [0; 3], d, &mut back) {
        Some((r, 4)) if r == GAME_BUILDER_OK && u32::from_le_bytes(back) == 0 => size,
        // (a Switch pad's rumble while its last write is under way: nothing queued, nothing failed)
        Some((r, _)) if r == GAME_BUILDER_E_BUSY && d.first() == Some(&0x10) => 0,
        _ => -1,
    }
}

/// game/game.h `game_builder_pad_hid_close`: the builder's HID handle to the pad closed, after the writes before.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_hid_close(pad: *mut c_void) {
    let _ = pad_out(pad, op::HID_CLOSE, [0; 3], &[], &mut []);
}

/// game/game.h `game_builder_pad_deck_haptics`: the game's vibration on a Steam Deck's own trackpad actuators, for the
/// pad that is its built-in controls (or Steam Input's stand-in for them): `values` each side's
/// `{amp_low, freq_low, amp_high, freq_high}` (left, then right), `percent` the Vibration strength (0 to 200). 1 when
/// the builder found the Deck's controls to play it, 0 when not (yet), -1 refused or no answer.
///
/// # Safety
/// `values` points at eight floats, or is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_builder_pad_deck_haptics(pad: *mut c_void, values: *const f32, percent: c_int) -> c_int {
    if values.is_null() {
        return -1;
    }
    // SAFETY: the caller's contract: eight floats.
    let v = unsafe { core::slice::from_raw_parts(values, 8) };
    let mut data = [0u8; 32];
    for (k, x) in v.iter().enumerate() {
        data[k * 4..k * 4 + 4].copy_from_slice(&x.to_le_bytes());
    }
    let percent = u32::try_from(percent.clamp(0, 200)).unwrap_or(0);
    let mut back = [0u8; 4];
    match pad_out(pad, op::DECK_HAPTICS, [percent, 0, 0], &data, &mut back) {
        Some((r, 4)) if r == GAME_BUILDER_OK => c_int::from(u32::from_le_bytes(back) == 1),
        _ => -1,
    }
}

/// game/game.h `game_builder_pad_headphones`: a DualSense's headphone jack, read by the builder: 1 in, 0 out, -1 not
/// known.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_headphones(pad: *mut c_void) -> c_int {
    let mut back = [0u8; 4];
    match pad_out(pad, op::HEADPHONES, [0; 3], &[], &mut back) {
        Some((r, 4)) if r == GAME_BUILDER_OK => i32::from_le_bytes(back).clamp(-1, 1),
        _ => -1,
    }
}

/// game/game.h `game_builder_pad_container`: a DualSense's device container (Windows), to find its sound card: 1 with
/// its 16 bytes in `out`, else 0.
///
/// # Safety
/// `out` has room for 16 bytes, or is null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_builder_pad_container(pad: *mut c_void, out: *mut u8) -> c_int {
    if out.is_null() {
        return 0;
    }
    let mut back = [0u8; 16];
    match pad_out(pad, op::CONTAINER, [0; 3], &[], &mut back) {
        Some((r, 16)) if r == GAME_BUILDER_OK => {
            // SAFETY: the caller's contract: room for 16 bytes.
            unsafe { core::ptr::copy_nonoverlapping(back.as_ptr(), out, 16) };
            1
        }
        _ => 0,
    }
}

/// One field of the pad behind a handle (`f` of [`Pad::NONE`] for none).
fn field<T>(pad: *mut c_void, f: impl FnOnce(&Pad) -> T) -> T {
    match slot_of(pad) {
        Some(s) => f(&client().handles[s]),
        None => f(&Pad::NONE),
    }
}

/// game/game.h `game_builder_pad_name`: its name, NUL-ended, valid while the pad is open (the next poll may change
/// it).
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_name(pad: *mut c_void) -> *const c_char {
    static NONE: [u8; 1] = [0];
    match slot_of(pad) {
        // (the client is a static: the name's bytes stay where they are)
        Some(s) => client().handles[s].name.as_ptr().cast(),
        None => NONE.as_ptr().cast(),
    }
}

/// game/game.h `game_builder_pad_id`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_id(pad: *mut c_void) -> i32 {
    field(pad, |p| p.id as i32)
}

/// game/game.h `game_builder_pad_type`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_type(pad: *mut c_void) -> c_int {
    field(pad, |p| p.ty as c_int)
}

/// game/game.h `game_builder_pad_vendor`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_vendor(pad: *mut c_void) -> u16 {
    field(pad, |p| p.vendor as u16)
}

/// game/game.h `game_builder_pad_product`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_product(pad: *mut c_void) -> u16 {
    field(pad, |p| p.product as u16)
}

/// game/game.h `game_builder_pad_steam_handle`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_steam_handle(pad: *mut c_void) -> u64 {
    field(pad, |p| p.steam)
}

/// game/game.h `game_builder_pad_wireless`.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_wireless(pad: *mut c_void) -> c_int {
    field(pad, |p| p.wireless)
}

/// game/game.h `game_builder_pad_battery`: the percent while the pad runs on its battery, else -1.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_battery(pad: *mut c_void) -> c_int {
    field(pad, |p| p.battery as c_int - 1)
}

/// game/game.h `game_builder_pad_touch`: the first finger across the touchpad, 0 to 1000, or -1.
#[unsafe(no_mangle)]
pub extern "C" fn game_builder_pad_touch(pad: *mut c_void) -> c_int {
    field(pad, |p| p.touch as c_int - 1)
}

/// game/game.h `game_builder_hid_imu`: a controller's own sensors wanted of the builder from the next poll on, read
/// from its HID device (`families`: bit 0 the Steam Deck's built-in controls, 1 the Steam Controller, 2 the
/// DualSense, 0 none, which stops the builder's reader: a Deck's setting put back, a Steam Controller's sensors left
/// as they are; `options` bit 0: a Steam Controller's sensors may be turned on; `prefer`: the Steam
/// Input stand-in pad used last, `vendor << 16 | product`, or 0), and the last poll's reading into `accel` and `gyro`
/// (SDL's frame and units: m/s², rad/s), its `family`, `serial` (another each time the device read changes),
/// `input_age_ms` (since its own buttons or sticks last changed, `UINT32_MAX` never), `device` (the device's id, the
/// same while it stays plugged in, never 0) and `pad` (the id of the pad SDL opened on the same node, as
/// `game_builder_pad_id` gives it: the same controller; 0 none): 1, or 0 with none. The poll thread.
///
/// # Safety
///
/// `accel` and `gyro` are each null or point at three writable floats; `family`, `serial`, `input_age_ms`, `device` and
/// `pad` each null or point at one writable `uint32_t`.
#[unsafe(no_mangle)]
#[allow(unsafe_code, clippy::too_many_arguments)]
pub unsafe extern "C" fn game_builder_hid_imu(
    families: u32,
    options: u32,
    prefer: u32,
    accel: *mut f32,
    gyro: *mut f32,
    family: *mut u32,
    serial: *mut u32,
    input_age_ms: *mut u32,
    device: *mut u32,
    pad: *mut u32,
) -> c_int {
    let Some(m) = client().hid_imu(MotionWant { families, options, prefer }) else { return 0 };
    // SAFETY: the caller's contract: three writable floats each, one writable uint32_t each, or null.
    unsafe {
        if !accel.is_null() {
            core::ptr::copy_nonoverlapping(m.m.as_ptr(), accel, 3);
        }
        if !gyro.is_null() {
            core::ptr::copy_nonoverlapping(m.m[3..].as_ptr(), gyro, 3);
        }
        for (out, v) in
            [(family, m.family), (serial, m.serial), (input_age_ms, m.input_age_ms), (device, m.device), (pad, m.pad)]
        {
            if !out.is_null() {
                out.write(v);
            }
        }
    }
    1
}

#[cfg(test)]
mod tests {
    use super::*;

    /// `parts`' hex digits as bytes (the wire's pinned bytes, written in rows).
    fn unhex(parts: &[&str]) -> Vec<u8> {
        let s: String = parts.concat();
        (0..s.len()).step_by(2).map(|i| u8::from_str_radix(&s[i..i + 2], 16).unwrap()).collect()
    }

    /// A request's bytes, as the builder's side (build_core::pads) pins them too.
    const REQUEST_WIRE: &[&str] = &[
        "040000000300000001000000e8030000d00700003200000000000000090000000c000000000000000000000000000000",
        "030000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000",
        "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000",
        "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000",
        "0000000007000000010000000512de28",
    ];

    /// A snapshot of one pad and no motion, as the builder's side pins it too.
    const SNAPSHOT_WIRE: &[&str] = &[
        "01000000010000000500000001000000feffffff03000000fcffffff05000000faffffff060000004c050000e60c0000",
        "010000000200000001000000030000000100000003000000000000000000003f000080bf000000400000803e00000000",
        "000000bf4475616c53656e73650000000000000000000000000000000000000000000000000000000000000000000000",
        "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000",
        "000000000000000000000000000000000000000000000000000000000000000000000000330000000000000000000000",
        "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000",
    ];

    /// The bytes of a request and of a snapshot, pinned: both sides of the wire hold the same.
    #[test]
    fn the_wire_s_bytes_are_pinned() {
        let mut r = Request::default();
        r.pads[0] = Command { id: 3, flags: 1, low: 1000, high: 2000, ms: 50, enabled: 0 };
        r.pads[1] = Command { id: 9, flags: 12, low: 0, high: 0, ms: 0, enabled: 3 };
        r.motion = MotionWant { families: 7, options: 1, prefer: 0x28de_1205 };
        let mut out = [0u8; REQUEST_BYTES];
        r.put(&mut out);
        assert_eq!(out.to_vec(), unhex(REQUEST_WIRE));
        let mut s = Snapshot::EMPTY;
        assert!(s.read(&unhex(SNAPSHOT_WIRE)));
        let p = &s.pads[0];
        assert_eq!((s.count, s.motion, p.id, p.buttons, p.axes), (1, None, 1, 5, [1, -2, 3, -4, 5, -6]));
        assert_eq!((p.ty, p.vendor, p.product, p.wireless, p.steam), (6, 0x54c, 0xce6, 1, 0x1_0000_0002));
        assert_eq!((p.sensors, p.valid, p.enabled, p.virtual_pad), (3, 1, 3, false));
        assert_eq!((p.motion, p.battery, p.touch), ([0.5, -1.0, 2.0, 0.25, 0.0, -0.5], 51, 0));
        assert!(p.name.starts_with(b"DualSense\0"));
    }

    /// The builder's side, scripted: the pads it shows, whether it answers and takes sensor commands, the motor
    /// commands it saw and the last request.
    #[derive(Default)]
    struct Script {
        shown: Option<Snapshot>,
        down: bool,
        enable_fails: bool,
        motors: usize,
        asked: Request,
        /// The outputs sent, and the result and data to answer them with.
        outs: Vec<Vec<u8>>,
        answer: (i32, Vec<u8>),
    }

    impl Exchange for Script {
        fn out(&mut self, payload: &[u8], back: &mut [u8]) -> Option<(i32, usize)> {
            self.outs.push(payload.to_vec());
            if self.down {
                return None;
            }
            let n = self.answer.1.len().min(back.len());
            back[..n].copy_from_slice(&self.answer.1[..n]);
            Some((self.answer.0, n))
        }
        fn exchange(&mut self, req: &Request, out: &mut Snapshot) -> bool {
            self.asked = *req;
            if self.down {
                return false;
            }
            let shown = self.shown.get_or_insert(Snapshot::EMPTY);
            for c in &req.pads {
                assert!(c.flags & !13 == 0 && c.enabled <= 3 && c.ms <= 1000, "a request the builder takes");
                if c.flags & 1 != 0 {
                    assert_eq!((c.low, c.high), (123, 456));
                    self.motors += 1;
                }
                for p in shown.pads[..shown.count as usize].iter_mut().filter(|p| p.id == c.id) {
                    for bit in [1u32, 2] {
                        if c.flags & bit << 2 != 0 && !self.enable_fails {
                            p.enabled = (p.enabled & !bit) | (c.enabled & bit);
                        }
                    }
                    p.valid = p.enabled;
                }
            }
            *out = *shown;
            true
        }
    }

    fn named(s: &str) -> [u8; NAME_BYTES] {
        let mut n = [0u8; NAME_BYTES];
        n[..s.len()].copy_from_slice(s.as_bytes());
        n
    }

    fn pads_of(n: usize) -> Snapshot {
        let mut s = Snapshot::EMPTY;
        s.count = n as u32;
        for (i, p) in s.pads[..n].iter_mut().enumerate() {
            p.id = i as u32 + 1;
            p.buttons = u32::from(i == 0);
            p.axes[0] = if i == 0 { 24000 } else { -16000 };
            p.virtual_pad = i == 1;
            p.sensors = if i == 0 { 3 } else { 0 };
            p.motion = [1.0, 2.0, 3.0, 4.0, 5.0, 6.0];
            p.name = named(if i == 0 { "first pad" } else { "second pad" });
        }
        s
    }

    /// A snapshot's wire bytes, as build_core::pads writes them.
    fn wire(s: &Snapshot) -> Vec<u8> {
        let mut b = s.count.to_le_bytes().to_vec();
        for p in &s.pads[..s.count as usize] {
            for v in [p.id, p.buttons] {
                b.extend_from_slice(&v.to_le_bytes());
            }
            for a in p.axes {
                b.extend_from_slice(&a.to_le_bytes());
            }
            for v in [p.ty, p.vendor, p.product, p.wireless as u32, p.steam as u32, (p.steam >> 32) as u32] {
                b.extend_from_slice(&v.to_le_bytes());
            }
            for v in [p.sensors, p.valid, p.enabled, u32::from(p.virtual_pad)] {
                b.extend_from_slice(&v.to_le_bytes());
            }
            for m in p.motion {
                b.extend_from_slice(&m.to_le_bytes());
            }
            b.extend_from_slice(&p.name);
            for v in [p.battery, p.touch] {
                b.extend_from_slice(&v.to_le_bytes());
            }
        }
        let head = s.motion.map_or([0; 6], |m| [1, m.family, m.serial, m.input_age_ms, m.device, m.pad]);
        for v in head {
            b.extend_from_slice(&v.to_le_bytes());
        }
        for v in s.motion.map_or([0.0; 6], |m| m.m) {
            b.extend_from_slice(&v.to_le_bytes());
        }
        b
    }

    #[test]
    fn a_snapshot_reads_back_and_one_that_breaks_the_rules_does_not() {
        let mut s = pads_of(2);
        s.pads[0].steam = 0x1234_5678_9abc;
        s.pads[1].wireless = -1;
        (s.pads[0].battery, s.pads[0].touch) = (21, 1001);
        let mut got = Snapshot::EMPTY;
        assert!(got.read(&wire(&s)) && got == s, "both pads, every field");
        assert_eq!(wire(&pads_of(1)).len(), 4 + STATE_BYTES + MOTION_BYTES);
        let mut hid = pads_of(0);
        hid.motion = Some(MOTION);
        let mut fresh = Snapshot::EMPTY;
        assert!(fresh.read(&wire(&hid)) && fresh == hid, "a controller's own sensors");
        let mut w = wire(&hid);
        w[4] = 2;
        assert!(!got.read(&w), "the motion's word past 1");
        let mut w = wire(&hid);
        w[8] = 3;
        assert!(!got.read(&w), "a family past the DualSense");
        let mut w = wire(&hid);
        w[28..32].copy_from_slice(&f32::NAN.to_le_bytes());
        assert!(!got.read(&w), "values not finite");
        let mut w = wire(&hid);
        w[24] = 1;
        assert!(!got.read(&w), "a pad that is not among the pads");
        let mut on_pad = pads_of(2);
        on_pad.motion = Some(Motion { pad: on_pad.pads[1].id, ..MOTION });
        let mut two = Snapshot::EMPTY;
        assert!(two.read(&wire(&on_pad)) && two == on_pad, "the pad SDL opened on its node");
        let mut none = wire(&pads_of(0));
        none[24] = 1;
        assert!(!got.read(&none), "a pad with no reading");
        let mut w = wire(&hid);
        w[20..24].fill(0);
        assert!(!got.read(&w), "a reading of device 0");
        let mut none = wire(&pads_of(0));
        none[20] = 1;
        assert!(!got.read(&none), "a device with no reading");
        let mut w = wire(&hid);
        w[4] = 0;
        assert!(!got.read(&w), "values with no reading");
        let mut none = wire(&pads_of(0));
        none[16] = 1;
        assert!(!got.read(&none), "an input age with no reading");
        let mut never = hid;
        never.motion = Some(Motion { input_age_ms: u32::MAX, ..MOTION });
        assert!(fresh.read(&wire(&never)) && fresh == never, "input never moved");
        let one = wire(&pads_of(1));
        let mut longer = one.clone();
        longer.push(0);
        assert!(!got.read(&longer), "a byte past the pads");
        assert!(!got.read(&one[..one.len() - 1]) && !got.read(&one[..3]), "short");
        let bad = |f: &dyn Fn(&mut Pad)| {
            let mut s = pads_of(1);
            f(&mut s.pads[0]);
            !{
                let mut e = Snapshot::EMPTY;
                e.read(&wire(&s))
            }
        };
        assert!(bad(&|p| p.name = [b'x'; NAME_BYTES]), "a name with no NUL");
        assert!(bad(&|p| p.id = 0), "id 0");
        assert!(bad(&|p| p.buttons = 1 << 26), "a button past the 26th");
        assert!(bad(&|p| p.axes[5] = 32768), "an axis past SDL's range");
        assert!(bad(&|p| p.motion[2] = f32::NAN), "motion not finite");
        assert!(bad(&|p| p.battery = 102), "a battery past full");
        assert!(bad(&|p| p.touch = 1002), "a finger past the edge");
        assert!(bad(&|p| (p.sensors, p.enabled) = (1, 2)), "a sensor on that it has not");
        assert!(bad(&|p| (p.enabled, p.valid) = (1, 3)), "data of a sensor off");
        let mut twice = pads_of(2);
        twice.pads[1].id = 1;
        assert!(!got.read(&wire(&twice)), "an id twice");
        let mut nine = wire(&pads_of(8));
        nine[0] = 9;
        assert!(!got.read(&nine), "past eight");
        let mut virt = wire(&pads_of(1));
        virt[4 + 68] = 2;
        assert!(!got.read(&virt), "virtual not 0 or 1");
    }

    const MOTION: Motion = Motion {
        family: 1,
        serial: 9,
        input_age_ms: 250,
        device: 0xdead_beef,
        pad: 0,
        m: [1.0, 2.0, 3.0, 4.0, 5.0, 6.0],
    };

    #[test]
    fn a_request_is_208_bytes_in_order() {
        let motion = MotionWant { families: 7, options: 1, prefer: 0x28de_1302 };
        let mut r = Request { motion, ..Request::default() };
        r.pads[7] = Command { id: 9, flags: 1, low: 2, high: 3, ms: 4, enabled: 5 };
        let mut b = [0u8; REQUEST_BYTES];
        r.put(&mut b);
        assert_eq!(&b[..4], &[4, 0, 0, 0]);
        assert_eq!(&b[4 + 7 * 24..196], &[9, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0, 5, 0, 0, 0]);
        assert_eq!(&b[196..], &[7, 0, 0, 0, 1, 0, 0, 0, 0x02, 0x13, 0xde, 0x28], "the families, options, stand-in");
    }

    /// A controller's own sensors: asked for each poll while wanted, the bits the builder doesn't know dropped (it would
    /// refuse the request whole), the reading the last snapshot's; none wanted, the next request says so and nothing
    /// is handed out.
    #[test]
    fn the_hid_motion_is_asked_for_and_read() {
        let mut shown = pads_of(0);
        shown.motion = Some(MOTION);
        let mut c = Client::new(Script { shown: Some(shown), ..Script::default() });
        c.update();
        assert_eq!(c.x.asked.motion, MotionWant::default(), "not asked before it is wanted");
        let want = MotionWant { families: 0xff, options: 0xff, prefer: 0x054c_0ce6 };
        assert_eq!(c.hid_imu(want), Some(MOTION));
        c.update();
        assert_eq!(c.x.asked.motion, MotionWant { families: 7, options: 1, prefer: 0x054c_0ce6 }, "asked while wanted");
        assert_eq!(c.hid_imu(MotionWant { prefer: 0x054c_0ce6, ..MotionWant::default() }), None);
        c.update();
        assert_eq!(c.x.asked.motion.families, 0, "and the reader let go");
        c.x.down = true;
        c.update();
        assert_eq!(c.hid_imu(want), None, "a lost connection: no reading");
    }

    #[test]
    fn the_clients_pads_input_motors_sensors_a_lost_connection_and_hotplug() {
        let mut c = Client::new(Script { shown: Some(pads_of(2)), ..Script::default() });
        c.update();
        let (mut ids, mut opens) = ([0i32; 8], [0 as c_int; 8]);
        assert_eq!(c.list(&mut ids, &mut opens), 2);
        assert!(ids[0] != 0 && ids[0] != ids[1]);
        assert!(!c.is_virtual(ids[0]) && c.is_virtual(ids[1]));
        let (a, b) = (c.open(opens[0]).unwrap(), c.open(opens[1]).unwrap());
        assert_ne!(a, b);
        assert_eq!(&c.pad(a).unwrap().name[..10], b"first pad\0");
        assert_eq!((c.axis(a, 0), c.axis(b, 0)), (24000, -16000));
        assert!(c.button(a, 0) && !c.button(b, 0));
        assert!(!c.button(a, 32) && c.axis(a, -1) == 0 && c.axis(a, 6) == 0);
        c.rumble(a, 123, 456, 9000);
        c.update();
        assert_eq!(c.x.motors, 1);
        assert_eq!(c.x.asked.pads[0].ms, 1000, "capped");
        c.update();
        assert_eq!(c.x.motors, 1, "commands consumed once");
        assert!(!c.has_sensor(b, 1) && !c.sensor_enable(b, 1, true));
        c.x.enable_fails = true;
        assert!(!c.sensor_enable(a, 1, true));
        // (motion_poll rolls both sensors back when enabling either fails)
        assert!(c.sensor_enable(a, 1, false) && c.sensor_enable(a, 2, false));
        c.x.enable_fails = false;
        assert!(c.sensor_enable(a, 1, true) && c.sensor_enable(a, 2, true));
        let mut data = [0f32; 3];
        assert!(c.sensor(a, 2, &mut data) && data == [4.0, 5.0, 6.0]);
        assert!(!c.sensor(a, 1, &mut [0f32; 4]));
        assert!(c.sensor_enable(a, 1, false) && !c.sensor(a, 1, &mut data));
        // a lost connection while a button and the stick are held: neutral input, the pads gone
        c.x.down = true;
        c.update();
        assert!(!c.connected(a) && !c.button(a, 0) && c.axis(a, 0) == 0 && c.axis(b, 0) == 0);
        c.x.down = false;
        c.x.shown = Some(pads_of(2));
        c.update();
        assert!(!c.connected(a) && c.axis(a, 0) == 0);
        c.close(a);
        c.close(b);
        let a = c.open(ids[0]).unwrap();
        assert!(c.axis(a, 0) == 24000 && c.pad(a).unwrap().enabled == 0);
        // a pad unplugged: gone at the next snapshot, and a closed pad's command dropped
        let mut one = pads_of(1);
        one.pads[0].id = 2;
        c.x.shown = Some(one);
        c.update();
        assert!(!c.connected(a) && !c.button(a, 0));
        c.rumble(a, 123, 456, 10);
        c.close(a);
        c.update();
        assert!(c.x.asked.pads.iter().all(|p| p.flags == 0));
    }

    /// A pad's output: its pad's id, op, arguments and bytes in build_core::pads' form, sent at once; the answer's
    /// data back; no pad, too much data or no answer, none.
    #[test]
    fn a_pad_output_is_sent_in_the_builder_s_form() {
        let mut c = Client::new(Script { shown: Some(pads_of(2)), answer: (0, vec![1, 0, 0, 0]), ..Script::default() });
        c.update();
        let b = c.open(2).unwrap();
        let mut back = [0u8; 16];
        assert_eq!(c.out(b, op::TRIGGERS, [1000, 2000, 200], &[], &mut back), Some((0, 4)));
        assert_eq!(back[..4], [1, 0, 0, 0]);
        let sent = &c.x.outs[0];
        let u = |i: usize| u32::from_le_bytes(sent[i..i + 4].try_into().unwrap());
        assert_eq!((sent.len(), u(0), u(4), u(8)), (OUT_HEADER, OUT_VERSION, 2, op::TRIGGERS));
        assert_eq!((u(12), u(16), u(20)), (1000, 2000, 200));
        let report = [0x36u8; OUT_DATA_MAX];
        assert!(c.out(b, op::HID_WRITE, [0; 3], &report, &mut back).is_some());
        assert_eq!(c.x.outs[1][OUT_HEADER..], report);
        assert_eq!(c.out(b, op::HID_WRITE, [0; 3], &[0; OUT_DATA_MAX + 1], &mut back), None, "too much");
        assert_eq!(c.out(7, op::HEADPHONES, [0; 3], &[], &mut back), None, "no pad there");
        assert_eq!(c.x.outs.len(), 2, "neither sent");
        c.x.down = true;
        assert_eq!(c.out(b, op::HEADPHONES, [0; 3], &[], &mut back), None, "no answer");
    }

    /// Q8: a greeting that got no answer does not hand the pads to the game's own SDL, and the connection is tried
    /// again later and later, not once a second for the whole run nor never.
    #[test]
    fn a_greeting_without_an_answer_keeps_the_pads_the_builder_s_and_backs_off() {
        assert!(Greeting::Served.remote() && Greeting::NoAnswer.remote());
        assert!(!Greeting::NotServed.remote() && !Greeting::NoSlot.remote());
        let waits: Vec<u64> = (1..=8).map(|n| backoff(n).as_secs()).collect();
        assert_eq!(waits, [1, 2, 4, 8, 16, 30, 30, 30]);
        let mut x = Builder::new();
        x.failed();
        x.failed();
        assert!(x.waiting() && x.retry.unwrap() > Instant::now() + Duration::from_millis(1500), "two seconds");
        x.worked();
        assert!(!x.waiting() && x.fails == 0);
    }

    #[test]
    #[allow(clippy::manual_dangling_ptr)]
    fn a_handle_is_its_slot_and_a_bad_one_is_none() {
        assert_eq!(slot_of(core::ptr::null_mut()), None);
        assert_eq!(slot_of(1 as *mut c_void), Some(0));
        assert_eq!(slot_of(8 as *mut c_void), Some(7));
        assert_eq!(slot_of(9 as *mut c_void), None);
    }

    /// The real connection against a scripted builder (Linux's socket pair): a snapshot past its size drops it.
    #[cfg(unix)]
    #[test]
    fn the_connection_takes_a_whole_snapshot_and_drops_on_one_too_long() {
        let (conn, b) = super::super::slots::tests::pair();
        let mut x = Builder { conn, retry: None, warned: false, fails: 0 };
        let full = pads_of(8);
        let server = std::thread::spawn(move || {
            let mut buf = vec![0u8; super::super::frame::RECV_CAP];
            for extra in [0usize, 1] {
                let n = b.recv(&mut buf).unwrap();
                let f = super::super::frame::parse(&buf[..n], false, false).unwrap();
                assert_eq!((f.ty, f.payload.len()), (PADS, REQUEST_BYTES));
                let mut data = wire(&full);
                data.resize(data.len() + extra, 0);
                b.send(&super::super::slots::tests::reply(PADS, 0, &data)).unwrap();
            }
        });
        let mut got = Snapshot::EMPTY;
        assert!(x.exchange(&Request::default(), &mut got));
        assert_eq!((got.count, got.pads[7].id), (8, 8));
        assert!(!x.exchange(&Request::default(), &mut got));
        assert!(!x.conn.is_open() && x.retry.is_some(), "dropped, and not made again for a second");
        server.join().unwrap();
    }

    /// The Switch 2 reader's command asked of a scripted builder: its answer, "no controller", a refusal.
    #[cfg(unix)]
    #[test]
    fn the_switch_2_reader_s_command_is_asked_of_the_builder() {
        use super::super::slots::SWITCH2;
        // (the connection already greeted: an open one is taken as it is)
        let (conn, b) = super::super::slots::tests::pair();
        let mut x = Builder { conn, retry: None, warned: false, fails: 0 };
        let cmd = [0x01u8, 0x91, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00];
        let server = std::thread::spawn(move || {
            let mut buf = vec![0u8; super::super::frame::RECV_CAP];
            let mut next = |b: &std::os::unix::net::UnixDatagram| {
                let n = b.recv(&mut buf).unwrap();
                let f = super::super::frame::parse(&buf[..n], false, false).unwrap();
                (f.ty, f.payload.to_vec())
            };
            // (the command taken, its answer worked out once, then given; again, no controller; then a refusal)
            let script: [(bool, i32, Vec<u8>); 6] = [
                (true, 0, vec![]),
                (false, 4, vec![]),
                (false, 0, vec![0x01, 0x91, 0x01, 0x05, 9]),
                (true, 0, vec![]),
                (false, 5, vec![1]),
                (true, 2, vec![]),
            ];
            for (i, (command, r, data)) in script.into_iter().enumerate() {
                let (ty, p) = next(&b);
                let want: &[u8] = if command { &cmd } else { &[] };
                assert_eq!((ty, p.as_slice()), (SWITCH2, want), "message {i}");
                b.send(&super::super::slots::tests::reply(SWITCH2, r, &data)).unwrap();
            }
        });
        let mut into = [0u8; 64];
        let messages = std::cell::Cell::new(0);
        let mut ask = |p: &[u8], into: &mut [u8]| {
            messages.set(messages.get() + 1);
            x.switch2(p, into)
        };
        assert_eq!(switch2_command(&mut ask, &cmd, &mut into), 5);
        assert_eq!(&into[..5], &[0x01, 0x91, 0x01, 0x05, 9]);
        assert_eq!(messages.get(), 3, "one message a lock: the pads' polls go on between");
        assert_eq!(switch2_command(&mut ask, &cmd, &mut into), -2, "no controller");
        assert_eq!(switch2_command(&mut ask, &cmd, &mut into), -1, "refused");
        server.join().unwrap();
    }
    #[test]
    fn no_pads_slot_no_switch_2_reconnect_storm() {
        let mut x = Builder::new();
        let cmd = [0x01u8, 0x91, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00];
        assert_eq!(x.switch2(&cmd, &mut []), -1);
        assert!(x.retry.is_some_and(|t| t > Instant::now()), "not made again for a second");
    }
}
