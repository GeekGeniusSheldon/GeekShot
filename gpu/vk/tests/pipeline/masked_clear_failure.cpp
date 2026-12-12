// A masked clear whose layout, shader module or pipeline the driver did not make is not kept, is tried again, then backs
// off to a try every kClearRetryEvery clears (#1787): clear_pipeline read in the source.
#include "check.h"
#include "source_text.h"
#include <regex>

TEST_CASE("clear_pipeline keeps nothing that failed, and backs off") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string body = src_block(draw, "VkPipeline clear_pipeline(const Targets& at, int index, uint32_t mask, int kind) {");
    CHECK(std::regex_search(draw, std::regex(R"(constexpr int kClearTries = \d+;)")));
    std::smatch every;
    REQUIRE(std::regex_search(draw, every, std::regex(R"(constexpr int kClearRetryEvery = (\d+);)")));
    CHECK(std::stoi(every[1]) > 1);
    const char* gate = "if (failed.tries >= kClearTries && ++failed.waited < kClearRetryEvery) return VK_NULL_HANDLE;";
    CHECK(src_at(body, gate) < src_at(body, "failed.waited = 0;"));
    CHECK(src_at(body, "failed.waited = 0;") < src_at(body, "guarded_shader_module"));
    CHECK(src_has(body, "++failed.tries == kClearTries"));
    for (auto [call, check] : {std::pair{"vkCreatePipelineLayout(", "if (lr != VK_SUCCESS || !made) return fail("},
                               std::pair{"guarded_shader_module(&mi, &vm)", "if (vr != VK_SUCCESS || !vm) return fail("},
                               std::pair{"guarded_shader_module(&mi, &fm)", "if (fr != VK_SUCCESS || !fm) {"},
                               std::pair{"cached_graphics(&ci, &pl)", "if (pr != VK_SUCCESS || !pl) {"}}) {
        CAPTURE(call);
        CHECK(src_at(body, call) < src_at(body, check));
    }
    CHECK(std::regex_search(body, std::regex(R"(VkResult \w+ = vkCreatePipelineLayout\(dev\.device, &li, nullptr, &made\);)")));
    CHECK(src_at(body, "clear_layout = made;") > src_at(body, "if (lr != VK_SUCCESS || !made)"));
    CHECK(src_has(src_block(body, "if (fr != VK_SUCCESS || !fm) {"), "vkDestroyShaderModule(dev.device, vm, nullptr);"));
    CHECK(src_has(src_block(body, "if (pr != VK_SUCCESS || !pl) {"), "return fail("));
    CHECK(src_at(body, "if (pr != VK_SUCCESS || !pl)") < src_at(body, "clear_pipes[key] = pl;"));
    CHECK(src_count(body, "clear_pipes[key] =") == 1);
    CHECK(src_has(body, "clear_failures.erase(key);"));
}
