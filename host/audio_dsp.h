/* (longshot) The audio renderer's mixing loops on host Rust (game/crates/hos-audio-dsp, in liblongshot_rs.a), which
   host/nn_audio.c runs in place of its own while HOS_NATIVE_AUDIO_DSP is on (unset or 1; 0: its own C loops alone).
   Each gives the C loop's bits exactly, so the switch may be flipped between two frames (HOS_AB) and neither side
   hears it: host/tests/audio/native_dsp.c runs the mixer both ways on the same voices and compares every sample and
   the state after each frame.
   Buffers never overlap unless a function says so; a null buffer or a count below 1 does nothing. Every buffer is
   memory that was written before (the mixer's statics, a local it filled), but a voice run's out, which the kernel
   only writes. A check that compiles the mixer without this header gets the C loops alone (#ifdef HOS_AUDIO_DSP_H at
   each call).
   The game's wave data (a run's data) is read with plain loads, here as by the C loops: its bytes must stay mapped,
   written and unchanged from the game's AppendWaveBuffer until the wave buffer is released. That is nn::audio's rule
   for the game; a game that wrote them meanwhile would race with the mixer's reads on either side of the switch.
   Each kernel is compiled once a CPU level (the crate's tier.rs: x86-64 alone, SSE4.1, AVX2), and a call
   takes the highest the CPU has: the same bits from every one. */
#ifndef HOS_AUDIO_DSP_H
#define HOS_AUDIO_DSP_H
#include <stddef.h>
#include <stdint.h>

enum { HOS_AUDIO_DSP_PCM16 = 1, HOS_AUDIO_DSP_ADPCM = 2 };   /* (the formats a run takes: interleaved PCM16, mono ADPCM) */
#define HOS_AUDIO_DSP_STEP_MAX 256.0   /* (the largest step a run takes, above 0: the crate's voice::STEP_MAX) */

/* A voice's state for a run of output samples within its current wave buffer. */
typedef struct HosAudioVoiceRun {
    const uint8_t *data;     /* the wave buffer's data (the host's pointer): read as the C reads it, only the frames
                                the run takes, each byte once. Mapped, written and unchanged for the call (above) */
    uint64_t size;           /* and its size in bytes */
    int64_t pos, end;        /* the next source frame (in/out) and the wave buffer's end */
    double frac, step;       /* the position's fraction (in/out), and source frames an output sample */
    float *prev, *cur;       /* the last two source frames, a value a channel (in/out) */
    const int16_t *coefs;    /* ADPCM: the voice's 16 coefficients */
    float *out;              /* channel c's frame at out + c * stride (only written: it need not be cleared) */
    int32_t stride;          /* samples in a channel's frame */
    int32_t first, count;    /* the run's first output sample in the frame, and how many are wanted at most */
    int32_t format, channels;
    float vol0, dvol;        /* the volume the frame starts from, and its change a sample */
    int16_t yn1, yn2;        /* ADPCM: the history (in/out) */
} HosAudioVoiceRun;
/* (the layout the crate's ffi.rs VoiceRun has, which asserts the same numbers on its side; its tests read these) */
_Static_assert(sizeof(HosAudioVoiceRun) == 112, "HosAudioVoiceRun is not the crate's VoiceRun");
_Static_assert(offsetof(HosAudioVoiceRun, frac) == 32 && offsetof(HosAudioVoiceRun, out) == 72 &&
               offsetof(HosAudioVoiceRun, vol0) == 100 && offsetof(HosAudioVoiceRun, yn2) == 110,
               "HosAudioVoiceRun's fields are not where the crate's VoiceRun has them");

/* The CPU level the kernels run at: "baseline", "sse4.1" or "avx2" (a string that lasts the program). */
const char *hos_audio_dsp_tier_name(void);
/* The kernels held to level at most from here on (1 the baseline, 2 SSE4.1, 3 AVX2), never above the CPU's:
   the level they take. host/tests/audio/native_dsp.c's, to compare and time each level; the game never asks. */
int hos_audio_dsp_tier_cap(int level);

/* The output samples written (first .. first + n - 1 of each channel), the state moved on as the C's own steps would
   leave it; 0, with nothing touched, when the next sample is not the kernel's: it would take a frame at or past the
   wave buffer's end or its data's, or the format, channels or step are not ones it takes (the caller asks only for
   a voice of a format, channels and step it does take: a call that answers 0 for those is a call a sample). The
   caller then steps that sample itself, and after an answer below 4 the rest of the frame too (render_voice): a
   voice whose runs come to that little is cheaper stepped than asked about. */
int hos_audio_dsp_voice_run(HosAudioVoiceRun *run);

/* dst[i] += src[i] * (g0 + dg * (i + 1)) */
void hos_audio_dsp_mix_ramp(float *dst, const float *src, int n, float g0, float dg);
/* dst[i] += src[i] * g */
void hos_audio_dsp_mix_gain(float *dst, const float *src, int n, float g);
/* dst[i] += src[i] * g * side */
void hos_audio_dsp_mix_gain2(float *dst, const float *src, int n, float g, float side);
/* 1 when every sample is a zero (it reads no further than the first sixteen with a sound in them) */
int hos_audio_dsp_silent(const float *samples, int n);
/* biquad_frame over n samples in place: b[3], a[2] (already negated), the state z[2] */
void hos_audio_dsp_biquad(float *samples, int n, const float *b, const float *a, float *z);
/* bq_apply: the Q14 coefficients b[3] and a[2], the state st[4] */
void hos_audio_dsp_biquad_q14(int32_t *out, const int32_t *in, const int16_t *b, const int16_t *a, float *st, int n);
/* fx_pcm of each sample, and the way back (x 1 / 32768) */
void hos_audio_dsp_to_pcm32(int32_t *dst, const float *src, int n);
void hos_audio_dsp_from_pcm32(float *dst, const int32_t *src, int n);
/* The light limiter over channels x frames samples (each channel's frames one after another): the envelope it ends with */
float hos_audio_dsp_limit(float *planar, int channels, int frames, float gain_in, float threshold, float gain_out, float env);
/* The same layout to interleaved PCM16: x 32767, clipped, toward zero, 0 for a NaN */
void hos_audio_dsp_to_s16(int16_t *pcm, const float *planar, int channels, int frames);

#endif
