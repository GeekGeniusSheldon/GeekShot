// RGB textures widened to RGBA (vk_texture.cpp widen_rows) get an alpha of one in their own format: by component size
// alone it read -0.008 for R8G8B8_SNORM, 0.23 for R16G16B16_UNORM, 255 or 0x3F800000 for the integer formats.
#include "check.h"
#include "src_rules.h"
#include <vulkan/vulkan.h>
#include <cstring>
#include "cut/tex_widen.inc"

TEST_CASE("each widened format's alpha one") {
    const struct { VkFormat f; int from, to; uint64_t alpha; } cases[] = {
        {VK_FORMAT_R8G8B8_UNORM, 3, 4, 0xFF}, {VK_FORMAT_R8G8B8_SNORM, 3, 4, 0x7F}, {VK_FORMAT_R8G8B8_UINT, 3, 4, 1},
        {VK_FORMAT_R8G8B8_SINT, 3, 4, 1}, {VK_FORMAT_R16G16B16_SFLOAT, 6, 8, 0x3C00}, {VK_FORMAT_R16G16B16_UNORM, 6, 8, 0xFFFF},
        {VK_FORMAT_R16G16B16_SNORM, 6, 8, 0x7FFF}, {VK_FORMAT_R16G16B16_UINT, 6, 8, 1}, {VK_FORMAT_R16G16B16_SINT, 6, 8, 1},
        {VK_FORMAT_R32G32B32_SFLOAT, 12, 16, 0x3F800000}, {VK_FORMAT_R32G32B32_UINT, 12, 16, 1}, {VK_FORMAT_R32G32B32_SINT, 12, 16, 1}};
    for (const auto& c : cases) {
        CAPTURE(c.f);
        uint8_t src[2 * 12], dst[2 * 16];
        for (int i = 0; i < 2 * c.from; i++) src[i] = (uint8_t)(0x40 + i);
        std::memset(dst, 0xEE, sizeof dst);
        widen_rows(dst, src, 2, c.from, c.to, widen_alpha(c.f));
        for (int t = 0; t < 2; t++) {
            uint64_t a = 0;
            std::memcpy(&a, dst + t * c.to + c.from, c.to - c.from);
            CHECK(std::memcmp(dst + t * c.to, src + t * c.from, c.from) == 0);
            CHECK(a == c.alpha);
        }
    }
    CHECK(src_has(repo_block("gpu/vk/vk_texture.cpp", "bool upload_inner(Texture& tex, const Ranges* dirty, uint64_t* moved) {"), "widen_alpha(src_vf)"));
}
