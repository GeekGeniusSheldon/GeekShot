// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <tuple>

#include "shader_recompiler/backend/spirv/emit_spirv_instructions.h"
#include "shader_recompiler/backend/spirv/spirv_emit_context.h"
#include "shader_recompiler/frontend/ir/modifiers.h"

namespace Shader::Backend::SPIRV {
namespace {
void DecorateNonUniform(EmitContext& ctx, Id object) {   // (as emit_spirv_image.cpp's)
    if (ctx.non_uniform_ids.insert(object.value).second) {
        ctx.Decorate(object, spv::Decoration::NonUniform);
    }
}

// (longshot) The image an atomic works on: the image itself, or for an array (count above 1, DefineImages and
// DefineImageBuffers) the element the texture pass's index picks, as Image() in emit_spirv_image.cpp takes it for loads and
// stores; nonuniform (true) where the profile indexes that kind of array so. A single image still takes no index
Id Image(EmitContext& ctx, IR::TextureInstInfo info, const IR::Value& index, bool& non_uniform) {
    const bool buffer{info.type == TextureType::Buffer};
    const auto [id, pointer_type, count]{[&] {
        if (buffer) {
            const ImageBufferDefinition& def{ctx.image_buffers.at(info.descriptor_index)};
            return std::tuple{def.id, def.pointer_type, def.count};
        }
        const ImageDefinition& def{ctx.images.at(info.descriptor_index)};
        return std::tuple{def.id, def.pointer_type, def.count};
    }()};
    non_uniform = false;
    if (count <= 1) {
        if (!index.IsImmediate() || index.U32() != 0) {
            throw NotImplementedException("Image indexing");
        }
        return id;
    }
    const Id idx{index.IsImmediate() ? ctx.Const(index.U32()) : ctx.Def(index)};
    const Id element{ctx.OpAccessChain(pointer_type, id, idx)};
    non_uniform = !index.IsImmediate() && (buffer ? ctx.profile.support_storage_texel_buffer_array_nonuniform_indexing
                                                  : ctx.profile.support_storage_image_array_nonuniform_indexing);
    if (non_uniform) {
        DecorateNonUniform(ctx, idx);
        DecorateNonUniform(ctx, element);
        (buffer ? ctx.uses_nonuniform_storage_texel_buffer : ctx.uses_nonuniform_storage_image) = true;
    }
    return element;
}

std::pair<Id, Id> AtomicArgs(EmitContext& ctx) {
    const Id scope{ctx.Const(static_cast<u32>(spv::Scope::Device))};
    const Id semantics{ctx.u32_zero_value};
    return {scope, semantics};
}

Id ImageAtomicU32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords, Id value,
                  Id (Sirit::Module::*atomic_func)(Id, Id, Id, Id, Id)) {
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    if (info.type == TextureType::Buffer && ctx.image_buffers.at(info.descriptor_index).codec != TexelCodec::Native) {
        // (longshot: an atomic is a typed access, which RuntimeInfo::texel_codecs never names: a view of its format, R32 UINT)
        throw LogicError("Image atomic on image buffer {} with a texel codec", info.descriptor_index);
    }
    const auto atomic{[atomic_func](EmitContext& c, const EmitContext::SegPiece& piece, std::span<const Id> params) {
        const Id pointer{c.OpImageTexelPointer(c.image_u32, piece.pointer, piece.index, c.Const(0U))};
        const auto [scope, semantics]{AtomicArgs(c)};
        return (c.*atomic_func)(c.U32[1], pointer, scope, semantics, params[0]);
    }};
    // (longshot, NullShader: Profile::emulate_null_descriptors) the element's presence bit: clear, or an image buffer's texel past its
    // size, and the atomic does nothing and returns 0, through a helper
    const bool buffer{info.type == TextureType::Buffer};
    const Id present{ctx.profile.emulate_null_descriptors
                         ? ctx.PresenceBit(buffer ? EmitContext::PresenceKind::ImageBuffer : EmitContext::PresenceKind::Image,
                                           info.descriptor_index, index)
                         : Id{}};
    if (buffer && ctx.IsSegmentedImageBuffer(info.descriptor_index)) {
        // (longshot) bound as pieces (RuntimeInfo::segmented): the atomic on the texel in the piece holding it
        OrderImageWrite(ctx);   // (TexOrder, Profile::materialize_image_reads: an image memory barrier before the call)
        return ctx.SegmentedImageBufferCall(info.descriptor_index, ctx.AtomicOpName(atomic_func), ctx.U32[1], coords,
                                            {{ctx.U32[1], value}}, atomic, present);
    }
    if (Sirit::ValidId(present)) {
        const bool one{buffer || info.type == TextureType::Color1D};
        const bool two{info.type == TextureType::ColorArray1D || info.type == TextureType::Color2D ||
                       info.type == TextureType::Color2DRect};
        OrderImageWrite(ctx);
        return ctx.GuardedImageCall(buffer, info.descriptor_index, ctx.AtomicOpName(atomic_func), ctx.U32[1], coords,
                                    one ? ctx.U32[1] : two ? ctx.U32[2] : ctx.U32[3], Id{}, false, present,
                                    {{ctx.U32[1], value}}, atomic);
    }
    OrderImageWrite(ctx);
    bool non_uniform{};
    const Id image{Image(ctx, info, index, non_uniform)};
    const Id pointer{ctx.OpImageTexelPointer(ctx.image_u32, image, coords, ctx.Const(0U))};
    if (non_uniform) {
        DecorateNonUniform(ctx, pointer);
    }
    const auto [scope, semantics]{AtomicArgs(ctx)};
    return (ctx.*atomic_func)(ctx.U32[1], pointer, scope, semantics, value);
}
} // Anonymous namespace

Id EmitImageAtomicIAdd32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                         Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicIAdd);
}

Id EmitImageAtomicSMin32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                         Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicSMin);
}

Id EmitImageAtomicUMin32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                         Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicUMin);
}

Id EmitImageAtomicSMax32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                         Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicSMax);
}

Id EmitImageAtomicUMax32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                         Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicUMax);
}

Id EmitImageAtomicInc32(EmitContext&, IR::Inst*, const IR::Value&, Id, Id) {
    // TODO: This is not yet implemented
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitImageAtomicDec32(EmitContext&, IR::Inst*, const IR::Value&, Id, Id) {
    // TODO: This is not yet implemented
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitImageAtomicAnd32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                        Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicAnd);
}

Id EmitImageAtomicOr32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                       Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicOr);
}

Id EmitImageAtomicXor32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                        Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicXor);
}

Id EmitImageAtomicExchange32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                             Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicExchange);
}

Id EmitBindlessImageAtomicIAdd32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBindlessImageAtomicSMin32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBindlessImageAtomicUMin32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBindlessImageAtomicSMax32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBindlessImageAtomicUMax32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBindlessImageAtomicInc32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBindlessImageAtomicDec32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBindlessImageAtomicAnd32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBindlessImageAtomicOr32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBindlessImageAtomicXor32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBindlessImageAtomicExchange32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBoundImageAtomicIAdd32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBoundImageAtomicSMin32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBoundImageAtomicUMin32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBoundImageAtomicSMax32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBoundImageAtomicUMax32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBoundImageAtomicInc32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBoundImageAtomicDec32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBoundImageAtomicAnd32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBoundImageAtomicOr32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBoundImageAtomicXor32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitBoundImageAtomicExchange32(EmitContext&) {
    throw NotImplementedException("SPIR-V Instruction");
}

} // namespace Shader::Backend::SPIRV
