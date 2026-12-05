// SPDX-License-Identifier: GPL-3.0-or-later
// What a lit fragment program EMITS, read from its finished SPIR-V (and, for the coordinates, its vertex stage's). Nothing of Vulkan here,
// so that tests/rt_emit_spirv_test.cpp can run it alone and a census over a program cache can too: the family of rt_roles_spirv.h, whose
// lifting of a value into a tree of nodes this uses as it is (nothing of rt_roles_*.h is changed).
//
// Definition. E is the program's output colour when every light is switched off: the value of the colour with the light's sources at 0.
// The sources, by what the game's lit programs have in common (lit-shader-lamps.md): the lighting loop's accumulators (the header phis
// the loop adds the sun's and the lamps' terms to), the light block (the constant block c6: the sun's colour and direction, the hemisphere's
// two colours, the ambient scale), the lamp list, the cluster lists and the per-object probe (storage blocks ssbo1, ssbo0, ssbo3), and the
// environment lookups (a texture read at three coordinates: a cube map). Whatever is not a product or sum of those alone stays: it is the
// emission, or something that is not light and is not emission either (below).
//
// How. A first pass over the module's function finds, per id, which lanes are exactly 0 when the sources are (a product with a 0 factor, a
// sum of zeros, a select of zeros, a clamp of a zero, a phi of zeros...: lane-wise, in the module's order; nothing is guessed: a lane not
// shown to be 0 is not). Those ids are given the literal 0 in the lifter's memo before the output's colour is lifted, so that the lifter
// never enters a cone that only light makes (the specular lobes, the probe's evaluation: they would be refused for an instruction that is of
// no concern here), and the rest of the colour is lifted by rt_roles_spirv.h's lifter into the same kind of tree. A second pass over that
// tree drops the zeros (x + 0, fma(a, b, 0), 0 * x, a select(isnan(x), 0, x) that is a NaN guard) and folds what is left of literals.
//
// What is NOT emission, and how it is told. E is "the colour with the lights off": fog and atmosphere (mixed toward a fog colour by a
// factor of the depth), a rim light scaled by a draw's colour and any other term the lights do not make are in E too. The analysis does
// not take them out; it reports how E depends on the pixel (Emission::dep): kSolid (the draw's words, per-vertex data and textures at
// coordinates the vertex stage makes: an emission), kView (a varying the vertex stage derives, a normal or view vector: a rim, a fresnel
// glow), kScreen (the fragment position, derivatives, the front-facing flag, a texture at a screen coordinate: fog, a depth term, a
// screen-space buffer). Only kSolid is taken for emission; the others are kept apart and counted. A rim light scaled by the light's
// colour reads c6 and is 0 in the dark: not in E. Ambient and probe light read the probe and the hemisphere: 0. Reflections read the cube
// map: 0.
//
// What it does not know. E is exact for the sources above; a light the game adds from another source (a draw's own constant used as a light
// colour, a time of day word) is E and is not told from emission by this analysis. An emission scaled by a c6 word (a time of day) is
// taken for 0.
#pragma once

#include "rt_emit_class.h"

namespace rt_emit_spirv {

namespace detail {

namespace rd = rr::detail::rd;
using rr::detail::Analysis;
using rr::detail::Cfg;
using rr::detail::Ctx;
using rr::detail::Finder;
using rr::detail::Lifter;
using rr::detail::Mod;

constexpr uint32_t OpFAdd = 129, OpFSub = 131, OpFMul = 133, OpFDiv = 136, OpFNegate = 127, OpBitcast = 124, OpSelect = 169, OpDot = 148, OpVectorTimesScalar = 142,
                   OpImageGather = 96;

/// the constant block that holds the lights (the sun's colour and direction, the hemisphere's colours, the ambient scale, the cap on a cell's
/// lamps): c6 in most programs, another number where the translator numbers the blocks otherwise (c15 in the programs of a mesh pipeline).
/// It is the block read where the lamp loop caps a cell's count: min(cluster storage word, block word). "" when the program has no such cap
inline std::string find_light_block(const Mod& m, const Cfg& cfg) {
    const auto load_of = [&](uint32_t id, bool* storage) -> std::string {
        const uint32_t* ld = m.is(id, rd::OpLoad);
        if (!ld) return "";
        const uint32_t* ch = m.is(ld[3], rd::OpAccessChain);
        if (!ch) ch = m.is(ld[3], rd::OpInBoundsAccessChain);
        const uint32_t* var = ch ? m.is(ch[3], rd::OpVariable) : nullptr;
        if (!var) return "";
        *storage = var[3] == rr::detail::kStorage;
        return var[3] == rr::detail::kStorage || var[3] == rr::detail::kUniform ? m.name_of(ch[3]) : "";
    };
    for (uint32_t i = cfg.first; i < cfg.end; i++) {
        if (m.op(i) != rd::OpExtInst || m.a(i)[3] != m.glsl || (m.a(i)[4] != 38 && m.a(i)[4] != 39) || m.len(i) != 7) continue;
        bool s0 = false, s1 = false;
        const std::string x = load_of(m.a(i)[5], &s0), y = load_of(m.a(i)[6], &s1);
        if (!x.empty() && !y.empty() && s0 != s1) return s0 ? y : x;
    }
    return "";
}

/// Which lanes of every id of the function are exactly 0 when the light's sources are (bit l of z[id]: lane l)
struct Dark {
    const Mod& m;
    const Cfg& cfg;
    std::vector<uint8_t> z, done;
    std::unordered_map<uint32_t, uint32_t> header_init;   // (an accumulator's header phi -> the value it starts from)
    std::unordered_map<uint32_t, uint32_t> back_of;       // (the value an accumulator takes from the loop's body -> its header phi)
    std::unordered_set<uint32_t> loop_labels;             // (the labels of the blocks of the lighting loops, merge blocks included)
    std::string light_block = "c6";      // (find_light_block)

    Dark(const Mod& mod, const Cfg& c) : m(mod), cfg(c), z(mod.bound, 0), done(mod.bound, 0) {}

    uint32_t type_of(uint32_t id) const {
        const int32_t d = m.def_of(id);
        if (d < 0) return 0;
        const uint32_t code = m.op(static_cast<uint32_t>(d));
        const rd::Shape sh = rd::shape_of(code);
        return sh.result == 2 || !sh.known() ? m.a(static_cast<uint32_t>(d))[1] : 0;
    }
    uint8_t full(uint32_t type) const {
        const uint32_t l = m.lanes(type);
        return l == 0 ? 0 : l >= 4 ? 15 : static_cast<uint8_t>((1u << l) - 1);
    }
    uint8_t get(uint32_t id) {
        if (id >= m.bound) return 0;
        if (done[id]) return z[id];
        const int32_t d = m.def_of(id);
        if (d < 0 || static_cast<uint32_t>(d) >= cfg.first) return 0;
        const uint32_t di = static_cast<uint32_t>(d), code = m.op(di);
        const uint32_t* a = m.a(di);
        uint8_t mask = 0;
        if (code == rd::OpConstantNull) mask = full(a[1]);
        else if (code == rd::OpConstant) mask = m.is32(a[1]) && (a[3] << 1) == 0 ? 1 : 0;   // (+0 and -0)
        else if (code == rd::OpConstantComposite) {
            for (uint32_t k = 3; k < m.len(di) && k - 3 < 4; k++) mask |= static_cast<uint8_t>((get(a[k]) & 1) << (k - 3));
        }
        done[id] = 1;
        return z[id] = mask;
    }

    uint8_t shuffle(const uint32_t* a, uint32_t n) {
        const uint8_t x = get(a[3]), y = get(a[4]);
        const uint32_t lx = m.lanes(type_of(a[3]));
        uint8_t mask = 0;
        for (uint32_t k = 5; k < n && k - 5 < 4; k++) {
            const uint32_t s = a[k];
            const uint8_t bit = s == 0xffffffffu ? 0 : s < lx ? static_cast<uint8_t>((x >> s) & 1) : static_cast<uint8_t>((y >> (s - lx)) & 1);
            mask |= static_cast<uint8_t>(bit << (k - 5));
        }
        return mask;
    }
    uint8_t construct(const uint32_t* a, uint32_t n) {
        uint8_t mask = 0;
        uint32_t lane = 0;
        for (uint32_t k = 3; k < n && lane < 4; k++) {
            const uint32_t l = std::max<uint32_t>(m.lanes(type_of(a[k])), 1);
            const uint8_t g = get(a[k]);
            for (uint32_t q = 0; q < l && lane < 4; q++, lane++) mask |= static_cast<uint8_t>(((g >> q) & 1) << lane);
        }
        return mask;
    }
    /// min (upper) or max of two values where one is 0 and the other a literal of the sign that leaves it 0 (min(0, +big) = 0, max(0, -big) = 0), or both are
    uint8_t bound(uint32_t x, uint32_t y, bool upper) {
        const auto lit_ok = [&](uint32_t k) {
            const auto v = m.value.find(k);
            if (v == m.value.end() || !m.is32(type_of(k))) return false;
            const float f = rr::detail::as_float(v->second);
            return upper ? f >= 0.0f : f <= 0.0f;
        };
        return static_cast<uint8_t>((get(x) & get(y)) | (get(x) & (lit_ok(y) ? 1 : 0)) | (get(y) & (lit_ok(x) ? 1 : 0)));
    }
    uint8_t ext(const uint32_t* a) {
        if (a[3] != m.glsl) return 0;
        const uint32_t k = a[4];
        switch (k) {
        case 50: return static_cast<uint8_t>((get(a[5]) | get(a[6])) & get(a[7]));
        case 37: case 79: return bound(a[5], a[6], true);
        case 40: case 80: return bound(a[5], a[6], false);
        case 43: case 81: return get(a[5]) & get(a[6]);   // (clamp(x, lo, hi) of a 0 with a lower bound of 0 is 0)
        case 4: case 31: case 8: case 3: case 9: case 2: return get(a[5]);   // (not pow: pow(0, 0) is 1)
        default: return 0;
        }
    }
    /// the header phi of the accumulator that a value is, is the loop's body's hand-on of, or that a phi (the end of the loop's diamond, or of a
    /// chain of them) takes its value from the loop's side of; 0: it is none
    uint32_t accumulator_of_id(uint32_t id, int depth = 0) const {
        if (header_init.count(id)) return id;
        const auto b = back_of.find(id);
        if (b != back_of.end()) return b->second;
        const int32_t d = m.def_of(id);
        if (depth > 8 || d < 0 || m.op(static_cast<uint32_t>(d)) != rd::OpPhi) return 0;
        return accumulator_of(m.a(static_cast<uint32_t>(d)), m.len(static_cast<uint32_t>(d)), id, depth + 1);
    }
    uint32_t accumulator_of(const uint32_t* a, uint32_t n, uint32_t self, int depth = 0) const {
        for (uint32_t k = 3; k + 1 < n; k += 2) {
            if (a[k] == self || !loop_labels.count(a[k + 1])) continue;   // (only the edge that leaves the loop: another branch's value stays a select's arm)
            if (const uint32_t h = accumulator_of_id(a[k], depth)) return h;
        }
        return 0;
    }
    bool light_pointer(uint32_t ptr) const {
        const int32_t d = m.def_of(ptr);
        if (d < 0) return false;
        const uint32_t di = static_cast<uint32_t>(d), code = m.op(di);
        const uint32_t* a = m.a(di);
        const uint32_t var = code == rd::OpAccessChain || code == rd::OpInBoundsAccessChain ? a[3] : ptr;
        const uint32_t* v = m.is(var, rd::OpVariable);
        return v && (v[3] == rr::detail::kUniform || v[3] == rr::detail::kStorage) && (v[3] == rr::detail::kStorage || m.name_of(var) == light_block);
    }

    /// A product of the light block's word 225 and the material block's word 106 (the draw's emission intensity): `c5[106] * c6[225]`. The lit programs with
    /// an emissive texture multiply it with that product (the lantern glass a1c74226a51fb7ce: `v5266 = c6.f[225u] * c5.f[106u]`, the door's panes f76f461080f8dc36:
    /// `v7355 = c5.f[106u] * c6.f[225u]`, stored as `emissive * that + lit`): the frame's scale of the emission, a word of the draw like c5[106], not a light's source. Treated as 0
    /// with the lights off it made every such glass `none`. The same word elsewhere (a lit term's scale: the shadowed sun, the ambient) stays a source, and one load serves all its
    /// uses: so it is the PRODUCT that is exempt (its mask is 0, and emit_find seeds the lifter's memo with c6[225] * c5[106] for it). The value of c6[225] is read from the draw with
    /// the other words (block 6)
    std::unordered_set<uint32_t> scale_products;
    bool exempt = false;   // (the retry's: emit_find looks for scale products only when a first reading found no emission)
    /// The scalar word a load reads from a constant block's variable: false when it is not one (the variable's name in `block`)
    bool load_word(uint32_t id, std::string* block, uint32_t* word) const {
        const int32_t d = m.def_of(id);
        if (d < 0 || m.op(static_cast<uint32_t>(d)) != rd::OpLoad) return false;
        const int32_t c = m.def_of(m.a(static_cast<uint32_t>(d))[3]);
        if (c < 0) return false;
        const uint32_t ci = static_cast<uint32_t>(c), code = m.op(ci);
        if ((code != rd::OpAccessChain && code != rd::OpInBoundsAccessChain) || m.len(ci) != 6) return false;
        const uint32_t* a = m.a(ci);
        const auto k = m.value.find(a[5]);
        const auto res = m.type.find(a[1]);
        if (k == m.value.end() || res == m.type.end() || res->second.op != rd::OpTypePointer || m.lanes(res->second.y) != 1) return false;
        *block = m.name_of(a[3]);
        *word = k->second;
        return true;
    }
    void find_scale_products() {
        for (uint32_t i = cfg.first; i < cfg.end; i++) {
            if (m.op(i) != OpFMul || m.len(i) != 5) continue;
            const uint32_t* a = m.a(i);
            for (int side = 0; side < 2; side++) {
                std::string scale, intensity;
                uint32_t sw = 0, iw = 0;
                if (load_word(a[3 + side], &scale, &sw) && load_word(a[4 - side], &intensity, &iw) && scale == light_block && sw == kEmissionScaleWord &&
                    intensity == "c" + std::to_string(kMaterialBlock) && iw == 106)
                    scale_products.insert(a[2]);
            }
        }
    }

    void run() {
        if (exempt) find_scale_products();
        for (uint32_t i = cfg.first; i < cfg.end; i++) {
            const uint32_t code = m.op(i);
            const uint32_t* a = m.a(i);
            const rd::Shape sh = rd::shape_of(code);
            if (sh.result != 2 || m.len(i) < 3) continue;
            const uint32_t id = a[2];
            if (id >= m.bound) continue;
            const uint32_t n = m.len(i);
            const uint8_t fm = full(a[1]);
            uint8_t mask = 0;
            switch (code) {
            case rd::OpLoad:
                if (light_pointer(a[3])) mask = fm;
                break;
            case OpFAdd: case OpFSub: mask = get(a[3]) & get(a[4]); break;
            case OpFMul: mask = scale_products.count(id) ? 0 : get(a[3]) | get(a[4]); break;
            case OpFDiv: case OpFNegate: case OpBitcast: case rd::OpCopyObject: mask = get(a[3]); break;
            case OpSelect: mask = get(a[4]) & get(a[5]); break;
            case rd::OpCompositeConstruct: mask = construct(a, n); break;
            case rd::OpCompositeExtract: mask = n == 5 && a[4] < 4 ? static_cast<uint8_t>((get(a[3]) >> a[4]) & 1) : 0; break;
            case rd::OpVectorShuffle: mask = shuffle(a, n); break;
            case OpDot: mask = get(a[3]) == full(type_of(a[3])) || get(a[4]) == full(type_of(a[4])) ? 1 : 0; break;
            case OpVectorTimesScalar: mask = static_cast<uint8_t>(get(a[3]) | ((get(a[4]) & 1) ? fm : 0)); break;
            case rd::OpExtInst: mask = ext(a); break;
            case rd::OpPhi:
                // (an accumulator's header phi starts from its first value; the phi that merges it after the loop takes the loop's side: the sum of the
                // lights' terms is 0 in the dark, so the value is the one it started from)
                if (const auto h = header_init.find(id); h != header_init.end()) { mask = get(h->second); break; }
                if (const uint32_t acc = accumulator_of(a, n, id)) { mask = z[acc]; break; }
                mask = fm;
                for (uint32_t k = 3; k + 1 < n; k += 2)
                    if (a[k] != id) mask &= get(a[k]);
                break;
            case rd::OpImageSampleImplicitLod: case rd::OpImageSampleExplicitLod: case OpImageGather:
                if (n > 4 && m.lanes(type_of(a[4])) == 3) mask = fm;   // (a cube or a volume: the environment)
                break;
            default: break;
            }
            if (code != rd::OpPhi) {
                const auto b = back_of.find(id);
                if (b != back_of.end()) mask = z[b->second];   // (what the loop's body hands on: the accumulator's own value, its terms 0)
            }
            z[id] = mask & fm;
            done[id] = 1;
        }
    }
};

/// The tree without its zeros: x + 0 = x, fma(a, b, 0) = a * b, 0 * x = 0, a NaN guard select(isnan(x), 0, x) = x (the value differs only for
/// a NaN), and what the pool folds of literals
struct Simplify {
    Ctx& ctx;
    std::unordered_map<uint32_t, uint32_t> memo;
    uint32_t work = 400000;   // (nodes the same-condition substitution may visit in all: it is quadratic on a tree of many selects)
    explicit Simplify(Ctx& c) : ctx(c) {}
    rr::detail::Pool& P() { return ctx.pool; }
    bool zero(uint32_t x) {
        float v = 0;
        return P().is_lit(x, &v) && v == 0.0f;
    }
    uint32_t go(uint32_t i, int depth = 0) {
        if (i == kNone || depth > 1400) return i;
        const auto k = memo.find(i);
        if (k != memo.end()) return k->second;
        const Node n = ctx.r.nodes[i];
        if (n.kind != Kind::kOp) return memo[i] = i;
        const uint32_t a = go(n.a, depth + 1), b = go(n.b, depth + 1), c = go(n.c, depth + 1);
        return memo[i] = build(n.op, a, b, c, n.bits);
    }
    /// x of min(+big, max(x, -big)) (the translator's clamp to the finite range, in either operand order); kNone when it is not that
    uint32_t unclamped(uint32_t i) {
        const auto big = [&](uint32_t k, float sign) {
            float v = 0;
            return P().is_lit(k, &v) && v * sign >= 1.0e29f;
        };
        const Node& lo = P().n[i];
        if (lo.kind != Kind::kOp || lo.op != Op::kMin) return kNone;
        const uint32_t m = big(lo.a, 1.0f) ? lo.b : big(lo.b, 1.0f) ? lo.a : kNone;
        if (m == kNone || P().n[m].kind != Kind::kOp || P().n[m].op != Op::kMax) return kNone;
        const Node& hi = P().n[m];
        return big(hi.a, -1.0f) ? hi.b : big(hi.b, -1.0f) ? hi.a : kNone;
    }
    /// whether a select of condition `cond` stands within `depth` operations below node i
    bool inner(uint32_t i, uint32_t cond, int depth) {
        if (i == kNone || depth < 0) return false;
        const Node& n = P().n[i];
        if (n.kind != Kind::kOp) return false;
        if (n.op == Op::kSelect && n.a == cond) return true;
        return inner(n.a, cond, depth - 1) || inner(n.b, cond, depth - 1) || inner(n.c, cond, depth - 1);
    }
    /// node i with every select of condition `cond` replaced by its arm for `value`
    uint32_t subst(uint32_t i, uint32_t cond, bool value, std::unordered_map<uint32_t, uint32_t>& memo, int depth = 0) {
        if (i == kNone || depth > 1400 || work == 0) return i;
        const auto k = memo.find(i);
        if (k != memo.end()) return k->second;
        work--;
        const Node n = P().n[i];
        uint32_t out = i;
        if (n.kind == Kind::kOp) {
            if (n.op == Op::kSelect && n.a == cond) out = subst(value ? n.b : n.c, cond, value, memo, depth + 1);
            else {
                const uint32_t a = subst(n.a, cond, value, memo, depth + 1), b = subst(n.b, cond, value, memo, depth + 1), c = subst(n.c, cond, value, memo, depth + 1);
                if (a != n.a || b != n.b || c != n.c) out = build(n.op, a, b, c, n.bits);
            }
        }
        return memo[i] = out;
    }
    uint32_t build(Op op, uint32_t a, uint32_t b, uint32_t c, uint8_t bits) {
        switch (op) {
        case Op::kAdd: if (zero(a)) return b; if (zero(b)) return a; break;
        case Op::kSub: if (zero(b)) return a; if (zero(a)) return P().op(Op::kNeg, b); break;
        case Op::kMul: if (zero(a) || zero(b)) return P().lit(0); break;
        case Op::kDiv: if (zero(a)) return P().lit(0); break;
        case Op::kNeg: if (zero(a)) return a; break;
        case Op::kAnd: if (zero(a) || zero(b)) return P().lit(0); break;
        case Op::kFma:
            if (zero(a) || zero(b)) return c;
            if (zero(c)) return build(Op::kMul, a, b, kNone, 0);
            break;
        case Op::kSelect: {
            // (select(c, x + select(c, 0, 1), x): inside the arm the same condition is known, so the inner select is its arm, and the two arms are one: the door's panes f76f461080f8dc36)
            if (b != c && work > 0 && (inner(b, a, 3) || inner(c, a, 3))) {
                std::unordered_map<uint32_t, uint32_t> m1, m2;
                const uint32_t tb = subst(b, a, true, m1), tc = subst(c, a, false, m2);
                if (tb == tc) return tb;
            }
            const Node& q = P().n[a];
            if (q.kind == Kind::kOp && q.op == Op::kIsNan && zero(b) && (q.a == c || unclamped(c) == q.a)) return q.a;
            if (q.kind == Kind::kOp && q.op == Op::kIsNan && zero(c) && q.a == b) return b;
            break;
        }
        default: break;
        }
        return P().op(op, a, b, c, bits);
    }
};

}   // namespace detail

/// Reads a fragment program's emission (the file's comment). `vert` may be null. Returns the verdict; out.why and out.fail say what stopped it
/// when it is kRefused.
inline Verdict emit_find_impl(const uint32_t* frag, size_t frag_words, const uint32_t* vert, size_t vert_words, Emission& out, bool exempt) {
    const bool want_map = out.roles.keep_map;   // (a checker's: which node each module id and lane was lifted to, Roles::id_map)
    out = Emission();
    out.roles.keep_map = want_map;
    const auto refuse = [&](rr::Reason why) {
        out.why = why, out.fail.reason = out.fail.failed() ? out.fail.reason : why;
        return out.verdict = Verdict::kRefused;
    };
    detail::Mod fm, vm;
    rr::Reason rr0 = rr::detail::read_module(frag, frag_words, fm);
    if (rr0 != rr::Reason::kFound) return refuse(rr0);
    if (fm.model != 4) return refuse(rr::Reason::kNotFragment);
    if (!fm.named) return refuse(rr::Reason::kNoNames);
    detail::Cfg fc(fm), vc(vm);
    if (!fc.read()) return refuse(rr::Reason::kBroken);
    bool have_vertex = false;
    if (vert && rr::detail::read_module(vert, vert_words, vm) == rr::Reason::kFound && vm.model == 0 && vm.named && vc.read()) have_vertex = true;
    detail::Ctx ctx(out.roles);
    rr::Fail vfail;
    detail::Lifter fl(fm, fc, ctx, true, out.fail), vl(vm, vc, ctx, false, vfail);
    if (have_vertex) fl.vertex = &vl;
    detail::Analysis an(out.roles, fm, fc, ctx, fl, have_vertex ? &vl : nullptr, out.fail);

    // (the lighting loops' accumulators, and whether the program reads a light at all: a loop that accumulates and reads none is a filter)
    detail::Dark dark(fm, fc);
    const std::string cap = detail::find_light_block(fm, fc);
    if (!cap.empty()) dark.light_block = cap;
    dark.exempt = exempt;
    out.light_block = cap;
    for (uint32_t b = 0; b < fc.b.size(); b++) {
        if (fc.b[b].merge_op != detail::rd::OpLoopMerge) continue;
        detail::Finder f(fm, fc);
        f.lh = b, f.lm = fc.block_of_label(fc.b[b].merge);
        if (f.lm == kNone) continue;
        out.loops++;
        const auto acc = f.accumulators();
        out.accumulators += static_cast<uint32_t>(acc.size());
        // (a loop that reads a light: its header's phis start from their first values and the loop's terms are the lights'. A loop that reads none is
        // no lighting loop and its phis are left for the lifting, which refuses them)
        bool reads = false;
        for (uint32_t i = fc.b[b].first; i < fc.b[f.lm].first && !reads; i++)
            reads = f.in_loop(fc.block_of[i]) && fm.op(i) == detail::rd::OpLoad && dark.light_pointer(fm.a(i)[3]);
        if (!reads) continue;
        for (uint32_t k = b; k <= f.lm; k++) dark.loop_labels.insert(fc.b[k].label);
        for (uint32_t i = fc.b[b].first; i < fc.b[b].first + 4096 && i < fc.end && fc.block_of[i] == b; i++) {
            if (fm.op(i) != detail::rd::OpPhi || fm.len(i) != 7) continue;
            const uint32_t* a = fm.a(i);
            for (uint32_t k = 3; k + 1 < 7; k += 2) {
                if (f.in_loop(fc.block_of_label(a[k + 1]))) dark.back_of[a[k]] = a[2];
                else dark.header_init[a[2]] = a[k];
            }
        }
    }
    out.lit = out.accumulators > 0 && !cap.empty();   // (the lamp loop caps a cell's count by a word of the light block: a program with no such cap has no lights)
    if (out.lit) {
        dark.run();
        for (uint32_t i = fc.first; i < fc.end; i++) {
            const detail::rd::Shape sh = detail::rd::shape_of(fm.op(i));
            if (sh.result != 2 || fm.len(i) < 3) continue;
            const uint32_t id = fm.a(i)[2];
            if (id >= fm.bound || !dark.z[id]) continue;
            out.zero_ids++;
            for (uint32_t lane = 0; lane < 4; lane++)
                if (dark.z[id] >> lane & 1) fl.memo[static_cast<uint64_t>(id) << 3 | lane] = ctx.pool.lit(0);
        }
        // (the emission's own scale c6[225] * c5[106]: the product stands as it is, its factor c6[225] being 0 elsewhere)
        for (const uint32_t id : dark.scale_products) {
            Node w6, w5;
            w6.kind = Kind::kConst, w6.block = static_cast<uint16_t>(std::atoi(dark.light_block.c_str() + 1)), w6.word = kEmissionScaleWord;
            w5.kind = Kind::kConst, w5.block = kMaterialBlock, w5.word = 106;
            fl.memo[static_cast<uint64_t>(id) << 3] = ctx.pool.op(Op::kMul, ctx.pool.put(w6), ctx.pool.put(w5));
        }
        // (an accumulator that starts from something that is not 0 (a visibility, a transmittance that starts at 1) is that in the dark: the value
        // it starts from, lifted, stands for its header phi, for what the loop's body hands on and for the phis that merge it after the loop)
        for (const auto& h : dark.header_init) {
            if (dark.z[h.first]) continue;
            const uint32_t x = fl.lift(h.second, 0);
            if (x == kNone) break;
            fl.memo[static_cast<uint64_t>(h.first) << 3] = x;
            for (const auto& b : dark.back_of)
                if (b.second == h.first) fl.memo[static_cast<uint64_t>(b.first) << 3] = x;
        }
        for (uint32_t i = fc.first; i < fc.end; i++) {
            if (fm.op(i) != detail::rd::OpPhi || fm.len(i) < 5) continue;
            const uint32_t id = fm.a(i)[2];
            if (id >= fm.bound || dark.z[id] || dark.header_init.count(id)) continue;
            if (const uint32_t acc = dark.accumulator_of(fm.a(i), fm.len(i), id)) {
                const auto x = fl.memo.find(static_cast<uint64_t>(acc) << 3);
                if (x != fl.memo.end()) fl.memo[static_cast<uint64_t>(id) << 3] = x->second;
            }
        }
    }
    // (the colour: attachment 0's three channels)
    uint32_t raw[3] = {kNone, kNone, kNone};
    for (uint32_t c = 0; c < 3; c++) raw[c] = fl.output(0, c);
    if (out.fail.failed() || raw[0] == kNone || raw[1] == kNone || raw[2] == kNone) return refuse(out.fail.failed() ? out.fail.reason : rr::Reason::kVertexStore);
    for (const auto& s : fl.stores) out.outputs = std::max(out.outputs, (s.first >> 2) + 1);   // (the highest location written + 1)
    uint32_t alpha_raw = kNone;
    {
        const rr::Fail keep = out.fail;
        const uint32_t alpha = fl.output(0, 3);
        out.alpha_read = alpha != kNone && !(ctx.pool.is_lit(alpha));
        if (out.alpha_read) alpha_raw = alpha;
        out.fail = keep;
    }
    if (out.roles.keep_map)
        for (const auto& e : fl.memo) out.roles.id_map.push_back({static_cast<uint32_t>(e.first >> 3), static_cast<uint32_t>(e.first & 7), e.second});
    detail::Simplify simplify(ctx);
    for (uint32_t c = 0; c < 3; c++) out.colour[c] = simplify.go(raw[c]);
    if (alpha_raw != kNone) out.alpha = simplify.go(alpha_raw);   // (for a blend's weight: rt_emit_eval.h; not part of the colour's leaves, shape or classes)
    an.resolve_varyings({out.colour[0], out.colour[1], out.colour[2]});
    // (an arm that could not be lifted and no select decided against)
    {
        rr::Cone cone;
        an.cone_of({out.colour[0], out.colour[1], out.colour[2]}, cone);
        if (cone.unknown != kNone) return out.fail = out.roles.unknowns[cone.unknown], refuse(out.fail.reason);
    }
    detail::collect(out.roles, out.colour, out.leaves);
    out.dep = detail::dependence(out.leaves);
    out.point = detail::find_point(out.roles, out.colour);
    detail::gating(out.roles, out.colour, out.leaves, out.kills, out.factors);
    for (const Node& n : out.roles.nodes)
        if (n.kind == Kind::kLit && rr::detail::as_float(n.word) > 1.0f && rr::detail::as_float(n.word) < 1.0e6f) out.hdr_literal = true;
    detail::Text shape(out.roles, true);
    for (uint32_t c = 0; c < 3; c++) out.shape = detail::Text::mix(out.shape, shape.go(out.colour[c]).second);
    out.shape_text = shape.go(out.colour[0]).first.substr(0, 240);
    bool zero = true;
    for (uint32_t c = 0; c < 3; c++) {
        float v = 0;
        zero = zero && ctx.pool.is_lit(out.colour[c], &v) && v == 0.0f;
    }
    const Leaves& l = out.leaves;
    const bool leafless = l.words.empty() && l.tables.empty() && l.storage.empty() && l.attrs.empty() && l.derived.empty() && l.tex.empty() && !l.frag_coord && !l.front &&
                          !l.derivatives && !l.wave && !l.instance_index;
    for (const Word& w : out.kills)
        if (w.block == kMaterialBlock) out.gated = true;
    out.verdict = !out.lit ? Verdict::kUnlit : zero ? Verdict::kNone : leafless ? Verdict::kLiteral : Verdict::kEmits;
    if (out.verdict == Verdict::kEmits) out.cls = !out.gated ? Cls::kResidue : out.dep == Dep::kSolid ? Cls::kSolid : Cls::kPixel;
    out.family = family_name(out);
    return out.verdict;
}

/// The reading of a program's emission. A lit program whose colour is 0 with every light off is read again with the emission's own scale `c5[106] * c6[225]` kept (Dark::scale_products):
/// the lantern glass and the door's panes multiply their emissive texture by it, and are `none` without. The second reading stands only when it finds an emission (a program
/// that the retry refuses, or finds nothing in, keeps its first verdict: the same word scales lit terms too, whose cones the lifting may not know)
inline Verdict emit_find(const uint32_t* frag, size_t frag_words, const uint32_t* vert, size_t vert_words, Emission& out) {
    const Verdict first = emit_find_impl(frag, frag_words, vert, vert_words, out, false);
    if (first != Verdict::kNone) return first;
    Emission retry;
    retry.roles.keep_map = out.roles.keep_map;
    if (emit_find_impl(frag, frag_words, vert, vert_words, retry, true) != Verdict::kEmits) return first;
    out = std::move(retry);
    return out.verdict;
}

}   // namespace rt_emit_spirv
