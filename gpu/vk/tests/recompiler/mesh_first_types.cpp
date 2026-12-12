// The first-task setup (RX_VK_MESH_FIRST, spirv_emit_context.cpp) makes the 64-bit address type it needs, and its Int64
// capability, before the push block that uses it; only for a native task stage with unified descriptors and Int64.
#include <array>
#include <cstdint>
#include <stdexcept>
#include <sirit/sirit.h>
#include "check.h"
#include "gpu/vk/compat/longshot_env.h"

using Sirit::Id;
enum class Stage { Task, Compute };
struct Program { struct { bool uses_global_memory = false; } info; };
struct EmitContext;
Id DefineInput(EmitContext&, Id, bool, spv::BuiltIn);
struct EmitContext : Sirit::Module {
    struct { bool unified_descriptor_binding = true, support_int64 = true; } profile;
    struct { bool mesh_fallback = false; } runtime_info;
    Stage stage = Stage::Task;
    std::array<Id, 2> U32{};
    Id U64{}, draw_index{}, mesh_first_block_pointer{}, mesh_first_member_pointer{};
    bool wants_mesh_first = false, wants_guest_pages = false;
    unsigned pushes = 0;
    EmitContext(bool had64) : Module(0x00010600) {
        AddCapability(spv::Capability::Shader);
        U32[1] = TypeUInt(32);
        if (had64) { AddCapability(spv::Capability::Int64); U64 = TypeUInt(64); }
    }
    void DefineRescalingInputPushConstant() {
        if (!Sirit::ValidId(U64)) throw std::runtime_error("first-task push block requires an initialized Int64 type");
        TypeStruct(U64);
        ++pushes;
    }
    void Enable(const Program& program) {
        (void)program;
#include "cut/mesh_first_setup.inc"
    }
};
// (the input's declaration does not matter to the types: a valid id without an interface)
Id DefineInput(EmitContext& ctx, Id type, bool, spv::BuiltIn) { return ctx.Constant(type, 0U); }

TEST_CASE("the first-task setup makes its 64-bit type and capability") {
    for (const char* env : {static_cast<const char*>(nullptr), "1"}) {
        ScopedEnv first("RX_VK_MESH_FIRST", env);
        const bool requested = env_on("RX_VK_MESH_FIRST");
        CHECK(requested == (env != nullptr));
        for (unsigned i = 0; i < 6; i++) {
            CAPTURE(env); CAPTURE(i);   // (1: Int64 there before; 2 a compute stage; 3 no unified binding; 4 no Int64; 5 the fallback)
            EmitContext ctx{i == 1};
            const Id before = ctx.U64;
            if (i == 2) ctx.stage = Stage::Compute;
            if (i == 3) ctx.profile.unified_descriptor_binding = false;
            if (i == 4) ctx.profile.support_int64 = false;
            if (i == 5) ctx.runtime_info.mesh_fallback = true;
            REQUIRE_NOTHROW(ctx.Enable(Program{}));
            const bool enabled = requested && i < 2;
            CHECK(ctx.wants_mesh_first == enabled);
            CHECK(ctx.pushes == (enabled ? 1u : 0u));
            if (enabled) CHECK(Sirit::ValidId(ctx.U64));
            if (i == 1) CHECK(ctx.U64.value == before.value);
            if (!enabled && i != 1) CHECK(!Sirit::ValidId(ctx.U64));
            const auto words = ctx.Assemble();
            bool capability = false;
            for (size_t at = 5; at < words.size(); at += words[at] >> 16)
                if ((words[at] & 65535) == unsigned(spv::Op::OpCapability) && words[at + 1] == unsigned(spv::Capability::Int64))
                    capability = true;
            CHECK(capability == (enabled || i == 1));
        }
    }
}
