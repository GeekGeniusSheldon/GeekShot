/* The game's reverb, delay and biquad filter calls on a sub mix, through the real HLE entry points, RequestUpdate's
   commit and the mixer's effects_frame (tests/test_audio_effects.py cuts them from host/nn_audio.c). Synthetic
   memory, authored samples; no game, SDK or audio device. A call host/nn_audio.c does not implement is the generic
   import stub's: x0 = 0 and nothing else, as the game gets it.
   usage: audio_effects_test [all | dry | noreverb]   (dry: run with HOS_AUDIO_NO_EFFECTS=1, every mix left as it is;
   noreverb: with HOS_AUDIO_NO_REVERB=1, the reverb passes its input and the others run) */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
typedef struct { uint64_t x[32], vreg[32][2]; } Ctx;
typedef int CRITICAL_SECTION;
static void InitializeCriticalSection(int *lock) { *lock = 0; }
static int *mixer_lock, locked;   /* (locked: the mixer's lock held, what the mixer would wait on; main sets it) */
static void EnterCriticalSection(int *lock) { CHECK(!*lock); *lock = 1; locked += lock == mixer_lock; }
static void LeaveCriticalSection(int *lock) { CHECK(*lock); *lock = 0; locked -= lock == mixer_lock; }
static int logged;   /* (lines the code logged: a refusal or a failure it reports) */
static void hos_log(const char *format, ...) { (void)format; logged++; }
#define HLE(name) void imp_##name(Ctx *c)
#define ARG(n) (c->x[n])
#define RET(value) (c->x[0] = (uint64_t)(value))
#define GP(value) ((void *)(uintptr_t)(value))
#define G64(value) (*(uint64_t *)GP(value))
#define G32(value) (*(uint32_t *)GP(value))
/* the guest window here: every address from 64 KiB up (the test's own memory); below it, an address the game cannot
   hand over (as hos.h's, NULL for one outside the window) */
static void *hos_guest_range(uint64_t a, uint64_t n) { return a >= 0x10000 && a + n >= a ? GP(a) : NULL; }
static void hos_guest_copy(uint64_t a, const void *src, uint64_t n) { memcpy(GP(a), src, (size_t)n); }
/* an allocation that fails while fail_alloc is set (the effects' lines: out of memory) */
static int fail_alloc, made_locked;   /* (made_locked: effect lines tried with the mixer's lock held, failed or not) */
static int steps, allocated_at, clock_at, clock_locked;   /* (the order of the last allocation and clock read) */
static void *test_calloc(size_t n, size_t size) {
    made_locked += locked > 0;
    allocated_at = ++steps;
    return fail_alloc ? NULL : calloc(n, size);
}
static int64_t test_clock(void) {   /* (the clock: when it was read, and whether under the mixer's lock) */
    clock_at = ++steps;
    clock_locked = locked > 0;
    return 1000000000ll + clock_at;
}
#define calloc test_calloc
#include "audio_effects.inc"
#undef calloc

#define ADD_REVERB imp__ZN2nn5audio9AddReverbEPNS0_19AudioRendererConfigEPNS0_10ReverbTypeEPvmPNS0_10SubMixTypeEi
#define REVERB_IO imp__ZN2nn5audio20SetReverbInputOutputEPNS0_10ReverbTypeEPKaS4_i
#define REVERB_GET_IO imp__ZN2nn5audio20GetReverbInputOutputEPKNS0_10ReverbTypeEPaS4_Pii
#define REVERB_ENABLED imp__ZN2nn5audio16SetReverbEnabledEPNS0_10ReverbTypeEb
#define REVERB_EARLY_MODE imp__ZN2nn5audio18SetReverbEarlyModeEPNS0_10ReverbTypeENS1_9EarlyModeE
#define REVERB_LATE_MODE imp__ZN2nn5audio17SetReverbLateModeEPNS0_10ReverbTypeENS1_8LateModeE
#define REVERB_EARLY_GAIN imp__ZN2nn5audio18SetReverbEarlyGainEPNS0_10ReverbTypeEf
#define REVERB_LATE_GAIN imp__ZN2nn5audio17SetReverbLateGainEPNS0_10ReverbTypeEf
#define REVERB_GAIN imp__ZN2nn5audio19SetReverbReverbGainEPNS0_10ReverbTypeEf
#define REVERB_OUT_GAIN imp__ZN2nn5audio16SetReverbOutGainEPNS0_10ReverbTypeEf
#define REVERB_DRY_GAIN imp__ZN2nn5audio16SetReverbDryGainEPNS0_10ReverbTypeEf
#define REVERB_HF imp__ZN2nn5audio32SetReverbHighFrequencyDecayRatioEPNS0_10ReverbTypeEf
#define REVERB_DECAY imp__ZN2nn5audio18SetReverbDecayTimeEPNS0_10ReverbTypeENS_8TimeSpanE
#define REVERB_PREDELAY imp__ZN2nn5audio21SetReverbPredelayTimeEPNS0_10ReverbTypeENS_8TimeSpanE
#define ADD_DELAY imp__ZN2nn5audio8AddDelayEPNS0_19AudioRendererConfigEPNS0_9DelayTypeEPvmPNS0_10SubMixTypeENS_8TimeSpanEi
#define DELAY_IO imp__ZN2nn5audio19SetDelayInputOutputEPNS0_9DelayTypeEPKaS4_i
#define DELAY_TIME imp__ZN2nn5audio12SetDelayTimeEPNS0_9DelayTypeENS_8TimeSpanE
#define DELAY_GET_TIME imp__ZN2nn5audio12GetDelayTimeEPKNS0_9DelayTypeE
#define DELAY_IN_GAIN imp__ZN2nn5audio14SetDelayInGainEPNS0_9DelayTypeEf
#define DELAY_FEEDBACK imp__ZN2nn5audio20SetDelayFeedbackGainEPNS0_9DelayTypeEf
#define DELAY_DRY_GAIN imp__ZN2nn5audio15SetDelayDryGainEPNS0_9DelayTypeEf
#define DELAY_SPREAD imp__ZN2nn5audio21SetDelayChannelSpreadEPNS0_9DelayTypeEf
#define DELAY_ENABLED imp__ZN2nn5audio15SetDelayEnabledEPNS0_9DelayTypeEb
#define DELAY_REMOVABLE imp__ZN2nn5audio16IsDelayRemovableEPKNS0_9DelayTypeE
#define ADD_BIQUAD imp__ZN2nn5audio15AddBiquadFilterEPNS0_19AudioRendererConfigEPNS0_16BiquadFilterTypeEPNS0_10SubMixTypeE
#define REMOVE_BIQUAD imp__ZN2nn5audio18RemoveBiquadFilterEPNS0_19AudioRendererConfigEPNS0_16BiquadFilterTypeEPNS0_10SubMixTypeE
#define BIQUAD_IO imp__ZN2nn5audio26SetBiquadFilterInputOutputEPNS0_16BiquadFilterTypeEPKaS4_i
#define BIQUAD_PARAM imp__ZN2nn5audio24SetBiquadFilterParameterEPNS0_16BiquadFilterTypeERKNS0_22TBiquadFilterParameterIfEE

static uint64_t mix_object, effect_object;
static int M;   /* the scenario's mix (each its own: the effects added before stay on theirs) */
static uint8_t work[64];
static int8_t ins[6] = {0, 1, 2, 3, 4, 5}, outs[6] = {0, 1, 2, 3, 4, 5}, swapped[2] = {1, 0};
typedef struct { uint8_t on, pad[3]; float b[3], a[2]; } BiquadParam;   /* TBiquadFilterParameter<float> */

static uint64_t call(void (*fn)(Ctx *), uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                     uint64_t a6) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = a0; c.x[1] = a1; c.x[2] = a2; c.x[3] = a3; c.x[4] = a4; c.x[5] = a5; c.x[6] = a6;
    fn(&c);
    return c.x[0];
}
static void with_float(void (*fn)(Ctx *), float f) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = (uintptr_t)&effect_object;
    memcpy(&c.vreg[0][0], &f, 4);
    fn(&c);
}
#define EFFECT (uint64_t)(uintptr_t)&effect_object
#define MIX (uint64_t)(uintptr_t)&mix_object
static void reset(int buffers) {
    M++;
    effect_object = mix_object = 0;
    memset(&mixes[M], 0, sizeof mixes[M]);
    mixes[M].used = 1;
    mixes[M].buffers = buffers;
    mixes[M].volume = 1;
    put_handle((uint64_t)(uintptr_t)&mix_object, K_MIX, M);
}
static void update(void) {   /* RequestUpdateAudioRenderer's part: the new lines made, the queued changes applied */
    CHECK(!locked);
    renderer_update(test_clock);
    CHECK(!locked);
}
static void fallback(void) {   /* the mixer's own commit, when no update came for 50 ms and a change is queued */
    au_lock();
    commit();
    au_unlock();
}
static void run(void) {   /* one frame through the mix's effects, on the buffers as they are */
    au_lock();
    effects_frame(M);
    au_unlock();
}
static void frame(const float *in, int n) {   /* one frame through the mix's effects: in (one value per buffer) */
    for (int b = 0; b < mixes[M].buffers; b++)
        for (int i = 0; i < FRAME; i++) mixes[M].buf[b][i] = in && i == 0 && b < n ? in[b] : 0.0f;
    run();
}
static int nonzero_after(int b, int from) {
    for (int i = from; i < FRAME; i++)
        if (fabsf(mixes[M].buf[b][i]) > 1e-6f) return i;
    return -1;
}
static double energy(int b) {
    double e = 0;
    for (int i = 0; i < FRAME; i++) e += (double)mixes[M].buf[b][i] * mixes[M].buf[b][i];
    return e;
}

/* A reverb on a stereo sub mix: the impulse comes through dry, its early reflections follow on the samples the
   console's tables give, and a tail rings on after the input stops and dies away. */
static void reverb(int dry_only) {
    reset(2);
    CHECK(call(ADD_REVERB, 0, EFFECT, (uintptr_t)work, sizeof work, MIX, 2, 0) == 0);
    call(REVERB_IO, EFFECT, (uintptr_t)ins, (uintptr_t)outs, 2, 0, 0, 0);
    call(REVERB_EARLY_MODE, EFFECT, 0, 0, 0, 0, 0, 0);   /* (small room) */
    call(REVERB_LATE_MODE, EFFECT, 1, 0, 0, 0, 0, 0);    /* (hall) */
    call(REVERB_PREDELAY, EFFECT, 0, 0, 0, 0, 0, 0);
    call(REVERB_DECAY, EFFECT, 2000000000ull, 0, 0, 0, 0, 0);   /* 2 s */
    with_float(REVERB_EARLY_GAIN, 1.0f);
    with_float(REVERB_LATE_GAIN, 0.7f);
    with_float(REVERB_GAIN, 1.0f);
    with_float(REVERB_OUT_GAIN, 1.0f);
    with_float(REVERB_DRY_GAIN, 1.0f);
    with_float(REVERB_HF, 0.6f);
    call(REVERB_ENABLED, EFFECT, 1, 0, 0, 0, 0, 0);
    update();
    const float impulse[2] = {0.5f, 0.0f};
    frame(impulse, 2);
    CHECK(fabsf(mixes[M].buf[0][0] - 0.5f) < 1e-4f);   /* the dry impulse, as it was */
    if (dry_only) {   /* HOS_AUDIO_NO_EFFECTS=1 or HOS_AUDIO_NO_REVERB=1: nothing more, ever */
        CHECK(nonzero_after(0, 1) < 0 && nonzero_after(1, 0) < 0);
        for (int f = 0; f < 40; f++) {
            frame(NULL, 0);
            CHECK(energy(0) == 0 && energy(1) == 0);
        }
        return;
    }
    /* early reflections: left gets taps 0, 1, 4, 6 and 7 (the right 2, 3, 5, 8 and 9); small room: 0 ms then 3.5,
       2.7, 7.9 and 8.4 ms, a sample after the input as it goes in first: samples 1, 169, 131, 380, 404 */
    CHECK(nonzero_after(0, 1) == 1);
    CHECK(nonzero_after(0, 2) == 131);
    CHECK(nonzero_after(1, 0) == 135);   /* (right: 2.8 ms) */
    double early = energy(0) + energy(1) - 0.25;
    double tail = 0, late = 0;
    for (int f = 1; f < 600; f++) {
        frame(NULL, 0);
        for (int b = 0; b < 2; b++)
            for (int i = 0; i < FRAME; i++) CHECK(isfinite(mixes[M].buf[b][i]) && fabsf(mixes[M].buf[b][i]) < 2.0f);
        if (f >= 20 && f < 100) tail += energy(0) + energy(1);
        if (f >= 560) late += energy(0) + energy(1);
    }
    CHECK(early > 1e-3);
    CHECK(tail > 1e-4);           /* it rings on: the reverb was there */
    CHECK(late < tail * 1e-3);    /* and dies away (2 s: -60 dB) */
    /* switched off: the input as it is, and on again it starts over (the SDK initialises it) */
    call(REVERB_ENABLED, EFFECT, 0, 0, 0, 0, 0, 0);
    update();
    const float step[2] = {0.25f, -0.25f};
    frame(step, 2);
    CHECK(mixes[M].buf[0][0] == 0.25f && mixes[M].buf[1][0] == -0.25f && nonzero_after(0, 1) < 0);
    /* its maps read back; a map the game cannot be written, nothing written at all (count included) */
    int8_t got_in[6] = {9, 9, 9, 9, 9, 9}, got_out[6] = {9, 9, 9, 9, 9, 9};
    uint32_t count = 77;
    call(REVERB_GET_IO, EFFECT, (uintptr_t)got_in, (uintptr_t)got_out, (uintptr_t)&count, 6, 0, 0);
    CHECK(count == 2 && got_in[0] == 0 && got_in[1] == 1 && got_out[1] == 1 && got_in[2] == 9);
    count = 77;
    call(REVERB_GET_IO, EFFECT, (uintptr_t)got_in, 0x10, (uintptr_t)&count, 6, 0, 0);
    CHECK(count == 77);
}

/* A mono reverb: all four late lines reach its one channel (the console mixes them down; one line only was Eden's). */
static void reverb_mono_late(void) {
    reset(1);
    CHECK(call(ADD_REVERB, 0, EFFECT, (uintptr_t)work, sizeof work, MIX, 1, 0) == 0);
    call(REVERB_IO, EFFECT, (uintptr_t)ins, (uintptr_t)outs, 1, 0, 0, 0);
    call(REVERB_LATE_MODE, EFFECT, 0, 0, 0, 0, 0, 0);    /* (room: lines of 53.95, 79.19, 116.24 and 130.62 ms) */
    call(REVERB_DECAY, EFFECT, 1000000000ull, 0, 0, 0, 0, 0);
    with_float(REVERB_LATE_GAIN, 1.0f);
    with_float(REVERB_GAIN, 1.0f);
    with_float(REVERB_OUT_GAIN, 1.0f);
    with_float(REVERB_DRY_GAIN, 0.0f);
    with_float(REVERB_HF, 1.0f);
    update();   /* (enabled as added) */
    const float impulse[1] = {0.5f};
    frame(impulse, 1);
    /* at once, each line's all-pass passes 0.6 of what goes in (colouration 0): four lines' worth, 4 x 0.6 x 0.5 */
    CHECK(fabsf(mixes[M].buf[0][0] - 1.2f) < 1e-3f);
}

/* frames until the echo of an impulse: the frame it comes in (-1: none in max frames); each frame's first sample */
static int echo_frame(float level, int max) {
    const float impulse[1] = {level};
    frame(impulse, 1);
    for (int f = 1; f <= max; f++) {
        frame(NULL, 0);
        if (nonzero_after(0, 0) >= 0) return f;
    }
    return -1;
}
static void add_mono_delay(uint64_t time_max_ns, uint64_t time_ns, float feedback) {
    reset(1);
    CHECK(call(ADD_DELAY, 0, EFFECT, (uintptr_t)work, sizeof work, MIX, time_max_ns, 1) == 0);
    call(DELAY_IO, EFFECT, (uintptr_t)ins, (uintptr_t)outs, 1, 0, 0, 0);
    call(DELAY_TIME, EFFECT, time_ns, 0, 0, 0, 0, 0);
    with_float(DELAY_IN_GAIN, 1.0f);
    with_float(DELAY_FEEDBACK, feedback);
    update();
}

/* A delay: the impulse dry at once, its echo the delay time later, the echo's echo fed back, nothing between. */
static void delay(int dry_only) {
    add_mono_delay(500000000ull, 100000000ull, 0.5f);   /* 100 ms: 4800 samples, 20 frames */
    CHECK(call(DELAY_GET_TIME, EFFECT, 0, 0, 0, 0, 0, 0) == 100000000ull);
    const float impulse[1] = {0.5f};
    frame(impulse, 1);
    CHECK(fabsf(mixes[M].buf[0][0] - 0.5f) < 1e-4f && nonzero_after(0, 1) < 0);
    for (int f = 1; f < 20; f++) {
        frame(NULL, 0);
        CHECK(nonzero_after(0, 0) < 0);   /* (nothing before the echo) */
    }
    frame(NULL, 0);
    if (dry_only) {   /* HOS_AUDIO_NO_EFFECTS=1: no echo, ever */
        CHECK(nonzero_after(0, 0) < 0);
        return;
    }
    CHECK(fabsf(mixes[M].buf[0][0] - 0.5f) < 1e-3f && nonzero_after(0, 1) < 0);   /* the echo, the delay time on */
    for (int f = 21; f < 40; f++) frame(NULL, 0);
    frame(NULL, 0);
    CHECK(fabsf(mixes[M].buf[0][0] - 0.25f) < 1e-3f);   /* fed back: 0.5 x 0.5 (mono: the feedback gain as set) */
}

/* Two updates before the mixer's next frame: the first a new gain, the second a longer delay. The new line is made
   (the echo 200 ms on, not 100). A delay time past the longest it was added with is that longest. */
static void delay_two_updates(void) {
    add_mono_delay(500000000ull, 100000000ull, 0.0f);
    frame(NULL, 0);
    with_float(DELAY_FEEDBACK, 0.25f);
    update();
    call(DELAY_TIME, EFFECT, 200000000ull, 0, 0, 0, 0, 0);
    update();
    CHECK(echo_frame(0.5f, 60) == 40);
    add_mono_delay(100000000ull, 500000000ull, 0.0f);   /* (added with 100 ms at most; asked for 500) */
    CHECK(call(DELAY_GET_TIME, EFFECT, 0, 0, 0, 0, 0, 0) == 100000000ull);
    CHECK(echo_frame(0.5f, 60) == 20);
    call(DELAY_TIME, EFFECT, (uint64_t)-5000000ll, 0, 0, 0, 0, 0);   /* (a negative time: none) */
    CHECK(call(DELAY_GET_TIME, EFFECT, 0, 0, 0, 0, 0, 0) == 0);
}

/* Out of memory for a delay's new line: the old one goes on (echo 100 ms on) and the next update makes it. */
static void delay_no_memory(void) {
    add_mono_delay(500000000ull, 100000000ull, 0.0f);
    call(DELAY_TIME, EFFECT, 200000000ull, 0, 0, 0, 0, 0);
    fail_alloc = 1;
    const int before = logged;
    update();
    fail_alloc = 0;
    CHECK(logged == before + 1);   /* (said once) */
    CHECK(echo_frame(0.5f, 60) == 20);
    update();
    CHECK(echo_frame(0.5f, 60) == 40);
    /* Added for six channels, run in stereo, then set to six with half the dry gain: out of memory, it goes on in
       stereo as it was (its dry gain 1, the other four as they are, no echo on them), and the next update makes the
       six with the new values (none of them before its lines). */
    reset(6);
    CHECK(call(ADD_DELAY, 0, EFFECT, (uintptr_t)work, sizeof work, MIX, 100000000ull, 6) == 0);
    call(DELAY_IO, EFFECT, (uintptr_t)ins, (uintptr_t)outs, 2, 0, 0, 0);
    call(DELAY_TIME, EFFECT, 10000000ull, 0, 0, 0, 0, 0);   /* 10 ms: 2 frames */
    with_float(DELAY_IN_GAIN, 1.0f);
    update();
    call(DELAY_IO, EFFECT, (uintptr_t)ins, (uintptr_t)outs, 6, 0, 0, 0);
    with_float(DELAY_DRY_GAIN, 0.5f);
    fail_alloc = 1;
    update();
    fail_alloc = 0;
    const float impulse[6] = {0.5f, 0, 0, 0.5f, 0, 0};
    for (int made = 0; made < 2; made++) {
        frame(impulse, 6);
        const float dry = made ? 0.25f : 0.5f;
        CHECK(fabsf(mixes[M].buf[0][0] - dry) < 1e-6f && fabsf(mixes[M].buf[3][0] - dry) < 1e-6f);
        CHECK(nonzero_after(0, 1) < 0 && nonzero_after(3, 1) < 0);
        frame(NULL, 0);
        frame(NULL, 0);
        CHECK(fabsf(mixes[M].buf[0][0] - 0.5f) < 1e-6f && nonzero_after(0, 1) < 0);
        CHECK(made ? fabsf(mixes[M].buf[3][0] - 0.5f) < 1e-6f : nonzero_after(3, 0) < 0);
        for (int f = 0; f < 4; f++) frame(NULL, 0);   /* (the echoes die: no feedback) */
        update();
    }
}

/* A delay fed back at unity on itself, 1 ms long, an impulse every millisecond: its sum passes the int32 range on the
   2048th, and wraps as the console's 32-bit arithmetic does (the C code's sums kept to 32 bits on purpose). */
static void delay_wraps(void) {
    add_mono_delay(10000000ull, 1000000ull, 1.0f);   /* 1 ms: 48 samples, 5 to a frame */
    for (int f = 0; f < 410; f++) {
        for (int i = 0; i < FRAME; i++) mixes[M].buf[0][i] = i % 48 ? 0.0f : 0.5f;
        run();
        if (f == 409) {   /* impulses 2046 to 2050 */
            CHECK(mixes[M].buf[0][0] == 1023.0f && mixes[M].buf[0][48] == 1023.5f);
            CHECK(mixes[M].buf[0][96] == -1024.0f && mixes[M].buf[0][144] == -1023.5f);
        }
    }
}

/* A six-channel delay (the game adds one): an impulse on the front left and on the LFE. Each comes back on its own
   channel, the delay time on; then the front left's is fed back to itself and crossed to the centre and the back
   left (spread), and the LFE's only to itself, at the feedback gain as set. */
static void delay_six_channels(void) {
    reset(6);
    CHECK(call(ADD_DELAY, 0, EFFECT, (uintptr_t)work, sizeof work, MIX, 100000000ull, 6) == 0);
    call(DELAY_IO, EFFECT, (uintptr_t)ins, (uintptr_t)outs, 6, 0, 0, 0);
    call(DELAY_TIME, EFFECT, 10000000ull, 0, 0, 0, 0, 0);   /* 10 ms: 480 samples, 2 frames */
    with_float(DELAY_IN_GAIN, 1.0f);
    with_float(DELAY_FEEDBACK, 0.5f);
    with_float(DELAY_SPREAD, 0.5f);
    update();
    const float impulse[6] = {0.5f, 0, 0, 0.5f, 0, 0};
    frame(impulse, 6);
    frame(NULL, 0);
    frame(NULL, 0);   /* the first echo: each on its own channel */
    for (int b = 0; b < 6; b++) CHECK(fabsf(mixes[M].buf[b][0] - impulse[b]) < 1e-6f && nonzero_after(b, 1) < 0);
    frame(NULL, 0);
    frame(NULL, 0);   /* the second: 0.98 x 0.5 to the lines, half of it direct, a quarter crossed; the LFE's 0.5 */
    const float second[6] = {4014 / 32768.0f, 0, 2007 / 32768.0f, 8192 / 32768.0f, 2007 / 32768.0f, 0};
    for (int b = 0; b < 6; b++) CHECK(fabsf(mixes[M].buf[b][0] - second[b]) < 1e-6f && nonzero_after(b, 1) < 0);
}

/* Remove: the delay stays on the mix until the update; it can be removed once switched off and that update taken. */
static void delay_removable(void) {
    add_mono_delay(500000000ull, 100000000ull, 0.0f);
    CHECK(call(DELAY_REMOVABLE, EFFECT, 0, 0, 0, 0, 0, 0) == 0);
    call(DELAY_ENABLED, EFFECT, 0, 0, 0, 0, 0, 0);
    CHECK(call(DELAY_REMOVABLE, EFFECT, 0, 0, 0, 0, 0, 0) == 0);   /* (switched off, not yet sent) */
    update();
    CHECK(call(DELAY_REMOVABLE, EFFECT, 0, 0, 0, 0, 0, 0) == 1);
}

static void add_biquad(int buffers, const int8_t *map_in, const int8_t *map_out, BiquadParam *p) {
    reset(buffers);
    CHECK(call(ADD_BIQUAD, 0, EFFECT, MIX, 0, 0, 0, 0) == 0);
    call(BIQUAD_IO, EFFECT, (uintptr_t)map_in, (uintptr_t)map_out, (uint64_t)buffers, 0, 0, 0);
    call(BIQUAD_PARAM, EFFECT, (uintptr_t)p, 0, 0, 0, 0, 0);
    update();
}
static const float step[2] = {0.5f, -0.25f};
#define HALVED (fabsf(mixes[M].buf[0][0] - 0.25f) < 1e-4f && fabsf(mixes[M].buf[1][0] + 0.125f) < 1e-4f)
#define AS_IT_WAS (mixes[M].buf[0][0] == 0.5f && mixes[M].buf[1][0] == -0.25f)

/* A biquad filter on both buffers: b0 = 0.5, the rest 0, halves them; its parameter's bool off, the input passes. */
static void biquad(int dry_only) {
    BiquadParam p = {1, {0}, {0.5f, 0, 0}, {0, 0}};
    add_biquad(2, ins, outs, &p);
    frame(step, 2);
    if (dry_only) {   /* HOS_AUDIO_NO_EFFECTS=1: as it was */
        CHECK(AS_IT_WAS);
        return;
    }
    CHECK(HALVED);
    p.on = 0;
    call(BIQUAD_PARAM, EFFECT, (uintptr_t)&p, 0, 0, 0, 0, 0);
    update();
    frame(step, 2);
    CHECK(AS_IT_WAS);
    /* switched off, a sample below the int32 mix's step passes as it is (nothing rounded) */
    mixes[M].buf[0][5] = 1e-5f;
    run();
    CHECK(mixes[M].buf[0][5] == 1e-5f);
    /* maps it cannot read and a parameter outside guest memory: ignored, the filter as it was */
    p.on = 1;
    call(BIQUAD_PARAM, EFFECT, (uintptr_t)&p, 0, 0, 0, 0, 0);
    update();
    call(BIQUAD_IO, EFFECT, 0, (uintptr_t)outs, 2, 0, 0, 0);
    call(BIQUAD_IO, EFFECT, (uintptr_t)ins, 0x10, 2, 0, 0, 0);
    call(BIQUAD_PARAM, EFFECT, 0x10, 0, 0, 0, 0, 0);
    update();
    frame(step, 2);
    CHECK(HALVED);
}

/* Switched on again with two updates before the mixer's next frame: its history starts over all the same
   (b = 0.5, 0.5: a sample's output is half of it and half of the one before). */
static void biquad_two_updates(void) {
    BiquadParam p = {1, {0}, {0.5f, 0.5f, 0}, {0, 0}};
    add_biquad(2, ins, outs, &p);
    for (int i = 0; i < FRAME; i++) mixes[M].buf[0][i] = 0.5f, mixes[M].buf[1][i] = 0;
    run();   /* (its history: 0.5) */
    p.on = 0;
    call(BIQUAD_PARAM, EFFECT, (uintptr_t)&p, 0, 0, 0, 0, 0);
    update();
    frame(NULL, 0);
    p.on = 1;
    call(BIQUAD_PARAM, EFFECT, (uintptr_t)&p, 0, 0, 0, 0, 0);
    update();
    update();
    frame(step, 2);
    CHECK(HALVED);   /* (0.5 x 0.5, nothing of the old 0.5) */
}

/* A map that swaps the two buffers: each output is the other's input, switched on and off. */
static void biquad_swapped(void) {
    BiquadParam p = {1, {0}, {1.0f, 0, 0}, {0, 0}};
    add_biquad(2, ins, swapped, &p);
    frame(step, 2);
    CHECK(mixes[M].buf[0][0] == -0.25f && mixes[M].buf[1][0] == 0.5f);
    p.on = 0;
    call(BIQUAD_PARAM, EFFECT, (uintptr_t)&p, 0, 0, 0, 0, 0);
    update();
    frame(step, 2);
    CHECK(mixes[M].buf[0][0] == -0.25f && mixes[M].buf[1][0] == 0.5f);
}

/* Coefficients that are not numbers, and a filter that runs away: the output stays a number, and good coefficients
   afterwards filter as they should (no history left over from it). */
static void biquad_bad_coefficients(void) {
    BiquadParam p = {1, {0}, {NAN, 0, 0}, {0, 0}};
    add_biquad(2, ins, outs, &p);
    frame(step, 2);
    CHECK(mixes[M].buf[0][0] == 0.0f && mixes[M].buf[1][0] == 0.0f);
    BiquadParam wild = {1, {0}, {1.0f, 0, 0}, {1.99f, 0}};
    call(BIQUAD_PARAM, EFFECT, (uintptr_t)&wild, 0, 0, 0, 0, 0);
    update();
    for (int f = 0; f < 4; f++) {
        frame(step, 2);
        for (int b = 0; b < 2; b++)
            for (int i = 0; i < FRAME; i++) CHECK(isfinite(mixes[M].buf[b][i]) && fabsf(mixes[M].buf[b][i]) <= 65536.0f);
    }
    BiquadParam half = {1, {0}, {0.5f, 0, 0}, {0, 0}};
    call(BIQUAD_PARAM, EFFECT, (uintptr_t)&half, 0, 0, 0, 0, 0);
    update();
    frame(step, 2);
    CHECK(HALVED);
}

/* Removed: it stays on the mix until RequestUpdateAudioRenderer, then the mix is as it is; the mixer's own commit (no
   update for 50 ms, a change queued) applies the queue and leaves it on. A released mix takes its effects off as the
   release is applied, at the update or as it comes (HOS_AUDIO_IMMEDIATE=1, or a queue that could not grow): the next
   mix in that slot is not filtered, before any update too. */
static void biquad_removed_and_released(void) {
    BiquadParam p = {1, {0}, {0.5f, 0, 0}, {0, 0}};
    add_biquad(2, ins, outs, &p);
    call(REMOVE_BIQUAD, 0, EFFECT, MIX, 0, 0, 0, 0);
    frame(step, 2);
    CHECK(HALVED);   /* (the update has not come) */
    au_lock();
    const Cmd volume = {.op = OP_MIX_VOLUME, .idx = M, .f = 1.0f};
    submit(&volume);
    au_unlock();
    fallback();
    frame(step, 2);
    CHECK(HALVED);   /* (the mixer's own commit: still on) */
    update();
    frame(step, 2);
    CHECK(AS_IT_WAS);
    for (int queued = 1; queued >= 0; queued--) {
        add_biquad(2, ins, outs, &p);
        frame(step, 2);
        CHECK(HALVED);
        au_lock();
        mixes[M].released = 1;
        const Cmd k = {.op = OP_MIX_RELEASE, .idx = M};
        if (queued) submit(&k);
        else apply(&k);   /* (as submit applies it with HOS_AUDIO_IMMEDIATE=1) */
        au_unlock();
        if (queued) update();
        CHECK(!mixes[M].used);
        mixes[M].used = 1;   /* (a new mix in the same slot, as new_mix takes the first free one) */
        mixes[M].released = 0;
        frame(step, 2);
        CHECK(AS_IT_WAS);
    }
}

/* A map that names one input for both channels (in 0 0, out 0 1): each output the filtered first buffer. */
static void biquad_one_input(void) {
    static const int8_t both[2] = {0, 0};
    BiquadParam p = {1, {0}, {0.5f, 0, 0}, {0, 0}};
    add_biquad(2, both, outs, &p);
    frame(step, 2);
    CHECK(fabsf(mixes[M].buf[0][0] - 0.25f) < 1e-4f && fabsf(mixes[M].buf[1][0] - 0.25f) < 1e-4f);
}

/* A delay added for six channels, given a map of three (a count it cannot take) before its first update: it runs on
   its most, six, at that first update, on the lines made before the lock (the first echo two frames on). */
static void delay_three_channels_first(void) {
    reset(6);
    CHECK(call(ADD_DELAY, 0, EFFECT, (uintptr_t)work, sizeof work, MIX, 100000000ull, 6) == 0);
    call(DELAY_IO, EFFECT, (uintptr_t)ins, (uintptr_t)outs, 3, 0, 0, 0);
    call(DELAY_TIME, EFFECT, 10000000ull, 0, 0, 0, 0, 0);   /* 10 ms: 2 frames */
    with_float(DELAY_IN_GAIN, 1.0f);
    update();
    CHECK(echo_frame(0.5f, 10) == 2);
}

/* A stereo delay added for six channels, running, then given a map of three (a count it cannot take): it falls back
   to six with its state kept, and the third channel echoes, on a line that was there. */
static void delay_three_channels_running(void) {
    reset(6);
    CHECK(call(ADD_DELAY, 0, EFFECT, (uintptr_t)work, sizeof work, MIX, 100000000ull, 6) == 0);
    call(DELAY_IO, EFFECT, (uintptr_t)ins, (uintptr_t)outs, 2, 0, 0, 0);
    call(DELAY_TIME, EFFECT, 10000000ull, 0, 0, 0, 0, 0);   /* 10 ms: 2 frames */
    with_float(DELAY_IN_GAIN, 1.0f);
    update();
    frame(NULL, 0);
    call(DELAY_IO, EFFECT, (uintptr_t)ins, (uintptr_t)outs, 3, 0, 0, 0);
    update();
    const float impulse[3] = {0, 0, 0.5f};
    frame(impulse, 3);
    frame(NULL, 0);
    frame(NULL, 0);
    CHECK(fabsf(mixes[M].buf[2][0] - 0.5f) < 1e-6f && nonzero_after(2, 1) < 0);
}

/* The update's time, which the mixer's 50 ms fallback counts from: read under the mixer's lock, after the lines it
   made (a slow allocation does not make a finished update look overdue). */
static void update_time(void) {
    add_mono_delay(500000000ull, 100000000ull, 0.0f);
    CHECK(clock_at > allocated_at && clock_locked && last_update_ns == 1000000000ll + clock_at);
}

int main(int argc, char **argv) {
    mixer_lock = &lock;
    const char *mode = argc > 1 ? argv[1] : "all";
    if (!strcmp(mode, "dry")) {   /* HOS_AUDIO_NO_EFFECTS=1 */
        reverb(1);
        delay(1);
        biquad(1);
        puts("ok: HOS_AUDIO_NO_EFFECTS=1 leaves the mix dry");
        return 0;
    }
    if (!strcmp(mode, "noreverb")) {   /* HOS_AUDIO_NO_REVERB=1: the reverb only */
        reverb(1);
        delay(0);
        biquad(0);
        puts("ok: HOS_AUDIO_NO_REVERB=1 passes the reverb's input, the delay and the filter run");
        return 0;
    }
    reverb(0);
    reverb_mono_late();
    delay(0);
    biquad(0);
    delay_two_updates();
    delay_no_memory();
    delay_wraps();
    delay_six_channels();
    delay_removable();
    biquad_two_updates();
    biquad_swapped();
    biquad_bad_coefficients();
    biquad_removed_and_released();
    biquad_one_input();
    update_time();
    delay_three_channels_first();
    delay_three_channels_running();
    CHECK(made_locked == 0);   /* (every line made before the update took the mixer's lock) */
    puts("ok: reverb, delay and biquad filter on a sub mix");
    return 0;
}
