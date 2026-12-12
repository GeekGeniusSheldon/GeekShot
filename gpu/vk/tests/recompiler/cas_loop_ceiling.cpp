// Every compare-exchange loop the SPIR-V back end emits (spirv_emit_context.cpp) ends after CAS_LOOP_MAX_TRIES attempts,
// not only on success: under robust buffer access an out-of-bounds atomic need not return what it was given, and a loop
// that only left on success hung an Intel Arc B390 after the intro movie (issue 17). Read as the source's text: the loops
// are lambdas inside EmitContext's members, which no check can call alone.
#include "check.h"
#include <cstdint>

using u32 = uint32_t;
#include "cut/cas_loop_max_tries.inc"
static_assert(CAS_LOOP_MAX_TRIES >= 64 && CAS_LOOP_MAX_TRIES <= (1u << 16),
              "CAS_LOOP_MAX_TRIES: too few for contention or too many to end soon");

// From marker to the } that closes the first { after it (braces in literals are not in these functions)
static std::string block(const std::string& text, const std::string& marker, size_t from = 0) {
    const size_t at = text.find(marker, from);
    REQUIRE_MESSAGE(at != std::string::npos, "no ", marker);
    size_t i = text.find('{', at);
    REQUIRE(i != std::string::npos);
    int depth = 0;
    for (; i < text.size(); i++) {
        if (text[i] == '{') depth++;
        else if (text[i] == '}' && --depth == 0) return text.substr(at, i + 1 - at);
    }
    FAIL("the block at ", marker, " does not close");
    return {};
}
static size_t count(const std::string& text, const std::string& what) {
    size_t n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) n++;
    return n;
}
static bool has(const std::string& text, const std::string& what) { return text.find(what) != std::string::npos; }

TEST_CASE("compare-exchange loops end at the ceiling") {
    const std::string source = read_repo_file("gpu/vk/eden/shader_recompiler/backend/spirv/spirv_emit_context.cpp");
    const std::string done = block(source, "Id CasLoopDone(");
    CHECK_MESSAGE((has(done, "OpLogicalOr") && has(done, "OpUGreaterThanEqual") && has(done, "CAS_LOOP_MAX_TRIES")),
                  "CasLoopDone does not leave on success or the ceiling");
    CHECK_MESSAGE(has(block(source, "Id CasTriesVariable("), "OpStore(tries_var, ctx.u32_zero_value)"),
                  "the attempt count does not start at zero");
    struct Loop { const char *name, *marker, *start, *leave; };
    for (const Loop& l : {Loop{"CasLoop", "Id CasLoop(EmitContext& ctx", "CasTriesVariable(ctx)", "CasLoopDone(ctx, tries_var, success)"},
                          Loop{"the shared-memory stores", "const auto make_function{[&](u32 mask, u32 size)",
                               "CasTriesVariable(*this)", "CasLoopDone(*this, tries_var, success)"},
                          Loop{"the storage-buffer stores", "void EmitContext::DefineWriteStorageCasLoopFunction(",
                               "CasTriesVariable(*this)", "CasLoopDone(*this, tries_var, store_successful)"}}) {
        CAPTURE(l.name);
        const std::string body = block(source, l.marker);
        CHECK_MESSAGE(has(body, l.start), "does not count its attempts");
        CHECK_MESSAGE(has(body, l.leave), "leaves only on success");
        CHECK_MESSAGE(body.find(l.start) < body.find("OpLoopMerge"), "sets its count inside the loop");
    }
    // (the global narrow stores: one loop body used twice, so the count is declared in the entry block and reset by each)
    const std::string narrow = "// (longshot) 8- and 16-bit global stores:";
    if (has(source, narrow)) {
        const std::string glob = block(source, narrow);
        const std::string loop = block(glob, "const auto cas_loop{[&](Id pointer)");
        const size_t declared = glob.find("const Id tries_var{AddLocalVariable(");
        CHECK_MESSAGE((declared != std::string::npos && declared < glob.find("const auto cas_loop{")),
                      "the global stores declare no attempt count before their loop");
        CHECK_MESSAGE((has(loop, "OpStore(tries_var, u32_zero_value);") && loop.find("OpStore(tries_var") < loop.find("OpLoopMerge")),
                      "the global stores do not reset their count before the loop");
        CHECK_MESSAGE(has(loop, "CasLoopDone(*this, tries_var, success)"), "the global stores leave only on success");
    }
    // (ATOMG.CAS's own function is one compare-exchange that returns what it read, no loop: nothing to end)
    size_t single = 0;
    const std::string atomg = "// (longshot) ATOMG.CAS's:";
    if (has(source, atomg))
        single = count(block(source, "const auto cas{[&](Id pointer)", source.find(atomg)), "OpAtomicCompareExchange(");
    const size_t exchanges = count(source, "OpAtomicCompareExchange(") - single;
    CHECK_MESSAGE(exchanges == count(source, "CasLoopDone(") - 1, "a compare-exchange loop without the ceiling");
}
