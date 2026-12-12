// The Ampere -> Maxwell lowering takes LEA.HI with a constant base and no carry to the constant in R251, SHR into R250 and
// IADD; LEA.HI.X.SX32 keeps its own lowering, and a carry out, a high source or a zero shift are still refused.
#include "check.h"
#include "model_lower.h"

static constexpr uint64_t PT = 7ULL << 16;
// the constant c[bank][offset] into R251 (Maxwell MOV c[][], as every constant operand)
static uint64_t ldc(uint32_t bank, uint32_t offset) {
    return 0x4c98000000000000ULL | PT | 251 | (15ULL << 39) | (uint64_t{offset / 4} << 20) | (uint64_t{bank} << 34);
}
static uint64_t shr(uint32_t a, uint32_t amount, bool sign) {
    return 0x3828000000000000ULL | PT | 250 | (uint64_t{a} << 8) | (uint64_t{amount} << 20) | (uint64_t{sign} << 48);
}
static uint64_t iadd(uint32_t d) { return 0x5c10000000000000ULL | PT | d | (250ULL << 8) | (251ULL << 20); }

TEST_CASE("LEA.HI with a constant base and no carry lowers to SHR + IADD") {
    {   // LEA.HI R0, R13, c[0x3][0xc4], RZ, 0x1b (e9274029dc836a07, 2d279e3ea5e7499f): c + (R13 >> 5)
        const auto r = lower(insn(0x0d007a11, 0x00c03100, 0x078fd8ff, 0x000fe400));
        REQUIRE(r);
        REQUIRE(r.instructions.size() >= 3);
        CHECK(r.instructions[0] == ldc(3, 0xc4));
        CHECK(r.instructions[1] == shr(13, 5, false));
        CHECK(r.instructions[2] == iadd(0));
    }
    {   // LEA.HI R0, R4, c[0x3][0xc4], RZ, 0x1b (269f35e2fa245b12)
        const auto r = lower(insn(0x04007a11, 0x00c03100, 0x078fd8ff, 0x000fe400));
        REQUIRE(r);
        REQUIRE(r.instructions.size() >= 3);
        CHECK(r.instructions[1] == shr(4, 5, false));
        CHECK(r.instructions[2] == iadd(0));
    }
    {   // .SX32 (bit 73): an arithmetic shift; another destination (R7) and shift (8: Ra >> 24)
        const auto r = lower(insn(0x03077a11, 0x00c03100, 0x078f42ff, 0x000fe400));
        REQUIRE(r);
        REQUIRE(r.instructions.size() >= 3);
        CHECK(r.instructions[0] == ldc(3, 0xc4));
        CHECK(r.instructions[1] == shr(3, 24, true));
        CHECK(r.instructions[2] == iadd(7));
    }
    {   // LEA.HI.X.SX32 (bits 73-74) keeps its own lowering: the carry predicate is added (more than three instructions)
        const auto r = lower(insn(0x0d007a11, 0x00c03100, 0x078fdeff, 0x000fe400));
        REQUIRE(r);
        CHECK(r.instructions.size() > 4);
    }
    // a carry out (bits 81-83 not PT), a high source (Rc not RZ) and a zero shift are still refused
    CHECK(!lower(insn(0x0d007a11, 0x00c03100, 0x078dd8ff, 0x000fe400)));
    CHECK(!lower(insn(0x0d007a11, 0x00c03100, 0x078fd805, 0x000fe400)));
    CHECK(!lower(insn(0x0d007a11, 0x00c03100, 0x078f00ff, 0x000fe400)));
}
