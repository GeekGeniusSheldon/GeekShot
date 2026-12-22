// create_image of vk_vma.cpp (cut), against a stand-in VMA that refuses the calls a case asks it to: an image the images' 8 MB
// blocks refuse is asked once more as a memory object of its own (only beside those blocks, and not when the caller asked for
// one already), and a refused retry goes on to VMA's own blocks; each such retry is told in the log, a pool's success is not.
#include "self_run.h"
#include "std_all.h"
#include "gpu/vk/memory_priority.h"
constexpr int VK_SUCCESS = 0, VK_ERROR_OUT_OF_DEVICE_MEMORY = -2;
constexpr uint32_t VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT = 1;
constexpr uint32_t VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT = 2, VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT = 4;
constexpr int VMA_MEMORY_USAGE_UNKNOWN = 0, VMA_MEMORY_USAGE_AUTO = 1, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE = 2;
#define VK_NULL_HANDLE nullptr
using VkResult = int;
using VkDeviceSize = uint64_t;
using VkImage = void*;
struct Pool { int unused; };
using VmaPool = Pool*;
struct Allocation { int unused; };
using VmaAllocation = Allocation*;
struct VkMemoryRequirements { VkDeviceSize size, alignment; uint32_t memoryTypeBits; };
struct VkImageCreateInfo { struct { uint32_t width, height; } extent{}; int format{}; };
struct VmaAllocationCreateInfo {
    uint32_t flags{}, requiredFlags{};
    int usage{};
    float priority{};
    VmaPool pool{};
    void* pUserData{};
};
struct ImageNeed {
    const VkImageCreateInfo* ci;
    const VkMemoryRequirements* get() { static const VkMemoryRequirements mr{8ull << 20, 4096, 1}; return &mr; }
};
bool image_requirements(const VkImageCreateInfo&, VkMemoryRequirements* out) { *out = {8ull << 20, 4096, 1}; return true; }
struct { bool memory_budget = true; } dev;
int vma;
Pool the_pool;
Allocation the_allocation;
VmaPool target_image_pool{};
bool image_pool_small = true;
bool refuse_pool, refuse_own, refuse_default;
struct Call { VmaPool pool; uint32_t flags; };
Call calls[8];
int ncalls, told;
VmaPool images_pool() { return &the_pool; }
VmaPool image_pool_if_made() { return &the_pool; }
VmaPool textures_pool() { return nullptr; }
VmaPool target_images_pool() { return nullptr; }
VmaPool textures_pool_for(const VkImageCreateInfo&, ImageNeed*) { return nullptr; }
bool target_pool_takes(const VkImageCreateInfo&, ImageNeed*) { return true; }
uint64_t allocation_size(VmaAllocation) { return 8ull << 20; }
bool allocation_in_vram(VmaAllocation) { return true; }
char target_blocks_tag;
std::atomic<uint64_t> image_bytes[2]{};
const memory_priority::Tiers& memory_tiers() { static const memory_priority::Tiers t{}; return t; }
void logf(const char* f, ...) { told += std::strstr(f, "not taken by the images' pool") != nullptr; }
int vmaCreateImage(int, const VkImageCreateInfo*, const VmaAllocationCreateInfo* ai, VkImage* image, VmaAllocation* a, void*) {
    calls[ncalls++] = {ai->pool, ai->flags};
    const bool own = ai->flags & VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    if (ai->pool ? refuse_pool : own ? refuse_own : refuse_default) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *image = &the_allocation, *a = &the_allocation;
    return VK_SUCCESS;
}
#include "cut/image_create_retry.inc"
#define REQ(x) do { if (!(x)) { std::printf("FAIL %s: %s\n", c, #x); return 1; } } while (0)
static int run_case(const char* c) {
    refuse_pool = std::strcmp(c, "pool-ok") != 0;
    refuse_own = !std::strcmp(c, "both-refused") || !std::strcmp(c, "asked-own-refused");
    image_pool_small = std::strcmp(c, "override-blocks") != 0;
    const bool asked_own = !std::strncmp(c, "asked-own", 9);
    VkImageCreateInfo ci;
    ci.extent = {1024, 1024};
    VkImage image{};
    VmaAllocation a{};
    const bool ok = create_image(ci, image, a, asked_own, false, false, nullptr);
    REQ(ok);
    const uint32_t own = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    if (!std::strcmp(c, "pool-ok")) {
        REQ(ncalls == 1 && calls[0].pool == &the_pool && !(calls[0].flags & own) && told == 0);
    } else if (!std::strcmp(c, "own-memory")) {   // (the 8 MB blocks refuse it: one of its own, no pool, and told)
        REQ(ncalls == 2 && calls[0].pool == &the_pool && !(calls[0].flags & own));
        REQ(calls[1].pool == nullptr && (calls[1].flags & own) && told == 1);
    } else if (!std::strcmp(c, "both-refused")) {   // (and then VMA's own blocks: no pool, not dedicated)
        REQ(ncalls == 3 && calls[1].pool == nullptr && (calls[1].flags & own));
        REQ(calls[2].pool == nullptr && !(calls[2].flags & own) && told == 1);
    } else if (!std::strcmp(c, "override-blocks")) {   // (an override pool's refusal goes straight on to VMA's blocks)
        REQ(ncalls == 2 && calls[0].pool == &the_pool && calls[1].pool == nullptr && !(calls[1].flags & own) && told == 0);
    } else if (!std::strcmp(c, "asked-own")) {   // (the caller's own memory object first, made: nothing more)
        REQ(ncalls == 1 && calls[0].pool == nullptr && (calls[0].flags & own) && told == 0);
    } else if (!std::strcmp(c, "asked-own-refused")) {   // (refused: the pool, with no retry of its own, then VMA's blocks)
        REQ(ncalls == 3 && calls[1].pool == &the_pool && calls[2].pool == nullptr && !(calls[2].flags & own) && told == 0);
    }
    return 0;
}

TEST_CASE("create_image: the pool, the memory object of its own beside the 8 MB blocks, VMA's blocks last") {
    for (const char* c : {"pool-ok", "own-memory", "both-refused", "override-blocks", "asked-own", "asked-own-refused"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

LS_SELF_MAIN(run_case)
