// SPDX-License-Identifier: GPL-3.0-or-later
// Dispatch limits and live settings for the actor turf population pass.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace mkwvk::sim_turf_population {

// Blade counts, offsets, end ring, and total demand in turf_population.comp.
inline constexpr uint32_t ring_capacity = 8192;
inline constexpr uint64_t ring_bytes = (ring_capacity * 2 + 2) * sizeof(uint32_t);
inline constexpr uint32_t max_blades_per_patch = 150;
inline constexpr int default_density = 55;
inline constexpr int default_reach = 41;
inline constexpr int default_fade_start = 0;
inline constexpr int max_reach = 100;
inline constexpr int max_fade_start = 43;
inline constexpr float base_fade_power = 1.25f;
inline constexpr float reference_patch_pitch = 0.25f;

// Density is a per-patch blade budget tuned for Hyrule Field's 0.25-unit patch pitch
// (where each 32*pitch tile covers 8x8 world units). Because footprint normalization in
// turf_population.comp is relative to each atlas's own midpoint radius, finer atlases
// (such as Market_Child's 0.125-unit pitch, 4x4 tiles) pack (0.25 / pitch)^2 as many
// patches per unit area at the same per-patch quota, exploding pool size and overdraw.
// Scale the per-patch quota down by area ratio when pitch < 0.25 so world-space blade
// density stays consistent across areas without inflating coarser atlases.
inline uint32_t pitch_scaled_quota(int density, float pitch, bool valid_pitch) {
    // Off (0) or negative values must stay disabled.
    if (density <= 0) return 0;
    // Do not scale up coarser atlases or when pitch metadata is invalid.
    if (!valid_pitch || pitch >= reference_patch_pitch) return static_cast<uint32_t>(density);
    // Scale by squared pitch ratio (patch area ratio), preserving at least 1 blade when enabled.
    const float ratio = pitch / reference_patch_pitch;
    return std::max(1u, static_cast<uint32_t>(std::lround(static_cast<float>(density) * ratio * ratio)));
}

struct Settings {
    int density, reach;
    int fade_start = default_fade_start;
};

struct Preset {
    const char* name;
    Settings settings;
};

inline constexpr Settings default_settings{default_density, default_reach};
inline constexpr std::array presets{
    Preset{"Off", {0, 0}},       // Off only sets density.
    Preset{"Low", {30, 20, 0}},
    Preset{"Default", default_settings},
    Preset{"High", {150, 50, 20}},
    Preset{"Max", {max_blades_per_patch, max_reach, max_fade_start}},
};
inline constexpr int preset_count = static_cast<int>(presets.size());
inline constexpr int custom_preset = -1;
inline constexpr int default_preset = 2;

constexpr Settings preset_settings(int preset, Settings current) {
    const Settings chosen = presets[preset].settings;
    return chosen.reach == 0 ? Settings{chosen.density, current.reach, current.fade_start} : chosen;
}

constexpr int matching_preset(Settings current) {
    for (int i = 0; i < preset_count; ++i) {
        const Settings chosen = preset_settings(i, current);
        if (current.density == chosen.density && current.reach == chosen.reach &&
            current.fade_start == chosen.fade_start) return i;
    }
    return custom_preset;
}

constexpr int step_preset(int current, int direction) {
    if (current == custom_preset) return direction < 0 ? preset_count - 1 : 0;
    return (current + direction + preset_count) % preset_count;
}

// Publish the sliders together and use the same value to identify workgroup samples for this curve.
constexpr uint32_t pack_settings(Settings value) {
    static_assert(max_blades_per_patch <= 255 && max_reach <= 255 && max_fade_start <= 255);
    return (static_cast<uint32_t>(value.density) << 16) |
           (static_cast<uint32_t>(value.reach) << 8) | static_cast<uint32_t>(value.fade_start);
}

constexpr Settings unpack_settings(uint32_t key) {
    return {static_cast<int>(key >> 16), static_cast<int>((key >> 8) & 0xff), static_cast<int>(key & 0xff)};
}

inline std::atomic<uint32_t> settings_key{pack_settings(default_settings)};

// Where the grass is (#4375): one circle of it, to the reach, round Link while the camera is within link_near of him,
// the farthest the game's own camera parameters let a player camera go (about 4 in play), so ordinary play is as #2772
// had it at any Distance; round the camera from link_far, so a camera away from him (a fly-over, a free or photo
// camera) has the grass in front of it. Between, apart measured across the ground, both circles, Link's at this share
// of its density and the camera's at the rest: one circle sliding from him to the camera would cover neither where the
// reach is under half the way between them. The two shares together never draw more than the fuller of the two circles.
inline constexpr float link_near = 10.0f;
inline constexpr float link_far = 20.0f;
inline float centre_link_weight(float camera_x, float camera_z, float link_x, float link_z) {
    const float apart = std::hypot(camera_x - link_x, camera_z - link_z);
    if (!(apart < link_far)) return 0.0f;  // (and a value no place has)
    if (apart <= link_near) return 1.0f;
    const float t = (link_far - apart) / (link_far - link_near);
    return t * t * (3.0f - 2.0f * t);
}
// The one point the rings (the order a full list is cut in) and the game's own range term (the list's first words:
// sim_turf_terrain.h SetTurfRangeOrigin) are measured from: it goes from Link to the camera with the shares, never
// jumping.
inline std::array<float, 3> turf_centre(const std::array<float, 3>& camera, const std::array<float, 3>& link,
                                        float link_weight) {
    std::array<float, 3> centre{};
    // (exact at both ends)
    for (size_t i = 0; i < centre.size(); ++i) centre[i] = std::lerp(camera[i], link[i], link_weight);
    return centre;
}

constexpr float applied_fade_power(uint32_t automatic_power) {
    return base_fade_power + static_cast<float>(automatic_power - 1);
}

struct Limits {
    uint32_t blade_list;
    uint32_t first_pool;
    uint32_t second_pool;

    // A candidate may land in either pool. Charge it to both before admitting the ring.
    [[nodiscard]] constexpr uint32_t capacity() const {
        return std::min({blade_list, first_pool, second_pool});
    }
};

struct AutoFade {
    uint32_t key = 0;
    uint32_t power = 1;
    uint32_t trigger_groups = 0;
    uint64_t changed_frame = 0;

    uint32_t begin(uint32_t controls, uint64_t frame) {
        if (key != controls) {
            key = controls;
            power = 1;
            trigger_groups = 0;
            changed_frame = frame;
        }
        return power;
    }

    void observe(uint32_t controls, uint32_t applied, uint64_t frame, uint32_t groups, uint32_t limit) {
        if (!controls || controls != key || applied != power || frame < changed_frame) return;
        if (groups > limit && power < 64) {
            if (power == 1) trigger_groups = groups;
            power = std::min(64u, power + std::max(1u, power / 2));
            changed_frame = frame;
        }
    }
};

} // namespace mkwvk::sim_turf_population
