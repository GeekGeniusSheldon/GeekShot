// The places the Longshot grass renderer puts its circles of grass at, their shares, and the point it writes for the
// game's range term (vk_draw.cpp turf_populate and sim_turf_population.h, cut): Link while the camera is near him, as
// the game's own player cameras keep it in ordinary play, so his ground is as #2772 had it at any Distance; the camera
// once it is away from him, read where the pool producer's range test reads it (c3 bytes 64, 68 and 72); between, a
// circle at each, and the range's point on its way from him to the camera. Measured from Link alone, the ground in
// front of a camera away from him was left bare: the Hyrule Field fly-over, the free camera (#4375); measured from the
// camera alone, a short reach left Link's feet bare with the camera a few metres behind him.
#include "check.h"
#include "std_all.h"

namespace {
struct NvnState {};
struct Stage {};
struct TurfActorSnapshot {
    float position[3]{};
    bool valid = false;
    bool actor_turf = false;
};
struct TurfPopulationControls {
    float link[2], camera[2], link_weight;
};
namespace sim_turf_population {
#include "cut/turf_centre_rule.inc"
}  // namespace sim_turf_population
using VkCommandBuffer = int;
using VkBuffer = int;

// The pool producer's constant banks: the camera's three words in c3, `others` everywhere else.
float camera_words[3]{}, others = 0.0f;
uint32_t stage_cbuf_word(const NvnState&, const Stage&, uint32_t index, uint32_t offset) {
    if (index == 3 && offset >= 64 && offset < 76 && offset % 4 == 0) return std::bit_cast<uint32_t>(camera_words[(offset - 64) / 4]);
    return std::bit_cast<uint32_t>(others);
}

float written[3]{};
void vkCmdUpdateBuffer(VkCommandBuffer, VkBuffer, uint64_t offset, uint64_t size, const void* data) {
    CHECK((offset == 0 && size == sizeof written));
    std::memcpy(written, data, sizeof written);
}

struct Centre {
    TurfPopulationControls pushed;   // the shader's two circles (x, z) and Link's share
    float written[3];  // the blade list's first words (x, y, z): the game's range origin
};
Centre measure(std::array<float, 3> at_camera, std::array<float, 3> at_link, float elsewhere = 0.0f) {
    std::copy(at_camera.begin(), at_camera.end(), camera_words);
    others = elsewhere;
    std::fill(std::begin(written), std::end(written), -1.0f);
    const NvnState s;
    const Stage stage;
    const TurfActorSnapshot turf_actor{{at_link[0], at_link[1], at_link[2]}, true, true};
    const VkCommandBuffer cmd = 0;
    const struct { VkBuffer buf = 0; } list;
#include "cut/turf_centre.inc"
#include "cut/turf_centre_controls.inc"
    };
#include "cut/turf_centre_write.inc"
    ;
    (void)actor_valid;
    return {controls, {written[0], written[1], written[2]}};
}

bool circles(const Centre& c, std::array<float, 3> link, std::array<float, 3> camera) {
    return c.pushed.link[0] == link[0] && c.pushed.link[1] == link[2] && c.pushed.camera[0] == camera[0] && c.pushed.camera[1] == camera[2];
}
bool range_from(const Centre& c, std::array<float, 3> p) {
    return c.written[0] == p[0] && c.written[1] == p[1] && c.written[2] == p[2];
}
// One circle, at p: both places on it, so the shader's ring limit and tile cull are that circle's alone.
bool is(const Centre& c, std::array<float, 3> p) { return circles(c, p, p) && range_from(c, p); }
std::array<float, 3> at(std::array<float, 3> link, float dx, float dy, float dz) { return {link[0] + dx, link[1] + dy, link[2] + dz}; }
}  // namespace

TEST_CASE("Link is the centre while the camera is near him: ordinary play as before #4375") {
    const std::array link{100.0f, 2.0f, -480.0f};
    // (the game's camera about 4 behind him and 1-2 up, as measured in play; farther, up to link_near; and a camera
    // straight above him, apart being across the ground)
    for (const auto camera : {at(link, 0.0f, 1.5f, 4.0f), at(link, -3.0f, 2.0f, -3.0f), at(link, 5.5f, 3.0f, 0.0f),
                              at(link, 0.0f, 4.0f, -8.0f), at(link, 6.0f, 2.0f, 8.0f), at(link, 0.0f, 30.0f, 0.0f)})
        CHECK((is(measure(camera, link), link) && measure(camera, link).pushed.link_weight == 1.0f));
}

TEST_CASE("the camera is the centre once it is away from Link: the fly-over, the free camera") {
    const std::array link{100.0f, 2.0f, -480.0f};
    // (Hyrule Field's fly-over: the camera about 56 ahead of Link; the free camera at 20, 30 and 45)
    for (const auto camera : {at(link, 56.0f, 10.0f, 0.0f), at(link, 0.0f, 3.0f, 20.0f), at(link, -30.0f, 6.0f, 0.0f),
                              at(link, 27.0f, 8.0f, -36.0f)})
        CHECK((is(measure(camera, link), camera) && measure(camera, link).pushed.link_weight == 0.0f));
    // (the other words of the banks change nothing)
    CHECK(is(measure({1.0f, 2.0f, 3.0f}, {90.0f, 9.0f, 90.0f}, 77.0f), {1.0f, 2.0f, 3.0f}));
}

TEST_CASE("between, a circle at each, the share going smoothly from Link's to the camera's, the range's point with it") {
    const std::array link{100.0f, 2.0f, -480.0f};
    // (15 apart: half way, in all three)
    const std::array half = at(link, 0.0f, 6.0f, 15.0f);
    CHECK((circles(measure(half, link), link, half) && measure(half, link).pushed.link_weight == 0.5f));
    CHECK(range_from(measure(half, link), at(link, 0.0f, 3.0f, 7.5f)));
    // (the camera walked away 1 cm at a time, 0 to 30: no jump, and neither the point nor the share comes back to Link)
    float last = 0.0f, share = 1.0f;
    std::array<float, 3> before = link;
    bool smooth = true, outward = true;
    for (int cm = 0; cm <= 3000; ++cm) {
        const Centre c = measure(at(link, 0.0f, 4.0f, cm / 100.0f), link);
        const std::array<float, 3> now{c.written[0], c.written[1], c.written[2]};
        const float step = std::hypot(now[0] - before[0], now[1] - before[1], now[2] - before[2]);
        const float from_link = std::hypot(now[0] - link[0], now[2] - link[2]);
        smooth &= step < 0.04f && share - c.pushed.link_weight < 0.002f;
        outward &= from_link >= last && c.pushed.link_weight <= share;
        last = from_link, before = now, share = c.pushed.link_weight;
    }
    CHECK(smooth);
    CHECK(outward);
    // (12 and 18 apart: mostly Link's, mostly the camera's)
    CHECK(measure(at(link, 0.0f, 0.0f, 12.0f), link).written[2] < link[2] + 1.5f);
    CHECK(measure(at(link, 0.0f, 0.0f, 18.0f), link).written[2] > link[2] + 16.0f);
}

TEST_CASE("Link where the camera's words are not a place") {
    const std::array link{5.0f, 6.0f, 7.0f};
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    for (const std::array<float, 3> bad : {std::array{nan, 0.0f, 0.0f}, std::array{0.0f, inf, 0.0f}, std::array{0.0f, 0.0f, 2e6f}})
        CHECK(is(measure(bad, link), link));
}
