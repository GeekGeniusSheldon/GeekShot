// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <boost/container/static_vector.hpp>

#include "common/settings.h"
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/backend/spirv/emit_spirv_instructions.h"
#include "shader_recompiler/backend/spirv/mma_layout.h"
#include "shader_recompiler/backend/spirv/spirv_emit_context.h"
#include "shader_recompiler/frontend/ir/modifiers.h"

namespace Shader::Backend::SPIRV {

// (longshot) Not a NaN into a float storage image either (RX_VK_NAN_GUARD=0: off). The game's volumetric fog keeps its light in a pair
// of 3D images, each frame's injection reading the last one's: a NaN written once, on the frame a reduction first ran, stayed there
// for good and the fog's apply pass turned the whole scene black, in some runs and not others.
// The test is IsNan's (emit_spirv_floating_point.cpp), for four components: with nan_bits a test of the bits, else OpIsNan.
static Id GuardStoredColor(EmitContext& ctx, Id color) {
    if (!frag_nan_guard) return color;
    const Id bvec{ctx.TypeVector(ctx.U1, 4)};
    Id nan;
    if (nan_bits) {
        const Id mask{ctx.ConstantComposite(ctx.U32[4], ctx.Const(0x7fffffffu), ctx.Const(0x7fffffffu),
                                            ctx.Const(0x7fffffffu), ctx.Const(0x7fffffffu))};
        const Id inf{ctx.ConstantComposite(ctx.U32[4], ctx.Const(0x7f800000u), ctx.Const(0x7f800000u),
                                           ctx.Const(0x7f800000u), ctx.Const(0x7f800000u))};
        nan = ctx.OpUGreaterThan(bvec, ctx.OpBitwiseAnd(ctx.U32[4], ctx.OpBitcast(ctx.U32[4], color), mask), inf);
    } else {
        nan = ctx.OpIsNan(bvec, color);
    }
    return ctx.OpSelect(ctx.F32[4], nan, ctx.ConstantNull(ctx.F32[4]), color);
}

namespace {

enum class NonUniformKind {
    SampledImage,
    StorageImage,
    UniformTexelBuffer,
    StorageTexelBuffer,
};

[[nodiscard]] bool IsNonUniformSupported(const Profile& profile, NonUniformKind kind) noexcept {
    switch (kind) {
    case NonUniformKind::SampledImage:
        return profile.support_sampled_image_array_nonuniform_indexing;
    case NonUniformKind::StorageImage:
        return profile.support_storage_image_array_nonuniform_indexing;
    case NonUniformKind::UniformTexelBuffer:
        return profile.support_uniform_texel_buffer_array_nonuniform_indexing;
    case NonUniformKind::StorageTexelBuffer:
        return profile.support_storage_texel_buffer_array_nonuniform_indexing;
    }
    return false;
}

void DecorateNonUniform(EmitContext& ctx, Id object) {
    if (ctx.non_uniform_ids.contains(object.value)) {
        return;
    }
    ctx.Decorate(object, spv::Decoration::NonUniform);
    ctx.non_uniform_ids.insert(object.value);
}

[[nodiscard]] bool MarkNonUniform(EmitContext& ctx, Id idx, const IR::Value& index,
                                  NonUniformKind kind) {
    if (index.IsImmediate() || !IsNonUniformSupported(ctx.profile, kind)) {
        return false;
    }
    DecorateNonUniform(ctx, idx);
    switch (kind) {
    case NonUniformKind::SampledImage:
        ctx.uses_nonuniform_sampled_image = true;
        break;
    case NonUniformKind::StorageImage:
        ctx.uses_nonuniform_storage_image = true;
        break;
    case NonUniformKind::UniformTexelBuffer:
        ctx.uses_nonuniform_uniform_texel_buffer = true;
        break;
    case NonUniformKind::StorageTexelBuffer:
        ctx.uses_nonuniform_storage_texel_buffer = true;
        break;
    }
    return true;
}

class ImageOperands {
public:
    [[maybe_unused]] static constexpr bool ImageSampleOffsetAllowed = false;
    [[maybe_unused]] static constexpr bool ImageGatherOffsetAllowed = true;
    [[maybe_unused]] static constexpr bool ImageFetchOffsetAllowed = false;
    [[maybe_unused]] static constexpr bool ImageGradientOffsetAllowed = false;

    explicit ImageOperands(EmitContext& ctx, bool has_bias, bool has_lod, bool has_lod_clamp,
                           Id lod, const IR::Value& offset) {
        if (has_bias) {
            const Id bias{has_lod_clamp ? ctx.OpCompositeExtract(ctx.F32[1], lod, 0) : lod};
            Add(spv::ImageOperandsMask::Bias, bias);
        }
        if (has_lod) {
            const Id lod_value{has_lod_clamp ? ctx.OpCompositeExtract(ctx.F32[1], lod, 0) : lod};
            Add(spv::ImageOperandsMask::Lod, lod_value);
        }
        AddOffset(ctx, offset, ImageSampleOffsetAllowed);
        if (has_lod_clamp) {
            const Id lod_clamp{has_bias ? ctx.OpCompositeExtract(ctx.F32[1], lod, 1) : lod};
            Add(spv::ImageOperandsMask::MinLod, lod_clamp);
        }
    }

    explicit ImageOperands(EmitContext& ctx, const IR::Value& offset, const IR::Value& offset2) {
        if (offset2.IsEmpty()) {
            AddOffset(ctx, offset, ImageGatherOffsetAllowed);
            return;
        }
        const std::array values{offset.InstRecursive(), offset2.InstRecursive()};
        if (!values[0]->AreAllArgsImmediates() || !values[1]->AreAllArgsImmediates()) {
            LOG_WARNING(Shader_SPIRV, "Not all arguments in PTP are immediate, ignoring");
            return;
        }
        const IR::Opcode opcode{values[0]->GetOpcode()};
        if (opcode != values[1]->GetOpcode() || opcode != IR::Opcode::CompositeConstructU32x4) {
            throw LogicError("Invalid PTP arguments");
        }
        auto read{[&](unsigned int a, unsigned int b) { return static_cast<s32>(values[a]->Arg(b).U32()); }};

        const Id offsets{ctx.ConstantComposite(
            ctx.TypeArray(ctx.S32[2], ctx.Const(4U)), ctx.SConst(read(0, 0), read(0, 1)),
            ctx.SConst(read(0, 2), read(0, 3)), ctx.SConst(read(1, 0), read(1, 1)),
            ctx.SConst(read(1, 2), read(1, 3)))};
        Add(spv::ImageOperandsMask::ConstOffsets, offsets);
    }

    explicit ImageOperands(Id lod, Id ms) {
        if (Sirit::ValidId(lod)) {
            Add(spv::ImageOperandsMask::Lod, lod);
        }
        if (Sirit::ValidId(ms)) {
            Add(spv::ImageOperandsMask::Sample, ms);
        }
    }

    explicit ImageOperands(EmitContext& ctx, bool has_lod_clamp, Id derivatives,
                           u32 num_derivatives, const IR::Value& offset, Id lod_clamp) {
        if (!Sirit::ValidId(derivatives)) {
            throw LogicError("Derivatives must be present");
        }
        boost::container::static_vector<Id, 3> deriv_x_accum;
        boost::container::static_vector<Id, 3> deriv_y_accum;
        for (u32 i = 0; i < num_derivatives; ++i) {
            deriv_x_accum.push_back(ctx.OpCompositeExtract(ctx.F32[1], derivatives, i * 2));
            deriv_y_accum.push_back(ctx.OpCompositeExtract(ctx.F32[1], derivatives, i * 2 + 1));
        }
        const Id derivatives_X{ctx.OpCompositeConstruct(
            ctx.F32[num_derivatives], std::span{deriv_x_accum.data(), deriv_x_accum.size()})};
        const Id derivatives_Y{ctx.OpCompositeConstruct(
            ctx.F32[num_derivatives], std::span{deriv_y_accum.data(), deriv_y_accum.size()})};
        Add(spv::ImageOperandsMask::Grad, derivatives_X, derivatives_Y);
        AddOffset(ctx, offset, ImageGradientOffsetAllowed);
        if (has_lod_clamp) {
            Add(spv::ImageOperandsMask::MinLod, lod_clamp);
        }
    }

    explicit ImageOperands(EmitContext& ctx, bool has_lod_clamp, Id derivatives_1, Id derivatives_2,
                           const IR::Value& offset, Id lod_clamp) {
        if (!Sirit::ValidId(derivatives_1) || !Sirit::ValidId(derivatives_2)) {
            throw LogicError("Derivatives must be present");
        }
        boost::container::static_vector<Id, 3> deriv_1_accum{
            ctx.OpCompositeExtract(ctx.F32[1], derivatives_1, 0),
            ctx.OpCompositeExtract(ctx.F32[1], derivatives_1, 2),
            ctx.OpCompositeExtract(ctx.F32[1], derivatives_2, 0),
        };
        boost::container::static_vector<Id, 3> deriv_2_accum{
            ctx.OpCompositeExtract(ctx.F32[1], derivatives_1, 1),
            ctx.OpCompositeExtract(ctx.F32[1], derivatives_1, 3),
            ctx.OpCompositeExtract(ctx.F32[1], derivatives_2, 1),
        };
        const Id derivatives_id1{ctx.OpCompositeConstruct(
            ctx.F32[3], std::span{deriv_1_accum.data(), deriv_1_accum.size()})};
        const Id derivatives_id2{ctx.OpCompositeConstruct(
            ctx.F32[3], std::span{deriv_2_accum.data(), deriv_2_accum.size()})};
        Add(spv::ImageOperandsMask::Grad, derivatives_id1, derivatives_id2);
        AddOffset(ctx, offset, ImageGradientOffsetAllowed);
        if (has_lod_clamp) {
            Add(spv::ImageOperandsMask::MinLod, lod_clamp);
        }
    }

    std::span<const Id> Span() const noexcept {
        return std::span{operands.data(), operands.size()};
    }

    std::optional<spv::ImageOperandsMask> MaskOptional() const noexcept {
        return mask != spv::ImageOperandsMask{} ? std::make_optional(mask) : std::nullopt;
    }

    spv::ImageOperandsMask Mask() const noexcept {
        return mask;
    }

private:
    void AddOffset(EmitContext& ctx, const IR::Value& offset, bool runtime_offset_allowed) {
        if (offset.IsEmpty()) {
            return;
        }
        if (offset.IsImmediate()) {
            Add(spv::ImageOperandsMask::ConstOffset, ctx.SConst(static_cast<s32>(offset.U32())));
            return;
        }
        IR::Inst* const inst{offset.InstRecursive()};
        if (inst->AreAllArgsImmediates()) {
            switch (inst->GetOpcode()) {
            case IR::Opcode::CompositeConstructU32x2:
                Add(spv::ImageOperandsMask::ConstOffset,
                    ctx.SConst(static_cast<s32>(inst->Arg(0).U32()),
                               static_cast<s32>(inst->Arg(1).U32())));
                return;
            case IR::Opcode::CompositeConstructU32x3:
                Add(spv::ImageOperandsMask::ConstOffset,
                    ctx.SConst(static_cast<s32>(inst->Arg(0).U32()),
                               static_cast<s32>(inst->Arg(1).U32()),
                               static_cast<s32>(inst->Arg(2).U32())));
                return;
            case IR::Opcode::CompositeConstructU32x4:
                Add(spv::ImageOperandsMask::ConstOffset,
                    ctx.SConst(static_cast<s32>(inst->Arg(0).U32()),
                               static_cast<s32>(inst->Arg(1).U32()),
                               static_cast<s32>(inst->Arg(2).U32()),
                               static_cast<s32>(inst->Arg(3).U32())));
                return;
            default:
                break;
            }
        }
        if (runtime_offset_allowed) {
            Add(spv::ImageOperandsMask::Offset, ctx.Def(offset));
        }
    }

    void Add(spv::ImageOperandsMask new_mask, Id value) {
        mask = static_cast<spv::ImageOperandsMask>(static_cast<unsigned>(mask) |
                                                   static_cast<unsigned>(new_mask));
        operands.push_back(value);
    }

    void Add(spv::ImageOperandsMask new_mask, Id value_1, Id value_2) {
        mask = static_cast<spv::ImageOperandsMask>(static_cast<unsigned>(mask) |
                                                   static_cast<unsigned>(new_mask));
        operands.push_back(value_1);
        operands.push_back(value_2);
    }

    boost::container::static_vector<Id, 4> operands;
    spv::ImageOperandsMask mask{};
};

Id Texture(EmitContext& ctx, IR::TextureInstInfo info, [[maybe_unused]] const IR::Value& index) {
    const TextureDefinition& def{ctx.textures.at(info.descriptor_index)};
    if (def.count > 1) {
        auto const idx = index.IsImmediate() ? ctx.Const(index.U32()) : ctx.Def(index);
        const bool non_uniform{MarkNonUniform(ctx, idx, index, NonUniformKind::SampledImage)};
        const Id pointer{ctx.OpAccessChain(def.pointer_type, def.id, idx)};
        const Id object{ctx.OpLoad(def.sampled_type, pointer)};
        if (non_uniform) {
            DecorateNonUniform(ctx, pointer);
            DecorateNonUniform(ctx, object);
        }
        return object;
    } else {
        return ctx.OpLoad(def.sampled_type, def.id);
    }
}

Id TextureImage(EmitContext& ctx, IR::TextureInstInfo info, const IR::Value& index) {
    if (info.type == TextureType::Buffer) {
        const TextureBufferDefinition& def{ctx.texture_buffers.at(info.descriptor_index)};
        if (def.count > 1) {
            const Id idx{index.IsImmediate() ? ctx.Const(index.U32()) : ctx.Def(index)};
            const bool non_uniform{
                MarkNonUniform(ctx, idx, index, NonUniformKind::UniformTexelBuffer)};
            const Id ptr{ctx.OpAccessChain(def.pointer_type, def.id, idx)};
            const Id object{ctx.OpLoad(ctx.image_buffer_type, ptr)};
            if (non_uniform) {
                DecorateNonUniform(ctx, ptr);
                DecorateNonUniform(ctx, object);
            }
            return object;
        }
        return ctx.OpLoad(def.image_type, def.id);   // (longshot: image_buffer_type, or a codec's image: RuntimeInfo::texel_codecs)
    } else {
        const TextureDefinition& def{ctx.textures.at(info.descriptor_index)};
        if (def.count > 1) {
            auto const idx = index.IsImmediate() ? ctx.Const(index.U32()) : ctx.Def(index);
            const bool non_uniform{MarkNonUniform(ctx, idx, index, NonUniformKind::SampledImage)};
            const Id ptr = ctx.OpAccessChain(def.pointer_type, def.id, idx);
            const Id object = ctx.OpLoad(def.sampled_type, ptr);
            const Id image = ctx.OpImage(def.image_type, object);
            if (non_uniform) {
                DecorateNonUniform(ctx, ptr);
                DecorateNonUniform(ctx, object);
                DecorateNonUniform(ctx, image);
            }
            return image;
        }
        return ctx.OpImage(def.image_type, ctx.OpLoad(def.sampled_type, def.id));
    }
}

std::pair<Id, bool> Image(EmitContext& ctx, const IR::Value& index, IR::TextureInstInfo info) {
    if (info.type == TextureType::Buffer) {
        const ImageBufferDefinition def{ctx.image_buffers.at(info.descriptor_index)};
        if (def.count > 1) {
            const Id idx{index.IsImmediate() ? ctx.Const(index.U32()) : ctx.Def(index)};
            const bool non_uniform{
                MarkNonUniform(ctx, idx, index, NonUniformKind::StorageTexelBuffer)};
            const Id ptr{ctx.OpAccessChain(def.pointer_type, def.id, idx)};
            const Id image{ctx.OpLoad(def.image_type, ptr)};
            if (non_uniform) {
                DecorateNonUniform(ctx, ptr);
                DecorateNonUniform(ctx, image);
            }
            return {image, def.is_integer};
        }
        return {ctx.OpLoad(def.image_type, def.id), def.is_integer};
    } else {
        const ImageDefinition def{ctx.images.at(info.descriptor_index)};
        if (def.count > 1) {
            const Id idx{index.IsImmediate() ? ctx.Const(index.U32()) : ctx.Def(index)};
            const bool non_uniform{MarkNonUniform(ctx, idx, index, NonUniformKind::StorageImage)};
            const Id ptr{ctx.OpAccessChain(def.pointer_type, def.id, idx)};
            const Id image{ctx.OpLoad(def.image_type, ptr)};
            if (non_uniform) {
                DecorateNonUniform(ctx, ptr);
                DecorateNonUniform(ctx, image);
            }
            return {image, def.is_integer};
        }
        return {ctx.OpLoad(def.image_type, def.id), def.is_integer};
    }
}

bool IsTextureMsaa(EmitContext& ctx, const IR::TextureInstInfo& info) {
    if (info.type == TextureType::Buffer) {
        return false;
    }
    return ctx.textures.at(info.descriptor_index).is_multisample;
}

bool IsTextureInteger(EmitContext& ctx, const IR::TextureInstInfo& info) {
    if (info.type == TextureType::Buffer) {
        return false;
    }
    return ctx.textures.at(info.descriptor_index).is_integer;
}

Id Decorate(EmitContext& ctx, IR::Inst* inst, Id sample) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    if (info.relaxed_precision != 0) {
        ctx.Decorate(sample, spv::Decoration::RelaxedPrecision);
    }
    return sample;
}

template <typename MethodPtrType, typename... Args>
Id Emit(MethodPtrType sparse_ptr, MethodPtrType non_sparse_ptr, EmitContext& ctx, IR::Inst* inst,
        Id result_type, Args&&... args) {
    IR::Inst* const sparse{inst->GetAssociatedPseudoOperation(IR::Opcode::GetSparseFromOp)};
    if (!sparse) {
        return Decorate(ctx, inst, (ctx.*non_sparse_ptr)(result_type, std::forward<Args>(args)...));
    }
    const Id struct_type{ctx.TypeStruct(ctx.U32[1], result_type)};
    const Id sample{(ctx.*sparse_ptr)(struct_type, std::forward<Args>(args)...)};
    const Id resident_code{ctx.OpCompositeExtract(ctx.U32[1], sample, 0U)};
    sparse->SetDefinition(ctx.OpImageSparseTexelsResident(ctx.U1, resident_code));
    sparse->Invalidate();
    Decorate(ctx, inst, sample);
    return ctx.OpCompositeExtract(result_type, sample, 1U);
}

bool IsDynamicPtp(IR::Inst* inst, const IR::Value& offset, const IR::Value& offset2) {
    if (offset2.IsEmpty() || offset.IsEmpty() ||
        inst->GetAssociatedPseudoOperation(IR::Opcode::GetSparseFromOp)) {
        return false;
    }
    const auto constant{[](const IR::Value& value) {
        return value.IsImmediate() || value.InstRecursive()->AreAllArgsImmediates();
    }};
    return !constant(offset) || !constant(offset2);
}

// Per-tap offsets the IR could not fold to constants (ConstOffsets must be constant): one gather
// per tap with a runtime Offset, keeping the i0,j0 texel (w) of each footprint, which is the
// texel a per-tap gather returns for that tap.
template <typename GatherFn>
Id GatherDynamicPtp(EmitContext& ctx, bool is_integer, Id result_type, const IR::Value& offset,
                    const IR::Value& offset2, GatherFn&& gather) {
    const std::array packed{ctx.Def(offset), ctx.Def(offset2)};
    const Id component_type{is_integer ? ctx.U32[1] : ctx.F32[1]};
    std::array<Id, 4> texels;
    for (u32 tap = 0; tap < 4; ++tap) {
        const Id vector{packed[tap / 2]};
        const u32 first{(tap % 2) * 2};
        const Id x{ctx.OpBitcast(ctx.S32[1], ctx.OpCompositeExtract(ctx.U32[1], vector, first))};
        const Id y{ctx.OpBitcast(ctx.S32[1], ctx.OpCompositeExtract(ctx.U32[1], vector, first + 1))};
        const Id tap_offset{ctx.OpCompositeConstruct(ctx.S32[2], x, y)};
        texels[tap] = ctx.OpCompositeExtract(component_type, gather(tap_offset), 3U);
    }
    return ctx.OpCompositeConstruct(result_type, std::span<const Id>{texels.data(), texels.size()});
}

Id IsScaled(EmitContext& ctx, const IR::Value& index, Id member_index, u32 base_index) {
    const Id push_constant_u32{ctx.TypePointer(spv::StorageClass::PushConstant, ctx.U32[1])};
    Id bit{};
    if (index.IsImmediate()) {
        // Use BitwiseAnd instead of BitfieldExtract for better codegen on Nvidia OpenGL.
        // LOP32I.NZ is used to set the predicate rather than BFE+ISETP.
        const u32 index_value{index.U32() + base_index};
        const Id word_index{ctx.Const(index_value / 32)};
        const Id bit_index_mask{ctx.Const(1u << (index_value % 32))};
        const Id pointer{ctx.OpAccessChain(push_constant_u32, ctx.rescaling_push_constants,
                                           member_index, word_index)};
        const Id word{ctx.OpLoad(ctx.U32[1], pointer)};
        bit = ctx.OpBitwiseAnd(ctx.U32[1], word, bit_index_mask);
    } else {
        Id index_value{ctx.Def(index)};
        if (base_index != 0) {
            index_value = ctx.OpIAdd(ctx.U32[1], index_value, ctx.Const(base_index));
        }
        const Id word_index{ctx.OpShiftRightLogical(ctx.U32[1], index_value, ctx.Const(5u))};
        const Id bit_index{ctx.OpBitwiseAnd(ctx.U32[1], index_value, ctx.Const(31u))};
        const Id pointer{ctx.OpAccessChain(push_constant_u32, ctx.rescaling_push_constants,
                                           member_index, word_index)};
        const Id word{ctx.OpLoad(ctx.U32[1], pointer)};
        const Id bit_index_mask{ctx.OpShiftLeftLogical(ctx.U32[1], ctx.Const(1u), bit_index)};
        bit = ctx.OpBitwiseAnd(ctx.U32[1], word, bit_index_mask);
    }
    return ctx.OpINotEqual(ctx.U1, bit, ctx.u32_zero_value);
}

Id BitTest(EmitContext& ctx, Id mask, Id bit) {
    const Id shifted{ctx.OpShiftRightLogical(ctx.U32[1], mask, bit)};
    const Id bit_value{ctx.OpBitwiseAnd(ctx.U32[1], shifted, ctx.Const(1u))};
    return ctx.OpINotEqual(ctx.U1, bit_value, ctx.u32_zero_value);
}

Id ImageGatherSubpixelOffset(EmitContext& ctx, const IR::TextureInstInfo& info, Id texture,
                             Id coords) {
    // Apply a subpixel offset of 1/512 the texel size of the texture to ensure same rounding on
    // AMD hardware as on Maxwell or other Nvidia architectures.
    const auto calculate_coords{[&](size_t dim) {
        const Id nudge{ctx.Const(0x1p-9f)};
        const Id image_size{ctx.OpImageQuerySizeLod(ctx.U32[dim], texture, ctx.u32_zero_value)};
        Id offset{dim == 2 ? ctx.ConstantComposite(ctx.F32[dim], nudge, nudge)
                           : ctx.ConstantComposite(ctx.F32[dim], nudge, nudge, ctx.f32_zero_value)};
        offset = ctx.OpFDiv(ctx.F32[dim], offset, ctx.OpConvertUToF(ctx.F32[dim], image_size));
        return ctx.OpFAdd(ctx.F32[dim], coords, offset);
    }};
    switch (info.type) {
    case TextureType::Color2D:
    case TextureType::Color2DRect:
        return calculate_coords(2);
    case TextureType::ColorArray2D:
        return calculate_coords(3);
    default:
        // (longshot) a cube's coordinates are a direction: no texel to nudge by, and its size query has two components, not
        // three (the cube case here made invalid SPIR-V: OpImageQuerySizeLod's result of three components on a cube)
        return coords;
    }
}

void AddOffsetToCoordinates(EmitContext& ctx, const IR::TextureInstInfo& info, Id& coords,
                            Id offset) {
    if (!Sirit::ValidId(offset)) {
        return;
    }

    Id result_type{};
    switch (info.type) {
    case TextureType::Buffer:
    case TextureType::Color1D: {
        result_type = ctx.U32[1];
        break;
    }
    case TextureType::ColorArray1D:
        offset = ctx.OpCompositeConstruct(ctx.U32[2], offset, ctx.u32_zero_value);
        [[fallthrough]];
    case TextureType::Color2D:
    case TextureType::Color2DRect: {
        result_type = ctx.U32[2];
        break;
    }
    case TextureType::ColorArray2D:
        offset = ctx.OpCompositeConstruct(ctx.U32[3], ctx.OpCompositeExtract(ctx.U32[1], offset, 0),
                                          ctx.OpCompositeExtract(ctx.U32[1], offset, 1),
                                          ctx.u32_zero_value);
        [[fallthrough]];
    case TextureType::Color3D: {
        result_type = ctx.U32[3];
        break;
    }
    case TextureType::ColorCube:
    case TextureType::ColorArrayCube:
        return;
    }
    coords = ctx.OpIAdd(result_type, coords, offset);
}
// (longshot, mma_layout.h fetch_bounds) Whether a texel fetch of image at coords (with its level, or its sample, when it has one)
// is inside the image, as U1; coords, lod and sample are made ones that are (a coordinate out of range 0, a level or sample past
// the last 0), so that the fetch itself never leaves the image, and the caller answers zero for it. NVIDIA's GPUs answer an
// out-of-bounds fetch with zero (measured on an RTX 3090 with robustness off: every texture type, past each edge, past the last
// level and the last sample; the alpha of a format without one is 1 there, as in range, and 0 here: the translation does not
// know the format). Vulkan leaves such a fetch undefined without robustImageAccess, and on AMD the ground fog's depth reads at
// points projected off screen took the other branch: a pale box at the screen's edges (found by Ocarina of Lain's author on
// an RX 9070). Id{}: a type left as it was: a texel buffer while robustBufferAccess2 is on (on by default: the Robust buffers
// row), which answers its out-of-bounds reads with zero already (fetch_bounds_buffers), and the cube types, which no fetch reads
Id FetchInBounds(EmitContext& ctx, const IR::TextureInstInfo& info, Id image, Id& coords, Id& lod, Id& sample) {
    u32 dims{};
    switch (info.type) {
    case TextureType::Buffer:
        if (!fetch_bounds_buffers) {
            return Id{};
        }
        dims = 1;
        break;
    case TextureType::Color1D:
        dims = 1;
        break;
    case TextureType::ColorArray1D:
    case TextureType::Color2D:
    case TextureType::Color2DRect:
        dims = 2;
        break;
    case TextureType::ColorArray2D:
    case TextureType::Color3D:
        dims = 3;
        break;
    default:
        return Id{};
    }
    const Id size_type{ctx.U32[dims]};
    Id level_ok{};
    Id size{};
    if (Sirit::ValidId(lod)) {
        const Id levels{ctx.OpImageQueryLevels(ctx.U32[1], image)};
        level_ok = ctx.OpULessThan(ctx.U1, lod, levels);
        lod = ctx.OpSelect(ctx.U32[1], level_ok, lod, ctx.u32_zero_value);
        size = ctx.OpImageQuerySizeLod(size_type, image, lod);
    } else {
        size = ctx.OpImageQuerySize(size_type, image);   // (a texel buffer, or a multisampled image)
    }
    // (unsigned: a negative coordinate is past the end too)
    const Id inside{ctx.OpULessThan(dims == 1 ? ctx.U1 : ctx.TypeVector(ctx.U1, dims), coords, size)};
    coords = ctx.OpSelect(size_type, inside, coords, ctx.ConstantNull(size_type));
    Id in_bounds{dims == 1 ? inside : ctx.OpAll(ctx.U1, inside)};
    if (Sirit::ValidId(level_ok)) {
        in_bounds = ctx.OpLogicalAnd(ctx.U1, in_bounds, level_ok);
    }
    if (Sirit::ValidId(sample)) {
        const Id sample_ok{ctx.OpULessThan(ctx.U1, sample, ctx.OpImageQuerySamples(ctx.U32[1], image))};
        sample = ctx.OpSelect(ctx.U32[1], sample_ok, sample, ctx.u32_zero_value);
        in_bounds = ctx.OpLogicalAnd(ctx.U1, in_bounds, sample_ok);
    }
    return in_bounds;
}

// (longshot) A texel or image buffer bound as pieces (RuntimeInfo::segmented): a fetch or read through a helper that finds the
// texel's piece by the pieces' sizes. call(type, sparse) makes that call, its helper returning type: the residency pair when the
// instruction has a residency result, which is then taken apart here as Emit does
template <typename Call>
Id SegmentedRead(EmitContext& ctx, IR::Inst* inst, Id result_type, Call&& call) {
    IR::Inst* const sparse{inst->GetAssociatedPseudoOperation(IR::Opcode::GetSparseFromOp)};
    if (!sparse) {
        return Decorate(ctx, inst, call(result_type, false));
    }
    const Id struct_type{ctx.TypeStruct(ctx.U32[1], result_type)};
    const Id sample{call(struct_type, true)};
    const Id resident_code{ctx.OpCompositeExtract(ctx.U32[1], sample, 0U)};
    sparse->SetDefinition(ctx.OpImageSparseTexelsResident(ctx.U1, resident_code));
    sparse->Invalidate();
    Decorate(ctx, inst, sample);
    return ctx.OpCompositeExtract(result_type, sample, 1U);
}

// (longshot) EmitImageFetch's fetch from a texel buffer bound as pieces: in the piece holding the texel, the fetch the buffer
// bound whole has, its bounds (FetchInBounds) the piece's: past the last piece, the buffer's end
Id SegmentedBufferFetch(EmitContext& ctx, IR::Inst* inst, const IR::TextureInstInfo& info, Id result_type, Id coords) {
    return SegmentedRead(ctx, inst, result_type, [&](Id type, bool sparse) {
        return ctx.SegmentedTextureBufferCall(
            info.descriptor_index, sparse ? "fetch_sparse" : "fetch", type, coords, {},
            [info, result_type, type, sparse](EmitContext& c, const EmitContext::SegPiece& piece, std::span<const Id>) {
                Id coord{piece.index};
                Id lod{};
                Id sample{};
                const Id in_bounds{fetch_bounds ? FetchInBounds(c, info, piece.image, coord, lod, sample) : Id{}};
                if (!sparse) {
                    const Id color{c.OpImageFetch(result_type, piece.image, coord)};
                    return Sirit::ValidId(in_bounds) ? c.OpSelect(result_type, in_bounds, color, c.ConstantNull(result_type))
                                                     : color;
                }
                const Id fetched{c.OpImageSparseFetch(type, piece.image, coord, std::nullopt, {})};
                if (!Sirit::ValidId(in_bounds)) {
                    return fetched;
                }
                const Id color{c.OpSelect(result_type, in_bounds, c.OpCompositeExtract(result_type, fetched, 1U),
                                          c.ConstantNull(result_type))};
                return c.OpCompositeConstruct(type, c.OpCompositeExtract(c.U32[1], fetched, 0U), color);
            });
    });
}

// (longshot, NullShader) Profile::emulate_null_descriptors: the presence bit of the element an instruction names (storage: an image
// buffer or storage image, else a texture buffer or texture), U1 set where a real resource is bound; Id{} without the profile bit
Id Present(EmitContext& ctx, const IR::TextureInstInfo& info, const IR::Value& index, bool storage) {
    if (!ctx.profile.emulate_null_descriptors) {
        return Id{};
    }
    using Kind = EmitContext::PresenceKind;
    const bool buffer{info.type == TextureType::Buffer};
    return ctx.PresenceBit(storage ? (buffer ? Kind::ImageBuffer : Kind::Image) : (buffer ? Kind::TextureBuffer : Kind::Texture),
                           info.descriptor_index, index);
}

// (longshot, NullShader) The coordinates' type of a texel buffer's or storage image's access (the IR's unsigned vectors)
Id CoordType(EmitContext& ctx, TextureType type) {
    switch (type) {
    case TextureType::Buffer:
    case TextureType::Color1D:
        return ctx.U32[1];
    case TextureType::ColorArray1D:
    case TextureType::Color2D:
    case TextureType::Color2DRect:
        return ctx.U32[2];
    default:
        return ctx.U32[3];
    }
}

// (longshot, TexOrder) Profile::materialize_image_reads (MoltenVK, KosmicKrisp): a storage image's or image buffer's read result, or a
// read helper's call result, stored to a variable of its own at the read and loaded back. SPIRV-Cross prints an OpImageRead's result,
// and a pure helper call's, where the value is first used, and nothing orders it against the same invocation's later writes and atomics
// on that image, so in MSL the read ran after them (reports/2026-11-14-tex-order.md, TO-01); a store is printed where it stands. The
// variable is Private: a Function variable must lead the function's first block, and the read is mid-body. Off: the value as it is, no
// new ID
Id InPlace(EmitContext& ctx, Id type, Id value) {
    if (!ctx.profile.materialize_image_reads) {
        return value;
    }
    const Id variable{ctx.AddGlobalVariable(ctx.TypePointer(spv::StorageClass::Private, type), spv::StorageClass::Private)};
    if (ctx.profile.supported_spirv >= 0x00010400) {
        ctx.interfaces.push_back(variable);   // (SPIR-V 1.4: every global the entry point uses is in its interface)
    }
    ctx.OpStore(variable, value);
    return ctx.OpLoad(type, variable);
}

// (longshot, NullShader) A guarded write or atomic of an image buffer or storage image bound whole (EmitContext::GuardedImageCall),
// its descriptor's element passed as Image takes it for a count of more than one
Id GuardedImage(EmitContext& ctx, const IR::TextureInstInfo& info, const IR::Value& index, std::string_view op, Id result_type,
                Id coords, Id present, std::initializer_list<EmitContext::SegArg> args, EmitContext::SegAccess access) {
    const bool buffer{info.type == TextureType::Buffer};
    const u32 count{buffer ? ctx.image_buffers.at(info.descriptor_index).count : ctx.images.at(info.descriptor_index).count};
    Id element{};
    bool non_uniform{};
    if (count > 1) {
        element = index.IsImmediate() ? ctx.Const(index.U32()) : ctx.Def(index);
        non_uniform = MarkNonUniform(ctx, element, index, buffer ? NonUniformKind::StorageTexelBuffer : NonUniformKind::StorageImage);
    }
    return ctx.GuardedImageCall(buffer, info.descriptor_index, op, result_type, coords, CoordType(ctx, info.type), element,
                                non_uniform, present, args, std::move(access));
}

// (longshot) A texel of texture buffer index (texbuf) or image buffer index with a carrier codec (RuntimeInfo::texel_codecs): its k
// elements fetched or read from the carrier and decoded (EmitContext::texel_decode), as U32x4 bits; past the last whole texel
// (0, 0, 0, 0), the elements read at texel 0 instead. Bound as pieces, each element through the helper of the piece holding it.
// Straight on: no block of the caller's is split. A residency result reads resident. (NullShader) present: the descriptor's presence
// bit, clear as past the last texel (Id{}: none)
Id CodecRead(EmitContext& ctx, IR::Inst* inst, bool texbuf, u32 index, Id coords, Id present = {}) {
    const TexelCodec codec{texbuf ? ctx.texture_buffers.at(index).codec : ctx.image_buffers.at(index).codec};
    const u32 k{TexelCarrierElements(codec)};
    const bool segmented{texbuf ? ctx.IsSegmentedTextureBuffer(index) : ctx.IsSegmentedImageBuffer(index)};
    Id image{};
    Id size{};
    if (segmented) {
        size = texbuf ? ctx.SegmentedTextureBufferSize(index) : ctx.SegmentedImageBufferSize(index);
    } else {
        image = texbuf ? ctx.OpLoad(ctx.texture_buffers[index].image_type, ctx.texture_buffers[index].id)
                       : ctx.OpLoad(ctx.image_buffers[index].image_type, ctx.image_buffers[index].id);
        size = ctx.OpImageQuerySize(ctx.U32[1], image);
    }
    const Id texels{k == 1 ? size : ctx.OpUDiv(ctx.U32[1], size, ctx.Const(k))};
    Id inside{ctx.OpULessThan(ctx.U1, coords, texels)};
    if (Sirit::ValidId(present)) {
        inside = ctx.OpLogicalAnd(ctx.U1, present, inside);
    }
    const Id texel{ctx.OpSelect(ctx.U32[1], inside, coords, ctx.u32_zero_value)};
    const Id first{k == 1 ? texel : ctx.OpIMul(ctx.U32[1], texel, ctx.Const(k))};
    std::array<Id, 3> elements{};
    for (u32 j = 0; j < k; ++j) {
        const Id at{j == 0 ? first : ctx.OpIAdd(ctx.U32[1], first, ctx.Const(j))};
        Id element{};
        if (segmented && texbuf) {
            element = ctx.SegmentedTextureBufferCall(
                index, "element", ctx.U32[4], at, {},
                [](EmitContext& c, const EmitContext::SegPiece& piece, std::span<const Id>) {
                    return c.OpImageFetch(c.U32[4], piece.image, piece.index);
                });
        } else if (segmented) {
            element = InPlace(ctx, ctx.U32[4], ctx.SegmentedImageBufferCall(
                                                   index, "read", ctx.U32[4], at, {},
                                                   [](EmitContext& c, const EmitContext::SegPiece& piece, std::span<const Id>) {
                                                       return c.OpImageRead(c.U32[4], piece.image, piece.index);
                                                   }));
        } else {
            element = texbuf ? ctx.OpImageFetch(ctx.U32[4], image, at) : InPlace(ctx, ctx.U32[4], ctx.OpImageRead(ctx.U32[4], image, at));
        }
        elements[j] = ctx.OpCompositeExtract(ctx.U32[1], element, 0U);
    }
    const Id bits{ctx.OpFunctionCall(ctx.U32[4], ctx.texel_decode[static_cast<size_t>(codec)],
                                     std::span<const Id>(elements.data(), k))};
    if (IR::Inst* const sparse{inst->GetAssociatedPseudoOperation(IR::Opcode::GetSparseFromOp)}) {
        sparse->SetDefinition(ctx.true_value);
        sparse->Invalidate();
    }
    return Decorate(ctx, inst, ctx.OpSelect(ctx.U32[4], inside, bits, ctx.ConstantNull(ctx.U32[4])));
}
} // Anonymous namespace

// (longshot, TexOrder) Profile::materialize_image_reads (MoltenVK, KosmicKrisp): an image memory barrier right before each storage
// image or image buffer write and atomic, or the call of the helper doing it. Metal orders a thread's own accesses to a read_write
// texture only through a fence, and SPIRV-Cross prints one only before reads: a texture_buffer read stored before a native atomic on
// the texel still returned the atomic's result (TO-02 on the GPU). Printed as atomic_thread_fence(mem_flags::mem_texture,
// memory_order_seq_cst, thread_scope_device) (MSL 3.2 and up, no execution scope): texture memory only; device scope, the scope TO-02
// proved. Plain reads cost nothing. Off: nothing, no new ID
void OrderImageWrite(EmitContext& ctx) {
    if (!ctx.profile.materialize_image_reads) {
        return;
    }
    ctx.OpMemoryBarrier(ctx.Const(static_cast<u32>(spv::Scope::Device)),
                        ctx.Const(static_cast<u32>(spv::MemorySemanticsMask::AcquireRelease | spv::MemorySemanticsMask::ImageMemory)));
}

Id EmitBindlessImageSampleImplicitLod(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBindlessImageSampleExplicitLod(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBindlessImageSampleDrefImplicitLod(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBindlessImageSampleDrefExplicitLod(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBindlessImageGather(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBindlessImageGatherDref(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBindlessImageFetch(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBindlessImageQueryDimensions(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBindlessImageQueryLod(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBindlessImageGradient(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBindlessImageRead(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBindlessImageWrite(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBoundImageSampleImplicitLod(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBoundImageSampleExplicitLod(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBoundImageSampleDrefImplicitLod(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBoundImageSampleDrefExplicitLod(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBoundImageGather(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBoundImageGatherDref(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBoundImageFetch(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBoundImageQueryDimensions(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBoundImageQueryLod(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBoundImageGradient(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBoundImageRead(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitBoundImageWrite(EmitContext&) {
    throw LogicError("Unreachable instruction");
}

Id EmitImageSampleImplicitLod(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                              Id bias_lc, const IR::Value& offset) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    const bool is_integer{IsTextureInteger(ctx, info)};
    const Id result_type{is_integer ? ctx.U32[4] : ctx.F32[4]};
    Id color;
    if (ctx.stage == Stage::Fragment) {
        const ImageOperands operands(ctx, info.has_bias != 0, false, info.has_lod_clamp != 0,
                                     bias_lc, offset);
        color = Emit(&EmitContext::OpImageSparseSampleImplicitLod,
                    &EmitContext::OpImageSampleImplicitLod, ctx, inst, result_type,
                    Texture(ctx, info, index), coords, operands.MaskOptional(), operands.Span());
    } else {
        // We can't use implicit lods on non-fragment stages on SPIR-V. Maxwell hardware behaves as
        // if the lod was explicitly zero.  This may change on Turing with implicit compute
        // derivatives
        const Id lod{ctx.Const(0.0f)};
        const ImageOperands operands(ctx, false, true, info.has_lod_clamp != 0, lod, offset);
        color = Emit(&EmitContext::OpImageSparseSampleExplicitLod,
                    &EmitContext::OpImageSampleExplicitLod, ctx, inst, result_type,
                    Texture(ctx, info, index), coords, operands.Mask(), operands.Span());
    }
    return is_integer ? ctx.OpBitcast(ctx.F32[4], color) : color;
}

Id EmitImageSampleExplicitLod(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                              Id lod, const IR::Value& offset) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    const bool is_integer{IsTextureInteger(ctx, info)};
    const Id result_type{is_integer ? ctx.U32[4] : ctx.F32[4]};
    const ImageOperands operands(ctx, false, true, false, lod, offset);

    Id result = Emit(&EmitContext::OpImageSparseSampleExplicitLod,
                     &EmitContext::OpImageSampleExplicitLod, ctx, inst, result_type,
                     Texture(ctx, info, index), coords, operands.Mask(), operands.Span());
#ifdef __ANDROID__
    if (!is_integer && Settings::values.fix_bloom_effects.GetValue()) {
        result = ctx.OpVectorTimesScalar(ctx.F32[4], result, ctx.Const(0.98f));
    }
#endif
    return is_integer ? ctx.OpBitcast(ctx.F32[4], result) : result;
}

Id EmitImageSampleDrefImplicitLod(EmitContext& ctx, IR::Inst* inst, const IR::Value& index,
                                  Id coords, Id dref, Id bias_lc, const IR::Value& offset) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    if (ctx.stage == Stage::Fragment) {
        const ImageOperands operands(ctx, info.has_bias != 0, false, info.has_lod_clamp != 0,
                                     bias_lc, offset);
        return Emit(&EmitContext::OpImageSparseSampleDrefImplicitLod,
                    &EmitContext::OpImageSampleDrefImplicitLod, ctx, inst, ctx.F32[1],
                    Texture(ctx, info, index), coords, dref, operands.MaskOptional(),
                    operands.Span());
    } else {
        // Implicit lods in compute behave on hardware as if sampling from LOD 0.
        // This check is to ensure all drivers behave this way.
        const Id lod{ctx.Const(0.0f)};
        const ImageOperands operands(ctx, false, true, false, lod, offset);
        return Emit(&EmitContext::OpImageSparseSampleDrefExplicitLod,
                    &EmitContext::OpImageSampleDrefExplicitLod, ctx, inst, ctx.F32[1],
                    Texture(ctx, info, index), coords, dref, operands.Mask(), operands.Span());
    }
}

Id EmitImageSampleDrefExplicitLod(EmitContext& ctx, IR::Inst* inst, const IR::Value& index,
                                  Id coords, Id dref, Id lod, const IR::Value& offset) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    const ImageOperands operands(ctx, false, true, false, lod, offset);
    return Emit(&EmitContext::OpImageSparseSampleDrefExplicitLod,
                &EmitContext::OpImageSampleDrefExplicitLod, ctx, inst, ctx.F32[1],
                Texture(ctx, info, index), coords, dref, operands.Mask(), operands.Span());
}

Id EmitImageGather(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                   const IR::Value& offset, const IR::Value& offset2) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    const bool is_integer{IsTextureInteger(ctx, info)};
    const Id result_type{is_integer ? ctx.U32[4] : ctx.F32[4]};
    if (ctx.profile.need_gather_subpixel_offset) {
        coords = ImageGatherSubpixelOffset(ctx, info, TextureImage(ctx, info, index), coords);
    }
    if (IsDynamicPtp(inst, offset, offset2)) {
        const Id texture{Texture(ctx, info, index)};
        const Id component{ctx.Const(info.gather_component)};
        const Id color{GatherDynamicPtp(ctx, is_integer, result_type, offset, offset2, [&](Id tap_offset) {
            return Decorate(ctx, inst,
                            ctx.OpImageGather(result_type, texture, coords, component,
                                              spv::ImageOperandsMask::Offset,
                                              std::span<const Id>{&tap_offset, 1}));
        })};
        return is_integer ? ctx.OpBitcast(ctx.F32[4], color) : color;
    }
    const ImageOperands operands(ctx, offset, offset2);
    const Id color{Emit(&EmitContext::OpImageSparseGather, &EmitContext::OpImageGather, ctx, inst,
                        result_type, Texture(ctx, info, index), coords,
                        ctx.Const(info.gather_component), operands.MaskOptional(),
                        operands.Span())};
    return is_integer ? ctx.OpBitcast(ctx.F32[4], color) : color;
}

Id EmitImageGatherDref(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                       const IR::Value& offset, const IR::Value& offset2, Id dref) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    const bool is_integer{IsTextureInteger(ctx, info)};
    const Id result_type{is_integer ? ctx.U32[4] : ctx.F32[4]};
    if (ctx.profile.need_gather_subpixel_offset) {
        coords = ImageGatherSubpixelOffset(ctx, info, TextureImage(ctx, info, index), coords);
    }
    if (IsDynamicPtp(inst, offset, offset2)) {
        const Id texture{Texture(ctx, info, index)};
        const Id color{GatherDynamicPtp(ctx, is_integer, result_type, offset, offset2, [&](Id tap_offset) {
            return Decorate(ctx, inst,
                            ctx.OpImageDrefGather(result_type, texture, coords, dref,
                                                  spv::ImageOperandsMask::Offset,
                                                  std::span<const Id>{&tap_offset, 1}));
        })};
        return is_integer ? ctx.OpBitcast(ctx.F32[4], color) : color;
    }
    const ImageOperands operands(ctx, offset, offset2);
    const Id color{Emit(&EmitContext::OpImageSparseDrefGather, &EmitContext::OpImageDrefGather,
                        ctx, inst, result_type, Texture(ctx, info, index), coords, dref,
                        operands.MaskOptional(), operands.Span())};
    return is_integer ? ctx.OpBitcast(ctx.F32[4], color) : color;
}

Id EmitImageFetch(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords, Id offset,
                  Id lod, Id ms) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    // (longshot) a texel buffer with a codec (RuntimeInfo::texel_codecs): an integer format's texels U32 or S32, not F32
    const TexelCodec codec{info.type == TextureType::Buffer ? ctx.texture_buffers.at(info.descriptor_index).codec
                                                            : TexelCodec::Native};
    const bool is_integer{IsTextureInteger(ctx, info) || codec != TexelCodec::Native};
    const Id result_type{codec == TexelCodec::NativeSint ? ctx.S32[4] : is_integer ? ctx.U32[4] : ctx.F32[4]};
    AddOffsetToCoordinates(ctx, info, coords, offset);
    Id present{};   // (longshot, NullShader: a texel buffer's presence bit; clear, the fetch reads texel 0 of the dummy and gives 0)
    if (info.type == TextureType::Buffer) {
        lod = Id{};
        present = Present(ctx, info, index, false);
        if (IsTexelCarrierCodec(codec)) {   // (longshot: its carrier's elements, decoded)
            return ctx.OpBitcast(ctx.F32[4], CodecRead(ctx, inst, true, info.descriptor_index, coords, present));
        }
        if (Sirit::ValidId(present)) {
            coords = ctx.OpSelect(ctx.U32[1], present, coords, ctx.u32_zero_value);
        }
        if (ctx.IsSegmentedTextureBuffer(info.descriptor_index)) {   // (longshot: bound as pieces, RuntimeInfo::segmented)
            Id color{SegmentedBufferFetch(ctx, inst, info, result_type, coords)};
            if (Sirit::ValidId(present)) {
                color = ctx.OpSelect(result_type, present, color, ctx.ConstantNull(result_type));
            }
            return is_integer ? ctx.OpBitcast(ctx.F32[4], color) : color;
        }
    }
    if (Sirit::ValidId(ms)) {
        // This image is multisampled, lod must be implicit
        lod = Id{};
    }
    if (!fetch_bounds && Sirit::ValidId(present)) {
        // (longshot, NullShader: a texel buffer's presence bit without FetchInBounds; the path below stays the old one word for word,
        // tests/test_vendor_translation.py)
        const ImageOperands operands(lod, ms);
        const Id color{Emit(&EmitContext::OpImageSparseFetch, &EmitContext::OpImageFetch, ctx, inst,
                            result_type, TextureImage(ctx, info, index), coords,
                            operands.MaskOptional(), operands.Span())};
        const Id kept{ctx.OpSelect(result_type, present, color, ctx.ConstantNull(result_type))};
        return is_integer ? ctx.OpBitcast(ctx.F32[4], kept) : kept;
    }
    if (fetch_bounds) {   // (longshot: FetchInBounds)
        const Id image{TextureImage(ctx, info, index)};
        Id in_bounds{FetchInBounds(ctx, info, image, coords, lod, ms)};
        if (Sirit::ValidId(present)) {
            in_bounds = Sirit::ValidId(in_bounds) ? ctx.OpLogicalAnd(ctx.U1, present, in_bounds) : present;
        }
        const ImageOperands operands(lod, ms);
        Id color{Emit(&EmitContext::OpImageSparseFetch, &EmitContext::OpImageFetch, ctx, inst,
                      result_type, image, coords, operands.MaskOptional(), operands.Span())};
        if (Sirit::ValidId(in_bounds)) {
            color = ctx.OpSelect(result_type, in_bounds, color, ctx.ConstantNull(result_type));
        }
        return is_integer ? ctx.OpBitcast(ctx.F32[4], color) : color;
    }
    const ImageOperands operands(lod, ms);
    const Id color{Emit(&EmitContext::OpImageSparseFetch, &EmitContext::OpImageFetch, ctx, inst,
                        result_type, TextureImage(ctx, info, index), coords,
                        operands.MaskOptional(), operands.Span())};
    return is_integer ? ctx.OpBitcast(ctx.F32[4], color) : color;
}

Id EmitImageQueryDimensions(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id lod,
                            const IR::Value& skip_mips_val) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    // (longshot, NullShader) a clear presence bit: every word 0, as a null descriptor's size, levels and samples
    const Id present{Present(ctx, info, index, false)};
    const auto done{[&](Id result) {
        return Sirit::ValidId(present) ? ctx.OpSelect(ctx.U32[4], present, result, ctx.ConstantNull(ctx.U32[4])) : result;
    }};
    // (longshot) a carrier codec (RuntimeInfo::texel_codecs): the whole texels in its elements
    const u32 elements{info.type == TextureType::Buffer
                           ? TexelCarrierElements(ctx.texture_buffers.at(info.descriptor_index).codec)
                           : 0U};
    const auto texels{[&](Id size) { return elements > 1 ? ctx.OpUDiv(ctx.U32[1], size, ctx.Const(elements)) : size; }};
    if (info.type == TextureType::Buffer && ctx.IsSegmentedTextureBuffer(info.descriptor_index)) {
        // (longshot: bound as pieces, RuntimeInfo::segmented: its size is the pieces' summed)
        const Id zero{ctx.u32_zero_value};
        Id first{};
        const Id size{texels(ctx.SegmentedTextureBufferSize(info.descriptor_index, &first))};
        const Id mips{skip_mips_val.U1() ? zero : ctx.OpImageQueryLevels(ctx.U32[1], first)};
        return done(ctx.OpCompositeConstruct(ctx.U32[4], size, zero, zero, mips));
    }
    const Id image{TextureImage(ctx, info, index)};
    const Id zero{ctx.u32_zero_value};
    const bool skip_mips{skip_mips_val.U1()};
    const auto mips{[&] { return skip_mips ? zero : ctx.OpImageQueryLevels(ctx.U32[1], image); }};
    const bool is_msaa{IsTextureMsaa(ctx, info)};
    const bool uses_lod{!is_msaa && info.type != TextureType::Buffer};
    const auto query{[&](Id type) {
        return uses_lod ? ctx.OpImageQuerySizeLod(type, image, lod)
                        : ctx.OpImageQuerySize(type, image);
    }};
    switch (info.type) {
    case TextureType::Color1D:
        return done(ctx.OpCompositeConstruct(ctx.U32[4], query(ctx.U32[1]), zero, zero, mips()));
    case TextureType::ColorArray1D:
    case TextureType::Color2D:
    case TextureType::ColorCube:
    case TextureType::Color2DRect:
        return done(ctx.OpCompositeConstruct(ctx.U32[4], query(ctx.U32[2]), zero, mips()));
    case TextureType::ColorArray2D:
    case TextureType::Color3D:
    case TextureType::ColorArrayCube:
        return done(ctx.OpCompositeConstruct(ctx.U32[4], query(ctx.U32[3]), mips()));
    case TextureType::Buffer:
        return done(ctx.OpCompositeConstruct(ctx.U32[4], texels(query(ctx.U32[1])), zero, zero, mips()));
    }
    throw LogicError("Unspecified image type {}", info.type.Value());
}

Id EmitImageQueryLod(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    const Id present{Present(ctx, info, index, false)};   // (longshot, NullShader: clear, (0, 0), as a null descriptor's)
    const Id zero{ctx.f32_zero_value};
    const Id sampler{Texture(ctx, info, index)};
    const Id lod{ctx.OpCompositeConstruct(ctx.F32[4], ctx.OpImageQueryLod(ctx.F32[2], sampler, coords), zero, zero)};
    return Sirit::ValidId(present) ? ctx.OpSelect(ctx.F32[4], present, lod, ctx.ConstantNull(ctx.F32[4])) : lod;
}

Id EmitImageGradient(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                     Id derivatives, const IR::Value& offset, Id lod_clamp) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    const bool is_integer{IsTextureInteger(ctx, info)};
    const Id result_type{is_integer ? ctx.U32[4] : ctx.F32[4]};
    const auto operands = info.num_derivatives == 3
                              ? ImageOperands(ctx, info.has_lod_clamp != 0, derivatives,
                                              ctx.Def(offset), {}, lod_clamp)
                              : ImageOperands(ctx, info.has_lod_clamp != 0, derivatives,
                                              info.num_derivatives, offset, lod_clamp);
    const Id color{Emit(&EmitContext::OpImageSparseSampleExplicitLod,
                        &EmitContext::OpImageSampleExplicitLod, ctx, inst, result_type,
                        Texture(ctx, info, index), coords, operands.Mask(), operands.Span())};
    return is_integer ? ctx.OpBitcast(ctx.F32[4], color) : color;
}

Id EmitImageRead(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    // (longshot, NullShader) a clear presence bit, and an image buffer's texel past its size (R2): 0, the texel read the first
    const Id present{Present(ctx, info, index, true)};
    if (info.type == TextureType::Buffer && IsTexelCarrierCodec(ctx.image_buffers.at(info.descriptor_index).codec)) {
        // (longshot: a carrier codec, RuntimeInfo::texel_codecs: its elements read, a typed read, and decoded)
        return CodecRead(ctx, inst, false, info.descriptor_index, coords, present);
    }
    if (info.image_format == ImageFormat::Typeless && !ctx.profile.support_typeless_image_loads) {
        LOG_WARNING(Shader_SPIRV, "Typeless image read not supported by host");
        return ctx.ConstantNull(ctx.U32[4]);
    }
    if (info.type == TextureType::Buffer && ctx.IsSegmentedImageBuffer(info.descriptor_index)) {
        // (longshot: bound as pieces, RuntimeInfo::segmented: the read in the piece holding the texel; NullShader: none past the last)
        const bool is_integer{ctx.image_buffers.at(info.descriptor_index).is_integer};
        const Id result_type{is_integer ? ctx.U32[4] : ctx.F32[4]};
        Id color{SegmentedRead(ctx, inst, result_type, [&](Id type, bool sparse) {
            return ctx.SegmentedImageBufferCall(
                info.descriptor_index, sparse ? "read_sparse" : "read", type, coords, {},
                [type, sparse](EmitContext& c, const EmitContext::SegPiece& piece, std::span<const Id>) {
                    return sparse ? c.OpImageSparseRead(type, piece.image, piece.index, std::nullopt, {})
                                  : c.OpImageRead(type, piece.image, piece.index);
                });
        })};
        color = InPlace(ctx, result_type, color);   // (TexOrder: the helper's call result too, or SPIRV-Cross moves the call)
        if (Sirit::ValidId(present)) {
            color = ctx.OpSelect(result_type, present, color, ctx.ConstantNull(result_type));
        }
        return is_integer ? color : ctx.OpBitcast(ctx.U32[4], color);
    }
    const auto [image, is_integer] = Image(ctx, index, info);
    const Id result_type{is_integer ? ctx.U32[4] : ctx.F32[4]};
    Id inside{present};
    if (Sirit::ValidId(present)) {
        if (info.type == TextureType::Buffer) {
            inside = ctx.OpLogicalAnd(ctx.U1, present, ctx.OpULessThan(ctx.U1, coords, ctx.OpImageQuerySize(ctx.U32[1], image)));
        }
        const Id coord_type{CoordType(ctx, info.type)};
        coords = ctx.OpSelect(coord_type, inside, coords, ctx.ConstantNull(coord_type));
    }
    Id color{Emit(&EmitContext::OpImageSparseRead, &EmitContext::OpImageRead, ctx, inst,
                  result_type, image, coords, std::nullopt, std::span<const Id>{})};
    color = InPlace(ctx, result_type, color);   // (TexOrder: before the presence select, right at the read)
    if (Sirit::ValidId(inside)) {
        color = ctx.OpSelect(result_type, inside, color, ctx.ConstantNull(result_type));
    }
    if (!is_integer) {
        color = ctx.OpBitcast(ctx.U32[4], color);
    }
    return color;
}

void EmitImageWrite(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords, Id color) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    // (longshot, NullShader) a clear presence bit, and an image buffer's texel past its size (R2): nothing written, through a helper
    const Id present{Present(ctx, info, index, true)};
    if (info.type == TextureType::Buffer && IsTexelCarrierCodec(ctx.image_buffers.at(info.descriptor_index).codec)) {
        // (longshot: a carrier codec, RuntimeInfo::texel_codecs: encoded and written by its write function, which drops a texel
        // past the last, and with a clear presence bit every one)
        if (!ctx.image_buffers.at(info.descriptor_index).is_integer) {   // (a float texel's bits, guarded as the others)
            color = ctx.OpBitcast(ctx.U32[4], GuardStoredColor(ctx, ctx.OpBitcast(ctx.F32[4], color)));
        }
        OrderImageWrite(ctx);
        if (Sirit::ValidId(present)) {
            ctx.OpFunctionCall(ctx.void_id, ctx.texel_write.at(info.descriptor_index), coords, color, present);
        } else {
            ctx.OpFunctionCall(ctx.void_id, ctx.texel_write.at(info.descriptor_index), coords, color);
        }
        return;
    }
    const auto write{[](EmitContext& c, const EmitContext::SegPiece& piece, std::span<const Id> params) {
        c.OpImageWrite(piece.image, piece.index, params[0]);
        return Id{};
    }};
    if (info.type == TextureType::Buffer && ctx.IsSegmentedImageBuffer(info.descriptor_index)) {
        // (longshot: bound as pieces, RuntimeInfo::segmented: the write in the piece holding the texel)
        const bool is_integer{ctx.image_buffers.at(info.descriptor_index).is_integer};
        if (!is_integer) {
            color = GuardStoredColor(ctx, ctx.OpBitcast(ctx.F32[4], color));
        }
        OrderImageWrite(ctx);
        ctx.SegmentedImageBufferCall(info.descriptor_index, "write", ctx.void_id, coords,
                                     {{is_integer ? ctx.U32[4] : ctx.F32[4], color}}, write, present);
        return;
    }
    if (Sirit::ValidId(present)) {
        const bool buffer{info.type == TextureType::Buffer};
        const bool is_integer{buffer ? ctx.image_buffers.at(info.descriptor_index).is_integer
                                     : ctx.images.at(info.descriptor_index).is_integer};
        if (!is_integer) {
            color = ctx.OpBitcast(ctx.F32[4], color);
            color = GuardStoredColor(ctx, color);
        }
        OrderImageWrite(ctx);
        GuardedImage(ctx, info, index, "write", ctx.void_id, coords, present, {{is_integer ? ctx.U32[4] : ctx.F32[4], color}},
                     write);
        return;
    }
    const auto [image, is_integer] = Image(ctx, index, info);
    if (!is_integer) {
        color = ctx.OpBitcast(ctx.F32[4], color);
        color = GuardStoredColor(ctx, color);
    }
    OrderImageWrite(ctx);
    ctx.OpImageWrite(image, coords, color);
}

Id EmitIsTextureScaled(EmitContext& ctx, const IR::Value& index) {
    if (ctx.profile.unified_descriptor_binding) {
        const Id member_index{ctx.Const(ctx.rescaling_textures_member_index)};
        return IsScaled(ctx, index, member_index, ctx.texture_rescaling_index);
    } else {
        const Id composite{ctx.OpLoad(ctx.F32[4], ctx.rescaling_uniform_constant)};
        const Id mask_f32{ctx.OpCompositeExtract(ctx.F32[1], composite, 0u)};
        const Id mask{ctx.OpBitcast(ctx.U32[1], mask_f32)};
        return BitTest(ctx, mask, ctx.Def(index));
    }
}

Id EmitIsImageScaled(EmitContext& ctx, const IR::Value& index) {
    if (ctx.profile.unified_descriptor_binding) {
        const Id member_index{ctx.Const(ctx.rescaling_images_member_index)};
        return IsScaled(ctx, index, member_index, ctx.image_rescaling_index);
    } else {
        const Id composite{ctx.OpLoad(ctx.F32[4], ctx.rescaling_uniform_constant)};
        const Id mask_f32{ctx.OpCompositeExtract(ctx.F32[1], composite, 1u)};
        const Id mask{ctx.OpBitcast(ctx.U32[1], mask_f32)};
        return BitTest(ctx, mask, ctx.Def(index));
    }
}

} // namespace Shader::Backend::SPIRV
