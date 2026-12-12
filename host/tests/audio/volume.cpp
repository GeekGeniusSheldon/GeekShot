// The Audio tab's Volume and Mute in background (host/nn_audio.c audio_apply_gain and the rest, as they are): a change
// ramps over a frame, nothing clips, one gain for every channel; a squared curve; an overlay counts as the game's only
// while the game was last in front; the controller speaker gets the same ramp. And the host alone reads the two settings.
#include "check.h"
#include "mod_toml.h"
#include "src_rules.h"
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <regex>
#include "cut/audio_gain.inc"
static void fill(int16_t* pcm, int n, int16_t v) { for (int i = 0; i < n; i++) pcm[i] = (int16_t)(i & 1 ? -v : v); }

TEST_CASE("the ramp, the curve, the front, the controller speaker") {
    enum { FRAMES = 240, CH = 2 };
    static int16_t pcm[FRAMES * CH];
    /* full volume: the samples as they were, the extremes too */
    fill(pcm, FRAMES * CH, 32767);
    pcm[1] = -32768;
    CHECK((audio_apply_gain(pcm, FRAMES, CH, 1.0f, 1.0f) == 1.0f));
    CHECK((pcm[0] == 32767 && pcm[1] == -32768 && pcm[2] == 32767));
    /* 100% to 0: a ramp down over the frame (no jump at its start), silent at its end */
    fill(pcm, FRAMES * CH, 20000);
    CHECK((audio_apply_gain(pcm, FRAMES, CH, 1.0f, 0.0f) == 0.0f));
    CHECK((pcm[0] > 19800));
    CHECK((pcm[(FRAMES - 1) * CH] == 0 && pcm[(FRAMES - 1) * CH + 1] == 0));
    for (int i = 1; i < FRAMES; i++) CHECK((pcm[i * CH] <= pcm[(i - 1) * CH]));
    /* both channels get one gain (left positive, right negative here) */
    for (int i = 0; i < FRAMES; i++) CHECK((pcm[i * CH] == -pcm[i * CH + 1]));
    /* held at 50%: every sample halved */
    fill(pcm, FRAMES * CH, 20000);
    CHECK((audio_apply_gain(pcm, FRAMES, CH, 0.5f, 0.5f) == 0.5f));
    for (int i = 0; i < FRAMES * CH; i++) CHECK((std::abs(pcm[i]) == 10000));
    /* 0 back up to 100%: no sample past what it was (gains up to 1: nothing clips) */
    fill(pcm, FRAMES * CH, -32768);
    CHECK((audio_apply_gain(pcm, FRAMES, CH, 0.0f, 1.0f) == 1.0f));
    for (int i = 0; i < FRAMES * CH; i++) CHECK((pcm[i] >= -32768 && pcm[i] <= 32767));
    CHECK((pcm[(FRAMES - 1) * CH] == -32768));
    /* six channels: the same */
    static int16_t six[FRAMES * 6];
    fill(six, FRAMES * 6, 1000);
    audio_apply_gain(six, FRAMES, 6, 0.25f, 0.25f);
    for (int i = 0; i < FRAMES * 6; i++) CHECK((std::abs(six[i]) == 250));
    /* the Volume row's curve: squared, 50% a quarter (-12 dB), held to 0..100, rising */
    CHECK((audio_volume_curve(100) == 1.0f && audio_volume_curve(0) == 0.0f));
    CHECK((fabsf(audio_volume_curve(50) - 0.25f) < 1e-6f));
    CHECK((audio_volume_curve(150) == 1.0f && audio_volume_curve(-5) == 0.0f));
    for (int v = 5; v <= 100; v += 5) CHECK((audio_volume_curve(v) > audio_volume_curve(v - 5)));
    /* in front: the game's window yes, another normal window no; an overlay (a toast, a tray flyout, Steam's) only while
       the last normal window in front was the game's */
    int last = 1;
    CHECK((audio_front_decide(1, 0, &last) == 1 && last == 1));
    CHECK((audio_front_decide(0, 1, &last) == 1));   /* (Steam's overlay over the game) */
    CHECK((audio_front_decide(0, 0, &last) == 0 && last == 0));   /* (alt-tab to a browser) */
    CHECK((audio_front_decide(0, 1, &last) == 0));   /* (a toast while the game is behind: still muted) */
    CHECK((audio_front_decide(1, 0, &last) == 1 && last == 1));   /* (back to the game) */
    /* the controller speaker's frame (host/pad_speaker.c) gets the TV's ramp: Mute in background silences a Controller
       only sound (on the pad's frame alone) and a Controller + TV one (on both) by the frame's end, as the TV's */
    static float pad[FRAMES];
    for (int i = 0; i < FRAMES; i++) pad[i] = 0.5f;
    audio_apply_gain_mono(pad, FRAMES, 1.0f, 1.0f);
    CHECK((pad[0] == 0.5f && pad[FRAMES - 1] == 0.5f));   /* (full volume: as it was) */
    audio_apply_gain_mono(pad, FRAMES, 1.0f, 0.0f);   /* (Controller only, alt-tab with Mute in background) */
    CHECK((pad[0] > 0.49f && pad[FRAMES - 1] == 0.0f));
    for (int i = 1; i < FRAMES; i++) CHECK((pad[i] <= pad[i - 1]));
    fill(pcm, FRAMES * CH, 20000);
    for (int i = 0; i < FRAMES; i++) pad[i] = 0.5f;
    audio_apply_gain(pcm, FRAMES, CH, 1.0f, 0.0f);   /* (Controller + TV: both copies, one ramp) */
    audio_apply_gain_mono(pad, FRAMES, 1.0f, 0.0f);
    CHECK((pcm[(FRAMES - 1) * CH] == 0 && pad[FRAMES - 1] == 0.0f));
    for (int i = 0; i < FRAMES; i++) pad[i] = 0.5f;
    audio_apply_gain_mono(pad, FRAMES, 0.0f, 0.0f);   /* (still muted: silence) */
    for (int i = 0; i < FRAMES; i++) CHECK((pad[i] == 0.0f));
    for (int i = 0; i < FRAMES; i++) pad[i] = 0.5f;
    audio_apply_gain_mono(pad, FRAMES, 0.25f, 0.25f);   /* (Volume 50%: a quarter, as the TV) */
    for (int i = 0; i < FRAMES; i++) CHECK((fabsf(pad[i] - 0.125f) < 1e-6f));
}
