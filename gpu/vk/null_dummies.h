// (longshot) The stand-ins a descriptor takes where the device has no null descriptor (VK_EXT_robustness2's nullDescriptor:
// MoltenVK 1.4.2 reports 0), so that nothing writes VK_NULL_HANDLE into a texel buffer, sampled image, storage image or sampler
// (reports/2026-11-14-null-descriptors-design.md 3.1, 3.5-3.8; reports/2026-11-14-seg-consumer-plan.md 6). Rules only, no Vulkan
// calls: vk_texture.cpp null_dummies_make makes the resources (one 1x1 image per image kind and format, their views, two null
// samplers and two default ones, and 16-byte zero views of the texel formats below, all zero, with one clear submit), and
// vk_draw.cpp build_descriptors binds them. tests/test_null_dummies.py checks these tables exhaustively and every format they
// choose against the device's format rows (reports/VulkanMetal-files/moltenvk-{arm64,x86_64}.txt).
//
// The contract:
//  - wanted(apple, null_descriptor): stand-ins are made and bound only on Apple (MoltenVK) and only without nullDescriptor (the
//    parent's gate: every new substitution Apple-only). Elsewhere a failed descriptor stays VK_NULL_HANDLE, byte for byte as before.
//  - A stand-in is all zeros and is read as absent: its element's presence bit is cleared (shader_recompiler/backend/bindings.h
//    numbering), so the shader's size and LOD queries give 0 and its storage writes are dropped (NullShader). Sampling it gives 0
//    with no shader change: every texel is (0, 0, 0, 0), the samplers clamp to the edge (never a border colour), and a depth
//    comparison through null_compare_sampler (VK_COMPARE_OP_NEVER) is 0.
//  - A stand-in's format has the shader's numeric type: a texel zero view is of the format the variant's shader declares for that
//    descriptor (texel_zero_format, from its texel answer), a sampled one of its class (float, uint, depth), a storage image of the
//    format its instruction declares (Typeless: RGBA32 UINT or SFLOAT by is_integer), so no write is of a mismatched type.
#pragma once

#include <cstdint>

#include "texel_codec.h"   // (gpu/vk: carrier_format, declared_format; VkFormat as the renderer has it)

namespace mkwvk::null_dummies {

/// Stand-ins on this device (vk_texture.cpp null_dummies_on: apple is __APPLE__, null_descriptor dev.null_descriptor)
constexpr bool wanted(bool apple, bool null_descriptor) {
    return apple && !null_descriptor;
}

// ---- sampled images (combined image samplers) ----

/// What a sampled image's shader reads (Eden's ImageType, spirv_emit_context.cpp: F32 or U32 sampled, a depth image)
enum class SampledClass : uint8_t { Float, Uint, Depth };
inline constexpr uint32_t kSampledClasses = 3;
/// Image view types by VkImageViewType's own value: 1D 0, 2D 1, 3D 2, CUBE 3, 1D_ARRAY 4, 2D_ARRAY 5, CUBE_ARRAY 6
inline constexpr uint32_t kViewTypes = 7;

/// A texture descriptor's view type (vk_draw.cpp view_type: the same rule; a rectangle is 2D)
constexpr VkImageViewType view_type(Shader::TextureType t) {
    switch (t) {
    case Shader::TextureType::Color1D: return VK_IMAGE_VIEW_TYPE_1D;
    case Shader::TextureType::ColorArray1D: return VK_IMAGE_VIEW_TYPE_1D_ARRAY;
    case Shader::TextureType::ColorArray2D: return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    case Shader::TextureType::Color3D: return VK_IMAGE_VIEW_TYPE_3D;
    case Shader::TextureType::ColorCube: return VK_IMAGE_VIEW_TYPE_CUBE;
    case Shader::TextureType::ColorArrayCube: return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    default: return VK_IMAGE_VIEW_TYPE_2D;
    }
}

/// The class of a texture descriptor (Shader::TextureDescriptor is_depth, is_integer, type). A depth image has no 3D form
/// (Vulkan: no 3D depth/stencil image), so a 3D depth declaration reads the float 3D stand-in: zeros either way
constexpr SampledClass sampled_class(bool is_depth, bool is_integer, Shader::TextureType t) {
    if (is_depth && t != Shader::TextureType::Color3D) return SampledClass::Depth;
    return is_integer ? SampledClass::Uint : SampledClass::Float;
}

/// Whether the shader's image is multisampled: Eden declares MS only on 2D and 2D arrays (and the 2D rectangle)
constexpr bool sampled_multisample(bool is_multisample, Shader::TextureType t) {
    return is_multisample && (t == Shader::TextureType::Color2D || t == Shader::TextureType::ColorArray2D ||
                              t == Shader::TextureType::Color2DRect);
}

/// A sampled stand-in's format: every component present, so alpha reads 0 too
constexpr VkFormat sampled_format(SampledClass c) {
    switch (c) {
    case SampledClass::Uint: return VK_FORMAT_R8G8B8A8_UINT;
    case SampledClass::Depth: return VK_FORMAT_D32_SFLOAT;
    default: return VK_FORMAT_R8G8B8A8_UNORM;
    }
}

/// Whether (view type, class, multisample) has a stand-in: multisample only 2D and 2D_ARRAY, depth never 3D
constexpr bool sampled_exists(VkImageViewType vt, SampledClass c, bool ms) {
    if ((uint32_t)vt >= kViewTypes) return false;
    if (ms && vt != VK_IMAGE_VIEW_TYPE_2D && vt != VK_IMAGE_VIEW_TYPE_2D_ARRAY) return false;
    return !(c == SampledClass::Depth && vt == VK_IMAGE_VIEW_TYPE_3D);
}

/// The 1x1 images the views are of
enum class ImageKind : uint8_t {
    Line,      // VK_IMAGE_TYPE_1D, 1 layer: 1D and 1D_ARRAY views
    Square6,   // VK_IMAGE_TYPE_2D, 6 layers, CUBE_COMPATIBLE: 2D, 2D_ARRAY, CUBE and CUBE_ARRAY views (sampled)
    Square,    // VK_IMAGE_TYPE_2D, 1 layer: 2D and 2D_ARRAY views (storage)
    SquareMs,  // VK_IMAGE_TYPE_2D, 1 layer, 4 samples: 2D and 2D_ARRAY views (sampled multisample)
    Volume,    // VK_IMAGE_TYPE_3D: the 3D view
};
inline constexpr uint32_t kImageKinds = 5;
inline constexpr uint32_t kMsSamples = 4;   // (sampledImage*SampleCounts 7 on MoltenVK: 1, 2 and 4)

/// The image a sampled stand-in's view is of
constexpr ImageKind sampled_image(VkImageViewType vt, bool ms) {
    switch (vt) {
    case VK_IMAGE_VIEW_TYPE_1D:
    case VK_IMAGE_VIEW_TYPE_1D_ARRAY: return ImageKind::Line;
    case VK_IMAGE_VIEW_TYPE_3D: return ImageKind::Volume;
    default: return ms ? ImageKind::SquareMs : ImageKind::Square6;
    }
}

/// The layers a view takes of its image: an array of the 6-layer image all 6 (a cube array of one cube), else 1
constexpr uint32_t view_layers(VkImageViewType vt, ImageKind image) {
    if (image != ImageKind::Square6) return 1;
    return vt == VK_IMAGE_VIEW_TYPE_2D ? 1 : 6;
}

/// An image kind's shape: its type, layers, samples and whether it is cube compatible
struct ImageShape {
    VkImageType type;
    uint32_t layers, samples;
    bool cube;
};
constexpr ImageShape image_shape(ImageKind k) {
    switch (k) {
    case ImageKind::Line: return {VK_IMAGE_TYPE_1D, 1, 1, false};
    case ImageKind::Square6: return {VK_IMAGE_TYPE_2D, 6, 1, true};
    case ImageKind::SquareMs: return {VK_IMAGE_TYPE_2D, 1, kMsSamples, false};
    case ImageKind::Volume: return {VK_IMAGE_TYPE_3D, 1, 1, false};
    default: return {VK_IMAGE_TYPE_2D, 1, 1, false};
    }
}

// ---- storage images ----

/// The formats a storage stand-in can be: the 7 an instruction declares (Shader::ImageFormat, as vk_draw.cpp image_format maps
/// them) and an untyped one's two (Typeless: integer or float texels)
inline constexpr uint32_t kStorageFormats = 9;
inline constexpr VkFormat kStorageFormatList[kStorageFormats] = {
    VK_FORMAT_R8_UINT,        VK_FORMAT_R8_SINT,           VK_FORMAT_R16_UINT,
    VK_FORMAT_R16_SINT,       VK_FORMAT_R32_UINT,          VK_FORMAT_R32G32_UINT,
    VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_UINT,
};

/// A storage image descriptor's stand-in format: the declared one; Typeless: RGBA32 UINT for integer texels, else SFLOAT (both
/// read and written without a format on MoltenVK)
constexpr VkFormat storage_format(Shader::ImageFormat declared, bool is_integer) {
    if (declared != Shader::ImageFormat::Typeless) return texel_codec::declared_format(declared);
    return is_integer ? VK_FORMAT_R32G32B32A32_UINT : VK_FORMAT_R32G32B32A32_SFLOAT;
}

/// Its index in the stand-in table: the declared formats 0..6 in Shader::ImageFormat's order, Typeless 7 (float) or 8 (integer)
constexpr uint32_t storage_index(Shader::ImageFormat declared, bool is_integer) {
    if (declared == Shader::ImageFormat::Typeless) return is_integer ? 8u : 7u;
    const uint32_t i = (uint32_t)declared - 1u;   // (R8_UINT is 1)
    return i < 7u ? i : kStorageFormats;
}

/// Whether a storage stand-in exists for this view type (Eden declares storage images 1D, 1D_ARRAY, 2D, 2D_ARRAY, 3D)
constexpr bool storage_exists(VkImageViewType vt) {
    return vt == VK_IMAGE_VIEW_TYPE_1D || vt == VK_IMAGE_VIEW_TYPE_1D_ARRAY || vt == VK_IMAGE_VIEW_TYPE_2D ||
           vt == VK_IMAGE_VIEW_TYPE_2D_ARRAY || vt == VK_IMAGE_VIEW_TYPE_3D;
}

/// The image a storage stand-in's view is of
constexpr ImageKind storage_image(VkImageViewType vt) {
    switch (vt) {
    case VK_IMAGE_VIEW_TYPE_1D:
    case VK_IMAGE_VIEW_TYPE_1D_ARRAY: return ImageKind::Line;
    case VK_IMAGE_VIEW_TYPE_3D: return ImageKind::Volume;
    default: return ImageKind::Square;
    }
}

// ---- texel buffers ----

/// A texel stand-in's bytes: one 16-byte view at offset 0 of a zeroed buffer (minTexelBufferOffsetAlignment is 16 on MoltenVK;
/// 16 bytes are 1 to 16 elements of every format below, so the view is never empty)
inline constexpr uint64_t kTexelZeroBytes = 16;
/// The uniform texel stand-ins sit at offset 0 of the zero buffer, the storage ones at this offset: a write a shader could still
/// make into a storage stand-in (before NullShader's presence guard) never reaches what a uniform one reads
inline constexpr uint64_t kTexelZeroStorageOffset = 256;
inline constexpr uint64_t kTexelZeroBufferBytes = 512;

/// Every format texel_zero_format gives: the startup makes a uniform and a storage view of each
inline constexpr uint32_t kTexelZeroFormats = 9;
inline constexpr VkFormat kTexelZeroFormatList[kTexelZeroFormats] = {
    VK_FORMAT_R8_UINT,  VK_FORMAT_R16_UINT, VK_FORMAT_R32_UINT,   VK_FORMAT_R32_SINT,          VK_FORMAT_R32_SFLOAT,
    VK_FORMAT_R8_SINT,  VK_FORMAT_R16_SINT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32B32A32_UINT,
};
constexpr uint32_t texel_zero_index(VkFormat f) {
    for (uint32_t i = 0; i < kTexelZeroFormats; i++)
        if (kTexelZeroFormatList[i] == f) return i;
    return kTexelZeroFormats;
}

/// The variant's codec for a texel descriptor that has no texel answer: 0xFF (as an unbound slot's answer). The shader then
/// declares the descriptor plainly (no codec: texel codecs off, or a descriptor array)
inline constexpr uint8_t kNoAnswer = 0xFF;

/// The format of a texel descriptor's zero view: the one whose texels the variant's shader declares for it (texel-codec report,
/// consumer item 2). storage: a storage texel buffer (Info::image_buffer_descriptors) with its declared format and is_integer; a
/// uniform one's are Typeless and false. answer: the variant's texel answer for it (Program::Answer type, desc | kTexelAnswer),
/// kNoAnswer for none.
///   typed storage (every atomic among them): the declared format;
///   a carrier codec: its carrier, R8, R16 or R32 UINT;
///   NativeUint: R32_UINT; NativeSint: R32_SINT (an untyped image buffer of either sign is U32: canonical, so R32_UINT);
///   Native or none: R32_SFLOAT at a texture buffer (F32 texels), R32_UINT or R32_SFLOAT at an untyped image buffer by is_integer
constexpr VkFormat texel_zero_format(bool storage, uint8_t answer, Shader::ImageFormat declared, bool is_integer) {
    if (storage && declared != Shader::ImageFormat::Typeless) return texel_codec::declared_format(declared);
    const auto codec = (Shader::TexelCodec)answer;
    if (answer < (uint8_t)Shader::TexelCodec::Count && Shader::IsTexelCarrierCodec(codec))
        return texel_codec::carrier_format(Shader::TexelCarrierBytes(codec));
    if (codec == Shader::TexelCodec::NativeUint) return VK_FORMAT_R32_UINT;
    if (codec == Shader::TexelCodec::NativeSint) return storage ? VK_FORMAT_R32_UINT : VK_FORMAT_R32_SINT;
    if (!storage) return VK_FORMAT_R32_SFLOAT;
    return is_integer ? VK_FORMAT_R32_UINT : VK_FORMAT_R32_SFLOAT;
}

// ---- presence words ----

/// The 32-bit words that hold n presence bits (bit b in word b / 32 at bit b % 32: bindings.h)
constexpr uint32_t presence_words(uint32_t bits) {
    return (bits + 31u) / 32u;
}

} // namespace mkwvk::null_dummies
