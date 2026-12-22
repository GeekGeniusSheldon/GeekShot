// The Longshot grass where it matters (host_shaders/turf_population.comp's populate_patch, ring limit and tile cull,
// cut, as C++, with the circles vk_draw.cpp turf_populate gives them, cut): round Link with the game's camera a few
// metres behind him, at any Distance, as #2772 had it; in front of a camera away from him, where #2772 drew nothing
// (#4375); and with the camera between, a circle at each, thinned. Measured from the camera alone, a reach shorter than
// the camera is behind Link left his feet bare (a custom Distance of 5 with the camera 8 behind) and thinned the ground
// ahead of him (Low, 20, with the camera 8 behind); measured from one point sliding between them, a short reach left
// both bare.
#include "check.h"
#include "std_all.h"
#include <numeric>
#include <tuple>
#include <utility>
#include "sim_turf_population.h"
using uint = unsigned;
#include "cut/turf_constants.inc"

namespace {
struct NvnState {};
struct Stage {};
// The camera's words where the pool producer's range test reads them (c3 bytes 64, 68 and 72), nothing else.
std::array<float, 3> camera_words{};
uint32_t stage_cbuf_word(const NvnState&, const Stage&, uint32_t index, uint32_t offset) {
    return index == 3 && offset >= 64 && offset < 76 ? std::bit_cast<uint32_t>(camera_words[(offset - 64) / 4]) : 0u;
}
struct alignas(8) vec2 {   // (aligned as in the shader's push constants)
    float x, y;
};
// Where turf_populate puts the circles, and Link's share: the camera at camera_at, Link at link_at, in play.
struct Circles {
    vec2 link, camera;
    float link_weight;
};
Circles circles_of(std::array<float, 3> camera_at, std::array<float, 3> link_at) {
    using namespace mkwvk;
    camera_words = camera_at;
    const NvnState s;
    const Stage stage;
    const struct {
        float position[3];
        bool valid;
    } turf_actor{{link_at[0], link_at[1], link_at[2]}, true};
#include "cut/turf_centre.inc"
    (void)actor_valid, (void)centre;
    return {{link_circle[0], link_circle[2]}, {camera_circle[0], camera_circle[2]}, link_weight};
}

vec2 operator/(vec2 v, float s) { return {v.x / s, v.y / s}; }
vec2 operator-(vec2 a, vec2 b) { return {a.x - b.x, a.y - b.y}; }
vec2 operator+(vec2 v, float s) { return {v.x + s, v.y + s}; }
vec2 floor(vec2 v) { return {std::floor(v.x), std::floor(v.y)}; }
float floor(float x) { return std::floor(x); }
vec2 abs(vec2 v) { return {std::fabs(v.x), std::fabs(v.y)}; }
float distance(vec2 a, vec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }
float dot(vec2 a, vec2 b) { return a.x * b.x + a.y * b.y; }
float mix(float a, float b, float t) { return a * (1.0f - t) + b * t; }
vec2 mix(vec2 a, vec2 b, float t) { return {mix(a.x, b.x, t), mix(a.y, b.y, t)}; }
float ceil(float x) { return std::ceil(x); }
float clamp(float x, float lo, float hi) { return std::clamp(x, lo, hi); }
vec2 clamp(vec2 v, vec2 lo, vec2 hi) { return {clamp(v.x, lo.x, hi.x), clamp(v.y, lo.y, hi.y)}; }
float max(float a, float b) { return std::max(a, b); }
float min(float a, float b) { return std::min(a, b); }
uint min(uint a, uint b) { return std::min(a, b); }
uint atomicAdd(uint& at, uint value) { const uint was = at; at += value; return was; }
uint bitfieldReverse(uint v) {
    uint r = 0;
    for (int i = 0; i < 32; ++i) r |= ((v >> i) & 1u) << (31 - i);
    return r;
}

uint counts[ring_capacity]{}, offsets[ring_capacity]{};
uint end_ring = 0, demand = 0, dispatch_words[4]{}, blades[64]{};
uint demanded() { return demand; }
// The shader's push constants, and the struct the renderer pushes for them.
struct Block {
#include "cut/turf_push_block.inc"
} pc;
#include "cut/turf_push_struct.inc"
;
#include "cut/turf_shader_fns.inc"
#include "cut/turf_reach_limits.inc"
#include "cut/turf_populate_patch.inc"

// A preset's grass, or a custom one: Density, Distance, Fade start (game/crates/api/src/settings/sim_turf.rs), on
// Hyrule Field's pitch.
void preset(uint density, float reach, float fade_start) {
    pc.pitch = 0.25f;
    pc.reach = reach;
    pc.fade_start_fraction = fade_start;
    pc.quota = density;
    pc.fade_power = mkwvk::sim_turf_population::applied_fade_power(1);
    pc.patch_radius_min = 0.0f;
    pc.patch_radius_step = 1.0f / 255.0f;
    pc.inverse_reference_radius = 1.0f;
}

void use(Circles c) { pc.link = c.link, pc.camera = c.camera, pc.link_weight = c.link_weight; }

// The blades of one full-size patch at pos with those circles, its tile culled and its ring limited as main() has them;
// limited false: neither, what the density alone gives. `key`: the patch's place in the atlas (its rounding).
struct Patch {
    uint blades, ring;
};
Patch patch_at(vec2 pos, bool limited = true, uint key = 3) {
    pc.mode = 0;
    const float tile = 32.0f * pc.pitch;
    const vec2 origin{std::floor(pos.x / tile) * tile, std::floor(pos.y / tile) * tile};
    if (limited && !tile_in_reach(origin, tile)) return {0, 0};
    populate_patch(pos, key / 256, key % 256, footprint_bins - 1, limited ? rings_in_reach() : ring_capacity);
    // (the one ring it was counted in, cleared for the next patch; within the reach and the circles' distance apart)
    for (uint ring = 0; ring < 1024; ++ring)
        if (counts[ring]) return {std::exchange(counts[ring], 0u), ring};
    return {0, 0};
}
// One circle, at centre.
uint blades_from(vec2 pos, vec2 centre) {
    use({centre, centre, 1.0f});
    return patch_at(pos).blades;
}
// The same with the camera at camera and Link at link, as turf_populate has them (the camera 2 up, Link in play).
uint blades_at(vec2 pos, vec2 camera, vec2 link) {
    use(circles_of({camera.x, 2.0f, camera.y}, {link.x, 0.0f, link.y}));
    return patch_at(pos).blades;
}
}  // namespace

TEST_CASE("the renderer pushes the fields where the shader reads them") {
    using Host = TurfPopulationControls;
    CHECK(sizeof(Host) == sizeof(Block));
#define SAME(host, shader) CHECK(offsetof(Host, host) == offsetof(Block, shader))
    SAME(link, link);
    SAME(camera, camera);
    SAME(link_weight, link_weight);
    SAME(pitch, pitch);
    SAME(reach, reach);
    SAME(fade_start_fraction, fade_start_fraction);
    SAME(patch_radius_min, patch_radius_min);
    SAME(patch_radius_step, patch_radius_step);
    SAME(inverse_reference_radius, inverse_reference_radius);
    SAME(tiles, tile_count);
    SAME(terrain_base, terrain_base);
    SAME(quota, quota);
    SAME(budget, budget);
    SAME(list_base, list_base);
    SAME(dispatch_base, dispatch_base);
    SAME(mode, mode);
    SAME(fade_power, fade_power);
    SAME(layout_word, layout_word);
#undef SAME
}

TEST_CASE("the ground round Link as #2772 had it with the game's camera behind him, at any Distance") {
    const vec2 link{100.0f, -40.0f};   // (facing +z: ahead of him is +z, the camera behind him at -z)
    // (a custom Distance of 5 with High's 90 blades and 15% fade start; Low, Balanced and High as they are)
    for (const auto [density, reach, fade] : {std::tuple{90u, 5.0f, 0.15f}, std::tuple{30u, 20.0f, 0.0f},
                                              std::tuple{55u, 41.0f, 0.0f}, std::tuple{90u, 50.0f, 0.15f}}) {
        preset(density, reach, fade);
        // (the game's camera about 3.8 behind him, as measured in play; farther, up to link_near)
        for (const float behind : {3.8f, 6.0f, 8.0f, 10.0f}) {
            const vec2 camera{link.x, link.y - behind};
            // (at his feet, and 1 and 2 ahead of him: erlo68's samples; then half and nine-tenths of the way to the
            // reach)
            for (const float ahead : {0.0f, 1.0f, 2.0f, reach * 0.5f, reach * 0.9f}) {
                const vec2 at{link.x, link.y + ahead};
                CHECK(blades_at(at, camera, link) == blades_from(at, link));
            }
            CHECK(blades_at(link, camera, link) >= density);
        }
    }
    // (why: measured from the camera, Distance 5 with the camera 8 behind had nothing at his feet, and Low with the
    // camera 8 behind ended 12 ahead of him)
    preset(90, 5.0f, 0.15f);
    CHECK(blades_from(link, vec2{link.x, link.y - 8.0f}) == 0);
    preset(30, 20.0f, 0.0f);
    CHECK(blades_from(vec2{link.x, link.y + 13.0f}, vec2{link.x, link.y - 8.0f}) == 0);
    CHECK(blades_at(vec2{link.x, link.y + 13.0f}, vec2{link.x, link.y - 8.0f}, link) > 0);
}

TEST_CASE("in front of a camera away from Link, the grass; round the far Link, none") {
    const vec2 link{0.0f, 0.0f};
    for (const auto [density, reach] : {std::pair{30u, 20.0f}, std::pair{55u, 41.0f}}) {   // (Low, Balanced)
        preset(density, reach, 0.0f);
        // (Hyrule Field's fly-over, about 56 from Link; the free camera at 30 and 45)
        for (const float away : {30.0f, 45.0f, 56.0f}) {
            const vec2 camera{0.0f, away};
            CHECK(blades_at(vec2{0.0f, away + 1.5f}, camera, link) >= density / 2);
            CHECK(blades_at(vec2{1.0f, away - 2.0f}, camera, link) >= density / 2);
            if (away > reach) CHECK(blades_at(link, camera, link) == 0);
        }
    }
}

TEST_CASE("with the camera between near and away, Link's feet or the ground under the camera keep about half their grass") {
    const vec2 link{100.0f, -40.0f};
    // (custom Distances of 1 and 5, Low, Balanced)
    for (const auto [density, reach, fade] : {std::tuple{55u, 1.0f, 0.0f}, std::tuple{90u, 5.0f, 0.15f},
                                              std::tuple{30u, 20.0f, 0.0f}, std::tuple{55u, 41.0f, 0.0f}}) {
        preset(density, reach, fade);
        uint least = density;
        for (int cm = 800; cm <= 2200; cm += 5) {
            const vec2 camera{link.x + 0.6f * cm / 100.0f, link.y - 0.8f * cm / 100.0f};
            least = std::min(least, std::max(blades_at(link, camera, link), blades_at(camera, camera, link)));
        }
        CHECK(least * 100 >= density * 45);
    }
}

TEST_CASE("between, the ring limit and the tile cull leave out no grass, and the two circles draw no more than one") {
    const vec2 link{3.0f, -5.0f};
    for (const auto [density, reach, fade] : {std::tuple{90u, 5.0f, 0.15f}, std::tuple{30u, 20.0f, 0.0f}}) {
        preset(density, reach, fade);
        for (const float away : {9.0f, 11.0f, 13.0f, 15.0f, 17.0f, 19.0f, 21.0f}) {
            const vec2 camera{link.x + 0.8f * away, link.y + 0.6f * away};
            const Circles both = circles_of({camera.x, 2.0f, camera.y}, {link.x, 0.0f, link.y});
            uint64_t drawn = 0, wanted = 0, one = 0;
            uint key = 0;
            for (float x = link.x - reach - 1.0f; x < link.x + away + reach; x += 0.5f)
                for (float z = link.y - reach - 1.0f; z < link.y + away + reach; z += 0.5f, ++key) {
                    use(both);
                    drawn += patch_at({x, z}, true, key).blades;
                    wanted += patch_at({x, z}, false, key).blades;
                    use({link, link, 1.0f});
                    one += patch_at({x, z}, false, key).blades;
                }
            CHECK(drawn == wanted);
            CHECK(drawn <= one + one / 50);   // (the rounding to whole blades, and the grid's step)
        }
    }
}

TEST_CASE("as the camera goes away, no place's grass jumps, nor the ring it is cut by") {
    const vec2 link{100.0f, -40.0f};
    // (Low and Balanced; the places: his feet, half way, where the camera starts and ends, beside the way between them)
    for (const auto [density, reach] : {std::pair{30u, 20.0f}, std::pair{55u, 41.0f}}) {
        preset(density, reach, 0.0f);
        for (const vec2 place : {link, vec2{100.0f, -32.5f}, vec2{100.0f, -30.0f}, vec2{100.0f, -20.0f}, vec2{106.0f, -28.0f}}) {
            Patch before{};
            uint most_blades = 0, most_rings = 0;
            for (int cm = 800; cm <= 2200; cm += 5) {
                use(circles_of({link.x, 2.0f, link.y + cm / 100.0f}, {link.x, 0.0f, link.y}));
                const Patch now = patch_at(place);
                if (cm > 800 && now.blades && before.blades) {
                    most_blades = std::max(most_blades, std::max(now.blades, before.blades) - std::min(now.blades, before.blades));
                    most_rings = std::max(most_rings, std::max(now.ring, before.ring) - std::min(now.ring, before.ring));
                }
                before = now;
            }
            CHECK(most_blades <= 1);
            CHECK(most_rings <= 1);
        }
    }
}
