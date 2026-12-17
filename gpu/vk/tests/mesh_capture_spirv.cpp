// mesh_capture_spirv.h alone (#1449, the mesh capture), on modules made here (nothing of the game's): a task module and
// a mesh module in the translator's shape (Position and PrimitiveTriangleIndicesEXT arrays indexed by the vertex or the
// primitive, constant buffers named c4 and c5, an 800-word payload), patched and checked:
//   - the task module stores its workgroup's number in payload word 799 before it launches the mesh workgroups, by
//     the workgroup's invocation 0 alone, with its own LocalInvocationIndex or the module's (BeanBot F20);
//   - the mesh module writes into the arena by atomic stores only (the header, the map, every corner, every triangle),
//     takes a slot by one atomic, hands it on by one subgroup broadcast, reads c4 and c5 from set 1, and gets the
//     GroupNonUniformBallot capability when it lacks it (once when it has it);
//   - an atomic add of the game's on its memory gets 0 (it leaves the memory as it is), and a module that stores into
//     the game's memory is refused, as is one whose workgroup is more lanes than a subgroup holds, one before SPIR-V
//     1.4, one without c4 and c5, one whose payload is not more than 799 words (task and mesh), and a mesh module whose
//     OpSetMeshOutputsEXT is inside a branch (one after a branch that has closed is patched) (HumanBean's review), a
//     task module that launches along y, and a mesh module that writes an output in another function (BeanBot on
//     fb81ed9), one that writes an output through an in-bounds chain in another function or through a chain of a
//     chain (BeanBot F18) or through a long chain of copies of an output pointer (F19), while an in-bounds chain on
//     the output in main is copied as a plain one; one with a float atomic on the game's memory, one that stores into
//     it through a function's pointer parameter, and one before SPIR-V 1.4 (the fresh review on #4044); one with a
//     float atomic min, a signed atomic, a store through an OpSelect or an OpCopyObject of pointers into the game's
//     memory, a Modf or Frexp into it or a Modf into a corner, a branch from before OpSetMeshOutputsEXT's block to a
//     block after it, or a cut instruction (the fresh review 2 on #4044); one with a Modf through a second import of
//     GLSL.std.450, a store through a pointer loaded from a variable, an unknown instruction that takes a pointer
//     into the game's memory, a 64-bit corner index or signed triangle indices (the fresh review 3), while one that
//     only reads c4 and the game's memory (OpArrayLength, a switch case equal to a pointer's id) is patched (review 7);
//     a mesh workgroup past its task's first 32
//     writes into the trash (its key would be the next task's), and so does a corner or triangle past the slot;
// and the exit status says whether every check held (BeanBot F9 on #4044: ctest ran this with no module, so it passed
// with nothing checked).
// By hand: bin/gpu/vk/tests/mesh_capture_spirv --write DIR writes the made modules and their patched forms into DIR, for
// spirv-val; bin/gpu/vk/tests/mesh_capture_spirv <module.spv> ... patches modules named (a refused one is a failure),
// writing <name>.cap.spv beside each. Modules out of a local program cache are game data: they stay local.
#include "std_all.h"
#include <initializer_list>

#include "mesh_capture_spirv.h"

namespace {

enum : uint32_t {
    OpExtension = 10, OpMemoryModel = 14, OpEntryPoint = 15, OpExecutionMode = 16, OpCapability = 17, OpTypeVoid = 19,
    OpTypeBool = 20, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeArray = 28, OpTypeRuntimeArray = 29,
    OpTypeStruct = 30, OpTypePointer = 32, OpTypeFunction = 33, OpConstant = 43, OpConstantComposite = 44, OpFunction = 54,
    OpFunctionEnd = 56, OpVariable = 59, OpLoad = 61, OpStore = 62, OpAccessChain = 65, OpDecorate = 71,
    OpMemberDecorate = 72, OpCompositeExtract = 81, OpLabel = 248, OpReturn = 253, OpAtomicStore = 228, OpAtomicIAdd = 234,
    OpGroupNonUniformElect = 333, OpGroupNonUniformBroadcast = 337, OpGroupNonUniformBroadcastFirst = 338,
    OpEmitMeshTasksEXT = 5294, OpSetMeshOutputsEXT = 5295, OpName = 5, OpLogicalAnd = 167, OpSelect = 169,
    OpConstantTrue = 41, OpSelectionMerge = 247, OpBranch = 249, OpBranchConditional = 250, OpFunctionCall = 57,
    OpULessThan = 176, OpInBoundsAccessChain = 66, OpCopyObject = 83, OpFunctionParameter = 55, OpAtomicFAddEXT = 6035,
    OpExtInstImport = 11, OpExtInst = 12, OpAtomicSMax = 238, OpAtomicFMinEXT = 5614, OpSwitch = 251, OpArrayLength = 68, OpIEqual = 170,
};
constexpr uint32_t kAtomicFloat32AddEXT = 6033, kAtomicFloat32MinMaxEXT = 5612, kVariablePointersStorageBuffer = 4441,
                   kModf = 35, kFrexp = 51;
constexpr uint32_t kShader = 1, kMeshShadingEXT = 5283, kBallot = 64, kTaskEXT = 5364, kMeshEXT = 5365, kLocalSize = 17,
                   kOutputVertices = 26, kOutputPrimitivesEXT = 5270, kOutputTrianglesEXT = 5298, kBuiltIn = 11,
                   kPosition = 0, kTriangleIndices = 5296, kWorkgroupId = 26, kLocalInvocationId = 27, kBlock = 2,
                   kLocalInvocationIndex = 29,
                   kOffset = 35, kArrayStride = 6, kDescriptorSet = 34, kBinding = 33, kInput = 1, kUniform = 2,
                   kOutput = 3, kStorageBuffer = 12, kPayload = 5402, kFunctionNone = 0, kScopeDevice = 1;

void put(std::vector<uint32_t>& w, uint32_t code, std::initializer_list<uint32_t> operands) {
    w.push_back(static_cast<uint32_t>(operands.size() + 1) << 16 | code);
    w.insert(w.end(), operands);
}
void put_text(std::vector<uint32_t>& w, uint32_t code, std::initializer_list<uint32_t> before, const std::string& s) {
    std::vector<uint32_t> o(before);
    for (size_t i = 0; i <= s.size(); i += 4) {
        uint32_t word = 0;
        for (size_t k = 0; k < 4 && i + k < s.size(); k++) word |= static_cast<uint32_t>(static_cast<unsigned char>(s[i + k])) << (8 * k);
        o.push_back(word);
    }
    w.push_back(static_cast<uint32_t>(o.size() + 1) << 16 | code);
    w.insert(w.end(), o.begin(), o.end());
}

/// What a made module may have besides the plain shape
struct Shape {
    bool task = false;
    bool task_index = false;       // (the task module declares LocalInvocationIndex itself)
    bool task_index_float = false; // (... as a float: not a 32-bit integer)
    bool task_in_u32 = false;      // (the task module has an Input u32 pointer type, and no LocalInvocationIndex)
    bool task_no_bool = false;     // (the task module has no OpTypeBool)
    bool task_no_payload = false;  // (its OpEmitMeshTasksEXT hands on no payload)
    uint32_t version = 0x10400;   // (mesh shaders: SPIR-V 1.4 on)
    uint32_t lanes = 32;           // (LocalSize x)
    uint32_t outputs = 96;         // (OutputVertices and OutputPrimitivesEXT)
    bool ballot = false;           // (it declares GroupNonUniformBallot already)
    bool names = true;             // (its constant buffers are named c4 and c5)
    bool store_memory = false;     // (it stores into a storage buffer of the game's)
    bool atomic_memory = false;    // (it adds to a counter in a storage buffer of the game's)
    uint32_t payload = 800;        // (its payload's length in words)
    bool branch_before = false;    // (a branch that closes before OpSetMeshOutputsEXT)
    bool outputs_in_branch = false;   // (OpSetMeshOutputsEXT inside a branch)
    bool launch_y = false;         // (the task launches 2 along y)
    bool store_in_helper = false;  // (a Position store in a function main calls)
    bool helper_in_bounds = false; // (... through OpInBoundsAccessChain)
    bool main_in_bounds = false;   // (main's own Position store through OpInBoundsAccessChain)
    bool chain_of_chain = false;   // (a Position store through a chain made from a chain)
    uint32_t copies = 0;           // (a Position store through this many OpCopyObject of a chain on Position)
    uint32_t elem = 0;             // (the words of the game's storage buffer: 0 u32, 1 f32, 2 i32)
    uint32_t float_atomic = 0;     // (the opcode of a float atomic on the game's storage buffer (elem 1); 0: none)
    bool param_store = false;      // (a store into the game's storage buffer through a function's pointer parameter)
    bool signed_atomic = false;    // (an atomic max on the game's storage buffer (elem 2))
    bool select_store = false;     // (a store into it through an OpSelect of two pointers into it)
    bool copy_store = false;       // (a store into it through an OpCopyObject of a pointer into it)
    uint32_t ext_write = 0;        // (GLSL.std.450 Modf (elem 1) or Frexp (elem 0) into it; 0: none)
    bool modf_corner = false;      // (a Modf into a corner's component)
    bool else_after = false;       // (a branch whose else block, after OpSetMeshOutputsEXT's in the text, stores a corner)
    bool glsl_twice = false;       // (GLSL.std.450 imported a second time, after the one ext_write uses)
    bool index64 = false;          // (the corner's vertex index a 64-bit constant)
    bool tri_signed = false;       // (the triangle indices signed: an array of ivec3)
    bool plain_reads = false;      // (reads only: c4 and the storage buffer loaded, OpArrayLength, an OpSwitch whose case
                                   // is the storage buffer's id; it must be patched)
    bool load_store = false;       // (a store into the game's storage buffer through a pointer loaded from a variable)
    bool coop_vector_store = false;   // (OpCooperativeVectorStoreNV into it: an instruction the patcher does not know)
};

// The ids, fixed: a made module is small and its numbers are read back by the checks
enum : uint32_t {
    kMain = 1, kVoid, kFn, kBool, kU32, kF32, kV3U, kV4F, kC0, kC1, kC2, kC96, kC800, kF1, kArrPos, kPtrArrPos, kPos, kArrIdx,
    kPtrArrIdx, kIdx, kPtrInV3, kWgId, kLid, kArrPay, kPtrArrPay, kPay, kPtrPayU32, kPtrOutF32, kPtrOutV3, kCbStruct,
    kPtrCb, kC4, kC5, kTri, kRta, kSsboStruct, kPtrSsbo, kSsbo, kPtrSbU32, kC799, kCScope, kLabel, kLv, kL, kPc, kIc, kSbp,
    kAtom, kWv, kW, kPp, kCPay, kTrue, kThen, kMerge, kHelper, kHelperLabel, kCall, kPc2, kPtrOutV4, kPv, kPc3, kAtom2,
    kFnP, kHelper2, kParam, kH2Label, kCall2, kGlsl, kI32, kCI1, kAtomI, kSbp2, kSel, kCopyP, kExt, kPc4, kElse, kPc5,
    kGlsl2, kU64, kC0x64, kV3I, kCI0, kCI2, kTriI, kPtrUniV4, kUc, kUv, kPtrFnPtr, kFv, kLp, kSl, kAl, kSwM, kSwCase, kTidx, kPtrInU32, kBound
};
constexpr uint32_t kInt64 = 11, kVariablePointers = 4442, kFunctionClass = 7, kOpCooperativeVectorStoreNV = 5303;

std::vector<uint32_t> make(const Shape& m) {
    // (ids past kBound: the copies' chain and the copies, when there are copies)
    std::vector<uint32_t> w{0x07230203u, m.version, 0, kBound + (m.copies ? m.copies + 1 : 0), 0};
    put(w, OpCapability, {kShader});
    put(w, OpCapability, {kMeshShadingEXT});
    if (m.ballot) put(w, OpCapability, {kBallot});
    if (m.float_atomic == OpAtomicFAddEXT) put(w, OpCapability, {kAtomicFloat32AddEXT});
    if (m.float_atomic == OpAtomicFMinEXT) put(w, OpCapability, {kAtomicFloat32MinMaxEXT});
    if (m.select_store || m.param_store) put(w, OpCapability, {kVariablePointersStorageBuffer});   // (a pointer picked or handed on)
    if (m.load_store) put(w, OpCapability, {kVariablePointers});   // (a pointer kept in a variable)
    if (m.index64) put(w, OpCapability, {kInt64});
    put_text(w, OpExtension, {}, "SPV_EXT_mesh_shader");
    if (m.float_atomic == OpAtomicFAddEXT) put_text(w, OpExtension, {}, "SPV_EXT_shader_atomic_float_add");
    if (m.float_atomic == OpAtomicFMinEXT) put_text(w, OpExtension, {}, "SPV_EXT_shader_atomic_float_min_max");
    if (m.ext_write || m.modf_corner) put_text(w, OpExtInstImport, {kGlsl}, "GLSL.std.450");
    if (m.glsl_twice) put_text(w, OpExtInstImport, {kGlsl2}, "GLSL.std.450");
    // (the game's storage buffer, and a branch's condition, when the module has them)
    const bool memory = m.store_memory || m.atomic_memory || m.float_atomic || m.param_store || m.signed_atomic ||
                        m.select_store || m.copy_store || m.ext_write || m.load_store || m.coop_vector_store || m.plain_reads;
    const uint32_t tri_vec = m.tri_signed ? kV3I : kV3U;
    const bool condition = m.branch_before || m.outputs_in_branch || m.select_store || m.else_after;
    const uint32_t elem = m.elem == 1 ? kF32 : m.elem == 2 ? kI32 : kU32;
    put(w, OpMemoryModel, {0, 1});   // (Logical, GLSL450)
    // (the entry point, then its interface: every global its own code uses, as SPIR-V 1.4 wants: the mesh module's code
    // reads no workgroup id and no payload, so the patch must add them; its word count set after them)
    const size_t entry = w.size();
    put_text(w, OpEntryPoint, {m.task ? kTaskEXT : kMeshEXT, kMain}, "main");
    if (m.task)
        for (uint32_t v : {kWgId, kPay}) w.push_back(v);
    else
        for (uint32_t v : {kPos, kIdx, kLid}) w.push_back(v);
    if (m.task && m.task_index) w.push_back(kTidx);
    if (!m.task && memory) w.push_back(kSsbo);
    if (!m.task && m.plain_reads) w.push_back(kC4);
    w[entry] = static_cast<uint32_t>(w.size() - entry) << 16 | OpEntryPoint;
    put(w, OpExecutionMode, {kMain, kLocalSize, m.lanes, 1, 1});
    if (!m.task) {
        put(w, OpExecutionMode, {kMain, kOutputVertices, m.outputs});
        put(w, OpExecutionMode, {kMain, kOutputPrimitivesEXT, m.outputs});
        put(w, OpExecutionMode, {kMain, kOutputTrianglesEXT});
    }
    if (!m.task && m.names) {
        put_text(w, OpName, {kC4}, "c4");
        put_text(w, OpName, {kC5}, "c5");
    }
    put(w, OpDecorate, {kWgId, kBuiltIn, kWorkgroupId});
    if (m.task && m.task_index) put(w, OpDecorate, {kTidx, kBuiltIn, kLocalInvocationIndex});
    if (!m.task) {
        put(w, OpDecorate, {kPos, kBuiltIn, kPosition});
        put(w, OpDecorate, {kIdx, kBuiltIn, kTriangleIndices});
        put(w, OpDecorate, {kLid, kBuiltIn, kLocalInvocationId});
        put(w, OpDecorate, {kCbStruct, kBlock});
        put(w, OpMemberDecorate, {kCbStruct, 0, kOffset, 0});
        put(w, OpDecorate, {kC4, kDescriptorSet, 0});
        put(w, OpDecorate, {kC4, kBinding, 4});
        put(w, OpDecorate, {kC5, kDescriptorSet, 0});
        put(w, OpDecorate, {kC5, kBinding, 5});
        put(w, OpDecorate, {kRta, kArrayStride, 4});
        put(w, OpDecorate, {kSsboStruct, kBlock});
        put(w, OpMemberDecorate, {kSsboStruct, 0, kOffset, 0});
        put(w, OpDecorate, {kSsbo, kDescriptorSet, 0});
        put(w, OpDecorate, {kSsbo, kBinding, 6});
    }
    put(w, OpTypeVoid, {kVoid});
    put(w, OpTypeFunction, {kFn, kVoid});
    if (!(m.task && m.task_no_bool)) put(w, OpTypeBool, {kBool});
    put(w, OpTypeInt, {kU32, 32, 0});
    if (m.elem == 2 || m.tri_signed) put(w, OpTypeInt, {kI32, 32, 1});
    if (m.index64) put(w, OpTypeInt, {kU64, 64, 0});
    put(w, OpTypeFloat, {kF32, 32});
    put(w, OpTypeVector, {kV3U, kU32, 3});
    put(w, OpTypeVector, {kV4F, kF32, 4});
    if (m.tri_signed) put(w, OpTypeVector, {kV3I, kI32, 3});
    put(w, OpConstant, {kU32, kC0, 0});
    put(w, OpConstant, {kU32, kC1, 1});
    put(w, OpConstant, {kU32, kC2, 2});
    put(w, OpConstant, {kU32, kC96, 96});
    put(w, OpConstant, {kU32, kC800, 800});
    put(w, OpConstant, {kU32, kC799, 799});
    if (m.payload != 800) put(w, OpConstant, {kU32, kCPay, m.payload});
    put(w, OpConstant, {kU32, kCScope, kScopeDevice});
    if (m.elem == 2 || m.tri_signed) put(w, OpConstant, {kI32, kCI1, 1});
    if (m.tri_signed) put(w, OpConstant, {kI32, kCI0, 0}), put(w, OpConstant, {kI32, kCI2, 2});
    if (m.index64) put(w, OpConstant, {kU64, kC0x64, 0, 0});
    if (condition) put(w, OpConstantTrue, {kBool, kTrue});
    put(w, OpConstant, {kF32, kF1, 0x3f800000u});
    put(w, OpTypePointer, {kPtrInV3, kInput, kV3U});
    put(w, OpVariable, {kPtrInV3, kWgId, kInput});
    if (m.task && (m.task_index || m.task_in_u32)) put(w, OpTypePointer, {kPtrInU32, kInput, m.task_index_float ? kF32 : kU32});
    if (m.task && m.task_index) put(w, OpVariable, {kPtrInU32, kTidx, kInput});
    put(w, OpTypeArray, {kArrPay, kU32, m.payload != 800 ? kCPay : kC800});
    put(w, OpTypePointer, {kPtrArrPay, kPayload, kArrPay});
    put(w, OpTypePointer, {kPtrPayU32, kPayload, kU32});
    put(w, OpVariable, {kPtrArrPay, kPay, kPayload});
    if (!m.task) {
        put(w, OpVariable, {kPtrInV3, kLid, kInput});
        put(w, OpTypeArray, {kArrPos, kV4F, kC96});
        put(w, OpTypePointer, {kPtrArrPos, kOutput, kArrPos});
        put(w, OpVariable, {kPtrArrPos, kPos, kOutput});
        put(w, OpTypeArray, {kArrIdx, tri_vec, kC96});
        put(w, OpTypePointer, {kPtrArrIdx, kOutput, kArrIdx});
        put(w, OpVariable, {kPtrArrIdx, kIdx, kOutput});
        put(w, OpTypePointer, {kPtrOutF32, kOutput, kF32});
        put(w, OpTypePointer, {kPtrOutV3, kOutput, tri_vec});
        if (m.chain_of_chain) put(w, OpTypePointer, {kPtrOutV4, kOutput, kV4F});
        put(w, OpTypeStruct, {kCbStruct, kV4F});
        put(w, OpTypePointer, {kPtrCb, kUniform, kCbStruct});
        if (m.plain_reads) put(w, OpTypePointer, {kPtrUniV4, kUniform, kV4F});
        put(w, OpVariable, {kPtrCb, kC4, kUniform});
        put(w, OpVariable, {kPtrCb, kC5, kUniform});
        put(w, OpConstantComposite, {kV3U, kTri, kC0, kC1, kC2});
        if (m.tri_signed) put(w, OpConstantComposite, {kV3I, kTriI, kCI0, kCI1, kCI2});
        put(w, OpTypeRuntimeArray, {kRta, elem});
        put(w, OpTypeStruct, {kSsboStruct, kRta});
        put(w, OpTypePointer, {kPtrSsbo, kStorageBuffer, kSsboStruct});
        put(w, OpTypePointer, {kPtrSbU32, kStorageBuffer, elem});   // (a pointer to one of its words, whatever their type)
        if (m.load_store) put(w, OpTypePointer, {kPtrFnPtr, kFunctionClass, kPtrSbU32});
        put(w, OpVariable, {kPtrSsbo, kSsbo, kStorageBuffer});
        if (m.param_store) put(w, OpTypeFunction, {kFnP, kVoid, kPtrSbU32});
    }
    put(w, OpFunction, {kVoid, kMain, kFunctionNone, kFn});
    put(w, OpLabel, {kLabel});
    if (!m.task && m.load_store) put(w, OpVariable, {kPtrFnPtr, kFv, kFunctionClass});   // (a function's variables come first)
    if (m.task) {
        put(w, OpLoad, {kV3U, kWv, kWgId});
        put(w, OpCompositeExtract, {kU32, kW, kWv, 0});
        put(w, OpAccessChain, {kPtrPayU32, kPp, kPay, kC0});
        put(w, OpStore, {kPp, kW});
        if (m.task_no_payload) put(w, OpEmitMeshTasksEXT, {kC1, kC1, kC1});
        else put(w, OpEmitMeshTasksEXT, {kC1, m.launch_y ? kC2 : kC1, kC1, kPay});
    } else {
        if (m.plain_reads) {   // (switch (0) { case <the storage buffer's id>: }: a literal equal to a pointer's id)
            put(w, OpSelectionMerge, {kSwM, 0});
            put(w, OpSwitch, {kC0, kSwM, kSsbo, kSwCase});
            put(w, OpLabel, {kSwCase});
            put(w, OpBranch, {kSwM});
            put(w, OpLabel, {kSwM});
        }
        if (m.branch_before || m.outputs_in_branch) {   // (a branch: if (true) { ... }, closed at kMerge)
            put(w, OpSelectionMerge, {kMerge, 0});
            put(w, OpBranchConditional, {kTrue, kThen, kMerge});
            put(w, OpLabel, {kThen});
            if (m.outputs_in_branch) put(w, OpSetMeshOutputsEXT, {kC96, kC96});
            put(w, OpBranch, {kMerge});
            put(w, OpLabel, {kMerge});
        }
        if (m.else_after) {   // (if (true) {} else { ... }: the else block comes after the merge block in the text)
            put(w, OpSelectionMerge, {kMerge, 0});
            put(w, OpBranchConditional, {kTrue, kThen, kElse});
            put(w, OpLabel, {kThen});
            put(w, OpBranch, {kMerge});
            put(w, OpLabel, {kMerge});
        }
        if (!m.outputs_in_branch) put(w, OpSetMeshOutputsEXT, {kC96, kC96});
        put(w, OpLoad, {kV3U, kLv, kLid});
        put(w, OpCompositeExtract, {kU32, kL, kLv, 0});
        put(w, m.main_in_bounds ? OpInBoundsAccessChain : OpAccessChain, {kPtrOutF32, kPc, kPos, m.index64 ? kC0x64 : kL, kC0});
        put(w, OpStore, {kPc, kF1});
        put(w, OpAccessChain, {kPtrOutV3, kIc, kIdx, kL});
        put(w, OpStore, {kIc, m.tri_signed ? kTriI : kTri});
        if (memory) put(w, OpAccessChain, {kPtrSbU32, kSbp, kSsbo, kC0, kL});
        if (m.store_memory) put(w, OpStore, {kSbp, kC1});
        if (m.atomic_memory) put(w, OpAtomicIAdd, {kU32, kAtom, kSbp, kCScope, kC0, kC1});
        if (m.float_atomic) put(w, m.float_atomic, {kF32, kAtom2, kSbp, kCScope, kC0, kF1});
        if (m.signed_atomic) put(w, OpAtomicSMax, {kI32, kAtomI, kSbp, kCScope, kC0, kCI1});
        if (m.param_store) put(w, OpFunctionCall, {kVoid, kCall2, kHelper2, kSbp});
        if (m.select_store) {   // (a pointer to word l or word 1, picked: its type comes from the select alone)
            put(w, OpAccessChain, {kPtrSbU32, kSbp2, kSsbo, kC0, kC1});
            put(w, OpSelect, {kPtrSbU32, kSel, kTrue, kSbp, kSbp2});
            put(w, OpStore, {kSel, kC1});
        }
        if (m.copy_store) {
            put(w, OpCopyObject, {kPtrSbU32, kCopyP, kSbp});
            put(w, OpStore, {kCopyP, kC1});
        }
        if (m.ext_write) put(w, OpExtInst, {kF32, kExt, kGlsl, m.ext_write, kF1, kSbp});
        if (m.plain_reads) {   // (c4's first vector, word l of the storage buffer and its length read)
            put(w, OpAccessChain, {kPtrUniV4, kUc, kC4, kC0});
            put(w, OpLoad, {kV4F, kUv, kUc});
            put(w, OpLoad, {kU32, kSl, kSbp});
            put(w, OpArrayLength, {kU32, kAl, kSsbo, 0});
        }
        if (m.load_store) {   // (the pointer kept in a variable, loaded back, stored through)
            put(w, OpStore, {kFv, kSbp});
            put(w, OpLoad, {kPtrSbU32, kLp, kFv});
            put(w, OpStore, {kLp, kC1});
        }
        if (m.coop_vector_store) put(w, kOpCooperativeVectorStoreNV, {kSbp, kC0, kC1});
        if (m.modf_corner) {   // (Position[l].y as Modf's whole part)
            put(w, OpAccessChain, {kPtrOutF32, kPc4, kPos, kL, kC1});
            put(w, OpExtInst, {kF32, kExt, kGlsl, kModf, kF1, kPc4});
        }
        if (m.chain_of_chain) {   // (Position[l], then its component 1: a chain on a chain)
            put(w, OpAccessChain, {kPtrOutV4, kPv, kPos, kL});
            put(w, OpAccessChain, {kPtrOutF32, kPc3, kPv, kC1});
            put(w, OpStore, {kPc3, kF1});
        }
        if (m.copies) {   // (a chain on Position, copied m.copies times, the last copy stored through)
            put(w, OpAccessChain, {kPtrOutF32, kBound, kPos, kL, kC1});
            for (uint32_t i = 1; i <= m.copies; i++) put(w, OpCopyObject, {kPtrOutF32, kBound + i, kBound + i - 1});
            put(w, OpStore, {kBound + m.copies, kF1});
        }
        if (m.store_in_helper || m.helper_in_bounds) put(w, OpFunctionCall, {kVoid, kCall, kHelper});
        put(w, OpReturn, {});
        if (m.else_after) {   // (the else block: Position[0].y, reached from the branch, not from the merge block)
            put(w, OpLabel, {kElse});
            put(w, OpAccessChain, {kPtrOutF32, kPc5, kPos, kC0, kC1});
            put(w, OpStore, {kPc5, kF1});
            put(w, OpBranch, {kMerge});
        }
    }
    put(w, OpFunctionEnd, {});
    if (!m.task && m.param_store) {   // (a helper that stores into the storage buffer its parameter points into)
        put(w, OpFunction, {kVoid, kHelper2, kFunctionNone, kFnP});
        put(w, OpFunctionParameter, {kPtrSbU32, kParam});
        put(w, OpLabel, {kH2Label});
        put(w, OpStore, {kParam, kC1});
        put(w, OpReturn, {});
        put(w, OpFunctionEnd, {});
    }
    if (!m.task && (m.store_in_helper || m.helper_in_bounds)) {   // (the helper: a corner's component stored there)
        put(w, OpFunction, {kVoid, kHelper, kFunctionNone, kFn});
        put(w, OpLabel, {kHelperLabel});
        put(w, m.helper_in_bounds ? OpInBoundsAccessChain : OpAccessChain, {kPtrOutF32, kPc2, kPos, kC0, kC0});
        put(w, OpStore, {kPc2, kF1});
        put(w, OpReturn, {});
        put(w, OpFunctionEnd, {});
    }
    return w;
}

/// Every instruction of a module: (opcode, its words from the opcode's)
std::vector<std::pair<uint32_t, std::vector<uint32_t>>> instructions(const std::vector<uint32_t>& w) {
    std::vector<std::pair<uint32_t, std::vector<uint32_t>>> out;
    for (size_t at = 5; at < w.size();) {
        const uint32_t n = w[at] >> 16;
        if (!n || at + n > w.size()) break;
        out.push_back({w[at] & 0xffffu, std::vector<uint32_t>(w.begin() + (ptrdiff_t)at, w.begin() + (ptrdiff_t)(at + n))});
        at += n;
    }
    return out;
}
size_t count_of(const std::vector<uint32_t>& w, uint32_t code) {
    size_t n = 0;
    for (const auto& [c, words] : instructions(w)) n += c == code;
    return n;
}
/// The value an OpConstant of the module gives an id (~0u: none)
uint32_t constant_of(const std::vector<uint32_t>& w, uint32_t id) {
    for (const auto& [c, words] : instructions(w))
        if (c == OpConstant && words.size() == 4 && words[2] == id) return words[3];
    return ~0u;
}

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        printf("FAIL: %s\n", what);
        failures++;
    }
}

void write_to(const std::string& to, const std::vector<uint32_t>& w) {
    FILE* f = fopen(to.c_str(), "wb");
    const bool ok = f && fwrite(w.data(), 4, w.size(), f) == w.size();
    if (f) fclose(f);
    check(ok, ("written: " + to).c_str());
}
void write(const std::string& dir, const char* name, const std::vector<uint32_t>& w) { write_to(dir + "/" + name, w); }

void made_modules(const char* dir) {
    namespace mc = mesh_capture_spirv;
    const char* why = nullptr;
    // the task module: its workgroup's number into payload word 799, before it launches the mesh workgroups
    Shape ts;
    ts.task = true;
    const std::vector<uint32_t> task = make(ts);
    std::vector<uint32_t> task_out;
    check(mc::patch_task(task, task_out, &why), "a task module is patched");
    {
        const auto ins = instructions(task_out);
        size_t stores_799 = 0, emit = 0, last_store_799 = 0;
        for (size_t i = 0; i < ins.size(); i++) {
            const auto& [c, words] = ins[i];
            if (c == OpEmitMeshTasksEXT) emit = i;
            if (c == OpAccessChain && words.size() == 5 && words[3] == kPay && constant_of(task_out, words[4]) == mc::kTaskWord)
                stores_799++, last_store_799 = i;
        }
        check(stores_799 == 1 && emit > last_store_799, "the task stores its number in payload word 799 before it launches");
        check(task_out[3] > task[3], "the task module's id bound grows");
    }
    {   // (BeanBot F20: the workgroup's invocation 0 alone writes the word (of its 32 here): one store through the word's
        // pointer, in a block entered when LocalInvocationIndex == 0, whose join is the launch's block (F22: the store
        // itself, not only where its pointer is made); one BuiltIn LocalInvocationIndex, in the entry point's interface)
        const auto one_writer = [&](const std::vector<uint32_t>& t) {
            std::set<uint32_t> index_vars, loads, tests, word_ptrs;
            uint32_t write_label = 0, join = 0, current = 0, store_block = 0, emit_block = 0;
            size_t builtins = 0, named = 0, stores = 0;
            for (const auto& [c, words] : instructions(t))
                if (c == OpDecorate && words.size() == 4 && words[2] == kBuiltIn && words[3] == kLocalInvocationIndex)
                    index_vars.insert(words[1]), builtins++;
            for (const auto& [c, words] : instructions(t)) {
                if (c == OpEntryPoint)
                    for (size_t k = 3; k < words.size(); k++) named += index_vars.count(words[k]);
                if (c == OpLabel) current = words[1];
                if (c == OpLoad && index_vars.count(words[3])) loads.insert(words[2]);
                if (c == OpIEqual && (loads.count(words[3]) || loads.count(words[4])) &&
                    (constant_of(t, words[3]) == 0u || constant_of(t, words[4]) == 0u))
                    tests.insert(words[2]);
                if (c == OpBranchConditional && tests.count(words[1])) write_label = words[2], join = words[3];
                if (c == OpAccessChain && words.size() == 5 && words[3] == kPay && constant_of(t, words[4]) == mc::kTaskWord)
                    word_ptrs.insert(words[2]);
                if (c == OpStore && word_ptrs.count(words[1])) stores++, store_block = current;
                if (c == OpEmitMeshTasksEXT) emit_block = current;
            }
            return builtins == 1 && named == 1 && write_label && stores == 1 && store_block == write_label && emit_block == join;
        };
        {   // (F22: the check fails when the store is gone: the patched task module with that one store left out)
            std::vector<uint32_t> no_store;
            no_store.insert(no_store.end(), task_out.begin(), task_out.begin() + 5);
            std::set<uint32_t> ptrs;
            for (const auto& [c, words] : instructions(task_out)) {
                if (c == OpAccessChain && words.size() == 5 && words[3] == kPay && constant_of(task_out, words[4]) == mc::kTaskWord)
                    ptrs.insert(words[2]);
                if (c == OpStore && ptrs.count(words[1])) continue;
                no_store.insert(no_store.end(), words.begin(), words.end());
            }
            check(!one_writer(no_store), "the one-writer check fails when the store through the word's pointer is gone (F22)");
        }
        check(one_writer(task_out), "the task workgroup's invocation 0 alone (of 32) writes word 799, and all launch after the join");
        Shape ts_index;
        ts_index.task = true, ts_index.task_index = true;
        std::vector<uint32_t> index_out;
        why = nullptr;
        check(mc::patch_task(make(ts_index), index_out, &why) && one_writer(index_out),
              "a task module with its own LocalInvocationIndex uses it (declared once)");
        if (why) printf("  (refused: %s)\n", why);
        if (dir) write(dir, "made_task_index.spv", make(ts_index)), write(dir, "made_task_index.cap.spv", index_out);
        // (review 8: a task module with no OpTypeBool gets one; its own Input u32 pointer type is used for our
        // LocalInvocationIndex; refused: a task before SPIR-V 1.4, a LocalInvocationIndex that is not a 32-bit integer,
        // a launch that hands on no payload (word 799 would not reach the mesh stage))
        Shape no_bool, in_u32, t13, idx_f, no_pay;
        no_bool.task = in_u32.task = t13.task = idx_f.task = no_pay.task = true;
        no_bool.task_no_bool = true, in_u32.task_in_u32 = true, t13.version = 0x10300;
        idx_f.task_index = true, idx_f.task_index_float = true, no_pay.task_no_payload = true;
        std::vector<uint32_t> bool_out, u32_out, left;
        const auto said = [&](const char* part) { return why && std::string(why).find(part) != std::string::npos; };
        why = nullptr;
        check(mc::patch_task(make(no_bool), bool_out, &why) && one_writer(bool_out) && count_of(bool_out, OpTypeBool) == 1,
              "a task module with no OpTypeBool gets one");
        why = nullptr;
        const bool u32_patched = mc::patch_task(make(in_u32), u32_out, &why) && one_writer(u32_out);
        size_t in_u32_types = 0;
        for (const auto& [c, words] : instructions(u32_out))
            in_u32_types += c == OpTypePointer && words.size() == 4 && words[2] == kInput && words[3] == kU32;
        check(u32_patched && in_u32_types == 1, "a task module's own Input u32 pointer type serves our LocalInvocationIndex");
        why = nullptr;
        check(!mc::patch_task(make(t13), left, &why) && said("1.4"), "a task module before SPIR-V 1.4 is refused");
        why = nullptr;
        check(!mc::patch_task(make(idx_f), left, &why) && said("not a 32-bit integer"),
              "a task module whose LocalInvocationIndex is not a 32-bit integer is refused");
        why = nullptr;
        check(!mc::patch_task(make(no_pay), left, &why) && said("no payload"), "a launch that hands on no payload is refused");
        if (dir) {
            write(dir, "made_task_no_bool.cap.spv", bool_out), write(dir, "made_task_in_u32.cap.spv", u32_out);
            write(dir, "made_task_no_payload.spv", make(no_pay));
        }
    }
    // the mesh module: atomic stores into the arena only, one slot atomic, one broadcast, the capability added
    const std::vector<uint32_t> mesh = make(Shape{});
    std::vector<uint32_t> mesh_out;
    why = nullptr;
    check(mc::patch_mesh(mesh, mesh_out, &why, 32), "a mesh module is patched");
    if (why) printf("  (refused: %s)\n", why);
    check(count_of(mesh_out, OpStore) == count_of(mesh, OpStore), "the patch adds no plain store");
    // (the header's three words, the map's, the one corner component and the one triangle the module stores)
    check(count_of(mesh_out, OpAtomicStore) == 6, "every write into the arena is an atomic store (6 here)");
    check(count_of(mesh_out, OpAtomicIAdd) == 1, "one atomic takes the slot");
    check(count_of(mesh_out, OpGroupNonUniformBroadcast) == 0, "no broadcast by a lane's number");
    check(count_of(mesh_out, OpGroupNonUniformBroadcastFirst) == 1, "one broadcast hands the slot on");
    check(count_of(mesh_out, OpGroupNonUniformElect) == 1, "one lane is elected");
    {   // (BeanBot F15: the lane that adds 1 is the lane the broadcast reads: elect -> and -> select -> the atomic's
        // increment -> its result -> broadcast-first)
        uint32_t elected = 0, take = 0, inc = 0, old = 0, slot = 0;
        for (const auto& [c, words] : instructions(mesh_out)) {
            if (c == OpGroupNonUniformElect) elected = words[2];
            if (c == OpLogicalAnd && elected && (words[3] == elected || words[4] == elected)) take = words[2];
            if (c == OpSelect && take && words[3] == take && constant_of(mesh_out, words[4]) == 1u && constant_of(mesh_out, words[5]) == 0u)
                inc = words[2];
            if (c == OpAtomicIAdd && inc && words[6] == inc) old = words[2];
            if (c == OpGroupNonUniformBroadcastFirst && old && words[4] == old) slot = words[2];
        }
        check(elected && take && inc && old && slot, "the elected lane adds 1, and the broadcast reads that lane's result");
    }
    size_t ballots = 0;
    for (const auto& [c, words] : instructions(mesh_out)) ballots += c == OpCapability && words[1] == kBallot;
    check(ballots == 1, "the broadcast's capability is added");
    size_t c4_set1 = 0;
    for (const auto& [c, words] : instructions(mesh_out))
        c4_set1 += c == OpDecorate && (words[1] == kC4 || words[1] == kC5) && words[2] == kDescriptorSet && words[3] == mc::kSet;
    check(c4_set1 == 2, "c4 and c5 are read from set 1");
    size_t interface_added = 0;
    for (const auto& [c, words] : instructions(mesh_out))
        if (c == OpEntryPoint)
            for (size_t k = 3; k < words.size(); k++) interface_added += words[k] == kWgId || words[k] == kPay;
    check(interface_added == 2, "the workgroup id and the payload the patch reads are added to the interface");
    Shape with_ballot;
    with_ballot.ballot = true;
    std::vector<uint32_t> out;
    check(mc::patch_mesh(make(with_ballot), out, &why, 32), "a mesh module that has the capability is patched");
    ballots = 0;
    for (const auto& [c, words] : instructions(out)) ballots += c == OpCapability && words[1] == kBallot;
    check(ballots == 1, "the capability is not declared twice");
    // the game's atomic on its memory leaves it as it is: its value is 0 in the copy
    Shape atomic;
    atomic.atomic_memory = true;
    const std::vector<uint32_t> with_atomic = make(atomic);
    out.clear();
    check(mc::patch_mesh(with_atomic, out, &why, 32), "a mesh module with an atomic add on its memory is patched");
    size_t harmless = 0;
    for (const auto& [c, words] : instructions(out))
        harmless += c == OpAtomicIAdd && words.size() == 7 && words[3] == kSbp && constant_of(out, words[6]) == 0u;
    check(harmless == 1, "the game's atomic add gets the value 0");
    // refused: a store into the game's memory, a workgroup wider than a subgroup, SPIR-V before 1.3, no c4 and c5
    Shape store;
    store.store_memory = true;
    out.clear();
    check(!mc::patch_mesh(make(store), out, &why, 32) && out.empty(), "a mesh module that stores into its memory is refused");
    Shape wide;
    wide.lanes = 64;
    check(!mc::patch_mesh(make(wide), out, &why, 32), "a workgroup of 64 lanes with subgroups of 32 is refused");
    check(mc::patch_mesh(make(wide), out, &why, 64), "a workgroup of 64 lanes with subgroups of 64 is patched");
    check(!mc::patch_mesh(make(Shape{}), out, &why, 0), "no lanes known: refused");
    Shape big;   // (BeanBot F14: outputs past a slot's 96 corners and triangles would write past the slot)
    big.outputs = 128;
    check(!mc::patch_mesh(make(big), out, &why, 32), "a module that may output 128 corners is refused (a slot holds 96)");
    Shape small;
    small.outputs = 64;
    check(mc::patch_mesh(make(small), out, &why, 32), "a module of 64 corners is patched");
    Shape old;
    old.version = 0x10200;
    check(!mc::patch_mesh(make(old), out, &why, 32), "SPIR-V 1.2 is refused");
    if (dir) write(dir, "made_mesh_wide.cap.spv", [&] { std::vector<uint32_t> o; mc::patch_mesh(make(wide), o, &why, 64); return o; }());
    Shape unnamed;
    unnamed.names = false;
    check(!mc::patch_mesh(make(unnamed), out, &why, 32), "a module without c4 and c5 is refused");
    // (HumanBean's review: the payload must hold word 799, and the slot's code must go where every lane comes before every
    // later store)
    const auto said = [&](const char* part) { return why && std::string(why).find(part) != std::string::npos; };
    Shape short_task, short_mesh;
    short_task.task = true, short_task.payload = 799, short_mesh.payload = 799;
    why = nullptr;
    check(!mc::patch_task(make(short_task), out, &why) && said("payload"), "a task module whose payload is 799 words is refused");
    why = nullptr;
    check(!mc::patch_mesh(make(short_mesh), out, &why, 32) && said("payload"), "a mesh module whose payload is 799 words is refused");
    Shape in_branch, after_branch;
    in_branch.outputs_in_branch = true, after_branch.branch_before = true;
    why = nullptr;
    check(!mc::patch_mesh(make(in_branch), out, &why, 32) && said("branch"),
          "a mesh module whose OpSetMeshOutputsEXT is inside a branch is refused");
    std::vector<uint32_t> after_out;
    why = nullptr;
    check(mc::patch_mesh(make(after_branch), after_out, &why, 32), "a mesh module with a branch closed before it is patched");
    if (why) printf("  (refused: %s)\n", why);
    if (dir) write(dir, "made_mesh_after_branch.spv", make(after_branch)), write(dir, "made_mesh_after_branch.cap.spv", after_out);
    // (BeanBot on fb81ed9: the map's key is the task's number * 32 + the workgroup's x, so a task launches along x alone,
    // a workgroup past its task's first 32 writes into the trash, and every copied store is in main, where the slot is)
    Shape along_y, helper;
    along_y.task = true, along_y.launch_y = true, helper.store_in_helper = true;
    why = nullptr;
    check(!mc::patch_task(make(along_y), out, &why) && said("y or z"), "a task module that launches along y is refused");
    why = nullptr;
    check(!mc::patch_mesh(make(helper), out, &why, 32) && said("outside the entry point's function"),
          "a mesh module that stores a corner in another function is refused");
    {
        uint32_t past = 0;   // (workgroup x < 32, and'ed into the task's test)
        for (const auto& [c, words] : instructions(mesh_out))
            if (c == OpULessThan && constant_of(mesh_out, words[4]) == mc::kMeshPerTask) past = words[2];
        size_t used = 0;
        for (const auto& [c, words] : instructions(mesh_out))
            used += past && c == OpLogicalAnd && (words[3] == past || words[4] == past);
        check(past && used == 1, "a workgroup past its task's first 32 is no task of the table (its writes go to the trash)");
    }
    // (BeanBot F18: every pointer into the outputs counts, not only OpAccessChain on the variable)
    Shape helper_ib, chained, main_ib;
    helper_ib.helper_in_bounds = true, chained.chain_of_chain = true, main_ib.main_in_bounds = true;
    why = nullptr;
    check(!mc::patch_mesh(make(helper_ib), out, &why, 32) && said("outside the entry point's function"),
          "a mesh module that stores a corner through an in-bounds chain in another function is refused");
    why = nullptr;
    check(!mc::patch_mesh(make(chained), out, &why, 32) && said("does not copy"),
          "a mesh module that stores a corner through a chain of a chain is refused");
    std::vector<uint32_t> ib_out;
    why = nullptr;
    check(mc::patch_mesh(make(main_ib), ib_out, &why, 32), "an in-bounds chain on Position in main is patched");
    if (why) printf("  (refused: %s)\n", why);
    check(count_of(ib_out, OpAtomicStore) == count_of(mesh_out, OpAtomicStore), "... and its store is copied as a plain one");
    if (dir) write(dir, "made_mesh_in_bounds.spv", make(main_ib)), write(dir, "made_mesh_in_bounds.cap.spv", ib_out);
    // (BeanBot F19: a pointer's origin is followed to its end, however long its chain of copies: 70 here, past the 64
    // a cut walk stopped at, which took the 64th copy for a pointer of something else and let the store through)
    // (the fresh review: a float atomic, and a store through a pointer parameter, still write the game's memory three
    // times a frame; the patch adds to the interface, which SPIR-V before 1.4 does not allow)
    Shape fatom, pstore, v13;
    fatom.float_atomic = OpAtomicFAddEXT, fatom.elem = 1, pstore.param_store = true, v13.version = 0x10300;
    why = nullptr;
    check(!mc::patch_mesh(make(fatom), out, &why, 32) && said("writes the game's memory"),
          "a float atomic add on the game's memory is refused");
    why = nullptr;
    check(!mc::patch_mesh(make(pstore), out, &why, 32) && said("writes the game's memory"),
          "a store into the game's memory through a function's pointer parameter is refused");
    why = nullptr;
    check(!mc::patch_mesh(make(v13), out, &why, 32) && said("1.4"), "SPIR-V 1.3 is refused (the patch adds to the interface)");
    for (const uint32_t n : {3u, 70u}) {
        Shape copied;
        copied.copies = n;
        why = nullptr;
        check(!mc::patch_mesh(make(copied), out, &why, 32) && said("does not copy"),
              ("a mesh module that stores a corner through " + std::to_string(n) + " copies of a chain on it is refused").c_str());
    }
    // (the fresh review 2 on #4044: writes of the game's memory through pointers of every making, by Modf and Frexp, an
    // order of blocks where a later store is not reached through OpSetMeshOutputsEXT's block, a cut instruction, and a
    // corner or triangle past the slot)
    {
        Shape fmin, sgn, sel, cpy, modf_mem, frexp_mem;
        fmin.float_atomic = OpAtomicFMinEXT, fmin.elem = 1, sgn.signed_atomic = true, sgn.elem = 2;
        sel.select_store = true, cpy.copy_store = true;
        modf_mem.ext_write = kModf, modf_mem.elem = 1, frexp_mem.ext_write = kFrexp;
        const std::pair<const Shape*, const char*> writers[] = {
            {&fmin, "a float atomic min on the game's memory is refused"},
            {&sgn, "a signed atomic max on the game's memory is refused"},
            {&sel, "a store through an OpSelect of pointers into the game's memory is refused"},
            {&cpy, "a store through an OpCopyObject of a pointer into the game's memory is refused"},
            {&modf_mem, "a Modf into the game's memory is refused"},
            {&frexp_mem, "a Frexp into the game's memory is refused"},
        };
        for (const auto& [shape, what] : writers) {
            why = nullptr;
            check(!mc::patch_mesh(make(*shape), out, &why, 32) && said("writes the game's memory"), what);
        }
        // (the fresh review 3 on #4044: a second import of GLSL.std.450, a store into a uniform block, a pointer loaded
        // back from a variable, an instruction the patcher does not know that takes a pointer into the game's memory; a
        // 64-bit index and signed triangle indices, which the copy cannot take)
        Shape twice, loaded, coopv, idx64, tri_i, reads;
        twice.ext_write = kModf, twice.elem = 1, twice.glsl_twice = true;
        loaded.load_store = true, coopv.coop_vector_store = true;
        idx64.index64 = true, tri_i.tri_signed = true, reads.plain_reads = true;
        const std::pair<const Shape*, const char*> writers3[] = {
            {&twice, "a Modf into the game's memory through the first of two GLSL.std.450 imports is refused"},
            {&loaded, "a store through a pointer into the game's memory loaded from a variable is refused"},
            {&coopv, "an unknown instruction that takes a pointer into the game's memory is refused"},
        };
        for (const auto& [shape, what] : writers3) {
            why = nullptr;
            check(!mc::patch_mesh(make(*shape), out, &why, 32) && said("writes the game's memory"), what);
        }
        why = nullptr;
        check(!mc::patch_mesh(make(idx64), out, &why, 32) && said("not a 32-bit integer"),
              "a corner indexed by a 64-bit number is refused");
        why = nullptr;
        check(!mc::patch_mesh(make(tri_i), out, &why, 32) && said("three 32-bit unsigned words"),
              "signed triangle indices are refused");
        // (review 7: reads of c4 and of the storage buffer, OpArrayLength, and a switch case equal to the storage
        // buffer's id refuse nothing: a module that only reads is patched)
        std::vector<uint32_t> reads_out;
        why = nullptr;
        check(mc::patch_mesh(make(reads), reads_out, &why, 32), "a mesh module that only reads c4 and the game's memory is patched");
        if (why) printf("  (refused: %s)\n", why);
        if (dir) {
            write(dir, "made_mesh_glsl_twice.spv", make(twice)), write(dir, "made_mesh_loaded.spv", make(loaded));
            write(dir, "made_mesh_index64.spv", make(idx64)), write(dir, "made_mesh_tri_signed.spv", make(tri_i));
            write(dir, "made_mesh_reads.spv", make(reads)), write(dir, "made_mesh_reads.cap.spv", reads_out);
        }
        Shape modf_corner, else_after;
        modf_corner.modf_corner = true, else_after.else_after = true;
        why = nullptr;
        check(!mc::patch_mesh(make(modf_corner), out, &why, 32) && said("Modf or Frexp"), "a Modf into a corner is refused");
        why = nullptr;
        check(!mc::patch_mesh(make(else_after), out, &why, 32) && said("goes past it"),
              "a branch from before OpSetMeshOutputsEXT's block to a store after it in the text is refused");
        std::vector<uint32_t> cut = make(Shape{});
        cut.push_back(2u << 16 | OpStore), cut.push_back(kPc);   // (an OpStore of one operand, the module's last)
        why = nullptr;
        check(!mc::patch_mesh(cut, out, &why, 32) && said("broken"), "a cut last instruction is refused");
        std::vector<uint32_t> no_end = make(Shape{});
        no_end.pop_back();   // (its last OpFunctionEnd gone: the module ends on main's OpReturn (review 7))
        why = nullptr;
        check(!mc::patch_mesh(no_end, out, &why, 32) && said("OpFunctionEnd"), "a module that ends inside a function is refused");
        if (dir) {   // (the made modules, for spirv-val: each must be valid, so that what is refused is the shape alone)
            write(dir, "made_mesh_fmin.spv", make(fmin)), write(dir, "made_mesh_fadd.spv", make(fatom));
            write(dir, "made_mesh_signed.spv", make(sgn)), write(dir, "made_mesh_select.spv", make(sel));
            write(dir, "made_mesh_copy.spv", make(cpy)), write(dir, "made_mesh_modf.spv", make(modf_mem));
            write(dir, "made_mesh_frexp.spv", make(frexp_mem)), write(dir, "made_mesh_modf_corner.spv", make(modf_corner));
            write(dir, "made_mesh_else_after.spv", make(else_after)), write(dir, "made_mesh_param.spv", make(pstore));
        }
        // (every corner and triangle store's arena index goes through a test against the slot: vertex and primitive
        // < 96, component < 4; one past them writes into the trash's first word)
        // (the tests, and a select by each, or by the and of the corner's two, picking the slot's index or another)
        size_t under96 = 0, under4 = 0, picked = 0;
        std::set<uint32_t> tests, both;
        for (const auto& [c, words] : instructions(mesh_out)) {
            const bool t96 = c == OpULessThan && constant_of(mesh_out, words[4]) == mc::kCorners;
            const bool t4 = c == OpULessThan && constant_of(mesh_out, words[4]) == 4u;
            under96 += t96, under4 += t4;
            if (t96 || t4) tests.insert(words[2]);
            if (c == OpLogicalAnd && tests.count(words[3]) && tests.count(words[4])) both.insert(words[2]);
            picked += c == OpSelect && words[1] == kU32 && (both.count(words[3]) || tests.count(words[3]));
        }
        check(under96 == 2 && under4 == 1 && both.size() == 1 && picked == 2,
              "the corner's vertex and component and the triangle's number are tested against the slot, and the tests pick the index");
    }
    if (dir) {
        write(dir, "made_task.spv", task), write(dir, "made_task.cap.spv", task_out);
        write(dir, "made_mesh.spv", mesh), write(dir, "made_mesh.cap.spv", mesh_out);
        write(dir, "made_mesh_atomic.spv", with_atomic);
        std::vector<uint32_t> a;
        if (mc::patch_mesh(with_atomic, a, &why, 32)) write(dir, "made_mesh_atomic.cap.spv", a);
    }
}

/// A module named on the command line: patched as a task module, else as a mesh module (32 lanes), written beside it;
/// one refused both ways is a failure
void named_module(const char* path) {
    std::vector<uint32_t> in, out;
    FILE* f = fopen(path, "rb");
    if (!f) return check(false, (std::string(path) + ": read").c_str());
    fseek(f, 0, SEEK_END);
    in.resize((size_t)ftell(f) / 4);
    fseek(f, 0, SEEK_SET);
    const size_t got = fread(in.data(), 4, in.size(), f);
    fclose(f);
    const char* why = "";
    const bool task = got == in.size() && mesh_capture_spirv::patch_task(in, out, &why);
    const char* why_mesh = "";
    if (!task && (got != in.size() || !mesh_capture_spirv::patch_mesh(in, out, &why_mesh, 32))) {
        printf("%s: left alone: as a task module: %s; as a mesh module: %s\n", path, why, why_mesh);
        return check(false, (std::string(path) + ": patched").c_str());
    }
    write_to(std::string(path) + ".cap.spv", out);
    printf("%s: patched as a %s module, %zu -> %zu words\n", path, task ? "task" : "mesh", in.size(), out.size());
}

}   // namespace

int main(int argc, char** argv) {
    const char* dir = nullptr;
    std::vector<const char*> named;
    for (int i = 1; i < argc; i++) {
        if (std::string(argv[i]) == "--write" && i + 1 < argc) dir = argv[++i];
        else named.push_back(argv[i]);
    }
    made_modules(dir);
    for (const char* path : named) named_module(path);
    printf("mesh_capture_spirv: %s (%d failed)\n", failures ? "FAILED" : "all checks hold", failures);
    return failures ? 1 : 0;
}
