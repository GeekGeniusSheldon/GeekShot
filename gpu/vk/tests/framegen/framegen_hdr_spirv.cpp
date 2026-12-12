// Frame generation's shaders, each variant compiled here as gen-shaders makes its header: their storage images in the
// format they are for (fg_copy, fg_synth: Rgba8, or Rgb10A2 with FG_NATIVE_PQ; fg_hud's HDR: Rgb10A2).
#include "check.h"
#include <cctype>
#include <regex>
#include <set>
namespace {
// The storage images' formats (OpTypeImage with Sampled 2) of a glslang --vn header's words
std::set<uint32_t> storage_formats(const std::string& header) {
    std::vector<uint32_t> words;
    static const std::regex hex(R"(0x([0-9a-fA-F]{8})\b)");
    for (std::sregex_iterator m(header.begin(), header.end(), hex), end; m != end; ++m)
        words.push_back((uint32_t)std::stoul((*m)[1], nullptr, 16));
    std::set<uint32_t> formats;
    REQUIRE_MESSAGE((!words.empty() && words[0] == 0x07230203u), "no SPIR-V header");
    for (size_t at = 5; at < words.size();) {
        const uint32_t opcode = words[at] & 0xffff, count = words[at] >> 16;
        REQUIRE_MESSAGE((count && at + count <= words.size()), "a malformed SPIR-V instruction");
        if (opcode == 25 && words[at + 7] == 2) formats.insert(words[at + 8]);   // (OpTypeImage, Sampled 2: storage)
        at += count;
    }
    return formats;
}
}  // namespace
TEST_CASE("SDR and Native HDR shaders use their storage formats") {
    TempDir dir;
    struct Case { const char* name; const char* target; bool hdr; uint32_t format; };
    const Case cases[] = {{"fg_copy", "vulkan1.3", false, 4}, {"fg_copy", "vulkan1.3", true, 11},
                          {"fg_synth", "vulkan1.2", false, 4}, {"fg_synth", "vulkan1.2", true, 11},
                          {"fg_hud", "vulkan1.3", true, 11}};   // (SPIR-V's Rgba8 4, Rgb10A2 11)
    for (const Case& c : cases) {
        std::string stem = std::string(c.name) + (c.hdr ? "_pq" : "") + "_comp_spv";
        std::string var = stem;
        for (char& ch : var) ch = (char)std::toupper((unsigned char)ch);
        CAPTURE(stem);
        const std::string out = dir / (stem + ".h");
        const std::string cmd = std::string("\"") + LS_GLSLANG + "\" -V --target-env " + c.target + (c.hdr ? " -DFG_NATIVE_PQ" : "") +
                                " --vn " + var + " -o \"" + out + "\" \"" + repo_path(std::string("gpu/vk/shaders/") + c.name + ".comp") + "\"";
        REQUIRE(run_command(cmd) == 0);
        CHECK(storage_formats(read_file(out)) == std::set<uint32_t>{c.format});
    }
}
