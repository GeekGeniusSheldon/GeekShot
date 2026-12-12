// The late pages' fix's shaders: late_fix.comp's Fix and wb_diff.comp's Chunk have vk_memory.cpp's LateFix and WbdChunk
// fields (same sizes, same order), and their SPIR-V headers are made from the sources as they are (with glslang).
#include "check.h"
#include "std_all.h"
#include <tuple>
#include <regex>
using Fields = std::vector<std::pair<std::string, int>>;
static Fields fields(const std::string& text, const std::string& start) {   // (uint64_t a, b; uint c; -> a 8, b 8, c 4)
    static const std::map<std::string, int> sizes = {{"uint64_t", 8}, {"uint32_t", 4}, {"uvec2", 8}, {"uint", 4}};
    const size_t at = text.find(start);
    REQUIRE(at != std::string::npos);
    std::string body = text.substr(at + start.size());
    body = std::regex_replace(body.substr(0, body.find('}')), std::regex("//[^\n]*"), "");
    Fields out;
    std::stringstream decls(body);
    for (std::string decl; std::getline(decls, decl, ';');) {
        std::stringstream d(decl);
        std::string kind, names;
        if (!(d >> kind)) continue;
        std::getline(d, names);
        REQUIRE_MESSAGE(sizes.count(kind), "a field of a type this check does not know: ", decl);
        std::stringstream ns(names);
        for (std::string n; std::getline(ns, n, ',');) out.push_back({std::regex_replace(n, std::regex("\\s+"), ""), sizes.at(kind)});
    }
    return out;
}

TEST_CASE("the shaders' tables are vk_memory.cpp's structs, and their headers their sources") {
    const std::string memory = read_repo_file("gpu/vk/vk_memory.cpp");
    for (auto [comp, glsl, cpp] : {std::tuple{"late_fix", "struct Fix {", "struct LateFix {"}, std::tuple{"wb_diff", "struct Chunk {", "struct WbdChunk {"}}) {
        CAPTURE(comp);
        CHECK(fields(read_repo_file(std::string("gpu/vk/shaders/") + comp + ".comp"), glsl) == fields(memory, cpp));
        if (!*LS_GLSLANG) continue;   // (no glslang here: the headers not checked)
        TempDir tmp;
        const std::string var = std::string(comp == std::string("late_fix") ? "LATE_FIX" : "WB_DIFF") + "_COMP_SPV";
        const std::string out = tmp / "h.h";
        REQUIRE(run_command(std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.3 --vn " + var + " -o \"" + out + "\" \"" +
                            repo_path(std::string("gpu/vk/shaders/") + comp + ".comp") + "\"") == 0);
        auto words = [](const std::string& t) {
            std::vector<std::string> w;
            static const std::regex hex("0x[0-9a-f]{8}");
            for (std::sregex_iterator m(t.begin(), t.end(), hex), e; m != e; ++m) w.push_back(m->str());
            return w;
        };
        CHECK(words(read_file(out)) == words(read_repo_file(std::string("gpu/vk/shaders/") + comp + "_comp_spv.h")));
    }
}
