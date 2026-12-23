// RX_VK_VRS=adaptive (vrs_mask.comp + vrs_adaptive.h) game-free unit tests:
// compiles the real GLSL functions cut directly from gpu/vk/shaders/vrs_mask.comp via cuts.toml,
// covering perceptual RGB contrast + 1-px unaveraged L-probes, RGBA8_UNORM fast-attack/slow-decay EMA
// with 1-LSB decay floor, independent X/Y Schmitt triggers, motion reprojection + directional relaxation
// + edge_protect, smooth continuous resolution scaling, monotonic preset ordering, and header/shader parity.
#include "check.h"
#include "vrs_adaptive.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace vrs_shader_cut {

using uint = uint32_t;

struct bvec2 { bool x, y; };
struct bvec3 { bool x, y, z; };

struct vec2 {
    float x = 0.0f, y = 0.0f;
    constexpr vec2() = default;
    constexpr explicit vec2(float s) : x(s), y(s) {}
    constexpr vec2(float a, float b) : x(a), y(b) {}
};

struct vec3 {
    float r = 0.0f, g = 0.0f, b = 0.0f;
    constexpr vec3() = default;
    constexpr explicit vec3(float s) : r(s), g(s), b(s) {}
    constexpr vec3(float x, float y, float z) : r(x), g(y), b(z) {}
};

struct vec4 {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
    constexpr vec4() = default;
    constexpr explicit vec4(float s) : r(s), g(s), b(s), a(s) {}
    constexpr vec4(float x, float y, float z, float w) : r(x), g(y), b(z), a(w) {}
};

inline vec2 operator+(vec2 a, vec2 b) { return {a.x + b.x, a.y + b.y}; }
inline vec2 operator+(vec2 a, float s) { return {a.x + s, a.y + s}; }
inline vec2 operator-(vec2 a, vec2 b) { return {a.x - b.x, a.y - b.y}; }
inline vec2 operator*(vec2 a, vec2 b) { return {a.x * b.x, a.y * b.y}; }
inline vec2 operator/(vec2 a, vec2 b) { return {a.x / b.x, a.y / b.y}; }
inline vec2 operator/(vec2 a, float s) { return {a.x / s, a.y / s}; }

inline vec3 operator+(vec3 a, vec3 b) { return {a.r + b.r, a.g + b.g, a.b + b.b}; }
inline vec3 operator-(vec3 a, vec3 b) { return {a.r - b.r, a.g - b.g, a.b - b.b}; }
inline vec3 operator*(vec3 a, vec3 b) { return {a.r * b.r, a.g * b.g, a.b * b.b}; }
inline vec3 operator/(vec3 a, vec3 b) { return {a.r / b.r, a.g / b.g, a.b / b.b}; }

inline float min(float a, float b) { return a < b ? a : b; }
inline float max(float a, float b) { return a > b ? a : b; }
inline vec3 min(vec3 a, vec3 b) { return {min(a.r, b.r), min(a.g, b.g), min(a.b, b.b)}; }
inline vec3 max(vec3 a, vec3 b) { return {max(a.r, b.r), max(a.g, b.g), max(a.b, b.b)}; }
inline float clamp(float x, float lo, float hi) { return min(max(x, lo), hi); }
inline vec2 clamp(vec2 v, vec2 lo, vec2 hi) { return {clamp(v.x, lo.x, hi.x), clamp(v.y, lo.y, hi.y)}; }
inline float mix(float a, float b, float t) { return a + (b - a) * t; }
inline vec3 mix(vec3 a, vec3 b, bvec3 sel) { return {sel.x ? b.r : a.r, sel.y ? b.g : a.g, sel.z ? b.b : a.b}; }
inline vec2 abs(vec2 v) { return {std::fabs(v.x), std::fabs(v.y)}; }
inline float length(vec2 v) { return std::sqrt(v.x * v.x + v.y * v.y); }
inline float length(vec3 v) { return std::sqrt(v.r * v.r + v.g * v.g + v.b * v.b); }
inline float sqrt(float x) { return std::sqrt(x); }
inline vec3 pow(vec3 a, vec3 b) { return {std::pow(a.r, b.r), std::pow(a.g, b.g), std::pow(a.b, b.b)}; }
inline bvec2 isnan(vec2 v) { return {std::isnan(v.x), std::isnan(v.y)}; }
inline bvec3 isnan(vec3 v) { return {std::isnan(v.r), std::isnan(v.g), std::isnan(v.b)}; }
inline bvec2 isinf(vec2 v) { return {std::isinf(v.x), std::isinf(v.y)}; }
inline bool any(bvec2 v) { return v.x || v.y; }
inline bool all(bvec2 v) { return v.x && v.y; }
inline bvec2 lessThan(vec2 a, vec2 b) { return {a.x < b.x, a.y < b.y}; }
inline bvec3 greaterThan(vec3 a, vec3 b) { return {a.r > b.r, a.g > b.g, a.b > b.b}; }

#include "cut/vrs_mask_math.inc"

} // namespace vrs_shader_cut

using namespace vrs_shader_cut;
namespace hdr = mkwvk::vrs_adaptive;

static float quantize_unorm8(float x) {
    return std::round(std::clamp(x, 0.0f, 1.0f) * 255.0f) / 255.0f;
}

static vec4 quantize_hist(vec4 h) {
    return {quantize_unorm8(h.r), quantize_unorm8(h.g), h.b >= 0.5f ? 1.0f : 0.0f, h.a >= 0.5f ? 1.0f : 0.0f};
}

static vec4 pack_history(float ema_cx, float ema_cy, bool w2, bool h2) {
    return quantize_hist({ema_cx * kHistScale, ema_cy * kHistScale, w2 ? 1.0f : 0.0f, h2 ? 1.0f : 0.0f});
}

static int rate_coarseness(uint code) {
    if (code == kRate2x2) return 2;
    if (code == kRate1x2 || code == kRate2x1) return 1;
    return 0;
}

TEST_CASE("dynamic tile sizing and header/shader constant parity") {
    CHECK(hdr::kRate1x1 == kRate1x1);
    CHECK(hdr::kRate1x2 == kRate1x2);
    CHECK(hdr::kRate2x1 == kRate2x1);
    CHECK(hdr::kRate2x2 == kRate2x2);
    CHECK(hdr::kPresetQuality == kPresetQuality);
    CHECK(hdr::kPresetBalanced == kPresetBalanced);
    CHECK(hdr::kPresetPerformance == kPresetPerformance);
    CHECK(hdr::kFlagHasMotion == kFlagHasMotion);
    CHECK(hdr::kFlagHasPrev == kFlagHasPrev);
    CHECK(hdr::kFlagColorSqrtEncoded == kFlagColorSqrtEncoded);

    const auto g1080_8 = hdr::tile_grid_extent(1920, 1080, 8, 8);
    CHECK(g1080_8.w == 240);
    CHECK(g1080_8.h == 135);
    const auto g1080_16 = hdr::tile_grid_extent(1920, 1080, 16, 16);
    CHECK(g1080_16.w == 120);
    CHECK(g1080_16.h == 68);
    const auto g1800_8 = hdr::tile_grid_extent(2880, 1800, 8, 8);
    CHECK(g1800_8.w == 360);
    CHECK(g1800_8.h == 225);
    const auto g1800_16 = hdr::tile_grid_extent(2880, 1800, 16, 16);
    CHECK(g1800_16.w == 180);
    CHECK(g1800_16.h == 113);
    const auto g0 = hdr::tile_grid_extent(0, 1080, 8, 8);
    CHECK(g0.w == 0);
    CHECK(g0.h == 0);

    CHECK(evaluate_tile_step(0.0f, 0.0f, vec2(0.0f), false, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate2x2);
}

TEST_CASE("perceptual RGB catches stars, isoluminant clouds, 1D edges, sqrt parity, and 1-px stripes") {
    const vec3 a = perceptual_rgb(vec3(std::sqrt(0.4f)), true);
    const vec3 b = perceptual_rgb(vec3(0.4f), false);
    CHECK(std::fabs(a.r - b.r) < 1e-5f);
    CHECK(std::fabs(a.g - b.g) < 1e-5f);
    CHECK(std::fabs(a.b - b.b) < 1e-5f);

    const vec3 bad = perceptual_rgb(vec3(std::numeric_limits<float>::quiet_NaN(), -1.0f,
                                         std::numeric_limits<float>::infinity()), true);
    CHECK(std::isfinite(bad.r));
    CHECK(std::isfinite(bad.g));
    CHECK(std::isfinite(bad.b));
    CHECK(bad.r == 0.0f);
    CHECK(bad.g == 0.0f);
    CHECK(bad.b <= 1.0f);

    const vec3 zero = perceptual_rgb(vec3(0.0f), false);
    CHECK(zero.r == 0.0f);
    CHECK(perceptual_delta(perceptual_rgb(vec3(0.005f), false), perceptual_rgb(vec3(0.02f), false)) > 0.08f);

    // Single bright star on pitch-black night sky stays 1x1 on all presets.
    const vec3 black = perceptual_rgb(vec3(0.0f), false);
    const vec3 star = perceptual_rgb(vec3(0.5f), false);
    vec3 night[16];
    for (vec3& v : night) v = black;
    night[5] = star;
    const vec2 nc = tile_contrast_4x4(night, 0.0f, 0.0f);
    for (uint preset : {kPresetQuality, kPresetBalanced, kPresetPerformance}) {
        CHECK(evaluate_tile_step(nc.x, nc.y, vec2(0.0f), false, false, vec4(0.0f), 1080, preset).out_code == kRate1x1);
    }

    // Isoluminant vertical boundary -> 1x2; horizontal boundary -> 2x1 (verifies exact bit layout in vrs_mask.comp).
    const vec3 red_cloud = perceptual_rgb(vec3(1.0f, 0.0f, 0.0f), false);
    const vec3 blue_sky = perceptual_rgb(vec3(0.0f, 0.20f, 0.964f), false);
    CHECK(perceptual_delta(red_cloud, blue_sky) > 0.30f);

    vec3 sunset[16];
    for (int i = 0; i < 16; i++) sunset[i] = (i % 4 < 2) ? red_cloud : blue_sky;
    const vec2 sc = tile_contrast_4x4(sunset, 0.0f, 0.0f);
    CHECK(evaluate_tile_step(sc.x, sc.y, vec2(0.0f), false, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate1x2);

    vec3 horizon[16];
    for (int i = 0; i < 16; i++) horizon[i] = (i < 8) ? red_cloud : blue_sky;
    const vec2 hc = tile_contrast_4x4(horizon, 0.0f, 0.0f);
    CHECK(evaluate_tile_step(hc.x, hc.y, vec2(0.0f), false, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate2x1);

    // 1-pixel vertical stripe / checkerboard where all 16 2x2 bilinear taps are identical:
    // the unaveraged L-probe (fine_hx / fine_vy) catches the sub-quad contrast and prevents 2x2 coarsening.
    vec3 flat_avg[16];
    const vec3 mid = perceptual_rgb(vec3(0.5f), false);
    for (vec3& v : flat_avg) v = mid;
    const float stripe_d = perceptual_delta(perceptual_rgb(vec3(0.2f), false), perceptual_rgb(vec3(0.8f), false));
    const vec2 vstripe = tile_contrast_4x4(flat_avg, stripe_d, 0.0f);
    CHECK(evaluate_tile_step(vstripe.x, vstripe.y, vec2(0.0f), false, false, vec4(0.0f), 1080, kPresetQuality).out_code == kRate1x2);
    const vec2 checker = tile_contrast_4x4(flat_avg, stripe_d, stripe_d);
    CHECK(evaluate_tile_step(checker.x, checker.y, vec2(0.0f), false, false, vec4(0.0f), 1080, kPresetQuality).out_code == kRate1x1);

    // HDR highlight compression: mild noise between 15.0 and 20.0 linear stays 2x2.
    const vec3 hdr_a = perceptual_rgb(vec3(15.0f), false);
    const vec3 hdr_b = perceptual_rgb(vec3(20.0f), false);
    vec3 hdr_tile[16];
    for (int i = 0; i < 16; i++) hdr_tile[i] = (i & 1) ? hdr_b : hdr_a;
    const vec2 hdrc = tile_contrast_4x4(hdr_tile, 0.0f, 0.0f);
    CHECK(evaluate_tile_step(hdrc.x, hdrc.y, vec2(0.0f), false, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate2x2);

    // Smooth minor-axis anisotropic relaxation (kAnisoRelax = 0.35).
    CHECK(evaluate_tile_step(0.020f, 0.020f, vec2(0.0f), false, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate1x1);
    CHECK(evaluate_tile_step(0.080f, 0.020f, vec2(0.0f), false, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate1x2);
    CHECK(evaluate_tile_step(0.020f, 0.080f, vec2(0.0f), false, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate2x1);
}

TEST_CASE("independent X/Y Schmitt triggers, EMA with 1-LSB decay floor, and history reset prevent shimmer") {
    // Balanced at 1080p: lo = 0.017, hi = 0.025.
    CHECK(evaluate_tile_step(0.021f, 0.021f, vec2(0.0f), false, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate1x1);

    const vec4 coarse_h = pack_history(0.010f, 0.010f, true, true);
    CHECK(evaluate_tile_step(0.021f, 0.021f, vec2(0.0f), false, true, coarse_h, 1080, kPresetBalanced).out_code == kRate2x2);

    const vec4 split_h = pack_history(0.012f, 0.004f, true, true);
    CHECK(evaluate_tile_step(0.040f, 0.004f, vec2(0.0f), false, true, split_h, 1080, kPresetBalanced).out_code == kRate1x2);

    const vec4 low_h = pack_history(0.003f, 0.003f, true, true);
    CHECK(evaluate_tile_step(0.045f, 0.045f, vec2(0.0f), false, true, low_h, 1080, kPresetBalanced).out_code == kRate1x1);

    // Slow-decay holds 1x1 for multiple frames (~7) before relaxing.
    vec4 h = pack_history(0.055f, 0.055f, false, false);
    int held_1x1 = 0;
    for (int f = 0; f < 16; f++) {
        const TileStepOut r = evaluate_tile_step(0.0f, 0.0f, vec2(0.0f), false, true, h, 1080, kPresetBalanced);
        if (r.out_code == kRate1x1) held_1x1++;
        h = quantize_hist(r.out_hist);
    }
    CHECK(held_1x1 >= 5);
    CHECK(held_1x1 <= 10);

    // 8-bit quantization floor check: on Quality at 1080p (lo = 0.0115), a still tile with contrast 0.0105
    // that previously held an edge must decay all the way to 2x2 instead of stalling near 0.0118.
    vec4 qh = pack_history(0.030f, 0.030f, false, false);
    uint final_q = kRate1x1;
    for (int f = 0; f < 30; f++) {
        const TileStepOut r = evaluate_tile_step(0.0105f, 0.0105f, vec2(0.0f), false, true, qh, 1080, kPresetQuality);
        final_q = r.out_code;
        qh = quantize_hist(r.out_hist);
    }
    CHECK(final_q == kRate2x2);

    // Period-2 oscillation immunity around Balanced thresholds.
    vec4 osc_h = pack_history(0.021f, 0.021f, false, false);
    for (int f = 0; f < 12; f++) {
        const float v = (f & 1) ? 0.027f : 0.015f;
        const TileStepOut r = evaluate_tile_step(v, v, vec2(0.0f), false, true, osc_h, 1080, kPresetBalanced);
        CHECK(r.out_code == kRate1x1);
        osc_h = quantize_hist(r.out_hist);
    }

    // History reset (has_prev == false on camera cut) drops stale 1x1 history immediately.
    const vec4 stale_h = pack_history(0.10f, 0.10f, false, false);
    CHECK(evaluate_tile_step(0.003f, 0.003f, vec2(0.0f), false, true, stale_h, 1080, kPresetBalanced).out_code == kRate1x1);
    CHECK(evaluate_tile_step(0.003f, 0.003f, vec2(0.0f), false, false, stale_h, 1080, kPresetBalanced).out_code == kRate2x2);
}

TEST_CASE("motion reprojection sign, directional relaxation, and edge_protect behave accurately") {
    const vec2 uv1 = reproject_prev_uv(vec2(120.0f, 67.0f), vec2(16.0f, -8.0f), vec2(240.0f, 135.0f), vec2(8.0f, 8.0f));
    CHECK(std::fabs(uv1.x - (120.5f / 240.0f + 16.0f / 1920.0f)) < 1e-6f);
    CHECK(std::fabs(uv1.y - (67.5f / 135.0f - 8.0f / 1080.0f)) < 1e-6f);

    const vec2 uv_edge = reproject_prev_uv(vec2(0.0f, 0.0f), vec2(-100.0f, 5000.0f), vec2(240.0f, 135.0f), vec2(8.0f, 8.0f));
    CHECK(uv_edge.x == 0.0f);
    CHECK(uv_edge.y == 1.0f);

    // Non-tile-multiple resolutions have exact 0.0 static drift.
    const vec2 uv_810 = reproject_prev_uv(vec2(90.0f, 90.0f), vec2(0.0f, 0.0f), vec2(180.0f, 102.0f), vec2(8.0f, 8.0f));
    CHECK(std::fabs(uv_810.x - (90.5f / 180.0f)) < 1e-6f);
    CHECK(std::fabs(uv_810.y - (90.5f / 102.0f)) < 1e-6f);

    // Directional motion relaxation on Balanced at 1080p.
    CHECK(evaluate_tile_step(0.023f, 0.023f, vec2(0.0f, 0.0f), true, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate1x1);
    CHECK(evaluate_tile_step(0.023f, 0.023f, vec2(12.0f, 0.0f), true, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate2x1);
    CHECK(evaluate_tile_step(0.023f, 0.023f, vec2(0.0f, 12.0f), true, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate1x2);
    CHECK(evaluate_tile_step(0.023f, 0.023f, vec2(12.0f, 0.0f), false, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate1x1);

    // NaN / sentinel motion ignored safely.
    CHECK(evaluate_tile_step(0.023f, 0.023f, vec2(std::numeric_limits<float>::quiet_NaN(), 0.0f), true, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate1x1);
    CHECK(evaluate_tile_step(0.023f, 0.023f, vec2(20000.0f, 0.0f), true, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate1x1);

    // edge_protect runs on raw contrast before EMA.
    const vec4 low_h = pack_history(0.003f, 0.003f, true, true);
    CHECK(evaluate_tile_step(0.12f, 0.004f, vec2(20.0f, 0.0f), true, true, low_h, 1080, kPresetBalanced).out_code == kRate1x2);

    // Fast motion never refines 2x2 upward.
    const vec4 flat_h = pack_history(0.008f, 0.008f, true, true);
    CHECK(evaluate_tile_step(0.008f, 0.008f, vec2(25.0f, 0.0f), true, true, flat_h, 1080, kPresetBalanced).out_code == kRate2x2);
}

TEST_CASE("smooth continuous resolution scaling and strict monotonic preset ordering") {
    for (int rh : {360, 540, 630, 720, 1080, 1440, 1800, 2160}) {
        CHECK(evaluate_tile_step(0.0f, 0.0f, vec2(0.0f), false, false, vec4(0.0f), rh, kPresetBalanced).out_code == kRate2x2);
    }
    CHECK(std::fabs(resolution_scale(270) - 0.5f) < 1e-5f);
    CHECK(std::fabs(resolution_scale(1080) - 1.0f) < 1e-5f);
    CHECK(std::fabs(resolution_scale(2160) - std::sqrt(kResScaleMax)) < 1e-5f);
    CHECK(resolution_scale(360) < resolution_scale(540));
    CHECK(resolution_scale(540) < resolution_scale(720));
    CHECK(resolution_scale(720) < resolution_scale(1080));
    CHECK(resolution_scale(1080) < resolution_scale(1440));
    CHECK(resolution_scale(1440) < resolution_scale(2160));

    CHECK(evaluate_tile_step(0.016f, 0.016f, vec2(0.0f), false, false, vec4(0.0f), 540, kPresetBalanced).out_code == kRate1x1);
    CHECK(evaluate_tile_step(0.016f, 0.016f, vec2(0.0f), false, false, vec4(0.0f), 720, kPresetBalanced).out_code == kRate1x1);
    CHECK(evaluate_tile_step(0.016f, 0.016f, vec2(0.0f), false, false, vec4(0.0f), 1080, kPresetBalanced).out_code == kRate2x2);

    const PresetParams q = preset_params(kPresetQuality);
    const PresetParams b = preset_params(kPresetBalanced);
    const PresetParams p = preset_params(kPresetPerformance);
    CHECK(q.lo < b.lo);
    CHECK(b.lo < p.lo);
    CHECK(q.hi < b.hi);
    CHECK(b.hi < p.hi);
    CHECK(q.edge_protect < b.edge_protect);
    CHECK(b.edge_protect < p.edge_protect);

    int sep_qb = 0, sep_bp = 0;
    for (float cx : {0.0f, 0.006f, 0.012f, 0.020f, 0.032f, 0.065f, 0.120f}) {
        for (float cy : {0.0f, 0.014f, 0.035f}) {
            for (float sp : {0.0f, 5.0f, 12.0f}) {
                for (int rh : {540, 720, 1080, 1800}) {
                    const int rq = rate_coarseness(evaluate_tile_step(cx, cy, vec2(sp, 0.0f), sp > 0.0f, false, vec4(0.0f), rh, kPresetQuality).out_code);
                    const int rb = rate_coarseness(evaluate_tile_step(cx, cy, vec2(sp, 0.0f), sp > 0.0f, false, vec4(0.0f), rh, kPresetBalanced).out_code);
                    const int rp = rate_coarseness(evaluate_tile_step(cx, cy, vec2(sp, 0.0f), sp > 0.0f, false, vec4(0.0f), rh, kPresetPerformance).out_code);
                    CHECK(rq <= rb);
                    CHECK(rb <= rp);
                    if (rq < rb) sep_qb++;
                    if (rb < rp) sep_bp++;
                }
            }
        }
    }
    CHECK(sep_qb > 0);
    CHECK(sep_bp > 0);
}
