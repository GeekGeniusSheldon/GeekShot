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
    CHECK(src_has(task, "StoreWord(ctx, BufferWordAt(ctx, payload_base, index), slot);"));
    // (a slot may pass 65535 now: the map holds the first 65535 meshlets started, and the mesh dispatch asks for no more)
    CHECK_MESSAGE(src_has(task, "const Id mapped{ctx.OpULessThan(ctx.U1, index, ctx.Const(MESH_FALLBACK_CAPACITY))};"),
                  "a meshlet started past the map writes past it");
    CHECK_MESSAGE(src_has(task, "ctx.OpAtomicUMin(ctx.U32[1], dispatch,"), "the mesh dispatch may ask for more than the map holds");
    CHECK_MESSAGE(src_has(task, "MESH_FALLBACK_DROPPED_WORD"), "the meshlets left out are not counted");
    CHECK_MESSAGE(src_has(task, "MESH_FALLBACK_DISPATCH_WORD"), "a task's started threads do not count the mesh dispatch");
    // (#3920: an indirect draw's task workgroups past 65535 slots were left out, the far trees from Death Mountain's summit
    // blinking: a task workgroup is kept by the draw's task workgroup room, the payload the host makes for it
    // (tests/fallback/fallback_capacity.cpp), and only the started meshlets' map, which the mesh dispatch reads, by the slots)
    // (with the program's own threads and payload size, as the host sizes the payload: other numbers keep more task workgroups
    // than the buffer holds, and their payloads are written past its end)
    CHECK_MESSAGE(src_has(task, "MeshFallbackTaskGroups(ctx.mesh_threads, ctx.mesh_info.payload_words)"),
                  "a task workgroup is kept by the 65535 slots, not by the task workgroup room the host made");
    // (every kept task workgroup writes its payload: a kept one that did not would start meshlets that read another's)
    CHECK_MESSAGE(src_has(task, "If(ctx, kept, [&] {"), "a kept task workgroup does not write its payload");
    CHECK_MESSAGE(!src_has(task, "first_slot"), "a task workgroup past 65535 slots does not write its payload");
    CHECK_MESSAGE(!src_has(task, "ctx.OpULessThan(ctx.U1, slot, ctx.Const(MESH_FALLBACK_CAPACITY))"),
                  "a task's meshlets past 65535 slots are left out");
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
    // (#3920: a task program's mesh workgroup takes its slot from the map, and its slot passes 65535 where its task workgroup
    // is past 2047 of 32 threads: it is drawn, and reads its payload where the task stage wrote it, past the map and the
    // count of meshlets left out. Only a mesh program without a task keeps the slots' test, its slot its workgroup id)
    CHECK_MESSAGE(src_has(flat(epilogue), "const Id in_range{ctx.runtime_info.mesh_fallback_task ? ctx.true_value : "
                                          "ctx.OpULessThan(ctx.U1, slot, ctx.Const(MESH_FALLBACK_CAPACITY))};"),
                  "a task program's mesh workgroup whose slot passes 65535 is left out");
    const std::string payload_word = must_block(mesh, "Id PayloadWord(");
    CHECK_MESSAGE(src_has(payload_word, "ctx.Const(MESH_FALLBACK_PAYLOAD_BASE)"),
                  "a mesh workgroup reads its task workgroup's payload from the map's end, not where the task stage wrote it");
    CHECK_MESSAGE(!src_has(payload_word, "MESH_FALLBACK_CAPACITY"), "a mesh workgroup's payload starts at the map's end");
    CHECK_MESSAGE(src_has(task, "ctx.Const(MESH_FALLBACK_PAYLOAD_BASE)"), "a task workgroup writes its payload from the map's end");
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
    // The consumer clips a vertex whose validity word is zero. The attribute loop must never overwrite it.
    CHECK(src_has(flat(lines), "StoreWord(ctx, BufferWordAt(ctx, records, at), ctx.Const(1U)); "
                               "Loop(ctx, ctx.mesh_fallback_epilogue_line, ctx.Const(1U), ctx.Const(words), 1"));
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
    CHECK(src_has(fb, "create_buffer(bytes + 4096, usage | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, false, f.records, f.records_mem, "
                      "&mapped, false, 16)"));
    CHECK(src_has(fb, "!(it->records_address & 15)"));
    CHECK(src_has(fb, "!(sets.back().records_address & 15)"));
    CHECK(src_has(fb, "(f.records_address & 15)"));
    CHECK_MESSAGE(src_has(must_block(draw, "bool fallback_buffers_of(const Program& p, FallbackBuffers*& out) {"),
                          "VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT"), "the records buffer cannot be read as indirect arguments");
    // (#3920: the count of meshlets left out, copied out of the thread's newest payload once in 600 frames: the copy reaches
    // the host through a barrier, is read only once the timeline has passed its recording, and is zero until then; the
    // payload buffers are readable by a copy, and the count is set when a payload is first used)
    const std::string dropped = flat(must_block(draw, "void fallback_dropped("));
    for (const char* need : {"vk_timeline_completed() < ready_at", "ready_at = at", "const uint64_t at = vk_retirement_value();",
                             "mb.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT, mb.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;",
                             "vkCmdPipelineBarrier2(cmd, &di);", "invalidate_mapped(copy_mem,", "*word = 0;",
                             "if (f.payload && f.dropped_cleared) newest = &f;", "vkCmdCopyBuffer(cmd, newest->payload, copy,",
                             "frame == copy_frame", "frame == asked_frame"})
        CHECK_MESSAGE(src_has(dropped, need), "fallback_dropped: no ", need);
    CHECK_MESSAGE(src_has(fb, "usage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false, f.payload"), "the payload's count cannot be copied out");
    const std::string record_flat = flat(must_block(draw, "bool fallback_record(VkCommandBuffer cmd, Program& p, const DrawArgs& d) {"));
    // (a payload a thread grew to carries the count of the one it outgrew: the newest holds the thread's whole count)
    CHECK_MESSAGE(src_has(record_flat, "if (&g != f && g.payload && g.dropped_cleared) outgrown = &g;"),
                  "a grown payload does not look for the one it outgrew");
    CHECK_MESSAGE(src_has(record_flat, "vkCmdCopyBuffer(cmd, outgrown->payload, f->payload, 1, &carry);"),
                  "the count of meshlets left out starts again at 0 in a grown payload");
    CHECK_MESSAGE(src_has(record_flat, "vkCmdFillBuffer(cmd, f->payload, at, 4, 0);"),
                  "the count of meshlets left out is not zeroed when a thread's first payload is first used");
    // (the carry between the draw's first full barrier and its post-header stage barrier, beside the header's fills: after the
    // last draw that wrote the one outgrown, and before this draw's task stage adds to it; the header stage barrier must
    // publish transfer writes to compute shader reads/writes and indirect command reads)
    const size_t first_barrier = record_flat.find("full_barrier(cmd);");
    const size_t carry = record_flat.find("vkCmdCopyBuffer(cmd, outgrown->payload");
    const size_t second_barrier = first_barrier == std::string::npos ? std::string::npos
                                                                      : record_flat.find("stage_barrier(cmd,", first_barrier + 1);
    const size_t second_barrier_end = second_barrier == std::string::npos ? std::string::npos
                                                                          : record_flat.find(");", second_barrier);
    const std::string header_barrier = (second_barrier != std::string::npos && second_barrier_end != std::string::npos)
                                           ? record_flat.substr(second_barrier, second_barrier_end - second_barrier)
                                           : std::string{};
    CHECK_MESSAGE((second_barrier != std::string::npos && first_barrier < carry && carry < second_barrier),
                  "the count's carry is not between the draw's header barriers");
    CHECK_MESSAGE(src_has(header_barrier, "VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT"), "header barrier omits transfer source stage");
    CHECK_MESSAGE(src_has(header_barrier, "VK_ACCESS_2_TRANSFER_WRITE_BIT"), "header barrier omits transfer write access");
    CHECK_MESSAGE(src_has(header_barrier, "VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT"), "header barrier omits compute destination stage");
    CHECK_MESSAGE(src_has(header_barrier, "VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT"), "header barrier omits draw-indirect destination stage");
    CHECK_MESSAGE(src_has(header_barrier, "VK_ACCESS_2_SHADER_READ_BIT"), "header barrier omits compute shader read access");
    CHECK_MESSAGE(src_has(header_barrier, "VK_ACCESS_2_SHADER_WRITE_BIT"), "header barrier omits compute shader write access");
    CHECK_MESSAGE(src_has(header_barrier, "VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT"), "header barrier omits indirect read access");
    const size_t mesh_barrier_pos = second_barrier_end == std::string::npos
                                        ? std::string::npos
                                        : record_flat.find("stage_barrier(cmd,", second_barrier_end);
    const size_t mesh_barrier_end = mesh_barrier_pos == std::string::npos
                                        ? std::string::npos
                                        : record_flat.find(");", mesh_barrier_pos);
    const std::string mesh_barrier = (mesh_barrier_pos != std::string::npos && mesh_barrier_end != std::string::npos)
                                         ? record_flat.substr(mesh_barrier_pos, mesh_barrier_end - mesh_barrier_pos)
                                         : std::string{};
    CHECK_MESSAGE(src_has(mesh_barrier, "barrier (fallback mesh)"), "missing task-to-mesh stage_barrier");
    CHECK_MESSAGE(src_has(mesh_barrier, "VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT"), "task-to-mesh barrier omits compute stage");
    CHECK_MESSAGE(src_has(mesh_barrier, "VK_ACCESS_2_SHADER_WRITE_BIT"), "task-to-mesh barrier omits shader write access");
    CHECK_MESSAGE(src_has(mesh_barrier, "VK_ACCESS_2_SHADER_READ_BIT"), "task-to-mesh barrier omits shader read access");
    CHECK_MESSAGE(src_has(mesh_barrier, "VK_ACCESS_2_UNIFORM_READ_BIT"),
                  "task-to-mesh barrier omits uniform read access for task SSBO -> mesh UBO visibility");
    CHECK_MESSAGE(src_has(mesh_barrier, "VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT"), "task-to-mesh barrier omits indirect read access");
    const size_t draw_barrier_pos = mesh_barrier_end == std::string::npos
                                        ? std::string::npos
                                        : record_flat.find("stage_barrier(cmd,", mesh_barrier_end);
    const size_t draw_barrier_end = draw_barrier_pos == std::string::npos
                                        ? std::string::npos
                                        : record_flat.find(");", draw_barrier_pos);
    const std::string draw_barrier = (draw_barrier_pos != std::string::npos && draw_barrier_end != std::string::npos)
                                         ? record_flat.substr(draw_barrier_pos, draw_barrier_end - draw_barrier_pos)
                                         : std::string{};
    CHECK_MESSAGE(src_has(draw_barrier, "barrier (fallback draw)"), "missing mesh-to-draw stage_barrier");
    CHECK_MESSAGE(src_has(draw_barrier, "VK_ACCESS_2_UNIFORM_READ_BIT"), "mesh-to-draw barrier omits uniform read access");
    CHECK_MESSAGE(src_has(draw_barrier, "VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT"), "mesh-to-draw barrier omits indirect read access");
    CHECK_MESSAGE(src_has(record_flat, "if (p.fallback_task) fallback_dropped(cmd);"), "the count of meshlets left out is never read");

    // (F2/F8: a draw that writes memory via a fragment/shader SSBO records shader_write_barrier_epoch AFTER begin_pass so
    // a pass-start barrier advancing barrier_last_epoch() cannot hide that draw's shader write from the next fallback batch)
    const std::string draw_fn = flat(must_block(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {"));
    const size_t bp_pos = draw_fn.find("begin_pass(cmd, at);");
    const size_t epoch_pos = draw_fn.find("if (fallback_narrow_barriers_on() && writes_memory(p)) shader_write_barrier_epoch = barrier_last_epoch();");
    CHECK_MESSAGE((bp_pos != std::string::npos && epoch_pos != std::string::npos && epoch_pos > bp_pos),
                  "shader_write_barrier_epoch must be stamped after begin_pass() so fragment SSBO writes are seen by fallback batches");
    const std::string batch_flush = flat(must_block(draw, "void fallback_batch_flush(VkCommandBuffer cmd) {"));
    CHECK_MESSAGE(src_has(batch_flush, "const bool prev_shader_write = barrier_cmd_is(cmd) && shader_write_barrier_epoch == barrier_last_epoch();"),
                  "fallback_batch_flush does not check shader_write_barrier_epoch");
    CHECK_MESSAGE(src_has(batch_flush, "const bool clean_prev = narrow && !prev_other && !prev_shader_write && barrier_cmd_is(cmd);"),
                  "fallback_batch_flush clean_prev must exclude prior shader writes");
    CHECK_MESSAGE(src_has(batch_flush, "VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT"),
                  "fallback_batch_flush has no full-stage source barrier when a prior fragment/shader write is present");
    const size_t batch_mesh_pos = batch_flush.find("\"barrier (fallback batch mesh)\"");
    const bool batch_mesh_has_ubo =
        batch_mesh_pos != std::string::npos &&
        batch_flush.rfind("VK_ACCESS_2_UNIFORM_READ_BIT", batch_mesh_pos) != std::string::npos &&
        batch_flush.rfind("VK_ACCESS_2_UNIFORM_READ_BIT", batch_mesh_pos) >
            batch_flush.rfind("stage_barrier(cmd,", batch_mesh_pos);
    CHECK_MESSAGE(batch_mesh_has_ubo,
                  "fallback_batch_flush task-to-mesh barrier omits uniform read access");
    // (VMA 3.3.0's per-buffer API; VmaAllocationCreateInfo has no alignment member)
    const std::string vma = flat(read_repo_file("gpu/vk/vk_vma.cpp"));
    CHECK(src_has(vma, "vmaCreateBufferWithAlignment(vma, &bi, &ai, min_align, &buffer, &allocation, &info)"));
    CHECK_MESSAGE(!(src_has(vma, "VmaAllocationCreateInfo") && src_has(vma, "ai.alignment")), "ai.alignment does not compile");

    const std::string record = must_block(draw, "bool fallback_record(VkCommandBuffer cmd, Program& p, const DrawArgs& d) {");
    CHECK_MESSAGE(src_has(record, "vkCmdDispatchIndirect(cmd, f->records, (VkDeviceSize)Shader::Backend::SPIRV::MESH_FALLBACK_DISPATCH_WORD * 4)"),
                  "a task program's mesh workgroups are not dispatched from the count the tasks took");
    // (the records' header is reset after a barrier: the shared pair's last draw has read it)
    const size_t end_pass = must_at(record, "end_pass(cmd);");
    // (longshot: the header in one update, cmd_update_buffer, in place of fills)
    const std::string reset = record.substr(end_pass, must_at(record, "cmd_update_buffer(cmd, f->records, 0, sizeof header, header);", end_pass) - end_pass);
    CHECK_MESSAGE(src_has(reset, "full_barrier(cmd);"), "the shared records are reset before the last draw has read them");
    CHECK(src_has(record, "const uint32_t header[16] = {0, 1, 0, 0, 0, 0, 1, 1,"));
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
