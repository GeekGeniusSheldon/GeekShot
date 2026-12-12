// vk_texture.cpp's two lines about the CPU ASTC decoder (cut, against a stand-in log): an illegal-block count said once a
// texture and for the first 16 textures only, with counts and ids, never a texel (astc_error_blocks_told); a refusal from
// texdecode said at most 5 times (texdecode_refused).
#include "check.h"

#include "std_all.h"

static std::vector<std::string> lines;
static void logf(const char* fmt, ...) {
    char text[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    lines.push_back(text);
}
struct Texture { uint32_t id, width, height; int nvn_format; };
#include "cut/tex_astc_error_log.inc"

TEST_CASE("illegal blocks are told once a texture, for 16 textures; refusals 5 times") {
    // (one line per texture, however often its upload decodes illegal blocks)
    for (int again = 0; again < 3; again++) astc_error_blocks_told(Texture{7, 256, 128, 0x79}, 12);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("#7 ") != std::string::npos);
    CHECK(lines[0].find("12 illegal blocks") != std::string::npos);
    CHECK(lines[0].find("256x128") != std::string::npos);
    CHECK(lines[0].find("0x79") != std::string::npos);
    // (the first 16 textures only, the last line saying so)
    for (uint32_t id = 100; id < 140; id++) astc_error_blocks_told(Texture{id, 4, 4, 0x80}, 1);
    REQUIRE(lines.size() == 16);
    CHECK(lines.back().find("no more such lines") != std::string::npos);
    CHECK(lines[0].find("no more such lines") == std::string::npos);
    // (a refusal: 5 lines at most, each saying what became of the result)
    lines.clear();
    for (int n = 0; n < 20; n++) texdecode_refused("ASTC decode", "the texels are zero");
    REQUIRE(lines.size() == 5);
    CHECK(lines[0].find("ASTC decode") != std::string::npos);
    CHECK(lines[0].find("the texels are zero") != std::string::npos);
}
