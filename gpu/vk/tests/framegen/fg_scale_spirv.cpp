// The window pass (gpu/vk/shaders/fg_scale.comp) compiles, as it is and with FG_SCALE_PQ, as gen-shaders builds its two
// headers (fg_scale_comp_spv.h, fg_scale_pq_comp_spv.h) at every build.
#include "check.h"

TEST_CASE("fg_scale.comp compiles, as it is and with FG_SCALE_PQ") {
    TempDir dir;
    const struct { const char* name; const char* var; const char* defines; } headers[] = {
        {"fg_scale_comp_spv.h", "FG_SCALE_COMP_SPV", ""}, {"fg_scale_pq_comp_spv.h", "FG_SCALE_PQ_COMP_SPV", "-DFG_SCALE_PQ "}};
    for (const auto& h : headers) {
        CAPTURE(h.name);
        const std::string cmd = std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.2 " + h.defines + "--vn " + h.var +
                                " -o \"" + (dir / h.name) + "\" \"" + repo_path("gpu/vk/shaders/fg_scale.comp") + "\"";
        CHECK(run_command(cmd) == 0);
    }
}
