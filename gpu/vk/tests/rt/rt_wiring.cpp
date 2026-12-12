// Ray tracing rules over every site: the micromaps' build infos and layout (VUID-vkCmdBuildMicromapsEXT-pInfos-07515), the mesh count slots given back.
#include "check.h"
#include "mod_toml.h"
#include "source_text.h"
#include <algorithm>
#include <regex>

static std::string vk(const std::string& f) { return read_repo_file("gpu/vk/" + f); }
static std::string blank(std::string t) {   // (comments as spaces, lines kept)
    for (size_t i = 0; i + 1 < t.size(); i++) {
        if (t[i] != '/' || (t[i + 1] != '/' && t[i + 1] != '*')) continue;
        const bool line = t[i + 1] == '/';
        const size_t end = line ? t.find('\n', i) : t.find("*/", i + 2) + 2;
        for (size_t j = i; j < std::min(end, t.size()); j++) t[j] = t[j] == '\n' ? '\n' : ' ';
        i = std::min(end, t.size()) - 1;
    }
    return t;
}
static int count_re(const std::string& t, const std::string& re) {
    const std::regex r(re);
    return (int)std::distance(std::sregex_iterator(t.begin(), t.end(), r), std::sregex_iterator());
}
static bool has_re(const std::string& t, const std::string& re) { return count_re(t, re) > 0; }

TEST_CASE("the micromaps' layout cannot drift apart again (VUID-vkCmdBuildMicromapsEXT-pInfos-07515)") {
    const std::string code = blank(vk("vk_rt_scene.cpp"));
    std::smatch m;
    REQUIRE(std::regex_search(code, m, std::regex(R"(struct MeshDraw \{([\s\S]*?)\n\};)")));
    std::vector<std::string> members;
    std::istringstream in(m[1].str());
    for (std::string l; std::getline(in, l);)
        if (l.find_first_not_of(" ") != std::string::npos) members.push_back(std::regex_replace(std::regex_replace(l, std::regex(R"(\s+)"), " "), std::regex("^ | $"), ""));
    CHECK(members == std::vector<std::string>{"uint64_t key, offset;", "uint32_t cap;", "bool cards;", "uint64_t omm;", "bool kept = false;",
                                              "uint64_t vertices = 0, states = 0;"});   // (its brace lists fill them in order)
    const std::regex info(R"(VkMicromapBuildInfoEXT\s+(\w+)\s*\{([^}]*)\})");
    int infos = 0;
    for (std::sregex_iterator r(code.begin(), code.end(), info), e; r != e; ++r, ++infos)   // (field by field, never positionally)
        CHECK_MESSAGE(std::regex_replace((*r)[2].str(), std::regex(R"(^\s+|\s+$)"), "") == "VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT", r->str());
    CHECK(infos > 0);
    int builds = 0;
    for (size_t at = code.find("micromaps.push_back(mb)"); at != std::string::npos; at = code.find("micromaps.push_back(mb)", at + 1), builds++) {
        const size_t made = code.rfind("VkMicromapBuildInfoEXT mb{", at);
        CHECK((made != std::string::npos && src_has(code.substr(made, at - made), "omm_build_ok(mb)")));
    }
    CHECK(builds >= 3);   // (holes, cuts, mesh draws)
    const std::regex addr(R"((mb\.triangleArray\.deviceAddress|\b\w+\.push\.triangles|\bop\.triangles)\s*=\s*([^,;]+))");
    for (std::sregex_iterator r(code.begin(), code.end(), addr), e; r != e; ++r) {
        const std::string v = std::regex_replace((*r)[2].str(), std::regex(R"(^\s+|\s+$)"), "");
        CHECK_MESSAGE((v.rfind("omm_triangles_at(", 0) == 0 || v == "mb.triangleArray.deviceAddress" || ((*r)[1] == "op.triangles" && v == "slot")), r->str());
    }
}

TEST_CASE("the mesh draws give their count slots back") {
    const std::string code = blank(vk("vk_rt_scene.cpp"));
    CHECK_FALSE(has_re(code, R"(\+\+\s*[SM]\.mesh_slots|mesh_slots\s*\+\+|mesh_slots \+ 1)"));
    CHECK(count_re(code, R"(if \(!e\.slot && !\(e\.slot = ([SM])\.mesh_slots\.take\((?:frame|texture_frame_no\(\))\)\)\) return void\(\1\.meshes\.erase\(key\)\);)") == 3);
    const std::string go = src_block(code, "void let_mesh_go(State& S, MeshEntry& e) {");
    CHECK((src_has(go, "S.mesh_slots.give(e.slot,") && src_has(go, "e.slot = 0")));
    CHECK(src_has(src_block(code, "void let_statics_go(State& S) {"), "let_mesh_go(S, it->second);"));
    CHECK(has_re(code, R"(let_mesh_go\(S, e\);\s*it = S\.meshes\.erase\(it\);)"));   // (the idle eviction)
}
