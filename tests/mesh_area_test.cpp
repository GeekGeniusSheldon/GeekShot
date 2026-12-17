// (longshot, MeshCountDraws) gpu/vk/mesh_area.h: the mesh fallback's records area grows to the most words a draw needed, a power of
// two from the first 128 MB, never past the stages' 32-bit byte offsets, and only within the renderer's allowance. Run by
// tests/test_mesh_area.py.
#include "../gpu/vk/mesh_area.h"

#include <algorithm>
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
        expect(w <= kMostWords, n + ": within the stages' 32-bit byte offsets");
        expect(need > kMostWords ? w == kMostWords : w >= need, n + ": the need fits (up to the most)");
        expect(w == kMostWords || pow2(w), n + ": a power of two of words");
        expect(w == kFirstWords || w < 2 * need, n + ": less than twice the need");
        last = w;
    }
    expect(words_for(0xFFFFFFFFull) == kMostWords, "the census's saturated need: the most");
    expect((kMostWords + 16) * 4 <= (1ull << 32), "header and area within a 32-bit byte offset (emit_spirv_mesh.cpp BufferWordAt)");
    expect(words_for(92500188) == (128ull << 20), "the turf's colour programs at its max (92.5M words a draw): 128M words");
    // the device's largest buffer: a grown area within it, header and the bytes past the area included; unknown: kMostWords
    expect(words_within(0, 16, 4096) == kMostWords, "an unknown device limit: the most");
    for (const uint64_t most : {0x7FFFFFFFull, 0x80000000ull, 0xFFFFFFFCull, 0x100000000ull, 1ull << 40}) {
        const uint64_t w = words_within(most, 16, 4096);
        const std::string n = "a device of " + std::to_string(most) + " bytes";
        expect(w >= kFirstWords && w <= kMostWords, n + ": between the first area and the most");
        expect((16 + w) * 4 + 4096 <= most || w == kFirstWords, n + ": the buffer within the device's limit");
        expect(std::min(words_for(0xFFFFFFFFull), w) * 4 + 16 * 4 + 4096 <= most || w == kFirstWords, n + ": a saturated need within it");
    }
    expect(words_within(kFirstWords * 4, 16, 4096) == kFirstWords, "a device smaller than the first area: the first area, as before");
    // the allowance: what is in use plus the area within what is allowed; an unknown allowance grows nothing
    expect(affordable(64, 0, 64) && affordable(1, 63, 64) && !affordable(2, 63, 64) && !affordable(65, 0, 64), "affordable at the edge");
    expect(!affordable(1, 0, 0), "an unknown allowance (0) grows nothing");
    expect(!affordable(1, 100, 64), "used past the allowance grows nothing (no wrap)");
    expect(!affordable(~0ull, 1, ~0ull), "no overflow at the top");
    std::printf("mesh_area: %lld checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
