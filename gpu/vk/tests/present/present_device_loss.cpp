// Every WSI call of the native present (vk_replay.cpp present_image_with_trial, both presents and both acquires) routes a lost
// device to device_lost() before going on, on its own line or the next (a present's: before reflex_presented()).
#include "check.h"
#include "source_text.h"
#include <regex>
#include <sstream>

TEST_CASE("each presentation call site reports a lost device") {
    const std::string text = read_repo_file("gpu/vk/vk_replay.cpp");
    std::smatch m;
    REQUIRE(std::regex_search(text, m, std::regex(R"(\nvoid present_image_with_trial\([^;{}]*\) \{\n)")));
    std::string present = text.substr(m.position(0));
    present = present.substr(0, src_at(present, "\nnamespace {\n/// What follows a present"));
    std::vector<std::string> lines;
    std::istringstream in(present);
    for (std::string l; std::getline(in, l);) lines.push_back(l);
    const std::regex routed(R"(^\s*if \(\w+ == VK_ERROR_DEVICE_LOST\) device_lost\(\);\s*$)");
    for (const std::string call : {"vkWaitForFences", "vkAcquireNextImageKHR", "vkResetFences", "vkResetCommandPool", "vkBeginCommandBuffer",
                                   "vkEndCommandBuffer", "frame_tail_submit", "vkQueuePresentKHR"}) {
        CAPTURE(call);
        const std::regex at("\\b" + call + "\\(");
        int found = 0;
        for (size_t i = 0; i < lines.size(); i++) {
            if (!std::regex_search(lines[i], at)) continue;
            found++;
            bool ok = src_has(lines[i], "device_lost();");
            for (size_t j = i + 1; !ok && j < lines.size(); j++) {
                if (call != "vkQueuePresentKHR" && j > i + 1) break;
                if (src_has(lines[j], "    reflex_presented();")) break;
                ok = std::regex_search(lines[j], routed);
            }
            CHECK_MESSAGE(ok, lines[i]);
        }
        CHECK(found == (call == "vkQueuePresentKHR" || call == "vkAcquireNextImageKHR" ? 2 : 1));
    }
    const std::string retry = src_block(text, "VkResult submit_or_retry(const VkSubmitInfo2& si");   // (#2081: returns the result as it came)
    CHECK(std::regex_search(retry, std::regex(R"(\bvkQueueSubmit2\(dev\.queue, 1, &si, fence\))")));
    CHECK(src_has(retry, "    return res;\n}"));
}
