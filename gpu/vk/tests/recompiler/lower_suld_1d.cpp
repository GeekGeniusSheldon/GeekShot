// The Ampere -> Maxwell lowering takes SULD.P on a 1D surface to Maxwell SULD.P.1D (17 of the game's programs);
// 1D_BUFFER and 1D_ARRAY are still refused, and RZ as the one coordinate register.
#include "check.h"
#include "model_lower.h"

// Maxwell SULD.P Rd, [Ra], dimension, channel mask, the descriptor at its offset in the bound buffer
static uint64_t suld(uint32_t d, uint32_t a, uint32_t channels, uint32_t dimension, uint32_t offset) {
    return 0xeb00000000000000ULL | (7ULL << 16) | d | (uint64_t{a} << 8) | (uint64_t{channels} << 20) |
           (uint64_t{dimension} << 33) | (uint64_t{offset} << 36) | (1ULL << 51);
}

TEST_CASE("SULD.P on a 1D surface lowers to Maxwell SULD.P.1D") {
    {   // SULD.P.1D.R.IGN R0, [R0], the descriptor at 0x10 (16 programs, from the log)
        const auto r = lower(insn(0x00007b97, 0x00001000, 0x001e0100, 0x000f6200));
        REQUIRE(r);
        REQUIRE(r.instructions.size() >= 1);
        CHECK(r.instructions[0] == suld(0, 0, 1, 0, 0x10));
        CHECK(r.required_texture_buffer == 0);
    }
    {   // SULD.P.1D.R.IGN R0, [R1], the descriptor at 0x8 (the 17th)
        const auto r = lower(insn(0x01007b97, 0x00000800, 0x001e0100, 0x000f6200));
        REQUIRE(r);
        REQUIRE(r.instructions.size() >= 1);
        CHECK(r.instructions[0] == suld(0, 1, 1, 0, 0x8));
    }
    {   // 2D (dimension code 3) as before
        const auto r = lower(insn(0x04027b97, 0x60001000, 0x001e0f00, 0x000f6200));
        REQUIRE(r);
        REQUIRE(r.instructions.size() >= 1);
        CHECK(r.instructions[0] == suld(2, 4, 15, 3, 0x10));
    }
    {   // 1D takes one coordinate register: R254 is the last one allowed (an extended register: the program gets
        // its register-map marker first, so the load is looked for), RZ (R255) is not
        const auto r = lower(insn(0xfe007b97, 0x00001000, 0x001e0100, 0x000f6200));
        REQUIRE(r);
        CHECK(std::find(r.instructions.begin(), r.instructions.end(), suld(0, 254, 1, 0, 0x10)) != r.instructions.end());
        CHECK(!lower(insn(0xff007b97, 0x00001000, 0x001e0100, 0x000f6200)));
    }
    // 1D_BUFFER and 1D_ARRAY (codes 1 and 2) are still refused
    CHECK(!lower(insn(0x00007b97, 0x20001000, 0x001e0100, 0x000f6200)));
    CHECK(!lower(insn(0x00007b97, 0x40001000, 0x001e0100, 0x000f6200)));
}
