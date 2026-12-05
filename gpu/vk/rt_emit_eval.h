// SPDX-License-Identifier: GPL-3.0-or-later
// E folded with a draw's own words (rt_emit_spirv.h finds E): the colour a draw's emission would have, with what the draw does not decide
// taken as 1 and said so. Nothing of Vulkan here: the words come through a function, so the run-time census (vk_rt_emit.cpp) and the
// tests give them in their own way.
#pragma once

#include <algorithm>
#include <cstring>
#include <functional>
#include <unordered_map>

#include "rt_emit_types.h"

namespace rt_emit_spirv {

/// What a draw gives a program: the words of its constant blocks (false: the block is not bound or the word is past its used size)
using WordReader = std::function<bool(uint32_t block, uint32_t word, uint32_t* bits)>;

struct Folded {
    float v[3] = {0, 0, 0};          // (E's colour, per channel)
    uint32_t assumed_textures = 0;   // (texture channels taken as `texture_value`: the mask's own mean is not known here)
    uint32_t assumed_vertex = 0;     // (per-vertex data or varyings taken as `vertex_value`)
    uint32_t assumed_pixel = 0;      // (the fragment position, derivatives, storage words and the like taken as 0)
    uint32_t missing_words = 0;      // (words the draw did not give: taken as 0)
    bool exact = false;              // (nothing was assumed: E's value is the colour of the draw)
    float alpha = 1.0f;              // (the output's alpha, for a blend's weight: 1 when the program has no alpha that is not a literal)
    bool alpha_exact = true;         // (nothing was assumed in the alpha either)
};

struct Folder {
    const rr::Roles& r;
    const WordReader& words;
    float texture_value = 1.0f, vertex_value = 1.0f;
    Folded out;
    std::unordered_map<uint32_t, float> memo;

    Folder(const rr::Roles& roles, const WordReader& w) : r(roles), words(w) {}

    float word(uint32_t block, uint32_t index) {
        uint32_t bits = 0;
        if (words(block, index, &bits)) return rr::detail::as_float(bits);
        out.missing_words++;
        return 0.0f;
    }
    float go(uint32_t i, int depth = 0) {
        if (i == kNone || depth > 1500) return 0.0f;
        const auto k = memo.find(i);
        if (k != memo.end()) return k->second;
        const float v = eval(i, depth);
        memo[i] = v;
        return v;
    }
    float eval(uint32_t i, int depth) {
        const rr::Node& n = r.nodes[i];
        switch (n.kind) {
        case rr::Kind::kLit: return rr::detail::as_float(n.word);
        case rr::Kind::kConst: return word(n.block, n.word);
        case rr::Kind::kConstAt: return word(n.block, rr::detail::as_bits(go(n.a, depth + 1)));
        case rr::Kind::kSample: out.assumed_textures++; return texture_value;
        case rr::Kind::kVarying: case rr::Kind::kVertex: out.assumed_vertex++; return vertex_value;
        case rr::Kind::kOp: {
            const float a = n.a != kNone ? go(n.a, depth + 1) : 0.0f;
            if (n.op == rr::Op::kSelect) return a != 0.0f ? go(n.b, depth + 1) : go(n.c, depth + 1);
            return rr::detail::apply(n.op, n.bits, a, n.b != kNone ? go(n.b, depth + 1) : 0.0f, n.c != kNone ? go(n.c, depth + 1) : 0.0f);
        }
        default: out.assumed_pixel++; return 0.0f;
        }
    }
};

/// E's colour for a draw whose words `words` gives
inline Folded fold(const Emission& e, const WordReader& words, float texture_value = 1.0f, float vertex_value = 1.0f) {
    Folder f(e.roles, words);
    f.texture_value = texture_value, f.vertex_value = vertex_value;
    for (int c = 0; c < 3; c++) {
        const float v = f.go(e.colour[c]);
        f.out.v[c] = v == v ? v : 0.0f;
    }
    f.out.exact = !f.out.assumed_textures && !f.out.assumed_vertex && !f.out.assumed_pixel && !f.out.missing_words;
    if (e.alpha != kNone) {
        const Folded before = f.out;
        const float a = f.go(e.alpha);
        f.out.alpha = a == a ? a : 1.0f;
        f.out.alpha_exact = f.out.assumed_textures == before.assumed_textures && f.out.assumed_vertex == before.assumed_vertex &&
                            f.out.assumed_pixel == before.assumed_pixel && f.out.missing_words == before.missing_words;
        f.out.assumed_textures = before.assumed_textures, f.out.assumed_vertex = before.assumed_vertex;   // (the colour's counts are the line's)
        f.out.assumed_pixel = before.assumed_pixel, f.out.missing_words = before.missing_words;
    }
    return f.out;
}

/// E folded as an UPPER BOUND where it depends on the pixel (a rim's `(c5[73] + |N.V|^c5[72]) * c5[74]`, a normal-mapped term): a subtree that has a leaf the draw does not decide (a
/// texture sample, a varying, a vertex value, the fragment position, a storage word) is 1 unless it is a sum, product, difference, quotient, negation, minimum, maximum, fma or
/// select of such subtrees, which are folded structurally (a clamp above it keeps the bound at most 1: min(1, max(0, 1 + c5[73]) ...)); a subtree with only the draw's words and literals
/// is folded exactly. The ordinary fold puts 1 in each varying and a function of it (a power of an absolute value of a dot of 1s) comes out as an arbitrary number
struct BoundFolder {
    const rr::Roles& r;
    Folder exact;
    std::unordered_map<uint32_t, int8_t> frees;
    std::unordered_map<uint64_t, float> memo;
    uint32_t assumed = 0;
    BoundFolder(const rr::Roles& roles, const WordReader& w) : r(roles), exact(roles, w) {}

    bool free(uint32_t i, int depth = 0) {
        if (i == kNone || depth > 1500) return false;
        const auto k = frees.find(i);
        if (k != frees.end()) return k->second != 0;
        const rr::Node& n = r.nodes[i];
        bool f = false;
        switch (n.kind) {
        case rr::Kind::kLit: case rr::Kind::kConst: break;
        case rr::Kind::kConstAt: f = free(n.a, depth + 1); break;
        case rr::Kind::kOp: f = free(n.a, depth + 1) || free(n.b, depth + 1) || free(n.c, depth + 1); break;
        default: f = true; break;
        }
        frees[i] = f ? 1 : 0;
        return f;
    }
    /// `low`: the value is wanted as small as it can be (it stands under an odd number of negations: `1 - texture.a`), so a free leaf is 0 there and 1 otherwise
    float go(uint32_t i, bool low = false, int depth = 0) {
        if (i == kNone || depth > 1500) return 0.0f;
        const uint64_t key = static_cast<uint64_t>(i) << 1 | (low ? 1u : 0u);
        const auto k = memo.find(key);
        if (k != memo.end()) return k->second;
        float v;
        const rr::Node& n = r.nodes[i];
        if (!free(i)) v = exact.go(i);
        else if (n.kind != rr::Kind::kOp) assumed++, v = low ? 0.0f : 1.0f;
        else {
            const auto a = [&](bool l) { return n.a != kNone ? go(n.a, l, depth + 1) : 0.0f; };
            const auto b = [&](bool l) { return n.b != kNone ? go(n.b, l, depth + 1) : 0.0f; };
            const auto c = [&](bool l) { return n.c != kNone ? go(n.c, l, depth + 1) : 0.0f; };
            switch (n.op) {
            case rr::Op::kMul: v = a(low) * b(low); break;
            case rr::Op::kAdd: v = a(low) + b(low); break;
            case rr::Op::kSub: v = a(low) - b(!low); break;
            case rr::Op::kNeg: v = -a(!low); break;
            case rr::Op::kMin: v = std::min(a(low), b(low)); break;
            case rr::Op::kMax: v = std::max(a(low), b(low)); break;
            case rr::Op::kFma: v = a(low) * b(low) + c(low); break;
            case rr::Op::kDiv: v = free(n.b) ? a(low) : a(low) / b(low); break;   // (a free denominator: 1)
            case rr::Op::kSelect:
                if (!free(n.a)) v = exact.go(n.a) != 0.0f ? b(low) : c(low);   // (the draw decides)
                else v = std::max(b(low), c(low));                              // (the pixel decides: the larger arm)
                break;
            default: assumed++, v = low ? 0.0f : 1.0f; break;
            }
        }
        if (v != v) v = 0.0f;
        return memo[key] = v;
    }
};
/// E's colour for a draw as an upper bound (BoundFolder); `assumed_*` count the free leaves taken as 1, `exact` is false when any was
inline Folded fold_bound(const Emission& e, const WordReader& words) {
    BoundFolder f(e.roles, words);
    Folded out;
    for (int c = 0; c < 3; c++) out.v[c] = f.go(e.colour[c]);
    out.assumed_textures = f.assumed;
    out.missing_words = f.exact.out.missing_words;
    out.exact = !f.assumed && !out.missing_words;
    return out;
}

}   // namespace rt_emit_spirv
