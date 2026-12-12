// The Ampere -> Maxwell lowering takes DEPBAR's scoreboard-list form (a wait: nothing in the IR) and CS2R SRZ into a high
// register pair (through the extended registers, REGMAP_nx2): both stopped the game's mesh programs from lowering.
#include "check.h"
#include "model_lower.h"

TEST_CASE("DEPBAR's list form lowers") {
    // DEPBAR.LE SB5, 0x3 (the form taken before) and DEPBAR.LE SB0, 0x0, {4,3,2,1} / {3,2,1}
    CHECK(lower_list({insn(0x0000791a, 0x0000d0c0, 0, 0x000fce00)}));
    CHECK(lower_list({insn(0x0000791a, 0x0000801e, 0, 0x000fce00)}));
    CHECK(lower_list({insn(0x0000791a, 0x0000800e, 0, 0x000fce00)}));
    // a DEPBAR mode outside those bits is still refused
    CHECK(!lower_list({insn(0x0000791a, 0x0001801e, 0, 0x000fce00)}));
}

TEST_CASE("CS2R SRZ below the reserved registers: two plain MOV32I of 0") {
    const auto r = lower_list({insn(0x00007805 | (238u << 16), 0, 0x0001ff00, 0x000fe200)});
    REQUIRE(r);
    CHECK(r.register_map_words == 0);
    REQUIRE(r.instructions.size() >= 2);
    CHECK(r.instructions[0] == (0x0100000000000000ULL | (7ULL << 16) | (15ULL << 12) | 238));
    CHECK(r.instructions[1] == (0x0100000000000000ULL | (7ULL << 16) | (15ULL << 12) | 239));
}

TEST_CASE("CS2R SRZ in the scratch registers: each MOV32I after a REGMAP_nx2 prefix mapping a marker pair") {
    for (uint32_t reg : {246u, 248u, 250u, 252u}) {
        CAPTURE(reg);
        const auto r = lower_list({insn(0x00007805 | (reg << 16), 0, 0x0001ff00, 0x000fe200)});
        REQUIRE(r);
        CHECK(r.register_map_words == 2);
        int movs = 0;
        uint32_t marker = 255;
        for (size_t i = 0; i + 1 < r.instructions.size(); ++i) {
            const uint64_t w = r.instructions[i];
            if ((w >> 48) != 0xefe0) continue;
            CHECK(((w >> 8) & 0xff) == reg);   // the run's target
            const uint64_t mov = r.instructions[i + 1];
            CHECK((mov >> 56) == 0x01);   // MOV32I
            CHECK(((mov >> 20) & 0xffffffffULL) == 0);
            const uint32_t dest = static_cast<uint32_t>(mov & 0xff);
            if (marker == 255) marker = dest;
            CHECK(dest == marker + static_cast<uint32_t>(movs));
            CHECK((w & 0xff) == marker);   // the run's number
            movs++;
        }
        CHECK(movs == 2);
        CHECK(marker >= 216);
        CHECK(marker < 246);
        CHECK(marker != 239);
    }
}
