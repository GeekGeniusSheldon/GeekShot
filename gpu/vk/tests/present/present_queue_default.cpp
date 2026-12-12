// The presents go on a compute family of their own only when the Debug tab's Present queue row asks for it, off by default
// on every PC (#1476, #1491: an RTX 5080 lost the GPU with it; Hookshot issue 1161): vk_main.cpp create_device's choice, cut.
#include "check.h"
#include "source_text.h"
#include "mod_toml.h"
#include <vulkan/vulkan_core.h>
#include "settings_stand_in.h"
static int& row = mkwvk::test_settings().present_queue;
static uint32_t choose(const std::vector<VkQueueFamilyProperties>& families) {
    const uint32_t n = (uint32_t)families.size();
#include "cut/present_queue_choice.inc"
    return compute_family;
}

TEST_CASE("the presents' own queue only with the row On, and only a compute family without graphics") {
    const VkQueueFlags gfx = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
    std::vector<VkQueueFamilyProperties> nvidia(3), no_compute(2);
    nvidia[0].queueFlags = no_compute[0].queueFlags = gfx;
    nvidia[1].queueFlags = no_compute[1].queueFlags = VK_QUEUE_TRANSFER_BIT;
    nvidia[2].queueFlags = VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
    row = 0;
    CHECK(choose(nvidia) == UINT32_MAX);
    row = 1;
    CHECK(choose(nvidia) == 2);
    CHECK(choose(no_compute) == UINT32_MAX);
    mkwvk::test_settings() = LsSettings{};   // (before the game's snapshot: Off)
    CHECK(choose(nvidia) == UINT32_MAX);
}

TEST_CASE("the row's declaration, and the paths that must not hold the queue") {
    const std::string decl = mod_setting(read_repo_file("game/mods/developer/mod.toml"), "present_queue");
    CHECK(toml_line(decl, "type") == "\"toggle\"");
    CHECK(toml_line(decl, "default") != "true");
    CHECK(toml_line(decl, "restart") == "true");
    CHECK(toml_line(decl, "presetExempt") == "true");
    CHECK(src_has(toml_line(decl, "place"), "tab = \"debug\""));
    CHECK_FALSE(src_has(read_repo_file("gpu/vk/vk_main.cpp"), "opts.present_queue"));
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp");
    const size_t l = src_at(replay, "[[noreturn]] void device_lost(const char* why) {");
    const std::string lost = replay.substr(l, src_at(replay, "\n}\n", l) - l);
    for (const char* n : {"dev.present_queue_supported ?", "Present queue", "replay_fatal(lost);"}) CHECK_MESSAGE(src_has(lost, n), n);
    const std::string dlss = read_repo_file("gpu/vk/vk_dlss.cpp");
    const size_t c = src_at(dlss, "void dlss_fg_close() {\n    // (not only where it is asked for now");
    const std::string close = dlss.substr(c, src_at(dlss, "\n}\n", c) - c);
    for (const char* n : {"_queue_mu", "wait_idle", "present_mu"}) CHECK_MESSAGE(!src_has(close, n), n);   // (a stuck present would hold it)
}
