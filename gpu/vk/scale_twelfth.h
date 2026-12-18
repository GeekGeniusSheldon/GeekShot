// Pure runtime render-scale math in exact twelfths of output resolution (0 = Dynamic/Auto, 4..=12 = 33%..=100%).
// Zero legacy .ini/.toml IDs live in C++; external persistence translation is isolated in Rust upscaler_legacy_codec.rs.
#pragma once

#include <cstdint>

namespace mkwvk::scale_twelfth {

/// Render scale in exact twelfths of output resolution:
/// 0 = Dynamic (Auto / host DRS), 4..=12 = fixed 33%..=100% (twelfth / 12 per axis).
using ScaleTwelfth = uint8_t;

constexpr ScaleTwelfth kTwelfthDynamic      = 0;
constexpr ScaleTwelfth kMinTwelfth          = 4;   // 33% (4/12)
constexpr ScaleTwelfth kMaxTwelfth          = 12;  // 100% (12/12)
constexpr ScaleTwelfth kDefaultFixedTwelfth = 8;   // 67% (8/12)

constexpr bool is_fixed_twelfth(int twelfth) { return twelfth >= kMinTwelfth && twelfth <= kMaxTwelfth; }
constexpr bool is_valid_twelfth(int twelfth) { return twelfth == kTwelfthDynamic || is_fixed_twelfth(twelfth); }

/// Exact rounded display percent for a twelfth: {4:33, 5:42, 6:50, 7:58, 8:67, 9:75, 10:83, 11:92, 12:100}; 0 otherwise.
constexpr int percent_of_twelfth(int twelfth) { return is_fixed_twelfth(twelfth) ? (twelfth * 100 + 6) / 12 : 0; }

/// Exact 1/10000 render scale for a twelfth: {4:3333, 5:4167, ..., 12:10000}; 0 otherwise.
constexpr int scale_ten_thousandths(int twelfth) { return is_fixed_twelfth(twelfth) ? (twelfth * 10000 + 6) / 12 : 0; }

/// Render size in pixels for twelfth (both axes rounded up, matching share_size and tests/test_dlss_checks.cpp).
inline void size_of_twelfth(uint32_t ow, uint32_t oh, int twelfth, uint32_t& w, uint32_t& h) {
    if (!is_fixed_twelfth(twelfth)) {
        w = h = 0;
        return;
    }
    w = (ow * (uint32_t)twelfth + 11u) / 12u;
    h = (oh * (uint32_t)twelfth + 11u) / 12u;
}

/// drs_min_scale option (0..=5) -> twelfth (4..=9); out-of-range -> 6 (50% default).
constexpr ScaleTwelfth drs_min_twelfth_from_option(int option) {
    return (option >= 0 && option <= 5) ? (ScaleTwelfth)(option + kMinTwelfth) : (ScaleTwelfth)6;
}

} // namespace mkwvk::scale_twelfth
