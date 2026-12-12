// The mesh draws' wiring a model can't see: RX_VK_MESH_CONV's batch dropped where memory may be written, its switch read
// at each recording, its ring filled once, its scan right after the game's barrier; the statistics pool's mesh counts.
#include "check.h"
#include "source_text.h"

TEST_CASE("RX_VK_MESH_CONV in vk_draw.cpp and vk_replay.cpp") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp"), replay = read_repo_file("gpu/vk/vk_replay.cpp");
    CHECK(src_has(src_block(draw, "void dispatch(VkCommandBuffer cmd, NvnState& s, uint32_t x"), "mesh_batch_drop();"));
    const std::string body = src_block(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {");
    CHECK(src_has(body, "if (mesh_batch.live() && writes_memory(p)) mesh_batch_drop();"));
    CHECK(src_at(body, "mesh_indirect_convert(cmd, d);") < src_at(body, "mesh_batch_drop();"));   // (its own slot first)
    CHECK(src_has(src_block(draw, "void draw_begin_recording(int slot, VkCommandBuffer cmd"), "mesh_conv_begin_recording();"));
    const std::string begin = src_block(draw, "void mesh_conv_begin_recording() {");
    CHECK(src_has(begin, "host && host->ab_value ? host->ab_value(\"RX_VK_MESH_CONV\", env) : env"));
    CHECK(src_has(begin, "mesh_batch.clear();"));
    const std::string make = src_block(draw, "bool mesh_ring_make() {");
    CHECK((src_has(make, "vkCmdFillBuffer(c, mesh_ring, 0, VK_WHOLE_SIZE, 1u);") && src_has(make, "vkWaitForFences")));
    const std::string conv = src_block(draw, "bool mesh_indirect_convert(VkCommandBuffer cmd, const DrawArgs& d) {");
    CHECK((src_has(conv, "mesh_batch.take(cmd, d.op)") && src_has(conv, "mesh_conv::still_holds(")));
    CHECK(src_has(conv, "if (mode >= 1 && mesh_ring_filled.load(std::memory_order_acquire)) {"));
    CHECK(src_has(src_block(draw, "bool mesh_ring_slot("), "mesh_conv::take("));
    const size_t b = src_at(replay, "        case NOP_BARRIER:");
    const std::string barrier = replay.substr(b, replay.find("        // ---- work ----", b) - b);
    CHECK(src_at(barrier, "full_barrier(cmd, \"barrier (the game's nvnCommandBufferBarrier)\");") <
          src_at(barrier, "mesh_conv_at_barrier(cmd, p + h.size, end);"));
    const std::string loop = src_block(replay, "void replay(VkCommandBuffer& cmd, NvnState& s, const uint8_t* p, const TurfActorSnapshot& turf_actor");
    const size_t rescan = src_at(loop, "if (p == mesh_rescan_at) mesh_conv_at_barrier(cmd, p + h.size, end, true);");
    CHECK((rescan > src_at(loop, "switch (h.op) {") && rescan > src_at(loop, "early_split(cmd);")));
    const size_t m = src_at(replay, "        case NOP_DRAW_MESH: {");
    CHECK(src_has(replay.substr(m, replay.find("        case NOP_DISPATCH: {", m) - m), "da.op = p;"));
}

TEST_CASE("the statistics pool asks for task and mesh counts only with meshShaderQueries") {
    CHECK(src_has(read_repo_file("gpu/vk/vk_main.cpp"), "dev.mesh_queries = dev.mesh_shader && mesh.meshShaderQueries;"));
    const std::string body = src_block(read_repo_file("gpu/vk/vk_draw.cpp"), "bool stats_make_pool() {");
    const size_t asked = src_at(body, "VK_QUERY_PIPELINE_STATISTIC_TASK_SHADER_INVOCATIONS_BIT_EXT");
    const size_t guard = body.rfind("if (", asked);
    CHECK((guard != std::string::npos && body.compare(guard, 23, "if (dev.mesh_queries) {") == 0));
}
