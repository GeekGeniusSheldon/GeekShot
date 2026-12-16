// (longshot, MeshCountDraws) gpu/vk/mesh_area.h: the mesh fallback's records area grows to the most words a draw needed, a power of
// two from the first 64 MB, never past the shader's u32 word index, and only within the renderer's allowance. Run by
// tests/test_mesh_area.py.
#include "../gpu/vk/mesh_area.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace {
int failures = 0;
long long checks = 0;
void expect(bool ok, const std::string& what) {
    ++checks;
    if (!ok && ++failures <= 20) std::fprintf(stderr, "FAIL %s\n", what.c_str());
}
bool pow2(uint64_t v) { return v && !(v & (v - 1)); }
}   // namespace

int main() {
    using namespace mesh_area;
    expect(words_for(0) == kFirstWords && words_for(1) == kFirstWords && words_for(kFirstWords) == kFirstWords, "the first area");
    uint64_t last = 0;
    for (uint64_t need = 0; need < (1ull << 33); need = need < 1024 ? need + 1 : need + need / 7 + 13) {
        const uint64_t w = words_for(need);
        const std::string n = "need " + std::to_string(need);
        expect(w >= last, n + ": the area never shrinks as the need grows");
        expect(w <= kMostWords, n + ": within the shader's u32 word index");
        expect(need > kMostWords ? w == kMostWords : w >= need, n + ": the need fits (up to the most)");
        expect(w == kMostWords || pow2(w), n + ": a power of two of words");
        expect(w == kFirstWords || w < 2 * need, n + ": less than twice the need");
        last = w;
    }
    expect(words_for(0xFFFFFFFFull) == kMostWords, "the census's saturated need: the most");
    expect(kMostWords + 16 <= (1ull << 32), "header and area within a u32 word index");
    // the allowance: what is in use plus the area within what is allowed; an unknown allowance grows nothing
    expect(affordable(64, 0, 64) && affordable(1, 63, 64) && !affordable(2, 63, 64) && !affordable(65, 0, 64), "affordable at the edge");
    expect(!affordable(1, 0, 0), "an unknown allowance (0) grows nothing");
    expect(!affordable(1, 100, 64), "used past the allowance grows nothing (no wrap)");
    expect(!affordable(~0ull, 1, ~0ull), "no overflow at the top");
    std::printf("mesh_area: %lld checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
