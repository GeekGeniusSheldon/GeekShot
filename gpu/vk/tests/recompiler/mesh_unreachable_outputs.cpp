// A native mesh shader's branch to no known target leaves with no outputs, not OpUnreachable (issue 1000: Mesa makes
// OpUnreachable a return, and RADV's mesh lowering then asked GS_ALLOC_REQ for a garbage count and hung the GPU). Traverse's
// case stores the zero-outputs marker and returns; PatchMeshInstructions makes it OpSetMeshOutputsEXT 0 0. The fallback and
// the other stages keep OpUnreachable.
#include <array>
#include <cstdint>
#include <stdexcept>
#include <vector>
#include <sirit/sirit.h>
#include "check.h"
#include "spirv_words.h"
#include "text_checks.h"

using u32 = std::uint32_t;
using Sirit::Id;
struct LogicError : std::runtime_error { using std::runtime_error::runtime_error; };
enum class Stage { VertexB, Mesh };
namespace IR { struct AbstractSyntaxNode { enum class Type { Unreachable }; }; }
struct EmitContext : Sirit::Module {
    using Sirit::Module::Module;
    Stage stage{Stage::Mesh};
    bool mesh_fallback{};
    Id u32_zero_value{};
    std::array<Id, 2> mesh_outputs_marker{};
    bool mesh_zero_outputs_marker{};
    std::array<Id, 4> mesh_tasks_marker{};
};
static void unreachable_case(EmitContext& ctx) {
    switch (IR::AbstractSyntaxNode::Type::Unreachable) {
#include "cut/mesh_unreachable_case.inc"
    }
}
#include "cut/mesh_patch_instructions.inc"

struct Built { std::vector<u32> code; u32 zero, vertices, count; };
static Built build(Stage stage, bool fallback) {
    EmitContext ctx{0x00010600};
    ctx.stage = stage;
    ctx.mesh_fallback = fallback;
    ctx.AddCapability(spv::Capability::Shader);
    ctx.AddCapability(spv::Capability::MeshShadingEXT);
    ctx.AddExtension("SPV_EXT_mesh_shader");
    ctx.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
    const Id u32t{ctx.TypeInt(32, false)}, boolt{ctx.TypeBool()}, voidt{ctx.TypeVoid()};
    ctx.u32_zero_value = ctx.Constant(u32t, 0u);
    const Id main{ctx.OpFunction(voidt, spv::FunctionControlMask::MaskNone, ctx.TypeFunction(voidt))};
    ctx.AddLabel();
    const Id lost{ctx.OpLabel()}, epilogue{ctx.OpLabel()};
    ctx.OpSelectionMerge(epilogue, spv::SelectionControlMask::MaskNone);
    ctx.OpBranchConditional(ctx.ConstantTrue(boolt), lost, epilogue);
    ctx.AddLabel(lost);
    unreachable_case(ctx);   // (the branch with no target)
    ctx.AddLabel(epilogue);   // (MeshEpilogue's marker: OpSetMeshOutputsEXT max_vertices, count)
    const Id vertices{ctx.Constant(u32t, 3u)}, count{ctx.Constant(u32t, 1u)};
    ctx.OpStore(vertices, count);
    ctx.mesh_outputs_marker = {vertices, count};
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    ctx.AddEntryPoint(spv::ExecutionModel::MeshEXT, main, "main");
    ctx.AddExecutionMode(main, spv::ExecutionMode::LocalSize, 1u, 1u, 1u);
    ctx.AddExecutionMode(main, spv::ExecutionMode::OutputVertices, 3u);
    ctx.AddExecutionMode(main, spv::ExecutionMode::OutputPrimitivesEXT, 1u);
    ctx.AddExecutionMode(main, spv::ExecutionMode::OutputTrianglesEXT);
    std::vector<u32> code{ctx.Assemble()};
    if (stage == Stage::Mesh && !fallback) PatchMeshInstructions(code, ctx);
    return {code, ctx.u32_zero_value.value, vertices.value, count.value};
}
enum : u32 { OP_UNREACHABLE = 255, OP_STORE = 62, OP_SET_MESH_OUTPUTS = 5295 };

TEST_CASE("a native mesh shader's branch with no target sets no outputs and returns; the module validates") {
    const Built b = build(Stage::Mesh, false);
    const auto ops = spv_instructions(b.code);
    CHECK(spv_count(ops, OP_UNREACHABLE) == 0);
    std::vector<std::vector<u32>> sets;
    for (const SpvInst& in : ops) {
        if (in.op == OP_SET_MESH_OUTPUTS) sets.push_back(in.args);
        if (in.op == OP_STORE) CHECK_MESSAGE((in.args[0] != b.zero && in.args[0] != b.vertices), "a marker OpStore is left");
    }
    CHECK(sets == std::vector<std::vector<u32>>{{b.zero, b.zero}, {b.vertices, b.count}});
    TempDir dir;
    CHECK(spv_valid_words(b.code, dir / "mesh.spv"));
}

TEST_CASE("the fallback and the other stages keep OpUnreachable") {
    CHECK(spv_count(spv_instructions(build(Stage::Mesh, true).code), OP_UNREACHABLE) == 1);
    CHECK(spv_count(spv_instructions(build(Stage::VertexB, false).code), OP_UNREACHABLE) == 1);
}

TEST_CASE("the case starts with the native mesh shader's exit; EmitContext has the marker") {
    const std::string emit = read_repo_file("gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv.cpp");
    const size_t c = must_at(emit, "case IR::AbstractSyntaxNode::Type::Unreachable:");
    const size_t next = emit.find_first_not_of(" \t\r\n", emit.find('\n', c));
    CHECK(emit.compare(next, 53, "if (ctx.stage == Stage::Mesh && !ctx.mesh_fallback) {") == 0);
    CHECK(src_has(read_repo_file("gpu/vk/eden/shader_recompiler/backend/spirv/spirv_emit_context.h"), "bool mesh_zero_outputs_marker{};"));
}
