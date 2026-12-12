// The vertex runtime setup (vk_shader.cpp) and Eden's SetFixedPipelinePointSize: a vertex program that writes no PointSize
// gets the fixed size 1 stored once; one that writes its own keeps it, with no extra store. Both modules validate.
#include "check.h"
#include <array>
#include <optional>
#include <sirit/sirit.h>
using namespace Sirit;
namespace Shader {
namespace IR { enum Attribute { PointSize }; }
struct RuntimeInfo { std::optional<float> fixed_state_point_size; };
}
struct EmitContext : Module {
    Shader::RuntimeInfo runtime_info;
    Id output_point_size;
    Id Const(float f) { return Constant(TypeFloat(32), f); }
};
#include "cut/eden_set_fixed_point_size.inc"

static std::vector<uint32_t> run(bool writes) {
    struct { struct { struct { std::array<bool, 1> stores; } info; } program; } vertex{};
    auto vs = &vertex;
    vs->program.info.stores[0] = writes;
#include "cut/vk_vertex_point_size_setup.inc"
    (void)frt;
    if (writes) CHECK(!vrt.fixed_state_point_size);
    else CHECK(vrt.fixed_state_point_size == 1.0f);
    EmitContext ctx;
    ctx.runtime_info = vrt;
    ctx.AddCapability(spv::Capability::Shader);
    ctx.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
    const Id f32 = ctx.TypeFloat(32), ptr = ctx.TypePointer(spv::StorageClass::Output, f32);
    ctx.output_point_size = ctx.AddGlobalVariable(ptr, spv::StorageClass::Output);
    ctx.Decorate(ctx.output_point_size, spv::Decoration::BuiltIn, spv::BuiltIn::PointSize);
    const Id void_t = ctx.TypeVoid(), main = ctx.OpFunction(void_t, spv::FunctionControlMask::MaskNone, ctx.TypeFunction(void_t));
    ctx.AddLabel();
    if (writes) ctx.OpStore(ctx.output_point_size, ctx.Const(2.0f));
    SetFixedPipelinePointSize(ctx);
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    ctx.AddEntryPoint(spv::ExecutionModel::Vertex, main, "main", ctx.output_point_size);
    auto words = ctx.Assemble();
    unsigned stores = 0;
    for (size_t i = 5; i < words.size(); i += words[i] >> 16) stores += (words[i] & 65535) == 62;
    CHECK(stores == 1);
    return words;
}

TEST_CASE("a missing PointSize write gets the default 1; a shader's own size is kept with no extra store") {
    TempDir dir;
    for (bool writes : {false, true}) {
        CAPTURE(writes);
        auto words = run(writes);
        const std::string path = dir / (writes ? "shader.spv" : "default.spv");
        write_file(path, words.data(), words.size() * 4);
        CHECK(spirv_valid(path));
    }
}
