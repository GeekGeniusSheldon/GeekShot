// The lantern lights' highlight on glossy surfaces (shaders/rt_refl_lookup.frag rt_refl_highlight and rt_refl_lamps,
// rt_refl_spirv.h, vk_rt_refl.cpp): the lookup compiles and validates in all eight builds, and links, as the game's lit
// programs are patched, into a module shaped like the game's specular lookup at sets 1 to 3, validating, with the lights'
// grid at binding 8 of that set. A link that fails is every program's reflections off. Also, in its scope: lamp_grid's
// conditions, the grid's place and the lobe's constants (the file-wide rest is in wiring.toml).
#include "std_all.h"

#include "rt_refl_link.h"
#include "source_text.h"

static const char* kLit = R"(#version 450
layout(set = 0, binding = 1) uniform samplerCube env;
layout(set = 0, binding = 2, std140) uniform Light { float L[1100]; } lb;
layout(location = 0) in vec3 dir;
layout(location = 1) in float rough;
layout(location = 0) out vec4 outc;
void main() {
    vec4 s = textureLod(env, vec3(dir.x, dir.y, -dir.z), rough * lb.L[388]);
    outc = vec4(s.rgb * pow(s.a, 2.0) * 3.0, 1.0);
}
)";

// (set, binding) of every variable decorated in a module
static std::vector<std::pair<uint32_t, uint32_t>> decorations(const std::vector<uint32_t>& w) {
    std::map<uint32_t, uint32_t> sets, bindings;
    for (size_t at = 5; at < w.size() && (w[at] >> 16);) {
        const uint32_t n = w[at] >> 16, op = w[at] & 0xffff;
        if (op == 71 && n == 4 && w[at + 2] == 34) sets[w[at + 1]] = w[at + 3];
        if (op == 71 && n == 4 && w[at + 2] == 33) bindings[w[at + 1]] = w[at + 3];
        at += n;
    }
    std::vector<std::pair<uint32_t, uint32_t>> found;
    for (const auto& [id, set] : sets)
        if (bindings.count(id)) found.push_back({set, bindings[id]});
    return found;
}

TEST_CASE("the lookup compiles in all eight builds and links into a lit module with the grid at binding 8") {
    // (the builds gpu/vk/shaders/recipes.toml makes of the lookup: its defines)
    const std::vector<std::pair<std::string, std::vector<std::string>>> builds = {
        {"rt_refl_lookup_frag", {"FULL"}}, {"rt_refl_lookup_views_frag", {"FULL", "VIEWS"}}, {"rt_refl_lookup_basic_frag", {}},
        {"rt_refl_lookup_basic_views_frag", {"VIEWS"}}, {"rt_refl_lookup_alpha_frag", {"ALPHA"}},
        {"rt_refl_lookup_alpha_views_frag", {"ALPHA", "VIEWS"}}, {"rt_refl_lookup_alpha_fetch_frag", {"ALPHA", "FETCH"}},
        {"rt_refl_lookup_alpha_fetch_views_frag", {"ALPHA", "FETCH", "VIEWS"}}};
    TempDir dir;
    REQUIRE(glsl_frag(write_text(dir / "lit.frag", kLit), dir / "lit.spv") == "");
    for (const auto& [name, defines] : builds) {
        CAPTURE(name);
        const std::string spv = dir / (name + ".spv");
        REQUIRE(glsl_frag(repo_path("gpu/vk/shaders/rt_refl_lookup.frag"), spv, defines) == "");
        CHECK(spirv_valid(spv));
        const bool early = std::find(defines.begin(), defines.end(), "VIEWS") != defines.end();
        for (uint32_t set : {1u, 2u, 3u}) {   // (the program's free set: 1, or 2 where global illumination's term took 1)
            CAPTURE(set);
            const std::string out = dir / (name + "_" + std::to_string(set) + ".spv");
            REQUIRE(refl_link(spv, dir / "lit.spv", out, set, early) == "");
            CHECK(spirv_valid(out));
            const auto found = decorations(spv_words(out));
            const auto has = [&](uint32_t b) { return std::find(found.begin(), found.end(), std::make_pair(set, b)) != found.end(); };
            CHECK_MESSAGE(has(8), "no binding 8 (the lantern lights' grid)");
            CHECK_MESSAGE((has(0) && has(1) && has(4)), "the lookup's other bindings are not in the set");
            for (const auto& [s, b] : found)
                if (s == set) CHECK_MESSAGE(b <= 8, "a binding past the set's ninth");
        }
    }
}
