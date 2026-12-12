// The scene's colour as the ray tracing passes take it (docs/dev/reference/ray-tracing.md, "HDR"): the game's B10G11R11, or
// RGBA16F while the scene buffer is one (Native HDR with the hdr system mod's tone map: settings/options.h scene_rgba16f). Both hold the
// same linear light, values past 1 included; the tone map runs after every RT pass. A pass that writes the scene through a
// storage image has one build for each (the shader's SCENE_RGBA16F define, shaders/rt_scene_format.glsl), picked by the
// target's own format each time, so a change of the HDR setting while the game runs takes the other build at the next frame
// and the game's new targets. Nothing of Vulkan here, so that gpu/vk/tests/rt/rt_scene_format.cpp can build and run it without the game.
#pragma once

#include <cstdint>

namespace mkwvk::rt {

/// VkFormat's values for the two (vk_rt.h checks them against Vulkan's)
inline constexpr uint32_t kFormatB10G11R11 = 122;   // (VK_FORMAT_B10G11R11_UFLOAT_PACK32)
inline constexpr uint32_t kFormatRGBA16F = 97;      // (VK_FORMAT_R16G16B16A16_SFLOAT)

/// Which build of a pass takes a colour target of `format`: kSceneB10G11R11, kSceneRGBA16F, or kSceneNone (not the scene's
/// colour: the pass does not run). RGBA16F is the scene's only while the scene buffer is one (`rgba16f_scene`): the game draws
/// other RGBA16F targets, and the host's flag and the game's targets change a frame apart when the HDR setting does
enum SceneFormat : int { kSceneNone = -1, kSceneB10G11R11 = 0, kSceneRGBA16F = 1 };
inline SceneFormat scene_format_of(uint32_t format, bool rgba16f_scene) {
    if (format == kFormatB10G11R11) return kSceneB10G11R11;
    if (format == kFormatRGBA16F && rgba16f_scene) return kSceneRGBA16F;
    return kSceneNone;
}

}  // namespace mkwvk::rt
