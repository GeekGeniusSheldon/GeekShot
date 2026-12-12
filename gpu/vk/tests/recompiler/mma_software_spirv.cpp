// The software matrix multiplies' forms (mma_software.h) as SPIR-V: the self-test's shader in every form (software_test_shader
// cut from vk_coopmat.cpp) passes spirv-val and has its form's shape (one loop the driver is asked not to unroll, shuffles
// or quad broadcasts for A, the xor shuffle before each f16 conversion, Dot2's pair dot products, B's tile); the emitter's
// function as programs get it (B as tiles, or through shuffles where a program cannot stage it); and the tiles' indices on
// plain numbers. A spirv-val older than OpFDot2MixAcc32VALVE (SPIRV-Tools 2025.4) validates the module with the dot products
// written as FMA pairs, and the check says the dot product was not validated.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>
#include <sirit/sirit.h>
#include "shader_recompiler/backend/spirv/mma_layout.h"
#include "shader_recompiler/backend/spirv/mma_software.h"
#include "check.h"
#include "spirv_words.h"

namespace forms {
#include "cut/mma_test_shaders.inc"
}

namespace Shader::Backend::SPIRV {
using Sirit::Id;
using u32 = std::uint32_t;
using s32 = std::int32_t;
enum class Stage { Compute, Fragment };
struct NotImplementedException : std::runtime_error { using std::runtime_error::runtime_error; };
namespace IR {
struct Program {   // (what DefineSoftwareMatrixFunction reads)
    std::array<u32, 3> workgroup_size{};
    u32 shared_memory_size{};
};
}
struct Profile {
    bool has_broken_spirv_subgroup_shuffle{}, warp_size_potentially_larger_than_guest{};
    u32 max_subgroup_size = 32;
    bool SupportsSubgroupStage(Stage) const { return true; }
};
struct EmitContext : Sirit::Module {
    using Sirit::Module::Module;
    std::array<Id, 5> U32{}, F32{}, F16{};
    Id U1{};
    Id subgroup_local_invocation_id{};
    Id software_matrix_function{};
    bool uses_explicit_workgroup_layout{};
    Stage stage = Stage::Compute;
    Profile profile;
    std::vector<Id> interfaces;
    Id SConst(s32 value) { return Constant(TypeInt(32, true), value); }
};
#include "cut/mma_define_function.inc"

}

using namespace Shader::Backend::SPIRV;

static std::vector<u32> emit_program(u32 form, bool quad, u32 width, u32 own, bool explicit_layout, bool full, u32 limit) {
    mma_software = true;
    mma_software_form = form;
    mma_software_quad = quad;
    mma_software_full_subgroups = full;
    mma_software_staged_b = limit;
    EmitContext ctx{0x00010600};
    ctx.AddCapability(spv::Capability::Shader);
    ctx.AddCapability(spv::Capability::Float16);
    if (form == static_cast<u32>(SoftwareMmaForm::Dot2)) {   // (as SetupCapabilities)
        ctx.AddExtension(kMixedFloatDotProductExtension);
        ctx.AddCapability(kDotProductFloat16AccFloat32VALVE);
    }
    ctx.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
    const Id void_t{ctx.TypeVoid()};
    ctx.U32[1] = ctx.TypeInt(32, false);
    ctx.F32[1] = ctx.TypeFloat(32);
    ctx.F16[1] = ctx.TypeFloat(16);
    for (u32 n = 2; n <= 4; ++n) {
        ctx.U32[n] = ctx.TypeVector(ctx.U32[1], n);
        ctx.F32[n] = ctx.TypeVector(ctx.F32[1], n);
        ctx.F16[n] = ctx.TypeVector(ctx.F16[1], n);
    }
    ctx.U1 = ctx.TypeBool();
    ctx.subgroup_local_invocation_id = ctx.AddGlobalVariable(ctx.TypePointer(spv::StorageClass::Input, ctx.U32[1]),
                                                             spv::StorageClass::Input);
    ctx.Decorate(ctx.subgroup_local_invocation_id, spv::Decoration::BuiltIn, spv::BuiltIn::SubgroupLocalInvocationId);
    ctx.interfaces.push_back(ctx.subgroup_local_invocation_id);
    const Id runtime{ctx.TypeRuntimeArray(ctx.U32[1])};
    ctx.Decorate(runtime, spv::Decoration::ArrayStride, 4U);
    const Id ssbo_block{ctx.TypeStruct(runtime)};
    ctx.Decorate(ssbo_block, spv::Decoration::Block);
    ctx.MemberDecorate(ssbo_block, 0U, spv::Decoration::Offset, 0U);
    const Id ssbo{ctx.AddGlobalVariable(ctx.TypePointer(spv::StorageClass::StorageBuffer, ssbo_block), spv::StorageClass::StorageBuffer)};
    ctx.Decorate(ssbo, spv::Decoration::DescriptorSet, 0U);
    ctx.Decorate(ssbo, spv::Decoration::Binding, 0U);
    ctx.interfaces.push_back(ssbo);
    IR::Program program;
    program.workgroup_size = {width, 1, 1};
    program.shared_memory_size = own;
    Id own_shared{};
    const Id own_word{ctx.TypePointer(spv::StorageClass::Workgroup, ctx.U32[1])};
    ctx.uses_explicit_workgroup_layout = explicit_layout;
    if (own) {   // (as EmitContext::DefineSharedMemory, with an explicit layout and without)
        const Id array{ctx.TypeArray(ctx.U32[1], ctx.Constant(ctx.U32[1], (own + 3) / 4))};
        Id type{array};
        if (explicit_layout) {
            ctx.AddExtension("SPV_KHR_workgroup_memory_explicit_layout");
            ctx.AddCapability(spv::Capability::WorkgroupMemoryExplicitLayoutKHR);
            ctx.Decorate(array, spv::Decoration::ArrayStride, 4U);
            type = ctx.TypeStruct(array);
            ctx.MemberDecorate(type, 0U, spv::Decoration::Offset, 0U);
            ctx.Decorate(type, spv::Decoration::Block);
        }
        own_shared = ctx.AddGlobalVariable(ctx.TypePointer(spv::StorageClass::Workgroup, type), spv::StorageClass::Workgroup);
        if (explicit_layout) ctx.Decorate(own_shared, spv::Decoration::Aliased);
        ctx.interfaces.push_back(own_shared);
    }
    ctx.AddCapability(spv::Capability::GroupNonUniform);   // (as DefineInputs for a program with a warp lane)
    DefineSoftwareMatrixFunction(ctx, program);
    const Id main_fn{ctx.OpFunction(void_t, spv::FunctionControlMask::MaskNone, ctx.TypeFunction(void_t))};
    ctx.AddLabel();
    const Id one{ctx.Constant(ctx.U32[1], 1u)}, zero{ctx.Constant(ctx.U32[1], 0u)};
    const Id d{ctx.OpFunctionCall(ctx.U32[2], ctx.software_matrix_function, ctx.OpCompositeConstruct(ctx.U32[4], one, one, one, one),
                                  ctx.OpCompositeConstruct(ctx.U32[2], one, one), ctx.OpCompositeConstruct(ctx.U32[2], one, one))};
    const Id lane{ctx.OpLoad(ctx.U32[1], ctx.subgroup_local_invocation_id)};
    const Id word_ptr{ctx.TypePointer(spv::StorageClass::StorageBuffer, ctx.U32[1])};
    ctx.OpStore(ctx.OpAccessChain(word_ptr, ssbo, zero, lane), ctx.OpCompositeExtract(ctx.U32[1], d, 0U));
    if (own) {   // (the program's own words are used too)
        const Id at{explicit_layout ? ctx.OpAccessChain(own_word, own_shared, zero, zero) : ctx.OpAccessChain(own_word, own_shared, zero)};
        ctx.OpStore(at, lane);
    }
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    ctx.AddEntryPoint(spv::ExecutionModel::GLCompute, main_fn, "main", ctx.interfaces);
    ctx.AddExecutionMode(main_fn, spv::ExecutionMode::LocalSize, width, 1U, 1U);
    return ctx.Assemble();
}

namespace {
enum : u32 { OP_EXT_INST = 12, OP_EXTENSION = 10, OP_CAPABILITY = 17, OP_TYPE_FLOAT = 22, OP_LOAD = 61, OP_STORE = 62,
             OP_DECORATE = 71, OP_COMPOSITE_EXTRACT = 81, OP_FCONVERT = 115, OP_FADD = 129, OP_FMUL = 133,
             OP_CONTROL_BARRIER = 224, OP_LOOP_MERGE = 246, OP_SHUFFLE = 345, OP_SHUFFLE_XOR = 346, OP_QUAD_BROADCAST = 365,
             OP_FDOT2_MIX = 6916, CAP_DOT2 = 6912, DECORATION_BLOCK = 2, GLSL_FMA = 50 };

// The module with every OpFDot2MixAcc32VALVE (f32 = acc + a.b, a and b two f16) written as f32 conversions of the halves, two
// OpFMul and two OpFAdd into the same result, and the extension and capability dropped: valid for an old spirv-val exactly
// where the dot product's module is but for that instruction
std::vector<u32> dot2_as_fma(const std::vector<u32>& code) {
    std::vector<u32> out(code.begin(), code.begin() + 5);
    u32 bound = code[3], f16 = 0, f32 = 0;
    for (const SpvInst& in : spv_instructions(code))
        if (in.op == OP_TYPE_FLOAT) (in.args[1] == 16 ? f16 : f32) = in.args[0];
    for (const SpvInst& in : spv_instructions(code)) {
        const u32 n = static_cast<u32>(in.args.size() + 1);
        if (in.op == OP_CAPABILITY && in.args[0] == CAP_DOT2) continue;
        if (in.op == OP_EXTENSION && std::string(reinterpret_cast<const char*>(in.args.data())) == "SPV_VALVE_mixed_float_dot_product") continue;
        if (in.op != OP_FDOT2_MIX) {
            out.push_back(n << 16 | in.op);
            out.insert(out.end(), in.args.begin(), in.args.end());
            continue;
        }
        const u32 result_type = in.args[0], result = in.args[1], a = in.args[2], b = in.args[3], acc = in.args[4];
        REQUIRE(result_type == f32);
        const u32 ids = bound;
        bound += 11;
        u32 halves[4];
        const u32 src[4][2] = {{a, 0}, {a, 1}, {b, 0}, {b, 1}};
        for (u32 k = 0; k < 4; k++) {
            out.insert(out.end(), {5u << 16 | OP_COMPOSITE_EXTRACT, f16, ids + k, src[k][0], src[k][1]});
            out.insert(out.end(), {4u << 16 | OP_FCONVERT, f32, ids + 4 + k, ids + k});
            halves[k] = ids + 4 + k;
        }
        out.insert(out.end(), {5u << 16 | OP_FMUL, f32, ids + 8, halves[0], halves[2]});
        out.insert(out.end(), {5u << 16 | OP_FADD, f32, ids + 9, ids + 8, acc});
        out.insert(out.end(), {5u << 16 | OP_FMUL, f32, ids + 10, halves[1], halves[3]});
        out.insert(out.end(), {5u << 16 | OP_FADD, f32, result, ids + 10, ids + 9});
    }
    out[3] = bound;
    return out;
}

// spirv-val on the module; one an old spirv-val stops at the dot product is validated with them as FMA pairs, said aloud.
// Whether the dot products were checked
bool validate(const std::vector<u32>& code, const std::string& path) {
    if (spv_valid_words(code, path)) return true;
    const auto ops = spv_instructions(code);
    REQUIRE_MESSAGE(spv_count(ops, OP_FDOT2_MIX) > 0, "spirv-val refuses the module");
    REQUIRE_MESSAGE(spv_valid_words(dot2_as_fma(code), path + ".fma.spv"), "spirv-val refuses it even with the dot products as FMA pairs");
    // (NOTE, not SKIP: a SKIP: line would make ctest call the whole check skipped and hide any later failure; every
    // other assertion still runs and the exit status reports them)
    std::printf("\nNOTE: this spirv-val does not know OpFDot2MixAcc32VALVE: the module passed with the dot products as FMA "
                "pairs, the dot products themselves NOT validated (SPIRV-Tools 2025.4 or later checks them)\n");
    return false;
}

struct Shape { size_t loads, stores; };
// One form's shape; shuffled: the same form's (loads, stores) through shuffles, which the staged module's are counted against
Shape check_form(const std::vector<u32>& code, const std::string& path, u32 form, bool quad, bool staged, Shape shuffled = {}) {
    validate(code, path);
    const auto ops = spv_instructions(code);
    const size_t loops = spv_count(ops, OP_LOOP_MERGE), shuffles = spv_count(ops, OP_SHUFFLE), quads = spv_count(ops, OP_QUAD_BROADCAST),
                 xors = spv_count(ops, OP_SHUFFLE_XOR), converts = spv_count(ops, OP_FCONVERT), dots = spv_count(ops, OP_FDOT2_MIX),
                 barriers = spv_count(ops, OP_CONTROL_BARRIER), loads = spv_count(ops, OP_LOAD), stores = spv_count(ops, OP_STORE);
    size_t fmas = 0, blocks = 0;
    for (const SpvInst& in : ops) {
        fmas += in.op == OP_EXT_INST && in.args.size() > 3 && in.args[3] == GLSL_FMA;
        blocks += in.op == OP_DECORATE && in.args[1] == DECORATION_BLOCK;
    }
    staged = staged && form != 0;   // (the loop keeps its shuffles)
    CHECK(loops == 1);   // (the steps' loop, or the written-out body's loop that runs once)
    if (form == 0) {     // (the 8 steps' loop on 4 shuffles with integer rounding)
        CHECK(shuffles == 4);
        CHECK(quads == 0);
        CHECK(xors == 0);
        CHECK(converts == 0);
        CHECK(barriers == 0);
    }
    const size_t b_shuffles = staged ? 0 : 16;
    if (form) {   // (B's, and A's 16 one way or the other)
        CHECK(quads == (quad ? 16u : 0u));
        CHECK(shuffles == (quad ? b_shuffles : 16 + b_shuffles));
    }
    if (form == 1) { CHECK(xors == 0); CHECK(converts == 0); }
    if (form == 2 || form == 3) { CHECK(xors == 8); CHECK(converts == 16); }   // (each rounding: the same lane, f32 -> f16 -> f32)
    if (form == 3) { CHECK(dots == 32); CHECK(fmas == 0); }
    if (form == 1 || form == 2) CHECK(fmas == 64);
    if (form != 3) CHECK(dots == 0);
    CHECK(barriers == (staged ? 2u : 0u));
    if (staged) {   // (the lane and the subgroup id, then the tile's 4 loads; the lane's two B words stored)
        CHECK(loads - shuffled.loads == 6);
        CHECK(stores - shuffled.stores == 2);
    }
    CHECK(blocks == 1);
    return {loads, stores};
}
}  // namespace

TEST_CASE("the self-test's shader in every form validates and has its form's shape") {
    TempDir dir;
    using Shader::Backend::SPIRV::SoftwareMmaForm;
    for (const SoftwareMmaForm form : {SoftwareMmaForm::Loop, SoftwareMmaForm::Unrolled, SoftwareMmaForm::UnrolledF16, SoftwareMmaForm::Dot2})
        for (const bool quad : {false, true}) {
            CAPTURE(static_cast<u32>(form)); CAPTURE(quad);
            const Shape shuffled = check_form(forms::software_test_shader(form, quad, false), dir / "form.spv", static_cast<u32>(form), quad, false);
            check_form(forms::software_test_shader(form, quad, true), dir / "forms.spv", static_cast<u32>(form), quad, true, shuffled);
        }
}

TEST_CASE("the emitter's function as programs get it: B as tiles in a plain array, or through shuffles where it cannot stage") {
    TempDir dir;
    // form, quad, workgroup X, own shared bytes, explicit layout, full subgroups, the shared memory limit, B as tiles
    struct Case { const char* name; u32 form; bool quad; u32 width, own; bool explicit_layout, full; u32 limit; bool array; };
    for (const Case& c : {Case{"unrolled, quad, 128 lanes", 1, 1, 128, 0, 0, 1, 65536, true},
                          Case{"f16 conversion, quad, 128 lanes", 2, 1, 128, 0, 0, 1, 65536, true},
                          Case{"Dot2, quad, 128 lanes", 3, 1, 128, 0, 0, 1, 65536, true},
                          Case{"Dot2, shuffles for A, 64 lanes", 3, 0, 64, 0, 0, 1, 65536, true},
                          Case{"Dot2, own shared memory without an explicit layout", 3, 1, 128, 100, 0, 1, 65536, true},
                          Case{"f16 conversion, own shared memory, explicit layout", 2, 1, 128, 100, 1, 1, 65536, false},
                          Case{"Dot2, own shared memory, explicit layout", 3, 1, 128, 100, 1, 1, 65536, false},
                          Case{"Dot2, explicit layout, no own shared memory", 3, 1, 128, 0, 1, 1, 65536, true},
                          Case{"Dot2, no full subgroups", 3, 1, 128, 0, 0, 0, 65536, false},
                          Case{"Dot2, 48 lanes wide", 3, 1, 48, 0, 0, 1, 65536, false},
                          Case{"Dot2, tiles fill the shared memory", 3, 1, 128, 0, 0, 1, 4 * 256, true},
                          Case{"Dot2, own and tiles past the shared memory", 3, 1, 128, 16, 0, 1, 4 * 256, false},
                          Case{"the loop", 0, 0, 128, 0, 0, 1, 65536, false}}) {
        CAPTURE(c.name);
        const auto code = emit_program(c.form, c.quad, c.width, c.own, c.explicit_layout, c.full, c.limit);
        const auto ops = spv_instructions(code);
        const size_t barriers = spv_count(ops, OP_CONTROL_BARRIER), shuffles = spv_count(ops, OP_SHUFFLE);
        size_t blocks = 0;
        for (const SpvInst& in : ops) blocks += in.op == OP_DECORATE && in.args[1] == DECORATION_BLOCK;
        // (Block structs: the storage buffer's, and the program's own workgroup memory's with an explicit layout; never the tiles)
        CHECK(blocks == 1u + (c.own && c.explicit_layout));
        CHECK((barriers == 0 || barriers == 2));
        CHECK((barriers != 0) == c.array);
        if (barriers) CHECK(shuffles == (c.quad ? 0u : 16u));
        validate(code, dir / "emitter.spv");
    }
}

namespace {
struct NumOps {   // (software_tile_*'s arithmetic on plain numbers)
    uint32_t imm(uint32_t v) { return v; }
    uint32_t add(uint32_t a, uint32_t b) { return a + b; }
    uint32_t and_(uint32_t a, uint32_t b) { return a & b; }
    uint32_t shl(uint32_t a, uint32_t b) { return a << b; }
    uint32_t shr(uint32_t a, uint32_t b) { return a >> b; }
};
}  // namespace

TEST_CASE("B through workgroup memory hands each lane the words the shuffles would") {
    constexpr uint32_t subgroups = 4, unset = ~0u;
    uint32_t tiles[subgroups * kSoftwareMmaTileVectors][4];
    for (auto& v : tiles) for (auto& c : v) c = unset;
    NumOps o;
    // (every lane of every subgroup stores its two B words, named (subgroup * 32 + lane) * 2 + w, where the emitter stores them)
    for (uint32_t sg = 0; sg < subgroups; ++sg)
        for (uint32_t lane = 0; lane < 32; ++lane) {
            const uint32_t tile = software_tile_base(o, sg), own = software_tile_own(o, tile, lane), half = software_tile_half(o, lane);
            for (uint32_t w = 0; w < 2; ++w) {
                const uint32_t c = o.add(half, o.imm(w));
                CAPTURE(sg); CAPTURE(lane); CAPTURE(w);
                REQUIRE_MESSAGE((own >= sg * kSoftwareMmaTileVectors && own < (sg + 1) * kSoftwareMmaTileVectors && c <= 3), "outside its tile");
                REQUIRE_MESSAGE(tiles[own][c] == unset, "stored over another word");
                tiles[own][c] = (sg * 32 + lane) * 2 + w;
            }
        }
    // (each lane reads, for each K pair and column, half upper of B from lane 8 (lane % 4) + component + 4 col)
    uint32_t checked = 0;
    for (uint32_t sg = 0; sg < subgroups; ++sg)
        for (uint32_t lane = 0; lane < 32; ++lane) {
            const uint32_t tile = software_tile_base(o, sg), columns = software_tile_columns(o, tile, lane);
            for (uint32_t upper = 0; upper < 2; ++upper)
                for (uint32_t component = 0; component < 4; ++component)
                    for (uint32_t col = 0; col < 2; ++col) {
                        const uint32_t from = component + col * 4, run = software_tile_run(from);
                        const uint32_t at = o.add(columns, o.imm(run)), c = software_tile_component(from, upper);
                        const uint32_t want = (sg * 32 + ((lane & 3) << 3) + from) * 2 + upper;
                        CAPTURE(sg); CAPTURE(lane); CAPTURE(from); CAPTURE(upper);
                        REQUIRE((run <= 3 && at >= sg * kSoftwareMmaTileVectors && at < (sg + 1) * kSoftwareMmaTileVectors && c <= 3));
                        CHECK(tiles[at][c] == want);
                        ++checked;
                    }
        }
    CHECK(checked == subgroups * 32 * 16);
}
