//! The audio renderer's mixing loops on host code (`HOS_NATIVE_AUDIO_DSP`, on unless it is 0): the kernels
//! `host/nn_audio.c` calls through `host/audio_dsp.h` ([`ffi`]) in place of its own loops.
//!
//! Each kernel gives its C loop's bits exactly: the same operations on the same values in the same order (the game's
//! C is built with no contraction, and Rust never contracts), so the switch can be flipped between two frames
//! (`HOS_AB`) and a run with it off is the sound of a run with it on. `host/tests/audio/native_dsp.c` holds the two
//! to each other on the mixer itself, and times them.
//!
//! What is here, and why it is faster than the loop it stands for:
//! - [`voice`]: a voice's run of source frames within one wave buffer, decoded (PCM16, ADPCM) and resampled in one
//!   call. The C takes each source frame through a call that copies the wave buffer's description, checks its range
//!   and divides the ADPCM position; here the range is checked once a run and the loops are flat.
//! - [`mix_ramp`], [`mix_gain`], [`mix_gain2`]: a buffer added to another under a gain. Flat loops over slices that
//!   do not alias, which the compiler turns into vector code, as wide as the CPU it runs on takes ([`tier`]).
//! - [`biquad`], [`biquad_q14`]: the voices' and the mixes' filters. A recurrence, so no faster than the C: here so
//!   that the whole voice path stays on one side.
//! - [`to_pcm32`], [`from_pcm32`], [`limit`], [`to_s16`]: the effects' edges and the last step to the device.
//!
//! The kernels are `#[inline(always)]`: [`ffi`] compiles each into a build a CPU level ([`tier`]), and a function
//! left out of line would be the baseline's in every one of them.
//!
//! Nothing here is skipped that the C runs unless the result is the same bits: [`silent`] lets the mixer leave a
//! voice's channel of zeros out of the mixes (a sum that starts at +0 stays what it was), and that is all. An enabled
//! filter whose coefficients pass the signal through is still run: its state takes the signal's signed zeros.
//!
//! What the game's memory must be for [`ffi::hos_audio_dsp_voice_run`]: a wave buffer's data mapped, written and
//! left unchanged from `AppendWaveBuffer` until the buffer is released (`nn::audio`'s rule, and the C loops' own).

pub mod ffi;
pub mod tier;
pub mod voice;

#[cfg(test)]
mod tests;

/// `dst[i] += src[i] * (g0 + dg * (i + 1))`: a voice's channel into a mix buffer, its volume ramped over the frame.
#[inline(always)]
pub fn mix_ramp(dst: &mut [f32], src: &[f32], g0: f32, dg: f32) {
    for (i, (d, s)) in (1i32..).zip(dst.iter_mut().zip(src)) {
        *d += *s * (g0 + dg * i as f32);
    }
}

/// `dst[i] += src[i] * g`: a mix buffer into another.
#[inline(always)]
pub fn mix_gain(dst: &mut [f32], src: &[f32], g: f32) {
    for (d, s) in dst.iter_mut().zip(src) {
        *d += *s * g;
    }
}

/// `dst[i] += src[i] * g * side`: the final mix's buffer into one side of the stereo downmix.
#[inline(always)]
pub fn mix_gain2(dst: &mut [f32], src: &[f32], g: f32, side: f32) {
    for (d, s) in dst.iter_mut().zip(src) {
        *d += *s * g * side;
    }
}

/// Whether every sample is a zero (of either sign). Sixteen samples at a time, and no further than the first
/// sixteen with a sound in them: a channel that plays is told apart at once, and only one of zeros is read whole.
#[inline(always)]
pub fn silent(samples: &[f32]) -> bool {
    #[inline(always)]
    fn zeros(samples: &[f32]) -> bool {
        samples.iter().fold(0u32, |a, s| a | (s.to_bits() << 1)) == 0
    }
    let (sixteens, rest) = samples.as_chunks::<16>();
    sixteens.iter().all(|sixteen| zeros(sixteen)) && zeros(rest)
}

/// A voice's biquad filter over a frame, in place (transposed direct form II; `a` is the feedback already negated).
/// A filter that ran away (a state that is not a number) starts over, and the frame is silence.
#[inline(always)]
pub fn biquad(samples: &mut [f32], b: &[f32; 3], a: &[f32; 2], z: &mut [f32; 2]) {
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

/// A mix's biquad filter effect: Q14 coefficients, the console's int32 samples, single precision, direct form I
/// (`st`: the last two inputs, then the last two outputs). A sample that is not a number is 0 and the state starts
/// over.
#[inline(always)]
pub fn biquad_q14(out: &mut [i32], input: &[i32], b: &[i16; 3], a: &[i16; 2], st: &mut [f32; 4]) {
    let b = b.map(|v| f32::from(v) / 16384.0);
    let a = a.map(|v| f32::from(v) / 16384.0);
    for (o, i) in out.iter_mut().zip(input) {
        let x = *i as f32;
        let mut y = x * b[0] + st[0] * b[1] + st[1] * b[2] + st[2] * a[0] + st[3] * a[1];
        if !y.is_finite() {
            y = 0.0;
            *st = [0.0; 4];
        }
        // (the largest float below 2^31, as the C clamps: a cast alone would give i32::MAX above it)
        *o = y.clamp(-2147483648.0, 2147483520.0) as i32;
        st[1] = st[0];
        st[0] = x;
        st[3] = st[2];
        st[2] = y;
    }
}

/// Mix samples to the console's int32 samples in PCM16 units (x 32768, rounded to nearest, ties to even; not a
/// number: 0).
#[inline(always)]
pub fn to_pcm32(dst: &mut [i32], src: &[f32]) {
    for (d, s) in dst.iter_mut().zip(src) {
        let v = *s * 32768.0;
        // (the cast saturates and gives 0 for a NaN; from the largest float below 2^31 up, the C gives INT32_MAX)
        *d = if v >= 2147483520.0 { i32::MAX } else { v.round_ties_even() as i32 };
    }
}

/// The console's int32 samples back to mix samples.
#[inline(always)]
pub fn from_pcm32(dst: &mut [f32], src: &[i32]) {
    for (d, s) in dst.iter_mut().zip(src) {
        *d = *s as f32 * (1.0 / 32768.0);
    }
}

/// The light limiter over the device's channels (`planar`: each channel's `frames` samples, one channel after
/// another): fast attack, slow release, one gain for every channel. `env` is the envelope the last frame ended with;
/// the one this frame ends with is returned.
#[inline(always)]
pub fn limit(planar: &mut [f32], frames: usize, gain_in: f32, threshold: f32, gain_out: f32, mut env: f32) -> f32 {
    if frames == 0 {
        return env;
    }
    for i in 0..frames {
        let mut x = 0.0f32;
        for ch in planar.chunks_exact(frames) {
            x = x.max(ch[i].abs());
        }
        x *= gain_in;
        let want = if x > threshold { threshold / x } else { 1.0 };
        env = if want < env { want } else { env + (want - env) * 0.0004 };
        let g = gain_in * env * gain_out;
        for ch in planar.chunks_exact_mut(frames) {
            ch[i] *= g;
        }
    }
    env
}

/// The device's channels (`planar`, as [`limit`]'s) to interleaved PCM16: x 32767, clipped, toward zero; not a
/// number: 0.
#[inline(always)]
pub fn to_s16(pcm: &mut [i16], planar: &[f32], frames: usize) {
    if frames == 0 {
        return;
    }
    let channels = planar.len() / frames;
    for (ch, row) in planar.chunks_exact(frames).enumerate() {
        for (frame, s) in pcm.chunks_exact_mut(channels).zip(row) {
            // (the cast is the C's: toward zero, clipped to the type, 0 for a NaN)
            frame[ch] = (*s * 32767.0) as i16;
        }
    }
}
