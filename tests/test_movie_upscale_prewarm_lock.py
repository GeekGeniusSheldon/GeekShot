"""The movie upscale's start-up dispatch (vk_draw.cpp movie_upscale_prewarm_dispatch, since #2913) sends its work to the
replay's queue under the queue's lock, dev.present_mu.

pcache_init runs it on the start-up worker while the start-up screen's thread presents on that same queue (present_image,
under dev.present_mu). Vulkan requires a queue's submits, waits and presents to be externally synchronized; on main the
dispatch's vkQueueSubmit2 and vkQueueWaitIdle took no lock, so they could run on dev.queue at the same time as a present.

movie_upscale_prewarm_dispatch is cut out of gpu/vk/vk_draw.cpp, with the queue's lock type (QueueMutex, vk_internal.h),
and compiled against a stand-in driver that notes which thread holds dev.present_mu (QueueMutex's queue_lock_hook).
Checked: every call on dev.queue (vkQueueSubmit2, vkQueueWaitIdle, queue_flush_locked) is made with dev.present_mu held
by the calling thread; the dispatch is waited for before its images are destroyed; the lock is let go on return, after a
submit the driver refuses too.

No GPU.

python -I -B tests/test_movie_upscale_prewarm_lock.py --headers <Vulkan-Headers/include> [--cxx clang++]
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

inline void (*queue_lock_hook)(int phase, bool settles) = nullptr;
/* QUEUE_MUTEX */;

static std::thread::id holder;   // (the thread holding dev.present_mu, as its hook says)
static int problems, submits, waits;
static bool fail_submit, waited;
static void problem(const char* what) { fprintf(stderr, "FAIL: %s\n", what); problems++; }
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

/* ACTUAL */

int main(int argc, char** argv) {
    const std::string test = argc > 1 ? argv[1] : "";
    dev.memory.memoryTypeCount = 1;
    dev.memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    queue_lock_hook = [](int phase, bool) {
        if (phase == 1) holder = std::this_thread::get_id();
        else if (phase == 2) holder = std::thread::id();
    };
    if (test == "healthy") {
        movie_upscale_prewarm_dispatch();
        if (submits != 1) problem("the dispatch was not submitted once");
    } else if (test == "submit-fails") {
        fail_submit = true;
        movie_upscale_prewarm_dispatch();
        if (submits != 1) problem("the dispatch was not tried once");
        if (waits) problem("a wait for a submit the driver refused");
    } else {
        return 2;
    }
    // (let go on return: the start-up screen's next present takes it)
    if (holder != std::thread::id() || !dev.present_mu.try_lock()) problem("dev.present_mu still held after the dispatch");
    else dev.present_mu.unlock();
    return problems ? 1 : 0;
}
"""


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source", type=Path, default=ROOT)
    p.add_argument("--headers", type=Path, required=True)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    draw = (a.source / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    internal = (a.source / "gpu/vk/vk_internal.h").read_text(encoding="utf-8")
    fixture = FIXTURE.replace("/* QUEUE_MUTEX */", block(internal, "struct QueueMutex {")).replace(
        "/* ACTUAL */", block(draw, "static void movie_upscale_prewarm_dispatch() {"))
    cases = ["healthy", "submit-fails"]
    failed = []
    with tempfile.TemporaryDirectory(prefix="movie-prewarm-lock-") as temp:
        cpp, exe = Path(temp) / "fixture.cpp", Path(temp) / "fixture.exe"
        cpp.write_text(fixture, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
                        "-Wno-unused-parameter", "-I" + str(a.headers), str(cpp), "-o", str(exe)], check=True)
        for case in cases:
            if subprocess.run([str(exe), case], timeout=20).returncode:
                failed.append(case)
    if failed:
        sys.exit("FAIL: movie_upscale_prewarm_dispatch: %s" % ", ".join(failed))
    print("PASS: the movie upscale's start-up dispatch uses dev.queue under dev.present_mu (%d cases)" % len(cases))


if __name__ == "__main__":
    main()
