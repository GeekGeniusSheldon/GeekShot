// ASTC upload chunk flushes submit asynchronously through the slot's upload_pool command buffers (vk_replay.cpp
// replay_flush_upload, cut, in a Vulkan spy), with no vkWaitForFences mid-frame: 14 chunks, slot reuse, the bounded-sync
// fallback at 64, and vkBeginCommandBuffer / vkResetCommandPool errors that abort (replay_fatal) or lose the device.
#include "check.h"
#include "std_all.h"

#include "part_adaptive_fast.h"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

namespace fps_stats { enum { kRtGpu = 1 }; }
struct FpsRtWait { explicit FpsRtWait(int) {} };
#define PROF(x) ((void)0)

namespace mkwvk {
struct {
    VkDevice device = reinterpret_cast<VkDevice>(0x1);
    VkQueue queue = reinterpret_cast<VkQueue>(0x2);
    std::mutex present_mu;
} dev;

struct Recording {
    int slot = 0;
    VkCommandPool upload_pool = reinterpret_cast<VkCommandPool>(0x10);
    VkCommandBuffer upload = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> upload_bufs;
    size_t upload_idx = 0;
    VkFence fence = reinterpret_cast<VkFence>(0x20);
    bool submitted = false;
    part_adaptive_fast::UploadSlotState upload_state{true, true};   // (begun: texels were recorded into it before it is flushed)
};

Recording recordings[1];
Recording* rec_cur = &recordings[0];

void ensure_upload_begun(Recording&);
static void texture_upload_chunk_ending() {}   // (the texel route's BC3 group: none here)
static int g_submits = 0;
static int g_async_submits = 0;
static int g_fence_submits = 0;
static int g_waits = 0;
static int g_queue_idles = 0;
static int g_resets = 0;
static int g_allocs = 0;
static int g_begins = 0;
static int g_event_seq = 0;
static int g_last_queue_idle_seq = 0;
static int g_last_reset_seq = 0;
static int g_gprof_rebinds = 0;
static VkCommandBuffer g_gprof_upload_cb = VK_NULL_HANDLE;
static VkResult g_next_end_res = VK_SUCCESS;
static VkResult g_next_submit_res = VK_SUCCESS;
static VkResult g_next_begin_res = VK_SUCCESS;
static VkResult g_next_reset_res = VK_SUCCESS;
static int g_device_lost_calls = 0;
static int g_replay_fatal_calls = 0;
static uintptr_t g_cb_seq = 0x1000;

struct DeviceLostTrap {};
struct ReplayFatalTrap { const char* why; };

void gprof_rebind_upload(int, VkCommandBuffer upload) {
    g_gprof_rebinds++;
    g_gprof_upload_cb = upload;
}
void full_barrier(VkCommandBuffer, const char* = nullptr) {}
void queue_flush_locked() {}
void* reflex_submit_id(void*) { return nullptr; }
bool memory_sparse_wait(VkSemaphoreSubmitInfo*) { return false; }
[[noreturn]] void device_lost() { g_device_lost_calls++; throw DeviceLostTrap{}; }
[[noreturn]] void replay_fatal(const char* why) { g_replay_fatal_calls++; throw ReplayFatalTrap{why}; }
template <typename... Args> void logf(const char*, Args...) {}

VkResult vkEndCommandBuffer(VkCommandBuffer) {
    VkResult r = g_next_end_res;
    g_next_end_res = VK_SUCCESS;
    return r;
}
VkResult vkBeginCommandBuffer(VkCommandBuffer, const VkCommandBufferBeginInfo*) {
    g_begins++;
    VkResult r = g_next_begin_res;
    g_next_begin_res = VK_SUCCESS;
    return r;
}
VkResult vkAllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo*, VkCommandBuffer* out) {
    g_allocs++;
    *out = reinterpret_cast<VkCommandBuffer>(g_cb_seq += 0x10);
    return VK_SUCCESS;
}
VkResult submit_or_retry(const VkSubmitInfo2&, VkFence fence) {
    g_submits++;
    if (fence == VK_NULL_HANDLE) g_async_submits++;
    else g_fence_submits++;
    VkResult r = g_next_submit_res;
    g_next_submit_res = VK_SUCCESS;
    return r;
}
VkResult vkWaitForFences(VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { g_waits++; return VK_SUCCESS; }
VkResult vkResetFences(VkDevice, uint32_t, const VkFence*) { return VK_SUCCESS; }
VkResult vkResetCommandPool(VkDevice, VkCommandPool, uint32_t) {
    g_resets++;
    g_last_reset_seq = ++g_event_seq;
    VkResult r = g_next_reset_res;
    g_next_reset_res = VK_SUCCESS;
    return r;
}
VkResult vkQueueWaitIdle(VkQueue) {
    g_queue_idles++;
    g_last_queue_idle_seq = ++g_event_seq;
    return VK_SUCCESS;
}

#include "cut/replay_flush_upload.inc"
} // namespace mkwvk


TEST_CASE("ASTC upload chunks are submitted without a fence wait, and errors abort or lose the device") {
    using namespace mkwvk;
    Recording& r = recordings[0];
    r.upload = reinterpret_cast<VkCommandBuffer>(0x1000);
    r.upload_bufs = {r.upload};
    r.upload_idx = 0;

    // 1. 14 chunk flushes (1365x1365x90 ASTC array): all async, 0 fence waits, 0 pool resets.
    VkCommandBuffer cmd = r.upload;
    for (int i = 0; i < 14; i++) {
        VkCommandBuffer prev = cmd;
        REQUIRE(replay_flush_upload(cmd));
        REQUIRE(cmd != prev);
        REQUIRE(cmd == r.upload);
        REQUIRE(g_gprof_upload_cb == cmd);
    }
    REQUIRE(g_gprof_rebinds == 14);
    REQUIRE(g_submits == 14);
    REQUIRE(g_async_submits == 14);
    REQUIRE(g_fence_submits == 0);
    REQUIRE(g_waits == 0);
    REQUIRE(g_resets == 0);
    REQUIRE(g_allocs == 14);
    REQUIRE(g_begins == 14);
    REQUIRE(r.upload_bufs.size() == 15);

    // 2. Slot reuse: reset index to 0 and flush 14 chunks again -> 0 new allocations, 0 waits.
    r.upload_idx = 0;
    r.upload = r.upload_bufs[0];
    cmd = r.upload;
    for (int i = 0; i < 14; i++) REQUIRE(replay_flush_upload(cmd));
    REQUIRE(g_allocs == 14);
    REQUIRE(g_waits == 0);
    REQUIRE(g_resets == 0);

    // 3. Exceeding kMaxAsyncUploadChunks (64) triggers bounded-sync fallback cleanly.
    r.upload_idx = 0;
    r.upload = r.upload_bufs[0];
    cmd = r.upload;
    for (int i = 0; i < 64; i++) REQUIRE(replay_flush_upload(cmd));
    REQUIRE(g_waits == 1);
    REQUIRE(g_resets == 1);
    REQUIRE(g_fence_submits == 1);
    REQUIRE(r.upload_idx == 0);
    REQUIRE(r.upload == r.upload_bufs[0]);
    REQUIRE(cmd == r.upload_bufs[0]);
    REQUIRE(g_gprof_upload_cb == r.upload_bufs[0]);

    // 4. Non-DEVICE_LOST submit error after prior async chunks (upload_idx > 0) must vkQueueWaitIdle BEFORE pool reset.
    REQUIRE(replay_flush_upload(cmd));
    REQUIRE(replay_flush_upload(cmd));
    REQUIRE(r.upload_idx == 2);
    int prev_idles = g_queue_idles;
    int prev_resets = g_resets;
    g_next_submit_res = VK_ERROR_OUT_OF_HOST_MEMORY;
    REQUIRE(replay_flush_upload(cmd));
    REQUIRE(g_queue_idles == prev_idles + 1);
    REQUIRE(g_resets == prev_resets + 1);
    REQUIRE(g_last_queue_idle_seq < g_last_reset_seq);
    REQUIRE(r.upload_idx == 0);

    // 5. Non-DEVICE_LOST vkEndCommandBuffer error after prior async chunks must also vkQueueWaitIdle BEFORE pool reset.
    REQUIRE(replay_flush_upload(cmd));
    REQUIRE(r.upload_idx == 1);
    prev_idles = g_queue_idles;
    prev_resets = g_resets;
    g_next_end_res = VK_ERROR_OUT_OF_HOST_MEMORY;
    REQUIRE(replay_flush_upload(cmd));
    REQUIRE(g_queue_idles == prev_idles + 1);
    REQUIRE(g_resets == prev_resets + 1);
    REQUIRE(g_last_queue_idle_seq < g_last_reset_seq);
    REQUIRE(r.upload_idx == 0);

    // 6. Async next CB path: non-DEVICE_LOST vkBeginCommandBuffer failure must abort via replay_fatal (never return true).
    {
        bool caught_fatal = false;
        const char* fatal_why = nullptr;
        int prev_lost = g_device_lost_calls;
        int prev_fatal = g_replay_fatal_calls;
        g_next_begin_res = VK_ERROR_OUT_OF_HOST_MEMORY;
        try {
            (void)replay_flush_upload(cmd);
            REQUIRE(false);
        } catch (const ReplayFatalTrap& t) {
            caught_fatal = true;
            fatal_why = t.why;
        }
        REQUIRE((caught_fatal && fatal_why && std::strstr(fatal_why, "vkBeginCommandBuffer") != nullptr));
        REQUIRE(g_replay_fatal_calls == prev_fatal + 1);
        REQUIRE(g_device_lost_calls == prev_lost);
    }

    // 7. Async next CB path: VK_ERROR_DEVICE_LOST on vkBeginCommandBuffer must invoke device_lost().
    {
        bool caught_lost = false;
        int prev_lost = g_device_lost_calls;
        int prev_fatal = g_replay_fatal_calls;
        g_next_begin_res = VK_ERROR_DEVICE_LOST;
        try {
            (void)replay_flush_upload(cmd);
            REQUIRE(false);
        } catch (const DeviceLostTrap&) {
            caught_lost = true;
        }
        REQUIRE(caught_lost);
        REQUIRE(g_device_lost_calls == prev_lost + 1);
        REQUIRE(g_replay_fatal_calls == prev_fatal);
    }

    // 8. Pool-reset fallback path: non-DEVICE_LOST vkBeginCommandBuffer failure must abort via replay_fatal.
    {
        bool caught_fatal = false;
        const char* fatal_why = nullptr;
        int prev_lost = g_device_lost_calls;
        int prev_fatal = g_replay_fatal_calls;
        g_next_submit_res = VK_ERROR_OUT_OF_HOST_MEMORY;
        g_next_begin_res = VK_ERROR_OUT_OF_HOST_MEMORY;
        try {
            (void)replay_flush_upload(cmd);
            REQUIRE(false);
        } catch (const ReplayFatalTrap& t) {
            caught_fatal = true;
            fatal_why = t.why;
        }
        REQUIRE((caught_fatal && fatal_why && std::strstr(fatal_why, "vkBeginCommandBuffer") != nullptr));
        REQUIRE(g_replay_fatal_calls == prev_fatal + 1);
        REQUIRE(g_device_lost_calls == prev_lost);
    }

    // 9. Pool-reset fallback path: VK_ERROR_DEVICE_LOST on vkBeginCommandBuffer must invoke device_lost().
    {
        bool caught_lost = false;
        int prev_lost = g_device_lost_calls;
        int prev_fatal = g_replay_fatal_calls;
        g_next_submit_res = VK_ERROR_OUT_OF_HOST_MEMORY;
        g_next_begin_res = VK_ERROR_DEVICE_LOST;
        try {
            (void)replay_flush_upload(cmd);
            REQUIRE(false);
        } catch (const DeviceLostTrap&) {
            caught_lost = true;
        }
        REQUIRE(caught_lost);
        REQUIRE(g_device_lost_calls == prev_lost + 1);
        REQUIRE(g_replay_fatal_calls == prev_fatal);
    }

    // 10. Pool-reset fallback path: non-DEVICE_LOST vkResetCommandPool failure must abort via replay_fatal.
    {
        bool caught_fatal = false;
        const char* fatal_why = nullptr;
        int prev_lost = g_device_lost_calls;
        int prev_fatal = g_replay_fatal_calls;
        g_next_submit_res = VK_ERROR_OUT_OF_HOST_MEMORY;
        g_next_reset_res = VK_ERROR_OUT_OF_HOST_MEMORY;
        try {
            (void)replay_flush_upload(cmd);
            REQUIRE(false);
        } catch (const ReplayFatalTrap& t) {
            caught_fatal = true;
            fatal_why = t.why;
        }
        REQUIRE((caught_fatal && fatal_why && std::strstr(fatal_why, "vkResetCommandPool") != nullptr));
        REQUIRE(g_replay_fatal_calls == prev_fatal + 1);
        REQUIRE(g_device_lost_calls == prev_lost);
    }

    // 11. Pool-reset fallback path: VK_ERROR_DEVICE_LOST on vkResetCommandPool must invoke device_lost().
    {
        bool caught_lost = false;
        int prev_lost = g_device_lost_calls;
        int prev_fatal = g_replay_fatal_calls;
        g_next_submit_res = VK_ERROR_OUT_OF_HOST_MEMORY;
        g_next_reset_res = VK_ERROR_DEVICE_LOST;
        try {
            (void)replay_flush_upload(cmd);
            REQUIRE(false);
        } catch (const DeviceLostTrap&) {
            caught_lost = true;
        }
        REQUIRE(caught_lost);
        REQUIRE(g_device_lost_calls == prev_lost + 1);
        REQUIRE(g_replay_fatal_calls == prev_fatal);
    }

}

#include "source_text.h"
