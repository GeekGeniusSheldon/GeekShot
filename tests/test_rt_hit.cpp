// The ray tracing scene's alpha test in the rays (gpu/vk/rt_hit_math.h): the inverse of the micromap's bird curve proven by
// exhaustion over the subdivision levels 3 to 5 against centre_of (the bake shader's own forward function, ported), on points of the
// triangle, at its corners and edges; the record's layout; the arena the bits live in, against a model; the key of a set of bits.
// tests/test_rt_hit.py builds and runs this. No Vulkan, no game: every number below is made up.
#include "../gpu/vk/rt_hit_math.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <set>
#include <utility>
#include <vector>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

namespace {

struct Lcg {
    uint64_t s;
    uint32_t next() { return uint32_t((s = s * 6364136223846793005ull + 1442695040888963407ull) >> 33); }
    float unit() { return float(next() & 0xffffffu) / 16777216.0f; }
};

/// Whether (u, v) is inside the micro-triangle of `index`, by its vertices (the cell and the way it points), within eps
bool inside(float u, float v, uint32_t index, uint32_t level, float eps) {
    const rt_hit::Micro m = rt_hit::centre_of(index, level);
    const float s = 1.0f / float(1u << level);
    float ax = float(m.cx) * s, ay = float(m.cy) * s;
    float sx = s, sy = s;
    if (!m.upright) ax += s, ay += s, sx = -s, sy = -s;
    // (vertices a, a + (sx, 0), a + (0, sy): barycentric of the point against them)
    const float l1 = (u - ax) / sx, l2 = (v - ay) / sy;
    const float l0 = 1.0f - l1 - l2;
    return l0 >= -eps && l1 >= -eps && l2 >= -eps;
}

}   // namespace

int main() {
    // 1. every micro-triangle of every level: the inverse of its centre is itself, and each index is a micro-triangle of its own
    for (uint32_t level = rt_hit::kMinLevel; level <= rt_hit::kMaxLevel; level++) {
        const uint32_t count = 1u << (2 * level);
        std::set<std::pair<uint32_t, uint32_t>> upright, inverted;
        for (uint32_t i = 0; i < count; i++) {
            const rt_hit::Micro m = rt_hit::centre_of(i, level);
            CHECK("centre inside the triangle", m.u > 0.0f && m.v > 0.0f && m.u + m.v < 1.0f);
            CHECK("the centre's inverse is the index", rt_hit::micro_of(m.u, m.v, level) == i);
            CHECK("each micro-triangle once", (m.upright ? upright : inverted).insert({m.cx, m.cy}).second);
        }
        const uint32_t n = 1u << level;
        CHECK("upright count", upright.size() == size_t(n) * (n + 1) / 2);
        CHECK("inverted count", inverted.size() == size_t(n) * (n - 1) / 2);
        std::printf("level %u: %u micro-triangles inverted\n", level, count);
    }

    // 2. any point of the triangle: the micro-triangle found has it (to rounding), at all levels, on a grid and at random
    uint32_t points = 0;
    for (uint32_t level = rt_hit::kMinLevel; level <= rt_hit::kMaxLevel; level++) {
        const uint32_t count = 1u << (2 * level);
        Lcg rng{level * 7919u + 1u};
        for (uint32_t k = 0; k < 200000; k++) {
            float u = rng.unit(), v = rng.unit();
            if (u + v > 1.0f) u = 1.0f - u, v = 1.0f - v;
            const uint32_t i = rt_hit::micro_of(u, v, level);
            CHECK("index in range", i < count);
            CHECK("the micro-triangle holds the point", inside(u, v, i, level, 1e-4f));
            points++;
        }
        const uint32_t n = 1u << level;
        for (uint32_t a = 0; a <= 8 * n; a++)
            for (uint32_t b = 0; a + b <= 8 * n; b++) {
                const float u = float(a) / float(8 * n), v = float(b) / float(8 * n);
                const uint32_t i = rt_hit::micro_of(u, v, level);
                CHECK("grid index in range", i < count);
                CHECK("grid point held", inside(u, v, i, level, 1e-4f));
                points++;
            }
    }

    // 3. the corners, the edges and what is outside: always a valid index, and a point just outside is taken by the nearest micro-triangle
    for (uint32_t level = rt_hit::kMinLevel; level <= rt_hit::kMaxLevel; level++) {
        const uint32_t count = 1u << (2 * level);
        const float tiny = 1.0f / 16777216.0f;
        const float spots[][2] = {{0, 0}, {1, 0}, {0, 1}, {0.5f, 0.5f}, {0.5f, 0}, {0, 0.5f}, {1.0f - tiny, tiny}, {tiny, 1.0f - tiny},
                                  {0.7f, 0.3f + tiny}, {0.4f, 0.6f}, {0.9f, 0.2f}, {-0.1f, 0.5f}, {0.5f, -0.1f}, {0.8f, 0.8f}, {2.0f, 2.0f},
                                  {1.0f, 1.0f}, {-3.0f, -3.0f}, {NAN, 0.2f}, {0.2f, NAN}};
        for (const auto& s : spots) CHECK("a spot's index in range", rt_hit::micro_of(s[0], s[1], level) < count);
        CHECK("the v0 corner is micro-triangle 0's", rt_hit::micro_of(0.0f, 0.0f, level) == 0u);
    }

    // 4. the record: 16 bytes, four words; set_record pads with zeros (no bits)
    static_assert(sizeof(rt_hit::Rec) == 16);
    std::printf("size Rec %zu\n", sizeof(rt_hit::Rec));
    std::printf("offset offset %zu\noffset level %zu\noffset prims %zu\noffset pad %zu\n", offsetof(rt_hit::Rec, offset), offsetof(rt_hit::Rec, level),
                offsetof(rt_hit::Rec, prims), offsetof(rt_hit::Rec, pad));
    std::printf("cap %u\n", rt_hit::kCandidateCap);
    std::vector<rt_hit::Rec> table;
    rt_hit::set_record(table, 5, {10, 4, 7, 0});
    CHECK("table grew to the instance", table.size() == 6);
    CHECK("slots before it are none", table[0].level == 0 && table[4].level == 0 && table[4].prims == 0);
    CHECK("the record is there", table[5].offset == 10 && table[5].level == 4 && table[5].prims == 7);
    rt_hit::set_record(table, 2, {1, 3, 1, 0});
    CHECK("a lower one does not shrink it", table.size() == 6 && table[2].level == 3);
    CHECK("words of a level", rt_hit::words_of(3) == 2 && rt_hit::words_of(4) == 8 && rt_hit::words_of(5) == 32);
    std::printf("words %u %u %u\n", rt_hit::words_of(3), rt_hit::words_of(4), rt_hit::words_of(5));

    // 4b. the level a cut-out is baked at: a small draw a level finer while the arena has room, never when the level is forced, and the budget's weights
    CHECK("a card is baked a level finer", rt_hit::pick_level(4, 2, 0, 1000) == 5);
    CHECK("up to the fine limit", rt_hit::pick_level(4, rt_hit::kFineTris, 100, 1000) == 5);
    CHECK("past it the base level", rt_hit::pick_level(4, rt_hit::kFineTris + 1, 0, 1000) == 4);
    CHECK("a full arena the base level", rt_hit::pick_level(4, 2, 625, 1000) == 4 && rt_hit::pick_level(4, 2, 624, 1000) == 5);
    CHECK("the finest base is the finest", rt_hit::pick_level(5, 2, 0, 1000) == 5);
    CHECK("no overflow in a big arena", rt_hit::pick_level(4, 2, 0xffffffffu, 0xffffffffu) == 4);
    CHECK("weights", rt_hit::weight_of(5, 4) == 4 && rt_hit::weight_of(4, 4) == 1 && rt_hit::weight_of(3, 4) == 1 && rt_hit::weight_of(5, 3) == 16);
    // a mesh draw is churning when it was baked again on most of the last captures, and not before a window of them
    CHECK("no verdict before a window", !rt_hit::churning(15, 15) && !rt_hit::churning(0, 0));
    CHECK("most of a window is churn", rt_hit::churning(9, 16) && !rt_hit::churning(8, 16) && rt_hit::churning(16, 16) && !rt_hit::churning(1, 16));
    // the census's classes by mask (vk_rt.h's values)
    CHECK("classes", rt_hit::class_of(0x01) == 0 && rt_hit::class_of(0x02) == 1 && rt_hit::class_of(0x04) == 2 && rt_hit::class_of(0x88) == 3 &&
                         rt_hit::class_of(0x08) == 3 && rt_hit::class_of(0x10) == 4 && rt_hit::class_of(0x20) == 5 && rt_hit::class_of(0x40) == 6 &&
                         rt_hit::class_of(0x80) == 7 && rt_hit::class_of(0) == 8);
    {
        // (every mask value has one class in range)
        bool all = true;
        for (uint32_t m = 0; m < 256; m++) all = all && rt_hit::class_of(m) <= 8;
        CHECK("every mask has a class", all);
    }

    // 5. the arena: against a model (a bitmap of words), with random allocations and releases, then whole again
    {
        constexpr uint32_t total = 4096;
        rt_hit::Arena arena(total);
        CHECK("an empty arena has everything", arena.largest_free() == total && arena.used() == 0 && arena.pieces() == 1);
        CHECK("zero words is nothing", arena.alloc(0) == rt_hit::Arena::kNone);
        CHECK("too much is refused", arena.alloc(total + 1) == rt_hit::Arena::kNone);
        std::vector<std::pair<uint32_t, uint32_t>> live;
        std::vector<uint8_t> model(total, 0);
        Lcg rng{12345};
        for (uint32_t step = 0; step < 20000; step++) {
            if (live.empty() || (rng.next() & 3u) != 0u) {
                const uint32_t words = 1 + rng.next() % 200;
                const uint32_t at = arena.alloc(words);
                if (at == rt_hit::Arena::kNone) {
                    // (refused: no free run of that size in the model either)
                    uint32_t run = 0, best = 0;
                    for (uint32_t w = 0; w < total; w++) run = model[w] ? 0 : run + 1, best = std::max(best, run);
                    CHECK("refused only when no run fits", best < words);
                } else {
                    CHECK("inside the arena", at + words <= total);
                    for (uint32_t w = at; w < at + words; w++) {
                        CHECK("a fresh range is free", !model[w]);
                        model[w] = 1;
                    }
                    live.push_back({at, words});
                }
            } else {
                const size_t k = rng.next() % live.size();
                const auto r = live[k];
                live[k] = live.back(), live.pop_back();
                for (uint32_t w = r.first; w < r.first + r.second; w++) model[w] = 0;
                arena.release(r.first, r.second);
            }
            uint32_t used = 0;
            for (uint8_t b : model) used += b;
            CHECK("used words match", arena.used() == used);
        }
        for (const auto& r : live) arena.release(r.first, r.second);
        CHECK("everything released is one piece again", arena.used() == 0 && arena.pieces() == 1 && arena.largest_free() == total);
        arena.reset(0);
        CHECK("an arena of nothing", arena.alloc(1) == rt_hit::Arena::kNone);
    }

    // 6. the key of a set of bits: every part of it counts
    {
        rt_hit::CutKey a;
        a.geometry = 1, a.buffer = 2, a.offset = 3, a.stride = 4, a.format = 5, a.texture = 6, a.level = 4;
        for (int i = 0; i < 6; i++) a.m[i] = float(i + 1);
        a.threshold = 0.5f;
        const uint64_t h = a.hash();
        CHECK("the key is stable", a.hash() == h);
        std::set<uint64_t> seen{h};
        const auto other = [&](rt_hit::CutKey k) { return seen.insert(k.hash()).second; };
        rt_hit::CutKey k = a; k.geometry++; CHECK("geometry", other(k));
        k = a; k.buffer++; CHECK("buffer", other(k));
        k = a; k.offset++; CHECK("offset", other(k));
        k = a; k.stride++; CHECK("stride", other(k));
        k = a; k.format++; CHECK("format", other(k));
        k = a; k.texture++; CHECK("texture", other(k));
        k = a; k.level++; CHECK("level", other(k));
        for (int i = 0; i < 6; i++) { k = a; k.m[i] += 0.25f; CHECK("matrix", other(k)); }
        k = a; k.threshold = 0.6f; CHECK("threshold", other(k));
    }
    std::printf("points %u\n", points);
    std::printf("ok\n");
    return 0;
}
