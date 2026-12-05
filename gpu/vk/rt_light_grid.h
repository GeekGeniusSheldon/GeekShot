// (Ported from #1151, Drommedhar's emissive lights thread, GPL.)
// The world light grid of the lantern lights (vk_rt_emitters.cpp, vk_rt_lights.cpp, shaders/rt_lights.glsl, docs/dev/reference/ray-tracing.md, Lantern lights).
// The pure part, with no Vulkan in it, so that tests/test_rt_light_grid.py builds and runs it (tests/test_rt_light_grid.cpp).
//
// WHICH LIGHTS REACH A SURFACE DEPENDS ON WHERE THE SURFACE IS, NEVER ON WHERE THE CAMERA IS. The lights are entered into a grid of cubic cells of a fixed size (kCell, 8 m): a
// light is in every cell its range sphere touches. A pixel finds the cell of its world position and walks the lights of that cell and nothing else. A cell holds at most `per_cell` lights (24): when more reach it, the ones
// with the most irradiance at the cell's centre stay, a choice of the cell and the lights alone (ties by the light's key), so the same from every camera position and whatever the
// order the lights came in. The cells that overflowed and the entries dropped are counted.
//
// THE BUFFER (one GPU storage buffer, 32-bit words; shaders/rt_lights.glsl rt_grid_* reads it, the same arithmetic as find() below):
//   words 0..7        the header: [0] table size (buckets, a power of 2; 0: no grid), [1] light count, [2] index count, [3] the cell size (a float's bits), [4] the table's first
//                     word, [5] the index list's first word, [6] the most probes a look-up takes (the table's longest run), [7] reserved
//   from word 8       the lights, kLightWords (12) words each, rt_lights_policy.h's GpuLight, the lights' colours with the live gain and the fade in them: capacity lights (the region
//                     is the same size whatever the count: it is written alone when only colours change)
//   at [4]            the table: 4 words a bucket: [0] cx & 0xffff | (cy & 0xffff) << 16, [1] cz & 0xffff | 0x10000 (used), [2] the first index (of the index list), [3] the count
//   at [5]            the index list: a light's number (its place among the lights) a word
// The hash is hash_cell() (32-bit wrapping arithmetic, the same in the shader); a bucket is probed linearly from hash & (size - 1). A cell's coordinates are floor(p / size) in 16 bits
// each (a world of 524 km at 8 m: the world is not that large; further out cells alias).
//
// THE BOOK. The lights are kept with a fade: a light that is new fades in over `fade_seconds` (0.5), one that goes (the time of day switched it off, its area was unloaded)
// fades out the same way and is let go when it is 0.
// The grid is rebuilt only when the SET of lights changed: a light added, one let go, one moved by more than 1 cm or one whose range grew past the range it was entered with
// (the grid's range is 1.25 times the light's when it is built: the time of day moves the strength and the range slowly).
// The live gain and the fade change colours only: they rewrite the lights' region and never the grid.
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

#include "rt_emitters_policy.h"

namespace mkwvk::rt_grid {

constexpr float kCell = 8.0f;                 // (metres)
constexpr uint32_t kPerCell = 24;             // (lights a cell holds at most)
constexpr uint32_t kCapacity = rt_emitters::kCap;   // (lights the grid holds)
constexpr float kFadeSeconds = 0.5f;          // (a new light fades in over this, a light that goes out the same)
constexpr float kRangeHeadroom = 1.25f;       // (the grid's range of a light is this times its range when it was entered)
constexpr float kMoved = 0.01f;               // (metres: a light that moves more than this is entered again)
constexpr float kTouchSlack = 0.001f;         // (metres: the touch test's margin, against the float rounding at a cell's wall)
constexpr uint32_t kHeadWords = 8, kLightWords = 12, kBucketWords = 4;
constexpr uint32_t kTableMax = 1u << 16;      // (buckets)
constexpr uint32_t kIndexMax = 1u << 19;      // (indices)
static_assert(kLightWords * 4 == sizeof(rt_lights::GpuLight), "the grid's light records are rt_lights::GpuLight's");

struct Params {
    float cell = kCell;
    uint32_t per_cell = kPerCell, capacity = kCapacity;
    float fade_seconds = kFadeSeconds;
};

/// The hash of a cell (the shader's rt_grid_hash: the same wrapping 32-bit arithmetic)
inline uint32_t hash_cell(int32_t x, int32_t y, int32_t z) {
    uint32_t h = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u ^ static_cast<uint32_t>(z) * 83492791u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    return h;
}
/// The cell of a point (the shader's: floor(p * inv_cell))
inline int32_t cell_coord(float v, float inv_cell) { return static_cast<int32_t>(std::floor(v * inv_cell)); }
inline uint32_t key_low(int32_t x, int32_t y) { return (static_cast<uint32_t>(x) & 0xffffu) | (static_cast<uint32_t>(y) & 0xffffu) << 16; }
inline uint32_t key_high(int32_t z) { return (static_cast<uint32_t>(z) & 0xffffu) | 0x10000u; }

/// What the grid is built from: a light's place, the range it is entered with, and what ranks it in a cell (its peak colour times its weight, and the weight: the sphere's radius
/// squared, rt_emitters_policy.h weight)
struct Input {
    float place[3]{}, range = 0, peak = 0, weight = 0, window_range = 0;   // (window_range: the light's own range, which the irradiance's window uses)
    uint64_t key = 0;
};

/// The buffer's size in bytes: the header, the lights' region, and the largest table and index list
inline uint64_t buffer_bytes(const Params& p) { return (static_cast<uint64_t>(kHeadWords) + static_cast<uint64_t>(p.capacity) * kLightWords + static_cast<uint64_t>(kTableMax) * kBucketWords + kIndexMax) * 4; }

struct Stats {
    uint32_t lights = 0, cells = 0, most = 0, overflowed = 0, dropped = 0, table = 0, indices = 0, probes = 0;
    uint64_t bytes = 0;
    double ms = 0;
};

/// A built grid: the header's words and the table and the index list
struct Built {
    uint32_t head[kHeadWords]{};
    std::vector<uint32_t> table, indices;
    Stats stats;
};

/// The irradiance of an input at a point, as the cell's choice weighs it: peak * w / (d^2 + w) times the window (1 - (d / range)^4)^2 (0 beyond the range)
inline float irradiance(const Input& in, const float p[3]) {
    const float dx = in.place[0] - p[0], dy = in.place[1] - p[1], dz = in.place[2] - p[2];
    const float d2 = dx * dx + dy * dy + dz * dz, w = std::max(in.weight, 1e-6f);
    const float x = in.window_range > 0.0f ? std::sqrt(d2) / in.window_range : 2.0f, x2 = x * x;
    const float win = std::min(std::max(1.0f - x2 * x2, 0.0f), 1.0f);
    const float v = in.peak * w / (d2 + w) * win * win;
    return std::isfinite(v) ? v : 0.0f;
}

/// Whether the sphere of centre c and radius r touches the cell (cx, cy, cz) of size `cell` (the box's nearest point to c within r, kTouchSlack more)
inline bool touches(const float c[3], float r, int32_t cx, int32_t cy, int32_t cz, float cell) {
    const int32_t id[3] = {cx, cy, cz};
    float d2 = 0;
    for (int k = 0; k < 3; k++) {
        const float lo = static_cast<float>(id[k]) * cell, hi = lo + cell;
        const float g = c[k] < lo ? lo - c[k] : c[k] > hi ? c[k] - hi : 0.0f;
        d2 += g * g;
    }
    const float rr = r + kTouchSlack;
    return d2 <= rr * rr;
}

/// The grid of the lights `in` (their order is their numbers). Cells of more than `p.per_cell` lights keep the ones with the most irradiance at the cell's centre
inline Built build(const std::vector<Input>& in, const Params& p) {
    const auto t0 = std::chrono::steady_clock::now();
    Built out;
    const float inv = 1.0f / p.cell;
    // (every cell a sphere touches: the pairs (cell, light), sorted by cell)
    struct Pair {
        int32_t c[3];
        uint32_t light;
    };
    std::vector<Pair> pairs;
    for (uint32_t i = 0; i < in.size(); i++) {
        const Input& l = in[i];
        if (!(l.range > 0.0f) || !std::isfinite(l.range)) continue;
        int32_t lo[3], hi[3];
        for (int k = 0; k < 3; k++) lo[k] = cell_coord(l.place[k] - l.range - kTouchSlack, inv), hi[k] = cell_coord(l.place[k] + l.range + kTouchSlack, inv);
        for (int32_t z = lo[2]; z <= hi[2]; z++)
            for (int32_t y = lo[1]; y <= hi[1]; y++)
                for (int32_t x = lo[0]; x <= hi[0]; x++)
                    if (touches(l.place, l.range, x, y, z, p.cell)) pairs.push_back({{x, y, z}, i});
    }
    std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) {
        for (int k = 2; k >= 0; k--)
            if (a.c[k] != b.c[k]) return a.c[k] < b.c[k];
        return a.light < b.light;
    });
    struct Cell {
        int32_t c[3];
        uint32_t first, count;
    };
    std::vector<Cell> cells;
    for (size_t at = 0; at < pairs.size();) {
        size_t end = at;
        while (end < pairs.size() && pairs[end].c[0] == pairs[at].c[0] && pairs[end].c[1] == pairs[at].c[1] && pairs[end].c[2] == pairs[at].c[2]) end++;
        const uint32_t n = static_cast<uint32_t>(end - at);
        Cell cell{{pairs[at].c[0], pairs[at].c[1], pairs[at].c[2]}, static_cast<uint32_t>(out.indices.size()), std::min(n, p.per_cell)};
        if (out.indices.size() + cell.count > kIndexMax) {
            out.stats.dropped += n;
            at = end;
            continue;
        }
        if (n > p.per_cell) {
            // (the choice of the cell: the most irradiance at its centre, ties by the light's key, so that it does not depend on the order the lights came in)
            const float centre[3] = {(static_cast<float>(cell.c[0]) + 0.5f) * p.cell, (static_cast<float>(cell.c[1]) + 0.5f) * p.cell, (static_cast<float>(cell.c[2]) + 0.5f) * p.cell};
            std::vector<std::pair<float, uint32_t>> ranked;
            for (size_t k = at; k < end; k++) ranked.emplace_back(irradiance(in[pairs[k].light], centre), pairs[k].light);
            std::sort(ranked.begin(), ranked.end(), [&](const std::pair<float, uint32_t>& a, const std::pair<float, uint32_t>& b) {
                if (a.first != b.first) return a.first > b.first;
                return in[a.second].key < in[b.second].key;
            });
            for (uint32_t k = 0; k < cell.count; k++) out.indices.push_back(ranked[k].second);
            out.stats.overflowed++, out.stats.dropped += n - cell.count;
        } else {
            // (the strongest first: the shader walks them all, but the log reads the first)
            std::vector<std::pair<float, uint32_t>> ranked;
            const float centre[3] = {(static_cast<float>(cell.c[0]) + 0.5f) * p.cell, (static_cast<float>(cell.c[1]) + 0.5f) * p.cell, (static_cast<float>(cell.c[2]) + 0.5f) * p.cell};
            for (size_t k = at; k < end; k++) ranked.emplace_back(irradiance(in[pairs[k].light], centre), pairs[k].light);
            std::sort(ranked.begin(), ranked.end(), [&](const std::pair<float, uint32_t>& a, const std::pair<float, uint32_t>& b) {
                if (a.first != b.first) return a.first > b.first;
                return in[a.second].key < in[b.second].key;
            });
            for (const auto& r : ranked) out.indices.push_back(r.second);
        }
        out.stats.most = std::max(out.stats.most, cell.count);
        cells.push_back(cell);
        at = end;
    }
    // (the table: a power of 2 of at least twice the cells, linear probing)
    uint32_t size = 256;
    while (size < cells.size() * 2 && size < kTableMax) size <<= 1;
    if (cells.size() > size) {   // (more cells than a table of kTableMax holds at all: the last ones are dropped)
        for (size_t k = size; k < cells.size(); k++) out.stats.dropped += cells[k].count;
        cells.resize(size);
    }
    out.table.assign(static_cast<size_t>(size) * kBucketWords, 0u);
    uint32_t longest = 1;
    for (const Cell& c : cells) {
        uint32_t at = hash_cell(c.c[0], c.c[1], c.c[2]) & (size - 1), probes = 1;
        while (out.table[static_cast<size_t>(at) * kBucketWords + 1] != 0u) at = (at + 1) & (size - 1), probes++;
        uint32_t* b = &out.table[static_cast<size_t>(at) * kBucketWords];
        b[0] = key_low(c.c[0], c.c[1]), b[1] = key_high(c.c[2]), b[2] = c.first, b[3] = c.count;
        longest = std::max(longest, probes);
    }
    out.head[0] = size, out.head[1] = static_cast<uint32_t>(in.size()), out.head[2] = static_cast<uint32_t>(out.indices.size());
    std::memcpy(&out.head[3], &p.cell, 4);
    out.head[4] = kHeadWords + p.capacity * kLightWords, out.head[5] = out.head[4] + size * kBucketWords, out.head[6] = longest;
    out.stats.lights = static_cast<uint32_t>(in.size()), out.stats.cells = static_cast<uint32_t>(cells.size()), out.stats.table = size, out.stats.indices = static_cast<uint32_t>(out.indices.size());
    out.stats.probes = longest;
    out.stats.bytes = (static_cast<uint64_t>(kHeadWords) + static_cast<uint64_t>(p.capacity) * kLightWords + out.table.size() + out.indices.size()) * 4;
    out.stats.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return out;
}

/// The lights of the cell holding the point (the shader's rt_grid_cell: the same arithmetic): a pointer to the first index and the count; count 0 when the cell has none
inline uint32_t find(const Built& g, const float p[3], const uint32_t** first) {
    *first = nullptr;
    const uint32_t size = g.head[0];
    if (!size) return 0;
    float cell;
    std::memcpy(&cell, &g.head[3], 4);
    const float inv = 1.0f / cell;
    const int32_t x = cell_coord(p[0], inv), y = cell_coord(p[1], inv), z = cell_coord(p[2], inv);
    const uint32_t lo = key_low(x, y), hi = key_high(z);
    uint32_t at = hash_cell(x, y, z) & (size - 1);
    for (uint32_t probe = 0; probe < g.head[6]; probe++, at = (at + 1) & (size - 1)) {
        const uint32_t* b = &g.table[static_cast<size_t>(at) * kBucketWords];
        if (b[1] == 0u) return 0;
        if (b[0] == lo && b[1] == hi) return *first = &g.indices[b[2]], b[3];
    }
    return 0;
}

// ---- the book: lights with their fades, and when the grid is rebuilt ----------------------------------------------------------------

/// A light's input to the grid, from the light as the policy has it: its range is the one it was entered with (the grid's)
inline Input input_of(const rt_emitters::Emitter& e, float entered_range) {
    Input in;
    for (int i = 0; i < 3; i++) in.place[i] = e.place[i];
    in.range = entered_range, in.window_range = e.range, in.peak = rt_emitters::peak(e), in.weight = rt_emitters::weight(e), in.key = e.key;
    return in;
}

struct Entry {
    rt_emitters::Emitter e;
    float fade = 0;                 // (0 to 1)
    bool leaving = false;           // (it is no longer made: it fades out and is let go)
    float entered_range = 0;        // (the range it has in the grid; 0: not entered yet)
    float entered_place[3]{};
};

struct BookStats {
    uint32_t rebuilds = 0;          // (since the last take)
    double rebuild_ms = 0, last_ms = 0;
    uint32_t fading = 0;
};

class Book {
public:
    explicit Book(const Params& p = {}) : p_(p) {}
    const Params& params() const { return p_; }
    /// The lights now made (one a light, any order), the live gain, and the seconds since the last call: fades move, the set is compared with the grid's, the grid is rebuilt when it
    /// changed, the lights' words are made again when a colour changed. A light beyond the capacity (the first ones by key stay) is not entered
    void update(const std::vector<rt_emitters::Emitter>& now, float gain, double dt) {
        std::unordered_map<uint64_t, size_t> at;
        for (size_t i = 0; i < entries_.size(); i++) at[entries_[i].e.key] = i;
        for (Entry& e : entries_) e.leaving = true;
        bool dirty = false;
        for (const rt_emitters::Emitter& e : now) {
            const auto it = at.find(e.key);
            if (it != at.end()) {
                Entry& have = entries_[it->second];
                have.e = e, have.leaving = false;
            } else {
                Entry n;
                n.e = e;
                entries_.push_back(n);
                at[e.key] = entries_.size() - 1;
                dirty = true;
            }
        }
        const float step = p_.fade_seconds > 0.0f ? static_cast<float>(dt) / p_.fade_seconds : 1.0f;
        stats_.fading = 0;
        for (Entry& e : entries_) {
            e.fade = std::min(std::max(e.fade + (e.leaving ? -step : step), 0.0f), 1.0f);
            if (e.fade > 0.0f && e.fade < 1.0f) stats_.fading++;
        }
        const size_t before = entries_.size();
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [](const Entry& e) { return e.leaving && e.fade <= 0.0f; }), entries_.end());
        dirty = dirty || entries_.size() != before;
        if (entries_.size() > p_.capacity) {   // (the capacity: the first by key stay; the others are not entered, and the log says so)
            std::sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) { return a.e.key < b.e.key; });
            over_capacity_ += static_cast<uint32_t>(entries_.size() - p_.capacity);
            entries_.resize(p_.capacity);
            dirty = true;
        }
        for (const Entry& e : entries_) {
            if (e.entered_range <= 0.0f || e.e.range > e.entered_range) dirty = true;
            const float dx = e.e.place[0] - e.entered_place[0], dy = e.e.place[1] - e.entered_place[1], dz = e.e.place[2] - e.entered_place[2];
            if (dx * dx + dy * dy + dz * dz > kMoved * kMoved) dirty = true;
        }
        if (dirty || !built_) rebuild();
        words(gain);
    }
    /// The lights' words (capacity * 8 reserved, the first count * 8 used), and a number that changes when they do
    const std::vector<uint32_t>& lights() const { return lights_; }
    uint64_t lights_version() const { return lights_version_; }
    /// The grid: the header, the table and the index list, and a number that changes when it is rebuilt
    const Built& grid() const { return grid_; }
    uint64_t grid_version() const { return grid_version_; }
    uint32_t count() const { return static_cast<uint32_t>(entries_.size()); }
    const std::vector<Entry>& entries() const { return entries_; }
    uint32_t over_capacity() const { return over_capacity_; }
    /// The rebuilds since the last call and their time
    BookStats take_stats() {
        BookStats s = stats_;
        stats_.rebuilds = 0, stats_.rebuild_ms = 0;
        return s;
    }

private:
    void rebuild() {
        std::sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) { return a.e.key < b.e.key; });
        std::vector<Input> in;
        in.reserve(entries_.size());
        for (Entry& e : entries_) {
            e.entered_range = e.e.range * kRangeHeadroom;
            for (int i = 0; i < 3; i++) e.entered_place[i] = e.e.place[i];
            in.push_back(input_of(e.e, e.entered_range));
            in.back().window_range = e.e.range;
        }
        grid_ = build(in, p_);
        built_ = true;
        grid_version_++;
        stats_.rebuilds++, stats_.rebuild_ms += grid_.stats.ms, stats_.last_ms = grid_.stats.ms;
        lights_.clear();   // (the numbers changed: the words are made again)
    }
    /// The records: GpuLight's words, the colour times the gain and the fade; the region has the capacity's size
    void words(float gain) {
        std::vector<uint32_t> w(static_cast<size_t>(p_.capacity) * kLightWords, 0u);
        for (size_t i = 0; i < entries_.size(); i++) {
            rt_emitters::Emitter e = entries_[i].e;
            rt_emitters::apply_gain(e, gain * entries_[i].fade);
            const rt_lights::GpuLight g = rt_emitters::gpu_light(e);
            std::memcpy(&w[i * kLightWords], &g, sizeof g);
        }
        if (w != lights_) lights_ = std::move(w), lights_version_++;
    }
    Params p_;
    std::vector<Entry> entries_;
    Built grid_;
    bool built_ = false;
    std::vector<uint32_t> lights_;
    uint64_t grid_version_ = 0, lights_version_ = 0;
    uint32_t over_capacity_ = 0;
    BookStats stats_;
};

}  // namespace mkwvk::rt_grid
