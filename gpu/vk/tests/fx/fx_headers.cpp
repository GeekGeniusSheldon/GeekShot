// The screen effects' shader headers (gpu/vk/shaders/fx_*_spv.h) are their sources compiled by glslang now, after the
// header's first line (which names the source's sha256).
#include "check.h"

TEST_CASE("each effects shader header is its source compiled now") {
    struct H { const char *src, *header, *vn, *extra; };
    const H all[] = {{"fx.vert", "fx_vert_spv.h", "FX_VERT_SPV", ""},
                     {"fx_load.comp", "fx_load_comp_spv.h", "FX_LOAD_COMP_SPV", ""},
                     {"fx_load.comp", "fx_load32_comp_spv.h", "FX_LOAD32_COMP_SPV", "-DFX_LOAD32"},
                     {"fx_store.comp", "fx_store_comp_spv.h", "FX_STORE_COMP_SPV", ""},
                     {"fx_store.comp", "fx_store_rgba_comp_spv.h", "FX_STORE_RGBA_COMP_SPV", "-DFX_RGBA16F"},
                     {"fx_store.comp", "fx_store_e5_comp_spv.h", "FX_STORE_E5_COMP_SPV", "-DFX_RGB9E5"},
                     {"fx_copy.frag", "fx_copy_frag_spv.h", "FX_COPY_FRAG_SPV", ""}};
    TempDir dir;
    for (const H& h : all) {
        CAPTURE(h.header);
        const std::string out = dir / h.header;
        REQUIRE(run_command(std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.2 " + h.extra + " --vn " + h.vn +
                            " -o \"" + out + "\" \"" + repo_path(std::string("gpu/vk/shaders/") + h.src) + "\" > \"" + out +
                            ".log\" 2>&1") == 0);
        const std::string kept = read_repo_file(std::string("gpu/vk/shaders/") + h.header);
        const std::string first = kept.substr(0, kept.find('\n'));
        CHECK_MESSAGE(first.find(std::string("// ") + h.src + " sha256 ") == 0, first);
        CHECK(read_file(out) == kept.substr(kept.find('\n') + 1));
    }
}
