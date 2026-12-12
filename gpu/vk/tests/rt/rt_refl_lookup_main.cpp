// No global of the traced reflection lookup is left undefined in the game's modules (shaders/rt_refl_lookup.frag,
// rt_refl_spirv.h). The linker takes all of the compiled lookup but its main() into the lit modules, and glslang puts a
// global's initializer in main(): `bool rt_refl_gem = false;` was read undefined there, and NVIDIA's optimizer turned the
// cut-outs white (RX_VK_RT=8 at castle-gate). Every build recipes.toml makes links into a small lit module that validates;
// the linker refuses the source with the initializer put back; rt_refl_main sets rt_refl_gem itself.
#include <regex>

#include "rt_refl_link.h"
#include "source_text.h"

// (a lit program in small: the specular lookup textureLod(cube, (r.x, r.y, -r.z), roughness * L[388]))
static const char* kModule = R"(#version 460
layout(set = 0, binding = 0) uniform samplerCube env;
layout(set = 0, binding = 2, std140) uniform Light { float w[400]; } L;
layout(location = 0) in vec3 n_in;
layout(location = 2) in float rough;
layout(location = 0) out vec4 color;
void main() {
    const vec3 r = normalize(n_in);
    color = textureLod(env, vec3(r.x, r.y, -r.z), rough * L.w[388]);
}
)";
static const std::string kFixed = "bool rt_refl_gem;", kBroken = "bool rt_refl_gem = false;";

// (the defines of every build of the lookup recipes.toml makes)
static std::vector<std::vector<std::string>> lookup_builds() {
    const std::string recipes = read_repo_file("gpu/vk/shaders/recipes.toml");
    std::vector<std::vector<std::string>> builds;
    const std::regex line(R"(\{[^\n}]*source = "rt_refl_lookup\.frag"[^\n}]*\})"), quoted(R"re("(\w+)")re");
    for (std::sregex_iterator m(recipes.begin(), recipes.end(), line), end; m != end; ++m) {
        const std::string l = m->str();
        std::vector<std::string> defines;
        const size_t at = l.find("defines = [");
        if (at != std::string::npos) {
            const std::string list = l.substr(at, l.find(']', at) - at);
            for (std::sregex_iterator d(list.begin(), list.end(), quoted), e; d != e; ++d) defines.push_back((*d)[1]);
        }
        builds.push_back(defines);
    }
    return builds;
}

TEST_CASE("every build of the lookup links into a lit module that validates; a main() that sets a global is refused") {
    const auto builds = lookup_builds();
    REQUIRE_MESSAGE(builds.size() >= 8, "recipes.toml: fewer lookup builds than the eight expected");
    TempDir dir;
    REQUIRE(glsl_frag(write_text(dir / "module.frag", kModule), dir / "module.spv") == "");
    const std::string frag = read_repo_file("gpu/vk/shaders/rt_refl_lookup.frag");
    int n = 0;
    for (const auto& defines : builds) {
        std::string name;
        for (const auto& d : defines) name += d + " ";
        CAPTURE(name);
        const std::string spv = dir / ("lookup" + std::to_string(n) + ".spv"), out = dir / ("linked" + std::to_string(n++) + ".spv");
        REQUIRE(glsl_frag(write_text(spv + ".frag", frag), spv, defines) == "");
        CHECK(refl_link(spv, dir / "module.spv", out) == "");
        CHECK(spirv_valid(out, "--scalar-block-layout"));
    }
    std::string broken = frag;
    broken.replace(broken.find(kFixed), kFixed.size(), kBroken);
    REQUIRE(glsl_frag(write_text(dir / "broken.frag", broken), dir / "broken.spv", {"FULL"}) == "");
    const std::string said = refl_link(dir / "broken.spv", dir / "module.spv", dir / "broken_linked.spv");
    CHECK_MESSAGE(src_has(said, "main() does more than call"), "a lookup whose main() sets a global was linked: ", said);
}
