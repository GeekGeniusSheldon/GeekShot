// vk_texture.cpp's texture_size_ok (cut): a size from the game's files past the GPU's image limits (or a sample count
// Vulkan has not) is not made, and create() asks it.
#include "check.h"
#include "source_text.h"
enum VkImageType { VK_IMAGE_TYPE_1D, VK_IMAGE_TYPE_2D, VK_IMAGE_TYPE_3D };
struct VkPhysicalDeviceLimits { uint32_t maxImageDimension1D, maxImageDimension2D, maxImageDimension3D, maxImageArrayLayers; };
struct { struct { VkPhysicalDeviceLimits limits; } props; } dev = {{{32768, 32768, 16384, 2048}}};
#include "cut/tex_size_ok.inc"

TEST_CASE("a texture past the GPU's image limits is not made") {
  CHECK(texture_size_ok(VK_IMAGE_TYPE_2D, 32768, 32768, 1, 2048, 1));
  CHECK_FALSE(texture_size_ok(VK_IMAGE_TYPE_2D, 0x40000001u, 1, 1, 1, 1));
  CHECK_FALSE(texture_size_ok(VK_IMAGE_TYPE_2D, 16, 16, 1, 2049, 1));
  CHECK_FALSE(texture_size_ok(VK_IMAGE_TYPE_3D, 16384, 16385, 4, 1, 1));
  CHECK(texture_size_ok(VK_IMAGE_TYPE_2D, 1920, 1080, 1, 1, 8));
  CHECK_FALSE(texture_size_ok(VK_IMAGE_TYPE_2D, 1920, 1080, 1, 1, 3));
  CHECK_FALSE(texture_size_ok(VK_IMAGE_TYPE_2D, 64, 64, 1, 1, 64));
  CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_texture.cpp"), "Texture* create("),
                "if (!texture_size_ok(x.type, x.width, x.height, x.depth, x.layers, d.samples))"));
}
