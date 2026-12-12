// SPDX-License-Identifier: GPL-3.0-or-later
// The ray tracing scene's alpha test in the rays (vk_rt_hit.cpp, shaders/rt_alpha.glsl), the parts that are arithmetic: where a hit's
// point is in the opacity bits a cut-out's triangle was baked into, the record a top level instance gets, and the arena the
// bits live in. Nothing of Vulkan here, so that gpu/vk/tests/rt/rt_hit.cpp can run it on its own.
//
// Where the bits come from. A device without VK_EXT_opacity_micromap cannot have the structure cut a card by the game's alpha. The
// bake that makes a micromap's states (shaders/rt_scene_cut.comp) does not need the extension: per triangle 4^level micro-triangles,
// each tested at its centre against the texture's alpha, one bit each (set: opaque), in the micromap's own order, the "bird curve"
// of the Vulkan specification. Here the same bits are kept in a buffer and read by the ray's own shader: a candidate hit of an
// instance that has bits is confirmed where the micro-triangle its barycentrics fall in is opaque, and passed over where it is not.
// That needs the inverse of the curve, from a point of the triangle to the micro-triangle's index: micro_of() below, which
// shaders/rt_alpha.glsl's rt_alpha_micro is a line for line copy of, proven here against centre_of() (the shader's own forward
// function, shaders/rt_scene_cut.comp) by exhaustion over levels 3 to 5.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace rt_hit {

constexpr uint32_t kMinLevel = 3, kMaxLevel = 5;   // (the subdivision level of a cut-out's bits: 64 to 1024 micro-triangles a triangle)
constexpr uint32_t kCandidateCap = 64;             // (candidates a ray looks at; past it every one is taken as solid: the loop always ends. A sun ray through a canopy of cards meets dozens)

/// Words of bits a triangle has at a level
constexpr uint32_t words_of(uint32_t level) { return (1u << (2 * level)) / 32u; }

namespace detail {
inline uint32_t extract_even_bits(uint32_t x) {
    x &= 0x55555555u;
    x = (x | (x >> 1)) & 0x33333333u;
    x = (x | (x >> 2)) & 0x0f0f0f0fu;
    x = (x | (x >> 4)) & 0x00ff00ffu;
    x = (x | (x >> 8)) & 0x0000ffffu;
    return x;
}
inline uint32_t prefix_eor(uint32_t x) {
    x ^= x >> 1;
    x ^= x >> 2;
    x ^= x >> 4;
    x ^= x >> 8;
    return x;
}
}   // namespace detail

/// The centre of micro-triangle `index` at `level`, as barycentrics (u, v): the point is v0 + u (v1 - v0) + v (v2 - v0). Also which
/// way the micro-triangle points, and its cell (cx, cy). The same function as centre_of in shaders/rt_scene_cut.comp
struct Micro {
    float u, v;
    bool upright;
    uint32_t cx, cy;
};
inline Micro centre_of(uint32_t index, uint32_t level) {
    using namespace detail;
    const uint32_t b0 = extract_even_bits(index), b1 = extract_even_bits(index >> 1);
    const uint32_t fx = prefix_eor(b0), fy = prefix_eor(b0 & ~b1);
    const uint32_t t = fy ^ b1;
    const uint32_t m = (1u << level) - 1u;
    uint32_t iu = ((fx & ~t) | (b0 & ~t) | (~b0 & ~fx & t)) & m;
    uint32_t iv = (fy ^ b0) & m;
    const uint32_t iw = ((~fx & ~t) | (b0 & ~t) | (~b0 & fx & t)) & m;
    const bool upright = (((iu & 1u) ^ (iv & 1u) ^ (iw & 1u)) != 0u);
    const uint32_t cx = iu, cy = iv;
    if (!upright) iu++, iv++;
    const float s = 1.0f / float(1u << level);
    const float d = upright ? s : -s;
    const float ax = float(iu) * s, ay = float(iv) * s;
    return {(ax + (ax + d) + ax) / 3.0f, (ay + ay + (ay + d)) / 3.0f, upright, cx, cy};
}

/// The index of the micro-triangle a point falls in: the inverse of centre_of. The cell the point is in and which half of it
/// give the micro-triangle's integer coordinates; the index's digits (two bits a level) are then found from the top level down, the
/// curve's running state being two bits (the exclusive-or of the digits' low bits above, and of their low bit and not high bit):
/// at a level the state and the cell's bits at that level say the digit (kDigits, 16 of the 32 combinations are ever reached)
constexpr uint32_t kDigitsLow = 0x800f0205u, kDigitsHigh = 0x5020f008u;   // (2 bits a combination: low is combinations 0..15, high 16..31)
inline uint32_t micro_of(float u, float v, uint32_t level) {
    const uint32_t n = 1u << level;
    const float px = (u > 0.0f ? std::min(u, 1.0f) : 0.0f) * float(n), py = (v > 0.0f ? std::min(v, 1.0f) : 0.0f) * float(n);   // (not a number: 0)
    uint32_t cx = std::min(uint32_t(px), n - 1u), cy = std::min(uint32_t(py), n - 1u);
    cx = std::min(cx, n - 1u - cy);   // (a point on the hypotenuse, or rounded past it: the last cell of its row)
    const bool up = (px - float(cx)) + (py - float(cy)) <= 1.0f || cx + cy == n - 1u;
    const uint32_t iw = n - 1u - cx - cy - (up ? 0u : 1u);
    uint32_t fxh = 0u, fyh = 0u, index = 0u;
    for (int k = int(level) - 1; k >= 0; k--) {
        const uint32_t sel = fxh | (fyh << 1) | (((cx >> k) & 1u) << 2) | (((cy >> k) & 1u) << 3) | (((iw >> k) & 1u) << 4);
        const uint32_t d = ((sel < 16u ? kDigitsLow : kDigitsHigh) >> (2u * (sel & 15u))) & 3u;
        fxh ^= d & 1u;
        fyh ^= (d & ~(d >> 1)) & 1u;
        index |= d << (2 * k);
    }
    return index;
}

/// One instance of the top level a ray may meet a cut-out in: its triangles' bits. std430: a uvec4 in shaders/rt_alpha.glsl.
/// level 0: nothing known, whole triangles (an instance with no bits, which is also what every record past the table's end is)
struct Rec {
    uint32_t offset;   // (the first word of its bits in the arena)
    uint32_t level;    // (kMinLevel..kMaxLevel; 0: none)
    uint32_t prims;    // (triangles: a primitive past it is solid)
    uint32_t pad;
};
static_assert(sizeof(Rec) == 16, "shaders/rt_alpha.glsl's AlphaTable is a uvec4 a record");

/// A frame's records, by instance (the instance's number in the top level): a slot nobody set is zero (no bits)
inline void set_record(std::vector<Rec>& table, size_t instance, const Rec& r) {
    if (table.size() <= instance) table.resize(instance + 1, Rec{});
    table[instance] = r;
}

constexpr uint32_t kFineTris = 4096;   // (a draw of this many triangles or fewer is baked a level finer than the base level: a card's texture holds many leaves)

/// The level a cut-out draw's bits are made at when it is first met (its range keeps it): the base level (4), or kMaxLevel for a
/// draw small enough that the arena can bear it, while the arena is under 5/8 full. A card of two triangles at level 4 has 16 cells to a side
inline uint32_t pick_level(uint32_t base, uint32_t prims, uint32_t arena_used, uint32_t arena_total) {
    if (prims > kFineTris || base >= kMaxLevel) return base;
    return static_cast<uint64_t>(arena_used) * 8 < static_cast<uint64_t>(arena_total) * 5 ? kMaxLevel : base;
}
/// What a bake of a level costs against one of the base level's (the number of micro-triangles a triangle, as a multiple), for the frame's budget of triangles
inline uint64_t weight_of(uint32_t level, uint32_t base) { return level > base ? 1ull << (2 * (level - base)) : 1ull; }

/// A mesh draw whose cards' coordinates changed (the bits were baked again) on most of its last captures: the same cards are not what the capture
/// produces from frame to frame (culling, the order the records are written in), so there is nothing to keep, and its bits are made at a cheaper level
constexpr uint32_t kChurnWindow = 16;   // (captures a rate is taken over)
inline bool churning(uint32_t baked, uint32_t seen) { return seen >= kChurnWindow && baked * 2u > seen; }

/// The class of a top level instance by its mask (vk_rt.h: kCascade 0x08 comes always with kCaster 0x80), for the census: 0 opaque, 1 cutout, 2 skinned,
/// 3 cascade, 4 foliage, 5 late, 6 blocker, 7 caster, 8 any other
inline size_t class_of(uint32_t mask) {
    if (mask & 0x08u) return 3;
    constexpr uint32_t bits[] = {0x10u, 0x02u, 0x04u, 0x20u, 0x40u, 0x80u, 0x01u};
    constexpr size_t classes[] = {4, 1, 2, 5, 6, 7, 0};
    for (size_t i = 0; i < 7; i++)
        if (mask & bits[i]) return classes[i];
    return 8;
}

/// A first-fit allocator of words with coalescing, for the bits' arena: a bottom level's bits are kept as long as it is used and
/// given back when it goes
class Arena {
public:
    static constexpr uint32_t kNone = ~0u;
    explicit Arena(uint32_t words = 0) { reset(words); }
    void reset(uint32_t words) {
        free_.clear();
        total_ = words, used_ = 0;
        if (words) free_[0] = words;
    }
    uint32_t alloc(uint32_t words) {
        if (!words) return kNone;
        for (auto it = free_.begin(); it != free_.end(); ++it) {
            if (it->second < words) continue;
            const uint32_t at = it->first, left = it->second - words;
            free_.erase(it);
            if (left) free_[at + words] = left;
            used_ += words;
            return at;
        }
        return kNone;
    }
    void release(uint32_t at, uint32_t words) {
        if (!words) return;
        used_ -= words;
        auto next = free_.lower_bound(at);
        if (next != free_.begin()) {
            auto prev = std::prev(next);
            if (prev->first + prev->second == at) {
                at = prev->first, words += prev->second;
                free_.erase(prev);
            }
        }
        if (next != free_.end() && at + words == next->first) {
            words += next->second;
            free_.erase(next);
        }
        free_[at] = words;
    }
    uint32_t used() const { return used_; }
    uint32_t total() const { return total_; }
    uint32_t largest_free() const {
        uint32_t most = 0;
        for (const auto& f : free_) most = std::max(most, f.second);
        return most;
    }
    size_t pieces() const { return free_.size(); }

private:
    std::map<uint32_t, uint32_t> free_;   // (offset -> words)
    uint32_t total_ = 0, used_ = 0;
};

inline uint64_t mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h * 0xff51afd7ed558ccdull;
}
inline uint32_t bits_of(float f) {
    uint32_t u;
    static_assert(sizeof u == sizeof f);
    __builtin_memcpy(&u, &f, sizeof u);
    return u;
}

/// What a set of bits depends on besides the geometry: the texture's handle, the coordinates' stream, place and format, their matrix
/// and the threshold. The same triangles under another of these are other bits
struct CutKey {
    uint64_t geometry = 0;   // (the scene's hash of the draw's vertex stream and index range)
    uint64_t buffer = 0;     // (the coordinates' vertex stream)
    uint32_t offset = 0, stride = 0, format = 0, texture = 0, level = 0;
    float m[6]{};
    float threshold = 0;
    uint64_t hash() const {
        uint64_t h = mix(0x7a1fa5ull, geometry);
        h = mix(h, buffer);
        for (uint32_t v : {offset, stride, format, texture, level}) h = mix(h, v);
        for (float f : m) h = mix(h, bits_of(f));
        return mix(h, bits_of(threshold));
    }
};

}   // namespace rt_hit
