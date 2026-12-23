// (RX_VK_VRS=adaptive) Shared push-constant layout, flag/preset IDs, tile grid sizing, and pass-cache helper
// for the content-adaptive compute VRS mask (gpu/vk/shaders/vrs_mask.comp). Shader math itself lives solely in
// vrs_mask.comp and is cut directly into gpu/vk/tests/draw/vrs_adaptive.cpp via cuts.toml.
#pragma once

#include <cstdint>

namespace mkwvk::vrs_adaptive {

// Vulkan VK_KHR_fragment_shading_rate R8_UINT encoding: (log2(w) << 2) | log2(h).
constexpr uint8_t kRate1x1 = 0u;
constexpr uint8_t kRate1x2 = 1u;
constexpr uint8_t kRate2x1 = 4u;
constexpr uint8_t kRate2x2 = 5u;

// Adaptive presets (strict monotonic coarseness: quality <= balanced <= performance).
constexpr uint32_t kPresetQuality = 0u;
constexpr uint32_t kPresetBalanced = 1u;
constexpr uint32_t kPresetPerformance = 2u;

// Push-constant flags shared between vk_draw.cpp and shaders/vrs_mask.comp.
constexpr uint32_t kFlagHasMotion = 1u << 0;
constexpr uint32_t kFlagHasPrev = 1u << 1;
constexpr uint32_t kFlagColorSqrtEncoded = 1u << 2;   // scene colour is sqrt-encoded (FSR 3.1 / LDR temporal / dlss=0)
constexpr uint32_t kMaxFocalEllipses = 4u;

struct PushConstants {
    int32_t render_w = 0;
    int32_t render_h = 0;
    int32_t input_w = 0;
    int32_t input_h = 0;
    int32_t tile_w = 0;
    int32_t tile_h = 0;
    int32_t grid_w = 0;
    int32_t grid_h = 0;
    uint32_t flags = 0;
    uint32_t preset = kPresetBalanced;
    uint32_t focal_count = 0;
    uint32_t focal_pad = 0;
    float focal[kMaxFocalEllipses][4]{}; // (u, v, rx, ry) normalized screen UV
};
static_assert(sizeof(PushConstants) == 112, "vrs_mask.comp push constant layout mismatch");
static_assert(sizeof(PushConstants) <= 128, "vrs_mask.comp push constants must fit guaranteed 128 B limit");

struct GridExtent {
    uint32_t w = 0;
    uint32_t h = 0;
};

inline GridExtent tile_grid_extent(uint32_t render_w, uint32_t render_h, uint32_t tile_w, uint32_t tile_h) {
    if (!render_w || !render_h || !tile_w || !tile_h) return {0u, 0u};
    return {(render_w + tile_w - 1u) / tile_w, (render_h + tile_h - 1u) / tile_h};
}

inline bool pass_cache_hit(uint64_t cache_frame, uint64_t cache_epoch, bool writes_scene,
                           bool post_bloom_learned, uint64_t frame, uint64_t epoch,
                           int color_count, bool sampled_empty) {
    if (cache_frame != frame || cache_epoch != epoch) return false;
    return writes_scene || post_bloom_learned || (color_count == 0 && sampled_empty);
}

// Maps menu variable_rate_shading (0=Off, 1=Quality, 2=Balanced, 3=Performance, 4=Fixed focal)
// to renderer VRS mode (0=Off, 5=foveated, 6=adaptive). Clamps to 0 after device creation if caps fail.
inline int mode_from_setting(int32_t setting, bool device_created, bool caps_ok) {
    if (device_created && !caps_ok) return 0;
    if (setting == 4) return 5;
    return (setting >= 1 && setting <= 3) ? 6 : 0;
}

inline int preset_from_setting(int32_t setting) {
    return (setting >= 1 && setting <= 3) ? (setting - 1) : 1;
}

// Consumes a monotonic focal camera-cut generation once per adaptive dispatch so cuts on earlier non-dispatching
// submissions in the same frame are never lost and stale/repeated generations never re-reset history.
inline bool consume_focal_cut(bool have_focal, uint64_t cut_gen, uint64_t& last_cut_gen) {
    if (!have_focal || cut_gen <= last_cut_gen) return false;
    last_cut_gen = cut_gen;
    return true;
}

} // namespace mkwvk::vrs_adaptive
