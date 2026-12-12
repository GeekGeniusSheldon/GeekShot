// The compute path's source rules a wiring.toml cannot say (an order, a count, a function's scope): a compute program's
// local memory from its control section, its pipeline read and published atomically, and the dispatch clock behind
// RX_VK_SLOW_DISPATCH.
#include "check.h"
#include "source_text.h"
#include <regex>
#include <sstream>

TEST_CASE("Program::compute_pipeline is only used through std::atomic_ref in vk_draw.cpp") {
    // (the build worker, the dispatch and the precompile write it while other recording threads read it)
    const std::string src = read_repo_file("gpu/vk/vk_draw.cpp");
    std::stringstream lines(src);
    int uses = 0, n = 0;
    std::vector<std::string> plain;
    const std::regex word("\\bcompute_pipeline\\b");
    for (std::string line; std::getline(lines, line);) {
        n++;
        const std::string code = line.substr(0, line.find("//"));
        for (auto it = std::sregex_iterator(code.begin(), code.end(), word); it != std::sregex_iterator(); ++it) {
            const size_t at = it->position(), end = at + it->length();
            if (end < code.size() && code[end] == '_') continue;
            uses++;
            const size_t from = at > 40 ? at - 40 : 0;
            if (code.substr(from, at - from).find("std::atomic_ref<VkPipeline>(") == std::string::npos)
                plain.push_back(std::to_string(n) + ": " + line);
        }
    }
    CHECK_MESSAGE(uses >= 5, "compute_pipeline is barely used in vk_draw.cpp now: this check needs updating");
    CAPTURE(plain.size());
    for (const auto& p : plain) CHECK_MESSAGE(false, "used without std::atomic_ref: ", p);
    CHECK_MESSAGE(!src_has(src, "cached_compute(&ci, &p.compute_pipeline)"),
                  "the synchronous build writes compute_pipeline in place, before it is made");
}
