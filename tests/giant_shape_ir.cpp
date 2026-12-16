// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, GiantCompile2, reports/2026-11-15-giant-compile-2.md) Synthetic programs in the shape of the giant mesh fallbacks that
// end Metal's compiler service (run #31's 6dbfda5a, 5096bcc7, 55d1da3f: a 9,104-9,264-byte local memory window a thread reached
// by 7,982-8,013 access chains, 570-674 of them at a computed offset, local size 32, 347k-464k SPIR-V words), made up here from
// synthetic IR through the real back end: no game code or data. A program is a Maxwell-like register machine: `regs` registers live
// from start to end, `steps` steps of `alu` integer operations and one LDL or STL each, as load_store_local_shared.cpp translates
// them (a computed load guarded by its byte offset against the declared size, its word the offset shifted arithmetically; 8- and
// 16-bit stores as a read, an insert and a write; 64-bit accesses word by word), optionally steps inside an if on a register's bit
// with phis at the merge, then each lane's 8 out words (its registers folded, a local word, a SALT constant) written to storage
// buffer 0. Every program is also run on a model of the window here (the frontend's rules on a zeroed array), and its module on
// the CPU (tests/spirv_run.h): both must give the same out words, which are the expected words a GPU probe compares with.
//   giant_shape_ir <output stem> [--words N] [--bytes B] [--steps S] [--regs R] [--alu A] [--dyn PERMILLE] [--sub PERMILLE]
//                  [--wide PERMILLE] [--ifs PERMILLE] [--window W] [--seed N] [--storage] [--no-run]
// --storage: the diagnostic form with the window in storage buffer 0 (each lane's slice of `words` words after the 256 out words,
// zero before the dispatch), local memory none, null descriptors not emulated; its out words are the same.
// writes <stem>.spv, <stem>.expected (32 lanes x 8 words, little-endian) and <stem>.json (the shape, the module's counts, the CPU
// check), and prints one SHAPE line.
#define main seg_shader_ir_main
#include "seg_shader_ir.cpp"
#undef main

namespace {
namespace gs {

constexpr u32 kLanes{32};
constexpr u32 kOut{8};
constexpr u32 kSalt{0x5A17C0DEu};

struct Shape {
    u32 words{2276};
    u32 bytes{0};      // (declared local memory bytes; 0: words * 4)
    u32 steps{7300};
    u32 regs{32};
    u32 alu{6};
    u32 dyn{84};       // (per mille of local accesses at a computed offset)
    u32 sub{50};       // (per mille of stores that are 8 or 16 bits)
    u32 wide{50};      // (per mille of accesses that are 64 bits)
    u32 ifs{0};        // (per mille of steps inside an if)
    u32 window{0};     // (a computed offset's reach in words, a power of two; 0: the largest that fits the window)
    u32 seed{1};
    bool run{true};
    bool storage{false};
};

enum class K : u8 { Alu, LoadC, StoreC, LoadD, StoreD, Sub8C, Sub16C, Sub8D, Sub16D, Load64C, Store64C };
struct Op {
    K k{};
    u8 kind{};          // (Alu: which operation)
    u8 d{}, a{}, b{};   // (registers: destination, sources; LoadD/StoreD/SubD: b is the offset register)
    u32 imm{};          // (Alu: the constant; Sub*: the store's register in a)
    u32 at{};           // (constant: the word or byte; computed: the base word)
    u32 mask{};         // (computed: the offset register's mask, in words)
    u32 extra{};        // (Load64C: the second destination; Store64C: the second source; SubD: the byte in the word)
};
struct Step {
    bool in_if{};
    u8 cond_reg{};
    u8 cond_bit{};
    std::vector<Op> ops;
};

u32 rol(u32 x, u32 s) {
    return (x << s) | (x >> (32 - s));
}

struct Gen {
    Shape s;
    std::mt19937 rng;
    explicit Gen(const Shape& shape) : s{shape}, rng{shape.seed} {}
    u32 below(u32 n) { return std::uniform_int_distribution<u32>(0, n - 1)(rng); }
    u32 word() { return std::uniform_int_distribution<u32>(1, 0xFFFFFFFEu)(rng); }
    u32 constant() {   // (never the SALT, so that it is in the module once)
        u32 k{word()};
        while (k == kSalt) k = word();
        return k;
    }
    u8 reg() { return static_cast<u8>(below(s.regs)); }
    u32 mask() const {
        u32 m{1};
        const u32 reach{s.window ? s.window : s.words / 2};
        while (m * 2 <= reach && m * 2 < s.words) m *= 2;
        return m - 1;
    }
    Op alu() {
        Op o{K::Alu, static_cast<u8>(below(8)), reg(), reg(), reg(), constant(), 0, 0, 0};
        if (o.kind == 1 || o.kind == 5) o.imm = 1 + below(30);   // (a shift)
        if (o.kind == 6) o.imm = below(21);                      // (a 12-bit field's offset, inside the word)
        return o;
    }
    Op local() {
        const bool computed{below(1000) < s.dyn};
        const bool store{below(2) == 0};
        const bool wide{below(1000) < s.wide};
        const bool sub{store && !wide && below(1000) < s.sub};
        Op o{};
        o.d = reg(), o.a = reg(), o.b = reg();
        if (computed) {
            o.mask = mask();
            o.at = below(s.words - o.mask);
            if (sub) o.k = below(2) ? K::Sub8D : K::Sub16D, o.extra = o.k == K::Sub8D ? below(4) : 2 * below(2);
            else o.k = store ? K::StoreD : K::LoadD;
        } else if (sub) {
            o.k = below(2) ? K::Sub8C : K::Sub16C;
            o.at = 4 * below(s.words) + (o.k == K::Sub8C ? below(4) : 2 * below(2));
        } else if (wide) {
            o.k = store ? K::Store64C : K::Load64C;
            o.at = below(s.words - 1);
            o.extra = reg();
        } else {
            o.k = store ? K::StoreC : K::LoadC;
            o.at = below(s.words);
        }
        return o;
    }
    std::vector<Step> program() {
        std::vector<Step> steps(s.steps);
        for (Step& st : steps) {
            st.in_if = below(1000) < s.ifs;
            st.cond_reg = reg();
            st.cond_bit = static_cast<u8>(below(32));
            for (u32 i = 0; i < s.alu; ++i) st.ops.push_back(alu());
            st.ops.push_back(local());
        }
        return steps;
    }
};

// ---- the model: one lane, the frontend's rules on a zeroed window ----

u32 alu_value(const Op& o, const std::vector<u32>& r) {
    const u32 a{r[o.a]}, b{r[o.b]}, k{o.imm};
    switch (o.kind) {
    case 0: return a + (b ^ k);
    case 1: return (a << k) | (b >> (32 - k));
    case 2: return a * (k | 1u) + b;
    case 3: return a ^ (b + k);
    case 4: return (a & k) + (b | ~k);
    case 5: return a - (b >> k);
    case 6: return ((a >> k) & 0xFFFu) + b;
    default: return a < b ? a : (b ^ k);
    }
}

std::vector<u32> init_regs(const Shape& s, u32 lane) {
    std::vector<u32> r(s.regs);
    for (u32 j = 0; j < s.regs; ++j) r[j] = (lane + 1) * 0x9E3779B1u + j * 0x85EBCA77u;
    return r;
}

struct Model {
    const Shape& s;
    u32 bytes;
    std::vector<u32> w;
    explicit Model(const Shape& shape) : s{shape}, bytes{shape.bytes ? shape.bytes : shape.words * 4}, w(shape.words, 0) {}
    u32& at(u32 offset) { return w.at(static_cast<u32>(static_cast<std::int32_t>(offset) >> 2)); }
    u32 load(u32 offset) { return offset < bytes ? at(offset) : 0; }
    static u32 insert(u32 word, u32 value, u32 bit, u32 bits) {
        const u32 m{((1u << bits) - 1) << bit};
        return (word & ~m) | ((value << bit) & m);
    }
    void op(const Op& o, std::vector<u32>& r) {
        const auto offset{[&] { return ((r[o.b] & o.mask) << 2) + o.at * 4; }};
        switch (o.k) {
        case K::Alu: r[o.d] = alu_value(o, r); break;
        case K::LoadC: r[o.d] ^= load(4 * o.at); break;
        case K::StoreC: at(4 * o.at) = r[o.a]; break;
        case K::LoadD: r[o.d] ^= load(offset()); break;
        case K::StoreD: at(offset()) = r[o.a]; break;
        case K::Sub8C: case K::Sub16C: {
            const u32 bits{o.k == K::Sub8C ? 8u : 16u};
            at(o.at) = insert(at(o.at), r[o.a], (o.at << 3) & (bits == 8 ? 24u : 16u), bits);
            break;
        }
        case K::Sub8D: case K::Sub16D: {
            const u32 bits{o.k == K::Sub8D ? 8u : 16u};
            const u32 off{offset() + o.extra};
            at(off) = insert(at(off), r[o.a], (off << 3) & (bits == 8 ? 24u : 16u), bits);
            break;
        }
        case K::Load64C: r[o.d] ^= load(4 * o.at); r[o.extra] += load(4 * o.at + 4); break;
        case K::Store64C: at(4 * o.at) = r[o.a]; at(4 * o.at + 4) = r[o.extra]; break;
        }
    }
};

u32 out_word_index(const Shape& s, u32 j) {
    return (j * 97 + 13) % s.words;
}

std::vector<u32> model_out(const Shape& s, const std::vector<Step>& steps) {
    std::vector<u32> out(kLanes * kOut);
    for (u32 lane = 0; lane < kLanes; ++lane) {
        Model m{s};
        std::vector<u32> r{init_regs(s, lane)};
        for (const Step& st : steps) {
            if (st.in_if && ((r[st.cond_reg] >> st.cond_bit) & 1u) == 0) continue;
            for (const Op& o : st.ops) m.op(o, r);
        }
        for (u32 j = 0; j < kOut; ++j) {
            u32 fold{};
            for (u32 k = j; k < s.regs; k += kOut) fold ^= r[k];
            out[lane * kOut + j] = fold ^ m.load(4 * out_word_index(s, j)) ^ kSalt;
        }
    }
    return out;
}

// ---- the program, as the frontend's translation would leave it after constant propagation ----

struct Builder {
    Fixture& f;
    const Shape& s;
    u32 bytes;
    std::vector<IR::Block*> order;
    IR::Block* cur{};
    std::vector<IR::U32> r;
    IR::U32 slice;   // (Shape::storage: the lane's slice's first byte in storage buffer 0)
    Builder(Fixture& fixture, const Shape& shape) : f{fixture}, s{shape}, bytes{shape.bytes ? shape.bytes : shape.words * 4} {}

    IR::Block& open() {
        IR::Block& b{f.block()};
        order.push_back(&b);
        f.node(b);
        cur = &b;
        return b;
    }
    IR::U32 alu(IR::IREmitter& ir, const Op& o) {
        const IR::U32 a{r[o.a]}, b{r[o.b]}, k{ir.Imm32(o.imm)};
        switch (o.kind) {
        case 0: return IR::U32{ir.IAdd(a, ir.BitwiseXor(b, k))};
        case 1: return ir.BitwiseOr(IR::U32{ir.ShiftLeftLogical(a, k)}, IR::U32{ir.ShiftRightLogical(b, ir.Imm32(32 - o.imm))});
        case 2: return IR::U32{ir.IAdd(ir.IMul(a, ir.Imm32(o.imm | 1u)), b)};
        case 3: return ir.BitwiseXor(a, IR::U32{ir.IAdd(b, k)});
        case 4: return IR::U32{ir.IAdd(ir.BitwiseAnd(a, k), ir.BitwiseOr(b, ir.Imm32(~o.imm)))};
        case 5: return IR::U32{ir.ISub(a, IR::U32{ir.ShiftRightLogical(b, k)})};
        case 6: return IR::U32{ir.IAdd(ir.BitFieldExtract(a, k, ir.Imm32(12u), false), b)};
        default: return IR::U32{ir.Select(ir.ILessThan(a, b, false), a, ir.BitwiseXor(b, k))};
        }
    }
    /// Local memory's word: the Private array's (EmitLoadLocal), or with Shape::storage the lane's slice of storage buffer 0 after
    /// the out words (a diagnostic form: the same program with its window in device memory)
    IR::U32 lload(IR::IREmitter& ir, const IR::U32& word) {
        if (!s.storage) return ir.LoadLocal(word);
        return IR::U32{append(*cur, IR::Opcode::LoadStorage32, {ir.Imm32(0u), slice_byte(ir, word)})};
    }
    void lstore(IR::IREmitter& ir, const IR::U32& word, const IR::U32& value) {
        if (!s.storage) return ir.WriteLocal(word, value);
        append(*cur, IR::Opcode::WriteStorage32, {ir.Imm32(0u), slice_byte(ir, word), value});
    }
    IR::U32 slice_byte(IR::IREmitter& ir, const IR::U32& word) {
        return IR::U32{ir.IAdd(slice, IR::U32{ir.ShiftLeftLogical(word, ir.Imm32(2u))})};
    }
    /// LDL's guarded word (load_store_local_shared.cpp LoadLocal); an immediate offset inside the window is the load alone
    IR::U32 load(IR::IREmitter& ir, const IR::U32& word, const IR::U32& offset) {
        if (offset.IsImmediate()) return offset.U32() < bytes ? lload(ir, word) : ir.Imm32(0u);
        return IR::U32{ir.Select(ir.ILessThan(offset, ir.Imm32(bytes), false), lload(ir, word), ir.Imm32(0u))};
    }
    void op(IR::IREmitter& ir, const Op& o, std::set<u8>& wrote) {
        const auto computed{[&] {   // (the offset register's value, then WordOffset)
            const IR::U32 offset{ir.IAdd(IR::U32{ir.ShiftLeftLogical(ir.BitwiseAnd(r[o.b], ir.Imm32(o.mask)), ir.Imm32(2u))},
                                         ir.Imm32(o.at * 4))};
            return offset;
        }};
        const auto sra{[&](const IR::U32& offset) { return IR::U32{ir.ShiftRightArithmetic(offset, ir.Imm32(2u))}; }};
        switch (o.k) {
        case K::Alu: r[o.d] = alu(ir, o); wrote.insert(o.d); break;
        case K::LoadC: r[o.d] = ir.BitwiseXor(r[o.d], load(ir, ir.Imm32(o.at), ir.Imm32(4 * o.at))); wrote.insert(o.d); break;
        case K::StoreC: lstore(ir, ir.Imm32(o.at), r[o.a]); break;
        case K::LoadD: {
            const IR::U32 offset{computed()};
            r[o.d] = ir.BitwiseXor(r[o.d], load(ir, sra(offset), offset));
            wrote.insert(o.d);
            break;
        }
        case K::StoreD: { const IR::U32 offset{computed()}; lstore(ir, sra(offset), r[o.a]); break; }
        case K::Sub8C: case K::Sub16C: {
            const u32 bits{o.k == K::Sub8C ? 8u : 16u};
            const IR::U32 word{ir.Imm32(o.at / 4)};
            const IR::U32 bit{ir.Imm32((o.at << 3) & (bits == 8 ? 24u : 16u))};
            lstore(ir, word, ir.BitFieldInsert(lload(ir, word), r[o.a], bit, ir.Imm32(bits)));
            break;
        }
        case K::Sub8D: case K::Sub16D: {
            const u32 bits{o.k == K::Sub8D ? 8u : 16u};
            const IR::U32 offset{ir.IAdd(computed(), ir.Imm32(o.extra))};
            const IR::U32 word{sra(offset)};
            const IR::U32 bit{ir.BitwiseAnd(IR::U32{ir.ShiftLeftLogical(offset, ir.Imm32(3u))}, ir.Imm32(bits == 8 ? 24u : 16u))};
            lstore(ir, word, ir.BitFieldInsert(lload(ir, word), r[o.a], bit, ir.Imm32(bits)));
            break;
        }
        case K::Load64C:
            r[o.d] = ir.BitwiseXor(r[o.d], load(ir, ir.Imm32(o.at), ir.Imm32(4 * o.at)));
            r[o.extra] = IR::U32{ir.IAdd(r[o.extra], load(ir, ir.Imm32(o.at + 1), ir.Imm32(4 * o.at + 4)))};
            wrote.insert(o.d), wrote.insert(static_cast<u8>(o.extra));
            break;
        case K::Store64C:
            lstore(ir, ir.Imm32(o.at), r[o.a]);
            lstore(ir, ir.Imm32(o.at + 1), r[o.extra]);
            break;
        }
    }

    void build(const std::vector<Step>& steps, u32* blocks, u32* phis) {
        f.program.stage = Stage::Compute;
        f.program.workgroup_size = {kLanes, 1, 1};
        f.program.local_memory_size = s.storage ? 0 : bytes;
        open();
        IR::U32 lane;
        {
            IR::IREmitter ir{*cur};
            lane = ir.LocalInvocationIdX();
            const IR::U32 lane1{ir.IAdd(lane, ir.Imm32(1u))};
            r.clear();
            for (u32 j = 0; j < s.regs; ++j)
                r.push_back(IR::U32{ir.IAdd(ir.IMul(lane1, ir.Imm32(0x9E3779B1u)), ir.Imm32(j * 0x85EBCA77u))});
            if (s.storage) slice = IR::U32{ir.IAdd(ir.IMul(lane, ir.Imm32(s.words * 4)), ir.Imm32(kLanes * kOut * 4))};
        }
        for (const Step& st : steps) {
            std::set<u8> wrote;
            if (!st.in_if) {
                IR::IREmitter ir{*cur};
                for (const Op& o : st.ops) op(ir, o, wrote);
                continue;
            }
            IR::Block* const before{cur};
            IR::U1 cond;
            {
                IR::IREmitter ir{*cur};
                cond = ir.INotEqual(ir.BitwiseAnd(r[st.cond_reg], ir.Imm32(1u << st.cond_bit)), ir.Imm32(0u));
            }
            IR::Block& body{f.block()};
            IR::Block& merge{f.block()};
            IR::AbstractSyntaxNode n{};
            n.type = IR::AbstractSyntaxNode::Type::If;
            n.data.if_node.cond = cond;
            n.data.if_node.body = &body;
            n.data.if_node.merge = &merge;
            f.program.syntax_list.push_back(n);
            order.push_back(&body);
            f.node(body);
            cur = &body;
            const std::vector<IR::U32> old{r};
            {
                IR::IREmitter ir{body};
                for (const Op& o : st.ops) op(ir, o, wrote);
            }
            IR::AbstractSyntaxNode e{};
            e.type = IR::AbstractSyntaxNode::Type::EndIf;
            e.data.end_if.merge = &merge;
            f.program.syntax_list.push_back(e);
            before->AddBranch(&body);
            before->AddBranch(&merge);
            body.AddBranch(&merge);
            order.push_back(&merge);
            f.node(merge);
            cur = &merge;
            for (const u8 reg : wrote) {
                IR::Inst* const phi{&*merge.PrependNewInst(merge.end(), IR::Opcode::Phi, {}, static_cast<u32>(IR::Type::U32))};
                phi->AddPhiOperand(before, old[reg]);
                phi->AddPhiOperand(&body, r[reg]);
                r[reg] = IR::U32{IR::Value{phi}};
                ++*phis;
            }
        }
        {
            IR::IREmitter ir{*cur};
            const IR::U32 out_base{ir.IMul(lane, ir.Imm32(kOut * 4))};
            for (u32 j = 0; j < kOut; ++j) {
                IR::U32 fold{ir.Imm32(0u)};
                bool first{true};
                for (u32 k = j; k < s.regs; k += kOut) fold = first ? r[k] : ir.BitwiseXor(fold, r[k]), first = false;
                const u32 w{out_word_index(s, j)};
                const IR::U32 v{ir.BitwiseXor(ir.BitwiseXor(fold, load(ir, ir.Imm32(w), ir.Imm32(4 * w))), ir.Imm32(kSalt))};
                append(*cur, IR::Opcode::WriteStorage32, {ir.Imm32(0u), ir.IAdd(out_base, ir.Imm32(4 * j)), v});
            }
            ir.Epilogue();
        }
        f.finish();
        f.program.blocks = order;
        f.program.post_order_blocks.assign(order.rbegin(), order.rend());
        *blocks = static_cast<u32>(order.size());
        TestEnvironment env{Stage::Compute, f.program.workgroup_size};
        Optimization::CollectShaderInfoPass(env, f.program);
        f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
    }
};

template <class P> void set_mac_flags(P& p) {
    if constexpr (requires(P& q) { q.zero_local_memory_by_loop = true; }) p.zero_local_memory_by_loop = true;
    if constexpr (requires(P& q) { q.bound_scope_nesting = true; }) p.bound_scope_nesting = true;
    if constexpr (requires(P& q) { q.search_tables_in_loops = true; }) p.search_tables_in_loops = true;
}

/// The Mac's profile (vk_shader.cpp make_profile on MoltenVK, M4 Max)
Profile mac_profile() {
    Profile p{renderer_profile()};
    p.emulate_null_descriptors = true;
    p.materialize_image_reads = true;
    p.bound_forwarded_depth = true;
    p.support_float32_atomic_add = true;
    set_mac_flags(p);
    return p;
}

/// The module's local memory counts: access chains into the largest Private array, and those at a non-constant index
struct Counts {
    u32 chains{}, computed{}, blocks{}, phis{};
};
Counts count(const std::vector<u32>& code) {
    Counts c;
    std::set<u32> constants;
    std::map<u32, u32> array_length;   // (OpTypeArray id -> its length constant's id)
    std::map<u32, u32> pointee;        // (OpTypePointer Private id -> pointee)
    std::map<u32, u32> private_vars;   // (Private OpVariable -> its pointer type)
    std::map<u32, u32> constant_value;
    std::vector<std::pair<u32, std::vector<u32>>> chains;   // (base, indexes)
    for (size_t at = 5; at < code.size();) {
        const u32 n{code[at] >> 16};
        const auto op{static_cast<spv::Op>(code[at] & 0xffff)};
        const u32* w{&code[at + 1]};
        switch (op) {
        case spv::Op::OpConstant: constants.insert(w[1]); constant_value[w[1]] = w[2]; break;
        case spv::Op::OpTypeArray: array_length[w[0]] = w[2]; break;
        case spv::Op::OpTypePointer: if (w[1] == static_cast<u32>(spv::StorageClassPrivate)) pointee[w[0]] = w[2]; break;
        case spv::Op::OpVariable: if (w[2] == static_cast<u32>(spv::StorageClassPrivate)) private_vars[w[1]] = w[0]; break;
        case spv::Op::OpAccessChain: chains.push_back({w[2], std::vector<u32>(w + 3, w + n - 1)}); break;
        case spv::Op::OpLabel: ++c.blocks; break;
        case spv::Op::OpPhi: ++c.phis; break;
        default: break;
        }
        at += n;
    }
    u32 largest{}, largest_len{};
    for (const auto& [var, ptr] : private_vars) {
        const auto pt{pointee.find(ptr)};
        if (pt == pointee.end()) continue;
        const auto arr{array_length.find(pt->second)};
        if (arr == array_length.end()) continue;
        const u32 len{constant_value[arr->second]};
        if (len > largest_len) largest = var, largest_len = len;
    }
    for (const auto& [base, idx] : chains) {
        if (base != largest || idx.empty()) continue;
        ++c.chains;
        c.computed += !constants.contains(idx[0]);
    }
    return c;
}

/// The module on the CPU, lane by lane: the out words
std::vector<u32> cpu_run(const std::vector<u32>& code, size_t scratch_words, size_t* steps) {
    const Module parsed{parse(code)};
    const u32 out{binding_named(parsed, "ssbo0")};
    if (out == ~0u) throw std::runtime_error("binding ssbo0 not found");
    spirv_run::Machine m{code};
    m.undefined_word = 0xa5c3e1f7u;   // (an undefined Private word: the zero loop must leave none)
    m.storage[out] = std::vector<u32>(kLanes * kOut + scratch_words, 0);
    m.push.assign(64, 0);
    for (u32 lane = 0; lane < kLanes; ++lane) m.RunEntry({0, 0, 0}, {lane, 0, 0});
    if (steps) *steps = m.steps;
    if (m.storage_writes_past) throw std::runtime_error("a storage write past the out buffer");
    return m.storage.at(out);
}

u32 parse_u32(const char* v) {
    return static_cast<u32>(std::strtoul(v, nullptr, 0));
}

}  // namespace gs
}  // namespace

int main(int argc, char** argv) {
    using namespace gs;
    if (argc < 2) {
        std::fprintf(stderr, "usage: giant_shape_ir <output stem> [--words N] [--bytes B] [--steps S] [--regs R] [--alu A] [--dyn P] "
                             "[--sub P] [--wide P] [--ifs P] [--window W] [--seed N] [--storage] [--no-run]\n");
        return 2;
    }
    const std::filesystem::path stem{argv[1]};
    Shape s;
    for (int i = 2; i < argc; ++i) {
        const std::string a{argv[i]};
        const auto next{[&]() -> const char* {
            if (i + 1 >= argc) throw std::runtime_error(a + " needs a value");
            return argv[++i];
        }};
        try {
            if (a == "--words") s.words = parse_u32(next());
            else if (a == "--bytes") s.bytes = parse_u32(next());
            else if (a == "--steps") s.steps = parse_u32(next());
            else if (a == "--regs") s.regs = parse_u32(next());
            else if (a == "--alu") s.alu = parse_u32(next());
            else if (a == "--dyn") s.dyn = parse_u32(next());
            else if (a == "--sub") s.sub = parse_u32(next());
            else if (a == "--wide") s.wide = parse_u32(next());
            else if (a == "--ifs") s.ifs = parse_u32(next());
            else if (a == "--window") s.window = parse_u32(next());
            else if (a == "--seed") s.seed = parse_u32(next());
            else if (a == "--no-run") s.run = false;
            else if (a == "--storage") s.storage = true;
            else throw std::runtime_error("unknown argument " + a);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
            return 2;
        }
    }
    try {
        if (s.words < 8 || s.regs < 8 || s.regs > 255 || (s.bytes && (s.bytes > s.words * 4 || s.bytes <= (s.words - 1) * 4)))
            throw std::runtime_error("a shape out of range (words >= 8, 8 <= regs <= 255, bytes within the last word)");
        Gen g{s};
        const std::vector<Step> steps{g.program()};
        Fixture f;
        Builder b{f, s};
        u32 blocks{}, phis{};
        b.build(steps, &blocks, &phis);
        Profile p{mac_profile()};
        if (s.storage) p.emulate_null_descriptors = false;
        const std::vector<u32> code{emit(f, p, {})};
        const Counts c{count(code)};
        u32 salts{};
        for (size_t i = 5; i < code.size(); ++i) salts += code[i] == kSalt;
        const std::vector<u32> want{model_out(s, steps)};
        std::string cpu{"not run"};
        size_t cpu_steps{};
        if (s.run) {
            const std::vector<u32> got{cpu_run(code, s.storage ? size_t{kLanes} * s.words : 0, &cpu_steps)};
            u32 differ{};
            for (size_t k = 0; k < want.size(); ++k) differ += got.at(k) != want[k];
            cpu = differ ? "differ " + std::to_string(differ) : "equal";
        }
        out_dir = stem.parent_path().empty() ? std::filesystem::path{"."} : stem.parent_path();
        std::filesystem::create_directories(out_dir);
        save(stem.filename().string(), code);
        {
            std::ofstream e(stem.string() + ".expected", std::ios::binary);
            e.write(reinterpret_cast<const char*>(want.data()), static_cast<std::streamsize>(want.size() * 4));
        }
        char json[1024];
        std::snprintf(json, sizeof json,
                      "{\"words\": %u, \"bytes\": %u, \"steps\": %u, \"regs\": %u, \"alu\": %u, \"dyn\": %u, \"sub\": %u, \"wide\": %u, "
                      "\"ifs\": %u, \"window\": %u, \"seed\": %u, \"module_words\": %zu, \"local_chains\": %u, "
                      "\"local_computed\": %u, \"blocks\": %u, \"phis\": %u, \"salt_words\": %u, \"cpu\": \"%s\", \"cpu_steps\": %zu, "
                      "\"storage\": %d, \"scratch_words\": %u}\n",
                      s.words, s.bytes ? s.bytes : s.words * 4, s.steps, s.regs, s.alu, s.dyn, s.sub, s.wide, s.ifs, s.window, s.seed,
                      code.size(), c.chains, c.computed, c.blocks, c.phis, salts, cpu.c_str(), cpu_steps,
                      s.storage ? 1 : 0, s.storage ? kLanes * s.words : 0u);
        std::ofstream(stem.string() + ".json") << json;
        std::printf("SHAPE stem=%s storage=%d module_words=%zu local_chains=%u local_computed=%u blocks=%u phis=%u salt_words=%u "
                    "cpu=%s cpu_steps=%zu\n", stem.filename().c_str(), s.storage ? 1 : 0, code.size(), c.chains,
                    c.computed, c.blocks, c.phis, salts, cpu.c_str(), cpu_steps);
        if (salts != 1 || (s.run && cpu != "equal")) return 1;
    } catch (const std::exception& e) {
        std::printf("FAIL %s\n", e.what());
        return 1;
    }
    return 0;
}
