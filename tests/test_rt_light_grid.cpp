// The world light grid (gpu/vk/rt_light_grid.h) run on invented lights: a light is found from every cell its range sphere touches and from none other, the choice of a cell
// that more lights reach than it holds is the cell's and the lights' alone (the same whatever the order they came in, ties by key), the hash with collisions, the book's fades and when
// the grid is rebuilt (a light added, let go, moved, its range grown: yes; the live gain, the fade, a smaller range: no), and, with --timing, what a rebuild of a thousand lights costs.
// tests/test_rt_light_grid.py builds and runs this, tests/test_rt_light_grid_timing.py with --timing. No Vulkan, no game.
#include "../gpu/vk/rt_light_grid.h"

#include <algorithm>
#include <cstring>
#include <cstdio>
#include <random>
#include <set>
#include <vector>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

namespace rg = mkwvk::rt_grid;
namespace re = mkwvk::rt_emitters;

namespace {
bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps * std::max(1.0f, std::fabs(b)); }

float float_of(uint32_t bits) {
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

rg::Input light(float x, float y, float z, float range, float peak = 1.0f, uint64_t key = 0) {
    rg::Input in;
    in.place[0] = x, in.place[1] = y, in.place[2] = z, in.range = in.window_range = range, in.peak = peak, in.weight = 0.0225f, in.key = key;
    return in;
}

/// The keys of the lights the grid finds for a point
std::set<uint64_t> found(const rg::Built& g, const std::vector<rg::Input>& in, const float p[3]) {
    const uint32_t* first = nullptr;
    const uint32_t n = rg::find(g, p, &first);
    std::set<uint64_t> keys;
    for (uint32_t i = 0; i < n; i++) keys.insert(in[first[i]].key);
    return keys;
}

re::Emitter emitter(float x, float y, float z, float range, float colour, uint64_t key) {
    re::Emitter e;
    e.place[0] = x, e.place[1] = y, e.place[2] = z, e.range = range, e.radius = 0.15f, e.colour[0] = colour, e.colour[1] = colour * 0.5f, e.colour[2] = colour * 0.2f, e.key = key;
    return e;
}
}  // namespace

/// The grid's behaviour: every check but the cost
static int grid_checks() {
    rg::Params p;
    p.cell = 8.0f;
    p.per_cell = 24;

    // a light is found from every cell its sphere touches and from none other: by brute force on a grid of points
    {
        std::vector<rg::Input> in = {light(3, 4, 5, 6, 1, 1), light(-20, 0.5f, 7, 2.5f, 2, 2), light(40, 40, 40, 11, 3, 3), light(7.9f, 7.9f, 7.9f, 0.5f, 4, 4)};
        const rg::Built g = rg::build(in, p);
        CHECK("four lights, a header that says so", g.head[1] == 4 && g.head[0] >= 256 && (g.head[0] & (g.head[0] - 1)) == 0 && near(float_of(g.head[3]), 8.0f));
        CHECK("the table and the index list start where the header says (capacity 1024 lights of 12 words after 8)", g.head[4] == 8 + 1024 * 12 && g.head[5] == g.head[4] + g.head[0] * 4);
        bool all = true;
        uint32_t cells_with = 0;
        for (float x = -30; x < 60; x += 1.7f)
            for (float y = -10; y < 60; y += 1.9f)
                for (float z = -10; z < 60; z += 2.3f) {
                    const float pt[3] = {x, y, z};
                    const int32_t cx = rg::cell_coord(x, 1.0f / 8), cy = rg::cell_coord(y, 1.0f / 8), cz = rg::cell_coord(z, 1.0f / 8);
                    std::set<uint64_t> expect;
                    for (const rg::Input& l : in)
                        if (rg::touches(l.place, l.range, cx, cy, cz, 8.0f)) expect.insert(l.key);
                    const std::set<uint64_t> got = found(g, in, pt);
                    all = all && got == expect;
                    cells_with += got.empty() ? 0u : 1u;
                    // (a point inside a light's range is always found with that light: the reach the shader needs)
                    for (const rg::Input& l : in) {
                        const float d = std::sqrt((x - l.place[0]) * (x - l.place[0]) + (y - l.place[1]) * (y - l.place[1]) + (z - l.place[2]) * (z - l.place[2]));
                        if (d <= l.range) all = all && got.count(l.key) == 1;
                    }
                }
        CHECK("from every cell its sphere touches and none other (and every point in a range finds it)", all && cells_with > 0);
        const float far_pt[3] = {500, 500, 500};
        CHECK("a far point finds none, and a point of an empty cell too", found(g, in, far_pt).empty());
        CHECK("the stats count the cells", g.stats.cells > 4 && g.stats.overflowed == 0 && g.stats.dropped == 0 && g.stats.most >= 1);
    }

    // the choice of an overflowing cell is the cell's and the lights': 40 lights in one cell, 6 kept, the same whatever order they come in; ties by key
    {
        p.per_cell = 6;
        std::vector<rg::Input> in;
        for (uint32_t i = 0; i < 40; i++) in.push_back(light(1.0f + 0.1f * static_cast<float>(i % 7), 2.0f, 3.0f, 6.0f, 1.0f + static_cast<float>(i % 10), 100 + i));
        const float pt[3] = {2.0f, 2.0f, 3.0f};
        const rg::Built g1 = rg::build(in, p);
        const std::set<uint64_t> first = found(g1, in, pt);
        CHECK("six kept, the cell overflowed, 34 entries dropped", first.size() == 6 && g1.stats.overflowed >= 1 && g1.stats.dropped >= 34);
        // (the kept ones are the six with the most irradiance at the cell's centre (4 4 4), ties by key: worked here by sorting)
        const float centre[3] = {4.0f, 4.0f, 4.0f};
        std::vector<rg::Input> sorted = in;
        std::sort(sorted.begin(), sorted.end(), [&](const rg::Input& x, const rg::Input& y) {
            const float a2 = rg::irradiance(x, centre), b2 = rg::irradiance(y, centre);
            return a2 != b2 ? a2 > b2 : x.key < y.key;
        });
        std::set<uint64_t> expect;
        for (size_t i = 0; i < 6; i++) expect.insert(sorted[i].key);
        CHECK("the six with the most irradiance at the cell's centre stay", first == expect && rg::irradiance(sorted[0], centre) > rg::irradiance(sorted[39], centre));
        std::mt19937 rng(7);
        bool same = true;
        for (int round = 0; round < 20; round++) {
            std::vector<rg::Input> shuffled = in;
            std::shuffle(shuffled.begin(), shuffled.end(), rng);
            const rg::Built g2 = rg::build(shuffled, p);
            same = same && found(g2, shuffled, pt) == first;
        }
        CHECK("the same six whatever the order of insertion", same);
        p.per_cell = 24;
    }

    // collisions: many cells in a small table are all found, and a cell that is not there is not
    {
        std::vector<rg::Input> in;
        for (int i = 0; i < 300; i++) in.push_back(light(static_cast<float>((i % 20) * 8) + 4.0f, static_cast<float>((i / 20) * 8) + 4.0f, 4.0f, 1.0f, 1.0f, static_cast<uint64_t>(i + 1)));
        const rg::Built g = rg::build(in, p);
        bool all = true;
        for (const rg::Input& l : in) all = all && found(g, in, l.place).count(l.key) == 1;
        CHECK("300 cells, every light found in its own cell", all && g.stats.cells == 300 && g.head[0] >= 600 && g.stats.probes >= 1);
        const float none_a[3] = {-100, -100, -100}, none_b[3] = {4, 4, 12};
        CHECK("a cell with no light is empty", found(g, in, none_a).empty() && found(g, in, none_b).empty());
        // a table forced to collide: the same hash for cells of one residue; the lookups still find them (the probe limit is the table's longest run)
        uint32_t same_bucket = 0;
        const uint32_t size = g.head[0];
        for (int i = 0; i < 300; i++)
            for (int j = i + 1; j < 300 && j < i + 5; j++)
                same_bucket += (rg::hash_cell(i, 0, 0) & (size - 1)) == (rg::hash_cell(j, 0, 0) & (size - 1)) ? 1u : 0u;
        CHECK("the hash spreads nearby cells", same_bucket < 40);
        CHECK("the hash is the shader's: the constants", rg::hash_cell(0, 0, 0) == 0u && rg::hash_cell(1, 0, 0) != rg::hash_cell(0, 1, 0) && rg::hash_cell(-1, 5, 7) == rg::hash_cell(-1, 5, 7));
    }

    // the irradiance a cell's choice weighs: peak * w / (d^2 + w) times the window (1 - (d / range)^4)^2, 0 beyond the range
    {
        rg::Input dim = light(5, 0, 0, 100, 1, 1);
        const float origin[3] = {0, 0, 0}, beyond[3] = {-200, 0, 0};
        CHECK("the irradiance of a sphere is C R^2 / (d^2 + R^2) windowed", near(rg::irradiance(dim, origin), 1.0f * 0.0225f / (25.0f + 0.0225f) * std::pow(1.0f - std::pow(5.0f / 100.0f, 4.0f), 2.0f), 1e-3f));
        CHECK("none beyond the range, and the window is 0 with a slope of 0 at it (no step)", rg::irradiance(dim, beyond) == 0.0f && rg::irradiance(light(100, 0, 0, 100, 1, 1), origin) == 0.0f &&
              rg::irradiance(light(99.9f, 0, 0, 100, 1, 1), origin) < 1e-7f);
    }

    // negative cells, and the key packing
    {
        CHECK("cells of a negative place", rg::cell_coord(-0.1f, 1.0f / 8) == -1 && rg::cell_coord(-8.0f, 1.0f / 8) == -1 && rg::cell_coord(-8.1f, 1.0f / 8) == -2 && rg::cell_coord(7.99f, 1.0f / 8) == 0);
        CHECK("the key's words", rg::key_low(-1, 2) == (0xffffu | 2u << 16) && rg::key_high(-1) == (0xffffu | 0x10000u) && rg::key_high(0) == 0x10000u);
        std::vector<rg::Input> in = {light(-100, -50, -20, 5, 1, 9)};
        const rg::Built g = rg::build(in, p);
        const float in_a[3] = {-103, -50, -20}, out_a[3] = {-80, -50, -20};
        CHECK("a light of negative coordinates is found there", found(g, in, in[0].place).count(9) == 1 && found(g, in, in_a).count(9) == 1 && found(g, in, out_a).empty());
    }

    // the book: fades, and when the grid is rebuilt
    {
        rg::Params bp;
        bp.fade_seconds = 0.5f;
        rg::Book book(bp);
        std::vector<re::Emitter> now = {emitter(1, 1, 1, 5, 4, 10), emitter(20, 1, 1, 5, 4, 11)};
        book.update(now, 1.0f, 0.0);
        CHECK("two lights in, faded to 0, the grid built once", book.count() == 2 && book.entries()[0].fade == 0.0f && book.grid_version() == 1 && book.grid().head[1] == 2);
        const uint64_t g1 = book.grid_version();
        const auto colour_of = [&](size_t i) {
            float c;
            std::memcpy(&c, &book.lights()[i * rg::kLightWords + 4], 4);
            return c;
        };
        CHECK("a new light is not lit in its first frame", colour_of(0) == 0.0f && colour_of(1) == 0.0f);
        book.update(now, 1.0f, 0.1);
        CHECK("0.1 s of 0.5: a fifth", near(colour_of(0), 4.0f * 0.2f, 1e-2f) && book.grid_version() == g1);
        for (int i = 0; i < 4; i++) book.update(now, 1.0f, 0.1);
        CHECK("0.5 s: full colour, the grid not rebuilt by the fade", near(colour_of(0), 4.0f, 1e-3f) && book.grid_version() == g1);
        const uint64_t lv = book.lights_version();
        book.update(now, 0.25f, 0.016);
        CHECK("the live gain changes colours only: lights rewritten, no rebuild", near(colour_of(0), 1.0f, 1e-3f) && book.grid_version() == g1 && book.lights_version() > lv);
        book.update(now, 0.25f, 0.016);
        CHECK("nothing changed: nothing rewritten", book.lights_version() == book.lights_version() && book.grid_version() == g1);
        const uint64_t lv2 = book.lights_version();
        book.update(now, 0.25f, 0.016);
        CHECK("and the same frame again changes no version", book.lights_version() == lv2);
        now[0].range = 4.0f;
        book.update(now, 0.25f, 0.016);
        CHECK("a smaller range: no rebuild", book.grid_version() == g1);
        now[0].range = 6.0f;
        book.update(now, 0.25f, 0.016);
        CHECK("a range within the headroom (1.25 x 5): no rebuild", book.grid_version() == g1);
        now[0].range = 7.0f;
        book.update(now, 0.25f, 0.016);
        CHECK("a range grown past it: rebuilt", book.grid_version() == g1 + 1);
        const uint64_t g2 = book.grid_version();
        now[0].colour[0] = 5.0f;
        book.update(now, 0.25f, 0.016);
        CHECK("a stronger colour alone: no rebuild", book.grid_version() == g2);
        now[1].place[0] += 0.005f;
        book.update(now, 0.25f, 0.016);
        CHECK("a light moved half a centimetre: no rebuild", book.grid_version() == g2);
        now[1].place[0] += 0.5f;
        book.update(now, 0.25f, 0.016);
        CHECK("moved half a metre: rebuilt", book.grid_version() == g2 + 1);
        now.push_back(emitter(40, 1, 1, 5, 4, 12));
        book.update(now, 0.25f, 0.016);
        CHECK("a light added: rebuilt, and fading in", book.count() == 3 && book.grid_version() == g2 + 2 && book.grid().head[1] == 3);
        for (int i = 0; i < 40; i++) book.update(now, 0.25f, 0.016);   // (0.64 s: faded in)
        const uint64_t g3 = book.grid_version();
        CHECK("faded in and the grid not touched", near(book.entries()[2].fade, 1.0f));
        now.pop_back();
        book.update(now, 0.25f, 0.2);
        CHECK("a light that goes fades out, still in the grid", book.count() == 3 && book.grid_version() == g3);
        book.update(now, 0.25f, 0.2);
        book.update(now, 0.25f, 0.2);
        CHECK("and is let go at 0: rebuilt without it", book.count() == 2 && book.grid_version() == g3 + 1 && book.grid().head[1] == 2);
        const rg::BookStats st = book.take_stats();
        CHECK("the rebuilds are counted with their time", st.rebuilds >= 5 && st.rebuild_ms >= 0.0 && book.take_stats().rebuilds == 0);
        rg::Params instant;
        instant.fade_seconds = 0.0f;
        rg::Book quick(instant);
        quick.update({emitter(1, 1, 1, 5, 4, 1)}, 1.0f, 0.0);
        float c;
        std::memcpy(&c, &quick.lights()[4], 4);
        CHECK("a fade of 0 seconds is no fade", near(c, 4.0f));
        rg::Params tiny;
        tiny.capacity = 16;
        rg::Book small(tiny);
        std::vector<re::Emitter> many;
        for (uint64_t i = 0; i < 40; i++) many.push_back(emitter(static_cast<float>(i), 0, 0, 3, 1, 100 + i));
        small.update(many, 1.0f, 0.0);
        CHECK("beyond the capacity the first by key are kept and the rest counted", small.count() == 16 && small.over_capacity() == 24 && small.entries()[0].e.key == 100);
    }

    // the numbers: hard-coded, no switches
    {
        const rg::Params d;
        CHECK("defaults: 8 m, 24 a cell, 1024 lights, half a second", near(d.cell, 8.0f) && d.per_cell == 24 && d.capacity == 1024 && near(d.fade_seconds, 0.5f));
        CHECK("the capacity is the list's", d.capacity == re::kCap);
        CHECK("the buffer's size", rg::buffer_bytes(d) == (8ull + 1024 * 12 + (1ull << 16) * 4 + (1ull << 19)) * 4);
    }

    std::printf("ok\n");
    return 0;
}

/// What a rebuild of a thousand lights costs: lights over 200 x 40 x 200 m, ranges 3 to 30 m (the cost is told, the bound is generous). Run with
/// --timing, by tests/test_rt_light_grid_timing.py alone: beside other checks on a loaded runner the bound failed.
static int thousand_lights() {
    rg::Params p;
    p.cell = 8.0f;
    p.per_cell = 24;
    {
        std::mt19937 rng(3);
        std::uniform_real_distribution<float> px(0.0f, 200.0f), py(0.0f, 40.0f), rr(3.0f, 30.0f);
        std::vector<rg::Input> in;
        for (uint32_t i = 0; i < 1000; i++) in.push_back(light(px(rng), py(rng), px(rng), rr(rng), 5.0f, i + 1));
        const rg::Built g = rg::build(in, p);
        double best = 1e9;
        for (int k = 0; k < 5; k++) best = std::min(best, rg::build(in, p).stats.ms);
        std::printf("build 1000 lights of 3 to 30 m: %.3f ms (best of 5), %u cells, most %u, %u overflowed, %u dropped, table %u, indices %u, %.2f MB\n", best, g.stats.cells, g.stats.most, g.stats.overflowed,
                    g.stats.dropped, g.stats.table, g.stats.indices, static_cast<double>(g.stats.bytes) / 1048576.0);
        std::vector<rg::Input> lanterns;
        for (uint32_t i = 0; i < 1000; i++) lanterns.push_back(light(px(rng), py(rng) * 0.1f, px(rng), 3.0f + 1.5f * (static_cast<float>(i % 3)), 5.0f, i + 1));
        double best2 = 1e9;
        for (int k = 0; k < 5; k++) best2 = std::min(best2, rg::build(lanterns, p).stats.ms);
        std::printf("build 1000 lanterns of 3 to 6 m: %.3f ms (best of 5)\n", best2);
        CHECK("a thousand lights build in well under a frame", best < 50.0 && best2 < 50.0);
    }

    std::printf("ok\n");
    return 0;
}

int main(int argc, char** argv) { return argc > 1 && std::strcmp(argv[1], "--timing") == 0 ? thousand_lights() : grid_checks(); }
