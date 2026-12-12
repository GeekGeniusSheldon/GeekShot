// emit_spirv.cpp's DrawParameters capability block over every input/profile combination (64 modules): each validates, so
// the capability and extension are there whenever a BaseInstance, BaseVertex or DrawIndex input is.
#include "check.h"
#include <array>
#include <sirit/sirit.h>
namespace IR { enum Attribute { InstanceId, VertexId, BaseInstance, BaseVertex, DrawID }; }
static std::vector<uint32_t> program(unsigned mask, bool supported) {
    using namespace Sirit;
    // (EmitContext's own members the block reads: a task program's DrawIndex, and the mesh fallback (compute) that has none;
    // both off here, as for every vertex program)
    struct Ctx : Module { using Module::Module; bool wants_mesh_first{}, mesh_fallback{}; } ctx{0x00010600};
    ctx.AddCapability(spv::Capability::Shader);
    ctx.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
    struct { bool support_vertex_instance_id; } profile{supported};
    struct { std::array<bool, 5> loads; } info{};
    for (unsigned i = 0; i < 5; i++) info.loads[i] = (mask >> i) & 1;
#include "cut/eden_draw_parameters.inc"
    const Id u32 = ctx.TypeUInt(32), ptr = ctx.TypePointer(spv::StorageClass::Input, u32), void_t = ctx.TypeVoid();
    std::vector<Id> inputs;
    auto input = [&](spv::BuiltIn builtin) {
        Id v = ctx.AddGlobalVariable(ptr, spv::StorageClass::Input);
        ctx.Decorate(v, spv::Decoration::BuiltIn, builtin);
        inputs.push_back(v);
    };
    // DefineInputs emits these directly, or synthesizes Base* for Vulkan's Instance/VertexIndex path.
    if (info.loads[IR::BaseInstance] || (!supported && info.loads[IR::InstanceId])) input(spv::BuiltIn::BaseInstance);
    if (info.loads[IR::BaseVertex] || (!supported && info.loads[IR::VertexId])) input(spv::BuiltIn::BaseVertex);
    if (info.loads[IR::DrawID]) input(spv::BuiltIn::DrawIndex);
    const Id main = ctx.OpFunction(void_t, spv::FunctionControlMask::MaskNone, ctx.TypeFunction(void_t));
    ctx.AddLabel();
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    ctx.AddEntryPoint(spv::ExecutionModel::Vertex, main, "main", inputs);
    return ctx.Assemble();
}

TEST_CASE("64 draw-parameter input/profile combinations validate") {
    TempDir dir;
    for (unsigned support = 0; support < 2; support++)
        for (unsigned mask = 0; mask < 32; mask++) {
            CAPTURE(support);
            CAPTURE(mask);
            auto code = program(mask, support != 0);
            const std::string name = dir / (std::to_string(support * 32 + mask) + ".spv");
            write_file(name, code.data(), code.size() * 4);
            CHECK(spirv_valid(name));
        }
}
