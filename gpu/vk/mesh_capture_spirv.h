// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, #1449) The mesh capture's way into a mesh program of the game (vk_draw.cpp mesh_capture_after): a task and a
// mesh module's SPIR-V changed so that a draw of the program writes the corners it makes into a buffer of ours, by a
// slot that names the mesh workgroup. Nothing of Vulkan here, so that tests/mesh_capture_spirv.cpp can run it alone on
// modules pulled out of a local program cache, and spirv-val can check what it makes.
//
// Why: the decorative short blades (program 8a8304edb7bdf4bf) are drawn by a task and a mesh stage whose wind and push
// are worked out IN the mesh stage each frame, from its constant buffers c4 and c5. Their motion is their corners of this
// frame against the same corners with the frame before's c4 and c5. So the program is drawn twice more after the game's
// draw, nothing rasterized: run A with this frame's c4 and c5, run B with the frame before's, both through copies of ours
// (set kSet, bindings kC4 and kC5), both with this frame's camera, list and task stage, so a mesh workgroup of run A
// has the same blades, in the same order, as the one of run B with the same key.
//
// The task module: before OpEmitMeshTasksEXT its workgroup's number goes into payload word kTaskWord, written by the
// workgroup's invocation 0 alone (a branch around the store, joined before the launch). The payload must be
// an array of 32-bit words longer than kTaskWord (the translator sizes it by the program: translate_program.cpp,
// payload_words), else the module is refused. That the word is free is known for the default program alone: its task
// stage keeps three arrays of 256 words from byte 24, so words 775 to 799 of its 800 are not used (read in its stage,
// 2026-12-13). A key named in RX_VK_DLSS_MESHCAP beside it needs its own payload read the same way.
// The mesh module, after its one OpSetMeshOutputsEXT, which must be in the entry point's function outside every branch
// and loop (so that every lane reaches it and it comes before every later store; else the module is refused): the
// subgroup's elected lane takes a slot from the run's counter
// (one atomic; the other lanes add 0 and read the elected lane's by OpGroupNonUniformBroadcastFirst, so no branch is
// added; the workgroup is one subgroup), and every lane writes the slot's
// header (the key, the vertex and primitive counts), every Position store again into the slot's corners, and (run A)
// every triangle's indices packed in a word. A workgroup with no slot (no vertices, a task past the table, a workgroup
// past its task's first kMeshPerTask, the arena full) writes into the arena's trash words instead, as does a store whose
// vertex, component or primitive number is past the slot. A task module that launches along y or z, and a mesh module
// that writes an output outside the entry point's function or through any pointer but one chain (plain or in-bounds) on
// the output itself (by a store, Modf or Frexp), hands an output to a function, or has a branch from before
// OpSetMeshOutputsEXT's block to a block after it, are refused. Run B
// also writes key -> slot + 1 into the map, which the upscale reads (dlss_meshcap.h, shaders/dlss_meshcap.vert). Where things go is in the run's parameters (set kSet, binding
// kParams: dlss_meshcap.h Params), so one module serves both runs.
// The copies must not write the game's memory a second and a third time: the short blades' mesh stage adds to a counter
// of the game's (an atomic on a storage buffer), and with the two runs counting too the moss on the rocks was drawn three
// times (PM, 2026-12-13: "the rocks and dividers duped"). So every atomic of the game's on a storage buffer or memory by
// its address gets the value that leaves the memory as it is (0 for an add, all ones for an and ...), and a module whose
// code that runs stores into the game's memory, or has an atomic that cannot be made harmless, is not patched. A write
// through a pointer whose type was never seen counts as one into the game's memory, and so does an extension's
// instruction that takes a pointer into it and is not one known to only read it (reads_pointers); a module with untyped
// pointers is refused. A copied store must index by 32-bit
// numbers and write triangles as three 32-bit unsigned words.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace mesh_capture_spirv {

constexpr uint32_t kSet = 1;          // (the descriptor set of ours: the program's own are all in set 0)
constexpr uint32_t kArena = 0, kC4 = 1, kC5 = 2, kParams = 3;   // (its bindings)
constexpr uint32_t kTaskWord = 799;   // (the payload word the task's number goes in)
constexpr uint32_t kMeshPerTask = 32; // (the mesh workgroups a task launches at most: the game's EmitMeshTasks min(n, 32))
constexpr uint32_t kSlotHead = 4, kCorners = 96;   // (a slot: its header, then 96 corners of 4 words; run A then 96 words of indices)
constexpr uint32_t kVersion = 6;   // (2: the arena's writes are atomic stores; a workgroup must fit one subgroup. 3: the
                                     // slot is taken by the elected lane and broadcast from it. 4: a workgroup past its
                                     // task's first kMeshPerTask writes into the trash. 5: a corner or triangle number
                                     // past the slot writes into the trash. 6: the task's word by invocation 0 alone)

namespace detail {
enum : uint32_t {
    OpName = 5, OpEntryPoint = 15, OpExecutionMode = 16, OpCapability = 17, OpTypeVoid = 19, OpTypeBool = 20, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23,
    OpTypeArray = 28, OpTypeRuntimeArray = 29, OpTypeStruct = 30, OpTypePointer = 32, OpConstant = 43, OpFunction = 54,
    OpVariable = 59, OpLoad = 61, OpStore = 62, OpAccessChain = 65, OpDecorate = 71, OpMemberDecorate = 72,
    OpCompositeExtract = 81, OpCopyObject = 83, OpBitcast = 124, OpIAdd = 128, OpIMul = 132, OpLogicalAnd = 167, OpSelect = 169, OpIEqual = 170,
    OpINotEqual = 171, OpULessThan = 176, OpShiftLeftLogical = 196, OpBitwiseOr = 197, OpAtomicIAdd = 234,
    OpGroupNonUniformElect = 333, OpGroupNonUniformBroadcastFirst = 338, OpEmitMeshTasksEXT = 5294, OpSetMeshOutputsEXT = 5295,
    OpFunctionEnd = 56, OpFunctionCall = 57, OpInBoundsAccessChain = 66, OpPtrAccessChain = 67, OpImageWrite = 99,
    OpConvertUToPtr = 120, OpCopyMemory = 63, OpAtomicStore = 228, OpAtomicExchange = 229, OpAtomicCompareExchange = 230,
    OpAtomicCompareExchangeWeak = 231, OpAtomicIIncrement = 232, OpAtomicIDecrement = 233, OpAtomicISub = 235,
    OpAtomicSMin = 236, OpAtomicUMin = 237, OpAtomicSMax = 238, OpAtomicUMax = 239, OpAtomicAnd = 240, OpAtomicOr = 241,
    OpAtomicXor = 242, OpLoopMerge = 246, OpSelectionMerge = 247, OpLabel = 248, OpFunctionParameter = 55,
    OpImageTexelPointer = 60, OpAtomicFMinEXT = 5614, OpAtomicFMaxEXT = 5615, OpAtomicFAddEXT = 6035,
    OpExtInstImport = 11, OpExtInst = 12, OpBranch = 249, OpBranchConditional = 250, OpSwitch = 251,
    OpCooperativeMatrixStoreKHR = 4458, OpCooperativeMatrixStoreNV = 5360,
    OpUndef = 1, OpConstantTrue = 41, OpSpecConstantOp = 52, OpArrayLength = 68, OpInBoundsPtrAccessChain = 70,
    OpConvertPtrToU = 117, OpAtomicLoad = 227, OpPhi = 245, OpReturnValue = 254, OpPtrEqual = 401, OpPtrNotEqual = 402,
    OpPtrDiff = 403, OpCooperativeMatrixLoadKHR = 4457, OpCooperativeMatrixLoadNV = 5359,
    OpSubgroupImageBlockWriteINTEL = 5578, OpSubgroupImageMediaBlockWriteINTEL = 5581, OpTensorWriteARM = 4165,
};
constexpr uint32_t kUntypedPointersKHR = 4473;
constexpr uint32_t kModf = 35, kFrexp = 51;   // (GLSL.std.450's two that write through a pointer operand, their last)
constexpr uint32_t kMagic = 0x07230203, kMeshExt = 5365, kTaskExt = 5364, kBuiltIn = 11, kBinding = 33, kDescriptorSet = 34,
                   kBlock = 2, kArrayStride = 6, kOffset = 35, kPosition = 0, kWorkgroupId = 26, kLocalInvocationId = 27,
                   kLocalInvocationIndex = 29,
                   kTriangleIndices = 5296, kInput = 1, kUniform = 2, kStorageBuffer = 12, kPayload = 5402, kScopeDevice = 1,
                   kScopeSubgroup = 3, kPhysicalStorageBuffer = 5349, kImage = 11, kLocalSize = 17, kGroupNonUniformBallot = 64,
                   kVersion14 = 0x10400, kOutputVertices = 26, kOutputPrimitives = 5270;

struct Out {
    std::vector<uint32_t>& w;
    void op(uint32_t code, std::initializer_list<uint32_t> operands) {
        w.push_back((uint32_t)(operands.size() + 1) << 16 | code);
        w.insert(w.end(), operands);
    }
};

/// What both patches read of a module
struct Scan {
    uint32_t bound = 0, version = 0;
    uint32_t lanes = 0;     // (its workgroup's invocations, LocalSize x * y * z; 0: none given)
    uint32_t max_vertices = 0, max_primitives = 0;   // (its OutputVertices and OutputPrimitivesEXT; 0: none given)
    bool ballot = false;    // (it declares GroupNonUniformBallot, which OpGroupNonUniformBroadcast needs)
    size_t entry_at = 0, first_function = 0, last_decorate_end = 0;
    uint32_t model = 0;
    uint32_t u32 = 0, f32 = 0, boolean = 0, u32x3 = 0;
    uint32_t position = 0, indices = 0, workgroup_id = 0, local_id = 0, payload = 0, payload_u32 = 0;
    uint32_t local_index = 0;   // (the LocalInvocationIndex variable; 0: none)
    std::unordered_map<uint32_t, uint32_t> variable_type;   // (a global or function variable -> its pointer type)
    std::unordered_map<uint32_t, uint32_t> builtins;      // (variable -> builtin)
    std::unordered_map<uint32_t, uint32_t> u32_constant;  // (value -> id)
    std::unordered_map<uint32_t, std::string> names;
    std::unordered_map<uint32_t, uint32_t> pointer_class; // (pointer type -> storage class)
    std::unordered_map<uint32_t, uint32_t> pointer_type;  // (pointer type -> pointee)
    struct Chain { uint32_t base; std::vector<uint32_t> indices; };
    std::unordered_map<uint32_t, Chain> chains;
    std::vector<size_t> set_mesh_outputs, emit_mesh_tasks;
    // (each OpSetMeshOutputsEXT's function, and the branches and loops it is inside: their merge blocks not reached yet)
    std::vector<std::pair<uint32_t, size_t>> set_mesh_outputs_in;
    uint32_t payload_words = 0;   // (the payload's length when it is an array of 32-bit words; 0: another type)
    std::unordered_map<uint32_t, uint32_t> constant_value;   // (a one-word constant -> its value)
    // (a pointer made from another -> that one: chains of every kind and copies, so a pointer's variable is found)
    std::unordered_map<uint32_t, uint32_t> made_from;
    /// The id a value was first made from: followed to its end (each id is made once, from ids made before it, so the
    /// walk ends within as many steps as there are made ids); 0 when it does not (a malformed module), which callers take
    /// as "may be anything", never as "not an output" (BeanBot F19 on #4044: a walk cut at 64 links hid an output)
    uint32_t root_of(uint32_t id) const {
        for (size_t steps = 0; steps <= made_from.size(); steps++) {
            const auto m = made_from.find(id);
            if (m == made_from.end()) return id;
            id = m->second;
        }
        return 0;
    }
    // (the game's writes to memory: the atomics on it, by place, and whether code that runs stores into it otherwise)
    std::unordered_map<size_t, uint32_t> harmless;   // (an atomic's place -> the value operand's place's new value; ~0u: 0)
    std::vector<std::pair<uint32_t, size_t>> writes; // (a store or an atomic that cannot be made harmless: its function, place)
    std::unordered_map<uint32_t, std::vector<uint32_t>> calls;   // (function -> the functions it calls)
    uint32_t main = 0;
    std::unordered_set<uint32_t> glsl;   // (every GLSL.std.450 import: a module may import it twice (the fresh review 3))
    std::vector<size_t> pointer_writes;  // (Modf and Frexp: they write through their last operand, as a store does)
    std::unordered_map<uint32_t, uint32_t> value_type;   // (an integer or vector value -> its type: constants, results)
    std::unordered_set<uint32_t> int32_types;             // (the 32-bit integer types, signed or not)
};

/// Whether an instruction of `code` that takes a pointer into the game's memory only reads it, hands it on, or is a write
/// scan judges itself (stores, atomics, Modf and Frexp, ...). An extension's instruction not on the list that takes
/// such a pointer is counted as a write: a list of what may only read is kept rather than one of what writes, so that an
/// instruction this file does not know (a new extension's store) refuses the module instead of slipping through (the
/// fresh review 3 on #4044). (No core instruction off the list can write through a pointer in a module for Vulkan: the
/// ones that can are the Kernel capability's, or need Addresses or untyped pointers. A few off it can carry a pointer
/// on (OpCompositeConstruct, OpCompositeExtract, OpCopyLogical), and the pointer they give gets its type as any does.)
inline bool reads_pointers(uint32_t code) {
    switch (code) {
    case OpFunction: case OpFunctionParameter: case OpFunctionCall: case OpVariable: case OpImageTexelPointer: case OpLoad:
    case OpStore: case OpCopyMemory: case OpAccessChain: case OpInBoundsAccessChain: case OpPtrAccessChain:
    case OpArrayLength: case OpInBoundsPtrAccessChain: case OpCopyObject: case OpConvertPtrToU: case OpConvertUToPtr:
    case OpBitcast: case OpSelect: case OpPhi: case OpReturnValue: case OpAtomicLoad: case OpAtomicStore:
    case OpAtomicExchange: case OpAtomicCompareExchange: case OpAtomicCompareExchangeWeak: case OpAtomicIIncrement:
    case OpAtomicIDecrement: case OpAtomicIAdd: case OpAtomicISub: case OpAtomicSMin: case OpAtomicUMin: case OpAtomicSMax:
    case OpAtomicUMax: case OpAtomicAnd: case OpAtomicOr: case OpAtomicXor: case OpAtomicFAddEXT: case OpAtomicFMinEXT:
    case OpAtomicFMaxEXT: case OpPtrEqual: case OpPtrNotEqual: case OpPtrDiff: case OpExtInst: case OpImageWrite:
    case OpCooperativeMatrixLoadKHR: case OpCooperativeMatrixLoadNV: case OpCooperativeMatrixStoreKHR:
    case OpCooperativeMatrixStoreNV:
        return true;
    default: return false;
    }
}

/// The fewest words an instruction of `code` has that scan or a patch reads at a fixed place (1: any): a shorter one is
/// a broken module, not an instruction to read past (the fresh review 2 on #4044: a cut last instruction read past `in`,
/// and a cut atomic's value was written past its copy)
inline uint32_t fewest_words(uint32_t code) {
    switch (code) {
    case OpName: case OpTypeBool: case OpLabel: case OpBranch: return 2;
    case OpTypeFloat: case OpStore: case OpCopyMemory: case OpFunctionParameter: case OpSelectionMerge: case OpSwitch:
    case OpExtInstImport: case OpSetMeshOutputsEXT: case OpCooperativeMatrixStoreKHR: case OpDecorate: case OpExecutionMode:
        return 3;
    case OpEntryPoint: case OpTypeInt: case OpTypeVector: case OpTypePointer: case OpTypeArray: case OpConstant: case OpVariable:
    case OpLoopMerge: case OpBranchConditional: case OpFunctionCall: case OpAccessChain: case OpInBoundsAccessChain:
    case OpCopyObject: case OpBitcast: case OpConvertUToPtr: case OpEmitMeshTasksEXT: case OpCooperativeMatrixStoreNV:
        return 4;
    case OpFunction: case OpPtrAccessChain: case OpExtInst: case OpAtomicStore: return 5;
    case OpImageTexelPointer: case OpAtomicIIncrement: case OpAtomicIDecrement: return 6;
    case OpAtomicExchange: case OpAtomicIAdd: case OpAtomicISub: case OpAtomicSMin: case OpAtomicUMin: case OpAtomicSMax:
    case OpAtomicUMax: case OpAtomicAnd: case OpAtomicOr: case OpAtomicXor: case OpAtomicFAddEXT: case OpAtomicFMinEXT:
    case OpAtomicFMaxEXT: return 7;
    case OpAtomicCompareExchange: case OpAtomicCompareExchangeWeak: return 9;
    default: return 1;
    }
}

inline bool scan(const std::vector<uint32_t>& in, Scan& s, const char*& why) {
    const size_t n = in.size();
    if (n < 6 || in[0] != kMagic) return why = "not SPIR-V", false;
    s.bound = in[3], s.version = in[1];
    std::unordered_map<uint32_t, uint32_t> ptr_type;       // (a pointer's id -> its type: variables, chains, by address)
    std::unordered_map<uint32_t, uint32_t> int_width;       // (an integer type -> its width; signed in bit 8)
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> array_of;   // (an array type -> its element type, length id)
    std::unordered_set<uint32_t> vector_types;
    std::vector<uint32_t> merges;   // (the merge blocks of the branches and loops open at this place of the function)
    uint32_t function = 0;
    std::vector<std::tuple<size_t, uint32_t, uint32_t, uint32_t>> atomics;   // (place, opcode, function, pointer)
    // (what a pointer points into: 0 memory of the invocation's or the workgroup's own (or an output), 1 the game's memory
    // (a storage buffer, memory by its address, an image), 2 not known: a pointer whose type was never seen, taken as the
    // game's memory and never made harmless (the fresh review 2 on #4044: pointers by OpSelect or OpLoad were taken as not
    // the game's, so a store through them was let through))
    const auto memory_class = [&](uint32_t pointer) -> int {
        const auto t = ptr_type.find(pointer);
        if (t == ptr_type.end()) return 2;
        const auto c = s.pointer_class.find(t->second);
        if (c == s.pointer_class.end()) return 2;
        // (not Uniform: from SPIR-V 1.4 on a uniform block cannot be written (BufferBlock is gone), and counting its many
        // chains would only make more ids a word of another instruction may be taken for (review 7 on #4044))
        return c->second == kStorageBuffer || c->second == kPhysicalStorageBuffer || c->second == kImage ? 1 : 0;
    };
    for (size_t at = 5; at < n;) {
        const uint32_t count = in[at] >> 16, code = in[at] & 0xffff;
        if (!count || at + count > n || count < fewest_words(code)) return why = "a broken instruction", false;
        const uint32_t* a = &in[at];
        switch (code) {
        case OpName:
            if (count >= 3) s.names[a[1]] = std::string(reinterpret_cast<const char*>(&a[2]), strnlen(reinterpret_cast<const char*>(&a[2]), (count - 2) * 4));
            break;
        case OpCapability:
            if (count == 2 && a[1] == kGroupNonUniformBallot) s.ballot = true;
            // (an untyped pointer has no class here: a write through one could not be told from a write of the
            // invocation's own (review 7 on #4044))
            if (count == 2 && a[1] == kUntypedPointersKHR) return why = "it uses untyped pointers", false;
            break;
        case OpExecutionMode:
            if (count == 6 && a[2] == kLocalSize) s.lanes = a[3] * a[4] * a[5];
            if (count == 4 && a[2] == kOutputVertices) s.max_vertices = a[3];
            if (count == 4 && a[2] == kOutputPrimitives) s.max_primitives = a[3];
            break;
        case OpEntryPoint:
            if (s.entry_at) return why = "more than one entry point", false;
            s.entry_at = at, s.model = a[1], s.main = a[2];
            break;
        case OpDecorate:
            if (count == 4 && a[2] == kBuiltIn) s.builtins[a[1]] = a[3];
            s.last_decorate_end = at + count;
            break;
        case OpMemberDecorate: s.last_decorate_end = at + count; break;
        case OpTypeBool: s.boolean = a[1]; break;
        case OpTypeInt:
            if (a[2] == 32 && a[3] == 0 && !s.u32) s.u32 = a[1];
            int_width[a[1]] = a[2] | (a[3] ? 0x100u : 0u);
            if (a[2] == 32) s.int32_types.insert(a[1]);
            break;
        case OpTypeFloat:
            if (a[2] == 32 && !s.f32) s.f32 = a[1];
            break;
        case OpTypeVector:
            if (s.u32 && a[2] == s.u32 && a[3] == 3 && !s.u32x3) s.u32x3 = a[1];
            vector_types.insert(a[1]);
            break;
        case OpTypePointer:
            s.pointer_class[a[1]] = a[2], s.pointer_type[a[1]] = a[3];
            if (a[2] == kPayload && s.u32 && a[3] == s.u32 && !s.payload_u32) s.payload_u32 = a[1];
            break;
        case OpConstant:
            if (count == 4 && s.u32 && a[1] == s.u32 && !s.u32_constant.count(a[3])) s.u32_constant[a[3]] = a[2];
            if (count == 4) s.constant_value[a[2]] = a[3];
            break;
        case OpTypeArray:
            if (count == 4) array_of[a[1]] = {a[2], a[3]};
            break;
        case OpVariable:
            s.variable_type[a[2]] = a[1], ptr_type[a[2]] = a[1];
            if (a[3] == kPayload) s.payload = a[2];
            break;
        case OpFunction:
            if (!s.first_function) s.first_function = at;
            function = a[2], merges.clear();
            break;
        case OpFunctionEnd: function = 0; break;
        case OpSelectionMerge:
        case OpLoopMerge: merges.push_back(a[1]); break;
        case OpLabel:
            while (!merges.empty() && merges.back() == a[1]) merges.pop_back();
            break;
        case OpFunctionCall: s.calls[function].push_back(a[3]); break;
        case OpAccessChain:
        case OpInBoundsAccessChain:   // (the same operands: a chain the patch can copy, BeanBot F18 on #4044)
            if (count >= 5) s.chains[a[2]] = {a[3], std::vector<uint32_t>(a + 4, a + count)};
            ptr_type[a[2]] = a[1], s.made_from[a[2]] = a[3];
            break;
        case OpPtrAccessChain: ptr_type[a[2]] = a[1], s.made_from[a[2]] = a[3]; break;
        case OpCopyObject:
        case OpBitcast:
            if (count >= 4) s.made_from[a[2]] = a[3], ptr_type[a[2]] = a[1];
            break;
        case OpConvertUToPtr:
        case OpImageTexelPointer:   // (an image atomic's pointer: the translator's image atomics)
        case OpFunctionParameter:   // (a pointer handed to a function: the translator's storage CAS helpers)
            ptr_type[a[2]] = a[1];
            break;
        case OpStore:
        case OpAtomicStore:
        case OpCopyMemory:
        case OpCooperativeMatrixStoreKHR:
        case OpCooperativeMatrixStoreNV:
            if (memory_class(a[1])) s.writes.push_back({function, at});
            break;
        case OpImageWrite:
        case OpSubgroupImageBlockWriteINTEL:
        case OpSubgroupImageMediaBlockWriteINTEL:
        case OpTensorWriteARM:   // (writes by an image's or a tensor's handle, not a pointer (review 7 on #4044))
            s.writes.push_back({function, at});
            break;
        case OpExtInstImport:
            if (std::string(reinterpret_cast<const char*>(&a[2]), strnlen(reinterpret_cast<const char*>(&a[2]), (count - 2) * 4)) == "GLSL.std.450")
                s.glsl.insert(a[1]);
            break;
        case OpExtInst:   // (Modf and Frexp store into their last operand: a write like a store's (the fresh review 2))
            if (s.glsl.count(a[3]) && (a[4] == kModf || a[4] == kFrexp)) {
                if (count < 7) return why = "a broken instruction", false;
                s.pointer_writes.push_back(at);
                if (memory_class(a[count - 1])) s.writes.push_back({function, at});
            }
            break;
        case OpAtomicExchange: case OpAtomicCompareExchange: case OpAtomicCompareExchangeWeak: case OpAtomicIIncrement:
        case OpAtomicIDecrement: case OpAtomicIAdd: case OpAtomicISub: case OpAtomicSMin: case OpAtomicUMin: case OpAtomicSMax:
        case OpAtomicUMax: case OpAtomicAnd: case OpAtomicOr: case OpAtomicXor:
        case OpAtomicFAddEXT: case OpAtomicFMinEXT: case OpAtomicFMaxEXT:   // (no harmless value made for them: refused)
            if (const int m = memory_class(a[3]); m == 1) atomics.push_back({at, code, function, a[1]});
            else if (m == 2) s.writes.push_back({function, at});   // (not known what it adds to: not changed, refused)
            break;
        case OpSetMeshOutputsEXT:
            s.set_mesh_outputs.push_back(at);
            s.set_mesh_outputs_in.push_back({function, merges.size()});
            break;
        case OpEmitMeshTasksEXT: s.emit_mesh_tasks.push_back(at); break;
        }
        // (the types of values: every value of a pointer type made in a function, by OpSelect, OpPhi, OpLoad, a call,
        // OpUndef ..., so that a write through it is judged by where it points (the fresh review 2 on #4044); every
        // integer or vector value, so that a copy is made only of 32-bit numbers and three-word triangles (the fresh
        // review 3: a 64-bit index or signed triangle indices made the patched module invalid SPIR-V). In a function an
        // instruction whose first operand is a type has its result type there and its result id next; outside one, the
        // constants and OpUndef)
        if (count >= 3 && (function || code == OpUndef || (code >= OpConstantTrue && code <= OpSpecConstantOp))) {
            if (s.pointer_class.count(a[1]) && !ptr_type.count(a[2])) ptr_type[a[2]] = a[1];
            if (int_width.count(a[1]) || vector_types.count(a[1])) s.value_type[a[2]] = a[1];
        }
        // (an extension's instruction not on reads_pointers' list that takes a pointer into the game's memory: counted as
        // a write (the fresh review 3 on #4044). The core instructions are all known: in a module for Vulkan, those
        // that may write through a pointer are on the list or are judged above, so they are not looked at, and their literals
        // (an OpSwitch case, an image operand mask) are not taken for ids (review 7). Every word of an extension's
        // instruction is looked at, literals too, so only a known pointer counts; a literal equal to one's id can only
        // refuse. A pointer result's own type and id are not its operands)
        if (function && code >= 4096 && count > 1 && !reads_pointers(code))
            for (uint32_t k = s.pointer_class.count(a[1]) ? 3 : 1; k < count; k++)
                if (memory_class(a[k]) == 1) {
                    s.writes.push_back({function, at});
                    break;
                }
        at += count;
    }
    if (function) return why = "a function without its OpFunctionEnd", false;   // (a cut module (review 7 on #4044))
    for (const auto& [var, b] : s.builtins) {
        if (b == kPosition) s.position = var;
        if (b == kTriangleIndices) s.indices = var;
        if (b == kWorkgroupId) s.workgroup_id = var;
        if (b == kLocalInvocationId) s.local_id = var;
        if (b == kLocalInvocationIndex) s.local_index = var;
    }
    if (!s.entry_at || !s.first_function || !s.last_decorate_end) return why = "no entry point, function or decoration", false;
    if (!s.u32 || !s.u32x3) return why = "no 32-bit unsigned type", false;
    if (s.payload) {   // (the payload's type: an array of 32-bit unsigned words, and its length)
        const auto ptr = s.variable_type.find(s.payload);
        const auto pointee = ptr == s.variable_type.end() ? s.pointer_type.end() : s.pointer_type.find(ptr->second);
        const auto arr = pointee == s.pointer_type.end() ? array_of.end() : array_of.find(pointee->second);
        const auto len = arr == array_of.end() ? s.constant_value.end() : s.constant_value.find(arr->second.second);
        if (len != s.constant_value.end() && arr->second.first == s.u32) s.payload_words = len->second;
    }
    // (an atomic of the game's on its memory: the value that leaves it as it is, as a 32-bit constant; one with none (an
    // exchange, a compare, an increment, a 64-bit one) is a write that cannot be made harmless)
    for (const auto& [at, code, fn, type] : atomics) {
        const auto w = int_width.find(type);
        const bool is32 = w != int_width.end() && (w->second & 0xff) == 32, sgn = w != int_width.end() && (w->second & 0x100);
        uint32_t v = 0;
        bool ok = is32 && !sgn;   // (a signed one would need a signed value: refused)
        switch (code) {
        case OpAtomicIAdd: case OpAtomicISub: case OpAtomicOr: case OpAtomicXor: case OpAtomicUMax: v = 0; break;
        case OpAtomicAnd: case OpAtomicUMin: v = ~0u; break;
        case OpAtomicSMax: v = 0x80000000u; break;
        case OpAtomicSMin: v = 0x7fffffffu; break;
        default: ok = false;
        }
        if (ok) s.harmless[at] = v;
        else s.writes.push_back({fn, at});
    }
    return true;
}

inline uint32_t constant(Scan& s, Out& types, uint32_t v);

/// Whether code that runs (the entry point and the functions it calls) has a write of the game's memory left
inline bool writes_left(const Scan& s) {
    std::unordered_set<uint32_t> runs{s.main};
    std::vector<uint32_t> todo{s.main};
    while (!todo.empty()) {
        const uint32_t f = todo.back();
        todo.pop_back();
        if (const auto c = s.calls.find(f); c != s.calls.end())
            for (const uint32_t g : c->second)
                if (runs.insert(g).second) todo.push_back(g);
    }
    for (const auto& [fn, at] : s.writes)
        if (runs.count(fn)) return true;
    return false;
}

/// An instruction as it is, or (an atomic of the game's on its memory) with the value that leaves the memory as it is
inline void copy_instruction(const std::vector<uint32_t>& in, size_t at, Scan& s, Out& types, std::vector<uint32_t>& out) {
    const uint32_t count = in[at] >> 16;
    const size_t first = out.size();
    out.insert(out.end(), in.begin() + at, in.begin() + at + count);
    if (const auto h = s.harmless.find(at); h != s.harmless.end()) out[first + 6] = constant(s, types, h->second);
}

/// The entry point at `at` with the ids `add` put at the end of its interface: those the patch adds (always), and,
/// from SPIR-V 1.4 on, where the interface must name every global the entry point uses, the ones the patch reads that
/// the module's own code may not use (`if_used`: each one not named there yet)
inline void entry_with(const std::vector<uint32_t>& in, size_t at, const Scan& s, std::initializer_list<uint32_t> add,
                       std::initializer_list<uint32_t> if_used, std::vector<uint32_t>& out) {
    const uint32_t count = in[at] >> 16;
    std::vector<uint32_t> more(add);
    if (s.version >= 0x10400)
        for (const uint32_t v : if_used) {
            bool named = false;
            for (uint32_t k = 3; k < count; k++) named |= in[at + k] == v;
            if (v && !named) more.push_back(v);
        }
    out.push_back((count + (uint32_t)more.size()) << 16 | (in[at] & 0xffffu));
    out.insert(out.end(), in.begin() + (ptrdiff_t)at + 1, in.begin() + (ptrdiff_t)(at + count));
    out.insert(out.end(), more.begin(), more.end());
}

/// The id of a u32 constant, made in `types` when the module has none
inline uint32_t constant(Scan& s, Out& types, uint32_t v) {
    if (const auto it = s.u32_constant.find(v); it != s.u32_constant.end()) return it->second;
    const uint32_t id = s.bound++;
    types.op(OpConstant, {s.u32, id, v});
    s.u32_constant[v] = id;
    return id;
}
}   // namespace detail

/// in: a task module. out: the same, its workgroup's number stored in payload word kTaskWord before it launches the mesh
/// workgroups (true). Else out is left alone and *why says what was missing
inline bool patch_task(const std::vector<uint32_t>& in, std::vector<uint32_t>& out, const char** why = nullptr) {
    using namespace detail;
    const char* dummy;
    const char*& reason = why ? *why : dummy;
    Scan s;
    if (!scan(in, s, reason)) return false;
    if (s.model != kTaskExt) return reason = "not a task module", false;
    if (s.emit_mesh_tasks.size() != 1) return reason = "not one OpEmitMeshTasksEXT", false;
    {   // (its mesh workgroups along x alone: the map's key is the task's number * kMeshPerTask + the workgroup's x)
        const size_t e = s.emit_mesh_tasks[0];
        const auto one = [&](uint32_t id) {
            const auto v = s.constant_value.find(id);
            return v != s.constant_value.end() && v->second == 1;
        };
        if (!one(in[e + 2]) || !one(in[e + 3])) return reason = "its OpEmitMeshTasksEXT launches along y or z", false;
    }
    if (!s.payload || !s.payload_u32 || !s.workgroup_id) return reason = "no payload or no workgroup id", false;
    if (s.payload_words <= kTaskWord) return reason = "its payload is not an array of more than 799 32-bit words", false;
    {   // (the word reaches the mesh stage only in the payload the launch hands on: its operand is optional (review 8))
        const size_t e = s.emit_mesh_tasks[0];
        if ((in[e] >> 16) < 5 || in[e + 4] != s.payload) return reason = "its OpEmitMeshTasksEXT hands on no payload, or another", false;
    }
    if (writes_left(s)) return reason = "its code writes the game's memory otherwise than by a harmless atomic", false;
    // (the patch adds to the entry point's interface, which every global the entry point uses must be in from 1.4 on)
    if (s.version < kVersion14) return reason = "SPIR-V before 1.4: the patch adds to the entry point's interface", false;
    // (the workgroup's invocation 0 alone writes the word: the payload is the workgroup's, and the same word written by
    // every invocation with no order between them is a data race, the same value or not (BeanBot F20 on #4044). Its
    // number: the module's LocalInvocationIndex, or one of ours)
    uint32_t index_type = s.u32;
    if (s.local_index) {
        const auto t = s.variable_type.find(s.local_index);
        const auto p = t == s.variable_type.end() ? s.pointer_type.end() : s.pointer_type.find(t->second);
        if (p == s.pointer_type.end() || !s.int32_types.count(p->second))
            return reason = "its LocalInvocationIndex is not a 32-bit integer", false;
        index_type = p->second;
    }
    std::vector<uint32_t> types;
    Out ty{types};
    const uint32_t word = constant(s, ty, kTaskWord), zero = constant(s, ty, 0), ones = constant(s, ty, ~0u);
    const uint32_t smin = constant(s, ty, 0x80000000u), smax = constant(s, ty, 0x7fffffffu);
    (void)ones, (void)smin, (void)smax;
    if (!s.boolean) ty.op(OpTypeBool, {s.boolean = s.bound++});
    const uint32_t local_index = s.local_index ? s.local_index : s.bound++;
    if (!s.local_index) {   // (an Input u32 LocalInvocationIndex of ours, its pointer type the module's if it has one)
        uint32_t in_u32 = 0;
        for (const auto& [ptr, cls] : s.pointer_class)
            if (cls == kInput && s.pointer_type[ptr] == s.u32) in_u32 = ptr;
        if (!in_u32) ty.op(OpTypePointer, {in_u32 = s.bound++, kInput, s.u32});
        ty.op(OpVariable, {in_u32, local_index, kInput});
    }
    out.clear();
    out.reserve(in.size() + types.size() + 48);
    Out o{out};
    out.insert(out.end(), in.begin(), in.begin() + 5);
    const size_t n = in.size();
    for (size_t at = 5; at < n;) {
        const uint32_t count = in[at] >> 16;
        if (at == s.first_function) out.insert(out.end(), types.begin(), types.end());
        if (at == s.emit_mesh_tasks[0]) {
            // (if (LocalInvocationIndex == 0) payload[kTaskWord] = WorkgroupId.x; then every invocation, joined again,
            // launches: OpEmitMeshTasksEXT ends a block, so this block now branches, and the launch has a block of its own)
            const uint32_t li = s.bound++, first = s.bound++, write = s.bound++, join = s.bound++, v = s.bound++, x = s.bound++,
                           p = s.bound++;
            o.op(OpLoad, {index_type, li, local_index});
            o.op(OpIEqual, {s.boolean, first, li, zero});
            o.op(OpSelectionMerge, {join, 0});
            o.op(OpBranchConditional, {first, write, join});
            o.op(OpLabel, {write});
            o.op(OpLoad, {s.u32x3, v, s.workgroup_id});
            o.op(OpCompositeExtract, {s.u32, x, v, 0});
            o.op(OpAccessChain, {s.payload_u32, p, s.payload, word});
            o.op(OpStore, {p, x});
            o.op(OpBranch, {join});
            o.op(OpLabel, {join});
        }
        if (at == s.entry_at && s.local_index)   // (what the store and the test read)
            entry_with(in, at, s, {}, {s.workgroup_id, s.payload, s.local_index}, out);
        else if (at == s.entry_at)               // (... and our LocalInvocationIndex, always named)
            entry_with(in, at, s, {local_index}, {s.workgroup_id, s.payload}, out);
        else copy_instruction(in, at, s, ty, out);
        at += count;
        if (at == s.last_decorate_end && !s.local_index) o.op(OpDecorate, {local_index, kBuiltIn, kLocalInvocationIndex});
    }
    out[3] = s.bound;
    return true;
}

/// in: a mesh module (the translator's: its outputs through Position and PrimitiveTriangleIndicesEXT arrays indexed by the
/// vertex or primitive, its constant buffers named c0, c3, c4 ...). out: the same with c4 and c5 read from our set, and
/// what it draws copied into the arena (true). Else out is left alone and *why says what was missing.
/// subgroup_lanes: the lanes the device's subgroups are known to hold in a mesh stage (vk_draw.cpp mesh_capture_variant:
/// 32 where the stage is pinned to 32, the fixed size where the device has one, else 0). The workgroup's slot is taken
/// by its lane 0 and handed to the others by a subgroup broadcast, so a workgroup with more lanes than one subgroup holds
/// is refused: its later subgroups would write into another workgroup's slot
inline bool patch_mesh(const std::vector<uint32_t>& in, std::vector<uint32_t>& out, const char** why = nullptr,
                       uint32_t subgroup_lanes = 32) {
    using namespace detail;
    const char* dummy;
    const char*& reason = why ? *why : dummy;
    Scan s;
    if (!scan(in, s, reason)) return false;
    if (s.model != kMeshExt) return reason = "not a mesh module", false;
    if (s.set_mesh_outputs.size() != 1) return reason = "not one OpSetMeshOutputsEXT", false;
    // (the slot's code goes in right after it, for every lane, before every later store: so it must be in the entry
    // point's own function, outside every branch and loop, where all lanes reach it and it comes before what follows)
    if (s.set_mesh_outputs_in[0].first != s.main || s.set_mesh_outputs_in[0].second)
        return reason = "OpSetMeshOutputsEXT is inside a branch or a loop, or outside the entry point's function", false;
    if (!s.lanes || s.lanes > subgroup_lanes) return reason = "its workgroup may be more than one subgroup", false;
    // (a slot holds kCorners corners and kCorners triangles: a module that may write more would write past its slot,
    // its copies indexed by the game's own vertex and primitive numbers)
    if (!s.max_vertices || s.max_vertices > kCorners || !s.max_primitives || s.max_primitives > kCorners)
        return reason = "its outputs are more than a slot holds", false;
    if (s.version < kVersion14) return reason = "SPIR-V before 1.4: the patch adds to the entry point's interface", false;
    if (!s.position || !s.indices || !s.workgroup_id || !s.payload || !s.payload_u32 || !s.f32 || !s.boolean)
        return reason = "no Position, triangle indices, workgroup id, payload, float or bool", false;
    if (s.payload_words <= kTaskWord) return reason = "its payload is not an array of more than 799 32-bit words", false;
    std::unordered_set<uint32_t> c4, c5;
    for (const auto& [id, name] : s.names) {
        if (name == "c4") c4.insert(id);
        if (name == "c5") c5.insert(id);
    }
    if (c4.empty() || c5.empty()) return reason = "no constant buffers named c4 and c5", false;
    if (writes_left(s)) return reason = "its code writes the game's memory otherwise than by a harmless atomic", false;
    const size_t after = s.set_mesh_outputs[0] + (in[s.set_mesh_outputs[0]] >> 16);
    const uint32_t vertices = in[s.set_mesh_outputs[0] + 1], primitives = in[s.set_mesh_outputs[0] + 2];
    // (every store of a corner or a triangle after the outputs are set, none before; all in the entry point's function,
    // where the copy put beside each one reads the slot that function took)
    const size_t n = in.size();
    std::unordered_map<size_t, uint32_t> copies;   // (a store's place -> 1 a corner's component, 2 a triangle's indices)
    uint32_t in_function = 0;
    // (a pointer into Position or the triangle indices, however it was made: a write through one the patch does not
    // copy, a chain on the variable itself, would leave that geometry out of the capture, BeanBot F18 on #4044)
    const auto into_output = [&](uint32_t pointer) {
        const uint32_t v = s.root_of(pointer);
        return v == 0 || v == s.position || v == s.indices;   // (0: no end found: taken as an output, so refused)
    };
    for (size_t at = 5; at < n;) {
        const uint32_t count = in[at] >> 16, code = in[at] & 0xffff;
        if (code == OpFunction) in_function = in[at + 2];
        if (code == OpFunctionCall)
            for (uint32_t k = 4; k < count; k++)
                if (into_output(in[at + k])) return reason = "an output handed to a function", false;
        if (code == OpCopyMemory && (into_output(in[at + 1]) || into_output(in[at + 2])))
            return reason = "an output copied as memory", false;
        if (code == OpExtInst && std::find(s.pointer_writes.begin(), s.pointer_writes.end(), at) != s.pointer_writes.end() &&
            into_output(in[at + count - 1]))
            return reason = "an output written by Modf or Frexp", false;   // (the fresh review 2 on #4044: not copied)
        if (code == OpStore) {
            const auto c = s.chains.find(in[at + 1]);
            const bool direct = c != s.chains.end() && (c->second.base == s.position || c->second.base == s.indices);
            if (!direct && into_output(in[at + 1])) return reason = "an output written through a pointer the patch does not copy", false;
            if (direct) {
                const bool corner = c->second.base == s.position;
                if (in_function != s.main) return reason = "an output written outside the entry point's function", false;
                if (at < after) return reason = "an output written before OpSetMeshOutputsEXT", false;
                if (c->second.indices.size() != (corner ? 2u : 1u)) return reason = "an output written in another shape", false;
                // (the copy works on 32-bit numbers: an index of another width, or triangle indices that are not three
                // 32-bit unsigned words, would make it invalid SPIR-V (the fresh review 3 on #4044))
                for (const uint32_t index : c->second.indices) {
                    const auto t = s.value_type.find(index);
                    if (t == s.value_type.end() || !s.int32_types.count(t->second))
                        return reason = "an output indexed by a number that is not a 32-bit integer", false;
                }
                if (!corner) {
                    const auto t = s.value_type.find(in[at + 2]);
                    if (t == s.value_type.end() || t->second != s.u32x3)
                        return reason = "triangle indices that are not three 32-bit unsigned words", false;
                }
                copies[at] = corner ? 1 : 2;
            }
        }
        at += count;
    }
    if (copies.empty()) return reason = "no Position stores", false;
    {   // (OpSetMeshOutputsEXT's block must come first on every way to a block after it in the text: the slot's ids are made
        // in it, and every later copied store reads them. Text order alone does not say so: a branch from a block before
        // it straight to a block after it reaches a later store with the slot's ids not made, invalid SPIR-V (the fresh
        // review 2 on #4044). So no branch from a block before it may go to a label after it: then the first block after
        // it on any way to a later block is entered from it, and every way into a later block passes through it)
        std::unordered_map<uint32_t, size_t> label_at;   // (a label of the entry point's function -> its place)
        size_t outputs_block = 0;                        // (the place of the label of OpSetMeshOutputsEXT's block)
        uint32_t fn = 0;
        for (size_t at = 5; at < n; at += in[at] >> 16) {
            const uint32_t code = in[at] & 0xffff;
            if (code == OpFunction) fn = in[at + 2];
            if (fn == s.main && code == OpLabel) {
                label_at[in[at + 1]] = at;
                if (at < s.set_mesh_outputs[0]) outputs_block = at;
            }
        }
        fn = 0;
        for (size_t at = 5; at < n; at += in[at] >> 16) {
            const uint32_t count = in[at] >> 16, code = in[at] & 0xffff;
            if (code == OpFunction) fn = in[at + 2];
            if (fn != s.main || at >= outputs_block || (code != OpBranch && code != OpBranchConditional && code != OpSwitch)) continue;
            // (OpBranch: its target; OpBranchConditional: the two after the condition; OpSwitch: every word after the
            // selector, its literals too: a literal read as a label can only refuse, never let through)
            const uint32_t first = code == OpBranch ? 1 : 2, end = code == OpBranchConditional ? 4 : count;
            for (uint32_t k = first; k < end; k++)
                if (const auto l = label_at.find(in[at + k]); l != label_at.end() && l->second > s.set_mesh_outputs[0])
                    return reason = "a branch from before OpSetMeshOutputsEXT's block goes past it", false;
        }
    }

    // ---- types, constants and variables of ours, before the first function ----
    std::vector<uint32_t> types;
    Out ty{types};
    const uint32_t c0 = constant(s, ty, 0), c1 = constant(s, ty, 1), c4w = constant(s, ty, 4), c8 = constant(s, ty, 8),
                   c16 = constant(s, ty, 16), c32 = constant(s, ty, kMeshPerTask), cword = constant(s, ty, kTaskWord),
                   cdevice = constant(s, ty, kScopeDevice), csub = constant(s, ty, kScopeSubgroup),
                   cindices = constant(s, ty, kSlotHead + kCorners * 4), ccorners = constant(s, ty, kCorners);
    uint32_t cparam[9];
    for (uint32_t i = 0; i < 9; i++) cparam[i] = constant(s, ty, i);
    for (const uint32_t v : {~0u, 0x80000000u, 0x7fffffffu}) constant(s, ty, v);   // (the harmless atomics' values)
    const uint32_t runtime = s.bound++, arena_struct = s.bound++, arena_ptr = s.bound++, sb_u32 = s.bound++, arena = s.bound++;
    ty.op(OpTypeRuntimeArray, {runtime, s.u32});
    ty.op(OpTypeStruct, {arena_struct, runtime});
    ty.op(OpTypePointer, {arena_ptr, kStorageBuffer, arena_struct});
    ty.op(OpTypePointer, {sb_u32, kStorageBuffer, s.u32});
    ty.op(OpVariable, {arena_ptr, arena, kStorageBuffer});
    const uint32_t params_struct = s.bound++, params_ptr = s.bound++, uni_u32 = s.bound++, params = s.bound++;
    types.push_back((9u + 2) << 16 | OpTypeStruct);
    types.push_back(params_struct);
    for (int i = 0; i < 9; i++) types.push_back(s.u32);
    ty.op(OpTypePointer, {params_ptr, kUniform, params_struct});
    ty.op(OpTypePointer, {uni_u32, kUniform, s.u32});
    ty.op(OpVariable, {params_ptr, params, kUniform});

    out.clear();
    out.reserve(n + types.size() + copies.size() * 12 + 256);
    Out o{out};
    out.insert(out.end(), in.begin(), in.begin() + 5);
    if (!s.ballot) o.op(OpCapability, {kGroupNonUniformBallot});   // (the broadcast's; capabilities come first)
    // (every write into the arena is an atomic store, relaxed: the header and the map are written alike by all the
    // workgroup's lanes, and a workgroup with no slot writes into the trash beside others. Atomic stores do not race,
    // and the game's code gets no branch)
    const auto store = [&](uint32_t pointer, uint32_t value) { o.op(OpAtomicStore, {pointer, cdevice, c0, value}); };
    uint32_t pos_base = 0, idx_base = 0, trash_word = 0;
    for (size_t at = 5; at < n;) {
        const uint32_t count = in[at] >> 16, code = in[at] & 0xffff;
        if (at == s.first_function) out.insert(out.end(), types.begin(), types.end());
        if (at == s.entry_at) {   // (SPIR-V 1.4 on: every global the entry point uses is in its interface)
            entry_with(in, at, s, {arena, params}, {s.workgroup_id, s.payload}, out);
        } else if (code == OpDecorate && count == 4 && (c4.count(in[at + 1]) || c5.count(in[at + 1])) &&
                   (in[at + 2] == kDescriptorSet || in[at + 2] == kBinding)) {
            // (c4 and c5 read from our copies: set kSet, bindings kC4 and kC5)
            const uint32_t v = in[at + 2] == kDescriptorSet ? kSet : c4.count(in[at + 1]) ? kC4 : kC5;
            o.op(OpDecorate, {in[at + 1], in[at + 2], v});
        } else {
            copy_instruction(in, at, s, ty, out);
        }
        const auto copy = copies.find(at);
        at += count;
        if (at == after) {   // (the slot, after OpSetMeshOutputsEXT: straight code, no branch)
            uint32_t prm[9];
            for (uint32_t i = 0; i < 9; i++) {
                const uint32_t p = s.bound++;
                o.op(OpAccessChain, {uni_u32, p, params, cparam[i]});
                o.op(OpLoad, {s.u32, prm[i] = s.bound++, p});
            }
            enum { kRun, kMaxSlots, kMaxTasks, kSlotsAt, kSlotWords, kCounter, kMapWrite, kMapAt, kTrash };
            const uint32_t wv = s.bound++, wg = s.bound++, tp = s.bound++, task = s.bound++, tk = s.bound++, key = s.bound++,
                           ok_task = s.bound++, has = s.bound++, wanted = s.bound++, elected = s.bound++, take = s.bound++,
                           inc = s.bound++, cp = s.bound++, old = s.bound++, slot = s.bound++, ok_slot = s.bound++,
                           ok = s.bound++, sw = s.bound++, start = s.bound++, base = s.bound++, ok_t = s.bound++,
                           ok_x = s.bound++;
            o.op(OpLoad, {s.u32x3, wv, s.workgroup_id});
            o.op(OpCompositeExtract, {s.u32, wg, wv, 0});
            o.op(OpAccessChain, {s.payload_u32, tp, s.payload, cword});
            o.op(OpLoad, {s.u32, task, tp});
            o.op(OpIMul, {s.u32, tk, task, c32});
            o.op(OpIAdd, {s.u32, key, tk, wg});
            // (a task in the table, and a workgroup among its first kMeshPerTask: a later one's key would be the next
            // task's, or past the map; it writes into the trash instead)
            o.op(OpULessThan, {s.boolean, ok_t, task, prm[kMaxTasks]});
            o.op(OpULessThan, {s.boolean, ok_x, wg, c32});
            o.op(OpLogicalAnd, {s.boolean, ok_task, ok_t, ok_x});
            o.op(OpINotEqual, {s.boolean, has, vertices, c0});
            o.op(OpLogicalAnd, {s.boolean, wanted, ok_task, has});
            // (one lane takes the slot, and the same lane's result goes to the others: OpGroupNonUniformElect is true in
            // the subgroup's lowest active lane, and OpGroupNonUniformBroadcastFirst reads that same lane. All the
            // workgroup's lanes are active here (straight code after OpSetMeshOutputsEXT), and the workgroup is one
            // subgroup (subgroup_lanes): one lane a workgroup. A lane picked by LocalInvocationId need not be the lane a
            // broadcast by subgroup id reads (BeanBot F15 on #4044))
            o.op(OpGroupNonUniformElect, {s.boolean, elected, csub});
            o.op(OpLogicalAnd, {s.boolean, take, elected, wanted});
            o.op(OpSelect, {s.u32, inc, take, c1, c0});
            o.op(OpAccessChain, {sb_u32, cp, arena, c0, prm[kCounter]});
            o.op(OpAtomicIAdd, {s.u32, old, cp, cdevice, c0, inc});
            o.op(OpGroupNonUniformBroadcastFirst, {s.u32, slot, csub, old});
            o.op(OpULessThan, {s.boolean, ok_slot, slot, prm[kMaxSlots]});
            o.op(OpLogicalAnd, {s.boolean, ok, wanted, ok_slot});
            o.op(OpIMul, {s.u32, sw, slot, prm[kSlotWords]});
            o.op(OpIAdd, {s.u32, start, prm[kSlotsAt], sw});
            o.op(OpSelect, {s.u32, base, ok, start, prm[kTrash]});
            // (the header: the key, the counts)
            const uint32_t h[3] = {key, vertices, primitives};
            for (uint32_t i = 0; i < 3; i++) {
                const uint32_t at_i = s.bound++, p = s.bound++;
                o.op(OpIAdd, {s.u32, at_i, base, cparam[i]});
                o.op(OpAccessChain, {sb_u32, p, arena, c0, at_i});
                store(p, h[i]);
            }
            // (run B: key -> slot + 1 in the map)
            const uint32_t writes = s.bound++, ok_map = s.bound++, mk = s.bound++, mat = s.bound++, mp = s.bound++,
                           plus = s.bound++;
            o.op(OpINotEqual, {s.boolean, writes, prm[kMapWrite], c0});
            o.op(OpLogicalAnd, {s.boolean, ok_map, ok, writes});
            o.op(OpIAdd, {s.u32, mk, prm[kMapAt], key});
            o.op(OpSelect, {s.u32, mat, ok_map, mk, prm[kTrash]});
            o.op(OpIAdd, {s.u32, plus, slot, c1});
            o.op(OpAccessChain, {sb_u32, mp, arena, c0, mat});
            store(mp, plus);
            // (the corners from the header's end; the indices after them, run A only, else into the trash)
            const uint32_t run_a = s.bound++, ok_idx = s.bound++, ib = s.bound++, tb = s.bound++;
            pos_base = s.bound++, idx_base = s.bound++;
            o.op(OpIAdd, {s.u32, pos_base, base, c4w});
            o.op(OpIEqual, {s.boolean, run_a, prm[kRun], c0});
            o.op(OpLogicalAnd, {s.boolean, ok_idx, ok, run_a});
            o.op(OpIAdd, {s.u32, ib, base, cindices});
            o.op(OpIAdd, {s.u32, tb, prm[kTrash], cindices});
            o.op(OpSelect, {s.u32, idx_base, ok_idx, ib, tb});
            trash_word = prm[kTrash];
        }
        if (copy != copies.end()) {
            const size_t st = copy->first;
            const Scan::Chain& c = s.chains.at(in[st + 1]);
            const uint32_t value = in[st + 2];
            // (the game's own vertex, component and primitive numbers index the slot: one past it (a vertex or primitive
            // of kCorners or more, a component of 4 or more) writes into the trash's first word instead of the next slot
            // or past the arena (the fresh review 2 on #4044: OutputVertices bounds what the game may write, not the
            // number it writes with))
            if (copy->second == 1) {   // (a corner's component: slot corners[v * 4 + c])
                const uint32_t m = s.bound++, mc = s.bound++, i = s.bound++, bits = s.bound++, p = s.bound++, ok_v = s.bound++,
                               ok_c = s.bound++, ok_i = s.bound++, at_i = s.bound++;
                o.op(OpIMul, {s.u32, m, c.indices[0], c4w});
                o.op(OpIAdd, {s.u32, mc, m, c.indices[1]});
                o.op(OpIAdd, {s.u32, i, pos_base, mc});
                o.op(OpULessThan, {s.boolean, ok_v, c.indices[0], ccorners});
                o.op(OpULessThan, {s.boolean, ok_c, c.indices[1], c4w});
                o.op(OpLogicalAnd, {s.boolean, ok_i, ok_v, ok_c});
                o.op(OpSelect, {s.u32, at_i, ok_i, i, trash_word});
                o.op(OpBitcast, {s.u32, bits, value});
                o.op(OpAccessChain, {sb_u32, p, arena, c0, at_i});
                store(p, bits);
            } else {                   // (a triangle: its three indices in a word, 8 bits each)
                const uint32_t x = s.bound++, y = s.bound++, z = s.bound++, ys = s.bound++, zs = s.bound++, xy = s.bound++,
                               xyz = s.bound++, i = s.bound++, p = s.bound++, ok_i = s.bound++, at_i = s.bound++;
                o.op(OpCompositeExtract, {s.u32, x, value, 0});
                o.op(OpCompositeExtract, {s.u32, y, value, 1});
                o.op(OpCompositeExtract, {s.u32, z, value, 2});
                o.op(OpShiftLeftLogical, {s.u32, ys, y, c8});
                o.op(OpShiftLeftLogical, {s.u32, zs, z, c16});
                o.op(OpBitwiseOr, {s.u32, xy, x, ys});
                o.op(OpBitwiseOr, {s.u32, xyz, xy, zs});
                o.op(OpIAdd, {s.u32, i, idx_base, c.indices[0]});
                o.op(OpULessThan, {s.boolean, ok_i, c.indices[0], ccorners});
                o.op(OpSelect, {s.u32, at_i, ok_i, i, trash_word});
                o.op(OpAccessChain, {sb_u32, p, arena, c0, at_i});
                store(p, xyz);
            }
        }
        if (at == s.last_decorate_end) {
            o.op(OpDecorate, {runtime, kArrayStride, 4});
            o.op(OpDecorate, {arena_struct, kBlock});
            o.op(OpMemberDecorate, {arena_struct, 0, kOffset, 0});
            o.op(OpDecorate, {arena, kDescriptorSet, kSet});
            o.op(OpDecorate, {arena, kBinding, kArena});
            o.op(OpDecorate, {params_struct, kBlock});
            for (uint32_t i = 0; i < 9; i++) o.op(OpMemberDecorate, {params_struct, i, kOffset, i * 4});
            o.op(OpDecorate, {params, kDescriptorSet, kSet});
            o.op(OpDecorate, {params, kBinding, kParams});
        }
    }
    out[3] = s.bound;
    return true;
}

}   // namespace mesh_capture_spirv
