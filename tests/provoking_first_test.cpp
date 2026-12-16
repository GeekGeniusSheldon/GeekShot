// (longshot, ProvokingFirst) gpu/vk/provoking.h on the CPU: tests/test_provoking_first.py builds and runs it. No GPU.
#include "provoking.h"

#include <vulkan/vulkan_core.h>

#include <cstdio>
#include <cstdlib>
#include <vector>

static long checks = 0, failures = 0;
#define CHECK(c)                                                                \
    do {                                                                        \
        checks++;                                                               \
        if (!(c)) {                                                             \
            failures++;                                                         \
            if (failures <= 20) std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        }                                                                       \
    } while (0)

using namespace provoking;

static void classes() {
    const Topo want[] = {Topo::Points, Topo::Lines, Topo::LineStrip, Topo::Tris, Topo::TriStrip, Topo::TriFan, Topo::LinesAdj,
                         Topo::LineStripAdj, Topo::TrisAdj, Topo::TriStripAdj, Topo::Patches};
    for (uint32_t v = 0; v <= 10; v++) {
        CHECK(topo_of(v, false) == want[v]);
        CHECK(topo_of(v, true) == Topo::Quads);
        CHECK(adjacency(want[v]) == (v >= 6 && v <= 9));
    }
    for (int m = 0; m < 2; m++)
        for (int f = 0; f < 2; f++)
            for (int i = 0; i < 2; i++)
                for (int c = 0; c < 2; c++) {
                    const Kind k = kind_of(m, f, i, c);
                    CHECK(k == (m ? (f ? Kind::MeshFallback : Kind::Mesh) : c ? Kind::Count : i ? Kind::Indirect : Kind::Direct));
                }
    for (int t = 0; t < kTopos; t++) CHECK(topo_name((Topo)t)[0] != '?');
    for (int k = 0; k < kKinds; k++) CHECK(kind_name((Kind)k)[0] != '?');
    CHECK(raster_rank(0x8) == 2 && raster_rank(0x4) == 1 && raster_rank(0x1) == 0 && raster_rank(0x80) == 0);
    CHECK(raster_rank(0x2) == -1 && raster_rank(0x10) == -1 && raster_rank(0x20) == -1 && raster_rank(0x40) == -1);
}

static void needs() {
    for (uint32_t flat = 0; flat < 16; flat++)
        for (uint32_t stored = 0; stored < 16; stored++)
            for (int layer = 0; layer < 2; layer++) {
                const uint8_t n = need(flat << 7, stored << 7, layer);
                CHECK(((n & kFlat) != 0) == ((flat & stored) != 0));
                CHECK(((n & kLayer) != 0) == (layer != 0));
                CHECK(counted(true, n) == false);
                CHECK(counted(false, n) == (n != 0));
            }
    // generics: every single bit of the 512, and runs of components
    for (uint32_t b = 0; b < 512; b++) {
        std::bitset<512> m;
        m.set(b);
        const uint32_t want = b >= 32 && b < 160 ? 1u << ((b - 32) / 4) : 0u;
        CHECK(generics(m) == want);
    }
    uint32_t seed = 12345;
    for (int r = 0; r < 20000; r++) {
        std::bitset<512> m;
        uint32_t want = 0;
        for (uint32_t b = 0; b < 512; b++) {
            seed = seed * 1103515245u + 12345u;
            if ((seed >> 16) % 23 == 0) {
                m.set(b);
                if (b >= 32 && b < 160) want |= 1u << ((b - 32) / 4);
            }
        }
        CHECK(generics(m) == want);
    }
}

// ---- the fix: convert against Vulkan's primitive assembly, written here from the specification's formulas
struct Prim {
    uint32_t v[3];
    uint32_t last;   // its LAST-mode provoking vertex (NVN's)
};
/// Vulkan's triangles of topology t over positions [b, b + m) (one run), as positions, in Vulkan's vertex order
static void assemble(Topo t, uint32_t b, uint32_t m, std::vector<Prim>& out) {
    const auto tri = [&](uint32_t a, uint32_t c, uint32_t e, uint32_t last) { out.push_back({{b + a, b + c, b + e}, b + last}); };
    switch (t) {
    case Topo::Tris:
        for (uint32_t i = 0; 3 * i + 3 <= m; i++) tri(3 * i, 3 * i + 1, 3 * i + 2, 3 * i + 2);
        break;
    case Topo::TriStrip:
        for (uint32_t i = 0; i + 3 <= m; i++) tri(i, i + (1 + i % 2), i + (2 - i % 2), i + 2);
        break;
    case Topo::TriFan:
        for (uint32_t i = 0; i + 3 <= m; i++) tri(i + 1, i + 2, 0, i + 2);
        break;
    case Topo::TrisAdj:
        for (uint32_t i = 0; 6 * i + 6 <= m; i++) tri(6 * i, 6 * i + 2, 6 * i + 4, 6 * i + 4);
        break;
    case Topo::TriStripAdj:   // (OpenGL's table 10.1; Vulkan's odd order (2i, 2i+4, 2i+2) is the same cycle)
        for (uint32_t i = 0; 2 * i + 6 <= m; i++)
            if (i % 2 == 0) tri(2 * i, 2 * i + 2, 2 * i + 4, 2 * i + 4);
            else tri(2 * i + 2, 2 * i, 2 * i + 4, 2 * i + 4);
        break;
    default:
        break;
    }
}

static void lists() {
    const Topo all[] = {Topo::Points, Topo::Lines, Topo::LineStrip, Topo::Tris, Topo::TriStrip, Topo::TriFan, Topo::LinesAdj,
                        Topo::LineStripAdj, Topo::TrisAdj, Topo::TriStripAdj, Topo::Patches, Topo::Quads};
    for (const Topo t : all)
        CHECK(convertible(t) == (t == Topo::Tris || t == Topo::TriStrip || t == Topo::TriFan || t == Topo::TrisAdj ||
                                 t == Topo::TriStripAdj));
    // lines of every kind are counted only (a reversed line rasterizes differently on MoltenVK, PV-01): convert writes nothing
    for (const Topo t : {Topo::Points, Topo::Lines, Topo::LineStrip, Topo::LinesAdj, Topo::LineStripAdj, Topo::Patches, Topo::Quads})
        for (uint32_t n = 0; n < 40; n++)
            for (int restart = 0; restart < 2; restart++) {
                uint64_t outs = 0;
                CHECK(convert(t, n, [](uint32_t i) { return i % 5 == 4 ? 0xFFFFu : i; }, restart != 0, 0xFFFFu,
                              [&](uint32_t) { outs++; }) == 0);
                CHECK(outs == 0);
            }
    CHECK(restart_value(0) == 0xFFu && restart_value(1) == 0xFFFFu && restart_value(2) == 0xFFFFFFFFu);
    uint32_t seed = 777;
    const auto rnd = [&] { return seed = seed * 1664525u + 1013904223u; };
    long gap = 0;
    for (const Topo t : {Topo::Tris, Topo::TriStrip, Topo::TriFan, Topo::TrisAdj, Topo::TriStripAdj})
        for (int itype = 0; itype < 3; itype++)
            for (int restart = 0; restart < 2; restart++)
                for (int indexed = 0; indexed < 2; indexed++)
                    for (uint32_t n = 0; n < 60; n++)
                        for (int trial = 0; trial < (n < 12 ? 40 : 6); trial++) {
                            if (!indexed && (restart || itype)) continue;
                            const uint32_t rv = restart_value(itype);
                            std::vector<uint32_t> idx(n);
                            for (uint32_t i = 0; i < n; i++) {
                                idx[i] = indexed ? rnd() % rv : i;   // (never the restart value by chance)
                                if (indexed && restart && rnd() % 7 == 0) idx[i] = rv;    // (runs of every length, restarts in a row)
                                if (indexed && !restart && rnd() % 31 == 0) idx[i] = rv;  // (restart off: all ones is an index)
                            }
                            const auto src = [&](uint32_t i) { return idx[i]; };
                            std::vector<uint32_t> got;
                            const uint64_t w = convert(t, n, src, restart != 0, rv, [&](uint32_t v) { got.push_back(v); });
                            CHECK(w == got.size());
                            CHECK(got.size() <= list_bound(n));
                            // Vulkan's primitives: the runs between restart positions (restart on), or the whole
                            std::vector<Prim> want;
                            uint32_t start = 0;
                            for (uint32_t i = 0; restart && i < n; i++)
                                if (idx[i] == rv) assemble(t, start, i - start, want), start = i + 1;
                            assemble(t, start, n - start, want);
                            constexpr uint32_t corners = 3;
                            CHECK(got.size() == want.size() * corners);
                            if (got.size() != want.size() * corners) continue;
                            for (size_t k = 0; k < want.size(); k++) {
                                const Prim& p = want[k];
                                const uint32_t* g = &got[k * corners];
                                CHECK(g[0] == idx[p.last]);   // (the last vertex first: what Vulkan's FIRST mode then takes)
                                // the same triangle: a rotation of Vulkan's order (the winding kept)
                                bool same = false;
                                for (uint32_t r = 0; r < corners; r++) {
                                    bool eq = true;
                                    for (uint32_t c = 0; c < corners; c++) eq &= g[c] == idx[p.v[(c + r) % corners]];
                                    same |= eq;
                                }
                                CHECK(same);
                                gap += idx[p.v[0]] != idx[p.last];   // (drawn as it is, FIRST mode takes another vertex)
                            }
                        }
    CHECK(gap > 0);
}

// ---- the mesh fallback: the rotation list is convert's own list of triangles over positions, a permutation within each triangle
static void fallback() {
    for (uint32_t j = 0; j < 3000000; j++) {
        const uint32_t r = rotation(j), base = j - j % 3;
        CHECK(r >= base && r < base + 3);   // (a record of the same triangle)
        CHECK(r == base + (j % 3 == 0 ? 2 : j % 3 == 1 ? 0 : 1));
    }
    const uint32_t n = 3 * 2 * 1000;
    std::vector<uint32_t> got;
    convert(Topo::Tris, n, [](uint32_t i) { return i; }, false, 0, [&](uint32_t v) { got.push_back(v); });
    CHECK(got.size() == n);
    for (uint32_t j = 0; j < got.size(); j++) CHECK(got[j] == rotation(j));
}

int main() {
    classes();
    needs();
    lists();
    fallback();
    std::printf("%ld checks, %ld failures\n", checks, failures);
    std::printf(failures ? "FAILED\n" : "ALL PASS\n");
    return failures ? 1 : 0;
}
