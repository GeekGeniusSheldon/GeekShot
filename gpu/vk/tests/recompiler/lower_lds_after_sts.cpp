// The Ampere -> Maxwell lowering puts a subgroup barrier between a warp's STS and its next unpredicated LDS (none when a
// BAR.SYNC already orders them, or when no store came before).
#include "check.h"
#include "model_lower.h"

// STS.32 [R2+0x10], R5 and LDS.32 R6, [R3+0x20] (@PT; @P0 for the predicated one); BAR.SYNC 0
static const Instruction sts = insn(0x02ff7388, 0x00001005, 0x00000800, 0x000fe800);
static const Instruction lds = insn(0x03067984, 0x00002000, 0x00000800, 0x000e2800);
static const Instruction lds_p0 = insn(0x03060984, 0x00002000, 0x00000800, 0x000e2800);
static const Instruction bar = insn(0x00007b1d, 0, 0x00010000, 0x000fec00);
static bool subgroup_barrier(uint64_t i) { return (i & 0xfff8000000000000ULL) == 0xef98000000000000ULL && ((i >> 20) & 1); }
static bool maxwell_lds(uint64_t i) { return (i >> 51) == (0xef48000000000000ULL >> 51); }   // (the size is in 48..50)
static bool maxwell_sts(uint64_t i) { return (i >> 51) == (0xef58000000000000ULL >> 51); }
// The lowered program as a string: B a subgroup barrier, L an LDS, S an STS, . anything else
static std::string shape(std::vector<Instruction> code) {
    const auto r = lower_list(std::move(code));
    CHECK(r);
    std::string s;
    for (const uint64_t i : r.instructions)
        s += subgroup_barrier(i) ? 'B' : maxwell_lds(i) ? 'L' : maxwell_sts(i) ? 'S' : '.';
    return s;
}
static size_t count(const std::string& s, char c) { size_t n = 0; for (char x : s) n += x == c; return n; }

TEST_CASE("a subgroup barrier between a warp's STS and its next LDS") {
    const std::string one = shape({sts, lds});
    CAPTURE(one);
    CHECK(count(one, 'B') == 1);
    CHECK(one.find('S') < one.find('B'));   // between the store and the load
    CHECK(one.find('B') < one.find('L'));
    CHECK(count(shape({sts, lds, lds}), 'B') == 1);          // the first load after the store only
    CHECK(count(shape({sts, lds, sts, lds}), 'B') == 2);     // a store again: the next load again
    CHECK(count(shape({lds}), 'B') == 0);                    // no store before it
    CHECK(count(shape({sts, bar, lds}), 'B') == 0);          // a BAR.SYNC orders them already
    CHECK(count(shape({sts, lds_p0}), 'B') == 0);            // predicated: not every lane may reach it
    CHECK(count(shape({sts, lds_p0, lds}), 'B') == 1);       // the next unpredicated load takes it
}
