// The guest page table's lookup in 32-bit words (RX_VK_GP_FAST32, guest_page_fast32.h) gives every address the 64-bit
// lookup's answer, both as the header's C++ and as the SPIR-V spirv_emit_context.cpp emits (its table_window,
// table_window32, guest_lookup, page_load and psb_load cut as they are), run here by a small evaluator over window, page
// and 4 GB edges, low and high addresses and random ones, with RX_VK_GP_FAST32 unset and 0. Each module validates.
#include "check.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <utility>
#include <variant>
#include <vector>
#include <unistd.h>
#include <sys/wait.h>
#include <sirit/sirit.h>
#include "guest_page_fast32.h"
#include "page_table_census.h"
using namespace Shader::Backend::SPIRV;


static long checked = 0, inside = 0;
#define CHECKA(x, a) do { if (!(x)) { FAIL_CHECK(#x, " at ", std::to_string(a)); return; } } while (0)

struct Ref { bool in; uint64_t index, offset; };
// (spirv_emit_context.cpp table_window, the 64-bit form)
static Ref reference(uint64_t addr) {
    const uint64_t oa = addr - 0x1000000000ull, ob = addr - 0x7c00000000ull, oc = addr - 0x10000000000ull;
    const bool in_a = oa < (8ull << 30), in_b = ob < (16ull << 30), in_c = oc < (4ull << 30);
    const uint64_t pc = (oc >> 12) + (((8ull << 30) + (16ull << 30)) >> 12), pb = (ob >> 12) + ((8ull << 30) >> 12);
    return {in_a || in_b || in_c, in_a ? oa >> 12 : in_b ? pb : pc, addr & 0xfff};
}

static void check(uint64_t addr) {
    const Ref r = reference(addr);
    const Fast32Lookup f = fast32_lookup(static_cast<uint32_t>(addr), static_cast<uint32_t>(addr >> 32));
    CHECKA(f.in_window == r.in, addr);
    CHECKA(f.offset == r.offset, addr);
    if (r.in) {
        CHECKA(f.index == r.index, addr);
        CHECKA(r.index < mkwvk::kPageTableEntries, addr);
        CHECKA((uint64_t(f.index) << 3) < (1ull << 32), addr);   // (the entry's byte in a 32-bit word)
        CHECKA(uint32_t(f.index << 3) == uint64_t(r.index) << 3, addr);
        ++inside;
    }
    ++checked;
}

TEST_CASE("the 32-bit lookup gives every address the 64-bit lookup's answer") {
    // (the windows: page_table_census.h's)
    for (int i = 0; i < 3; ++i) {
        CHECK(kGuestPageWindows[i].base == mkwvk::kPageWindows[i].base);
        CHECK(kGuestPageWindows[i].bytes == mkwvk::kPageWindows[i].bytes);
    }
    std::vector<uint64_t> edges;
    for (const auto& w : kGuestPageWindows) {
        for (uint64_t e : {w.base, w.base + w.bytes}) {
            for (int64_t d = -3 * 4096 - 17; d <= 3 * 4096 + 17; ++d) edges.push_back(e + d);
        }
        for (uint64_t g = w.base - (8ull << 32); g <= w.base + w.bytes + (8ull << 32); g += 1ull << 32) {
            for (int64_t d : {-4097, -4096, -4095, -16, -1, 0, 1, 15, 4095, 4096, 4097}) edges.push_back(g + d);
        }
    }
    for (uint64_t a : {0ull, 1ull, 0xfffull, 0x1000ull, 0xffffffffull, 0x100000000ull, 0x0fffffffffull, 0x7bffffffffull,
                       0xffffffffffull, 0x10100000000ull, 0x20000000000ull, 0x7fffffffffffull, 0x8000000000000000ull,
                       0xfffffffffffff000ull, 0xffffffffffffffffull, 0x1000000000ull | (1ull << 40), 0x7c00000000ull | (1ull << 48),
                       0x10000000000ull | (1ull << 63)})
        edges.push_back(a);
    for (uint64_t a : edges) check(a);
    std::mt19937_64 rng(1234);
    for (int i = 0; i < 1000000; ++i) check(rng());
    for (int i = 0; i < 1000000; ++i) {
        const auto& w = kGuestPageWindows[rng() % 3];
        check(w.base + rng() % w.bytes);
    }
    // (every page of every window's first and last 64 MB, and of the 4 GB edges inside)
    for (const auto& w : kGuestPageWindows) {
        for (uint64_t p = 0; p < (64ull << 20); p += 4096) { check(w.base + p); check(w.base + w.bytes - 4096 + (p & 0xfff) - p); }
        for (uint64_t g = w.base + (1ull << 32); g < w.base + w.bytes; g += 1ull << 32)
            for (uint64_t p = 0; p < (1ull << 24); p += 4096) { check(g - p - 1); check(g + p); }
    }
    MESSAGE(checked, " addresses, ", inside, " inside the windows");
}

// ---- the emitted lookup: the emitter's own lambdas in a Sirit module of three helpers ----
namespace emitted {

using u32 = std::uint32_t;
using u64 = std::uint64_t;
using Sirit::Id;
#include "cut/gp_constants.inc"
// (the members of EmitContext the cut lambdas use)
struct Ctx : Sirit::Module {
    Ctx() : Sirit::Module(0x00010400) {}
    Id U1, U64;
    std::array<Id, 5> U32;
    Id rescaling_push_constants;
    u32 guest_pages_member_index{0};
    bool follow_pointers{true}, wants_guest_pages{true};
    int gp_level{3};
    bool table_split_vector_loads{false};   // (mma_layout.h: off, a vector loaded whole)
    Id Const(u32 value) { return Constant(U32[1], value); }

    std::vector<u32> build() {
        AddCapability(spv::Capability::Shader);
        AddCapability(spv::Capability::Int64);
        AddCapability(spv::Capability::PhysicalStorageBufferAddresses);
        AddExtension("SPV_KHR_physical_storage_buffer");
        SetMemoryModel(spv::AddressingModel::PhysicalStorageBuffer64, spv::MemoryModel::GLSL450);
        U1 = TypeBool();
        U32[1] = TypeInt(32, false);
        U32[2] = TypeVector(U32[1], 2);
        U64 = TypeInt(64, false);
        const Id push_block{TypeStruct(U64)};   // (the push block: the table's device address, member 0)
        Decorate(push_block, spv::Decoration::Block);
        MemberDecorate(push_block, 0, spv::Decoration::Offset, 0U);
        rescaling_push_constants = AddGlobalVariable(TypePointer(spv::StorageClass::PushConstant, push_block),
                                                     spv::StorageClass::PushConstant);
        const Id zero{Const(0U)};
#include "cut/gp_psb_load.inc"
#include "cut/gp_lookups.inc"
#include "cut/gp_word_load.inc"
;
#include "cut/gp_page_load.inc"
;
        std::vector<Id> helpers;
        for (u32 size : {4U, 16U}) {   // (guest_lookup's hit returns the device address it hands the access; ~0 a miss)
            const Id f{OpFunction(U64, spv::FunctionControlMask::DontInline, TypeFunction(U64, U64))};
            const Id addr{OpFunctionParameter(U64)};
            AddLabel();
            guest_lookup(addr, size, [&](Id target) { OpReturnValue(target); });
            OpReturnValue(Constant(U64, u64{~0ull}));
            OpFunctionEnd();
            Name(f, size == 4 ? "guest_lookup4" : "guest_lookup16");
            helpers.push_back(f);
        }
        const Id load{OpFunction(U32[1], spv::FunctionControlMask::DontInline, TypeFunction(U32[1], U64))};
        const Id addr{OpFunctionParameter(U64)};
        AddLabel();
        OpReturnValue(page_load(U32[1], addr));
        OpFunctionEnd();
        Name(load, "page_load");
        const Id void_type{TypeVoid()};
        const Id entry{OpFunction(void_type, spv::FunctionControlMask::MaskNone, TypeFunction(void_type))};
        AddLabel();
        const Id probe{Constant(U64, u64{kGuestPagesBase})};
        for (const Id f : helpers) OpFunctionCall(U64, f, probe);
        OpFunctionCall(U32[1], load, probe);
        OpReturn();
        OpFunctionEnd();
        AddEntryPoint(spv::ExecutionModel::GLCompute, entry, "main", rescaling_push_constants);
        AddExecutionMode(entry, spv::ExecutionMode::LocalSize, 1U, 1U, 1U);
        return Assemble();
    }
};

}  // namespace emitted

namespace {
using u64 = std::uint64_t;
constexpr u64 TABLE = 0x600000000000ull;   // (the pushed table's device address)
constexpr u64 PAGES = 0x700000000000ull;
constexpr u64 MISS = ~0ull;
const std::pair<u64, u64> WINDOWS[] = {{0x1000000000ull, 8ull << 30}, {0x7C00000000ull, 16ull << 30}, {0x10000000000ull, 4ull << 30}};
constexpr u64 ENTRIES = ((8ull << 30) + (16ull << 30) + (4ull << 30)) >> 12;

// (the 64-bit rule: an address's entry is its page in its window, after the windows before it)
std::optional<u64> entry_of(u64 addr) {
    u64 first = 0;
    for (auto [base, size] : WINDOWS) {
        if (addr - base < size) return first + ((addr - base) >> 12);
        first += size >> 12;
    }
    return std::nullopt;
}
// The table's word for an entry: one in five maps nothing (0), the others a page of their own
u64 page_of(u64 entry) { return entry % 5 == 2 ? 0 : PAGES + entry * 0x3000; }
// Device memory: the table's words at TABLE, a byte made from its address everywhere else
uint8_t byte_at(u64 addr) {
    if (addr >= TABLE && addr < TABLE + 8 * ENTRIES) {
        const u64 e = (addr - TABLE) / 8, k = (addr - TABLE) % 8;
        return (page_of(e) >> (8 * k)) & 0xFF;
    }
    return (addr * 0x9E3779B97F4A7C15ull) >> 56;
}
u64 read(u64 addr, unsigned nbytes) {
    u64 v = 0;
    for (unsigned k = 0; k < nbytes; k++) v |= u64{byte_at(addr + k)} << (8 * k);
    return v;
}
u64 expect_lookup(u64 addr, u64 size) {
    const auto e = entry_of(addr);
    const u64 offset = addr & 0xFFF;
    if (!e || offset > 0x1000 - size || page_of(*e) == 0) return MISS;
    return page_of(*e) + offset;
}
u64 expect_load(u64 addr) {
    const auto e = entry_of(addr);
    if (!e || page_of(*e) == 0) return 0;
    return read(page_of(*e) + (addr & 0xFFF), 4);
}

// Window edges and the bytes and pages around them, page offsets either side of an access's fit, every 4 GB boundary in
// and around each window, below 4 GB, above 1 TB, the top of the address space, a window's address with high bits set,
// and random ones (most inside the windows)
std::vector<u64> addresses() {
    std::set<u64> out;
    const int64_t near[] = {-8193, -4097, -4096, -4095, -4084, -4081, -4080, -17, -16, -4, -1, 0, 1, 3, 4, 12, 15, 16,
                            4079, 4080, 4081, 4092, 4093, 4095, 4096, 4097, 8191, 8192};
    for (auto [base, size] : WINDOWS) {
        for (u64 edge : {base, base + size})
            for (int64_t d : near) out.insert(edge + d);
        for (u64 g = base - (8ull << 32); g < base + size + (9ull << 32); g += 1ull << 32)
            for (int64_t d : {-4097, -4096, -1, 0, 1, 4092, 4093, 4095, 4096}) out.insert(g + d);
    }
    for (u64 a : {0ull, 1ull, 0xFFCull, 0xFFFull, 0x1000ull, 0xFFFFFFFFull, 1ull << 32, 0xFFFFFFFFFull, 0x7BFFFFFFFFull,
                  (1ull << 40) - 1, (1ull << 40) + (4ull << 30), 0x10100000000ull, 0x20000000000ull, 0x7FFFFFFFFFFFull, 1ull << 63,
                  0ull - 4096, ~0ull, 0x1000000000ull | (1ull << 40), 0x1000000000ull | (1ull << 35),
                  0x7C00000000ull | (1ull << 48), 0x10000000000ull | (1ull << 63), 0x10000000000ull | (1ull << 32)})
        out.insert(a);
    std::mt19937_64 rng(1234);
    for (int i = 0; i < 300; i++) out.insert(rng());
    for (int i = 0; i < 900; i++) {
        auto [base, size] = WINDOWS[rng() % 3];
        out.insert(base + rng() % size);
    }
    return {out.begin(), out.end()};
}

// A SPIR-V module's helpers, run on the CPU: the instructions the lookup emits, structured branches and returns, loads
// from the push block and through physical storage buffer pointers
struct Val {
    enum Kind { Int, Bool, Vec, Push, Table, Ptr } k = Int;
    u64 v = 0;
    std::vector<u64> vec;
    bool operator==(const Val&) const = default;
};
struct Type { enum Kind { Bool, Int, Vec, Other } k = Other; unsigned width = 0, count = 0; };
struct Ins { spv::Op op; std::vector<uint32_t> a; };
struct Fn { std::vector<uint32_t> params; std::map<uint32_t, std::vector<Ins>> blocks; uint32_t entry = 0; };

struct Module {
    std::map<uint32_t, Type> types;
    std::map<uint32_t, Val> values;
    std::map<uint32_t, std::string> names;
    std::map<uint32_t, Fn> funcs;

    explicit Module(const std::vector<uint32_t>& w) {
        REQUIRE(w.size() > 5);
        REQUIRE(w[0] == 0x07230203u);
        Fn* func = nullptr;
        uint32_t label = 0;
        for (size_t i = 5; i < w.size();) {
            const uint32_t n = w[i] >> 16;
            REQUIRE(n > 0);
            const spv::Op op = spv::Op(w[i] & 0xFFFF);
            const std::vector<uint32_t> a(w.begin() + i + 1, w.begin() + i + n);
            i += n;
            switch (op) {
            case spv::Op::OpName: names[a[0]] = reinterpret_cast<const char*>(a.data() + 1); break;
            case spv::Op::OpTypeBool: types[a[0]] = {Type::Bool}; break;
            case spv::Op::OpTypeInt: types[a[0]] = {Type::Int, a[1]}; break;
            case spv::Op::OpTypeVector: types[a[0]] = {Type::Vec, types[a[1]].width, a[2]}; break;
            case spv::Op::OpTypeStruct: case spv::Op::OpTypePointer: case spv::Op::OpTypeVoid: case spv::Op::OpTypeFunction:
                types[a[0]] = {Type::Other}; break;
            case spv::Op::OpConstant: values[a[1]] = {Val::Int, a[2] | (a.size() > 3 ? u64{a[3]} << 32 : 0)}; break;
            case spv::Op::OpConstantTrue: values[a[1]] = {Val::Bool, 1}; break;
            case spv::Op::OpConstantFalse: values[a[1]] = {Val::Bool, 0}; break;
            case spv::Op::OpConstantNull: {
                const Type t = types[a[0]];
                values[a[1]] = t.k == Type::Bool ? Val{Val::Bool, 0} : t.k == Type::Vec ? Val{Val::Vec, 0, std::vector<u64>(t.count)} : Val{};
                break;
            }
            case spv::Op::OpVariable: values[a[1]] = {Val::Push}; break;
            case spv::Op::OpFunction: func = &funcs[a[1]]; break;
            case spv::Op::OpFunctionParameter: func->params.push_back(a[1]); break;
            case spv::Op::OpLabel:
                label = a[0];
                func->blocks[label];
                if (!func->entry) func->entry = label;
                break;
            case spv::Op::OpFunctionEnd: func = nullptr, label = 0; break;
            default:
                if (func && label) func->blocks[label].push_back({op, a});
            }
        }
    }
    const Fn& function(const std::string& name) const {
        const Fn* found = nullptr;
        int n = 0;
        for (auto& [id, f] : funcs) {
            auto it = names.find(id);
            if (it != names.end() && it->second == name) found = &f, n++;
        }
        REQUIRE_MESSAGE(n == 1, "the module has no one function ", name);
        return *found;
    }
    bool uses(const std::string& name, spv::Op op) const {
        for (auto& [l, b] : function(name).blocks)
            for (const Ins& in : b) if (in.op == op) return true;
        return false;
    }
    Val run(const std::string& name, u64 arg, u64 table) const {
        const Fn& f = function(name);
        std::map<uint32_t, Val> v = values;
        v[f.params.at(0)] = {Val::Int, arg};
        const auto get = [&](uint32_t x) { auto it = v.find(x); return it != v.end() ? it->second : Val{Val::Int, x}; };
        uint32_t label = f.entry;
        for (int turn = 0; turn < 64; turn++) {   // (blocks run: the lookup's are a handful)
            bool branched = false;
            for (const Ins& in : f.blocks.at(label)) {
                const auto& a = in.a;
                if (in.op == spv::Op::OpSelectionMerge) continue;
                if (in.op == spv::Op::OpBranch) { label = a[0], branched = true; break; }
                if (in.op == spv::Op::OpBranchConditional) { label = get(a[0]).v ? a[1] : a[2], branched = true; break; }
                if (in.op == spv::Op::OpReturnValue) return get(a[0]);
                if (in.op == spv::Op::OpCompositeExtract) {   // (its indices are literals, not ids)
                    v[a[1]] = {Val::Int, get(a[2]).vec.at(a[3])};
                    continue;
                }
                std::vector<Val> x;
                for (size_t k = 2; k < a.size(); k++) x.push_back(get(a[k]));
                v[a[1]] = step(in.op, types.count(a[0]) ? types.at(a[0]) : Type{}, x, table);
            }
            REQUIRE_MESSAGE(branched, "a block of ", name, " has no branch or return");
        }
        FAIL("", name, " does not return");
        return {};
    }
    static Val step(spv::Op op, const Type& t, const std::vector<Val>& x, u64 table) {
        const u64 m = t.k == Type::Int ? (t.width == 64 ? ~0ull : (1ull << t.width) - 1) : ~0ull;
        const auto I = [](u64 v) { return Val{Val::Int, v}; };
        const auto B = [](bool b) { return Val{Val::Bool, b}; };
        switch (op) {
        case spv::Op::OpAccessChain: {   // (member 0 of the push block, or of a block at a device address)
            const bool idx0 = x.size() == 2 && x[1].v == 0;
            REQUIRE_MESSAGE((idx0 || (x[0].k == Val::Push && x.size() == 2)), "an access chain the evaluator does not know");
            return x[0].k == Val::Push ? Val{Val::Table} : x[0];
        }
        case spv::Op::OpConvertUToPtr: return {Val::Ptr, x[0].v};
        case spv::Op::OpLoad: {
            if (x[0].k == Val::Table) return I(table);
            const unsigned nbytes = t.k == Type::Int ? t.width / 8 : t.width * t.count / 8;
            return I(read(x[0].v, nbytes));
        }
        case spv::Op::OpBitcast:   // (a scalar's low bits are the vector's first component: SPIR-V's OpBitcast)
            if (t.k == Type::Vec && x[0].k != Val::Vec) {
                Val r{Val::Vec};
                for (unsigned k = 0; k < t.count; k++) r.vec.push_back((x[0].v >> (t.width * k)) & ((1ull << t.width) - 1));
                return r;
            }
            if (t.k == Type::Int && x[0].k == Val::Vec) {
                const unsigned w = t.width / unsigned(x[0].vec.size());
                u64 r = 0;
                for (size_t k = 0; k < x[0].vec.size(); k++) r |= x[0].vec[k] << (w * k);
                return I(r);
            }
            return I(x[0].v & m);
        case spv::Op::OpIAdd: return I((x[0].v + x[1].v) & m);
        case spv::Op::OpISub: return I((x[0].v - x[1].v) & m);
        case spv::Op::OpShiftLeftLogical: return I(x[1].v >= 64 ? 0 : (x[0].v << x[1].v) & m);
        case spv::Op::OpShiftRightLogical: return I(x[1].v >= 64 ? 0 : x[0].v >> x[1].v);
        case spv::Op::OpBitwiseAnd: return I(x[0].v & x[1].v);
        case spv::Op::OpBitwiseOr: return I(x[0].v | x[1].v);
        case spv::Op::OpUConvert: return I(x[0].v & m);
        case spv::Op::OpIEqual: return B(x[0].v == x[1].v);
        case spv::Op::OpINotEqual: return B(x[0].v != x[1].v);
        case spv::Op::OpULessThan: return B(x[0].v < x[1].v);
        case spv::Op::OpULessThanEqual: return B(x[0].v <= x[1].v);
        case spv::Op::OpUGreaterThan: return B(x[0].v > x[1].v);
        case spv::Op::OpUGreaterThanEqual: return B(x[0].v >= x[1].v);
        case spv::Op::OpLogicalAnd: return B(x[0].v && x[1].v);
        case spv::Op::OpLogicalOr: return B(x[0].v || x[1].v);
        case spv::Op::OpLogicalNot: return B(!x[0].v);
        case spv::Op::OpSelect: return x[0].v ? x[1] : x[2];
        default: FAIL("the evaluator has no op ", int(op)); return {};
        }
    }
};

// The module the emitter's lambdas make, built in a fresh process: fast32 is a static read once from RX_VK_GP_FAST32
std::vector<uint32_t> build_module(const char* fast32, const std::string& path) {
    std::fflush(nullptr);
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        if (fast32) setenv("RX_VK_GP_FAST32", fast32, 1); else unsetenv("RX_VK_GP_FAST32");
        emitted::Ctx ctx;
        const std::vector<uint32_t> code{ctx.build()};
        write_file(path, code.data(), code.size() * 4);
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    REQUIRE((WIFEXITED(status) && WEXITSTATUS(status) == 0));
    const std::string bytes = read_file(path);
    std::vector<uint32_t> w(bytes.size() / 4);
    std::memcpy(w.data(), bytes.data(), w.size() * 4);
    return w;
}
}  // namespace

TEST_CASE("the emitted lookup answers as the 64-bit rule, with RX_VK_GP_FAST32 unset and 0") {
    const auto addrs = addresses();
    std::map<std::string, int> kinds{{"hit", 0}, {"unmapped", 0}, {"outside", 0}, {"past its page", 0}};
    for (uint64_t addr : addrs) {
        const auto e = entry_of(addr);
        kinds[!e ? "outside" : page_of(*e) == 0 ? "unmapped" : (addr & 0xFFF) > 0x1000 - 16 ? "past its page" : "hit"]++;
    }
    for (auto& [k, n] : kinds) CHECK_MESSAGE(n > 0, "the addresses do not cover ", k);
    TempDir dir;
    for (const char* value : {(const char*)nullptr, "0"}) {
        const bool want_32 = value == nullptr;
        CAPTURE(want_32);
        const std::string spv = dir / (want_32 ? "unset.spv" : "0.spv");
        const auto words = build_module(value, spv);
        REQUIRE(spirv_valid(spv));
        const Module module(words);
        for (const char* helper : {"guest_lookup4", "page_load"})   // (the 32-bit form takes the address's words, the 64-bit one none)
            CHECK_MESSAGE(module.uses(helper, spv::Op::OpBitcast) == want_32, helper, " is not the expected lookup");
        int wrong = 0;
        for (uint64_t addr : addrs) {
            const std::pair<const char*, uint64_t> want[] = {{"guest_lookup4", expect_lookup(addr, 4)},
                                                        {"guest_lookup16", expect_lookup(addr, 16)},
                                                        {"page_load", expect_load(addr)}};
            for (auto [name, expected] : want) {
                const Val got = module.run(name, addr, TABLE);
                if (got.k != Val::Int || got.v != expected) {
                    if (wrong++ < 10) FAIL_CHECK(name, "(", addr, ") = ", got.v, ", the 64-bit rule's ", expected);
                }
            }
        }
        CHECK(wrong == 0);
    }
}
