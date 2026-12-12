// The lantern lights in the picture (rt::kLanterns, vk_rt_di.cpp, shaders/rt_di.comp and rt_di_up.comp, docs/dev/reference/ray-tracing.md, Lantern lights): the pure rules, with no
// Vulkan in them so that gpu/vk/tests/rt/rt_di.cpp can build and run them without the game. Which bits go together, the strength of the term, the size the pass runs at, the rays'
// rules and the status line's text. The shaders have the same arithmetic written the same way.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace mkwvk::rt_di {

constexpr int kBit = 32, kGiBit = 4;   // (rt::mode(): the lantern lights in the picture; and global illumination, whose term they are added to)

/// The lights reach the lit programs through global illumination's added term (rt_gi_spirv.h: `ambient = max(ambient * scale + added, 0)`, times the albedo), which only exists
/// where the lit programs are patched and its passes run: the GI bit. So the lantern bit alone makes no light
inline bool active(int mode) { return (mode & kBit) != 0 && (mode & kGiBit) != 0; }

/// The term's strength. rt_light_radiance (shaders/rt_lights.glsl) is colour * attenuation * max(N . L, 0) / pi, the game's own lamp term before the albedo. The added term of
/// global illumination is in the same units ("the game's whole diffuse ambient, as irradiance over pi, before the albedo", rt_gi_spirv.h): what the lit programs multiply with the
/// albedo and nothing else. A lamp's colour at full attenuation straight on is a pixel of 1.0 over a white surface in the picture, so the term is pi times the sum of the lights'
/// radiances: a white, fully diffuse surface has the light's colour where it faces it. The gain is in the lights' colours (rt_emitters_policy.h kGain). A surface of albedo a gets a
/// times that
constexpr float kInjectScale = 3.14159265f;
/// The term for a pixel from the sum of its lights' rt_light_radiance times their visibility
inline float injected(float radiance_sum) { return radiance_sum * kInjectScale; }
/// What a surface of albedo `albedo` has of the term in the picture before the game's exposure: the lit programs multiply the added term with the albedo
inline float lit(float albedo, float radiance_sum) { return albedo * injected(radiance_sum); }

/// The size the pass is computed at, as a divisor of the scene's size: half, as global illumination's passes are
constexpr int kDiv = 2;
/// The pass's size for a scene's: rounded up, as global illumination's half-size passes are
inline uint32_t size_of(uint32_t scene, int div = kDiv) { return div <= 1 ? scene : (scene + static_cast<uint32_t>(div) - 1) / static_cast<uint32_t>(div); }

/// The shadow rays' rules (the lamp shadows' own: where a ray starts and stops). The start moves out from the surface by kBias + kBiasView per metre from the camera + kBiasRay per
/// metre of the ray, at most kBiasMax; the ray stops short of the light by its radius and kEmitterMargin more, never less than kStop; no ray is longer than kLength
constexpr float kBias = 0.04f, kBiasView = 0.003f, kBiasRay = 0.01f, kBiasMax = 0.6f, kStop = 0.15f, kLength = 100.0f, kEmitterMargin = 0.1f;
/// How far short of a light a shadow ray stops: its radius and the margin (the light sits inside its own housing, which is opaque in the scene), never less than kStop
inline float stop_of(float radius) { return std::max(kStop, radius + kEmitterMargin); }
/// Where the ray starts, for a surface point `view_distance` from the camera and a light `ray_length` away
inline float start_of(float view_distance, float ray_length) { return std::min(kBias + kBiasView * view_distance + kBiasRay * ray_length, kBiasMax); }
/// Where it ends
inline float end_of(float ray_length, float stop) { return std::min(ray_length - stop, kLength); }

/// The rays' instance mask: the solid world, the cut-outs, the characters, the foliage and the casters out of view (rt::kOpaque | kCutout | kSkinned | kFoliage | kCaster). Without
/// opacity micromaps (cuts false) the cut classes would hit as whole triangles, so they go, unless the rays test the cut-outs' baked bits themselves (alpha); a mask that leaves
/// nothing is the solid world and the characters
constexpr uint32_t kMask = 0x01 | 0x02 | 0x04 | 0x10 | 0x80, kCutClasses = 0x02 | 0x10 | 0x08, kSolid = 0x01 | 0x04;
inline uint32_t ray_mask(bool cuts, bool alpha) {
    if (cuts || alpha) return kMask;
    const uint32_t m = kMask & ~kCutClasses;
    return m ? m : kSolid;
}

/// Why a frame has no term from the pass, or null when it has one (the status line's words)
enum class Why : uint8_t { kNone, kNoGi, kNoLights, kNoDevice, kNoPipe, kNoTlas, kNoGrid, kNoImages, kNoViews, kNoBits };
inline const char* why_text(Why w) {
    switch (w) {
    case Why::kNone: return nullptr;
    case Why::kNoGi: return "global illumination made no frame (the game's own picture is shown, or there is no scene)";
    case Why::kNoLights: return "no lights in the grid";
    case Why::kNoDevice: return "the device does not trace";
    case Why::kNoPipe: return "a pipeline was not made";
    case Why::kNoTlas: return "no top level this frame";
    case Why::kNoGrid: return "the light grid's buffer was not made";
    case Why::kNoImages: return "its images were not made";
    case Why::kNoViews: return "no view of the scene's depth";
    case Why::kNoBits: return "the cut-outs' bits are not baked yet";
    }
    return "?";
}

/// The status line (every 600 frames): `vk: rt di: half size (<w>x<h>), <n> lights in the grid; the term was added this frame | was not added this frame (<why>);
/// <a> of <f> frames since the last line had it`
inline std::string status_line(uint32_t width, uint32_t height, uint32_t lights, Why last, uint32_t added_frames, uint32_t frames) {
    char buf[512];
    int at = std::snprintf(buf, sizeof buf, "vk: rt di: half size (%ux%u), %u lights in the grid; ", size_of(width), size_of(height), lights);
    if (const char* why = why_text(last)) at += std::snprintf(buf + at, sizeof buf - static_cast<size_t>(at), "the term was not added this frame (%s)", why);
    else at += std::snprintf(buf + at, sizeof buf - static_cast<size_t>(at), "the term was added this frame");
    std::snprintf(buf + at, sizeof buf - static_cast<size_t>(at), "; %u of %u frames since the last line had it (RX_VK_PASS_TIMING=1 times the pass: rt di)", added_frames, frames);
    return buf;
}

}  // namespace mkwvk::rt_di
