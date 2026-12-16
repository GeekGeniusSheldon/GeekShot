// A float add to a storage buffer is one OpAtomicFAddEXT where the GPU has VK_EXT_shader_atomic_float's
// shaderBufferFloat32AtomicAdd and it is wanted, and the compare-exchange loop elsewhere: every loop gives up after
// CAS_LOOP_MAX_TRIES (issue 17), losing adds where many invocations hit one word. The back end's decision, loop and add
// (the cuts float_add_subgroup uses), the global-address fallback, the device's half and the program cache's stamp.
#include "check.h"
#include "spirv_words.h"
#include "text_checks.h"
#include <array>
#include <map>
#include <set>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>
#include <sirit/sirit.h>
#include "shader_recompiler/profile.h"
#include "shader_recompiler/stage.h"
using Sirit::Id;
using Shader::Stage;
struct NotImplementedException : std::runtime_error {
    template <typename... A> explicit NotImplementedException(const char* what, A&&...) : std::runtime_error(what) {}
};
static bool g_result_read = false;   // (the add's result read: ATOM; not read: RED)
namespace IR {
struct Value {   // (immediate binding and offset only: what the fixture's one add uses)
    u32 value;
    bool IsImmediate() const { return true; }
    u32 U32() const { return value; }
};
struct Inst {
    bool HasUses() const { return g_result_read; }
};
}
enum class Operation { Increment, Decrement, FPAdd, FPMin, FPMax };
struct StorageTypeDefinition { Id array{}; Id element{}; };
struct StorageTypes { StorageTypeDefinition U32, F32; };
struct StorageDefinitions { Id U32{}; Id F32{}; };
struct Info { bool uses_atomic_f32_add{}; };
struct EmitContext : Sirit::Module {
    using Sirit::Module::Module;
    Shader::Profile profile{};
    Stage stage{Stage::Compute};
    bool mesh_fallback{};
    Id U1{};
    std::array<Id, 5> U32{}, F32{};
    Id u32_zero_value{};
    bool uses_explicit_workgroup_layout{};
    Id shared_memory_u32{};
    StorageTypes storage_types{};
    std::array<StorageDefinitions, 1> ssbos{};
    Id f32_add_cas{};
    Id f32_red_cas{};
    std::unordered_map<u32, Id> cas_operations;
    struct SegArg { Id type; Id value; };
    bool StorageThroughHelper(const IR::Value&) const { return false; }   // (no segmented or guarded storage here)   // (MslArrayPtr: CasLoopHere's loops)
    bool native_f32_add{};
    Id Const(u32 value) { return Constant(U32[1], value); }
    Id Def(const IR::Value&) { return u32_zero_value; }
    void define_storage_buffers(const Info& info);
};
namespace {
#include "cut/fadd_cas.inc"
}
void EmitContext::define_storage_buffers(const Info& info) {
#include "cut/fadd_storage.inc"
}
namespace Shader::Backend::SPIRV {
inline bool frag_nan_guard = false;
// (the segmented storage paths, emit_spirv_atomic.cpp: never taken here)
static Id SegmentedAtomic(EmitContext&, const IR::Value&, const IR::Value&, const StorageTypeDefinition&, Id StorageDefinitions::*, size_t,
                          std::string_view, Id, std::initializer_list<EmitContext::SegArg>,
                          std::function<Id(EmitContext&, Id, std::span<const Id>)>) { return {}; }
static Id SegmentedCasLoop(EmitContext&, const IR::Value&, const IR::Value&, std::string_view, Id, Id, Id) { return {}; }   // (mma_layout.h: RX_VK_NAN_GUARD, off in this check)
static Id IsNan(EmitContext& ctx, Id value, u32) { return ctx.OpIsNan(ctx.U1, value); }   // (the NaN guard's test: off in this check)
#include "cut/fadd_atomic.inc"
}

// The add of 1.0 to a word, made with the device's float add or without it, and with descriptor aliasing or without
static std::vector<u32> build(bool device_add, bool aliasing, bool& native) {
    EmitContext ctx{0x00010600};
    ctx.profile.supported_spirv = 0x00010600;
    ctx.profile.support_float32_atomic_add = device_add;
    ctx.profile.support_descriptor_aliasing = aliasing;
    ctx.AddCapability(spv::Capability::Shader);
    ctx.AddCapability(spv::Capability::VariablePointersStorageBuffer);
    ctx.AddExtension("SPV_KHR_storage_buffer_storage_class");
    ctx.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
    const Id void_t{ctx.TypeVoid()};
    ctx.U1 = ctx.TypeBool();
    ctx.U32[1] = ctx.TypeInt(32, false);
    ctx.F32[1] = ctx.TypeFloat(32);
    ctx.F32[2] = ctx.TypeVector(ctx.F32[1], 2);
    ctx.u32_zero_value = ctx.Constant(ctx.U32[1], 0u);
    std::vector<Id> interfaces;
    const auto view = [&](StorageTypeDefinition& def, Id StorageDefinitions::*member, Id element) {   // (as DefineSsbos)
        const Id array{ctx.TypeRuntimeArray(element)};
        ctx.Decorate(array, spv::Decoration::ArrayStride, 4U);
        const Id block{ctx.TypeStruct(array)};
        ctx.Decorate(block, spv::Decoration::Block);
        ctx.MemberDecorate(block, 0, spv::Decoration::Offset, 0U);
        def.array = ctx.TypePointer(spv::StorageClass::StorageBuffer, block);
        def.element = ctx.TypePointer(spv::StorageClass::StorageBuffer, element);
        const Id var{ctx.AddGlobalVariable(def.array, spv::StorageClass::StorageBuffer)};
        ctx.Decorate(var, spv::Decoration::Binding, 0U);
        ctx.Decorate(var, spv::Decoration::DescriptorSet, 0U);
        ctx.ssbos[0].*member = var;
        interfaces.push_back(var);
    };
    view(ctx.storage_types.U32, &StorageDefinitions::U32, ctx.U32[1]);
    Info info{true};
    ctx.define_storage_buffers(info);
    if (ctx.native_f32_add) view(ctx.storage_types.F32, &StorageDefinitions::F32, ctx.F32[1]);   // (used_types |= F32)
    native = ctx.native_f32_add;
    const Id main_id{ctx.OpFunction(void_t, spv::FunctionControlMask::MaskNone, ctx.TypeFunction(void_t))};
    ctx.AddLabel();
    Shader::Backend::SPIRV::EmitStorageAtomicAddF32(ctx, IR::Value{0}, IR::Value{8}, ctx.Constant(ctx.F32[1], 1.0f));
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    ctx.AddEntryPoint(spv::ExecutionModel::GLCompute, main_id, "main", interfaces);
    ctx.AddExecutionMode(main_id, spv::ExecutionMode::LocalSize, 64u, 1u, 1u);
    return ctx.Assemble();
}

TEST_CASE("a float add is one OpAtomicFAddEXT with the device's float add, the compare-exchange loop otherwise") {
    enum : u32 { OP_EXTENSION = 10, OP_CAPABILITY = 17, OP_CAS = 230, OP_FADD = 6035, CAP_FLOAT32_ADD = 6033 };
    TempDir dir;
    struct Case { const char* name; bool device_add, aliasing, native; };
    for (const Case& c : {Case{"native", true, true, true}, Case{"loop", false, true, false}, Case{"no aliasing", true, false, false}}) {
        CAPTURE(c.name);
        bool native = false;
        const auto words = build(c.device_add, c.aliasing, native);
        CHECK(native == c.native);
        const auto ops = spv_instructions(words);
        bool capability = false, extension = false;
        for (const SpvInst& in : ops) {
            if (in.op == OP_CAPABILITY && in.args == std::vector<u32>{CAP_FLOAT32_ADD}) capability = true;
            if (in.op == OP_EXTENSION &&
                std::string(reinterpret_cast<const char*>(in.args.data()), in.args.size() * 4).find("SPV_EXT_shader_atomic_float_add") != std::string::npos)
                extension = true;
        }
        if (c.native) {
            CHECK(spv_count(ops, OP_FADD) == 1);
            CHECK(spv_count(ops, OP_CAS) == 0);
            CHECK(capability);
            CHECK(extension);
        } else {
            CHECK(spv_count(ops, OP_FADD) == 0);
            CHECK(spv_count(ops, OP_CAS) > 0);
            CHECK(spv_count(ops, 333) == 1);   // (OpGroupNonUniformElect: a compute stage with subgroups takes turns, float_add_subgroup)
            CHECK(!capability);
            CHECK(!extension);
        }
        CHECK(spv_valid_words(words, dir / "module.spv"));
    }
}

TEST_CASE("the decision, the global-address fallback, the device and the program cache follow") {
    const std::string context = read_repo_file("gpu/vk/eden/shader_recompiler/backend/spirv/spirv_emit_context.cpp");
    const std::string storage = must_block(context, "void EmitContext::DefineStorageBuffers(");
    const size_t decide = storage.find("native_f32_add = ");
    CHECK_MESSAGE((decide != std::string::npos && decide < must_at(storage, "if (info.storage_buffers_descriptors.empty())")),
                  "native_f32_add is not decided before the early return (the global-address fallback reads it too)");
    CHECK(src_has(storage, "if (native_f32_add) {\n        used_types |= IR::Type::F32;"));
    const size_t start = must_at(context, "atomic_global_add_f32_func = func;");
    const size_t from = context.rfind("if (info.stores_global_memory)", start);
    REQUIRE(from != std::string::npos);
    const std::string fallback = context.substr(from, start - from);
    for (const char* piece : {"define_body(&StorageDefinitions::F32", "OpAtomicFAddEXT(F32[1]", "native_add(psb_member(F32[1], target))"})
        CHECK_MESSAGE(src_has(fallback, piece), "the global-address float add fallback: no ", piece);
    CHECK(src_has(must_block(context, "const auto struct_pointer_of{"), "if (m == &StorageDefinitions::F32) return storage_types.F32.array;"));

    const std::string device = must_block(read_repo_file("gpu/vk/vk_main.cpp"), "bool create_device() {");
    for (const char* piece : {
             "#ifdef _WIN32\n    constexpr bool fadd_windows = true;\n#else\n    constexpr bool fadd_windows = false;\n#endif",
             "if (fadd_wanted) optional(VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME, atomic_float);",
             "setting_choice(settings_start().native_float_add)",
             "const bool fadd_wanted = native_fadd_wanted(fadd_env, fadd_driver.driverID, dev.props.deviceID, dev.props.driverVersion, fadd_windows);",
             "        p2.pNext = &fadd_driver;\n        vkGetPhysicalDeviceProperties2(dev.physical, &p2);\n    }\n",
             "if (atomic_float) *tail = &afloat, tail = &afloat.pNext;",
             "dev.float_atomic_add = atomic_float && afloat.shaderBufferFloat32AtomicAdd;",
             "afloat = VkPhysicalDeviceShaderAtomicFloatFeaturesEXT{",
             "afloat.shaderBufferFloat32AtomicAdd = dev.float_atomic_add ? VK_TRUE : VK_FALSE;"})
        CHECK_MESSAGE(src_has(device, piece), "create_device: no ", piece);
    CHECK(must_at(device, "p2.pNext = &fadd_driver;") < must_at(device, "const bool fadd_wanted = native_fadd_wanted("));
    const size_t query = must_at(device, "vkGetPhysicalDeviceFeatures2(dev.physical, &f);"), reset = must_at(device, "afloat = VkPhysicalDevice");
    CHECK(must_at(device, "*tail = &afloat") < query);
    CHECK(query < reset);
    CHECK(reset < must_at(device, "vkCreateDevice("));

    const std::string shader = read_repo_file("gpu/vk/vk_shader.cpp");
    const size_t p0 = must_at(shader, "Shader::Profile make_profile()");
    CHECK(src_has(shader.substr(p0, must_at(shader, "Shader::HostTranslateInfo host_info()") - p0), "p.support_float32_atomic_add = dev.float_atomic_add;"));
    // (the program cache's stamp holds translator_stamp's, which says what the translator is told)
    const std::string progcache = read_repo_file("gpu/vk/vk_progcache.cpp");
    CHECK(src_has(must_block(progcache, "uint64_t program_cache_stamp() {"), "program_cache_stamp_of(program_cache_format())"));
    CHECK(src_has(must_block(progcache, "uint64_t program_cache_stamp_of(uint32_t format) {"), "translator_stamp()"));
    const std::string stamp = shader.substr(must_at(shader, "uint64_t translator_stamp() {"));
    CHECK_MESSAGE(src_has(stamp.substr(0, must_at(stamp, "return h;")), "profile().support_float32_atomic_add"),
                  "programs made with OpAtomicFAddEXT stay in the program cache for a GPU without it");
}
