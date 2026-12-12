// A GPU without mesh shaders (RDNA1, issue 640) runs task and mesh programs as compute shaders that write their vertices to a
// record buffer, drawn by a generated vertex stage. The path end to end in the sources, where a rule needs a function's scope
// or an order (the file-wide rules are in wiring.toml): the translator's stages, the epilogue's loops, the draw's dispatches,
// the shared records and their 16-byte alignment (#1477), the worker-compiled pipelines and the precompile.
#include "check.h"
#include "text_checks.h"

static const std::string kSpirv = "gpu/vk/eden/shader_recompiler/backend/spirv/";
// vk_shader.cpp with the program cache it held before (vk_progcache.cpp and .h beside it)
static std::string shader_with_cache() {
    return read_repo_file("gpu/vk/vk_shader.cpp") + "\n" + read_repo_file("gpu/vk/vk_progcache.cpp") + "\n" +
           read_repo_file("gpu/vk/vk_progcache.h");
}

TEST_CASE("the program and the translator make the fallback's stages") {
    const std::string program = must_block(read_repo_file("gpu/vk/vk_shader.h"), "struct Program {");
    for (const char* field : {"bool fallback", "bool fallback_task", "fallback_topology", "fallback_vertices_per_workgroup",
                              "fallback_record_words", "fallback_payload_words", "fallback_task_threads"})
        CHECK_MESSAGE(src_has(program, field), "Program has no ", field);
    const std::string shader = shader_with_cache();
    const std::string translate = must_block(shader, "void translate_mesh_into(");
    for (const char* need : {"rt.mesh_fallback = fallback;", "mrt.mesh_fallback = fallback;",   // task and mesh: fallback stages
                             "vrt.mesh_fallback_vertex = true;", "vrt.mesh_fallback = true;",    // a generated vertex stage
                             "mesh_t->program.stage = Shader::Stage::VertexB;",
                             "mesh_t->program.info = Shader::Info{};", "mesh_t->program.info.stores = saved_info.stores;",
                             "vrt.per_primitive_generics.set(",
                             "fs->program.info.interpolation[", "Shader::Interpolation::Flat",   // no PerPrimitiveEXT left
                             "VK_SHADER_STAGE_COMPUTE_BIT : VK_SHADER_STAGE_TASK_BIT_EXT",
                             "VK_SHADER_STAGE_COMPUTE_BIT : VK_SHADER_STAGE_MESH_BIT_EXT",
                             "p.fallback_task_threads = task_t ? task_t->program.workgroup_size[0] : 1;",
                             "mrt.mesh_fallback_task_threads = task_t ? task_t->program.workgroup_size[0] : 0;"})
        CHECK_MESSAGE(src_has(translate, need), "translate_mesh_into: no ", need);
    CHECK_MESSAGE(!src_has(translate, "v.info = mesh_t->program.info;"), "the vertex stage still declares the mesh program's descriptors");

    const std::string runtime_mesh = must_block(shader, "const Program* mesh_program_locked(");
    CHECK_MESSAGE(src_has(runtime_mesh, "p->fallback != fallback || p->mesh == fallback"),
                  "a cached program from a GPU with the other mesh path is used");
    CHECK(src_has(runtime_mesh, "dev.uses_mesh_fallback(task != nullptr)"));
    CHECK_MESSAGE(src_count(shader, "dev.uses_mesh_fallback(by_stage[6] != nullptr)") == 2,
                  "the runtime and both shader preparation paths disagree about task/mesh fallback");
    CHECK_MESSAGE(src_has(must_block(shader, "size_t program_cache_load_some("), "(fallbacks && (it->second[0].kind & 4))"),
                  "the precompile loads only the mesh fallback programs play has drawn");
}

TEST_CASE("the back end's entry point, epilogue, loops and vertex body") {
    const std::string entry = must_block(read_repo_file(kSpirv + "emit_spirv.cpp"), "void DefineEntryPoint(");
    for (const char* need : {"spv::ExecutionModel::GLCompute", "ctx.mesh_fallback",   // the fallback's GLCompute entry point
                             "spv::ExecutionModel::MeshEXT", "spv::ExecutionModel::TaskEXT"})   // native mesh shaders kept
        CHECK_MESSAGE(src_has(entry, need), "DefineEntryPoint: no ", need);

    const std::string mesh = read_repo_file(kSpirv + "emit_spirv_mesh.cpp");
    CHECK_MESSAGE(!src_has(must_block(mesh, "void Strided("), "AddLocalVariable"),
                  "the strided copies declare a function variable mid-function (spirv-val rejects it)");
    const std::string task = must_block(mesh, "void TaskEpilogue(");
    CHECK_MESSAGE(src_has(task, "ctx.OpULessThan(ctx.U1, LocalInvocation(ctx), count)"),
                  "a task starts a mesh workgroup for every thread, not only the meshlets it kept");
    // (a started meshlet's map entry is its slot, a u32 word: a bool stored there is invalid SPIR-V, which RADV rejects)
    CHECK(src_has(task, "ctx.mesh_fallback_payload_member_index), index), slot);"));
    CHECK_MESSAGE(src_has(task, "MESH_FALLBACK_DISPATCH_WORD"), "a task's started threads do not count the mesh dispatch");
    CHECK_MESSAGE(src_has(must_block(mesh, "Id LoadWord("), "spv::MemoryAccessMask::Aligned, 4U"), "LoadWord says no alignment");
    CHECK_MESSAGE(src_has(must_block(mesh, "void StoreWord("), "spv::MemoryAccessMask::Aligned, 4U"), "StoreWord says no alignment");
    // (#1477 CS-1: packed4's four-word record vectors say 16, not 4; flattened, so reflowing the arguments cannot break it)
    for (const char* fn : {"Id LoadVec(", "void StoreVec("}) {
        CAPTURE(fn);
        const std::string vec = flat(must_block(mesh, fn));
        CHECK(src_has(vec, "spv::MemoryAccessMask::Aligned, 16U"));
        CHECK(!src_has(vec, "spv::MemoryAccessMask::Aligned, 4U"));
    }
    const std::string epilogue = must_block(mesh, "void MeshFallbackEpilogue(");
    const std::string prologue = must_block(mesh, "void EmitMeshPrologue(EmitContext& ctx)");
    // (records taken a primitive's corners at a time from one area; the draw's vertex count is theirs)
    CHECK(src_has(epilogue, "atomic_add(MESH_FALLBACK_ALLOC_WORD, taken)"));
    CHECK(src_has(epilogue, "atomic_add(MESH_FALLBACK_DRAW_WORD, taken)"));
    CHECK_MESSAGE(src_has(epilogue, "MESH_FALLBACK_CAPACITY"), "a mesh workgroup past the slots is not left out");
    // (one loop over the records' words, not unrolled: 348 stores a thread took Mesa's Intel compiler 207 s and 3.8 GB)
    CHECK(!src_has(epilogue, "Strided("));
    CHECK(src_has(epilogue, "OpLoopMerge(done, next, spv::LoopControlMask::DontUnroll)"));
    CHECK(src_has(epilogue, "ctx.mesh_fallback_epilogue_word"));
    CHECK_MESSAGE(src_has(prologue, "ctx.mesh_fallback_epilogue_word = ctx.AddLocalVariable("), "the loop index is not in the entry block");
    CHECK_MESSAGE(!src_has(epilogue, "AddLocalVariable"), "the epilogue declares a function variable mid-function");
    CHECK_MESSAGE(src_has(line_after(epilogue, must_at(epilogue, "ctx.OpLoopMerge(done, next")), "ctx.OpBranchConditional(more, body, done);"),
                  "the epilogue loop's merge is not followed at once by its branch");
    // (the Soa layout's records: two loops, records then lines)
    const std::string lines = must_block(mesh, "void WriteFallbackLines(");
    CHECK(src_has(epilogue, "WriteFallbackLines(ctx, base, taken);"));
    CHECK(!src_has(lines, "Strided("));
    CHECK(src_has(lines, "Loop(ctx, ctx.mesh_fallback_epilogue_word, LocalInvocation(ctx), taken"));
    CHECK(src_has(lines, "Loop(ctx, ctx.mesh_fallback_epilogue_line, ctx.u32_zero_value, ctx.Const(words), 1"));
    const std::string loop = must_block(mesh, "void Loop(");
    CHECK(src_has(loop, "spv::LoopControlMask::DontUnroll"));
    CHECK(!src_has(loop, "AddLocalVariable"));
    CHECK(!src_has(lines, "AddLocalVariable"));
    CHECK(src_has(prologue, "ctx.mesh_fallback_epilogue_line = ctx.AddLocalVariable("));
    CHECK_MESSAGE(src_has(line_after(loop, must_at(loop, "ctx.OpLoopMerge(done, next")), "ctx.OpBranchConditional(more, block, done);"),
                  "the Soa loop's merge is not followed at once by its branch");
    const std::string isbe = must_block(mesh, "Id EmitIsbeRead(");
    CHECK_MESSAGE((src_has(isbe, "mesh_fallback_task_threads") && src_has(isbe, "ctx.OpUMod")),
                  "a fallback mesh workgroup takes its slot, not its meshlet within the task workgroup, as its index");
    CHECK_MESSAGE(src_has(isbe, "LoadWord(ctx, BufferWordAt(ctx, base, ctx.Const(1U)))"), "a task draw loses its starting workgroup");
    CHECK_MESSAGE(src_has(prologue, "ctx.mesh_fallback_slot ="), "a mesh workgroup does not read its slot from its task's map");
    const std::string body = must_block(mesh, "void EmitMeshFallbackVertexBody(");
    for (const char* need : {"ctx.Const(MESH_FALLBACK_HEADER_WORDS)", "ctx.vertex_index",   // the record of its VertexIndex
                             "ctx.OpIEqual(ctx.U1, valid, ctx.u32_zero_value)",            // past the count: culled
                             // (an unwritten output is (0,0,0,1): undefined, AMD drew specks in Kokiri Forest's bushes)
                             "const Id value{element == 3 ? ctx.Const(1.0f) : ctx.f32_zero_value};",
                             "ctx.OpStore(ctx.output_point_size, ctx.Const(1.0f));",
                             "per_primitive_generics", "spv::Decoration::Flat"})
        CHECK_MESSAGE(src_has(body, need), "EmitMeshFallbackVertexBody: no ", need);
    CHECK_MESSAGE(src_has(must_block(read_repo_file(kSpirv + "emit_spirv_context_get_set.cpp"), "Id EmitWorkgroupId(EmitContext& ctx)"),
                          "mesh_fallback_task_threads"),
                  "a fallback mesh workgroup's id is its slot, not its index in its task");
}

TEST_CASE("the draw dispatches, shares and aligns the records") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    // (#1477 CS-1: the records allocation demands 16 and every path reusing a records base checks the address, each pinned)
    const std::string fb = flat(must_block(draw, "bool fallback_buffers_of("));
    CHECK(src_has(fb, "create_buffer(records_alloc, usage | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, false, f.records, f.records_mem, "
                      "&mapped, false, 16)"));
    CHECK(src_has(fb, "!(it->records_address & 15)"));
    CHECK(src_has(fb, "!(sets.back().records_address & 15)"));
    CHECK(src_has(fb, "(f.records_address & 15)"));
    CHECK_MESSAGE(src_has(must_block(draw, "bool fallback_buffers_of(const Program& p, FallbackBuffers*& out) {"),
                          "VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT"), "the records buffer cannot be read as indirect arguments");
    // (VMA 3.3.0's per-buffer API; VmaAllocationCreateInfo has no alignment member)
    const std::string vma = flat(read_repo_file("gpu/vk/vk_vma.cpp"));
    CHECK(src_has(vma, "vmaCreateBufferWithAlignment(vma, &bi, &ai, min_align, &buffer, &allocation, &info)"));
    CHECK_MESSAGE(!(src_has(vma, "VmaAllocationCreateInfo") && src_has(vma, "ai.alignment")), "ai.alignment does not compile");

    const std::string record = must_block(draw, "bool fallback_record(VkCommandBuffer cmd, Program& p, const DrawArgs& d) {");
    CHECK_MESSAGE(src_has(record, "vkCmdDispatchIndirect(cmd, f->records, (VkDeviceSize)Shader::Backend::SPIRV::MESH_FALLBACK_DISPATCH_WORD * 4)"),
                  "a task program's mesh workgroups are not dispatched from the count the tasks took");
    // (the records' header is reset after a barrier: the shared pair's last draw has read it)
    const size_t end_pass = must_at(record, "end_pass(cmd);");
    const std::string reset = record.substr(end_pass, must_at(record, "vkCmdFillBuffer(cmd, f->records", end_pass) - end_pass);
    CHECK_MESSAGE(src_has(reset, "full_barrier(cmd);"), "the shared records are reset before the last draw has read them");
    CHECK(src_has(record, "vkCmdFillBuffer(cmd, f->records, 4, 4, 1);"));
    CHECK_MESSAGE(src_has(record, "fallback_pipelines_ready(p)"), "a fallback draw compiles its compute pipelines itself");
    CHECK(!src_has(record, "fallback_compute_pipelines(p)"));

    // (a GPU with mesh shaders: the task and mesh stages are the graphics pipeline's own)
    const std::string graphics = must_block(draw, "VkPipeline build_graphics(const Program& p, const NvnState& s, const Targets& at, "
                                                  "VkPrimitiveTopology topo, int part, bool* cold) {");
    CHECK(src_has(graphics, "if (p.fallback && (st.vk_stage & (VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_TASK_BIT_EXT |"));
    // (the fallback's compute pipelines compiled on a worker: AMD took up to 12 s on one)
    const std::string ready = must_block(draw, "bool fallback_pipelines_ready(Program& p) {");
    CHECK(src_has(ready, "compare_exchange_strong(none, 1)"));
    CHECK(src_has(ready, "jobs_push(std::move(build), true, nullptr, failed)"));
    CHECK(src_has(ready, "fallback_compute_pipelines(*job);"));
    const std::string build = must_block(draw, "bool fallback_compute_pipelines(Program& p) {");
    CHECK_MESSAGE(must_at(build, "cached_compute(") > must_at(build, "    }\n", must_at(build, "std::lock_guard lk(mu);")),
                  "the fallback's build holds its lock through the compiles");
    const std::string precompile = must_block(draw, "void precompile_run(void (*progress)(size_t done, size_t total)) {");
    CHECK(src_has(precompile, "else if (p.fallback) fallbacks.push_back(&p);"));
    CHECK(src_has(precompile, "fallback_compute_pipelines(p);"));
    CHECK(src_has(precompile, "}, plan.all, true, programs_start_over);"));
}
