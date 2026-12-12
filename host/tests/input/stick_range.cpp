// The Insert menu's Stick range (issue 88, #3604): a stick counts as fully tilted from that share of the pad's range,
// scaled along its own direction; XInput and SDL scale once, after the dead zone; the row is system/controls'.
#include "check.h"
#include "mod_toml.h"
#include "src_rules.h"

#include <array>
#include <cstdint>

typedef long LONG;
static void InterlockedExchange(volatile LONG* p, LONG v) { *p = v; }
static volatile LONG pad_left_raw[2];
#include "cut/stick_range.inc"

static void expect(int percent, std::array<int32_t, 4> in, std::array<int32_t, 4> want) {
    int32_t v[4] = {in[0], in[1], in[2], in[3]};
    const LONG before[2] = {pad_left_raw[0], pad_left_raw[1]};
    hos_stick_range(percent, v);
    CAPTURE(percent);
    CAPTURE(in[0]);
    CAPTURE(in[1]);
    CHECK((v[0] == want[0] && v[1] == want[1] && v[2] == want[2] && v[3] == want[3]));
    // (the left stick as the pad gave it, for HOS_STICK_LOG: kept when it moved, left as it was at rest)
    const bool moved = in[0] || in[1];
    CHECK((pad_left_raw[0] == (moved ? in[0] : before[0]) && pad_left_raw[1] == (moved ? in[1] : before[1])));
}

TEST_CASE("the range scales each stick along its direction, to an axis's end and no further") {
    for (int same : {100, 101, 69, 0, -5, 1000}) {   // (100%, and no percent of the row's: as the pad reports)
        expect(same, {0, 31000, -32767, 12}, {0, 31000, -32767, 12});
        expect(same, {23170, -23170, 0, 0}, {23170, -23170, 0, 0});
    }
    expect(90, {0, 29491, 0, 0}, {0, 32767, 0, 0});
    expect(90, {0, 31000, 0, 0}, {0, 32767, 0, 0});   // (a Switch Pro Controller's ordinary full push)
    expect(90, {0, 32767, 0, 0}, {0, 32767, 0, 0});
    expect(90, {0, -30400, 0, 0}, {0, -32767, 0, 0});
    expect(90, {9000, 0, 0, -18000}, {10000, 0, 0, -20000});
    expect(80, {0, 0, 16000, 0}, {0, 0, 20000, 0});
    expect(70, {-22937, 0, 0, 0}, {-32767, 0, 0, 0});
    expect(90, {0, 0, 0, 0}, {0, 0, 0, 0});
    expect(90, {1200, 31000, 0, 0}, {1268, 32767, 0, 0});   // (two pads in turn, the second at rest: the log keeps the first)
    expect(90, {0, 0, 0, 0}, {0, 0, 0, 0});
    CHECK((pad_left_raw[0] == 1200 && pad_left_raw[1] == 31000));
    expect(90, {2000, 31000, 0, 0}, {2114, 32767, 0, 0});
    expect(90, {-32767, 32767, 0, 0}, {-32767, 32767, 0, 0});   // (a square gate's corner)
    expect(90, {23170, -23170, 0, 0}, {25744, -25744, 0, 0});   // (a round gate's diagonal)
}

TEST_CASE("never less than the pad gave, never past an axis's end, the same angle on every side") {
    const auto iabs = [](int64_t v) { return v < 0 ? -v : v; };
    for (int percent = 70; percent < 100; percent += 5)
        for (int32_t x = -32767; x <= 32767; x += 331)
            for (int32_t y = -32767; y <= 32767; y += 337) {
                int32_t v[4] = {x, y, -y, x}, m[4] = {-x, -y, y, -x};
                const int32_t in[4] = {x, y, -y, x};
                hos_stick_range(percent, v);
                hos_stick_range(percent, m);
                bool ok = v[2] == -v[1] && v[3] == v[0] &&
                          iabs((int64_t)x * v[1] - (int64_t)y * v[0]) <= 2 * (iabs(x) + iabs(y)) + 2;
                for (int k = 0; k < 4; k++)
                    ok = ok && v[k] <= 32767 && v[k] >= -32767 && iabs(v[k]) >= iabs(in[k]) && (int64_t)v[k] * in[k] >= 0 &&
                         m[k] == -v[k];
                if (!ok) {
                    CAPTURE(percent);
                    CAPTURE(x);
                    CAPTURE(y);
                    REQUIRE(ok);
                }
            }
}
