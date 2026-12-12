// The Ampere -> Maxwell lowering of MUFU with a uniform source keeps its abs and negate modifiers, signed zero (URZ) and a
// guarded SIN's turns conversion: the lowered prologue is run on a tiny model of the ALU ops it may emit.
#include <array>
#include <bit>
#include "check.h"
#include "model_lower.h"

using Shader::Ampere::LowerToMaxwell;

// The value MUFU op reads after the lowered sequence, UR4 = -2.0 (mapped to R220), URZ zero
static uint32_t mufu_input(uint32_t ur, bool absolute, bool negate, uint32_t op, uint32_t guard) {
    const Instruction mufu{{0x00070d08 | (guard << 12), ur | (uint32_t{absolute} << 30) | (uint32_t{negate} << 31),
                            (1U << 27) | (op << 10), 0}};
    const auto lowered = LowerToMaxwell(std::array{mufu, exit_insn});
    REQUIRE(lowered);
    REQUIRE(lowered.source_instruction_offsets.size() == 2);

    std::array<uint32_t, 256> regs{};
    regs[220] = std::bit_cast<uint32_t>(-2.0f);
    for (uint32_t i = lowered.source_instruction_offsets[0]; i < lowered.source_instruction_offsets[1]; ++i) {
        const uint64_t word = lowered.instructions[i];
        const auto dst = word & 0xff;
        const auto src = (word >> 8) & 0xff;
        const auto imm = static_cast<uint32_t>(word >> 20);
        REQUIRE(((word >> 16) & 0xf) == guard);
        if ((word & 0xfff8000000000000ULL) == 0x5080000000000000ULL) {
            REQUIRE(dst == 7);
            REQUIRE(((word >> 20) & 0xf) == op);
            uint32_t result = regs[src];
            if (word & (1ULL << 46)) result &= 0x7fffffff;
            if (word & (1ULL << 48)) result ^= 0x80000000;
            return result;
        }
        if ((word >> 52) == 0x5c9) {
            regs[dst] = regs[(word >> 20) & 0xff];  // MOV
        } else if ((word >> 56) == 0x04 && ((word >> 53) & 3) == 0) {
            regs[dst] = regs[src] & imm;  // LOP32I.AND
        } else if ((word >> 56) == 0x04 && ((word >> 53) & 3) == 2) {
            regs[dst] = regs[src] ^ imm;  // LOP32I.XOR
        } else if ((word >> 56) == 0x1e) {
            regs[dst] = std::bit_cast<uint32_t>(std::bit_cast<float>(regs[src]) * std::bit_cast<float>(imm));
        } else {
            FAIL("an instruction the model does not know: " << word);
        }
    }
    FAIL("no MUFU in the lowered instruction");
    return 0;
}

TEST_CASE("uniform MUFU preserves abs, negate, signed zero and guarded turns conversion") {
    struct Case { uint32_t ur; bool absolute; bool negate; uint32_t op; uint32_t guard; uint32_t want; };
    const Case cases[] = {
        {4, false, false, 4, 7, 0xc0000000},
        {4, false, true, 4, 7, 0x40000000},
        {4, true, false, 4, 7, 0x40000000},
        {4, true, true, 4, 7, 0xc0000000},
        {63, false, true, 4, 7, 0x80000000},
        {4, false, true, 1, 10, 0x41490fdb},  // @!P2 SIN: negate, then convert turns to radians.
    };
    for (const auto& c : cases) {
        CAPTURE(c.op); CAPTURE(c.ur); CAPTURE(c.absolute); CAPTURE(c.negate);
        CHECK(mufu_input(c.ur, c.absolute, c.negate, c.op, c.guard) == c.want);
    }
}

TEST_CASE("MUFU.RCP R251, -UR4 lowers into the scratch range and keeps its negate") {
    const Instruction high_dst{{0x00fb7d08, 0x80000004, 0x08001000, 0}};
    const auto high = LowerToMaxwell(std::array{high_dst, exit_insn});
    REQUIRE(high);
    REQUIRE(high.source_instruction_offsets.size() == 2);
    REQUIRE(high.source_instruction_offsets[1] != 0);
    const uint64_t last = high.instructions[high.source_instruction_offsets[1] - 1];
    CHECK((last & 0xfff9000000000000ULL) == 0x5081000000000000ULL);
}
