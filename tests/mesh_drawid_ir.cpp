// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, MeshCountDraws, reports/2026-11-14-mesh-gap.md 3.2) The draw index in the mesh fallback's task and mesh stages through
// the real back end, without game files or a GPU, for tests/test_mesh_drawid.py. A fallback task or mesh stage is a GLCompute entry
// point, where Vulkan has no BuiltIn DrawIndex; a count draw's record i runs it with draw index i. So a fallback stage that loads
// DrawID reads a pushed u32 at MESH_DRAW_ID_PUSH_OFFSET (emit_spirv.h), and declares neither BuiltIn DrawIndex nor the
// DrawParameters capability; one that does not load it is emitted as before. This fixture builds, as the frontend translates S2R
// SR_VIRTID-free reads of the draw index (IR GetAttributeU32 DrawID), stages that load it and the same stages writing a constant
// instead, in four shapes: a fallback task stage, a fallback mesh stage after a task, a fallback mesh-only stage, and a vertex stage
// (whose DrawIndex stays the builtin, plus the base pushed in the same 4 bytes, DrawBase: DRAW_BASE_PUSH_OFFSET; and the same vertex
// stage with the render area's push block, which then holds the base). For each module it prints a MODULE line with what the checks need and saves it as <name>.spv
// for spirv-val (the driver runs it); the no-DrawID forms are what --base compares byte for byte with a tree before the change.
//   mesh_drawid_ir <output folder>
#define main seg_shader_ir_main
#include "seg_shader_ir.cpp"
#undef main

namespace {
namespace md {

constexpr u32 kDrawIndexBuiltIn{4426};      // (spv::BuiltInDrawIndex)
constexpr u32 kDrawParameters{4427};        // (spv::CapabilityDrawParameters)
constexpr u32 kOffsetDecoration{35};        // (spv::DecorationOffset)
constexpr u32 kBuiltInDecoration{11};       // (spv::DecorationBuiltIn)
// (emit_spirv.h MESH_DRAW_ID_PUSH_OFFSET, as test_mesh_drawid.py checks it is defined: spelled so this file compiles against a tree
// before the change too, for --base)
constexpr u32 kDrawIdOffset{Backend::SPIRV::MESH_FIRST_PUSH_OFFSET + 4};

enum class Shape { Task, MeshAfterTask, MeshOnly, Vertex, VertexRenderArea, VertexGlobal };
const char* name_of(Shape s) {
    return s == Shape::Task ? "task_cs" : s == Shape::MeshAfterTask ? "mesh_cs" : s == Shape::MeshOnly ? "mesh_only_cs"
         : s == Shape::Vertex ? "vertex" : s == Shape::VertexRenderArea ? "vertex_ra" : "vertex_gm";
}

/// The program: storage buffer 0's word at lane * 4 (compute-like stages) or 0 (the vertex stage) is the draw index, or 7
void build(Fixture& f, Shape shape, bool draw_id) {
    IR::Block& b{f.block()};
    const bool vertex{shape == Shape::Vertex || shape == Shape::VertexRenderArea || shape == Shape::VertexGlobal};
    const Stage stage{shape == Shape::Task ? Stage::Task : vertex ? Stage::VertexB : Stage::Mesh};
    f.program.stage = stage;
    const bool workgroups{stage != Stage::VertexB};
    f.program.workgroup_size = {workgroups ? 32u : 1u, 1, 1};
    if (stage == Stage::Task || stage == Stage::Mesh) {   // (as seg_shader_ir.cpp build_presence_stage's)
        f.program.mesh.payload_words = 1;
        f.program.mesh.max_vertices = stage == Stage::Mesh ? 1 : 0;
        f.program.mesh.max_primitives = stage == Stage::Mesh ? 1 : 0;
        f.program.output_vertices = stage == Stage::Mesh ? 1 : 0;
    }
    f.single(b);
    IR::IREmitter ir{b};
    // (a mesh stage's Prologue declares the fallback epilogue's variables, EmitMeshPrologue: every translated program has one)
    if (stage == Stage::Task || stage == Stage::Mesh) ir.Prologue();
    using Op = IR::Opcode;
    const IR::U32 lane{workgroups ? ir.LocalInvocationIdX() : ir.Imm32(0u)};
    const IR::U32 value{draw_id ? ir.GetAttributeU32(IR::Attribute::DrawID) : ir.Imm32(7u)};
    append(b, Op::WriteStorage32, {ir.Imm32(0u), ir.ShiftLeftLogical(lane, ir.Imm32(2u)), value});
    if (shape == Shape::VertexGlobal) {   // (and a load through a guest pointer read from constant buffer 3: the page table's lookup)
        const IR::U64 address{ir.PackUint2x32(ir.CompositeConstruct(ir.GetCbuf(ir.Imm32(3u), ir.Imm32(0x400u)),
                                                                     ir.GetCbuf(ir.Imm32(3u), ir.Imm32(0x404u))))};
        append(b, Op::WriteStorage32, {ir.Imm32(0u), ir.Imm32(4u), ir.LoadGlobal32(address)});
    }
    IR::IREmitter tail{b};
    tail.Epilogue();
    f.finish();
    TestEnvironment env{stage, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
    if (shape == Shape::VertexRenderArea) f.program.info.uses_render_area = true;
    if (shape == Shape::VertexGlobal) {   // (as gm_loop_ir.cpp's: c0 read by the back end, c3 the program's)
        add_cbuf(f.program.info, 0);
        add_cbuf(f.program.info, 3);
        f.program.info.used_constant_buffer_types |= IR::Type::U32 | IR::Type::U32x2;
    }
}

RuntimeInfo runtime(Shape shape) {
    RuntimeInfo rt{};
    if (shape != Shape::Vertex && shape != Shape::VertexRenderArea) rt.mesh_fallback = true;
    if (shape == Shape::MeshAfterTask) rt.mesh_fallback_task = true, rt.mesh_fallback_task_threads = 32;
    rt.mesh_fallback_capacity = Backend::SPIRV::MESH_FALLBACK_CAPACITY;
    return rt;
}

/// MODULE name=<..> words=<n> drawindex_builtin=<0|1> drawparameters=<0|1> push_offsets=<a,b,..> draw_id_member=<0|1> loads=<0|1>
/// guest_pages=<0|1> (a member at GUEST_PAGES_PUSH_OFFSET)
void report(const std::string& name, const std::vector<u32>& code, bool loads) {
    const Module m{parse(code)};
    bool builtin{}, member{};
    std::set<u32> offsets;
    for (const Inst& inst : m.insts) {
        const auto& w{inst.words};
        if (inst.op == spv::Op::OpDecorate && w.size() >= 3 && w[1] == kBuiltInDecoration && w[2] == kDrawIndexBuiltIn) builtin = true;
        if (inst.op == spv::Op::OpMemberDecorate && w.size() >= 4 && w[2] == kOffsetDecoration) {
            offsets.insert(w[3]);
            if (w[3] == kDrawIdOffset) member = true;
        }
    }
    std::string list;
    for (const u32 o : offsets) list += (list.empty() ? "" : ",") + std::to_string(o);
    std::printf("MODULE name=%s words=%zu drawindex_builtin=%d drawparameters=%d push_offsets=%s draw_id_member=%d loads=%d "
                "guest_pages=%d\n",
                name.c_str(), code.size(), builtin ? 1 : 0, m.capabilities.contains(kDrawParameters) ? 1 : 0,
                list.empty() ? "-" : list.c_str(), member ? 1 : 0, loads ? 1 : 0,
                offsets.contains(Backend::SPIRV::GUEST_PAGES_PUSH_OFFSET) ? 1 : 0);
}

}   // namespace md
}   // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: mesh_drawid_ir <output folder>\n");
        return 2;
    }
    out_dir = argv[1];
    std::filesystem::create_directories(out_dir);
    try {
        const Profile renderer{renderer_profile()};
        for (const md::Shape shape : {md::Shape::Task, md::Shape::MeshAfterTask, md::Shape::MeshOnly, md::Shape::Vertex,
                                     md::Shape::VertexRenderArea, md::Shape::VertexGlobal})
            for (const bool draw_id : {false, true}) {
                Fixture f;
                md::build(f, shape, draw_id);
                const std::vector<u32> code{emit(f, renderer, md::runtime(shape))};
                const std::string name{std::string{draw_id ? "drawid-" : "plain-"} + md::name_of(shape)};
                save(name, code);
                md::report(name, code, draw_id);
            }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "mesh_drawid_ir: %s\n", e.what());
        return 1;
    }
    return 0;
}
