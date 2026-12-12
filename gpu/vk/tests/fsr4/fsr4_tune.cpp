// AMD FSR 4's shader rewrites (gpu/vk/fsr4_tune.h, gpu/vk/spirv_unroll.h) on modules built as FSR 4's are (DXC: the
// gpu/vk/tests/fsr4/fsr4_tune fixtures with their HLSL) and on small synthetic modules for edge cases: the weight tables moved to the
// writable buffer's tail, every loop unrolled deterministically and folded, the output words bit-exact with the original's
// and an exact reference (spirv_vm.h runs them), each result valid (spirv-val); which entry points get 64 lanes; which
// bindings take the tail in.
#include "check.h"
#include "gpu/vk/fsr4_tune.h"
#include "gpu/vk/spirv_unroll.h"
#include "spirv_vm.h"
#include "std_all.h"
using spv_vm::Words;
namespace {
const Words W = {0x0A0B0C0D, 3, 0xFFFFFFF0, 77, 5, 0x12345678, 9, 1};   // (layer.hlsl's two tables)
const Words V = {11, 22, 33, 44};
const Words POST_W = {3, 5, 7, 11, 13, 17, 19, 23};                   // (postpass.hlsl's table)
const Words BEFORE = {111, 222};   // (what the tail held before: the tables go after it)
const uint32_t BASE = 1000;        // (the word where the tail starts in the buffer)
Words words_of(const std::string& bytes) {
    Words w(bytes.size() / 4);
    if (!w.empty()) std::memcpy(w.data(), bytes.data(), w.size() * 4);
    return w;
}
struct A {   // (trivial, no vector of its own: hundreds of I({...}) lists of these made this file the slowest to compile)
    uint32_t one;
    const uint32_t* p;   // (a Words argument: a temporary that lives to the end of the I(...) call; null: one word)
    size_t n;
    A(uint64_t x) : one(uint32_t(x)), p(nullptr), n(1) {}
    A(const Words& w) : one(0), p(w.data()), n(w.size()) {}
};
Words I(std::initializer_list<A> l) {
    Words out;
    for (const A& a : l)
        if (a.p) out.insert(out.end(), a.p, a.p + a.n);
        else out.push_back(a.one);
    out[0] = (uint32_t(out.size()) << 16) | out[0];
    return out;
}
Words S(const std::string& text) {
    std::string b = text + '\0';
    while (b.size() % 4) b += '\0';
    return words_of(b);
}
void cat(Words& w, const Words& more) { w.insert(w.end(), more.begin(), more.end()); }
Words spv_module(uint32_t bound, const Words& body) {
    Words w = {0x07230203, 0x00010300, 0, bound, 0};
    cat(w, body);
    return w;
}
bool valid(const Words& w) {
    TempDir dir;
    write_file(dir / "m.spv", w.data(), w.size() * 4);
    return spirv_valid(dir / "m.spv");
}
std::map<uint32_t, uint32_t> uint_constants(const Words& w) {
    std::set<uint32_t> t_uint;
    std::map<uint32_t, uint32_t> out;
    for (auto& i : spv_vm::instructions(w))
        if (i.op == 21 && i.w.size() >= 4 && i.w[2] == 32 && i.w[3] == 0) t_uint.insert(i.w[1]);
    for (auto& i : spv_vm::instructions(w))
        if (i.op == 43 && i.w.size() == 4 && t_uint.count(i.w[1])) out[i.w[2]] = i.w[3];
    return out;
}
int count_ops(const Words& w, uint32_t op) {
    int n = 0;
    for (auto& i : spv_vm::instructions(w)) n += i.op == op;
    return n;
}
int chains_into(const Words& w, uint32_t var) {
    int n = 0;
    for (auto& i : spv_vm::instructions(w)) n += i.op == 65 && i.w.size() > 3 && i.w[3] == var;
    return n;
}
int function_vars(const Words& w) {
    int n = 0;
    for (auto& i : spv_vm::instructions(w)) n += i.op == 59 && i.w.size() > 3 && i.w[3] == 7;
    return n;
}
int constant_composites(const Words& w) { return count_ops(w, 44); }
int loops(const Words& w) { return count_ops(w, 246); }
// (what the old driver's stdin_tune said of a module: entry, lane use, the tail rewrite, the unroll twice, a capped unroll)
struct Tuned {
    std::string entry;
    bool lane_dependent = false, moved = false;
    Words tail, moved_code;
    bool unrolled = false, det = false;
    int loops_before = 0, left = -1;
    Words unrolled_code;
    bool some = false;
    int left_small = -1;
    size_t size_small = 0, limit = 0;
};
Tuned tune(const Words& code, const Words& before = {}) {
    Tuned t;
    t.entry = fsr4_tune::entry_name(code.data(), code.size());
    t.lane_dependent = fsr4_tune::lane_dependent(code.data(), code.size());
    t.tail = before;
    t.moved = fsr4_tune::arrays_to_buffer(code.data(), code.size(), BASE + uint32_t(before.size()), t.moved_code, t.tail);
    if (!t.moved) t.moved_code.clear();
    Words un2;
    int left2 = -1;
    t.unrolled = spirv_unroll::unroll_all(code.data(), code.size(), t.unrolled_code, code.size() * 20, 64, &t.left);
    const bool unrolled2 = spirv_unroll::unroll_all(code.data(), code.size(), un2, code.size() * 20, 64, &left2);
    t.det = t.unrolled == unrolled2 && t.left == left2 && t.unrolled_code == un2;
    t.loops_before = loops(code);
    Words small;
    t.limit = code.size() + 64;
    t.some = spirv_unroll::unroll_all(code.data(), code.size(), small, t.limit, 64, &t.left_small);
    t.size_small = t.some ? small.size() : code.size();
    return t;
}
Words fixture(const char* name) { return words_of(read_repo_file(std::string("gpu/vk/tests/fsr4/fsr4_tune/") + name)); }
// Exact reference execution of gpu/vk/tests/fsr4/fsr4_tune/layer.hlsl for one invocation
Words layer_reference(Words scratch, const Words& init, uint32_t gid_x) {
    const uint32_t o = gid_x;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 2; j++)
            for (int k = 0; k < 3; k++)
                scratch[o] = scratch[o] + W[i * 2 + j] * scratch[gid_x + k + 64] + init[k] + V[(k + i) & 3];
    return scratch;
}
// Exact reference execution of gpu/vk/tests/fsr4/fsr4_tune/postpass.hlsl for one invocation
Words postpass_reference(const Words& in, Words scratch, uint32_t width, uint32_t gid_x) {
    for (uint32_t y = 0; y < 2; y++) {
        const uint32_t x = gid_x + y;
        if (x >= width) continue;
        uint32_t sum0 = 0, sum1 = 1;
        for (uint32_t i = 0; i < 4; i++) {
            const uint32_t v = in[x + i];
            sum0 = sum0 + v * POST_W[y * 4 + i];
            sum1 = sum1 ^ (v + POST_W[i]);
        }
        scratch[gid_x * 2 + y] = sum0 + sum1;
    }
    return scratch;
}
Words prefix(const Words& w, size_t n) { return Words(w.begin(), w.begin() + std::min(n, w.size())); }
// Minimal valid Vulkan 1.3 SPIR-V modules exercising review findings L1-L5, L8-L10 and R1-R10
Words preamble(uint32_t fn_id, uint32_t buf_id, uint32_t rta_id, uint32_t sb_struct_id, const Words& extra_debug = {},
               const Words& extra_decor = {}) {
    Words w;
    cat(w, I({17, 1}));                         // OpCapability Shader
    cat(w, I({14, 0, 1}));                      // OpMemoryModel Logical GLSL450
    cat(w, I({15, 5, fn_id, S("main")}));       // OpEntryPoint GLCompute
    cat(w, I({16, fn_id, 17, 1, 1, 1}));        // OpExecutionMode LocalSize 1 1 1
    cat(w, extra_debug);
    cat(w, I({71, rta_id, 6, 4}));              // ArrayStride 4
    cat(w, I({72, sb_struct_id, 0, 35, 0}));    // Member Offset 0
    cat(w, I({71, sb_struct_id, 2}));           // Block
    cat(w, I({71, buf_id, 34, 0}));             // DescriptorSet 0
    cat(w, I({71, buf_id, 33, 0}));             // Binding 0
    cat(w, extra_decor);
    return w;
}
// Fixed ids 1..16: 1 void, 2 fn type, 3 bool, 4 uint, 5 rta, 6 sb struct, 7 ptr sb struct, 8 ptr sb uint, 9 ptr fn uint,
// 10 buf, 11..15 the uints 0..4, 16 the function
Words base_types() {
    Words w;
    for (const Words& i : {I({19, 1}), I({33, 2, 1}), I({20, 3}), I({21, 4, 32, 0}), I({29, 5, 4}), I({30, 6, 5}),
                           I({32, 7, 12, 6}), I({32, 8, 12, 4}), I({32, 9, 7, 4}), I({43, 4, 11, 0}), I({43, 4, 12, 1}),
                           I({43, 4, 13, 2}), I({43, 4, 14, 3}), I({43, 4, 15, 4}), I({59, 7, 10, 12})})
        cat(w, i);
    return w;
}
std::map<std::string, Words> synthetic() {
    std::map<std::string, Words> cases;
    Words w;
    // L1: mixed vector+scalar OpCompositeConstruct (v4uint from v2uint + uint + uint) inside a 2-iter loop
    w = preamble(16, 10, 5, 6); cat(w, base_types());
    cat(w, I({23, 20, 4, 2}));  // %20 = v2uint
    cat(w, I({23, 21, 4, 4}));  // %21 = v4uint
    cat(w, I({32, 22, 7, 21}));  // %22 = ptr Function v4uint
    cat(w, I({43, 4, 23, 20}));  // %23 = 20u
    cat(w, I({43, 4, 24, 30}));  // %24 = 30u
    cat(w, I({43, 4, 25, 40}));  // %25 = 40u
    cat(w, I({54, 1, 16, 0, 2}));  // OpFunction
    cat(w, I({248, 30}));  // entry
    cat(w, I({59, 22, 31, 7}));  // %31 = Function v4uint
    cat(w, I({65, 8, 32, 10, 11, 11}));  // &buf[0]
    cat(w, I({61, 4, 33, 32}));  // %33 = buf[0]
    cat(w, I({249, 34}));
    cat(w, I({248, 34}));  // header
    cat(w, I({245, 4, 35, 11, 30, 36, 37}));
    cat(w, I({176, 3, 38, 35, 13}));  // i < 2
    cat(w, I({246, 39, 37, 0}));
    cat(w, I({250, 38, 37, 39}));
    cat(w, I({248, 37}));  // body/cont
    cat(w, I({80, 20, 40, 33, 23}));  // v2uint(buf[0], 20)
    cat(w, I({80, 21, 41, 40, 24, 25}));  // v4uint(v2, 30, 40) -> MIXED vector + scalars!
    cat(w, I({62, 31, 41}));  // store to Function v4uint
    cat(w, I({61, 21, 42, 31}));  // load Function v4uint
    cat(w, I({81, 4, 43, 42, 0}));
    cat(w, I({81, 4, 44, 42, 1}));
    cat(w, I({81, 4, 45, 42, 2}));
    cat(w, I({81, 4, 46, 42, 3}));
    cat(w, I({132, 4, 47, 35, 15}));  // base = i * 4
    cat(w, I({128, 4, 48, 47, 12}));  // +1
    cat(w, I({128, 4, 49, 47, 13}));  // +2
    cat(w, I({128, 4, 50, 47, 14}));  // +3
    cat(w, I({65, 8, 51, 10, 11, 47}));
    cat(w, I({62, 51, 43}));
    cat(w, I({65, 8, 52, 10, 11, 48}));
    cat(w, I({62, 52, 44}));
    cat(w, I({65, 8, 53, 10, 11, 49}));
    cat(w, I({62, 53, 45}));
    cat(w, I({65, 8, 54, 10, 11, 50}));
    cat(w, I({62, 54, 46}));
    cat(w, I({128, 4, 36, 35, 12}));
    cat(w, I({249, 34}));
    cat(w, I({248, 39}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["L1_mixed_vec_construct"] = spv_module(60, w);
    // L2a: OpDecorate RelaxedPrecision on an instruction inside a counted loop -> must refuse unrolling (left == 1)
    w = preamble(16, 10, 5, 6, {}, I({71, 40, 0})); cat(w, base_types());
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({249, 31}));
    cat(w, I({248, 31}));
    cat(w, I({245, 4, 32, 11, 30, 33, 34}));
    cat(w, I({176, 3, 35, 32, 13}));
    cat(w, I({246, 36, 34, 0}));
    cat(w, I({250, 35, 34, 36}));
    cat(w, I({248, 34}));
    cat(w, I({128, 4, 40, 32, 12}));  // decorated %40
    cat(w, I({65, 8, 41, 10, 11, 32}));
    cat(w, I({62, 41, 40}));
    cat(w, I({128, 4, 33, 32, 12}));
    cat(w, I({249, 31}));
    cat(w, I({248, 36}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["L2a_decorated_loop"] = spv_module(50, w);
    // L2b: OpDecorate RelaxedPrecision on a Function-array load outside loop -> load must not be forwarded/deleted
    w = preamble(16, 10, 5, 6, {}, I({71, 34, 0})); cat(w, base_types());
    cat(w, I({28, 20, 4, 13}));  // uint[2]
    cat(w, I({32, 21, 7, 20}));  // ptr Function uint[2]
    cat(w, I({43, 4, 22, 111}));
    cat(w, I({43, 4, 23, 222}));
    cat(w, I({44, 20, 24, 22, 23}));
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({59, 21, 31, 7}));
    cat(w, I({62, 31, 24}));
    cat(w, I({65, 9, 33, 31, 11}));
    cat(w, I({61, 4, 34, 33}));  // decorated load %34
    cat(w, I({249, 35}));
    cat(w, I({248, 35}));
    cat(w, I({245, 4, 36, 11, 30, 37, 38}));
    cat(w, I({176, 3, 39, 36, 13}));
    cat(w, I({246, 40, 38, 0}));
    cat(w, I({250, 39, 38, 40}));
    cat(w, I({248, 38}));
    cat(w, I({128, 4, 41, 34, 36}));
    cat(w, I({65, 8, 42, 10, 11, 36}));
    cat(w, I({62, 42, 41}));
    cat(w, I({128, 4, 37, 36, 12}));
    cat(w, I({249, 35}));
    cat(w, I({248, 40}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["L2b_decorated_load"] = spv_module(50, w);
    // L3: OpName on a forwarded Function-array load outside loop -> OpName stripped cleanly so spirv-val passes
    w = preamble(16, 10, 5, 6, I({5, 34, S("named_load")})); cat(w, base_types());
    cat(w, I({28, 20, 4, 13}));
    cat(w, I({32, 21, 7, 20}));
    cat(w, I({43, 4, 22, 111}));
    cat(w, I({43, 4, 23, 222}));
    cat(w, I({44, 20, 24, 22, 23}));
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({59, 21, 31, 7}));
    cat(w, I({62, 31, 24}));
    cat(w, I({65, 9, 33, 31, 12}));
    cat(w, I({61, 4, 34, 33}));  // named load %34 (forwarded to 222 and removed)
    cat(w, I({249, 35}));
    cat(w, I({248, 35}));
    cat(w, I({245, 4, 36, 11, 30, 37, 38}));
    cat(w, I({176, 3, 39, 36, 13}));
    cat(w, I({246, 40, 38, 0}));
    cat(w, I({250, 39, 38, 40}));
    cat(w, I({248, 38}));
    cat(w, I({128, 4, 41, 34, 36}));
    cat(w, I({65, 8, 42, 10, 11, 36}));
    cat(w, I({62, 42, 41}));
    cat(w, I({128, 4, 37, 36, 12}));
    cat(w, I({249, 35}));
    cat(w, I({248, 40}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["L3_named_forwarded_load"] = spv_module(50, w);
    // L4: OpTypeInt 32 1 (%20 = signed int) declared AFTER the last OpConstant, used by OpBitcast inside loop
    w = preamble(16, 10, 5, 6); cat(w, base_types());
    cat(w, I({21, 20, 32, 1}));  // %20 = int (AFTER all OpConstants 11..15!)
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({249, 31}));
    cat(w, I({248, 31}));
    cat(w, I({245, 4, 32, 11, 30, 33, 34}));
    cat(w, I({176, 3, 35, 32, 13}));
    cat(w, I({246, 36, 34, 0}));
    cat(w, I({250, 35, 34, 36}));
    cat(w, I({248, 34}));
    cat(w, I({124, 20, 40, 32}));  // OpBitcast %int %i -> folds to OpConstant %20!
    cat(w, I({124, 4, 41, 40}));  // OpBitcast %uint %40
    cat(w, I({65, 8, 42, 10, 11, 32}));
    cat(w, I({62, 42, 41}));
    cat(w, I({128, 4, 33, 32, 12}));
    cat(w, I({249, 31}));
    cat(w, I({248, 36}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["L4_type_after_last_const"] = spv_module(50, w);
    // L5: qualified OpStore (Aligned 4) to a write-only Function variable -> must NOT delete variable leaving dangling store
    w = preamble(16, 10, 5, 6); cat(w, base_types());
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({59, 9, 31, 7}));  // Function uint %31
    cat(w, I({249, 32}));
    cat(w, I({248, 32}));
    cat(w, I({245, 4, 33, 11, 30, 34, 35}));
    cat(w, I({176, 3, 36, 33, 13}));
    cat(w, I({246, 37, 35, 0}));
    cat(w, I({250, 36, 35, 37}));
    cat(w, I({248, 35}));
    cat(w, I({62, 31, 33, 2, 4}));  // OpStore %31 %33 Aligned 4
    cat(w, I({65, 8, 38, 10, 11, 33}));
    cat(w, I({62, 38, 33}));
    cat(w, I({128, 4, 34, 33, 12}));
    cat(w, I({249, 32}));
    cat(w, I({248, 37}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["L5_aligned_store"] = spv_module(50, w);
    // L8: nested continue inside a selection arm that does work before continuing -> must refuse unrolling (left == 1)
    w = preamble(16, 10, 5, 6); cat(w, base_types());
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({65, 8, 31, 10, 11, 11}));
    cat(w, I({61, 4, 32, 31}));  // %32 = buf[0]
    cat(w, I({249, 33}));
    cat(w, I({248, 33}));  // header
    cat(w, I({245, 4, 34, 11, 30, 35, 36}));
    cat(w, I({176, 3, 37, 34, 13}));
    cat(w, I({246, 38, 36, 0}));
    cat(w, I({250, 37, 39, 38}));
    cat(w, I({248, 39}));  // body
    cat(w, I({171, 3, 40, 32, 11}));  // buf[0] != 0
    cat(w, I({247, 41, 0}));  // outer OpSelectionMerge %41
    cat(w, I({250, 40, 42, 41}));
    cat(w, I({248, 42}));  // selection arm: does a store AND branches directly to %cont (%36)!
    cat(w, I({65, 8, 43, 10, 11, 12}));
    cat(w, I({62, 43, 34}));
    cat(w, I({249, 36}));  // non-trivial continue block inside selection
    cat(w, I({248, 41}));  // selection merge
    cat(w, I({249, 36}));
    cat(w, I({248, 36}));  // continue block
    cat(w, I({128, 4, 35, 34, 12}));
    cat(w, I({249, 33}));
    cat(w, I({248, 38}));  // loop merge
    cat(w, I({253}));
    cat(w, I({56}));
    cases["L8_non_trivial_continue"] = spv_module(55, w);
    // L9: OpLine immediately before an OpPhi in the loop merge block -> must refuse unrolling (left == 1)
    w = preamble(16, 10, 5, 6, I({7, 25, S("test.hlsl")})); cat(w, base_types());
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({249, 31}));
    cat(w, I({248, 31}));
    cat(w, I({245, 4, 32, 11, 30, 33, 34}));
    cat(w, I({176, 3, 35, 32, 13}));
    cat(w, I({246, 36, 34, 0}));
    cat(w, I({250, 35, 34, 36}));
    cat(w, I({248, 34}));
    cat(w, I({128, 4, 33, 32, 12}));
    cat(w, I({249, 31}));
    cat(w, I({248, 36}));  // merge block with OpLine before OpPhi!
    cat(w, I({8, 25, 10, 1}));  // OpLine
    cat(w, I({245, 4, 37, 32, 31}));  // OpPhi %37 (%32 from %31)
    cat(w, I({65, 8, 38, 10, 11, 11}));
    cat(w, I({62, 38, 37}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["L9_opline_before_merge_phi"] = spv_module(50, w);
    // L10: malformed 1-word OpConstantTrue -> must fail safely without out-of-bounds read
    cases["L10_malformed_truncated"] = spv_module(10, I({41}));
    // R1 (Review 2085): store asuint(float2(a, b)) to Function v2uint p, load p[0], then overwrite p in the same block.
    // Dead-store elimination must remove the first OpStore, NEVER the scalar OpBitcast emitted before it.
    w = preamble(16, 10, 5, 6); cat(w, base_types());
    cat(w, I({22, 20, 32}));  // %20 = float
    cat(w, I({23, 21, 20, 2}));  // %21 = v2float
    cat(w, I({23, 22, 4, 2}));  // %22 = v2uint
    cat(w, I({32, 23, 7, 22}));  // %23 = ptr Function v2uint
    cat(w, I({43, 4, 24, 5}));  // %24 = 5u
    cat(w, I({43, 4, 25, 6}));  // %25 = 6u
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({59, 23, 31, 7}));  // %31 = Function v2uint p
    cat(w, I({65, 8, 32, 10, 11, 11}));  // &buf[0]
    cat(w, I({61, 4, 33, 32}));  // %33 = buf[0]
    cat(w, I({65, 8, 34, 10, 11, 12}));  // &buf[1]
    cat(w, I({61, 4, 35, 34}));  // %35 = buf[1]
    cat(w, I({65, 8, 36, 10, 11, 13}));  // &buf[2]
    cat(w, I({61, 4, 37, 36}));  // %37 = buf[2]
    cat(w, I({65, 8, 38, 10, 11, 14}));  // &buf[3]
    cat(w, I({61, 4, 39, 38}));  // %39 = buf[3]
    cat(w, I({249, 40}));
    cat(w, I({248, 40}));  // header
    cat(w, I({245, 4, 41, 11, 30, 42, 43}));
    cat(w, I({176, 3, 44, 41, 13}));  // i < 2
    cat(w, I({246, 45, 43, 0}));
    cat(w, I({250, 44, 43, 45}));
    cat(w, I({248, 43}));  // body/cont
    cat(w, I({124, 20, 46, 33}));  // %46 = bitcast float buf[0]
    cat(w, I({124, 20, 47, 35}));  // %47 = bitcast float buf[1]
    cat(w, I({80, 21, 48, 46, 47}));  // %48 = v2float(%46, %47)
    cat(w, I({124, 22, 49, 48}));  // %49 = bitcast v2uint %48
    cat(w, I({62, 31, 49}));  // 1st store to p (triggers scalar OpBitcast unpacking!)
    cat(w, I({65, 9, 50, 31, 11}));  // &p[0]
    cat(w, I({61, 4, 51, 50}));  // %51 = p[0] (forwarded to unpacked OpBitcast!)
    cat(w, I({80, 22, 52, 37, 39}));  // %52 = v2uint(buf[2], buf[3])
    cat(w, I({62, 31, 52}));  // 2nd store to p (overwrites p -> marks 1st store dead!)
    cat(w, I({65, 9, 53, 31, 12}));  // &p[1]
    cat(w, I({61, 4, 54, 53}));  // %54 = p[1]
    cat(w, I({128, 4, 55, 15, 41}));  // 4 + i
    cat(w, I({128, 4, 56, 25, 41}));  // 6 + i
    cat(w, I({65, 8, 57, 10, 11, 55}));
    cat(w, I({62, 57, 51}));  // buf[4 + i] = p_old[0]
    cat(w, I({65, 8, 58, 10, 11, 56}));
    cat(w, I({62, 58, 54}));  // buf[6 + i] = p_new[1]
    cat(w, I({128, 4, 42, 41, 12}));
    cat(w, I({249, 40}));
    cat(w, I({248, 45}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["R1_bitcast_overwrite_dead_store"] = spv_module(65, w);
    // R2 (Review 2085): OpISub (opcode 130) constant folding inside a 2-iter counted loop
    w = preamble(16, 10, 5, 6); cat(w, base_types());
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({249, 31}));
    cat(w, I({248, 31}));
    cat(w, I({245, 4, 32, 11, 30, 33, 34}));
    cat(w, I({176, 3, 35, 32, 13}));
    cat(w, I({246, 36, 34, 0}));
    cat(w, I({250, 35, 34, 36}));
    cat(w, I({248, 34}));
    cat(w, I({130, 4, 40, 15, 32}));  // OpISub: 4 - i -> folds to 4, 3
    cat(w, I({65, 8, 41, 10, 11, 32}));
    cat(w, I({62, 41, 40}));
    cat(w, I({128, 4, 33, 32, 12}));
    cat(w, I({249, 31}));
    cat(w, I({248, 36}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["R2_isub_const_fold"] = spv_module(50, w);
    // R3: dead-at-runtime branch computes OpISub 0 - 1 = -1 and uses it in OpAccessChain into a fixed-size array.
    // Folding must NOT substitute negative constant -1 into OpAccessChain (spirv-val forbids negative array indices).
    w = preamble(16, 10, 5, 6); cat(w, base_types());
    cat(w, I({21, 20, 32, 1}));  // %20 = signed int
    cat(w, I({43, 20, 21, 0}));  // %21 = int 0
    cat(w, I({43, 20, 22, 1}));  // %22 = int 1
    cat(w, I({43, 20, 23, 2}));  // %23 = int 2
    cat(w, I({28, 24, 4, 13}));  // %24 = uint[2]
    cat(w, I({32, 25, 7, 24}));  // %25 = ptr Function uint[2]
    cat(w, I({43, 4, 26, 101}));
    cat(w, I({43, 4, 27, 202}));
    cat(w, I({44, 24, 28, 26, 27}));
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({59, 25, 31, 7}));
    cat(w, I({62, 31, 28}));
    cat(w, I({249, 32}));
    cat(w, I({248, 32}));  // header: for (int i = 0; i < 2; i++)
    cat(w, I({245, 20, 33, 21, 30, 34, 35}));
    cat(w, I({177, 3, 36, 33, 23}));  // OpSLessThan i < 2
    cat(w, I({246, 37, 35, 0}));
    cat(w, I({250, 36, 38, 37}));
    cat(w, I({248, 38}));  // body: if (i != 0) buf[0] = arr[i - 1]
    cat(w, I({171, 3, 39, 33, 21}));  // i != 0
    cat(w, I({247, 40, 0}));
    cat(w, I({250, 39, 41, 40}));
    cat(w, I({248, 41}));
    cat(w, I({130, 20, 42, 33, 22}));  // OpISub: i - 1 (becomes -1 on untaken iter 0!)
    cat(w, I({65, 9, 43, 31, 42}));  // OpAccessChain arr[i - 1]
    cat(w, I({61, 4, 44, 43}));
    cat(w, I({65, 8, 45, 10, 11, 11}));
    cat(w, I({62, 45, 44}));
    cat(w, I({249, 40}));
    cat(w, I({248, 40}));
    cat(w, I({249, 35}));
    cat(w, I({248, 35}));
    cat(w, I({128, 20, 34, 33, 22}));
    cat(w, I({249, 32}));
    cat(w, I({248, 37}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["R3_oob_access_chain_index"] = spv_module(55, w);
    // R4: OpLine between two Function OpVariables in entry block + constant-array store inside loop -> hoist must place
    // the hoisted OpStore AFTER all Function OpVariables (spirv-val forbids OpStore before OpVariable).
    w = preamble(16, 10, 5, 6, I({7, 25, S("test.hlsl")})); cat(w, base_types());
    cat(w, I({28, 20, 4, 13}));  // %20 = uint[2]
    cat(w, I({32, 21, 7, 20}));  // %21 = ptr Function uint[2]
    cat(w, I({43, 4, 22, 303}));
    cat(w, I({43, 4, 23, 404}));
    cat(w, I({44, 20, 24, 22, 23}));  // %24 = {303, 404}
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({59, 21, 31, 7}));  // %31 = Function uint[2]
    cat(w, I({8, 25, 12, 1}));  // OpLine between OpVariables!
    cat(w, I({59, 9, 32, 7}));  // %32 = Function uint (after OpLine!)
    cat(w, I({62, 32, 11}));  // store 0 to %32
    cat(w, I({249, 33}));
    cat(w, I({248, 33}));  // header: for (uint i = 0; i < 2; i++)
    cat(w, I({245, 4, 34, 11, 30, 35, 36}));
    cat(w, I({176, 3, 37, 34, 13}));
    cat(w, I({246, 38, 36, 0}));
    cat(w, I({250, 37, 36, 38}));
    cat(w, I({248, 36}));
    cat(w, I({62, 31, 24}));  // constant-array store inside loop (triggers hoisting!)
    cat(w, I({65, 9, 39, 31, 34}));
    cat(w, I({61, 4, 40, 39}));
    cat(w, I({61, 4, 41, 32}));
    cat(w, I({128, 4, 42, 40, 41}));
    cat(w, I({65, 8, 43, 10, 11, 34}));
    cat(w, I({62, 43, 42}));
    cat(w, I({128, 4, 35, 34, 12}));
    cat(w, I({249, 33}));
    cat(w, I({248, 38}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["R4_hoist_var_with_opline"] = spv_module(50, w);
    // R5: store -1 into a local Function int variable, load it, and use it in OpAccessChain in a dead-at-runtime branch ->
    // forward_function_allocas must NOT forward-substitute -1 into OpAccessChain (spirv-val rejects negative indices).
    w = preamble(16, 10, 5, 6); cat(w, base_types());
    cat(w, I({21, 20, 32, 1}));  // %20 = signed int
    cat(w, I({32, 21, 7, 20}));  // %21 = ptr Function int
    cat(w, I({43, 20, 22, 0xFFFFFFFF}));  // %22 = int -1
    cat(w, I({43, 20, 23, 0}));  // %23 = int 0
    cat(w, I({28, 24, 4, 13}));  // %24 = uint[2]
    cat(w, I({32, 25, 7, 24}));  // %25 = ptr Function uint[2]
    cat(w, I({43, 4, 26, 505}));
    cat(w, I({43, 4, 27, 606}));
    cat(w, I({44, 24, 28, 26, 27}));
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({59, 25, 31, 7}));  // %31 = Function uint[2]
    cat(w, I({59, 21, 32, 7}));  // %32 = Function int idx_var
    cat(w, I({62, 31, 28}));
    cat(w, I({249, 33}));
    cat(w, I({248, 33}));  // header: for (uint i = 0; i < 2; i++)
    cat(w, I({245, 4, 34, 11, 30, 35, 36}));
    cat(w, I({176, 3, 37, 34, 13}));
    cat(w, I({246, 38, 36, 0}));
    cat(w, I({250, 37, 39, 38}));
    cat(w, I({248, 39}));  // body: if (i != 0) { idx_var = 0; } else { idx_var = -1; }
    cat(w, I({171, 3, 40, 34, 11}));  // i != 0
    cat(w, I({247, 41, 0}));
    cat(w, I({250, 40, 42, 41}));
    cat(w, I({248, 42}));  // taken only on i==1; inside, store -1 then load in dead sub-branch
    cat(w, I({62, 32, 22}));  // idx_var = -1
    cat(w, I({61, 20, 43, 32}));  // %43 = load idx_var (would forward to -1!)
    cat(w, I({170, 3, 44, 34, 11}));  // i == 0 (always false inside i != 0!)
    cat(w, I({247, 45, 0}));
    cat(w, I({250, 44, 46, 45}));
    cat(w, I({248, 46}));
    cat(w, I({65, 9, 47, 31, 43}));  // OpAccessChain arr[%43] -> must NOT become arr[-1]!
    cat(w, I({61, 4, 48, 47}));
    cat(w, I({65, 8, 49, 10, 11, 11}));
    cat(w, I({62, 49, 48}));
    cat(w, I({249, 45}));
    cat(w, I({248, 45}));
    cat(w, I({65, 9, 50, 31, 23}));  // arr[0] = 505
    cat(w, I({61, 4, 51, 50}));
    cat(w, I({65, 8, 52, 10, 11, 11}));
    cat(w, I({62, 52, 51}));
    cat(w, I({249, 41}));
    cat(w, I({248, 41}));
    cat(w, I({249, 36}));
    cat(w, I({248, 36}));
    cat(w, I({128, 4, 35, 34, 12}));
    cat(w, I({249, 33}));
    cat(w, I({248, 38}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["R5_forward_neg_access_chain"] = spv_module(60, w);
    // R6: 4-word 0-index OpAccessChain aliasing a Function variable -> find_non_escaping_fvars must treat it as escaping
    // so DCE/forwarding does not delete stores or the variable.
    w = preamble(16, 10, 5, 6); cat(w, base_types());
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({59, 9, 31, 7}));  // %31 = Function uint
    cat(w, I({65, 9, 32, 31}));  // 4-word 0-index OpAccessChain %32 = %31!
    cat(w, I({62, 31, 15}));  // store 4 into %31
    cat(w, I({249, 33}));
    cat(w, I({248, 33}));
    cat(w, I({245, 4, 34, 11, 30, 35, 36}));
    cat(w, I({176, 3, 37, 34, 13}));
    cat(w, I({246, 38, 36, 0}));
    cat(w, I({250, 37, 36, 38}));
    cat(w, I({248, 36}));
    cat(w, I({61, 4, 39, 32}));  // load through 0-index alias %32
    cat(w, I({128, 4, 40, 39, 34}));
    cat(w, I({65, 8, 41, 10, 11, 34}));
    cat(w, I({62, 41, 40}));
    cat(w, I({128, 4, 35, 34, 12}));
    cat(w, I({249, 33}));
    cat(w, I({248, 38}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["R6_zero_index_access_chain"] = spv_module(50, w);
    // R7: a header phi fed by the loop's own test (flag = phi(false, i < 2)), read in the body. The test is not cloned, so
    // a copy would branch on an id nothing defines -> must refuse unrolling (left == 1)
    w = preamble(16, 10, 5, 6); cat(w, base_types());
    cat(w, I({42, 3, 20}));  // %20 = false
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({249, 31}));
    cat(w, I({248, 31}));  // header
    cat(w, I({245, 4, 32, 11, 30, 33, 34}));  // i
    cat(w, I({245, 3, 35, 20, 30, 36, 34}));  // flag = phi(false from entry, %36 the test from the continue block)
    cat(w, I({176, 3, 36, 32, 13}));  // i < 2
    cat(w, I({246, 37, 34, 0}));
    cat(w, I({250, 36, 38, 37}));
    cat(w, I({248, 38}));  // body: if (flag) buf[i] = 4
    cat(w, I({247, 39, 0}));
    cat(w, I({250, 35, 40, 39}));
    cat(w, I({248, 40}));
    cat(w, I({65, 8, 41, 10, 11, 32}));
    cat(w, I({62, 41, 15}));
    cat(w, I({249, 39}));
    cat(w, I({248, 39}));
    cat(w, I({249, 34}));
    cat(w, I({248, 34}));  // continue block
    cat(w, I({128, 4, 33, 32, 12}));
    cat(w, I({249, 31}));
    cat(w, I({248, 37}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["R7_phi_fed_by_loop_test"] = spv_module(50, w);
    // R8: for (uint i = 0; i < 4; i++) if (i < 2) buf[i] = arr[i]; over uint arr[2]. Unrolled, copies 2 and 3 would hold
    // arr[2] and arr[3] as constant indices in a branch never taken -> must refuse unrolling (left == 1)
    w = preamble(16, 10, 5, 6); cat(w, base_types());
    cat(w, I({28, 24, 4, 13}));  // %24 = uint[2]
    cat(w, I({32, 25, 7, 24}));  // %25 = ptr Function uint[2]
    cat(w, I({43, 4, 26, 101}));
    cat(w, I({43, 4, 27, 202}));
    cat(w, I({44, 24, 28, 26, 27}));
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({59, 25, 31, 7}));
    cat(w, I({62, 31, 28}));
    cat(w, I({249, 32}));
    cat(w, I({248, 32}));  // header
    cat(w, I({245, 4, 33, 11, 30, 34, 35}));
    cat(w, I({176, 3, 36, 33, 15}));  // i < 4
    cat(w, I({246, 37, 35, 0}));
    cat(w, I({250, 36, 38, 37}));
    cat(w, I({248, 38}));
    cat(w, I({176, 3, 39, 33, 13}));  // i < 2
    cat(w, I({247, 40, 0}));
    cat(w, I({250, 39, 41, 40}));
    cat(w, I({248, 41}));
    cat(w, I({65, 9, 43, 31, 33}));  // arr[i]
    cat(w, I({61, 4, 44, 43}));
    cat(w, I({65, 8, 45, 10, 11, 33}));
    cat(w, I({62, 45, 44}));
    cat(w, I({249, 40}));
    cat(w, I({248, 40}));
    cat(w, I({249, 35}));
    cat(w, I({248, 35}));
    cat(w, I({128, 4, 34, 33, 12}));
    cat(w, I({249, 32}));
    cat(w, I({248, 37}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["R8_counter_index_past_array"] = spv_module(50, w);
    // R9: a constant composite no instruction reads, decorated BuiltIn WorkgroupSize -> DCE must keep it and its decoration
    w = preamble(16, 10, 5, 6, {}, I({71, 21, 11, 25})); cat(w, base_types());
    cat(w, I({23, 20, 4, 3}));  // %20 = uvec3
    cat(w, I({44, 20, 21, 12, 12, 12}));  // %21 = (1, 1, 1)
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({249, 33}));
    cat(w, I({248, 33}));
    cat(w, I({245, 4, 34, 11, 30, 35, 36}));
    cat(w, I({176, 3, 37, 34, 13}));
    cat(w, I({246, 38, 36, 0}));
    cat(w, I({250, 37, 36, 38}));
    cat(w, I({248, 36}));
    cat(w, I({128, 4, 40, 34, 15}));  // i + 4
    cat(w, I({65, 8, 41, 10, 11, 34}));
    cat(w, I({62, 41, 40}));  // buf[i] = i + 4
    cat(w, I({128, 4, 35, 34, 12}));
    cat(w, I({249, 33}));
    cat(w, I({248, 38}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["R9_decorated_unused_composite"] = spv_module(50, w);
    // R10: loop A (i = 5, 6) is refused late, after the constant 6 was made for its copies: past it, a branch never taken
    // reads arr[i] over uint arr[2], and i is 7 there. Loop B needs the same 6: it must get a constant the module defines,
    // not the id A's refused attempt gave back -> A stays rolled (left == 1), B unrolls, the output is valid
    w = preamble(16, 10, 5, 6); cat(w, base_types());
    cat(w, I({43, 4, 20, 5}));
    cat(w, I({43, 4, 21, 7}));
    cat(w, I({43, 4, 22, 12345}));
    cat(w, I({28, 24, 4, 13}));  // %24 = uint[2]
    cat(w, I({32, 25, 7, 24}));
    cat(w, I({43, 4, 26, 101}));
    cat(w, I({43, 4, 27, 202}));
    cat(w, I({44, 24, 28, 26, 27}));
    cat(w, I({54, 1, 16, 0, 2}));
    cat(w, I({248, 30}));
    cat(w, I({59, 25, 31, 7}));
    cat(w, I({62, 31, 28}));
    cat(w, I({65, 8, 29, 10, 11, 11}));
    cat(w, I({61, 4, 46, 29}));  // %46 = buf[0]
    cat(w, I({249, 32}));
    cat(w, I({248, 32}));  // loop A: for (i = 5; i < 7; i++) buf[1] = i
    cat(w, I({245, 4, 33, 20, 30, 34, 35}));
    cat(w, I({176, 3, 36, 33, 21}));
    cat(w, I({246, 37, 35, 0}));
    cat(w, I({250, 36, 35, 37}));
    cat(w, I({248, 35}));
    cat(w, I({65, 8, 38, 10, 11, 12}));
    cat(w, I({62, 38, 33}));
    cat(w, I({128, 4, 34, 33, 12}));
    cat(w, I({249, 32}));
    cat(w, I({248, 37}));  // past A: if (buf[0] == 12345) buf[2] = arr[i]
    cat(w, I({170, 3, 39, 46, 22}));
    cat(w, I({247, 40, 0}));
    cat(w, I({250, 39, 41, 40}));
    cat(w, I({248, 41}));
    cat(w, I({65, 9, 42, 31, 33}));  // arr[i]: i is 7 here
    cat(w, I({61, 4, 43, 42}));
    cat(w, I({65, 8, 44, 10, 11, 13}));
    cat(w, I({62, 44, 43}));
    cat(w, I({249, 40}));
    cat(w, I({248, 40}));
    cat(w, I({249, 50}));
    cat(w, I({248, 50}));  // loop B: for (j = 5; j < 7; j++) buf[3] = j
    cat(w, I({245, 4, 51, 20, 40, 52, 53}));
    cat(w, I({176, 3, 54, 51, 21}));
    cat(w, I({246, 55, 53, 0}));
    cat(w, I({250, 54, 53, 55}));
    cat(w, I({248, 53}));
    cat(w, I({65, 8, 56, 10, 11, 14}));
    cat(w, I({62, 56, 51}));
    cat(w, I({128, 4, 52, 51, 12}));
    cat(w, I({249, 50}));
    cat(w, I({248, 55}));
    cat(w, I({253}));
    cat(w, I({56}));
    cases["R10_refused_loop_constants"] = spv_module(60, w);
    return cases;
}
}  // namespace

TEST_CASE("layer.spv: its weight tables move to the tail, its loops unroll, its output is exact") {
    const Words base = fixture("layer.spv");
    CHECK_MESSAGE(valid(base), "gpu/vk/tests/fsr4/fsr4_tune/layer.spv is not valid SPIR-V");
    const Tuned f = tune(base, BEFORE);
    CHECK(f.entry == "fsr4_model_test_pass7");
    CHECK(!f.lane_dependent);
    // the weights to the tail
    REQUIRE_MESSAGE(f.moved, "the layer's weight tables were not moved to the tail");
    const Words tail = f.tail;
    const Words added_part(tail.begin() + std::min(tail.size(), BEFORE.size()), tail.end());
    const bool whole = added_part.size() == W.size() + V.size() &&
        ((prefix(added_part, W.size()) == W && Words(added_part.begin() + W.size(), added_part.end()) == V) ||
         (prefix(added_part, V.size()) == V && Words(added_part.begin() + V.size(), added_part.end()) == W));
    CHECK_MESSAGE((prefix(tail, BEFORE.size()) == BEFORE && whole), "the tail is not what it held, then the two tables whole");
    const Words& moved = f.moved_code;
    CHECK_MESSAGE(valid(moved), "the layer with its weights in the tail is not valid SPIR-V");
    std::set<uint32_t> added, old;
    for (auto& [id, v] : uint_constants(base)) old.insert(v);
    for (auto& [id, v] : uint_constants(moved))
        if (!old.count(v)) added.insert(v);
    std::set<uint32_t> where;
    for (size_t i = 0; i < added_part.size(); i++) {
        auto at = [&](const Words& t) {
            return i + t.size() <= added_part.size() && std::equal(t.begin(), t.end(), added_part.begin() + i);
        };
        if (at(W) || at(V)) where.insert(BASE + uint32_t(BEFORE.size() + i));
    }
    CHECK_MESSAGE(!where.empty(), "the tables' places in the buffer are not found");
    CHECK_MESSAGE(std::includes(added.begin(), added.end(), where.begin(), where.end()),
                  "the tables' places in the buffer are not among the constants the rewrite added");
    CHECK_MESSAGE(function_vars(moved) == function_vars(base) - 2, "the two tables' Function arrays are not gone");
    uint32_t rw = 0, ro = 0;
    for (auto& [id, n] : spv_vm::names_of(base)) {
        if (n == "ScratchBuffer" && !rw) rw = id;
        if (n == "InitializerBuffer" && !ro) ro = id;
    }
    REQUIRE_MESSAGE((rw && ro), "layer.spv's buffers are not named as expected");
    CHECK_MESSAGE((chains_into(moved, rw) > chains_into(base, rw) && chains_into(moved, ro) == chains_into(base, ro)),
                  "the weights are not read from the writable buffer alone");
    // the loops, and the same output as the original and the reference
    CHECK(f.unrolled);
    CHECK(f.loops_before == 3);
    CHECK(f.left == 0);
    CHECK(f.det);
    if (f.unrolled && f.loops_before == 3 && f.left == 0 && f.det) {
        const Words& un = f.unrolled_code;
        CHECK_MESSAGE(valid(un), "the unrolled layer is not valid SPIR-V");
        CHECK_MESSAGE(un.size() > base.size(), "the unrolled layer is no larger than the original");
        CHECK_MESSAGE(function_vars(un) == 0, "the unrolled layer still has Function arrays");
        CHECK_MESSAGE(constant_composites(un) == 0, "the unrolled layer still has unused OpConstantComposite tables");
        const Words init = {0x10203040, 0x55AA33CC, 0xDEAD0007};
        Words scratch(128);
        for (uint32_t k = 0; k < 128; k++) scratch[k] = (k * 2654435761u) ^ 0xA5A55A5Au;
        for (uint32_t gx : {0u, 1u, 2u, 3u}) {
            CAPTURE(gx);
            const uint32_t gid[3] = {gx, 0, 0};
            spv_vm::Buffers orig{{"ScratchBuffer", scratch}, {"InitializerBuffer", init}}, unr = orig;
            spv_vm::run(base, orig, {}, gid);
            spv_vm::run(un, unr, {}, gid);
            const Words expected = layer_reference(scratch, init, gx);
            CHECK(orig["ScratchBuffer"] == expected);
            CHECK(unr["ScratchBuffer"] == expected);
            Words sc = scratch;
            sc.resize(BASE, 0);
            cat(sc, tail);
            spv_vm::Buffers tb{{"ScratchBuffer", sc}, {"InitializerBuffer", init}};
            spv_vm::run(moved, tb, {}, gid);
            CHECK_MESSAGE(prefix(tb["ScratchBuffer"], expected.size()) == expected, "layer_tail.spv semantic mismatch");
        }
    }
    // a size limit just above the layer's own keeps loops rolled within it
    CHECK(f.left_small != 0);
    CHECK(f.size_small <= f.limit);
}

TEST_CASE("postpass.spv: OpINotEqual, multi-phi accumulators and an early continue unroll exactly") {
    const Words base = fixture("postpass.spv");
    CHECK_MESSAGE(valid(base), "gpu/vk/tests/fsr4/fsr4_tune/postpass.spv is not valid SPIR-V");
    const Tuned f = tune(base);
    CHECK(f.entry == "fsr4_model_test_postpass");
    CHECK(!f.lane_dependent);
    CHECK_MESSAGE(f.moved, "postpass.spv's weight table was not moved to the tail");
    if (f.moved) CHECK_MESSAGE(valid(f.moved_code), "the postpass with its weights in the tail is not valid");
    CHECK(f.unrolled);
    CHECK(f.loops_before == 2);
    CHECK(f.left == 0);
    CHECK(f.det);
    if (!(f.unrolled && f.loops_before == 2 && f.left == 0 && f.det)) return;
    const Words& un = f.unrolled_code;
    CHECK_MESSAGE(valid(un), "the unrolled postpass is not valid SPIR-V");
    CHECK(function_vars(un) == 0);
    CHECK(constant_composites(un) == 0);
    // both continue outcomes (x < width and x >= width)
    const Words in = {0x11223344, 7, 0x80000019, 99, 0x00FF00AA, 13, 42, 0xDEADBEEF, 5, 19};
    const uint32_t width = 3;
    Words sentinels(16);
    for (uint32_t k = 0; k < 16; k++) sentinels[k] = 0xC0FFEE00 + k;
    for (uint32_t gx : {0u, 1u, 2u, 3u, 4u}) {
        CAPTURE(gx);
        const uint32_t gid[3] = {gx, 0, 0};
        spv_vm::Buffers orig{{"InBuffer", in}, {"ScratchBuffer", sentinels}}, unr = orig;
        spv_vm::run(base, orig, {width}, gid);
        spv_vm::run(un, unr, {width}, gid);
        const Words expected = postpass_reference(in, sentinels, width, gx);
        CHECK(orig["ScratchBuffer"] == expected);
        CHECK(unr["ScratchBuffer"] == expected);
        if (f.moved) {
            Words sc = sentinels;
            sc.resize(BASE, 0);
            cat(sc, f.tail);
            spv_vm::Buffers tb{{"InBuffer", in}, {"ScratchBuffer", sc}};
            spv_vm::run(f.moved_code, tb, {width}, gid);
            CHECK_MESSAGE(prefix(tb["ScratchBuffer"], expected.size()) == expected, "postpass_tail.spv semantic mismatch");
        }
    }
}

TEST_CASE("synthetic edge cases: unrolled where they can be, rolled where not, the same output") {
    const auto synth = synthetic();
    const std::set<std::string> stay_rolled = {"L2a_decorated_loop", "L8_non_trivial_continue", "L9_opline_before_merge_phi",
                                               "R7_phi_fed_by_loop_test", "R8_counter_index_past_array"};
    for (const auto& [name, spv] : synth) {
        CAPTURE(name);
        if (name != "L10_malformed_truncated") CHECK_MESSAGE(valid(spv), "a synthetic input is not valid");
        Words out, out2;
        int left = -1, left2 = -1;
        const bool ok = spirv_unroll::unroll_all(spv.data(), spv.size(), out, 20000, 64, &left);
        const bool ok2 = spirv_unroll::unroll_all(spv.data(), spv.size(), out2, 20000, 64, &left2);
        CHECK_MESSAGE((ok == ok2 && left == left2 && out == out2), "non-deterministic unroll output");
        if (name == "L10_malformed_truncated") {
            CHECK_MESSAGE(!ok, "malformed truncated SPIR-V should fail cleanly");
            continue;
        }
        if (stay_rolled.count(name)) {
            CHECK_MESSAGE(left == 1, "expected the loop to stay rolled (left=1)");
            if (ok) CHECK_MESSAGE(valid(out), "a synthetic output is not valid");
            continue;
        }
        const int want_left = name == "R10_refused_loop_constants" ? 1 : 0;   // (its first loop stays rolled, its second unrolls)
        CHECK(ok);
        CHECK(left == want_left);
        if (!ok || left != want_left) continue;
        CHECK_MESSAGE(valid(out), "a synthetic output is not valid");
        spv_vm::Buffers b0{{"buf", {777, 888, 999, 1111, 0, 0, 0, 0}}}, b1 = b0;
        try {
            spv_vm::run(spv, b0);
            spv_vm::run(out, b1);
        } catch (const std::exception& e) {   // (an id nothing defines: this case's failure, the rest still run)
            FAIL_CHECK("the interpreter stopped: " << e.what());
            continue;
        }
        const Words& r = b1["buf"];
        CHECK(b0["buf"] == r);
        if (name == "L1_mixed_vec_construct") CHECK(r == Words{777, 20, 30, 40, 777, 20, 30, 40});
        if (name == "R1_bitcast_overwrite_dead_store") CHECK(Words(r.begin() + 4, r.end()) == Words{777, 777, 1111, 1111});
        if (name == "R2_isub_const_fold") {
            CHECK(prefix(r, 2) == Words{4, 3});
            CHECK_MESSAGE(count_ops(out, 130) == 0, "OpISub was not constant-folded away");
        }
        if (name == "R3_oob_access_chain_index") CHECK(r[0] == 101);
        if (name == "R4_hoist_var_with_opline") CHECK(prefix(r, 2) == Words{303, 404});
        if (name == "R5_forward_neg_access_chain") CHECK(r[0] == 505);
        if (name == "R6_zero_index_access_chain") CHECK(prefix(r, 2) == Words{4, 5});
        if (name == "R9_decorated_unused_composite") {
            CHECK(prefix(r, 2) == Words{4, 5});
            std::set<uint32_t> sized, composites;
            for (auto& i : spv_vm::instructions(out)) {
                if (i.op == 71 && i.w.size() >= 4 && i.w[2] == 11 && i.w[3] == 25) sized.insert(i.w[1]);
                if (i.op == 44 && i.w.size() > 2) composites.insert(i.w[2]);
            }
            CHECK_MESSAGE((!sized.empty() && std::includes(composites.begin(), composites.end(), sized.begin(), sized.end())),
                          "the WorkgroupSize constant or its decoration was removed");
        }
        if (name == "R10_refused_loop_constants") CHECK(prefix(r, 4) == Words{777, 6, 999, 6});
    }
}

TEST_CASE("a table the shader writes into stays; has_const_arrays") {
    const Words written = fixture("written.spv");
    CHECK_MESSAGE(valid(written), "gpu/vk/tests/fsr4/fsr4_tune/written.spv is not valid SPIR-V");
    CHECK_MESSAGE(!tune(written).moved, "a table the shader writes into was moved to the tail (it must stay)");
    // has_const_arrays: read-only Function uint constant arrays, found without rewriting or needing a StorageBuffer
    Words no_sb;
    for (const Words& i : {I({17, 1}), I({14, 0, 1}), I({15, 5, 16, S("fsr4_model_test_pass2")}), I({16, 16, 17, 1, 1, 1}),
                           I({19, 1}), I({33, 2, 1}), I({21, 4, 32, 0}), I({43, 4, 11, 0}), I({43, 4, 12, 2}),
                           I({43, 4, 13, 42}), I({43, 4, 14, 99}), I({28, 5, 4, 12}), I({32, 6, 7, 5}), I({32, 7, 7, 4}),
                           I({44, 5, 15, 13, 14}), I({54, 1, 16, 0, 2}), I({248, 20}), I({59, 6, 21, 7}), I({62, 21, 15}),
                           I({65, 7, 22, 21, 11}), I({61, 4, 23, 22}), I({253}), I({56})})
        cat(no_sb, i);
    const Words no_sb_mod = spv_module(24, no_sb);
    CHECK_MESSAGE(valid(no_sb_mod), "synthetic const-array shader without StorageBuffer is not valid");
    CHECK_MESSAGE(!tune(no_sb_mod).moved, "a shader without a StorageBuffer moved arrays_to_buffer");
    Words empty;
    for (const Words& i : {I({17, 1}), I({14, 0, 1}), I({15, 5, 3, S("fsr4_model_test_pass3")}), I({16, 3, 17, 1, 1, 1}),
                           I({19, 1}), I({33, 2, 1}), I({54, 1, 3, 0, 2}), I({248, 4}), I({253}), I({56})})
        cat(empty, i);
    const Words empty_mod = spv_module(5, empty);
    CHECK_MESSAGE(valid(empty_mod), "synthetic shader without Function arrays is not valid");
    const auto synth = synthetic();
    const std::pair<const char*, Words> cases[] = {{"layer.spv", fixture("layer.spv")}, {"postpass.spv", fixture("postpass.spv")},
                                                   {"written.spv", written}, {"no_sb_const_array", no_sb_mod},
                                                   {"no_const_array", empty_mod}, {"truncated", synth.at("L10_malformed_truncated")}};
    const bool want[] = {true, true, false, true, false, false};
    for (int k = 0; k < 6; k++) {
        CAPTURE(cases[k].first);
        CHECK(fsr4_tune::has_const_arrays(cases[k].second.data(), cases[k].second.size()) == want[k]);
    }
}

TEST_CASE("which entry points get 64 lanes") {
    const std::pair<const char*, std::pair<int, int>> want[] = {
        {"fsr4_model_v07_fp8_no_scale_pass12", {1, 0}}, {"fsr4_model_v07_fp8_no_scale_pass1_post", {0, 0}},
        {"fsr4_model_v07_fp8_no_scale_postpass", {0, 1}}, {"fsr4_model_v07_fp8_no_scale_prepass", {0, 0}},
        {"fsr4_model_v07_fp8_no_scale_pass", {0, 0}}, {"main", {0, 0}}};
    for (auto& [e, wp] : want) {
        CAPTURE(e);
        CHECK(int(fsr4_tune::wants_wave64(e)) == wp.first);
        CHECK(int(fsr4_tune::is_postpass(e)) == wp.second);
    }
    const char* sel[] = {"fsr4_model_v07_fp8_no_scale_pass1", "fsr4_model_v07_fp8_no_scale_pass2",
                         "fsr4_model_v07_fp8_no_scale_pass3", "fsr4_model_v07_fp8_no_scale_pass12",
                         "fsr4_model_v07_fp8_no_scale_pass20", "fsr4_model_v07_fp8_no_scale_postpass",
                         "fsr4_model_v07_fp8_no_scale_prepass", "fsr4_model_v07_fp8_no_scale_pass2_post", "main"};
    struct Sel { bool post_w64, lite; int expected[9]; };
    const Sel cases[] = {
        {false, false, {1, 1, 1, 1, 1, 0, 0, 0, 0}},   // RDNA 1/2 proprietary INT8 Full
        {true, true, {1, 0, 1, 1, 1, 1, 0, 0, 0}},     // AMD LLPC INT8 Lite (rolled pass2 stays Wave32; postpass Wave64)
        {false, true, {1, 0, 1, 1, 1, 0, 0, 0, 0}},    // RDNA 1/2 proprietary forced INT8 Lite
        {true, false, {1, 1, 1, 1, 1, 1, 0, 0, 0}},    // AMD LLPC INT8 Full
    };
    for (const Sel& c : cases)
        for (int k = 0; k < 9; k++) {
            CAPTURE(sel[k]);
            CAPTURE(c.post_w64);
            CAPTURE(c.lite);
            CHECK(int(fsr4_tune::wants_wave64(sel[k], c.post_w64, c.lite)) == c.expected[k]);
        }
}

TEST_CASE("which bindings take the tail in") {
    const uint64_t size = 100ull << 20, tail = 64ull << 10, whole = ~0ull;
    struct C { uint64_t o, r; int covers; uint64_t widened; };
    const C cases[] = {{0, whole, 1, whole}, {0, size + tail, 1, size + tail}, {0, size + 2 * tail, 1, size + 2 * tail},
                       {0, size, 0, size + tail}, {0, size - 4, 0, size - 4}, {256, whole, 0, whole},
                       {256, size, 0, size}, {0, size + tail - 4, 0, size + tail - 4}};
    for (const C& c : cases) {
        CAPTURE(c.o);
        CAPTURE(c.r);
        const int covers = fsr4_tune::covers_tail(c.o, c.r, size, tail);
        const uint64_t widened = fsr4_tune::widened_range(c.o, c.r, size, tail);
        CHECK(covers == c.covers);
        CHECK(widened == c.widened);
        if (covers == c.covers && widened == c.widened && covers == 0 && c.o == 0 && widened != c.r)
            CHECK_MESSAGE(fsr4_tune::covers_tail(0, widened, size, tail), "the widened range at offset 0 does not cover the tail");
    }
}
