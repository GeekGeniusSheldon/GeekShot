// Native ASTC and BC textures counted in whole blocks (vk_texture.cpp, cut): part blocks and 1x1 levels included, BC1/BC4 at
// 8 bytes a 4x4 block, the estimate before create not rounded per texel. All 14 ASTC block sizes and the 16 BC formats, decoded
// and re-encoded ASTC, other images, layers, depth, samples, sparse images and the allocator's floor, against block arithmetic.
#include "check.h"
#include "std_all.h"
#include <array>
#include <iterator>

enum VkFormat : int { VK_FORMAT_BC1_RGB_UNORM_BLOCK = 131, VK_FORMAT_BC1_RGBA_UNORM_BLOCK = 133, VK_FORMAT_BC3_UNORM_BLOCK = 137,
                      VK_FORMAT_BC7_SRGB_BLOCK = 146, VK_FORMAT_ASTC_4x4_UNORM_BLOCK = 157, VK_FORMAT_ASTC_12x12_SRGB_BLOCK = 184 };
#include "cut/astc_count_units.inc"
struct Desc { int samples; };
struct Image {
    uint32_t width, height, depth, levels, layers;
    VkFormat format;
    bool bc, sparse;
    int samples;
    uint64_t allocation, bytes = 0, pad = 0;
};
static uint64_t allocation_size(uint64_t allocation) { return allocation; }
static uint64_t total_bytes;
static uint64_t estimate(Image& x, const Desc& d, bool astc, int bw, int bh, int bpb, uint32_t skip) {
#include "cut/astc_count_estimate.inc"
    return bytes_at(skip);
}
static uint64_t count(Image& x, bool astc, int bw, int bh, int bpb, int from) {
#include "cut/astc_count_create.inc"
    return x.bytes + x.pad;
}

static const int kAstc[][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8}, {10, 5}, {10, 6}, {10, 8}, {10, 10},
                               {12, 10}, {12, 12}};   // (NVN 0x79.., as vk_formats.cpp has them)
static uint64_t units(uint32_t w, uint32_t h, uint32_t d, uint32_t bw, uint32_t bh) {
    w = std::max(1u, w), h = std::max(1u, h), d = std::max(1u, d);
    return uint64_t((w + bw - 1) / bw) * ((h + bh - 1) / bh) * d;
}

TEST_CASE("a level's units: texels, or native ASTC's whole blocks") {
    for (const auto& [w, h, d] : std::vector<std::array<uint32_t, 3>>{{1365, 1365, 1}, {2560, 1440, 1}, {32, 32, 32}, {0, 7, 0}, {1, 1, 1},
                                                                      {6144, 6144, 1}})
        for (uint32_t l = 0; l < 14; l++) CHECK(texture_level_units(w >> l, h >> l, d >> l, 1, 1) == units(w >> l, h >> l, d >> l, 1, 1));
    for (const auto& b : kAstc)
        for (const auto& [w, h] : std::vector<std::array<uint32_t, 2>>{{1365, 1365}, {13, 13}, {6144, 6144}, {1536, 3072}, {171, 171},
                                                                       {1, 1}, {0, 0}})
            CHECK(texture_level_units(w, h, 1, b[0], b[1]) == units(w, h, 1, b[0], b[1]));
    // (the UHD 770's array: 1365 x 1365, 90 layers, 11 levels, ASTC 8x8: 3410 MiB counted as texels, 53.8 MiB of blocks)
    uint64_t texels = 0, blocks = 0;
    for (uint32_t l = 0; l < 11; l++) texels += units(1365 >> l, 1365 >> l, 1, 1, 1), blocks += units(1365 >> l, 1365 >> l, 1, 8, 8);
    CHECK(texels * 90 * 16 == 3575649600ull);
    CHECK(blocks * 90 * 16 == 56365920ull);
}

TEST_CASE("the estimate before create and the count after it") {
    struct Shape { uint32_t w, h, z, levels, layers; };
    const Shape images[] = {{1365, 1365, 1, 11, 90}, {6144, 6144, 1, 13, 1}, {1536, 3072, 1, 12, 6}, {13, 13, 1, 4, 1}, {4, 4, 1, 3, 1},
                            {1, 1, 1, 1, 1}, {32, 17, 9, 6, 1}};
    int cases = 0;
    const auto run = [&](int vk, bool astc, int bw, int bh, int bpb, bool bc = false, int from = 0, int samples = 1) {
        for (const Shape& s : images)
            for (uint32_t skip = 0; skip < std::min(s.levels, 3u); skip++)
                for (const auto& [sparse, allocation] : {std::pair<bool, uint64_t>{false, 0}, {false, 1ull << 30}, {true, 1ull << 30}}) {
                    Image x{s.w, s.h, s.z, s.levels, s.layers, (VkFormat)vk, false, false, samples, allocation};
                    const uint64_t e = estimate(x, Desc{samples}, astc, bw, bh, bpb, skip);
                    Image made{std::max(1u, s.w >> skip), std::max(1u, s.h >> skip), std::max(1u, s.z >> skip), s.levels - skip,
                               s.layers, bc ? VK_FORMAT_BC3_UNORM_BLOCK : (VkFormat)vk, bc, sparse, samples, allocation};
                    const uint64_t c = count(made, astc, bw, bh, bpb, from);
                    const auto chain = [&](uint32_t uw, uint32_t uh) {
                        uint64_t n = 0;
                        for (uint32_t l = skip; l < s.levels; l++) n += units(s.w >> l, s.h >> l, s.z >> l, uw, uh);
                        return n * s.layers * samples;
                    };
                    const bool native = !astc && ((vk >= 131 && vk <= 146) || (vk >= 157 && vk <= 184));
                    const uint64_t est = native ? chain(bw, bh) * bpb : chain(1, 1) * (astc ? 4 : std::max(1, bpb / (bw * bh)));
                    const uint64_t raw = bc ? chain(4, 4) * 16 : native ? chain(bw, bh) * bpb
                                                                        : chain(1, 1) * (astc ? 4 : from ? from * 4 / 3 : bpb);
                    CAPTURE(vk);
                    CAPTURE(s.w);
                    CAPTURE(skip);
                    CAPTURE(sparse);
                    CAPTURE(bc);
                    CHECK(e == est);
                    CHECK(made.bytes == (sparse ? 0 : raw));
                    CHECK(c == (sparse ? 0 : std::max(raw, allocation)));
                    cases++;
                }
    };
    for (size_t i = 0; i < std::size(kAstc); i++) {
        for (int vk : {157 + 2 * (int)i, 158 + 2 * (int)i}) run(vk, false, kAstc[i][0], kAstc[i][1], 16);
        run(37, true, kAstc[i][0], kAstc[i][1], 16);         // (decoded ASTC: RGBA8)
        run(37, true, kAstc[i][0], kAstc[i][1], 16, true);   // (re-encoded: BC3's 4x4 blocks)
    }
    for (int vk = 131; vk <= 146; vk++) run(vk, false, 4, 4, (vk <= 134 || vk == 139 || vk == 140) ? 8 : 16);
    for (int bpb : {1, 2, 4, 8, 16})
        for (int samples : {1, 4}) run(37, false, 1, 1, bpb, false, 0, samples);
    for (int bpb : {3, 6, 12}) run(37, false, 1, 1, bpb, false, bpb);   // (widened)
    CHECK(cases > 2000);
}
