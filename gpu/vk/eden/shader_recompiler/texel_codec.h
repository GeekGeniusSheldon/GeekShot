// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) Texel codecs (reports/2026-11-14-texel-formats-design.md section 4): a texel buffer whose format the GPU cannot view as
// a texel buffer (MoltenVK 1.4.2 on Apple GPUs: the 3 x 8-bit and 3 x 32-bit formats and the 16-bit packed ones) is read and written
// through an R8, R16 or R32_UINT view of the same bytes, its carrier, with the format's decode and encode in the shader. What the
// SPIR-V back end (RuntimeInfo::texel_codecs) and the renderer's answers and views (gpu/vk/texel_codec.h) share. Each codec gives
// what a view of the format itself gives under Vulkan's rules: the conversion to RGBA (a missing alpha is 1), the fixed-point
// conversions and the formats' bit layouts. Decode and encode are integer operations alone, the normalized decodes through
// tables of the exact floats (UnormFloatBits), so a fast-math compile of the shader changes nothing.
#pragma once

#include "common/common_types.h"

namespace Shader {

enum class TexelCodec : u8 {
    Native = 0,       ///< the bound format's own view: the SPIR-V as without codecs (a texture buffer's texels F32)
    NativeUint = 1,   ///< the bound format's own view, an unsigned integer format: a texture buffer's texels U32
    NativeSint = 2,   ///< the bound format's own view, a signed integer format: a texture buffer's texels S32
    Rgb32Float = 3,   ///< R32G32B32_SFLOAT through R32_UINT, 3 elements a texel
    Rgb8Unorm = 4,    ///< R8G8B8_UNORM through R8_UINT, 3 elements a texel
    Rgb8Snorm = 5,    ///< R8G8B8_SNORM
    Rgb8Uint = 6,     ///< R8G8B8_UINT
    Rgb8Sint = 7,     ///< R8G8B8_SINT
    R5G6B5 = 8,       ///< R5G6B5_UNORM_PACK16 through R16_UINT, 1 element a texel
    B5G6R5 = 9,       ///< B5G6R5_UNORM_PACK16
    A1R5G5B5 = 10,    ///< A1R5G5B5_UNORM_PACK16
    B5G5R5A1 = 11,    ///< B5G5R5A1_UNORM_PACK16
    A4B4G4R4 = 12,    ///< A4B4G4R4_UNORM_PACK16
    Count,            ///< (13 and on: free, for the NVN formats with no VkFormat yet: RGB32UI/I, RGB16*)
};

/// Whether the texels are read and written through a carrier view (not the bound format's own)
constexpr bool IsTexelCarrierCodec(TexelCodec codec) {
    return codec >= TexelCodec::Rgb32Float && codec < TexelCodec::Count;
}

/// The carrier's elements a texel (0: not a carrier codec)
constexpr u32 TexelCarrierElements(TexelCodec codec) {
    switch (codec) {
    case TexelCodec::Rgb32Float:
    case TexelCodec::Rgb8Unorm:
    case TexelCodec::Rgb8Snorm:
    case TexelCodec::Rgb8Uint:
    case TexelCodec::Rgb8Sint:
        return 3;
    case TexelCodec::R5G6B5:
    case TexelCodec::B5G6R5:
    case TexelCodec::A1R5G5B5:
    case TexelCodec::B5G5R5A1:
    case TexelCodec::A4B4G4R4:
        return 1;
    default:
        return 0;
    }
}

/// The bytes of one carrier element: 1 (R8_UINT), 2 (R16_UINT) or 4 (R32_UINT); 0: not a carrier codec
constexpr u32 TexelCarrierBytes(TexelCodec codec) {
    switch (codec) {
    case TexelCodec::Rgb32Float:
        return 4;
    case TexelCodec::Rgb8Unorm:
    case TexelCodec::Rgb8Snorm:
    case TexelCodec::Rgb8Uint:
    case TexelCodec::Rgb8Sint:
        return 1;
    case TexelCodec::R5G6B5:
    case TexelCodec::B5G6R5:
    case TexelCodec::A1R5G5B5:
    case TexelCodec::B5G5R5A1:
    case TexelCodec::A4B4G4R4:
        return 2;
    default:
        return 0;
    }
}

/// The codec's name in the SPIR-V's function names (texel_decode_<name>, texel_encode_<name>)
constexpr const char* TexelCodecName(TexelCodec codec) {
    switch (codec) {
    case TexelCodec::Native: return "native";
    case TexelCodec::NativeUint: return "native_uint";
    case TexelCodec::NativeSint: return "native_sint";
    case TexelCodec::Rgb32Float: return "rgb32_float";
    case TexelCodec::Rgb8Unorm: return "rgb8_unorm";
    case TexelCodec::Rgb8Snorm: return "rgb8_snorm";
    case TexelCodec::Rgb8Uint: return "rgb8_uint";
    case TexelCodec::Rgb8Sint: return "rgb8_sint";
    case TexelCodec::R5G6B5: return "r5g6b5";
    case TexelCodec::B5G6R5: return "b5g6r5";
    case TexelCodec::A1R5G5B5: return "a1r5g5b5";
    case TexelCodec::B5G5R5A1: return "b5g5r5a1";
    case TexelCodec::A4B4G4R4: return "a4b4g4r4";
    default: return "unknown";
    }
}

/// The bits of the float nearest c / max (0 <= c <= max, max odd and below 2^16), worked out in integers: a normalized
/// component's decode, as the tables in the shader hold it. (max odd: c / max is never halfway between two floats)
constexpr u32 UnormFloatBits(u32 c, u32 max) {
    if (c == 0) {
        return 0;
    }
    if (c >= max) {
        return 0x3f800000u;
    }
    int e = -1;   // (2^e <= c / max < 2^(e + 1))
    while ((u64{c} << -e) < max) {
        --e;
    }
    const u64 num{u64{c} << (23 - e)};
    u64 q{num / max};
    if (2 * (num % max) > max) {
        ++q;
    }
    if (q == (u64{1} << 24)) {
        q >>= 1;
        ++e;
    }
    return static_cast<u32>(e + 127) << 23 | static_cast<u32>(q & 0x7fffffu);
}

/// The bits of max(c / 127, -1) for the 8-bit two's complement code c (0 .. 255): an 8-bit signed normalized decode
constexpr u32 SnormFloatBits(u32 code) {
    const int s{static_cast<int>(code & 0xffu) - ((code & 0x80u) ? 256 : 0)};
    if (s <= -127) {
        return 0xbf800000u;
    }
    return s < 0 ? (0x80000000u | UnormFloatBits(static_cast<u32>(-s), 127)) : UnormFloatBits(static_cast<u32>(s), 127);
}

} // namespace Shader
