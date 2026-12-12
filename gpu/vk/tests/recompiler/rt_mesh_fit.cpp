// The ray tracing shaders read the mesh fallback's records with the renderer's own line length: MESH_FALLBACK_RECORD_WORDS
// (emit_spirv.h) over the program's record words. rt_scene_mesh, rt_scene_omm and rt_hit_uvhash write that size out as
// `(N << 20)`; the buffer was once doubled and they kept the old one, so every captured mesh draw read the wrong words.
#include <cstdint>
#include "check.h"
#include "text_checks.h"

TEST_CASE("the ray tracing shaders read the mesh fallback's records at its line length") {
    const std::string header = read_repo_file("gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv.h");
    std::smatch m;
    REQUIRE_MESSAGE(std::regex_search(header, m, std::regex(R"(MESH_FALLBACK_RECORD_WORDS\s*=\s*(\d+)u\s*<<\s*(\d+)\s*;)")),
                    "MESH_FALLBACK_RECORD_WORDS not found in emit_spirv.h");
    const uint64_t want = std::stoull(m[1]) << std::stoi(m[2]);
    for (const char* name : {"rt_scene_mesh.comp", "rt_scene_omm.comp", "rt_hit_uvhash.comp"}) {
        CAPTURE(name);
        const std::string text = read_repo_file(std::string("gpu/vk/shaders/") + name);
        const auto sizes = all_matches(text, std::regex(R"(\((\d+)u\s*<<\s*(\d+)\)\s*/\s*max\()"));
        CHECK_MESSAGE(sizes.size() == 2, "expected 2 uses of the record fit");
        for (const auto& s : sizes) CHECK((std::stoull(s[1]) << std::stoi(s[2])) == want);
    }
}
