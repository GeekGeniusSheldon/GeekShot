// Which build of a ray tracing pass takes a colour target as the scene's (gpu/vk/rt_scene_format.h): the game's B10G11R11 always,
// RGBA16F only while the scene buffer is one (Native HDR), nothing else. tests/test_rt_scene_format.py builds and runs this.
// No Vulkan, no game.
#include "../gpu/vk/rt_scene_format.h"

#include <cstdio>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

namespace rt = mkwvk::rt;

int main() {
    // (VkFormat's numbers, as vulkan_core.h has them: vk_rt.h checks the two the header names against Vulkan's own)
    constexpr uint32_t kRGBA8 = 37, kRGBA16F = 97, kB10G11R11 = 122, kRGBA32F = 109, kD32 = 126;
    CHECK("B10G11R11, SDR or Expanded", rt::scene_format_of(kB10G11R11, false) == rt::kSceneB10G11R11);
    CHECK("B10G11R11 while the flag already says RGBA16F (the game's targets not made again yet)",
          rt::scene_format_of(kB10G11R11, true) == rt::kSceneB10G11R11);
    CHECK("RGBA16F with Native HDR", rt::scene_format_of(kRGBA16F, true) == rt::kSceneRGBA16F);
    CHECK("RGBA16F without it: another target of the game's", rt::scene_format_of(kRGBA16F, false) == rt::kSceneNone);
    CHECK("RGBA8", rt::scene_format_of(kRGBA8, true) == rt::kSceneNone);
    CHECK("RGBA32F", rt::scene_format_of(kRGBA32F, true) == rt::kSceneNone);
    CHECK("a depth format", rt::scene_format_of(kD32, true) == rt::kSceneNone);
    CHECK("the header's numbers", rt::kFormatB10G11R11 == kB10G11R11 && rt::kFormatRGBA16F == kRGBA16F);
    CHECK("a build's index", rt::kSceneB10G11R11 == 0 && rt::kSceneRGBA16F == 1);
    std::puts("ok");
    return 0;
}
