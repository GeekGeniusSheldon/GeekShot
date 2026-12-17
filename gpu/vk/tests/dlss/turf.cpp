// #1449: the simulated turf's motion (gpu/vk/dlss_turf.h; vk_temporal.cpp turf_motion). The grass around Link is drawn
// from a pool of records that the game writes anew each frame in another order, so a blade is found again by its root
// and its corners are made twice, with this frame's direction and with the frame before's.
// Here: where a blade's corners are (shaders/dlss_turf_shape.glsl, run as C++ as it is), the push constants of the
// three stages against dlss_turf::Push, which of a frame's noted draws are taken, the switch, and the places in the
// chain and the draw recording that the pass hangs on.
#include "check.h"
#include "source_text.h"
#include "capture_push.h"
#include "dlss_turf.h"
#include "turf_glsl.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using turf_glsl::TurfCorner;
using turf_glsl::TurfFrame;
using turf_glsl::vec3;

static float dist(vec3 a, vec3 b) { return std::sqrt(turf_glsl::dot(a - b, a - b)); }
static bool all_finite(vec3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

// A blade 5 units from the turf block's origin, where its fade has not begun (100 / 25 is over the fade's 1 + 1), and
// one 20 units from it, where the fade is done (100 / 400 is under 1)
static TurfFrame frame_at(vec3 root, float away) {
    TurfFrame f;
    f.eye = root + vec3(3.0f, 2.0f, 5.0f);
    f.origin = root + vec3(away, 0.0f, 0.0f);
    f.shape = vec3(0.01f, 100.0f, 1.0f);
    f.unfaded = false;
    return f;
}
static const vec3 kRoot(120.0f, 4.0f, -60.0f), kLean(0.3f, 1.0f, 0.4f);
static const float kLen = 0.6f;

TEST_CASE("a blade's spine is three thirds of its length along its direction, bent over by its weight") {
    using namespace turf_glsl;
    const TurfFrame f = frame_at(kRoot, 5.0f);
    const vec3 n1 = turf_lean(kLean, 0.116241902f), n3 = turf_lean(kLean, 0.36024189f), n5 = turf_lean(kLean, 0.604241908f);
    const vec3 spine = kRoot + (n1 + n3 + n5) * (kLen / 3.0f);
    const TurfCorner tip = turf_blade(2u, kRoot, kLen, kLean, f);
    CHECK(all_finite(tip.at));
    CHECK(dist(tip.at, spine) == doctest::Approx(0.001f).epsilon(0.01));   // (the tip stands a millimetre off the spine)
    CHECK(dist(tip.at, kRoot) < kLen + 0.002f);
    CHECK(dist(tip.at, kRoot) > 0.9f * kLen);
    CHECK(n5.y < n3.y);   // (each step leans lower than the one before)
    CHECK(n3.y < n1.y);
    // the ribbon's tip is on the spine itself, and its root is the record's
    const TurfCorner top = turf_ribbon(5u, kRoot, kLen, kLean, f), foot = turf_ribbon(0u, kRoot, kLen, kLean, f);
    CHECK(dist(top.at, spine) < 1e-4f);
    CHECK(dist(foot.at, kRoot) == 0.0f);
}

TEST_CASE("the corners move with the direction, and with nothing else when the frame is the same") {
    using namespace turf_glsl;
    const TurfFrame f = frame_at(kRoot, 5.0f);
    const vec3 pushed = kLean + vec3(0.25f, 0.0f, 0.0f);   // (the wind, or Link's foot: the record's direction, more to +x)
    for (uint type = 0u; type < 2u; type++) {
        CAPTURE(type);
        const uint corners = type == 1u ? 6u : 3u;
        float most = 0.0f;
        for (uint c = 0u; c < corners; c++) {
            const TurfCorner a = type == 1u ? turf_ribbon(c, kRoot, kLen, kLean, f) : turf_blade(c, kRoot, kLen, kLean, f);
            const TurfCorner same = type == 1u ? turf_ribbon(c, kRoot, kLen, kLean, f) : turf_blade(c, kRoot, kLen, kLean, f);
            const TurfCorner b = type == 1u ? turf_ribbon(c, kRoot, kLen, pushed, f) : turf_blade(c, kRoot, kLen, pushed, f);
            REQUIRE(all_finite(a.at));
            REQUIRE(all_finite(b.at));
            CHECK(dist(a.at, same.at) == 0.0f);   // (a blade that did not move has no motion of its own)
            most = std::fmax(most, dist(a.at, b.at));
            CHECK(a.uv.x == b.uv.x);   // (the outline's coordinates are the corner's, not the direction's)
            CHECK(a.uv.y == b.uv.y);
        }
        CHECK(most > 0.02f);   // (the tip went some centimetres)
        const uint tip = corners - 1u;
        const TurfCorner a = type == 1u ? turf_ribbon(tip, kRoot, kLen, kLean, f) : turf_blade(tip, kRoot, kLen, kLean, f);
        const TurfCorner b = type == 1u ? turf_ribbon(tip, kRoot, kLen, pushed, f) : turf_blade(tip, kRoot, kLen, pushed, f);
        CHECK(b.at.x > a.at.x + 0.02f);   // (and to the side it was pushed to)
    }
}

TEST_CASE("the corners are the same shape anywhere: the root, the camera and the origin moved together move them as much") {
    using namespace turf_glsl;
    const vec3 step(-37.5f, 12.0f, 80.25f);
    const TurfFrame f = frame_at(kRoot, 5.0f), g = frame_at(kRoot + step, 5.0f);
    for (uint c = 0u; c < 3u; c++)
        CHECK(dist(turf_blade(c, kRoot + step, kLen, kLean, g).at, turf_blade(c, kRoot, kLen, kLean, f).at + step) < 2e-4f);
    for (uint c = 0u; c < 6u; c++)
        CHECK(dist(turf_ribbon(c, kRoot + step, kLen, kLean, g).at, turf_ribbon(c, kRoot, kLen, kLean, f).at + step) < 2e-4f);
}

TEST_CASE("the fade: a far blade's first step is gone, a far ribbon is a third shorter, the block's flag turns it off") {
    using namespace turf_glsl;
    TurfFrame close_by = frame_at(kRoot, 5.0f), far_off = frame_at(kRoot, 20.0f);
    CHECK(turf_fade(kRoot, close_by) == 0.0f);
    CHECK(turf_fade(kRoot, far_off) == 1.0f);
    const vec3 n1 = turf_lean(kLean, 0.116241902f), n3 = turf_lean(kLean, 0.36024189f), n5 = turf_lean(kLean, 0.604241908f);
    const float s = kLen / 3.0f;
    // the blade: its spine starts at the root, two thirds are left
    CHECK(dist(turf_blade(2u, kRoot, kLen, kLean, far_off).at, kRoot + (n3 + n5) * s) < 0.0015f);
    CHECK(dist(turf_blade(2u, kRoot, kLen, kLean, close_by).at, kRoot + (n1 + n3 + n5) * s) < 0.0015f);
    // the ribbon: every step shorter by 0.334
    CHECK(dist(turf_ribbon(5u, kRoot, kLen, kLean, far_off).at, kRoot + (n1 + n3 + n5) * (s * 0.666f)) < 1e-4f);
    far_off.unfaded = true;
    CHECK(turf_fade(kRoot, far_off) == 0.0f);
    CHECK(dist(turf_ribbon(5u, kRoot, kLen, kLean, far_off).at, kRoot + (n1 + n3 + n5) * s) < 1e-4f);
}

TEST_CASE("the width: 2 cm at least, more with the distance from the origin, the ribbon's pairs across its spine") {
    using namespace turf_glsl;
    TurfFrame f = frame_at(kRoot, 5.0f);
    CHECK(turf_width(kRoot, f) == doctest::Approx(0.025f));   // (5 units x 0.5 x 0.01)
    f.origin = kRoot + vec3(2.0f, 0.0f, 0.0f);
    CHECK(turf_width(kRoot, f) == 0.02f);
    f = frame_at(kRoot, 5.0f);
    f.unfaded = true;
    // (the camera along the blade's direction on the ground: nothing of the pairs' turn to the camera is left)
    const vec3 n1 = turf_lean(kLean, 0.116241902f), n3 = turf_lean(kLean, 0.36024189f);
    const vec2 h3 = turf_level(n3);
    f.eye = kRoot + vec3(h3.x * 6.0f, 1.5f, h3.y * 6.0f);
    const float s = kLen / 3.0f, w = turf_width(kRoot, f);
    const vec3 low_a = turf_ribbon(1u, kRoot, kLen, kLean, f).at, low_b = turf_ribbon(2u, kRoot, kLen, kLean, f).at;
    const vec3 high_a = turf_ribbon(3u, kRoot, kLen, kLean, f).at, high_b = turf_ribbon(4u, kRoot, kLen, kLean, f).at;
    CHECK(dist(low_a, low_b) == doctest::Approx(2.0f * w).epsilon(0.001));
    CHECK(dist(high_a, high_b) == doctest::Approx(1.4f * w).epsilon(0.001));
    CHECK(dist((low_a + low_b) * 0.5f, kRoot + n1 * s) < 1e-4f);
    CHECK(dist((high_a + high_b) * 0.5f, kRoot + (n1 + n3) * s) < 1e-4f);
}

TEST_CASE("the outline's coordinates and the ribbon's four triangles are the game's") {
    using namespace turf_glsl;
    const TurfFrame f = frame_at(kRoot, 5.0f);
    const float blade[3][2] = {{1.0f, 0.8f}, {0.0f, 0.5f}, {0.5f, 0.0f}};
    for (uint c = 0u; c < 3u; c++) {
        const TurfCorner o = turf_blade(c, kRoot, kLen, kLean, f);
        CHECK(o.uv.x == blade[c][0]);
        CHECK(o.uv.y == blade[c][1]);
    }
    const float ribbon[6][2] = {{0.5f, 1.0f}, {0.0f, 0.667f}, {1.0f, 0.667f}, {0.142f, 0.334f}, {0.858f, 0.334f}, {0.5f, 0.0f}};
    for (uint c = 0u; c < 6u; c++) {
        const TurfCorner o = turf_ribbon(c, kRoot, kLen, kLean, f);
        CHECK(o.uv.x == ribbon[c][0]);
        CHECK(o.uv.y == ribbon[c][1]);
    }
    // (root and the low pair; the low pair and the high pair, two triangles; the high pair and the tip)
    const uint want[12] = {0, 1, 2, 1, 3, 4, 1, 4, 2, 3, 5, 4};
    for (uint v = 0u; v < 12u; v++) CHECK(turf_ribbon_corner(v) == want[v]);
    CHECK(dlss_turf::kVertices[dlss_turf::kBlade] == 3u);
    CHECK(dlss_turf::kVertices[dlss_turf::kRibbon] == 12u);
}

TEST_CASE("the stages' push constants are dlss_turf::Push's, and their table is the header's") {
    using dlss_turf::Push;
    // (std430: a vec3 and a uint share 16 bytes, six times, then four words)
    CHECK(offsetof(Push, eye_now) == 0u);
    CHECK(offsetof(Push, records_at) == 12u);
    CHECK(offsetof(Push, eye_then) == 16u);
    CHECK(offsetof(Push, count_at) == 28u);
    CHECK(offsetof(Push, origin_now) == 32u);
    CHECK(offsetof(Push, capacity) == 44u);
    CHECK(offsetof(Push, origin_then) == 48u);
    CHECK(offsetof(Push, type) == 60u);
    CHECK(offsetof(Push, shape_now) == 64u);
    CHECK(offsetof(Push, flat_now) == 76u);
    CHECK(offsetof(Push, shape_then) == 80u);
    CHECK(offsetof(Push, flat_then) == 92u);
    CHECK(offsetof(Push, cut) == 96u);
    CHECK(offsetof(Push, tolerance) == 100u);
    CHECK(offsetof(Push, reach) == 104u);
    CHECK(offsetof(Push, mode) == 108u);
    CHECK(sizeof(Push) == 112u);
    const std::string shared = read_repo_file("gpu/vk/shaders/dlss_turf.glsl");
    const std::vector<std::string> want = {"vec3 eye_now",     "uint records_at", "vec3 eye_then",  "uint count_at",
                                           "vec3 origin_now",  "uint capacity",   "vec3 origin_then", "uint type",
                                           "vec3 shape_now",   "uint flat_now",   "vec3 shape_then", "uint flat_then",
                                           "float cut",        "uint tolerance",  "float reach",    "uint mode"};
    CHECK(declarations(shared, "uniform P {", "} pc;") == want);
    // every stage takes the block and the table from the one file
    for (const char* name : {"dlss_turf_keys.comp", "dlss_turf.vert", "dlss_turf.frag"}) {
        CAPTURE(name);
        const std::string text = read_repo_file(std::string("gpu/vk/shaders/") + name);
        CHECK(src_has(text, "#include \"dlss_turf.glsl\""));
        CHECK(!src_has(text, "push_constant"));
    }
    CHECK(dlss_turf::kProbes == 16u);
    CHECK(src_has(shared, "const uint kProbes = 16u;"));
    CHECK(src_has(shared, "uint turf_slots() { return 1u << ((pc.mode >> 16) & 31u); }"));
    // the record's words, the count's and the draw arguments' places, as the header has them
    const std::string keys = read_repo_file("gpu/vk/shaders/dlss_turf_keys.comp"), vert = read_repo_file("gpu/vk/shaders/dlss_turf.vert");
    CHECK(dlss_turf::kRecordBytes == 48u);
    for (const std::string* text : {&keys, &vert}) {
        CHECK(src_has(*text, "const uint r = (pc.records_at >> 2) + i * 12u;"));
        CHECK(src_has(*text, "uvec3(rec.w[r + 4u], rec.w[r + 5u], rec.w[r + 6u])"));
        CHECK(src_has(*text, "uvec3(rec.w[r + 8u], rec.w[r + 9u], rec.w[r + 10u])"));
        CHECK(src_has(*text, "min(head.w[pc.count_at], pc.capacity)"));
    }
    CHECK(dlss_turf::kCountWords == 16u);
    CHECK(src_has(keys, "const uint a = 16u + ((pc.mode >> 8) & 0xffu) * 4u;"));
    CHECK(src_has(keys, "work.w[a] = count * (pc.type == 1u ? 12u : 3u)"));
    CHECK(src_has(vert, "const uint per = pc.type == 1u ? 12u : 3u;"));
    CHECK(dlss_turf::kWorkBytes == (16u + 4u * dlss_turf::kPoolsMost) * 4u);
    // (BeanBot F5) one writer a slot: the blade whose compare-swap found it empty writes the direction; a second blade
    // with the same tag marks the slot shared and writes nothing, and neither the next frame's draw nor its count pairs
    // a shared slot. The key has the blade's kind: the pools share the table
    CHECK(src_has(shared, "const uint kTagBits = 0x7fffffffu, kShared = 0x80000000u;"));
    CHECK(src_has(shared, "tag = (turf_mix(h ^ 0x7f4a7c15u) & kTagBits) | 1u;"));
    CHECK(src_has(shared, "void turf_key(vec3 root, uint kind, out uint slot, out uint tag) {"));
    for (const std::string* text : {&keys, &vert}) {
        CHECK(src_has(*text, "turf_key(root, pc.type, slot, tag);"));
        CHECK(src_has(*text, "if ((t & kTagBits) != tag) continue;"));
        CHECK(src_has(*text, "if ((t & kShared) != 0u) break;"));
    }
    const size_t take = src_at(keys, "if (was == 0u) {"), write = src_at(keys, "now.w[s + 1u] = lean.x, now.w[s + 2u] = lean.y, now.w[s + 3u] = lean.z;");
    const size_t other = src_at(keys, "if ((was & kTagBits) != tag) continue;"), mark = src_at(keys, "atomicOr(now.w[s], kShared);");
    REQUIRE(take != std::string::npos);
    CHECK(take < write);
    CHECK(write < other);   // (the only write of a direction is in the empty slot's branch)
    CHECK(other < mark);
    CHECK(keys.find("now.w[s + 1u] =", write + 1) == std::string::npos);
}

TEST_CASE("a pool's push constants: the frame before's values, or this frame's when there is none to pair with") {
    dlss_turf::Frame now, then;
    for (int i = 0; i < 3; i++) {
        now.eye[i] = 1.0f + (float)i, now.origin[i] = 10.0f + (float)i, now.shape[i] = 0.5f + (float)i;
        then.eye[i] = 2.0f + (float)i, then.origin[i] = 20.0f + (float)i, then.shape[i] = 0.25f + (float)i;
    }
    now.unfaded = 0, then.unfaded = 1;
    dlss_turf::Switch sw;
    const dlss_turf::Push paired = dlss_turf::push(now, &then, 3, 21, sw);
    CHECK((paired.mode & dlss_turf::kPaired) != 0u);
    CHECK((paired.mode & dlss_turf::kShow) == 0u);
    CHECK(((paired.mode >> 8) & 0xffu) == 3u);
    CHECK(((paired.mode >> 16) & 31u) == 21u);   // (the table's slots: 2^21)
    CHECK(paired.eye_now[1] == 2.0f);
    CHECK(paired.eye_then[1] == 3.0f);
    CHECK(paired.origin_then[2] == 22.0f);
    CHECK(paired.shape_now[0] == 0.5f);
    CHECK(paired.shape_then[0] == 0.25f);
    CHECK(paired.flat_now == 0u);
    CHECK(paired.flat_then == 1u);
    CHECK(paired.reach == dlss_turf::kDefaultReach);   // (a Switch as unset: the default reach)
    // no frame before: its values are this frame's, and the pool is not drawn (turf_motion leaves it out)
    sw.show = true, sw.reach = 40.0f;
    const dlss_turf::Push alone = dlss_turf::push(now, nullptr, 0, 18, sw);
    CHECK((alone.mode & dlss_turf::kPaired) == 0u);
    CHECK((alone.mode & dlss_turf::kShow) != 0u);
    CHECK(alone.eye_then[1] == alone.eye_now[1]);
    CHECK(alone.origin_then[2] == alone.origin_now[2]);
    CHECK(alone.flat_then == alone.flat_now);
    CHECK(alone.reach == 40.0f);
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(chain, "if (!(pushes[n].mode & dlss_turf::kPaired)) continue;"));
}

TEST_CASE("one draw a pool is taken: the one into the scene's depth, else the first; four pools at most") {
    using dlss_turf::pick;
    CHECK(pick({}, {}).empty());
    // the game draws each pool three times a frame (the depth pre-pass, a pass of points, the lit pass)
    CHECK(pick({7, 9, 7, 9}, {true, true, false, false}) == std::vector<size_t>{0, 1});
    // the pre-pass into another target, the lit pass into the scene's: the lit pass's draw
    CHECK(pick({7, 9, 7, 9}, {false, false, true, true}) == std::vector<size_t>{2, 3});
    CHECK(pick({7, 7, 7}, {false, true, true}) == std::vector<size_t>{1});
    // none into the scene's depth: the first of each (the gate is the scene's depth all the same)
    CHECK(pick({7, 9, 7}, {false, false, false}) == std::vector<size_t>{0, 1});
    // a fifth pool is left out, a later draw of a taken one is not
    CHECK(pick({1, 2, 3, 4, 5, 2}, {false, false, false, false, true, true}) == std::vector<size_t>{0, 5, 2, 3});
    CHECK(dlss_turf::kPoolsMost == 4u);
}

TEST_CASE("the tables are twice the pools' room or more: half full at most, so a blade finds a slot in 16 tries") {
    using dlss_turf::slots_for;
    CHECK(slots_for(0) == 18u);
    CHECK(slots_for(2 * 138240ull) == 20u);    // (the game's own cap, two pools: 16 MB a table)
    CHECK(slots_for(2 * 524288ull) == 21u);    // (the largest setting, two pools: 32 MB a table)
    CHECK((1ull << slots_for(2 * 524288ull)) >= 2 * 2 * 524288ull);
    CHECK(slots_for(1ull << 40) == 22u);       // (never over 64 MB a table)
    CHECK(dlss_turf::table_bytes(20) == 16ull << 20);
    // (seen at Hyrule Field with a million slots for 830,000 blades: 15 % of them found no room)
    CHECK((1ull << slots_for(830000)) >= 2 * 830000ull);
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(chain, "if (!turf_tables_fit(s, dlss_turf::slots_for(room))) return 0;"));
    // tables made anew hold nothing of the frame before
    CHECK(src_has(chain, "s.turf_slots = want, s.turf_then_frame = 0;"));
}

TEST_CASE("the frame before's table is paired with only when it is that frame's") {
    using dlss_turf::paired;
    CHECK(paired(true, 100, 100));
    CHECK(!paired(false, 100, 100));   // (the engine has no history)
    CHECK(!paired(true, 99, 100));     // (the table is of an older frame: the pass did not run in the last one)
    CHECK(!paired(true, 0, 0));        // (no frame yet)
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(chain, "const bool pair = dlss_turf::paired(history, s.turf_then_frame, last);"));
    // a second evaluation in one frame leaves the table as it is, and draws noted in an older frame are not this one's
    CHECK(src_has(chain, "if (s.turf_then_frame == frame) return 0;"));
    CHECK(src_has(chain, "if (s.turf_frame != frame) s.turf.clear();"));
}

TEST_CASE("a pool goes by the frame before's pool of its kind and its order, and two of a kind are counted") {
    // (HumanBean's review: a frame before kept by kind alone gave a second pool of a kind the first one's turf block, so
    // its blades a false motion. The pools' addresses change every frame, so they are paired by their order among their
    // kind's pools, which is the old pairing when a frame has one of each kind)
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(chain, "std::array<std::array<TurfDraw, dlss_turf::kPoolsMost>, 2> turf_then{};"));
    CHECK(src_has(chain, "const uint32_t kind = t.type & 1, order = of_kind[kind]++;"));
    CHECK(src_has(chain, "const TurfDraw& was = s.turf_then[kind][order];"));
    CHECK(src_has(chain, "kept[kind][order] = t;"));
    // (kept whole, as an assignment of arrays: a copy by one pointer across the two rows was undefined behaviour,
    // BeanBot F17 on #4044)
    CHECK(src_has(chain, "std::array<std::array<TurfDraw, dlss_turf::kPoolsMost>, 2> kept{};"));
    CHECK(src_has(chain, "s.turf_then = kept;"));
    CHECK(!src_has(chain, "&kept[0][0]"));
    CHECK(src_count(chain, "s.turf_then[") == 1);   // (the read by kind and order: no other place)
    CHECK(!src_has(chain, "s.turf_then[t.type"));    // (nothing reads it by kind alone)
    CHECK(src_has(chain, "if (of_kind[0] > 1 || of_kind[1] > 1) s.turf_two_of_a_kind++;"));
    CHECK(src_has(chain, "%llu frames with two pools of one kind (each "));
    CHECK(src_has(chain, "s.turf_read = s.turf_two_of_a_kind = 0;"));
    // (the order always fits: the pools taken are kPoolsMost at most)
    CHECK(dlss_turf::pick(std::vector<uint64_t>{1, 2, 3, 4, 5, 6}, std::vector<bool>(6, true)).size() <= dlss_turf::kPoolsMost);
}

TEST_CASE("RX_VK_DLSS_TURF: on within the default reach when unset, 0 off, a number over 1 the reach, all, show") {
    using dlss_turf::parse_switch;
    using dlss_turf::kDefaultReach;
    // (20 units: as sharp as every blade at PM's place in Hyrule Field, for about a tenth of the blades drawn)
    CHECK(kDefaultReach == 20.0f);
    CHECK(parse_switch(nullptr).on);
    CHECK(parse_switch(nullptr).reach == kDefaultReach);
    CHECK(!parse_switch(nullptr).show);
    CHECK(parse_switch("").on);
    CHECK(parse_switch("").reach == kDefaultReach);
    CHECK(parse_switch("1").on);
    CHECK(parse_switch("1").reach == kDefaultReach);
    CHECK(!parse_switch("0").on);
    CHECK(!parse_switch("0.0").on);
    CHECK(parse_switch("40").on);
    CHECK(parse_switch("40").reach == 40.0f);
    CHECK(parse_switch("2.5").reach == 2.5f);
    CHECK(parse_switch("all").on);   // (every blade: no limit)
    CHECK(parse_switch("all").reach == 0.0f);
    CHECK(!parse_switch("all").show);
    CHECK(parse_switch("alls").reach == kDefaultReach);   // (not a value: as unset)
    CHECK(parse_switch("show").on);
    CHECK(parse_switch("show").show);
    CHECK(parse_switch("show").reach == kDefaultReach);   // (it shows what the pass draws)
    CHECK(parse_switch("shown").on);   // (not a value: as unset)
    CHECK(!parse_switch("shown").show);
    CHECK(parse_switch("-3").on);
    CHECK(parse_switch("-3").reach == kDefaultReach);
    static_assert(!parse_switch("0").on && parse_switch("12").reach == 12.0f && parse_switch("all").reach == 0.0f);
    // (a pool's push constants carry the reach the shaders compare with)
    const dlss_turf::Frame f;
    CHECK(dlss_turf::push(f, nullptr, 0, 18, parse_switch(nullptr)).reach == kDefaultReach);
    CHECK(dlss_turf::push(f, nullptr, 0, 18, parse_switch("all")).reach == 0.0f);
}

TEST_CASE("the turf's programs are the two kinds' pre-pass, and the chain and the draw recording take them") {
    using namespace dlss_turf;
    // (the game's own keys: the Grass renderer Original, the menu's default)
    REQUIRE(program(0xa6a688bae3c9b80cull));
    CHECK(program(0xa6a688bae3c9b80cull)->type == kBlade);
    CHECK(program(0xa6a688bae3c9b80cull)->cut);
    REQUIRE(program(0x6afe3fda3f4b1752ull));
    CHECK(program(0x6afe3fda3f4b1752ull)->type == kRibbon);
    CHECK(program(0x6afe3fda3f4b1752ull)->cut);
    // (the Longshot renderer's: the same programs keyed again, as vk_shader.cpp keys them)
    static_assert(actor_key(0xa6a688bae3c9b80cull) == 0x33e658058d297eadull);
    static_assert(actor_key(0x6afe3fda3f4b1752ull) == 0x716677ac6f207c53ull);
    CHECK(src_has(read_repo_file("gpu/vk/vk_shader.cpp"),
                  "return actor_turf ? hash_bytes(\"sim-turf-actor\", 14, stock_key) : stock_key;"));
    CHECK(src_has(read_repo_file("gpu/vk/vk_shader.cpp"),
                  "uint64_t hash_bytes(const void* p, size_t n, uint64_t h = 0xcbf29ce484222325ull) {"));
    REQUIRE(program(0x33e658058d297eadull));
    CHECK(program(0x33e658058d297eadull)->type == kBlade);
    CHECK(program(0x33e658058d297eadull)->cut);
    REQUIRE(program(0x716677ac6f207c53ull));
    CHECK(program(0x716677ac6f207c53ull)->type == kRibbon);
    CHECK(program(0x716677ac6f207c53ull)->cut);
    // (the lit passes draw the same blades on the pre-pass's depth: not noted)
    CHECK(program(0xd2836c686e8b1c3cull) == nullptr);
    CHECK(program(0x3b072f1a3452b908ull) == nullptr);
    CHECK(program(0xe56b2a466be24f0full) == nullptr);   // (Link's hair: the motion capture's)
    CHECK(kPoolAt == 476u * 4u);
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp"), chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    // the draw is noted in both mesh modes: before the fallback's branch returns
    const size_t note = src_at(draw, "if (const dlss_turf::Known* turf = dlss_turf::program(p.key)) [[unlikely]] turf_motion_note(*turf, p, s, at);");
    REQUIRE(note != std::string::npos);
    CHECK(note < src_at(draw, "if (p.fallback) {   // (longshot: the generated vertex stage reads the records; one vertex a corner)"));
    CHECK(src_has(draw, "if (!at.depth || !temporal_scene_size(at.width, at.height) || !temporal_turf_on()) return;"));
    // the records are the Longshot renderer's only when the draw's pool descriptor is, the mark the binding goes by: a
    // switch to Original leaves that pool in place with its last records, and the game's draw reads its own
    const std::string note_fn = src_block(draw, "static void turf_motion_note(");
    CHECK(src_has(note_fn, "reader = &st, renderer_pool = Shader::IsSimTurfStorage(d);"));
    CHECK(src_at(note_fn, "if (renderer_pool) {") < src_at(note_fn, "for (const SimTurfPrivate& g : sim_turf_private[1])"));
    CHECK(src_count(note_fn, "sim_turf_private[") == 1);
    CHECK(src_has(draw, "if (Shader::IsSimTurfStorage(d)) {   // adaptive simulated-turf records (sim_turf_private_binding)"));
    // both of the chain's paths draw it after the captures, into the same motion image
    CHECK(src_has(chain, "const int turfed = turf_motion(cmd, cam, previous, rw, rh, dview, motion, fg_last);"));
    CHECK(src_has(chain, "const int turfed = turf_motion(cmd, cam, previous, rw, rh, dview, motion, seen);"));
    CHECK(src_at(chain, "const int captured = capture_motion(cmd, cam, rw, rh, dview, motion, seen);") <
          src_at(chain, "const int turfed = turf_motion(cmd, cam, previous, rw, rh, dview, motion, seen);"));
    CHECK(src_has(chain, "if (show_motion && (actors || captured || turfed || meshed)) {"));
}
