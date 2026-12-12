// The mixer's next deadline (host/nn_audio.c audio_mix_deadline): a hitch is mixed out on the old grid, frame by frame;
// a long pause is not (the old 100 ms jump left the sound behind).
#include "check.h"
#include "src_rules.h"
#include <cstdint>
#include "cut/audio_mix_deadline.inc"

static int caught_up(int64_t late) {   // (frames mixed before the deadline is ahead of a still `now`)
    const int64_t period = 5000000, start = 1000000000, now = start + late;
    int64_t next = start;
    int n = 0;
    while (next <= now && n < 10000) next = audio_mix_deadline(now, next, period), n++;
    return n;
}

TEST_CASE("a hitch is mixed out, a long pause is not") {
    const int64_t period = 5000000, start = 1000000000;
    CHECK(audio_mix_deadline(start + 40000000, start, period) == start + period);
    CHECK(caught_up(40000000) == 9);
    CHECK(caught_up(150000000) == 31);
    CHECK(caught_up(4000000000LL) == 1);
    CHECK(audio_mix_deadline(start + 4000000000LL, start, period) == start + 4000000000LL + period);
    const std::string src = read_repo_file("host/nn_audio.c");
    const size_t a = src_at(src, "static DWORD WINAPI renderer_main");
    const std::string loop = src.substr(a, src.find("/* ---- renderer lifecycle", a) - a);
    CHECK(src_has(loop, "audio_mix_deadline("));
    CHECK(!src_has(loop, "100000000"));
}
