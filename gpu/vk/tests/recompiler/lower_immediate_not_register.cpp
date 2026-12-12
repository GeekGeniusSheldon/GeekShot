// The Ampere -> Maxwell lowering does not take an immediate's low byte for a scratch register (LOP3.LUT R231, R231,
// 0xfffffffe was refused in two of the game's programs once the uniform bank was in use).
#include "check.h"
#include "model_lower.h"

// LDG.E R1, [UR4+0x2c]: puts the uniform register bank in use (R216 and up are then high GPRs)
static const Instruction uniform_ldg = insn(0xff017981, 0x00002c04, 0x0c1e8900, 0x000ea800);
static Shader::Ampere::LoweredProgram lower3(Instruction i) { return lower_all({uniform_ldg, i, exit_insn}); }

TEST_CASE("an immediate's low byte is not taken for a scratch register") {
    // LOP3.LUT R231, R231, 0xfffffffe, RZ, 0xc0 and R236, R236, 0xfffffffd (the two programs, from the log)
    CHECK(lower3(insn(0xe7e77812, 0xfffffffe, 0x078ec0ff, 0x000fc600)));
    CHECK(lower3(insn(0xecec7812, 0xfffffffd, 0x078ec0ff, 0x000fd600)));
    // an immediate below the scratch registers lowered before as well
    CHECK(lower3(insn(0xe7e77812, 0x00000010, 0x078ec0ff, 0x000fc600)));
}
