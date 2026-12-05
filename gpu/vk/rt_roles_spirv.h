// SPDX-License-Identifier: GPL-3.0-or-later
// Ray-traced hits' true colours: how the game forms a surface's BASE COLOUR, read from a lit fragment program's finished SPIR-V
// (and the vertex stage's). Nothing of Vulkan here, so that tests/rt_roles_spirv_test.cpp can run it alone, and a census over a program
// cache can too (the family of rt_gi_spirv.h, rt_refl_spirv.h and the lamp recogniser: recognise, and refuse rather than guess).
//
// Where the colour is found. Every lit program of the game ends in the same lighting: a clustered loop over the sun and the lamps that
// adds, per light and per colour channel, into accumulators carried by the loop's header,
//     diffuse_c += (A_c * s) * (L_c * m) * (w / pi)         // L_c the light's colour, A_c the surface's colour, the rest per light
//     spec_c    += L_c * f                                   // (and a translucency lobe with sqrt(A_c) and a tint)
// A_c is loop-invariant (the loop carries it as a phi of itself) and it is the one invariant factor that differs from one channel to
// the next in the diffuse accumulators. That is where lighting meets the base colour: the analysis finds the three accumulators of that
// shape (a term with the 1/pi factor, a light colour factor, and exactly one channel-specific invariant factor), and lifts A_r, A_g, A_b.
//
// What is lifted. Not a guess at a formula: the arithmetic itself, as a DAG of nodes (Roles::nodes), exact up to the lifting's
// peepholes (a perspective restore `(1/w) * (v * w)` is cancelled, a bit-cast pair is dropped, a sign-bit xor is a negation, a
// diamond's phi is a select by the diamond's own condition, a loop-invariant phi is its initial value, an arm the translator computes
// but a nested select on the negated condition never takes is dropped). Leaves: a literal, a word of a constant block (the draw's) or of a
// table in one (read at a computed index), a word of a storage block, a vertex attribute (the vertex stage's input), a varying (the
// fragment stage's input, with the vertex stage's expression for it), the fragment position and front-facing flag, a texture's size, and a
// channel of a texture sample (which descriptor, which coordinate). Interior: float and integer-word arithmetic, conversions, min, max,
// sqrt, exp2, log2, a select by a condition, comparisons, derivatives. Any other instruction in the cone of what is lifted is a refusal,
// with the opcode and the reason. Nothing is approximated. Two places where the game's own structure is read, and said so in the Roles:
// a diamond around a loop (the decal / cluster-list overlay the translator skips when the list is empty) is taken as the value without the
// loop (Roles::skipped_loops), and a base colour whose only leaves are per-pixel terms is no surface colour and is refused.
//
// What the recipe is then good for is a classification of that DAG (roles_class, on the cone with the draw's switches off): what is per
// draw (constant words), per vertex (attributes, varyings that are an attribute itself), per sample (the texture and its coordinate:
// identity or a 2x3 matrix of constant words on an attribute) and what is per pixel (a varying that is derived, such as a normal, the
// fragment position, a sample at a coordinate the fragment stage makes). A draw-time evaluator reads the draw's words and makes the matrix;
// a hit shader samples the textures and runs the tree.
//
// Also found, separately and as cheaply as it can be told: the discard's condition (and which texture channel it compares with what),
// and the normal map (the sample whose x and y go through the decode 2x - 1). The channels' order (r, g, b) is told by the sun's colour
// words each accumulator's light starts from, or by the texture channels the trees read; Roles::channels_known says whether it was.
//
// Names. The constant block of a word (c5), a descriptor (fs_tex2_20 = the texture at c2 + 0x20) and a storage block come from the
// module's own OpName (the translator writes them; a module without them is refused). Locations come from the Location decorations.
#pragma once

#include "rt_roles_lift.h"

namespace rt_roles_spirv {
namespace detail {

// ---------------------------------------------------------------- finding the base colour in the lighting loop

/// f(id) for the value operands of the instruction at di (not its type, its literals or a phi's labels); false: not an instruction the
/// table knows
template <class F>
inline bool operand_ids(const Mod& m, uint32_t di, F&& f) {
    const uint32_t* a = m.a(di);
    const uint32_t count = m.len(di), code = m.op(di);
    if (code == rd::OpPhi) {
        for (uint32_t i = 3; i + 1 < count; i += 2) f(a[i]);
        return true;
    }
    const rd::Shape s = rd::shape_of(code);
    if (!s.known()) return false;
    const uint32_t from = std::max<uint32_t>(static_cast<uint32_t>(s.from), s.result == 2 ? 3u : 1u);
    const uint32_t to = s.to < 0 ? count : std::min<uint32_t>(static_cast<uint32_t>(s.to), count);
    for (uint32_t i = from; i < to; i++) f(a[i]);
    if (s.more)
        for (uint32_t i = static_cast<uint32_t>(s.more); i < count; i++) f(a[i]);
    return true;
}

/// One accumulator of the lighting loop: header phi `phi`, adding a product each iteration. inv: the product's loop-invariant factors
/// (canonical ids), lits: how many literal factors it has, pi: one of them is 1/pi
struct Accum {
    uint32_t phi = 0, order = 0, lits = 0;
    bool pi = false;
    std::vector<uint32_t> inv;
    std::vector<uint32_t> lights;   // (its variant factors: one of them is the light's colour, where the sun's colour and a lamp's meet)
};

struct Finder {
    const Mod& m;
    const Cfg& cfg;
    uint32_t lh = 0, lm = 0;                       // (the loop's header and merge blocks)
    std::unordered_map<uint32_t, int8_t> memo;

    Finder(const Mod& mod, const Cfg& c) : m(mod), cfg(c) {}
    bool in_loop(uint32_t blk) const { return blk != kNone && blk >= lh && blk < lm && cfg.dominates(lh, blk); }

    /// a bit-cast or copy stripped, and a header phi that carries its own value on to its initial value
    uint32_t canon(uint32_t id) const {
        for (int guard = 0; guard < 64; guard++) {
            const int32_t d = m.def_of(id);
            if (d < 0) return id;
            const uint32_t di = static_cast<uint32_t>(d), code = m.op(di);
            const uint32_t* a = m.a(di);
            if (code == OpBitcast || code == rd::OpCopyObject) { id = a[3]; continue; }
            if (code != rd::OpPhi || cfg.block_of[di] != lh) return id;
            uint32_t one = 0;
            for (uint32_t i = 3; i + 1 < m.len(di); i += 2) {
                if (a[i] == a[2]) continue;
                if (one && one != a[i]) return id;
                one = a[i];
            }
            if (!one) return id;
            id = one;
        }
        return id;
    }
    bool pointer_invariant(uint32_t ptr) {
        uint32_t id = ptr;
        for (int guard = 0; guard < 8; guard++) {
            const int32_t d = m.def_of(id);
            if (d < 0) return false;
            const uint32_t di = static_cast<uint32_t>(d), code = m.op(di);
            const uint32_t* a = m.a(di);
            if (code == rd::OpVariable) return a[3] == kInput || a[3] == kUniform;
            if (code != rd::OpAccessChain && code != rd::OpInBoundsAccessChain) return false;
            for (uint32_t i = 4; i < m.len(di); i++)
                if (!invariant(a[i])) return false;
            id = a[3];
        }
        return false;
    }
    bool invariant(uint32_t id) {
        const int32_t d = m.def_of(id);
        if (d < 0) return true;
        const uint32_t di = static_cast<uint32_t>(d), blk = cfg.block_of[di];
        if (blk == kNone || !in_loop(blk)) return true;
        const auto k = memo.find(id);
        if (k != memo.end()) return k->second != 0;
        memo[id] = 0;
        const bool r = compute(di, blk);
        memo[id] = r;
        return r;
    }
    bool compute(uint32_t di, uint32_t blk) {
        const uint32_t code = m.op(di);
        const uint32_t* a = m.a(di);
        if (code == rd::OpPhi) {
            if (blk != lh) return false;
            uint32_t one = 0;
            for (uint32_t i = 3; i + 1 < m.len(di); i += 2) {
                if (a[i] == a[2]) continue;
                if (one && one != a[i]) return false;
                one = a[i];
            }
            return one && invariant(one);
        }
        if (code == rd::OpLoad) return pointer_invariant(a[3]);
        if (code == rd::OpFunctionCall || code == rd::OpImageSampleImplicitLod || code == rd::OpImageSampleExplicitLod) return false;
        bool ok = true;
        const bool known = operand_ids(m, di, [&](uint32_t x) { ok = ok && invariant(x); });
        return known && ok;
    }

    // ---- the accumulators
    bool float_constant(uint32_t id, float* v) const {
        const uint32_t* c = m.is(id, rd::OpConstant);
        if (!c || !m.is32(c[1])) return false;
        *v = as_float(c[3]);
        return true;
    }
    uint32_t strip(uint32_t id) const {
        for (int guard = 0; guard < 32; guard++) {
            const uint32_t* c = m.is(id, OpBitcast);
            if (!c) c = m.is(id, rd::OpCopyObject);
            if (!c) return id;
            id = c[3];
        }
        return id;
    }
    void flatten(uint32_t id, Accum& acc, int depth = 0) {
        id = strip(id);
        float v = 0;
        if (float_constant(id, &v)) {
            acc.lits++;
            acc.pi = acc.pi || std::fabs(v - 0.318309886f) < 1e-4f;
            return;
        }
        if (invariant(id)) {
            acc.inv.push_back(canon(id));
            return;
        }
        const uint32_t* mul = m.is(id, OpFMul);
        if (mul && depth < 64) flatten(mul[3], acc, depth + 1), flatten(mul[4], acc, depth + 1);
        else acc.lights.push_back(id);
    }
    /// the term the accumulator phi h adds in its back edge's value: Fma(p, q, h) or h + t, found through selects and phis
    bool term_of(uint32_t back, uint32_t h, uint32_t out[2]) const {
        std::vector<uint32_t> todo{back};
        std::unordered_set<uint32_t> seen;
        while (!todo.empty() && seen.size() < 64) {
            const uint32_t id = strip(todo.back());
            todo.pop_back();
            if (!seen.insert(id).second) continue;
            const int32_t d = m.def_of(id);
            if (d < 0) continue;
            const uint32_t di = static_cast<uint32_t>(d), code = m.op(di);
            const uint32_t* a = m.a(di);
            if (code == OpSelect) todo.push_back(a[4]), todo.push_back(a[5]);
            else if (code == rd::OpPhi) {
                for (uint32_t i = 3; i + 1 < m.len(di); i += 2) todo.push_back(a[i]);
            } else if (code == rd::OpExtInst && a[3] == m.glsl && a[4] == 50 && strip(a[7]) == h) out[0] = a[5], out[1] = a[6];
            else if (code == OpFAdd && strip(a[3]) == h) out[0] = a[4], out[1] = kNone;
            else if (code == OpFAdd && strip(a[4]) == h) out[0] = a[3], out[1] = kNone;
            else continue;
            if (code != OpSelect && code != rd::OpPhi) return true;
        }
        return false;
    }
    std::vector<Accum> accumulators() {
        std::vector<Accum> out;
        const uint32_t end = lh + 1 < cfg.b.size() ? cfg.b[lh + 1].first : cfg.end;
        for (uint32_t i = cfg.b[lh].first; i < end; i++) {
            if (m.op(i) != rd::OpPhi || m.len(i) != 7) continue;
            const uint32_t* a = m.a(i);
            uint32_t term[2] = {kNone, kNone};
            const uint32_t back = in_loop(cfg.block_of_label(a[6])) ? a[5] : in_loop(cfg.block_of_label(a[4])) ? a[3] : kNone;
            if (back == kNone || !term_of(back, a[2], term)) continue;
            Accum acc;
            acc.phi = a[2], acc.order = i;
            flatten(term[0], acc);
            if (term[1] != kNone) flatten(term[1], acc);
            std::sort(acc.inv.begin(), acc.inv.end());
            acc.inv.erase(std::unique(acc.inv.begin(), acc.inv.end()), acc.inv.end());
            out.push_back(std::move(acc));
        }
        return out;
    }
};

/// Three accumulators whose invariant factors are the same but for one each, and those three differ: the base colour's channels
struct Triple {
    bool found = false;
    int score = -1;
    uint32_t id[3] = {0, 0, 0};
    std::vector<uint32_t> common;
    bool pi = false;
    size_t pick[3] = {0, 0, 0};   // (the accumulators, by index)
    bool ordered = false;         // (id[] is in r, g, b order by the sun's colour words; else in the header's order)
};

inline std::vector<uint32_t> without(const std::vector<uint32_t>& all, const std::vector<uint32_t>& drop) {
    std::vector<uint32_t> r;
    std::set_difference(all.begin(), all.end(), drop.begin(), drop.end(), std::back_inserter(r));
    return r;
}
inline std::vector<uint32_t> common_of(const std::vector<uint32_t>& x, const std::vector<uint32_t>& y) {
    std::vector<uint32_t> r;
    std::set_intersection(x.begin(), x.end(), y.begin(), y.end(), std::back_inserter(r));
    return r;
}

inline size_t uses_of(const std::vector<Accum>& acc, uint32_t id) {
    size_t n = 0;
    for (const Accum& a : acc) n += std::binary_search(a.inv.begin(), a.inv.end(), id) ? 1 : 0;
    return n;
}

inline void best_triple(const std::vector<Accum>& acc, Triple& best) {
    for (size_t i = 0; i < acc.size(); i++)
        for (size_t j = i + 1; j < acc.size(); j++)
            for (size_t k = j + 1; k < acc.size(); k++) {
                const auto c = common_of(common_of(acc[i].inv, acc[j].inv), acc[k].inv);
                const auto x = without(acc[i].inv, c), y = without(acc[j].inv, c), z = without(acc[k].inv, c);
                if (x.size() != 1 || y.size() != 1 || z.size() != 1 || x[0] == y[0] || y[0] == z[0] || x[0] == z[0]) continue;
                if (uses_of(acc, x[0]) != 1 || uses_of(acc, y[0]) != 1 || uses_of(acc, z[0]) != 1) continue;   // (a channel's own factor is no other accumulator's)
                const bool pi = acc[i].pi && acc[j].pi && acc[k].pi;
                const int score = (pi ? 4 : 0) + (j == i + 1 && k == j + 1 ? 2 : 0) + (acc[i].lits == acc[j].lits && acc[j].lits == acc[k].lits ? 1 : 0);
                if (score <= best.score) continue;
                best.found = true, best.score = score, best.pi = pi, best.common = c;
                best.id[0] = x[0], best.id[1] = y[0], best.id[2] = z[0];
                best.pick[0] = i, best.pick[1] = j, best.pick[2] = k, best.ordered = false;
            }
}

/// the bits of the sun's colour words (word 20 + c of the light block c6) that the cone of a value reads
inline uint32_t sun_channels(const Mod& m, uint32_t id) {
    std::vector<uint32_t> todo{id};
    std::unordered_set<uint32_t> seen;
    uint32_t mask = 0;
    while (!todo.empty() && seen.size() < 4000) {
        const uint32_t x = todo.back();
        todo.pop_back();
        const int32_t d = m.def_of(x);
        if (d < 0 || !seen.insert(x).second) continue;
        const uint32_t di = static_cast<uint32_t>(d);
        if (m.op(di) != rd::OpLoad) {
            operand_ids(m, di, [&](uint32_t o) { todo.push_back(o); });
            continue;
        }
        const uint32_t* c = m.is(m.a(di)[3], rd::OpAccessChain);
        const auto k = c && m.len(static_cast<uint32_t>(m.def_of(m.a(di)[3]))) == 6 ? m.value.find(c[5]) : m.value.end();
        const auto res = c ? m.type.find(c[1]) : m.type.end();
        if (k == m.value.end() || res == m.type.end() || m.name_of(c[3]) != "c6") continue;
        const uint32_t per = std::max<uint32_t>(m.lanes(res->second.y), 1);
        for (uint32_t w = k->second * per; w < k->second * per + per; w++)
            if (w >= 20 && w <= 22) mask |= 1u << (w - 20);
    }
    return mask;
}

/// the sun's colour words that the light factors of accumulator i read and the other two accumulators' do not all read
inline uint32_t channel_bits(const Finder& f, const std::vector<Accum>& acc, const Triple& t, int i) {
    uint32_t mask = 0;
    for (const uint32_t l : acc[t.pick[i]].lights) {
        const auto shared = [&](int other) {
            const auto& v = acc[t.pick[other]].lights;
            return std::find(v.begin(), v.end(), l) != v.end();
        };
        if (!shared((i + 1) % 3) || !shared((i + 2) % 3)) mask |= sun_channels(f.m, l);   // (a factor of all three says nothing of the channel)
    }
    return mask;
}

/// the channel of each accumulator when exactly one assignment of the channels 0, 1, 2 to the three has each accumulator's channel among the
/// sun's colour words it reads (a light colour that mixes a luminance reads more than its own word); -1: none or several
inline bool unique_permutation(const uint32_t m[3], uint32_t chan[3]) {
    static const uint32_t perms[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    int found = 0;
    for (const auto& p : perms)
        if ((m[0] >> p[0] & 1) && (m[1] >> p[1] & 1) && (m[2] >> p[2] & 1)) found++, chan[0] = p[0], chan[1] = p[1], chan[2] = p[2];
    return found == 1;
}

/// puts the triple's factors in the order r, g, b: each accumulator's light colour starts from the sun's colour word of its channel. A
/// word that all three read (a luminance, say) is no mark; the assignment must be the only one the words allow
inline void order_channels(const Finder& f, const std::vector<Accum>& acc, Triple& t) {
    uint32_t m[3] = {channel_bits(f, acc, t, 0), channel_bits(f, acc, t, 1), channel_bits(f, acc, t, 2)};
    const uint32_t common = m[0] & m[1] & m[2];
    uint32_t chan[3] = {0, 0, 0};
    uint32_t own[3] = {m[0] & ~common, m[1] & ~common, m[2] & ~common};
    if (!unique_permutation(m, chan) && !unique_permutation(own, chan)) return;
    uint32_t sorted[3];
    for (int i = 0; i < 3; i++) sorted[chan[i]] = t.id[i];
    for (int i = 0; i < 3; i++) t.id[i] = sorted[i];
    t.ordered = true;
}

/// the value of a node when the draw's words are all 0, where that is known whatever the textures and varyings say (known: false when
/// it is not): 0 * x = 0, false && x = false, true || x = true, a select by a known condition
inline float zeros3(const std::vector<Node>& nodes, uint32_t i, bool* known) {
    const Node& n = nodes[i];
    *known = true;
    if (n.kind == Kind::kLit) return as_float(n.word);
    if (n.kind == Kind::kConst) return 0.0f;
    if (n.kind != Kind::kOp) return *known = false, 0.0f;
    bool ka = true, kb = true, kc = true;
    const float a = n.a != kNone ? zeros3(nodes, n.a, &ka) : 0.0f, b = n.b != kNone ? zeros3(nodes, n.b, &kb) : 0.0f, c = n.c != kNone ? zeros3(nodes, n.c, &kc) : 0.0f;
    if (n.op == Op::kMul && ((ka && a == 0.0f) || (kb && b == 0.0f))) return 0.0f;
    if (n.op == Op::kAnd && ((ka && a == 0.0f) || (kb && b == 0.0f))) return 0.0f;
    if (n.op == Op::kOr && ((ka && a != 0.0f) || (kb && b != 0.0f))) return 1.0f;
    if (n.op == Op::kSelect && ka) return a != 0.0f ? zeros3(nodes, n.b, known) : zeros3(nodes, n.c, known);
    if (!ka || !kb || !kc) return *known = false, 0.0f;
    return apply(n.op, n.bits, a, b, c);
}

// ---------------------------------------------------------------- the whole analysis

struct Analysis {
    Roles& r;
    const Mod& fm;
    const Cfg& fc;
    Ctx& ctx;
    Lifter& fl;
    Lifter* vl;
    Fail& ffail;
    bool dry = false;                          // (walk: a gate takes the branch the words all 0 decide)

    Analysis(Roles& roles, const Mod& m, const Cfg& c, Ctx& x, Lifter& f, Lifter* v, Fail& fa) : r(roles), fm(m), fc(c), ctx(x), fl(f), vl(v), ffail(fa) {}

    bool find_triple(Triple& best) {
        uint32_t loops = 0, total = 0;
        for (uint32_t b = 0; b < fc.b.size(); b++) {
            if (fc.b[b].merge_op != rd::OpLoopMerge) continue;
            Finder f(fm, fc);
            f.lh = b, f.lm = fc.block_of_label(fc.b[b].merge);
            if (f.lm == kNone) continue;
            loops++;
            const auto acc = f.accumulators();
            total += static_cast<uint32_t>(acc.size());
            const int before = best.score;
            best_triple(acc, best);
            if (best.score > before) r.loop_label = fc.b[b].label, order_channels(f, acc, best);
        }
        r.accumulators = total;
        if (!loops) ffail.reason = Reason::kNoLoop;
        else if (!total) ffail.reason = Reason::kNoAccumulators;
        else if (!best.found) ffail.reason = Reason::kNoDiffuse;
        return best.found;
    }

    void product_scale(const Triple& t) {
        Fail keep = ffail;
        ffail = Fail();
        uint32_t scale = kNone;
        for (const uint32_t id : t.common) {
            const uint32_t x = fl.lift(id, 0);
            if (x == kNone) { scale = kNone; break; }
            scale = scale == kNone ? x : ctx.pool.op(Op::kMul, scale, x);
        }
        if (ffail.failed()) scale = kNone;
        ffail = keep;
        r.scale = scale, r.scale_ids = static_cast<uint32_t>(t.common.size());
    }

    bool base_colour() {
        Triple t;
        if (!find_triple(t)) return false;
        r.pi_factor = t.pi, r.channels_known = t.ordered;
        for (int c = 0; c < 3; c++) {
            r.albedo_id[c] = t.id[c];
            r.albedo[c] = fl.lift(t.id[c], 0);
            if (r.albedo[c] == kNone) return false;
        }
        product_scale(t);
        if (!t.ordered) order_by_samples();
        return true;
    }
    /// the channels' order when the sun's colour words did not tell it: the colour channels of the samples each channel's tree reads (the
    /// channel c of a texture is the colour channel c of the surface), if one assignment alone fits
    void order_by_samples() {
        uint32_t m[3] = {0, 0, 0}, chan[3] = {0, 0, 0};
        for (int c = 0; c < 3; c++) {
            std::unordered_set<uint32_t> seen;
            std::vector<uint32_t> todo{r.albedo[c]};
            while (!todo.empty() && seen.size() < 20000) {
                const uint32_t i = todo.back();
                todo.pop_back();
                if (i == kNone || !seen.insert(i).second) continue;
                const Node& n = ctx.r.nodes[i];
                if (n.kind == Kind::kSample && n.comp < 3) m[c] |= 1u << n.comp;
                if (n.kind == Kind::kOp) todo.push_back(n.a), todo.push_back(n.b), todo.push_back(n.c);
            }
        }
        if (!unique_permutation(m, chan)) return;
        uint32_t ids[3], nodes[3];
        for (int c = 0; c < 3; c++) ids[chan[c]] = r.albedo_id[c], nodes[chan[c]] = r.albedo[c];
        for (int c = 0; c < 3; c++) r.albedo_id[c] = ids[c], r.albedo[c] = nodes[c];
        r.channels_known = true;
    }

    // ---- the cones, and the vertex stage's expression for the varyings in them
    void walk(uint32_t i, bool coord, Cone& cone, std::unordered_set<uint32_t>& seen) {
        if (i == kNone || !seen.insert(i * 2 + (coord ? 1u : 0u)).second) return;
        const Node& n = ctx.r.nodes[i];
        cone.nodes += coord ? 0 : 1;
        switch (n.kind) {
        case Kind::kConst: cone.blocks |= 1u << (n.block & 31); break;
        case Kind::kConstAt: cone.blocks |= 1u << (n.block & 31), cone.tables++; walk(n.a, coord, cone, seen); break;
        case Kind::kStorage: cone.storage |= 1u << (n.block & 31); walk(n.a, coord, cone, seen); break;
        case Kind::kTexSize: cone.sizes++; walk(n.a, coord, cone, seen); break;
        case Kind::kTexLod: cone.derivatives = true; cone.sizes++; break;
        case Kind::kWave: cone.wave = true; walk(n.a, coord, cone, seen); break;
        case Kind::kFragCoord: cone.frag_coord = true; break;
        case Kind::kFrontFacing: cone.front_facing = true; break;
        case Kind::kUnknown: if (cone.unknown == kNone) cone.unknown = n.word; break;
        case Kind::kVarying: note_varying(n, coord, cone); break;
        case Kind::kSample: {
            const Sample& s = ctx.r.samples[n.word];
            if (std::find(cone.samples.begin(), cone.samples.end(), n.word) == cone.samples.end()) cone.samples.push_back(n.word);
            for (uint32_t k = 0; k < s.lanes; k++) walk(s.coord[k], true, cone, seen);
            walk(s.lod, true, cone, seen);
            break;
        }
        case Kind::kOp:
            if (n.op == Op::kSelect) {
                cone.selects++;
                if (gate(n.a)) cone.gates++;
                bool known = false;
                const float c = dry ? zeros3(n.a, &known) : 0.0f;
                if (known) {   // (the draw's words all 0: the feature the condition switches on is off, whatever the textures say)
                    walk(c != 0.0f ? n.b : n.c, coord, cone, seen);
                    break;
                }
            }
            if (coord && n.op != Op::kNone) cone.computed_coord = true;
            cone.derivatives = cone.derivatives || n.op == Op::kDdx || n.op == Op::kDdy || n.op == Op::kFwidth;
            walk(n.a, coord, cone, seen), walk(n.b, coord, cone, seen), walk(n.c, coord, cone, seen);
            break;
        default: break;
        }
    }
    float zeros3(uint32_t i, bool* known) const { return rt_roles_spirv::detail::zeros3(ctx.r.nodes, i, known); }
    bool gate(uint32_t i) const {
        if (i == kNone) return true;
        const Node& n = ctx.r.nodes[i];
        if (n.kind == Kind::kConst || n.kind == Kind::kLit) return true;
        return n.kind == Kind::kOp && gate(n.a) && gate(n.b) && gate(n.c);
    }
    void note_varying(const Node& n, bool coord, Cone& cone) {
        auto& list = coord ? cone.coord_varyings : (n.a != kNone && ctx.r.nodes[n.a].kind == Kind::kVertex) ? cone.vertex_data : cone.derived;
        if (std::find(list.begin(), list.end(), n.loc) == list.end()) list.push_back(n.loc);
    }
    void cone_of(const std::vector<uint32_t>& roots, Cone& cone) {
        std::unordered_set<uint32_t> seen;
        for (const uint32_t x : roots) walk(x, false, cone, seen);
    }

    /// the vertex stage's expression of every varying in the cone (nodes are updated in place: a varying's identity leaves it out)
    void resolve_varyings(const std::vector<uint32_t>& roots) {
        std::unordered_set<uint32_t> seen;
        const std::function<void(uint32_t)> visit = [&](uint32_t i) {
            if (i == kNone || !seen.insert(i).second) return;
            const Node n = ctx.r.nodes[i];
            if (n.kind == Kind::kVarying) resolve_one(i);
            if (n.kind == Kind::kSample) {
                const Sample s = ctx.r.samples[n.word];
                for (uint32_t k = 0; k < s.lanes; k++) visit(s.coord[k]);
                visit(s.lod);
            }
            if (n.kind == Kind::kOp) visit(n.a), visit(n.b), visit(n.c);
            if (n.kind == Kind::kConstAt || n.kind == Kind::kStorage || n.kind == Kind::kTexSize) visit(n.a);
        };
        for (const uint32_t x : roots) visit(x);
    }
    void resolve_one(uint32_t i) {
        if (ctx.r.nodes[i].a != kNone) return;
        if (!vl) { r.varyings_refused++; return; }
        const uint32_t loc = ctx.r.nodes[i].loc, comp = ctx.r.nodes[i].comp;
        Fail keep = vl->fail;
        vl->fail = Fail();
        const uint32_t x = vl->output(loc, comp);   // (it makes nodes: the pool's vector may move, so no reference is kept across it)
        if (x == kNone) r.varyings_refused++, r.vertex_fail = vl->fail;
        ctx.r.nodes[i].a = x;
        vl->fail = keep;
    }

    // ---- the discard
    bool discards() {
        std::vector<uint32_t> conds;
        for (uint32_t i = fc.first; i < fc.end; i++) {
            const uint32_t code = fm.op(i);
            if (code != rd::OpKill && code != OpDemote) continue;
            r.kills++;
            const uint32_t blk = fc.block_of[i];
            const uint32_t c = kill_condition(blk);
            if (c == kNone) return false;
            conds.push_back(c);
        }
        for (const uint32_t c : conds) r.discard = r.discard == kNone ? c : ctx.pool.op(Op::kOr, r.discard, c);
        return true;
    }
    /// the node that is 1 when the block with the discard is entered: it has one predecessor, a conditional branch
    uint32_t kill_condition(uint32_t blk) {
        const auto& ps = fc.pred[blk];
        if (ps.size() != 1 || fm.op(fc.b[ps[0]].term) != rd::OpBranchConditional) return refuse_discard(Reason::kDiscard, 0);
        const uint32_t* t = fm.a(fc.b[ps[0]].term);
        if (t[2] == t[3]) return refuse_discard(Reason::kDiscard, 1);
        const uint32_t cond = fl.lift(t[1], 0);
        if (cond == kNone) { r.discard_fail = ffail; return kNone; }
        const uint32_t here = t[2] == fc.b[blk].label ? cond : ctx.pool.op(Op::kNot, cond);
        const uint32_t reach = path_condition(ps[0]);
        if (reach == kNone && ffail.failed()) { r.discard_fail = ffail; return kNone; }
        return reach == kNone ? here : ctx.pool.op(Op::kAnd, reach, here);
    }
    /// the node that is 1 when the block is reached: the conjunction of the conditions of the branches above it whose one arm it is in
    /// (kNone: always, or a condition that could not be lifted, with ffail set)
    uint32_t path_condition(uint32_t blk) {
        uint32_t all = kNone;
        for (int32_t p = fc.idom[blk];; p = fc.idom[static_cast<size_t>(p)]) {
            const auto& hb = fc.b[static_cast<size_t>(p)];
            if (fm.op(hb.term) == rd::OpBranchConditional && static_cast<uint32_t>(p) != blk) {
                const uint32_t* t = fm.a(hb.term);
                const bool in_true = t[2] != hb.merge && fc.dominates(fc.block_of_label(t[2]), blk);
                const bool in_false = t[3] != hb.merge && fc.dominates(fc.block_of_label(t[3]), blk);
                if (in_true != in_false) {
                    uint32_t c = fl.lift(t[1], 0);
                    if (c == kNone) return kNone;
                    if (in_false) c = ctx.pool.op(Op::kNot, c);
                    all = all == kNone ? c : ctx.pool.op(Op::kAnd, all, c);
                }
            }
            if (p == 0) break;
        }
        return all;
    }
    uint32_t refuse_discard(Reason why, uint32_t detail) {
        r.discard_fail.reason = why, r.discard_fail.detail = detail;
        return kNone;
    }
    /// the comparisons of the discard's condition (through and, or, not): the first that compares a sample's channel with something
    void alpha_summary() {
        if (r.discard == kNone) return;
        std::vector<uint32_t> todo{r.discard};
        for (size_t guard = 0; !todo.empty() && guard < 256; guard++) {
            const uint32_t i = todo.back();
            todo.pop_back();
            const Node n = ctx.r.nodes[i];
            if (n.kind != Kind::kOp) continue;
            if (!is_cmp(n.op)) {
                if (n.op == Op::kAnd || n.op == Op::kOr || n.op == Op::kNot) todo.push_back(n.b), todo.push_back(n.a);
                if (n.op == Op::kAnd || n.op == Op::kOr || n.op == Op::kNot) todo.erase(std::remove(todo.begin(), todo.end(), kNone), todo.end());
                continue;
            }
            if (compare_sample(n)) return;
        }
    }
    bool compare_sample(const Node& n) {
        Op op = n.op;
        uint32_t x = n.a, ref = n.b;
        Cone cx, cr;
        cone_of({x}, cx), cone_of({ref}, cr);
        if (cx.samples.empty() && !cr.samples.empty()) {
            std::swap(x, ref), std::swap(cx, cr);
            op = op == Op::kLt ? Op::kGt : op == Op::kGt ? Op::kLt : op == Op::kLe ? Op::kGe : op == Op::kGe ? Op::kLe : op;
        }
        if (cx.samples.empty()) return false;
        uint32_t chan = kNone;
        std::vector<uint32_t> stack{x};
        for (size_t guard = 0; !stack.empty() && guard < 4096; guard++) {
            const uint32_t i = stack.back();
            stack.pop_back();
            if (i == kNone) continue;
            const Node& k = ctx.r.nodes[i];
            if (k.kind == Kind::kSample) { chan = i; break; }
            if (k.kind == Kind::kOp) stack.push_back(k.c), stack.push_back(k.b), stack.push_back(k.a);
        }
        if (chan == kNone) return false;
        r.alpha_sample = ctx.r.nodes[chan].word, r.alpha_comp = ctx.r.nodes[chan].comp, r.alpha_ref = ref, r.alpha_cmp = op;
        return true;
    }

    // ---- the normal map: a sample whose x and y both go through 2 c - 1 (or c' = c + 2 d - 1)
    void normal_map() {
        std::vector<uint32_t> ids;                          // (sample results, in the module's order)
        std::unordered_map<uint32_t, uint32_t> seen_bits, plain_bits;
        for (uint32_t i = fc.first; i < fc.end; i++) {
            if (fm.op(i) != rd::OpExtInst) continue;
            const uint32_t* a = fm.a(i);
            if (a[3] != fm.glsl || a[4] != 50 || fm.len(i) != 8) continue;
            const auto two = fm.value.find(a[6]);
            const uint32_t* ex = fm.is(a[5], rd::OpCompositeExtract);
            if (two == fm.value.end() || two->second != as_bits(2.0f) || !ex || ex[4] > 1) continue;
            const uint32_t* smp = fm.is(ex[3], rd::OpImageSampleImplicitLod);
            if (!smp) smp = fm.is(ex[3], rd::OpImageSampleExplicitLod);
            if (!smp) continue;
            const uint32_t res = smp[2];
            if (!seen_bits.count(res)) ids.push_back(res);
            seen_bits[res] |= 1u << ex[4];
            const auto minus = fm.value.find(a[7]);
            if (minus != fm.value.end() && minus->second == as_bits(-1.0f)) plain_bits[res] |= 1u << ex[4];
        }
        Fail keep = ffail;
        uint32_t first = kNone, plain = kNone;
        for (const uint32_t res : ids) {
            if (seen_bits[res] != 3) continue;
            r.normal_others++;
            ffail = Fail();
            const uint32_t idx = fl.sample_of(res);
            if (idx == kNone) continue;
            if (first == kNone) first = idx;
            if (plain == kNone && plain_bits[res] == 3) plain = idx;
        }
        ffail = keep;
        r.normal_plain = plain != kNone;
        r.normal_sample = plain != kNone ? plain : first;
        if (r.normal_others) r.normal_others--;
    }
};

// ---------------------------------------------------------------- a coordinate: identity or a 2x3 matrix of constant words on an attribute

/// the vertex expression reads a storage block or the instance index
inline bool reads_instance(const std::vector<Node>& n, uint32_t i, int depth = 0) {
    if (i == kNone || depth > 400) return false;
    const Node& k = n[i];
    if (k.kind == Kind::kStorage || k.kind == Kind::kBuiltin) return true;
    return (k.kind == Kind::kOp || k.kind == Kind::kConstAt) && (reads_instance(n, k.a, depth + 1) || reads_instance(n, k.b, depth + 1) || reads_instance(n, k.c, depth + 1));
}

/// a linear form over vertex attributes: sum of coef * attribute component, plus the offsets
struct Lin {
    bool ok = true;
    std::vector<std::pair<uint32_t, Coef>> terms;   // (the attribute's node, its coefficient)
    std::vector<Coef> offsets;
};

inline bool times(Coef& c, const Node& k) {
    if (k.kind == Kind::kLit) return c.lit *= as_float(k.word), true;
    if (k.kind != Kind::kConst) return false;
    if (!c.has_a) return c.has_a = true, c.block_a = k.block, c.word_a = k.word, true;
    if (!c.has_b) return c.has_b = true, c.block_b = k.block, c.word_b = k.word, true;
    return false;
}

/// the factors of a node made of constant words and literals alone, multiplied onto c
inline bool constant_product(const std::vector<Node>& n, uint32_t i, Coef& c) {
    const Node& k = n[i];
    if (k.kind == Kind::kLit || k.kind == Kind::kConst) return times(c, k);
    return k.kind == Kind::kOp && k.op == Op::kMul && constant_product(n, k.a, c) && constant_product(n, k.b, c);
}

inline bool has_vertex(const std::vector<Node>& n, uint32_t i) {
    const Node& k = n[i];
    if (k.kind == Kind::kVertex) return true;
    return k.kind == Kind::kOp && ((k.a != kNone && has_vertex(n, k.a)) || (k.b != kNone && has_vertex(n, k.b)) || (k.c != kNone && has_vertex(n, k.c)));
}

inline void lin(const std::vector<Node>& n, uint32_t i, Coef scale, Lin& out, int depth = 0) {
    if (!out.ok || depth > 24) { out.ok = false; return; }
    const Node& k = n[i];
    if (k.kind == Kind::kVertex) { out.terms.push_back({i, scale}); return; }
    if (!has_vertex(n, i)) {
        Coef c = scale;
        if (!constant_product(n, i, c)) out.ok = false;
        else out.offsets.push_back(c);
        return;
    }
    if (k.kind != Kind::kOp) { out.ok = false; return; }
    const auto scaled = [&](uint32_t by, uint32_t of) {
        Coef c = scale;
        if (has_vertex(n, by) || !constant_product(n, by, c)) { out.ok = false; return; }
        lin(n, of, c, out, depth + 1);
    };
    switch (k.op) {
    case Op::kAdd: lin(n, k.a, scale, out, depth + 1), lin(n, k.b, scale, out, depth + 1); break;
    case Op::kSub: {
        Coef neg = scale;
        neg.lit = -neg.lit;
        lin(n, k.a, scale, out, depth + 1), lin(n, k.b, neg, out, depth + 1);
        break;
    }
    case Op::kNeg: { Coef neg = scale; neg.lit = -neg.lit; lin(n, k.a, neg, out, depth + 1); break; }
    case Op::kMul: has_vertex(n, k.a) ? scaled(k.b, k.a) : scaled(k.a, k.b); break;
    case Op::kFma:
        has_vertex(n, k.a) ? scaled(k.b, k.a) : scaled(k.a, k.b);
        lin(n, k.c, scale, out, depth + 1);
        break;
    default: out.ok = false; break;
    }
}

}   // namespace detail

/// How a coordinate's two components are made by the vertex stage: the attribute they read (both the same) and the matrix. false: not
/// of that form
inline bool uv_from_vertex(const std::vector<Node>& n, uint32_t ex, uint32_t ey, UvForm& out) {
    detail::Lin lx, ly;
    Coef one;
    detail::lin(n, ex, one, lx), detail::lin(n, ey, one, ly);
    if (!lx.ok || !ly.ok || lx.offsets.size() > 1 || ly.offsets.size() > 1) return false;
    uint32_t attr = kNone;
    const auto place = [&](const detail::Lin& l, int row) {
        for (const auto& t : l.terms) {
            const Node& v = n[t.first];
            if (v.comp > 1 || (attr != kNone && attr != v.loc)) return false;
            attr = v.loc;
            const int at = row + 2 * v.comp;
            if (out.present[at]) return false;
            out.present[at] = true, out.m[at] = t.second;
        }
        if (!l.offsets.empty()) out.present[4 + row] = true, out.m[4 + row] = l.offsets[0];
        return true;
    };
    if (!place(lx, 0) || !place(ly, 1) || attr == kNone) return false;
    out.attr = static_cast<uint16_t>(attr);
    const auto unit = [&](int at, float v) { return out.present[at] && !out.m[at].has_a && !out.m[at].has_b && out.m[at].lit == v; };
    const bool identity = unit(0, 1.0f) && unit(3, 1.0f) && !out.present[1] && !out.present[2] && !out.present[4] && !out.present[5];
    out.kind = identity ? UvForm::kIdentity : UvForm::kAffine;
    return true;
}

/// whether the base colour (the gates taken as the words 0 take them) has a leaf of the material: a texture at a coordinate the vertex stage
/// makes, a vertex attribute used as a value, or nothing per-pixel at all (draw words alone). False: only per-pixel terms are in it
inline bool material_leaf(const Roles& r) {
    const Cone& c = r.albedo_dry;
    bool material = !c.vertex_data.empty();
    for (const uint32_t s : c.samples)
        material = material || (s < r.uv.size() && (r.uv[s].kind == UvForm::kIdentity || r.uv[s].kind == UvForm::kAffine || r.uv[s].kind == UvForm::kInstanced));
    const bool pixel = !c.derived.empty() || c.frag_coord || c.front_facing || c.derivatives || c.computed_coord || c.wave;
    return material || !pixel;
}

/// The forms of the coordinates of the samples `used` names (Roles::uv, made for all of Roles::samples: a sample not named is left kUnknown). kCoordinate, with the
/// failure set, when a coordinate is the vertex stage's and is not of a form the lifting knows
inline Reason coordinate_forms(Roles& out, const std::vector<uint32_t>& used) {
    out.uv.assign(out.samples.size(), UvForm());
    for (const uint32_t s : used) {
        const Sample& smp = out.samples[s];
        UvForm& f = out.uv[s];
        const Node& u = out.nodes[smp.coord[0]];
        const Node& v = out.nodes[smp.coord[1]];
        const bool plain = u.kind == Kind::kVarying && v.kind == Kind::kVarying && u.loc == v.loc && u.comp == 0 && v.comp == 1;
        if (!plain) { f.kind = UvForm::kComputed; continue; }
        f.varying = u.loc;
        if (u.a != kNone && v.a != kNone && (detail::reads_instance(out.nodes, u.a) || detail::reads_instance(out.nodes, v.a))) {
            f.kind = UvForm::kInstanced;
            continue;
        }
        if (u.a == kNone || v.a == kNone || !uv_from_vertex(out.nodes, u.a, v.a, f)) {
            out.fail.reason = Reason::kCoordinate, out.fail.detail = u.loc, out.fail.id = s;
            return Reason::kCoordinate;
        }
    }
    return Reason::kFound;
}

/// Reads a lit fragment program's base colour and the rest (the header's comment). `vert` may be null (no coordinates then). Returns
/// kFound or the reason; out.fail has the detail. The module's text (OpName) must be present.
inline Reason roles_find(const uint32_t* frag, size_t frag_words, const uint32_t* vert, size_t vert_words, Roles& out) {
    const bool want_map = out.keep_map;
    out = Roles();
    out.keep_map = want_map;
    detail::Mod fm, vm;
    Reason rr = detail::read_module(frag, frag_words, fm);
    if (rr != Reason::kFound) return out.fail.reason = rr, rr;
    if (fm.model != 4) return out.fail.reason = Reason::kNotFragment, Reason::kNotFragment;
    if (!fm.named) return out.fail.reason = Reason::kNoNames, Reason::kNoNames;
    detail::Cfg fc(fm);
    if (!fc.read()) return out.fail.reason = Reason::kBroken, Reason::kBroken;
    detail::Ctx ctx(out);
    Fail vfail;
    detail::Cfg vc(vm);
    bool have_vertex = false;
    if (vert && detail::read_module(vert, vert_words, vm) == Reason::kFound && vm.model == 0 && vm.named && vc.read()) have_vertex = true;
    detail::Lifter fl(fm, fc, ctx, true, out.fail);
    detail::Lifter vl(vm, vc, ctx, false, vfail);
    if (have_vertex) fl.vertex = &vl;
    detail::Analysis an(out, fm, fc, ctx, fl, have_vertex ? &vl : nullptr, out.fail);
    if (!an.base_colour()) return out.fail.reason == Reason::kFound ? Reason::kNoDiffuse : out.fail.reason;
    const std::vector<uint32_t> roots(out.albedo, out.albedo + 3);
    an.resolve_varyings(roots);
    const Fail keep = out.fail;
    const bool kill_ok = an.discards();
    if (!kill_ok && !out.discard_fail.failed()) out.discard_fail = out.fail;
    out.fail = keep;
    if (out.discard != kNone) an.resolve_varyings({out.discard});
    an.alpha_summary();
    an.normal_map();
    out.fail = keep;
    if (out.keep_map)
        for (const auto& e : fl.memo) out.id_map.push_back({static_cast<uint32_t>(e.first >> 3), static_cast<uint32_t>(e.first & 7), e.second});
    if (out.keep_map)
        for (const auto& e : vl.memo) out.vertex_id_map.push_back({static_cast<uint32_t>(e.first >> 3), static_cast<uint32_t>(e.first & 7), e.second});
    an.cone_of(roots, out.albedo_cone);
    an.dry = true;
    an.cone_of(roots, out.albedo_dry);
    an.dry = false;
    if (out.albedo_cone.unknown != kNone) return out.fail = out.unknowns[out.albedo_cone.unknown], out.fail.reason;
    if (out.discard != kNone) an.cone_of({out.discard}, out.discard_cone);
    if (out.discard_cone.unknown != kNone) out.discard_fail = out.unknowns[out.discard_cone.unknown];
    // (the textures' coordinates: needed for the base colour's samples, reported for the others)
    if (coordinate_forms(out, out.albedo_cone.samples) != Reason::kFound) return Reason::kCoordinate;
    if (!material_leaf(out)) return out.fail.reason = Reason::kNoMaterial, Reason::kNoMaterial;
    if (!kill_ok) return out.fail = out.discard_fail, out.fail.reason;
    return Reason::kFound;
}

/// What a hit needs to evaluate the base colour: kConstants: the draw's words and per-vertex data alone; kOneTexture, kSeveralTextures: those
/// and samples of textures at coordinates the vertex stage makes (the samples' coordinates are in Roles::uv); kPerPixel: more than that
/// (a varying the vertex stage derives, such as a normal, the fragment position, the front-facing flag, a derivative or level of detail, or
/// a coordinate the fragment stage makes). Read on the dry cone (the gates' branches the draw's switches leave on are not counted).
enum class Class : uint8_t { kNone, kConstants, kOneTexture, kSeveralTextures, kPerPixel };
inline Class roles_class(const Roles& r) {
    if (r.albedo[0] == kNone) return Class::kNone;
    const Cone& c = r.albedo_dry;
    bool coords = true;
    for (const uint32_t s : c.samples)
        coords = coords && s < r.uv.size() && (r.uv[s].kind == UvForm::kIdentity || r.uv[s].kind == UvForm::kAffine || r.uv[s].kind == UvForm::kInstanced);
    if (!c.derived.empty() || c.frag_coord || c.front_facing || c.derivatives || c.computed_coord || c.wave || !coords) return Class::kPerPixel;
    return c.samples.empty() ? Class::kConstants : c.samples.size() == 1 ? Class::kOneTexture : Class::kSeveralTextures;
}

inline const char* op_name(Op o) {
    static const char* const t[] = {"none", "add", "sub", "mul", "div", "rcp", "fma", "min", "max", "neg", "abs", "sqrt", "rsqrt", "exp2", "log2",
                                    "pow", "floor", "fract", "select", "lt", "le", "gt", "ge", "eq", "ne", "and", "or", "not", "isnan", "s2f", "u2f",
                                    "f2u", "f2s", "roundeven", "trunc", "ceil", "sin", "cos", "iadd", "isub", "imul", "shl", "shr", "band", "bor", "bxor",
                                    "bnot", "bfx", "smin", "smax", "umin", "umax", "ddx", "ddy", "fwidth", "umsb"};
    return t[static_cast<size_t>(o)];
}

/// The recipe as text, one record a line (what the census writes and the independent checker reads)
inline std::string roles_text(const Roles& r) {
    std::string s;
    char b[160];
    const auto put = [&](const char* fmt, auto... v) {
        std::snprintf(b, sizeof b, fmt, v...);
        s += b;
    };
    for (size_t i = 0; i < r.samples.size(); i++) {
        const Sample& m = r.samples[i];
        put("sample %zu cbuf %u off %x lanes %u coord %d %d %d lod %d gather %u\n", i, m.cbuf, m.offset, m.lanes, static_cast<int>(m.coord[0]), static_cast<int>(m.coord[1]),
            static_cast<int>(m.coord[2]), static_cast<int>(m.lod), m.gather);
    }
    for (size_t i = 0; i < r.nodes.size(); i++) {
        const Node& n = r.nodes[i];
        switch (n.kind) {
        case Kind::kLit: put("node %zu lit %08x\n", i, n.word); break;
        case Kind::kConst: put("node %zu const %u %u\n", i, n.block, n.word); break;
        case Kind::kVertex: put("node %zu vertex %u %u\n", i, n.loc, n.comp); break;
        case Kind::kVarying: put("node %zu varying %u %u vs %d\n", i, n.loc, n.comp, static_cast<int>(n.a)); break;
        case Kind::kFragCoord: put("node %zu fragcoord %u\n", i, n.comp); break;
        case Kind::kFrontFacing: put("node %zu frontfacing\n", i); break;
        case Kind::kUnknown: put("node %zu unknown %u\n", i, n.word); break;
        case Kind::kTexSize: put("node %zu texsize %u %x %u %d\n", i, n.word >> 16, n.word & 0xffff, n.comp, static_cast<int>(n.a)); break;
        case Kind::kWave: put("node %zu wave %u %d\n", i, n.word, static_cast<int>(n.a)); break;
        case Kind::kTexLod: put("node %zu texlod %u %u\n", i, n.word, n.comp); break;
        case Kind::kBuiltin: put("node %zu builtin %u\n", i, n.loc); break;
        case Kind::kConstAt: put("node %zu constat %u %d\n", i, n.block, static_cast<int>(n.a)); break;
        case Kind::kStorage: put("node %zu storage %u %d\n", i, n.block, static_cast<int>(n.a)); break;
        case Kind::kSample: put("node %zu sample %u %u\n", i, n.word, n.comp); break;
        case Kind::kOp: put("node %zu op %s %u %d %d %d\n", i, op_name(n.op), n.bits, static_cast<int>(n.a), static_cast<int>(n.b), static_cast<int>(n.c)); break;
        }
    }
    put("albedo %d %d %d ids %u %u %u scale %d\n", static_cast<int>(r.albedo[0]), static_cast<int>(r.albedo[1]), static_cast<int>(r.albedo[2]), r.albedo_id[0],
        r.albedo_id[1], r.albedo_id[2], static_cast<int>(r.scale));
    put("discard %d\nloop %u\n", static_cast<int>(r.discard), r.loop_label);
    for (const auto& e : r.id_map) put("idnode %u %u %u\n", e[0], e[1], e[2]);
    for (const auto& e : r.vertex_id_map) put("vidnode %u %u %u\n", e[0], e[1], e[2]);
    return s;
}

}   // namespace rt_roles_spirv
