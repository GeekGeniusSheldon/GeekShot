// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) BoundScopeNesting (msl_scope.h): the scope nesting of SPIRV-Cross's Metal source bounded in a finished module.
//
// The model, of SPIRV-Cross 6c09849f (MoltenVK 1.4.2's pin) and aa217aeb (MoltenVK main 5189f8de's), spirv_glsl.cpp unless named:
// - Every line is printed 4 spaces a scope deep (spirv_glsl.hpp 561-562 at both), and begin_scope prints `{` on a line of its own
//   before it goes a scope deeper (19606-19610 at 6c09849f, 19826-19830 at aa217aeb). Metal's compiler counts the braces open, the
//   function's own first: the 257th, at column 4 * 256 + 1 = 1025 of its line, is refused (clang's -fbracket-depth; Apple clang
//   with -fbracket-depth=256 refuses the same layout at the same line and column). Brackets and parentheses are counted apart.
// - A selection prints its branches each in a scope (branch, 18354-18376 at 6c09849f: `if (...)` and `else`), a switch its cases
//   each in a scope inside the switch's, a loop its body in one (`for (;;)`, `do`, `while (...)`); the merge block follows the
//   construct at the header's own depth. A conditional branch with no merge of its own (a break or continue: the back end's Break)
//   is the same `if`: `if (c) { break; } else { ... }`, the rest of the chain in the `else`. So a block's depth is the constructs
//   around it: the headers that structurally dominate it whose merge does not (SPIR-V's structured dominance: the graph with each
//   header's merge and continue target as successors), a selection counted 1, a switch 2, a loop 2 (the second for the loops
//   SPIRV-Cross prints with an `if` around the body) and a conditional break or continue 1. Measured on SPIRV-Cross's own output
//   (tests/test_msl_scope.py --spirv-cross): the braces open are at most the model's levels and the function's brace. The scope of
//   a break's own `if`, which nests nothing, is in the margin MSL_SCOPE_LEVELS leaves.
// Where a function is deeper than the bound, the outermost construct around its deepest block that is at least half the bound deep
// is moved into a function of its own (Outline): its header's phis and every value it reads from the function become parameters,
// the values the rest of the function reads from it are stored, right where they are made, through Function variables the caller
// passes and loaded after the call, and each way out of it (its merge, a branch to a block outside it: the merge or continue
// target of a loop around it, a return) returns a code of its own, which the caller tests in turn. The phis of the blocks it left
// to are made where it leaves, and stored. A pointer or image the construct reads is made again in the new function from the same
// operands (an access chain, a load of an image or sampler, OpSampledImage, OpImage, OpImageTexelPointer, OpUndef); a Function
// variable or pointer parameter is passed. The moved instructions keep their result ids, so decorations still apply. Then the
// module is read again, until every function is within the bound. A construct this cannot move (a value it makes that is a
// pointer or image used after it, an instruction whose operands are not known here) is left; a deeper one is tried.
#define SPV_ENABLE_UTILITY_CODE   // (spv::HasResultAndType)
#include <spirv/unified1/spirv.hpp11>   // (sirit's: the scoped enums)

#include <algorithm>
#include <initializer_list>
#include <map>
#include <unordered_map>
#include <utility>

#include "shader_recompiler/backend/spirv/msl_scope.h"

namespace Shader::Backend::SPIRV {
namespace {

using Op = spv::Op;

constexpr size_t kNoWord{~size_t{0}};
constexpr u32 kFunctionStorage{static_cast<u32>(spv::StorageClass::Function)};

struct Insn {
    size_t at{};    // (its first word)
    u32 count{};    // (its words)
    Op op{};
    u32 type{};     // (its result type, 0: none)
    u32 result{};   // (its result, 0: none)
};

Insn Decode(std::span<const u32> code, size_t at) {
    Insn in;
    in.at = at;
    in.count = code[at] >> 16;
    in.op = static_cast<Op>(code[at] & 0xFFFFu);
    bool has_result{}, has_type{};
    spv::HasResultAndType(in.op, &has_result, &has_type);
    u32 word{1};
    if (has_type && word < in.count) in.type = code[at + word++];
    if (has_result && word < in.count) in.result = code[at + word++];
    return in;
}

// ---- operands ----

enum class Kind : u8 { Value, Label, Literal };

struct Operand {
    u32 word{};   // (its index in the instruction)
    Kind kind{};
};

/// Opcodes whose every operand is an <id>
bool AllIds(Op op) {
    switch (op) {
    case Op::OpSNegate: case Op::OpFNegate: case Op::OpIAdd: case Op::OpFAdd: case Op::OpISub: case Op::OpFSub:
    case Op::OpIMul: case Op::OpFMul: case Op::OpUDiv: case Op::OpSDiv: case Op::OpFDiv: case Op::OpUMod: case Op::OpSRem:
    case Op::OpSMod: case Op::OpFRem: case Op::OpFMod: case Op::OpVectorTimesScalar: case Op::OpMatrixTimesScalar:
    case Op::OpVectorTimesMatrix: case Op::OpMatrixTimesVector: case Op::OpMatrixTimesMatrix: case Op::OpOuterProduct:
    case Op::OpDot: case Op::OpIAddCarry: case Op::OpISubBorrow: case Op::OpUMulExtended: case Op::OpSMulExtended:
    case Op::OpShiftRightLogical: case Op::OpShiftRightArithmetic: case Op::OpShiftLeftLogical: case Op::OpBitwiseOr:
    case Op::OpBitwiseXor: case Op::OpBitwiseAnd: case Op::OpNot: case Op::OpBitFieldInsert: case Op::OpBitFieldSExtract:
    case Op::OpBitFieldUExtract: case Op::OpBitReverse: case Op::OpBitCount: case Op::OpAny: case Op::OpAll:
    case Op::OpIsNan: case Op::OpIsInf: case Op::OpIsFinite: case Op::OpIsNormal: case Op::OpSignBitSet:
    case Op::OpLessOrGreater: case Op::OpOrdered: case Op::OpUnordered: case Op::OpLogicalEqual: case Op::OpLogicalNotEqual:
    case Op::OpLogicalOr: case Op::OpLogicalAnd: case Op::OpLogicalNot: case Op::OpSelect: case Op::OpIEqual:
    case Op::OpINotEqual: case Op::OpUGreaterThan: case Op::OpSGreaterThan: case Op::OpUGreaterThanEqual:
    case Op::OpSGreaterThanEqual: case Op::OpULessThan: case Op::OpSLessThan: case Op::OpULessThanEqual:
    case Op::OpSLessThanEqual: case Op::OpFOrdEqual: case Op::OpFUnordEqual: case Op::OpFOrdNotEqual:
    case Op::OpFUnordNotEqual: case Op::OpFOrdLessThan: case Op::OpFUnordLessThan: case Op::OpFOrdGreaterThan:
    case Op::OpFUnordGreaterThan: case Op::OpFOrdLessThanEqual: case Op::OpFUnordLessThanEqual:
    case Op::OpFOrdGreaterThanEqual: case Op::OpFUnordGreaterThanEqual: case Op::OpConvertFToU: case Op::OpConvertFToS:
    case Op::OpConvertSToF: case Op::OpConvertUToF: case Op::OpUConvert: case Op::OpSConvert: case Op::OpFConvert:
    case Op::OpQuantizeToF16: case Op::OpConvertPtrToU: case Op::OpConvertUToPtr: case Op::OpBitcast: case Op::OpCopyObject:
    case Op::OpCopyLogical: case Op::OpTranspose: case Op::OpCompositeConstruct: case Op::OpVectorExtractDynamic:
    case Op::OpVectorInsertDynamic: case Op::OpAccessChain: case Op::OpInBoundsAccessChain: case Op::OpPtrAccessChain:
    case Op::OpFunctionCall: case Op::OpSampledImage: case Op::OpImage: case Op::OpImageQuerySize:
    case Op::OpImageQuerySizeLod: case Op::OpImageQueryLevels: case Op::OpImageQuerySamples: case Op::OpImageQueryLod:
    case Op::OpImageTexelPointer: case Op::OpImageSparseTexelsResident: case Op::OpDPdx: case Op::OpDPdy:
    case Op::OpFwidth: case Op::OpDPdxFine: case Op::OpDPdyFine: case Op::OpFwidthFine: case Op::OpDPdxCoarse:
    case Op::OpDPdyCoarse: case Op::OpFwidthCoarse: case Op::OpReturnValue: case Op::OpAtomicLoad: case Op::OpAtomicStore:
    case Op::OpAtomicExchange: case Op::OpAtomicCompareExchange: case Op::OpAtomicCompareExchangeWeak:
    case Op::OpAtomicIIncrement: case Op::OpAtomicIDecrement: case Op::OpAtomicIAdd: case Op::OpAtomicISub:
    case Op::OpAtomicSMin: case Op::OpAtomicUMin: case Op::OpAtomicSMax: case Op::OpAtomicUMax: case Op::OpAtomicAnd:
    case Op::OpAtomicOr: case Op::OpAtomicXor: case Op::OpAtomicFAddEXT: case Op::OpAtomicFMinEXT: case Op::OpAtomicFMaxEXT:
    case Op::OpControlBarrier: case Op::OpMemoryBarrier: case Op::OpGroupNonUniformElect: case Op::OpGroupNonUniformAll:
    case Op::OpGroupNonUniformAny: case Op::OpGroupNonUniformAllEqual: case Op::OpGroupNonUniformBroadcast:
    case Op::OpGroupNonUniformBroadcastFirst: case Op::OpGroupNonUniformBallot: case Op::OpGroupNonUniformInverseBallot:
    case Op::OpGroupNonUniformBallotBitExtract: case Op::OpGroupNonUniformBallotFindLSB:
    case Op::OpGroupNonUniformBallotFindMSB: case Op::OpGroupNonUniformShuffle: case Op::OpGroupNonUniformShuffleXor:
    case Op::OpGroupNonUniformShuffleUp: case Op::OpGroupNonUniformShuffleDown: case Op::OpGroupNonUniformQuadBroadcast:
    case Op::OpGroupNonUniformQuadSwap: case Op::OpSubgroupBallotKHR: case Op::OpSubgroupFirstInvocationKHR:
    case Op::OpSubgroupAllKHR: case Op::OpSubgroupAnyKHR: case Op::OpSubgroupAllEqualKHR: case Op::OpSubgroupReadInvocationKHR:
    case Op::OpExpectKHR:
        return true;
    default:
        return false;
    }
}

/// Opcodes with no operand after their result type and result
bool NoOperands(Op op) {
    switch (op) {
    case Op::OpLabel: case Op::OpReturn: case Op::OpKill: case Op::OpTerminateInvocation: case Op::OpDemoteToHelperInvocation:
    case Op::OpUnreachable: case Op::OpFunctionEnd: case Op::OpFunctionParameter: case Op::OpUndef: case Op::OpNoLine:
    case Op::OpNop: case Op::OpIsHelperInvocationEXT: case Op::OpBeginInvocationInterlockEXT:
    case Op::OpEndInvocationInterlockEXT:
        return true;
    default:
        return false;
    }
}

/// An image instruction's leading <id> operands before its ImageOperands mask (whose parameters are all <id>s); 0: not one
u32 ImageLeading(Op op) {
    switch (op) {
    case Op::OpImageSampleImplicitLod: case Op::OpImageSampleExplicitLod: case Op::OpImageSampleProjImplicitLod:
    case Op::OpImageSampleProjExplicitLod: case Op::OpImageFetch: case Op::OpImageRead:
    case Op::OpImageSparseSampleImplicitLod: case Op::OpImageSparseSampleExplicitLod:
    case Op::OpImageSparseSampleProjImplicitLod: case Op::OpImageSparseSampleProjExplicitLod: case Op::OpImageSparseFetch:
    case Op::OpImageSparseRead:
        return 2;
    case Op::OpImageSampleDrefImplicitLod: case Op::OpImageSampleDrefExplicitLod: case Op::OpImageSampleProjDrefImplicitLod:
    case Op::OpImageSampleProjDrefExplicitLod: case Op::OpImageGather: case Op::OpImageDrefGather:
    case Op::OpImageSparseSampleDrefImplicitLod: case Op::OpImageSparseSampleDrefExplicitLod:
    case Op::OpImageSparseSampleProjDrefImplicitLod: case Op::OpImageSparseSampleProjDrefExplicitLod:
    case Op::OpImageSparseGather: case Op::OpImageSparseDrefGather: case Op::OpImageWrite:
        return 3;
    default:
        return 0;
    }
}

/// The group operations with a GroupOperation literal after their scope
bool GroupOperation(Op op) {
    switch (op) {
    case Op::OpGroupNonUniformIAdd: case Op::OpGroupNonUniformFAdd: case Op::OpGroupNonUniformIMul:
    case Op::OpGroupNonUniformFMul: case Op::OpGroupNonUniformSMin: case Op::OpGroupNonUniformUMin:
    case Op::OpGroupNonUniformFMin: case Op::OpGroupNonUniformSMax: case Op::OpGroupNonUniformUMax:
    case Op::OpGroupNonUniformFMax: case Op::OpGroupNonUniformBitwiseAnd: case Op::OpGroupNonUniformBitwiseOr:
    case Op::OpGroupNonUniformBitwiseXor: case Op::OpGroupNonUniformLogicalAnd: case Op::OpGroupNonUniformLogicalOr:
    case Op::OpGroupNonUniformLogicalXor: case Op::OpGroupNonUniformBallotBitCount:
        return true;
    default:
        return false;
    }
}

bool Terminator(Op op) {
    switch (op) {
    case Op::OpBranch: case Op::OpBranchConditional: case Op::OpSwitch: case Op::OpReturn: case Op::OpReturnValue:
    case Op::OpKill: case Op::OpUnreachable: case Op::OpTerminateInvocation: case Op::OpEmitMeshTasksEXT:
    case Op::OpIgnoreIntersectionKHR: case Op::OpTerminateRayKHR:
        return true;
    default:
        return false;
    }
}

/// A MemoryAccess operand at i, if there is one: its mask, Aligned's literal, MakePointerAvailable's and MakePointerVisible's
/// scopes; false for a mask with another parameter
bool Memory(const u32* w, u32 n, u32& i, std::vector<Operand>& out) {
    if (i >= n) return true;
    const u32 mask{w[i]};
    out.push_back({i++, Kind::Literal});
    if (mask & ~0x3FU) return false;
    static constexpr std::pair<u32, Kind> parameters[]{{0x2U, Kind::Literal}, {0x8U, Kind::Value}, {0x10U, Kind::Value}};
    for (const auto& [bit, kind] : parameters) {
        if (!(mask & bit)) continue;
        if (i >= n) return false;
        out.push_back({i++, kind});
    }
    return true;
}

/// in's operand words after its result type and result, each a value <id> (a function, type or set among them), a label or a
/// literal; false: a layout not known here. switch_words(selector): the words of each of an OpSwitch's literals (0: not known)
template <class SwitchWords>
bool Classify(std::span<const u32> code, const Insn& in, SwitchWords&& switch_words, std::vector<Operand>& out) {
    out.clear();
    const u32* const w{code.data() + in.at};
    const u32 n{in.count};
    u32 i{1U + (in.type ? 1U : 0U) + (in.result ? 1U : 0U)};
    const auto take{[&](Kind kind) { out.push_back({i++, kind}); }};
    const auto rest{[&](Kind kind) {
        while (i < n) take(kind);
        return true;
    }};
    if (i > n) return false;
    if (NoOperands(in.op)) return i == n;
    if (AllIds(in.op)) return rest(Kind::Value);
    if (const u32 leading{ImageLeading(in.op)}) {
        if (i + leading > n) return false;
        for (u32 k = 0; k < leading; ++k) take(Kind::Value);
        if (i < n) take(Kind::Literal);
        return rest(Kind::Value);
    }
    if (GroupOperation(in.op)) {
        if (i + 2 > n) return false;
        take(Kind::Value);
        take(Kind::Literal);
        return rest(Kind::Value);
    }
    switch (in.op) {
    case Op::OpLoad:
        if (i + 1 > n) return false;
        take(Kind::Value);
        return Memory(w, n, i, out) && i == n;
    case Op::OpStore:
        if (i + 2 > n) return false;
        take(Kind::Value), take(Kind::Value);
        return Memory(w, n, i, out) && i == n;
    case Op::OpCopyMemory:
        if (i + 2 > n) return false;
        take(Kind::Value), take(Kind::Value);
        return Memory(w, n, i, out) && Memory(w, n, i, out) && i == n;
    case Op::OpCompositeExtract: case Op::OpArrayLength:
        if (i + 1 > n) return false;
        take(Kind::Value);
        return rest(Kind::Literal);
    case Op::OpCompositeInsert: case Op::OpVectorShuffle:
        if (i + 2 > n) return false;
        take(Kind::Value), take(Kind::Value);
        return rest(Kind::Literal);
    case Op::OpExtInst:   // (the set, the instruction's number, then its operands)
        if (i + 2 > n) return false;
        take(Kind::Value), take(Kind::Literal);
        return rest(Kind::Value);
    case Op::OpVariable:   // (the storage class, then the initializer)
        if (i + 1 > n) return false;
        take(Kind::Literal);
        return rest(Kind::Value);
    case Op::OpPhi:   // (value, parent pairs)
        if ((n - i) % 2) return false;
        while (i < n) take(Kind::Value), take(Kind::Label);
        return true;
    case Op::OpBranch:
        if (i + 1 != n) return false;
        take(Kind::Label);
        return true;
    case Op::OpBranchConditional:
        if (i + 3 > n) return false;
        take(Kind::Value), take(Kind::Label), take(Kind::Label);
        return rest(Kind::Literal);
    case Op::OpSwitch: {
        if (i + 2 > n) return false;
        const u32 words{switch_words(w[i])};
        take(Kind::Value), take(Kind::Label);
        if (!words) return false;
        while (i < n) {
            if (i + words + 1 > n) return false;
            for (u32 k = 0; k < words; ++k) take(Kind::Literal);
            take(Kind::Label);
        }
        return true;
    }
    case Op::OpSelectionMerge:
        if (i + 2 != n) return false;
        take(Kind::Label), take(Kind::Literal);
        return true;
    case Op::OpLoopMerge:
        if (i + 3 > n) return false;
        take(Kind::Label), take(Kind::Label);
        return rest(Kind::Literal);
    case Op::OpLine:
        if (i + 3 != n) return false;
        take(Kind::Value), take(Kind::Literal), take(Kind::Literal);
        return true;
    default:
        return false;
    }
}

// ---- the module ----

struct Block {
    u32 label{};
    std::vector<size_t> insns;   // (every instruction after the label, the terminator last)
    u32 phis{};                  // (how many lead it)
    Op merge_op{Op::OpNop};      // (OpSelectionMerge, OpLoopMerge or none)
    u32 merge{}, cont{};
    Op term{Op::OpNop};
};

struct Function {
    size_t at{}, body{}, end{};   // (OpFunction, its first OpLabel, past OpFunctionEnd)
    u32 result{};
    std::vector<Block> blocks;
    std::unordered_map<u32, u32> index;   // (label: its block)
};

bool IsTypeOp(Op op) {
    const u32 v{static_cast<u32>(op)};
    return (v >= static_cast<u32>(Op::OpTypeVoid) && v <= static_cast<u32>(Op::OpTypePipe)) ||
           op == Op::OpTypeCooperativeMatrixKHR || op == Op::OpTypeRayQueryKHR || op == Op::OpTypeAccelerationStructureKHR;
}

struct Module {
    std::span<const u32> code;
    u32 bound{};
    size_t first_function{};
    std::vector<Function> functions;
    std::vector<u32> type_of;     // (a result's type)
    std::vector<size_t> def;      // (where an id is defined)
    std::vector<Op> type_op;      // (a type's opcode; OpNop: not a type)
    u32 uint_type{}, bool_type{};
    std::unordered_map<u32, u32> uint_constants;      // (value: OpConstant of uint_type)
    std::unordered_map<u32, u32> function_pointers;   // (pointee: OpTypePointer Function)
    std::vector<size_t> function_types;

    u32 SwitchWords(u32 selector) const {
        if (selector >= bound) return 0;
        const u32 t{type_of[selector]};
        if (t >= bound || type_op[t] != Op::OpTypeInt) return 0;
        const u32 width{code[def[t] + 2]};
        return width <= 32 ? 1 : width == 64 ? 2 : 0;
    }
    bool Pointer(u32 t) const { return t < bound && type_op[t] == Op::OpTypePointer; }
    /// A value a Function variable holds: no pointer, image, sampler or runtime array in it
    bool Storable(u32 t, u32 depth = 0) const {
        if (t >= bound || depth > 32) return false;
        switch (type_op[t]) {
        case Op::OpTypeBool: case Op::OpTypeInt: case Op::OpTypeFloat: case Op::OpTypeVector: case Op::OpTypeMatrix:
            return true;
        case Op::OpTypeArray:
            return Storable(code[def[t] + 2], depth + 1);
        case Op::OpTypeStruct: {
            const Insn d{Decode(code, def[t])};
            for (u32 i = 2; i < d.count; ++i)
                if (!Storable(code[d.at + i], depth + 1)) return false;
            return true;
        }
        default:
            return false;
        }
    }
    bool Image(u32 t) const {
        return t < bound && (type_op[t] == Op::OpTypeImage || type_op[t] == Op::OpTypeSampler ||
                             type_op[t] == Op::OpTypeSampledImage);
    }
    template <class Fn>
    bool Successors(const Block& b, Fn&& fn) const {
        if (b.insns.empty()) return false;
        const Insn in{Decode(code, b.insns.back())};
        const u32* const w{code.data() + in.at};
        switch (in.op) {
        case Op::OpBranch:
            fn(w[1]);
            break;
        case Op::OpBranchConditional:
            fn(w[2]);
            if (w[3] != w[2]) fn(w[3]);
            break;
        case Op::OpSwitch: {
            const u32 words{SwitchWords(w[1])};
            if (!words) return false;
            fn(w[2]);
            for (u32 i = 3; i + words < in.count; i += words + 1) fn(w[i + words]);
            break;
        }
        default:
            break;
        }
        return true;
    }
};

bool Parse(std::span<const u32> code, Module& m) {
    if (code.size() < 5 || code[0] != spv::MagicNumber || code[3] == 0 || code[3] > (1U << 26)) return false;
    m.code = code;
    m.bound = code[3];
    m.type_of.assign(m.bound, 0);
    m.def.assign(m.bound, kNoWord);
    m.type_op.assign(m.bound, Op::OpNop);
    Function* f{};
    Block* b{};
    for (size_t at = 5; at < code.size();) {
        const Insn in{Decode(code, at)};
        if (in.count == 0 || at + in.count > code.size()) return false;
        const u32* const w{code.data() + at};
        if (in.result) {
            if (in.result >= m.bound || m.def[in.result] != kNoWord) return false;
            m.def[in.result] = at;
            m.type_of[in.result] = in.type;
        }
        if (!f) {
            switch (in.op) {
            case Op::OpFunction:
                if (!m.first_function) m.first_function = at;
                f = &m.functions.emplace_back();
                f->at = at;
                f->result = in.result;
                break;
            case Op::OpTypeInt:
                if (in.count < 4) return false;
                m.type_op[in.result] = in.op;
                if (w[2] == 32 && w[3] == 0 && !m.uint_type) m.uint_type = in.result;
                break;
            case Op::OpTypeBool:
                m.type_op[in.result] = in.op;
                if (!m.bool_type) m.bool_type = in.result;
                break;
            case Op::OpTypePointer:
                if (in.count < 4) return false;
                m.type_op[in.result] = in.op;
                if (w[2] == kFunctionStorage) m.function_pointers.emplace(w[3], in.result);
                break;
            case Op::OpTypeFunction:
                m.type_op[in.result] = in.op;
                m.function_types.push_back(at);
                break;
            case Op::OpConstant:
                if (m.uint_type && in.type == m.uint_type && in.count == 4) m.uint_constants.emplace(w[3], in.result);
                break;
            default:
                if (in.result && IsTypeOp(in.op)) m.type_op[in.result] = in.op;
                break;
            }
        } else if (in.op == Op::OpFunctionEnd) {
            if (b || f->blocks.empty()) return false;
            f->end = at + in.count;
            f = nullptr;
        } else if (in.op == Op::OpLabel) {
            if (b) return false;
            if (!f->body) f->body = at;
            f->index.emplace(in.result, static_cast<u32>(f->blocks.size()));
            b = &f->blocks.emplace_back();
            b->label = in.result;
        } else if (b) {
            b->insns.push_back(at);
            if (in.op == Op::OpPhi && b->insns.size() == b->phis + 1) ++b->phis;
            if (in.op == Op::OpSelectionMerge || in.op == Op::OpLoopMerge) {
                if (in.count < 3) return false;
                b->merge_op = in.op;
                b->merge = w[1];
                b->cont = in.op == Op::OpLoopMerge ? w[2] : 0;
            }
            if (Terminator(in.op)) {
                b->term = in.op;
                b = nullptr;
            }
        } else if (in.op != Op::OpFunctionParameter || f->body) {
            return false;   // (an instruction outside a block)
        }
        at += in.count;
    }
    return !f;
}

// ---- the model ----

struct Shape {
    std::vector<int> idom;                 // (structural; -1: not reached)
    std::vector<std::vector<u32>> kids;    // (in the structural dominator tree)
    std::vector<u32> weight;               // (a header's levels)
    std::vector<u32> depth;                // (the levels around a block; 0 where not reached)
    std::vector<int> merge_header;         // (the header a block is the merge of, -1)
    u32 deepest{}, deepest_block{};
};

u32 Weight(const Block& b) {
    if (b.merge_op == Op::OpLoopMerge) return 2;
    if (b.merge_op == Op::OpSelectionMerge) return b.term == Op::OpSwitch ? 2 : 1;
    return b.term == Op::OpBranchConditional ? 1 : 0;   // (a conditional break or continue: the rest in an `else`)
}

bool Analyze(const Module& m, const Function& f, Shape& s) {
    const u32 n{static_cast<u32>(f.blocks.size())};
    std::vector<std::vector<u32>> succ(n);
    bool known{true};
    const auto edge{[&](u32 from, u32 label) {
        const auto it{f.index.find(label)};
        if (it == f.index.end()) known = false;
        else succ[from].push_back(it->second);
    }};
    s.weight.assign(n, 0);
    s.merge_header.assign(n, -1);
    for (u32 b = 0; b < n; ++b) {
        const Block& blk{f.blocks[b]};
        if (!m.Successors(blk, [&](u32 t) { edge(b, t); })) return false;
        s.weight[b] = Weight(blk);
        if (blk.merge_op != Op::OpNop) {
            edge(b, blk.merge);
            if (blk.cont) edge(b, blk.cont);
            const auto it{f.index.find(blk.merge)};
            if (it == f.index.end() || s.merge_header[it->second] >= 0) return false;   // (a merge is one header's)
            s.merge_header[it->second] = static_cast<int>(b);
        }
    }
    if (!known) return false;
    // (reverse postorder from the first block)
    std::vector<u32> post;
    std::vector<u8> seen(n, 0);
    std::vector<std::pair<u32, u32>> stack{{0U, 0U}};
    seen[0] = 1;
    while (!stack.empty()) {
        const u32 v{stack.back().first};
        const u32 k{stack.back().second};
        if (k < succ[v].size()) {
            ++stack.back().second;
            const u32 t{succ[v][k]};
            if (!seen[t]) seen[t] = 1, stack.emplace_back(t, 0U);
        } else {
            post.push_back(v);
            stack.pop_back();
        }
    }
    std::vector<u32> rpo(post.rbegin(), post.rend());
    std::vector<u32> order(n, ~0U);
    for (u32 i = 0; i < rpo.size(); ++i) order[rpo[i]] = i;
    std::vector<std::vector<u32>> preds(n);
    for (const u32 v : rpo)
        for (const u32 t : succ[v]) preds[t].push_back(v);
    // (Cooper, Harvey and Kennedy's iteration)
    s.idom.assign(n, -1);
    s.idom[0] = 0;
    const auto intersect{[&](int a, int b) {
        while (a != b) {
            while (order[a] > order[b]) a = s.idom[a];
            while (order[b] > order[a]) b = s.idom[b];
        }
        return a;
    }};
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t i = 1; i < rpo.size(); ++i) {
            const u32 v{rpo[i]};
            int dominator{-1};
            for (const u32 p : preds[v]) {
                if (s.idom[p] < 0) continue;
                dominator = dominator < 0 ? static_cast<int>(p) : intersect(static_cast<int>(p), dominator);
            }
            if (dominator != s.idom[v]) s.idom[v] = dominator, changed = true;
        }
    }
    s.kids.assign(n, {});
    for (const u32 v : rpo)
        if (v != 0) s.kids[s.idom[v]].push_back(v);
    // (the depth: the weights of the headers above a block in the tree whose merge is not above it too)
    s.depth.assign(n, 0);
    s.deepest = 0, s.deepest_block = 0;
    std::vector<u8> active(n, 0);
    u32 current{};
    struct Visit {
        u32 v;
        bool leave;
        bool merged;   // (it closed its header's construct)
    };
    std::vector<Visit> walk{{0U, false, false}};
    while (!walk.empty()) {
        const Visit visit{walk.back()};
        walk.pop_back();
        const u32 v{visit.v};
        const int header{s.merge_header[v]};
        if (visit.leave) {
            if (s.weight[v]) active[v] = 0, current -= s.weight[v];
            if (visit.merged) active[header] = 1, current += s.weight[header];
            continue;
        }
        const bool merged{header >= 0 && active[header]};
        if (merged) active[header] = 0, current -= s.weight[header];
        s.depth[v] = current;
        if (current > s.deepest) s.deepest = current, s.deepest_block = v;
        if (s.weight[v]) active[v] = 1, current += s.weight[v];
        walk.push_back({v, true, merged});
        for (const u32 k : s.kids[v]) walk.push_back({k, false, false});
    }
    return true;
}

/// The headers whose construct holds block x, outermost first
std::vector<u32> Around(const Function& f, const Shape& s, u32 x) {
    std::vector<u32> path;
    for (int v = static_cast<int>(x);; v = s.idom[v]) {
        path.push_back(static_cast<u32>(v));
        if (v == 0 || s.idom[v] < 0) break;
    }
    std::vector<u8> on(f.blocks.size(), 0);
    std::vector<u32> around;
    for (const u32 v : path) {
        if (v != x && s.weight[v] && f.blocks[v].merge_op != Op::OpNop) {   // (a header: one that can be moved)
            const auto it{f.index.find(f.blocks[v].merge)};
            if (it == f.index.end() || !on[it->second]) around.push_back(v);
        }
        on[v] = 1;
    }
    std::reverse(around.begin(), around.end());
    return around;
}

// ---- the rewrite ----

void Put(std::vector<u32>& out, Op op, std::initializer_list<u32> words) {
    out.push_back(static_cast<u32>(words.size() + 1) << 16 | static_cast<u32>(op));
    out.insert(out.end(), words.begin(), words.end());
}

/// One way out of the construct: a branch to a block outside it, a return, or a return of a value
struct Exit {
    enum class Way : u8 { Branch, Return, ReturnValue } way{};
    u32 id{};   // (Branch: the block; ReturnValue: the value)
};

/// Moves the construct of f's block h into a function of its own; out: the new module. false: not done (out as it was)
bool Outline(const Module& m, u32 fi, const Shape& s, u32 h, std::vector<u32>& out) {
    const std::span<const u32> code{m.code};
    const Function& f{m.functions[fi]};
    const u32 n{static_cast<u32>(f.blocks.size())};
    const Block& hb{f.blocks[h]};
    if (h == 0 || hb.merge_op == Op::OpNop || s.idom[h] < 0) return false;
    const bool loop{hb.merge_op == Op::OpLoopMerge};
    const u32 H{hb.label}, M{hb.merge};
    const auto block_of{[&](u32 label) -> int {
        const auto it{f.index.find(label)};
        return it == f.index.end() ? -1 : static_cast<int>(it->second);
    }};
    const int mi{block_of(M)};
    if (mi < 0 || s.idom[mi] < 0) return false;
    for (int v = mi;; v = s.idom[v]) {   // (the merge is in the header's subtree)
        if (v == static_cast<int>(h)) break;
        if (v == 0) return false;
    }
    // (the construct: the header's subtree but the merge's)
    std::vector<u8> in_r(n, 0);
    for (std::vector<u32> stack{h}; !stack.empty();) {
        const u32 v{stack.back()};
        stack.pop_back();
        in_r[v] = 1;
        for (const u32 k : s.kids[v])
            if (static_cast<int>(k) != mi) stack.push_back(k);
    }
    const auto in_region{[&](u32 label) {
        const int b{block_of(label)};
        return b >= 0 && in_r[b];
    }};
    const auto words{[&](u32 selector) { return m.SwitchWords(selector); }};
    std::vector<Operand> ops;
    std::vector<u8> in_f(m.bound, 0), in_rdef(m.bound, 0);
    for (size_t at = f.at; at < f.body;) {
        const Insn in{Decode(code, at)};
        if (in.result) in_f[in.result] = 1;
        at += in.count;
    }
    for (u32 b = 0; b < n; ++b) {
        in_f[f.blocks[b].label] = 1;
        if (in_r[b]) in_rdef[f.blocks[b].label] = 1;
        for (const size_t at : f.blocks[b].insns) {
            const Insn in{Decode(code, at)};
            if (!in.result) continue;
            in_f[in.result] = 1;
            if (in_r[b]) in_rdef[in.result] = 1;
        }
    }
    // (inside: what it reads, where it leaves)
    std::vector<u32> live_in, targets;
    std::vector<u8> is_live_in(m.bound, 0), is_target(n, 0);
    std::vector<std::pair<u32, u32>> edges;   // (a block inside, a block outside it branches to)
    bool returns{};
    std::vector<u32> returned;   // (values returned)
    for (u32 b = 0; b < n; ++b) {
        if (!in_r[b]) continue;
        const Block& blk{f.blocks[b]};
        for (u32 k = 0; k < blk.insns.size(); ++k) {
            const Insn in{Decode(code, blk.insns[k])};
            switch (in.op) {
            case Op::OpVariable: case Op::OpEmitMeshTasksEXT: case Op::OpIgnoreIntersectionKHR: case Op::OpTerminateRayKHR:
                return false;
            default:
                break;
            }
            if (!Classify(code, in, words, ops)) return false;
            const bool entry_phi{b == h && k < blk.phis};
            for (size_t o = 0; o < ops.size(); ++o) {
                if (ops[o].kind != Kind::Value) continue;
                if (entry_phi && !in_region(code[in.at + ops[o + 1].word])) continue;   // (C's phi, in the caller)
                const u32 x{code[in.at + ops[o].word]};
                if (x < m.bound && in_f[x] && !in_rdef[x] && !is_live_in[x]) is_live_in[x] = 1, live_in.push_back(x);
            }
            if (in.op == Op::OpReturn) returns = true;
            if (in.op == Op::OpReturnValue && std::find(returned.begin(), returned.end(), code[in.at + 1]) == returned.end())
                returned.push_back(code[in.at + 1]);
        }
        bool known{true};
        m.Successors(blk, [&](u32 t) {
            if (in_region(t)) return;
            const int tb{block_of(t)};
            if (tb < 0) {
                known = false;
                return;
            }
            edges.emplace_back(blk.label, t);
            if (!is_target[tb]) is_target[tb] = 1, targets.push_back(t);
        });
        if (!known) return false;
    }
    if (loop && std::any_of(targets.begin(), targets.end(), [&](u32 t) { return t != M; })) return false;
    const auto edge_from{[&](u32 parent, u32 target) {
        return std::find(edges.begin(), edges.end(), std::pair{parent, target}) != edges.end();
    }};
    // (outside: no way in but the header; the values it reads from inside; the phis of the blocks it leaves to)
    std::vector<u32> live_out;
    std::vector<u8> is_live_out(m.bound, 0);
    const auto add_out{[&](u32 x) {
        if (!is_live_out[x]) is_live_out[x] = 1, live_out.push_back(x);
    }};
    std::vector<std::pair<u32, size_t>> exit_phis;   // (the target, its phi's word)
    for (u32 b = 0; b < n; ++b) {
        if (in_r[b]) continue;
        const Block& blk{f.blocks[b]};
        for (u32 k = 0; k < blk.insns.size(); ++k) {
            const Insn in{Decode(code, blk.insns[k])};
            if (!Classify(code, in, words, ops)) return false;
            const bool exit_phi{in.op == Op::OpPhi && is_target[b]};
            bool leaves{};
            for (size_t o = 0; o < ops.size(); ++o) {
                const u32 x{code[in.at + ops[o].word]};
                if (ops[o].kind == Kind::Label) {
                    if (x == H || !in_region(x)) continue;
                    if (!exit_phi || !edge_from(x, blk.label)) return false;   // (a way in other than the header)
                    leaves = true;
                } else if (ops[o].kind == Kind::Value && x < m.bound && in_rdef[x]) {
                    if (exit_phi && in_region(code[in.at + ops[o + 1].word])) continue;   // (made where it leaves)
                    add_out(x);
                }
            }
            if (exit_phi) {
                for (size_t o = 1; o < ops.size(); o += 2)
                    if (code[in.at + ops[o].word] == H) leaves = true;
                if (leaves) {
                    if (!m.Storable(in.type)) return false;
                    exit_phis.emplace_back(blk.label, in.at);
                }
            }
        }
    }
    for (const u32 v : returned)
        if (v < m.bound && in_rdef[v]) add_out(v);
    for (const u32 x : live_out)
        if (!m.Storable(m.type_of[x])) return false;
    // (what it reads: a parameter each, or made again in the new function)
    std::vector<u32> params, clones;
    std::vector<u8> state(m.bound, 0);   // (1: a parameter, 2: made again)
    const auto take{[&](auto&& self, u32 x) -> bool {
        if (state[x]) return true;
        if (in_rdef[x] || m.def[x] == kNoWord) return false;
        const Insn d{Decode(code, m.def[x])};
        bool remake{};
        switch (d.op) {
        case Op::OpFunctionParameter: case Op::OpVariable:
            break;
        case Op::OpAccessChain: case Op::OpInBoundsAccessChain: case Op::OpPtrAccessChain: case Op::OpUndef:
        case Op::OpSampledImage: case Op::OpImage: case Op::OpImageTexelPointer:
            remake = true;
            break;
        case Op::OpLoad:
            remake = m.Image(d.type);
            if (!remake && !m.Storable(d.type)) return false;
            break;
        default:
            if (!m.Storable(d.type)) return false;
            break;
        }
        if (!remake) {
            state[x] = 1;
            params.push_back(x);
            return true;
        }
        std::vector<Operand> operands;
        if (!Classify(code, d, words, operands)) return false;
        for (const Operand& o : operands) {
            const u32 y{code[d.at + o.word]};
            if (o.kind == Kind::Value && y < m.bound && in_f[y] && !self(self, y)) return false;
        }
        state[x] = 2;
        clones.push_back(x);
        return true;
    }};
    for (const u32 x : live_in)
        if (!take(take, x)) return false;
    // (the ways out, in the order the caller tests them: the merge last)
    std::vector<Exit> exits;
    for (const u32 t : targets)
        if (t != M) exits.push_back({Exit::Way::Branch, t});
    if (returns) exits.push_back({Exit::Way::Return, 0});
    for (const u32 v : returned) exits.push_back({Exit::Way::ReturnValue, v});
    const bool to_merge{std::find(targets.begin(), targets.end(), M) != targets.end()};
    if (to_merge) exits.push_back({Exit::Way::Branch, M});
    const auto exit_code{[&](Exit::Way way, u32 id) {
        for (u32 i = 0; i < exits.size(); ++i)
            if (exits[i].way == way && exits[i].id == id) return i;
        return ~0U;
    }};

    // ---- ids, types, constants ----
    u32 next{m.bound};
    std::vector<u32> globals;
    u32 uint_t{m.uint_type}, bool_t{m.bool_type};
    if (!uint_t) Put(globals, Op::OpTypeInt, {uint_t = next++, 32, 0});
    if (!bool_t) Put(globals, Op::OpTypeBool, {bool_t = next++});
    std::unordered_map<u32, u32> constants, pointers;
    const auto constant{[&](u32 value) {
        if (m.uint_type) {
            if (const auto it{m.uint_constants.find(value)}; it != m.uint_constants.end()) return it->second;
        }
        if (const auto it{constants.find(value)}; it != constants.end()) return it->second;
        const u32 id{next++};
        Put(globals, Op::OpConstant, {uint_t, id, value});
        return constants[value] = id;
    }};
    const auto function_pointer{[&](u32 pointee) {
        if (const auto it{m.function_pointers.find(pointee)}; it != m.function_pointers.end()) return it->second;
        if (const auto it{pointers.find(pointee)}; it != pointers.end()) return it->second;
        const u32 id{next++};
        Put(globals, Op::OpTypePointer, {id, kFunctionStorage, pointee});
        return pointers[pointee] = id;
    }};
    struct EntryPhi {
        size_t at;
        u32 type, result, param, caller;
    };
    std::vector<EntryPhi> entry_phis;
    for (u32 k = 0; k < hb.phis; ++k) {
        const Insn in{Decode(code, hb.insns[k])};
        entry_phis.push_back({in.at, in.type, in.result, 0, 0});
    }
    struct Out {
        u32 value;   // (the value inside; an exit phi's: the phi in the caller)
        u32 type, pointer, param, variable, load;
    };
    std::vector<Out> outs;
    std::unordered_map<u32, u32> out_of;   // (a value: its out)
    for (const u32 x : live_out) outs.push_back({x, m.type_of[x], 0, 0, 0, 0});
    for (const auto& [t, at] : exit_phis) outs.push_back({code[at + 2], code[at + 1], 0, 0, 0, 0});
    for (u32 j = 0; j < outs.size(); ++j) out_of[outs[j].value] = j;
    std::vector<u32> parameter_types;
    for (const u32 x : params) parameter_types.push_back(m.type_of[x]);
    for (const EntryPhi& p : entry_phis) parameter_types.push_back(p.type);
    for (Out& o : outs) parameter_types.push_back(o.pointer = function_pointer(o.type));
    u32 function_type{};
    for (const size_t at : m.function_types) {
        const Insn d{Decode(code, at)};
        if (d.count == parameter_types.size() + 3 && code[at + 2] == uint_t &&
            std::equal(parameter_types.begin(), parameter_types.end(), code.begin() + at + 3)) {
            function_type = d.result;
            break;
        }
    }
    if (!function_type) {
        function_type = next++;
        globals.push_back(static_cast<u32>(parameter_types.size() + 3) << 16 | static_cast<u32>(Op::OpTypeFunction));
        globals.push_back(function_type);
        globals.push_back(uint_t);
        globals.insert(globals.end(), parameter_types.begin(), parameter_types.end());
    }
    const u32 g{next++}, entry{next++}, h2{next++};
    std::unordered_map<u32, u32> value_map, label_map;   // (inside the new function)
    for (const u32 x : params) value_map[x] = next++;
    for (EntryPhi& p : entry_phis) p.param = next++, p.caller = next++;
    for (Out& o : outs) o.param = next++, o.variable = next++, o.load = next++;
    for (const u32 x : clones) value_map[x] = next++;
    label_map[H] = h2;
    const u32 merge_inside{next++};   // (the merge in the new function: it makes the merge's phis and returns)
    label_map[M] = merge_inside;
    // (every other edge out gets a block of its own, which stores the target's phis' values and returns; inside the new function
    // no loop is around a block that left by a conditional break or continue, so that block becomes a selection header, with a
    // new merge that goes on to its target inside)
    std::map<std::pair<u32, u32>, u32> edge_block;
    for (const auto& e : edges)
        if (e.second != M && !edge_block.contains(e)) edge_block[e] = next++;
    std::unordered_map<u32, u32> new_merge;          // (a block: its new merge)
    std::map<std::pair<u32, u32>, u32> phi_parent;   // (a block and its parent: the parent's new merge, its parent now)
    for (u32 b = 0; b < n; ++b) {
        const Block& blk{f.blocks[b]};
        if (!in_r[b] || blk.merge_op != Op::OpNop || blk.term != Op::OpBranchConditional) continue;
        const u32* const w{code.data() + blk.insns.back()};
        const auto leaves{[&](u32 t) { return !in_region(t) && t != M; }};
        if (!leaves(w[2]) && !leaves(w[3])) continue;
        const u32 nm{next++};
        new_merge[blk.label] = nm;
        for (const u32 t : {w[2], w[3]})
            if (!leaves(t)) phi_parent[{t, blk.label}] = nm;
    }
    std::unordered_map<size_t, u32> merge_phi_id;   // (a phi of the merge: its phi inside)
    for (const auto& [t, at] : exit_phis)
        if (t == M) merge_phi_id[at] = next++;
    for (u32 i = 0; i < exits.size(); ++i) constant(i);
    const u32 code_id{next++};
    // (the caller's tests: for each way out but the last, a block that leaves that way and a block for the rest)
    std::vector<std::pair<u32, u32>> tests;
    for (u32 i = 0; i + 1 < exits.size(); ++i) {
        const u32 leaving{next++};
        tests.emplace_back(leaving, next++);
    }
    std::unordered_map<u32, u32> leaving_block;   // (a block outside: the caller's block that branches to it)
    for (u32 i = 0; i < exits.size(); ++i) {
        if (exits[i].way != Exit::Way::Branch) continue;
        leaving_block[exits[i].id] = i + 1 < exits.size() ? tests[i].first : tests.empty() ? H : tests.back().second;
    }
    std::vector<u32> compares;
    for (u32 i = 0; i + 1 < exits.size(); ++i) compares.push_back(next++);

    // ---- an instruction copied with its operands renamed ----
    const auto copy{[&](std::vector<u32>& to, const Insn& in, const std::unordered_map<u32, u32>& values,
                        const std::unordered_map<u32, u32>& labels, u32 result) {
        std::vector<Operand> operands;
        Classify(code, in, words, operands);
        const size_t first{to.size()};
        to.insert(to.end(), code.begin() + in.at, code.begin() + in.at + in.count);
        if (result) to[first + (in.type ? 2 : 1)] = result;
        for (const Operand& o : operands) {
            u32& word{to[first + o.word]};
            const auto& names{o.kind == Kind::Value ? values : labels};
            if (o.kind == Kind::Literal) continue;
            if (const auto it{names.find(word)}; it != names.end()) word = it->second;
        }
    }};

    // ---- the new function ----
    std::vector<u32> fn;
    Put(fn, Op::OpFunction, {uint_t, g, 0, function_type});
    for (const u32 x : params) Put(fn, Op::OpFunctionParameter, {m.type_of[x], value_map[x]});
    for (const EntryPhi& p : entry_phis) Put(fn, Op::OpFunctionParameter, {p.type, p.param});
    for (const Out& o : outs) Put(fn, Op::OpFunctionParameter, {o.pointer, o.param});
    Put(fn, Op::OpLabel, {entry});
    for (const u32 x : clones) copy(fn, Decode(code, m.def[x]), value_map, label_map, value_map[x]);
    Put(fn, Op::OpBranch, {h2});
    const auto store_out{[&](u32 value) {
        if (const auto it{out_of.find(value)}; it != out_of.end() && is_live_out[value])
            Put(fn, Op::OpStore, {outs[it->second].param, value});
    }};
    const auto renamed_value{[&](u32 v) {
        const auto it{value_map.find(v)};
        return it != value_map.end() ? it->second : v;
    }};
    const auto renamed_parent{[&](u32 block, u32 parent) {   // (a phi's parent, in the new function)
        if (const auto it{phi_parent.find({block, parent})}; it != phi_parent.end()) return it->second;
        const auto it{label_map.find(parent)};
        return it != label_map.end() ? it->second : parent;
    }};
    const auto put_phi{[&](u32 type, u32 result, const std::vector<u32>& pairs) {
        fn.push_back(static_cast<u32>(pairs.size() + 3) << 16 | static_cast<u32>(Op::OpPhi));
        fn.push_back(type);
        fn.push_back(result);
        fn.insert(fn.end(), pairs.begin(), pairs.end());
    }};
    for (u32 b = 0; b < n; ++b) {
        if (!in_r[b]) continue;
        const Block& blk{f.blocks[b]};
        Put(fn, Op::OpLabel, {b == h ? h2 : blk.label});
        for (u32 k = 0; k < blk.insns.size(); ++k) {
            const Insn in{Decode(code, blk.insns[k])};
            if (k == blk.phis)
                for (u32 p = 0; p < blk.phis; ++p) store_out(Decode(code, blk.insns[p]).result);
            if (k < blk.phis) {   // (an entry phi: its parameter from the first block, and the back edges)
                std::vector<u32> pairs;
                if (b == h) pairs = {entry_phis[k].param, entry};
                for (u32 i = 3; i + 1 < in.count; i += 2) {
                    const u32 v{code[in.at + i]}, parent{code[in.at + i + 1]};
                    if (b == h && !in_region(parent)) continue;
                    pairs.push_back(renamed_value(v));
                    pairs.push_back(renamed_parent(blk.label, parent));
                }
                put_phi(in.type, in.result, pairs);
                continue;
            }
            if (in.op == Op::OpReturn) {
                Put(fn, Op::OpReturnValue, {constant(exit_code(Exit::Way::Return, 0))});
                continue;
            }
            if (in.op == Op::OpReturnValue) {
                Put(fn, Op::OpReturnValue, {constant(exit_code(Exit::Way::ReturnValue, code[in.at + 1]))});
                continue;
            }
            const bool branch{in.op == Op::OpBranch || in.op == Op::OpBranchConditional || in.op == Op::OpSwitch};
            const auto nm{new_merge.find(blk.label)};
            if (branch && nm != new_merge.end()) Put(fn, Op::OpSelectionMerge, {nm->second, 0});
            const size_t at{fn.size()};
            copy(fn, in, value_map, label_map, 0);
            if (in.result) store_out(in.result);
            if (!branch) continue;
            u32 inside{};   // (with a new merge: the target inside, which the new merge goes on to)
            std::vector<Operand> operands;
            Classify(code, in, words, operands);
            for (const Operand& o : operands) {
                if (o.kind != Kind::Label) continue;
                const u32 t{code[in.at + o.word]};
                if (!in_region(t) && t != M) {
                    fn[at + o.word] = edge_block.at({blk.label, t});
                } else if (nm != new_merge.end()) {
                    inside = fn[at + o.word];
                    fn[at + o.word] = nm->second;
                }
            }
            if (nm == new_merge.end()) continue;
            Put(fn, Op::OpLabel, {nm->second});
            if (inside) Put(fn, Op::OpBranch, {inside});
            else Put(fn, Op::OpUnreachable, {});
        }
    }
    for (const auto& [e, label] : edge_block) {   // (an edge out other than to the merge: the target's phis' values, its code)
        Put(fn, Op::OpLabel, {label});
        for (const auto& [target, at] : exit_phis) {
            if (target != e.second) continue;
            const Insn in{Decode(code, at)};
            for (u32 i = 3; i + 1 < in.count; i += 2)
                if (code[in.at + i + 1] == e.first)
                    Put(fn, Op::OpStore, {outs[out_of.at(in.result)].param, renamed_value(code[in.at + i])});
        }
        Put(fn, Op::OpReturnValue, {constant(exit_code(Exit::Way::Branch, e.second))});
    }
    Put(fn, Op::OpLabel, {merge_inside});   // (the merge: its phis, made here and stored, and its code)
    if (to_merge) {
        std::vector<size_t> made;
        for (const auto& [target, at] : exit_phis) {
            if (target != M) continue;
            const Insn in{Decode(code, at)};
            std::vector<u32> pairs;
            for (u32 i = 3; i + 1 < in.count; i += 2) {
                const u32 v{code[in.at + i]}, parent{code[in.at + i + 1]};
                if (!in_region(parent)) continue;
                pairs.push_back(renamed_value(v));
                pairs.push_back(renamed_parent(M, parent));
            }
            put_phi(in.type, merge_phi_id.at(at), pairs);
            made.push_back(at);
        }
        for (const size_t at : made) Put(fn, Op::OpStore, {outs[out_of.at(code[at + 2])].param, merge_phi_id.at(at)});
        Put(fn, Op::OpReturnValue, {constant(exit_code(Exit::Way::Branch, M))});
    } else {
        Put(fn, Op::OpUnreachable, {});   // (a merge nothing reaches)
    }
    Put(fn, Op::OpFunctionEnd, {});

    // ---- the caller ----
    std::unordered_map<u32, u32> loads, no_labels;   // (a value made inside: its load after the call)
    for (const Out& o : outs)
        if (is_live_out[o.value]) loads[o.value] = o.load;
    std::vector<u32> caller;
    caller.insert(caller.end(), code.begin() + f.at, code.begin() + f.body);
    for (u32 b = 0; b < n; ++b) {
        const Block& blk{f.blocks[b]};
        if (b == h) {
            Put(caller, Op::OpLabel, {H});
            for (const EntryPhi& p : entry_phis) {
                const Insn in{Decode(code, p.at)};
                std::vector<u32> phi{p.type, p.caller};
                for (u32 i = 3; i + 1 < in.count; i += 2)
                    if (!in_region(code[in.at + i + 1])) phi.push_back(code[in.at + i]), phi.push_back(code[in.at + i + 1]);
                caller.push_back(static_cast<u32>(phi.size() + 1) << 16 | static_cast<u32>(Op::OpPhi));
                caller.insert(caller.end(), phi.begin(), phi.end());
            }
            std::vector<u32> call{uint_t, code_id, g};
            call.insert(call.end(), params.begin(), params.end());
            for (const EntryPhi& p : entry_phis) call.push_back(p.caller);
            for (const Out& o : outs) call.push_back(o.variable);
            caller.push_back(static_cast<u32>(call.size() + 1) << 16 | static_cast<u32>(Op::OpFunctionCall));
            caller.insert(caller.end(), call.begin(), call.end());
            for (const Out& o : outs) Put(caller, Op::OpLoad, {o.type, o.load, o.variable});
            const auto leave{[&](const Exit& e) {
                if (e.way == Exit::Way::Branch) return Put(caller, Op::OpBranch, {e.id});
                if (e.way == Exit::Way::Return) return Put(caller, Op::OpReturn, {});
                const auto it{loads.find(e.id)};
                Put(caller, Op::OpReturnValue, {it != loads.end() ? it->second : e.id});
            }};
            if (exits.empty()) Put(caller, Op::OpUnreachable, {});
            for (u32 i = 0; i < exits.size(); ++i) {
                if (i + 1 == exits.size()) {
                    leave(exits[i]);
                    break;
                }
                Put(caller, Op::OpIEqual, {bool_t, compares[i], code_id, constant(i)});
                Put(caller, Op::OpSelectionMerge, {tests[i].second, 0});
                Put(caller, Op::OpBranchConditional, {compares[i], tests[i].first, tests[i].second});
                Put(caller, Op::OpLabel, {tests[i].first});
                leave(exits[i]);
                Put(caller, Op::OpLabel, {tests[i].second});
            }
            continue;
        }
        if (in_r[b]) continue;
        Put(caller, Op::OpLabel, {blk.label});
        if (b == 0)
            for (const Out& o : outs) Put(caller, Op::OpVariable, {o.pointer, o.variable, kFunctionStorage});
        for (const size_t at : blk.insns) {
            const Insn in{Decode(code, at)};
            if (in.op == Op::OpPhi &&
                std::any_of(exit_phis.begin(), exit_phis.end(), [&](const auto& e) { return e.second == at; })) {   // (an exit phi)
                std::vector<u32> phi{in.type, in.result};
                for (u32 i = 3; i + 1 < in.count; i += 2) {
                    const u32 v{code[in.at + i]}, parent{code[in.at + i + 1]};
                    if (in_region(parent)) continue;
                    const auto vi{loads.find(v)};
                    phi.push_back(vi != loads.end() ? vi->second : v);
                    phi.push_back(parent);
                }
                phi.push_back(outs[out_of.at(in.result)].load);
                phi.push_back(leaving_block.at(blk.label));
                caller.push_back(static_cast<u32>(phi.size() + 1) << 16 | static_cast<u32>(Op::OpPhi));
                caller.insert(caller.end(), phi.begin(), phi.end());
                continue;
            }
            copy(caller, in, loads, no_labels, 0);
        }
    }
    caller.insert(caller.end(), code.begin() + f.end - 1, code.begin() + f.end);   // (OpFunctionEnd)

    // ---- the module ----
    out.assign(code.begin(), code.begin() + m.first_function);
    out[3] = next;
    out.insert(out.end(), globals.begin(), globals.end());
    for (u32 i = 0; i < m.functions.size(); ++i) {
        if (i == fi) out.insert(out.end(), caller.begin(), caller.end());
        else out.insert(out.end(), code.begin() + m.functions[i].at, code.begin() + m.functions[i].end);
    }
    out.insert(out.end(), code.begin() + m.functions.back().end, code.end());
    out.insert(out.end(), fn.begin(), fn.end());
    return true;
}

} // Anonymous namespace

u32 ScopeNesting(std::span<const u32> code) {
    Module m;
    if (!Parse(code, m)) return 0;
    u32 deepest{};
    for (const Function& f : m.functions) {
        Shape s;
        if (Analyze(m, f, s)) deepest = std::max(deepest, s.deepest);
    }
    return deepest;
}

u32 BoundScopeNesting(std::vector<u32>& code, u32 levels) {
    std::vector<u32> work, next;
    const std::vector<u32>* current{&code};   // (the module as it stands: code until a construct moves, then work)
    std::vector<u32> left;   // (functions no construct of which could be moved)
    u32 moved{}, before{}, after{};
    for (u32 round = 0; round < 1024; ++round) {
        Module m;
        if (!Parse(*current, m)) break;
        std::vector<Shape> shapes(m.functions.size());
        std::vector<u8> known(m.functions.size(), 0);
        u32 deepest{};
        for (u32 fi = 0; fi < m.functions.size(); ++fi) {
            known[fi] = Analyze(m, m.functions[fi], shapes[fi]);
            if (known[fi]) deepest = std::max(deepest, shapes[fi].deepest);
        }
        if (round == 0) before = deepest;
        after = deepest;
        if (deepest <= levels) break;
        bool outlined{};
        for (u32 fi = 0; fi < m.functions.size() && !outlined; ++fi) {
            const Function& f{m.functions[fi]};
            const Shape& s{shapes[fi]};
            if (!known[fi] || s.deepest <= levels || std::find(left.begin(), left.end(), f.result) != left.end()) continue;
            for (const u32 h : Around(f, s, s.deepest_block)) {
                if (s.depth[h] < levels / 2 || s.depth[h] >= levels) continue;
                if ((outlined = Outline(m, fi, s, h, next))) break;
            }
            if (!outlined) left.push_back(f.result);
        }
        if (!outlined) break;
        work.swap(next);
        current = &work;
        ++moved;
    }
    scope_bound.deepest = std::max(scope_bound.deepest, before);
    scope_bound.deepest_after = std::max(scope_bound.deepest_after, after);
    scope_bound.moved += moved;
    scope_bound.bounded = scope_bound.bounded && after <= levels;
    if (moved) code.swap(work);
    return moved;
}

} // namespace Shader::Backend::SPIRV
