// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, LocalMemBuffer, reports/2026-11-14-local-mem-buffer.md) Profile::zero_local_memory_by_loop through the real back end,
// without game files or a GPU, for tests/test_local_zero.py. Local memory (Maxwell LDL/STL) is a Private array of the declared
// size with an OpConstantNull initializer (spirv_emit_context.cpp DefineLocalMemory), which SPIRV-Cross (MoltenVK) writes out
// element by element; with the flag, local memory indexed at a computed word has no initializer and main zeroes it in a loop
// before the program's first block (emit_spirv.cpp DefineMain). This fixture builds programs that use local memory as the
// frontend translates LDL and STL (load_store_local_shared.cpp: a load guarded by its byte offset against the declared size, 8 and
// 16-bit stores as a read, an insert and a write, 64 and 128-bit accesses word by word; sizes 6 bytes to 256 KiB; offsets from a
// constant buffer, or immediates), in compute, vertex and fragment stages, and the mesh fallback's compute and generated vertex
// stages, each emitted with the flag off and on in two profiles, and:
//   - CPURUN lines: compute, vertex and fragment programs run on the CPU (tests/spirv_run.h), every Private word without an
//     initializer starting as a pattern (Machine::undefined_word), against a model of the window (the frontend's rules on a zeroed
//     array): every output word equal, in both forms;
//   - MODULE lines: each module's words, Private arrays with a null initializer, loops, and whether main opens with the counter's
//     block alone (the zero loop's);
//   - FLAG lines: the flag alone changes no program of seg_shader_ir.cpp (none uses local memory) and no program whose local memory
//     is indexed only at constant words;
//   - the off forms are saved as off-*.spv, which test_local_zero.py --base compares with a tree before the change byte for byte
//     (the flag is set through a requires-check, so this file compiles against that tree).
//   local_zero_ir <output folder> [--nozero]
// --nozero (with EDEN_NX2_LOCAL_ZERO=0 in the environment: no initializer and no loop) checks the check: every program's read
// before any write must give the pattern, not 0.
#define main seg_shader_ir_main
#include "seg_shader_ir.cpp"
#undef main

namespace {
namespace lz {

template <class P> constexpr bool has_flag() {
    return requires(P& q) { q.zero_local_memory_by_loop = true; };
}
template <class P> void set_flag(P& p, bool on) {
    if constexpr (has_flag<P>()) p.zero_local_memory_by_loop = on;
    else if (on) throw std::runtime_error("this tree has no Profile::zero_local_memory_by_loop");
}
constexpr bool kTree{has_flag<Profile>()};   // (false: a tree before the change, only the off forms)

constexpr u32 kPattern{0xa5c3e1f7u};   // (an undefined Private word on the CPU)
constexpr u32 kLanes{8};
constexpr u32 kOut{16};                // (output words a lane)
constexpr u32 kSlots{5};               // (offsets a lane: A B C D E)
constexpr u32 kLaneWord{0x30};         // (graphics stages: the lane, from c0)
constexpr u32 kOffsets{0x100};         // (c0: the offsets, slot by slot, lane by lane)

/// What vk_shader.cpp make_profile gives the translator on this Mac (MoltenVK 1.4.2: no nullDescriptor, the native float add,
/// TexOrder's stored reads, MslDepth's bound)
Profile mac(Profile p) {
    p.emulate_null_descriptors = true;
    p.materialize_image_reads = true;
    p.bound_forwarded_depth = true;
    p.support_float32_atomic_add = true;
    return p;
}

// ---- the programs: a script of LDL and STL, built as the frontend translates them and run on a model of the window ----

enum class K { L32, L64, L128, LU8, LS8, LU16, LS16, S32, S64, SU8, SU16 };
struct Step {
    K k;
    u32 slot;
    u32 add;     // (bytes past the slot's offset)
    u32 value;   // (stores: the value, plus the lane)
};

u32 words_of(u32 bytes) {
    return (bytes + 3) / 4;
}

/// The script for a window of `bytes`: a read before any write, 32, 8 and 16-bit stores read back whole and as signed and unsigned
/// pieces, a 64-bit store read as 128 bits, the last word. 6 bytes: two words, the second's last two bytes past the size
std::vector<Step> script(u32 bytes) {
    if (bytes < 64) {
        return {{K::L32, 0, 0, 0},      {K::SU16, 0, 2, 0xbeef}, {K::L32, 0, 0, 0},  {K::L32, 1, 0, 0}, {K::SU8, 1, 1, 0x77},
                {K::L32, 1, 0, 0},      {K::LU8, 1, 2, 0},       {K::LU16, 1, 2, 0}, {K::L64, 0, 0, 0}};
    }
    return {{K::L32, 0, 0, 0},  {K::S32, 1, 0, 0x1000}, {K::L32, 1, 0, 0},  {K::SU8, 1, 1, 0x5a}, {K::L32, 1, 0, 0},
            {K::SU16, 2, 2, 0xbeef}, {K::L32, 2, 0, 0}, {K::LS8, 1, 1, 0}, {K::LU8, 1, 1, 0}, {K::LS16, 2, 2, 0},
            {K::LU16, 2, 2, 0}, {K::S64, 3, 0, 0x2000}, {K::L128, 3, 0, 0}, {K::L32, 4, 0, 0}};
}

/// Each slot's byte offset for a lane (4-aligned, every access inside the array)
std::array<u32, kSlots> offsets_of(u32 bytes, u32 lane) {
    const u32 n{words_of(bytes)};
    if (bytes < 64) return {0, 4, 0, 0, 0};
    return {4 * ((lane * 7 + 3) % n), 4 * ((lane * 5 + 1) % n), 4 * ((lane * 5 + 2) % n), 4 * ((lane * 3) % (n - 3)), 4 * (n - 1)};
}

/// Maxwell's local memory as the frontend translates it (load_store_local_shared.cpp), on an array of ceil(size / 4) words that
/// starts at zero: a word read at byte offset o is 0 unless o < size (unsigned); a store writes word o >> 2 (arithmetic) unchecked
struct Window {
    u32 size;
    std::vector<u32> words;
    explicit Window(u32 bytes) : size{bytes}, words(words_of(bytes), 0) {}
    u32& at(u32 offset) { return words.at(static_cast<u32>(static_cast<std::int32_t>(offset) >> 2)); }
    u32 load(u32 offset) { return offset < size ? at(offset) : 0; }
};

u32 extract(u32 word, u32 offset, u32 bits, bool is_signed) {
    const u32 shift{(offset << 3) & (bits == 8 ? 24u : 16u)};
    const u32 v{(word >> shift) & ((1u << bits) - 1)};
    return is_signed && (v >> (bits - 1)) ? v | ~((1u << bits) - 1) : v;
}
u32 insert(u32 word, u32 value, u32 offset, u32 bits) {
    const u32 shift{(offset << 3) & (bits == 8 ? 24u : 16u)};
    const u32 mask{((1u << bits) - 1) << shift};
    return (word & ~mask) | ((value << shift) & mask);
}

/// The output words the script leaves, lane by lane (kOut a lane, the rest 0); computed: each lane's offsets, else lane 0's
std::vector<u32> reference(u32 bytes, bool computed) {
    std::vector<u32> out(kLanes * kOut, 0);
    for (u32 lane = 0; lane < kLanes; ++lane) {
        Window w{bytes};
        const std::array<u32, kSlots> o{offsets_of(bytes, computed ? lane : 0)};
        u32 slot{};
        const auto put{[&](u32 v) { out.at(lane * kOut + slot++) = v; }};
        for (const Step& s : script(bytes)) {
            const u32 at{o[s.slot] + s.add};
            const u32 v{s.value + lane};
            switch (s.k) {
            case K::L32: put(w.load(at)); break;
            case K::L64: for (u32 i = 0; i < 2; ++i) put(w.load(at + 4 * i)); break;
            case K::L128: for (u32 i = 0; i < 4; ++i) put(w.load(at + 4 * i)); break;
            case K::LU8: put(extract(w.load(at), at, 8, false)); break;
            case K::LS8: put(extract(w.load(at), at, 8, true)); break;
            case K::LU16: put(extract(w.load(at), at, 16, false)); break;
            case K::LS16: put(extract(w.load(at), at, 16, true)); break;
            case K::S32: w.at(at) = v; break;
            case K::S64: w.at(at) = v, w.at(at + 4) = v + 1; break;
            case K::SU8: w.at(at) = insert(w.at(at), v, at, 8); break;
            case K::SU16: w.at(at) = insert(w.at(at), v, at, 16); break;
            }
        }
    }
    return out;
}

/// The program: the script built as the frontend's LDL and STL translations, each loaded word written to storage buffer 0 at
/// (lane * kOut + i) * 4. computed: offsets from c0 (kOffsets + 4 * (slot * kLanes + lane)); else lane 0's, as immediates (and
/// what constant propagation makes of them: the pieces' offsets immediates too)
void build_local(Fixture& f, Stage stage, u32 bytes, bool computed) {
    IR::Block& b{f.block()};
    const bool workgroups{stage == Stage::Compute || stage == Stage::Mesh};
    f.program.stage = stage;
    f.program.workgroup_size = workgroups ? std::array<u32, 3>{kLanes, 1, 1} : std::array<u32, 3>{1, 1, 1};
    f.program.local_memory_size = bytes;
    if (stage == Stage::Mesh) {   // (as tests/seg_shader_ir.cpp build_presence_stage's mesh stage)
        f.program.mesh.payload_words = 1;
        f.program.mesh.max_vertices = 1;
        f.program.mesh.max_primitives = 1;
        f.program.output_vertices = 1;
    }
    f.single(b);
    IR::IREmitter ir{b};
    if (stage == Stage::Mesh) ir.Prologue();   // (as the frontend's: the mesh fallback declares its epilogue's variables there)
    using Op = IR::Opcode;
    const IR::U32 lane{workgroups ? ir.LocalInvocationIdX() : ir.GetCbuf(ir.Imm32(0u), ir.Imm32(kLaneWord))};
    const std::array<u32, kSlots> fixed{offsets_of(bytes, 0)};
    const auto plus{[&](const IR::U32& a, u32 k) -> IR::U32 {
        if (a.IsImmediate()) return ir.Imm32(a.U32() + k);
        return k ? IR::U32{ir.IAdd(a, ir.Imm32(k))} : a;
    }};
    const auto offset{[&](u32 slot, u32 add) -> IR::U32 {
        if (!computed) return ir.Imm32(fixed[slot] + add);
        const IR::U32 at{ir.IAdd(ir.Imm32(kOffsets + 4 * slot * kLanes), ir.ShiftLeftLogical(lane, ir.Imm32(2u)))};
        return plus(ir.GetCbuf(ir.Imm32(0u), at), add);
    }};
    // (load_store_local_shared.cpp WordOffset and LoadLocal)
    const auto word_of{[&](const IR::U32& o) -> IR::U32 {
        return o.IsImmediate() ? ir.Imm32(o.U32() / 4) : IR::U32{ir.ShiftRightArithmetic(o, ir.Imm32(2u))};
    }};
    const auto load{[&](const IR::U32& word, const IR::U32& o) {
        const IR::U1 in_bounds{ir.ILessThan(o, ir.Imm32(bytes), false)};
        return IR::U32{ir.Select(in_bounds, ir.LoadLocal(word), ir.Imm32(0u))};
    }};
    const auto piece{[&](const IR::U32& o, u32 bits) {
        return IR::U32{ir.BitwiseAnd(ir.ShiftLeftLogical(o, ir.Imm32(3u)), ir.Imm32(bits == 8 ? 24u : 16u))};
    }};
    const IR::Value d0{ir.Imm32(0u)};
    const IR::U32 out_base{ir.IMul(lane, ir.Imm32(kOut * 4))};
    u32 out{};
    const auto put{[&](const IR::U32& v) {
        const IR::U32 at{ir.IAdd(out_base, ir.Imm32(4 * out++))};
        append(b, Op::WriteStorage32, {d0, at, v});
    }};
    for (const Step& s : script(bytes)) {
        const IR::U32 o{offset(s.slot, s.add)};
        const IR::U32 word{word_of(o)};
        const IR::U32 v{ir.IAdd(ir.Imm32(s.value), lane)};
        if (o.IsImmediate() && o.U32() >= bytes && (s.k == K::S32 || s.k == K::S64 || s.k == K::SU8 || s.k == K::SU16))
            continue;   // (STL: a store at an immediate offset past the size is dropped)
        switch (s.k) {
        case K::L32: put(load(word, o)); break;
        case K::L64:
        case K::L128:
            for (u32 i = 0; i < (s.k == K::L64 ? 2u : 4u); ++i) put(load(plus(word, i), plus(o, 4 * i)));
            break;
        case K::LU8:
        case K::LS8: put(ir.BitFieldExtract(load(word, o), piece(o, 8), ir.Imm32(8u), s.k == K::LS8)); break;
        case K::LU16:
        case K::LS16: put(ir.BitFieldExtract(load(word, o), piece(o, 16), ir.Imm32(16u), s.k == K::LS16)); break;
        case K::S32: ir.WriteLocal(word, v); break;
        case K::S64:
            ir.WriteLocal(word, v);
            ir.WriteLocal(plus(word, 1), IR::U32{ir.IAdd(v, ir.Imm32(1u))});
            break;
        case K::SU8: ir.WriteLocal(word, ir.BitFieldInsert(ir.LoadLocal(word), v, piece(o, 8), ir.Imm32(8u))); break;
        case K::SU16: ir.WriteLocal(word, ir.BitFieldInsert(ir.LoadLocal(word), v, piece(o, 16), ir.Imm32(16u))); break;
        }
    }
    if (out > kOut) throw std::runtime_error("a script with more outputs than kOut");
    IR::IREmitter tail{b};
    tail.Epilogue();
    f.finish();
    TestEnvironment env{stage, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    add_cbuf(f.program.info, 0);
    f.program.info.used_constant_buffer_types |= IR::Type::U32;
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
}

/// The mesh fallback's stages with local memory (computed offsets, compute's script): the mesh program as a compute stage, and
/// the generated vertex stage made from it (its Info emptied, as vk_shader.cpp translate_mesh_into does)
void build_mesh(Fixture& f, u32 bytes, bool generated_vertex) {
    build_local(f, Stage::Mesh, bytes, true);
    if (generated_vertex) {
        f.program.info = Info{};
        f.program.stage = Stage::VertexB;
    }
}
RuntimeInfo mesh_runtime(bool generated_vertex) {
    RuntimeInfo rt{};
    rt.mesh_fallback = true;
    rt.mesh_fallback_vertex = generated_vertex;
    rt.mesh_fallback_capacity = Backend::SPIRV::MESH_FALLBACK_CAPACITY;
    return rt;
}

// ---- the modules ----

/// What a module holds of local memory's two forms: Private arrays with an OpConstantNull initializer, loops, and whether the
/// entry point's first block is OpLabel, OpVariable (Function) and OpBranch only (the zero loop's)
struct Shape {
    u32 null_privates{};
    u32 loops{};
    bool loop_block{};
};
Shape shape_of(const std::vector<u32>& code) {
    Shape s;
    std::set<u32> arrays, nulls;
    u32 entry{};
    bool in_entry{}, first_label{};
    std::vector<u32> entry_block;
    for (size_t at = 5; at < code.size();) {
        const u32 count{code[at] >> 16};
        if (!count) throw std::runtime_error("a malformed module");
        const auto op{static_cast<spv::Op>(code[at] & 0xffff)};
        const u32* w{&code[at + 1]};
        switch (op) {
        case spv::Op::OpEntryPoint: entry = w[1]; break;
        case spv::Op::OpTypeArray: arrays.insert(w[0]); break;
        case spv::Op::OpConstantNull: if (arrays.contains(w[0])) nulls.insert(w[1]); break;
        case spv::Op::OpVariable:
            if (!in_entry && count == 5 && w[2] == static_cast<u32>(spv::StorageClassPrivate) && nulls.contains(w[3])) ++s.null_privates;
            break;
        case spv::Op::OpLoopMerge: ++s.loops; break;
        case spv::Op::OpFunction: in_entry = w[1] == entry; break;
        case spv::Op::OpFunctionEnd: in_entry = false; break;
        default: break;
        }
        if (in_entry && op != spv::Op::OpFunction) {
            if (op == spv::Op::OpLabel) {
                if (first_label) in_entry = false;   // (the second block: the first is complete)
                first_label = true;
            }
            if (in_entry && first_label) entry_block.push_back(static_cast<u32>(op));
        }
        at += count;
    }
    s.loop_block = entry_block == std::vector<u32>{static_cast<u32>(spv::Op::OpLabel), static_cast<u32>(spv::Op::OpVariable),
                                                   static_cast<u32>(spv::Op::OpBranch)};
    return s;
}

/// The program run on the CPU, lane by lane (a compute stage's invocations; a graphics stage once a lane, its lane in c0), every
/// Private word without an initializer starting as kPattern: the output words, then storage writes past a range
std::vector<u32> run(const std::vector<u32>& code, Stage stage, u32 bytes, bool computed, size_t* steps) {
    const Module parsed{parse(code)};
    const u32 c0{binding_named(parsed, "c0")}, out{binding_named(parsed, "ssbo0")};
    if (c0 == ~0u || out == ~0u) throw std::runtime_error("a binding not found");
    spirv_run::Machine m{code};
    m.undefined_word = kPattern;
    std::vector<u32> cbuf(kOffsets / 4 + kSlots * kLanes, 0);
    for (u32 lane = 0; lane < kLanes; ++lane) {
        const std::array<u32, kSlots> o{offsets_of(bytes, computed ? lane : 0)};
        for (u32 slot = 0; slot < kSlots; ++slot) cbuf[kOffsets / 4 + slot * kLanes + lane] = o[slot];
    }
    m.storage[out] = std::vector<u32>(kLanes * kOut, 0);
    m.push.assign(64, 0);
    for (u32 lane = 0; lane < kLanes; ++lane) {
        cbuf[kLaneWord / 4] = stage == Stage::Compute ? 0 : lane;
        m.uniform[c0] = cbuf;
        if (stage == Stage::Compute) m.RunEntry({0, 0, 0}, {lane, 0, 0});
        else m.RunEntry({0, 0, 0}, {0, 0, 0});
    }
    std::vector<u32> result{m.storage.at(out)};
    result.push_back(static_cast<u32>(m.storage_writes_past));
    if (steps) *steps = m.steps;
    return result;
}

const char* stage_name(Stage s) {
    return s == Stage::Compute ? "compute" : s == Stage::VertexB ? "vertex" : s == Stage::Fragment ? "fragment" : "mesh";
}

std::vector<u32> emit_form(const std::function<void(Fixture&)>& build, Profile p, const RuntimeInfo& rt, bool on) {
    Fixture f;
    build(f);
    set_flag(p, on);
    return emit(f, p, rt);
}

struct Case {
    std::string name;
    Stage stage;
    u32 bytes;
    bool computed;
};

/// One program in one profile: both forms emitted and saved, their shapes checked, and (not --nozero) run on the CPU against the
/// model; --nozero: the read before any write gives the pattern in every lane
void check_case(const Case& c, const std::string& pname, const Profile& p, bool nozero) {
    const auto build{[&c](Fixture& f) { build_local(f, c.stage, c.bytes, c.computed); }};
    const std::string base{c.name + "-" + pname};
    std::vector<std::vector<u32>> code{emit_form(build, p, {}, false)};
    if (kTree) code.push_back(emit_form(build, p, {}, true));
    const char* forms[]{"off", "on"};
    std::vector<u32> want{reference(c.bytes, c.computed)};
    want.push_back(0);   // (no storage write past a range)
    const u32 off_loops{shape_of(code[0]).loops};
    for (size_t i = 0; i < code.size(); ++i) {
        save(std::string(nozero ? "nozero-" : "") + forms[i] + "-" + base, code[i]);
        const Shape s{shape_of(code[i])};
        const bool looped{i == 1 && c.computed && !nozero};
        std::printf("MODULE program=%s profile=%s form=%s stage=%s bytes=%u computed=%d words=%zu null_privates=%u loops=%u loop_block=%d\n",
                    c.name.c_str(), pname.c_str(), forms[i], stage_name(c.stage), c.bytes, c.computed ? 1 : 0, code[i].size(),
                    s.null_privates, s.loops, s.loop_block ? 1 : 0);
        if (s.null_privates != (nozero || looped ? 0u : 1u)) fail(base, std::string(forms[i]) + ": null-initialized Private arrays " + std::to_string(s.null_privates));
        if (s.loops != off_loops + (looped ? 1u : 0u) || s.loop_block != looped) fail(base, std::string(forms[i]) + ": the zero loop where it should not be, or missing");
        size_t steps{};
        const std::vector<u32> got{run(code[i], c.stage, c.bytes, c.computed, &steps)};
        if (nozero) {
            u32 pattern{};
            for (u32 lane = 0; lane < kLanes; ++lane) pattern += got.at(lane * kOut) == kPattern;
            std::printf("NOZERO program=%s profile=%s form=%s lanes_read_pattern=%u of %u\n", c.name.c_str(), pname.c_str(), forms[i],
                        pattern, kLanes);
            if (pattern != kLanes) fail(base, std::string(forms[i]) + ": a read before any write did not see the undefined pattern");
            continue;
        }
        u32 differ{};
        for (size_t k = 0; k < want.size(); ++k) differ += got.at(k) != want[k];
        std::printf("CPURUN program=%s profile=%s form=%s words=%zu differ=%u steps=%zu\n", c.name.c_str(), pname.c_str(), forms[i],
                    want.size(), differ, steps);
        if (differ) fail(base, std::string(forms[i]) + ": " + std::to_string(differ) + " output words differ from the window's model");
    }
    if (code.size() == 2 && !c.computed && code[0] != code[1]) fail(base, "constant offsets only, and the flag changed the module");
}

/// The mesh fallback's stages: the compute stage loops (no initializer), the generated vertex stage made from the same program has
/// neither (nothing reads local memory there); both forms saved for spirv-val
void check_mesh(const std::string& pname, const Profile& p, bool nozero) {
    for (const bool vertex : {false, true}) {
        const auto build{[vertex](Fixture& f) { build_mesh(f, 4096, vertex); }};
        const std::string name{vertex ? "mesh-generated-vertex" : "mesh-compute"};
        std::vector<std::vector<u32>> code{emit_form(build, p, mesh_runtime(vertex), false)};
        if (kTree) code.push_back(emit_form(build, p, mesh_runtime(vertex), true));
        const char* forms[]{"off", "on"};
        for (size_t i = 0; i < code.size(); ++i) {
            save(std::string(nozero ? "nozero-" : "") + forms[i] + "-" + name + "-" + pname, code[i]);
            const Shape s{shape_of(code[i])};
            const bool on{i == 1 && !nozero};
            std::printf("MODULE program=%s profile=%s form=%s stage=%s bytes=4096 computed=1 words=%zu null_privates=%u loops=%u loop_block=%d\n",
                        name.c_str(), pname.c_str(), forms[i], vertex ? "generated_vertex" : "mesh_cs", code[i].size(), s.null_privates,
                        s.loops, s.loop_block ? 1 : 0);
            const u32 nulls{nozero || on ? 0u : 1u};
            const bool looped{on && !vertex};
            if (s.null_privates != nulls || s.loop_block != looped) fail(name + "-" + pname, std::string(forms[i]) + ": the wrong form");
        }
    }
}

/// Every program of seg_shader_ir.cpp (none has local memory): the flag changes no word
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
            if (emit_form(build, p, {}, true) != emit_form(build, p, {}, false)) fail(name, pname + ": the flag changed it");
            else ++same;
        }
    }
    std::printf("FLAG programs=%zu profiles=2 same=%zu of %zu: the flag alone changes no program without local memory\n",
                programs.size(), same, programs.size() * 2);
}

}  // namespace lz
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2 && !(argc == 3 && std::strcmp(argv[2], "--nozero") == 0)) {
        std::fprintf(stderr, "usage: local_zero_ir <output folder> [--nozero]\n");
        return 2;
    }
    out_dir = argv[1];
    std::filesystem::create_directories(out_dir);
    const bool nozero{argc == 3};
    using namespace lz;
    try {
        const char* zero{std::getenv("EDEN_NX2_LOCAL_ZERO")};
        if (nozero != (zero && zero[0] == '0')) throw std::runtime_error("--nozero goes with EDEN_NX2_LOCAL_ZERO=0, and only it");
        const Profile renderer{renderer_profile()};
        const std::vector<std::pair<std::string, Profile>> profiles{{"renderer", renderer}, {"mac", mac(renderer)}};
        std::vector<Case> cases;
        for (const u32 bytes : {6u, 64u, 1024u, 4096u, 16384u, 65536u})
            for (const bool computed : {true, false})
                cases.push_back({std::string("compute-") + std::to_string(bytes) + (computed ? "" : "-const"), Stage::Compute, bytes, computed});
        cases.push_back({"compute-262144", Stage::Compute, 262144, true});   // (past compute's 64 KiB cap: a graphics SPH size)
        cases.push_back({"vertex-1024", Stage::VertexB, 1024, true});
        cases.push_back({"vertex-1024-const", Stage::VertexB, 1024, false});
        cases.push_back({"fragment-16384", Stage::Fragment, 16384, true});
        cases.push_back({"fragment-6", Stage::Fragment, 6, true});
        for (const Case& c : cases)
            for (const auto& [pname, p] : profiles) check_case(c, pname, p, nozero);
        for (const auto& [pname, p] : profiles) check_mesh(pname, p, nozero);
        if (!nozero) check_flag_alone(renderer);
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
