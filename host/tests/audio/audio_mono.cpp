// Live mono mixing (host/nn_audio.c audio_mono, cut, in mono_mix.c): the stereo average with safe extremes, Off restoring
// stereo on the next frame with no restart, surround and silence untouched; the renderer loop's call reads the game's
// snapshot (Speaker layout = Mono, #2434), Auto never meaning Mono. Then where the call sits in the loop.
#include "check.h"
#include "source_text.h"

#include <cstdint>
#include <cstring>

extern "C" {
extern int output_choice;
void mono(int16_t* pcm, int frames, int channels, int enabled);
void mix_output(int16_t* pcm, int FRAME, int out_channels);
}

TEST_CASE("mono averages stereo, safely, live, and leaves the rest alone") {
    const int16_t original[] = {32767, 32767, -32768, -32768, 32767, -32768, 0, 2000, -3000, 1000, 0, 0};
    const int16_t expected[] = {32767, 32767, -32768, -32768, 0, 0, 1000, 1000, -1000, -1000, 0, 0};
    int16_t pcm[12];
    std::memcpy(pcm, original, sizeof pcm);
    mono(pcm, 6, 2, 0);
    CHECK(std::memcmp(pcm, original, sizeof pcm) == 0);
    mono(pcm, 6, 2, 1);
    CHECK(std::memcmp(pcm, expected, sizeof pcm) == 0);
    // (Off on the next frame restores stereo, without a restart)
    std::memcpy(pcm, original, sizeof pcm);
    mono(pcm, 6, 2, 0);
    CHECK(std::memcmp(pcm, original, sizeof pcm) == 0);
    mono(pcm, 2, 6, 1);
    CHECK(std::memcmp(pcm, original, sizeof pcm) == 0);
    mono(pcm, 0, 2, 1);
    CHECK(std::memcmp(pcm, original, sizeof pcm) == 0);
    // (the renderer loop's own option expression: Auto never means Mono, even on stereo)
    for (int choice : {0, 1, 2, 3, 1, 3, 0}) {
        CAPTURE(choice);
        output_choice = choice;
        std::memcpy(pcm, original, sizeof pcm);
        mix_output(pcm, 6, 2);
        CHECK(std::memcmp(pcm, choice == 3 ? expected : original, sizeof pcm) == 0);
        std::memcpy(pcm, original, sizeof pcm);
        mix_output(pcm, 2, 6);
        CHECK(std::memcmp(pcm, original, sizeof pcm) == 0);
    }
}
