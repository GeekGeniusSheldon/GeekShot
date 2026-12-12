// The world shaders' headers are made from their sources (compiled with glslang now).
#include "check.h"
#include "source_text.h"
#include "gpu/vk/fsr4_models.h"

bool fsr4_test_protect(void*, bool, uintptr_t*) { return false; }   // (fsr4_models.cpp's, for its SHA-256 alone)


TEST_CASE("the shaders' headers are made from their sources") {
    TempDir dir;
    for (const char* src : {"world.vert", "world.frag", "model.vert", "model.frag"}) {
        CAPTURE(src);
        std::string base = src, var;
        base[base.find('.')] = '_';
        for (char c : base + "_spv") var += (char)std::toupper((unsigned char)c);
        const std::string text = read_repo_file(std::string("gpu/vk/shaders/") + src);
        const std::string header = read_repo_file("gpu/vk/shaders/" + base + "_spv.h");
        CHECK(src_has(header.substr(0, header.find('\n')), mkwvk::fsr4_models::sha256_hex(text.data(), text.size())));
        if (!*LS_GLSLANG) continue;
        const std::string out = dir / (base + "_spv.h");
        REQUIRE(run_command(std::string("\"") + LS_GLSLANG + "\" -V --target-env vulkan1.2 --vn " + var + " -o \"" + out + "\" \"" +
                            repo_path(std::string("gpu/vk/shaders/") + src) + "\" > \"" + dir / "log" + "\"") == 0);
        CHECK(read_file(out) == header.substr(header.find('\n') + 1));
    }
}
