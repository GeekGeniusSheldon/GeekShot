// rt_emit_spirv.h alone, on modules made here (nothing of the game's): a lit fragment module with the lighting loop's shape (three accumulators, each
// adding (a lamp record's word x the sun's colour word) / pi, the cell's count capped by a word of the light block) and an output colour made after
// it must give back E, the colour with the lights off, as the tree it was made with (checked by evaluating it): emission by a constant and a mask
// texture, a gated emission, a point of the draw's, a colour table; and what is not emission told apart: the fog (left in E, kept apart by how it
// depends on the pixel and by no material word switching it off), the sun's rim, the hemisphere, the probe, a reflection (all 0 in the dark),
// an unlit program, a filter's loop, every near miss refused with its reason.
//   clang++ -std=c++20 -Wall -Wextra -Werror -I.. rt_emit_spirv_test.cpp -o rt_emit_spirv_test && rt_emit_spirv_test
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <vector>

#include "rt_emit_eval.h"
#include "rt_emit_spirv.h"

namespace {
namespace rr = rt_roles_spirv;

enum Op : uint32_t {
    OpName = 5, OpExtInstImport = 11, OpExtInst = 12, OpMemoryModel = 14, OpEntryPoint = 15, OpCapability = 17, OpTypeVoid = 19, OpTypeBool = 20,
    OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeImage = 25, OpTypeSampledImage = 27, OpTypeArray = 28, OpTypeRuntimeArray = 29,
    OpTypeStruct = 30, OpTypePointer = 32, OpTypeFunction = 33, OpConstant = 43, OpFunction = 54, OpFunctionEnd = 56, OpVariable = 59, OpLoad = 61,
    OpStore = 62, OpAccessChain = 65, OpDecorate = 71, OpCompositeConstruct = 80, OpCompositeExtract = 81, OpImageSampleImplicitLod = 87,
    OpConvertFToU = 109, OpIAdd = 128, OpIMul = 132, OpFAdd = 129, OpFSub = 131, OpFMul = 133, OpFDiv = 136, OpFRem = 140, OpFUnordNotEqual = 183,
    OpFOrdLessThan = 184, OpULessThan = 176, OpSelect = 169, OpPhi = 245, OpLoopMerge = 246, OpSelectionMerge = 247, OpLabel = 248,
    OpBranch = 249, OpBranchConditional = 250, OpReturn = 253, OpKill = 252,
};
constexpr uint32_t kLocation = 30, kBuiltIn = 11, kFragCoord = 15;
constexpr float kInvPi = 0.318309886f;

/// A shader module being written: declarations (types, variables, constants) as they are asked for, then the body, one id counter
struct Mod {
    std::vector<uint32_t> decl, body, names, decor;
    uint32_t next = 1;
    const bool fragment;
    bool named = true;
    uint32_t t_void, t_bool, t_f32, t_u32, t_v4, t_v2, t_fn, glsl, main;
    uint32_t p_in_v4, p_in_f32, p_out_v4, p_out_f32, p_cb_f32, p_sb_f32 = 0, p_simg = 0, t_simg = 0, t_img = 0;
    std::unordered_map<uint32_t, uint32_t> floats, uints, in_vars, out_vars, textures;
    std::unordered_map<int, uint32_t> cbs;
    uint32_t ssbo = 0, frag_coord = 0, t_v3 = 0, cube_img = 0, cube_simg = 0, p_cube = 0;
    std::unordered_map<uint32_t, uint32_t> cubes;

    uint32_t id() { return next++; }
    static void put(std::vector<uint32_t>& w, uint32_t code, std::initializer_list<uint32_t> operands) {
        w.push_back(static_cast<uint32_t>(operands.size() + 1) << 16 | code);
        w.insert(w.end(), operands);
    }
    static void put_text(std::vector<uint32_t>& w, uint32_t code, const std::string& s, std::initializer_list<uint32_t> before) {
        std::vector<uint32_t> o(before);
        for (size_t i = 0; i <= s.size(); i += 4) {
            uint32_t word = 0;
            for (size_t k = 0; k < 4 && i + k < s.size(); k++) word |= static_cast<uint32_t>(static_cast<unsigned char>(s[i + k])) << (8 * k);
            o.push_back(word);
        }
        w.push_back(static_cast<uint32_t>(o.size() + 1) << 16 | code);
        w.insert(w.end(), o.begin(), o.end());
    }
    void d(uint32_t code, std::initializer_list<uint32_t> operands) { put(decl, code, operands); }
    void b(uint32_t code, std::initializer_list<uint32_t> operands) { put(body, code, operands); }
    uint32_t emit(uint32_t code, uint32_t type, std::initializer_list<uint32_t> operands, uint32_t result = 0) {
        const uint32_t r = result ? result : id();
        std::vector<uint32_t> o{type, r};
        o.insert(o.end(), operands);
        body.push_back(static_cast<uint32_t>(o.size() + 1) << 16 | code);
        body.insert(body.end(), o.begin(), o.end());
        return r;
    }

    explicit Mod(bool frag) : fragment(frag) {
        t_void = id(), t_bool = id(), t_f32 = id(), t_u32 = id(), t_v4 = id(), t_v2 = id(), t_fn = id(), glsl = id(), main = id();
        d(OpTypeVoid, {t_void}), d(OpTypeBool, {t_bool}), d(OpTypeFloat, {t_f32, 32}), d(OpTypeInt, {t_u32, 32, 0});
        d(OpTypeVector, {t_v4, t_f32, 4}), d(OpTypeVector, {t_v2, t_f32, 2}), d(OpTypeFunction, {t_fn, t_void});
        p_in_v4 = ptr(1, t_v4), p_in_f32 = ptr(1, t_f32), p_out_v4 = ptr(3, t_v4), p_out_f32 = ptr(3, t_f32), p_cb_f32 = ptr(2, t_f32);
    }
    uint32_t ptr(uint32_t sc, uint32_t to) {
        const uint32_t p = id();
        d(OpTypePointer, {p, sc, to});
        return p;
    }
    uint32_t u(uint32_t v) {
        const auto k = uints.find(v);
        if (k != uints.end()) return k->second;
        const uint32_t i = id();
        d(OpConstant, {t_u32, i, v});
        return uints[v] = i;
    }
    uint32_t f(float v) {
        uint32_t bits;
        std::memcpy(&bits, &v, 4);
        const auto k = floats.find(bits);
        if (k != floats.end()) return k->second;
        const uint32_t i = id();
        d(OpConstant, {t_f32, i, bits});
        return floats[bits] = i;
    }
    void name(uint32_t target, const std::string& s) { put_text(names, OpName, s, {target}); }
    uint32_t variable(uint32_t type, uint32_t sc, const std::string& nm) {
        const uint32_t var = id();
        d(OpVariable, {type, var, sc});
        name(var, nm);
        return var;
    }
    uint32_t block(uint32_t sc, bool runtime, const std::string& nm) {
        const uint32_t arr = id(), st = id();
        if (runtime) d(OpTypeRuntimeArray, {arr, t_f32});
        else d(OpTypeArray, {arr, t_f32, u(4096)});
        d(OpTypeStruct, {st, arr});
        return variable(ptr(sc, st), sc, nm);
    }
    uint32_t cbuf(int n) {
        uint32_t& v = cbs[n];
        if (!v) v = block(2, false, "c" + std::to_string(n));
        return v;
    }
    uint32_t storage() {
        if (!ssbo) ssbo = block(12, true, "ssbo1"), p_sb_f32 = ptr(12, t_f32);
        return ssbo;
    }
    uint32_t io(std::unordered_map<uint32_t, uint32_t>& cache, uint32_t loc, bool in) {
        const auto k = cache.find(loc);
        if (k != cache.end()) return k->second;
        const uint32_t var = variable(in ? p_in_v4 : p_out_v4, in ? 1 : 3, (in ? "in_attr" : "out_attr") + std::to_string(loc));
        put(decor, OpDecorate, {var, kLocation, loc});
        return cache[loc] = var;
    }
    uint32_t input(uint32_t loc) { return io(in_vars, loc, true); }
    uint32_t output(uint32_t loc) { return io(out_vars, loc, false); }
    uint32_t texture(uint32_t offset) {
        const auto k = textures.find(offset);
        if (k != textures.end()) return k->second;
        if (!t_img) {
            t_img = id(), t_simg = id();
            d(OpTypeImage, {t_img, t_f32, 1, 0, 0, 0, 1, 0});
            d(OpTypeSampledImage, {t_simg, t_img});
            p_simg = ptr(0, t_simg);
        }
        char nm[32];
        std::snprintf(nm, sizeof nm, "fs_tex2_%02x", offset);
        return textures[offset] = variable(p_simg, 0, nm);
    }
    // ---- values
    uint32_t cword(int block_no, uint32_t word) { return emit(OpLoad, t_f32, {emit(OpAccessChain, p_cb_f32, {cbuf(block_no), u(0), u(word)})}); }
    uint32_t attr(uint32_t loc, uint32_t comp) { return emit(OpLoad, t_f32, {emit(OpAccessChain, p_in_f32, {input(loc), u(comp)})}); }
    uint32_t frag_w() {
        if (!frag_coord) {
            frag_coord = variable(p_in_v4, 1, "v34");
            put(decor, OpDecorate, {frag_coord, kBuiltIn, kFragCoord});
        }
        return emit(OpLoad, t_f32, {emit(OpAccessChain, p_in_f32, {frag_coord, u(3)})});
    }
    uint32_t sample(uint32_t offset, uint32_t uu, uint32_t vv) {
        const uint32_t si = emit(OpLoad, t_simg ? t_simg : (texture(offset), t_simg), {texture(offset)});
        return emit(OpImageSampleImplicitLod, t_v4, {si, emit(OpCompositeConstruct, t_v2, {uu, vv})});
    }
    uint32_t chan(uint32_t vec, uint32_t c) { return emit(OpCompositeExtract, t_f32, {vec, c}); }
    uint32_t mul(uint32_t a, uint32_t c) { return emit(OpFMul, t_f32, {a, c}); }
    uint32_t add(uint32_t a, uint32_t c) { return emit(OpFAdd, t_f32, {a, c}); }
    uint32_t sub(uint32_t a, uint32_t c) { return emit(OpFSub, t_f32, {a, c}); }
    uint32_t fma(uint32_t a, uint32_t c, uint32_t e) { return emit(OpExtInst, t_f32, {glsl, 50, a, c, e}); }
    void store_out(uint32_t loc, uint32_t comp, uint32_t value) { b(OpStore, {emit(OpAccessChain, p_out_f32, {output(loc), u(comp)}), value}); }

    std::vector<uint32_t> finish() const {
        std::vector<uint32_t> w{0x07230203, 0x00010600, 0, next, 0};
        put(w, OpCapability, {1});
        put_text(w, OpExtInstImport, "GLSL.std.450", {glsl});
        put(w, 14, {0, 1});
        put_text(w, OpEntryPoint, "main", {fragment ? 4u : 0u, main});
        if (named) w.insert(w.end(), names.begin(), names.end());
        w.insert(w.end(), decor.begin(), decor.end());
        w.insert(w.end(), decl.begin(), decl.end());
        w.insert(w.end(), body.begin(), body.end());
        return w;
    }
};

namespace re = rt_emit_spirv;

// ---- a lit fragment module: the lighting loop's shape (three accumulators, each adding (light record word x the sun's colour word) / pi per iteration,
// the cell's count capped by a word of the light block, as the game's loop does) and an output colour that `colour(m, acc_c, c)` makes after it
struct Prog {
    bool loop = true;
    bool lamps = true;     // (false: a loop that accumulates and reads no light, a filter)
    bool named = true;
    float init = 0.0f;     // (what the accumulators start from)
    std::function<uint32_t(Mod&, uint32_t, int)> colour;
};

uint32_t cube_sample(Mod& m, uint32_t offset, uint32_t x, uint32_t y, uint32_t z) {
    if (!m.t_v3) m.t_v3 = m.id(), m.d(OpTypeVector, {m.t_v3, m.t_f32, 3});
    if (!m.cube_img) {
        m.cube_img = m.id(), m.cube_simg = m.id();
        m.d(OpTypeImage, {m.cube_img, m.t_f32, 3, 0, 0, 0, 1, 0});
        m.d(OpTypeSampledImage, {m.cube_simg, m.cube_img});
        m.p_cube = m.ptr(0, m.cube_simg);
    }
    char nm[32];
    std::snprintf(nm, sizeof nm, "fs_tex2_%02x", offset);
    uint32_t& var = m.cubes[offset];
    if (!var) var = m.variable(m.p_cube, 0, nm);
    const uint32_t si = m.emit(OpLoad, m.cube_simg, {var});
    return m.emit(OpImageSampleImplicitLod, m.t_v4, {si, m.emit(OpCompositeConstruct, m.t_v3, {x, y, z})});
}

std::vector<uint32_t> make_program(const Prog& pr) {
    Mod m(true);
    m.named = pr.named;
    const uint32_t entry = m.id(), header = m.id(), body = m.id(), cont = m.id(), exit = m.id();
    m.b(OpFunction, {m.t_void, m.main, 0, m.t_fn});
    m.b(OpLabel, {entry});
    uint32_t acc[3], back[3];
    for (int c = 0; c < 3; c++) acc[c] = m.id(), back[c] = m.id();
    if (pr.loop) {
        if (pr.lamps) {
            m.cbuf(6), m.storage();
            const uint32_t count = m.emit(OpLoad, m.t_f32, {m.emit(OpAccessChain, m.p_sb_f32, {m.ssbo, m.u(0), m.u(7)})});
            m.emit(OpExtInst, m.t_f32, {m.glsl, 39, count, m.cword(6, 452)});   // (the cap: min(the cell's count, the light block's word))
        }
        m.b(OpBranch, {header});
        const uint32_t counter = m.id(), next_counter = m.id();
        m.b(OpLabel, {header});
        m.b(OpPhi, {m.t_u32, counter, m.u(0), entry, next_counter, cont});
        for (int c = 0; c < 3; c++) m.b(OpPhi, {m.t_f32, acc[c], m.f(pr.init), entry, back[c], cont});
        m.b(OpLoopMerge, {exit, cont, 0});
        m.b(OpBranch, {body});
        m.b(OpLabel, {body});
        for (uint32_t c = 0; c < 3; c++) {
            const uint32_t light = pr.lamps ? m.emit(OpLoad, m.t_f32, {m.emit(OpAccessChain, m.p_sb_f32, {m.ssbo, m.u(0), m.u(c)})}) : m.attr(7, c);
            const uint32_t sun = pr.lamps ? m.cword(6, 20 + c) : m.f(1.0f);
            m.emit(OpExtInst, m.t_f32, {m.glsl, 50, m.mul(light, sun), m.f(kInvPi), acc[c]}, back[c]);
        }
        m.b(OpBranch, {cont});
        m.b(OpLabel, {cont});
        m.emit(OpIAdd, m.t_u32, {counter, m.u(1)}, next_counter);
        const uint32_t again = m.emit(OpULessThan, m.t_bool, {next_counter, m.u(3)});
        m.b(OpBranchConditional, {again, header, exit});
        m.b(OpLabel, {exit});
    }
    for (int c = 0; c < 3; c++) m.store_out(0, static_cast<uint32_t>(c), pr.colour(m, pr.loop ? acc[c] : m.f(0.0f), c));
    m.store_out(0, 3, m.f(1.0f));
    m.b(OpReturn, {});
    m.b(OpFunctionEnd, {});
    return m.finish();
}

// ---- evaluating E on invented inputs
struct Env {
    std::function<float(uint32_t, uint32_t)> konst, vertex, varying;
    std::function<float(const rr::Sample&, uint32_t, const std::vector<float>&)> sample;
};

float eval(const rr::Roles& r, uint32_t i, const Env& e, int depth = 0) {
    if (i == rr::kNone || depth > 300) return 0.0f;
    const rr::Node& n = r.nodes[i];
    switch (n.kind) {
    case rr::Kind::kLit: return rr::detail::as_float(n.word);
    case rr::Kind::kConst: return e.konst(n.block, n.word);
    case rr::Kind::kConstAt: return e.konst(n.block, rr::detail::as_bits(eval(r, n.a, e, depth + 1)));
    case rr::Kind::kVertex: return e.vertex(n.loc, n.comp);
    case rr::Kind::kVarying: return e.varying(n.loc, n.comp);
    case rr::Kind::kFragCoord: return 0.75f + 0.1f * static_cast<float>(n.comp);
    case rr::Kind::kSample: {
        const rr::Sample& s = r.samples[n.word];
        std::vector<float> c;
        for (uint32_t k = 0; k < s.lanes; k++) c.push_back(eval(r, s.coord[k], e, depth + 1));
        return e.sample(s, n.comp, c);
    }
    case rr::Kind::kOp: return rr::detail::apply(n.op, n.bits, eval(r, n.a, e, depth + 1), n.b != rr::kNone ? eval(r, n.b, e, depth + 1) : 0.0f, n.c != rr::kNone ? eval(r, n.c, e, depth + 1) : 0.0f);
    default: return 0.0f;
    }
}

Env make_env() {
    Env e;
    e.konst = [](uint32_t b, uint32_t w) { return 0.25f + 0.01f * static_cast<float>(w) + 0.5f * static_cast<float>(b); };
    e.vertex = e.varying = [](uint32_t loc, uint32_t comp) { return 0.1f + 0.07f * static_cast<float>(loc) + 0.11f * static_cast<float>(comp); };
    e.sample = [](const rr::Sample& s, uint32_t comp, const std::vector<float>& c) {
        return 0.3f + 0.1f * static_cast<float>(comp) + 0.2f * c[0] + 0.05f * c[1] + 0.001f * static_cast<float>(s.offset);
    };
    return e;
}

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) failures++, std::printf("FAIL: %s\n", what);
}
bool near(float a, float b) { return std::fabs(a - b) <= 1e-5f * (1.0f + std::fabs(a) + std::fabs(b)); }

re::Verdict run(const std::vector<uint32_t>& frag, re::Emission& e) { return re::emit_find(frag.data(), frag.size(), nullptr, 0, e); }
bool has(const std::vector<re::Word>& v, uint16_t block, uint32_t word) { return std::find(v.begin(), v.end(), re::Word{block, word}) != v.end(); }

// the texture a mask is read from, at attribute 6's coordinate
uint32_t mask_of(Mod& m, uint32_t offset) { return m.chan(m.sample(offset, m.attr(6, 0), m.attr(6, 1)), 0); }

void test_mask_and_constant() {
    Prog p;
    p.colour = [](Mod& m, uint32_t acc, int c) {
        const uint32_t ambient = m.cword(6, 292 + static_cast<uint32_t>(c));                 // (the hemisphere: a light)
        const uint32_t glow = m.mul(m.mul(mask_of(m, 0x20), m.cword(5, 10 + static_cast<uint32_t>(c))), m.cword(5, 20));
        return m.add(m.add(acc, ambient), glow);
    };
    re::Emission e;
    check(run(make_program(p), e) == re::Verdict::kEmits, "mask and constant: emits");
    check(e.lit && e.light_block == "c6" && e.accumulators == 3 && e.zero_ids > 0, "mask and constant: lit, the light block c6 found by the cell's cap, three accumulators");
    const Env env = make_env();
    for (uint32_t c = 0; c < 3; c++) {
        const float tex = env.sample(e.roles.samples[0], 0, {env.varying(6, 0), env.varying(6, 1)});
        check(near(eval(e.roles, e.colour[c], env), tex * env.konst(5, 10 + c) * env.konst(5, 20)), "mask and constant: E is mask * tint * intensity (the light's terms are gone)");
    }
    check(e.leaves.words.size() == 4 && has({e.leaves.words.begin(), e.leaves.words.end()}, 5, 10) && has(e.leaves.words, 5, 20) && !has(e.leaves.words, 6, 292), "mask and constant: the draw's words c5[10..12] and c5[20], none of the light block's");
    check(e.leaves.tex.size() == 1 && e.leaves.tex[0].role == re::TexRole::kMask && e.leaves.tex[0].offset == 0x20, "mask and constant: one texture, a mask (the same channel in every colour channel)");
    check(e.dep == re::Dep::kSolid && e.gated && e.cls == re::Cls::kSolid, "mask and constant: solid, gated by a material word: an emission");
    check(e.kills.size() == 1 && has(e.kills, 5, 20), "mask and constant: the intensity c5[20] kills it (a tint word kills one channel only)");
    check(has(e.factors, 5, 20) && has(e.factors, 5, 10) && has(e.factors, 5, 12), "mask and constant: the words on the product spine");
    check(e.family == "solid:m1+gate", "mask and constant: the family's name");
    // folded with a draw's words
    const re::WordReader words = [](uint32_t b, uint32_t w, uint32_t* bits) { *bits = rr::detail::as_bits(0.5f * static_cast<float>(b) + 0.1f * static_cast<float>(w)); return true; };
    const re::Folded f = re::fold(e, words, 0.5f);
    check(near(f.v[1], 0.5f * (0.5f * 5 + 1.1f) * (0.5f * 5 + 2.0f)) && f.assumed_textures == 1 && !f.exact, "mask and constant: folded with the words, the mask taken as 0.5 and said so");
    const re::WordReader off = [](uint32_t b, uint32_t w, uint32_t* bits) { *bits = (b == 5 && w == 20) ? 0u : rr::detail::as_bits(1.0f); return true; };
    const re::Folded g = re::fold(e, off);
    check(g.v[0] == 0 && g.v[1] == 0 && g.v[2] == 0, "mask and constant: a draw with the intensity word at 0 does not emit");
}

void test_gate_by_select() {
    Prog p;
    p.colour = [](Mod& m, uint32_t acc, int c) {
        const uint32_t glow = m.mul(m.cword(5, 10 + static_cast<uint32_t>(c)), mask_of(m, 0x28));
        const uint32_t on = m.emit(OpFUnordNotEqual, m.t_bool, {m.f(0.0f), m.cword(5, 31)});
        return m.add(acc, m.emit(OpSelect, m.t_f32, {on, glow, m.f(0.0f)}));
    };
    re::Emission e;
    check(run(make_program(p), e) == re::Verdict::kEmits, "gated by a select: emits");
    check(has(e.kills, 5, 31) && !has(e.kills, 5, 10), "gated by a select: the word the select tests kills it, the tint does not");
    check(e.cls == re::Cls::kSolid, "gated by a select: an emission");
}

void test_point_light() {
    Prog p;   // (a glow that falls off with the distance from a point of the draw's: 1 / (1 + d^2), d from c5[56..58])
    p.colour = [](Mod& m, uint32_t acc, int c) {
        uint32_t d2 = m.f(0.0f);
        for (uint32_t k = 0; k < 3; k++) {
            const uint32_t d = m.sub(m.attr(7, k), m.cword(5, 56 + k));
            d2 = m.fma(d, d, d2);
        }
        const uint32_t falloff = m.emit(OpFDiv, m.t_f32, {m.f(1.0f), m.add(m.f(1.0f), d2)});
        return m.add(acc, m.mul(m.mul(falloff, m.cword(5, 20)), m.cword(5, 40 + static_cast<uint32_t>(c))));
    };
    re::Emission e;
    check(run(make_program(p), e) == re::Verdict::kEmits, "point light: emits");
    check(e.point.found && e.point.block == 5 && e.point.word == 56, "point light: c5[56..58] is a point (each subtracted from something per vertex)");
    check(e.dep == re::Dep::kView && e.cls == re::Cls::kPixel && has(e.kills, 5, 20), "point light: per-pixel factor, gated: a pixel emission");
    Prog q;   // (the same point carried through the rows of a matrix: the lanterns' way: each word multiplies three different things)
    q.colour = [](Mod& m, uint32_t acc, int c) {
        uint32_t row[3];
        for (uint32_t k = 0; k < 3; k++) row[k] = m.fma(m.attr(14 + k, 0), m.cword(5, 56), m.fma(m.attr(14 + k, 1), m.cword(5, 57), m.mul(m.attr(14 + k, 2), m.cword(5, 58))));
        const uint32_t d2 = m.fma(row[0], row[0], m.fma(row[1], row[1], m.mul(row[2], row[2])));
        return m.add(acc, m.mul(m.mul(d2, m.cword(5, 20)), m.cword(5, 40 + static_cast<uint32_t>(c))));
    };
    re::Emission e2;
    check(run(make_program(q), e2) == re::Verdict::kEmits && e2.point.found && e2.point.word == 56, "point light: a constant vector taken through a matrix's rows is a point too");
    Prog t;   // (a tint is not a point: three words, each multiplying one thing)
    t.colour = [](Mod& m, uint32_t acc, int c) { return m.add(acc, m.mul(mask_of(m, 0x20), m.cword(5, 56 + static_cast<uint32_t>(c)))); };
    re::Emission e3;
    check(run(make_program(t), e3) == re::Verdict::kEmits && !e3.point.found, "point light: a tint c5[56..58] read a channel each is not a point");
}

void test_fog_is_not_emission() {
    Prog p;   // (the colour mixed toward a fog colour by a factor of the depth, after the lighting: 0 lit, so the fog colour times the factor is what is left)
    p.colour = [](Mod& m, uint32_t acc, int c) {
        const uint32_t depth = m.frag_w();
        const uint32_t f = m.sub(m.f(1.0f), m.emit(OpExtInst, m.t_f32, {m.glsl, 29, m.mul(m.sub(m.f(0.0f), m.cword(3, 8)), depth)}));
        return m.fma(f, m.sub(m.cword(3, 20 + static_cast<uint32_t>(c)), acc), acc);   // (lerp(acc, fog colour, f))
    };
    re::Emission e;
    check(run(make_program(p), e) == re::Verdict::kEmits, "fog: the dark colour is the fog's");
    check(e.dep == re::Dep::kScreen && !e.gated && e.cls == re::Cls::kResidue, "fog: depends on the fragment position, no material word switches it off: residue, not an emission");
}

void test_not_emission() {
    re::Emission e;
    Prog none;   // (lit by its lamps, the sun, the hemisphere, the probe in the lamp list's block: nothing else)
    none.colour = [](Mod& m, uint32_t acc, int c) {
        const uint32_t probe = m.emit(OpLoad, m.t_f32, {m.emit(OpAccessChain, m.p_sb_f32, {m.ssbo, m.u(0), m.u(40 + static_cast<uint32_t>(c))})});
        const uint32_t lit = m.mul(m.cword(5, 32 + static_cast<uint32_t>(c)), m.add(acc, m.cword(6, 292 + static_cast<uint32_t>(c))));
        return m.fma(probe, m.cword(5, 33), lit);
    };
    check(run(make_program(none), e) == re::Verdict::kNone, "none: sun, lamps, hemisphere and probe only: no emission");
    check(e.colour[0] != rr::kNone && e.roles.nodes[e.colour[0]].kind == rr::Kind::kLit, "none: E is the literal 0");
    Prog rim;    // (a rim light scaled by the light's colour: 0 in the dark)
    rim.colour = [](Mod& m, uint32_t acc, int c) { return m.add(acc, m.mul(m.mul(m.attr(8, 0), m.cword(5, 93)), m.cword(6, 20 + static_cast<uint32_t>(c)))); };
    check(run(make_program(rim), e) == re::Verdict::kNone, "rim by the sun's colour: not emission");
    Prog env;    // (a reflection: the environment's cube map, three coordinates)
    env.colour = [](Mod& m, uint32_t acc, int c) { return m.add(acc, m.mul(m.chan(cube_sample(m, 0xb8, m.attr(6, 0), m.attr(6, 1), m.attr(6, 2)), static_cast<uint32_t>(c)), m.cword(5, 50))); };
    check(run(make_program(env), e) == re::Verdict::kNone, "reflection: a cube lookup is a light's source: not emission");
    Prog floor;  // (a constant of the program's own)
    floor.colour = [](Mod& m, uint32_t acc, int) { return m.add(acc, m.f(0.01f)); };
    check(run(make_program(floor), e) == re::Verdict::kLiteral, "floor: a literal is no emitter");
}

void test_accumulator_start() {
    Prog p;   // (an accumulator that starts at 1, a visibility say: with the lights' terms 0 it is still 1; one that starts at 0 is 0)
    p.init = 1.0f;
    p.colour = [](Mod& m, uint32_t acc, int c) { return m.mul(acc, m.cword(5, 10 + static_cast<uint32_t>(c))); };
    re::Emission e;
    check(run(make_program(p), e) == re::Verdict::kEmits && e.lit, "accumulator start: an accumulator that starts at 1 leaves its start in the dark");
    const Env env = make_env();
    check(near(eval(e.roles, e.colour[2], env), env.konst(5, 12)), "accumulator start: E = c5[12] (the accumulator is its start, 1)");
    check(e.cls == re::Cls::kResidue && e.kills.empty(), "accumulator start: no material word switches it off as a whole: residue");
    p.init = 0.0f;
    check(run(make_program(p), e) == re::Verdict::kNone, "accumulator start: the same program with accumulators starting at 0 has nothing left");
}

void test_unlit_and_filter() {
    re::Emission e;
    Prog unlit;
    unlit.loop = false;
    unlit.colour = [](Mod& m, uint32_t, int c) { return m.mul(m.chan(m.sample(0x20, m.attr(6, 0), m.attr(6, 1)), static_cast<uint32_t>(c)), m.cword(5, 32 + static_cast<uint32_t>(c))); };
    check(run(make_program(unlit), e) == re::Verdict::kUnlit && !e.lit, "unlit: no lighting loop, the whole output tree is kept");
    check(e.leaves.tex.size() == 1 && e.leaves.tex[0].role == re::TexRole::kColour && e.cls == re::Cls::kNone, "unlit: a colour texture (channel c in colour channel c), no emission class");
    Prog filter;
    filter.lamps = false;
    filter.colour = [](Mod&, uint32_t acc, int) { return acc; };
    check(run(make_program(filter), e) == re::Verdict::kRefused && e.why == rr::Reason::kPhi && e.accumulators == 3 && !e.lit,
          "filter: a loop that accumulates and reads no light is not lit (its sums are no light's: the loop is refused, not zeroed)");
}

void test_table_read() {
    Prog p;   // (the lanterns' colour table: c5[4 j + 32 + c], j = c5[78] as an integer)
    p.colour = [](Mod& m, uint32_t acc, int c) {
        const uint32_t j = m.emit(OpConvertFToU, m.t_u32, {m.cword(5, 78)});
        const uint32_t index = m.emit(OpIAdd, m.t_u32, {m.emit(OpIMul, m.t_u32, {j, m.u(4)}), m.u(32 + static_cast<uint32_t>(c))});
        const uint32_t tint = m.emit(OpLoad, m.t_f32, {m.emit(OpAccessChain, m.p_cb_f32, {m.cbuf(5), m.u(0), index})});
        return m.add(acc, m.mul(tint, m.cword(5, 106)));
    };
    re::Emission e;
    check(run(make_program(p), e) == re::Verdict::kEmits && e.leaves.tables.size() == 1 && e.leaves.tables[0] == 5, "table: emits, a table read in c5");
    const re::WordReader words = [](uint32_t b, uint32_t w, uint32_t* bits) {
        float v = 0;
        if (b == 5 && w == 78) v = 2.0f;
        else if (b == 5 && w == 106) v = 3.0f;
        else if (b == 5 && w >= 32) v = static_cast<float>(w);
        *bits = rr::detail::as_bits(v);
        return true;
    };
    const re::Folded f = re::fold(e, words);
    check(f.v[0] == 3.0f * 40.0f && f.v[1] == 3.0f * 41.0f && f.v[2] == 3.0f * 42.0f && f.exact, "table: folded with the draw's words, colour j = 2 is read from the table (c5[40..42]) times the intensity, exactly");
    check(has(e.kills, 5, 106) && e.family == "solid:tbl+gate", "table: the intensity kills it; the family says a table");
}

void test_refusals() {
    re::Emission e;
    Prog bad;   // (an instruction the lifting does not know, in the dark colour)
    bad.colour = [](Mod& m, uint32_t acc, int) { return m.add(acc, m.emit(OpFRem, m.t_f32, {m.cword(5, 10), m.cword(5, 11)})); };
    const re::Verdict v = run(make_program(bad), e);
    check(v == re::Verdict::kRefused && e.why == rr::Reason::kOp, "refused: an instruction the lifting does not know, with its reason");
    Prog plain;
    plain.colour = [](Mod&, uint32_t acc, int) { return acc; };
    plain.named = false;
    check(run(make_program(plain), e) == re::Verdict::kRefused && e.why == rr::Reason::kNoNames, "refused: a module without names");
    const std::vector<uint32_t> vert = [] {
        Mod m(false);
        const uint32_t entry = m.id();
        m.b(OpFunction, {m.t_void, m.main, 0, m.t_fn});
        m.b(OpLabel, {entry});
        m.b(OpReturn, {});
        m.b(OpFunctionEnd, {});
        return m.finish();
    }();
    check(run(vert, e) == re::Verdict::kRefused && e.why == rr::Reason::kNotFragment, "refused: not a fragment module");
}

// a light's own terms that survive in no tree: the light's words are not E's
void test_dark_is_exact() {
    Prog p;   // (c = acc * albedo + ambient + glow; with the sources 0 only the glow is left, and the lights' words are in no leaf)
    p.colour = [](Mod& m, uint32_t acc, int c) {
        const uint32_t albedo = mask_of(m, 0x20);
        const uint32_t lit = m.fma(albedo, m.add(acc, m.cword(6, 292 + static_cast<uint32_t>(c))), m.mul(m.cword(6, 272), albedo));
        return m.add(lit, m.mul(m.cword(5, 106), m.cword(5, 11)));
    };
    re::Emission e;
    check(run(make_program(p), e) == re::Verdict::kEmits, "dark: emits");
    bool light_words = false;
    for (const re::Word& w : e.leaves.words) light_words = light_words || w.block == 6;
    check(!light_words && e.leaves.tex.empty(), "dark: no word of the light block and no texture is left in E (the albedo's lit terms are all 0 with the lights)");
    const Env env = make_env();
    check(near(eval(e.roles, e.colour[1], env), env.konst(5, 106) * env.konst(5, 11)), "dark: E = c5[106] * c5[11]");
}

}   // namespace

int main() {
    test_mask_and_constant();
    test_gate_by_select();
    test_point_light();
    test_fog_is_not_emission();
    test_not_emission();
    test_accumulator_start();
    test_unlit_and_filter();
    test_table_read();
    test_refusals();
    test_dark_is_exact();
    if (failures) return std::printf("%d checks failed\n", failures), 1;
    std::puts("rt_emit_spirv_test: all checks passed");
    return 0;
}
