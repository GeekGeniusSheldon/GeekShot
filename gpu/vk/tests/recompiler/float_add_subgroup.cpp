// RED/ATOM.ADD.F32 without the GPU's float add (spirv_emit_context.cpp, emit_spirv_atomic.cpp): in a compute stage with
// subgroups, invocations take turns entering the compare-exchange loop (one elected caller at a time), each passing its own
// operand and getting its own old value back; without subgroups, in a fragment stage or the mesh fallback, the plain loop
// is called with the original operand. Every module validates.

#include "check.h"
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
static std::vector<u32> build(bool fragment, bool subgroup, bool read, bool mesh) {
    EmitContext ctx{0x00010600};
    ctx.stage = fragment ? Stage::Fragment : Stage::Compute;
    ctx.mesh_fallback = mesh;
    ctx.profile.supported_spirv = 0x00010600;
    ctx.profile.support_descriptor_aliasing = true;
    ctx.profile.supported_subgroup_stages = subgroup ? 0x7F : 0;
    g_result_read = read;
    ctx.AddCapability(spv::Capability::Shader);
    ctx.AddCapability(spv::Capability::VariablePointersStorageBuffer);   // (as DefineStorageBuffers for a program with a float add)
    ctx.AddExtension("SPV_KHR_storage_buffer_storage_class");
    ctx.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
    const Id void_t{ctx.TypeVoid()};
    ctx.U1 = ctx.TypeBool();
    ctx.U32[1] = ctx.TypeInt(32, false);
    ctx.F32[1] = ctx.TypeFloat(32);
    ctx.F32[2] = ctx.TypeVector(ctx.F32[1], 2);
    ctx.u32_zero_value = ctx.Constant(ctx.U32[1], 0u);
    std::vector<Id> interfaces;
    {   // (the u32 view, as DefineSsbos)
        const Id array{ctx.TypeRuntimeArray(ctx.U32[1])};
        ctx.Decorate(array, spv::Decoration::ArrayStride, 4U);
        const Id block{ctx.TypeStruct(array)};
        ctx.Decorate(block, spv::Decoration::Block);
        ctx.MemberDecorate(block, 0, spv::Decoration::Offset, 0U);
        ctx.storage_types.U32.array = ctx.TypePointer(spv::StorageClass::StorageBuffer, block);
        ctx.storage_types.U32.element = ctx.TypePointer(spv::StorageClass::StorageBuffer, ctx.U32[1]);
        const Id var{ctx.AddGlobalVariable(ctx.storage_types.U32.array, spv::StorageClass::StorageBuffer)};
        ctx.Decorate(var, spv::Decoration::Binding, 0U);
        ctx.Decorate(var, spv::Decoration::DescriptorSet, 0U);
        ctx.ssbos[0].U32 = var;
        interfaces.push_back(var);
    }
    Info info{true};
    ctx.define_storage_buffers(info);
    const Id main_id{ctx.OpFunction(void_t, spv::FunctionControlMask::MaskNone, ctx.TypeFunction(void_t))};
    ctx.AddLabel();
    IR::Inst add{};
    Shader::Backend::SPIRV::EmitStorageAtomicAddF32(ctx, IR::Value{0}, IR::Value{8}, ctx.Constant(ctx.F32[1], 1.0f));
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    (void)add;
    // (a compute module whatever the stage the decision was told: the module is only for spirv-val)
    ctx.AddEntryPoint(spv::ExecutionModel::GLCompute, main_id, "main", interfaces);
    ctx.AddExecutionMode(main_id, spv::ExecutionMode::LocalSize, 64u, 1u, 1u);
    return ctx.Assemble();
}

namespace {
enum : u32 { OP_CAPABILITY = 17, OP_ENTRY_POINT = 15, OP_FUNCTION = 54, OP_FUNCTION_PARAMETER = 55, OP_FUNCTION_END = 56,
             OP_FUNCTION_CALL = 57, OP_ATOMIC_COMPARE_EXCHANGE = 230, OP_ELECT = 333, OP_BROADCAST_FIRST = 338,
             OP_GROUP_FADD = 350, OP_LABEL = 248, OP_BRANCH = 249, OP_BRANCH_CONDITIONAL = 250, OP_SWITCH = 251,
             OP_LOOP_MERGE = 246, OP_CONSTANT = 43 };
enum : u32 { CAP_GROUP_NON_UNIFORM = 61, CAP_ARITHMETIC = 63, CAP_BALLOT = 64 };
struct Ins { u32 op; std::vector<u32> args; };
struct Func { std::vector<Ins> ops; std::vector<u32> calls; };

std::vector<Ins> instructions(const std::vector<u32>& w) {
    std::vector<Ins> out;
    for (size_t i = 5; i < w.size();) {
        const u32 n = w[i] >> 16;
        REQUIRE(n > 0);
        out.push_back({w[i] & 0xFFFF, std::vector<u32>(w.begin() + i + 1, w.begin() + i + n)});
        i += n;
    }
    return out;
}

// Each function's ops and the functions it calls; and the entry point's id
std::map<u32, Func> functions(const std::vector<Ins>& ops, u32& entry) {
    std::map<u32, Func> funcs;
    u32 current = 0;
    for (const Ins& in : ops) {
        if (in.op == OP_ENTRY_POINT) entry = in.args[1];
        else if (in.op == OP_FUNCTION) current = in.args[1], funcs[current] = {};
        else if (in.op == OP_FUNCTION_END) current = 0;
        else if (current) {
            funcs[current].ops.push_back(in);
            if (in.op == OP_FUNCTION_CALL) funcs[current].calls.push_back(in.args[2]);
        }
    }
    return funcs;
}

size_t count_op(const std::vector<Ins>& ops, u32 op) {
    size_t n = 0;
    for (const Ins& in : ops) n += in.op == op;
    return n;
}

// serialized: one CAS caller at a time per subgroup; else the plain loop
void check_module(const std::vector<u32>& words, bool serialized) {
    const auto ops = instructions(words);
    u32 entry = 0;
    auto funcs = functions(ops, entry);
    std::set<u32> caps;
    for (const Ins& in : ops) if (in.op == OP_CAPABILITY) caps.insert(in.args[0]);
    REQUIRE_MESSAGE(count_op(ops, OP_ATOMIC_COMPARE_EXCHANGE) == 1, "want the loop's one compare-exchange");
    u32 loop = 0;
    for (auto& [id, f] : funcs) if (count_op(f.ops, OP_ATOMIC_COMPARE_EXCHANGE)) { loop = id; break; }
    if (serialized) {
        CHECK_MESSAGE((count_op(ops, OP_ELECT) == 1 && !count_op(ops, OP_BROADCAST_FIRST) && !count_op(ops, OP_GROUP_FADD) &&
                       caps.count(CAP_GROUP_NON_UNIFORM)), "expected subgroup election without a reduction");
        std::vector<u32> wrappers;
        for (auto& [id, f] : funcs) if (count_op(f.ops, OP_ELECT)) wrappers.push_back(id);
        REQUIRE_MESSAGE((wrappers.size() == 1 && funcs[entry].calls == wrappers && funcs[wrappers[0]].calls == std::vector<u32>{loop}),
                        "CAS loop is not reached through subgroup admission");
        const auto& body = funcs[wrappers[0]].ops;
        std::vector<u32> params;
        std::vector<std::vector<u32>> calls, branches;
        u32 elect = 0;
        for (const Ins& in : body) {
            if (in.op == OP_FUNCTION_PARAMETER) params.push_back(in.args[1]);
            if (in.op == OP_FUNCTION_CALL) calls.push_back(in.args);
            if (in.op == OP_ELECT && !elect) elect = in.args[1];
        }
        for (const Ins& in : body) if (in.op == OP_BRANCH_CONDITIONAL && in.args[0] == elect) branches.push_back(in.args);
        REQUIRE_MESSAGE((params.size() == 3 && calls.size() == 1 &&
                         std::vector<u32>(calls[0].begin() + 3, calls[0].end()) == params && branches.size() == 2 &&
                         count_op(body, OP_LOOP_MERGE)),
                        "election must guard the CAS and loop exit, forwarding each operand");
        u32 label = 0, call_label = 0;
        for (const Ins& in : body) {
            if (in.op == OP_LABEL) label = in.args[0];
            if (in.op == OP_FUNCTION_CALL) call_label = label;
        }
        CHECK_MESSAGE((branches[0][1] == call_label && branches[0][2] != call_label),
                      "CAS is not restricted to the elected invocation");
        return;
    }
    CHECK_MESSAGE((!count_op(ops, OP_ELECT) && !count_op(ops, OP_BROADCAST_FIRST) && !count_op(ops, OP_GROUP_FADD) &&
                   !caps.count(CAP_GROUP_NON_UNIFORM) && !caps.count(CAP_ARITHMETIC) && !caps.count(CAP_BALLOT)),
                  "subgroup operations where the add must be the plain loop");
    const auto& entry_ops = funcs[entry].ops;
    CHECK_MESSAGE((funcs[entry].calls == std::vector<u32>{loop} && !count_op(entry_ops, OP_BRANCH) &&
                   !count_op(entry_ops, OP_BRANCH_CONDITIONAL) && !count_op(entry_ops, OP_SWITCH)),
                  "the entry point does not call the loop unconditionally");
    // OpConstant operands are result type, result id, literal bits. The original 1.0 operand must reach the loop
    // directly, without a reduction or any other transformation.
    std::set<u32> one;
    for (const Ins& in : ops) if (in.op == OP_CONSTANT && in.args.size() == 3 && in.args[2] == 0x3f800000) one.insert(in.args[1]);
    std::vector<std::vector<u32>> calls;
    for (const Ins& in : entry_ops) if (in.op == OP_FUNCTION_CALL) calls.push_back(in.args);
    CHECK_MESSAGE((calls.size() == 1 && calls[0].size() == 6 && one.count(calls[0][4])),
                  "the original operand does not reach the CAS loop");
}
}  // namespace

TEST_CASE("subgroup admission preserves each operand and reduces CAS contention") {
    TempDir dir;
    struct Case { const char* name; bool fragment, subgroup, read, mesh; };
    for (const Case& c : {Case{"RED", false, true, false, false}, Case{"ATOM", false, true, true, false},
                          Case{"RED, no subgroup", false, false, false, false}, Case{"RED in a fragment stage", true, true, false, false},
                          Case{"RED mesh fallback", false, true, false, true}}) {
        CAPTURE(c.name);
        const auto words = build(c.fragment, c.subgroup, c.read, c.mesh);
        check_module(words, !c.fragment && c.subgroup && !c.mesh);
        const std::string spv = dir / "module.spv";
        write_file(spv, words.data(), words.size() * 4);
        CHECK(spirv_valid(spv));
    }
}
