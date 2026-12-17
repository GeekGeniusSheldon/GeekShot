//! The Steam Deck's own haptics for the game's vibration: the two actuators behind its trackpads played as tones, from
//! the builder, on the built-in controls' HID node (Linux and Windows; the game asks with the pads' output
//! `wire::pads::op::DECK_HAPTICS`).
//!
//! Why: the Deck has no rumble motors. Steam Input plays a game's rumble on these actuators as pulse trains, from the
//! two motor strengths an XInput pad has, and the game's vibration loses most of itself on the way: it is two bands a
//! side, each with its own frequency, at small amplitudes (host/nn_hid.c). Here each side's pad plays a tone at the
//! frequency of the band felt more, at a gain from how strong both bands are.
//!
//! Valve's report as SDL's steam/controller_structs.h has it (`ID_TRIGGER_HAPTIC_CMD`, `MsgTriggerHaptic`; zlib license,
//! Copyright 2020 Valve Corporation), with the sides and the stop as hid-steam, hapticavox and SteamHapticsSinger send
//! them on a Deck: an unnumbered feature report of 64 bytes, `0xEA`, its length, then the pad (0 left, 1 right), the
//! command (3: a tone), the intensity (0: the user's), the gain (`i8` dB: 0 the top, never more, which can harm the
//! actuators; -128 silence), the frequency (`u16` Hz), how long (`u16` ms).
//!
//! A tone lasts [`TONE_MS`] and is sent again every [`RESEND_MS`] while it plays; values the game last sent more than
//! [`STALE_MS`] ago are silence, so a game that stops asking (gone, stuck) leaves the Deck still within
//! [`STALE_MS`] + [`TONE_MS`] (350 ms), and the session's end silences it at once. A node is taken only once it has
//! taken a report (both pads' silence). The node is found the way [`crate::hid_imu`] finds it (the Deck's ids, the node that streams its state
//! report), opened beside Steam and that reader. Nothing else is ever written to it.

use crate::hid_imu::{FEATURE_BYTES, Family, Hid, REPORT_MAX, Read};

/// `ID_TRIGGER_HAPTIC_CMD`.
const HAPTIC_CMD: u8 = 0xEA;
/// The payload: pad, command, intensity, gain, frequency (2), duration (2).
const HAPTIC_LEN: u8 = 8;
/// `HAPTIC_TYPE_TONE`.
const TONE: u8 = 3;
/// How long a tone plays unless sent again.
pub const TONE_MS: u16 = 150;
/// How often a tone that goes on is sent again.
pub const RESEND_MS: u64 = 60;
/// How long the game's last values hold.
pub const STALE_MS: u64 = 200;
/// The quietest gain played (dB); a value under it is silence.
pub const GAIN_MIN_DB: i8 = -30;
/// The lowest tone (Hz): the game's bands are kept to what the actuators play.
pub const FREQ_MIN: f32 = 100.0;
/// The highest.
pub const FREQ_MAX: f32 = 1000.0;
/// The game's default frequencies, for a band that gives none.
const FREQ_LOW: f32 = 160.0;
const FREQ_HIGH: f32 = 320.0;
/// The most a strength (percent) asks for.
pub const PERCENT_MAX: u32 = 200;

/// One pad's tone: its gain (dB, at most 0) and frequency (Hz).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Tone {
    /// dB, [`GAIN_MIN_DB`] to 0.
    pub gain_db: i8,
    /// Hz.
    pub freq: u16,
}

/// What the game asks: each side's value `{amp_low, freq_low, amp_high, freq_high}` (nn::hid's VibrationValue, left
/// then right) and the Vibration strength in percent (100 the game's own, up to [`PERCENT_MAX`]).
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Target {
    /// Left, right.
    pub sides: [[f32; 4]; 2],
    /// Percent.
    pub percent: u32,
}

impl Target {
    /// From the output's 32 bytes (eight `f32`, little-endian) and its strength: `None` when they are not 32.
    #[must_use]
    pub fn parse(data: &[u8], percent: u32) -> Option<Self> {
        if data.len() != 32 {
            return None;
        }
        let mut sides = [[0f32; 4]; 2];
        for (k, c) in data.as_chunks::<4>().0.iter().enumerate() {
            sides[k / 4][k % 4] = f32::from_le_bytes(*c);
        }
        Some(Self { sides, percent: percent.min(PERCENT_MAX) })
    }
}

/// An amplitude as it is felt: the game's are small (0.02 to 0.1 for most effects), so they are lifted the way its
/// motors' and Switch pads' are (host/hd_rumble.h `hd_rumble_felt_amp`): (a + a^0.35) / 2, 0 and 1 kept, the order kept.
fn felt(a: f32) -> f32 {
    if a.is_nan() || a < 0.0039 {
        return 0.0;
    }
    let a = a.min(1.0);
    ((a + a.powf(0.35)) * 0.5).min(1.0)
}

/// A band's frequency kept to the tones', the game's default for one that is none.
fn freq(hz: f32, otherwise: f32) -> u16 {
    let hz = if hz.is_finite() && hz > 0.0 { hz } else { otherwise };
    hz.clamp(FREQ_MIN, FREQ_MAX).round() as u16
}

/// One side's tone, `None` for silence: the band felt more gives the frequency; both bands, felt and scaled by the
/// strength, give the level, as dB under the top.
#[must_use]
pub fn tone(v: [f32; 4], percent: u32) -> Option<Tone> {
    let scale = percent.min(PERCENT_MAX) as f32 / 100.0;
    let (low, high) = (felt(v[0]) * scale, felt(v[2]) * scale);
    let level = low.hypot(high).min(1.0);
    if level.is_nan() || level <= 0.0 {
        return None;
    }
    let db = (20.0 * level.log10()).round();
    if db < f32::from(GAIN_MIN_DB) {
        return None;
    }
    let freq = if high > low { freq(v[3], FREQ_HIGH) } else { freq(v[1], FREQ_LOW) };
    Some(Tone { gain_db: db.min(0.0) as i8, freq })
}

/// The feature report for one pad (0 left, 1 right): its tone for [`TONE_MS`], or silence.
#[must_use]
pub fn report(pad: u8, tone: Option<Tone>) -> [u8; FEATURE_BYTES] {
    let mut b = [0u8; FEATURE_BYTES];
    b[1] = HAPTIC_CMD;
    b[2] = HAPTIC_LEN;
    b[3] = pad;
    b[4] = TONE;
    match tone {
        Some(t) => {
            b[6] = t.gain_db.min(0) as u8;
            b[7..9].copy_from_slice(&t.freq.to_le_bytes());
            b[9..11].copy_from_slice(&TONE_MS.to_le_bytes());
        }
        // (silence: -128 dB, as hapticavox and SteamHapticsSinger stop a note)
        None => {
            b[6] = 0x80;
            b[10] = 0x80;
        }
    }
    b
}

/// The writer: the Deck's node, and what each pad was last sent.
pub struct Writer<H: Hid> {
    hid: H,
    dev: Option<H::Dev>,
    /// When the node was last looked for.
    looked_ms: Option<u64>,
    /// Each pad's last tone sent and when (`None` before the first, or after the node changed).
    sent: [Option<(Option<Tone>, u64)>; 2],
    /// The game's newest values and when they came.
    target: Option<(Target, u64)>,
    said: bool,
}

/// How long a node is read for a state report before it is taken for another interface.
const PROBE_READS: u32 = 40;

impl<H: Hid> Writer<H> {
    /// A writer over `hid`, holding nothing.
    pub fn new(hid: H) -> Self {
        Self { hid, dev: None, looked_ms: None, sent: [None; 2], target: None, said: false }
    }

    /// Whether the Deck's node is open.
    #[must_use]
    pub fn found(&self) -> bool {
        self.dev.is_some()
    }

    /// The game's newest values, as they came at `now_ms`.
    pub fn set(&mut self, target: Target, now_ms: u64) {
        self.target = Some((target, now_ms));
    }

    /// The Deck's controls' node: the first of its ids' nodes that streams its state report, opened for feature
    /// reports. A short wait at most a node (on the writer's own thread), every 2 s at most.
    fn find(&mut self, now_ms: u64, wait: &mut dyn FnMut()) {
        if self.dev.is_some() || self.looked_ms.is_some_and(|t| now_ms.saturating_sub(t) < 2000) {
            return;
        }
        self.looked_ms = Some(now_ms);
        for n in self.hid.nodes() {
            if crate::hid_imu::family(n.vendor, n.product) != Some(Family::Deck) {
                continue;
            }
            let Some(mut dev) = self.hid.open(&n.path, true) else { continue };
            let mut pkt = [0u8; REPORT_MAX];
            let mut streams = false;
            for _ in 0..PROBE_READS {
                match self.hid.read(&mut dev, &mut pkt) {
                    Read::Got(k)
                        if k > 0 && crate::hid_imu::parse(Family::Deck, &pkt[..k.min(REPORT_MAX)]).is_some() =>
                    {
                        streams = true;
                        break;
                    }
                    Read::Gone => break,
                    _ => wait(),
                }
            }
            // (taken only once it takes a report: both pads' silence, which changes nothing, so a node that reads but
            // refuses writes leaves Steam's rumble playing)
            if streams && (0..2u8).all(|pad| self.hid.set_feature(&mut dev, &report(pad, None))) {
                tracing::info!(target: crate::pads::TARGET, "pads: vibration: the Steam Deck's trackpad haptics on {}", n.path);
                self.dev = Some(dev);
                self.sent = [Some((None, now_ms)); 2];
                return;
            }
            if streams {
                tracing::info!(target: crate::pads::TARGET, "pads: vibration: the Steam Deck's controls on {} refuse the haptics report", n.path);
            }
            self.hid.close(dev);
        }
        if !self.said {
            self.said = true;
            tracing::info!(target: crate::pads::TARGET, "pads: vibration: no Steam Deck built-in controls found for its haptics");
        }
    }

    /// One step: the node looked for while the game asks, each pad's tone sent when it changed or is due again, by
    /// `clock` (ms) read after the look, so values that aged while it waited on the nodes are not played. Whether
    /// anything plays (a tone sent and not yet silenced).
    pub fn step(&mut self, clock: &mut dyn FnMut() -> u64, wait: &mut dyn FnMut()) -> bool {
        if self.dev.is_none() {
            if self.target.is_some() {
                self.find(clock(), wait);
            }
            if self.dev.is_none() {
                return false;
            }
        }
        let now_ms = clock();
        let fresh = self.target.filter(|(_, at)| now_ms.saturating_sub(*at) <= STALE_MS);
        let mut playing = false;
        for pad in 0..2u8 {
            let want = fresh.and_then(|(t, _)| tone(t.sides[usize::from(pad)], t.percent));
            let due = match self.sent[usize::from(pad)] {
                None => want.is_some(),
                Some((sent, at)) => sent != want || (want.is_some() && now_ms.saturating_sub(at) >= RESEND_MS),
            };
            if due {
                let ok = self.dev.as_mut().is_some_and(|d| self.hid.set_feature(d, &report(pad, want)));
                if !ok {
                    tracing::info!(target: crate::pads::TARGET, "pads: vibration: the Steam Deck's haptics report was refused; looked for again");
                    self.drop_dev();
                    return false;
                }
                self.sent[usize::from(pad)] = Some((want, now_ms));
            }
            playing |= want.is_some();
        }
        playing
    }

    /// Both pads silenced (where something was sent), the node kept while it takes them: a refused stop lets it go, so
    /// it is found again (and confirmed) before it is called found.
    pub fn silence(&mut self) {
        self.target = None;
        let mut refused = false;
        if let Some(d) = self.dev.as_mut() {
            for pad in 0..2u8 {
                if self.sent[usize::from(pad)].is_some_and(|(t, _)| t.is_some())
                    && !self.hid.set_feature(d, &report(pad, None))
                {
                    refused = true;
                }
                self.sent[usize::from(pad)] = Some((None, 0));
            }
        }
        if refused {
            tracing::info!(target: crate::pads::TARGET, "pads: vibration: the Steam Deck's haptics stop was refused; looked for again");
            self.drop_dev();
        }
    }

    fn drop_dev(&mut self) {
        if let Some(d) = self.dev.take() {
            self.hid.close(d);
        }
        self.sent = [None; 2];
    }
}

impl<H: Hid> Drop for Writer<H> {
    fn drop(&mut self) {
        self.silence();
        self.drop_dev();
    }
}

/// What [`Background`]'s thread and the pads' requests share.
struct Shared {
    /// The game's newest values and when they came.
    target: Option<(Target, std::time::Instant)>,
    /// (a new target since the thread last took one)
    news: bool,
    found: bool,
    /// Silences asked for (a session's end) and done: one asked and not done is done before any target after it.
    hush_asked: u64,
    hush_done: u64,
    quit: bool,
}

type Pair = (std::sync::Mutex<Shared>, std::sync::Condvar);

fn guard<T>(m: &std::sync::Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(std::sync::PoisonError::into_inner)
}

/// A [`Writer`] on a thread of its own, started at the game's first ask and kept for the builder's life: a request
/// stores its values and reads whether the Deck was found, never touching the device.
pub struct Background<H: Hid + Send + 'static>
where
    H::Dev: Send,
{
    shared: std::sync::Arc<Pair>,
    hid: std::sync::Mutex<Option<H>>,
    thread: std::sync::Mutex<Option<std::thread::JoinHandle<()>>>,
}

impl<H: Hid + Send + 'static> Background<H>
where
    H::Dev: Send,
{
    /// Over `hid`, its thread not started.
    pub fn new(hid: H) -> Self {
        let shared = Shared { target: None, news: false, found: false, hush_asked: 0, hush_done: 0, quit: false };
        Self {
            shared: std::sync::Arc::new((std::sync::Mutex::new(shared), std::sync::Condvar::new())),
            hid: std::sync::Mutex::new(Some(hid)),
            thread: std::sync::Mutex::new(None),
        }
    }

    /// The game's values stored for the thread (started now, the first time), timed as they came: whether the Deck's
    /// node is open and has taken a report.
    pub fn set(&self, target: Target) -> bool {
        let found = {
            let mut s = guard(&self.shared.0);
            (s.target, s.news) = (Some((target, std::time::Instant::now())), true);
            self.shared.1.notify_all();
            s.found
        };
        self.start();
        found
    }

    /// The session's end: both pads silenced, before any values that come after; returns once done or `wait` gone by
    /// (at once when nothing was ever played).
    pub fn hush(&self, wait: std::time::Duration) {
        if guard(&self.thread).is_none() {
            return;
        }
        let deadline = std::time::Instant::now() + wait;
        let mut s = guard(&self.shared.0);
        (s.target, s.news) = (None, false);
        s.hush_asked += 1;
        let asked = s.hush_asked;
        self.shared.1.notify_all();
        while s.hush_done < asked && !s.quit {
            let left = deadline.saturating_duration_since(std::time::Instant::now());
            if left.is_zero() {
                break;
            }
            s = self.shared.1.wait_timeout(s, left).unwrap_or_else(std::sync::PoisonError::into_inner).0;
        }
    }

    fn start(&self) {
        let Some(hid) = guard(&self.hid).take() else { return };
        let shared = std::sync::Arc::clone(&self.shared);
        match std::thread::Builder::new()
            .name("pads-deck-haptics".into())
            .spawn(move || Self::run(Writer::new(hid), &shared))
        {
            Ok(t) => *guard(&self.thread) = Some(t),
            Err(e) => {
                tracing::warn!(target: crate::pads::TARGET, "pads: vibration: no thread for the Steam Deck's haptics ({e})")
            }
        }
    }

    fn run(mut w: Writer<H>, shared: &Pair) {
        let began = std::time::Instant::now();
        let mut now_ms = || u64::try_from(began.elapsed().as_millis()).unwrap_or(u64::MAX);
        let (lock, cv) = shared;
        let mut s = guard(lock);
        loop {
            if s.quit {
                drop(s);
                w.silence();
                return;
            }
            let hush = (s.hush_done < s.hush_asked).then_some(s.hush_asked);
            let news = std::mem::take(&mut s.news).then_some(s.target).flatten();
            drop(s);
            if hush.is_some() {
                w.silence();
            }
            if let Some((t, at)) = news {
                let at = u64::try_from(at.saturating_duration_since(began).as_millis()).unwrap_or(u64::MAX);
                w.set(t, at);
            }
            let playing = w.step(&mut now_ms, &mut || std::thread::sleep(std::time::Duration::from_millis(5)));
            s = guard(lock);
            s.found = w.found();
            if let Some(asked) = hush {
                s.hush_done = s.hush_done.max(asked);
                cv.notify_all();
            }
            if s.quit || s.news || s.hush_done < s.hush_asked {
                continue;
            }
            // (while a tone plays, woken in time to send it again or let it go stale; else until the game asks)
            s = if playing {
                cv.wait_timeout(s, std::time::Duration::from_millis(20))
                    .unwrap_or_else(std::sync::PoisonError::into_inner)
                    .0
            } else {
                cv.wait(s).unwrap_or_else(std::sync::PoisonError::into_inner)
            };
        }
    }
}

impl<H: Hid + Send + 'static> Drop for Background<H>
where
    H::Dev: Send,
{
    fn drop(&mut self) {
        guard(&self.shared.0).quit = true;
        self.shared.1.notify_all();
        if let Some(t) = guard(&self.thread).take() {
            let _ = t.join();
        }
    }
}

#[cfg(test)]
mod tests;
