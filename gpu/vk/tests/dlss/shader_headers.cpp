// The DLSS shaders' SPIR-V headers (gpu/vk/shaders/*_spv.h) are made from their sources as they are now: glslangValidator
// -V --target-env vulkan1.3 --vn <NAME>_SPV, compared word by word.
#include "check.h"
#include <algorithm>
#include <regex>
static std::vector<std::string> words(const std::string& t) {
    std::vector<std::string> out;
    const std::regex w("0x[0-9a-f]{8}");
    for (auto it = std::sregex_iterator(t.begin(), t.end(), w); it != std::sregex_iterator(); ++it) out.push_back(it->str());
    return out;
}

TEST_CASE("the DLSS shaders' headers are made from their sources") {
    TempDir dir;
    for (std::string src : {"dlss_actor.vert", "dlss_actor.frag", "dlss_prep.comp", "dlss_out.comp", "dlss_nr_composite.comp",
                            "dlss_nr_inputs.comp", "dlss_nr_hdr_proxy.comp"}) {
        CAPTURE(src);
        std::string base = src;
        std::replace(base.begin(), base.end(), '.', '_');
        std::string var = base + "_SPV";
        std::transform(var.begin(), var.end(), var.begin(), ::toupper);
        const std::string out = dir / (base + "_spv.h");
        REQUIRE(run_command(std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.3 --vn " + var + " -o \"" + out +
                            "\" \"" + repo_path("gpu/vk/shaders/" + src) + "\" > \"" + dir / "log.txt" + "\"") == 0);
        CHECK(words(read_file(out)) == words(read_repo_file("gpu/vk/shaders/" + base + "_spv.h")));
    }
}
