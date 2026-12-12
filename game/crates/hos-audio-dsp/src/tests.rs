//! Each kernel against its C loop written out a sample at a time (the loops of host/nn_audio.c, in Rust), on the
//! values that go wrong first: zero gains, steps below, at and above 1, clipping, values that are not numbers,
//! denormals. `host/tests/audio/native_dsp.c` compares with the C itself, in the mixer.
#![allow(unsafe_code)]
// (the C's loops are written here as the C writes them: by index)
#![allow(clippy::needless_range_loop)]

use core::mem::MaybeUninit;
use std::time::Instant;

use crate::ffi::{self, FORMAT_ADPCM, FORMAT_PCM16, VoiceRun, hos_audio_dsp_voice_run};
use crate::tier::Tier;
use crate::voice::{self, RUN_OUT, RUN_SRC, Steps};

const FRAME: usize = 240;

/// A small generator (xorshift): the same samples every run.
struct Rng(u64);
impl Rng {
    fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0
    }
    /// -1 up to 1.
    fn unit(&mut self) -> f32 {
        (self.next() >> 40) as f32 / 8388608.0 - 1.0
    }
    fn samples(&mut self, n: usize) -> Vec<f32> {
        (0..n).map(|_| self.unit()).collect()
    }
}

/// Samples with what a mix can hold at its worst among them.
fn hard(rng: &mut Rng, n: usize) -> Vec<f32> {
    let odd = [f32::NAN, f32::INFINITY, f32::NEG_INFINITY, -0.0, 0.0, 1e-42, -1e-42, f32::MAX, f32::MIN, 3.5e9, -3.5e9];
    (0..n)
        .map(|i| if i % 7 == 3 { odd[(rng.next() % odd.len() as u64) as usize] } else { rng.unit() * 70000.0 })
        .collect()
}

/// The same value: the same bits (a zero's sign too), or both not a number. Which NaN an operation gives (its sign,
/// its payload) is the compiler's and the CPU's to choose, and a scalar loop and a vector one may choose apart: the
/// sound is the same.
fn assert_f32_eq_nan_class(a: f32, b: f32) {
    assert!(
        (a.is_nan() && b.is_nan()) || a.to_bits() == b.to_bits(),
        "{a} ({:#010x}) is not {b} ({:#010x})",
        a.to_bits(),
        b.to_bits()
    );
}

/// The samples' bits, to compare two buffers by: every NaN as the one NaN ([`assert_f32_eq_nan_class`]'s rule).
fn bits(v: &[f32]) -> Vec<u32> {
    v.iter().map(|x| if x.is_nan() { f32::NAN.to_bits() } else { x.to_bits() }).collect()
}

#[test]
fn nans_compare_by_class_and_the_rest_by_bits() {
    let other_nan = f32::from_bits(0xFFC0_1234);
    assert_f32_eq_nan_class(f32::NAN, other_nan);
    assert_eq!(bits(&[f32::NAN, 1.0]), bits(&[other_nan, 1.0]));
    assert_ne!(bits(&[0.0]), bits(&[-0.0]));
    assert_ne!(bits(&[f32::NAN]), bits(&[f32::INFINITY]));
    assert!(std::panic::catch_unwind(|| assert_f32_eq_nan_class(0.0, -0.0)).is_err());
    assert!(std::panic::catch_unwind(|| assert_f32_eq_nan_class(f32::NAN, 1.0)).is_err());
}

// ---- the C loops, a sample at a time ----

fn c_mix_ramp(dst: &mut [f32], src: &[f32], g0: f32, dg: f32) {
    for i in 0..dst.len() {
        dst[i] += src[i] * (g0 + dg * (i as i32 + 1) as f32);
    }
}

fn c_biquad(samples: &mut [f32], b: [f32; 3], a: [f32; 2], z: &mut [f32; 2]) {
    let (mut z0, mut z1) = (z[0], z[1]);
    for s in samples.iter_mut() {
        let x = *s;
        let y = b[0] * x + z0;
        z0 = b[1] * x + a[0] * y + z1;
        z1 = b[2] * x + a[1] * y;
        *s = y;
    }
    if !z0.is_finite() || !z1.is_finite() {
        z0 = 0.0;
        z1 = 0.0;
        samples.fill(0.0);
    }
    *z = [z0, z1];
}

/// fx_pcm, with lrintf's rounding (to nearest, ties to even) worked in double: a float x 32768 is exact there.
fn c_fx_pcm(sample: f32) -> i32 {
    let s = sample * 32768.0;
    if s.is_nan() {
        0
    } else if s >= 2147483520.0 {
        i32::MAX
    } else if s <= -2147483648.0 {
        i32::MIN
    } else {
        let (d, down) = (f64::from(s), f64::from(s).floor());
        let nearest = match d - down {
            f if f < 0.5 => down,
            f if f > 0.5 => down + 1.0,
            _ if down % 2.0 == 0.0 => down,
            _ => down + 1.0,
        };
        nearest as i32
    }
}

fn c_s16(sample: f32) -> i16 {
    let mut a = sample * 32767.0;
    if a.is_nan() {
        a = 0.0;
    }
    a.clamp(-32768.0, 32767.0).trunc() as i32 as i16
}

/// A voice on one wave buffer, as render_voice and next_source_frame step it: a sample, then a frame, at a time.
struct CVoice {
    data: Vec<u8>,
    format: i32,
    channels: usize,
    pos: i64,
    end: i64,
    frac: f64,
    prev: [f32; 8],
    cur: [f32; 8],
    coefs: [i16; 16],
    yn1: i16,
    yn2: i16,
}

impl CVoice {
    fn adpcm_sample(&mut self, s: i64) -> i16 {
        let (frame, at) = ((s / 14) as usize, (s % 14) as usize);
        if frame * 8 + 8 > self.data.len() {
            return 0;
        }
        let (header, byte) = (self.data[frame * 8], self.data[frame * 8 + 1 + at / 2]);
        let mut nibble = i32::from(if at & 1 == 1 { byte & 0xF } else { byte >> 4 });
        if nibble >= 8 {
            nibble -= 16;
        }
        let (idx, scale) = (usize::from((header >> 4) & 7), 1i32 << (header & 0xF));
        let (c1, c2) = (i32::from(self.coefs[idx * 2]), i32::from(self.coefs[idx * 2 + 1]));
        let val =
            ((nibble * scale) << 11).wrapping_add(c1 * i32::from(self.yn1)).wrapping_add(c2 * i32::from(self.yn2));
        let val = (val.wrapping_add(1024) >> 11).clamp(-32768, 32767) as i16;
        self.yn2 = self.yn1;
        self.yn1 = val;
        val
    }

    fn source_frame(&mut self, s: i64) -> [f32; 8] {
        let mut out = [0.0f32; 8];
        if self.format == FORMAT_PCM16 {
            let off = s as usize * self.channels * 2;
            if off + self.channels * 2 <= self.data.len() {
                for (ch, o) in out.iter_mut().enumerate().take(self.channels) {
                    let at = off + ch * 2;
                    *o = f32::from(i16::from_le_bytes([self.data[at], self.data[at + 1]])) * (1.0 / 32768.0);
                }
            }
        } else {
            out[0] = f32::from(self.adpcm_sample(s)) * (1.0 / 32768.0);
        }
        out
    }

    /// Output samples from `first` until the frame is full or the wave buffer ends; how many were written.
    fn render(&mut self, out: &mut [[f32; FRAME]; 8], first: usize, step: f64, vol0: f32, dvol: f32) -> usize {
        for i in first..FRAME {
            // (the frames this sample takes: none past the end, where the mixer goes on to the next wave buffer)
            let mut f = self.frac + step;
            let mut takes = 0;
            while f >= 1.0 {
                f -= 1.0;
                takes += 1;
            }
            if self.pos + takes > self.end {
                return i - first;
            }
            self.frac += step;
            while self.frac >= 1.0 {
                self.frac -= 1.0;
                self.prev = self.cur;
                let frame = self.source_frame(self.pos);
                self.cur[..self.channels].copy_from_slice(&frame[..self.channels]);
                self.pos += 1;
            }
            let (t, gain) = (self.frac as f32, vol0 + dvol * (i as i32 + 1) as f32);
            for ch in 0..self.channels {
                out[ch][i] = (self.prev[ch] + (self.cur[ch] - self.prev[ch]) * t) * gain;
            }
        }
        FRAME - first
    }
}

/// The kernel on the same voice: runs until the frame is full or the kernel gives no more.
fn native_render(v: &mut CVoice, out: &mut [[f32; FRAME]; 8], first: usize, step: f64, vol0: f32, dvol: f32) -> usize {
    let mut i = first;
    while i < FRAME {
        let mut run = VoiceRun {
            data: v.data.as_ptr(),
            size: v.data.len() as u64,
            pos: v.pos,
            end: v.end,
            frac: v.frac,
            step,
            prev: v.prev.as_mut_ptr(),
            cur: v.cur.as_mut_ptr(),
            coefs: v.coefs.as_ptr(),
            out: out.as_mut_ptr().cast(),
            stride: FRAME as i32,
            first: i as i32,
            count: (FRAME - i) as i32,
            format: v.format,
            channels: v.channels as i32,
            vol0,
            dvol,
            yn1: v.yn1,
            yn2: v.yn2,
        };
        // SAFETY: the voice's own buffers, of the sizes the run names.
        let n = unsafe { hos_audio_dsp_voice_run(&mut run) };
        if n <= 0 {
            break;
        }
        (v.pos, v.frac, v.yn1, v.yn2) = (run.pos, run.frac, run.yn1, run.yn2);
        i += n as usize;
    }
    i - first
}

fn voice(rng: &mut Rng, format: i32, channels: usize, frames: usize, start: i64) -> CVoice {
    let bytes = if format == FORMAT_PCM16 { frames * channels * 2 } else { frames.div_ceil(14) * 8 };
    let mut data: Vec<u8> = (0..bytes).map(|_| rng.next() as u8).collect();
    if format == FORMAT_ADPCM {
        for frame in data.as_chunks_mut::<8>().0 {
            frame[0] &= 0x7B; // (a scale up to 11, as an encoder writes; the exponent 12 and over is tried apart)
        }
    }
    let mut coefs = [0i16; 16];
    for c in coefs.iter_mut() {
        *c = (rng.next() % 4096) as i16 - 2048;
    }
    let mut v = CVoice {
        data,
        format,
        channels,
        pos: start,
        end: frames as i64,
        frac: 0.0,
        prev: [0.0; 8],
        cur: [0.0; 8],
        coefs,
        yn1: (rng.next() as i16) / 4,
        yn2: (rng.next() as i16) / 4,
    };
    for ch in 0..channels {
        v.prev[ch] = rng.unit();
        v.cur[ch] = rng.unit();
    }
    v
}

fn clone(v: &CVoice) -> CVoice {
    CVoice { data: v.data.clone(), ..*v }
}

/// The voice rendered both ways over several frames: the same samples, the same state.
fn same_voice(c: CVoice, step: f64, what: &str) {
    same_voice_from(c, step, 0.37, what);
}

/// [`same_voice`] from the fraction `frac`.
fn same_voice_from(mut c: CVoice, step: f64, mut frac: f64, what: &str) {
    let mut n = clone(&c);
    for frame in 0..6 {
        c.frac = frac;
        n.frac = frac;
        let (vol0, dvol) = if frame == 2 { (0.0, 0.0) } else { (0.25 * frame as f32, 0.001 * (frame as f32 - 2.5)) };
        let (mut co, mut no) = ([[0.0f32; FRAME]; 8], [[0.0f32; FRAME]; 8]);
        let first = frame * 17 % 40;
        let cn = c.render(&mut co, first, step, vol0, dvol);
        let nn = native_render(&mut n, &mut no, first, step, vol0, dvol);
        assert_eq!(cn, nn, "{what}: samples in frame {frame}");
        for ch in 0..c.channels {
            assert_eq!(bits(&co[ch]), bits(&no[ch]), "{what}: frame {frame} channel {ch}");
        }
        assert_eq!((c.pos, c.frac.to_bits(), c.yn1, c.yn2), (n.pos, n.frac.to_bits(), n.yn1, n.yn2), "{what}: state");
        assert_eq!(
            (bits(&c.prev[..c.channels]), bits(&c.cur[..c.channels])),
            (bits(&n.prev[..n.channels]), bits(&n.cur[..n.channels]))
        );
        frac = c.frac;
    }
}

const STEPS: [f64; 9] = [0.011, 0.5, 32000.0 / 48000.0, 0.999999, 1.0, 44100.0 / 48000.0 * 1.3, 2.0, 3.71, 255.9];

#[test]
fn voice_run_pcm16_is_the_c_loop() {
    let mut rng = Rng(0x9E3779B97F4A7C15);
    for step in STEPS {
        for channels in [1, 2, 6, 8] {
            for start in [0, 5] {
                let v = voice(&mut rng, FORMAT_PCM16, channels, 5000, start);
                same_voice(v, step, &format!("pcm16 x{channels} step {step} from {start}"));
            }
        }
    }
}

#[test]
fn voice_run_adpcm_is_the_c_loop() {
    let mut rng = Rng(0xD1B54A32D192ED03);
    for step in STEPS {
        for start in [0, 5, 13, 14, 27] {
            let v = voice(&mut rng, FORMAT_ADPCM, 1, 7000, start);
            same_voice(v, step, &format!("adpcm step {step} from {start}"));
        }
    }
    // (every header an encoder could not write: scales that pass 16 bits, sums that wrap)
    let mut v = voice(&mut rng, FORMAT_ADPCM, 1, 7000, 3);
    for (i, b) in v.data.iter_mut().enumerate() {
        *b = (i * 37 + 11) as u8 | if i % 8 == 0 { 0x0C } else { 0 };
    }
    v.coefs = [i16::MIN, i16::MIN, i16::MAX, i16::MAX, -1, 1, 0, 0, 2048, -2048, 30000, -30000, 7, 9, -32768, 32767];
    (v.yn1, v.yn2) = (i16::MIN, i16::MIN);
    same_voice(v, 1.37, "adpcm, wild headers");
}

#[test]
fn voice_run_stops_at_the_end_and_at_the_data() {
    let mut rng = Rng(7);
    // (the wave buffer ends inside the frame: the run stops before the sample that would pass it)
    for (format, channels) in [(FORMAT_PCM16, 2), (FORMAT_ADPCM, 1)] {
        let mut v = voice(&mut rng, format, channels, 100, 0);
        let mut c = clone(&v);
        let (mut co, mut no) = ([[0.0f32; FRAME]; 8], [[0.0f32; FRAME]; 8]);
        let (cn, nn) = (c.render(&mut co, 0, 0.9, 1.0, 0.0), native_render(&mut v, &mut no, 0, 0.9, 1.0, 0.0));
        assert!(cn > 100 && cn < FRAME && cn == nn, "{cn} {nn}");
        assert_eq!((c.pos, bits(&co[0])), (v.pos, bits(&no[0])));
        assert_eq!(native_render(&mut v, &mut no, cn, 0.9, 1.0, 0.0), 0, "a sample past the end is not the kernel's");
    }
    // (the data shorter than the end names: the kernel stops where the data does, and the C gives silence from there)
    let mut v = voice(&mut rng, FORMAT_PCM16, 1, 50, 0);
    v.end = 500;
    let mut out = [[0.0f32; FRAME]; 8];
    assert_eq!(native_render(&mut v, &mut out, 0, 1.0, 1.0, 0.0), 50);
    assert_eq!(v.pos, 50);
    // (what the kernel does not take: left untouched)
    for (what, edit) in [
        ("float samples", (|v: &mut CVoice, _: &mut f64| v.format = 5) as fn(&mut CVoice, &mut f64)),
        ("stereo ADPCM", |v, _| (v.format, v.channels) = (FORMAT_ADPCM, 2)),
        ("nine channels", |v, _| v.channels = 9),
        ("a position before the buffer", |v, _| v.pos = -1),
        ("a step of 0", |_, step| *step = 0.0),
        ("a step that is not a number", |_, step| *step = f64::NAN),
        ("an endless step", |_, step| *step = f64::INFINITY),
        ("a step past the line", |_, step| *step = 300.0),
        ("a fraction of 1", |v, _| v.frac = 1.0),
    ] {
        let mut v = voice(&mut rng, FORMAT_PCM16, 1, 500, 0);
        let mut step = 1.0;
        edit(&mut v, &mut step);
        let (pos, frac) = (v.pos, v.frac);
        assert_eq!(native_render(&mut v, &mut out, 0, step, 1.0, 0.0), 0, "{what}");
        assert_eq!((v.pos, v.frac.to_bits()), (pos, frac.to_bits()), "{what}");
    }
}

#[test]
fn plan_takes_no_more_than_it_may() {
    let mut room = Steps::new();
    let p = voice::plan(&mut room, 0.0, 1.0, 1000, 1000);
    assert_eq!((p.out(), p.src()), (RUN_OUT, RUN_OUT));
    let p = voice::plan(&mut room, 0.5, 200.0, 100_000, 240);
    assert!(p.src() <= RUN_SRC && p.out() == 2, "{} {}", p.src(), p.out());
    let p = voice::plan(&mut room, 0.25, 0.25, 0, 240);
    assert_eq!((p.out(), p.src(), p.frac()), (2, 0, 0.75), "the samples before the first frame taken");
    assert_eq!((p.at(), p.t()), (&[0, 0][..], &[0.5f32, 0.75][..]));
    // (a whole step: the fraction stands, and every sample is still given, with the frames it has taken)
    let p = voice::plan(&mut room, 0.5, 2.0, 9, 240);
    assert_eq!((p.out(), p.src(), p.frac()), (4, 8, 0.5));
    assert_eq!((p.at(), p.t()), (&[2, 4, 6, 8][..], &[0.5f32; 4][..]));
    // (no step of any plan names a frame past the run's: what `interpolate` reads the line by)
    for (frac, step, avail, count) in [(0.0, 1.0, 1000, 1000), (0.9, 255.9, 600, 240), (0.5, 0.011, 3, 240)] {
        let p = voice::plan(&mut room, frac, step, avail, count);
        assert!(p.at().iter().all(|at| usize::from(*at) <= p.src()) && p.src() <= avail.min(RUN_SRC));
        assert_eq!(p.at().len(), p.t().len());
    }
}

/// The fractions a step of 1 turns on: none, one below 2^-52 (which the first sum rounds away), the largest (whose
/// sum rounds up to 2, two frames for the first sample), and ordinary ones.
fn unit_fractions(rng: &mut Rng) -> Vec<f64> {
    let mut fractions = vec![0.0, 0.37, 0.5, 2f64.powi(-60), 5e-324, 0.1, 1.0 - f64::EPSILON / 2.0, 1.0 - f64::EPSILON];
    fractions.extend((0..40).map(|_| (rng.next() >> 11) as f64 / (1u64 << 53) as f64));
    fractions
}

/// A step of exactly 1 worked without a plan is the plan's run: the same samples, frames and fraction, and the
/// same bits out of the same line, whatever the line holds. And the plan's is the C's stepping
/// (`plan_is_the_c_stepping`), which is held here to the run itself too.
#[test]
fn unit_step_is_the_plan_and_the_c_stepping() {
    let mut rng = Rng(0x0001_0000_0000_0001);
    let mut compared = 0;
    for frac in unit_fractions(&mut rng) {
        for avail in [0, 1, 2, 3, 100, 239, 240, 241, 255, 256, 257, 511, 512, 600] {
            for count in [0, 1, 2, 3, 239, 240, 256, 300] {
                let mut room = Steps::new();
                let (p, u) = (voice::plan(&mut room, frac, 1.0, avail, count), voice::unit(frac, avail, count));
                let what = format!("from {frac:e}, {avail} frames, {count} samples");
                assert_eq!((u.out(), u.src(), u.frac().to_bits()), (p.out(), p.src(), p.frac().to_bits()), "{what}");
                // the C: a sample at a time
                let (mut f, mut src) = (frac, 0);
                for i in 0..count.min(RUN_OUT) {
                    let (mut next, mut takes) = (f + 1.0, 0);
                    while next >= 1.0 {
                        next -= 1.0;
                        takes += 1;
                    }
                    if src + takes > avail.min(RUN_SRC) {
                        assert_eq!(u.out(), i, "{what}: where it stops");
                        break;
                    }
                    (f, src) = (next, src + takes);
                    assert!(u.out() > i, "{what}: stopped at {}", u.out());
                }
                assert_eq!((u.src(), u.frac().to_bits()), (src, f.to_bits()), "{what}: against the C");
                // the same line through both
                let line = if compared % 3 == 0 { hard(&mut rng, RUN_SRC + 2) } else { rng.samples(RUN_SRC + 2) };
                let first = compared % 5;
                let (mut want, mut got) = ([MaybeUninit::new(7.0f32); RUN_OUT], [MaybeUninit::new(7.0f32); RUN_OUT]);
                voice::interpolate(&mut want[..p.out()], &line[..p.src() + 2], &p, first, 0.7, -0.001);
                voice::interpolate_unit(&mut got[..u.out()], &line[..u.src() + 2], &u, first, 0.7, -0.001);
                // SAFETY: both arrays were made whole.
                let (want, got) = unsafe { (want.assume_init_ref().to_vec(), got.assume_init_ref().to_vec()) };
                assert_eq!(bits(&want), bits(&got), "{what}");
                assert!(want[p.out()..].iter().all(|s| *s == 7.0), "{what}: nothing past the run is written");
                compared += 1;
            }
        }
    }
    assert!(compared > 5000);
    // (a line shorter than the run's is not read past its end: nothing is written)
    let u = voice::unit(0.25, 100, 240);
    let mut out = [MaybeUninit::new(7.0f32); RUN_OUT];
    voice::interpolate_unit(&mut out[..u.out()], &[0.5; 101], &u, 0, 1.0, 0.0);
    // SAFETY: made whole.
    assert!(unsafe { out.assume_init_ref() }.iter().all(|s| *s == 7.0));
}

/// The mixer's own voices at a step of exactly 1, through the function the C calls, against the C's stepping:
/// every fraction that matters, each format and channel count, from the start of a wave buffer and from within a
/// frame of ADPCM, to the buffer's end and through it.
#[test]
fn voice_run_at_a_step_of_one_is_the_c_loop() {
    let mut rng = Rng(0x0BAD_5EED_0000_0001);
    for frac in unit_fractions(&mut rng).into_iter().take(14) {
        for channels in [1, 2, 6, 8] {
            for (frames, start) in [(5000, 0), (5000, 5), (100, 0), (2, 0), (1, 0)] {
                let v = voice(&mut rng, FORMAT_PCM16, channels, frames, start.min(frames as i64 - 1));
                same_voice_from(v, 1.0, frac, &format!("pcm16 x{channels}, {frames} frames from {frac:e}"));
            }
        }
        for (frames, start) in [(7000, 0), (7000, 5), (7000, 13), (7000, 14), (7000, 27), (100, 0), (15, 13), (1, 0)] {
            let v = voice(&mut rng, FORMAT_ADPCM, 1, frames, start);
            same_voice_from(v, 1.0, frac, &format!("adpcm, {frames} frames from {start}, from {frac:e}"));
        }
    }
}

/// The plan against the C's own stepping, on steps and fractions of every size: the same frames taken at each
/// sample, the same fraction after each (the plan carries the sum, the C the fraction).
#[test]
fn plan_is_the_c_stepping() {
    let mut rng = Rng(0xA5A5_5A5A_1234_5678);
    for round in 0..40_000 {
        let scale = [1e-6, 0.01, 0.25, 0.5, 1.0, 1.0, 2.0, 8.0, 255.0][round % 9];
        let mut step = (rng.next() >> 11) as f64 / (1u64 << 53) as f64 * scale;
        if round % 5 == 0 {
            step = (step * 48000.0).round() / 48000.0; // (a rate over the mixer's)
        }
        if round % 11 == 0 {
            step = step.ceil(); // (a whole step)
        }
        if step <= 0.0 {
            continue;
        }
        let frac = if round % 7 == 0 { 0.0 } else { (rng.next() >> 11) as f64 / (1u64 << 53) as f64 };
        let avail = (rng.next() % 600) as usize;
        let mut room = Steps::new();
        let p = voice::plan(&mut room, frac, step, avail, 240);
        let (mut f, mut src) = (frac, 0);
        for i in 0..240 {
            let (mut next, mut takes) = (f + step, 0);
            while next >= 1.0 {
                next -= 1.0;
                takes += 1;
            }
            if src + takes > avail.min(RUN_SRC) {
                assert_eq!(p.out(), i, "step {step} from {frac}: where it stops");
                break;
            }
            (f, src) = (next, src + takes);
            assert!(p.out() > i, "step {step} from {frac}: stopped at {} of {avail}", p.out());
            assert_eq!(
                (usize::from(p.at()[i]), p.t()[i].to_bits()),
                (src, (f as f32).to_bits()),
                "step {step} from {frac}: sample {i}"
            );
        }
        assert_eq!((p.src(), p.frac().to_bits()), (src, f.to_bits()), "step {step} from {frac}");
    }
}

#[test]
fn mixes_are_the_c_loops() {
    let mut rng = Rng(42);
    let gains = [
        (0.0, 0.0),
        (1.0, 0.0),
        (0.0, 1.0 / 240.0),
        (0.7, -0.7 / 240.0),
        (-3.0, 0.01),
        (1e-41, 1e-44),
        (f32::NAN, 0.0),
        (1e38, 1e37),
    ];
    for src in [rng.samples(FRAME), hard(&mut rng, FRAME), vec![0.0; FRAME], vec![-0.0; 3], rng.samples(1)] {
        for (g0, dg) in gains {
            let start = hard(&mut rng, src.len());
            let (mut want, mut got) = (start.clone(), start.clone());
            c_mix_ramp(&mut want, &src, g0, dg);
            crate::mix_ramp(&mut got, &src, g0, dg);
            assert_eq!(bits(&want), bits(&got), "ramp {g0} {dg}");
            let (mut want, mut got) = (start.clone(), start.clone());
            for i in 0..src.len() {
                want[i] += src[i] * g0;
            }
            crate::mix_gain(&mut got, &src, g0);
            assert_eq!(bits(&want), bits(&got), "gain {g0}");
            let (mut want, mut got) = (start.clone(), start);
            for i in 0..src.len() {
                want[i] += src[i] * g0 * 0.75;
            }
            crate::mix_gain2(&mut got, &src, g0, 0.75);
            assert_eq!(bits(&want), bits(&got), "downmix {g0}");
        }
    }
}

/// The comparison has teeth: a ramp that starts a sample early (the gain of i, not i + 1) is not the C loop.
#[test]
fn a_broken_ramp_is_caught() {
    fn broken(dst: &mut [f32], src: &[f32], g0: f32, dg: f32) {
        for (i, (d, s)) in dst.iter_mut().zip(src).enumerate() {
            *d += *s * (g0 + dg * i as f32);
        }
    }
    let mut rng = Rng(42);
    let src = rng.samples(FRAME);
    let (mut want, mut got) = (vec![0.0; FRAME], vec![0.0; FRAME]);
    c_mix_ramp(&mut want, &src, 0.2, 0.003);
    broken(&mut got, &src, 0.2, 0.003);
    assert_ne!(bits(&want), bits(&got));
    // (and a decoder that forgets its history between runs is not the C's: two runs against one)
    let v = voice(&mut rng, FORMAT_ADPCM, 1, 400, 0);
    let decoded = |frames: &[u8], wanted: usize| {
        let mut out = vec![MaybeUninit::<f32>::uninit(); wanted];
        let written = voice::Adpcm { coefs: v.coefs, yn1: 0, yn2: 0 }.decode(frames, 0, &mut out);
        // SAFETY: the decoder wrote that many, from the start.
        out[..written].iter().map(|s| unsafe { s.assume_init() }).collect::<Vec<f32>>()
    };
    let (whole, mut halves) = (decoded(&v.data, 200), decoded(&v.data, 98));
    halves.extend(decoded(&v.data[56..], 102));
    assert_eq!((whole.len(), halves.len()), (200, 200));
    assert_eq!(bits(&whole[..98]), bits(&halves[..98]));
    assert_ne!(bits(&whole), bits(&halves));
    // (the decoder says how many samples it wrote: no more than its whole frames hold, which is all a run reads)
    assert_eq!(
        (decoded(&v.data[..16], 200).len(), decoded(&v.data[..15], 200).len(), decoded(&[], 9).len()),
        (28, 14, 0)
    );
}

#[test]
fn silent_is_all_zeros_of_either_sign() {
    assert!(crate::silent(&[]) && crate::silent(&[0.0, -0.0, 0.0]));
    for odd in [1e-45, -1e-45, f32::NAN, f32::INFINITY, 1.0] {
        let mut v = vec![0.0f32; FRAME];
        v[FRAME - 1] = odd;
        assert!(!crate::silent(&v), "{odd}");
    }
    // (it stops at the first sixteen with a sound in them: a sound anywhere is still one, at every length)
    for n in [1, 2, 15, 16, 17, 31, 32, 33, 239, FRAME] {
        let zeros: Vec<f32> = (0..n).map(|i| if i % 3 == 0 { -0.0 } else { 0.0 }).collect();
        assert!(crate::silent(&zeros), "{n} zeros");
        for at in 0..n {
            let mut v = zeros.clone();
            v[at] = if at % 2 == 0 { 1e-45 } else { f32::NAN };
            // SAFETY: the vector, of its length.
            assert!(
                !crate::silent(&v) && unsafe { ffi::hos_audio_dsp_silent(v.as_ptr(), n as i32) } == 0,
                "{at} of {n}"
            );
        }
        // SAFETY: the vector, of its length; then no buffer and no samples, which are silence.
        unsafe {
            assert_eq!(ffi::hos_audio_dsp_silent(zeros.as_ptr(), n as i32), 1);
            assert_eq!(
                (ffi::hos_audio_dsp_silent(core::ptr::null(), 4), ffi::hos_audio_dsp_silent(zeros.as_ptr(), 0)),
                (1, 1)
            );
        }
    }
    // (what the mixer leaves out for it: zeros under a gain that is a number, into a buffer that is never -0)
    let (mut buf, zeros) = ([0.0f32, 1.5, -2.0, 1e-45], [0.0f32, -0.0, 0.0, -0.0]);
    let before = bits(&buf);
    c_mix_ramp(&mut buf, &zeros, -9.9e29, 9.9e29);
    assert_eq!(before, bits(&buf));
}

#[test]
fn biquads_are_the_c_loops() {
    let mut rng = Rng(99);
    let filters: [([f32; 3], [f32; 2]); 6] = [
        ([1.0, 0.0, 0.0], [0.0, 0.0]),
        ([0.2, 0.4, 0.2], [0.5, -0.3]),
        ([0.05, 0.0, 0.0], [0.95, 0.0]),
        ([1.0, -2.0, 1.0], [1.9, -0.95]),
        ([1.0, 1.0, 1.0], [2.5, 1.5]),
        ([f32::NAN, 0.0, 0.0], [0.0, 0.0]),
    ];
    for (b, a) in filters {
        for input in [rng.samples(FRAME), hard(&mut rng, FRAME), vec![-0.0; FRAME], vec![1e-40; FRAME]] {
            let (mut zc, mut zn) = ([0.0f32, -0.0], [0.0f32, -0.0]);
            for _ in 0..3 {
                let (mut want, mut got) = (input.clone(), input.clone());
                c_biquad(&mut want, b, a, &mut zc);
                crate::biquad(&mut got, &b, &a, &mut zn);
                assert_eq!((bits(&want), bits(&zc)), (bits(&got), bits(&zn)), "{b:?} {a:?}");
            }
        }
    }
    // (a filter that ran away: silence and a state that starts over)
    let mut s = vec![1.0f32; FRAME];
    let mut z = [f32::MAX, 0.0];
    crate::biquad(&mut s, &[1.0, 1.0, 1.0], &[3.0, 3.0], &mut z);
    assert!(crate::silent(&s) && z == [0.0, 0.0]);

    for (b, a) in
        [([16384i16, 0, 0], [0i16, 0]), ([3000, 6000, 3000], [9000, -5000]), ([32767, 32767, 32767], [32767, 32767])]
    {
        let input: Vec<i32> = (0..FRAME).map(|i| (rng.next() as i32) >> (i % 20)).collect();
        let (mut sc, mut sn) = ([0.0f32; 4], [0.0f32; 4]);
        for _ in 0..3 {
            let (bf, af) = (b.map(|v| f32::from(v) / 16384.0), a.map(|v| f32::from(v) / 16384.0));
            let want: Vec<i32> = input
                .iter()
                .map(|x| {
                    let x = *x as f32;
                    let mut y = x * bf[0] + sc[0] * bf[1] + sc[1] * bf[2] + sc[2] * af[0] + sc[3] * af[1];
                    if !y.is_finite() {
                        y = 0.0;
                        sc = [0.0; 4];
                    }
                    let o = if y < -2147483648.0 {
                        i32::MIN
                    } else if y > 2147483520.0 {
                        2147483520
                    } else {
                        y as i32
                    };
                    sc = [x, sc[0], y, sc[2]];
                    o
                })
                .collect();
            let mut got = vec![0i32; FRAME];
            crate::biquad_q14(&mut got, &input, &b, &a, &mut sn);
            assert_eq!((want, bits(&sc)), (got, bits(&sn)), "{b:?} {a:?}");
        }
    }
}

#[test]
fn conversions_are_the_c_loops() {
    let mut rng = Rng(5);
    let mut src = hard(&mut rng, 4000);
    // (ties, the edges of an int32, the smallest values)
    for v in [
        0.5,
        1.5,
        2.5,
        -0.5,
        -1.5,
        -2.5,
        2147483520.0,
        2147483392.0,
        -2147483648.0,
        -2147483904.0,
        0.49999997,
        8388607.5,
    ] {
        src.push(v / 32768.0);
    }
    for v in [1.0, -1.0, 32767.0 / 32768.0, 65535.996, -65536.0, 65536.0, 1.0000001, -1.0000305] {
        src.push(v);
    }
    let mut got = vec![0i32; src.len()];
    crate::to_pcm32(&mut got, &src);
    let want: Vec<i32> = src.iter().map(|s| c_fx_pcm(*s)).collect();
    assert_eq!(want, got);
    assert_eq!(
        (c_fx_pcm(0.5 / 32768.0), c_fx_pcm(1.5 / 32768.0), c_fx_pcm(2.5 / 32768.0), c_fx_pcm(-2.5 / 32768.0)),
        (0, 2, 2, -2)
    );
    assert_eq!(
        (c_fx_pcm(f32::NAN), c_fx_pcm(65535.996), c_fx_pcm(-70000.0), c_fx_pcm(f32::INFINITY)),
        (0, i32::MAX, i32::MIN, i32::MAX)
    );

    let mut back = vec![0.0f32; got.len()];
    crate::from_pcm32(&mut back, &got);
    let want: Vec<f32> = got.iter().map(|s| *s as f32 * (1.0 / 32768.0)).collect();
    assert_eq!(bits(&want), bits(&back));

    for channels in [2usize, 6] {
        let mut planar = hard(&mut rng, channels * FRAME);
        for (i, s) in planar.iter_mut().enumerate().filter(|(i, _)| i % 7 != 3) {
            *s = if i % 5 == 0 { *s / 30000.0 } else { *s / 70000.0 }; // (most within range, some clipped)
        }
        planar[0] = 1.0;
        planar[1] = -1.0000305;
        planar[2] = 32767.9 / 32767.0;
        let mut got = vec![0i16; channels * FRAME];
        crate::to_s16(&mut got, &planar, FRAME);
        for i in 0..FRAME {
            for ch in 0..channels {
                assert_eq!(
                    got[i * channels + ch],
                    c_s16(planar[ch * FRAME + i]),
                    "{} at {i}/{ch}",
                    planar[ch * FRAME + i]
                );
            }
        }
        assert_eq!((got[0], c_s16(f32::NAN), c_s16(2.0), c_s16(-2.0)), (32767, 0, 32767, -32768));

        // the limiter, as render_frame's
        let mut planar = rng.samples(channels * FRAME);
        planar[5] = f32::NAN;
        planar[FRAME + 9] = 40.0;
        for (gain_in, threshold, gain_out) in [(1.0, 1.0, 1.0), (1.5, 0.5, 0.8), (4.0, 0.1, 2.0)] {
            let (mut want, mut env_c) = (planar.clone(), 0.9f32);
            for i in 0..FRAME {
                let mut x = 0.0f32;
                for ch in 0..channels {
                    x = x.max(want[ch * FRAME + i].abs());
                }
                x *= gain_in;
                let w = if x > threshold { threshold / x } else { 1.0 };
                env_c = if w < env_c { w } else { env_c + (w - env_c) * 0.0004 };
                for ch in 0..channels {
                    want[ch * FRAME + i] *= gain_in * env_c * gain_out;
                }
            }
            let mut got = planar.clone();
            let env = crate::limit(&mut got, FRAME, gain_in, threshold, gain_out, 0.9);
            assert_eq!(bits(&want), bits(&got));
            assert_f32_eq_nan_class(env_c, env);
        }
    }
}

// ---- the C's side of the boundary ----

/// `host/audio_dsp.h` says what this crate says: the largest step, the formats' numbers and the run's size (the
/// header's `_Static_assert` and `ffi.rs`'s hold each side's layout to the number; this holds the two numbers, and
/// the constants no compiler compares, to each other).
#[test]
fn the_header_is_the_crate() {
    let header = include_str!("../../../../host/audio_dsp.h");
    let after = |text: &str| {
        let rest = &header[header.find(text).unwrap_or_else(|| panic!("{text} is not in the header")) + text.len()..];
        rest.split(|c: char| !(c.is_ascii_digit() || c == '.')).next().unwrap().to_owned()
    };
    assert_eq!(after("#define HOS_AUDIO_DSP_STEP_MAX ").parse::<f64>().unwrap(), voice::STEP_MAX);
    assert_eq!(after("HOS_AUDIO_DSP_PCM16 = ").parse::<i32>().unwrap(), FORMAT_PCM16);
    assert_eq!(after("HOS_AUDIO_DSP_ADPCM = ").parse::<i32>().unwrap(), FORMAT_ADPCM);
    assert_eq!(after("sizeof(HosAudioVoiceRun) == ").parse::<usize>().unwrap(), size_of::<VoiceRun>());
    for (field, at) in [("frac", core::mem::offset_of!(VoiceRun, frac)), ("out", core::mem::offset_of!(VoiceRun, out))]
    {
        assert_eq!(after(&format!("offsetof(HosAudioVoiceRun, {field}) == ")).parse::<usize>().unwrap(), at, "{field}");
    }
}

/// The level's name the mixer logs is the level a call runs at, for every level the CPU has.
#[test]
fn the_tier_name_is_the_level_a_call_takes() {
    let names = ["baseline", "sse4.1", "avx2"];
    for tier in Tier::supported() {
        // SAFETY: a string that lasts the program.
        let name = tier.run_at(|| unsafe { core::ffi::CStr::from_ptr(ffi::hos_audio_dsp_tier_name()) });
        assert_eq!(name.to_str().unwrap(), names[usize::from(tier.level() - Tier::BASELINE)]);
    }
    // SAFETY: as above.
    let now = unsafe { core::ffi::CStr::from_ptr(ffi::hos_audio_dsp_tier_name()) };
    assert_eq!(now.to_str().unwrap(), names[Tier::supported().count() - 1], "the CPU's highest");
    // (a cap above the CPU's level is the CPU's level, never more: the only cap tried here, since the level is every
    // test's; the fixture caps it lower, in the mixer)
    let top = Tier::supported().last().unwrap();
    assert_eq!((Tier::cap(u8::MAX), ffi::hos_audio_dsp_tier_cap(i32::MAX)), (top, i32::from(top.level())));
}

// ---- every level's build against the baseline's ----

/// What every exported kernel gives and leaves behind on the same inputs, through the functions the C calls: the
/// floats as [`bits`] (every NaN the one NaN), the rest as they are. The inputs are the other tests' worst: values
/// that are not numbers, infinities, denormals, zeros of both signs, clipping, ties, lengths that are no multiple
/// of a vector's (so a build's tail loop runs too) and lengths below one.
fn every_kernel() -> Vec<u32> {
    let mut rng = Rng(0x5EED_0FA1_1713_5001);
    let mut seen: Vec<u32> = Vec::new();
    let lengths = [FRAME, 1, 3, 7, 15, 16, 17, 31, 33, 63, 65, 239];
    let gains = [(0.0, 0.0), (0.7, -0.7 / 240.0), (-3.0, 0.01), (1e-41, 1e-44), (f32::NAN, 0.0), (1e38, 1e37)];
    for n in lengths {
        let len = n as i32;
        for src in [rng.samples(n), hard(&mut rng, n), vec![-0.0; n], vec![1e-40; n]] {
            let start = hard(&mut rng, n);
            for (g0, dg) in gains {
                let (mut ramp, mut gain, mut gain2) = (start.clone(), start.clone(), start.clone());
                // SAFETY (every call here): the vectors named, of the lengths given.
                unsafe {
                    ffi::hos_audio_dsp_mix_ramp(ramp.as_mut_ptr(), src.as_ptr(), len, g0, dg);
                    ffi::hos_audio_dsp_mix_gain(gain.as_mut_ptr(), src.as_ptr(), len, g0);
                    ffi::hos_audio_dsp_mix_gain2(gain2.as_mut_ptr(), src.as_ptr(), len, g0, 0.75);
                }
                for v in [ramp, gain, gain2] {
                    seen.extend(bits(&v));
                }
            }
            // SAFETY: as above.
            seen.push(unsafe { ffi::hos_audio_dsp_silent(src.as_ptr(), len) } as u32);
            // (and a sound at the end of zeros alone: read whole, not left at the first sixteen)
            let mut last = vec![0.0f32; n];
            last[n - 1] = 1e-45;
            // SAFETY: as above.
            seen.push(unsafe { ffi::hos_audio_dsp_silent(last.as_ptr(), len) } as u32);

            for (b, a) in
                [([0.2f32, 0.4, 0.2], [0.5f32, -0.3]), ([1.0, -2.0, 1.0], [1.9, -0.95]), ([f32::NAN; 3], [0.0; 2])]
            {
                let (mut samples, mut z) = (src.clone(), [0.0f32, -0.0]);
                for _ in 0..2 {
                    // SAFETY: as above; three, two and two values.
                    unsafe {
                        ffi::hos_audio_dsp_biquad(samples.as_mut_ptr(), len, b.as_ptr(), a.as_ptr(), z.as_mut_ptr())
                    };
                    seen.extend(bits(&samples));
                    seen.extend(bits(&z));
                }
            }

            // (the effects' edges: ties and the ends of an int32 among the samples)
            let mut edges = src.clone();
            for (e, v) in edges.iter_mut().zip([0.5, 1.5, 2.5, -2.5, 2147483520.0, -2147483904.0, 8388607.5f32]) {
                *e = v / 32768.0;
            }
            let (mut pcm, mut filtered, mut back) = (vec![0i32; n], vec![0i32; n], vec![0.0f32; n]);
            let (b, a, mut st) = ([3000i16, 6000, 3000], [9000i16, -5000], [0.0f32; 4]);
            // SAFETY: as above; three, two and four values.
            unsafe {
                ffi::hos_audio_dsp_to_pcm32(pcm.as_mut_ptr(), edges.as_ptr(), len);
                ffi::hos_audio_dsp_biquad_q14(
                    filtered.as_mut_ptr(),
                    pcm.as_ptr(),
                    b.as_ptr(),
                    a.as_ptr(),
                    st.as_mut_ptr(),
                    len,
                );
                ffi::hos_audio_dsp_from_pcm32(back.as_mut_ptr(), filtered.as_ptr(), len);
            }
            seen.extend(pcm.iter().chain(&filtered).map(|v| *v as u32));
            seen.extend(bits(&back));
            seen.extend(bits(&st));
        }

        // the device's end: the limiter, then PCM16 (most samples within range, some clipped, some not numbers)
        for channels in [1usize, 2, 6] {
            let mut planar = hard(&mut rng, channels * n);
            for (i, s) in planar.iter_mut().enumerate().filter(|(i, _)| i % 7 != 3) {
                *s = if i % 5 == 0 { *s / 30000.0 } else { *s / 70000.0 };
            }
            let mut pcm = vec![0i16; channels * n];
            for (gain_in, threshold, gain_out) in [(1.0, 1.0, 1.0), (1.5, 0.5, 0.8), (4.0, 0.1, 2.0)] {
                // SAFETY: as above; `channels` channels of `n`.
                let env = unsafe {
                    ffi::hos_audio_dsp_to_s16(pcm.as_mut_ptr(), planar.as_ptr(), channels as i32, len);
                    ffi::hos_audio_dsp_limit(
                        planar.as_mut_ptr(),
                        channels as i32,
                        len,
                        gain_in,
                        threshold,
                        gain_out,
                        0.9,
                    )
                };
                seen.extend(pcm.iter().map(|v| *v as u32));
                seen.extend(bits(&planar));
                seen.extend(bits(&[env]));
            }
        }
    }

    // the voices' runs: both formats, every step, wave buffers that end within a frame, ADPCM headers no encoder
    // writes; the samples, how many, and the state each run leaves
    let mut voices: Vec<CVoice> = Vec::new();
    for channels in [1, 2, 6, 8] {
        voices.push(voice(&mut rng, FORMAT_PCM16, channels, 5000, 5));
    }
    for start in [0, 5, 13, 27] {
        voices.push(voice(&mut rng, FORMAT_ADPCM, 1, 7000, start));
    }
    voices.push(voice(&mut rng, FORMAT_PCM16, 2, 100, 0));
    voices.push(voice(&mut rng, FORMAT_ADPCM, 1, 100, 0));
    let mut wild = voice(&mut rng, FORMAT_ADPCM, 1, 7000, 3);
    for (i, b) in wild.data.iter_mut().enumerate() {
        *b = (i * 37 + 11) as u8 | if i % 8 == 0 { 0x0C } else { 0 };
    }
    wild.coefs = [i16::MIN, i16::MIN, i16::MAX, i16::MAX, -1, 1, 0, 0, 2048, -2048, 30000, -30000, 7, 9, -32768, 32767];
    voices.push(wild);
    let mut odd = voice(&mut rng, FORMAT_PCM16, 2, 5000, 0);
    (odd.prev[0], odd.cur[1]) = (f32::NAN, -0.0);
    voices.push(odd);
    // (a step of exactly 1 from each fraction its own path turns on: none, one the first sum rounds away, the largest)
    for v in &voices {
        for frac in [0.0, 2f64.powi(-60), 1.0 - f64::EPSILON / 2.0] {
            let mut v = clone(v);
            v.frac = frac;
            let mut out = [[0.0f32; FRAME]; 8];
            seen.push(native_render(&mut v, &mut out, 3, 1.0, 0.5, 0.001) as u32);
            seen.extend(out[..v.channels].iter().flat_map(|ch| bits(ch)));
            seen.extend([v.pos as u32, v.frac.to_bits() as u32, (v.frac.to_bits() >> 32) as u32, v.yn1 as u32]);
        }
    }
    for v in &voices {
        for step in STEPS {
            let mut v = clone(v);
            v.frac = 0.37;
            for (frame, (vol0, dvol)) in [(0.5, 0.001), (0.0, 0.0), (f32::INFINITY, -1e-41)].into_iter().enumerate() {
                let mut out = [[0.0f32; FRAME]; 8];
                let n = native_render(&mut v, &mut out, frame * 17, step, vol0, dvol);
                seen.push(n as u32);
                seen.extend(out[..v.channels].iter().flat_map(|ch| bits(ch)));
                seen.extend([v.pos as u32, v.frac.to_bits() as u32, (v.frac.to_bits() >> 32) as u32]);
                seen.extend([v.yn1 as u32, v.yn2 as u32]);
                seen.extend(bits(&v.prev).into_iter().chain(bits(&v.cur)));
            }
        }
    }
    seen
}

/// Every level the CPU has gives the baseline's bits, kernel by kernel: the build a call takes is nothing a sample
/// shows. (A CPU without a level does not try it: the level's build would not run.)
#[test]
fn all_supported_isa_tiers_match_baseline() {
    let tiers: Vec<Tier> = Tier::supported().collect();
    assert_eq!(tiers[0].level(), Tier::BASELINE);
    assert!(tiers.windows(2).all(|w| w[1].level() == w[0].level() + 1) && tiers.len() <= usize::from(Tier::AVX2));
    assert_eq!(Tier::current(), *tiers.last().unwrap(), "a call takes the highest level the CPU has");
    let baseline = tiers[0].run_at(|| {
        assert_eq!(Tier::current().level(), Tier::BASELINE);
        every_kernel()
    });
    assert!(baseline.len() > 300_000, "{} values compared", baseline.len());
    for tier in &tiers[1..] {
        let got = tier.run_at(|| {
            assert_eq!(Tier::current(), *tier);
            every_kernel()
        });
        assert_eq!(got.len(), baseline.len(), "level {}", tier.level());
        if let Some(at) = (0..got.len()).find(|i| got[*i] != baseline[*i]) {
            panic!("level {}: value {at} is {:#010x}, the baseline's {:#010x}", tier.level(), got[at], baseline[at]);
        }
    }
    assert_eq!(Tier::current(), *tiers.last().unwrap(), "the level is the CPU's again after the comparison");
    println!("levels compared with the baseline: {:?}", tiers[1..].iter().map(|t| t.level()).collect::<Vec<_>>());
    // (the comparison has teeth: one sample's last bit is seen)
    let mut other = baseline.clone();
    other[baseline.len() / 2] ^= 1;
    assert_ne!(other, baseline);
}

#[test]
fn plan_and_unit_reject_out_of_range_inputs() {
    let mut room = voice::Steps::new();
    let line = [0.25f32, -0.5f32];
    let mut out = [core::mem::MaybeUninit::new(0.0f32); 4];
    for (frac, step) in [
        (2.0, 4_294_967_295.0),
        (1.0, 1.0),
        (-0.1, 1.0),
        (f64::NAN, 1.0),
        (0.5, 0.0),
        (0.5, -1.0),
        (0.5, voice::STEP_MAX + 1.0),
        (0.5, f64::INFINITY),
        (0.5, f64::NAN),
    ] {
        let p = voice::plan(&mut room, frac, step, voice::RUN_SRC, 2);
        assert_eq!(p.out(), 0, "plan accepted out-of-range ({frac}, {step})");
        assert_eq!(p.src(), 0, "plan took src frames for out-of-range ({frac}, {step})");
        voice::interpolate(&mut out, &line, &p, 0, 1.0, 0.0);
    }
    for frac in [-0.1, 1.0, 2.0, f64::INFINITY, f64::NAN] {
        let u = voice::unit(frac, 4, 4);
        assert_eq!(u.out(), 0, "unit accepted out-of-range frac {frac}");
        assert_eq!(u.src(), 0, "unit took src frames for out-of-range frac {frac}");
        voice::interpolate_unit(&mut out, &line, &u, 0, 1.0, 0.0);
    }
}

/// The run kernel's time against the stepping above: a look, never a failure, and a rough one (the tests' profiles
/// keep the overflow checks the game's leaves out). Opt-in via
/// `cargo test -p hos-audio-dsp --release -- --ignored --nocapture`. The C itself, in the mixer, built as the game
/// is, is timed by `host/tests/audio/native_dsp.c --bench`.
#[test]
#[ignore = "opt-in benchmark: cargo test -p hos-audio-dsp --release -- --ignored --nocapture"]
fn timing() {
    fn best(mut f: impl FnMut()) -> f64 {
        (0..7)
            .map(|_| {
                let t = Instant::now();
                f();
                t.elapsed().as_secs_f64()
            })
            .fold(f64::MAX, f64::min)
    }
    let rounds = if cfg!(debug_assertions) { 20 } else { 2000 };
    let mut rng = Rng(1);
    let mut line = |what: &str, format: i32, channels: usize, step: f64| {
        let v = voice(&mut rng, format, channels, 1 << 20, 0);
        let mut out = [[0.0f32; FRAME]; 8];
        let (mut c, mut n) = (clone(&v), clone(&v));
        let tc = best(|| {
            c.pos = 0;
            for _ in 0..rounds {
                c.render(&mut out, 0, step, 1.0, 0.0);
            }
        });
        let tn = best(|| {
            n.pos = 0;
            for _ in 0..rounds {
                native_render(&mut n, &mut out, 0, step, 1.0, 0.0);
            }
        });
        let ns = 1e9 / rounds as f64;
        println!("timing: {what}: {:.0} ns a frame stepped, {:.0} ns as runs ({:.1}x)", tc * ns, tn * ns, tc / tn);
    };
    line("ADPCM mono, 32 kHz", FORMAT_ADPCM, 1, 32000.0 / 48000.0);
    line("ADPCM mono, pitch 1.5", FORMAT_ADPCM, 1, 1.5);
    line("PCM16 mono, 48 kHz", FORMAT_PCM16, 1, 1.0);
    line("PCM16 stereo, 44.1 kHz", FORMAT_PCM16, 2, 44100.0 / 48000.0);

    // each level's build of each kernel, a frame of the mixer's: which gain from a wider build, and which (the
    // recurrences) do not. The filters pass the signal through and the limiter's gain is 1, so a frame's samples are
    // the same every round.
    let per_level = |what: &str, f: &mut dyn FnMut()| {
        let times: Vec<String> = Tier::supported()
            .map(|tier| {
                let t = tier.run_at(|| {
                    best(|| {
                        for _ in 0..rounds {
                            f();
                        }
                    })
                });
                format!("level {} {:.0} ns", tier.level(), t * 1e9 / rounds as f64)
            })
            .collect();
        println!("timing: {what}: {}", times.join(", "));
    };
    let (src, mut dst) = (rng.samples(6 * FRAME), vec![0.0f32; 6 * FRAME]);
    let (mut ints, mut ints_out, mut pcm) = (vec![0i32; FRAME], vec![0i32; FRAME], vec![0i16; 6 * FRAME]);
    let (b, a, mut z, mut st) = ([1.0f32, 0.0, 0.0], [0.0f32; 2], [0.0f32; 2], [0.0f32; 4]);
    let (bq, aq) = ([16384i16, 0, 0], [0i16; 2]);
    let (n, d, s, i, o) = (FRAME as i32, dst.as_mut_ptr(), src.as_ptr(), ints.as_mut_ptr(), ints_out.as_mut_ptr());
    // SAFETY (every call below): the vectors above, of the lengths given.
    per_level("mix_ramp", &mut || unsafe { ffi::hos_audio_dsp_mix_ramp(d, s, n, 0.5, 1e-4) });
    per_level("mix_gain", &mut || unsafe { ffi::hos_audio_dsp_mix_gain(d, s, n, 0.5) });
    per_level("mix_gain2", &mut || unsafe { ffi::hos_audio_dsp_mix_gain2(d, s, n, 0.5, 0.7) });
    per_level("silent (zeros)", &mut || {
        let ptr = std::hint::black_box(i.cast());
        std::hint::black_box(unsafe { ffi::hos_audio_dsp_silent(ptr, n) });
    });
    per_level("biquad", &mut || unsafe { ffi::hos_audio_dsp_biquad(d, n, b.as_ptr(), a.as_ptr(), z.as_mut_ptr()) });
    per_level("to_pcm32", &mut || unsafe { ffi::hos_audio_dsp_to_pcm32(i, s, n) });
    per_level("biquad_q14", &mut || unsafe {
        ffi::hos_audio_dsp_biquad_q14(o, i, bq.as_ptr(), aq.as_ptr(), st.as_mut_ptr(), n);
    });
    per_level("from_pcm32", &mut || unsafe { ffi::hos_audio_dsp_from_pcm32(d, i, n) });
    dst.copy_from_slice(&src);
    let d = dst.as_mut_ptr();
    per_level("limit, 6 channels", &mut || _ = unsafe { ffi::hos_audio_dsp_limit(d, 6, n, 1.0, 10.0, 1.0, 1.0) });
    per_level("to_s16, 6 channels", &mut || unsafe { ffi::hos_audio_dsp_to_s16(pcm.as_mut_ptr(), s, 6, n) });
    for (what, format, channels, step) in [
        ("run, ADPCM mono, 32 kHz", FORMAT_ADPCM, 1, 32000.0 / 48000.0),
        ("run, PCM16 mono, 48 kHz", FORMAT_PCM16, 1, 1.0),
        ("run, PCM16 stereo, 44.1 kHz", FORMAT_PCM16, 2, 44100.0 / 48000.0),
    ] {
        let mut v = voice(&mut rng, format, channels, 1 << 20, 0);
        let mut out = [[0.0f32; FRAME]; 8];
        per_level(what, &mut || {
            (v.pos, v.frac) = (0, 0.0);
            native_render(&mut v, &mut out, 0, step, 1.0, 0.0);
        });
    }
}
