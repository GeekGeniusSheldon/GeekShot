// SPDX-License-Identifier: GPL-3.0-or-later
// (Ported from #1151, Drommedhar's emissive lights thread, GPL.)
// What an emission tree is made of (rt_emit_spirv.h finds it): its leaves, how it depends on the pixel, which draw words gate and scale it,
// whether it measures a distance from a point of the draw's, and a hash of its shape for the family. All of it reads the nodes only; nothing
// of Vulkan, nothing of a module here.
#pragma once

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "rt_emit_types.h"

namespace rt_emit_spirv {

using rr::Kind;
using rr::Node;
using rr::Op;

namespace detail {

inline void push3(std::vector<uint32_t>& todo, const Node& n) {
    if (n.c != kNone) todo.push_back(n.c);
    if (n.b != kNone) todo.push_back(n.b);
    if (n.a != kNone) todo.push_back(n.a);
}

template <class T>
inline void add_unique(std::vector<T>& v, const T& x) {
    if (std::find(v.begin(), v.end(), x) == v.end()) v.push_back(x);
}

/// the leaves of the three channels' trees (`roots[c]`, kNone: the channel is not read), the coordinates' leaves apart
inline void collect(const rr::Roles& r, const uint32_t roots[3], Leaves& out) {
    for (uint32_t c = 0; c < 3; c++) {
        if (roots[c] == kNone) continue;
        std::unordered_set<uint32_t> seen;
        std::vector<uint32_t> todo{roots[c]};
        while (!todo.empty()) {
            const uint32_t i = todo.back();
            todo.pop_back();
            if (i == kNone || !seen.insert(i).second) continue;
            const Node& n = r.nodes[i];
            out.nodes++;
            switch (n.kind) {
            case Kind::kConst: add_unique(out.words, Word{n.block, n.word}); break;
            case Kind::kConstAt: add_unique(out.tables, n.block); todo.push_back(n.a); break;
            case Kind::kStorage: add_unique(out.storage, n.block); todo.push_back(n.a); break;
            case Kind::kTexSize: todo.push_back(n.a); break;
            case Kind::kTexLod: out.derivatives = true; break;
            case Kind::kVarying:
                if (n.a != kNone && r.nodes[n.a].kind == Kind::kVertex) add_unique(out.attrs, n.loc);
                else add_unique(out.derived, n.loc);
                break;
            case Kind::kFragCoord: out.frag_coord = true; break;
            case Kind::kFrontFacing: out.front = true; break;
            case Kind::kBuiltin: out.instance_index = true; break;
            case Kind::kWave: out.wave = true; todo.push_back(n.a); break;
            case Kind::kUnknown: out.unknown = true; break;
            case Kind::kSample: {
                const rr::Sample& s = r.samples[n.word];
                auto it = std::find_if(out.tex.begin(), out.tex.end(), [&](const TexUse& t) { return t.sample == n.word; });
                if (it == out.tex.end()) {
                    TexUse t;
                    t.sample = n.word, t.cbuf = s.cbuf, t.offset = s.offset, t.volume = s.lanes == 3;
                    std::vector<uint32_t> ct;
                    std::unordered_set<uint32_t> cs;
                    for (uint32_t k = 0; k < s.lanes; k++) ct.push_back(s.coord[k]);
                    if (s.lod != kNone) ct.push_back(s.lod);
                    while (!ct.empty() && cs.size() < 4000) {
                        const uint32_t x = ct.back();
                        ct.pop_back();
                        if (x == kNone || !cs.insert(x).second) continue;
                        const Node& q = r.nodes[x];
                        if (q.kind == Kind::kFragCoord) t.screen = true;
                        if (q.kind == Kind::kOp) push3(ct, q);
                        if (q.kind == Kind::kConstAt || q.kind == Kind::kStorage || q.kind == Kind::kTexSize) ct.push_back(q.a);
                    }
                    out.tex.push_back(t);
                    it = out.tex.end() - 1;
                }
                it->chans[c] |= 1u << (n.comp & 7);
                break;
            }
            case Kind::kOp:
                if (n.op == Op::kDdx || n.op == Op::kDdy || n.op == Op::kFwidth) out.derivatives = true;
                push3(todo, n);
                break;
            default: break;
            }
        }
    }
    std::sort(out.words.begin(), out.words.end());
    std::sort(out.tables.begin(), out.tables.end());
    std::sort(out.storage.begin(), out.storage.end());
    std::sort(out.attrs.begin(), out.attrs.end());
    std::sort(out.derived.begin(), out.derived.end());
    for (TexUse& t : out.tex) {
        const bool one = t.chans[0] == t.chans[1] && t.chans[1] == t.chans[2] && t.chans[0] && !(t.chans[0] & (t.chans[0] - 1));
        const bool own = t.chans[0] == 1 && t.chans[1] == 2 && t.chans[2] == 4;
        t.role = one ? TexRole::kMask : own ? TexRole::kColour : TexRole::kMixed;
    }
}

inline Dep dependence(const Leaves& l) {
    bool screen = l.frag_coord || l.front || l.derivatives || l.wave;
    for (const TexUse& t : l.tex) screen = screen || t.screen;
    if (screen) return Dep::kScreen;
    return l.derived.empty() ? Dep::kSolid : Dep::kView;
}

/// the node's cone has a leaf that differs from vertex to vertex or pixel to pixel
inline bool per_vertex(const rr::Roles& r, uint32_t i, std::unordered_map<uint32_t, bool>& memo, int depth = 0) {
    if (i == kNone || depth > 600) return false;
    const auto k = memo.find(i);
    if (k != memo.end()) return k->second;
    memo[i] = false;
    const Node& n = r.nodes[i];
    bool v = n.kind == Kind::kVarying || n.kind == Kind::kVertex || n.kind == Kind::kFragCoord;
    if (!v && n.kind == Kind::kOp) v = per_vertex(r, n.a, memo, depth + 1) || per_vertex(r, n.b, memo, depth + 1) || per_vertex(r, n.c, memo, depth + 1);
    return memo[i] = v;
}

/// the point: three consecutive words of one block that stand for a position in the draw's space, which the tree measures against the vertices or
/// pixels. Two uses are told: each is subtracted from something per vertex or per pixel (x - c[w], y - c[w+1], z - c[w+2]), or each multiplies
/// three or more different things per vertex or per pixel (a constant vector taken through the rows of a matrix the vertex stage hands on, as the
/// lanterns' glow does: c5[56..58] against three varyings that are the rows of the object's matrix). A colour, which multiplies one factor of its
/// own a channel, is neither
inline Point find_point(const rr::Roles& r, const uint32_t roots[3]) {
    std::vector<Word> subs;
    std::map<Word, std::unordered_set<uint32_t>> partners;
    std::unordered_map<uint32_t, bool> memo;
    std::unordered_set<uint32_t> seen;
    std::vector<uint32_t> todo(roots, roots + 3);
    const auto times = [&](uint32_t cst, uint32_t other) {
        if (r.nodes[cst].kind == Kind::kConst && per_vertex(r, other, memo)) partners[Word{r.nodes[cst].block, r.nodes[cst].word}].insert(other);
    };
    while (!todo.empty()) {
        const uint32_t i = todo.back();
        todo.pop_back();
        if (i == kNone || !seen.insert(i).second) continue;
        const Node& n = r.nodes[i];
        if (n.kind == Kind::kOp && n.op == Op::kSub) {
            for (int side = 0; side < 2; side++) {
                const uint32_t cst = side ? n.a : n.b, other = side ? n.b : n.a;
                if (r.nodes[cst].kind == Kind::kConst && per_vertex(r, other, memo)) add_unique(subs, Word{r.nodes[cst].block, r.nodes[cst].word});
            }
        }
        if (n.kind == Kind::kOp && (n.op == Op::kMul || n.op == Op::kFma)) times(n.a, n.b), times(n.b, n.a);
        if (n.kind == Kind::kOp || n.kind == Kind::kConstAt || n.kind == Kind::kStorage || n.kind == Kind::kTexSize) push3(todo, n);
    }
    for (const auto& w : partners)
        if (w.second.size() >= 3) add_unique(subs, w.first);
    subs.erase(std::remove_if(subs.begin(), subs.end(), [](const Word& w) { return w.block != kMaterialBlock; }), subs.end());   // (a camera's or an object's matrix is not a point)
    std::sort(subs.begin(), subs.end());
    Point p;
    for (const Word& w : subs)
        if (std::find(subs.begin(), subs.end(), Word{w.block, w.word + 1}) != subs.end() && std::find(subs.begin(), subs.end(), Word{w.block, w.word + 2}) != subs.end()) {
            p.found = true, p.block = w.block, p.word = w.word;
            break;
        }
    return p;
}

/// A value known with certainty when one word of the draw is 0 and everything else is unknown
struct Known {
    bool known = false;
    float v = 0.0f;
};

struct ZeroEval {
    const rr::Roles& r;
    Word zero;
    std::unordered_map<uint32_t, Known> memo;
    ZeroEval(const rr::Roles& roles, Word w) : r(roles), zero(w) {}

    Known go(uint32_t i, int depth = 0) {
        if (i == kNone || depth > 1200) return {};
        const auto k = memo.find(i);
        if (k != memo.end()) return k->second;
        const Known v = eval(i, depth);
        memo[i] = v;
        return v;
    }
    Known eval(uint32_t i, int depth) {
        const Node& n = r.nodes[i];
        if (n.kind == Kind::kLit) return {true, rr::detail::as_float(n.word)};
        if (n.kind == Kind::kConst) return n.block == zero.block && n.word == zero.word ? Known{true, 0.0f} : Known{};
        if (n.kind != Kind::kOp) return {};
        const Known a = n.a != kNone ? go(n.a, depth + 1) : Known{true, 0.0f}, b = n.b != kNone ? go(n.b, depth + 1) : Known{true, 0.0f};
        if (n.op == Op::kSelect) {
            if (a.known) return go(a.v != 0.0f ? n.b : n.c, depth + 1);
            const Known x = b, y = go(n.c, depth + 1);
            return x.known && y.known && x.v == y.v ? x : Known{};
        }
        const Known c = n.c != kNone ? go(n.c, depth + 1) : Known{true, 0.0f};
        if (n.op == Op::kMul && ((a.known && a.v == 0.0f) || (b.known && b.v == 0.0f))) return {true, 0.0f};
        if (n.op == Op::kAnd && ((a.known && a.v == 0.0f) || (b.known && b.v == 0.0f))) return {true, 0.0f};
        if (n.op == Op::kOr && ((a.known && a.v != 0.0f) || (b.known && b.v != 0.0f))) return {true, 1.0f};
        if (n.op == Op::kDiv && a.known && a.v == 0.0f) return {true, 0.0f};
        if (n.op == Op::kFma && ((a.known && a.v == 0.0f) || (b.known && b.v == 0.0f))) return c;
        if (!a.known || !b.known || !c.known) return {};
        return {true, rr::detail::apply(n.op, n.bits, a.v, b.v, c.v)};
    }
};

/// the words on the product spine: E = w1 * w2 * x ... (through products, a quotient's numerator, a negation, a select that has 0 on one side)
inline void spine(const rr::Roles& r, uint32_t i, std::vector<Word>& out, std::unordered_set<uint32_t>& seen, int depth = 0) {
    if (i == kNone || depth > 600 || !seen.insert(i).second) return;
    const Node& n = r.nodes[i];
    if (n.kind == Kind::kConst) return add_unique(out, Word{n.block, n.word});
    if (n.kind != Kind::kOp) return;
    const auto is_zero = [&](uint32_t k) { return r.nodes[k].kind == Kind::kLit && rr::detail::as_float(r.nodes[k].word) == 0.0f; };
    switch (n.op) {
    case Op::kMul: spine(r, n.a, out, seen, depth + 1), spine(r, n.b, out, seen, depth + 1); break;
    case Op::kFma:
        if (is_zero(n.c)) spine(r, n.a, out, seen, depth + 1), spine(r, n.b, out, seen, depth + 1);
        break;
    case Op::kDiv: case Op::kNeg: case Op::kAbs: case Op::kSqrt: spine(r, n.a, out, seen, depth + 1); break;
    case Op::kMax: case Op::kMin: spine(r, n.a, out, seen, depth + 1), spine(r, n.b, out, seen, depth + 1); break;
    case Op::kSelect:
        if (is_zero(n.b)) spine(r, n.c, out, seen, depth + 1);
        else if (is_zero(n.c)) spine(r, n.b, out, seen, depth + 1);
        break;
    default: break;
    }
}

/// the words that kill E (value 0 in all three channels) and the words on its spine
inline void gating(const rr::Roles& r, const uint32_t roots[3], const Leaves& leaves, std::vector<Word>& kills, std::vector<Word>& factors) {
    for (const Word& w : leaves.words) {
        ZeroEval z(r, w);
        bool all = true;
        for (int c = 0; c < 3 && all; c++) {
            if (roots[c] == kNone) continue;
            const Known k = z.go(roots[c]);
            all = k.known && k.v == 0.0f;
        }
        if (all) kills.push_back(w);
    }
    std::unordered_set<uint32_t> seen;
    for (int c = 0; c < 3; c++) spine(r, roots[c], factors, seen);
    std::sort(factors.begin(), factors.end());
}

// ---------------------------------------------------------------- the tree as text, and its shape

struct Text {
    const rr::Roles& r;
    bool abstract;                                       // (constants and textures as classes, not named: a shape)
    std::unordered_map<uint32_t, std::pair<std::string, uint64_t>> memo;
    explicit Text(const rr::Roles& roles, bool shape) : r(roles), abstract(shape) {}

    static uint64_t mix(uint64_t h, uint64_t x) { return (h ^ (x + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2))) * 1099511628211ull; }
    static uint64_t hs(const std::string& s) {
        uint64_t h = 1469598103934665603ull;
        for (const unsigned char c : s) h = (h ^ c) * 1099511628211ull;
        return h;
    }
    static bool commutes(Op o) { return o == Op::kAdd || o == Op::kMul || o == Op::kMin || o == Op::kMax || o == Op::kAnd || o == Op::kOr; }

    const std::pair<std::string, uint64_t>& go(uint32_t i, int depth = 0) {
        const auto k = memo.find(i);
        if (k != memo.end()) return k->second;
        std::pair<std::string, uint64_t> v;
        if (i == kNone || depth > 900) {
            v = {"_", 1};
            return memo[i] = v;
        }
        const Node& n = r.nodes[i];
        char b[96];
        switch (n.kind) {
        case Kind::kLit: std::snprintf(b, sizeof b, "%g", static_cast<double>(rr::detail::as_float(n.word))); v.first = b; break;
        case Kind::kConst: std::snprintf(b, sizeof b, abstract ? "C" : "c%u[%u]", n.block, n.word); if (!abstract) v.first = b; else v.first = "C"; break;
        case Kind::kConstAt: v.first = abstract ? "T" : "c" + std::to_string(n.block) + "[table]"; break;
        case Kind::kStorage: v.first = "S"; break;
        case Kind::kVertex: std::snprintf(b, sizeof b, "a%u.%u", n.loc, n.comp); v.first = b; break;
        case Kind::kVarying: {
            const bool plain = n.a != kNone && r.nodes[n.a].kind == Kind::kVertex;
            std::snprintf(b, sizeof b, plain ? "v%u" : "D%u", abstract ? 0u : n.loc);
            v.first = b;
            break;
        }
        case Kind::kFragCoord: v.first = "F"; break;
        case Kind::kFrontFacing: v.first = "FF"; break;
        case Kind::kTexSize: v.first = "SZ"; break;
        case Kind::kTexLod: v.first = "LOD"; break;
        case Kind::kBuiltin: v.first = "IDX"; break;
        case Kind::kWave: v.first = "W"; break;
        case Kind::kUnknown: v.first = "?"; break;
        case Kind::kSample: {
            const rr::Sample& s = r.samples[n.word];
            std::snprintf(b, sizeof b, abstract ? "t.%c" : "t%u_%02x.%c", abstract ? 0u : s.cbuf, abstract ? 0u : s.offset, "rgba"[n.comp & 3]);
            if (abstract) std::snprintf(b, sizeof b, "t%s", s.lanes == 3 ? "3" : "");
            v.first = b;
            break;
        }
        case Kind::kOp: {
            std::vector<std::pair<std::string, uint64_t>> kids;
            for (const uint32_t x : {n.a, n.b, n.c})
                if (x != kNone) kids.push_back(go(x, depth + 1));
            if (commutes(n.op) && kids.size() == 2 && kids[1].first < kids[0].first) std::swap(kids[0], kids[1]);
            v.first = std::string(rr::op_name(n.op)) + "(";
            for (size_t q = 0; q < kids.size(); q++) v.first += (q ? "," : "") + kids[q].first;
            v.first += ")";
            if (v.first.size() > (abstract ? 200u : 30000u)) {
                std::snprintf(b, sizeof b, "#%08llx", static_cast<unsigned long long>(hs(v.first) & 0xffffffffull));
                v.second = hs(v.first);
                v.first = b;
                return memo[i] = v;
            }
            break;
        }
        }
        v.second = hs(v.first);
        return memo[i] = v;
    }
};

}   // namespace detail

/// The family's short name: what E is (its class, rt_emit_types.h; for an unlit program how it depends on the pixel), then its parts: a colour table read at a computed index (tbl), per-vertex colour
/// (vtx), masks (m<n>) and colour textures (c<n>) by the channels they are read through, textures of neither kind (x<n>), a point of the draw's
/// (point), and whether a word of the material block switches it off (gate). The same name for emissions of the same make, whatever their constants
inline std::string family_name(const Emission& e) {
    const Leaves& l = e.leaves;
    int masks = 0, colours = 0, others = 0;
    for (const TexUse& t : l.tex) (t.role == TexRole::kMask ? masks : t.role == TexRole::kColour ? colours : others)++;
    std::string s = e.verdict == Verdict::kEmits ? cls_text(e.cls) : dep_text(e.dep);
    s += ":";
    if (!l.tables.empty()) s += "tbl+";
    if (!l.attrs.empty()) s += "vtx+";
    if (masks) s += "m" + std::to_string(masks) + "+";
    if (colours) s += "c" + std::to_string(colours) + "+";
    if (others) s += "x" + std::to_string(others) + "+";
    if (e.point.found) s += "point+";
    if (e.gated) s += "gate+";
    if (s.back() == '+' || s.back() == ':') s.pop_back();
    return s.back() == ':' ? s + "const" : s;
}

/// the tree as text (exact: the words named)
inline std::string expr_text(const rr::Roles& r, uint32_t node) {
    detail::Text t(r, false);
    return t.go(node).first;
}

}   // namespace rt_emit_spirv
