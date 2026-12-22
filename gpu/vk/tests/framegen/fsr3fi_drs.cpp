// FSR 3.1 frame interpolation's images (vk_fsr3fi.cpp prepare) under Dynamic Resolution Scaling: a render-size change
// with the display's size and format the same makes only the 9 render-sized images again, keeps the display-sized ones
// and the history, transitions and clears only the new ones; a display change rebuilds all; a partial failure drops all.
#include "check.h"
#include "std_all.h"
#define VK_NO_PROTOTYPES
#define VK_USE_64_BIT_PTR_DEFINES 0
#include <vulkan/vulkan.h>
using VmaAllocation = void*;
constexpr uint32_t kFsr3fiMaxMade = 7;
constexpr uint32_t kMaxMade = kFsr3fiMaxMade;
constexpr uint32_t kOfLevels = 7;
constexpr uint32_t kOfBlockSize = 8;
constexpr uint32_t kPyramidMips = 13;
constexpr uint32_t kScdHistogramWidth = 256 * (3 * 3);
constexpr uint32_t kCountersBytes = 16;
constexpr VkImageSubresourceRange ALL_LEVELS{VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
enum PassId { P_COUNT = 1 };
static int PASSES[P_COUNT] = {};
struct Pipeline { VkPipeline pipeline = VK_NULL_HANDLE; };
struct {
    VkPhysicalDevice physical = (VkPhysicalDevice)(uintptr_t)1;
    VkPhysicalDeviceProperties props{};
} dev;
static int checks = 0, failures = 0;
#define EXPECT(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        std::fprintf(stderr, "FAIL fsr3fi line %d: %s\n", __LINE__, #cond); \
    } \
} while (0)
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
struct AllocEvent { Image* slot; uint32_t w, h, levels; VkFormat fmt; };
static std::vector<AllocEvent> allocs;
static std::vector<Image*> drops;
static std::vector<VkImage> barrier_images;
static std::vector<VkImage> cleared_images;
static int counter_fills = 0;
static int fail_alloc_at = -1;
static int alloc_counter = 0;
static void reset_spies() {
    allocs.clear();
    drops.clear();
    barrier_images.clear();
    cleared_images.clear();
    counter_fills = 0;
    fail_alloc_at = -1;
    alloc_counter = 0;
}
static void drop_image(Image& t) {
    if (t.image) drops.push_back(&t);
    t = {};
}
static bool make_image(Image& t, VkFormat fmt, uint32_t w, uint32_t h, uint32_t levels = 1) {
    drop_image(t);
    if (fail_alloc_at >= 0 && alloc_counter++ == fail_alloc_at) return false;
    t.image = (VkImage)(uintptr_t)(next_img_id += 0x10);
    t.view = (VkImageView)(uintptr_t)(next_img_id + 1);
    t.width = w, t.height = h, t.level_count = levels, t.format = fmt;
    allocs.push_back({&t, w, h, levels, fmt});
    return true;
}
static void vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* di) {
    for (uint32_t i = 0; i < di->imageMemoryBarrierCount; i++)
        barrier_images.push_back(di->pImageMemoryBarriers[i].image);
}
static void vkCmdClearColorImage(VkCommandBuffer, VkImage img, VkImageLayout, const VkClearColorValue*, uint32_t,
                                 const VkImageSubresourceRange*) {
    cleared_images.push_back(img);
}
static void vkCmdFillBuffer(VkCommandBuffer, VkBuffer, VkDeviceSize, VkDeviceSize, uint32_t) { counter_fills++; }
static void memory_barrier(VkCommandBuffer, VkPipelineStageFlags2, VkAccessFlags2, VkPipelineStageFlags2, VkAccessFlags2) {}
#include "cut/fsr3fi_drs_prepare.inc"
static void run_layout_transitions(VkCommandBuffer cmd) {
#include "cut/fsr3fi_drs_transitions.inc"
}
static bool is_render_slot(const Image* p) {
    return p == &g.fi_dilated_depth || p == &g.fi_dilated_motion_vectors ||
           p == &g.fi_reconstructed_depth_previous || p == &g.fi_reconstructed_depth_interpolated ||
           p == &g.fi_game_mv_x || p == &g.fi_game_mv_y || p == &g.fi_of_mv_x || p == &g.fi_of_mv_y ||
           p == &g.fi_disocclusion_mask;
}

TEST_CASE("FSR 3.1 FI: a render-size change makes only the 9 render-sized images again") {
    const VkCommandBuffer cmd = (VkCommandBuffer)(uintptr_t)1;
    // Initial prepare at 1920x1080 display, 1280x720 (67%) render, 1 made frame
    EXPECT(prepare(1920, 1080, 1280, 720, VK_FORMAT_R8G8B8A8_UNORM, 1));
    run_layout_transitions(cmd);
    EXPECT(g.in_general && g.general == 1 && counter_fills == 1);
    // Simulate active state from steady play (vk_fsr3_inputs.cpp still signals a 1-frame reset on render-size
    // change; prepare() itself must keep display/OF/made[] allocated and not force g.first_frame/g.in_general resets)
    g.first_frame = false;
    g.parity = 1;
    g.of_frame_index = 42;
    const VkImage keep_luma0 = g.of_luma[0].image;
    const VkImage keep_luma1 = g.of_luma[1].image;
    const VkImage keep_prev = g.fi_previous_source.image;
    const VkImage keep_pyr = g.fi_inpainting_pyramid.image;
    const VkImage keep_made0 = g.made[0].image;
    // DRS steps render resolution 67% (1280x720) -> 58% (1114x626) with identical display size & format
    reset_spies();
    EXPECT(prepare(1920, 1080, 1114, 626, VK_FORMAT_R8G8B8A8_UNORM, 1));
    int display_allocs = 0, render_allocs = 0, display_drops = 0, render_drops = 0;
    for (const auto& a : allocs) (is_render_slot(a.slot) ? render_allocs : display_allocs)++;
    for (const Image* d : drops) (is_render_slot(d) ? render_drops : display_drops)++;
    EXPECT(display_allocs == 0);
    EXPECT(display_drops == 0);
    EXPECT(render_allocs == 9);
    EXPECT(render_drops == 9);
    EXPECT(g.of_luma[0].image == keep_luma0 && g.of_luma[1].image == keep_luma1);
    EXPECT(g.fi_previous_source.image == keep_prev && g.fi_inpainting_pyramid.image == keep_pyr);
    EXPECT(g.made[0].image == keep_made0);
    EXPECT(!g.first_frame);
    EXPECT(g.in_general);
    EXPECT(g.parity == 1 && g.of_frame_index == 42);
    EXPECT(g.render_width == 1114 && g.render_height == 626);
    // Layout transitions after render-only resize must transition & clear ONLY the 9 new render images
    run_layout_transitions(cmd);
    EXPECT(barrier_images.size() == 9);
    EXPECT(cleared_images.size() == 9);
    EXPECT(counter_fills == 0);
    // Simultaneous render-resize + made_frames growth (1 -> 3): transitions & clears 9 render + 2 new made = 11
    reset_spies();
    EXPECT(prepare(1920, 1080, 960, 540, VK_FORMAT_R8G8B8A8_UNORM, 3));
    EXPECT(g.ready == 3 && g.general == 1 && g.made[0].image == keep_made0);
    run_layout_transitions(cmd);
    EXPECT(barrier_images.size() == 11);
    EXPECT(cleared_images.size() == 11);
    EXPECT(counter_fills == 0 && g.general == 3);
    // Display size change MUST still rebuild display + render + made images and reset temporal history
    reset_spies();
    EXPECT(prepare(2560, 1440, 1715, 965, VK_FORMAT_R8G8B8A8_UNORM, 1));
    EXPECT(g.of_luma[0].image != keep_luma0 && g.fi_previous_source.image != keep_prev);
    EXPECT(g.made[0].image != keep_made0);
    EXPECT(g.first_frame && !g.in_general && g.parity == 0 && g.of_frame_index == 0);
    run_layout_transitions(cmd);
    EXPECT(counter_fills == 1);
    // Partial make_render_set() OOM on render-only resize must drop EVERY image cleanly and wait, not end for good (g.failed)
    reset_spies();
    fail_alloc_at = 4;
    EXPECT(!prepare(2560, 1440, 1280, 720, VK_FORMAT_R8G8B8A8_UNORM, 1));
    EXPECT(!g.failed && g.retry_wait > 0 && g.retry_in == g.retry_wait);
    EXPECT(!g.sized && g.ready == 0 && g.general == 0 && !g.in_general);
    EXPECT(g.width == 0 && g.height == 0 && g.render_width == 0 && g.render_height == 0);
    for (const Image* t : all_images()) EXPECT(t->image == VK_NULL_HANDLE);
    for (const Image& m : g.made) EXPECT(m.image == VK_NULL_HANDLE);
    // The next present of the same sizes waits: it allocates nothing, though memory is back
    reset_spies();
    EXPECT(!prepare(2560, 1440, 1280, 720, VK_FORMAT_R8G8B8A8_UNORM, 1));
    EXPECT(allocs.empty());
    EXPECT(g.retry_in == g.retry_wait - 1);
    CAPTURE(checks);
    CHECK(failures == 0);
}
