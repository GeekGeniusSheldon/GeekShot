// The traced reflections share rays only with live neighbours (shaders/rt_refl_lookup.frag, rt_refl_spirv.h): a quad's
// pixels share one ray through quad swaps, and a lane that left the program (the cut-outs' alpha test demotes and returns
// before the lookup) answers garbage. So a neighbour counts only when the quad's ballot has its lane, the linker carries
// the ballot into the game's modules and shares a built-in the module has, and the device is asked for ballots. The source
// rules are checked on broken copies too (the mutants).
#include <regex>

#include "rt_refl_link.h"
#include "source_text.h"

// (comments blanked, each character but a newline a space)
static std::string blank(const std::string& t) {
    std::string s = t;
    for (size_t i = 0; i < s.size(); i++) {
        if (s.compare(i, 2, "//") == 0) {
            for (; i < s.size() && s[i] != '\n'; i++) s[i] = ' ';
        } else if (s.compare(i, 2, "/*") == 0) {
            const size_t end = s.find("*/", i + 2);
            const size_t stop = end == std::string::npos ? s.size() : end + 2;
            for (; i < stop; i++)
                if (s[i] != '\n') s[i] = ' ';
            i--;
        }
    }
    return s;
}
static void edit(std::string& text, const std::string& from, const std::string& to) {
    const size_t at = text.find(from);
    REQUIRE_MESSAGE(at != std::string::npos, "the mutant's text is gone: ", from);
    text.replace(at, from.size(), to);
}

TEST_CASE("the lookup gates every neighbour by the quad's ballot; the linker and the device carry it") {
    std::string frag = read_repo_file("gpu/vk/shaders/rt_refl_lookup.frag"), link = read_repo_file("gpu/vk/rt_refl_spirv.h"),
                refl = read_repo_file("gpu/vk/vk_rt_refl.cpp");
#if LS_MUTANT == 1
    edit(frag, "#extension GL_KHR_shader_subgroup_ballot : require", "");
#elif LS_MUTANT == 2
    edit(frag, "ok_h = live_h && ", "ok_h = ");
#elif LS_MUTANT == 3
    edit(frag, "ok_d = live_d && ", "ok_d = ");
#elif LS_MUTANT == 4
    edit(frag, "lane ^ 2u", "lane ^ 1u");
#elif LS_MUTANT == 5
    edit(link, "op == 339 || op == 341", "op == 341");
#elif LS_MUTANT == 6
    edit(link, "id[a[2]] = mine->second, shared[a[2]] = 1;", "");
#elif LS_MUTANT == 7
    edit(refl, "VK_SUBGROUP_FEATURE_BALLOT_BIT", "VK_SUBGROUP_FEATURE_QUAD_BIT");
#endif
    const std::string fc = blank(frag), lc = blank(link), rc = blank(refl);
    CHECK_MESSAGE(src_has(fc, "#extension GL_KHR_shader_subgroup_ballot : require"), "the lookup does not enable ballots");
    CHECK_MESSAGE((src_has(fc, "const uvec4 live = subgroupBallot(true);") && src_has(fc, "const uint lane = gl_SubgroupInvocationID;")),
                  "the lookup does not take the quad's live lanes");
    for (const auto& sx : {std::pair<std::string, int>{"h", 1}, std::pair<std::string, int>{"v", 2}, std::pair<std::string, int>{"d", 3}}) {
        const std::string& side = sx.first;
        const int x = sx.second;
        CAPTURE(side);
        CHECK_MESSAGE(std::regex_search(fc, std::regex("live_" + side + R"( = subgroupBallotBitExtract\(live, lane \^ )" +
                                                       std::to_string(x) + R"(u\))")),
                      "the neighbour's lane is not lane ^ ", x, " of the ballot");
        CHECK_MESSAGE(std::regex_search(fc, std::regex(R"(\bok_)" + side + " = live_" + side + " && ")),
                      "the neighbour is shared with without the ballot saying it is live");
    }
    const size_t swaps = fc.find("subgroupQuadSwapHorizontal(me)");
    CHECK_MESSAGE((swaps != std::string::npos && src_has(fc.substr(0, swaps), "subgroupBallot(true)")),
                  "the ballot is not taken before the swaps");
    CHECK_MESSAGE(src_has(lc, "op == 339 || op == 341"), "the linker does not know the ballot's instructions");
    CHECK_MESSAGE((src_has(lc, "if (count_ == 4 && a[2] == kBuiltIn) builtin_of[a[1]] = a[3];") &&
                   src_has(lc, "id[a[2]] = mine->second, shared[a[2]] = 1;")),
                  "the linker does not share a built-in the module has");
    CHECK_MESSAGE(src_has(rc, "VK_SUBGROUP_FEATURE_BALLOT_BIT"), "vk_rt_refl.cpp does not ask the device for ballots");
}

// (a lit program in small, as the game's cut-outs are: its alpha test demotes and returns before the specular lookup, and
// it reads gl_SubgroupInvocationID itself)
static const char* kModule = R"(#version 460
#extension GL_EXT_demote_to_helper_invocation : require
#extension GL_KHR_shader_subgroup_basic : require
layout(set = 0, binding = 0) uniform samplerCube env;
layout(set = 0, binding = 1) uniform sampler2D albedo;
layout(set = 0, binding = 2, std140) uniform Light { float w[400]; } L;
layout(location = 0) in vec3 n_in;
layout(location = 1) in vec2 uv;
layout(location = 2) in float rough;
layout(location = 0) out vec4 color;
void main() {
    const vec4 a = texture(albedo, uv);
    if (a.a < 0.5) {
        demote;
        return;
    }
    color = vec4(float(gl_SubgroupInvocationID));
    const vec3 r = normalize(n_in);
    color += textureLod(env, vec3(r.x, r.y, -r.z), rough * L.w[388]);
}
)";

TEST_CASE("linked into a module that demotes before its lookup: the ballot, one gl_SubgroupInvocationID, valid") {
    TempDir dir;
    REQUIRE(glsl_frag(write_text(dir / "module.frag", kModule), dir / "module.spv") == "");
    // (the lookup's builds as recipes.toml makes them: the full one and the ALPHA one)
    for (const char* define : {"FULL", "ALPHA"}) {
        CAPTURE(define);
        const std::string spv = dir / (std::string(define) + ".spv"), out = dir / (std::string(define) + ".linked.spv");
        REQUIRE(glsl_frag(repo_path("gpu/vk/shaders/rt_refl_lookup.frag"), spv, {define}) == "");
        REQUIRE(refl_link(spv, dir / "module.spv", out) == "");
        CHECK(spirv_valid(out, "--scalar-block-layout"));
        const auto w = spv_words(out);
        bool ballot = false, extract = false;
        int builtins = 0;
        for (size_t at = 5; at < w.size();) {
            const uint32_t count = w[at] >> 16, op = w[at] & 0xffff;
            REQUIRE_MESSAGE(count > 0, "a broken instruction in the linked module");
            ballot |= op == 339, extract |= op == 341;
            // (OpDecorate <id> BuiltIn SubgroupLocalInvocationId: one variable of it, the module's own)
            if (op == 71 && count == 4 && w[at + 2] == 11 && w[at + 3] == 41) builtins++;
            at += count;
        }
        CHECK_MESSAGE((ballot && extract), "the linked module has no ballot");
        CHECK_MESSAGE(builtins == 1, "gl_SubgroupInvocationID variables in the linked module: ", builtins);
    }
}
