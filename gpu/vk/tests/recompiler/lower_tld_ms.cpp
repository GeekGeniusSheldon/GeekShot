// The Ampere -> Maxwell lowering takes TLD.MS 2D at level zero to Maxwell TLDS 2D.LZ.MS; the forms it cannot express
// (1D, an unaligned pair, a level, offsets, RZ as the sample, bit 77) are still refused.
#include "check.h"
#include "model_lower.h"

// Maxwell TLDS Rd, Ra, Rb (second destination, descriptor offset, .NODEP, swizzle, encoding), as the lowering makes it
static uint64_t tlds(uint32_t d, uint32_t a, uint32_t b, uint32_t d2, uint32_t offset, uint32_t swizzle, uint32_t encoding) {
    return 0xda00000000000000ULL | (7ULL << 16) | d | (uint64_t{a} << 8) | (uint64_t{b} << 20) | (uint64_t{d2} << 28) |
           (uint64_t{offset} << 36) | (1ULL << 49) | (uint64_t{swizzle} << 50) | (uint64_t{encoding} << 53);
}
static bool has(const Shader::Ampere::LoweredProgram& r, uint64_t want) {
    return std::find(r.instructions.begin(), r.instructions.end(), want) != r.instructions.end();
}

TEST_CASE("TLD.MS 2D at level zero lowers to Maxwell TLDS 2D.LZ.MS") {
    // TLD.SCR.LZ.MS 2D, RGB into Rd, Rd+1 and the second destination, the descriptor at 0x8 of buffer 2 (the log's three)
    struct Case { uint32_t w0, w1, w2; uint32_t d, a, b, d2; } cases[] = {
        {0x00087b66, 0x30800809, 0x049e4704, 8, 0, 9, 4},
        {0x040a7b66, 0x30800809, 0x049e4709, 10, 4, 9, 9},
        {0x10127b66, 0x30800813, 0x049e4716, 18, 16, 19, 22},
    };
    for (const Case& c : cases) {
        CAPTURE(c.w0);
        const auto r = lower(insn(c.w0, c.w1, c.w2, 0x001fc200));
        REQUIRE(r);
        CHECK(has(r, tlds(c.d, c.a, c.b, c.d2, 0x8, 0, 6)));
        CHECK(r.required_texture_buffer == 2);
    }
    const uint32_t w0 = 0x00087b66, w1 = 0x30800809, w2 = 0x049e4704, w3 = 0x001fc200;
    // without bit 78: the plain 2D.LZ fetch, encoding 2, as before
    CHECK(has(lower(insn(w0, w1, w2 & ~(1u << 14), w3)), tlds(8, 0, 9, 4, 0x8, 0, 2)));
    CHECK(!lower(insn(w0, w1 & ~(7u << 29), w2, w3)));                      // 1D
    CHECK(!lower(insn(0x01087b66, w1, w2, w3)));                            // x, y not an aligned pair
    CHECK(!lower(insn(w0, w1, (w2 & ~(7u << 23)) | (3u << 23), w3)));     // .LL: a level
    CHECK(!lower(insn(w0, w1, w2 | (1u << 12), w3)));                       // offsets with it
    CHECK(!lower(insn(w0, (w1 & ~0xffu) | 0xff, w2, w3)));                  // RZ as the sample
    CHECK(!lower(insn(w0, w1, w2 | (1u << 13), w3)));                       // bit 77: still refused
}
