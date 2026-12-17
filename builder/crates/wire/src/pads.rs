//! The pads' connection's records (build_core::pads serves them, the game's builder_link::pads asks): a poll's
//! request, a pad's state on the wire, a pad output's header. Little-endian throughout.
//!
//! A request is [`REQUEST_BYTES`]: `u32` [`VERSION`], [`PADS_MAX`] commands of six `u32` (the pad's wire id, its
//! flags, the low and high motors, the ms, the sensors wanted on), then the motion read from a controller's HID device
//! (build_core::hid_imu): `u32` the families wanted (bit 0 the Deck, 1 the Steam Controller, 2 the DualSense; 0 none,
//! the reader stopped), `u32` options (bit 0: a Steam Controller's sensors may be turned on), `u32` the Steam Input
//! stand-in pad used last (`vendor << 16 | product`, 0 none).

/// The most pads a snapshot holds, and a request's commands.
pub const PADS_MAX: usize = 8;
/// A pad's state on the wire.
pub const STATE_BYTES: usize = 232;
/// A request on the wire.
pub const REQUEST_BYTES: usize = 208;
/// The request's version.
pub const VERSION: u32 = 4;
/// The snapshot's trailer: `u32` 1 when a controller's own sensors were read this poll, its family, the reader's
/// serial, the ms since its own buttons or sticks last changed (`u32::MAX` never), the device's id (the same while it
/// stays plugged in, never 0), the wire id of the pad SDL opened on the same node (the same controller, SDL reading it
/// too; 0 none), then six `f32` (accelerometer, gyroscope); all 0 when none was read.
pub const MOTION_BYTES: usize = 48;
/// The families the builder's HID reader reads ([`MotionWant::families`]).
pub const FAMILIES_ALL: u32 = 7;
/// [`MotionWant::options`]: a Steam Controller whose reports carry no motion may have its sensors turned on
/// (`HOS_STEAM_CONTROLLER_IMU_ON`).
pub const OPTION_TRITON_ON: u32 = 1;
/// The options the reader takes ([`MotionWant::options`]).
pub const OPTIONS_ALL: u32 = OPTION_TRITON_ON;
/// A pad's name's bytes in its state, its NUL included.
pub const NAME_BYTES: usize = 128;
/// A pad output's header: `u32` [`OUT_VERSION`], the pad's wire id, the op ([`op`]), three arguments; its data
/// follows, at most [`OUT_DATA_MAX`] bytes.
pub const OUT_HEADER: usize = 24;
/// The pad output's version.
pub const OUT_VERSION: u32 = 1;
/// The most bytes of an output's data: a DualSense's HD Haptics report over Bluetooth (0x36).
pub const OUT_DATA_MAX: usize = 398;

/// A pad output's ops.
pub mod op {
    /// SDL's effect call (`SDL_SendGamepadEffect`): a Switch pad's rumble packet (10 bytes, report 0x10) or a
    /// DualSense's effects block (47 bytes), or a Switch 2 Pro's HD Rumble 2 report (0x02, 64 bytes; the builder's own
    /// pad, build_core::switch2). The result `OK` when SDL took it, `FAILED` when its driver refused.
    pub const EFFECT: u32 = 1;
    /// An Xbox One or Series pad's trigger motors: the left's and right's strengths (0 to 65535) and for how long (at
    /// most 1000 ms). `OK` or `FAILED`.
    pub const TRIGGERS: u32 = 2;
    /// One output report written to the pad's HID device on the builder's own handle, off the connection's thread: a
    /// DualSense's Bluetooth haptics (0x32, 142 bytes; 0x36, 398) or a Steam Controller (2026)'s grips (0x88, 64
    /// bytes; its mode, 0x86, 4); a Switch Pro Controller's rumble (0x10, 49 or 64 bytes), `BUSY` too while its last
    /// write is under way, so none waits behind another. `OK` with `u32`: how many of the pad's writes in a row have
    /// failed so far; `BUSY` when the builder's queue is full.
    pub const HID_WRITE: u32 = 3;
    /// The pad's HID handle closed (the next write opens it again). `OK`.
    pub const HID_CLOSE: u32 = 4;
    /// A DualSense's headphone jack, from its newest input report: `OK` with `i32` 1 in, 0 out, -1 not known.
    pub const HEADPHONES: u32 = 5;
    /// A DualSense's device container (Windows): `OK` with its 16 bytes, `FAILED` when there is none.
    pub const CONTAINER: u32 = 6;
    /// The game's vibration on a Steam Deck's own trackpad actuators (build_core::deck_haptics), for the pad that is its
    /// built-in controls (28de:1205, or Steam Input's stand-in for them): the first argument the Vibration strength
    /// (percent, at most 200), the data each side's value `{amp_low, freq_low, amp_high, freq_high}` as eight `f32`
    /// (left, then right). `OK` with `u32`: 1 when the Deck's controls were found to play it, 0 not (yet).
    pub const DECK_HAPTICS: u32 = 7;
}

/// One pad's command: flags 1 the ordinary motors, 4 the accelerometer, 8 the gyroscope; `enabled` bit 0 the
/// accelerometer, bit 1 the gyroscope, changed only when its flag is set.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Command {
    /// The pad's wire id (0: an empty slot).
    pub id: u32,
    /// What it asks.
    pub flags: u32,
    /// The low-frequency motor's strength, 0 to 65535.
    pub low: u32,
    /// The high-frequency motor's, as `low`.
    pub high: u32,
    /// For how long, at most 1000 ms.
    pub ms: u32,
    /// The sensors wanted on.
    pub enabled: u32,
}

/// What the game asks of the builder's HID reader (the request's motion words).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct MotionWant {
    /// The families wanted, a bit each; 0 none, and the reader stops.
    pub families: u32,
    /// Bit 0: a Steam Controller's sensors may be turned on.
    pub options: u32,
    /// The Steam Input stand-in pad used last, `vendor << 16 | product`, or 0.
    pub prefer: u32,
}

/// A poll's request: the commands since the last.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Request {
    /// The commands, one a pad at most.
    pub pads: [Command; PADS_MAX],
    /// What is wanted of the motion read from a controller's HID device.
    pub motion: MotionWant,
}

impl Request {
    /// No command, no motion.
    pub const NONE: Request = Request {
        pads: [Command { id: 0, flags: 0, low: 0, high: 0, ms: 0, enabled: 0 }; PADS_MAX],
        motion: MotionWant { families: 0, options: 0, prefer: 0 },
    };

    /// Its bytes into `out` (at least [`REQUEST_BYTES`]), [`VERSION`] first.
    pub fn put(&self, out: &mut [u8]) {
        out[..4].copy_from_slice(&VERSION.to_le_bytes());
        for (i, c) in self.pads.iter().enumerate() {
            for (k, v) in [c.id, c.flags, c.low, c.high, c.ms, c.enabled].into_iter().enumerate() {
                let at = 4 + i * 24 + k * 4;
                out[at..at + 4].copy_from_slice(&v.to_le_bytes());
            }
        }
        for (k, v) in [self.motion.families, self.motion.options, self.motion.prefer].into_iter().enumerate() {
            out[196 + 4 * k..200 + 4 * k].copy_from_slice(&v.to_le_bytes());
        }
    }

    /// A request's bytes read and checked whole before anything is done (`broker_pad_request_valid`): `None` when
    /// they are not one (another length or version, a family or option unknown, a command whose flags, sensors,
    /// strengths or time are out of range, or one with flags for no pad).
    #[must_use]
    pub fn parse(b: &[u8]) -> Option<Self> {
        if b.len() != REQUEST_BYTES {
            return None;
        }
        let u = |i: usize| u32::from_le_bytes([b[i], b[i + 1], b[i + 2], b[i + 3]]);
        if u(0) != VERSION || u(196) & !FAMILIES_ALL != 0 || u(200) & !OPTIONS_ALL != 0 {
            return None;
        }
        let mut r = Request::NONE;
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
        r.motion = MotionWant { families: u(196), options: u(200), prefer: u(204) };
        Some(r)
    }
}
