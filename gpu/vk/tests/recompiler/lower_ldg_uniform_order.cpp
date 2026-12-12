// The Ampere -> Maxwell lowering takes LDG and STG [URn+imm] with the ordering bits 77-78 to Maxwell LDG.E / STG.E; .STRONG.GPU
// (bit 78) is fenced by MEMBAR.GL on both sides. Bit 76 in the uniform form and an odd uniform register are still refused.
#include "check.h"
#include "model_lower.h"

static const uint64_t* find_ldg(const Shader::Ampere::LoweredProgram& r) {
    for (const uint64_t& i : r.instructions) if ((i >> 51) == (0xeed0000000000000ULL >> 51)) return &i;   // LDG, not STG
    return nullptr;
}
static int membars(const Shader::Ampere::LoweredProgram& r) {
    int n = 0;
    for (const uint64_t& i : r.instructions) n += (i & 0xfff8000000000f00ULL) == 0xef98000000000100ULL;   // MEMBAR.GL
    return n;
}
static void check_ldg(uint32_t w0, uint32_t w1, uint32_t w2, uint32_t dest, uint32_t offset, uint32_t size) {
    CAPTURE(w2);
    const auto r = lower(insn(w0, w1, w2, 0x000ea800));
    REQUIRE(r);
    // bit 78 (with 77 and 79): .STRONG.GPU, fenced by MEMBAR.GL on both sides; without it, no fence
    CHECK(membars(r) == ((w2 >> 14) & 1 ? 2 : 0));
    const uint64_t* ldg = find_ldg(r);
    REQUIRE(ldg);
    CHECK((*ldg & 0xff) == dest);                          // Rd
    CHECK(((*ldg >> 20) & 0xffffff) == offset);            // the immediate offset
    CHECK(((*ldg >> 48) & 7) == size);                     // 32 or 128 bits
    CHECK(((*ldg >> 45) & 1) == 1);                        // .E: a 64-bit address
    const uint32_t address = (*ldg >> 8) & 0xff;
    CHECK(address != 255);                                 // the uniform pair, in an aligned register pair
    CHECK((address & 1) == 0);
}

TEST_CASE("LDG [URn+imm] with ordering bits 77-78 lowers to Maxwell LDG.E") {
    // LDG.E [UR4+0x2c] into R1 (32 bits) and [UR4+0x20] into R8 (128 bits), ordering bits 77 and 78 set (the log's two)
    check_ldg(0xff017981, 0x00002c04, 0x0c1ee900, 1, 0x2c, 4);
    check_ldg(0xff087981, 0x00002004, 0x0c1eed00, 8, 0x20, 6);
    // bit 77 alone and neither, as before
    check_ldg(0xff017981, 0x00002c04, 0x0c1ea900, 1, 0x2c, 4);
    check_ldg(0xff017981, 0x00002c04, 0x0c1e8900, 1, 0x2c, 4);
    // still refused: bit 76 in the uniform form, an odd uniform register
    CHECK(!lower(insn(0xff017981, 0x00002c04, 0x0c1ef900, 0x000ea800)));
    CHECK(!lower(insn(0xff017981, 0x00002c05, 0x0c1ee900, 0x000ea800)));
}

TEST_CASE("STG [URn+imm] with ordering bits lowers to Maxwell STG.E") {
    // STG.E [UR6+0x30], R7 (32 bits), bits 77-79 set (the second program's store): Maxwell STG.E, data R7
    const auto r = lower(insn(0xff000986, 0x00003007, 0x0c10e906, 0x000fee00));
    REQUIRE(r);
    const uint64_t* stg = nullptr;
    for (const uint64_t& i : r.instructions) if ((i >> 51) == (0xeed8000000000000ULL >> 51)) stg = &i;
    CHECK(membars(r) == 2);   // .STRONG.GPU: fenced
    REQUIRE(stg);
    CHECK((*stg & 0xff) == 7);
    CHECK(((*stg >> 20) & 0xffffff) == 0x30);
    CHECK(((*stg >> 48) & 7) == 4);
    CHECK(((*stg >> 45) & 1) == 1);
    CHECK((((*stg >> 8) & 0xff) & 1) == 0);
    CHECK(membars(lower(insn(0xff000986, 0x00003007, 0x0c10a906, 0x000fee00))) == 0);   // bits 77 and 79, as before
    CHECK(!lower(insn(0xff000986, 0x00003007, 0x0c10f906, 0x000fee00)));   // bit 76: still refused
}
