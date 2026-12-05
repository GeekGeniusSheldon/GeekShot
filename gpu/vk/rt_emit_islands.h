// A draw's triangles split into islands (vk_rt_emitters.cpp, vk_rt_emit.cpp; from #1151's rt_emit_islands.h, GPL, without the patches and triangle lists of its path mode): a glowing lit
// draw is often one batched mesh with several panes in it (a hall's windows are one draw), so a rule by the whole draw's bounds never fits. Triangles that share a vertex place (to a
// millimetre) are one island; islands whose boxes lie close together are grouped into one shape (a window of several fields is one pane); each shape has its surface (area, winding
// normal sum, centroid) and its bounds. Pure, with no Vulkan in it: tests/test_rt_panes.py builds and runs it (tests/test_rt_panes.cpp).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <unordered_map>
#include <vector>

#include "rt_emitters_policy.h"

namespace mkwvk::rt_emitters {

constexpr float kWeld = 0.001f;         // (metres: vertices closer than this are one place)
constexpr uint32_t kIslandsMax = 64;    // (shapes a draw gives; the rest are left out)
constexpr float kIslandGap = 0.25f;     // (islands whose boxes are within this times the larger one's half-diagonal of each other are one shape)

inline uint64_t weld_key(const float p[3]) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (int i = 0; i < 3; i++) {
        const uint64_t q = static_cast<uint64_t>(static_cast<int64_t>(std::llround(static_cast<double>(p[i]) / kWeld)));
        h = (h ^ q) * 0x100000001b3ull;
        h ^= h >> 31;
    }
    return h;
}

/// The island of each triangle of `world` (nine floats each, in the world), numbered by the first triangle that has it; returns how many
inline uint32_t split_islands(const std::vector<float>& world, std::vector<uint32_t>& island_of) {
    const size_t tris = world.size() / 9;
    island_of.assign(tris, 0);
    std::vector<uint32_t> parent(tris * 3);
    std::iota(parent.begin(), parent.end(), 0u);
    const auto find = [&](uint32_t x) {
        while (parent[x] != x) x = parent[x] = parent[parent[x]];
        return x;
    };
    std::unordered_map<uint64_t, uint32_t> at;
    for (size_t v = 0; v < tris * 3; v++) {
        const auto it = at.emplace(weld_key(&world[v * 3]), static_cast<uint32_t>(v));
        if (!it.second) parent[find(static_cast<uint32_t>(v))] = find(it.first->second);
    }
    for (size_t t = 0; t < tris; t++) {   // (the three vertices of a triangle are one island)
        parent[find(static_cast<uint32_t>(t * 3 + 1))] = find(static_cast<uint32_t>(t * 3));
        parent[find(static_cast<uint32_t>(t * 3 + 2))] = find(static_cast<uint32_t>(t * 3));
    }
    std::unordered_map<uint32_t, uint32_t> number;
    for (size_t t = 0; t < tris; t++) {
        const uint32_t root = find(static_cast<uint32_t>(t * 3));
        island_of[t] = number.emplace(root, static_cast<uint32_t>(number.size())).first->second;
    }
    return static_cast<uint32_t>(number.size());
}

/// The shapes of a draw's islands (at most kIslandsMax), grouped: islands whose boxes lie within `gap` times the larger one's half-diagonal of each other are ONE shape. `gap` 0: no
/// grouping. Each shape has its surface by the winding `ccw` (the area, the area-weighted normal sum and the centroid of all its triangles: a closed group's normals cancel, a window's add
/// up) and its bounds (the box's centre and the farthest vertex from it), and the number of islands it holds. The colour and view flag are the caller's
inline std::vector<PaneDraw> island_shapes(const std::vector<float>& world, bool ccw, float gap = kIslandGap) {
    std::vector<uint32_t> island_of;
    const uint32_t n = split_islands(world, island_of);
    std::vector<std::array<float, 6>> ibox(n, {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f});
    for (size_t t = 0; t < island_of.size(); t++)
        for (int k = 0; k < 9; k++) {
            auto& b = ibox[island_of[t]];
            b[static_cast<size_t>(k % 3)] = std::min(b[static_cast<size_t>(k % 3)], world[t * 9 + static_cast<size_t>(k)]);
            b[static_cast<size_t>(3 + k % 3)] = std::max(b[static_cast<size_t>(3 + k % 3)], world[t * 9 + static_cast<size_t>(k)]);
        }
    // (the groups: a union of islands that touch, by their boxes; the pairs are tried for up to 256 islands)
    std::vector<uint32_t> group(n);
    std::iota(group.begin(), group.end(), 0u);
    const auto root = [&](uint32_t x) {
        while (group[x] != x) x = group[x] = group[group[x]];
        return x;
    };
    if (gap > 0.0f && n > 1 && n <= 256) {
        const auto half = [&](const std::array<float, 6>& b) {
            return 0.5f * std::sqrt((b[3] - b[0]) * (b[3] - b[0]) + (b[4] - b[1]) * (b[4] - b[1]) + (b[5] - b[2]) * (b[5] - b[2]));
        };
        for (uint32_t i = 0; i < n; i++)
            for (uint32_t j = i + 1; j < n; j++) {
                float d2 = 0;
                for (size_t k = 0; k < 3; k++) {
                    const float g = std::max({ibox[i][k] - ibox[j][k + 3], ibox[j][k] - ibox[i][k + 3], 0.0f});
                    d2 += g * g;
                }
                const float reach = gap * std::max(half(ibox[i]), half(ibox[j]));
                if (d2 <= reach * reach) group[root(i)] = root(j);
            }
    }
    std::unordered_map<uint32_t, uint32_t> number;   // (a group's root -> its shape's index, by the first island that has it)
    std::vector<uint32_t> shape_of(n);
    for (uint32_t i = 0; i < n; i++) shape_of[i] = number.emplace(root(i), static_cast<uint32_t>(number.size())).first->second;
    std::vector<PaneDraw> out(std::min<size_t>(number.size(), kIslandsMax));
    std::vector<std::array<float, 6>> box(out.size(), {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f});
    std::vector<uint32_t> pieces(out.size(), 0);
    for (uint32_t i = 0; i < n; i++)
        if (shape_of[i] < out.size()) pieces[shape_of[i]]++;
    for (PaneDraw& d : out) d.surface.ccw = ccw;
    for (size_t t = 0; t < island_of.size(); t++) {
        const uint32_t i = shape_of[island_of[t]];
        if (i >= out.size()) continue;
        const float* v = &world[t * 9];
        out[i].surface.add(v, v + 3, v + 6);
        for (int k = 0; k < 9; k++) {
            box[i][static_cast<size_t>(k % 3)] = std::min(box[i][static_cast<size_t>(k % 3)], v[k]);
            box[i][static_cast<size_t>(3 + k % 3)] = std::max(box[i][static_cast<size_t>(3 + k % 3)], v[k]);
        }
    }
    for (size_t i = 0; i < out.size(); i++) {
        out[i].surface.finish();
        out[i].pieces = pieces[i];
        for (int k = 0; k < 3; k++) out[i].bound_centre[k] = 0.5f * (box[i][static_cast<size_t>(k)] + box[i][static_cast<size_t>(3 + k)]);
    }
    for (size_t t = 0; t < island_of.size(); t++) {
        const uint32_t i = shape_of[island_of[t]];
        if (i >= out.size()) continue;
        for (int k = 0; k < 3; k++) {
            const float* p = &world[t * 9 + static_cast<size_t>(k) * 3];
            const float dx = p[0] - out[i].bound_centre[0], dy = p[1] - out[i].bound_centre[1], dz = p[2] - out[i].bound_centre[2];
            out[i].bound_radius = std::max(out[i].bound_radius, std::sqrt(dx * dx + dy * dy + dz * dz));
        }
    }
    return out;
}

}  // namespace mkwvk::rt_emitters
