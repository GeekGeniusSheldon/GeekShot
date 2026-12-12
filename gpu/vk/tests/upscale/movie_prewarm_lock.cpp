// The movie upscale's start-up dispatch (vk_draw.cpp movie_upscale_prewarm_dispatch, #2913; cut) sends its work to the replay's
// queue under dev.present_mu, as the start-up screen's presents on that queue do: every submit, wait and flush with the lock
// held, its images destroyed only once it is done, the lock let go on return, after a refused submit too.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "std_all.h"
#include "check.h"

inline void (*queue_lock_hook)(int phase, bool settles) = nullptr;
#include "cut/movie_queue_mutex.inc"
;

static std::thread::id holder;   // (the thread holding dev.present_mu, as its hook says)
static int problems, submits, waits;
static bool fail_submit, waited;
static void problem(const char* what) { FAIL_CHECK(what); problems++; }
static bool held_here() { return holder == std::this_thread::get_id(); }
template <class T> T handle(uintptr_t v) { return reinterpret_cast<T>(v); }

struct { VkDevice device = handle<VkDevice>(1); VkQueue queue = handle<VkQueue>(2); uint32_t queue_family = 0;
         VkPhysicalDeviceMemoryProperties memory{}; QueueMutex present_mu; } dev;
static bool movie_upscale_made = true;
static VkSampler movie_upscale_linear = handle<VkSampler>(3);
static VkPipeline movie_upscale_pipe = handle<VkPipeline>(4);
static VkPipelineLayout movie_upscale_layout = handle<VkPipelineLayout>(5);
void logf(const char*, ...) {}
void queue_flush_locked() {   // (the held submits out first, in the queue's order: under the lock too)
    if (!held_here()) problem("queue_flush_locked without dev.present_mu");
}

VkResult vkCreateImage(VkDevice, const VkImageCreateInfo*, const VkAllocationCallbacks*, VkImage* o) { *o = handle<VkImage>(10); return VK_SUCCESS; }
void vkGetImageMemoryRequirements(VkDevice, VkImage, VkMemoryRequirements* r) { *r = {4096, 256, 1}; }
VkResult vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo*, const VkAllocationCallbacks*, VkDeviceMemory* m) { *m = handle<VkDeviceMemory>(11); return VK_SUCCESS; }
VkResult vkBindImageMemory(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; }
VkResult vkCreateImageView(VkDevice, const VkImageViewCreateInfo*, const VkAllocationCallbacks*, VkImageView* o) { *o = handle<VkImageView>(12); return VK_SUCCESS; }
VkResult vkCreateCommandPool(VkDevice, const VkCommandPoolCreateInfo*, const VkAllocationCallbacks*, VkCommandPool* o) { *o = handle<VkCommandPool>(13); return VK_SUCCESS; }
VkResult vkAllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo*, VkCommandBuffer* o) { *o = handle<VkCommandBuffer>(14); return VK_SUCCESS; }
VkResult vkBeginCommandBuffer(VkCommandBuffer, const VkCommandBufferBeginInfo*) { return VK_SUCCESS; }
void vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo*) {}
void vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline) {}
void vkCmdPushDescriptorSetKHR(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t, const VkWriteDescriptorSet*) {}
void vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, uint32_t, uint32_t, const void*) {}
void vkCmdDispatch(VkCommandBuffer, uint32_t, uint32_t, uint32_t) {}
VkResult vkEndCommandBuffer(VkCommandBuffer) { return VK_SUCCESS; }
VkResult vkQueueSubmit2(VkQueue q, uint32_t, const VkSubmitInfo2*, VkFence) {
    if (q != dev.queue) problem("a submit to another queue than dev.queue");
    if (!held_here()) problem("vkQueueSubmit2 on dev.queue without dev.present_mu: the start-up screen presents on it meanwhile");
    submits++;
    return fail_submit ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
}
VkResult vkQueueWaitIdle(VkQueue) {
    if (!held_here()) problem("vkQueueWaitIdle on dev.queue without dev.present_mu: the start-up screen presents on it meanwhile");
    waits++, waited = true;
    return VK_SUCCESS;
}
VkResult vkWaitForFences(VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { waited = true; return VK_SUCCESS; }
VkResult vkCreateFence(VkDevice, const VkFenceCreateInfo*, const VkAllocationCallbacks*, VkFence* o) { *o = handle<VkFence>(15); return VK_SUCCESS; }
void vkDestroyFence(VkDevice, VkFence, const VkAllocationCallbacks*) {}
void vkDestroyCommandPool(VkDevice, VkCommandPool, const VkAllocationCallbacks*) {}
void vkDestroyImageView(VkDevice, VkImageView, const VkAllocationCallbacks*) {}
void vkDestroyImage(VkDevice, VkImage, const VkAllocationCallbacks*) {
    if (submits && !fail_submit && !waited) problem("an image destroyed before the dispatch that uses it is known done");
}
void vkFreeMemory(VkDevice, VkDeviceMemory, const VkAllocationCallbacks*) {}

#include "cut/movie_prewarm_dispatch.inc"

TEST_CASE("the start-up dispatch uses dev.queue under dev.present_mu") {
    dev.memory.memoryTypeCount = 1;
    dev.memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    queue_lock_hook = [](int phase, bool) {
        if (phase == 1) holder = std::this_thread::get_id();
        else if (phase == 2) holder = std::thread::id();
    };
    SUBCASE("healthy") {
        movie_upscale_prewarm_dispatch();
        CHECK(submits == 1);
    }
    SUBCASE("the submit refused") {
        fail_submit = true;
        movie_upscale_prewarm_dispatch();
        CHECK(submits == 1);
        CHECK(waits == 0);   // (no wait for a submit the driver refused)
    }
    // (let go on return: the start-up screen's next present takes it)
    CHECK(holder == std::thread::id());
    CHECK(dev.present_mu.try_lock());
    dev.present_mu.unlock();
    CHECK(problems == 0);
    submits = waits = problems = 0, fail_submit = waited = false;
}
