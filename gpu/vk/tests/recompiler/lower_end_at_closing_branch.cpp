// The Ampere -> Maxwell lowering ends a program at its closing self-branch after an unconditional BRA or EXIT: a game
// compute loop that leaves only by @P0 EXIT was refused as "no unconditional EXIT". A self-branch that can be fallen into
// is still no end.
#include "check.h"
#include "model_lower.h"

// BRA from instruction `at` to instruction `to` (unconditional)
static Instruction bra(int at, int to) {
    const uint64_t rel = static_cast<uint64_t>(static_cast<int64_t>(to) * 16 - (static_cast<int64_t>(at) * 16 + 16));
    return insn(0x00007947, static_cast<uint32_t>(rel), 0x03800000 | static_cast<uint32_t>((rel >> 32) & 0x3ffff), 0x000fea00);
}
static const Instruction exit_p0 = insn(0x0000094d, 0, 0x03800000, 0x000fea00);   // @P0 EXIT
static const Instruction nop = insn(0x00007918, 0, 0, 0x000fc000);

TEST_CASE("a loop that leaves by predicated EXITs ends at its closing self-branch") {
    {   // loop: @P0 EXIT; BRA 0; BRA self (and padding)
        const auto r = lower_all({exit_p0, bra(1, 0), bra(2, 2), nop, nop});
        REQUIRE(r);
        CHECK(r.source_size == 3 * 16);
    }
    CHECK(!lower_all({exit_p0, nop, bra(2, 2), nop}));   // the self-branch can be fallen into: no end
    CHECK(lower_all({exit_p0, exit_insn, bra(2, 2)}));    // EXIT first: ends at the EXIT, as before
}
