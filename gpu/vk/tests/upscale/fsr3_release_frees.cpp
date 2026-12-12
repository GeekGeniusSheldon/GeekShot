// FSR 3.1's images are freed after the chain lets the engine go (vk_fsr3.cpp release), without FSR 3.1 drawing again, and
// none before the GPU is past it: a player who tries FSR 3.1 and goes back would otherwise keep them for the session.
#include "check.h"
#include "std_all.h"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

typedef struct VmaAllocation_T* VmaAllocation;
static uint64_t gpu_done = 20, signaled = 20;
struct Bundle { uint64_t required = 0; int views = 0, images = 0; };
static std::map<uintptr_t, Bundle> bundles;   // by image handle; a view is image * 16 + 1 + level
static struct { VkDevice device = VK_NULL_HANDLE; } dev;
static void vkDestroyImageView(VkDevice, VkImageView v, const VkAllocationCallbacks*) {
    Bundle& b = bundles[reinterpret_cast<uintptr_t>(v) / 16];
    CHECK(gpu_done >= b.required);
    CHECK(!b.images);
    b.views++;
}
namespace mkwvk {
static std::vector<std::function<void()>> laters;
static void temporal_later(std::function<void()> f) { laters.push_back(std::move(f)); }
static uint64_t vk_retirement_value() { return signaled + 1; }
static uint64_t vk_timeline_completed() { return gpu_done; }
static void destroy_image(VkImage image, VmaAllocation) {
    Bundle& b = bundles[reinterpret_cast<uintptr_t>(image)];
    CHECK(gpu_done >= b.required);
    CHECK(!b.images);
    b.images++;
}
namespace fsr3 {
constexpr size_t kPassCount = 9;
namespace {
#include "cut/fsr3_drs_pipeline.inc"
;
#include "cut/fsr3_drs_image.inc"
;
#include "cut/fsr3_drs_state.inc"
;
State g;
#include "cut/fsr3_release_helpers.inc"
}  // namespace
#include "cut/fsr3_release_fn.inc"
}  // namespace fsr3
}  // namespace mkwvk

using namespace mkwvk::fsr3;
TEST_CASE("release while the GPU is behind: every image and view freed once, later") {
    uintptr_t next = 1, mipped = 0;
    size_t made = 0;
    for (Image* t : all_images()) {
        const uintptr_t id = next++;
        t->image = reinterpret_cast<VkImage>(id);
        t->memory = reinterpret_cast<VmaAllocation>(id);
        t->view = reinterpret_cast<VkImageView>(id * 16);
        if (t == &g.spd_mips)
            mipped = id, t->levels = {reinterpret_cast<VkImageView>(id * 16 + 1), reinterpret_cast<VkImageView>(id * 16 + 2)};
        bundles[id].required = signaled + 1;
        made++;
    }
    REQUIRE(made >= 20);
    REQUIRE(mipped);
    release();
    for (const auto& [id, b] : bundles) CHECK((!b.images && !b.views));
    for (int frame = 0; frame < 8; frame++) {
        signaled++, gpu_done = signaled;
        if (frame == 4) {
            std::vector<std::function<void()>> due;
            due.swap(mkwvk::laters);
            for (auto& f : due) f();
        }
    }
    for (const auto& [id, b] : bundles) {
        CAPTURE(id);
        CHECK(b.images == 1);
        CHECK(b.views == (id == mipped ? 3 : 1));
    }
}
