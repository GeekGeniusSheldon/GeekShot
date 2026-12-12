// The stand-in world of the WMMA16 checks (wmma16_spirv_val.cpp, wmma16_zero_c_kchain.cpp): a small IR, a Profile and an
// EmitContext over Sirit with the fields Wmma16Fits, DefineWmma16MatrixFunction, DefineWmma16PairFunction and
// EmitMatrixMulAddF16Fused (emit_spirv_warp.cpp, cut as wmma16_functions) read. Include it, then the cut, then close the
// namespace. WMMA16_RESOLVE_IDENTITY: Value::Resolve sees through an Identity.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <list>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <sirit/sirit.h>
#include "shader_recompiler/backend/spirv/mma_layout.h"

namespace Shader::Backend::SPIRV {
using Sirit::Id;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
enum class Stage { Compute, Fragment };
namespace IR {
enum class Opcode { Input, MatrixMulAddF16, CompositeExtractU32x2, CompositeConstructU32x2, CompositeConstructU32x4,
    Identity, Barrier, WorkgroupMemoryBarrier, DeviceMemoryBarrier };
struct Inst;
struct Value {
    IR::Inst* inst{};
    u32 immediate{};
    bool is_immediate{};
    Value() = default;
    Value(IR::Inst* i) : inst(i) {}
    Value(u32 v) : immediate(v), is_immediate(true) {}
    Value Resolve() const;
    bool IsImmediate() const { return is_immediate; }
    bool IsEmpty() const { return !is_immediate && !inst; }
    u32 U32() const { return immediate; }
    IR::Inst* Inst() const { return inst; }
};
struct Inst {
    Opcode op;
    std::vector<Value> args;
    Id definition{};
    Opcode GetOpcode() const { return op; }
    size_t NumArgs() const { return args.size(); }
    Value Arg(size_t i) const { return args.at(i); }
    void SetDefinition(Id id) { definition = id; }
};
inline Value Value::Resolve() const {
#ifdef WMMA16_RESOLVE_IDENTITY   // (wmma16_zero_c_kchain's IR: an Identity resolves to its argument)
    if (!is_immediate && inst && inst->op == Opcode::Identity) return inst->args.at(0).Resolve();
#endif
    return *this;
}
struct Block {
    std::list<Inst> instructions;
    auto& Instructions() { return instructions; }
    Inst* Add(Opcode op, std::initializer_list<Value> args = {}) {
        instructions.push_back({op, args});
        return &instructions.back();
    }
};
struct Program {   // (what Wmma16Fits and DefineWmma16MatrixFunction read)
    Stage stage = Stage::Compute;
    std::array<u32, 3> workgroup_size{128, 1, 1};
    u32 shared_memory_size{};
    struct { bool uses_int8{}, uses_int16{}; } info;
    std::vector<Block*> blocks;
};
}
struct Profile {
    bool support_explicit_workgroup_layout{}, support_workgroup_layout_8bit_access{}, support_workgroup_layout_16bit_access{};
    bool warp_size_potentially_larger_than_guest{};
    u32 max_subgroup_size = 32;
};
struct EmitContext : Sirit::Module {
    using Sirit::Module::Module;
    std::array<Id, 5> U32{}, F16{};
    Id u32_zero_value{};
    Id subgroup_local_invocation_id{};
    Id wmma16_function{};
    bool uses_explicit_workgroup_layout{};
    Profile profile;
    std::vector<Id> interfaces;
    struct Wmma16Step {
        enum class Kind { Skip, Single, Pair, PairZeroC, QuadZeroC, PairK2ZeroC };
        Kind kind{Kind::Single};
        IR::Inst *m0{}, *m1{}, *m2{}, *m3{};
        std::vector<IR::Inst*> deferred_extracts;
    };
    struct {
        bool active{};
        Id pair_fn{};
        Id pair_zero_c_fn{};
        Id quad_zero_c_fn{};
        Id quad_ret_type{};
        Id pair_k2_zero_c_fn{};
        std::unordered_map<const IR::Inst*, Wmma16Step> steps;
        std::unordered_set<const IR::Inst*> skip_insts;
    } wmma16_fused;
    Id Const(u32 value) { return Constant(U32[1], value); }
    Id Def(IR::Value value) { return value.IsImmediate() ? Const(value.U32()) : value.Inst()->definition; }
};
Id EmitMatrixMulAddF16(EmitContext& ctx, Id a, Id b, Id c) {
    return ctx.OpFunctionCall(ctx.U32[2], ctx.wmma16_function, a, b, c);
}
