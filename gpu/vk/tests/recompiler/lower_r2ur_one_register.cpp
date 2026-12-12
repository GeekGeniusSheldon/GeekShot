// The Ampere -> Maxwell lowering's R2UR reads one register (it took R236-R239 as a quad and refused R238 and R236);
// R239 itself is the lowering's scratch and still refused.
#include "check.h"
#include "model_lower.h"

TEST_CASE("R2UR reads one register") {
    CHECK(lower(insn(0xee0673c2, 0x00000000, 0x000e0000, 0x000e2200)));    // R2UR UR6, R238 (from the log)
    CHECK(lower(insn(0xec0673c2, 0x00000000, 0x000e0000, 0x000e2200)));    // R2UR UR6, R236 (4-aligned)
    CHECK(!lower(insn(0xef0673c2, 0x00000000, 0x000e0000, 0x000e2200)));   // R2UR UR6, R239: the scratch
}
