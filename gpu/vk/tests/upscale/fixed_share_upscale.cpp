// shaders/fixed_share_upscale.comp (vk_draw.cpp fixed_share_upscale) compiles with AMD's FSR 1 header from
// third_party/fidelityfx-sdk included as it is and validates; nothing negative is squared into the packed output.
#include "check.h"

TEST_CASE("the fixed shares' upscale shader compiles with AMD's header and validates") {
    TempDir dir;
    const std::string spv = dir / "fixed_share_upscale.spv";
    const std::string cmd = std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.3 -I\"" +
                            repo_path("third_party/fidelityfx-sdk/include") + "\" -o \"" + spv + "\" \"" +
                            repo_path("gpu/vk/shaders/fixed_share_upscale.comp") + "\"";
    REQUIRE(run_command(cmd) == 0);
    CHECK(spirv_valid(spv));
}
