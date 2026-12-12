// RX_VK_PASS_TIMING names the mesh fallback's compute ("fallback prog <key>") and an indirect mesh draw's argument conversion
// ("meshconv"): untimed they were ~9 ms a frame of GPU time between the spans on a Steam Deck. Each span opens after
// end_pass (one span at a time a command buffer) and before the first command it covers.
#include "check.h"
#include "source_text.h"

static void opened_between(const std::string& body, const std::string& span, const std::string& first) {
    const size_t at = src_at(body, span);
    CHECK(src_at(body, "end_pass(cmd);") < at);
    CHECK(at < src_at(body, first));
    CHECK(!src_has(body, "begin_pass("));   // (a pass begun inside the span would go untimed)
}

TEST_CASE("the fallback's compute and meshconv are spans of their own") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string record = src_block(draw, "bool fallback_record(VkCommandBuffer cmd, Program& p, const DrawArgs& d) {");
    CHECK(src_has(record, "\"fallback prog %016llx\""));
    opened_between(record, "GprofSpan span(cmd, label);", "full_barrier(cmd);");
    for (const char* command : {"vkCmdFillBuffer(cmd, f->records", "vkCmdBindPipeline", "vkCmdDispatch"})
        CHECK_MESSAGE(src_at(record, "GprofSpan span(cmd, label);") < src_at(record, command), command);
    opened_between(src_block(draw, "bool mesh_indirect_convert(VkCommandBuffer cmd, const DrawArgs& d) {"), "GprofSpan gp(cmd, \"meshconv ",
                   "vkCmdPipelineBarrier2(");
}
