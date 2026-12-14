// AMD's older Windows compiler (RDNA 1 and 2) reassociates NoContraction OpFMul in compute-fallback mesh stages, so grass
// blade tips differed by 1 ULP between the depth pre-pass and the colour pass and flashed white (#1710, #1799, #1934).
// EmitFPMul32 emits OpFma(a, b, -0.0f) when the stage is the fallback, mesh_fallback_strict_fmul is on and the multiply is
// NoContraction, and plain OpFMul otherwise; coopmat_init wires the policy to it and the cache stamp has its own bit.
#include <array>
#include <map>
#include <set>
#include <cstdint>
#include <vector>
#include <sirit/sirit.h>
#include "check.h"
#include "spirv_words.h"
#include "text_checks.h"

using u32 = std::uint32_t;
using f32 = float;
using Sirit::Id;

bool mesh_fallback_strict_fmul = false;
namespace IR {
struct FpControl { bool no_contraction = false; };
struct Inst {
    FpControl ctrl{};
    template <typename T> T Flags() const { return ctrl; }
};
}  // namespace IR
struct EmitContext : Sirit::Module {
    using Sirit::Module::Module;
    bool mesh_fallback = false;
    std::array<Id, 5> F32{};
    Id Const(f32 v) { return Constant(F32[1], v); }
};
#include "cut/strict_fmul.inc"

static std::vector<u32> emit(bool fb, bool strict, bool nc) {
    mesh_fallback_strict_fmul = strict;
    EmitContext ctx{0x00010600};
    ctx.mesh_fallback = fb;
    ctx.AddCapability(spv::Capability::Shader);
    ctx.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
    ctx.F32[1] = ctx.TypeFloat(32);
    const Id voidt{ctx.TypeVoid()};
    const Id main_fn{ctx.OpFunction(voidt, spv::FunctionControlMask::MaskNone, ctx.TypeFunction(voidt))};
    ctx.AddLabel();
    IR::Inst inst{{nc}};
    (void)EmitFPMul32(ctx, &inst, ctx.Const(1.5f), ctx.Const(2.5f));
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    ctx.AddEntryPoint(spv::ExecutionModel::GLCompute, main_fn, "main");
    ctx.AddExecutionMode(main_fn, spv::ExecutionMode::LocalSize, 1u, 1u, 1u);
    return ctx.Assemble();
}

TEST_CASE("EmitFPMul32: OpFma(a, b, -0.0f) only for a NoContraction multiply in a fallback stage with the switch on") {
    enum : u32 { OP_EXT_INST = 12, OP_CONSTANT = 43, OP_DECORATE = 71, OP_FMUL = 133, NO_CONTRACTION = 42, GLSL_FMA = 50 };
    struct Case { bool fb, strict, nc, fma; };
    for (const Case& c : {Case{1, 1, 1, true}, Case{0, 1, 1, false}, Case{1, 0, 1, false}, Case{1, 1, 0, false}}) {
        CAPTURE(c.fb); CAPTURE(c.strict); CAPTURE(c.nc);
        std::map<u32, u32> consts;
        std::set<u32> no_contract;
        std::vector<u32> fmuls;
        std::vector<std::vector<u32>> fmas;
        for (const SpvInst& in : spv_instructions(emit(c.fb, c.strict, c.nc))) {
            if (in.op == OP_CONSTANT && in.args.size() == 3) consts[in.args[1]] = in.args[2];
            else if (in.op == OP_DECORATE && in.args.size() >= 2 && in.args[1] == NO_CONTRACTION) no_contract.insert(in.args[0]);
            else if (in.op == OP_FMUL) fmuls.push_back(in.args[1]);
            else if (in.op == OP_EXT_INST && in.args.size() == 7 && in.args[3] == GLSL_FMA)
                fmas.push_back({in.args[1], in.args[4], in.args[5], in.args[6]});
        }
        if (c.fma) {
            CHECK(fmuls.empty());
            REQUIRE(fmas.size() == 1);
            CHECK(consts[fmas[0][3]] == 0x80000000u);   // -0.0f
            CHECK(no_contract.count(fmas[0][0]) == 1);
        } else {
            CHECK(fmas.empty());
            REQUIRE(fmuls.size() == 1);
            CHECK(c.nc == (no_contract.count(fmuls[0]) == 1));
        }
    }
}

TEST_CASE("coopmat_init wires the policy where a fallback runs, and the stamp has its own bit") {
    // (only where a fallback runs: a device on its own mesh shaders keeps its program cache, whose stamp has the flag)
    CHECK(src_has(must_block(read_repo_file("gpu/vk/vk_coopmat.cpp"), "void coopmat_init("),
                  "Shader::Backend::SPIRV::mesh_fallback_strict_fmul = dev.policy.mesh_fallback_strict_fmul && "
                  "(dev.mesh_fallback || dev.task_mesh_fallback);"));
    check_stamp_bit("mesh_fallback_strict_fmul");
}
