/* The mixer itself (host/nn_audio.c from its constants to render_frame's end, the cut audio_native_dsp) run on authored voices with its own C loops, with the Rust kernels of
   game/crates/hos-audio-dsp (HOS_NATIVE_AUDIO_DSP), and with the two flipped every frame as HOS_AB may: every PCM
   sample and the state after every frame must be the same bits, at every CPU level the kernels have a build for and
   this CPU runs. Then the calls a frame costs for the voices and channels the kernels have nothing to gain on, the
   line the mixer logs, and the C and each level timed on a busier scene (--bench: a look,
   never a failure). The kernels are game/crates/hos-audio-dsp's, built as the game's are (cargo, the game profile) and
   linked as a library (tests.cmake); the C is built with no contraction, as the game's. No game, no audio device. */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32   /* (the monotonic clock, declared here: windows.h would bring its own CRITICAL_SECTION) */
__declspec(dllimport) int __stdcall QueryPerformanceCounter(int64_t *count);
__declspec(dllimport) int __stdcall QueryPerformanceFrequency(int64_t *frequency);
#else
#ifndef _POSIX_C_SOURCE   /* (tests.cmake gives it on the command line, before the forced include) */
#define _POSIX_C_SOURCE 200809L
#endif
#include <time.h>
#endif
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
typedef struct { uint64_t x[32], vreg[32][2]; } Ctx;
typedef int CRITICAL_SECTION;
static void InitializeCriticalSection(int *lock) { *lock = 0; }
static void EnterCriticalSection(int *lock) { CHECK(!*lock); *lock = 1; }
static void LeaveCriticalSection(int *lock) { CHECK(*lock); *lock = 0; }
/* The mixer's log: the line that says which loops it runs is kept (main checks it is said once, and what it says). */
static int said_lines;
static char said[200];
static void hos_log(const char *format, ...) {
    if (strncmp(format, "audio: native DSP", 17) && strncmp(format, "audio: C reference DSP", 22)) return;
    va_list args;
    va_start(args, format);
    vsnprintf(said, sizeof said, format, args);
    va_end(args);
    said_lines++;
}
#define GP(value) ((void *)(uintptr_t)(value))
static void *hos_guest_range(uint64_t a, uint64_t n) { (void)n; return GP(a); }   /* (here the guest's addresses are the host's) */
#define G64(value) (*(uint64_t *)GP(value))
#define G32(value) (*(uint32_t *)GP(value))
#include "audio_source.h"
#include "pad_speaker.h"
#include "audio_dsp.h"   /* (with it the cut below has its calls of the kernels) */
/* The mixer's calls of a run and of a channel's silence, counted on their way to the kernels (calls(), below). */
static long run_calls, silent_calls;
static int counted_voice_run(HosAudioVoiceRun *run) { run_calls++; return hos_audio_dsp_voice_run(run); }
static int counted_silent(const float *samples, int n) { silent_calls++; return hos_audio_dsp_silent(samples, n); }
#define hos_audio_dsp_voice_run counted_voice_run
#define hos_audio_dsp_silent counted_silent
/* The switch, as the test sets it for a frame (host/hos.h's hos_ab_value stands behind this in the game). normal is
   what the mixer read from the environment: 1, the default with the variable unset, which main takes out of this
   program's environment (with every other HOS_ switch) whatever the shell it was started from has. */
static int native_now;
static int hos_ab_value(const char *name, int normal) { CHECK(!strcmp(name, "HOS_NATIVE_AUDIO_DSP") && normal == 1); return native_now; }
/* The controller speaker: on or off for a run; a route's mode is its number's (off, the pad alone, both). */
static int pad_on, pad_tv_delay;
int hos_pad_speaker_active(void) { return pad_on; }
int hos_pad_speaker_mode(int route) { return route % 3; }
int hos_pad_speaker_route_rumble(int route) { return 100 - route; }
void hos_pad_speaker_quiet_seen(int percent) { (void)percent; }
int hos_pad_speaker_tv_delay(void) { return pad_tv_delay; }
#include "cut/audio_native_dsp.inc"

static uint32_t seed;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static float unit(void) { return (float)(int32_t)rnd() / 2147483648.0f; }   /* -1 up to 1 */

/* ---- the scene: voices of every kind the mixer takes, fed wave buffers as a game's sound thread would ---- */
enum { NV = 19, NWAVE = 4, WAVE = 16384, WILD = 16, ONE_FRAME = 17 };
static _Alignas(16) uint8_t wave[NV][NWAVE][WAVE];
static int16_t context[NV][NWAVE][3];
static int fed[NV];
/* what each voice is: its format, channels, rate, pitch, the frames of a wave buffer (0: no more than its bytes hold) */
static const struct { int format, channels, rate; float pitch; int frames, loop; } kinds[NV] = {
    {FMT_ADPCM, 1, 32000, 1.0f, 3000, 0},      /* the game's usual sound */
    {FMT_PCM16, 2, 48000, 1.0f, 2000, 0},      /* a step of exactly 1 */
    {FMT_PCM16, 1, 44100, 0.73f, 1500, 1},     /* below 1, looping */
    {FMT_ADPCM, 1, 48000, 2.37f, 5000, 1},     /* above 1, looping */
    {FMT_PCM16, 6, 48000, 1.5f, 1000, 0},
    {FMT_FLOAT, 1, 48000, 1.0f, 700, 0},       /* (stepped by the C either way) with values that are not numbers */
    {FMT_PCM8, 1, 24000, 0.5f, 900, 0},        /* (stepped by the C either way) */
    {FMT_PCM16, 1, 48000, 1.0f, 2500, 0},      /* volume 0: zeros into the mixes */
    {FMT_PCM16, 1, 48000, 1.0f, 2500, 0},      /* every mix volume 0 */
    {FMT_PCM16, 1, 32000, 1.0f, 30000, 0},     /* an end past its data: silence from there */
    {FMT_ADPCM, 1, 32000, 1.0f, 60000, 0},     /* the same, ADPCM */
    {FMT_PCM16, 1, 48000, 3.1f, 3, 0},         /* wave buffers of three frames: several end within one output frame */
    {FMT_PCM16, 1, 48000, 1.0f, 2000, 0},      /* loud: the limiter and the clip */
    {FMT_ADPCM, 2, 32000, 1.0f, 3000, 0},      /* (stepped by the C either way: ADPCM is mono) */
    {FMT_ADPCM, 1, 32000, 0.37f, 41, 0},       /* short ADPCM buffers that start within a frame, a context each */
    {FMT_PCM16, 2, 22050, 7.9f, 4000, 1},      /* many source frames an output sample */
    {FMT_ADPCM, 1, 32000, 1.0f, 500, 1},       /* WILD: headers, coefficients and a history no encoder writes, whose sums
                                                  pass 32 bits; looping, the history from the context at each loop */
    {FMT_PCM16, 1, 48000, 1.0f, 1, 1},         /* ONE_FRAME: a wave buffer of one frame, looping: every sample at its end */
    {FMT_PCM16, 1, 48000, 130.0f, 8000, 1},    /* a step near the kernel's line: runs of three samples, or four */
};

static void feed(int i) {   /* one more wave buffer for voice i */
    Voice *v = &voices[i];
    if (v->nwb >= NWAVE - 1) return;
    const int k = fed[i]++ % NWAVE, format = kinds[i].format;
    for (int b = 0; b < WAVE; b++) wave[i][k][b] = (uint8_t)rnd();
    if (format == FMT_ADPCM && i != WILD)
        for (int b = 0; b < WAVE; b += 8) wave[i][k][b] &= 0x7B;   /* (the scales an encoder writes) */
    if (i == WILD) wave[i][k][0] = 0x0F;   /* (the frame the context's history meets: the first coefficient pair, a scale of 2^15) */
    if (format == FMT_FLOAT) {
        float *f = (float *)wave[i][k];
        static const float odd[] = {NAN, INFINITY, -INFINITY, -0.0f, 1e-42f, -1e-42f, 3e38f};
        for (int s = 0; s < WAVE / 4; s++) f[s] = s % 97 == 13 && fed[i] % 5 == 0 ? odd[rnd() % 7] : unit();
    }
    const int bytes = format == FMT_PCM16 ? 2 * kinds[i].channels : format == FMT_FLOAT ? 4 * kinds[i].channels : kinds[i].channels;
    const int held = format == FMT_ADPCM ? WAVE / 8 * 14 : WAVE / bytes;
    int end = kinds[i].frames, start = 0;
    if (end <= held && i != ONE_FRAME) end -= (int)(rnd() % 7);
    if (i == 14 || i == 3) start = (int)(rnd() % 20);
    if (start >= end) start = 0;
    context[i][k][1] = (int16_t)rnd(), context[i][k][2] = (int16_t)rnd();
    if (i == WILD) context[i][k][1] = context[i][k][2] = INT16_MIN;   /* (x the first pair, twice -2^15: 2^31, past an int32) */
    v->wb[v->nwb] = 0x1000u * (unsigned)i + (unsigned)fed[i];
    v->wbc[v->nwb] = (WB){.buffer = (uintptr_t)wave[i][k], .size = WAVE, .start = start, .end = end, .loop = kinds[i].loop,
                          .context = format == FMT_ADPCM && (i == 14 || i == WILD || k & 1) ? (uintptr_t)context[i][k] : 0,
                          .source = (int)(rnd() % 4)};
    v->nwb++;
}

static void biquad_set(float b[3], float a[2]) {   /* a stable filter, never the same twice */
    const float p = 0.3f + 0.4f * fabsf(unit());
    b[0] = 1.0f - p, b[1] = 0.1f * unit(), b[2] = 0.05f * unit(), a[0] = p, a[1] = -0.2f * fabsf(unit());
}

static void scene(void) {
    /* mixes: 0 the final mix (6 buffers), 1 a sub mix into it, 2 a sub mix into 1 */
    for (int m = 0; m < 3; m++) mixes[m].used = 1, mixes[m].volume = 1.0f - 0.1f * (float)m;
    mixes[0].final_mix = 1, mixes[0].buffers = 6, mixes[0].dest_kind = DEST_NONE;
    mixes[1].buffers = 2, mixes[1].dest_kind = DEST_MIX, mixes[1].dest = 0;
    mixes[2].buffers = 4, mixes[2].dest_kind = DEST_MIX, mixes[2].dest = 1;
    for (int s = 0; s < 4; s++)
        for (int d = 0; d < 6; d++) mixes[1].to[s][d] = (s + d) % 3 ? 0.5f * unit() : 0.0f, mixes[2].to[s][d] = d < 2 ? unit() : 0.0f;
    sink_mix = 0, sink_n = 6;
    for (int k = 0; k < 6; k++) sink_in[k] = (int8_t)k;
    lim_enabled = 1, lim_in = 1.3f, lim_threshold = 0.6f, lim_out = 2.5f, lim_env = 1.0f;   /* (loud after it: the clip) */
    /* a splitter to the two sub mixes and the final mix, filters on two of its three routes */
    Splitter *sp = &splitters[0];
    sp->used = 1, sp->channels = 2, sp->dests = 3;
    sp->dest_mix[0] = 1, sp->dest_mix[1] = 0, sp->dest_mix[2] = 2;
    sp->bq_on[0][0] = 1, sp->bq_on[1][0] = sp->bq_on[1][1] = 1;
    for (int d = 0; d < 3; d++)
        for (int f = 0; f < 2; f++) biquad_set(sp->bq_b[d][f], sp->bq_a[d][f]), sp->bq_epoch[d][f] = 1;
    /* effects: the I3DL2 reverb on mix 2, a biquad filter and a delay on mix 1, a reverb and a delay switched off on the final mix */
    Reverb *rv = &reverbs[0];
    rv->used = 1, rv->mix = 2, rv->enabled = 1, rv->n = 2, rv->order = 1;
    rv->in[0] = rv->out[0] = 0, rv->in[1] = rv->out[1] = 1;
    rv->room = -600, rv->refl = -900, rv->reverb = -400, rv->hf_ratio = 0.6f, rv->diffusion = 80, rv->density = 70;
    rv->hf_ref = 5000, rv->dry = 0.8f, rv->decay_ns = 1200000000, rv->refl_delay_ns = 7000000, rv->late_delay_ns = 11000000;
    MixEffect *e = &mix_effects[0];
    e->used = 1, e->kind = FXK_BIQUAD, e->mix = 1, e->order = 2, e->enabled = e->r_enabled = 1;
    e->ren.bq = (BqParam){.in = {0, 1}, .out = {1, 0}, .b = {0.4f, 0.2f, 0.1f}, .a = {0.5f, -0.25f}, .channels = 2, .state = FX_UPDATED};
    e = &mix_effects[1];
    e->used = 1, e->kind = FXK_DELAY, e->mix = 1, e->order = 3, e->enabled = e->r_enabled = 1;
    e->ren.dl = (DlParam){.in = {0, 1}, .out = {0, 1}, .channels_max = 2, .channels = 2, .time_max = 100, .time = 37,
                          .sample_rate = 48000 << 14, .in_gain = 12000, .feedback = 7000, .wet_gain = 9000, .dry_gain = 14000,
                          .spread = 4000, .lowpass = 5000, .state = FX_UPDATED};
    CHECK(dl_initialize(&e->ren.dl, &e->dls));
    e = &mix_effects[2];
    e->used = 1, e->kind = FXK_REVERB, e->mix = 0, e->order = 4, e->enabled = e->r_enabled = 1;
    e->ren.rv = (RvParam){.in = {0, 1, 2, 3, 4, 5}, .out = {0, 1, 2, 3, 4, 5}, .channels_max = 6, .channels = 6, .sample_rate = 48 << 14,
                          .early_mode = 1, .early_gain = 9000, .pre_delay = 20 << 14, .late_mode = 2, .late_gain = 8000,
                          .decay_time = 2 << 14, .hf_ratio = 9000, .colouration = 3000, .base_gain = 10000, .wet_gain = 6000,
                          .dry_gain = 15000, .state = FX_UPDATED};
    CHECK(rv_initialize(&e->ren.rv, &e->rvs, 0));
    e = &mix_effects[3];
    e->used = 1, e->kind = FXK_DELAY, e->mix = 0, e->order = 5, e->enabled = 1, e->r_enabled = 0;   /* (off: its input copied across) */
    e->ren.dl = (DlParam){.in = {4, 5}, .out = {5, 4}, .channels_max = 2, .channels = 2, .state = FX_UPDATED};
    for (int i = 0; i < NV; i++) {
        Voice *v = &voices[i];
        v->used = 1, v->state = PLAY_STARTED, v->snap = 1;
        v->format = kinds[i].format, v->channels = kinds[i].channels, v->rate = kinds[i].rate, v->pitch = kinds[i].pitch;
        v->volume = 1.0f;
        for (int k = 0; k < 16; k++) v->coefs[k] = (int16_t)((int)(rnd() % 4096) - 2048);
        if (i == WILD) {
            static const int16_t wild[16] = {INT16_MIN, INT16_MIN, INT16_MAX, INT16_MAX, -1, 1, 0, 0,
                                             2048, -2048, 30000, -30000, 7, 9, INT16_MIN, INT16_MAX};
            memcpy(v->coefs, wild, sizeof wild);
        }
        if (i % 3 == 0) v->dest_kind = DEST_SPLITTER, v->dest = 0;
        else v->dest_kind = DEST_MIX, v->dest = i % 3 == 1 ? 0 : 2;
        if (i == 5) v->dest_kind = DEST_MIX, v->dest = 2;   /* (what is not a number goes through the reverb, which drops it) */
        if (i % 4 == 1) v->bq_on[0] = 1, biquad_set(v->bq_b[0], v->bq_a[0]);
        if (i % 4 == 3) v->bq_on[0] = v->bq_on[1] = 1, biquad_set(v->bq_b[0], v->bq_a[0]), biquad_set(v->bq_b[1], v->bq_a[1]);
        feed(i), feed(i);
    }
}

static void game(int frame) {   /* between two frames: what a game changes */
    for (int i = 0; i < NV; i++) {
        Voice *v = &voices[i];
        v->nrel = 0;   /* (the released buffers read) */
        if (i == 5 ? frame % 60 == 0 : 1) feed(i);
        if (frame % 3 == i % 3) {   /* its volumes move, to be ramped */
            v->volume = i == 7 ? 0.0f : i == 12 ? 30.0f : 0.6f + 0.4f * unit();
            for (int ch = 0; ch < v->channels; ch++)
                for (int b = 0; b < 6; b++) v->vol[ch][b] = i == 8 || (ch + b + frame / 50) % 3 == 0 ? 0.0f : unit();
        }
        if (frame % 40 == i) v->pitch = kinds[i].pitch * (1.0f + 0.2f * unit());
        if (frame % 90 == 5 * i + 3) v->state = PLAY_PAUSED;
        if (frame % 90 == 5 * i + 9) v->state = PLAY_STARTED;
        if (frame % 130 == 7 * i + 1) v->snap = 1;
    }
    if (frame % 5 == 0) {
        Splitter *sp = &splitters[0];
        for (int d = 0; d < sp->dests; d++)
            for (int ch = 0; ch < 2; ch++)
                for (int b = 0; b < 6; b++) sp->vol[d][ch][b] = (d + ch + b + frame / 35) % 4 == 0 ? 0.0f : 0.7f * unit();
    }
    if (frame % 70 == 20) splitters[0].bq_epoch[1][0]++;   /* (a route's filter set again: its history starts over) */
    if (frame % 11 == 0) mixes[1].volume = 0.5f + 0.5f * fabsf(unit());
}

/* ---- what a frame leaves: the PCM, and everything the next frame starts from ---- */
static uint64_t hash;
static void mix_in(const void *p, size_t n) {
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) hash = (hash ^ b[i]) * 0x100000001B3ull;
}
#define MIX(x) mix_in(&(x), sizeof(x))
static uint64_t state(void) {
    hash = 0xCBF29CE484222325ull;
    for (int i = 0; i < NV; i++) {
        const Voice *v = &voices[i];
        MIX(v->state), MIX(v->nwb), MIX(v->nrel), MIX(v->played), MIX(v->pos), MIX(v->started_wb), MIX(v->frac);
        MIX(v->yn1), MIX(v->yn2), MIX(v->ramp_volume), MIX(v->ramp_vol), MIX(v->bq_z), MIX(v->split_bq_z), MIX(v->source);
        mix_in(v->prev, sizeof(float) * (size_t)v->channels), mix_in(v->cur, sizeof(float) * (size_t)v->channels);
        mix_in(v->wb, sizeof v->wb[0] * (size_t)v->nwb), mix_in(v->rel, sizeof v->rel[0] * (size_t)v->nrel);
    }
    for (int m = 0; m < 3; m++) mix_in(mixes[m].buf, sizeof mixes[m].buf[0] * (size_t)mixes[m].buffers);
    MIX(splitters[0].ramp), MIX(speaker_frame), MIX(lim_env);
    MIX(reverbs[0].pre), MIX(reverbs[0].line), MIX(reverbs[0].lp), MIX(reverbs[0].pre_pos), MIX(reverbs[0].pos);
    MIX(mix_effects[0].bqs), MIX(mix_effects[1].dls.lp_z), MIX(mix_effects[2].rvs.prev_fb);
    for (int c = 0; c < 2; c++) mix_in(mix_effects[1].dls.line[c], sizeof(fx) * (size_t)mix_effects[1].dls.line_len[c]);
    return hash;
}

static void reset(void) {
    for (int e = 0; e < MAX_MIX_EFFECTS; e++) fx_free(&mix_effects[e]);
    for (int m = 0; m < MAX_MIXES; m++) free(tvd[m].line), free(tvd[m].stage);
    memset(tvd, 0, sizeof tvd), memset(voices, 0, sizeof voices), memset(mixes, 0, sizeof mixes);
    memset(splitters, 0, sizeof splitters), memset(reverbs, 0, sizeof reverbs), memset(mix_effects, 0, sizeof mix_effects);
    memset(speaker_frame, 0, sizeof speaker_frame), memset(fed, 0, sizeof fed);
    seed = 0x2545F491u;
}

enum { FRAMES = 600, C_LOOPS = 0, KERNELS = 1, FLIPPED = 2 };
typedef struct { int16_t pcm[FRAMES][FRAME * 6]; uint64_t state[FRAMES]; int64_t played, released; } Run;
static Run runs[3];

static void run(Run *r, int how, int channels) {
    reset();
    scene();
    memset(r, 0, sizeof *r);
    for (int f = 0; f < FRAMES; f++) {
        game(f);
        native_now = how == FLIPPED ? f & 1 : how;
        render_frame(r->pcm[f], channels);
        r->state[f] = state();
        for (int i = 0; i < NV; i++) r->released += voices[i].nrel;
    }
    for (int i = 0; i < NV; i++) r->played += voices[i].played;
}

static void same(const Run *a, const Run *b, const char *what) {
    for (int f = 0; f < FRAMES; f++) {
        if (memcmp(a->pcm[f], b->pcm[f], sizeof a->pcm[f])) {
            int i = 0;
            while (a->pcm[f][i] == b->pcm[f][i]) i++;
            fprintf(stderr, "FAIL: %s: frame %d sample %d is %d, the C loops' %d\n", what, f, i, b->pcm[f][i], a->pcm[f][i]);
            exit(1);
        }
        if (a->state[f] != b->state[f]) {
            fprintf(stderr, "FAIL: %s: the state after frame %d is not the C loops'\n", what, f);
            exit(1);
        }
    }
    CHECK(a->played == b->played && a->released == b->released);
}

static int top;   /* the CPU's level, the highest the kernels run at here: 1 the baseline to 4 (main) */

/* levels: the kernels held to each level below the CPU's too, in turn (their builds for a lesser CPU, run here) */
static void compare(int channels, int pad, int tv_delay, int levels) {
    pad_on = pad, pad_tv_delay = tv_delay;
    for (int how = 0; how < 3; how++) run(&runs[how], how, channels);
    /* (the scene is one worth comparing: sound, clipped now and then, buffers finished and released) */
    int loud = 0, clipped = 0;
    for (int f = 0; f < FRAMES; f++)
        for (int i = 0; i < FRAME * channels; i++) loud += abs(runs[0].pcm[f][i]) > 1000, clipped += abs(runs[0].pcm[f][i]) >= 32767;
    CHECK(loud > FRAMES * FRAME / 4 && clipped > 100 && runs[0].played > 100000 && runs[0].released > 200);
    same(&runs[C_LOOPS], &runs[KERNELS], "the kernels");
    same(&runs[C_LOOPS], &runs[FLIPPED], "the switch flipped every frame");
    printf("  %d channels%s: %d frames the same bits (%lld source frames, %lld wave buffers released, %d samples clipped)\n",
           channels, pad ? tv_delay ? ", the pad's speaker and the TV held back" : ", the pad's speaker" : "", FRAMES,
           (long long)runs[0].played, (long long)runs[0].released, clipped);
    for (int level = 1; levels && level < top; level++) {
        CHECK(hos_audio_dsp_tier_cap(level) == level);
        char what[64];
        snprintf(what, sizeof what, "the kernels held to %s", hos_audio_dsp_tier_name());
        run(&runs[KERNELS], KERNELS, channels);
        same(&runs[C_LOOPS], &runs[KERNELS], what);
        printf("    and %s: the same bits\n", what);
    }
    CHECK(hos_audio_dsp_tier_cap(4) == top);
}

/* ---- the calls a frame costs where the kernels have nothing to gain ---- */
static void lone_voice(int i, int format, int rate, float pitch, int frames, int loop, int bytes) {
    Voice *v = &voices[i];
    v->used = 1, v->state = PLAY_STARTED, v->snap = 1, v->volume = 1.0f;
    v->format = format, v->channels = 1, v->rate = rate, v->pitch = pitch;
    for (int b = 0; b < WAVE; b++) wave[i][0][b] = (uint8_t)rnd();
    for (int k = 0; k < 16; k++) v->coefs[k] = (int16_t)((int)(rnd() % 4096) - 2048);
    v->wb[0] = 1, v->nwb = 1;
    v->wbc[0] = (WB){.buffer = (uintptr_t)wave[i][0], .size = (uint64_t)bytes, .end = frames, .loop = (uint8_t)loop, .source = -1};
}
static void frames_of(int n) {
    static int16_t pcm[FRAME * 6];
    run_calls = silent_calls = 0;
    for (int f = 0; f < n; f++) render_frame(pcm, 6);
}
static void calls(void) {
    enum { N = 50 };
    pad_on = pad_tv_delay = 0, native_now = 1;
    /* Voices whose runs come to nothing or next to it: asked about once or twice a frame, not at each of its 240
       samples (which was a call a sample under the mixer's lock, each slower than the C's step). */
    reset();
    for (int m = 0; m < 3; m++) mixes[m].used = 1, mixes[m].volume = 1.0f, mixes[m].buffers = m ? 2 : 6;
    mixes[0].final_mix = 1, mixes[0].dest_kind = DEST_NONE;
    mixes[1].dest_kind = mixes[2].dest_kind = DEST_MIX, mixes[1].dest = mixes[2].dest = 0;
    sink_mix = 0, sink_n = 6;
    lone_voice(0, FMT_PCM16, 48000, 1.0f, 1, 1, WAVE);        /* a wave buffer of one frame, looping */
    lone_voice(1, FMT_PCM16, 32000, 1.0f, 30000, 0, 2000);    /* an end past its data: silence from frame 1000 on */
    lone_voice(2, FMT_ADPCM, 32000, 1.0f, 60000, 0, 800);     /* the same, ADPCM: from sample 1400 on */
    lone_voice(3, FMT_PCM16, 48000, 200.0f, 8000, 1, WAVE);   /* 200 source frames a sample: runs of two */
    for (int i = 0; i < 4; i++) voices[i].dest_kind = DEST_MIX, voices[i].dest = 0, voices[i].vol[0][0] = voices[i].ramp_vol[0][0] = 0.1f;
    frames_of(N);
    CHECK(voices[1].nwb && voices[2].nwb && voices[1].pos > 1000 && voices[2].pos > 1400);   /* (past their data, still playing) */
    CHECK(run_calls >= 4 * N && run_calls <= 2 * 4 * N);
    printf("  calls: %ld runs asked for in %d frames of 4 voices the kernel takes little or nothing of (240 a frame each, asked a sample at a time)\n",
           run_calls, N);

    /* A channel's silence: looked for once for all a splitter's destinations that take it as the voice left it, once
       more for each destination that filters it, and not at all where no buffer has a volume for it. */
    reset();
    for (int m = 0; m < 3; m++) mixes[m].used = 1, mixes[m].volume = 1.0f, mixes[m].buffers = m ? 2 : 6;
    mixes[0].final_mix = 1, mixes[0].dest_kind = DEST_NONE;
    mixes[1].dest_kind = mixes[2].dest_kind = DEST_MIX, mixes[1].dest = mixes[2].dest = 0;
    Splitter *sp = &splitters[0];
    sp->used = 1, sp->channels = 1, sp->dests = 3, sp->dest_mix[0] = 0, sp->dest_mix[1] = 1, sp->dest_mix[2] = 2;
    for (int d = 0; d < 3; d++) sp->vol[d][0][0] = sp->vol[d][0][1] = 0.1f;
    memcpy(sp->ramp, sp->vol, sizeof sp->ramp);
    for (int i = 0; i < 2; i++) lone_voice(i, FMT_PCM16, 48000, 1.0f, 8000, 1, WAVE), voices[i].dest_kind = DEST_SPLITTER, voices[i].dest = 0;
    frames_of(N);
    CHECK(silent_calls == 2 * N);   /* (three destinations, two buffers each: once a voice all the same) */
    sp->bq_on[2][0] = 1, sp->bq_epoch[2][0] = 1, biquad_set(sp->bq_b[2][0], sp->bq_a[2][0]);
    frames_of(N);
    CHECK(silent_calls == 2 * N + 2 * N);   /* (and once more for the destination with a filter: its own samples) */
    memset(sp->vol, 0, sizeof sp->vol), memset(sp->ramp, 0, sizeof sp->ramp);
    frames_of(N);
    CHECK(silent_calls == 0);   /* (no volume anywhere: nothing would be added, nothing is read) */
    for (int i = 0; i < 2; i++) voices[i].dest_kind = DEST_MIX, voices[i].dest = 0, voices[i].snap = 1;
    frames_of(N);
    CHECK(silent_calls == 0);   /* (straight to a mix that takes none of it) */
    for (int i = 0; i < 2; i++) voices[i].vol[0][1] = voices[i].vol[0][4] = 0.1f, voices[i].snap = 1;
    frames_of(N);
    CHECK(silent_calls == 2 * N);   /* (and into two of its buffers: once a voice) */
    printf("  calls: a channel's silence looked for once a voice for a splitter's unfiltered destinations and a mix's buffers, never where no volume takes it\n");
}

/* ---- the time of a frame on a busier scene: 64 voices as a game plays them, to a splitter or a mix ---- */
enum { BV = 64, BLEN = 1 << 18 };
static uint8_t *bwave[BV];
static void bench_scene(void) {
    reset();
    for (int m = 0; m < 2; m++) mixes[m].used = 1, mixes[m].volume = 1.0f;
    mixes[0].final_mix = 1, mixes[0].buffers = 6;
    mixes[1].buffers = 2, mixes[1].dest_kind = DEST_MIX, mixes[1].dest = 0, mixes[1].to[0][0] = mixes[1].to[1][1] = 0.5f;
    sink_mix = 0, sink_n = 6, lim_enabled = 1, lim_in = 1.0f, lim_threshold = 0.9f, lim_out = 1.0f, lim_env = 1.0f;
    Splitter *sp = &splitters[0];
    sp->used = 1, sp->channels = 1, sp->dests = 2, sp->dest_mix[0] = 0, sp->dest_mix[1] = 1;
    for (int b = 0; b < 4; b++) sp->vol[0][0][b] = sp->ramp[0][0][b] = 0.02f * (float)(b + 1);
    for (int b = 0; b < 2; b++) sp->vol[1][0][b] = sp->ramp[1][0][b] = 0.03f;
    MixEffect *e = &mix_effects[0];
    e->used = 1, e->kind = FXK_BIQUAD, e->mix = 1, e->order = 1, e->enabled = e->r_enabled = 1;
    e->ren.bq = (BqParam){.in = {0, 1}, .out = {0, 1}, .b = {0.4f, 0.2f, 0.1f}, .a = {0.5f, -0.25f}, .channels = 2, .state = FX_UPDATED};
    for (int i = 0; i < BV; i++) {
        Voice *v = &voices[i];
        if (!bwave[i]) CHECK(bwave[i] = malloc(BLEN));
        for (int b = 0; b < BLEN; b++) bwave[i][b] = (uint8_t)rnd();
        v->used = 1, v->state = PLAY_STARTED, v->snap = 1, v->volume = 1.0f;
        /* (40 mono ADPCM sounds at 32 kHz, 16 mono PCM16, 8 stereo PCM16 streams) */
        v->format = i < 40 ? FMT_ADPCM : FMT_PCM16, v->channels = i < 56 ? 1 : 2;
        v->rate = i < 40 ? 32000 : 48000, v->pitch = i % 4 == 3 ? 1.0f : 0.8f + 0.5f * fabsf(unit());
        if (v->format == FMT_ADPCM)
            for (int b = 0; b < BLEN; b += 8) bwave[i][b] &= 0x7B;
        for (int k = 0; k < 16; k++) v->coefs[k] = (int16_t)((int)(rnd() % 4096) - 2048);
        const int frames = v->format == FMT_ADPCM ? BLEN / 8 * 14 : BLEN / 2 / v->channels;
        v->wb[0] = 1, v->wbc[0] = (WB){.buffer = (uintptr_t)bwave[i], .size = BLEN, .end = frames, .loop = 1, .source = -1}, v->nwb = 1;
        if (i % 3 == 0) biquad_set(v->bq_b[0], v->bq_a[0]), v->bq_on[0] = 1;
        if (v->channels == 1 && i % 2) v->dest_kind = DEST_SPLITTER, v->dest = 0;
        else {
            v->dest_kind = DEST_MIX, v->dest = 0;
            for (int ch = 0; ch < v->channels; ch++) v->vol[ch][ch] = v->vol[ch][4 + ch] = 0.02f;
        }
    }
}
static double now(void) {   /* seconds on a clock that only goes forward (the wall clock may be set while this runs) */
#ifdef _WIN32
    int64_t count, frequency;
    QueryPerformanceCounter(&count), QueryPerformanceFrequency(&frequency);
    return (double)count / (double)frequency;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
#endif
}
static int by_time(const void *a, const void *b) { return (*(const double *)a > *(const double *)b) - (*(const double *)a < *(const double *)b); }
static void bench(void) {   /* how: 0 the C loops, then the kernels held to level 1 (the baseline) up to the CPU's */
    enum { N = 2000, ROUNDS = 5, WAYS = 5 };
    static int16_t pcm[FRAME * 6];
    double times[WAYS][ROUNDS], median[WAYS];
    uint64_t sum[WAYS] = {0};
    char names[WAYS][16] = {"the C loops"};
    pad_on = pad_tv_delay = 0;
    for (int round = 0; round < ROUNDS; round++)
        for (int how = 0; how <= top; how++) {
            bench_scene();
            native_now = how > 0;
            if (how) {
                CHECK(hos_audio_dsp_tier_cap(how) == how);
                snprintf(names[how], sizeof names[how], "%s", hos_audio_dsp_tier_name());
            }
            uint64_t s = 0;
            const double t0 = now();
            for (int f = 0; f < N; f++) {
                if (f % 16 == 0)   /* (a volume moved now and then: a ramp) */
                    for (int i = 0; i < BV; i++) voices[i].volume = 0.5f + 0.5f * (float)((f / 16 + i) % 4) / 4.0f;
                render_frame(pcm, 6);
                for (int i = 0; i < FRAME * 6; i++) s = s * 31 + (uint16_t)pcm[i];
            }
            times[how][round] = (now() - t0) / N;
            sum[how] = s;
        }
    CHECK(hos_audio_dsp_tier_cap(4) == top);
    /* (the median of the rounds, the ways run in turn, and every round beside it: the spread is there to see) */
    for (int how = 0; how <= top; how++) {
        CHECK(sum[how] == sum[0]);
        double sorted[ROUNDS];
        memcpy(sorted, times[how], sizeof sorted);
        qsort(sorted, ROUNDS, sizeof sorted[0], by_time);
        median[how] = sorted[ROUNDS / 2];
    }
    printf("  time: %d voices, a frame of 240 samples, the median of %d rounds: %.1f us on the C loops, %.1f us on the kernels (%s, this CPU's level: %.2fx; %.2f %% and %.2f %% of a core at 200 frames a second)\n",
           BV, ROUNDS, median[0] * 1e6, median[top] * 1e6, names[top], median[0] / median[top], median[0] * 200 * 100,
           median[top] * 200 * 100);
    for (int how = 0; how <= top; how++) {
        printf("    %s%s, median %.1f us, each round:", how ? "the kernels held to " : "", names[how], median[how] * 1e6);
        for (int round = 0; round < ROUNDS; round++) printf(" %.1f", times[how][round] * 1e6);
        printf("\n");
    }
}

/* The shell's HOS_ switches out of the environment (HOS_NATIVE_AUDIO_DSP, HOS_AB, HOS_AUDIO_*, ...): the mixer reads
   them at its first frame, so it finds its defaults and the check alone says which loops a frame runs on. */
#ifdef _WIN32
#define ENVIRON _environ   /* (both from stdlib.h: _environ a macro, _putenv a DLL's, in mingw's) */
#else
extern char **environ;
int unsetenv(const char *);
#define ENVIRON environ
#endif
static void drop_hos_switches(void) {
    for (int again = 1; again;) {
        again = 0;
        for (char **e = ENVIRON; e && *e; e++) {
            if (strncmp(*e, "HOS_", 4) && strncmp(*e, "hos_", 4)) continue;
            char name[256];
            size_t n = strcspn(*e, "=");
            CHECK(n + 2 < sizeof name);
            memcpy(name, *e, n), name[n] = 0;
#ifdef _WIN32
            name[n] = '=', name[n + 1] = 0;
            _putenv(name);
#else
            unsetenv(name);
#endif
            again = 1;
            break;
        }
    }
    CHECK(!getenv("HOS_NATIVE_AUDIO_DSP"));
}

int main(int argc, char **argv) {
    drop_hos_switches();
    top = hos_audio_dsp_tier_cap(4);
    CHECK(top >= 1 && top <= 4 && !said_lines);
    compare(2, 0, 0, 0);
    /* (the mixer said which loops it runs at its first frame, which the C loops ran, and has not said it again) */
    CHECK(said_lines == 1 && !strcmp(said, "audio: C reference DSP active (HOS_NATIVE_AUDIO_DSP=unset)"));
    compare(6, 0, 0, 1);
    compare(6, 1, 0, 0);
    compare(2, 1, 480, 0);
    calls();
    if (argc > 1 && !strcmp(argv[1], "--bench")) bench();
    /* the line of a first frame on the kernels: the level they run at */
    static int16_t pcm[FRAME * 6];
    char want[200];
    snprintf(want, sizeof want, "audio: native DSP kernels active (tier: %s, HOS_NATIVE_AUDIO_DSP=unset)", hos_audio_dsp_tier_name());
    CHECK(said_lines == 1);
    au_native_said = 0, native_now = 1;
    render_frame(pcm, 6), render_frame(pcm, 6);
    CHECK(said_lines == 2 && !strcmp(said, want));
    printf("  log: %s\n", said);
    printf("PASS: the mixer on the Rust kernels gives the C loops' samples and state\n");
    return 0;
}
