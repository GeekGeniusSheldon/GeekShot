//! A voice's run: the output samples that take their source frames from one wave buffer, in one call.
//!
//! The C steps a voice a sample at a time: the position moves on by the pitch, each whole step takes the next source
//! frame (`prev` = `cur`, `cur` = the frame), and the sample is the two interpolated, under the ramped volume. A run
//! is the same in flat passes: the frames the run can reach are decoded into a line that starts with the voice's
//! `prev` and `cur` ([`sample`], [`Adpcm`]); [`plan`] steps the position alone and gives, for each output sample, how
//! many source frames were taken by then and where between the last two it lies; [`interpolate`] reads the samples
//! from the line. The position is stepped exactly as the C steps it (a double, less the whole frames it passed).
//!
//! The steps come first, from the numbers alone ([`Run::steps`]): they say how many source frames the run takes, and
//! only those are then read from the wave buffer and decoded. Each channel's samples are read from the steps
//! ([`Run::interpolate`]).
//!
//! A step of exactly 1 (a 48 kHz sound at its own pitch) has no plan to keep ([`unit`]): from the first sample on
//! every sample takes one frame, at one place between the last two, so the line is read straight through: a flat
//! loop, which the compiler writes as wide as the CPU takes.
//!
//! What bounds a run's time is what waits on its own last result: the position (one add a sample) and the ADPCM
//! decoder's last two samples. Nothing here is cleared before it is written: a plan's room and a run's line are
//! `MaybeUninit`, written as far as the run goes and read no further.

use core::mem::MaybeUninit;

/// Source frames a run takes at most (one call's decoded line: the mixer calls again for more).
pub const RUN_SRC: usize = 512;
/// Output samples a run gives at most (the mixer's frame is 240).
pub const RUN_OUT: usize = 256;
/// The largest step a run takes (source frames an output sample; above it the mixer steps the voice itself, without
/// asking: `host/audio_dsp.h`'s `HOS_AUDIO_DSP_STEP_MAX`).
pub const STEP_MAX: f64 = 256.0;

/// Room for a plan's steps: [`plan`] writes them. Nothing is cleared, and nothing is read that was not written.
pub struct Steps {
    at: [MaybeUninit<u16>; RUN_OUT],
    t: [MaybeUninit<f32>; RUN_OUT],
}

impl Steps {
    /// The room, with nothing in it.
    pub const fn new() -> Steps {
        Steps { at: [MaybeUninit::uninit(); RUN_OUT], t: [MaybeUninit::uninit(); RUN_OUT] }
    }
}

impl Default for Steps {
    fn default() -> Steps {
        Steps::new()
    }
}

/// A run's steps: for each output sample, the source frames taken by then and its place between the last two.
/// Only [`plan`] makes one, so no step names a frame past [`Plan::src`]: [`interpolate`] reads the line by it without
/// asking again.
pub struct Plan<'a> {
    at: &'a [u16],
    t: &'a [f32],
    src: usize,
    frac: f64,
}

impl Plan<'_> {
    /// Output samples in the run.
    pub fn out(&self) -> usize {
        self.at.len()
    }

    /// Source frames the run takes.
    pub fn src(&self) -> usize {
        self.src
    }

    /// The position's fraction after the run.
    pub fn frac(&self) -> f64 {
        self.frac
    }

    /// For each output sample, the source frames taken up to and with it (none above [`Plan::src`]).
    pub fn at(&self) -> &[u16] {
        self.at
    }

    /// For each output sample, the fraction between the last two source frames.
    pub fn t(&self) -> &[f32] {
        self.t
    }
}

/// The run from the fraction `frac` (0 up to, not including, 1) by `step` (above 0, at most [`STEP_MAX`]): at most
/// `count` output samples, taking at most `avail` source frames. It ends before the first sample that would take a
/// frame past `avail`, with nothing of that sample done. The steps are written into `room`, from its start.
#[inline(always)]
#[allow(unsafe_code)]
pub fn plan(room: &mut Steps, frac: f64, step: f64, avail: usize, count: usize) -> Plan<'_> {
    if !(0.0..1.0).contains(&frac) || !(step > 0.0 && step <= STEP_MAX) {
        return Plan { at: &[], t: &[], src: 0, frac };
    }
    let (avail, count) = (avail.min(RUN_SRC), count.min(RUN_OUT));
    // The C: frac += step; while (frac >= 1.0) frac -= 1.0, a frame taken each time. Taking a whole number from a
    // double that is at least it is exact, so the loop leaves the sum less its whole part, and takes that many
    // frames: the step's whole part, or one more (two more when the sum rounds up to that).
    //
    // What a run's time waits on is the chain from one sum to the next, so it is kept to one add. The next sum is
    // the rounded (sum - taken) + step, and sum - taken is exact: so it is the rounded sum + (step - taken) wherever
    // step - taken is exact too, being the same number rounded once. step less its whole part always is; less one
    // more it is for most steps (`exact`), and where it is not that sum is worked the long way.
    let (whole, base) = (step as usize, (step as usize) as f64);
    let (stay, carry) = (step - base, step - base - 1.0);
    let exact = carry + 1.0 == step - base;
    let (mut sum, mut src, mut i) = (frac + step, 0, 0);
    let mut frac = frac;
    while i < count {
        let (mut next, mut takes, mut after);
        if sum >= base + 1.0 {
            next = sum - (base + 1.0);
            takes = whole + 1;
            after = if exact { sum + carry } else { next + step };
        } else {
            // (this must stay a branch, which the CPU predicts, so that the next sum waits on its one add alone. Of
            // two plain arms the compiler makes a select, and the sum then waits on the comparison too: about twice
            // as long a sample. `cold_path` is what keeps the branch; the arm is no rarer than the other. The
            // crate's timing test shows a run's time if a compiler ever stops honouring it)
            core::hint::cold_path();
            next = sum - base;
            takes = whole;
            after = sum + stay;
        }
        if next >= 1.0 {
            core::hint::cold_path();
            next -= 1.0;
            takes += 1;
            after = next + step;
        }
        if src + takes > avail {
            break;
        }
        src += takes;
        room.at[i].write(src as u16);
        room.t[i].write(next as f32);
        i += 1;
        if next == frac {
            // (a step that leaves the fraction where it was leaves it there for good: a whole step. Every later
            // sample takes the same frames at the same place)
            let more = (avail - src).checked_div(takes).map_or(count - i, |n| n.min(count - i));
            for (k, (at, t)) in room.at[i..i + more].iter_mut().zip(&mut room.t[i..i + more]).enumerate() {
                at.write((src + (k + 1) * takes) as u16);
                t.write(next as f32);
            }
            src += more * takes;
            i += more;
            break;
        }
        frac = next;
        sum = after;
    }
    // SAFETY: `at[k]` and `t[k]` were written for every k below i: the loop writes both at i and then moves i on by
    // one, and the fill writes both at i .. i + more and then moves i on by `more`. Nothing at or past i is read.
    let (at, t) = unsafe { (room.at[..i].assume_init_ref(), room.t[..i].assume_init_ref()) };
    // (each step written is the frames taken so far, which only grow, up to `src`: what `interpolate` relies on)
    Plan { at, t, src, frac }
}

/// A run at a step of exactly 1. Its first sample takes `lead` frames (1, or 2 when the fraction plus the step
/// rounds up to 2) and every later one takes one; the fraction stands from the first sample on (0 up to 1 plus 1 is
/// a whole number of 2^-52, which 1 taken away and added again leaves as it is). So sample k has taken `lead + k`
/// frames and lies between the line's values `lead + k` and `lead + k + 1`, at `frac`. Only [`unit`] makes one.
pub struct Unit {
    out: usize,
    lead: usize,
    frac: f64,
}

impl Unit {
    /// Output samples in the run.
    pub fn out(&self) -> usize {
        self.out
    }

    /// Source frames the run takes: the first sample's, and one for each sample after it.
    pub fn src(&self) -> usize {
        if self.out == 0 { 0 } else { self.lead + self.out - 1 }
    }

    /// The position's fraction after the run.
    pub fn frac(&self) -> f64 {
        self.frac
    }
}

/// [`plan`]'s run for a step of exactly 1, with no step kept: the span is worked out before anything is read, from
/// the first sample alone. The same samples, frames and fraction as `plan(.., 1.0, ..)`, which `tests.rs` holds it
/// to.
#[inline(always)]
pub fn unit(frac: f64, avail: usize, count: usize) -> Unit {
    if !(0.0..1.0).contains(&frac) {
        return Unit { out: 0, lead: 1, frac };
    }
    let (avail, count) = (avail.min(RUN_SRC), count.min(RUN_OUT));
    // The C: frac += 1.0; while (frac >= 1.0) frac -= 1.0, a frame taken each time. The sum is 1 up to 2. Below 2 it
    // takes one frame and leaves the sum less 1, which is exact; a fraction of 1 - 2^-53 rounds the sum up to 2,
    // which takes two frames and leaves 0.
    let sum = frac + 1.0;
    let (next, lead) = if sum >= 2.0 { (sum - 2.0, 2) } else { (sum - 1.0, 1) };
    if count == 0 || lead > avail {
        return Unit { out: 0, lead, frac };
    }
    Unit { out: 1 + (avail - lead).min(count - 1), lead, frac: next }
}

/// A run's steps, whichever way they are kept.
pub enum Run<'a> {
    /// A step of exactly 1.
    Unit(Unit),
    /// Any other step.
    Stepped(Plan<'a>),
}

impl<'a> Run<'a> {
    /// The run from `frac` by `step`, as [`plan`]'s (`room`: where a plan's steps go).
    #[inline(always)]
    pub fn steps(room: &'a mut Steps, frac: f64, step: f64, avail: usize, count: usize) -> Run<'a> {
        if step == 1.0 {
            Run::Unit(unit(frac, avail, count))
        } else {
            Run::Stepped(plan(room, frac, step, avail, count))
        }
    }

    /// Output samples in the run.
    #[inline(always)]
    pub fn out(&self) -> usize {
        match self {
            Run::Unit(run) => run.out(),
            Run::Stepped(plan) => plan.out(),
        }
    }

    /// Source frames the run takes.
    #[inline(always)]
    pub fn src(&self) -> usize {
        match self {
            Run::Unit(run) => run.src(),
            Run::Stepped(plan) => plan.src(),
        }
    }

    /// The position's fraction after the run.
    #[inline(always)]
    pub fn frac(&self) -> f64 {
        match self {
            Run::Unit(run) => run.frac(),
            Run::Stepped(plan) => plan.frac(),
        }
    }

    /// One channel's output samples of the run ([`interpolate`], [`interpolate_unit`]).
    #[inline(always)]
    pub fn interpolate(&self, out: &mut [MaybeUninit<f32>], line: &[f32], first: usize, vol0: f32, dvol: f32) {
        match self {
            Run::Unit(run) => interpolate_unit(out, line, run, first, vol0, dvol),
            Run::Stepped(plan) => interpolate(out, line, plan, first, vol0, dvol),
        }
    }
}

/// An output sample between the source frames `a` and `b`, at `t`. `place`: its place in the mixer's frame (the
/// volume there is `vol0 + dvol * (place + 1)`).
#[inline(always)]
pub fn output(a: f32, b: f32, t: f32, place: usize, vol0: f32, dvol: f32) -> f32 {
    (a + (b - a) * t) * (vol0 + dvol * (place as i32 + 1) as f32)
}

/// One channel's output samples of a run, from its plan. `line`: the channel's `prev`, its `cur`, then the run's
/// source frames, `plan.src() + 2` values at least (with fewer, nothing is written); `first`: the first sample's
/// place in the mixer's frame. `out` is only written: the mixer's frame may never have been.
#[inline(always)]
#[allow(unsafe_code)]
pub fn interpolate(out: &mut [MaybeUninit<f32>], line: &[f32], plan: &Plan, first: usize, vol0: f32, dvol: f32) {
    if line.len() < plan.src + 2 {
        return;
    }
    for ((place, o), (at, t)) in (first..).zip(out.iter_mut()).zip(plan.at.iter().zip(plan.t)) {
        let at = usize::from(*at);
        // SAFETY: `at` is at most `plan.src` (a plan is made by `plan` alone, which writes no step above the frames
        // its run takes), and `line` holds `plan.src + 2` values (checked above): `at` and `at + 1` are within it.
        let (a, b) = unsafe { (*line.get_unchecked(at), *line.get_unchecked(at + 1)) };
        o.write(output(a, b, *t, place, vol0, dvol));
    }
}

/// One channel's output samples of a run at a step of exactly 1 (`line`, `first` and `out` as [`interpolate`]'s;
/// with fewer than `run.src() + 2` values in the line, nothing is written). The line is read straight through from
/// the first sample's frames, each sample between two neighbours at the one fraction: no step is looked up.
#[inline(always)]
pub fn interpolate_unit(out: &mut [MaybeUninit<f32>], line: &[f32], run: &Unit, first: usize, vol0: f32, dvol: f32) {
    let t = run.frac as f32;
    let samples = run.out.min(out.len());
    // (sample k: the line's values lead + k and lead + k + 1, the last of them the line's value src + 1. Three
    // slices of one length, so the loop has one count and is written wide)
    let Some(line) = line.get(run.lead..run.lead + samples + 1) else { return };
    let (before, after) = (&line[..samples], &line[1..]);
    for (k, ((o, a), b)) in out[..samples].iter_mut().zip(before).zip(after).enumerate() {
        o.write(output(*a, *b, t, first + k, vol0, dvol));
    }
}

/// A PCM16 sample as the mixer's (1.0 is 32768).
#[inline(always)]
pub fn sample(s: i16) -> f32 {
    f32::from(s) * (1.0 / 32768.0)
}

/// A voice's ADPCM decoder: its coefficient pairs and the last two samples decoded.
pub struct Adpcm {
    /// Eight coefficient pairs (Q11).
    pub coefs: [i16; 16],
    /// The last sample decoded.
    pub yn1: i16,
    /// The one before it.
    pub yn2: i16,
}

impl Adpcm {
    /// The next `out.len()` samples, in order, as the mixer's. `frames`: the stream from the 8-byte frame that holds
    /// the first of them (a header byte: the coefficient pair in bits 4-6, the scale's exponent in 0-3; then 14
    /// nibbles, high first); `at`: the first sample's place in its frame, 0 to 13. `out` is only written, from its
    /// start, and the samples written are returned: all of `out` when the whole frames of `frames` hold that many
    /// (14 each, less `at`), else as many as they hold.
    #[inline(always)]
    pub fn decode(&mut self, frames: &[u8], at: usize, out: &mut [MaybeUninit<f32>]) -> usize {
        let (mut yn1, mut yn2) = (i32::from(self.yn1), i32::from(self.yn2));
        let (wanted, mut out) = (out.len(), out.iter_mut());
        let mut at = at;
        'frames: for frame in frames.as_chunks::<8>().0 {
            let pair = usize::from((frame[0] >> 4) & 7) * 2;
            let scale = 1i32 << (frame[0] & 0xF);
            let (c1, c2) = (i32::from(self.coefs[pair]), i32::from(self.coefs[pair + 1]));
            for n in at..14 {
                let Some(o) = out.next() else { break 'frames };
                let byte = frame[1 + n / 2];
                let nibble = i32::from(if n & 1 == 1 { byte & 0xF } else { byte >> 4 });
                let nibble = if nibble >= 8 { nibble - 16 } else { nibble };
                // (32 bits that wrap, as the C's unsigned sum does: an encoder's stream never passes them, a
                // made-up header and history may)
                let val = ((nibble * scale) << 11).wrapping_add(c1 * yn1).wrapping_add(c2 * yn2);
                let val = (val.wrapping_add(1024) >> 11).clamp(-32768, 32767);
                yn2 = yn1;
                yn1 = val;
                o.write(sample(val as i16));
            }
            at = 0;
        }
        (self.yn1, self.yn2) = (yn1 as i16, yn2 as i16);
        // (the iterator gave a place for each sample written, and for no other)
        wanted - out.len()
    }
}
