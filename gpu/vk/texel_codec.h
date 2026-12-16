// (longshot) Which view a texel buffer descriptor binds and how its shader reads it: the texel codecs' rule
// (reports/2026-11-14-texel-formats-design.md section 4.1), shared by the program variants' answers (vk_shader.cpp texel_plan) and
// the views (vk_texture.cpp texel_buffer_view, vk_draw.cpp's texel_views). No Vulkan calls: a format's buffer features come from
// the caller (vk_shader.cpp texel_buffer_features, vkGetPhysicalDeviceFormatProperties once a format). The codecs themselves, and
// what the shader does with each, are the back end's (shader_recompiler/texel_codec.h, RuntimeInfo::texel_codecs).
#pragma once

#include <cstdint>

#include "vk_loader.h"   // (Vulkan's types as the renderer has them: VK_ENABLE_BETA_EXTENSIONS on macOS before vulkan.h)

#include "shader_recompiler/shader_info.h"
#include "shader_recompiler/texel_codec.h"

namespace mkwvk::texel_codec {

/// A texel buffer view is made of buffers that carry both texel usages (vk_memory.cpp's imports), so its format needs both
/// features, whichever descriptor binds it (VUID-VkBufferViewCreateInfo-format-08778 and -08779)
constexpr VkFormatFeatureFlags kViewFeatures = VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT | VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT;

/// What a texel buffer descriptor binds and how its shader reads it
struct Plan {
    VkFormat view = VK_FORMAT_UNDEFINED;   ///< the view's format; UNDEFINED: no view (as without codecs, for a format with no VkFormat)
    Shader::TexelCodec codec = Shader::TexelCodec::Native;   ///< what the variant's shader does (its answer, vk_shader.cpp)
    uint32_t elements = 1;        ///< the view's elements a texel: a carrier codec's k, else 1
    uint32_t element_bytes = 0;   ///< a carrier element's bytes (1, 2, 4); 0: the view is the format's own (or its alias)
    bool zero = false;            ///< nothing can view these bytes: bind a 16-byte view of `view` over zeros, read as zeros
};

/// The carrier codec of a format the GPU may not view as a texel buffer (Native: none)
constexpr Shader::TexelCodec carrier_codec(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R32G32B32_SFLOAT: return Shader::TexelCodec::Rgb32Float;
    case VK_FORMAT_R8G8B8_UNORM: return Shader::TexelCodec::Rgb8Unorm;
    case VK_FORMAT_R8G8B8_SNORM: return Shader::TexelCodec::Rgb8Snorm;
    case VK_FORMAT_R8G8B8_UINT: return Shader::TexelCodec::Rgb8Uint;
    case VK_FORMAT_R8G8B8_SINT: return Shader::TexelCodec::Rgb8Sint;
    case VK_FORMAT_R5G6B5_UNORM_PACK16: return Shader::TexelCodec::R5G6B5;
    case VK_FORMAT_B5G6R5_UNORM_PACK16: return Shader::TexelCodec::B5G6R5;
    case VK_FORMAT_A1R5G5B5_UNORM_PACK16: return Shader::TexelCodec::A1R5G5B5;
    case VK_FORMAT_B5G5R5A1_UNORM_PACK16: return Shader::TexelCodec::B5G5R5A1;
    case VK_FORMAT_A4B4G4R4_UNORM_PACK16: return Shader::TexelCodec::A4B4G4R4;
    default: return Shader::TexelCodec::Native;
    }
}

/// The formats a carrier codec reads: one of them without kViewFeatures is what turns the codecs on (vk_shader.cpp texel_codecs_on)
constexpr VkFormat kCodecFormats[] = {
    VK_FORMAT_R32G32B32_SFLOAT,     VK_FORMAT_R8G8B8_UNORM,         VK_FORMAT_R8G8B8_SNORM,          VK_FORMAT_R8G8B8_UINT,
    VK_FORMAT_R8G8B8_SINT,          VK_FORMAT_R5G6B5_UNORM_PACK16,  VK_FORMAT_B5G6R5_UNORM_PACK16,   VK_FORMAT_A1R5G5B5_UNORM_PACK16,
    VK_FORMAT_B5G5R5A1_UNORM_PACK16, VK_FORMAT_A4B4G4R4_UNORM_PACK16,
};

/// A carrier's view format (R8, R16 or R32 UINT) by its element's bytes
constexpr VkFormat carrier_format(uint32_t bytes) {
    return bytes == 1 ? VK_FORMAT_R8_UINT : bytes == 2 ? VK_FORMAT_R16_UINT : VK_FORMAT_R32_UINT;
}

/// The same bytes as another format with texel buffer views (decision 3): D16 as R16_UNORM, D32F as R32_SFLOAT, S8 as R8_UINT
constexpr VkFormat alias_format(VkFormat f) {
    switch (f) {
    case VK_FORMAT_D16_UNORM: return VK_FORMAT_R16_UNORM;
    case VK_FORMAT_D32_SFLOAT: return VK_FORMAT_R32_SFLOAT;
    case VK_FORMAT_S8_UINT: return VK_FORMAT_R8_UINT;
    default: return VK_FORMAT_UNDEFINED;
    }
}

/// The view of a typed storage access (rule 2): the format the instruction declares
constexpr VkFormat declared_format(Shader::ImageFormat f) {
    switch (f) {
    case Shader::ImageFormat::R8_UINT: return VK_FORMAT_R8_UINT;
    case Shader::ImageFormat::R8_SINT: return VK_FORMAT_R8_SINT;
    case Shader::ImageFormat::R16_UINT: return VK_FORMAT_R16_UINT;
    case Shader::ImageFormat::R16_SINT: return VK_FORMAT_R16_SINT;
    case Shader::ImageFormat::R32_UINT: return VK_FORMAT_R32_UINT;
    case Shader::ImageFormat::R32G32_UINT: return VK_FORMAT_R32G32_UINT;
    case Shader::ImageFormat::R32G32B32A32_UINT: return VK_FORMAT_R32G32B32A32_UINT;
    default: return VK_FORMAT_UNDEFINED;
    }
}

/// An integer format's texels: NativeUint or NativeSint (Native: a float or normalized format)
constexpr Shader::TexelCodec numeric_codec(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8_UINT: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8B8_UINT: case VK_FORMAT_R8G8B8A8_UINT:
    case VK_FORMAT_R16_UINT: case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16B16A16_UINT: case VK_FORMAT_R32_UINT:
    case VK_FORMAT_R32G32_UINT: case VK_FORMAT_R32G32B32_UINT: case VK_FORMAT_R32G32B32A32_UINT:
    case VK_FORMAT_A2B10G10R10_UINT_PACK32: case VK_FORMAT_S8_UINT:
        return Shader::TexelCodec::NativeUint;
    case VK_FORMAT_R8_SINT: case VK_FORMAT_R8G8_SINT: case VK_FORMAT_R8G8B8_SINT: case VK_FORMAT_R8G8B8A8_SINT:
    case VK_FORMAT_R16_SINT: case VK_FORMAT_R16G16_SINT: case VK_FORMAT_R16G16B16A16_SINT: case VK_FORMAT_R32_SINT:
    case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32B32_SINT: case VK_FORMAT_R32G32B32A32_SINT:
    case VK_FORMAT_A2B10G10R10_SINT_PACK32:
        return Shader::TexelCodec::NativeSint;
    default:
        return Shader::TexelCodec::Native;
    }
}

/// The plan of a texel buffer descriptor whose bound texture has VkFormat native (vk_format of its NVN format): storage, a storage
/// texel buffer whose accesses declare `declared` (Typeless: untyped); a uniform one's is Typeless. gate: texel codecs on
/// (Profile::support_texel_codecs); without_format: the device reads and writes storage images without a format
/// (shaderStorageImageRead/WriteWithoutFormat), which an untyped access of a format's own view needs. features(VkFormat) -> its
/// bufferFeatures. In order:
///   1. gate off: the format's own view, as before the codecs;
///   2. a typed storage access (every atomic among them): a view of the declared format, the coordinate as it is, no codec;
///   3. the format viewable (kViewFeatures, and without_format for an untyped storage access): its own view, the codec its numeric
///      class (an integer format's texels U32 or S32 at a uniform texel buffer, whose plain declaration is F32);
///   4. D16, D32F and S8: the alias's view, the same bytes;
///   5. a carrier codec whose carrier is viewable: the carrier's view (R8, R16 or R32 UINT), k elements a texel;
///   6. otherwise (X8_D24, D24S8, D32FS8, BC, ASTC, a format with no VkFormat): a 16-byte R32_SFLOAT view of zeros, the plain
///      declaration's F32 texels reading zeros. Never no view on a device without nullDescriptor
template <class Features>
Plan plan(VkFormat native, Shader::ImageFormat declared, bool storage, bool gate, bool without_format, Features&& features) {
    Plan p{};
    if (!gate) {
        p.view = native;
        return p;
    }
    const auto viewable{[&](VkFormat f) { return f != VK_FORMAT_UNDEFINED && (features(f) & kViewFeatures) == kViewFeatures; }};
    if (storage && declared != Shader::ImageFormat::Typeless) {
        p.view = declared_format(declared);
        p.zero = !viewable(p.view);
        return p;
    }
    if (viewable(native) && (!storage || without_format)) {
        p.view = native;
        p.codec = numeric_codec(native);
        return p;
    }
    if (const VkFormat alias{alias_format(native)}; viewable(alias) && (!storage || without_format)) {
        p.view = alias;
        p.codec = numeric_codec(alias);
        return p;
    }
    if (const Shader::TexelCodec codec{carrier_codec(native)}; codec != Shader::TexelCodec::Native) {
        const uint32_t bytes{Shader::TexelCarrierBytes(codec)};
        if (viewable(carrier_format(bytes))) {
            p.view = carrier_format(bytes);
            p.codec = codec;
            p.elements = Shader::TexelCarrierElements(codec);
            p.element_bytes = bytes;
            return p;
        }
    }
    p.view = VK_FORMAT_R32_SFLOAT;
    p.zero = true;
    return p;
}

} // namespace mkwvk::texel_codec
