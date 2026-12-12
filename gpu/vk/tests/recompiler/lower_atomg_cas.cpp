// The Ampere -> Maxwell lowering takes ATOMG.E.CAS (32-bit global compare-and-swap) to Maxwell's ATOM.E.CAS: six of the
// game's compute programs stopped at it ("native op 0x3a9"). The comparator and value go as the pair Rb, Rb+1 (copied to
// R250/R251 when they are not one), and the Maxwell frontend makes ATOM_cas GlobalAtomicCompareExchange32.
#include "check.h"
#include "model_lower.h"

// ATOMG.E.CAS.STRONG.GPU PT, Rd, [Ra + offset], Rb, Rc
static Instruction cas(uint32_t d, uint32_t a, uint32_t b, uint32_t c, uint32_t offset = 0) {
    return insn(0x000073a9 | (d << 16) | (a << 24), b | (offset << 8), 0x001ee100 | c, 0x000ea400);
}
static uint64_t atom_cas(uint32_t d, uint32_t a, uint32_t pair, uint32_t offset = 0) {
    return 0xeef0000000000000ULL | (7ULL << 16) | d | (uint64_t{a} << 8) | (uint64_t{pair} << 20) |
           (uint64_t{offset & 0xfffff} << 28) | (1ULL << 48);
}
static uint64_t mov(uint32_t d, uint32_t s) { return 0x5c98000000000000ULL | (7ULL << 16) | d | (15ULL << 39) | (uint64_t{s} << 20); }

TEST_CASE("ATOMG.E.CAS lowers to ATOM.E.CAS with its operands as a pair") {
    {   // ATOMG.E.CAS.STRONG.GPU PT, R0, [R0], R8, R9 (9a6fe9d7a7ce2007): the pair as it is
        const auto r = lower(cas(0, 0, 8, 9));
        REQUIRE(r);
        REQUIRE(r.instructions.size() >= 1);
        CHECK(r.instructions[0] == atom_cas(0, 0, 8));
    }
    {   // R36, [R36], R38, R39 with an offset of -16
        const auto r = lower(cas(36, 36, 38, 39, 0xfffff0));
        REQUIRE(r);
        CHECK(r.instructions[0] == atom_cas(36, 36, 38, 0xffff0));
    }
    {   // R30, [R38], R30, R31 (f4867235b77e1107): the destination is the comparator too
        const auto r = lower(cas(30, 38, 30, 31));
        REQUIRE(r);
        CHECK(r.instructions[0] == atom_cas(30, 38, 30));
    }
    {   // R4, [R2], R9, R6: not a pair, copied to R250/R251 first
        const auto r = lower(cas(4, 2, 9, 6));
        REQUIRE(r);
        REQUIRE(r.instructions.size() >= 3);
        CHECK(r.instructions[0] == mov(250, 9));
        CHECK(r.instructions[1] == mov(251, 6));
        CHECK(r.instructions[2] == atom_cas(4, 2, 250));
    }
    // a 64-bit CAS (size bits 73-75) and an odd address register are refused
    CHECK(!lower(insn(0x000073a9, 8, 0x001ee309, 0x000ea400)));
    CHECK(!lower(cas(0, 1, 8, 9)));
}

static size_t count_lines_starting(const std::string& text, const std::string& prefix) {
    size_t n = 0, at = 0;
    while (at < text.size()) {
        if (text.compare(at, prefix.size(), prefix) == 0) n++;
        const size_t nl = text.find('\n', at);
        if (nl == std::string::npos) break;
        at = nl + 1;
    }
    return n;
}
static std::string squeeze(const std::string& s) {   // whitespace runs to one space
    std::string out;
    bool space = false;
    for (char c : s) {
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r') { space = true; continue; }
        if (space && !out.empty()) out += ' ';
        space = false;
        out += c;
    }
    return out;
}

TEST_CASE("the IR's opcode tables are sized for every opcode (the new compare-exchange among them)") {
    const std::string ir = "gpu/vk/eden/shader_recompiler/frontend/ir/";
    const size_t count = count_lines_starting(read_repo_file(ir + "opcodes.inc"), "OPCODE(");
    CAPTURE(count);
    // (sized by a number written out, or by NUM_OPCODES: Opcode::Count, the enum's entry after opcodes.inc's)
    const std::string header = read_repo_file(ir + "opcodes.h");
    const bool counted =
        header.find("inline constexpr size_t NUM_OPCODES = static_cast<size_t>(Opcode::Count);") != std::string::npos &&
        squeeze(header).find("enum class Opcode { #define OPCODE(name, ...) name, #include \"opcodes.inc\" #undef OPCODE "
                             "Count, };") != std::string::npos;
    for (const char* f : {"opcodes.cpp", "opcodes.h"}) {
        CAPTURE(f);
        const std::string text = read_repo_file(ir + f);
        for (const char* t : {"META_TABLE", "NUM_ARGS"}) {
            CAPTURE(t);
            const bool sized = text.find(std::string(t) + "[" + std::to_string(count) + "]") != std::string::npos ||
                               (counted && text.find(std::string(t) + "[NUM_OPCODES]") != std::string::npos);
            CHECK(sized);
        }
    }
}
