// The coat's block (coat_spirv.h) from the game's scene block, and its noise. Nothing of Vulkan here: tests/coat/coat_view.cpp runs it alone.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "coat_spirv.h"

namespace coat_view {

constexpr uint32_t kSceneWords = 0x130 / 4;   // (what is read of the vertex stage's uniform buffer 3: vk_rt.h View has its layout)
constexpr int kFades = 8;                     // (a variant drawn with for the first time comes in over this many steps)

/// The block for a camera: the scene block's first words `c` (world to view at 0, the projection at 0x70, both row major, the picture's
/// size at 0x120), the shelter map's corner, base height and side in metres (0: no map). False: not a plain perspective view of a
/// width x height picture, and b is left alone
inline bool block_of(const float (&c)[kSceneWords], uint32_t width, uint32_t height, const float (&corner)[3], float side, float amount,
                     const float (&colour)[3], coat_spirv::Block& b) {
    const float* view = c;
    const float* proj = c + 0x70 / 4;
    if (c[0x120 / 4] != static_cast<float>(width) || c[0x124 / 4] != static_cast<float>(height)) return false;
    if (proj[12] != 0.0f || proj[13] != 0.0f || proj[14] != -1.0f || proj[15] != 0.0f || !(proj[0] != 0.0f) || !(proj[5] != 0.0f)) return false;
    // (v along the view: view space (x, y, -v), x = v (ndc.x + P02) / P00 and y so; ndc = 2 x / width - 1, 1 - 2 y / height)
    const float ax = 2.0f / (static_cast<float>(width) * proj[0]), ay = -2.0f / (static_cast<float>(height) * proj[5]);
    const float x0 = (proj[2] - 1.0f) / proj[0], y0 = (proj[6] + 1.0f) / proj[5];
    coat_spirv::Block out{};
    for (int i = 0; i < 3; i++) {
        const float r = view[i], u = view[4 + i], back = view[8 + i];
        out.across[i] = r * ax, out.down[i] = u * ay, out.corner[i] = r * x0 + u * y0 - back;
        // (the eye: minus the turned-back last column)
        out.eye[i] = -(r * view[3] + u * view[7] + back * view[11]) - corner[i];
        out.colour[i] = colour[i];
    }
    out.colour[3] = 0.2126f * colour[0] + 0.7152f * colour[1] + 0.0722f * colour[2];
    out.across[3] = side > 0.0f ? 1.0f / side : 0.0f, out.corner[3] = amount;
    float all[sizeof out / 4];
    std::memcpy(all, &out, sizeof out);
    if (!std::all_of(std::begin(all), std::end(all), [](float v) { return std::isfinite(v); })) return false;
    b = out;
    return true;
}

/// The blocks' slots, a ring of kSlots: which one the next camera's block is written into. used: the timeline value the last recording
/// that read a slot completes at (0 never read), done: what the timeline has reached. The first slot after `last` that the GPU has
/// read for the last time; n when it has none (the draws on their way still read them all)
inline uint32_t free_slot(const uint64_t* used, uint32_t n, uint32_t last, uint64_t done) {
    for (uint32_t i = 1; i <= n; i++)
        if (const uint32_t slot = (last + i) % n; used[slot] <= done) return slot;
    return n;
}

/// A tileable value noise, side x side RGBA8 (a power of two), with its mips after it: `cells` of it across, and four times as many of
/// a smaller one in it. r the value, g and b its slope along x and z (0.5 none)
inline std::vector<uint8_t> noise(uint32_t side, uint32_t cells) {
    const auto at = [](uint32_t cells, uint32_t x, uint32_t y) {
        uint32_t h = (x % cells) * 0x8da6b343u ^ (y % cells) * 0xd8163841u ^ 0x9e3779b9u;
        h = (h ^ h >> 15) * 0x2c1b3c6du, h = (h ^ h >> 12) * 0x297a2d39u, h ^= h >> 15;
        return static_cast<float>(h & 0xffff) / 65535.0f;
    };
    std::vector<uint8_t> out;
    std::vector<float> level(static_cast<size_t>(side) * side * 4);
    for (uint32_t y = 0; y < side; y++)
        for (uint32_t x = 0; x < side; x++) {
            float* p = &level[(static_cast<size_t>(y) * side + x) * 4];
            p[0] = 0.0f, p[1] = p[2] = 0.5f, p[3] = 1.0f;
            for (const uint32_t n : {cells, cells * 4}) {
                const float share = n == cells ? 0.65f : 0.35f;
                const float fx = (static_cast<float>(x) + 0.5f) * static_cast<float>(n) / static_cast<float>(side);
                const float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(n) / static_cast<float>(side);
                const uint32_t ix = static_cast<uint32_t>(fx), iy = static_cast<uint32_t>(fy);
                const float tx = fx - static_cast<float>(ix), ty = fy - static_cast<float>(iy);
                const float ux = tx * tx * (3 - 2 * tx), uy = ty * ty * (3 - 2 * ty), dx = 6 * tx * (1 - tx), dy = 6 * ty * (1 - ty);
                const float a = at(n, ix, iy), b = at(n, ix + 1, iy), c = at(n, ix, iy + 1), d = at(n, ix + 1, iy + 1), k = a - b - c + d;
                p[0] += share * (a + (b - a) * ux + (c - a) * uy + k * ux * uy);
                p[1] += share * dx * (b - a + k * uy) / 3.0f, p[2] += share * dy * (c - a + k * ux) / 3.0f;
            }
        }
    for (uint32_t s = side;;) {
        for (const float v : level) out.push_back(static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)));
        if (s == 1) return out;
        const uint32_t half = s / 2;
        std::vector<float> next(static_cast<size_t>(half) * half * 4);
        for (uint32_t y = 0; y < half; y++)
            for (uint32_t x = 0; x < half; x++)
                for (uint32_t c = 0; c < 4; c++) {
                    const auto v = [&](uint32_t px, uint32_t py) { return level[(static_cast<size_t>(py) * s + px) * 4 + c]; };
                    next[(static_cast<size_t>(y) * half + x) * 4 + c] = 0.25f * (v(2 * x, 2 * y) + v(2 * x + 1, 2 * y) + v(2 * x, 2 * y + 1) + v(2 * x + 1, 2 * y + 1));
                }
        level = std::move(next), s = half;
    }
}

}   // namespace coat_view
