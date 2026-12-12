//! The kernels' C side (`host/audio_dsp.h`): what `host/nn_audio.c` calls. Each function makes slices of the
//! mixer's buffers and calls the kernel; a call with no buffer or no samples does nothing. No function allocates,
//! locks or panics on what the mixer can pass.
//!
//! Each is written once, as a private function that is inlined whole (with the kernel it calls) into a build a CPU
//! level, and exported by `tiered!` as the function that takes the build for the CPU it runs on
//! ([`crate::tier::Tier`]): the same bits from every build.
//!
//! What a slice is made of here, and what never is:
//! - the mixer's own buffers and state (its statics, and its locals it has written), under the audio lock: `&[T]` and
//!   `&mut [T]`, through [`input`] and [`output`], which make none of a null pointer or of no values;
//! - a voice's output frame, a local of the mixer's that it does not clear: `&mut [MaybeUninit<f32>]`, written only;
//! - the game's wave data: never a reference. It is loaded through the raw pointer, each byte once, and only the
//!   frames the run takes ([`hos_audio_dsp_voice_run`]). The loads are plain ones, so the bytes must be mapped,
//!   written before and left unchanged for as long as the mixer holds the wave buffer: from the game's
//!   `AppendWaveBuffer` until the buffer is released, which is `nn::audio`'s rule for the game and what the mixer's
//!   own C loops need of it too.
#![allow(unsafe_code)]

use core::ffi::{c_char, c_int};
use core::mem::MaybeUninit;
use core::slice;

use crate::tier::Tier;
use crate::voice::{self, Adpcm, RUN_SRC, Run, STEP_MAX, Steps};

/// Exports `$kernel` (a function of this module, inlined whole) to the C as `$export`: compiled once for each of
/// [`crate::tier::Tier`]'s levels, the call taking the highest the CPU has.
macro_rules! tiered {
    ($export:ident = $kernel:ident($($arg:ident: $ty:ty),*) $(-> $ret:ty)?) => {
        #[doc = concat!("`", stringify!($kernel), "` as the C calls it, in the build for the CPU's level.")]
        ///
        /// # Safety
        #[doc = concat!("`", stringify!($kernel), "`'s.")]
        #[unsafe(no_mangle)]
        pub unsafe extern "C" fn $export($($arg: $ty),*) $(-> $ret)? {
            #[cfg(target_arch = "x86_64")]
            {
                #[target_feature(enable = "sse4.1")]
                unsafe fn sse41($($arg: $ty),*) $(-> $ret)? {
                    // SAFETY: the kernel's contract, which is this function's.
                    unsafe { $kernel($($arg),*) }
                }
                #[target_feature(enable = "avx2,fma")]
                unsafe fn avx2($($arg: $ty),*) $(-> $ret)? {
                    // SAFETY: the kernel's contract, which is this function's.
                    unsafe { $kernel($($arg),*) }
                }
                // SAFETY (each arm): the CPU has the features the build is compiled for, a `Tier` of that level
                // being made only once `is_x86_feature_detected!` has reported them all (`tier.rs`); and the
                // kernel's contract is the caller's, passed on as it came.
                match $crate::tier::Tier::current().level() {
                    $crate::tier::Tier::AVX2 => return unsafe { avx2($($arg),*) },
                    $crate::tier::Tier::SSE41 => return unsafe { sse41($($arg),*) },
                    _ => {}
                }
            }
            // SAFETY: the kernel's contract is the caller's.
            unsafe { $kernel($($arg),*) }
        }
    };
}

/// `HOS_AUDIO_DSP_PCM16`: a voice of interleaved PCM16.
pub const FORMAT_PCM16: i32 = 1;
/// `HOS_AUDIO_DSP_ADPCM`: a mono ADPCM voice.
pub const FORMAT_ADPCM: i32 = 2;
/// A voice's channels at most (the mixer's `MAX_CH`).
pub const MAX_CH: usize = 8;

/// `HosAudioVoiceRun`: a voice's state for a run within its current wave buffer.
#[repr(C)]
pub struct VoiceRun {
    /// The wave buffer's data, as the host sees it.
    pub data: *const u8,
    /// Its size in bytes.
    pub size: u64,
    /// The next source frame; moved on by the frames the run took.
    pub pos: i64,
    /// The wave buffer's end, in source frames.
    pub end: i64,
    /// The position's fraction; the run's last on return.
    pub frac: f64,
    /// Source frames an output sample.
    pub step: f64,
    /// The source frame before the last, a value a channel; the run's on return.
    pub prev: *mut f32,
    /// The last source frame, a value a channel; the run's on return.
    pub cur: *mut f32,
    /// ADPCM: the voice's sixteen coefficients.
    pub coefs: *const i16,
    /// The output: channel `c`'s frame at `out + c * stride`.
    pub out: *mut f32,
    /// Samples in a channel's frame.
    pub stride: i32,
    /// The first output sample of the run, in the frame.
    pub first: i32,
    /// Output samples wanted at most (`first + count` is at most `stride`).
    pub count: i32,
    /// [`FORMAT_PCM16`] or [`FORMAT_ADPCM`].
    pub format: i32,
    /// The voice's channels.
    pub channels: i32,
    /// The volume the frame starts from.
    pub vol0: f32,
    /// Its change a sample.
    pub dvol: f32,
    /// ADPCM: the last sample decoded; the run's on return.
    pub yn1: i16,
    /// ADPCM: the one before it; the run's on return.
    pub yn2: i16,
}

// `HosAudioVoiceRun` as `host/audio_dsp.h` lays it out, whose own `_Static_assert` names the same numbers (the
// host's targets are 64-bit; `tests.rs` holds the header's constants to this crate's).
#[cfg(target_pointer_width = "64")]
const _: () = {
    use core::mem::{align_of, offset_of, size_of};
    assert!(size_of::<VoiceRun>() == 112 && align_of::<VoiceRun>() == 8);
    assert!(offset_of!(VoiceRun, pos) == 16 && offset_of!(VoiceRun, frac) == 32 && offset_of!(VoiceRun, prev) == 48);
    assert!(offset_of!(VoiceRun, out) == 72 && offset_of!(VoiceRun, stride) == 80 && offset_of!(VoiceRun, vol0) == 100);
    assert!(offset_of!(VoiceRun, yn1) == 108 && offset_of!(VoiceRun, yn2) == 110);
};

/// The level the kernels run at on this CPU ([`Tier`]): `baseline`, `sse4.1` or `avx2`, a string that
/// lasts as long as the program (the mixer's log line names it).
#[unsafe(no_mangle)]
pub extern "C" fn hos_audio_dsp_tier_name() -> *const c_char {
    Tier::current().name().as_ptr()
}

/// [`Tier::cap`]: the calls from here on at `level` at most (1 the baseline, 2 SSE4.1, 3 AVX2), never
/// above the CPU's; the level they take is returned. The fixture's, to compare and time each level in the mixer.
#[unsafe(no_mangle)]
pub extern "C" fn hos_audio_dsp_tier_cap(level: c_int) -> c_int {
    c_int::from(Tier::cap(level.clamp(1, 4) as u8).level())
}

/// The slice of `n` values at `p`, `None` for no pointer or a count below 1.
///
/// # Safety
/// `p` is null or valid for reads of `n` values for `'a`, with nothing writing them meanwhile.
#[inline(always)]
unsafe fn input<'a, T>(p: *const T, n: c_int) -> Option<&'a [T]> {
    let n = usize::try_from(n).ok().filter(|n| *n > 0)?;
    // SAFETY: not null, and the caller's contract.
    (!p.is_null()).then(|| unsafe { slice::from_raw_parts(p, n) })
}

/// The mutable slice of `n` values at `p`, `None` for no pointer or a count below 1.
///
/// # Safety
/// `p` is null or valid for reads and writes of `n` values for `'a`, with nothing else reading or writing them
/// meanwhile, and the values are ones that were written before (the mixer's statics, or a local it has filled): a
/// buffer that may never have been written is not borrowed this way ([`hos_audio_dsp_voice_run`]'s `out`).
#[inline(always)]
unsafe fn output<'a, T>(p: *mut T, n: c_int) -> Option<&'a mut [T]> {
    let n = usize::try_from(n).ok().filter(|n| *n > 0)?;
    // SAFETY: not null, and the caller's contract.
    (!p.is_null()).then(|| unsafe { slice::from_raw_parts_mut(p, n) })
}

/// A run of the voice's output samples from its current wave buffer ([`crate::voice`]): the samples written, 0 when
/// the next one is not the kernel's (the wave buffer's end or its data's, a format or a step it does not take). The
/// state in `run` is then as the C would leave it after those samples, or untouched for 0.
///
/// The wave data is read as the mixer's C reads it, and no further: only the frames the run takes (the steps are
/// worked out first, from the numbers alone), each byte once, through the raw pointer, with no reference made to
/// it. Those are plain loads of the game's memory, which nothing here can lock, so the bytes must not change under
/// them: a wave buffer's data stays mapped, written and unchanged from `AppendWaveBuffer` until the buffer is
/// released. That is `nn::audio`'s own rule for the game, and the mixer's C loops need the same of it; a game that
/// wrote the data meanwhile would race with either side's loads, which neither defines.
///
/// # Safety
/// `run` is null or a valid `HosAudioVoiceRun`: `data` mapped, written before and written by nothing during the call
/// for `size` bytes, `prev` and `cur` for `channels` values each (written before, apart from each other), `coefs`
/// for 16 (ADPCM), `out` writable for `channels * stride` values that nothing else holds (they need not have been
/// written).
#[inline(always)]
unsafe fn voice_run(run: *mut VoiceRun) -> c_int {
    // SAFETY: null or valid, the caller's contract.
    let Some(r) = (unsafe { run.as_mut() }) else { return 0 };
    let (Ok(channels), Ok(stride), Ok(first), Ok(count), Ok(pos), Ok(end), Ok(size)) = (
        usize::try_from(r.channels),
        usize::try_from(r.stride),
        usize::try_from(r.first),
        usize::try_from(r.count),
        usize::try_from(r.pos),
        usize::try_from(r.end),
        usize::try_from(r.size),
    ) else {
        return 0;
    };
    let pointers = !r.data.is_null() && !r.prev.is_null() && !r.cur.is_null() && !r.out.is_null();
    let step = r.step > 0.0 && r.step <= STEP_MAX && (0.0..1.0).contains(&r.frac);
    if !pointers || !step || channels == 0 || channels > MAX_CH || count == 0 || first + count > stride {
        return 0;
    }
    // (the frames the data holds: the C gives silence for a frame past them, and keeps the ADPCM history)
    let held = match r.format {
        FORMAT_PCM16 => size / (channels * 2),
        FORMAT_ADPCM if channels == 1 && !r.coefs.is_null() => (size / 8).saturating_mul(14),
        _ => return 0,
    };
    let limit = end.min(held);
    if pos >= limit {
        return 0;
    }
    let (data, vol0, dvol) = (r.data, r.vol0, r.dvol);
    // (the frames the run can take: no more than the wave buffer has left, the line holds, or the steps can reach)
    let most = (limit - pos).min(RUN_SRC).min((count as f64 * r.step) as usize + 3);
    // The steps first, from the numbers alone: the wave data is read only once they say which frames the run takes,
    // and no frame past them. (No array below is cleared: each is written as far as the run goes, and read no
    // further.)
    let mut room = Steps::new();
    let steps = Run::steps(&mut room, r.frac, r.step, most, count);
    let (samples, src) = (steps.out(), steps.src());
    if samples == 0 {
        return 0;
    }
    // SAFETY: `prev` and `cur` hold a value a channel, the caller's contract (not null, checked above); they are
    // the voice's own, apart from each other and from everything else here.
    let (prev, cur) =
        unsafe { (slice::from_raw_parts_mut(r.prev, channels), slice::from_raw_parts_mut(r.cur, channels)) };
    // A channel's line: its `prev`, its `cur`, then its frames pos .. pos + src.
    let mut line = [MaybeUninit::<f32>::uninit(); RUN_SRC + 2];
    for c in 0..channels {
        line[0].write(prev[c]);
        line[1].write(cur[c]);
        let frames = &mut line[2..2 + src];
        if r.format == FORMAT_PCM16 {
            // SAFETY (the loads below, and this place): frame pos + k is one the run takes, below `held` (src is at
            // most `most`), so its `channels` samples lie within `size` bytes of `data`, which are written and
            // unchanged for the call (the contract on `data`); with no frame taken, the place is not loaded from,
            // and is within the data or at its end (pos is below `held`). Loads through the raw pointer, unaligned,
            // each sample once: no reference is made to the game's memory.
            let channel = unsafe { data.add((pos * channels + c) * 2).cast::<i16>() };
            if channels == 1 {
                // (one channel: the samples lie one after another, and the loop is written wide)
                for (k, s) in frames.iter_mut().enumerate() {
                    s.write(voice::sample(i16::from_le(unsafe { channel.add(k).read_unaligned() })));
                }
            } else {
                for (k, s) in frames.iter_mut().enumerate() {
                    s.write(voice::sample(i16::from_le(unsafe { channel.add(k * channels).read_unaligned() })));
                }
            }
        } else if src > 0 {
            // (mono. The 8-byte frames of 14 samples that hold the run's: at most 38, the last one up to the byte
            // of the run's last sample, as far as the C's own reads go)
            let last = pos + src - 1;
            let (from, to) = (pos / 14, last / 14);
            let (read, whole) = ((to - from) * 8 + 2 + (last % 14) / 2, (to - from + 1) * 8);
            let mut bytes = [MaybeUninit::<u8>::uninit(); (RUN_SRC / 14 + 2) * 8];
            // (the last frame's eight bytes cleared first, one store: the copy then leaves zeros after the byte of
            // the run's last sample, which hold no sample of the run's)
            bytes[whole - 8..whole].fill(MaybeUninit::new(0));
            // SAFETY: sample `last` is below `held`, so its frame `to` ends within `size` bytes of `data`, and
            // `read` bytes from frame `from` end within frame `to`; they are written and unchanged for the call
            // (the contract on `data`). `read` is at most `whole`, which is at most `bytes`' length (src is at most
            // RUN_SRC), and `bytes` is a local. A copy through the raw pointer, each byte once: the decoder reads
            // the copy, never the game's memory.
            unsafe { core::ptr::copy_nonoverlapping(data.add(from * 8), bytes.as_mut_ptr().cast::<u8>(), read) };
            // SAFETY: the first `read` bytes were copied in, and the rest up to `whole` are among the last eight,
            // cleared before the copy (`read` is at least `whole` less 6).
            let stream = unsafe { bytes[..whole].assume_init_ref() };
            // SAFETY: sixteen coefficients, the caller's contract (checked not null above).
            let coefs = unsafe { r.coefs.cast::<[i16; 16]>().read_unaligned() };
            let mut decoder = Adpcm { coefs, yn1: r.yn1, yn2: r.yn2 };
            if decoder.decode(stream, pos % 14, frames) != src {
                return 0; // (never: the frames copied hold the run's samples. Nothing was touched)
            }
            // (the history after the frames taken, which are all that was decoded)
            (r.yn1, r.yn2) = (decoder.yn1, decoder.yn2);
        }
        // SAFETY: the line's first src + 2 values are written: the two above, and its frames 2 .. 2 + src each by
        // the PCM16 loop, or all by the decoder (it answered src, their number; it has none to write for src 0).
        let line = unsafe { line[..src + 2].assume_init_ref() };
        // SAFETY: channel c's samples first .. first + samples lie in its `stride` (`samples` is at most count, and
        // first + count at most stride), within the `channels * stride` the caller gives, and nothing else holds
        // them. They may never have been written (the mixer's frame is a local it does not clear), so they are
        // borrowed as `MaybeUninit` and only written.
        let out =
            unsafe { slice::from_raw_parts_mut(r.out.add(c * stride + first).cast::<MaybeUninit<f32>>(), samples) };
        steps.interpolate(out, line, first, vol0, dvol);
        (prev[c], cur[c]) = (line[src], line[src + 1]);
    }
    r.pos += src as i64;
    r.frac = steps.frac();
    samples as c_int
}
tiered!(hos_audio_dsp_voice_run = voice_run(run: *mut VoiceRun) -> c_int);

/// [`crate::mix_ramp`] over `n` samples.
///
/// # Safety
/// `dst` and `src` are null or valid for `n` values, and do not overlap.
#[inline(always)]
unsafe fn mix_ramp(dst: *mut f32, src: *const f32, n: c_int, g0: f32, dg: f32) {
    // SAFETY: the caller's contract.
    if let (Some(dst), Some(src)) = unsafe { (output(dst, n), input(src, n)) } {
        crate::mix_ramp(dst, src, g0, dg);
    }
}
tiered!(hos_audio_dsp_mix_ramp = mix_ramp(dst: *mut f32, src: *const f32, n: c_int, g0: f32, dg: f32));

/// [`crate::mix_gain`] over `n` samples.
///
/// # Safety
/// `dst` and `src` are null or valid for `n` values, and do not overlap.
#[inline(always)]
unsafe fn mix_gain(dst: *mut f32, src: *const f32, n: c_int, g: f32) {
    // SAFETY: the caller's contract.
    if let (Some(dst), Some(src)) = unsafe { (output(dst, n), input(src, n)) } {
        crate::mix_gain(dst, src, g);
    }
}
tiered!(hos_audio_dsp_mix_gain = mix_gain(dst: *mut f32, src: *const f32, n: c_int, g: f32));

/// [`crate::mix_gain2`] over `n` samples.
///
/// # Safety
/// `dst` and `src` are null or valid for `n` values, and do not overlap.
#[inline(always)]
unsafe fn mix_gain2(dst: *mut f32, src: *const f32, n: c_int, g: f32, side: f32) {
    // SAFETY: the caller's contract.
    if let (Some(dst), Some(src)) = unsafe { (output(dst, n), input(src, n)) } {
        crate::mix_gain2(dst, src, g, side);
    }
}
tiered!(hos_audio_dsp_mix_gain2 = mix_gain2(dst: *mut f32, src: *const f32, n: c_int, g: f32, side: f32));

/// [`crate::silent`]: 1 when the `n` samples are all zeros (none: 1).
///
/// # Safety
/// `samples` is null or valid for `n` values.
#[inline(always)]
unsafe fn silent(samples: *const f32, n: c_int) -> c_int {
    // SAFETY: the caller's contract.
    match unsafe { input(samples, n) } {
        Some(samples) => c_int::from(crate::silent(samples)),
        None => 1,
    }
}
tiered!(hos_audio_dsp_silent = silent(samples: *const f32, n: c_int) -> c_int);

/// [`crate::biquad`] over `n` samples, in place.
///
/// # Safety
/// `samples` is null or valid for `n` values; `b`, `a` and `z` are null (nothing is done) or valid for 3, 2 and 2,
/// and `z` is no part of the others.
#[inline(always)]
unsafe fn biquad(samples: *mut f32, n: c_int, b: *const f32, a: *const f32, z: *mut f32) {
    // SAFETY: the caller's contract: the samples, and three, two and two values read (the coefficients) or held
    // (the state) for the call.
    unsafe {
        if b.is_null() || a.is_null() || z.is_null() {
            return;
        }
        if let Some(samples) = output(samples, n) {
            crate::biquad(
                samples,
                &b.cast::<[f32; 3]>().read(),
                &a.cast::<[f32; 2]>().read(),
                &mut *z.cast::<[f32; 2]>(),
            );
        }
    }
}
tiered!(hos_audio_dsp_biquad = biquad(samples: *mut f32, n: c_int, b: *const f32, a: *const f32, z: *mut f32));

/// [`crate::biquad_q14`] over `n` samples.
///
/// # Safety
/// `out` and `input` are null or valid for `n` values and do not overlap; `b`, `a` and `st` are null (nothing is
/// done) or valid for 3, 2 and 4, and `st` is no part of the others.
#[inline(always)]
unsafe fn biquad_q14(out: *mut i32, input: *const i32, b: *const i16, a: *const i16, st: *mut f32, n: c_int) {
    // SAFETY: the caller's contract: the samples, and three, two and four values read (the coefficients) or held
    // (the state) for the call.
    unsafe {
        if b.is_null() || a.is_null() || st.is_null() {
            return;
        }
        if let (Some(out), Some(input)) = (output(out, n), self::input(input, n)) {
            let (b, a) = (b.cast::<[i16; 3]>().read(), a.cast::<[i16; 2]>().read());
            crate::biquad_q14(out, input, &b, &a, &mut *st.cast::<[f32; 4]>());
        }
    }
}
tiered!(
    hos_audio_dsp_biquad_q14 = biquad_q14(
        out: *mut i32, input: *const i32, b: *const i16,
        a: *const i16, st: *mut f32, n: c_int
    )
);

/// [`crate::to_pcm32`] over `n` samples.
///
/// # Safety
/// `dst` and `src` are null or valid for `n` values, and do not overlap.
#[inline(always)]
unsafe fn to_pcm32(dst: *mut i32, src: *const f32, n: c_int) {
    // SAFETY: the caller's contract.
    if let (Some(dst), Some(src)) = unsafe { (output(dst, n), input(src, n)) } {
        crate::to_pcm32(dst, src);
    }
}
tiered!(hos_audio_dsp_to_pcm32 = to_pcm32(dst: *mut i32, src: *const f32, n: c_int));

/// [`crate::from_pcm32`] over `n` samples.
///
/// # Safety
/// `dst` and `src` are null or valid for `n` values, and do not overlap.
#[inline(always)]
unsafe fn from_pcm32(dst: *mut f32, src: *const i32, n: c_int) {
    // SAFETY: the caller's contract.
    if let (Some(dst), Some(src)) = unsafe { (output(dst, n), input(src, n)) } {
        crate::from_pcm32(dst, src);
    }
}
tiered!(hos_audio_dsp_from_pcm32 = from_pcm32(dst: *mut f32, src: *const i32, n: c_int));

/// [`crate::limit`] over `channels` channels of `frames` samples each, one after another at `planar`: the envelope
/// the frame ends with (`env` when there is nothing to limit).
///
/// # Safety
/// `planar` is null or valid for `channels * frames` values.
#[inline(always)]
unsafe fn limit(
    planar: *mut f32,
    channels: c_int,
    frames: c_int,
    gain_in: f32,
    threshold: f32,
    gain_out: f32,
    env: f32,
) -> f32 {
    let (Ok(frames_n), Some(n)) = (usize::try_from(frames), channels.checked_mul(frames)) else { return env };
    // SAFETY: the caller's contract.
    match unsafe { output(planar, n) } {
        Some(planar) => crate::limit(planar, frames_n, gain_in, threshold, gain_out, env),
        None => env,
    }
}
tiered!(
    hos_audio_dsp_limit = limit(
        planar: *mut f32, channels: c_int, frames: c_int, gain_in: f32,
        threshold: f32, gain_out: f32, env: f32
    ) -> f32
);

/// [`crate::to_s16`]: `channels` channels of `frames` samples each at `planar` to `frames` interleaved frames at
/// `pcm`.
///
/// # Safety
/// `pcm` and `planar` are null or valid for `channels * frames` values, and do not overlap.
#[inline(always)]
unsafe fn to_s16(pcm: *mut i16, planar: *const f32, channels: c_int, frames: c_int) {
    let (Ok(frames_n), Some(n)) = (usize::try_from(frames), channels.checked_mul(frames)) else { return };
    // SAFETY: the caller's contract.
    if let (Some(pcm), Some(planar)) = unsafe { (output(pcm, n), input(planar, n)) } {
        crate::to_s16(pcm, planar, frames_n);
    }
}
tiered!(hos_audio_dsp_to_s16 = to_s16(pcm: *mut i16, planar: *const f32, channels: c_int, frames: c_int));
