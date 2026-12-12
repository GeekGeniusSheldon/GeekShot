// The Ampere -> Maxwell lowering takes ISBERD.O (a task program reading back its payload, the output region) to the nx2
// stage-buffer pseudo instruction with .O; the map region with .O and ISBEWR without it are still refused.
#include "check.h"
#include "model_lower.h"

// the nx2 stage-buffer pseudo instruction: dest 0-7, Ra 8-15, offset 20-43, .32 44, .ATTR 45, .SKEW 46, .O 47, write 48
static uint64_t isbe(uint32_t reg, uint32_t a, uint32_t offset, bool is32, bool attr, bool output, bool write) {
    return 0xefc0000000000000ULL | (7ULL << 16) | reg | (uint64_t{a} << 8) | (uint64_t{offset} << 20) |
           (uint64_t{is32} << 44) | (uint64_t{attr} << 45) | (uint64_t{output} << 47) | (uint64_t{write} << 48);
}

TEST_CASE("ISBERD.O reads back the output region") {
    {   // ISBERD.32.ATTR.O R5, [RZ+0x10]: the task program's read of its payload (from the log)
        const auto r = lower(insn(0xff057923, 0x00001000, 0x0000b800, 0x000e2200));
        REQUIRE(r);
        REQUIRE(r.instructions.size() >= 1);
        CHECK(r.instructions[0] == isbe(5, 255, 0x10, true, true, true, false));
    }
    {   // without .O: the input region, as before
        const auto r = lower(insn(0xff057923, 0x00001000, 0x00003800, 0x000e2200));
        REQUIRE(r);
        REQUIRE(r.instructions.size() >= 1);
        CHECK(r.instructions[0] == isbe(5, 255, 0x10, true, true, false, false));
    }
    CHECK(!lower(insn(0xff057923, 0x00001000, 0x00008800, 0x000e2200)));   // .O but the map region: still refused
    CHECK(!lower(insn(0xff007927, 0x00001005, 0x00003800, 0x000e2200)));   // ISBEWR without .O: still refused
    CHECK(lower(insn(0xff007927, 0x00001005, 0x0000b800, 0x000e2200)));    // ISBEWR.O: as before
}
