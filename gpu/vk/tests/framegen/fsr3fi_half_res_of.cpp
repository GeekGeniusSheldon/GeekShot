// FSR 3.1 frame interpolation's half-resolution optical flow (vk_fsr3fi.cpp): when it is chosen, the images prepare makes
// for it, what a resize drops, and generate()'s constants for it; GetOpticalFlowSize's ceil counts partial blocks.
#include "check.h"
#include <cmath>
#define VK_NO_PROTOTYPES
#define VK_USE_64_BIT_PTR_DEFINES 0
#include <vulkan/vulkan.h>
using VmaAllocation = void*;
constexpr uint32_t kFsr3fiMaxMade = 7, kMaxMade = kFsr3fiMaxMade, kOfLevels = 7, kOfBlockSize = 8, kPyramidMips = 13;
constexpr uint32_t kScdHistogramWidth = 256 * (3 * 3), kCountersBytes = 16;
enum PassId { P_COUNT = 1 };
static int PASSES[P_COUNT] = {};
struct Pipeline { VkPipeline pipeline = VK_NULL_HANDLE; };
static struct {
    VkPhysicalDevice physical = (VkPhysicalDevice)(uintptr_t)1;
    VkPhysicalDeviceProperties props{};
} dev;
static void logf(const char*, ...) {}
static bool capable() { return true; }
static void make_uniform_layout() {}
static bool make_sampler() { return true; }
static bool create_buffer(VkDeviceSize, VkBufferUsageFlags, bool, VkBuffer& b, VmaAllocation&, void*) {
    b = (VkBuffer)(uintptr_t)0x5000;
    return true;
}
static bool make_pipeline(Pipeline& p, int) { p.pipeline = (VkPipeline)(uintptr_t)0x6000; return true; }
static void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat, VkFormatProperties* p) {
    p->optimalTilingFeatures = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
}
#include "cut/fsr3fi_drs_image.inc"
;
#include "cut/fsr3fi_drs_state.inc"
;
static State g;
static uint64_t next_img_id = 0x1000;
static int live_images = 0;
static void drop_image(Image& t) {
    if (t.image) live_images--;
    t = {};
}
static bool make_image(Image& t, VkFormat fmt, uint32_t w, uint32_t h, uint32_t levels = 1) {
    drop_image(t);
    t.image = (VkImage)(uintptr_t)(next_img_id++);
    t.view = (VkImageView)(uintptr_t)(next_img_id++);
    t.width = w, t.height = h, t.level_count = levels, t.format = fmt;
    t.levels.resize(levels, t.view);
    live_images++;
    return true;
}
#include "cut/fsr3fi_drs_prepare.inc"

TEST_CASE("half-resolution flow: from 1080p on an iGPU, 1440p on a dGPU, never under 16 px") {
    CHECK(!optical_flow_half_res(1280, 720, true));
    CHECK(!optical_flow_half_res(1280, 800, true));
    CHECK(optical_flow_half_res(1920, 1080, true));
    CHECK(optical_flow_half_res(2880, 1800, true));
    CHECK(!optical_flow_half_res(1920, 1080, false));
    CHECK(optical_flow_half_res(2560, 1440, false));
    CHECK(optical_flow_half_res(3840, 2160, false));
    CHECK(!optical_flow_half_res(15, 200000, true));
}

TEST_CASE("prepare's flow images at full and half resolution, and a resize drops the level it no longer needs") {
    const VkFormat f = VK_FORMAT_R8G8B8A8_UNORM;
    struct Step { uint32_t w, h, rw, rh; VkPhysicalDeviceType type; bool half; uint32_t of_w, of_h, levels, flow_w, flow_h; };
    const Step steps[] = {
        {1280, 720, 854, 480, VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, false, 1280, 720, 7, 160, 90},
        {1920, 1080, 1280, 720, VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, true, 960, 540, 6, 120, 68},
        {2880, 1800, 1920, 1200, VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, true, 1440, 900, 6, 180, 113},
        {1920, 1080, 1280, 720, VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, false, 1920, 1080, 7, 240, 135},
    };
    for (const Step& s : steps) {
        CAPTURE(s.w);
        CAPTURE(s.type);
        if (s.type == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) g.width = 0;   // (the display "changed")
        dev.props.deviceType = s.type;
        REQUIRE(prepare(s.w, s.h, s.rw, s.rh, f, 1));
        CHECK(g.of_half_res == s.half);
        CHECK(g.of_width == s.of_w);
        CHECK(g.of_height == s.of_h);
        CHECK(g.of_levels == s.levels);
        CHECK(g.flow_width[0] == s.flow_w);
        CHECK(g.flow_height[0] == s.flow_h);
        CHECK((g.of_flow[0][6].image != VK_NULL_HANDLE) == !s.half);
        CHECK((g.of_flow[1][6].image != VK_NULL_HANDLE) == !s.half);
        if (s.w == 1920 && s.half) {
            CHECK((g.of_vector.width == 120 && g.of_vector.height == 68));
            CHECK((g.of_confidence.width == 120 && g.of_confidence.height == 68));
            CHECK((g.of_luma[0].width == 1920 && g.of_luma[0].height == 1080 && g.of_luma[0].level_count == 7));
        }
    }
    for (Image* t : all_images()) drop_image(*t);
    CHECK(live_images == 0);
}

TEST_CASE("the patched GetOpticalFlowSize counts the partial blocks") {
    for (int of : {960, 540, 1920, 1080, 1440, 900, 1280, 720}) {
        const float scale = 1.0f / (float)of;
        CHECK((int)std::ceil((1.0f / scale) / 8.0f - 1e-4f) == (of + 7) / 8);
    }
}
