// The FPS counter's rates (vk_stats.cpp fps_take): the first sample only starts the interval (it showed the frames since
// launch over one second), and a late sample covers the whole time since the last.
#include "check.h"
#include <array>
#include <cstdint>
#include "cut/fps_take.inc"

TEST_CASE("the first sample starts the interval, the next ones are rates") {
    const int64_t half = 500000000, s = 1000000000;
    int64_t next = 0, last_shown = 0, last_game = 0;
    double shown = -1, game = -1;
    const auto take = [&](int64_t now, int64_t sh, int64_t ga) { return fps_take(now, sh, ga, &next, &last_shown, &last_game, &shown, &game); };
    CHECK(!take(s, 4000, 3900));   // (turned on after thousands of frames: that total is not published)
    CHECK((shown == -1 && game == -1));
    CHECK((next == s + half && last_shown == 4000 && last_game == 3900));
    CHECK(!take(s + half - 1, 4010, 3910));
    CHECK(last_shown == 4000);
    for (const auto& v : {std::array<int64_t, 3>{s + half, 4030, 3930}, {s + half * 3, 4090, 3990}}) {
        CAPTURE(v[0]);
        CHECK(take(v[0], v[1], v[2]));
        CHECK((shown > 59.9 && shown < 60.1 && game > 59.9 && game < 60.1));
    }
}
