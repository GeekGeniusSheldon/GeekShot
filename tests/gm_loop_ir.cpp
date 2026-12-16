// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, GmLoop, reports/2026-11-14-gm-loop.md) Profile::search_tables_in_loops through the real back end, without game files or a
// GPU, for tests/test_gm_loop.py. The global memory fallbacks search every storage buffer table entry by entry; SPIRV-Cross's MSL
// (MoltenVK) and Mesa's NIR (KosmicKrisp) inline every function, so each global access carries every entry written out. This
// fixture builds tests/seg_shader_ir.cpp's programs with tables (its global and table-run programs, which it includes whole, its
// main renamed) and big synthetic ones with many global accesses and long tables, in four forms:
//   written  the tables written out (every GPU's form but Intel's and Apple's)
//   intel    mma_layout.h global_table_loop (Intel's Mesa driver): define_body's own callers loop, the 8/16-bit stores' and float
//            adds' stay written out
//   apple    Profile::search_tables_in_loops (MoltenVK, KosmicKrisp): every fallback loops
//   both     the two together: must be apple's module byte for byte (the profile's form takes in Intel's)
// and, each from a fresh IR:
//   - MEASURE lines: each module's SPIR-V words, the entry point with every call written out (spirv_profile::count's inlined words,
//     RX_VK_SPV_PROFILE's measure of what Metal compiles), functions, calls and the loops by their control;
//   - CPURUN lines: every form run on the CPU (tests/spirv_run.h) over the same buffers, and its words compared with the written-out
//     form's: every storage word, every table entry, the counters; FAIL where one differs;
//   - FLAG lines: every program of seg_shader_ir.cpp without a table emitted with the profile's flag and without: the same bytes;
//   - the off forms (written and intel, in every profile here) are saved as off-*.spv, which test_gm_loop.py --base compares with a
//     tree before the change byte for byte (the flag is set through a requires-check, so this file compiles against that tree).
//   gm_loop_ir <output folder> [--gpu <folder>]
// --gpu also writes GL-01's inputs (reports/GmLoop-files/gl01): the big programs' written and apple modules, their buffers and the
// words each must leave (the written form's CPU run), as MslArrayPtr's probe revision 02 reads a manifest, plus pipeline timing.
#define main seg_shader_ir_main
#include "seg_shader_ir.cpp"
#undef main

#include "spirv_profile.h"

namespace {
namespace gm {

template <class P> constexpr bool has_flag() {
    return requires(P& q) { q.search_tables_in_loops = true; };
}
template <class P> void set_flag(P& p, bool on) {
    if constexpr (has_flag<P>()) p.search_tables_in_loops = on;
    else if (on) throw std::runtime_error("this tree has no Profile::search_tables_in_loops");
}
constexpr bool kTree{has_flag<Profile>()};   // (false: a tree before the change, only the off forms)

enum class Form { Written, Intel, Apple, Both };
constexpr std::array<const char*, 4> kFormNames{"written", "intel", "apple", "both"};

std::vector<u32> emit_form(const std::function<void(Fixture&)>& build, Profile p, const RuntimeInfo& rt, Form form) {
    Fixture f;
    build(f);
    set_flag(p, form == Form::Apple || form == Form::Both);
    Backend::SPIRV::global_table_loop = form == Form::Intel || form == Form::Both;
    std::vector<u32> code;
    try {
        code = emit(f, p, rt);
    } catch (...) {
        Backend::SPIRV::global_table_loop = false;
        throw;
    }
    Backend::SPIRV::global_table_loop = false;
    return code;
}

/// What vk_shader.cpp make_profile gives the translator on this Mac (MoltenVK 1.4.2: no nullDescriptor, the native float add,
/// TexOrder's stored reads, MslDepth's bound)
Profile mac(Profile p) {
    p.emulate_null_descriptors = true;
    p.materialize_image_reads = true;
    p.bound_forwarded_depth = true;
    p.support_float32_atomic_add = true;
    return p;
}

// ---- the big programs ----

/// Global accesses no storage buffer was tracked to: access i at the 64-bit address in c3 + 0x400 + 8i plus 16 bytes a lane, of kind
/// i % 10 (load 32, 64, 128; store 32; atomic add; compare-exchange with the word loaded; 8-bit store; float add; load; store 64).
/// Descriptors: singles single storage buffers (c3 + 0x10 + 16s; descriptor 0 the output too, written directly), then the tables (c0
/// + 0x40 + 16 x the entries before). The loads' and atomics' results go to descriptor 0, out_words(shape) words a lane
struct BigShape {
    std::string name;
    std::vector<u32> tables;
    u32 singles;
    u32 accesses;
};
constexpr u32 kBigLanes{64};
constexpr std::array<u32, 10> kKindWords{1, 2, 4, 0, 1, 1, 0, 1, 1, 0};

u32 out_words(const BigShape& s) {
    u32 n{};
    for (u32 i = 0; i < s.accesses; ++i) n += kKindWords[i % 10];
    return n;
}
u32 table_offset(const BigShape& s, size_t k) {
    u32 before{};
    for (size_t j = 0; j < k; ++j) before += s.tables[j];
    return 0x40 + 16 * before;
}

void build_big(Fixture& f, const BigShape& s) {
    IR::Block& b{f.block()};
    f.program.stage = Stage::Compute;
    f.program.workgroup_size = {kBigLanes, 1, 1};
    f.single(b);
    IR::IREmitter ir{b};
    using Op = IR::Opcode;
    const IR::U32 w{ir.IAdd(ir.IMul(ir.WorkgroupIdX(), ir.Imm32(kBigLanes)), ir.LocalInvocationIdX())};
    const IR::U64 lane_bytes{ir.UConvert(64, IR::U32{ir.ShiftLeftLogical(w, ir.Imm32(4u))})};
    const IR::U32 out_base{ir.IMul(w, ir.Imm32(out_words(s) * 4))};
    const IR::Value d0{ir.Imm32(0u)};
    u32 slot{};
    const auto put{[&](const IR::Value& v) { append(b, Op::WriteStorage32, {d0, ir.IAdd(out_base, ir.Imm32(4 * slot++)), v}); }};
    for (u32 i = 0; i < s.accesses; ++i) {
        const IR::U64 base{ir.PackUint2x32(ir.CompositeConstruct(ir.GetCbuf(ir.Imm32(3u), ir.Imm32(0x400u + 8 * i)),
                                                                  ir.GetCbuf(ir.Imm32(3u), ir.Imm32(0x404u + 8 * i))))};
        const IR::U64 a{ir.IAdd(base, lane_bytes)};
        const auto at{[&](u32 n) { return IR::U64{ir.IAdd(a, ir.Imm64(u64{n}))}; }};
        switch (i % 10) {
        case 0: put(ir.LoadGlobal32(a)); break;
        case 1: {
            const IR::Value v{ir.LoadGlobal64(a)};
            for (u32 c = 0; c < 2; ++c) put(ir.CompositeExtract(v, c));
            break;
        }
        case 2: {
            const IR::Value v{ir.LoadGlobal128(a)};
            for (u32 c = 0; c < 4; ++c) put(ir.CompositeExtract(v, c));
            break;
        }
        case 3: ir.WriteGlobal32(a, IR::U32{ir.IAdd(w, ir.Imm32(i))}); break;
        case 4: put(ir.GlobalAtomicIAdd(at(4), ir.Imm32(3u))); break;
        case 5: {
            const IR::U32 expected{ir.LoadGlobal32(at(8))};
            put(ir.GlobalAtomicCompareExchange(at(8), expected, ir.Imm32(0x600du + i)));
            break;
        }
        case 6: ir.WriteGlobalU8(at(1), w); break;
        case 7: put(ir.BitCast<IR::U32>(IR::F32{ir.GlobalAtomicF32Add(at(12), ir.Imm32(1.5f))})); break;
        case 8: put(ir.LoadGlobal32(at(12))); break;
        default: ir.WriteGlobal64(a, ir.CompositeConstruct(w, ir.Imm32(i))); break;
        }
    }
    ir.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Compute, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    add_cbuf(f.program.info, 0);   // (c0 the tables', read by the back end alone; c3 the program's)
    add_cbuf(f.program.info, 3);
    f.program.info.used_constant_buffer_types |= IR::Type::U32 | IR::Type::U32x2;
    for (u32 i = 0; i < s.singles; ++i) f.program.info.storage_buffers_descriptors.push_back({3, 0x10 + 16 * i, 1, true});
    for (size_t k = 0; k < s.tables.size(); ++k)
        f.program.info.storage_buffers_descriptors.push_back({0, table_offset(s, k), s.tables[k], true});
}

/// The big programs' memory: entry e of table k at kBigTable + k * 2^28 + e * 64 KB, 4096 bytes, its size word 4096, or 0 for
/// e % 9 == 4 (the binding's own length is the end) or 2048 for e % 11 == 7 (its second half is not this entry's); single s >= 1 at
/// kBigSingle + s * 64 KB, 4096 bytes; descriptor 0 (the output) apart. Access 0 goes to table 0's last entry (the loop's every
/// turn), i % 7 == 6 to no buffer at all (the miss path), i % 5 == 4 to a single buffer, the rest to entry (13i + 5) % entries of
/// table i % tables; each to one of the four 1024-byte quarters, so that two lanes never share a word. Every word 3 mod 4 (the
/// float add's) a float exact through the adds; the rest a pattern
constexpr u64 kBigTable{0x2000000000ull}, kBigSingle{0x2800000000ull}, kBigOut{0x2f00000000ull}, kBigMiss{0x3800000000ull};

struct BigData {
    std::vector<u32> c0, c3;
    std::vector<std::vector<u32>> singles;               // (singles[0]: the output, zeros)
    std::vector<std::vector<std::vector<u32>>> entries;  // (by table, by entry: 1024 words)
};
u32 entry_size(u32 e) { return e % 9 == 4 ? 0u : e % 11 == 7 ? 2048u : 4096u; }
std::vector<u32> buffer_words(u32 id) {
    std::vector<u32> v(1024);
    for (u32 i = 0; i < 1024; ++i) {
        if (i % 4 == 3) {
            const float x{static_cast<float>(i % 64) * 0.5f - 8.0f};
            std::memcpy(&v[i], &x, 4);
        } else {
            v[i] = 0x51000000u + id * 0x1000u + i;
        }
    }
    return v;
}
BigData big_data(const BigShape& s) {
    BigData d;
    u32 entries{};
    for (const u32 t : s.tables) entries += t;
    d.c0.assign((0x40 + 16 * entries) / 4, 0);
    d.c3.assign((0x400 + 8 * s.accesses) / 4, 0);
    d.singles.push_back(std::vector<u32>(kBigLanes * out_words(s), 0));
    for (u32 i = 1; i < s.singles; ++i) d.singles.push_back(buffer_words(0x100 + i));
    const auto set64{[](std::vector<u32>& v, u32 byte, u64 x) {
        v[byte / 4] = static_cast<u32>(x);
        v[byte / 4 + 1] = static_cast<u32>(x >> 32);
    }};
    for (u32 i = 0; i < s.singles; ++i) {
        set64(d.c3, 0x10 + 16 * i, i == 0 ? kBigOut : kBigSingle + i * 0x10000ull);
        d.c3[(0x18 + 16 * i) / 4] = i == 0 ? kBigLanes * out_words(s) * 4 : 4096u;
    }
    const auto entry_address{[](size_t k, u32 e) { return kBigTable + (u64{k} << 28) + u64{e} * 0x10000ull; }};
    d.entries.resize(s.tables.size());
    for (size_t k = 0; k < s.tables.size(); ++k) {
        for (u32 e = 0; e < s.tables[k]; ++e) {
            const u32 at{table_offset(s, k) + 16 * e};
            set64(d.c0, at, entry_address(k, e));
            d.c0[at / 4 + 2] = entry_size(e);
            d.entries[k].push_back(buffer_words(static_cast<u32>(k * 0x200 + e)));
        }
    }
    for (u32 i = 0; i < s.accesses; ++i) {
        const u64 quarter{u64{i / 3 % 4} * 1024};
        u64 address;
        if (i == 0) address = entry_address(0, s.tables[0] - 1);
        else if (i % 7 == 6) address = kBigMiss + u64{i} * 0x10000ull;
        else if (s.singles > 1 && i % 5 == 4) address = kBigSingle + u64{1 + i / 5 % (s.singles - 1)} * 0x10000ull;
        else address = entry_address(i % s.tables.size(), (13 * i + 5) % s.tables[i % s.tables.size()]);
        set64(d.c3, 0x400 + 8 * i, address + quarter);
    }
    return d;
}

struct Bindings {
    u32 c0, c3;
    std::vector<u32> singles, tables;
};
Bindings big_bindings(const std::vector<u32>& code, const BigShape& s) {
    const Module parsed{parse(code)};
    Bindings b{binding_named(parsed, "c0"), binding_named(parsed, "c3"), {}, {}};
    for (u32 i = 0; i < s.singles; ++i) b.singles.push_back(binding_named(parsed, "ssbo" + std::to_string(i)));
    for (size_t k = 0; k < s.tables.size(); ++k) b.tables.push_back(binding_named(parsed, "ssbo_table" + std::to_string(k)));
    bool found{b.c0 != ~0u && b.c3 != ~0u};
    for (const u32 x : b.singles) found = found && x != ~0u;
    for (const u32 x : b.tables) found = found && x != ~0u;
    if (!found) throw std::runtime_error(s.name + ": a binding not found");
    return b;
}

/// The program run on the CPU, kBigLanes lanes: the output, singles 1.., every entry (its pieces joined), then the storage reads past
/// a range, reads at zero, writes past and atomics; *steps the instructions run. pieces: each entry bound as that many equal pieces
std::vector<u32> big_run(const std::vector<u32>& code, const BigShape& s, u32 pieces, size_t* steps) {
    const Bindings b{big_bindings(code, s)};
    const BigData d{big_data(s)};
    spirv_run::Machine m{code};
    m.uniform[b.c0] = d.c0;
    m.uniform[b.c3] = d.c3;
    for (u32 i = 0; i < s.singles; ++i) m.storage[b.singles[i]] = d.singles[i];
    for (size_t k = 0; k < s.tables.size(); ++k) {
        for (u32 e = 0; e < s.tables[k]; ++e) {
            const std::vector<u32>& words{d.entries[k][e]};
            if (!pieces) {
                m.storage_elements[{b.tables[k], e}] = words;
                continue;
            }
            const u32 per{1024 / pieces};
            for (u32 j = 0; j < pieces; ++j) {
                m.storage_elements[{b.tables[k], e * pieces + j}] = std::vector<u32>(words.begin() + j * per, words.begin() + (j + 1) * per);
                m.storage_range[{b.tables[k], e * pieces + j}] = per * 4;
            }
        }
    }
    m.push.assign(64, 0);   // (the page table's address: 0, none)
    for (u32 l = 0; l < kBigLanes; ++l) m.RunEntry({0, 0, 0}, {l, 0, 0});
    std::vector<u32> out{m.storage.at(b.singles[0])};
    for (u32 i = 1; i < s.singles; ++i) out.insert(out.end(), m.storage.at(b.singles[i]).begin(), m.storage.at(b.singles[i]).end());
    for (size_t k = 0; k < s.tables.size(); ++k) {
        for (u32 e = 0; e < s.tables[k]; ++e) {
            for (u32 j = 0; j < std::max(pieces, 1u); ++j) {
                const std::vector<u32>& words{m.storage_elements.at({b.tables[k], pieces ? e * pieces + j : e})};
                out.insert(out.end(), words.begin(), words.end());
            }
        }
    }
    for (const size_t n : {m.storage_reads_past, m.storage_reads_at_zero, m.storage_writes_past, m.atomics}) out.push_back(static_cast<u32>(n));
    if (steps) *steps = m.steps;
    return out;
}

// ---- the checks ----

struct Loops {
    u32 dont_unroll{}, other{};
};
Loops loops_of(const std::vector<u32>& code) {
    Loops l;
    for (size_t at = 5; at < code.size();) {
        const u32 count{code[at] >> 16}, op{code[at] & 0xffffu};
        if (count == 0) break;
        if (op == static_cast<u32>(spv::Op::OpLoopMerge)) (code[at + 3] & spv::LoopControlDontUnrollMask ? l.dont_unroll : l.other)++;
        at += count;
    }
    return l;
}

void measure(const std::string& program, const std::string& profile, Form form, const std::vector<u32>& code) {
    const spirv_profile::Counts c{spirv_profile::count(code.data(), code.size())};
    if (!c.ok) fail(program, "spirv_profile::count could not read the module");
    const Loops l{loops_of(code)};
    std::printf("MEASURE program=%s profile=%s form=%s words=%llu inlined=%llu functions=%u calls=%u loops_dont_unroll=%u loops_other=%u "
                "largest=%llu top_copies=%llu top_words=%llu\n", program.c_str(), profile.c_str(), kFormNames[static_cast<int>(form)],
                (unsigned long long)c.words, (unsigned long long)c.inlined, c.functions, c.calls, l.dont_unroll, l.other,
                (unsigned long long)c.largest_words, (unsigned long long)c.top_copies, (unsigned long long)c.top_words);
}

using Runner = std::function<std::vector<u32>(const std::vector<u32>&, size_t*)>;

struct Program {
    std::string name;
    std::function<void(Fixture&)> build;
    RuntimeInfo rt;
    u32 tables;      // (tables the program searches)
    bool stores;     // (Info::stores_global_memory: the 18 fallbacks, else the 6 loads' and stores')
    Runner run;      // (empty: not run)
};

/// One program in one profile: every form emitted and measured; both's module apple's byte for byte; the loops where each form puts
/// them; every form's CPU run the written-out one's
void check_program(const Program& prog, const std::string& profile_name, const Profile& profile) {
    std::array<std::vector<u32>, 4> code;
    const int forms{kTree ? 4 : 2};
    for (int f = 0; f < forms; ++f) {
        const Form form{static_cast<Form>(f)};
        code[f] = emit_form(prog.build, profile, prog.rt, form);
        const std::string module{prog.name + "-" + profile_name + "-" + kFormNames[f]};
        save((f < 2 ? "off-" : "on-") + module, code[f]);
        measure(prog.name, profile_name, form, code[f]);
    }
    // (the fallbacks: 3 loads and 3 stores, and with global stores 9 atomics, the compare-exchange, the 8/16-bit store and the float
    // add; Intel's form leaves the last two written out)
    const u32 functions{prog.stores ? 18u : 6u};
    const u32 want_intel{(prog.stores ? functions - 2 : functions) * prog.tables};
    const Loops written{loops_of(code[0])}, intel{loops_of(code[1])};
    if (written.dont_unroll != 0) fail(prog.name, "the written-out form has a DontUnroll loop");
    if (intel.dont_unroll != want_intel)
        fail(prog.name, profile_name + ": Intel's form has " + std::to_string(intel.dont_unroll) + " table loops, not " + std::to_string(want_intel));
    if (kTree) {
        const Loops apple{loops_of(code[2])};
        if (apple.dont_unroll != functions * prog.tables)
            fail(prog.name, profile_name + ": the profile's form has " + std::to_string(apple.dont_unroll) + " table loops, not " +
                                std::to_string(functions * prog.tables));
        if (code[3] != code[2]) fail(prog.name, profile_name + ": both switches together differ from the profile's flag alone");
        if (emit_form(prog.build, profile, prog.rt, Form::Apple) != code[2]) fail(prog.name, profile_name + ": a second emission differs");
    }
    if (!prog.run) return;
    std::array<std::vector<u32>, 4> runs;
    std::array<size_t, 4> steps{};
    bool same{true};
    for (int f = 0; f < forms; ++f) {
        runs[f] = prog.run(code[f], &steps[f]);
        same = same && runs[f] == runs[0];
    }
    if (!same) fail(prog.name, profile_name + ": a form's CPU run differs from the written-out form's");
    const u32 atomics{runs[0].empty() ? 0u : runs[0].back()};
    const u32 writes_past{runs[0].size() < 2 ? 0u : runs[0][runs[0].size() - 2]};
    std::printf("CPURUN program=%s profile=%s forms=%d same=%d words=%zu atomics=%u writes_past=%u steps=%zu,%zu,%zu,%zu\n", prog.name.c_str(),
                profile_name.c_str(), forms, same ? 1 : 0, runs[0].size(), atomics, writes_past, steps[0], steps[1], steps[2], steps[3]);
}

/// Every program of seg_shader_ir.cpp without a storage buffer table: the profile's flag changes no word
void check_flag_alone(const Profile& renderer) {
    if (!kTree) return;
    const std::vector<std::pair<std::string, std::function<void(Fixture&)>>> programs{
        {"storage", [](Fixture& f) { build_storage(f, true); }}, {"storage-narrow", [](Fixture& f) { build_storage(f, false); }},
        {"fragment", build_fragment}, {"texel", build_texel}, {"arm-e", build_arm_e},
        {"codec", [](Fixture& f) { build_texel_codec(f, 1); }}, {"probe", [](Fixture& f) { build_texel_codec(f, 0); }},
        {"storage-run", build_storage_run}, {"texel-run", build_texel_run}, {"cas-run", build_cas_run}, {"images", build_images}};
    size_t same{};
    for (const auto& [name, build] : programs) {
        for (const auto& [pname, p] : {std::pair<std::string, Profile>{"renderer", renderer}, {"mac", mac(renderer)}}) {
            if (emit_form(build, p, {}, Form::Apple) != emit_form(build, p, {}, Form::Written)) fail(name, pname + ": the flag changed it");
            else ++same;
        }
    }
    std::printf("FLAG programs=%zu profiles=2 same=%zu of %zu: the profile's flag alone changes no program without a table\n",
                programs.size(), same, programs.size() * 2);
}

// ---- GL-01's inputs (MslArrayPtr's probe revision 02 manifest; each case's pipeline creation timed by the GL-01 probe) ----
namespace gpu {
constexpr u32 kGuard{0x42424242u};
constexpr u32 kGap{256};
std::filesystem::path dir;
std::string manifest;
int next_buffer{};

void put_words(const std::string& file, const std::vector<u32>& words) {
    std::ofstream f(dir / file, std::ios::binary);
    f.write(reinterpret_cast<const char*>(words.data()), static_cast<std::streamsize>(words.size() * 4));
    if (!f) throw std::runtime_error("cannot write " + file);
}
void line(const std::string& text) { manifest += text + "\n"; }
int buffer(const std::string& stem, const std::vector<u32>& payload, const std::vector<u32>& expect) {
    const int id{next_buffer++};
    const u32 gap{kGap / 4};
    std::vector<u32> words(gap, kGuard), after(gap, kGuard);
    words.insert(words.end(), payload.begin(), payload.end());
    words.insert(words.end(), gap, kGuard);
    after.insert(after.end(), expect.begin(), expect.end());
    after.insert(after.end(), gap, kGuard);
    if (after.size() != words.size()) throw std::runtime_error(stem + ": expected words of another size");
    put_words(stem + ".in.bin", words);
    put_words(stem + ".expect.bin", after);
    line("buffer id=" + std::to_string(id) + " bytes=" + std::to_string(words.size() * 4) + " file=" + stem + ".in.bin expect=" + stem +
         ".expect.bin");
    return id;
}
std::string bind_at(const char* kind, u32 binding, u32 element, int id, u64 range, const std::string& extra) {
    return std::string(kind) + " binding=" + std::to_string(binding) + " element=" + std::to_string(element) + " buffer=" +
           std::to_string(id) + " offset=" + std::to_string(kGap) + " range=" + std::to_string(range) + extra;
}

/// One case: module (its words written as <module>.spv), the shape's buffers, and the words the written-out form's CPU run leaves
void big_case(const std::string& name, const std::string& module, const std::vector<u32>& code, const BigShape& s,
              const std::vector<u32>& expect) {
    std::ofstream file(dir / (module + ".spv"), std::ios::binary);
    file.write(reinterpret_cast<const char*>(code.data()), static_cast<std::streamsize>(code.size() * 4));
    if (!file) throw std::runtime_error("cannot write " + module);
    line("module name=" + module + " file=" + module + ".spv stage=compute");
    const Bindings b{big_bindings(code, s)};
    const BigData d{big_data(s)};
    line("case name=" + name + " arm=G module=" + module + " kind=compute groups=1 repeat=1 layout=set");
    line("push draw=0 words=" + [] {
        std::string z;
        for (int i = 0; i < 64; ++i) z += i ? ",0" : "0";
        return z;
    }());
    u32 write{};
    line(bind_at("uniform", b.c0, 0, buffer(name + ".c0", d.c0, d.c0), d.c0.size() * 4ull, " write=" + std::to_string(write++)));
    line(bind_at("uniform", b.c3, 0, buffer(name + ".c3", d.c3, d.c3), d.c3.size() * 4ull, " write=" + std::to_string(write++)));
    size_t at{};
    for (u32 i = 0; i < s.singles; ++i) {
        const std::vector<u32> after(expect.begin() + static_cast<std::ptrdiff_t>(at),
                                     expect.begin() + static_cast<std::ptrdiff_t>(at + d.singles[i].size()));
        at += d.singles[i].size();
        line(bind_at("storage", b.singles[i], 0, buffer(name + ".s" + std::to_string(i), d.singles[i], after), d.singles[i].size() * 4ull,
                     " write=" + std::to_string(write++)));
    }
    for (size_t k = 0; k < s.tables.size(); ++k) {
        const u32 w{write++};
        for (u32 e = 0; e < s.tables[k]; ++e) {
            const std::vector<u32> after(expect.begin() + static_cast<std::ptrdiff_t>(at), expect.begin() + static_cast<std::ptrdiff_t>(at + 1024));
            at += 1024;
            line(bind_at("storage", b.tables[k], e, buffer(name + ".t" + std::to_string(k) + "e" + std::to_string(e), d.entries[k][e], after),
                         4096, " count=" + std::to_string(s.tables[k]) + " write=" + std::to_string(w)));
        }
    }
    if (at + 4 != expect.size()) throw std::runtime_error(name + ": the CPU run's words do not cover the buffers");
    line("end");
    std::printf("GEN case=%s module=%s words=%zu inlined=%llu atomics=%u reads_past=%u writes_past=%u\n", name.c_str(), module.c_str(),
                code.size(), (unsigned long long)spirv_profile::count(code.data(), code.size()).inlined, expect.back(),
                expect[expect.size() - 4], expect[expect.size() - 2]);
}
}  // namespace gpu

}  // namespace gm
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2 && !(argc == 4 && std::strcmp(argv[2], "--gpu") == 0)) {
        std::fprintf(stderr, "usage: gm_loop_ir <output folder> [--gpu <folder>]\n");
        return 2;
    }
    out_dir = argv[1];
    std::filesystem::create_directories(out_dir);
    using namespace gm;
    using Kind = SegEntry::Kind;
    try {
        const Profile renderer{renderer_profile()};
        Profile native_fadd{renderer};
        native_fadd.support_float32_atomic_add = true;
        Profile narrow{renderer};   // (no 8- or 16-bit storage, no 64-bit atomics)
        narrow.support_int8 = narrow.support_int16 = false;
        narrow.support_storage_buffer_8bit = narrow.support_storage_buffer_16bit = false;
        narrow.support_uniform_and_storage_buffer_8bit = narrow.support_uniform_and_storage_buffer_16bit = false;
        narrow.support_int64_atomics = false;
        Profile aligned64{renderer};
        aligned64.min_ssbo_alignment = 64;
        const std::vector<std::pair<std::string, Profile>> profiles{
            {"renderer", renderer}, {"native-fadd", native_fadd}, {"narrow", narrow}, {"aligned64", aligned64},
            {"null", with_null(renderer)}, {"mac", mac(renderer)}};
        const BigShape big{"big", {70}, 16, 46};          // (the culling programs' shape: 46 accesses, ~70 entries, SpvSize section 1)
        const BigShape two{"big-two", {24, 12}, 4, 30};   // (two tables)
        const auto table_runner{[](const std::vector<u32>& code, size_t*) { return table_run(code, 256); }};
        const auto big_runner{[](const BigShape& s, u32 pieces) {
            return Runner{[s, pieces](const std::vector<u32>& code, size_t* steps) { return big_run(code, s, pieces, steps); }};
        }};
        RuntimeInfo global_seg{};
        global_seg.segmented = {{Kind::Storage, 0, 3}, {Kind::Table, 1, 2}};
        RuntimeInfo big_seg{};
        big_seg.segmented = {{Kind::Table, static_cast<u16>(big.singles), 2}};
        const std::vector<Program> programs{
            {"table-run", build_table_run, {}, 1, true, table_runner},
            {"global", [](Fixture& f) { build_global(f, false); }, {}, 1, true, table_runner},
            {"global-native", [](Fixture& f) { build_global(f, true); }, {}, 1, true, table_runner},
            {"global-seg", [](Fixture& f) { build_global(f, false); }, global_seg, 1, true, {}},
            {"big", [big](Fixture& f) { build_big(f, big); }, {}, 1, true, big_runner(big, 0)},
            {"big-seg", [big](Fixture& f) { build_big(f, big); }, big_seg, 1, true, big_runner(big, 2)},
            {"big-two", [two](Fixture& f) { build_big(f, two); }, {}, 2, true, big_runner(two, 0)}};
        for (const Program& prog : programs)
            for (const auto& [pname, p] : profiles) check_program(prog, pname, p);
        check_flag_alone(renderer);
        if (argc == 4) {
            if (!kTree) throw std::runtime_error("--gpu needs Profile::search_tables_in_loops");
            gpu::dir = argv[3];
            std::filesystem::create_directories(gpu::dir);
            // (this Mac's profile; the loop forms first, then the written-out ones, smaller first: a written-out compile that runs
            // past the route's time, or ends in a compiler-service failure, leaves the loop forms measured)
            const Profile m{mac(renderer)};
            struct Made {
                BigShape shape;
                std::vector<u32> written, looped, expect;
            };
            std::vector<Made> made;
            for (const BigShape& s : {two, big}) {
                const auto build{[s](Fixture& f) { build_big(f, s); }};
                Made x{s, emit_form(build, m, {}, Form::Written), emit_form(build, m, {}, Form::Apple), {}};
                x.expect = big_run(x.written, s, 0, nullptr);
                if (big_run(x.looped, s, 0, nullptr) != x.expect) throw std::runtime_error(s.name + ": the GPU inputs' CPU runs differ");
                made.push_back(std::move(x));
            }
            for (const Made& x : made) gpu::big_case("gl-" + x.shape.name + "-loop", "gl-" + x.shape.name + "-loop", x.looped, x.shape, x.expect);
            for (const Made& x : made)
                gpu::big_case("gl-" + x.shape.name + "-written", "gl-" + x.shape.name + "-written", x.written, x.shape, x.expect);
            std::ofstream manifest(gpu::dir / "manifest.txt", std::ios::binary);
            manifest << gpu::manifest;
            if (!manifest) throw std::runtime_error("cannot write manifest.txt");
        }
    } catch (const std::exception& e) {
        std::printf("FAIL: %s\n", e.what());
        return 1;
    }
    if (failures) {
        std::printf("%d failures\n", failures);
        return 1;
    }
    std::printf("PASS\n");
    return 0;
}
