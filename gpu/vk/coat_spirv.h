// SPDX-License-Identifier: GPL-3.0-or-later
// A coat over whatever faces the sky (snow, ash, sand), inside the game's own lit fragment programs (gfx.coat, vk_coat.cpp): a
// fragment module's SPIR-V with its base colour turned to the coat's where the surface faces up, before the lighting reads it, so the
// coat takes the scene's own sun, shadows, lamps and ambient. Nothing of Vulkan here, so that tests/coat/coat_spirv.cpp can run it alone.
// It rests on what rt_roles_spirv.h and rt_gi_spirv.h found of the game's lit programs, all of one shape:
//     A_r, A_g, A_b   the loop-invariant, channel-specific factors of the lighting loop's diffuse accumulators: the base colour
//     N.y             the x of fma(x, 0.5, 0.5) in the sky / ground ambient hemi_c = fma(that, sky_c - ground_c, ground_c)
//     N.x, N.z        the two values that make a dot product with N.y most often (N . L, N . H, N . V)
//     a2              the one invariant factor the three specular accumulators share (the GGX term's roughness)
//     ambient_c       fma(probe_c, occlusion, hemi_c): the whole diffuse ambient, before the base colour
// Where the pixel is in the world is made here, from gl_FragCoord alone: v = 1 / FragCoord.w is the distance along the view, and the
// place (A + B x + C y) v from the eye, A, B, C the view's, in the coat's block. So every program has it, exactly as the game does it.
// At the first place on the way to the loop where all of them are made:
//     up    = the surface's own up, by the place's derivatives (a street's stones have a normal each; the street has one)
//     open  = not under what the shelter map says is over it, and not in water
//     cover = max(smooth(N.y + noise), smooth(up + noise)) * open * amount
//     A_c = mix(A_c, coat_c, cover);  a2 = mix(a2, rough, cover);  N = mix(N, up with the coat's own low relief, its flat share)
// and every later use of them takes the new values; the ambient's hue is moved towards grey under the coat (its light stays).
// Refused, never guessed: a module without the colour or the normal, one whose colour is a constant, or whose values are not all made
// on the way to the loop. A use before that place keeps the game's value. A module whose N.x and N.z are not told apart from every
// other pair keeps its normal, one whose ambient is not made after that place its ambient's hue. The three channels of the ambient are
// changed together or not at all: the compiler mixes their code, so what it made of one before the last was there is made right as
// well. Which of the colour's three is r, g and b is told by the sun's words, else by the samples they are made of, else by the
// ambient each is multiplied with; a module where none tells takes the coat's luminance in all three.
#pragma once

#include "rt_roles_spirv.h"

namespace coat_spirv {

/// The coat's descriptor set in a patched module: its bindings (the set's number is the caller's)
constexpr uint32_t kBlock = 0, kShelter = 1, kNoise = 2, kBindings = 3;

/// The coat's block, std140, as the shader reads it (vk_coat.cpp fills it once a frame)
struct Block {
    float across[4];   // (B: the place's step a pixel across, a metre of view distance; w: 1 / the shelter map's side in metres)
    float down[4];     // (C: the same a pixel down)
    float corner[4];   // (A: the same at the pixel 0, 0; w: the amount, 0 to 1)
    float eye[4];      // (the eye from the shelter map's corner, y from its base)
    float colour[4];   // (the coat's colour, linear; w: its luminance)
};
static_assert(sizeof(Block) == 80);

/// The noise image is tiled every kTile metres, the shelter map's step
constexpr float kTile = 16.0f;
constexpr float kShelterSide = 128.0f;   // (the shelter map's cells a side)

struct Look {
    float lo = 0.50f, hi = 0.80f;      // (the normal's y where the coat starts and where it is whole)
    float edge = 0.40f;                // (how far the noise moves that edge)
    float most = 0.97f;                // (the most it covers there; a broad flat surface, all)
    float flat_lo = 0.76f, flat_hi = 0.92f;   // (the same of the surface's own up; flat_hi 0: not asked, leaves and grass)
    float level = 0.94f;               // (how much of the normal's detail lies under the coat on such a surface)
    float relief = 0.80f;              // (the coat's own relief there: the noise's slope into the normal)
    float rough = 0.55f;
    float grey = 0.95f;                // (how far the ambient's hue goes to grey)
};
/// What the game draws with mesh programs, the leaves and the grass above all: a frosting, on each card's own normal
inline Look plants() {
    Look k;
    k.lo = 0.15f, k.hi = 0.80f, k.edge = 0.45f, k.most = 0.94f, k.flat_hi = 0.0f;
    return k;
}

struct Made {   // (what a patched module has, for the census and the tests)
    bool normal = false, ambient = false, ordered = false;   // (ordered: the colour's channels are told apart)
};

namespace detail {
namespace rr = rt_roles_spirv::detail;
namespace rd = rt_roles_spirv::detail::rd;
constexpr uint32_t kNone = rt_roles_spirv::kNone;
enum : uint32_t { kFma = 50, kInverseSqrt = 32, kFMix = 46, kSmoothStep = 49, kCross = 68, kFAbs = 4, kFloor = 8, kFMax = 40, kFClamp = 43 };
enum : uint32_t { OpDot = 148, OpVectorTimesScalar = 142, OpDPdx = 207, OpDPdy = 208, OpImageSampleImplicitLod = 87, OpImageSampleExplicitLod = 88, OpImageGather = 96 };

/// What the patch needs of a module, found
struct Found {
    uint32_t colour[3] = {0, 0, 0}, normal[3] = {0, 0, 0}, a2 = 0, hemi[3] = {0, 0, 0};
    bool ordered = false;
    uint32_t header = 0;   // (the loop's header block)
};

/// Where a value is there from: the block and the instruction after which it is (a phi: after its block's phis)
struct Place {
    uint32_t block = 0, after = 0;
    bool ok = false;
};
inline Place place_of(const rr::Mod& m, const rr::Cfg& g, uint32_t id) {
    const int32_t d = m.def_of(id);
    if (d < 0) return {};
    uint32_t i = static_cast<uint32_t>(d);
    if (i < g.first || i >= g.end || g.block_of[i] == kNone) return {};
    const uint32_t b = g.block_of[i];
    if (m.op(i) == rd::OpPhi)
        while (i + 1 < g.end && m.op(i + 1) == rd::OpPhi) i++;
    return {b, i, true};
}
/// Whether what stands after x is there at y as well
inline bool before(const rr::Cfg& g, const Place& x, const Place& y) { return x.block == y.block ? x.after <= y.after : g.dominates(x.block, y.block); }

struct Search {
    const rr::Mod& m;
    const rr::Cfg& g;
    mutable std::unordered_map<uint32_t, uint32_t> memo;

    uint32_t strip(uint32_t id) const {
        for (int guard = 0; guard < 32; guard++) {
            const uint32_t* c = m.is(id, rr::OpBitcast);
            if (!c) c = m.is(id, rd::OpCopyObject);
            if (!c) return id;
            id = c[3];
        }
        return id;
    }
    /// the one value a web of phis carries (a loop's carry of itself, the merge of two copies of one value), or the id itself
    uint32_t through(uint32_t given) const {
        const auto k = memo.find(given);
        return k != memo.end() ? k->second : memo[given] = web(strip(given));
    }
    uint32_t web(uint32_t id) const {
        uint32_t one = 0;
        std::vector<uint32_t> todo{id};
        std::unordered_set<uint32_t> seen;
        while (!todo.empty()) {
            const uint32_t x = strip(todo.back());
            todo.pop_back();
            if (!seen.insert(x).second) continue;
            if (seen.size() > 200) return id;
            if (const uint32_t* p = m.is(x, rd::OpPhi)) {
                for (uint32_t i = 3; i + 1 < (p[0] >> 16); i += 2) todo.push_back(p[i]);
                continue;
            }
            if (one && one != x) return id;
            one = x;
        }
        return one ? one : id;
    }
    /// f32 GLSL fma(x, y, z), or null
    const uint32_t* fma(uint32_t id) const {
        const uint32_t* a = m.is(id, rd::OpExtInst);
        return a && (a[0] >> 16) == 8 && a[3] == m.glsl && a[4] == kFma ? a : nullptr;
    }
    /// a load of a known word of a constant block
    bool word(uint32_t id, uint32_t* base, uint32_t* value) const {
        const uint32_t* l = m.is(strip(id), rd::OpLoad);
        const uint32_t* c = l ? m.is(l[3], rd::OpAccessChain) : nullptr;
        if (!c || (c[0] >> 16) != 6) return false;
        const auto k = m.value.find(c[5]);
        if (k == m.value.end()) return false;
        *base = c[3], *value = k->second;
        return true;
    }
    bool half(uint32_t id) const {
        const auto k = m.value.find(id);
        return k != m.value.end() && k->second == rr::as_bits(0.5f);
    }
    bool colour(Found& f) const {
        rr::Triple best;
        for (uint32_t b = 0; b < g.b.size(); b++) {
            if (g.b[b].merge_op != rd::OpLoopMerge) continue;
            rr::Finder fi(m, g);
            fi.lh = b, fi.lm = g.block_of_label(g.b[b].merge);
            if (fi.lm == kNone) continue;
            const auto acc = fi.accumulators();
            const int before = best.score;
            rr::best_triple(acc, best);
            if (best.score <= before) continue;
            rr::order_channels(fi, acc, best);
            f.header = b, f.a2 = 0;
            // (the specular's: three accumulators with the 1/pi factor whose only invariant factor is the same)
            std::unordered_map<uint32_t, int> alone;
            for (size_t i = 0; i < acc.size(); i++)
                if (acc[i].pi && acc[i].inv.size() == 1 && i != best.pick[0] && i != best.pick[1] && i != best.pick[2]) alone[acc[i].inv[0]]++;
            for (const auto& [id, n] : alone)
                if (n == 3) f.a2 = id;
        }
        for (int c = 0; c < 3; c++) f.colour[c] = best.id[c];
        f.ordered = best.ordered;
        return best.found && best.pi;
    }
    /// The colour's channels in the order r, g, b where the sun's words did not tell it (rr::order_channels): by the channels of the
    /// samples each is made of (rt_roles_spirv.h order_by_samples' rule: one assignment alone fits)
    void order_by_samples(Found& f) const {
        uint32_t m3[3] = {0, 0, 0};
        for (int c = 0; c < 3; c++) {
            std::vector<uint32_t> todo{f.colour[c]};
            std::unordered_set<uint32_t> seen;
            while (!todo.empty() && seen.size() < 4000) {
                const uint32_t x = strip(todo.back());
                todo.pop_back();
                const int32_t d = m.def_of(x);
                if (d < 0 || static_cast<uint32_t>(d) <= g.first || !seen.insert(x).second) continue;
                const uint32_t* a = m.a(static_cast<uint32_t>(d));
                const uint32_t op = a[0] & 0xffff;
                if (op == rd::OpLoad || op == rd::OpAccessChain) continue;
                if (op == rd::OpCompositeExtract && (a[0] >> 16) == 5)
                    if (const int32_t v = m.def_of(strip(a[3])); v >= 0) {
                        const uint32_t from = m.op(static_cast<uint32_t>(v));
                        if ((from >= OpImageSampleImplicitLod && from < OpImageGather) || from == rd::OpLoad) {
                            if (from != rd::OpLoad && a[4] < 3) m3[c] |= 1u << a[4];
                            continue;
                        }
                    }
                rd::ids_of(a, [&](uint32_t w) { if (w > 2) todo.push_back(a[w]); });
            }
        }
        put_in_order(f, m3);
    }
    /// ...else by the ambient's: each of its channels, known by its constant words, is multiplied with the colour's
    void order_by_ambient(Found& f, const uint32_t (&ambient)[3]) const {
        uint32_t m3[3] = {0, 0, 0};
        for (uint32_t i = g.first; i < g.end; i++) {
            const uint32_t* a = m.a(i);
            const uint32_t* t = m.op(i) == rd::OpExtInst ? fma(a[2]) : nullptr;
            if (!t && m.op(i) != rr::OpFMul) continue;
            const uint32_t x = through(t ? t[5] : a[3]), y = through(t ? t[6] : a[4]);
            for (int c = 0; c < 3; c++)
                for (int k = 0; k < 3; k++)
                    if ((x == ambient[k] && y == through(f.colour[c])) || (y == ambient[k] && x == through(f.colour[c]))) m3[c] |= 1u << k;
        }
        put_in_order(f, m3);
    }
    void put_in_order(Found& f, const uint32_t (&m3)[3]) const {
        uint32_t chan[3], to[3];
        if (!rr::unique_permutation(m3, chan)) return;
        for (int c = 0; c < 3; c++) to[chan[c]] = f.colour[c];
        std::copy(to, to + 3, f.colour), f.ordered = true;
    }
    /// N.y, and the three hemisphere terms
    bool normal(Found& f) const {
        for (uint32_t i = g.first; i < g.end; i++) {
            const uint32_t* a = m.op(i) == rd::OpExtInst ? fma(m.a(i)[2]) : nullptr;
            uint32_t ground = 0, sky = 0, wg = 0, ws = 0;
            if (!a || !word(a[7], &ground, &wg) || wg < 296 || wg > 298) continue;
            const uint32_t* d = m.is(strip(a[6]), rr::OpFAdd);
            if (!d) continue;
            if (!(word(d[3], &sky, &ws) && ws == wg - 4 && sky == ground) && !(word(d[4], &sky, &ws) && ws == wg - 4 && sky == ground)) continue;
            const uint32_t* h = fma(through(a[5]));   // (some make it before the loop and carry it round)
            if (!h || !half(h[6]) || !half(h[7])) continue;
            const uint32_t y = through(h[5]);
            if (f.normal[1] && f.normal[1] != y) continue;
            f.normal[1] = y;
            if (!f.hemi[wg - 296]) f.hemi[wg - 296] = a[2];
        }
        return f.normal[1] != 0;
    }
    /// N.x and N.z (either way round: all that is done to them is the same): of every sum of three products with N.y in one, the two
    /// factors of the others met together most often. False: no pair stands out
    bool beside_y(Found& f) const {
        std::unordered_map<uint64_t, int> met;
        const auto free = [&](uint32_t id) { return !m.value.count(id) && m.def_of(id) >= 0 && static_cast<uint32_t>(m.def_of(id)) > g.first; };
        for (uint32_t i = g.first; i < g.end; i++) {
            if (m.op(i) != rd::OpExtInst) continue;
            const uint32_t* o = fma(m.a(i)[2]);
            const uint32_t* n = o ? fma(strip(o[7])) : nullptr;
            const uint32_t* p = n ? m.is(strip(n[7]), rr::OpFMul) : nullptr;
            if (!p) continue;
            const uint32_t t[3][2] = {{through(o[5]), through(o[6])}, {through(n[5]), through(n[6])}, {through(p[3]), through(p[4])}};
            int in = -1;
            for (int k = 0; k < 3; k++)
                if ((t[k][0] == f.normal[1]) != (t[k][1] == f.normal[1])) in = in < 0 ? k : 3;
            if (in < 0 || in > 2) continue;
            const uint32_t *u = t[(in + 1) % 3], *v = t[(in + 2) % 3];
            for (int j = 0; j < 4; j++) {
                const uint32_t x = u[j & 1], z = v[j >> 1];
                if (x != z && free(x) && free(z)) met[static_cast<uint64_t>(std::min(x, z)) << 32 | std::max(x, z)]++;
            }
        }
        uint64_t best = 0;
        int most = 1;
        bool alone = false;
        for (const auto& [k, n] : met)
            if (n > most) best = k, most = n, alone = true;
            else if (n == most) alone = false;
        if (!alone) return false;
        f.normal[0] = static_cast<uint32_t>(best >> 32), f.normal[2] = static_cast<uint32_t>(best);
        return true;
    }
    /// The instruction of each channel's whole ambient: the fma whose last operand is its hemisphere term, else that term
    bool ambient(const Found& f, uint32_t (&at)[3]) const {
        if (!f.hemi[0] || !f.hemi[1] || !f.hemi[2]) return false;
        for (int c = 0; c < 3; c++) at[c] = static_cast<uint32_t>(m.def_of(f.hemi[c]));
        bool sum[3] = {};
        for (uint32_t i = g.first; i < g.end; i++) {
            const uint32_t* a = m.op(i) == rd::OpExtInst ? fma(m.a(i)[2]) : nullptr;
            if (!a) continue;
            for (int c = 0; c < 3; c++)
                if (!sum[c] && through(a[7]) == f.hemi[c]) at[c] = i, sum[c] = true;
        }
        return sum[0] == sum[1] && sum[1] == sum[2] && at[0] != at[1] && at[1] != at[2] && at[0] != at[2];
    }
    /// Whether every use of the value (or of a bit-cast of it) but one comes after x. That one, if there is one, is a product or a sum
    /// the value stands in once: *early its instruction, *by what it is multiplied with (0: a sum)
    bool used_after(uint32_t id, const Place& x, uint32_t* early, uint32_t* by) const {
        *early = 0, *by = 0;
        for (uint32_t i = g.first; i < g.end; i++) {
            const uint32_t b = g.block_of[i];
            if (b == kNone || m.op(i) == rr::OpBitcast || m.op(i) == rd::OpCopyObject || (b == x.block ? i > x.after : g.dominates(x.block, b))) continue;
            const uint32_t* a = m.a(i);
            std::vector<uint32_t> in;
            rd::ids_of(a, [&](uint32_t w) { if (w > 2 && strip(a[w]) == id) in.push_back(w); });
            if (in.empty()) continue;
            if (*early || in.size() > 1) return false;
            const uint32_t* f = m.op(i) == rd::OpExtInst ? fma(a[2]) : nullptr;
            if (m.op(i) == rr::OpFMul) *by = a[in[0] == 3 ? 4 : 3];
            else if (f && in[0] < 7) *by = a[in[0] == 5 ? 6 : 5];
            else if (!f && m.op(i) != rr::OpFAdd) return false;
            *early = i;
        }
        return true;
    }
};

/// Straight-line code, and the globals it needs: a type the module has is used, never declared again
struct Code {
    const rr::Mod& m;
    std::vector<uint32_t>& w;
    std::vector<uint32_t>& globals;
    uint32_t& bound;
    uint32_t f32 = 0;
    std::unordered_map<uint32_t, uint32_t> constants;

    /// a type (or, with own, a global of the coat's alone), by its operands after the id
    uint32_t type(uint32_t code, std::initializer_list<uint32_t> operands, bool own = false) {
        const auto same = [&](const uint32_t* a) {
            return (a[0] & 0xffff) == code && (a[0] >> 16) == operands.size() + 2 && std::equal(operands.begin(), operands.end(), a + 2);
        };
        if (!own) {
            for (uint32_t i = 0; i < m.at.size() && m.op(i) != rd::OpFunction; i++)
                if (same(m.a(i))) return m.a(i)[1];
            for (size_t at = 0; at < globals.size(); at += globals[at] >> 16)
                if (same(&globals[at])) return globals[at + 1];
        }
        const uint32_t id = bound++;
        globals.push_back(static_cast<uint32_t>(operands.size() + 2) << 16 | code), globals.push_back(id);
        globals.insert(globals.end(), operands);
        return id;
    }
    uint32_t variable(uint32_t pointer, uint32_t storage) {
        const uint32_t id = bound++;
        globals.insert(globals.end(), {4u << 16 | rd::OpVariable, pointer, id, storage});
        return id;
    }
    uint32_t constant(uint32_t of, uint32_t bits) {
        const uint32_t id = bound++;
        globals.insert(globals.end(), {4u << 16 | rd::OpConstant, of, id, bits});
        return id;
    }
    uint32_t emit(uint32_t code, uint32_t of, std::initializer_list<uint32_t> operands) {
        const uint32_t id = bound++;
        w.push_back(static_cast<uint32_t>(operands.size() + 3) << 16 | code);
        w.push_back(of), w.push_back(id);
        w.insert(w.end(), operands);
        return id;
    }
    uint32_t k(float v) {
        uint32_t& id = constants[rr::as_bits(v)];
        return id ? id : id = constant(f32, rr::as_bits(v));
    }
    uint32_t add(uint32_t a, uint32_t b) { return emit(rr::OpFAdd, f32, {a, b}); }
    uint32_t sub(uint32_t a, uint32_t b) { return emit(rr::OpFSub, f32, {a, b}); }
    uint32_t mul(uint32_t a, uint32_t b) { return emit(rr::OpFMul, f32, {a, b}); }
    uint32_t ext(uint32_t n, uint32_t a) { return emit(rd::OpExtInst, f32, {m.glsl, n, a}); }
    uint32_t max(uint32_t a, uint32_t b) { return emit(rd::OpExtInst, f32, {m.glsl, kFMax, a, b}); }
    uint32_t mix(uint32_t a, uint32_t b, uint32_t t) { return emit(rd::OpExtInst, f32, {m.glsl, kFMix, a, b, t}); }
    uint32_t smooth(float lo, float hi, uint32_t x) { return emit(rd::OpExtInst, f32, {m.glsl, kSmoothStep, k(lo), k(hi), x}); }
    uint32_t less(uint32_t a) { return sub(k(1.0f), a); }
    uint32_t lane(uint32_t v, uint32_t c) { return emit(rd::OpCompositeExtract, f32, {v, c}); }
};
}   // namespace detail

/// in: a fragment module. out: the same with the coat in it, its set number `set` (true); else out is left alone and *why says what was
/// missing. *made: what else of the module took it
inline bool patch(const std::vector<uint32_t>& in, std::vector<uint32_t>& out, uint32_t set, const Look& look, const char** why = nullptr,
                  Made* made = nullptr) {
    using namespace detail;
    const char* dummy;
    const char*& reason = why ? *why : dummy;
    rr::Mod m;
    if (rr::read_module(in.data(), in.size(), m) != rt_roles_spirv::Reason::kFound || m.model != 4 || !m.glsl) return reason = "not a fragment module", false;
    rr::Cfg g(m);
    if (!g.read()) return reason = "blocks not read", false;
    const Search s{m, g, {}};
    Found f;
    if (!s.colour(f)) return reason = "no base colour", false;
    if (!s.normal(f)) return reason = "no normal", false;
    s.beside_y(f);
    uint32_t sums[3] = {};
    const bool lit_around = s.ambient(f, sums);
    if (!f.ordered) s.order_by_samples(f);
    if (!f.ordered && lit_around) s.order_by_ambient(f, {m.a(sums[0])[2], m.a(sums[1])[2], m.a(sums[2])[2]});

    // ---- the place: after the last of the values, all on the way to the loop
    const Place header{f.header, g.b[f.header].first, true};
    Place at;
    const auto on_the_way = [&](uint32_t id) {
        const Place p = place_of(m, g, id);
        return p.ok && p.block != header.block && g.dominates(p.block, header.block);
    };
    const auto take = [&](uint32_t id) {
        if (!on_the_way(id)) return false;
        const Place p = place_of(m, g, id);
        if (!at.ok || before(g, at, p)) at = p;
        return true;   // (two places that both dominate the header are in one line)
    };
    for (int c = 0; c < 3; c++)
        if (!take(f.colour[c])) return reason = "the colour is not made on the way to the loop", false;
    if (!take(f.normal[1])) return reason = "the normal is not made on the way to the loop", false;
    if (f.a2 && !take(f.a2)) f.a2 = 0;
    const bool turned = f.normal[0] && on_the_way(f.normal[0]) && on_the_way(f.normal[2]);
    if (turned) take(f.normal[0]), take(f.normal[2]);

    // ---- the ids each new value stands for: the value's own and its bit-casts. 0 to 2 the colour, 3 a2, 4 to 6 the normal,
    // 7 to 9 the ambient, from 10 what was made of each of its channels early
    enum { kColour = 0, kA2 = 3, kNormal = 4, kAmbient = 7, kEarly = 10, kEarlyMost = 4, kTargets = kEarly + 3 * kEarlyMost };
    uint32_t targets[kTargets] = {f.colour[0], f.colour[1], f.colour[2], f.a2};
    if (turned)
        for (int c = 0; c < 3; c++) targets[kNormal + c] = f.normal[c];
    // (the ambient: its three values after the place, its new ones made after the last of them, each on the way to the next. A channel's
    // may be used before that, the compiler mixing the three channels' code, as long as it is a line of products and sums, each used
    // once: what they made is made right there too. All three channels are changed, or none: two of three would be a hue of its own)
    uint32_t tint_after = 0, early[3][kEarlyMost] = {}, by_early[3][kEarlyMost] = {};
    if (lit_around) {
        Place last = place_of(m, g, m.a(sums[0])[2]);
        for (const uint32_t i : {sums[1], sums[2]})
            if (const Place p = place_of(m, g, m.a(i)[2]); before(g, last, p)) last = p;
        bool good = true;
        for (const uint32_t i : sums) {
            const Place p = place_of(m, g, m.a(i)[2]);
            good = good && p.ok && before(g, at, p) && before(g, p, last);
        }
        for (int c = 0; c < 3 && good; c++) {
            uint32_t id = m.a(sums[c])[2];
            for (int n = 0; good && id; n++) {
                uint32_t use = 0, by = 0;
                good = s.used_after(id, last, &use, &by) && (!use || (n < kEarlyMost && before(g, place_of(m, g, m.a(use)[2]), last)));
                id = good && use ? m.a(use)[2] : 0;
                if (id) early[c][n] = id, by_early[c][n] = by;
            }
        }
        if (good) {
            tint_after = last.after;
            for (int c = 0; c < 3; c++) {
                targets[kAmbient + c] = m.a(sums[c])[2];
                for (int n = 0; n < kEarlyMost; n++) targets[kEarly + c * kEarlyMost + n] = early[c][n];
            }
        }
    }
    std::unordered_map<uint32_t, int> stands;   // (id -> target)
    for (int t = 0; t < kTargets; t++)
        if (targets[t] && !stands.emplace(s.strip(targets[t]), t).second) return reason = "two of its values are one", false;
    for (uint32_t i = g.first; i < g.end; i++)
        if (m.op(i) == rr::OpBitcast || m.op(i) == rd::OpCopyObject)
            if (const auto k = stands.find(s.strip(m.a(i)[2])); k != stands.end()) stands.emplace(m.a(i)[2], k->second);

    const auto type_of = [&](uint32_t id) { return m.a(static_cast<uint32_t>(m.def_of(id)))[1]; };
    uint32_t frag_coord = 0;
    for (const auto& [id, what] : m.builtin)
        if (what == 15 && m.is(id, rd::OpVariable)) frag_coord = id;

    // ---- the globals
    uint32_t bound = in[3];
    std::vector<uint32_t> body, tint, globals, decorations;
    Code o{m, body, globals, bound, 0, {}};
    const uint32_t f32 = o.f32 = o.type(rd::OpTypeFloat, {32}), u32 = o.type(rd::OpTypeInt, {32, 0});
    const uint32_t v2 = o.type(rd::OpTypeVector, {f32, 2}), v3 = o.type(rd::OpTypeVector, {f32, 3}), v4 = o.type(rd::OpTypeVector, {f32, 4});
    const auto decorate = [&](std::initializer_list<uint32_t> words, uint32_t code = rd::OpDecorate) {
        decorations.push_back(static_cast<uint32_t>(words.size() + 1) << 16 | code);
        decorations.insert(decorations.end(), words);
    };
    const bool own_coord = !frag_coord;
    if (own_coord) {
        frag_coord = o.variable(o.type(rd::OpTypePointer, {1, v4}), 1);
        decorate({frag_coord, 11, 15});   // (BuiltIn FragCoord)
    }
    const uint32_t block_t = o.type(rd::OpTypeStruct, {v4, v4, v4, v4, v4}, true);
    decorate({block_t, 2});   // (Block)
    for (uint32_t i = 0; i < 5; i++) decorate({block_t, i, 35, 16 * i}, rd::OpMemberDecorate);
    const uint32_t block = o.variable(o.type(rd::OpTypePointer, {2, block_t}), 2), row = o.type(rd::OpTypePointer, {2, v4});
    const uint32_t image = o.type(rd::OpTypeImage, {f32, 1, 0, 0, 0, 1, 0}), sampled = o.type(rd::OpTypeSampledImage, {image});
    const uint32_t sampled_ptr = o.type(rd::OpTypePointer, {0, sampled});
    const uint32_t shelter = o.variable(sampled_ptr, 0), noise = o.variable(sampled_ptr, 0);
    const uint32_t vars[kBindings] = {block, shelter, noise};
    for (uint32_t i = 0; i < kBindings; i++) decorate({vars[i], 34, set}), decorate({vars[i], 33, i});   // (DescriptorSet, Binding)

    // ---- the code
    const auto as_f = [&](uint32_t id) { return type_of(id) == f32 ? id : o.emit(rr::OpBitcast, f32, {id}); };
    const auto extended = [&](uint32_t of, uint32_t n, std::initializer_list<uint32_t> xs) {
        const uint32_t id = bound++;
        body.push_back(static_cast<uint32_t>(xs.size() + 5) << 16 | rd::OpExtInst), body.push_back(of), body.push_back(id);
        body.push_back(m.glsl), body.push_back(n), body.insert(body.end(), xs);
        return id;
    };
    uint32_t rows[5];
    for (uint32_t i = 0; i < 5; i++) rows[i] = o.emit(rd::OpLoad, v4, {o.emit(rd::OpAccessChain, row, {block, o.constant(u32, i)})});
    const auto xyz = [&](uint32_t v) { return o.emit(rd::OpVectorShuffle, v3, {v, v, 0, 1, 2}); };
    const auto times = [&](uint32_t v, uint32_t by) { return o.emit(OpVectorTimesScalar, v3, {v, by}); };
    const uint32_t fc = o.emit(rd::OpLoad, v4, {frag_coord});
    // (the place, from the eye; its step over the picture)
    const uint32_t line = o.emit(rr::OpFAdd, v3, {xyz(rows[2]), o.emit(rr::OpFAdd, v3, {times(xyz(rows[0]), o.lane(fc, 0)), times(xyz(rows[1]), o.lane(fc, 1))})});
    const uint32_t rel = times(line, o.emit(rr::OpFDiv, f32, {o.k(1.0f), o.lane(fc, 3)}));
    const uint32_t here = o.emit(rr::OpFAdd, v3, {rel, xyz(rows[3])}), y = o.lane(here, 1);
    const uint32_t plan = o.emit(rd::OpVectorShuffle, v2, {here, here, 0, 2});
    const auto look_up = [&](uint32_t what, uint32_t uv, bool plain) {
        const uint32_t i = o.emit(rd::OpLoad, sampled, {what});
        return plain ? o.emit(OpImageSampleExplicitLod, v4, {i, uv, 2, o.k(0.0f)}) : o.emit(OpImageSampleImplicitLod, v4, {i, uv});
    };
    const uint32_t drifts = look_up(noise, o.emit(OpVectorTimesScalar, v2, {plan, o.k(1.0f / kTile)}), false);
    const uint32_t n = o.sub(o.lane(drifts, 0), o.k(0.5f));
    // (what is open to the sky: the map's r the height of what is over the place, g the water's, b how sure of both it is)
    // The heights at a roof's edge are far apart, and a height between the two says nothing: each of the sixteen cells around the place is
    // asked by itself whether it is over it, and the answers are blended. So a post, a branch or a wall shelters nothing (at its
    // foot half of the cells are over the place), and the coat thins out over the first two metres under a roof, the noise wandering that edge
    const uint32_t uv = o.emit(OpVectorTimesScalar, v2, {plan, o.lane(rows[0], 3)});
    const uint32_t over = look_up(shelter, uv, true);
    uint32_t part[2], corner[2][2];
    for (uint32_t c = 0; c < 2; c++) {
        const uint32_t in_cells = o.sub(o.mul(o.lane(uv, c), o.k(kShelterSide)), o.k(0.5f)), low = o.ext(kFloor, in_cells);
        part[c] = o.sub(in_cells, low);
        for (uint32_t side = 0; side < 2; side++) corner[c][side] = o.mul(o.add(low, o.k(side ? 2.0f : 0.0f)), o.k(1.0f / kShelterSide));
    }
    const auto four_of = [&](float v) { const uint32_t k = o.k(v); return o.emit(rd::OpCompositeConstruct, v4, {k, k, k, k}); };
    const uint32_t none = four_of(0.0f), all = four_of(1.0f);
    // (over the place by 0.6 to 1.6 m: the surface itself, and what lies on it, is under nothing)
    const uint32_t from = o.add(y, o.k(0.6f)), least = o.emit(rd::OpCompositeConstruct, v4, {from, from, from, from});
    const uint32_t map = o.emit(rd::OpLoad, sampled, {shelter});
    uint32_t row_sum[2][2];   // (the answers of the cells, the two columns of each half blended by where the place is: [half z][row])
    for (uint32_t z = 0; z < 2; z++) {
        for (uint32_t x = 0; x < 2; x++) {
            // (asked for at the corner the four meet in: at the place itself the sampler's rounding may take the next four on a cell's edge)
            const uint32_t meet = o.emit(rd::OpCompositeConstruct, v2, {corner[0][x], corner[1][z]});
            const uint32_t high = o.emit(rr::OpFSub, v4, {o.emit(OpImageGather, v4, {map, meet, o.constant(u32, 0)}), least});
            const uint32_t is = extended(v4, kFClamp, {high, none, all});   // (0 1, 1 1, 1 0, 0 0)
            for (uint32_t r = 0; r < 2; r++) {
                const uint32_t left = o.lane(is, r ? 0 : 3), right = o.lane(is, r ? 1 : 2);
                // (a tent three cells wide: the outer columns by the share of the place, the inner ones whole)
                const uint32_t outer = x ? o.mul(right, part[0]) : o.mul(left, o.less(part[0]));
                const uint32_t both = o.add(outer, x ? left : right);
                if (!x) row_sum[z][r] = both;
                else row_sum[z][r] = o.add(row_sum[z][r], both);
            }
        }
    }
    const uint32_t inner = o.add(row_sum[0][1], row_sum[1][0]);
    const uint32_t outer = o.add(o.mul(row_sum[0][0], o.less(part[1])), o.mul(row_sum[1][1], part[1]));
    const uint32_t blend = o.mul(o.add(inner, outer), o.k(1.0f / 9.0f));
    // (the noise only where there is an edge: none far in, where nothing may lie)
    const uint32_t under = o.smooth(0.60f, 0.98f, o.add(blend, o.mul(o.mul(n, o.k(1.2f)), o.less(blend)))), dry = o.smooth(0.05f, 0.20f, o.sub(y, o.lane(over, 1)));
    const uint32_t open = o.less(o.mul(o.lane(over, 2), o.less(o.mul(o.less(under), dry))));
    // (how much lies there)
    const uint32_t ny = as_f(f.normal[1]);
    uint32_t share = o.mul(o.smooth(look.lo, look.hi, o.add(ny, o.mul(n, o.k(look.edge)))), o.k(look.most)), level = 0;
    const uint32_t there = o.mul(o.lane(rows[2], 3), open);
    if (look.flat_hi > 0) {
        const uint32_t face = extended(v3, kCross, {o.emit(OpDPdx, v3, {rel}), o.emit(OpDPdy, v3, {rel})});
        const uint32_t up = o.mul(o.ext(kFAbs, o.lane(face, 1)), o.ext(kInverseSqrt, o.add(o.emit(OpDot, f32, {face, face}), o.k(1e-20f))));
        // (a face turned down, a ceiling, has a normal that says so)
        const uint32_t broad = o.mul(o.smooth(look.flat_lo, look.flat_hi, o.add(up, o.mul(n, o.k(0.15f)))), o.smooth(0.0f, 0.25f, ny));
        share = o.max(share, broad);
        level = o.mul(o.mul(broad, there), o.k(look.level));
    }
    const uint32_t cover = o.mul(share, there);
    uint32_t to[kTargets] = {}, to_u[kTargets] = {};
    const uint32_t shade = o.add(o.k(1.0f), o.mul(n, o.k(0.25f)));
    // (a module whose colour's channels are not told apart takes the coat's lightness in all three, its w: a grey of its own, no wrong hue)
    for (uint32_t t = 0; t < 3; t++) to[t] = o.mix(as_f(targets[t]), o.mul(o.lane(rows[4], f.ordered ? t : 3), shade), cover);
    if (f.a2) to[kA2] = o.mix(as_f(f.a2), o.k(look.rough), cover);
    if (turned && level) {
        const auto drift = [&](uint32_t c) { return o.mul(o.sub(o.lane(drifts, c), o.k(0.5f)), o.k(look.relief)); };
        to[kNormal] = o.mix(as_f(f.normal[0]), drift(1), level);
        to[kNormal + 1] = o.mix(ny, o.k(0.98f), level);
        to[kNormal + 2] = o.mix(as_f(f.normal[2]), drift(2), level);
    } else {
        for (int c = 0; c < 3; c++)
            if (targets[kNormal + c]) stands.erase(s.strip(targets[kNormal + c])), targets[kNormal + c] = 0;
        for (auto i = stands.begin(); i != stands.end();) i = i->second >= kNormal && i->second < kAmbient ? stands.erase(i) : std::next(i);
    }
    for (int t = 0; t < kAmbient; t++)
        if (to[t]) to_u[t] = o.emit(rr::OpBitcast, u32, {to[t]});
    if (tint_after) {
        Code q{m, tint, globals, bound, f32, {}};
        uint32_t was[3];
        for (int c = 0; c < 3; c++) was[c] = type_of(targets[kAmbient + c]) == f32 ? targets[kAmbient + c] : q.emit(rr::OpBitcast, f32, {targets[kAmbient + c]});
        const uint32_t light = q.add(q.mul(was[0], q.k(0.2126f)), q.add(q.mul(was[1], q.k(0.7152f)), q.mul(was[2], q.k(0.0722f))));
        // (sooner than the cover, 1 - (1 - cover)^4: a thin coat is already lighter, and a coloured light would show the most there)
        const uint32_t bare = q.less(cover), bare2 = q.mul(bare, bare), by = q.mul(q.less(q.mul(bare2, bare2)), q.k(look.grey));
        for (int c = 0; c < 3; c++) to[kAmbient + c] = q.mix(was[c], light, by), to_u[kAmbient + c] = q.emit(rr::OpBitcast, u32, {to[kAmbient + c]});
        for (int c = 0; c < 3; c++) {
            uint32_t more = q.sub(to[kAmbient + c], was[c]);
            for (int n = 0; n < kEarlyMost && early[c][n]; n++) {
                const int t = kEarly + c * kEarlyMost + n;
                if (uint32_t by = by_early[c][n]) {
                    // (what it was multiplied with may be the coat's by then: the colour)
                    if (const auto k = stands.find(by); k != stands.end() && k->second < kAmbient) by = to[k->second];
                    more = q.mul(more, by);
                }
                to[t] = q.add(targets[t], more), to_u[t] = q.emit(rr::OpBitcast, u32, {to[t]});
            }
        }
    }

    // ---- the module again
    const uint32_t tint_block = tint_after ? g.block_of[tint_after] : kNone;
    const auto after = [&](uint32_t i, int t) {   // (the instruction runs after the new value of target t)
        const uint32_t b = g.block_of[i];
        const uint32_t from = t >= kAmbient ? tint_block : at.block, last = t >= kAmbient ? tint_after : at.after;
        return b != kNone && (b == from ? i > last : g.dominates(from, b));
    };
    out.clear();
    out.reserve(in.size() + body.size() + tint.size() + globals.size() + decorations.size() + 8);
    out.insert(out.end(), in.begin(), in.begin() + 5);
    bool types_done = false, decorated = false;
    for (uint32_t i = 0; i < m.at.size(); i++) {
        const uint32_t* a = m.a(i);
        const uint32_t count = m.len(i), code = m.op(i);
        // (the decorations before the first type; the types and constants before the first function: a helper's may stand before the entry's)
        if (!decorated && code >= rd::OpTypeVoid && code <= rd::OpTypePointer) out.insert(out.end(), decorations.begin(), decorations.end()), decorated = true;
        if (code == rd::OpFunction && !types_done) out.insert(out.end(), globals.begin(), globals.end()), types_done = true;
        const size_t start = out.size();
        out.insert(out.end(), a, a + count);
        if (code == rd::OpEntryPoint) {   // (SPIR-V 1.4 on: every global the entry point uses is in its interface)
            out.insert(out.end(), {block, shelter, noise});
            if (own_coord) out.push_back(frag_coord);
            out[start] = static_cast<uint32_t>(out.size() - start) << 16 | code;
        }
        const auto swap = [&](uint32_t w, auto&& runs_after) {
            const auto k = stands.find(a[w]);
            if (k == stands.end() || !runs_after(k->second)) return;
            const uint32_t t = type_of(a[w]);
            if (t == f32) out[start + w] = to[k->second];
            else if (t == u32) out[start + w] = to_u[k->second];
        };
        if (i > g.first && i < g.end) {
            if (code == rd::OpPhi) {
                for (uint32_t w = 3; w + 1 < count; w += 2)
                    if (const uint32_t from = g.block_of_label(a[w + 1]); from != kNone)
                        swap(w, [&](int t) { return g.dominates(t >= kAmbient ? tint_block : at.block, from); });
            } else {
                rd::ids_of(a, [&](uint32_t w) { if (w > 2 || rd::shape_of(code).result == 0) swap(w, [&](int t) { return after(i, t); }); });
            }
        }
        if (i == at.after) out.insert(out.end(), body.begin(), body.end());
        if (tint_after && i == tint_after) out.insert(out.end(), tint.begin(), tint.end());
    }
    out[3] = bound;
    if (made) made->normal = turned && level, made->ambient = tint_after != 0, made->ordered = f.ordered;
    return true;
}

/// The coat's set in a module patched with `from`, numbered `to` (the sets of what is patched into it after are known only then)
inline void set_number(std::vector<uint32_t>& spirv, uint32_t from, uint32_t to) {
    for (size_t at = 5; at < spirv.size() && spirv[at] >> 16; at += spirv[at] >> 16)
        if (spirv[at] == (4u << 16 | detail::rd::OpDecorate) && spirv[at + 2] == 34 && spirv[at + 3] == from) spirv[at + 3] = to;
}

}   // namespace coat_spirv
