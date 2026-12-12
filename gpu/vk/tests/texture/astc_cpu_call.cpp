// The renderer's CPU ASTC call (upload_inner's texdecode::astc_decode statement, cut) and its sRGB rule (astc_nvn_srgb):
// an all-zero (illegal) block decodes to 00000000, not texdecode's magenta, and is counted; a legal block decodes in the
// sRGB mode for sRGB formats and the linear one otherwise; astc_nvn_srgb is vk_format()'s rule (vk_formats.cpp).
#include "check.h"

#include "std_all.h"
#include <regex>
#include <span>

#include "gpu/vk/texdecode/texdecode.h"
namespace texdecode = mkwvk::texdecode;

#include "cut/tex_astc_nvn_srgb.inc"

namespace {
struct Level { uint32_t w, d; };
struct Tex { int block_w, block_h, nvn_format; };

// (one call as upload_inner makes it, on a level of 8 x 8 texels of 4 x 4 blocks)
int64_t call(const std::vector<uint8_t>& in, int nvn, std::vector<uint8_t>& result) {
    const Level g{8, 1};
    const uint32_t px_h = 8;
    const Tex tex{4, 4, nvn};
    const uint64_t block_bytes = in.size(), out_bytes = result.size();
    uint8_t* const out = result.data();
    const uint8_t* const blocks = in.data();
#include "cut/tex_astc_cpu_call.inc"
    return bad;
}
}  // namespace

TEST_CASE("astc_nvn_srgb is vk_format's rule") {
    const std::string formats = read_repo_file("gpu/vk/vk_formats.cpp");
    std::smatch m;
    const std::regex rule(R"(if \(nvn_format >= (0x[0-9a-f]+) && nvn_format <= (0x[0-9a-f]+)\) \{\s*const int i = [^;]*;\s*const bool srgb = nvn_format >= (0x[0-9a-f]+);)");
    REQUIRE_MESSAGE(std::regex_search(formats, m, rule),
                    "vk_format()'s ASTC range and sRGB rule are not where this check reads them (vk_formats.cpp)");
    const int first = std::stoi(m[1].str(), nullptr, 16), last = std::stoi(m[2].str(), nullptr, 16),
              from = std::stoi(m[3].str(), nullptr, 16);
    for (int nvn = 0; nvn < 0x100; nvn++) {
        CAPTURE(nvn);
        CHECK(astc_nvn_srgb(nvn) == (nvn >= first && nvn <= last && nvn >= from));
    }
}

TEST_CASE("illegal blocks decode to zero and are counted; legal ones in their format's mode") {
    std::vector<uint8_t> out(8 * 8 * 4, 0x5A);
    for (int nvn : {0x79, 0x87}) {   // (a linear and an sRGB format)
        CAPTURE(nvn);
        const std::vector<uint8_t> zero(4 * 16, 0);
        CHECK(call(zero, nvn, out) == 4);   // (the four blocks are counted)
        for (uint8_t value : out) REQUIRE(value == 0);
    }
    // (a legal block, from the texdecode partitions check's controls)
    static const uint8_t legal_block[16] = {0xbe, 0x87, 0xd5, 0x47, 0x3e, 0xb6, 0x10, 0xa8,
                                            0xd2, 0xc3, 0xf6, 0xea, 0x00, 0xe6, 0x5e, 0x8d};
    std::vector<uint8_t> legal;
    for (int b = 0; b < 4; b++) legal.insert(legal.end(), legal_block, legal_block + 16);
    uint8_t lin[4 * 4 * 4], srgb[4 * 4 * 4];
    REQUIRE(texdecode::astc_decode_block(legal_block, 4, 4, false, lin));
    REQUIRE(texdecode::astc_decode_block(legal_block, 4, 4, true, srgb));
    REQUIRE(std::memcmp(lin, srgb, sizeof lin) != 0);
    CHECK(call(legal, 0x79, out) == 0);
    for (int y = 0; y < 8; y++)
        CHECK((!std::memcmp(&out[y * 8 * 4], &lin[(y % 4) * 16], 16) && !std::memcmp(&out[y * 8 * 4 + 16], &lin[(y % 4) * 16], 16)));
    CHECK(call(legal, 0x87, out) == 0);
    for (int y = 0; y < 8; y++)
        CHECK((!std::memcmp(&out[y * 8 * 4], &srgb[(y % 4) * 16], 16) && !std::memcmp(&out[y * 8 * 4 + 16], &srgb[(y % 4) * 16], 16)));
}
