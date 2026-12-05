// SPDX-License-Identifier: GPL-3.0-or-later
// The reading of a finished SPIR-V module into the nodes of rt_roles_types.h: the module (types, constants, names), the entry function's
// blocks and dominators, the pool of nodes with the folds that change no value, and the lifter that makes the nodes of a value, a stage
// at a time. Nothing of Vulkan here. Part of rt_roles_spirv.h, which has the account of the whole.
#pragma once

#include "rt_roles_types.h"

namespace rt_roles_spirv {
namespace detail {
namespace rd = rt_refl_spirv::detail;
enum : uint32_t {
    OpBitcast = 124, OpSNegate = 126, OpFNegate = 127, OpIAdd = 128, OpFAdd = 129, OpISub = 130, OpFSub = 131, OpIMul = 132, OpFMul = 133,
    OpFDiv = 136, OpIsNan = 156, OpLogicalOr = 166, OpLogicalAnd = 167, OpLogicalNot = 168, OpSelect = 169, OpShiftRightLogical = 194,
    OpShiftLeftLogical = 196, OpBitwiseOr = 197, OpBitwiseXor = 198, OpBitwiseAnd = 199, OpBitFieldUExtract = 203, OpNot = 200,
    OpSwitch = 251, OpDemote = 5380, OpExtInst_ = 12,
};
constexpr uint32_t kUniform = 2, kInput = 1, kOutput = 3, kUniformConstant = 0, kStorage = 12;
constexpr uint32_t kLocation = 30;

inline float as_float(uint32_t bits) {
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}
inline uint32_t as_bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

struct TypeInfo {
    uint32_t op = 0, x = 0, y = 0;   // (int/float: width, signedness; vector: element, count; pointer: storage class, pointee)
};

/// The module, read: instruction table, definitions, types, constants, names and the decorations the analysis uses
struct Mod {
    const uint32_t* w = nullptr;
    size_t n = 0;
    uint32_t bound = 0, glsl = 0, entry = 0;
    std::vector<uint32_t> at;
    std::vector<int32_t> def;
    std::unordered_map<uint32_t, TypeInfo> type;
    std::unordered_map<uint32_t, uint32_t> value;                   // (32-bit scalar constants: bits)
    std::unordered_map<uint32_t, std::vector<uint32_t>> parts;      // (composite constants)
    std::unordered_map<uint32_t, std::string> name;
    std::unordered_map<uint32_t, uint32_t> location, builtin;
    bool named = false;
    uint32_t model = kNone;      // (the entry point's execution model: 0 vertex, 4 fragment)

    uint32_t op(uint32_t i) const { return w[at[i]] & 0xffff; }
    uint32_t len(uint32_t i) const { return w[at[i]] >> 16; }
    const uint32_t* a(uint32_t i) const { return w + at[i]; }
    int32_t def_of(uint32_t id) const { return id < def.size() ? def[id] : -1; }
    const uint32_t* is(uint32_t id, uint32_t code) const {
        const int32_t d = def_of(id);
        return d >= 0 && op(static_cast<uint32_t>(d)) == code ? a(static_cast<uint32_t>(d)) : nullptr;
    }
    /// the number of lanes of a type (1: a scalar), 0 when it is not a numeric scalar or vector
    uint32_t lanes(uint32_t t) const {
        const auto k = type.find(t);
        if (k == type.end()) return 0;
        if (k->second.op == rd::OpTypeVector) return k->second.y;
        return k->second.op == rd::OpTypeFloat || k->second.op == rd::OpTypeInt || k->second.op == rd::OpTypeBool ? 1 : 0;
    }
    uint32_t scalar_of(uint32_t t) const {
        const auto k = type.find(t);
        return k != type.end() && k->second.op == rd::OpTypeVector ? k->second.x : t;
    }
    bool is32(uint32_t t) const {
        const auto k = type.find(scalar_of(t));
        return k != type.end() && ((k->second.op == rd::OpTypeFloat || k->second.op == rd::OpTypeInt) && k->second.x == 32);
    }
    bool is_bool(uint32_t t) const {
        const auto k = type.find(scalar_of(t));
        return k != type.end() && k->second.op == rd::OpTypeBool;
    }
    std::string name_of(uint32_t id) const {
        const auto k = name.find(id);
        return k == name.end() ? std::string() : k->second;
    }
    uint32_t loc_of(uint32_t id) const {
        const auto k = location.find(id);
        return k == location.end() ? kNone : k->second;
    }
};

inline std::string literal_string(const uint32_t* a, uint32_t first, uint32_t count) {
    std::string s;
    for (uint32_t i = first; i < count; i++)
        for (int k = 0; k < 4; k++) {
            const char ch = static_cast<char>((a[i] >> (8 * k)) & 0xff);
            if (!ch) return s;
            s.push_back(ch);
        }
    return s;
}

inline Reason read_module(const uint32_t* w, size_t n, Mod& m) {
    if (n < 6 || w[0] != rd::kMagic) return Reason::kNotSpirv;
    m.w = w, m.n = n, m.bound = w[3];
    if (m.bound > (1u << 26)) return Reason::kBroken;
    m.def.assign(m.bound, -1);
    for (size_t at = 5; at < n;) {
        const uint32_t count = w[at] >> 16, code = w[at] & 0xffff;
        if (!count || at + count > n) return Reason::kBroken;
        const uint32_t index = static_cast<uint32_t>(m.at.size());
        m.at.push_back(static_cast<uint32_t>(at));
        const uint32_t* a = w + at;
        const rd::Shape s = rd::shape_of(code);
        if (s.result > 0 && count > static_cast<uint32_t>(s.result) && a[s.result] < m.bound) m.def[a[s.result]] = static_cast<int32_t>(index);
        else if (!s.known() && count >= 4 && a[1] < m.bound && a[2] < m.bound && m.type.count(a[1])) m.def[a[2]] = static_cast<int32_t>(index);   // (type, result)
        switch (code) {
        case rd::OpTypeInt: case rd::OpTypeFloat: if (count >= 3) m.type[a[1]] = {code, a[2], count > 3 ? a[3] : 0}; break;
        case rd::OpTypeBool: m.type[a[1]] = {code, 0, 0}; break;
        case rd::OpTypeVector: if (count == 4) m.type[a[1]] = {code, a[2], a[3]}; break;
        case rd::OpTypePointer: if (count == 4) m.type[a[1]] = {code, a[2], a[3]}; break;
        case rd::OpTypeImage: case rd::OpTypeSampledImage: case rd::OpTypeStruct: case rd::OpTypeArray: case rd::OpTypeRuntimeArray:
            m.type[a[1]] = {code, 0, 0};
            break;
        case rd::OpConstant: if (count == 4) m.value[a[2]] = a[3]; break;
        case rd::OpConstantTrue: m.value[a[2]] = as_bits(1.0f); break;
        case rd::OpConstantFalse: case rd::OpConstantNull: m.value[a[2]] = 0; break;
        case rd::OpConstantComposite: m.parts[a[2]].assign(a + 3, a + count); break;
        case rd::OpExtInstImport: m.glsl = a[1]; break;
        case rd::OpEntryPoint: if (count > 2) m.entry = a[2], m.model = a[1]; break;
        case rd::OpName: m.name[a[1]] = literal_string(a, 2, count), m.named = true; break;
        case rd::OpDecorate:
            if (count == 4 && a[2] == kLocation) m.location[a[1]] = a[3];
            else if (count == 4 && a[2] == rd::kBuiltIn) m.builtin[a[1]] = a[3];
            break;
        default: break;
        }
        at += count;
    }
    return Reason::kFound;
}

/// The entry function's blocks in the module's order (a block comes after the blocks that dominate it), their edges, dominators, the
/// instruction -> block map and, for a selection's merge, its header
struct Cfg {
    struct Block {
        uint32_t label = 0, first = 0, term = 0, merge_op = 0, merge = 0, cont = 0;
        std::vector<uint32_t> succ;
    };
    const Mod& m;
    std::vector<Block> b;
    std::vector<std::vector<uint32_t>> pred;
    std::vector<int32_t> idom;
    std::unordered_map<uint32_t, uint32_t> by_label, header_of;   // (label -> block; a selection's merge label -> its header's block)
    std::vector<uint32_t> block_of;                               // (instruction -> block, ~0 outside the function)
    uint32_t first = 0, end = 0;

    explicit Cfg(const Mod& mod) : m(mod) {}
    bool read() {
        const uint32_t count = static_cast<uint32_t>(m.at.size());
        bool found = false;
        for (uint32_t i = 0; i < count && !found; i++)
            if (m.op(i) == rd::OpFunction && m.a(i)[2] == m.entry) first = i, found = true;
        if (!found) return false;
        end = first;
        while (end < count && m.op(end) != rd::OpFunctionEnd) end++;
        if (end >= count) return false;
        block_of.assign(count, kNone);
        if (!blocks()) return false;
        return edges() && dominators();
    }
    bool blocks() {
        for (uint32_t i = first; i < end; i++) {
            const uint32_t code = m.op(i);
            const uint32_t* a = m.a(i);
            if (code == rd::OpLabel) {
                Block nb;
                nb.label = a[1], nb.first = i;
                by_label[nb.label] = static_cast<uint32_t>(b.size());
                b.push_back(std::move(nb));
            }
            if (b.empty()) continue;
            block_of[i] = static_cast<uint32_t>(b.size() - 1);
            Block& cur = b.back();
            switch (code) {
            case rd::OpSelectionMerge: cur.merge_op = code, cur.merge = a[1]; break;
            case rd::OpLoopMerge: cur.merge_op = code, cur.merge = a[1], cur.cont = a[2]; break;
            case rd::OpBranch: cur.term = i, cur.succ = {a[1]}; break;
            case rd::OpBranchConditional: cur.term = i, cur.succ = {a[2], a[3]}; break;
            case detail::OpSwitch:
                cur.term = i, cur.succ = {a[2]};
                for (uint32_t k = 4; k < m.len(i); k += 2) cur.succ.push_back(a[k]);
                break;
            case rd::OpReturn: case rd::OpReturnValue: case rd::OpKill: case rd::OpUnreachable: cur.term = i; break;
            default: break;
            }
        }
        return !b.empty();
    }
    bool edges() {
        pred.assign(b.size(), {});
        for (uint32_t k = 0; k < b.size(); k++) {
            if (!b[k].term) return false;
            if (b[k].merge_op == rd::OpSelectionMerge) header_of[b[k].merge] = k;
            for (const uint32_t s : b[k].succ) {
                const auto t = by_label.find(s);
                if (t == by_label.end()) return false;
                pred[t->second].push_back(k);
            }
        }
        return true;
    }
    bool dominators() {
        idom.assign(b.size(), -1);
        idom[0] = 0;
        const size_t cap = b.size() * 64 + 1024;
        size_t steps = 0;
        for (bool changed = true; changed;) {
            changed = false;
            for (uint32_t k = 1; k < b.size(); k++) {
                int32_t pick = -1;
                for (const uint32_t p : pred[k]) {
                    if (idom[p] < 0) continue;
                    if (pick < 0) { pick = static_cast<int32_t>(p); continue; }
                    int32_t x = static_cast<int32_t>(p), y = pick;
                    while (x != y) {
                        while (x > y) x = idom[static_cast<size_t>(x)];
                        while (y > x) y = idom[static_cast<size_t>(y)];
                        if (++steps > cap) return false;
                    }
                    pick = x;
                }
                if (pick != idom[k]) idom[k] = pick, changed = true;
            }
            if (++steps > cap) return false;
        }
        return true;
    }
    bool dominates(uint32_t x, uint32_t y) const {
        for (int32_t at = static_cast<int32_t>(y);;) {
            if (static_cast<uint32_t>(at) == x) return true;
            if (at == 0 || idom[static_cast<size_t>(at)] < 0) return false;
            at = idom[static_cast<size_t>(at)];
        }
    }
    uint32_t block_of_label(uint32_t label) const {
        const auto k = by_label.find(label);
        return k == by_label.end() ? kNone : k->second;
    }
};

// ---------------------------------------------------------------- the nodes: building, folding, evaluating

inline bool is_cmp(Op o) { return o >= Op::kLt && o <= Op::kNe; }
inline bool is_int_op(Op o) { return (o >= Op::kIAdd && o <= Op::kBfx) || (o >= Op::kSMin && o <= Op::kUMax) || o == Op::kF2U || o == Op::kF2S; }

/// The value of an interior node's operation on values (a float's arithmetic; `bits` 1 and 2 are for comparisons of words)
inline float apply(Op op, uint8_t bits, float a, float b, float c) {
    const auto cmp = [&](auto lt, auto eq) -> float {
        if (bits == 0 || bits == 3) return op == Op::kLt ? a < b : op == Op::kLe ? a <= b : op == Op::kGt ? a > b : op == Op::kGe ? a >= b : op == Op::kEq ? a == b : a != b;
        return op == Op::kEq ? eq : op == Op::kNe ? !eq : op == Op::kLt ? lt : op == Op::kLe ? (lt || eq) : op == Op::kGt ? (!lt && !eq) : !lt;
    };
    switch (op) {
    case Op::kAdd: return a + b;
    case Op::kSub: return a - b;
    case Op::kMul: return a * b;
    case Op::kDiv: return a / b;
    case Op::kRcp: return 1.0f / a;
    case Op::kFma: return std::fma(a, b, c);
    case Op::kMin: return a != a ? b : b != b ? a : (b < a ? b : a);
    case Op::kMax: return a != a ? b : b != b ? a : (b > a ? b : a);
    case Op::kNeg: return -a;
    case Op::kAbs: return std::fabs(a);
    case Op::kSqrt: return std::sqrt(a);
    case Op::kRsqrt: return 1.0f / std::sqrt(a);
    case Op::kExp2: return std::exp2(a);
    case Op::kLog2: return std::log2(a);
    case Op::kPow: return std::pow(a, b);
    case Op::kFloor: return std::floor(a);
    case Op::kFract: return a - std::floor(a);
    case Op::kSelect: return a != 0.0f ? b : c;
    case Op::kAnd: return a != 0.0f && b != 0.0f;
    case Op::kOr: return a != 0.0f || b != 0.0f;
    case Op::kNot: return a == 0.0f;
    case Op::kIsNan: return a != a;
    case Op::kS2F: return static_cast<float>(static_cast<int32_t>(as_bits(a)));
    case Op::kU2F: return static_cast<float>(as_bits(a));
    case Op::kF2U: return as_float(a != a || a <= 0.0f ? 0u : a >= 4294967296.0f ? 0xffffffffu : static_cast<uint32_t>(a));
    case Op::kF2S: return as_float(a != a ? 0u : a >= 2147483648.0f ? 0x7fffffffu : a <= -2147483648.0f ? 0x80000000u : static_cast<uint32_t>(static_cast<int32_t>(a)));
    case Op::kRoundEven: return std::nearbyint(a);
    case Op::kTrunc: return std::trunc(a);
    case Op::kCeil: return std::ceil(a);
    case Op::kSin: return std::sin(a);
    case Op::kCos: return std::cos(a);
    case Op::kIAdd: return as_float(as_bits(a) + as_bits(b));
    case Op::kISub: return as_float(as_bits(a) - as_bits(b));
    case Op::kIMul: return as_float(as_bits(a) * as_bits(b));
    case Op::kShl: return as_float(as_bits(b) >= 32 ? 0u : as_bits(a) << as_bits(b));
    case Op::kShr: return as_float(as_bits(b) >= 32 ? 0u : as_bits(a) >> as_bits(b));
    case Op::kBand: return as_float(as_bits(a) & as_bits(b));
    case Op::kBor: return as_float(as_bits(a) | as_bits(b));
    case Op::kBxor: return as_float(as_bits(a) ^ as_bits(b));
    case Op::kBnot: return as_float(~as_bits(a));
    case Op::kBfx: {
        const uint32_t off = as_bits(b), cnt = as_bits(c);
        return as_float(off >= 32 || cnt > 32 - off ? 0u : cnt == 32 ? as_bits(a) : (as_bits(a) >> off) & ((1u << cnt) - 1u));
    }
    case Op::kSMin: return as_float(static_cast<uint32_t>(std::min(static_cast<int32_t>(as_bits(a)), static_cast<int32_t>(as_bits(b)))));
    case Op::kSMax: return as_float(static_cast<uint32_t>(std::max(static_cast<int32_t>(as_bits(a)), static_cast<int32_t>(as_bits(b)))));
    case Op::kUMin: return as_float(std::min(as_bits(a), as_bits(b)));
    case Op::kUMax: return as_float(std::max(as_bits(a), as_bits(b)));
    case Op::kDdx: case Op::kDdy: case Op::kFwidth: return 0.0f;
    case Op::kUMsb: {
        const uint32_t x = as_bits(a);
        int k = -1;
        for (int i = 0; i < 32; i++)
            if (x >> i) k = i;
        return as_float(static_cast<uint32_t>(k));
    }
    case Op::kLt: case Op::kLe: case Op::kGt: case Op::kGe: case Op::kEq: case Op::kNe: {
        if (bits == 0) return cmp(false, false);
        if (bits == 3) return a != a || b != b ? 1.0f : cmp(false, false);        // (unordered: true when either is NaN, else the float compare: cmp takes bits 3 as 0)
        if (bits == 4) return a == a && b == b && a != b;                         // (ordered not-equal: false when either is NaN)
        const uint32_t x = as_bits(a), y = as_bits(b);
        const bool lt = bits == 1 ? x < y : static_cast<int32_t>(x) < static_cast<int32_t>(y);
        return cmp(lt, x == y);
    }
    default: return 0.0f;
    }
}

/// The pool of nodes of both stages; equal nodes are one node (a varying's vertex expression is not part of its identity)
struct Pool {
    std::vector<Node>& n;
    std::unordered_map<std::string, uint32_t> index;
    explicit Pool(std::vector<Node>& nodes) : n(nodes) {}

    uint32_t put(const Node& x) {
        char key[40];
        const uint32_t k[8] = {static_cast<uint32_t>(x.kind) | static_cast<uint32_t>(x.op) << 8 | static_cast<uint32_t>(x.comp) << 16 | static_cast<uint32_t>(x.bits) << 24,
                               static_cast<uint32_t>(x.block) | static_cast<uint32_t>(x.loc) << 16, x.word, x.kind == Kind::kVarying ? kNone : x.a, x.b, x.c, 0, 0};
        std::memcpy(key, k, 32);
        const std::string s(key, 32);
        const auto f = index.find(s);
        if (f != index.end()) return f->second;
        n.push_back(x);
        return index[s] = static_cast<uint32_t>(n.size() - 1);
    }
    uint32_t lit(uint32_t bits) {
        Node x;
        x.kind = Kind::kLit, x.word = bits;
        return put(x);
    }
    bool is_lit(uint32_t i, float* v = nullptr) const {
        if (i == kNone || n[i].kind != Kind::kLit) return false;
        if (v) *v = as_float(n[i].word);
        return true;
    }
    bool lit_is(uint32_t i, float v) const {
        float f = 0;
        return is_lit(i, &f) && f == v;
    }
    uint32_t op(Op o, uint32_t a, uint32_t b = kNone, uint32_t c = kNone, uint8_t bits = 0) {
        if (a == kNone || (b == kNone && arity(o) > 1) || (c == kNone && arity(o) > 2)) return kNone;
        const uint32_t r = peephole(o, a, b, c, bits);
        if (r != kNone) return r;
        Node x;
        x.kind = Kind::kOp, x.op = o, x.a = a, x.b = b, x.c = c, x.bits = bits;
        return put(x);
    }
    static int arity(Op o) {
        switch (o) {
        case Op::kFma: case Op::kSelect: case Op::kBfx: return 3;
        case Op::kNeg: case Op::kAbs: case Op::kSqrt: case Op::kRsqrt: case Op::kExp2: case Op::kLog2: case Op::kFloor: case Op::kFract:
        case Op::kRcp: case Op::kNot: case Op::kIsNan: case Op::kS2F: case Op::kU2F: case Op::kF2U: case Op::kF2S: case Op::kRoundEven:
        case Op::kTrunc: case Op::kCeil: case Op::kSin: case Op::kCos: case Op::kBnot: case Op::kDdx: case Op::kDdy: case Op::kFwidth: case Op::kUMsb:
            return 1;
        default: return 2;
        }
    }
    /// folds and cancellations that change no value: a literal operation, x * 1, x + 0 (not folded: -0), --x, a perspective restore
    uint32_t peephole(Op o, uint32_t a, uint32_t b, uint32_t c, uint8_t bits) {
        const int ar = arity(o);
        bool all = true;
        for (const uint32_t k : {a, ar > 1 ? b : a, ar > 2 ? c : a})
            if (!is_lit(k)) all = false;
        if (all && o != Op::kNone) return lit(as_bits(apply(o, bits, as_float(n[a].word), ar > 1 ? as_float(n[b].word) : 0.0f, ar > 2 ? as_float(n[c].word) : 0.0f)));
        if (is_cmp(o) && bits && n[a].kind == Kind::kOp && n[a].op == Op::kSelect && is_lit(n[a].b) && is_lit(n[a].c) && is_lit(b))
            return op(Op::kSelect, n[a].a, op(o, n[a].b, b, kNone, bits), op(o, n[a].c, b, kNone, bits));
        if (is_int_op(o) && n[a].kind == Kind::kOp && n[a].op == Op::kSelect && is_lit(n[a].b) && is_lit(n[a].c) && (ar < 2 || is_lit(b)) && (ar < 3 || is_lit(c)))
            return op(Op::kSelect, n[a].a, op(o, n[a].b, b, c), op(o, n[a].c, b, c));
        if ((o == Op::kIAdd || o == Op::kShl || o == Op::kShr) && is_lit(b) && n[b].word == 0) return a;
        if (o == Op::kIAdd && is_lit(a) && n[a].word == 0) return b;
        if (o == Op::kIMul && is_lit(b) && n[b].word == 1) return a;
        if (o == Op::kSelect && is_lit(a)) return as_float(n[a].word) != 0.0f ? b : c;
        if (o == Op::kSelect && b == c) return b;
        if (o == Op::kSelect) {
            const uint32_t rb = known(a, b, true), rc = known(a, c, false);
            if (rb != b || rc != c) return op(Op::kSelect, a, rb, rc);
        }
        if (o == Op::kNot && n[a].kind == Kind::kOp && n[a].op == Op::kNot) return n[a].a;
        if (o == Op::kNeg && n[a].kind == Kind::kOp && n[a].op == Op::kNeg) return n[a].a;
        if (o == Op::kMul) {
            if (lit_is(a, 1.0f)) return b;
            if (lit_is(b, 1.0f)) return a;
            const uint32_t r = restore(a, b);
            return r != kNone ? r : restore(b, a);
        }
        if (o == Op::kDiv && lit_is(a, 1.0f)) return op(Op::kRcp, b);
        if (o == Op::kDiv && lit_is(b, 1.0f)) return a;
        return kNone;
    }
    /// an arm of a select on `cond` that is itself a select on `cond` or its negation (the translator's `c ? x : (!c ? y : z)`): the
    /// condition is known there, so the inner select is the arm it picks
    uint32_t known(uint32_t cond, uint32_t arm, bool when_true) const {
        for (int guard = 0; guard < 16 && n[arm].kind == Kind::kOp && n[arm].op == Op::kSelect; guard++) {
            const uint32_t c2 = n[arm].a;
            const bool same = c2 == cond, negated = (n[c2].kind == Kind::kOp && n[c2].op == Op::kNot && n[c2].a == cond) ||
                                                  (n[cond].kind == Kind::kOp && n[cond].op == Op::kNot && n[cond].a == c2);
            if (!same && !negated) break;
            arm = (same == when_true) ? n[arm].b : n[arm].c;
        }
        return arm;
    }
    /// (1 / w) * (x * w) = x: the translator's perspective restore, when w is the fragment position's w
    uint32_t restore(uint32_t r, uint32_t p) const {
        if (n[r].kind != Kind::kOp || n[r].op != Op::kRcp) return kNone;
        const Node& w = n[n[r].a];
        if (w.kind != Kind::kFragCoord || w.comp != 3 || n[p].kind != Kind::kOp || n[p].op != Op::kMul) return kNone;
        if (n[p].b == n[r].a) return n[p].a;
        return n[p].a == n[r].a ? n[p].b : kNone;
    }
};

// ---------------------------------------------------------------- the lifting

struct Ctx {
    Roles& r;
    Pool pool;
    explicit Ctx(Roles& roles) : r(roles), pool(roles.nodes) {}
};

inline bool parse_name(const std::string& s, const char* prefix, uint32_t* x, uint32_t* y) {
    const size_t n = std::strlen(prefix);
    if (s.compare(0, n, prefix) != 0) return false;
    char* end = nullptr;
    const unsigned long first = std::strtoul(s.c_str() + n, &end, 10);
    if (end == s.c_str() + n) return false;
    *x = static_cast<uint32_t>(first);
    if (!y) return *end == 0;
    if (*end != '_') return false;
    char* end2 = nullptr;
    const unsigned long second = std::strtoul(end + 1, &end2, 16);
    if (end2 == end + 1 || *end2) return false;
    *y = static_cast<uint32_t>(second);
    return true;
}

/// One stage's lifter: lift(id, lane) is the node of that module's value (lane: the component of a vector)
struct Lifter {
    const Mod& m;
    const Cfg& cfg;
    Ctx& ctx;
    Fail& fail;
    const bool fragment;
    Lifter* vertex = nullptr;                        // (the fragment lifter's vertex stage: what a varying is made from)
    std::unordered_map<uint64_t, uint32_t> memo;
    std::unordered_map<uint32_t, std::vector<uint32_t>> stores;   // (vertex: output location*4 + comp -> the stores' instructions)
    uint32_t depth = 0;
    std::vector<uint32_t> stack;
    struct Assume { uint32_t cond; bool truth; uint32_t block; };
    std::vector<Assume> assumed;                     // (the conditions of the diamonds being lifted, and the block each arm starts at)

    Lifter(const Mod& mod, const Cfg& c, Ctx& x, bool frag, Fail& f) : m(mod), cfg(c), ctx(x), fail(f), fragment(frag) {}

    uint32_t refuse(Reason r, uint32_t detail, uint32_t id) {
        if (!fail.failed()) fail.reason = r, fail.detail = detail, fail.id = id, fail.path.assign(stack.end() - std::min<size_t>(stack.size(), 40), stack.end());
        return kNone;
    }
    Pool& P() { return ctx.pool; }

    /// an arm of a select: when it cannot be lifted it stands as an unknown node, for the select's peepholes to drop if the select above
    /// decides against it (the translator computes both of `c ? x : (!c ? y : z)`); roles_find refuses it when it is still there
    uint32_t arm(uint32_t id, uint32_t lane) {
        if (fail.failed()) return kNone;
        const uint32_t x = lift(id, lane);
        if (x != kNone || !fail.failed()) return x;
        ctx.r.unknowns.push_back(fail);
        fail = Fail();
        Node u;
        u.kind = Kind::kUnknown, u.word = static_cast<uint32_t>(ctx.r.unknowns.size() - 1);
        return P().put(u);
    }

    uint32_t lift(uint32_t id, uint32_t lane) {
        const uint64_t key = static_cast<uint64_t>(id) << 3 | lane;
        const auto k = memo.find(key);
        if (k != memo.end()) return k->second;
        if (fail.failed()) return kNone;
        if (depth + 1 > kMaxDepth) return refuse(Reason::kDepth, 0, id);
        depth++;
        stack.push_back(id);
        const uint32_t r = lift_def(id, lane);
        stack.pop_back();
        depth--;
        if (r != kNone && ctx.r.nodes.size() > kMaxNodes) return refuse(Reason::kSize, 0, id);
        if (r != kNone) memo[key] = r;
        return r;
    }

    uint32_t lift_def(uint32_t id, uint32_t lane) {
        const int32_t d = m.def_of(id);
        if (d < 0) return refuse(Reason::kBroken, 0, id);
        const uint32_t di = static_cast<uint32_t>(d), code = m.op(di);
        const uint32_t* a = m.a(di);
        if (lane >= 4) return refuse(Reason::kType, code, id);
        switch (code) {
        case rd::OpConstant: case rd::OpConstantTrue: case rd::OpConstantFalse: case rd::OpConstantNull: return constant(a, code, lane);
        case rd::OpConstantComposite: return 3 + lane < m.len(di) ? lift(a[3 + lane], 0) : refuse(Reason::kType, code, id);
        case rd::OpLoad: return load(a[3], lane, id);
        case rd::OpCompositeExtract: return m.len(di) == 5 ? lift(a[3], a[4]) : refuse(Reason::kType, code, id);
        case rd::OpCompositeConstruct: return construct(di, lane);
        case rd::OpVectorShuffle: return shuffle(di, lane);
        case rd::OpCompositeInsert: return m.len(di) == 6 ? (a[5] == lane ? lift(a[3], 0) : lift(a[4], lane)) : refuse(Reason::kType, code, id);
        case rd::OpCopyObject: case OpBitcast: return same_width(di) ? lift(a[3], lane) : refuse(Reason::kType, code, id);
        case rd::OpPhi: return phi(di, lane);
        case rd::OpImageSampleImplicitLod: case rd::OpImageSampleExplicitLod: case 96: return sample(di, lane);
        case 149: return add_carry(di, lane);
        case rd::OpImageQuerySizeLod: return texture_size(di, lane);
        case 105: return texture_lod(di, lane);
        case 334: case 335: case 337: case 338: case 341: case 345: case 346: case 349: case 350: return wave_vote(di);
        case 333: return wave_ballot(di, 7);
        case 339: return wave_ballot(di, lane);
        case rd::OpExtInst: return ext(di, lane);
        case OpSelect: return select(di, lane);
        default: return arith(di, lane);
        }
    }

    bool same_width(uint32_t di) const { return (m.is32(m.a(di)[1]) || m.is_bool(m.a(di)[1])) && m.is32(type_of(m.a(di)[3])); }

    uint32_t constant(const uint32_t* a, uint32_t code, uint32_t lane) {
        if (lane) return refuse(Reason::kType, code, a[2]);
        if (code == rd::OpConstant && !(m.is32(a[1]) || m.is_bool(a[1]))) return refuse(Reason::kType, code, a[2]);
        const auto v = m.value.find(a[2]);
        return v == m.value.end() ? refuse(Reason::kType, code, a[2]) : P().lit(v->second);
    }

    uint32_t construct(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        uint32_t at = lane;
        for (uint32_t i = 3; i < m.len(di); i++) {
            const uint32_t n = m.lanes(type_of(a[i]));
            if (!n) return refuse(Reason::kType, rd::OpCompositeConstruct, a[i]);
            if (at < n) return lift(a[i], at);
            at -= n;
        }
        return refuse(Reason::kType, rd::OpCompositeConstruct, a[2]);
    }

    uint32_t shuffle(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        const uint32_t n1 = m.lanes(type_of(a[3]));
        if (5 + lane >= m.len(di) || !n1 || a[5 + lane] == kNone) return refuse(Reason::kType, rd::OpVectorShuffle, a[2]);
        const uint32_t sel = a[5 + lane];
        return sel < n1 ? lift(a[3], sel) : lift(a[4], sel - n1);
    }

    /// the result type of the instruction that defines an id (0: none)
    uint32_t type_of(uint32_t id) const {
        const int32_t d = m.def_of(id);
        if (d < 0) return 0;
        const uint32_t code = m.op(static_cast<uint32_t>(d));
        const rd::Shape sh = rd::shape_of(code);
        return sh.result == 2 || !sh.known() ? m.a(static_cast<uint32_t>(d))[1] : 0;
    }

    // ---- loads: the stage's inputs and the constant blocks
    uint32_t load(uint32_t ptr, uint32_t lane, uint32_t id) {
        const int32_t d = m.def_of(ptr);
        if (d < 0) return refuse(Reason::kMemory, 0, id);
        const uint32_t di = static_cast<uint32_t>(d), code = m.op(di);
        const uint32_t* a = m.a(di);
        if (code == rd::OpVariable) return input(ptr, a[3], lane, id);
        if (code != rd::OpAccessChain && code != rd::OpInBoundsAccessChain) return refuse(Reason::kMemory, code, id);
        const int32_t bd = m.def_of(a[3]);
        if (bd < 0 || m.op(static_cast<uint32_t>(bd)) != rd::OpVariable) return refuse(Reason::kMemory, code, id);
        const uint32_t sc = m.a(static_cast<uint32_t>(bd))[3];
        if (sc == kInput && m.len(di) == 5) {
            uint32_t c = 0;
            return const_index(a[4], &c) ? input(a[3], c, 0, id) : refuse(Reason::kDynamicIndex, 0, id);
        }
        if (sc == kUniform && m.len(di) == 6) return block_word(a, lane, id);
        if (sc == kStorage && m.len(di) == 6) return block_word(a, lane, id);
        return refuse(Reason::kMemory, sc, id);
    }

    bool const_index(uint32_t id, uint32_t* v) const {
        const auto k = m.value.find(id);
        if (k == m.value.end()) return false;
        *v = k->second;
        return true;
    }

    uint32_t input(uint32_t var, uint32_t comp, uint32_t lane_of_vector, uint32_t id) {
        const int32_t d = m.def_of(var);
        if (d < 0 || m.a(static_cast<uint32_t>(d))[3] != kInput) return refuse(Reason::kMemory, 0, id);
        const uint32_t c = lane_of_vector ? lane_of_vector : comp;
        const auto bi = m.builtin.find(var);
        Node x;
        x.comp = static_cast<uint8_t>(c);
        if (bi != m.builtin.end()) {
            if (fragment && bi->second == 41) {   // (the lane's index in its subgroup)
                x.kind = Kind::kWave, x.word = 0x300;
                return P().put(x);
            }
            const bool front = bi->second == 17;
            if (!fragment && (bi->second == 42 || bi->second == 43 || (bi->second >= 4424 && bi->second <= 4426))) {
                x.kind = Kind::kBuiltin, x.loc = static_cast<uint16_t>(bi->second), x.comp = 0;
                return P().put(x);
            }
            if (!fragment || (bi->second != rd::kFragCoord && !front)) return refuse(Reason::kMemory, bi->second, id);
            x.kind = front ? Kind::kFrontFacing : Kind::kFragCoord;
            return P().put(x);
        }
        const uint32_t loc = m.loc_of(var);
        if (loc == kNone) return refuse(Reason::kMemory, 0, id);
        x.kind = fragment ? Kind::kVarying : Kind::kVertex;
        x.loc = static_cast<uint16_t>(loc);
        const uint32_t i = P().put(x);
        if (fragment) ctx.r.varyings_read++;
        return i;
    }

    /// a word of a constant block (c<n>) or a storage block (ssbo<n>): a chain (block, 0, index) whose index is a constant (the word of the
    /// draw) or a node (a table's, an address's): the word index is index * lanes + lane
    uint32_t block_word(const uint32_t* a, uint32_t lane, uint32_t id) {
        uint32_t zero = 0, k = 0, block = 0;
        const bool storage = a[3] != 0 && m.def_of(a[3]) >= 0 && m.a(static_cast<uint32_t>(m.def_of(a[3])))[3] == kStorage;
        if (!const_index(a[4], &zero) || zero) return refuse(Reason::kMemory, 0, id);
        if (!parse_name(m.name_of(a[3]), storage ? "ssbo" : "c", &block, nullptr)) return refuse(Reason::kNoNames, 0, id);
        const auto res = m.type.find(a[1]);
        const uint32_t per = res != m.type.end() && res->second.op == rd::OpTypePointer ? m.lanes(res->second.y) : 0;
        if (!per) return refuse(Reason::kType, 0, id);
        Node x;
        x.block = static_cast<uint16_t>(block);
        if (const_index(a[5], &k) && !storage) {
            x.kind = Kind::kConst, x.word = k * per + lane;
            return P().put(x);
        }
        const uint32_t index = lift(a[5], 0);
        if (index == kNone) return kNone;
        x.kind = storage ? Kind::kStorage : Kind::kConstAt;
        x.a = P().op(Op::kIAdd, P().op(Op::kIMul, index, P().lit(per)), P().lit(lane));
        return x.a == kNone ? kNone : P().put(x);
    }

    // ---- arithmetic
    static Op float_op(uint32_t code) {
        switch (code) {
        case OpFAdd: return Op::kAdd;
        case OpFSub: return Op::kSub;
        case OpFMul: return Op::kMul;
        case OpFDiv: return Op::kDiv;
        case OpFNegate: return Op::kNeg;
        case 156: return Op::kIsNan;
        case 166: return Op::kOr;
        case 167: return Op::kAnd;
        case 168: return Op::kNot;
        default: return Op::kNone;
        }
    }
    static Op compare_op(uint32_t code, uint8_t* bits) {
        static const Op table[] = {Op::kEq, Op::kEq, Op::kNe, Op::kNe, Op::kLt, Op::kLt, Op::kGt, Op::kGt, Op::kLe, Op::kLe, Op::kGe, Op::kGe};
        *bits = 0;
        if (code >= 180 && code <= 191) return *bits = code == 182 ? 4 : code == 183 ? 0 : (code & 1) ? 3 : 0, table[code - 180];
        if (code == 170) return *bits = 1, Op::kEq;
        if (code == 171) return *bits = 1, Op::kNe;
        if (code >= 172 && code <= 179) {
            static const Op ints[] = {Op::kGt, Op::kGt, Op::kGe, Op::kGe, Op::kLt, Op::kLt, Op::kLe, Op::kLe};
            *bits = (code & 1) ? 2 : 1;
            return ints[code - 172];
        }
        return Op::kNone;
    }

    uint32_t arith(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        const uint32_t code = m.op(di), n = m.len(di);
        uint8_t bits = 0;
        const Op cmp = compare_op(code, &bits);
        if (cmp != Op::kNone && n == 5) return P().op(cmp, lift(a[3], lane), lift(a[4], lane), kNone, bits);
        if (code >= 194 && code <= 205) return integer(di, lane);
        if (code == OpSNegate || code == 128 || code == 130 || code == 132) return integer(di, lane);
        if (code >= 109 && code <= 114) return convert(di, lane);
        if (code >= 207 && code <= 215) return P().op((code - 207) % 3 == 0 ? Op::kDdx : (code - 207) % 3 == 1 ? Op::kDdy : Op::kFwidth, lift(a[3], lane));
        const Op o = float_op(code);
        if (o == Op::kNone) return refuse(Reason::kOp, code, a[2]);
        if (!m.is32(a[1]) && !m.is_bool(a[1])) return refuse(Reason::kType, code, a[2]);
        const uint32_t x = lift(a[3], lane);
        return Pool::arity(o) == 1 ? P().op(o, x) : P().op(o, x, lift(a[4], lane));
    }

    /// integer arithmetic: nodes on the words' bits (folded when all are literals); a sign-bit xor is a negation and a clear of it an abs
    /// (the translator's idioms for the floats it carries as words)
    uint32_t integer(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        const uint32_t code = m.op(di), n = m.len(di);
        if (!m.is32(a[1])) return refuse(Reason::kType, code, a[2]);
        const bool bitfield = code == OpBitFieldUExtract;
        const uint32_t x = lift(a[3], lane);
        const uint32_t y = n > 4 && !bitfield ? lift(a[4], lane) : kNone;
        if (x == kNone || fail.failed()) return kNone;
        if ((code == OpBitwiseXor || code == OpBitwiseAnd) && n == 5) {
            for (const auto& pr : {std::make_pair(x, y), std::make_pair(y, x)}) {
                if (!P().is_lit(pr.second)) continue;
                const uint32_t v = P().n[pr.second].word;
                if (code == OpBitwiseXor && v == 0x80000000u) return P().op(Op::kNeg, pr.first);
                if (code == OpBitwiseAnd && v == 0x7fffffffu) return P().op(Op::kAbs, pr.first);
            }
        }
        if (bitfield) return n == 6 ? P().op(Op::kBfx, x, lift(a[4], 0), lift(a[5], 0)) : refuse(Reason::kInteger, code, a[2]);
        Op o = Op::kNone;
        switch (code) {
        case 128: o = Op::kIAdd; break;
        case 130: o = Op::kISub; break;
        case 132: o = Op::kIMul; break;
        case OpBitwiseAnd: o = Op::kBand; break;
        case OpBitwiseOr: o = Op::kBor; break;
        case OpBitwiseXor: o = Op::kBxor; break;
        case OpShiftRightLogical: o = Op::kShr; break;
        case OpShiftLeftLogical: o = Op::kShl; break;
        case OpNot: o = Op::kBnot; break;
        case OpSNegate: return P().op(Op::kISub, P().lit(0), x);
        default: return refuse(Reason::kInteger, code, a[2]);
        }
        return Pool::arity(o) == 1 ? P().op(o, x) : P().op(o, x, y);
    }

    uint32_t convert(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        const uint32_t code = m.op(di);
        const uint32_t from = m.scalar_of(type_of(a[3])), to = m.scalar_of(a[1]);
        const auto fw = m.type.find(from), tw = m.type.find(to);
        if (fw == m.type.end() || tw == m.type.end()) return refuse(Reason::kType, code, a[2]);
        const bool narrow = code == 113 && tw->second.op == rd::OpTypeInt && tw->second.x == 16 && fw->second.x == 32;
        const bool zero_extended = fw->second.op == rd::OpTypeInt && fw->second.x == 16 && (code == 112 || (code == 113 && tw->second.x == 32));
        if (!narrow && !zero_extended && (!m.is32(a[1]) || !m.is32(type_of(a[3])))) return refuse(Reason::kType, code, a[2]);
        const uint32_t x = lift(a[3], lane);
        if (narrow) return P().op(Op::kBand, x, P().lit(0xffffu));
        switch (code) {
        case 109: return P().op(Op::kF2U, x);
        case 110: return P().op(Op::kF2S, x);
        case 111: return P().op(Op::kS2F, x);
        case 112: return P().op(Op::kU2F, x);
        default: return x;   // (113, 114: a conversion between 32-bit integers is the same bits)
        }
    }

    uint32_t select(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        const uint32_t cond = lift(a[3], m.lanes(type_of(a[3])) > 1 ? lane : 0);
        const uint32_t x = arm(a[4], lane), y = arm(a[5], lane);
        return P().op(Op::kSelect, cond, x, y);
    }

    uint32_t ext(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        if (a[3] != m.glsl) return refuse(Reason::kExtOp, 0, a[2]);
        if (!m.is32(a[1])) return refuse(Reason::kType, rd::OpExtInst, a[2]);
        const uint32_t k = a[4], n = m.len(di);
        const auto arg = [&](uint32_t i) { return i + 5 < n ? lift(a[5 + i], lane) : kNone; };
        switch (k) {
        case 2: return P().op(Op::kRoundEven, arg(0));
        case 3: return P().op(Op::kTrunc, arg(0));
        case 4: return P().op(Op::kAbs, arg(0));
        case 9: return P().op(Op::kCeil, arg(0));
        case 75: return P().op(Op::kUMsb, arg(0));
        case 13: return P().op(Op::kSin, arg(0));
        case 14: return P().op(Op::kCos, arg(0));
        case 38: return P().op(Op::kUMin, arg(0), arg(1));
        case 39: return P().op(Op::kSMin, arg(0), arg(1));
        case 41: return P().op(Op::kUMax, arg(0), arg(1));
        case 42: return P().op(Op::kSMax, arg(0), arg(1));
        case 8: return P().op(Op::kFloor, arg(0));
        case 10: return P().op(Op::kFract, arg(0));
        case 26: return P().op(Op::kPow, arg(0), arg(1));
        case 29: return P().op(Op::kExp2, arg(0));
        case 30: return P().op(Op::kLog2, arg(0));
        case 31: return P().op(Op::kSqrt, arg(0));
        case 32: return P().op(Op::kRsqrt, arg(0));
        case 37: case 79: return P().op(Op::kMin, arg(0), arg(1));
        case 40: case 80: return P().op(Op::kMax, arg(0), arg(1));
        case 43: case 81: return P().op(Op::kMin, P().op(Op::kMax, arg(0), arg(1)), arg(2));
        case 50: return P().op(Op::kFma, arg(0), arg(1), arg(2));
        default: return refuse(Reason::kExtOp, k, a[2]);
        }
    }

    // ---- a phi: a carry of the loop's invariant (its other operands are itself) or the end of a diamond
    uint32_t phi(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        const uint32_t self = a[2], n = m.len(di);
        std::vector<std::pair<uint32_t, uint32_t>> in;   // (value id, the predecessor's label)
        for (uint32_t i = 3; i + 1 < n; i += 2)
            if (a[i] != self) in.push_back({a[i], a[i + 1]});
        if (in.empty()) return refuse(Reason::kPhi, 0, self);
        bool same = true;
        for (const auto& p : in) same = same && p.first == in[0].first;
        if (same) return lift(in[0].first, lane);
        return diamond(di, in, lane);
    }

    uint32_t diamond(uint32_t di, const std::vector<std::pair<uint32_t, uint32_t>>& in, uint32_t lane) {
        const uint32_t self = m.a(di)[2];
        const uint32_t blk = cfg.block_of[di];
        const auto h = blk == kNone ? cfg.header_of.end() : cfg.header_of.find(cfg.b[blk].label);
        if (h == cfg.header_of.end()) return refuse(Reason::kPhi, 1, self);
        const Cfg::Block& hb = cfg.b[h->second];
        if (m.op(hb.term) != rd::OpBranchConditional) return refuse(Reason::kPhi, 2, self);
        const uint32_t* t = m.a(hb.term);
        const uint32_t cond_id = t[1], yes = t[2], no = t[3], merge = cfg.b[blk].label;
        uint32_t value[2] = {kNone, kNone}, vid[2] = {0, 0};
        for (const auto& p : in) {
            const uint32_t pb = cfg.block_of_label(p.second);
            if (pb == kNone) return refuse(Reason::kPhi, 3, self);
            int side = -1;
            if (pb == h->second) side = yes == merge ? 0 : no == merge ? 1 : -1;
            else if (yes != merge && cfg.dominates(cfg.block_of_label(yes), pb)) side = 0;
            else if (no != merge && cfg.dominates(cfg.block_of_label(no), pb)) side = 1;
            if (side < 0 || (vid[side] && vid[side] != p.first)) return refuse(Reason::kPhi, 4, self);
            vid[side] = p.first;
        }
        if (vid[0] && vid[1]) {
            const bool loop_yes = yes != merge && has_loop(cfg.block_of_label(yes), blk), loop_no = no != merge && has_loop(cfg.block_of_label(no), blk);
            if (loop_yes != loop_no) return ctx.r.skipped_loops++, lift(vid[loop_yes ? 1 : 0], lane);
        }
        const uint32_t cn = lift(cond_id, 0);
        if (cn == kNone) return kNone;
        if (!vid[0] || !vid[1]) return lift(vid[0] ? vid[0] : vid[1], lane);
        const int known = decided(cn, blk);
        if (known >= 0) return lift(vid[known ? 0 : 1], lane);
        for (int s = 0; s < 2; s++) {
            const uint32_t arm = s == 0 ? yes : no;
            if (arm != merge) assumed.push_back({cn, s == 0, cfg.block_of_label(arm)});
            value[s] = this->arm(vid[s], lane);
            if (arm != merge) assumed.pop_back();
            if (value[s] == kNone) return kNone;
        }
        return P().op(Op::kSelect, cn, value[0], value[1]);
    }
    /// a loop between the block an arm starts at and the diamond's merge (a guarded list: the translator skips it when it is empty)
    bool has_loop(uint32_t from, uint32_t merge_block) const {
        for (uint32_t k = from; k < merge_block && k < cfg.b.size(); k++)
            if (cfg.b[k].merge_op == rd::OpLoopMerge && cfg.dominates(from, k)) return true;
        return false;
    }
    /// what the conditions above this phi's block say of `cond` (1 true, 0 false, -1 nothing): a diamond on a condition that an
    /// enclosing diamond has decided has one arm only (the translator nests `c` and `!c` that way)
    int decided(uint32_t cond, uint32_t blk) {
        for (auto it = assumed.rbegin(); it != assumed.rend(); ++it) {
            if (it->block == kNone || !cfg.dominates(it->block, blk)) continue;
            if (it->cond == cond) return it->truth ? 1 : 0;
            const Node& x = P().n[cond];
            const Node& y = P().n[it->cond];
            if ((x.kind == Kind::kOp && x.op == Op::kNot && x.a == it->cond) || (y.kind == Kind::kOp && y.op == Op::kNot && y.a == cond))
                return it->truth ? 0 : 1;
        }
        return -1;
    }

    /// OpGroupNonUniformAll/Any(scope, predicate) and OpGroupNonUniformBallot(scope, predicate): a leaf of the wave. The predicate is lifted, so
    /// that what it reads is in the recipe's cone; the vote is the leaf's child
    uint32_t wave_vote(uint32_t di) {
        const uint32_t* a = m.a(di);
        Node x;
        x.kind = Kind::kWave, x.word = 0x100u | m.op(di), x.a = lift(a[m.op(di) == 341 ? 5 : 4], 0);
        return x.a == kNone ? kNone : P().put(x);
    }
    uint32_t wave_ballot(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        Node x;
        x.kind = Kind::kWave, x.word = 0x200u | lane, x.a = m.op(di) == 333 ? kNone : lift(a[4], 0);
        if (m.op(di) == 333) return P().put(x);
        return x.a == kNone ? kNone : P().put(x);
    }
    // ---- a texture sample
    uint32_t texture_size(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        const uint32_t* img = m.is(a[3], rd::OpImage);
        const uint32_t* ld = m.is(img ? img[3] : a[3], rd::OpLoad);
        uint32_t cbuf = 0, offset = 0;
        if (m.len(di) != 5 || !ld || !parse_name(m.name_of(ld[3]), "fs_tex", &cbuf, &offset) || !m.is32(a[1])) return refuse(Reason::kSampleShape, rd::OpImageQuerySizeLod, a[2]);
        Node x;
        x.kind = Kind::kTexSize, x.word = cbuf << 16 | offset, x.comp = static_cast<uint8_t>(lane), x.a = lift(a[4], 0);
        return x.a == kNone ? kNone : P().put(x);
    }
    /// OpIAddCarry: a pair (sum, carry): the sum or the carry (1 when the sum wrapped)
    uint32_t add_carry(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        const uint32_t x = lift(a[3], 0), y = lift(a[4], 0);
        const uint32_t sum = P().op(Op::kIAdd, x, y);
        if (lane == 0 || sum == kNone) return sum;
        return P().op(Op::kSelect, P().op(Op::kLt, sum, x, kNone, 1), P().lit(1), P().lit(0));
    }
    /// OpImageQueryLod(sampled image, coordinate): a sample record with no result channels of its own, read by kTexLod
    uint32_t texture_lod(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        const uint32_t* ld = m.is(a[3], rd::OpLoad);
        Sample s;
        if (m.len(di) != 5 || !ld || !parse_name(m.name_of(ld[3]), "fs_tex", &s.cbuf, &s.offset) || lane > 1) return refuse(Reason::kSampleShape, 105, a[2]);
        s.lanes = m.lanes(type_of(a[4]));
        if (s.lanes < 2 || s.lanes > 3) return refuse(Reason::kSampleShape, 105, a[2]);
        for (uint32_t i = 0; i < s.lanes; i++) s.coord[i] = lift(a[4], i);
        for (uint32_t i = 0; i < s.lanes; i++)
            if (s.coord[i] == kNone) return kNone;
        const uint32_t at = sample_node(s, 0);
        Node x;
        x.kind = Kind::kTexLod, x.word = P().n[at].word, x.comp = static_cast<uint8_t>(lane);
        return P().put(x);
    }
    uint32_t sample(uint32_t di, uint32_t lane) {
        const uint32_t* a = m.a(di);
        const uint32_t code = m.op(di), n = m.len(di);
        if (!m.is32(a[1]) || m.lanes(a[1]) != 4) return refuse(Reason::kSampleShape, code, a[2]);
        const uint32_t* ld = m.is(a[3], rd::OpLoad);
        const uint32_t* var = ld ? m.is(ld[3], rd::OpVariable) : nullptr;
        Sample s;
        if (!var || !parse_name(m.name_of(ld[3]), "fs_tex", &s.cbuf, &s.offset)) return refuse(Reason::kSampleShape, code, a[2]);
        s.lanes = m.lanes(type_of(a[4]));
        if (s.lanes < 2 || s.lanes > 3) return refuse(Reason::kSampleShape, code, a[2]);
        for (uint32_t i = 0; i < s.lanes; i++) s.coord[i] = lift(a[4], i);
        uint32_t mask = n > 5 ? a[5] : 0;
        if (code == 96) {   // (OpImageGather %sampled %coordinate %component: no further operands)
            uint32_t comp = 0;
            if (n != 6 || !const_index(a[5], &comp) || comp > 3) return refuse(Reason::kSampleShape, code, a[2]);
            s.gather = 1 + comp, mask = 0;
        } else
        if (code == rd::OpImageSampleExplicitLod && !(n == 7 && mask == 2)) return refuse(Reason::kSampleShape, code, a[2]);
        if (code == rd::OpImageSampleImplicitLod && n != 5) return refuse(Reason::kSampleShape, code, a[2]);
        if (n == 7 && code != 96) s.lod = lift(a[6], 0);
        for (uint32_t i = 0; i < s.lanes; i++)
            if (s.coord[i] == kNone) return kNone;
        (void)mask;
        return sample_node(s, lane);
    }
    uint32_t sample_node(const Sample& s, uint32_t lane) {
        auto& all = ctx.r.samples;
        size_t at = all.size();
        for (size_t i = 0; i < all.size(); i++)
            if (all[i].cbuf == s.cbuf && all[i].offset == s.offset && all[i].lanes == s.lanes && !std::memcmp(all[i].coord, s.coord, sizeof s.coord) && all[i].lod == s.lod && all[i].gather == s.gather) at = i;
        if (at == all.size()) all.push_back(s);
        Node x;
        x.kind = Kind::kSample, x.word = static_cast<uint32_t>(at), x.comp = static_cast<uint8_t>(lane);
        return P().put(x);
    }
    /// the sample's index of a sample instruction's result (kNone when it is not one, or is refused)
    uint32_t sample_of(uint32_t id) {
        const int32_t d = m.def_of(id);
        if (d < 0) return kNone;
        const uint32_t code = m.op(static_cast<uint32_t>(d));
        if (code != rd::OpImageSampleImplicitLod && code != rd::OpImageSampleExplicitLod) return kNone;
        const uint32_t x = lift(id, 0);
        return x == kNone ? kNone : ctx.r.nodes[x].word;
    }

    // ---- the vertex stage: what a varying is made from
    void index_stores() {
        for (uint32_t i = cfg.first; i < cfg.end; i++) {
            if (m.op(i) != rd::OpStore) continue;
            const uint32_t* a = m.a(i);
            const uint32_t* ch = m.is(a[1], rd::OpAccessChain);
            const uint32_t var = ch ? ch[3] : a[1];
            const uint32_t* vd = m.is(var, rd::OpVariable);
            if (!vd || vd[3] != kOutput || m.loc_of(var) == kNone) continue;
            const uint32_t loc = m.loc_of(var);
            uint32_t comp = 0;
            if (ch && (m.len(static_cast<uint32_t>(m.def_of(a[1]))) != 5 || !const_index(ch[4], &comp))) continue;
            if (ch) stores[loc * 4 + comp].push_back(i);
            else
                for (uint32_t c = 0; c < 4; c++) stores[loc * 4 + c].push_back(i);
        }
    }
    /// a block that every path through the function passes: it is in no selection's or loop's body
    bool unconditional(uint32_t blk) const {
        for (uint32_t h = 0; h < blk; h++) {
            if (cfg.b[h].merge_op != rd::OpSelectionMerge && cfg.b[h].merge_op != rd::OpLoopMerge) continue;
            const uint32_t mb = cfg.block_of_label(cfg.b[h].merge);
            if (mb != kNone && blk < mb && cfg.dominates(h, blk)) return false;
        }
        return true;
    }
    /// the node of the vertex stage's output `loc`.`comp`: its last store, when that is one every path makes (the earlier ones are overwritten)
    uint32_t output(uint32_t loc, uint32_t comp) {
        if (stores.empty()) index_stores();
        const auto k = stores.find(loc * 4 + comp);
        if (k == stores.end()) return refuse(Reason::kVertexStore, 0, loc);
        const uint32_t last = k->second.back();
        for (const uint32_t s : k->second)
            if (cfg.block_of[s] != cfg.block_of[last] && !unconditional(cfg.block_of[last])) return refuse(Reason::kVertexStore, 1, loc);
        const uint32_t* a = m.a(last);
        const uint32_t* ch = m.is(a[1], rd::OpAccessChain);
        return lift(a[2], ch ? 0 : comp);
    }
};

}   // namespace detail
}   // namespace rt_roles_spirv
