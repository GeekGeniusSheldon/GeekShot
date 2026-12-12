// The 16x16x16 cooperative matrix multiply DefineWmma16MatrixFunction emits (AMD RDNA 3/4: mma_layout.h mma_wmma16) is valid
// SPIR-V for Vulkan 1.3: the single and fused functions and the planner, cut from emit_spirv_warp.cpp, called by a compute
// shader with EmitSPIRV's capabilities, for one and two subgroups, with and without the program's own shared memory in an
// explicit layout, one or two K halves. A workgroup X not a multiple of 32, or no full subgroups, gets no function.
#include <string>
#include "check.h"
#include "model_wmma16.h"
#include "cut/wmma16_functions.inc"
}  // namespace Shader::Backend::SPIRV

using namespace Shader::Backend::SPIRV;

// (one program: its module written to spv; "software" where it gets no function, "wmma16" where it does, "plan" where the
// fused planner's steps are not the ones wanted)
static std::string build(const std::string& spv, u32 width, bool explicit_layout, u32 own, bool fast, bool full, u32 limit) {
    mma_wmma16_fast = fast;
    mma_wmma16_full_subgroups = full;
    mma_wmma16_shared_limit = limit;
    mma_wmma16_max_subgroups = 2;
    EmitContext ctx{0x00010600};
    ctx.AddCapability(spv::Capability::Shader);
    ctx.AddCapability(spv::Capability::Float16);
    ctx.AddExtension("SPV_KHR_cooperative_matrix");   // (as EmitSPIRV for a program with cooperative matrices)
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
    ctx.AddCapability(spv::Capability::GroupNonUniform);   // (as DefineInputs for a program with a warp lane)
    ctx.subgroup_local_invocation_id = ctx.AddGlobalVariable(ctx.TypePointer(spv::StorageClass::Input, ctx.U32[1]),
                                                             spv::StorageClass::Input);
    ctx.Decorate(ctx.subgroup_local_invocation_id, spv::Decoration::BuiltIn, spv::BuiltIn::SubgroupLocalInvocationId);
    ctx.interfaces.push_back(ctx.subgroup_local_invocation_id);
    const Id runtime{ctx.TypeRuntimeArray(ctx.U32[1])};
    ctx.Decorate(runtime, spv::Decoration::ArrayStride, 4U);
    const Id ssbo_block{ctx.TypeStruct(runtime)};
    ctx.Decorate(ssbo_block, spv::Decoration::Block);
    ctx.MemberDecorate(ssbo_block, 0U, spv::Decoration::Offset, 0U);
    const Id ssbo{ctx.AddGlobalVariable(ctx.TypePointer(spv::StorageClass::StorageBuffer, ssbo_block),
                                        spv::StorageClass::StorageBuffer)};
    ctx.Decorate(ssbo, spv::Decoration::DescriptorSet, 0U);
    ctx.Decorate(ssbo, spv::Decoration::Binding, 0U);
    ctx.interfaces.push_back(ssbo);
    IR::Program program;
    program.workgroup_size = {width, 1, 1};
    program.shared_memory_size = own;
    IR::Block block;
    program.blocks.push_back(&block);
    using IR::Opcode;
    const auto a = block.Add(Opcode::Input), other_a = block.Add(Opcode::Input);
    const auto a_pz = block.Add(Opcode::Input), a_quad = block.Add(Opcode::Input);
    const auto a_k0 = block.Add(Opcode::Input), a_k1 = block.Add(Opcode::Input);
    const auto b = block.Add(Opcode::Input), c = block.Add(Opcode::Input);
    const auto c_zero = block.Add(Opcode::CompositeConstructU32x2, {u32(0), u32(0)});
    const auto m0 = block.Add(Opcode::MatrixMulAddF16, {a, b, c});
    const auto ext = block.Add(Opcode::CompositeExtractU32x2, {m0, u32(0)});
    const auto identity = block.Add(Opcode::Identity, {ext});
    const auto m1 = block.Add(Opcode::MatrixMulAddF16, {a, b, c});
    const auto m2 = block.Add(Opcode::MatrixMulAddF16, {a, b, c});
    const auto m3 = block.Add(Opcode::MatrixMulAddF16, {a, b, m2});
    const auto m4 = block.Add(Opcode::MatrixMulAddF16, {other_a, b, c});
    block.Add(Opcode::Barrier);
    const auto m5 = block.Add(Opcode::MatrixMulAddF16, {other_a, b, c});
    const auto pz0 = block.Add(Opcode::MatrixMulAddF16, {a_pz, b, c_zero});
    const auto pz1 = block.Add(Opcode::MatrixMulAddF16, {a_pz, b, c_zero});
    const auto q0 = block.Add(Opcode::MatrixMulAddF16, {a_quad, b, c_zero});
    const auto q1 = block.Add(Opcode::MatrixMulAddF16, {a_quad, b, c_zero});
    const auto q2 = block.Add(Opcode::MatrixMulAddF16, {a_quad, b, c_zero});
    const auto q3 = block.Add(Opcode::MatrixMulAddF16, {a_quad, b, c_zero});
    const auto k0_0 = block.Add(Opcode::MatrixMulAddF16, {a_k0, b, c_zero});
    const auto k0_1 = block.Add(Opcode::MatrixMulAddF16, {a_k0, b, c_zero});
    const auto k1_0 = block.Add(Opcode::MatrixMulAddF16, {a_k1, b, k0_0});
    const auto k1_1 = block.Add(Opcode::MatrixMulAddF16, {a_k1, b, k0_1});
    Id own_shared{};
    if (explicit_layout) {   // (as DefineSharedMemory's make with an explicit layout)
        ctx.uses_explicit_workgroup_layout = true;
        ctx.profile.support_explicit_workgroup_layout = true;
        ctx.AddExtension("SPV_KHR_workgroup_memory_explicit_layout");
        ctx.AddCapability(spv::Capability::WorkgroupMemoryExplicitLayoutKHR);
        const Id array_type{ctx.TypeArray(ctx.U32[1], ctx.Const((own + 3) / 4))};
        ctx.Decorate(array_type, spv::Decoration::ArrayStride, 4U);
        const Id struct_type{ctx.TypeStruct(array_type)};
        ctx.MemberDecorate(struct_type, 0U, spv::Decoration::Offset, 0U);
        ctx.Decorate(struct_type, spv::Decoration::Block);
        own_shared = ctx.AddGlobalVariable(ctx.TypePointer(spv::StorageClass::Workgroup, struct_type),
                                           spv::StorageClass::Workgroup);
        ctx.Decorate(own_shared, spv::Decoration::Aliased);
        ctx.interfaces.push_back(own_shared);
    }
    if (!DefineWmma16MatrixFunction(ctx, program)) {
        return "software";
    }
    DefineWmma16PairFunction(ctx, program);
    const auto& fs = ctx.wmma16_fused;
    using Kind = EmitContext::Wmma16Step::Kind;
    if (!fs.active || fs.quad_ret_type.value == 0 || fs.steps.at(m0).kind != Kind::Skip ||
        fs.steps.at(m1).kind != Kind::Pair || fs.steps.at(m1).m0 != m0 ||
        fs.steps.at(m1).m1 != m1 || fs.steps.at(m1).deferred_extracts != std::vector<IR::Inst*>{ext, identity} ||
        fs.steps.at(pz1).kind != Kind::PairZeroC || fs.steps.at(q3).kind != Kind::QuadZeroC ||
        fs.steps.at(k1_1).kind != Kind::PairK2ZeroC ||
        fs.skip_insts.size() != 2 || !fs.skip_insts.contains(ext) || !fs.skip_insts.contains(identity) ||
        fs.steps.contains(m2) || fs.steps.contains(m3) || fs.steps.contains(m4) || fs.steps.contains(m5)) return "plan";
    const Id main_fn{ctx.OpFunction(void_t, spv::FunctionControlMask::MaskNone, ctx.TypeFunction(void_t))};
    ctx.AddLabel();
    const Id one{ctx.Const(1)};
    const Id av{ctx.OpCompositeConstruct(ctx.U32[4], one, one, one, one)};
    const Id bc{ctx.OpCompositeConstruct(ctx.U32[2], one, one)};
    const Id zc{ctx.OpCompositeConstruct(ctx.U32[2], ctx.u32_zero_value, ctx.u32_zero_value)};
    a->SetDefinition(av); other_a->SetDefinition(av); a_pz->SetDefinition(av); a_quad->SetDefinition(av);
    a_k0->SetDefinition(av); a_k1->SetDefinition(av); b->SetDefinition(bc); c->SetDefinition(bc); c_zero->SetDefinition(zc);
    for (IR::Inst& inst : block.Instructions()) {
        if (fs.skip_insts.contains(&inst)) continue;
        if (inst.GetOpcode() == Opcode::MatrixMulAddF16) EmitMatrixMulAddF16Fused(ctx, &inst);
    }
    const Id lane{ctx.OpLoad(ctx.U32[1], ctx.subgroup_local_invocation_id)};
    const Id word_ptr{ctx.TypePointer(spv::StorageClass::StorageBuffer, ctx.U32[1])};
    for (IR::Inst* result : {m0, m1, m2, m3, m4, m5, pz0, pz1, q0, q1, q2, q3, k1_0, k1_1})
        ctx.OpStore(ctx.OpAccessChain(word_ptr, ssbo, ctx.u32_zero_value, lane),
            ctx.OpCompositeExtract(ctx.U32[1], result->definition, 0U));
    ctx.OpStore(ctx.OpAccessChain(word_ptr, ssbo, ctx.u32_zero_value, lane), identity->definition);
    if (own_shared.value != 0) {   // (the program's own words are used too)
        const Id own_ptr{ctx.TypePointer(spv::StorageClass::Workgroup, ctx.U32[1])};
        ctx.OpStore(ctx.OpAccessChain(own_ptr, own_shared, ctx.u32_zero_value, ctx.u32_zero_value), lane);
    }
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    ctx.AddEntryPoint(spv::ExecutionModel::GLCompute, main_fn, "main", ctx.interfaces);
    ctx.AddExecutionMode(main_fn, spv::ExecutionMode::LocalSize, width, 1U, 1U);
    const auto code{ctx.Assemble()};
    std::ofstream(spv, std::ios::binary).write(reinterpret_cast<const char*>(code.data()),
                                                   static_cast<std::streamsize>(code.size() * 4));
    return "wmma16";
}

TEST_CASE("every WMMA16 module is valid SPIR-V for Vulkan 1.3; partial subgroups take the software multiply") {
    struct Case { const char* name; u32 width; bool explicit_layout; u32 own; bool fast, full; u32 limit; const char* want; };
    // (name, workgroup X, explicit layout, own shared bytes, fast, full subgroups, shared memory limit (0: none), wanted)
    const Case cases[] = {
        {"one subgroup", 32, 0, 0, 0, 1, 0, "wmma16"},
        {"one subgroup, one multiply", 32, 0, 0, 1, 1, 0, "wmma16"},
        {"two subgroups", 64, 0, 0, 0, 1, 0, "wmma16"},
        {"two subgroups, own shared memory, explicit layout", 64, 1, 100, 0, 1, 0, "wmma16"},
        {"one subgroup, own shared memory, explicit layout, one multiply", 32, 1, 64, 1, 1, 0, "wmma16"},
        {"48 lanes wide", 48, 0, 0, 0, 1, 0, "software"},
        {"above subgroup pin limit", 96, 0, 0, 0, 1, 0, "software"},
        {"no full subgroups", 64, 0, 0, 0, 0, 0, "software"},
        {"two subgroups, tiles fill the shared memory", 64, 0, 0, 0, 1, 2 * 2048 + 4, "wmma16"},
        {"two subgroups, tiles past the shared memory", 64, 0, 0, 0, 1, 2 * 2048, "software"},
        {"own shared memory, explicit layout, tiles past the shared memory", 32, 1, 100, 0, 1, 112 + 2048, "software"},
    };
    TempDir dir;
    int n = 0;
    for (const Case& c : cases) {
        CAPTURE(c.name);
        const std::string spv = dir / ("case" + std::to_string(n++) + ".spv");
        REQUIRE(build(spv, c.width, c.explicit_layout, c.own, c.fast, c.full, c.limit) == c.want);
        if (std::string(c.want) == "wmma16") CHECK(spirv_valid(spv));
    }
}
