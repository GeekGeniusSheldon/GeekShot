// (Ported from #1151, Drommedhar's emissive lights thread, GPL.)
// The game's own lamps next to our lantern lights (vk_rt_emitters.cpp, docs/dev/reference/ray-tracing.md, Lantern lights): the lit programs light every lamp of the game's
// light table themselves, so a lantern that has such a lamp would be lit twice, by the game and by the light grid. A bulb that has a game lamp within kReach is the lamp's own bulb:
// its light is left out of the grid. The rules, with no Vulkan in them, so that gpu/vk/tests/rt/rt_lamp_match.cpp builds and runs them without the game.
//
// The table. A lit draw binds the game's light table as its storage buffer 1 (vk_rt_lamps.cpp reads the same one): kRecords records of kRecordFloats floats; a record's word 4 is
// its type (100 a point lamp, 1 a spot), words 8 to 10 its colour, word 11 one over its range, words 12 to 14 its place in the world. A record that is not one of those types, has
// no colour or no range, or has a number that is not finite is no lamp.
//
// The match. A lamp that appears and disappears from the table (the game keeps a few nearest lamps) must not make the lantern's light blink: once a bulb has a lamp it keeps matching for
// kMatchHold frames after the lamp was last seen, and the list of lamps read last stands for kListHold frames when a frame reads none (a frame with no lit draw, a read that failed).
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace mkwvk::rt_lamp_match {

constexpr uint32_t kRecords = 256, kRecordFloats = 24;   // (the table's records read, and a record's size in floats)
constexpr uint32_t kTypePoint = 100, kTypeSpot = 1;      // (the record's types that are lanterns' lamps)
constexpr float kReach = 0.6f;                           // (metres: a game lamp this near a bulb is the bulb's own light)
constexpr uint64_t kMatchHold = 60;                      // (frames a bulb that had a lamp keeps matching after the lamp is gone from the table)
constexpr uint64_t kListHold = 30;                       // (frames the last list read stands for when a frame reads none)

/// A game lamp as the match needs it
struct Lamp {
    float place[3]{};
    float colour[3]{};
    float inv_range = 0;
    bool spot = false;
};

/// The table's records decoded: the lamps in them in the table's order. `records` is how many records `table` holds (kRecords at most are looked at)
inline void decode_table(const float* table, uint32_t records, std::vector<Lamp>& out) {
    out.clear();
    for (uint32_t i = 0; i < records && i < kRecords; i++) {
        const float* f = table + static_cast<size_t>(i) * kRecordFloats;
        uint32_t type;
        std::memcpy(&type, f + 4, 4);
        if (type != kTypePoint && type != kTypeSpot) continue;
        bool fine = true;
        for (uint32_t c = 8; c < 15; c++) fine = fine && std::isfinite(f[c]) && std::fabs(f[c]) < 1e6f;
        if (!fine || !(f[11] > 1e-3f) || f[8] < 0.0f || f[9] < 0.0f || f[10] < 0.0f || !(f[8] + f[9] + f[10] > 0.0f)) continue;
        Lamp l;
        for (int c = 0; c < 3; c++) l.place[c] = f[12 + c], l.colour[c] = f[8 + c];
        l.inv_range = f[11], l.spot = type == kTypeSpot;
        out.push_back(l);
    }
}

/// Whether a game lamp of `lamps` is within `reach` of `place`; `distance` is given the nearest one's
inline bool has_lamp(const float place[3], const std::vector<Lamp>& lamps, float reach = kReach, float* distance = nullptr) {
    float best = reach;
    bool found = false;
    for (const Lamp& l : lamps) {
        const float dx = l.place[0] - place[0], dy = l.place[1] - place[1], dz = l.place[2] - place[2];
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!(d <= best)) continue;
        best = d, found = true;
    }
    if (found && distance) *distance = best;
    return found;
}

/// The frame's lamps, and which lights (by key) have one
class Matcher {
public:
    /// The lamps a frame read (empty: the read found none): they stand for the frame's matching, or the last non-empty list does for kListHold frames
    void set_lamps(uint64_t frame, const std::vector<Lamp>& lamps) {
        if (lamps.empty()) return;
        lamps_ = lamps, lamps_frame_ = frame;
        any_ = true;
    }
    /// Whether the light `key` at `place` has a game lamp at `frame`: a lamp near it now, or one that was in the last kMatchHold frames. A frame with no list at all (the game's lamps were
    /// never read) matches nothing: the lights stay
    bool matches(uint64_t key, const float place[3], uint64_t frame) {
        const bool listed = any_ && frame >= lamps_frame_ && frame - lamps_frame_ <= kListHold;
        if (listed && has_lamp(place, lamps_)) {
            seen_[key] = frame;
            return true;
        }
        const auto it = seen_.find(key);
        if (it == seen_.end()) return false;
        if (frame >= it->second && frame - it->second <= kMatchHold) return true;
        seen_.erase(it);
        return false;
    }
    /// Another area: nothing is remembered
    void clear() { lamps_.clear(), seen_.clear(), any_ = false; }
    size_t lamps() const { return lamps_.size(); }
    bool listed(uint64_t frame) const { return any_ && frame >= lamps_frame_ && frame - lamps_frame_ <= kListHold; }

private:
    std::vector<Lamp> lamps_;
    uint64_t lamps_frame_ = 0;
    bool any_ = false;
    std::unordered_map<uint64_t, uint64_t> seen_;   // (light key -> the frame a lamp was last near it)
};

/// `lights` (anything with `.place` and `.key`) without the ones that have a game lamp; returns how many were left out
template <class Light>
inline uint32_t without_lamped(std::vector<Light>& lights, Matcher& m, uint64_t frame) {
    uint32_t gone = 0;
    size_t keep = 0;
    for (size_t i = 0; i < lights.size(); i++) {
        if (m.matches(lights[i].key, lights[i].place, frame)) gone++;
        else if (keep++ != i) lights[keep - 1] = lights[i];
    }
    lights.resize(keep);
    return gone;
}

}  // namespace mkwvk::rt_lamp_match
