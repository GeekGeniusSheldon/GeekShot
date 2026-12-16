// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <bit>

#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/backend/spirv/emit_spirv_instructions.h"
#include "shader_recompiler/backend/spirv/mma_layout.h"
#include "shader_recompiler/backend/spirv/spirv_emit_context.h"

namespace Shader::Backend::SPIRV {
namespace {
Id SharedPointer(EmitContext& ctx, Id offset, u32 index_offset = 0) {
    const Id shift_id{ctx.Const(2U)};
    Id index{ctx.OpShiftRightArithmetic(ctx.U32[1], offset, shift_id)};
    if (index_offset > 0) {
        index = ctx.OpIAdd(ctx.U32[1], index, ctx.Const(index_offset));
    }
    return ctx.uses_explicit_workgroup_layout
               ? ctx.OpAccessChain(ctx.shared_u32, ctx.shared_memory_u32, ctx.u32_zero_value, index)
               : ctx.OpAccessChain(ctx.shared_u32, ctx.shared_memory_u32, index);
}

Id StorageIndex(EmitContext& ctx, const IR::Value& offset, size_t element_size) {
    if (offset.IsImmediate()) {
        const u32 imm_offset{static_cast<u32>(offset.U32() / element_size)};
        return ctx.Const(imm_offset);
    }
    const u32 shift{static_cast<u32>(std::countr_zero(element_size))};
    const Id index{ctx.Def(offset)};
    if (shift == 0) {
        return index;
    }
    const Id shift_id{ctx.Const(shift)};
    return ctx.OpShiftRightLogical(ctx.U32[1], index, shift_id);
}

Id StoragePointer(EmitContext& ctx, const StorageTypeDefinition& type_def,
                  Id StorageDefinitions::*member_ptr, const IR::Value& binding,
                  const IR::Value& offset, size_t element_size) {
    if (!binding.IsImmediate()) {
        throw NotImplementedException("Dynamic storage buffer indexing");
    }
    const Id ssbo{ctx.ssbos[binding.U32()].*member_ptr};
    const Id index{StorageIndex(ctx, offset, element_size)};
    return ctx.OpAccessChain(type_def.element, ssbo, ctx.u32_zero_value, index);
}

std::pair<Id, Id> AtomicArgs(EmitContext& ctx) {
    const Id scope{ctx.Const(static_cast<u32>(spv::Scope::Device))};
    const Id semantics{ctx.u32_zero_value};
    return {scope, semantics};
}

Id SharedAtomicU32(EmitContext& ctx, Id offset, Id value,
                   Id (Sirit::Module::*atomic_func)(Id, Id, Id, Id, Id)) {
    const Id pointer{SharedPointer(ctx, offset)};
    const auto [scope, semantics]{AtomicArgs(ctx)};
    return (ctx.*atomic_func)(ctx.U32[1], pointer, scope, semantics, value);
}

// (longshot) The name of a non-atomic fallback's operation, for its segmented helper's key
std::string_view NonAtomicName(Id (Sirit::Module::*non_atomic_func)(Id, Id, Id)) {
    if (non_atomic_func == &Sirit::Module::OpIAdd) return "iadd";
    if (non_atomic_func == &Sirit::Module::OpSMin) return "smin";
    if (non_atomic_func == &Sirit::Module::OpUMin) return "umin";
    if (non_atomic_func == &Sirit::Module::OpSMax) return "smax";
    if (non_atomic_func == &Sirit::Module::OpUMax) return "umax";
    if (non_atomic_func == &Sirit::Module::OpBitwiseAnd) return "and";
    if (non_atomic_func == &Sirit::Module::OpBitwiseOr) return "or";
    if (non_atomic_func == &Sirit::Module::OpBitwiseXor) return "xor";
    throw LogicError("A storage operation with no name for a segmented helper");
}

// (longshot) A storage buffer bound as pieces (RuntimeInfo::segmented): the access in a helper that finds the piece, its
// pointer made there as StoragePointer makes it in the buffer bound whole
Id SegmentedAtomic(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset, const StorageTypeDefinition& type_def,
                   Id StorageDefinitions::*member_ptr, size_t element_size, std::string_view op, Id result_type,
                   std::initializer_list<EmitContext::SegArg> args,
                   std::function<Id(EmitContext&, Id pointer, std::span<const Id> params)> access) {
    const Id element{type_def.element};
    return ctx.SegmentedStorageCall(
        binding.U32(), type_def, member_ptr, op, result_type, StorageIndex(ctx, offset, element_size), args,
        [element, access = std::move(access)](EmitContext& c, const EmitContext::SegPiece& piece, std::span<const Id> params) {
            return access(c, c.OpAccessChain(element, piece.pointer, c.u32_zero_value, piece.index), params);
        });
}

// (longshot) the same for an operation through one of the compare-exchange loop functions (CasLoop), which take the index and
// the buffer: the piece's block and the index in it. (MslArrayPtr) A descriptor bound as pieces has the loop written out in its
// piece instead (CasLoopHere): a piece is an element of a storage buffer array, which SPIRV-Cross's MSL cannot pass to a function
// (reports/2026-11-14-msl-arrayptr.md). One bound whole (NullShader's guarded helper) still passes its block
Id SegmentedCasLoop(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset, std::string_view op, Id type,
                    Id value, Id function) {
    const bool here{ctx.IsSegmentedStorage(binding)};
    return ctx.SegmentedStorageCall(
        binding.U32(), ctx.storage_types.U32, &StorageDefinitions::U32, op, type, StorageIndex(ctx, offset, sizeof(u32)),
        {{type, value}}, [type, function, here](EmitContext& c, const EmitContext::SegPiece& piece, std::span<const Id> params) {
            return here ? c.CasLoopHere(function, type, params[0], piece.pointer, piece.index)
                        : c.OpFunctionCall(type, function, piece.index, params[0], piece.pointer);
        }, here);
}

Id StorageAtomicU32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset, Id value,
                    Id (Sirit::Module::*atomic_func)(Id, Id, Id, Id, Id)) {
    if (ctx.StorageThroughHelper(binding)) {   // (longshot: bound as pieces; NullShader: or guarded)
        return SegmentedAtomic(ctx, binding, offset, ctx.storage_types.U32, &StorageDefinitions::U32, sizeof(u32),
                               fmt::format("atomic_{}", EmitContext::AtomicOpName(atomic_func)), ctx.U32[1],
                               {{ctx.U32[1], value}}, [atomic_func](EmitContext& c, Id pointer, std::span<const Id> params) {
                                   const auto [scope, semantics]{AtomicArgs(c)};
                                   return (c.*atomic_func)(c.U32[1], pointer, scope, semantics, params[0]);
                               });
    }
    const Id pointer{StoragePointer(ctx, ctx.storage_types.U32, &StorageDefinitions::U32, binding,
                                    offset, sizeof(u32))};
    const auto [scope, semantics]{AtomicArgs(ctx)};
    return (ctx.*atomic_func)(ctx.U32[1], pointer, scope, semantics, value);
}

Id StorageAtomicU64(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset, Id value,
                    Id (Sirit::Module::*atomic_func)(Id, Id, Id, Id, Id),
                    Id (Sirit::Module::*non_atomic_func)(Id, Id, Id)) {
    if (!ctx.profile.support_descriptor_aliasing) {
        LOG_WARNING(Shader_SPIRV, "Descriptor aliasing not supported, this cannot be atomic.");
        return ctx.ConstantNull(ctx.U64);
    }

    if (ctx.profile.support_int64_atomics) {
        if (ctx.StorageThroughHelper(binding)) {
            return SegmentedAtomic(ctx, binding, offset, ctx.storage_types.U64, &StorageDefinitions::U64, sizeof(u64),
                                   fmt::format("atomic64_{}", EmitContext::AtomicOpName(atomic_func)), ctx.U64,
                                   {{ctx.U64, value}}, [atomic_func](EmitContext& c, Id pointer, std::span<const Id> params) {
                                       const auto [scope, semantics]{AtomicArgs(c)};
                                       return (c.*atomic_func)(c.U64, pointer, scope, semantics, params[0]);
                                   });
        }
        const Id pointer{StoragePointer(ctx, ctx.storage_types.U64, &StorageDefinitions::U64,
                                        binding, offset, sizeof(u64))};
        const auto [scope, semantics]{AtomicArgs(ctx)};
        return (ctx.*atomic_func)(ctx.U64, pointer, scope, semantics, value);
    }
    LOG_WARNING(Shader_SPIRV, "Int64 atomics not supported, fallback to non-atomic");
    const auto fallback{[non_atomic_func](EmitContext& c, Id pointer, Id operand) {
        const Id original_value{c.OpBitcast(c.U64, c.OpLoad(c.U32[2], pointer))};
        const Id result{(c.*non_atomic_func)(c.U64, operand, original_value)};
        c.OpStore(pointer, c.OpBitcast(c.U32[2], result));
        return original_value;
    }};
    if (ctx.StorageThroughHelper(binding)) {
        return SegmentedAtomic(ctx, binding, offset, ctx.storage_types.U32x2, &StorageDefinitions::U32x2, sizeof(u32[2]),
                               fmt::format("nonatomic64_{}", NonAtomicName(non_atomic_func)), ctx.U64, {{ctx.U64, value}},
                               [fallback](EmitContext& c, Id pointer, std::span<const Id> params) {
                                   return fallback(c, pointer, params[0]);
                               });
    }
    const Id pointer{StoragePointer(ctx, ctx.storage_types.U32x2, &StorageDefinitions::U32x2,
                                    binding, offset, sizeof(u32[2]))};
    return fallback(ctx, pointer, value);
}

Id StorageAtomicU32x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset, Id value,
                      Id (Sirit::Module::*non_atomic_func)(Id, Id, Id)) {
    if (!ctx.profile.support_descriptor_aliasing) {
        LOG_WARNING(Shader_SPIRV, "Descriptor aliasing not supported, this cannot be atomic.");
        return ctx.ConstantNull(ctx.U32[2]);
    }

    LOG_WARNING(Shader_SPIRV, "Int64 atomics not supported, fallback to non-atomic");
    const auto fallback{[non_atomic_func](EmitContext& c, Id pointer, Id operand) {
        const Id original_value{c.OpLoad(c.U32[2], pointer)};
        const Id result{(c.*non_atomic_func)(c.U32[2], operand, original_value)};
        c.OpStore(pointer, result);
        return original_value;
    }};
    if (ctx.StorageThroughHelper(binding)) {
        return SegmentedAtomic(ctx, binding, offset, ctx.storage_types.U32x2, &StorageDefinitions::U32x2, sizeof(u32[2]),
                               fmt::format("nonatomic32x2_{}", NonAtomicName(non_atomic_func)), ctx.U32[2],
                               {{ctx.U32[2], value}}, [fallback](EmitContext& c, Id pointer, std::span<const Id> params) {
                                   return fallback(c, pointer, params[0]);
                               });
    }
    const Id pointer{StoragePointer(ctx, ctx.storage_types.U32x2, &StorageDefinitions::U32x2,
                                    binding, offset, sizeof(u32[2]))};
    return fallback(ctx, pointer, value);
}
} // Anonymous namespace

Id EmitSharedAtomicIAdd32(EmitContext& ctx, Id offset, Id value) {
    return SharedAtomicU32(ctx, offset, value, &Sirit::Module::OpAtomicIAdd);
}

Id EmitSharedAtomicSMin32(EmitContext& ctx, Id offset, Id value) {
    return SharedAtomicU32(ctx, offset, value, &Sirit::Module::OpAtomicSMin);
}

Id EmitSharedAtomicUMin32(EmitContext& ctx, Id offset, Id value) {
    return SharedAtomicU32(ctx, offset, value, &Sirit::Module::OpAtomicUMin);
}

Id EmitSharedAtomicSMax32(EmitContext& ctx, Id offset, Id value) {
    return SharedAtomicU32(ctx, offset, value, &Sirit::Module::OpAtomicSMax);
}

Id EmitSharedAtomicUMax32(EmitContext& ctx, Id offset, Id value) {
    return SharedAtomicU32(ctx, offset, value, &Sirit::Module::OpAtomicUMax);
}

Id EmitSharedAtomicInc32(EmitContext& ctx, Id offset, Id value) {
    const Id shift_id{ctx.Const(2U)};
    const Id index{ctx.OpShiftRightArithmetic(ctx.U32[1], offset, shift_id)};
    return ctx.OpFunctionCall(ctx.U32[1], ctx.increment_cas_shared, index, value);
}

Id EmitSharedAtomicDec32(EmitContext& ctx, Id offset, Id value) {
    const Id shift_id{ctx.Const(2U)};
    const Id index{ctx.OpShiftRightArithmetic(ctx.U32[1], offset, shift_id)};
    return ctx.OpFunctionCall(ctx.U32[1], ctx.decrement_cas_shared, index, value);
}

Id EmitSharedAtomicAnd32(EmitContext& ctx, Id offset, Id value) {
    return SharedAtomicU32(ctx, offset, value, &Sirit::Module::OpAtomicAnd);
}

Id EmitSharedAtomicOr32(EmitContext& ctx, Id offset, Id value) {
    return SharedAtomicU32(ctx, offset, value, &Sirit::Module::OpAtomicOr);
}

Id EmitSharedAtomicXor32(EmitContext& ctx, Id offset, Id value) {
    return SharedAtomicU32(ctx, offset, value, &Sirit::Module::OpAtomicXor);
}

Id EmitSharedAtomicExchange32(EmitContext& ctx, Id offset, Id value) {
    return SharedAtomicU32(ctx, offset, value, &Sirit::Module::OpAtomicExchange);
}

Id EmitSharedAtomicExchange64(EmitContext& ctx, Id offset, Id value) {
    if (ctx.profile.support_shared_int64_atomics && ctx.uses_explicit_workgroup_layout) {
        const Id shift_id{ctx.Const(3U)};
        const Id index{ctx.OpShiftRightArithmetic(ctx.U32[1], offset, shift_id)};
        const Id pointer{
            ctx.OpAccessChain(ctx.shared_u64, ctx.shared_memory_u64, ctx.u32_zero_value, index)};
        const auto [scope, semantics]{AtomicArgs(ctx)};
        return ctx.OpAtomicExchange(ctx.U64, pointer, scope, semantics, value);
    }
    LOG_WARNING(Shader_SPIRV, "Int64 atomics not supported, fallback to non-atomic");
    const Id pointer_1{SharedPointer(ctx, offset, 0)};
    const Id pointer_2{SharedPointer(ctx, offset, 1)};
    const Id value_1{ctx.OpLoad(ctx.U32[1], pointer_1)};
    const Id value_2{ctx.OpLoad(ctx.U32[1], pointer_2)};
    const Id new_vector{ctx.OpBitcast(ctx.U32[2], value)};
    ctx.OpStore(pointer_1, ctx.OpCompositeExtract(ctx.U32[1], new_vector, 0U));
    ctx.OpStore(pointer_2, ctx.OpCompositeExtract(ctx.U32[1], new_vector, 1U));
    return ctx.OpBitcast(ctx.U64, ctx.OpCompositeConstruct(ctx.U32[2], value_1, value_2));
}

Id EmitSharedAtomicExchange32x2(EmitContext& ctx, Id offset, Id value) {
    LOG_WARNING(Shader_SPIRV, "Int64 atomics not supported, fallback to non-atomic");
    const Id pointer_1{SharedPointer(ctx, offset, 0)};
    const Id pointer_2{SharedPointer(ctx, offset, 1)};
    const Id value_1{ctx.OpLoad(ctx.U32[1], pointer_1)};
    const Id value_2{ctx.OpLoad(ctx.U32[1], pointer_2)};
    const Id new_vector{ctx.OpBitcast(ctx.U32[2], value)};
    ctx.OpStore(pointer_1, ctx.OpCompositeExtract(ctx.U32[1], new_vector, 0U));
    ctx.OpStore(pointer_2, ctx.OpCompositeExtract(ctx.U32[1], new_vector, 1U));
    return ctx.OpCompositeConstruct(ctx.U32[2], value_1, value_2);
}

Id EmitStorageAtomicIAdd32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                           Id value) {
    return StorageAtomicU32(ctx, binding, offset, value, &Sirit::Module::OpAtomicIAdd);
}

Id EmitStorageAtomicSMin32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                           Id value) {
    return StorageAtomicU32(ctx, binding, offset, value, &Sirit::Module::OpAtomicSMin);
}

Id EmitStorageAtomicUMin32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                           Id value) {
    return StorageAtomicU32(ctx, binding, offset, value, &Sirit::Module::OpAtomicUMin);
}

Id EmitStorageAtomicSMax32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                           Id value) {
    return StorageAtomicU32(ctx, binding, offset, value, &Sirit::Module::OpAtomicSMax);
}

Id EmitStorageAtomicUMax32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                           Id value) {
    return StorageAtomicU32(ctx, binding, offset, value, &Sirit::Module::OpAtomicUMax);
}

Id EmitStorageAtomicInc32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                          Id value) {
    if (ctx.StorageThroughHelper(binding)) {   // (longshot: bound as pieces; NullShader: or guarded)
        return SegmentedCasLoop(ctx, binding, offset, "inc_cas", ctx.U32[1], value, ctx.increment_cas_ssbo);
    }
    const Id ssbo{ctx.ssbos[binding.U32()].U32};
    const Id base_index{StorageIndex(ctx, offset, sizeof(u32))};
    return ctx.OpFunctionCall(ctx.U32[1], ctx.increment_cas_ssbo, base_index, value, ssbo);
}

Id EmitStorageAtomicDec32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                          Id value) {
    if (ctx.StorageThroughHelper(binding)) {   // (longshot: bound as pieces; NullShader: or guarded)
        return SegmentedCasLoop(ctx, binding, offset, "dec_cas", ctx.U32[1], value, ctx.decrement_cas_ssbo);
    }
    const Id ssbo{ctx.ssbos[binding.U32()].U32};
    const Id base_index{StorageIndex(ctx, offset, sizeof(u32))};
    return ctx.OpFunctionCall(ctx.U32[1], ctx.decrement_cas_ssbo, base_index, value, ssbo);
}

Id EmitStorageAtomicAnd32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                          Id value) {
    return StorageAtomicU32(ctx, binding, offset, value, &Sirit::Module::OpAtomicAnd);
}

Id EmitStorageAtomicOr32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                         Id value) {
    return StorageAtomicU32(ctx, binding, offset, value, &Sirit::Module::OpAtomicOr);
}

Id EmitStorageAtomicXor32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                          Id value) {
    return StorageAtomicU32(ctx, binding, offset, value, &Sirit::Module::OpAtomicXor);
}

Id EmitStorageAtomicExchange32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                               Id value) {
    return StorageAtomicU32(ctx, binding, offset, value, &Sirit::Module::OpAtomicExchange);
}

Id EmitStorageAtomicCompareExchange32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                                      Id comparator, Id value) {   // (longshot: ATOMG.CAS)
    if (ctx.StorageThroughHelper(binding)) {   // (longshot: bound as pieces; NullShader: or guarded)
        return SegmentedAtomic(ctx, binding, offset, ctx.storage_types.U32, &StorageDefinitions::U32, sizeof(u32), "cas",
                               ctx.U32[1], {{ctx.U32[1], comparator}, {ctx.U32[1], value}},
                               [](EmitContext& c, Id pointer, std::span<const Id> params) {
                                   const auto [scope, semantics]{AtomicArgs(c)};
                                   return c.OpAtomicCompareExchange(c.U32[1], pointer, scope, semantics, semantics, params[1],
                                                                    params[0]);
                               });
    }
    const Id pointer{StoragePointer(ctx, ctx.storage_types.U32, &StorageDefinitions::U32, binding,
                                    offset, sizeof(u32))};
    const auto [scope, semantics]{AtomicArgs(ctx)};
    return ctx.OpAtomicCompareExchange(ctx.U32[1], pointer, scope, semantics, semantics, value, comparator);
}

Id EmitStorageAtomicIAdd64(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                           Id value) {
    return StorageAtomicU64(ctx, binding, offset, value, &Sirit::Module::OpAtomicIAdd,
                            &Sirit::Module::OpIAdd);
}

Id EmitStorageAtomicSMin64(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                           Id value) {
    return StorageAtomicU64(ctx, binding, offset, value, &Sirit::Module::OpAtomicSMin,
                            &Sirit::Module::OpSMin);
}

Id EmitStorageAtomicUMin64(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                           Id value) {
    return StorageAtomicU64(ctx, binding, offset, value, &Sirit::Module::OpAtomicUMin,
                            &Sirit::Module::OpUMin);
}

Id EmitStorageAtomicSMax64(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                           Id value) {
    return StorageAtomicU64(ctx, binding, offset, value, &Sirit::Module::OpAtomicSMax,
                            &Sirit::Module::OpSMax);
}

Id EmitStorageAtomicUMax64(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                           Id value) {
    return StorageAtomicU64(ctx, binding, offset, value, &Sirit::Module::OpAtomicUMax,
                            &Sirit::Module::OpUMax);
}

Id EmitStorageAtomicAnd64(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                          Id value) {
    return StorageAtomicU64(ctx, binding, offset, value, &Sirit::Module::OpAtomicAnd,
                            &Sirit::Module::OpBitwiseAnd);
}

Id EmitStorageAtomicOr64(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                         Id value) {
    return StorageAtomicU64(ctx, binding, offset, value, &Sirit::Module::OpAtomicOr,
                            &Sirit::Module::OpBitwiseOr);
}

Id EmitStorageAtomicXor64(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                          Id value) {
    return StorageAtomicU64(ctx, binding, offset, value, &Sirit::Module::OpAtomicXor,
                            &Sirit::Module::OpBitwiseXor);
}

Id EmitStorageAtomicExchange64(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                               Id value) {
    if (ctx.profile.support_int64_atomics) {
        if (ctx.StorageThroughHelper(binding)) {   // (longshot: bound as pieces; NullShader: or guarded)
            return SegmentedAtomic(ctx, binding, offset, ctx.storage_types.U64, &StorageDefinitions::U64, sizeof(u64),
                                   "atomic64_exchange", ctx.U64, {{ctx.U64, value}},
                                   [](EmitContext& c, Id pointer, std::span<const Id> params) {
                                       const auto [scope, semantics]{AtomicArgs(c)};
                                       return c.OpAtomicExchange(c.U64, pointer, scope, semantics, params[0]);
                                   });
        }
        const Id pointer{StoragePointer(ctx, ctx.storage_types.U64, &StorageDefinitions::U64,
                                        binding, offset, sizeof(u64))};
        const auto [scope, semantics]{AtomicArgs(ctx)};
        return ctx.OpAtomicExchange(ctx.U64, pointer, scope, semantics, value);
    }
    LOG_WARNING(Shader_SPIRV, "Int64 atomics not supported, fallback to non-atomic");
    if (ctx.StorageThroughHelper(binding)) {   // (longshot: bound as pieces, the value stored as the view's two words; NullShader: or guarded)
        return SegmentedAtomic(ctx, binding, offset, ctx.storage_types.U32x2, &StorageDefinitions::U32x2, sizeof(u32[2]),
                               "nonatomic64_exchange", ctx.U64, {{ctx.U64, value}},
                               [](EmitContext& c, Id pointer, std::span<const Id> params) {
                                   const Id original{c.OpBitcast(c.U64, c.OpLoad(c.U32[2], pointer))};
                                   c.OpStore(pointer, c.OpBitcast(c.U32[2], params[0]));
                                   return original;
                               });
    }
    const Id pointer{StoragePointer(ctx, ctx.storage_types.U32x2, &StorageDefinitions::U32x2,
                                    binding, offset, sizeof(u32[2]))};
    const Id original{ctx.OpBitcast(ctx.U64, ctx.OpLoad(ctx.U32[2], pointer))};
    ctx.OpStore(pointer, value);
    return original;
}

Id EmitStorageAtomicIAdd32x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                             Id value) {
    return StorageAtomicU32x2(ctx, binding, offset, value, &Sirit::Module::OpIAdd);
}

Id EmitStorageAtomicSMin32x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                             Id value) {
    return StorageAtomicU32x2(ctx, binding, offset, value, &Sirit::Module::OpSMin);
}

Id EmitStorageAtomicUMin32x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                             Id value) {
    return StorageAtomicU32x2(ctx, binding, offset, value, &Sirit::Module::OpUMin);
}

Id EmitStorageAtomicSMax32x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                             Id value) {
    return StorageAtomicU32x2(ctx, binding, offset, value, &Sirit::Module::OpSMax);
}

Id EmitStorageAtomicUMax32x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                             Id value) {
    return StorageAtomicU32x2(ctx, binding, offset, value, &Sirit::Module::OpUMax);
}

Id EmitStorageAtomicAnd32x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                            Id value) {
    return StorageAtomicU32x2(ctx, binding, offset, value, &Sirit::Module::OpBitwiseAnd);
}

Id EmitStorageAtomicOr32x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                           Id value) {
    return StorageAtomicU32x2(ctx, binding, offset, value, &Sirit::Module::OpBitwiseOr);
}

Id EmitStorageAtomicXor32x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                            Id value) {
    return StorageAtomicU32x2(ctx, binding, offset, value, &Sirit::Module::OpBitwiseXor);
}

Id EmitStorageAtomicExchange32x2(EmitContext& ctx, const IR::Value& binding,
                                 const IR::Value& offset, Id value) {
    LOG_WARNING(Shader_SPIRV, "Int64 atomics not supported, fallback to non-atomic");
    if (ctx.StorageThroughHelper(binding)) {   // (longshot: bound as pieces; NullShader: or guarded)
        return SegmentedAtomic(ctx, binding, offset, ctx.storage_types.U32x2, &StorageDefinitions::U32x2, sizeof(u32[2]),
                               "nonatomic32x2_exchange", ctx.U32[2], {{ctx.U32[2], value}},
                               [](EmitContext& c, Id pointer, std::span<const Id> params) {
                                   const Id original{c.OpLoad(c.U32[2], pointer)};
                                   c.OpStore(pointer, params[0]);
                                   return original;
                               });
    }
    const Id pointer{StoragePointer(ctx, ctx.storage_types.U32x2, &StorageDefinitions::U32x2,
                                    binding, offset, sizeof(u32[2]))};
    const Id original{ctx.OpLoad(ctx.U32[2], pointer)};
    ctx.OpStore(pointer, value);
    return original;
}

Id EmitStorageAtomicAddF32(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                           Id value) {
    if (frag_nan_guard) {   // (longshot, RX_VK_NAN_GUARD=0: off) a NaN added is 0 added: the game's ambient light is summed so, and on the
        // first frame of its reduction (its constants not yet written by the game) every sum went NaN, then the fog and the light
        // grid fed from them kept it for good: the scene dark or black
        value = ctx.OpSelect(ctx.F32[1], IsNan(ctx, value, 32), ctx.Const(0.0f), value);
    }
    if (ctx.native_f32_add) {   // (longshot) the GPU's own float add: one atomic, never given up (DefineStorageBuffers)
        if (ctx.StorageThroughHelper(binding)) {   // (longshot: bound as pieces; NullShader: or guarded)
            return SegmentedAtomic(ctx, binding, offset, ctx.storage_types.F32, &StorageDefinitions::F32, sizeof(f32),
                                   "fadd", ctx.F32[1], {{ctx.F32[1], value}},
                                   [](EmitContext& c, Id pointer, std::span<const Id> params) {
                                       const auto [scope, semantics]{AtomicArgs(c)};
                                       return c.OpAtomicFAddEXT(c.F32[1], pointer, scope, semantics, params[0]);
                                   });
        }
        const Id pointer{StoragePointer(ctx, ctx.storage_types.F32, &StorageDefinitions::F32, binding, offset,
                                        sizeof(f32))};
        const auto [scope, semantics]{AtomicArgs(ctx)};
        return ctx.OpAtomicFAddEXT(ctx.F32[1], pointer, scope, semantics, value);
    }
    if (ctx.StorageThroughHelper(binding)) {   // (longshot: bound as pieces; NullShader: or guarded)
        return SegmentedCasLoop(ctx, binding, offset, "fadd_cas", ctx.F32[1], value, ctx.f32_add_cas);
    }
    const Id ssbo{ctx.ssbos[binding.U32()].U32};
    const Id base_index{StorageIndex(ctx, offset, sizeof(u32))};
    // Reducing operands first can overflow even when adding each to the stored value would not.
    return ctx.OpFunctionCall(ctx.F32[1], ctx.f32_add_cas, base_index, value, ssbo);
}

Id EmitStorageAtomicAddF16x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                             Id value) {
    const Id result{ctx.StorageThroughHelper(binding)   // (longshot: bound as pieces; NullShader: or guarded)
                        ? SegmentedCasLoop(ctx, binding, offset, "f16x2_add_cas", ctx.F16[2], value, ctx.f16x2_add_cas)
                        : ctx.OpFunctionCall(ctx.F16[2], ctx.f16x2_add_cas, StorageIndex(ctx, offset, sizeof(u32)), value,
                                             ctx.ssbos[binding.U32()].U32)};
    return ctx.OpBitcast(ctx.U32[1], result);
}

Id EmitStorageAtomicAddF32x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                             Id value) {
    const Id result{ctx.StorageThroughHelper(binding)   // (longshot: bound as pieces; NullShader: or guarded)
                        ? SegmentedCasLoop(ctx, binding, offset, "f32x2_add_cas", ctx.F32[2], value, ctx.f32x2_add_cas)
                        : ctx.OpFunctionCall(ctx.F32[2], ctx.f32x2_add_cas, StorageIndex(ctx, offset, sizeof(u32)), value,
                                             ctx.ssbos[binding.U32()].U32)};
    return ctx.OpPackHalf2x16(ctx.U32[1], result);
}

Id EmitStorageAtomicMinF16x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                             Id value) {
    const Id result{ctx.StorageThroughHelper(binding)   // (longshot: bound as pieces; NullShader: or guarded)
                        ? SegmentedCasLoop(ctx, binding, offset, "f16x2_min_cas", ctx.F16[2], value, ctx.f16x2_min_cas)
                        : ctx.OpFunctionCall(ctx.F16[2], ctx.f16x2_min_cas, StorageIndex(ctx, offset, sizeof(u32)), value,
                                             ctx.ssbos[binding.U32()].U32)};
    return ctx.OpBitcast(ctx.U32[1], result);
}

Id EmitStorageAtomicMinF32x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                             Id value) {
    const Id result{ctx.StorageThroughHelper(binding)   // (longshot: bound as pieces; NullShader: or guarded)
                        ? SegmentedCasLoop(ctx, binding, offset, "f32x2_min_cas", ctx.F32[2], value, ctx.f32x2_min_cas)
                        : ctx.OpFunctionCall(ctx.F32[2], ctx.f32x2_min_cas, StorageIndex(ctx, offset, sizeof(u32)), value,
                                             ctx.ssbos[binding.U32()].U32)};
    return ctx.OpPackHalf2x16(ctx.U32[1], result);
}

Id EmitStorageAtomicMaxF16x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                             Id value) {
    const Id result{ctx.StorageThroughHelper(binding)   // (longshot: bound as pieces; NullShader: or guarded)
                        ? SegmentedCasLoop(ctx, binding, offset, "f16x2_max_cas", ctx.F16[2], value, ctx.f16x2_max_cas)
                        : ctx.OpFunctionCall(ctx.F16[2], ctx.f16x2_max_cas, StorageIndex(ctx, offset, sizeof(u32)), value,
                                             ctx.ssbos[binding.U32()].U32)};
    return ctx.OpBitcast(ctx.U32[1], result);
}

Id EmitStorageAtomicMaxF32x2(EmitContext& ctx, const IR::Value& binding, const IR::Value& offset,
                             Id value) {
    const Id result{ctx.StorageThroughHelper(binding)   // (longshot: bound as pieces; NullShader: or guarded)
                        ? SegmentedCasLoop(ctx, binding, offset, "f32x2_max_cas", ctx.F32[2], value, ctx.f32x2_max_cas)
                        : ctx.OpFunctionCall(ctx.F32[2], ctx.f32x2_max_cas, StorageIndex(ctx, offset, sizeof(u32)), value,
                                             ctx.ssbos[binding.U32()].U32)};
    return ctx.OpPackHalf2x16(ctx.U32[1], result);
}

Id EmitGlobalAtomicIAdd32(EmitContext& ctx, Id address, Id value) {   // (longshot: the fallback)
    if (!Sirit::ValidId(ctx.atomic_global_func_u32[0])) {
        throw NotImplementedException("SPIR-V Instruction");
    }
    return ctx.OpFunctionCall(ctx.U32[1], ctx.atomic_global_func_u32[0], address, value);
}

Id EmitGlobalAtomicSMin32(EmitContext& ctx, Id address, Id value) {   // (longshot: the fallback)
    if (!Sirit::ValidId(ctx.atomic_global_func_u32[1])) {
        throw NotImplementedException("SPIR-V Instruction");
    }
    return ctx.OpFunctionCall(ctx.U32[1], ctx.atomic_global_func_u32[1], address, value);
}

Id EmitGlobalAtomicUMin32(EmitContext& ctx, Id address, Id value) {   // (longshot: the fallback)
    if (!Sirit::ValidId(ctx.atomic_global_func_u32[2])) {
        throw NotImplementedException("SPIR-V Instruction");
    }
    return ctx.OpFunctionCall(ctx.U32[1], ctx.atomic_global_func_u32[2], address, value);
}

Id EmitGlobalAtomicSMax32(EmitContext& ctx, Id address, Id value) {   // (longshot: the fallback)
    if (!Sirit::ValidId(ctx.atomic_global_func_u32[3])) {
        throw NotImplementedException("SPIR-V Instruction");
    }
    return ctx.OpFunctionCall(ctx.U32[1], ctx.atomic_global_func_u32[3], address, value);
}

Id EmitGlobalAtomicUMax32(EmitContext& ctx, Id address, Id value) {   // (longshot: the fallback)
    if (!Sirit::ValidId(ctx.atomic_global_func_u32[4])) {
        throw NotImplementedException("SPIR-V Instruction");
    }
    return ctx.OpFunctionCall(ctx.U32[1], ctx.atomic_global_func_u32[4], address, value);
}

Id EmitGlobalAtomicInc32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicDec32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicAnd32(EmitContext& ctx, Id address, Id value) {   // (longshot: the fallback)
    if (!Sirit::ValidId(ctx.atomic_global_func_u32[5])) {
        throw NotImplementedException("SPIR-V Instruction");
    }
    return ctx.OpFunctionCall(ctx.U32[1], ctx.atomic_global_func_u32[5], address, value);
}

Id EmitGlobalAtomicOr32(EmitContext& ctx, Id address, Id value) {   // (longshot: the fallback)
    if (!Sirit::ValidId(ctx.atomic_global_func_u32[6])) {
        throw NotImplementedException("SPIR-V Instruction");
    }
    return ctx.OpFunctionCall(ctx.U32[1], ctx.atomic_global_func_u32[6], address, value);
}

Id EmitGlobalAtomicXor32(EmitContext& ctx, Id address, Id value) {   // (longshot: the fallback)
    if (!Sirit::ValidId(ctx.atomic_global_func_u32[7])) {
        throw NotImplementedException("SPIR-V Instruction");
    }
    return ctx.OpFunctionCall(ctx.U32[1], ctx.atomic_global_func_u32[7], address, value);
}

Id EmitGlobalAtomicExchange32(EmitContext& ctx, Id address, Id value) {   // (longshot: the fallback)
    if (!Sirit::ValidId(ctx.atomic_global_func_u32[8])) {
        throw NotImplementedException("SPIR-V Instruction");
    }
    return ctx.OpFunctionCall(ctx.U32[1], ctx.atomic_global_func_u32[8], address, value);
}

Id EmitGlobalAtomicCompareExchange32(EmitContext& ctx, Id address, Id comparator, Id value) {   // (longshot: the fallback)
    if (!Sirit::ValidId(ctx.atomic_global_cas_func_u32)) {
        throw NotImplementedException("SPIR-V Instruction");
    }
    return ctx.OpFunctionCall(ctx.U32[1], ctx.atomic_global_cas_func_u32, address, comparator, value);
}

Id EmitGlobalAtomicIAdd64(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicSMin64(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicUMin64(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicSMax64(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicUMax64(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicInc64(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicDec64(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicAnd64(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicOr64(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicXor64(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicExchange64(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicIAdd32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicSMin32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicUMin32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicSMax32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicUMax32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicInc32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicDec32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicAnd32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicOr32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicXor32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicExchange32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicAddF32(EmitContext& ctx, Id address, Id value) {   // (longshot: the fallback)
    if (!Sirit::ValidId(ctx.atomic_global_add_f32_func)) {
        throw NotImplementedException("SPIR-V Instruction");
    }
    return ctx.OpFunctionCall(ctx.F32[1], ctx.atomic_global_add_f32_func, address, value);
}

Id EmitGlobalAtomicAddF16x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicAddF32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicMinF16x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicMinF32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicMaxF16x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitGlobalAtomicMaxF32x2(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

} // namespace Shader::Backend::SPIRV
