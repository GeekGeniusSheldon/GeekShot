// The WMMA16 fusion planner and its SPIR-V (emit_spirv_warp.cpp, cut as wmma16_functions): zero-C pairs take PairZeroC,
// four zero-C multiplies sharing A take QuadZeroC, a pure two-step K-chain takes PairK2ZeroC and skips its dead
// extracts, an impure one (its producer used elsewhere, in this block or a later one) falls back to PairZeroC + Pair; the
// module assembles with no OpConstantNull and the quad call returns quad_ret_type.
#define WMMA16_RESOLVE_IDENTITY
#include "check.h"
#include "model_wmma16.h"
#include "cut/wmma16_functions.inc"
} // namespace Shader::Backend::SPIRV


TEST_CASE("WMMA16 PairZeroC, QuadZeroC, PairK2ZeroC and the impure K-chains' fallback") {
    using namespace Shader::Backend::SPIRV;
    using IR::Opcode;
    using Kind = EmitContext::Wmma16Step::Kind;

    mma_wmma16_fast = false;
    mma_wmma16_full_subgroups = true;
    mma_wmma16_shared_limit = 0;
    mma_wmma16_max_subgroups = 4;

    EmitContext ctx{0x00010600};
    ctx.AddCapability(spv::Capability::Shader);
    ctx.AddCapability(spv::Capability::Float16);
    ctx.AddExtension("SPV_KHR_cooperative_matrix");
    ctx.AddCapability(spv::Capability::CooperativeMatrixKHR);
    ctx.AddExtension("SPV_KHR_vulkan_memory_model");
    ctx.AddCapability(spv::Capability::VulkanMemoryModel);
    ctx.AddCapability(spv::Capability::VulkanMemoryModelDeviceScope);
    ctx.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::VulkanKHR);
    const Id void_t{ctx.TypeVoid()};
    ctx.U32[1] = ctx.TypeInt(32, false);
    for (u32 n = 2; n <= 4; ++n) ctx.U32[n] = ctx.TypeVector(ctx.U32[1], n);
    ctx.F16[1] = ctx.TypeFloat(16);
    ctx.u32_zero_value = ctx.Constant(ctx.U32[1], 0u);
    ctx.AddCapability(spv::Capability::GroupNonUniform);
    ctx.subgroup_local_invocation_id = ctx.AddGlobalVariable(ctx.TypePointer(spv::StorageClass::Input, ctx.U32[1]),
                                                             spv::StorageClass::Input);
    ctx.Decorate(ctx.subgroup_local_invocation_id, spv::Decoration::BuiltIn, spv::BuiltIn::SubgroupLocalInvocationId);
    ctx.interfaces.push_back(ctx.subgroup_local_invocation_id);

    IR::Program program;
    IR::Block block;
    IR::Block succ_block;
    program.blocks.push_back(&block);
    program.blocks.push_back(&succ_block);

    auto a_quad = block.Add(Opcode::Input);
    auto a_pair = block.Add(Opcode::Input);
    auto a_k0 = block.Add(Opcode::Input);
    auto a_k1 = block.Add(Opcode::Input);
    auto a_imp0 = block.Add(Opcode::Input);
    auto a_imp1 = block.Add(Opcode::Input);
    auto a_mb0 = block.Add(Opcode::Input);
    auto a_mb1 = block.Add(Opcode::Input);
    auto a_mb2 = block.Add(Opcode::Input);
    auto a_mb3 = block.Add(Opcode::Input);
    auto b0 = block.Add(Opcode::Input), b1 = block.Add(Opcode::Input);
    auto b2 = block.Add(Opcode::Input), b3 = block.Add(Opcode::Input);
    auto c_zero = block.Add(Opcode::CompositeConstructU32x2, {u32(0), u32(0)});

    // 1. QuadZeroC: 4 MMAs sharing a_quad with C == 0
    auto q0 = block.Add(Opcode::MatrixMulAddF16, {a_quad, b0, c_zero});
    auto q1 = block.Add(Opcode::MatrixMulAddF16, {a_quad, b1, c_zero});
    auto q2 = block.Add(Opcode::MatrixMulAddF16, {a_quad, b2, c_zero});
    auto q3 = block.Add(Opcode::MatrixMulAddF16, {a_quad, b3, c_zero});

    // 2. PairZeroC: 2 MMAs sharing a_pair with C == 0
    auto pz0 = block.Add(Opcode::MatrixMulAddF16, {a_pair, b0, c_zero});
    auto pz1 = block.Add(Opcode::MatrixMulAddF16, {a_pair, b1, c_zero});

    // 3. Pure PairK2ZeroC: (k0_0, k0_1) -> (k1_0, k1_1)
    auto k0_0 = block.Add(Opcode::MatrixMulAddF16, {a_k0, b0, c_zero});
    auto k0_0_e0 = block.Add(Opcode::CompositeExtractU32x2, {k0_0, u32(0)});
    auto k0_0_e1 = block.Add(Opcode::CompositeExtractU32x2, {k0_0, u32(1)});
    auto k0_1 = block.Add(Opcode::MatrixMulAddF16, {a_k0, b1, c_zero});
    auto k0_1_e0 = block.Add(Opcode::CompositeExtractU32x2, {k0_1, u32(0)});
    auto k0_1_e1 = block.Add(Opcode::CompositeExtractU32x2, {k0_1, u32(1)});
    auto c_k0 = block.Add(Opcode::CompositeConstructU32x2, {k0_0_e0, k0_0_e1});
    auto c_k1 = block.Add(Opcode::CompositeConstructU32x2, {k0_1_e0, k0_1_e1});
    auto k1_0 = block.Add(Opcode::MatrixMulAddF16, {a_k1, b2, c_k0});
    auto k1_1 = block.Add(Opcode::MatrixMulAddF16, {a_k1, b3, c_k1});

    // 4. Impure K-chain (imp0_0 also used externally): must stay PairZeroC + Pair
    auto imp0_0 = block.Add(Opcode::MatrixMulAddF16, {a_imp0, b0, c_zero});
    auto imp0_1 = block.Add(Opcode::MatrixMulAddF16, {a_imp0, b1, c_zero});
    auto extra_use = block.Add(Opcode::Input, {imp0_0});
    (void)extra_use;
    auto imp1_0 = block.Add(Opcode::MatrixMulAddF16, {a_imp1, b2, imp0_0});
    auto imp1_1 = block.Add(Opcode::MatrixMulAddF16, {a_imp1, b3, imp0_1});

    // 5. Cross-block impure K-chain: producer used in successor block must NOT fuse into PairK2ZeroC
    auto mb0_0 = block.Add(Opcode::MatrixMulAddF16, {a_mb0, b0, c_zero});
    auto mb0_1 = block.Add(Opcode::MatrixMulAddF16, {a_mb0, b1, c_zero});
    auto mb1_0 = block.Add(Opcode::MatrixMulAddF16, {a_mb1, b2, mb0_0});
    auto mb1_1 = block.Add(Opcode::MatrixMulAddF16, {a_mb1, b3, mb0_1});
    (void)succ_block.Add(Opcode::Input, {mb0_0});

    // 6. Cross-block impure dead_chain: extract of producer used in successor block must NOT fuse
    auto mb2_0 = block.Add(Opcode::MatrixMulAddF16, {a_mb2, b0, c_zero});
    auto mb2_0_e0 = block.Add(Opcode::CompositeExtractU32x2, {mb2_0, u32(0)});
    auto mb2_0_e1 = block.Add(Opcode::CompositeExtractU32x2, {mb2_0, u32(1)});
    auto mb2_1 = block.Add(Opcode::MatrixMulAddF16, {a_mb2, b1, c_zero});
    auto mb2_1_e0 = block.Add(Opcode::CompositeExtractU32x2, {mb2_1, u32(0)});
    auto mb2_1_e1 = block.Add(Opcode::CompositeExtractU32x2, {mb2_1, u32(1)});
    auto c_mb2_0 = block.Add(Opcode::CompositeConstructU32x2, {mb2_0_e0, mb2_0_e1});
    auto c_mb2_1 = block.Add(Opcode::CompositeConstructU32x2, {mb2_1_e0, mb2_1_e1});
    auto mb3_0 = block.Add(Opcode::MatrixMulAddF16, {a_mb3, b2, c_mb2_0});
    auto mb3_1 = block.Add(Opcode::MatrixMulAddF16, {a_mb3, b3, c_mb2_1});
    (void)succ_block.Add(Opcode::Input, {mb2_0_e0});

    REQUIRE_UNARY(DefineWmma16MatrixFunction(ctx, program));
    DefineWmma16PairFunction(ctx, program);
    const auto& fs = ctx.wmma16_fused;
    CHECK_UNARY(fs.active);
    CHECK_UNARY(fs.pair_fn.value != 0);
    CHECK_UNARY(fs.pair_zero_c_fn.value != 0);
    CHECK_UNARY(fs.quad_zero_c_fn.value != 0);
    CHECK_UNARY(fs.quad_ret_type.value != 0);
    CHECK_UNARY(fs.pair_k2_zero_c_fn.value != 0);

    // Verify QuadZeroC
    CHECK_UNARY(fs.steps.at(q0).kind == Kind::Skip);
    CHECK_UNARY(fs.steps.at(q1).kind == Kind::Skip);
    CHECK_UNARY(fs.steps.at(q2).kind == Kind::Skip);
    CHECK_UNARY(fs.steps.at(q3).kind == Kind::QuadZeroC);
    CHECK_UNARY(fs.steps.at(q3).m0 == q0 && fs.steps.at(q3).m1 == q1 && fs.steps.at(q3).m2 == q2 && fs.steps.at(q3).m3 == q3);

    // Verify PairZeroC
    CHECK_UNARY(fs.steps.at(pz0).kind == Kind::Skip);
    CHECK_UNARY(fs.steps.at(pz1).kind == Kind::PairZeroC);

    // Verify Pure PairK2ZeroC
    CHECK_UNARY(fs.steps.at(k0_0).kind == Kind::Skip);
    CHECK_UNARY(fs.steps.at(k0_1).kind == Kind::Skip);
    CHECK_UNARY(fs.steps.at(k1_0).kind == Kind::Skip);
    CHECK_UNARY(fs.steps.at(k1_1).kind == Kind::PairK2ZeroC);
    CHECK_UNARY(fs.skip_insts.contains(k0_0_e0) && fs.skip_insts.contains(k0_0_e1) && fs.skip_insts.contains(c_k0));
    CHECK_UNARY(fs.skip_insts.contains(k0_1_e0) && fs.skip_insts.contains(k0_1_e1) && fs.skip_insts.contains(c_k1));

    // Verify Impure K-chain did NOT fuse into PairK2ZeroC
    CHECK_UNARY(fs.steps.at(imp0_1).kind == Kind::PairZeroC);
    CHECK_UNARY(fs.steps.at(imp1_1).kind == Kind::Pair);

    // Verify cross-block impure K-chains did NOT fuse into PairK2ZeroC
    CHECK_UNARY(fs.steps.at(mb0_1).kind == Kind::PairZeroC);
    CHECK_UNARY(fs.steps.at(mb1_1).kind == Kind::Pair);
    CHECK_UNARY(fs.steps.at(mb2_1).kind == Kind::PairZeroC);
    CHECK_UNARY(fs.steps.at(mb3_1).kind == Kind::Pair);
    CHECK_UNARY(!fs.skip_insts.contains(c_mb2_0));

    // Emit and assemble SPIR-V to verify all helper call sites and types assemble cleanly
    const Id main_fn{ctx.OpFunction(void_t, spv::FunctionControlMask::MaskNone, ctx.TypeFunction(void_t))};
    ctx.AddLabel();
    const Id one{ctx.Const(1)};
    const Id av{ctx.OpCompositeConstruct(ctx.U32[4], one, one, one, one)};
    const Id bv{ctx.OpCompositeConstruct(ctx.U32[2], one, one)};
    const Id zv{ctx.OpCompositeConstruct(ctx.U32[2], ctx.u32_zero_value, ctx.u32_zero_value)};
    for (IR::Inst* in : {a_quad, a_pair, a_k0, a_k1, a_imp0, a_imp1, a_mb0, a_mb1, a_mb2, a_mb3}) in->SetDefinition(av);
    for (IR::Inst* in : {b0, b1, b2, b3}) in->SetDefinition(bv);
    c_zero->SetDefinition(zv);
    c_mb2_0->SetDefinition(zv);
    c_mb2_1->SetDefinition(zv);
    for (IR::Inst& inst : block.Instructions()) {
        if (fs.skip_insts.contains(&inst)) continue;
        if (inst.GetOpcode() == Opcode::MatrixMulAddF16) EmitMatrixMulAddF16Fused(ctx, &inst);
    }
    CHECK_UNARY(q0->definition.value != 0 && q3->definition.value != 0);
    CHECK_UNARY(pz0->definition.value != 0 && pz1->definition.value != 0);
    CHECK_UNARY(k1_0->definition.value != 0 && k1_1->definition.value != 0);
    CHECK_UNARY(imp1_0->definition.value != 0 && imp1_1->definition.value != 0);
    CHECK_UNARY(mb0_0->definition.value != 0 && mb1_1->definition.value != 0);
    CHECK_UNARY(mb2_0->definition.value != 0 && mb2_0_e0->definition.value != 0 && mb3_1->definition.value != 0);
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    ctx.AddEntryPoint(spv::ExecutionModel::GLCompute, main_fn, "main", ctx.interfaces);
    ctx.AddExecutionMode(main_fn, spv::ExecutionMode::LocalSize, 128U, 1U, 1U);
    const auto code{ctx.Assemble()};
    CHECK_UNARY(code.size() > 100);
    // Verify SPIR-V binary invariants: no OpConstantNull (Mesa RADV < 25.0.2) and QuadZeroC call uses fs.quad_ret_type.
    bool saw_quad_call = false;
    for (size_t i = 5; i < code.size();) {
        const u32 word_count = code[i] >> 16;
        const u32 opcode = code[i] & 0xffffu;
        REQUIRE_UNARY(word_count >= 1 && i + word_count <= code.size());
        CHECK_UNARY(opcode != static_cast<u32>(spv::Op::OpConstantNull));
        if (opcode == static_cast<u32>(spv::Op::OpFunctionCall) && word_count >= 4 &&
            code[i + 3] == fs.quad_zero_c_fn.value) {
            CHECK_UNARY(code[i + 1] == fs.quad_ret_type.value);
            saw_quad_call = true;
        }
        i += word_count;
    }
    CHECK_UNARY(saw_quad_call);
}
