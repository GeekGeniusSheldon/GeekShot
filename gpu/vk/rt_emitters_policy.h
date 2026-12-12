// (Ported from #1151, Drommedhar's emissive lights thread, GPL.)
// The lantern lights (vk_rt_emitters.cpp, docs/dev/reference/ray-tracing.md, Lantern lights): lights of our own for the glowing bulbs the game draws and gives no lamp
// the ray tracing passes could use. The rules, with no Vulkan in them, so that gpu/vk/tests/rt/rt_emitters.cpp builds and runs them without the game.
//
// The bulb. The game's lanterns are drawn as a small blended ball by an unlit program: its fragment stage stores four words of the draw's constant block as the colour and
// the alpha (rt_emit_spirv.h finds that from the program's SPIR-V), its vertex stage places the ball with the object block's matrix alone (not the origin the lit programs'
// vertex stages add). The blend is source alpha / one minus source alpha: what the player sees is rgb * alpha over the scene, in a target that holds more than 1. rgb is the
// game's own strength of that lantern at this time of day (the same ball is 6.7 at the Market's gate by night and 0.16 by day). The rule is not tied to a program: any unlit
// program whose colour is its draw's words alone, drawn blended into the scene's colour as a small indexed mesh, is a bulb.
//
// The light made of it: a sphere in the game's lamp units.
//   weight   w = 1 for a blend with source factor one, alpha for source alpha (a blend we do not know has none: the draw is no bulb)
//   colour   C = rgb * w
//   radius   R = kBulbRadius (15 cm: the game's gate lamps are 10 cm), larger where C would pass kColourMax: R = kBulbRadius * sqrt(Cmax / kColourMax) and
//            C = kColourMax * C / Cmax, which keeps the far field C * R^2
//   range    = clamp(R * sqrt(Cmax / kCutoff), 2 R, kRangeMax)   (where the sphere's irradiance C R^2 / d^2 has fallen to the cutoff)
// A bulb under kMinColour is a lantern that is out (by day): no light. These numbers are chosen here, not the game's.
//
// Where it is. The bulb's own vertices through the object block's matrix. A place more than kFarMax from the camera is no place (some draws read a block that holds other data).
//
// The list. Lights are by world place (a place within a kCell cell is one light; the latest values stand, the stronger of two draws of one frame). A light is held for the
// area, until the camera jumps more than kJump metres between two frames of the scene or kGap frames pass with no scene (a loading screen: the models of the next area stand at
// the same coordinates). A small unlit blend that moves (an ember, a spark) is a different place every frame; one drawn in fewer than kAnchorFrames distinct frames is no lantern
// and is let go when its draw ends. kCap lights at most (a light beyond it is counted and refused).
//
// The pane. A lit draw whose program glows by its own words (rt_emit_spirv.h: a material word switches the glow off and nothing per pixel is in it, or only the view's, a window) and whose
// triangles make flat shapes is a glowing surface: its flat shapes (islands of connected triangles, rt_emit_islands.h; those that touch are one) are AREA lights. The colour is the glow's
// folded colour (the texture taken as 1, an upper bound) times kPaneShare, the surface's own radiance; the light is the one rt_lights_policy.h attenuation has: L A |cos| / (pi d^2 + A),
// both sides. A shape that is not flat (a lantern's glass, a crystal) is no light: counted, and told by program with RX_VK_RT_LOG. A window (the colour depends on the view: the head-on
// value) must be flatter and not brighter than the games' windows (kWindowFlatMin, kWindowBoundMax). Numbers chosen here.
//
// The live gain (kGain) scales the colour and nothing else: chosen by eye at the Market's door with the four lanterns, the owner's value. The light grid (rt_light_grid.h)
// holds the lights the passes read.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "rt_lights_policy.h"

namespace mkwvk::rt_emitters {

constexpr uint32_t kCap = 1024;            // (the most lights the list can hold: the grid's capacity)
constexpr uint32_t kLogEvery = 600;        // (frames between status lines)
constexpr float kCell = 0.05f;             // (metres: lights within a cell of each other are one)
constexpr float kMinColour = 0.05f;        // (a bulb whose weighted colour is under this is out)
constexpr float kFarMax = 500.0f;          // (metres from the camera: a place beyond is no place)
constexpr float kBulbRadiusMax = 0.5f;     // (metres: a drawn ball larger than this is no lantern's bulb)
constexpr uint32_t kBulbTrisMax = 512;     // (triangles: a mesh larger than this is no bulb)
constexpr float kJump = 30.0f;             // (metres the camera moves between two scene frames: another place)
constexpr uint64_t kGap = 120;             // (frames with no scene: a loading screen)
constexpr uint32_t kAnchorFrames = 45;     // (a bulb drawn in fewer distinct frames than this is a particle's)
constexpr float kBulbRadius = 0.15f;       // (metres)
constexpr float kCutoff = 0.02f;           // (of a unit lamp: where the window cuts a light off)
constexpr float kRangeMax = 30.0f;         // (metres)
constexpr float kColourMax = 100.0f;       // (a light's colour at its surface: the game's brightest lamp seen is 60)
constexpr float kGain = 0.328f;            // (the lanterns' colour times this: by eye in the final picture)
constexpr float kPi = 3.14159265f;
constexpr float kPaneCell = 0.5f;          // (metres: panes within a cell are one window: its glass and its inner layer are two draws)
constexpr float kPaneAreaMin = 0.04f;      // (square metres: a smaller surface is no window)
constexpr float kPaneAreaMax = 400.0f;     // (square metres: a larger one is the world's)
constexpr uint32_t kPaneTrisMax = 1024;    // (triangles a pane's shape may have)
constexpr uint32_t kDrawTrisMax = 4096;    // (triangles a draw may have for the split into islands)
constexpr float kFlat = 0.6f;              // (|sum of area-weighted normals| / area at or above this: flat, a pane)
constexpr float kWindowFlatMin = 0.95f, kWindowBoundMax = 16.0f;   // (a window: its colour depends on the view: flatter, and not brighter than the games' own)
constexpr float kPaneShare = 0.5f;         // (the part of a pane's folded colour that is light: the texture's mean is not known)
constexpr float kPaneGain = 1.0f;          // (a pane's colour as the passes get it: times this; the bulbs' kGain is chosen against their baked glow, which a pane has not)
constexpr float kPaneMin = 0.02f;          // (a pane whose radiance is under this is off)
constexpr float kPaneStop = 0.2f;          // (metres: a pane's shadow rays stop this far (and the margin) short of its centre: its own glass is in the scene)
constexpr float kInsideSlack = 0.3f;       // (metres: a pane within its own bounds' radius and this of a bulb is the bulb's glass, which the bulb lights)
/// NVN blend factors the weight reads (gpu/render/nvn_api.h NVN_BLEND_FUNC_*)
constexpr int kBlendOne = 0x2, kBlendSrcAlpha = 0x5, kBlendOneMinusSrcAlpha = 0x6;

/// What an unlit draw gives (vk_rt_emit.h Unlit and Bounds, as the hook reads them)
struct BulbDraw {
    float rgb[3]{}, alpha = 1.0f;
    bool exact = false, alpha_exact = true, blended = false;
    int src = 0, dst = 0;
    bool placed = false;            // (an indexed triangle list with a position: the bounds below are there)
    float centre[3]{};              // (the mesh's centre in the world, the object block's matrix applied, no origin)
    float radius = 0;               // (the mesh's radius in the world)
    uint32_t tris = 0;
};
/// Why a draw gave no light (the status line counts them)
enum Verdict : uint32_t { kTaken = 0, kNotBulb, kNoBlend, kBlendUnknown, kNotExact, kDim, kShape, kNoPlace, kFar, kCapped, kUnread, kShapeArea, kShapeLarge, kShapeTris, kNotFlat, kWindowCurved,
                          kNoIslands, kVerdicts };
inline const char* verdict_name(uint32_t v) {
    static const char* names[kVerdicts] = {"taken", "not a bulb", "not blended", "blend unknown", "colour not exact", "dim", "shape", "no place", "far", "list full", "program not read",
                                           "surface too small", "surface too large", "surface too many triangles", "not flat", "window not flat enough or too bright", "no triangles read"};
    return v < kVerdicts ? names[v] : "?";
}
/// The weight of a blend: what fraction of the colour reaches the picture; negative when the blend is not one we know
inline float blend_weight(int src, int dst, float alpha) {
    if (src == kBlendOne) return 1.0f;
    if (src == kBlendSrcAlpha && (dst == kBlendOneMinusSrcAlpha || dst == kBlendOne)) return alpha;
    return -1.0f;
}

/// What a light is: a bulb (a sphere), a pane (a flat glowing surface), a window (a pane whose colour depends on the view, taken head-on)
enum Kind : uint32_t { kBulb = 0, kPane = 1, kWindow = 2 };
inline const char* kind_name(uint32_t k) { return k == kBulb ? "bulb" : k == kPane ? "pane" : k == kWindow ? "window" : "?"; }

/// A light of the list
struct Emitter {
    uint32_t kind = kBulb;
    float normal[3]{};          // (a pane's: the surface's unit normal by the draw's winding; the light is two-sided)
    float area = 0;             // (a pane's: square metres; 0 for a bulb)
    float bound = 0;            // (a pane's: the radius of its vertices round their box's centre)
    float place[3]{};
    float colour[3]{};          // (as a lamp record's, the game's units)
    float radius = 0, range = 0;   // (world, metres)
    uint64_t program = 0;
    uint64_t key = 0;
    uint64_t seen = 0;          // (the frame of its last draw)
    uint32_t frames_drawn = 0;  // (the distinct frames it was drawn in)
    float shown[3]{};           // (the colour it was drawn with, before the weights: for the log)
};
inline float peak(const Emitter& e) { return std::max({e.colour[0], e.colour[1], e.colour[2]}); }
inline bool is_pane(const Emitter& e) { return e.kind == kPane || e.kind == kWindow; }
/// The weight of a light's size: the radius squared (a sphere's far field is C R^2), a pane's area (its far field is L A / (pi d^2))
inline float weight(const Emitter& e) { return is_pane(e) ? e.area : e.radius * e.radius; }
/// The gain on a light as the passes get it: its colour times `gain` (the bulbs' live gain with the fade in it), nothing else (not its range, radius or place). A pane's is kPaneGain times
/// the fade alone (gain is kGain times the fade: the bulbs' gain is not a pane's). The held light keeps the colour it was made with
inline void apply_gain(Emitter& e, float gain) {
    const float g = is_pane(e) ? gain * (kPaneGain / kGain) : gain;
    for (float& c : e.colour) c *= g;
}

inline uint64_t key_of(const float place[3], uint32_t kind = kBulb) {
    const float cell = kind == kBulb ? kCell : kPaneCell;
    uint64_t h = 0x9e3779b97f4a7c15ull ^ (kind ? 0x5851f42d4c957f2dull * kind : 0ull);
    for (int i = 0; i < 3; i++) {
        const uint64_t q = static_cast<uint64_t>(static_cast<int64_t>(std::llround(static_cast<double>(place[i]) / cell)));
        h = (h ^ q) * 0x100000001b3ull;
        h ^= h >> 29;
    }
    return h;
}

/// The light for a bulb draw, or why not. `eye`: the camera (null: no distance test). `out` has the light's place and key whenever it has a place (a caller drops the light a dim draw leaves)
inline Verdict make_bulb(const BulbDraw& d, const float* eye, uint64_t program, Emitter& out) {
    if (!d.blended) return kNoBlend;
    const float w = blend_weight(d.src, d.dst, d.alpha);
    if (w < 0.0f) return kBlendUnknown;
    if (!d.exact || !d.alpha_exact) return kNotExact;
    float c[3], cmax = 0.0f;
    for (int i = 0; i < 3; i++) {
        c[i] = std::isfinite(d.rgb[i]) ? std::max(d.rgb[i], 0.0f) * w : 0.0f;
        cmax = std::max(cmax, c[i]);
    }
    if (!d.placed) return kNoPlace;
    Emitter e;
    for (int i = 0; i < 3; i++) {
        if (!std::isfinite(d.centre[i])) return kNoPlace;
        e.place[i] = d.centre[i];
    }
    e.program = program, e.key = key_of(e.place);
    out = e;
    if (!(cmax >= kMinColour) || !std::isfinite(cmax)) return kDim;
    if (d.tris == 0 || d.tris > kBulbTrisMax || !(d.radius <= kBulbRadiusMax)) return kShape;
    if (eye) {
        const float dx = e.place[0] - eye[0], dy = e.place[1] - eye[1], dz = e.place[2] - eye[2];
        if (!(dx * dx + dy * dy + dz * dz <= kFarMax * kFarMax)) return kFar;
    }
    e.radius = kBulbRadius;
    float scale = 1.0f;
    if (cmax > kColourMax) e.radius = kBulbRadius * std::sqrt(cmax / kColourMax), scale = kColourMax / cmax;
    for (int i = 0; i < 3; i++) e.colour[i] = c[i] * scale, e.shown[i] = d.rgb[i];
    e.range = std::clamp(e.radius * std::sqrt(peak(e) / kCutoff), 2.0f * e.radius, std::max(kRangeMax, 2.0f * e.radius));
    out = e;
    return std::isfinite(e.range) ? kTaken : kNoPlace;
}

/// The triangles of a draw, in the world: their area, area-weighted normal sum and centroid, as `add` takes them
struct Surface {
    float area = 0, sum[3]{}, centre[3]{};   // (centre: sum of area * the triangle's centroid, divided by the area by `finish`)
    uint32_t tris = 0;
    bool ccw = true;
    void add(const float* a, const float* b, const float* c) {
        const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};   // (twice the area, by the counter-clockwise winding)
        if (!ccw) n[0] = -n[0], n[1] = -n[1], n[2] = -n[2];
        const float twice = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (!std::isfinite(twice)) return;
        tris++;
        area += 0.5f * twice;
        for (int i = 0; i < 3; i++) sum[i] += 0.5f * n[i], centre[i] += 0.5f * twice * (a[i] + b[i] + c[i]) / 3.0f;
    }
    void finish() {
        if (area > 0.0f)
            for (float& x : centre) x /= area;
    }
    /// |sum| / area: 1 for a plane, 0 for a closed surface
    float flatness() const { return area > 0.0f ? std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]) / area : 0.0f; }
};

/// A lit glowing draw's shape: its folded colour and surface (rt_emit_islands.h makes the shapes of a draw)
struct PaneDraw {
    float rgb[3]{};
    Surface surface;
    float bound_centre[3]{}, bound_radius = 0;   // (the shape's vertices' bounds in the world: the box's centre, the farthest vertex from it)
    bool view = false;                           // (the program's colour depends on the view: the colour is the head-on value; a flat shape is a window)
    uint32_t pieces = 1;                         // (islands of the draw that are this shape)
};

/// The rule that lets a lit program whose emission the analysis calls dependence `screen` count as `view` (a window's pane): its ONLY screen leaf is the front-facing flag (a program that
/// turns its normal round for a back face and takes the absolute value of N.V in the rim: the flag changes no head-on value), it has no point of its own (that is the lantern family's
/// glow) and it is gated by the draw's intensity AND the frame's emission scale (`c5[106] * c6[225]`, which the time of day moves)
inline bool front_only_screen(bool is_screen, bool front, bool frag_coord, bool derivatives, bool wave, bool screen_texture, bool has_point, bool scaled_gate) {
    return is_screen && front && !frag_coord && !derivatives && !wave && !screen_texture && !has_point && scaled_gate;
}

/// The light for a flat shape of a glowing lit draw, or why not. `eye`: the camera (null: no distance test). `out` has the light's place and key whenever it has a place (a caller drops the
/// light a dim draw leaves)
inline Verdict make_pane(const PaneDraw& d, const float* eye, uint64_t program, Emitter& out) {
    const Surface& sf = d.surface;
    if (!(sf.area >= kPaneAreaMin)) return kShapeArea;
    if (sf.area > kPaneAreaMax) return kShapeLarge;
    if (sf.tris == 0 || sf.tris > kPaneTrisMax) return kShapeTris;
    const float flatness = sf.flatness();
    if (!(flatness >= kFlat)) return kNotFlat;
    Emitter e;
    for (int i = 0; i < 3; i++) {
        e.place[i] = sf.centre[i];
        if (!std::isfinite(e.place[i])) return kNoPlace;
    }
    e.kind = d.view ? kWindow : kPane, e.program = program, e.key = key_of(e.place, e.kind);
    out = e;   // (its place and key, for a caller that drops the light a dim draw leaves)
    if (eye) {
        const float dx = e.place[0] - eye[0], dy = e.place[1] - eye[1], dz = e.place[2] - eye[2];
        if (!(dx * dx + dy * dy + dz * dz <= kFarMax * kFarMax)) return kFar;
    }
    float l[3], lmax = 0.0f;
    for (int i = 0; i < 3; i++) {
        l[i] = std::isfinite(d.rgb[i]) ? std::max(d.rgb[i], 0.0f) * kPaneShare : 0.0f;
        lmax = std::max(lmax, l[i]);
    }
    if (!(lmax >= kPaneMin) || !std::isfinite(lmax)) return kDim;
    if (d.view && (flatness < kWindowFlatMin || !(std::max({d.rgb[0], d.rgb[1], d.rgb[2]}) <= kWindowBoundMax))) return kWindowCurved;
    const float nlen = flatness * sf.area;
    for (int i = 0; i < 3; i++) e.normal[i] = sf.sum[i] / nlen, e.colour[i] = l[i], e.shown[i] = d.rgb[i];
    e.area = sf.area, e.bound = d.bound_radius;
    e.radius = std::sqrt(sf.area / kPi);   // (the disc of the same area: the highlight's source size)
    // (where the light after the gain has fallen to kCutoff: L A / (pi d^2 + A) = cutoff)
    const float lg = lmax * kPaneGain;
    e.range = std::clamp(std::sqrt(std::max(sf.area * (lg / kCutoff - 1.0f) / kPi, 0.0f)), 2.0f * e.radius, std::max(kRangeMax, 2.0f * e.radius));
    out = e;
    return std::isfinite(e.range) && e.range > 0.0f ? kTaken : kNoPlace;
}

/// The counts of the status line, since the last one
struct Stats {
    uint64_t draws = 0, verdicts[kVerdicts]{}, created = 0, merged = 0, cleared = 0, dropped = 0, particles = 0;
    uint64_t lit_draws = 0, pane_draws = 0, pane_islands_read = 0, pane_islands_cached = 0, pane_deferred = 0, panes_covered = 0, panes_flat = 0;   // (lit draws of a glowing program, ...)
};

/// A pane within its own bounds and kInsideSlack of a bulb is the bulb's glass (a lantern's flat panels): the bulb lights it, a second light would double it. Removes such panes from
/// `lights` (any order); returns how many. O(panes x bulbs): the callers hold at most kCap lights
inline uint32_t without_covered(std::vector<Emitter>& lights) {
    uint32_t gone = 0;
    std::vector<const Emitter*> bulbs;
    for (const Emitter& e : lights)
        if (e.kind == kBulb) bulbs.push_back(&e);
    if (bulbs.empty()) return 0;
    lights.erase(std::remove_if(lights.begin(), lights.end(),
                                [&](const Emitter& e) {
                                    if (!is_pane(e)) return false;
                                    const float reach = e.bound + kInsideSlack;
                                    for (const Emitter* b : bulbs) {
                                        const float dx = b->place[0] - e.place[0], dy = b->place[1] - e.place[1], dz = b->place[2] - e.place[2];
                                        if (dx * dx + dy * dy + dz * dz <= reach * reach) return gone++, true;
                                    }
                                    return false;
                                }),
                 lights.end());
    return gone;
}

/// The list: lights by key
class List {
public:
    /// A light from a draw of frame `frame`: kTaken (new, merged with another draw of the frame, or its values carried), or kCapped when the list is full.
    /// `stats` counts the new lights and the merges. `is_new`: set when the light is new
    Verdict note(uint64_t frame, Emitter e, Stats& stats, bool* is_new = nullptr) {
        e.seen = frame;
        const auto it = by_key_.find(e.key);
        if (it == by_key_.end()) {
            if (by_key_.size() >= cap) return kCapped;
            e.frames_drawn = 1;
            by_key_.emplace(e.key, e);
            stats.created++;
            if (is_new) *is_new = true;
            return kTaken;
        }
        Emitter& have = it->second;
        const bool again = have.seen == frame;   // (a second draw of the frame: the stronger stands)
        if (again) stats.merged++;
        const uint32_t drawn = have.frames_drawn + (again ? 0u : 1u);
        if (!again || peak(e) * weight(e) > peak(have) * weight(have)) have = e;
        have.seen = frame, have.frames_drawn = drawn;
        return kTaken;
    }
    /// A bulb drawn in fewer than kAnchorFrames distinct frames and not in this one is a particle's (an ember's place changes, so does its key): let go; returns how many
    uint32_t drop_particles(uint64_t frame) {
        uint32_t gone = 0;
        for (auto it = by_key_.begin(); it != by_key_.end();) {
            if (it->second.kind == kBulb && it->second.frames_drawn < kAnchorFrames && frame > it->second.seen) it = by_key_.erase(it), gone++;
            else ++it;
        }
        return gone;
    }
    /// A light a draw now gives no colour (the time of day turned it off): gone; whether there was one
    bool drop(uint64_t key) { return by_key_.erase(key) != 0; }
    /// Another area: every light goes; returns how many
    uint32_t clear() {
        const uint32_t n = static_cast<uint32_t>(by_key_.size());
        by_key_.clear();
        return n;
    }
    size_t size() const { return by_key_.size(); }
    /// The brightest light (by its peak colour), null for an empty list
    const Emitter* brightest() const {
        const Emitter* best = nullptr;
        for (const auto& kv : by_key_)
            if (!best || peak(kv.second) > peak(*best)) best = &kv.second;
        return best;
    }
    /// The held lights, in key order (the order the grid numbers them in does not depend on the hash table's)
    void lights(std::vector<Emitter>& out) const {
        out.clear();
        out.reserve(by_key_.size());
        for (const auto& kv : by_key_) out.push_back(kv.second);
        std::sort(out.begin(), out.end(), [](const Emitter& a, const Emitter& b) { return a.key < b.key; });
    }

    uint32_t cap = kCap;   // (the lights the list holds: the grid's capacity)

private:
    std::unordered_map<uint64_t, Emitter> by_key_;
};

/// Whether the camera's step is another place (a warp, a loading into another area) or the scene was away for a loading screen's length
inline bool area_changed(const float eye[3], const float last_eye[3], uint64_t frame, uint64_t last_frame) {
    if (last_frame != 0 && frame > last_frame + kGap) return true;
    const float dx = eye[0] - last_eye[0], dy = eye[1] - last_eye[1], dz = eye[2] - last_eye[2];
    return !(dx * dx + dy * dy + dz * dz <= kJump * kJump);
}

/// The record the passes read for a light: a sphere of the light's radius and range, or a pane's area light (its normal and area; inv_radius is one over the stop of its shadow rays)
inline rt_lights::GpuLight gpu_light(const Emitter& e) {
    rt_lights::GpuLight g{};
    for (int i = 0; i < 3; i++) g.position[i] = e.place[i], g.colour[i] = e.colour[i];
    g.inv_range = 1.0f / e.range;
    if (is_pane(e)) {
        g.inv_radius = 1.0f / kPaneStop, g.area = e.area;
        for (int i = 0; i < 3; i++) g.normal[i] = e.normal[i];
    } else {
        g.inv_radius = 1.0f / e.radius;
    }
    return g;
}

}  // namespace mkwvk::rt_emitters
