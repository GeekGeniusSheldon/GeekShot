// The game's lamps next to our lantern lights (gpu/vk/rt_lamp_match.h): the table's records decoded, which lights have a lamp, the hold when a lamp leaves the table and when a frame reads
// none. tests/test_rt_emitters.py builds and runs this. No Vulkan, no game.
#include "../gpu/vk/rt_lamp_match.h"

#include <cstdio>
#include <cstring>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

namespace lm = mkwvk::rt_lamp_match;

namespace {
struct Light {
    float place[3];
    uint64_t key;
};
void record(float* t, uint32_t i, uint32_t type, float r, float g, float b, float inv_range, float x, float y, float z) {
    float* f = t + static_cast<size_t>(i) * lm::kRecordFloats;
    std::memcpy(f + 4, &type, 4);
    f[8] = r, f[9] = g, f[10] = b, f[11] = inv_range, f[12] = x, f[13] = y, f[14] = z;
}
}  // namespace

int main() {
    std::vector<float> table(static_cast<size_t>(lm::kRecords) * lm::kRecordFloats, 0.0f);
    record(table.data(), 0, 100, 2, 1, 0.5f, 0.1f, 1, 2, 3);                       // a point lamp
    record(table.data(), 1, 1, 1, 1, 1, 0.2f, 10, 0, 0);                           // a spot
    record(table.data(), 2, 7, 1, 1, 1, 0.2f, 5, 5, 5);                            // another type: no lamp
    record(table.data(), 3, 100, 0, 0, 0, 0.2f, 6, 6, 6);                          // no colour
    record(table.data(), 4, 100, 1, 1, 1, 0.0f, 7, 7, 7);                          // no range
    record(table.data(), 5, 100, 1, 1, 1, 0.2f, std::nanf(""), 0, 0);              // not a number
    record(table.data(), 6, 100, -1, 1, 1, 0.2f, 8, 8, 8);                         // a negative colour
    std::vector<lm::Lamp> lamps;
    lm::decode_table(table.data(), lm::kRecords, lamps);
    CHECK("two records are lamps", lamps.size() == 2);
    CHECK("the point lamp's place and colour", lamps[0].place[2] == 3.0f && lamps[0].colour[0] == 2.0f && !lamps[0].spot);
    CHECK("the spot", lamps[1].spot && lamps[1].place[0] == 10.0f);
    lm::decode_table(table.data(), 1, lamps);
    CHECK("only the records given are read", lamps.size() == 1);
    lm::decode_table(table.data(), lm::kRecords, lamps);

    const float at[3] = {1.2f, 2.0f, 3.0f}, away[3] = {1.0f, 2.0f, 4.0f};
    float d = 0;
    CHECK("a lamp 0.2 m off is the bulb's own", lm::has_lamp(at, lamps, lm::kReach, &d) && std::fabs(d - 0.2f) < 1e-5f);
    CHECK("a lamp 1 m off is not", !lm::has_lamp(away, lamps));

    lm::Matcher m;
    const uint64_t a = 1, b = 2;
    CHECK("no list read yet: nothing matches", !m.matches(a, at, 10));
    m.set_lamps(10, lamps);
    CHECK("a bulb with a lamp matches", m.matches(a, at, 10));
    CHECK("a bulb without does not", !m.matches(b, away, 10));
    CHECK("an empty read changes nothing", (m.set_lamps(11, {}), m.matches(a, at, 11) && !m.matches(b, away, 11)));
    // the lamp leaves the table (others stay): the bulb keeps matching for the hold, then is ours
    std::vector<lm::Lamp> other(1);
    other[0].place[0] = 100.0f;
    m.set_lamps(20, other);
    CHECK("a bulb whose lamp left keeps matching", m.matches(a, at, 11 + lm::kMatchHold));  // (last near a lamp in frame 11)
    CHECK("then it is ours", !m.matches(a, at, 11 + lm::kMatchHold + 1));
    CHECK("the list stands for kListHold frames", (m.set_lamps(30, lamps), m.matches(b, at, 30 + lm::kListHold)) && !m.matches(6, away, 30 + lm::kListHold));
    CHECK("not beyond", !m.matches(7, at, 30 + lm::kListHold + 1));
    m.set_lamps(100, lamps);
    CHECK("matched again", m.matches(a, at, 100));
    m.clear();
    CHECK("another area: nothing is remembered", !m.matches(a, at, 101) && m.lamps() == 0);

    // the filter keeps the order of the lights that stay, and counts the others
    m.set_lamps(200, lamps);
    std::vector<Light> lights = {{{50, 0, 0}, 1}, {{1, 2, 3}, 2}, {{60, 0, 0}, 3}, {{10, 0.1f, 0}, 4}, {{70, 0, 0}, 5}};
    const uint32_t gone = lm::without_lamped(lights, m, 200);
    CHECK("two lights are left out", gone == 2 && lights.size() == 3);
    CHECK("the others stay in order", lights[0].key == 1 && lights[1].key == 3 && lights[2].key == 5);
    std::puts("ok");
    return 0;
}
