// Every CPU write of guest memory is told to the write-back shadows (PR 1109's review; stale_shadow.cpp runs the sequence).
#include "check.h"
#include "src_rules.h"
#include <filesystem>
#include <regex>

TEST_CASE("every raw host->gpu_write is guest_cpu_write's, or marked and followed by guest_cpu_wrote") {
    const std::string wrapper = repo_block("gpu/vk/vk_memory.cpp", "int guest_cpu_write(");
    for (const auto& e : std::filesystem::directory_iterator(repo_path("gpu/vk"))) {
        if (e.path().extension() != ".cpp") continue;
        const std::string name = e.path().filename().string(), text = read_file(e.path().string());
        for (size_t at = text.find("host->gpu_write("); at != std::string::npos; at = text.find("host->gpu_write(", at + 1)) {
            const size_t ls = text.rfind('\n', at) + 1;
            std::string line = text.substr(ls, text.find('\n', at) - ls);
            const std::string trimmed = line.substr(line.find_first_not_of(" \t"));
            if (name == "vk_memory.cpp" && src_has(wrapper, trimmed)) continue;
            CAPTURE(name);
            CAPTURE(line);
            CHECK(src_has(line, "shadows hear of"));
            CHECK(src_has(text.substr(at, 4000), "guest_cpu_wrote("));
        }
    }
}
