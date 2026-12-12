// The curve pass's wiring in vk_shader.cpp (the mods' CURVE program hooks; the pass itself is the recompiler's check
// curve_pass): every place that makes a graphics program's key passes the curve, and the pass runs before the NaN guard.
#include "check.h"
#include "source_text.h"

#include <regex>

TEST_CASE("every graphics_key a program is made with holds its curve; the pass before the NaN guard") {
    const std::string shader = read_repo_file("gpu/vk/vk_shader.cpp");
    const std::regex made("graphics_key\\(([^;]*)\\);"), last_curve("curve(\\.get\\(\\))?\\s*\\)?$");
    int seen = 0;
    for (auto it = std::sregex_iterator(shader.begin(), shader.end(), made); it != std::sregex_iterator(); ++it) {
        std::string args = (*it)[1];
        if (src_has(args, "const Code& vs")) continue;   // (its definition)
        seen++;
        const size_t a = args.find_first_not_of(" \t\r\n"), b = args.find_last_not_of(" \t\r\n");
        args = args.substr(a, b + 1 - a);
        CAPTURE(args);
        CHECK((std::regex_search(args, last_curve) || src_has(args, "fs_head")));
    }
    CHECK(seen > 0);
    const size_t guard = src_at(shader, "Shader::Optimization::GuardFragmentOutputs(fs->program");
    CHECK_MESSAGE(src_at(shader, "CurvePass(fs->program, spec)") < guard, "the pass after the NaN guard: its output unguarded");
}
