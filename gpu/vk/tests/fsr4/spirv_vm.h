// A small SPIR-V compute interpreter for fsr4_tune.cpp: runs one invocation of a module (the DXC fixtures and the
// synthetic regression modules) over named u32 buffers, uniform words and gl_GlobalInvocationID, so a rewritten module's
// output words can be compared with the original's, bit for bit. Throws std::runtime_error on what it cannot run.
#pragma once
#include "std_all.h"
#include <stdexcept>
namespace spv_vm {
using Words = std::vector<uint32_t>;
using Buffers = std::map<std::string, std::vector<uint32_t>>;
struct Ins { uint32_t op; std::vector<uint32_t> w; };   // (w: the whole instruction, w[0] its first word)
inline std::vector<Ins> instructions(const Words& w) {
    std::vector<Ins> out;
    for (size_t i = 5; i < w.size();) {
        const uint32_t n = w[i] >> 16;
        if (n == 0) break;
        const size_t end = std::min(w.size(), i + n);
        out.push_back({w[i] & 0xFFFF, Words(w.begin() + i, w.begin() + end)});
        i += n;
    }
    return out;
}
inline std::string literal(const std::vector<uint32_t>& w, size_t from) {
    std::string s;
    for (size_t k = from; k < w.size(); k++)
        for (int b = 0; b < 4; b++) {
            const char c = char((w[k] >> (8 * b)) & 0xFF);
            if (!c) return s;
            s += c;
        }
    return s;
}
inline std::unordered_map<uint32_t, std::string> names_of(const Words& w) {
    std::unordered_map<uint32_t, std::string> out;
    for (const Ins& i : instructions(w))
        if (i.op == 5) out[i.w[1]] = literal(i.w, 2);
    return out;
}
enum class Kind { Scalar, List, Input, Buf, Uni, Fn, BufBase, UniBase };
struct Value {
    Kind kind = Kind::Scalar;
    uint32_t s = 0;
    std::vector<Value> list;
    std::string buf;              // (Buf, BufBase)
    uint32_t var = 0;             // (Fn)
    std::vector<uint32_t> path;   // (Fn)
    static Value scalar(uint32_t v) { Value x; x.s = v; return x; }
};
struct Type { std::string kind; uint32_t a = 0, b = 0, c = 0; std::vector<uint32_t> members; };
inline void run(const Words& w, Buffers& buffers, const std::vector<uint32_t>& uniform_words = {},
                const uint32_t gid[3] = nullptr) {
    const uint32_t zero[3] = {0, 0, 0};
    if (!gid) gid = zero;
    const auto names = names_of(w);
    std::unordered_map<uint32_t, Type> types;
    std::unordered_map<uint32_t, Value> consts;
    std::map<uint32_t, uint32_t> global_vars;   // id -> storage class
    std::unordered_map<uint32_t, uint32_t> builtins, bindings;
    std::map<uint32_t, std::vector<Ins>> blocks;
    uint32_t entry_label = 0;
    bool has_entry = false, in_fn = false, has_label = false;
    uint32_t cur_label = 0;
    auto get = [](auto& map, uint32_t id) -> auto& {
        auto it = map.find(id);
        if (it == map.end()) throw std::runtime_error("KeyError " + std::to_string(id));
        return it->second;
    };
    for (const Ins& i : instructions(w)) {
        const auto& in = i.w;
        auto at = [&](size_t k) -> uint32_t {
            if (k >= in.size()) throw std::runtime_error("IndexError: operand " + std::to_string(k) + " of op " + std::to_string(i.op));
            return in[k];
        };
        switch (i.op) {
        case 71:
            if (in.size() >= 4 && in[2] == 11) builtins[in[1]] = in[3];
            else if (in.size() >= 4 && in[2] == 33) bindings[in[1]] = in[3];
            break;
        case 20: types[at(1)] = {"bool"}; break;
        case 21: types[at(1)] = {"int", at(2), at(3)}; break;
        case 22: types[at(1)] = {"float", at(2)}; break;
        case 23: types[at(1)] = {"vec", at(2), at(3)}; break;
        case 28: types[at(1)] = {"arr", at(2), get(consts, at(3)).s}; break;
        case 29: types[at(1)] = {"rta", at(2)}; break;
        case 30: { Type t{"struct"}; t.members.assign(in.begin() + 2, in.end()); types[at(1)] = t; break; }
        case 32: types[at(1)] = {"ptr", at(2), at(3)}; break;
        case 41: consts[at(2)] = Value::scalar(1); break;
        case 42: consts[at(2)] = Value::scalar(0); break;
        case 43: consts[at(2)] = Value::scalar(at(3)); break;
        case 44: {
            Value v; v.kind = Kind::List;
            for (size_t k = 3; k < in.size(); k++) v.list.push_back(get(consts, in[k]));
            consts[at(2)] = v;
            break;
        }
        case 54: in_fn = true; break;
        case 56: in_fn = false; break;
        default:
            if (i.op == 59 && !in_fn) global_vars[at(2)] = at(3);
            else if (i.op == 248 && in_fn) {
                cur_label = at(1);
                has_label = true;
                if (!has_entry) entry_label = cur_label, has_entry = true;
                blocks[cur_label] = {};
            } else if (in_fn && has_label) blocks[cur_label].push_back(i);
        }
    }
    std::unordered_map<uint32_t, std::string> var_buf;
    for (auto& [vid, sc] : global_vars) {
        if (sc != 12) continue;
        auto n = names.find(vid);
        auto b = bindings.find(vid);
        if (n != names.end() && buffers.count(n->second)) var_buf[vid] = n->second;
        else if (b != bindings.end() && buffers.count(std::to_string(b->second))) var_buf[vid] = std::to_string(b->second);
        else if (buffers.count("buf")) var_buf[vid] = "buf";
    }
    std::unordered_map<uint32_t, Value> regs(consts.begin(), consts.end());
    std::unordered_map<uint32_t, Value> fn_mem;
    auto s32 = [](uint32_t v) { return int32_t(v); };
    std::function<Value(uint32_t)> default_val = [&](uint32_t ty) -> Value {
        const Type& t = get(types, ty);
        if (t.kind == "vec" || t.kind == "arr") {
            Value v; v.kind = Kind::List;
            for (uint32_t k = 0; k < t.b; k++) v.list.push_back(default_val(t.a));
            return v;
        }
        if (t.kind == "struct") {
            Value v; v.kind = Kind::List;
            for (uint32_t m : t.members) v.list.push_back(default_val(m));
            return v;
        }
        return Value::scalar(0);
    };
    auto read_ptr = [&](const Value& p) -> Value {
        switch (p.kind) {
        case Kind::Input: {
            Value v; v.kind = Kind::List;
            for (int k = 0; k < 3; k++) v.list.push_back(Value::scalar(gid[k]));
            return v;
        }
        case Kind::Buf: {
            auto& b = buffers[p.buf];
            return Value::scalar(p.s < b.size() ? b[p.s] : 0);
        }
        case Kind::Uni: return Value::scalar(p.s < uniform_words.size() ? uniform_words[p.s] : 0);
        case Kind::Fn: {
            const Value* cur = &get(fn_mem, p.var);
            for (uint32_t k : p.path) {
                if (k >= cur->list.size()) throw std::runtime_error("IndexError in a Function variable");
                cur = &cur->list[k];
            }
            return *cur;
        }
        default: throw std::runtime_error("unsupported ptr read");
        }
    };
    auto write_ptr = [&](const Value& p, const Value& val) {
        if (p.kind == Kind::Buf) {
            auto& b = buffers[p.buf];
            if (p.s >= b.size()) b.resize(size_t(p.s) + 1, 0);
            b[p.s] = val.s;
        } else if (p.kind == Kind::Fn) {
            Value* cur = &get(fn_mem, p.var);
            for (uint32_t k : p.path) {
                if (k >= cur->list.size()) throw std::runtime_error("IndexError in a Function variable");
                cur = &cur->list[k];
            }
            *cur = val;
        } else {
            throw std::runtime_error("unsupported ptr write");
        }
    };
    for (auto& [vid, sc] : global_vars) {
        auto bi = builtins.find(vid);
        if (sc == 1 && bi != builtins.end() && bi->second == 28) { Value v; v.kind = Kind::Input; regs[vid] = v; }
        else if (sc == 2) { Value v; v.kind = Kind::UniBase; regs[vid] = v; }
        else if (sc == 12 && var_buf.count(vid)) { Value v; v.kind = Kind::BufBase; v.buf = var_buf[vid]; regs[vid] = v; }
    }
    uint32_t label = entry_label, prev = 0;
    bool has_prev = false;
    long steps = 0;
    for (;;) {
        const auto& insns = get(blocks, label);
        std::vector<std::pair<uint32_t, Value>> phis;
        for (const Ins& i : insns) {
            if (i.op == 8 || i.op == 317) continue;
            if (i.op != 245) break;
            bool matched = false;
            for (size_t k = 3; k + 1 < i.w.size(); k += 2)
                if (has_prev && i.w[k + 1] == prev) {
                    phis.push_back({i.w[2], get(regs, i.w[k])});
                    matched = true;
                    break;
                }
            if (!matched) throw std::runtime_error("OpPhi " + std::to_string(i.w[2]) + " had no edge from its predecessor");
        }
        for (auto& [id, v] : phis) regs[id] = v;
        bool branched = false;
        uint32_t next = 0;
        for (const Ins& i : insns) {
            const auto& in = i.w;
            if (++steps >= 200000) throw std::runtime_error("SPIR-V VM exceeded step limit (possible infinite loop)");
            if (i.op == 8 || i.op == 317 || i.op == 245 || i.op == 246 || i.op == 247) continue;
            auto R = [&](size_t k) -> Value& {
                if (k >= in.size()) throw std::runtime_error("IndexError: operand " + std::to_string(k));
                return get(regs, in[k]);
            };
            auto u = [&](size_t k) { return R(k).s; };
            auto setu = [&](uint32_t v) { regs[in.at(2)] = Value::scalar(v); };
            switch (i.op) {
            case 59: {
                const Type& pt = get(types, in.at(1));
                fn_mem[in.at(2)] = default_val(pt.b);
                Value p; p.kind = Kind::Fn; p.var = in[2];
                regs[in[2]] = p;
                break;
            }
            case 65: {
                const Value base = R(3);
                std::vector<uint32_t> idx;
                for (size_t k = 4; k < in.size(); k++) idx.push_back(get(regs, in[k]).s);
                Value p;
                if (base.kind == Kind::BufBase) {
                    if (idx.empty()) throw std::runtime_error("IndexError: a buffer chain without an index");
                    p.kind = Kind::Buf; p.buf = base.buf; p.s = idx.back();
                } else if (base.kind == Kind::UniBase) {
                    if (idx.empty()) throw std::runtime_error("IndexError: a uniform chain without an index");
                    p.kind = Kind::Uni; p.s = idx.back();
                } else if (base.kind == Kind::Fn) {
                    p = base;
                    p.path.insert(p.path.end(), idx.begin(), idx.end());
                } else {
                    throw std::runtime_error("unsupported AccessChain base");
                }
                regs[in[2]] = p;
                break;
            }
            case 61: regs[in.at(2)] = read_ptr(R(3)); break;
            case 62: write_ptr(R(1), R(2)); break;
            case 81: {
                Value v = R(3);
                for (size_t k = 4; k < in.size(); k++) {
                    if (in[k] >= v.list.size()) throw std::runtime_error("IndexError in OpCompositeExtract");
                    Value nv = v.list[in[k]];
                    v = nv;
                }
                regs[in[2]] = v;
                break;
            }
            case 80: {
                const Type& ty = get(types, in.at(1));
                Value v; v.kind = Kind::List;
                for (size_t k = 3; k < in.size(); k++) {
                    const Value& o = get(regs, in[k]);
                    if (ty.kind == "vec" && o.kind == Kind::List) v.list.insert(v.list.end(), o.list.begin(), o.list.end());
                    else v.list.push_back(o);
                }
                regs[in[2]] = v;
                break;
            }
            case 124: regs[in.at(2)] = R(3); break;
            case 128: setu(u(3) + u(4)); break;
            case 130: setu(u(3) - u(4)); break;
            case 132: setu(u(3) * u(4)); break;
            case 134: setu(u(3) / u(4)); break;
            case 137: setu(u(3) % u(4)); break;
            case 194: setu(u(3) >> (u(4) & 31)); break;
            case 195: setu(uint32_t(s32(u(3)) >> (u(4) & 31))); break;
            case 196: setu(u(3) << (u(4) & 31)); break;
            case 197: setu(u(3) | u(4)); break;
            case 198: setu(u(3) ^ u(4)); break;
            case 199: setu(u(3) & u(4)); break;
            case 170: setu(u(3) == u(4)); break;
            case 171: setu(u(3) != u(4)); break;
            case 172: setu(u(3) > u(4)); break;
            case 174: setu(u(3) >= u(4)); break;
            case 176: setu(u(3) < u(4)); break;
            case 177: setu(s32(u(3)) < s32(u(4))); break;
            case 249: next = in.at(1); branched = true; break;
            case 250: next = u(1) ? in.at(2) : in.at(3); branched = true; break;
            case 253: return;
            default: throw std::runtime_error("unsupported SPIR-V opcode " + std::to_string(i.op) + " in VM");
            }
            if (branched) break;
        }
        if (!branched) throw std::runtime_error("a block with no branch or return");
        prev = label, has_prev = true;
        label = next;
    }
}
}  // namespace spv_vm
