// The translation's vendor fixes (device_policy.h): out-of-bounds texel fetches answered with zero, NaN tests on bits.
// FetchInBounds, ImageGatherSubpixelOffset (emit_spirv_image.cpp) and IsNan (emit_spirv_floating_point.cpp) are cut into a
// Sirit compute shader fetching from every image type a fetch reads, gathering from 2D, rect, array and cube, and testing
// 16/32/64-bit NaNs; made with the fixes off (NVIDIA's), on, and on with texel buffers too. All pass spirv-val; off it is
// the old shader (OpIsNan alone, no bounds; the fetch path word for word), on every fetch is bounded and no OpIsNan is left.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <vector>
#include <sirit/sirit.h>
#include "check.h"
#include "text_checks.h"
using u32 = std::uint32_t;
using Sirit::Id;
bool nan_bits = false, fetch_bounds = false, fetch_bounds_buffers = false, gather_offset = false;
enum class TextureType { Color1D, ColorArray1D, Color2D, ColorArray2D, Color3D, ColorCube, ColorArrayCube, Buffer, Color2DRect };
namespace IR { struct TextureInstInfo { TextureType type; }; }
struct EmitContext : Sirit::Module {
    using Sirit::Module::Module;
    Id U1{}, u32_zero_value{}, f32_zero_value{};
    std::array<Id, 5> U32{}, F32{};
    Id Const(u32 v) { return Constant(U32[1], v); }
    Id Const(float v) { return Constant(F32[1], v); }
};
#include "cut/vt_is_nan.inc"
#include "cut/vt_fetch_in_bounds.inc"
#include "cut/vt_gather_offset.inc"
struct Case { TextureType type; spv::Dim dim; bool arrayed, ms, lod; u32 dims; };
// (mode '0' the fixes off, '1' on, '2' on with texel buffers checked too)
static std::vector<u32> build(char mode) {
    nan_bits = fetch_bounds = gather_offset = mode != '0';
    fetch_bounds_buffers = mode == '2';   // (robustBufferAccess2 off: texel buffers checked too)
    EmitContext ctx{0x00010600};
    ctx.AddCapability(spv::Capability::Shader);
    ctx.AddCapability(spv::Capability::ImageQuery);
    ctx.AddCapability(spv::Capability::Sampled1D);
    ctx.AddCapability(spv::Capability::SampledBuffer);
    ctx.AddCapability(spv::Capability::Float16);
    ctx.AddCapability(spv::Capability::Float64);
    ctx.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
    ctx.U1 = ctx.TypeBool();
    const Id u32t{ctx.TypeInt(32, false)}, f32t{ctx.TypeFloat(32)}, f16t{ctx.TypeFloat(16)}, f64t{ctx.TypeFloat(64)};
    ctx.U32[1] = u32t, ctx.F32[1] = f32t;
    for (int i = 2; i <= 4; i++) ctx.U32[i] = ctx.TypeVector(u32t, i), ctx.F32[i] = ctx.TypeVector(f32t, i);
    ctx.u32_zero_value = ctx.Const(0u);
    ctx.f32_zero_value = ctx.Const(0.0f);
    // (the inputs, from a storage buffer: words the validator cannot fold)
    const Id words{ctx.TypeRuntimeArray(u32t)};
    ctx.Decorate(words, spv::Decoration::ArrayStride, 4u);
    const Id block_type{ctx.TypeStruct(words)};
    ctx.Decorate(block_type, spv::Decoration::Block);
    ctx.MemberDecorate(block_type, 0, spv::Decoration::Offset, 0u);
    const Id buffer{ctx.AddGlobalVariable(ctx.TypePointer(spv::StorageClass::StorageBuffer, block_type), spv::StorageClass::StorageBuffer)};
    ctx.Decorate(buffer, spv::Decoration::DescriptorSet, 0u);
    ctx.Decorate(buffer, spv::Decoration::Binding, 0u);
    const Id word_ptr{ctx.TypePointer(spv::StorageClass::StorageBuffer, u32t)};
    const std::vector<Case> cases{
        {TextureType::Buffer, spv::Dim::Buffer, false, false, false, 1}, {TextureType::Color1D, spv::Dim::Dim1D, false, false, true, 1},
        {TextureType::ColorArray1D, spv::Dim::Dim1D, true, false, true, 2}, {TextureType::Color2D, spv::Dim::Dim2D, false, false, true, 2},
        {TextureType::Color2DRect, spv::Dim::Dim2D, false, false, true, 2}, {TextureType::ColorArray2D, spv::Dim::Dim2D, true, false, true, 3},
        {TextureType::Color3D, spv::Dim::Dim3D, false, false, true, 3}, {TextureType::Color2D, spv::Dim::Dim2D, false, true, false, 2},
    };
    std::vector<Id> images, interface{buffer};
    for (size_t i = 0; i < cases.size(); i++) {
        const Case& c = cases[i];
        const Id image_type{ctx.TypeImage(f32t, c.dim, 0, c.arrayed, c.ms, 1, spv::ImageFormat::Unknown)};
        const Id var{ctx.AddGlobalVariable(ctx.TypePointer(spv::StorageClass::UniformConstant, image_type), spv::StorageClass::UniformConstant)};
        ctx.Decorate(var, spv::Decoration::DescriptorSet, 0u);
        ctx.Decorate(var, spv::Decoration::Binding, u32(1 + i));
        images.push_back(var);
        interface.push_back(var);
    }
    // (gathers through ImageGatherSubpixelOffset: 2D, 2D rect, 2D array, cube; the profile's gather offset is on with the fixes)
    struct G { TextureType type; spv::Dim dim; bool arrayed; u32 dims; };
    const std::vector<G> gathers{{TextureType::Color2D, spv::Dim::Dim2D, false, 2}, {TextureType::Color2DRect, spv::Dim::Dim2D, false, 2},
                                 {TextureType::ColorArray2D, spv::Dim::Dim2D, true, 3}, {TextureType::ColorCube, spv::Dim::Cube, false, 3}};
    std::vector<Id> gather_vars;
    for (size_t i = 0; i < gathers.size(); i++) {
        const Id image_type{ctx.TypeImage(f32t, gathers[i].dim, 0, gathers[i].arrayed, false, 1, spv::ImageFormat::Unknown)};
        const Id var{ctx.AddGlobalVariable(ctx.TypePointer(spv::StorageClass::UniformConstant, ctx.TypeSampledImage(image_type)),
                                           spv::StorageClass::UniformConstant)};
        ctx.Decorate(var, spv::Decoration::DescriptorSet, 0u);
        ctx.Decorate(var, spv::Decoration::Binding, u32(1 + cases.size() + i));
        gather_vars.push_back(var);
        interface.push_back(var);
    }
    const Id voidt{ctx.TypeVoid()};
    const Id main{ctx.OpFunction(voidt, spv::FunctionControlMask::MaskNone, ctx.TypeFunction(voidt))};
    ctx.AddLabel();
    u32 next = 0;
    const auto input = [&] { return ctx.OpLoad(u32t, ctx.OpAccessChain(word_ptr, buffer, ctx.u32_zero_value, ctx.Const(next++))); };
    const auto output = [&](Id value) { ctx.OpStore(ctx.OpAccessChain(word_ptr, buffer, ctx.u32_zero_value, ctx.Const(next++)), value); };
    for (size_t i = 0; i < cases.size(); i++) {
        const Case& c = cases[i];
        const Id image_type{ctx.TypeImage(f32t, c.dim, 0, c.arrayed, c.ms, 1, spv::ImageFormat::Unknown)};
        const Id image{ctx.OpLoad(image_type, images[i])};
        Id coords{input()};
        if (c.dims > 1) {
            std::vector<Id> parts{coords};
            for (u32 k = 1; k < c.dims; k++) parts.push_back(input());
            coords = ctx.OpCompositeConstruct(ctx.U32[c.dims], parts);
        }
        Id lod{c.lod ? input() : Id{}};
        const Id sample{c.ms ? input() : Id{}};
        Id in_bounds{};
        Id sample_id{sample};
        if (fetch_bounds) in_bounds = FetchInBounds(ctx, IR::TextureInstInfo{c.type}, image, coords, lod, sample_id);
        Id color{};
        if (c.ms) color = ctx.OpImageFetch(ctx.F32[4], image, coords, spv::ImageOperandsMask::Sample, sample_id);
        else if (c.lod) color = ctx.OpImageFetch(ctx.F32[4], image, coords, spv::ImageOperandsMask::Lod, lod);
        else color = ctx.OpImageFetch(ctx.F32[4], image, coords);
        if (Sirit::ValidId(in_bounds)) color = ctx.OpSelect(ctx.F32[4], in_bounds, color, ctx.ConstantNull(ctx.F32[4]));
        output(ctx.OpBitcast(u32t, ctx.OpCompositeExtract(f32t, color, 0u)));
    }
    for (size_t i = 0; i < gathers.size(); i++) {
        const G& g = gathers[i];
        const Id image_type{ctx.TypeImage(f32t, g.dim, 0, g.arrayed, false, 1, spv::ImageFormat::Unknown)};
        const Id sampled{ctx.OpLoad(ctx.TypeSampledImage(image_type), gather_vars[i])};
        std::vector<Id> parts;
        for (u32 k = 0; k < g.dims; k++) parts.push_back(ctx.OpBitcast(f32t, input()));
        Id coords{ctx.OpCompositeConstruct(ctx.F32[g.dims], parts)};
        if (gather_offset) coords = ImageGatherSubpixelOffset(ctx, IR::TextureInstInfo{g.type}, ctx.OpImage(image_type, sampled), coords);
        const Id texels{ctx.OpImageGather(ctx.F32[4], sampled, coords, ctx.u32_zero_value)};
        output(ctx.OpBitcast(u32t, ctx.OpCompositeExtract(f32t, texels, 0u)));
    }
    const Id f32v{ctx.OpBitcast(f32t, input())};
    const Id one{ctx.Const(1u)};
    output(ctx.OpSelect(u32t, IsNan(ctx, ctx.OpFConvert(f16t, f32v), 16), one, ctx.u32_zero_value));
    output(ctx.OpSelect(u32t, IsNan(ctx, f32v, 32), one, ctx.u32_zero_value));
    output(ctx.OpSelect(u32t, IsNan(ctx, ctx.OpFConvert(f64t, f32v), 64), one, ctx.u32_zero_value));
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    ctx.AddEntryPoint(spv::ExecutionModel::GLCompute, main, "main", interface);
    ctx.AddExecutionMode(main, spv::ExecutionMode::LocalSize, 1u, 1u, 1u);
    return ctx.Assemble();
}

static std::vector<u32> opcodes(const std::vector<u32>& w) {
    std::vector<u32> ops;
    for (size_t i = 5; i < w.size() && (w[i] >> 16);) ops.push_back(w[i] & 0xFFFF), i += w[i] >> 16;
    return ops;
}
static long count(const std::vector<u32>& ops, u32 op) { return std::count(ops.begin(), ops.end(), op); }
constexpr u32 OP_IS_NAN = 156, OP_IMAGE_FETCH = 95, OP_QUERY_SIZE_LOD = 103, OP_QUERY_SIZE = 104, OP_QUERY_LEVELS = 106,
              OP_U_GREATER_THAN = 172, OP_QUERY_SAMPLES = 107;

TEST_CASE("the fixes off are the old shader; on, NaN tests on bits and every fetch bounded; all valid") {
    TempDir dir;
    std::vector<u32> ops[3];
    for (char mode : {'0', '1', '2'}) {
        CAPTURE(mode);
        const std::vector<u32> code = build(mode);
        const std::string spv = dir / (std::string("fixes") + mode + ".spv");
        write_file(spv, code.data(), code.size() * 4);
        CHECK(spirv_valid(spv));
        ops[mode - '0'] = opcodes(code);
    }
    const auto &off = ops[0], &on = ops[1], &buffers = ops[2];
    // (robustBufferAccess2 off: the texel buffer's fetch checked too, by its size: one more size query than with it on)
    CHECK_MESSAGE(count(buffers, OP_QUERY_SIZE) == count(on, OP_QUERY_SIZE) + 1, "the texel buffer's fetch is not checked");
    CHECK_MESSAGE(count(off, OP_IS_NAN) == 3, "with the fixes off: OpIsNan alone");
    CHECK(count(off, OP_U_GREATER_THAN) == 0);
    CHECK(count(off, OP_QUERY_LEVELS) == 0);
    CHECK_MESSAGE(count(off, OP_QUERY_SIZE_LOD) == 0, "with the fixes off a fetch is bounded or a gather nudged");
    CHECK_MESSAGE(count(on, OP_IS_NAN) == 0, "with nan_bits a NaN test is still OpIsNan");
    CHECK(count(on, OP_U_GREATER_THAN) >= 3);
    // (6 fetches with a level: each its levels and its size at that level; the multisampled image: its size; the texel
    // buffer none (robustBufferAccess2 answers it); 3 gathers nudged by their size (2D, rect, array), the cube's not)
    CHECK(count(on, OP_QUERY_LEVELS) == 6);
    CHECK(count(on, OP_QUERY_SIZE_LOD) == 6 + 3);
    CHECK(count(on, OP_QUERY_SIZE) == 1);
    CHECK_MESSAGE(count(on, OP_QUERY_SAMPLES) == 1, "the multisampled fetch's sample is not checked");
    CHECK(count(off, OP_QUERY_SAMPLES) == 0);
    CHECK(count(on, OP_IMAGE_FETCH) == 8);
    CHECK(count(off, OP_IMAGE_FETCH) == 8);
}

// (the fetch path with fetch_bounds off: the translator's before the fix, word for word)
TEST_CASE("EmitImageFetch's path with fetch_bounds off is the old one; the NaN tests go through IsNan") {
    const std::string image = read_repo_file("gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv_image.cpp");
    const std::string emit = must_block(image, "Id EmitImageFetch(");
    const std::string guard = must_block(emit, "if (fetch_bounds) {");
    std::string after = emit.substr(emit.find(guard) + guard.size());
    after.erase(0, after.find_first_not_of('\n'));
    CHECK(after.rfind(R"(    const ImageOperands operands(lod, ms);
    const Id color{Emit(&EmitContext::OpImageSparseFetch, &EmitContext::OpImageFetch, ctx, inst,
                        result_type, TextureImage(ctx, info, index), coords,
                        operands.MaskOptional(), operands.Span())};
    return is_integer ? ctx.OpBitcast(ctx.F32[4], color) : color;
})", 0) == 0);
    const std::string fp = read_repo_file("gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv_floating_point.cpp");
    for (const char* bits : {"16", "32", "64"}) {
        CAPTURE(bits);
        CHECK(src_has(must_block(fp, std::string("Id EmitFPIsNan") + bits + "("), std::string("return IsNan(ctx, value, ") + bits + ");"));
    }
    const std::string get_set = read_repo_file("gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv_context_get_set.cpp");
    CHECK_MESSAGE(src_has(must_block(get_set, "void EmitSetFragColor("), "IsNan(ctx, value, 32)"),
                  "the colour outputs' NaN guard does not go through IsNan");
    const std::string convert = read_repo_file("gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv_convert.cpp");
    CHECK_MESSAGE(src_has(must_block(convert, "Id EmitConvertF16F32("), "IsNan(ctx, result, 16)"),
                  "EmitConvertF16F32 does not go through IsNan");
}
