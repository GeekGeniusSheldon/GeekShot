// SPDX-License-Identifier: GPL-3.0-or-later
// Ray-traced reflections' way into the game's lighting (vk_rt_refl.cpp): a fragment module's SPIR-V with a traced
// function called at its specular environment lookup. Nothing of Vulkan here, so that tests/rt_refl_spirv_test.cpp can run
// it alone on modules pulled out of the program cache, and spirv-val can check what it makes.
//
// What every lit program of the game takes its specular reflection from (read from the translated SPIR-V of the world's, the
// characters', the mesh-shader and the water's programs: docs/dev/reference/ray-tracing.md): two lookups of one environment cube,
//     diffuse  = textureLod(cube, (n.x, n.y, -n.z) / max|n|, L[388])
//     specular = textureLod(cube, (r.x, r.y, -r.z) / max|r|, roughness * L[388])
// L being the fragment stage's light block and its word 388 the cube's blurriest level. The second is the reflection, and
// its operands are all a ray needs: r is the reflection vector of the pixel's own shading normal, in the world; the other
// factor of its level is the roughness. So the module is given, right after that lookup:
//     rt_refl_in_sample = <the lookup's result>;  rt_refl_in_dir = <its direction>;  rt_refl_in_rough = <the roughness>;
//     rt_refl_main();
//     <the lookup's result> = rt_refl_out;
// rt_refl_main and everything it uses (its uniform block, the top level, the kept picture, ...) are shaders/rt_refl_lookup.frag,
// compiled on its own and LINKED in here: its types are found among the module's or added, its globals, decorations and
// functions added under new ids, its main() left out. What the game does with the lookup's result after (the decode, the
// environment BRDF, F0, the occlusion) is untouched, and so weighs the traced radiance as it did the cube's.
// A cube lookup whose level is not such a product (the diffuse one, a sky's) is left alone, and a module without one too.
//
// Why SPIR-V and not the recompiler's IR: as rt_gi_spirv.h (the translator's stamp, and the IR cannot name what is not the
// game's). This runs after that one, where a lit variant's fragment module is made (vk_rt_lit.cpp make).
#pragma once

#include <cstdint>
#include <cstring>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace rt_refl_spirv {

constexpr uint32_t kMip = 388;              // (the light block's word: the environment cube's blurriest level)
constexpr uint32_t kPlaceholderSet = 7;     // (the descriptor set rt_refl_lookup.frag names: the program's free one goes over it)
constexpr uint32_t kBindings = 9;           // (that set's bindings, 0..8: the frame's block, the top level, the kept colour and
                                            //  depth, the materials, the debug picture, the instances' table and the cut-outs' bits:
                                            //  the last two for the ALPHA build, vk_rt_hit.h, null otherwise; and the lantern
                                            //  lights' grid, null where there is none)
constexpr uint32_t kVersion = 1;

namespace detail {
enum : uint32_t {
    OpSourceContinued = 2, OpSource = 3, OpSourceExtension = 4, OpName = 5, OpMemberName = 6, OpString = 7, OpLine = 8,
    OpExtension = 10, OpExtInstImport = 11, OpExtInst = 12, OpMemoryModel = 14, OpEntryPoint = 15, OpExecutionMode = 16,
    OpCapability = 17, OpTypeVoid = 19, OpTypeBool = 20, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeMatrix = 24,
    OpTypeImage = 25, OpTypeSampler = 26, OpTypeSampledImage = 27, OpTypeArray = 28, OpTypeRuntimeArray = 29, OpTypeStruct = 30,
    OpTypePointer = 32, OpTypeFunction = 33, OpConstantTrue = 41, OpConstantFalse = 42, OpConstant = 43, OpConstantComposite = 44,
    OpConstantNull = 46, OpFunction = 54, OpFunctionParameter = 55, OpFunctionEnd = 56, OpFunctionCall = 57, OpVariable = 59,
    OpLoad = 61, OpStore = 62, OpAccessChain = 65, OpInBoundsAccessChain = 66, OpDecorate = 71, OpMemberDecorate = 72,
    OpVectorShuffle = 79, OpCompositeConstruct = 80, OpCompositeExtract = 81, OpCompositeInsert = 82, OpCopyObject = 83,
    OpTranspose = 84, OpSampledImage = 86, OpImageSampleImplicitLod = 87, OpImageSampleExplicitLod = 88, OpImageFetch = 95,
    OpImageRead = 98, OpImageWrite = 99, OpImage = 100, OpImageQuerySizeLod = 103, OpImageQuerySize = 104,
    OpImageQueryLevels = 106, OpFAdd = 129, OpFMul = 133, OpNoLine = 317, OpModuleProcessed = 330, OpPhi = 245, OpLoopMerge = 246,
    OpSelectionMerge = 247, OpLabel = 248, OpBranch = 249, OpBranchConditional = 250, OpKill = 252, OpReturn = 253,
    OpReturnValue = 254, OpUnreachable = 255, OpTypeRayQueryKHR = 4472, OpRayQueryInitializeKHR = 4473,
    OpRayQueryTerminateKHR = 4474, OpRayQueryGenerateIntersectionKHR = 4475, OpRayQueryConfirmIntersectionKHR = 4476,
    OpRayQueryProceedKHR = 4477, OpRayQueryGetIntersectionTypeKHR = 4479, OpTypeAccelerationStructureKHR = 5341,
};
constexpr uint32_t kMagic = 0x07230203, kFragment = 4, kBuiltIn = 11, kFragCoord = 15, kDescriptorSet = 34, kLod = 2, kCube = 3, kDim2D = 1,
                   kPrivate = 6, kEarlyFragmentTests = 9;

/// Which words of an instruction are ids. result: 0 none, 1 the result is word 1 (a type, a label), 2 the type is word 1 and
/// the result word 2. Past those, the words [from, to) are ids (to < 0: to the end), and again from `more` to the end (0: no)
struct Shape {
    int8_t result = -1, from = 0, to = 0, more = 0;
    bool known() const { return result >= 0; }
};
inline Shape shape_of(uint32_t op) {
    // (values made of ids alone: conversions, arithmetic, logic and comparisons, bits, derivatives)
    if ((op >= 109 && op <= 122) || op == 124 || (op >= 126 && op <= 152) || (op >= 154 && op <= 191) || (op >= 194 && op <= 205) ||
        (op >= 207 && op <= 215) || (op >= 6016 && op <= 6032) || op == 5340 || op == 366 || op == 339 || op == 341)
        // (5340: the hit's triangle's corners; 366: a quad swap; 339, 341: a ballot and one bit of it, the quad's live lanes)
        return {2, 3, -1, 0};
    switch (op) {
    case OpTypeVoid: case OpTypeBool: case OpTypeInt: case OpTypeFloat: case OpTypeSampler: case OpTypeRayQueryKHR:
    case OpTypeAccelerationStructureKHR: case OpLabel:
        return {1, 2, 2, 0};
    case OpTypeVector: case OpTypeMatrix: case OpTypeImage: return {1, 2, 3, 0};
    case OpTypeSampledImage: case OpTypeArray: case OpTypeRuntimeArray: case OpTypeStruct: case OpTypeFunction: return {1, 2, -1, 0};
    case OpTypePointer: return {1, 3, -1, 0};
    case OpConstantTrue: case OpConstantFalse: case OpConstantNull: case OpConstant: case OpFunctionParameter: return {2, 3, 3, 0};
    case OpConstantComposite: case OpFunctionCall: case OpAccessChain: case OpInBoundsAccessChain: case OpCompositeConstruct:
    case OpCopyObject: case OpTranspose: case OpSampledImage: case OpImage: case OpImageQuerySizeLod: case OpImageQuerySize:
    case OpImageQueryLevels: case OpPhi: case OpRayQueryProceedKHR: case OpRayQueryGetIntersectionTypeKHR:
        return {2, 3, -1, 0};
    case OpVariable: case OpFunction: return {2, 4, -1, 0};
    case OpLoad: case OpCompositeExtract: return {2, 3, 4, 0};
    case 68: return {2, 3, 4, 0};   // (OpArrayLength: a runtime array's length, its structure an id, the member a literal)
    case OpVectorShuffle: case OpCompositeInsert: return {2, 3, 5, 0};
    case OpExtInst: return {2, 3, 4, 5};
    case OpImageSampleImplicitLod: case OpImageSampleExplicitLod: case OpImageFetch: case OpImageRead: return {2, 3, 5, 6};
    case OpStore: return {0, 1, 3, 0};
    case OpImageWrite: return {0, 1, 4, 5};
    case OpBranch: case OpReturnValue: case OpRayQueryInitializeKHR: case OpRayQueryTerminateKHR:
    case OpRayQueryGenerateIntersectionKHR: case OpRayQueryConfirmIntersectionKHR:
        return {0, 1, -1, 0};
    case OpBranchConditional: return {0, 1, 4, 0};
    case OpSelectionMerge: case OpDecorate: case OpMemberDecorate: return {0, 1, 2, 0};
    case OpLoopMerge: return {0, 1, 3, 0};
    case OpReturn: case OpKill: case OpUnreachable: case OpFunctionEnd: return {0, 1, 1, 0};
    }
    return {};
}
/// f(the word's index) for every id of the instruction at a; false: an instruction this does not know
template <class F>
inline bool ids_of(const uint32_t* a, F&& f) {
    const uint32_t count = a[0] >> 16;
    const Shape s = shape_of(a[0] & 0xffff);
    if (!s.known()) return false;
    if (s.result == 2) f(1u), f(2u);
    else if (s.result == 1) f(1u);
    const uint32_t to = s.to < 0 ? count : (uint32_t)s.to < count ? (uint32_t)s.to : count;
    for (uint32_t i = (uint32_t)s.from; i < to; i++) f(i);
    if (s.more)
        for (uint32_t i = (uint32_t)s.more; i < count; i++) f(i);
    return true;
}
/// A type that must not be in a module twice (SPIR-V: every type but the aggregates and pointers; pointers are shared too)
inline bool one_of_a_kind(uint32_t op) {
    switch (op) {
    case OpTypeVoid: case OpTypeBool: case OpTypeInt: case OpTypeFloat: case OpTypeVector: case OpTypeMatrix: case OpTypeImage:
    case OpTypeSampler: case OpTypeSampledImage: case OpTypePointer: case OpTypeFunction: case OpTypeRayQueryKHR:
    case OpTypeAccelerationStructureKHR:
        return true;
    }
    return false;
}
inline bool name_is(const uint32_t* a, uint32_t count, const char* name, bool prefix = false) {
    const size_t n = std::strlen(name);
    if ((size_t)(count - 2) * 4 < n + (prefix ? 0 : 1)) return false;
    const char* s = (const char*)&a[2];
    return !std::memcmp(s, name, n) && (prefix || s[n] == 0);
}

struct Out {
    std::vector<uint32_t>& w;
    void op(uint32_t code, std::initializer_list<uint32_t> operands) {
        w.push_back((uint32_t)(operands.size() + 1) << 16 | code);
        w.insert(w.end(), operands);
    }
};
}   // namespace detail

/// shaders/rt_refl_lookup.frag's module, read once: what of it goes into a lit program's module
struct Lookup {
    const uint32_t* w = nullptr;
    size_t n = 0;
    bool ok = false;
    const char* why = "not read";
    uint32_t version = 0, bound = 0, glsl = 0, main = 0, entry = 0, frag_coord = 0;
    uint32_t in_sample = 0, in_dir = 0, in_rough = 0, out = 0;           // (the four globals the call goes through)
    uint32_t in_metal = 0;   // (and a fifth: 1 for a program whose environment BRDF takes its F0 from the material)
    uint32_t in_mean = 0, sheen = 0;   // (a gem's sphere map: the map's mean, and the function called after its lookup; 0: none)
    uint32_t in_normal = 0;            // (and the view-space normal its coordinate was made from, when the linker finds it)
    uint32_t t_sample = 0, t_rough = 0, t_void = 0;                       // (the types of two of them, and of the call)
    bool early_tests = false;   // (the module it goes into is given early fragment tests: for the build that stores debug pictures)
    std::vector<uint32_t> capabilities;
    std::vector<size_t> extensions, decorations, globals, functions;    // (instructions, by their place in w)
    std::unordered_map<uint32_t, uint32_t> builtin_of;   // (a built-in variable -> which built-in: gl_FragCoord, gl_SubgroupInvocationID)

    Lookup() = default;
    Lookup(const uint32_t* words, size_t count, bool early = false) : early_tests(early) { read(words, count); }
    bool read(const uint32_t* words, size_t count) {
        using namespace detail;
        w = words, n = count, ok = false;
        if (n < 6 || w[0] != kMagic) return why = "the lookup is not SPIR-V", false;
        version = w[1], bound = w[3];
        std::unordered_map<uint32_t, uint32_t> pointee, var_type;   // (pointer type -> what it points at; variable -> its type)
        bool in_function = false, in_main = false;
        for (size_t at = 5; at < n;) {
            const uint32_t count_ = w[at] >> 16, code = w[at] & 0xffff;
            if (!count_ || at + count_ > n) return why = "the lookup: a broken instruction", false;
            const uint32_t* a = &w[at];
            switch (code) {
            case OpCapability: capabilities.push_back(a[1]); break;
            case OpExtension: extensions.push_back(at); break;
            case OpExtInstImport: glsl = a[1]; break;
            case OpEntryPoint: main = a[2]; break;
            case OpMemoryModel: case OpExecutionMode: case OpSource: case OpSourceContinued: case OpSourceExtension:
            case OpMemberName: case OpString: case OpLine: case OpNoLine: case OpModuleProcessed:
                break;
            case OpName:
                if (name_is(a, count_, "rt_refl_in_sample")) in_sample = a[1];
                else if (name_is(a, count_, "rt_refl_in_dir")) in_dir = a[1];
                else if (name_is(a, count_, "rt_refl_in_rough")) in_rough = a[1];
                else if (name_is(a, count_, "rt_refl_in_metal")) in_metal = a[1];
                else if (name_is(a, count_, "rt_refl_out")) out = a[1];
                else if (name_is(a, count_, "rt_refl_in_mean")) in_mean = a[1];
                else if (name_is(a, count_, "rt_refl_in_normal")) in_normal = a[1];
                else if (name_is(a, count_, "rt_refl_main(", true)) entry = a[1];
                else if (name_is(a, count_, "rt_refl_sheen(", true)) sheen = a[1];
                break;
            case OpDecorate:
                if (count_ == 4 && a[2] == kBuiltIn && a[3] == kFragCoord) frag_coord = a[1];
                if (count_ == 4 && a[2] == kBuiltIn) builtin_of[a[1]] = a[3];
                [[fallthrough]];
            case OpMemberDecorate: decorations.push_back(at); break;
            case OpFunction:
                in_function = true, in_main = a[2] == main;
                if (!in_main) functions.push_back(at);
                break;
            case OpFunctionEnd:
                if (!in_main) functions.push_back(at);
                in_function = in_main = false;
                break;
            default:
                if (!shape_of(code).known()) return why = "the lookup: an instruction the linker does not know", false;
                if (in_function) {
                    // (main() is left out of the link, so it must do nothing but call: glslang puts a global's initializer
                    // there, and a global left so is undefined in the game's module (rt_refl_gem's was: the cut-outs drew white))
                    if (in_main && code != OpLabel && code != OpFunctionCall && code != OpReturn)
                        return why = "the lookup: its main() does more than call (a global's initializer would be lost)", false;
                    if (!in_main) functions.push_back(at);
                } else {
                    if (code == OpTypePointer) pointee[a[1]] = a[3];
                    if (code == OpVariable) var_type[a[2]] = a[1];
                    if (code == OpTypeVoid) t_void = a[1];
                    globals.push_back(at);
                }
            }
            at += count_;
        }
        if (!main || !entry || !in_sample || !in_dir || !in_rough || !in_metal || !out || !t_void) return why = "the lookup: a name is missing", false;
        t_sample = pointee[var_type[in_sample]], t_rough = pointee[var_type[in_rough]];
        if (!t_sample || !t_rough || pointee[var_type[out]] != t_sample) return why = "the lookup: its globals' types", false;
        if (!in_mean || pointee[var_type[in_mean]] != t_sample) in_mean = sheen = 0;   // (no gems: the rest as before)
        if (!in_normal || pointee[var_type[in_normal]] != t_sample) in_mean = sheen = in_normal = 0;
        return why = "", ok = true;
    }
};

/// in: a fragment module. out: the same with lk's function called at its specular environment lookups, its globals in
/// descriptor set `set`, when the module has such a lookup (true); else out is left alone and *why says what was missing
inline bool patch(const std::vector<uint32_t>& in, std::vector<uint32_t>& out, const Lookup& lk, uint32_t set, const char** why = nullptr) {
    using namespace detail;
    const char* dummy;
    const char*& reason = why ? *why : dummy;
    if (!lk.ok) return reason = lk.why, false;
    const size_t n = in.size();
    if (n < 6 || in[0] != kMagic) return reason = "not SPIR-V", false;
    if (in[1] < lk.version) return reason = "an older SPIR-V than the lookup's", false;
    uint32_t bound = in[3];

    struct Chain { uint32_t base, last; size_t indices; };
    struct Match { size_t at; uint32_t rough; };
    std::unordered_map<uint32_t, uint32_t> constants, loads;                 // (32-bit integer constants; loads: id -> pointer)
    std::unordered_map<uint32_t, Chain> chains;
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> muls;         // (products: id -> its two factors)
    std::unordered_map<uint32_t, uint32_t> mul_type;
    std::unordered_set<uint32_t> ints, cube_images, cube_sampled, cube_values, capabilities;
    std::map<std::vector<uint32_t>, uint32_t> types;                          // (a type's opcode and operands -> its id)
    std::vector<Match> matches;
    // (a gem's sphere map, the rupees': a 2D lookup whose red, green and blue are each multiplied by 30, that factor a
    // float constant: c5[106] x 30 x the map in their lit sum (the Eden IR of a5ab9e9efb5f0553). sample -> its 3 bits seen)
    std::unordered_map<uint32_t, size_t> samples_2d;                          // (a 2D lookup's result -> its place)
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> extracts;     // (a component of one: id -> (lookup, index))
    std::unordered_map<uint32_t, uint32_t> thirty_seen;                       // (lookup -> bits of its components times 30)
    std::unordered_set<uint32_t> thirties, images_2d, sampled_2d, values_2d;
    // (the map's coordinate: (fma(0.5 x, cos t, -0.5 y sin t) + 0.5, fma(-0.5 y, cos t, ...) + 0.5), x and y the view-space
    // normal's, t the material's turn: each fma's first operand is a component of the normal, before the turn)
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> pairs, adds;   // (2-component constructs; sums)
    std::unordered_map<uint32_t, uint32_t> fma_first;                         // (an fma -> its first operand)
    std::unordered_set<uint32_t> halves;                                      // (float constants 0.5)
    uint32_t glsl = 0, frag_coord = 0;
    std::unordered_map<uint32_t, uint32_t> builtin_var, module_var_type;   // (a built-in -> the module's variable of it; a variable -> its type)
    size_t entry_at = 0, entry_end = 0, last_capability_end = 0, last_decorate_end = 0, first_function = 0;
    bool fragment = false, early_tests = false, fixed_f0 = false;
    uint32_t glsl_seen = 0;
    std::unordered_set<uint32_t> f0_constants;   // (float constants 0.04: the F0 of a dielectric)
    std::vector<std::vector<uint32_t>> extensions;   // (the module's extensions, by their names' words)
    uint32_t entry_id = 0;

    for (size_t at = 5; at < n;) {
        const uint32_t count = in[at] >> 16, code = in[at] & 0xffff;
        if (!count || at + count > n) return reason = "a broken instruction", false;
        const uint32_t* a = &in[at];
        switch (code) {
        case OpCapability:
            capabilities.insert(a[1]);
            last_capability_end = at + count;
            break;
        case OpExtension:
            extensions.emplace_back(a + 1, a + count);
            break;
        case OpExtInstImport:
            if (count >= 5 && !std::memcmp(&a[2], "GLSL.std.450", 12)) glsl = a[1];
            break;
        case OpEntryPoint:
            if (entry_at) return reason = "more than one entry point", false;
            entry_at = at, entry_end = at + count, entry_id = a[2], fragment = a[1] == kFragment;
            break;
        case OpExecutionMode:
            if (count >= 3 && a[2] == kEarlyFragmentTests) early_tests = true;
            break;
        case OpDecorate:
            if (count == 4 && a[2] == kBuiltIn && a[3] == kFragCoord) frag_coord = a[1];
            if (count == 4 && a[2] == kBuiltIn) builtin_var[a[3]] = a[1];
            last_decorate_end = at + count;
            break;
        case OpMemberDecorate: last_decorate_end = at + count; break;
        case OpVariable:
            if (!first_function) module_var_type[a[2]] = a[1];
            break;
        case OpTypeInt: ints.insert(a[1]); break;
        case OpTypeImage:
            if (count >= 9 && a[3] == kCube) cube_images.insert(a[1]);
            if (count >= 9 && a[3] == kDim2D && a[5] == 0 && a[6] == 0) images_2d.insert(a[1]);   // (not arrayed, not multisampled)
            break;
        case OpTypeSampledImage:
            if (cube_images.count(a[2])) cube_sampled.insert(a[1]);
            if (images_2d.count(a[2])) sampled_2d.insert(a[1]);
            break;
        case OpConstant:
            if (count == 4 && ints.count(a[1])) constants[a[2]] = a[3];
            if (count == 4 && a[3] == 0x3d23d70a) f0_constants.insert(a[2]);
            if (count == 4 && a[3] == 0x41f00000 && !ints.count(a[1])) thirties.insert(a[2]);
            if (count == 4 && a[3] == 0x3f000000 && !ints.count(a[1])) halves.insert(a[2]);
            break;
        case OpFunction:
            if (!first_function) first_function = at;
            break;
        case OpAccessChain:
            if (count >= 5) chains[a[2]] = {a[3], a[count - 1], (size_t)count - 4};
            break;
        case OpLoad:
            loads[a[2]] = a[3];
            if (cube_sampled.count(a[1])) cube_values.insert(a[2]);
            if (sampled_2d.count(a[1])) values_2d.insert(a[2]);
            break;
        case OpImageSampleImplicitLod:   // (a gem's sphere map: a plain lookup, no operands)
            if (count == 5 && values_2d.count(a[3]) && first_function) samples_2d[a[2]] = at;
            break;
        case OpCompositeExtract:
            if (count == 5 && a[4] < 3 && samples_2d.count(a[3])) extracts[a[2]] = {a[3], a[4]};
            break;
        case OpSampledImage:
            if (cube_sampled.count(a[1])) cube_values.insert(a[2]);
            break;
        case OpExtInst:   // (fma(scale, 0.04, bias): the environment BRDF of a program whose F0 is the dielectrics' constant.
            // The light's Schlick term has 0.04 as its LAST operand, fma(x, 0.96, 0.04), and is in every program)
            if (count == 8 && a[4] == 50 && f0_constants.count(a[6])) fixed_f0 = true;
            if (count == 8 && a[3] == glsl && a[4] == 50) fma_first[a[2]] = a[5];
            break;
        case OpCompositeConstruct:
            if (count == 5) pairs[a[2]] = {a[3], a[4]};
            break;
        case OpFAdd:
            if (count == 5) adds[a[2]] = {a[3], a[4]};
            break;
        case OpFMul:
            if (count == 5) muls[a[2]] = {a[3], a[4]}, mul_type[a[2]] = a[1];
            if (count == 5 && (thirties.count(a[3]) || thirties.count(a[4]))) {
                const auto e = extracts.find(thirties.count(a[4]) ? a[3] : a[4]);
                if (e != extracts.end()) thirty_seen[e->second.first] |= 1u << e->second.second;
            }
            break;
        case OpImageSampleExplicitLod: {
            if (count != 7 || a[5] != kLod || !cube_values.count(a[3]) || !first_function) break;
            const auto m = muls.find(a[6]);
            if (m == muls.end()) break;
            // (the level: a product with the light block's word 388, loaded as a float; the other factor is the roughness)
            const auto word_of = [&](uint32_t id) -> uint32_t {
                const auto l = loads.find(id);
                if (l == loads.end()) return ~0u;
                const auto c = chains.find(l->second);
                if (c == chains.end() || c->second.indices != 2) return ~0u;
                const auto k = constants.find(c->second.last);
                return k == constants.end() ? ~0u : k->second;
            };
            if (word_of(m->second.second) == kMip) matches.push_back({at, m->second.first});
            else if (word_of(m->second.first) == kMip) matches.push_back({at, m->second.second});
            break;
        }
        }
        if (!first_function && one_of_a_kind(code)) {   // (keyed by the opcode and every operand but the result)
            std::vector<uint32_t> key{code};
            key.insert(key.end(), a + 2, a + count);
            types.emplace(std::move(key), a[1]);
        }
        at += count;
    }
    if (!fragment || !entry_at) return reason = "not a fragment module", false;
    std::vector<size_t> gems;   // (the sphere maps' lookups, by their place)
    if (lk.sheen)
        for (const auto& [sample, bits] : thirty_seen)
            if (bits == 7) gems.push_back(samples_2d[sample]);
    if (matches.empty() && gems.empty()) return reason = "no specular environment lookup", false;
    if (!first_function || !last_decorate_end || !last_capability_end) return reason = "no function or no decoration", false;

    // ---- the lookup's ids in this module: a type the module has keeps the module's id, everything else gets a new one ----
    std::vector<uint32_t> id(lk.bound, 0);
    std::vector<uint8_t> shared(lk.bound, 0);   // (an id of the module's own: nothing of the lookup's is said about it again)
    const auto id_of = [&](uint32_t h) -> uint32_t {
        if (h >= lk.bound) return 0;
        if (!id[h]) id[h] = bound++;
        return id[h];
    };
    bool bad = false;
    const auto copy = [&](std::vector<uint32_t>& to, size_t at) {   // (an instruction of the lookup's, in the module's ids)
        const uint32_t* a = &lk.w[at];
        const size_t base = to.size();
        to.insert(to.end(), a, a + (a[0] >> 16));
        if (!ids_of(a, [&](uint32_t i) { to[base + i] = id_of(a[i]); })) bad = true;
    };
    std::vector<uint32_t> head, decorations, globals, functions, added;   // (added: the new global variables, for the entry point)
    Out h{head};
    for (const uint32_t c : lk.capabilities)
        if (!capabilities.count(c)) h.op(OpCapability, {c});
    for (const size_t at : lk.extensions) {   // (the lookup's extensions the module has not: SPV_KHR_ray_query, SPV_EXT_opacity_micromap)
        const std::vector<uint32_t> name(&lk.w[at] + 1, &lk.w[at] + (lk.w[at] >> 16));
        bool have = false;
        for (const auto& e : extensions) have |= e == name;
        if (!have) head.insert(head.end(), &lk.w[at], &lk.w[at] + (lk.w[at] >> 16));
    }
    if (lk.glsl) {
        if (glsl) id[lk.glsl] = glsl, shared[lk.glsl] = 1;
        else {   // (a module with no GLSL.std.450 of its own: the import goes in after the extensions)
            const uint32_t words[] = {(uint32_t)6 << 16 | OpExtInstImport, id_of(lk.glsl), 0x4c534c47, 0x6474732e, 0x3035342e, 0};
            head.insert(head.end(), words, words + 6);
        }
    }
    for (const size_t at : lk.globals) {
        const uint32_t* a = &lk.w[at];
        const uint32_t count = a[0] >> 16, code = a[0] & 0xffff;
        if (one_of_a_kind(code)) {
            std::vector<uint32_t> key{code};
            const size_t base = key.size();
            key.insert(key.end(), a + 2, a + count);
            if (!ids_of(a, [&](uint32_t i) {
                    if (i >= 2) key[base + i - 2] = id_of(a[i]);
                }))
                bad = true;
            const auto have = types.find(key);
            if (have != types.end()) {
                id[a[1]] = have->second, shared[a[1]] = 1;
                continue;
            }
            types.emplace(std::move(key), id_of(a[1]));
        } else if (code == OpVariable) {
            if (a[2] == lk.frag_coord && frag_coord) {   // (one gl_FragCoord a module: the module's own)
                id[a[2]] = frag_coord, shared[a[2]] = 1;
                continue;
            }
            // (any other built-in the module has too, of the same type, is the module's own: an entry point may name a built-in
            // once (gl_SubgroupInvocationID, which the game's programs read for their own subgroup work))
            if (const auto b = lk.builtin_of.find(a[2]); b != lk.builtin_of.end()) {
                const auto mine = builtin_var.find(b->second);
                if (mine != builtin_var.end()) {
                    const auto t = module_var_type.find(mine->second);
                    if (t == module_var_type.end() || t->second != id_of(a[1])) return reason = "a built-in of another type than the lookup's", false;
                    id[a[2]] = mine->second, shared[a[2]] = 1;
                    continue;
                }
            }
            added.push_back(id_of(a[2]));
        }
        copy(globals, at);
    }
    for (const size_t at : lk.decorations) {
        const uint32_t* a = &lk.w[at];
        if (a[1] < lk.bound && shared[a[1]]) continue;
        const size_t base = decorations.size();
        copy(decorations, at);
        if ((a[0] & 0xffff) == OpDecorate && (a[0] >> 16) == 4 && a[2] == kDescriptorSet && a[3] == kPlaceholderSet)
            decorations[base + 3] = set;
    }
    for (const size_t at : lk.functions) copy(functions, at);
    const uint32_t metal = bound++;   // (the fifth global's value for this module, a constant)
    Out{globals}.op(OpConstant, {id[lk.t_rough], metal, fixed_f0 ? 0u : 0x3f800000u});
    if (bad) return reason = "the lookup: an instruction the linker does not know", false;
    const uint32_t t_sample = id[lk.t_sample], t_rough = id[lk.t_rough];
    for (const Match& m : matches) {   // (the lookup's result and the roughness are of the types the function's globals have)
        if (in[m.at + 1] != t_sample) return reason = "the lookup's result is not a vec4", false;
        const auto t = mul_type.find(in[m.at + 6]);
        if (t == mul_type.end() || t->second != t_rough) return reason = "the roughness is not a float", false;
    }
    std::unordered_map<size_t, uint32_t> places;
    for (const Match& m : matches) places[m.at] = m.rough;
    std::unordered_set<size_t> gem_places;
    for (const size_t at : gems) {
        if (in[at + 1] != t_sample) return reason = "a sphere map's lookup is not a vec4", false;
        gem_places.insert(at);
    }
    const uint32_t last_level = gems.empty() ? 0 : bound++;   // (a float constant 16: the map's last level, its mean)
    if (last_level) Out{globals}.op(OpConstant, {t_rough, last_level, 0x41800000u});
    // (the normal's two components behind a lookup's coordinate, or 0 0 when its coordinate is not made so)
    const auto normal_of = [&](uint32_t coord, uint32_t& x, uint32_t& y) {
        const auto p = pairs.find(coord);
        if (p == pairs.end()) return false;
        uint32_t got[2];
        const uint32_t parts[2] = {p->second.first, p->second.second};
        for (int i = 0; i < 2; i++) {
            const auto s = adds.find(parts[i]);
            if (s == adds.end()) return false;
            const uint32_t f = halves.count(s->second.second) ? s->second.first : halves.count(s->second.first) ? s->second.second : 0;
            const auto m = fma_first.find(f);
            if (!f || m == fma_first.end()) return false;
            got[i] = m->second;
        }
        x = got[0], y = got[1];
        return true;
    };
    const uint32_t zero = gems.empty() ? 0 : bound++, one = gems.empty() ? 0 : bound++, none = gems.empty() ? 0 : bound++;
    if (zero) {
        Out{globals}.op(OpConstant, {t_rough, zero, 0u});
        Out{globals}.op(OpConstant, {t_rough, one, 0x3f800000u});
        Out{globals}.op(OpConstantNull, {t_sample, none});
    }

    out.clear();
    out.reserve(n + head.size() + decorations.size() + globals.size() + functions.size() + matches.size() * 16 + added.size());
    Out o{out};
    out.insert(out.end(), in.begin(), in.begin() + 5);
    for (size_t at = 5; at < n;) {
        const uint32_t count = in[at] >> 16;
        if (at == first_function) out.insert(out.end(), globals.begin(), globals.end());
        const auto place = places.find(at);
        if (at == entry_at) {   // (SPIR-V 1.4 on: every global the entry point uses is in its interface)
            out.push_back((count + (uint32_t)added.size()) << 16 | OpEntryPoint);
            out.insert(out.end(), in.begin() + at + 1, in.begin() + at + count);
            out.insert(out.end(), added.begin(), added.end());
        } else if (place != places.end()) {
            const uint32_t result = in[at + 2], inner = bound++;
            out.insert(out.end(), in.begin() + at, in.begin() + at + count);
            out[out.size() - count + 2] = inner;   // (the game's own lookup under a new name; its name goes to what comes back)
            o.op(OpStore, {id[lk.in_sample], inner});
            o.op(OpStore, {id[lk.in_dir], in[at + 4]});
            o.op(OpStore, {id[lk.in_rough], place->second});
            o.op(OpStore, {id[lk.in_metal], metal});
            o.op(OpFunctionCall, {id[lk.t_void], bound++, id[lk.entry]});
            o.op(OpLoad, {t_sample, result, id[lk.out]});
        } else if (gem_places.count(at)) {
            const uint32_t result = in[at + 2], inner = bound++, mean = bound++;
            out.insert(out.end(), in.begin() + at, in.begin() + at + count);
            out[out.size() - count + 2] = inner;
            o.op(OpImageSampleExplicitLod, {t_sample, mean, in[at + 3], in[at + 4], kLod, last_level});
            o.op(OpStore, {id[lk.in_mean], mean});
            uint32_t nx = 0, ny = 0;
            if (normal_of(in[at + 4], nx, ny) && mul_type.count(nx) && mul_type[nx] == t_rough && mul_type.count(ny) && mul_type[ny] == t_rough) {
                const uint32_t normal = bound++;
                o.op(OpCompositeConstruct, {t_sample, normal, nx, ny, zero, one});
                o.op(OpStore, {id[lk.in_normal], normal});
            } else {
                o.op(OpStore, {id[lk.in_normal], none});
            }
            o.op(OpStore, {id[lk.in_sample], inner});
            o.op(OpFunctionCall, {id[lk.t_void], bound++, id[lk.sheen]});
            o.op(OpLoad, {t_sample, result, id[lk.out]});
        } else {
            out.insert(out.end(), in.begin() + at, in.begin() + at + count);
        }
        at += count;
        if (at == last_capability_end) out.insert(out.end(), head.begin(), head.end());
        if (at == entry_end && lk.early_tests && !early_tests) o.op(OpExecutionMode, {entry_id, kEarlyFragmentTests});
        if (at == last_decorate_end) out.insert(out.end(), decorations.begin(), decorations.end());
    }
    out.insert(out.end(), functions.begin(), functions.end());
    out[3] = bound;
    return true;
}

}   // namespace rt_refl_spirv
