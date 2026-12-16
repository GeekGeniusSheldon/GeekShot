// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) BoundForwardedDepth (msl_depth.h): the nesting of SPIRV-Cross's Metal source bounded in a finished module.
//
// The model, of SPIRV-Cross 6c09849f (MoltenVK 1.4.2's pin; spirv_glsl.cpp unless named otherwise):
// - A result is forwarded: no statement is printed for it, its expression text is printed where it is read (emit_op, 7289-7311),
//   unless it is a temporary. The expression of an operation holds its operands' texts, each in up to 4 brackets.
// - A forwarded expression read twice becomes a temporary, printed once by name (track_expression_read, 12098-12138), except the
//   ones that suppress that count: loads (13097), access chains (13227), OpCopyObject (13840), OpImage (15020), OpSampledImage
//   (8239), and OpCompositeExtract and OpVectorShuffle (13655, 13667, 13932). A read is counted where the text is taken, and not
//   every user takes its operand's text as it is emitted: a forwarded load takes its pointer's only where the load is printed
//   (13035, 13122), an access chain its indices only where the chain is (13233, 11563), and a scalar OpCompositeExtract of a
//   forwarded vector its base only where the extract is printed (13636-13657); consecutive such extracts of one base in an
//   OpCompositeConstruct are printed as one swizzle, one read (build_composite_combiner, 12342-12425). An extract never printed
//   reads nothing, nor does an instruction in a block no branch reaches.
// - Phis are variables assigned at their predecessors' ends; parameters and variables are printed by name. A load from a
//   variable prints the variable's name: a value stored to a Function variable and loaded back is a statement of its own (the
//   store, emit_store_statement) and a name (the load); spirv_cross.cpp 4020-4037 replaces a variable by its value only when that
//   value is a constant.
// - should_forward (12051-12089) stops forwarding an operand that carries 64 dependencies, but the dependencies are inherited
//   through operations only (spirv_cross.cpp 2674-2716): a pure function call's result carries none (13424-13447), so a chain
//   through calls nests without bound, and 64 dependencies of operations wrapping 4 brackets each reach 256. The model counts
//   instructions, not dependencies.
// A value's depth is 0 where SPIRV-Cross prints it by name, otherwise 1 + its operands' deepest (an assignment, lhs = rhs;, adds
// no level). A value is a temporary here only where SPIRV-Cross certainly reads it twice (Reads): two distinct instructions, in
// blocks a branch reaches from the function's first, that take its text as they are emitted (an operation, a call's argument, a
// composite, a store's value, a branch's selector, an image instruction's coordinate, a GLSL.std.450 operand); a vector's scalar
// extracts count both ways, as the instructions that print them and as reads of their own, and the fewer is taken. Any other
// user (a phi's assignment, flush_phi 18154-18210; a load; an access chain; an image instruction's other operands, which a buffer
// may not print; an instruction not known here) is not counted: a read too few calls a temporary forwarded, which only makes the
// model deeper, while a read too many (the first model's: every user, an unprinted extract or one merged into a swizzle among
// them) called forwarded chains temporaries and missed them (reports/2026-11-14-msl-depth2.md). Where an instruction would nest
// deeper than the bound, the operand that would is lowered:
// a scalar or vector value is materialized (its instruction given a new result id, that stored to a Function variable of its own
// and loaded back under the old id, so no use changes; a NoContraction or RelaxedPrecision decoration goes with the operation),
// anything else has its own operands lowered.
#define SPV_ENABLE_UTILITY_CODE   // (spv::HasResultAndType)
#include <spirv/unified1/spirv.hpp11>   // (sirit's: the scoped enums)

#include <algorithm>
#include <cstring>
#include <utility>

#include "shader_recompiler/backend/spirv/msl_depth.h"

namespace Shader::Backend::SPIRV {
namespace {

using Op = spv::Op;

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
    case Op::OpGroupNonUniformQuadSwap: case Op::OpSubgroupBallotKHR:
    case Op::OpSubgroupFirstInvocationKHR: case Op::OpSubgroupAllKHR: case Op::OpSubgroupAnyKHR:
    case Op::OpSubgroupAllEqualKHR: case Op::OpSubgroupReadInvocationKHR: case Op::OpEmitMeshTasksEXT:
    case Op::OpSetMeshOutputsEXT:
        return true;
    default:
        return false;
    }
}

/// Opcodes with no value operand (labels and literals only)
bool NoValues(Op op) {
    switch (op) {
    case Op::OpLabel: case Op::OpBranch: case Op::OpSelectionMerge: case Op::OpLoopMerge: case Op::OpReturn:
    case Op::OpKill: case Op::OpTerminateInvocation: case Op::OpDemoteToHelperInvocation: case Op::OpUnreachable:
    case Op::OpFunctionEnd: case Op::OpFunctionParameter: case Op::OpUndef: case Op::OpLine: case Op::OpNoLine:
    case Op::OpIsHelperInvocationEXT: case Op::OpNop:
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

/// in's operand words that are certainly <id>s (sure) and, for an instruction not known here, every operand word (maybe)
void Operands(std::span<const u32> code, const Insn& in, std::vector<u32>& sure, std::vector<u32>& maybe) {
    sure.clear();
    maybe.clear();
    const u32* const w{code.data() + in.at};
    const u32 n{in.count};
    const u32 first{1 + (in.type ? 1U : 0U) + (in.result ? 1U : 0U)};
    const auto ids{[&](u32 from, u32 to) {
        for (u32 i = from; i < std::min(to, n); ++i) sure.push_back(w[i]);
    }};
    if (NoValues(in.op)) return;
    if (AllIds(in.op)) return ids(first, n);
    if (const u32 leading{ImageLeading(in.op)}) {
        ids(first, first + leading);
        return ids(first + leading + 1, n);   // (the mask's parameters)
    }
    if (GroupOperation(in.op)) {
        ids(first, first + 1);
        return ids(first + 2, n);
    }
    switch (in.op) {
    case Op::OpLoad: case Op::OpCompositeExtract: case Op::OpArrayLength: case Op::OpBranchConditional: case Op::OpSwitch:
        return ids(first, first + 1);
    case Op::OpStore: case Op::OpCopyMemory: case Op::OpCompositeInsert: case Op::OpVectorShuffle:
        return ids(first, first + 2);
    case Op::OpCooperativeMatrixMulAddKHR:
        return ids(first, first + 3);
    case Op::OpExtInst:   // (the set, the instruction's number, then its operands)
        return ids(first + 2, n);
    case Op::OpVariable:   // (the storage class, then the initializer)
        return ids(first + 1, n);
    case Op::OpPhi:   // (value, parent pairs)
        for (u32 i = first; i < n; i += 2) sure.push_back(w[i]);
        return;
    default:
        for (u32 i = first; i < n; ++i) maybe.push_back(w[i]);
        return;
    }
}

/// Printed by name (a phi's variable, a parameter, a variable): depth 0 and never materialized
bool ByName(Op op) {
    return op == Op::OpPhi || op == Op::OpVariable || op == Op::OpFunctionParameter || op == Op::OpUndef ||
           op == Op::OpLabel;
}

/// Read any number of times without becoming a temporary (SPIRV-Cross suppresses their usage count)
bool Suppressed(Op op) {
    switch (op) {
    case Op::OpLoad: case Op::OpAccessChain: case Op::OpInBoundsAccessChain: case Op::OpPtrAccessChain:
    case Op::OpCopyObject: case Op::OpImage: case Op::OpSampledImage: case Op::OpCompositeExtract:
    case Op::OpVectorShuffle: case Op::OpExpectKHR:
        return true;
    default:
        return false;
    }
}

/// An assignment statement (lhs = rhs;): its operands' texts at the statement's own level
bool Assignment(Op op) {
    return op == Op::OpStore || op == Op::OpReturnValue || op == Op::OpCopyMemory;
}

/// Instructions that read each of their <id> operands' text once as SPIRV-Cross emits them (emit_op's callers take their operands
/// with to_expression): not an access chain (its indices are read where the chain is printed), an image query (a buffer's level
/// is not printed), the texel pointer or OpCopyLogical
bool ReadsAll(Op op) {
    switch (op) {
    case Op::OpAccessChain: case Op::OpInBoundsAccessChain: case Op::OpPtrAccessChain: case Op::OpImage: case Op::OpSampledImage:
    case Op::OpImageQuerySize: case Op::OpImageQuerySizeLod: case Op::OpImageQueryLevels: case Op::OpImageQuerySamples:
    case Op::OpImageQueryLod: case Op::OpImageTexelPointer: case Op::OpCopyLogical:
        return false;
    default:
        return AllIds(op);
    }
}

/// Up to two distinct instructions: whether a value is read in two places
struct Two {
    static constexpr u32 kNone{~0U};
    u32 a{kNone}, b{kNone};
    void Add(u32 x) {
        if (a == kNone) {
            a = x;
        } else if (a != x && b == kNone) {
            b = x;
        }
    }
    void Add(const Two& other) {
        if (other.a != kNone) Add(other.a);
        if (other.b != kNone) Add(other.b);
    }
    bool Twice() const { return b != kNone; }
};

struct TypeInfo {
    Op op{};
    u32 a{};   // (vector: its component type; pointer: storage class)
    u32 b{};   // (pointer: pointee)
    size_t at{};   // (its declaration)
    u32 count{};
};

class Model {
public:
    Model(std::span<const u32> code_, u32 levels_, bool conservative_ = false)
        : code{code_}, levels{levels_}, conservative{conservative_} {}

    /// Runs the model over every function; with lower, the values that must be materialized (materialized)
    u32 Run(bool lower_) {
        lower = lower_;
        bound = code[3];
        types.assign(bound, {});
        decorations.assign(bound, 0);
        depth.assign(bound, 0);
        read.assign(bound, {});
        lazy.assign(bound, {});
        alt.assign(bound, {});
        temp.assign(bound, false);
        glsl.assign(bound, false);
        def.assign(bound, kNone);
        materialize.assign(bound, false);
        size_t at{5};
        std::vector<Insn> body;
        while (at < code.size()) {
            const Insn in{Decode(code, at)};
            if (in.count == 0 || at + in.count > code.size()) break;
            Global(in);
            if (in.op == Op::OpFunction) {
                body.clear();
            } else if (in.op == Op::OpFunctionEnd) {
                Function(body);
                body.clear();
            } else if (in_function) {
                body.push_back(in);
            }
            if (in.op == Op::OpFunction) in_function = true;
            if (in.op == Op::OpFunctionEnd) in_function = false;
            at += in.count;
        }
        return deepest;
    }

    static constexpr u32 kNone{~0U};
    std::span<const u32> code;
    u32 levels;
    bool conservative;   // (no value counted a temporary: every use forwarded)
    bool lower{};
    bool in_function{};
    u32 bound{};
    u32 deepest{};
    std::vector<TypeInfo> types;
    std::vector<u8> decorations;   // (bit 0: a decoration that moves with the operation, bit 1: another)
    std::vector<std::pair<size_t, u32>> movable;   // (an OpDecorate that moves: its first word, its target)
    std::vector<u32> depth, def;
    std::vector<Two> read;        // (the instructions that certainly read a value as they are emitted)
    std::vector<Two> lazy, alt;   // (with a vector's scalar extracts as the places that print them, or as reads of their own)
    std::vector<bool> temp;       // (certainly read twice: a temporary)
    std::vector<bool> glsl;       // (an OpExtInstImport of GLSL.std.450)
    std::vector<bool> reach;      // (the current function's instructions in a block a branch reaches)
    std::vector<std::pair<u32, u32>> extracts;   // (a vector, a scalar extract of it: the extract's index)
    std::vector<bool> materialize;
    struct Found {   // (a value to materialize)
        u32 value;
        size_t at;      // (its instruction's first word)
        u32 count;      // (and its words)
        u32 type;
        size_t label;   // (its function's first OpLabel)
    };
    std::vector<Found> found;
    std::vector<Insn> insns;   // (the current function's instructions)
    std::vector<u32> sure, maybe, operands;
    size_t current_label{};

private:
    void Global(const Insn& in) {
        const u32* const w{code.data() + in.at};
        switch (in.op) {
        case Op::OpTypeInt: case Op::OpTypeFloat: case Op::OpTypeBool:
            if (in.result < bound) types[in.result] = {in.op, 0, 0, in.at, in.count};
            break;
        case Op::OpTypeVector:
            if (in.result < bound && in.count >= 3) types[in.result] = {in.op, w[2], 0, in.at, in.count};
            break;
        case Op::OpTypePointer:
            if (in.result < bound && in.count >= 4) types[in.result] = {in.op, w[2], w[3], in.at, in.count};
            break;
        case Op::OpTypeStruct: case Op::OpTypeArray: case Op::OpTypeRuntimeArray: case Op::OpTypeMatrix:
            if (in.result < bound) types[in.result] = {in.op, 0, 0, in.at, in.count};
            break;
        case Op::OpDecorate:
            if (in.count >= 3 && w[1] < bound) {
                const auto decoration{static_cast<spv::Decoration>(w[2])};
                if (decoration == spv::Decoration::NoContraction || decoration == spv::Decoration::RelaxedPrecision) {
                    decorations[w[1]] |= 1;
                    movable.emplace_back(in.at, w[1]);
                } else {
                    decorations[w[1]] |= 2;
                }
            }
            break;
        case Op::OpDecorateId: case Op::OpDecorateString:
            if (in.count >= 2 && w[1] < bound) decorations[w[1]] |= 2;
            break;
        case Op::OpGroupDecorate:
            for (u32 i = 2; i < in.count; ++i)
                if (w[i] < bound) decorations[w[i]] |= 2;
            break;
        case Op::OpExtInstImport:
            if (in.result < bound && in.count >= 6 && std::memcmp(w + 2, "GLSL.std.450", 13) == 0) glsl[in.result] = true;
            break;
        default:
            break;
        }
    }

    bool Value(u32 type) const {   // (a result SPIRV-Cross can make a temporary of)
        if (type >= bound) return false;
        switch (types[type].op) {
        case Op::OpTypeInt: case Op::OpTypeFloat: case Op::OpTypeBool: case Op::OpTypeVector: case Op::OpTypeStruct:
        case Op::OpTypeArray: case Op::OpTypeMatrix:
            return true;
        default:
            return false;
        }
    }
    bool Scalar(u32 type) const {
        if (type >= bound) return false;
        const Op op{types[type].op};
        return op == Op::OpTypeInt || op == Op::OpTypeFloat || op == Op::OpTypeBool;
    }
    bool Vector(u32 type) const { return type < bound && types[type].op == Op::OpTypeVector; }
    /// The words of each of an OpSwitch's literals: its selector's width
    u32 LiteralWords(u32 selector) const {
        if (selector >= bound || def[selector] == kNone) return 1;
        const u32 type{insns[def[selector]].type};
        if (type >= bound || types[type].op != Op::OpTypeInt) return 1;
        return code[types[type].at + 2] > 32 ? 2 : 1;
    }
    bool Materializable(u32 id) const {
        if (id >= bound || def[id] == kNone) return false;
        const Insn& in{insns[def[id]]};
        if (ByName(in.op) || in.op == Op::OpSampledImage || in.op == Op::OpImage || (decorations[id] & 2) != 0) return false;
        return Scalar(in.type) || (in.type < bound && types[in.type].op == Op::OpTypeVector && Scalar(types[in.type].a));
    }
    /// Collects in's local operands (for depth) into operands
    void Locals(const Insn& in) {
        Operands(code, in, sure, maybe);
        operands.clear();
        for (const std::vector<u32>* list : {&sure, &maybe})
            for (const u32 id : *list)
                if (id < bound && def[id] != kNone) operands.push_back(id);
    }
    u32 Raw(const Insn& in) {
        Locals(in);
        u32 deep{};
        for (const u32 id : operands) deep = std::max(deep, depth[id]);
        return Assignment(in.op) ? deep : deep + 1;
    }
    /// The depth in's result has with raw, its expression's
    u32 Result(const Insn& in, u32 raw) const {
        if (ByName(in.op)) return 0;
        if (materialize[in.result]) return 1;   // (its load from a variable)
        if (!conservative && temp[in.result] && !Suppressed(in.op) && Value(in.type)) return 0;   // (a temporary)
        return raw;
    }
    /// Makes id's depth at most limit
    void Lower(u32 id, u32 limit, u32 guard) {
        if (depth[id] <= limit || guard == 0) return;
        if (Materializable(id)) {
            materialize[id] = true;
            const Insn& in{insns[def[id]]};
            found.push_back({id, in.at, in.count, in.type, current_label});
            depth[id] = 1;
            return;
        }
        if (limit == 0) return;
        const Insn in{insns[def[id]]};
        Locals(in);
        const std::vector<u32> inner{operands};
        for (const u32 op : inner)
            if (depth[op] > limit - 1) Lower(op, limit - 1, guard - 1);
        depth[id] = Result(in, Raw(in));
    }

    void Function(const std::vector<Insn>& body) {
        insns = body;
        for (size_t i = 0; i < insns.size(); ++i) {
            const Insn& in{insns[i]};
            if (in.result != 0 && in.result < bound) def[in.result] = static_cast<u32>(i);
            if (in.op == Op::OpLabel && current_label == 0) current_label = in.at;
        }
        Reach();
        extracts.clear();
        for (u32 i = 0; i < insns.size(); ++i)
            if (reach[i]) Reads(i);
        for (const Insn& in : insns)
            if (in.result != 0 && in.result < bound) lazy[in.result] = alt[in.result] = read[in.result];
        for (const auto& [vector, extract] : extracts) {
            if (insns[extract].result < bound) lazy[vector].Add(read[insns[extract].result]);
            alt[vector].Add(extract);
        }
        for (const Insn& in : insns)
            if (in.result != 0 && in.result < bound) temp[in.result] = lazy[in.result].Twice() && alt[in.result].Twice();
        for (size_t i = 0; i < insns.size(); ++i) {
            const Insn in{insns[i]};
            if (ByName(in.op)) {
                if (in.result < bound) depth[in.result] = 0;
                continue;
            }
            u32 raw{Raw(in)};
            if (lower && raw > levels) {
                const std::vector<u32> deep{operands};
                for (const u32 id : deep)
                    if (depth[id] >= levels) Lower(id, levels - 1, levels + 1);
                raw = Raw(in);
            }
            deepest = std::max(deepest, raw);
            if (in.result < bound && in.result != 0) depth[in.result] = Result(in, raw);
        }
        for (const Insn& in : insns)
            if (in.result != 0 && in.result < bound) def[in.result] = kNone;
        current_label = 0;
    }

    /// The blocks a branch reaches from the function's first (SPIRV-Cross prints no other): reach, for each instruction
    void Reach() {
        reach.assign(insns.size(), false);
        std::vector<u32> pending;
        for (u32 i = 0; i < insns.size(); ++i) {
            if (insns[i].op == Op::OpLabel) {
                pending.push_back(i);
                break;
            }
        }
        while (!pending.empty()) {
            const u32 label{pending.back()};
            pending.pop_back();
            if (reach[label]) continue;
            u32 end{label};
            for (; end < insns.size() && (end == label || insns[end].op != Op::OpLabel); ++end) reach[end] = true;
            const Insn& last{insns[end - 1]};
            const u32* const w{code.data() + last.at};
            const auto go{[&](u32 at) {
                if (at < last.count && w[at] < bound && def[w[at]] != kNone && insns[def[w[at]]].op == Op::OpLabel)
                    pending.push_back(def[w[at]]);
            }};
            switch (last.op) {
            case Op::OpBranch:
                go(1);
                break;
            case Op::OpBranchConditional:
                go(2);
                go(3);
                break;
            case Op::OpSwitch: {   // (selector, default, then literal and label pairs)
                go(2);
                const u32 literal{last.count >= 2 ? LiteralWords(w[1]) : 1};
                for (u32 at = 3 + literal; at < last.count; at += literal + 1) go(at);
                break;
            }
            default:
                break;
            }
        }
    }

    /// The values instruction i takes the text of as SPIRV-Cross emits it (read), and the scalar extracts of a vector (extracts)
    void Reads(u32 i) {
        const Insn& in{insns[i]};
        const u32* const w{code.data() + in.at};
        const u32 n{in.count};
        const u32 first{1 + (in.type ? 1U : 0U) + (in.result ? 1U : 0U)};
        const auto once{[&](u32 at) {
            if (at < n && w[at] < bound && def[w[at]] != kNone) read[w[at]].Add(i);
        }};
        switch (in.op) {
        case Op::OpCompositeExtract: {   // (a scalar from a vector by one index: its base's text read where it is printed)
            const u32 base{first < n ? w[first] : 0U};
            if (n == first + 2 && Scalar(in.type) && base < bound && def[base] != kNone && Vector(insns[def[base]].type)) {
                extracts.emplace_back(base, i);
            } else {
                once(first);
            }
            return;
        }
        case Op::OpStore:   // (the value; the pointer's indices are read where it is printed)
            return once(2);
        case Op::OpBranchConditional: case Op::OpSwitch:
            return once(1);
        case Op::OpCompositeInsert: case Op::OpVectorShuffle:
            once(first);
            return once(first + 1);
        case Op::OpExtInst:   // (GLSL.std.450's operands; another set's may not be printed)
            if (first < n && w[first] < bound && glsl[w[first]])
                for (u32 at = first + 2; at < n; ++at) once(at);
            return;
        default:
            break;
        }
        if (ImageLeading(in.op) != 0) return once(first + 1);   // (the coordinate: a buffer drops a level, a sample index)
        if (GroupOperation(in.op)) {
            once(first);
            for (u32 at = first + 2; at < n; ++at) once(at);
            return;
        }
        if (ReadsAll(in.op))
            for (u32 at = first; at < n; ++at) once(at);
    }
};

} // Anonymous namespace

u32 ForwardedDepth(std::span<const u32> code) {
    if (code.size() < 5) return 0;
    Model model{code, MSL_NESTING_LEVELS};
    return model.Run(false);
}

u32 BoundForwardedDepth(std::vector<u32>& code, u32 levels, bool conservative) {
    if (code.size() < 5 || levels < 2) return 0;
    Model model{code, levels, conservative};
    model.Run(true);
    if (model.found.empty()) return 0;
    // (the result types' Function pointer types: the module's own, or new ones after the result type's declaration)
    u32 bound{model.bound};
    std::vector<u32> pointer(bound, 0);
    for (u32 id = 0; id < bound; ++id) {
        const TypeInfo& t{model.types[id]};
        if (t.op == Op::OpTypePointer && t.a == static_cast<u32>(spv::StorageClass::Function) && t.b < bound &&
            pointer[t.b] == 0)
            pointer[t.b] = id;
    }
    std::vector<std::pair<size_t, std::vector<u32>>> inserts;   // (before word, words)
    const auto word{[](Op op, u32 count) { return (count << 16) | static_cast<u32>(op); }};
    for (const Model::Found& f : model.found) {
        if (pointer[f.type] == 0) {
            pointer[f.type] = bound++;
            const TypeInfo& t{model.types[f.type]};
            inserts.push_back({t.at + t.count, {word(Op::OpTypePointer, 4), pointer[f.type],
                                                static_cast<u32>(spv::StorageClass::Function), f.type}});
        }
        const u32 computed{bound++};
        const u32 variable{bound++};
        code[f.at + 2] = computed;   // (the operation's result renamed; the load below takes the old id)
        for (const auto& [decoration_at, target] : model.movable)
            if (target == f.value) code[decoration_at + 1] = computed;
        inserts.push_back({f.label + 2, {word(Op::OpVariable, 4), pointer[f.type], variable,
                                         static_cast<u32>(spv::StorageClass::Function)}});
        inserts.push_back({f.at + f.count, {word(Op::OpStore, 3), variable, computed,
                                            word(Op::OpLoad, 4), f.type, f.value, variable}});
    }
    std::stable_sort(inserts.begin(), inserts.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    std::vector<u32> out;
    out.reserve(code.size() + inserts.size() * 7);
    size_t next{};
    for (size_t i = 0; i <= code.size(); ++i) {
        while (next < inserts.size() && inserts[next].first == i) {
            out.insert(out.end(), inserts[next].second.begin(), inserts[next].second.end());
            ++next;
        }
        if (i < code.size()) out.push_back(code[i]);
    }
    out[3] = bound;
    code = std::move(out);
    return static_cast<u32>(model.found.size());
}

} // namespace Shader::Backend::SPIRV
