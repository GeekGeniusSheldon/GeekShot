// The sparse texture binds (vk_texture.cpp sparse_take/sparse_flush/sparse_queue, cut) on a timeline whose bind fails or
// cannot be made: the blocks are unbound again, the retry reuses their memory, and a bind made is never waited for on the CPU.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "std_all.h"
#include "check.h"
#include <cstddef>

template <class T> T handle(uintptr_t v) { return reinterpret_cast<T>(v); }
struct { VkDevice device = handle<VkDevice>(1); VkQueue queue = handle<VkQueue>(2); std::mutex present_mu; VkPhysicalDeviceProperties props{}; } dev;
struct Texture {
    uint64_t gpu = 0x1000;
    VkImage image = handle<VkImage>(3);
    uint32_t width = 64, height = 64, levels = 1, layers = 1;
    std::vector<std::vector<uint8_t>> tiles = std::vector<std::vector<uint8_t>>(1);
    std::vector<uint8_t> tail_bound = std::vector<uint8_t>(1);
    std::vector<VkDeviceMemory> sparse_chunks;
    VkDeviceSize chunk_used = 0;
#include "cut/sparse_free_decl.inc"
    VkSparseImageMemoryRequirements sparse_req{};
    uint32_t sparse_type = 0;
    VkDeviceSize sparse_align = 65536;
    uint64_t sparse_tl = 0;
    uint64_t bytes = 0;
};
uint64_t total_bytes = 0;
void logf(const char*, ...) {}
bool env_on(const char*) { return false; }
void queue_flush_locked() {}

static bool fail_bind, fail_timeline;
static int allocations, bind_calls;
static uint64_t timeline;
VkResult vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo*, const VkAllocationCallbacks*, VkDeviceMemory* m) {
    *m = handle<VkDeviceMemory>(100 + ++allocations); return VK_SUCCESS;
}
VkResult memory_sparse_bind(const VkBindSparseInfo&, bool, uint64_t* signaled) {
    *signaled = 0;
    if (fail_timeline) return VK_ERROR_OUT_OF_HOST_MEMORY;   // (the binds' semaphore not made: nothing bound)
    bind_calls++;
    if (fail_bind) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    *signaled = ++timeline;
    return VK_SUCCESS;
}

#include "cut/sparse_tex_binds.inc"

static void run(const char* test) {
    fail_bind = fail_timeline = false, allocations = bind_calls = 0, timeline = 0;
    Texture tex;
    tex.sparse_req.formatProperties.imageGranularity = {16, 16, 1};
    tex.sparse_req.imageMipTailFirstLod = 1;
    std::lock_guard lk(sparse_mu);
    if (!strcmp(test, "healthy")) {
        CHECK(sparse_queue(&tex, 0, 0, 0, 0, 16, 16));
        CHECK(sparse_flush(&tex));
        CHECK((bind_calls == 1 && tex.tiles[0][0] == 1 && allocations == 1));
        CHECK(tex.sparse_tl == 1);   // (its memory freed after the bind's value, not waited for here)
    }
    if (!strcmp(test, "bind-fail")) {
        fail_bind = true;
        CHECK(sparse_queue(&tex, 0, 0, 0, 0, 32, 16));
        CHECK(!sparse_flush(&tex));
        CHECK((tex.tiles[0][0] == 0 && tex.tiles[0][1] == 0));   // (not bound: the next write queues them again)
        const VkDeviceSize used = tex.chunk_used;
        fail_bind = false;
        CHECK(sparse_queue(&tex, 0, 0, 0, 0, 32, 16));
        CHECK(sparse_flush(&tex));
        CHECK((tex.tiles[0][0] == 1 && tex.tiles[0][1] == 1));
        CHECK((tex.chunk_used == used && allocations == 1));   // (the retry reused the failed bind's memory)
    }
    if (!strcmp(test, "timeline-fail")) {
        fail_timeline = true;
        CHECK(sparse_queue(&tex, 0, 0, 0, 0, 16, 16));
        CHECK(!sparse_flush(&tex));
        CHECK((bind_calls == 0 && tex.tiles[0][0] == 0));
        fail_timeline = false;
        CHECK(sparse_queue(&tex, 0, 0, 0, 0, 16, 16));
        CHECK(sparse_flush(&tex));
        CHECK((bind_calls == 1 && tex.tiles[0][0] == 1 && allocations == 1));
    }
}

TEST_CASE("a failed sparse bind leaves its blocks unbound and reuses their memory; a bind made is not waited for") {
    for (const char* t : {"healthy", "bind-fail", "timeline-fail"}) {
        SUBCASE(t) { run(t); }
    }
}
