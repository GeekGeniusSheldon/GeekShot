// sharpen.comp compiles, packed (B10G11R11) and with SHARPEN_RGBA16F, as gen-shaders builds it.
#include "check.h"

TEST_CASE("sharpen.comp compiles, as it is and with SHARPEN_RGBA16F") {
    TempDir dir;
    for (const char* d : {"", "-DSHARPEN_RGBA16F "}) {
        CAPTURE(d);
        CHECK(run_command(std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.2 " + d + "-o \"" + (dir / "s.spv") + "\" \"" +
                          repo_path("gpu/vk/shaders/sharpen.comp") + "\"") == 0);
    }
}
