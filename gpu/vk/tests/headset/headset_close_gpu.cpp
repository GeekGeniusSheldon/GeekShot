// The headset thread's close (vk_headset.cpp let_go, submit_and_wait, run): its last copy may still be on the GPU when the
// close ends its fence wait; the session and the copy's pool are then left for the process's exit, never destroyed under it.
// Each copy goes to the session's queue and waits on the replay's timeline for the picture it reads.
#include "std_all.h"
#include <future>
#include "check.h"
#define NEED(...) CHECK((__VA_ARGS__))
const char* scenario = "";

// (Vulkan and OpenXR as the cut code uses them)
using VkResult = int;
constexpr VkResult VK_SUCCESS = 0, VK_TIMEOUT = 2;
constexpr unsigned VK_TRUE = 1;
enum VkStructureType { VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO = 1, VK_STRUCTURE_TYPE_SUBMIT_INFO_2 = 2, VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO = 3 };
constexpr unsigned long long VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT = 0x1000;
using VkDevice = int*;
using VkQueue = int*;
using VkCommandPool = int*;
using VkCommandBuffer = int*;
using VkFence = int*;
using VkSemaphore = int*;
#define VK_NULL_HANDLE nullptr
struct VkCommandBufferSubmitInfo { VkStructureType sType; const void* pNext; VkCommandBuffer commandBuffer; };
struct VkSemaphoreSubmitInfo { VkStructureType sType; const void* pNext; VkSemaphore semaphore; unsigned long long value; unsigned long long stageMask; unsigned deviceIndex; };
struct VkSubmitInfo2 { VkStructureType sType; const void* pNext; unsigned flags; unsigned waitSemaphoreInfoCount; const VkSemaphoreSubmitInfo* pWaitSemaphoreInfos;
                       unsigned commandBufferInfoCount; const VkCommandBufferSubmitInfo* pCommandBufferInfos; };
using XrInstance = int*;
using XrSession = int*;
#define XR_NULL_HANDLE nullptr
struct { VkDevice device; VkQueue queue, headset_queue; } dev;
int objects[12];
struct Picture { int* image; unsigned w, h; unsigned long long value; VkSemaphore done; };
VkQueue session_queue() { return dev.headset_queue ? dev.headset_queue : dev.queue; }
struct State {
    XrInstance instance = XR_NULL_HANDLE;
    XrSession session = XR_NULL_HANDLE;
    std::promise<void> ended;
    std::atomic<bool> closing{false};
    bool running = false, over = false, in_flight = false;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
};
State* now;
State& st() { return *now; }
std::atomic<bool> on_flag{false}, wanted{false};

// (the GPU: busy from a submit until done() says it finished; each destroy while it is busy is counted)
bool gpu_busy = false, close_in_wait = false, done_after_wait = false;
int frames_left = 0, destroyed_busy = 0, sessions = 0, instances = 0, pools = 0, fences = 0;
void destroyed(int& n) { ++n; if (gpu_busy) ++destroyed_busy; }
VkResult vkResetFences(VkDevice, unsigned, const VkFence*) { return VK_SUCCESS; }
VkQueue submitted_to = nullptr;
unsigned long long waited_value = 0;   // (the timeline value the last copy waited for, 0 none)
VkSemaphore waited_on = nullptr;
VkResult vkQueueSubmit2(VkQueue q, unsigned, const VkSubmitInfo2* si, VkFence) {
    submitted_to = q;
    waited_on = si->waitSemaphoreInfoCount ? si->pWaitSemaphoreInfos[0].semaphore : nullptr;
    waited_value = si->waitSemaphoreInfoCount ? si->pWaitSemaphoreInfos[0].value : 0;
    gpu_busy = true;
    return VK_SUCCESS;
}
VkResult vkWaitForFences(VkDevice, unsigned, const VkFence*, unsigned, unsigned long long timeout) {
    if (!timeout) return gpu_busy ? VK_TIMEOUT : VK_SUCCESS;   // (asked, not waited for)
    if (!close_in_wait) return gpu_busy = false, VK_SUCCESS;
    st().closing = true;   // (the game closes while the GPU makes the copy)
    if (done_after_wait) gpu_busy = false;
    return VK_TIMEOUT;
}
void vkDestroyFence(VkDevice, VkFence, const void*) { destroyed(fences); }
void vkDestroyCommandPool(VkDevice, VkCommandPool, const void*) { destroyed(pools); }
int xrDestroySession(XrSession) { destroyed(sessions); return 0; }
int xrDestroyInstance(XrInstance) { destroyed(instances); return 0; }
struct Hold { ~Hold() {} };   // (a lock, as queue_hold's)
Hold queue_hold() { return {}; }
template <class F, class... A> auto held(const char*, F call, A... args) { const Hold h = queue_hold(); (void)h; return call(args...); }
#define HELD(call, ...) held(#call, call, __VA_ARGS__)
bool ok(VkResult r, const char*) { return r == VK_SUCCESS || (st().over = true, false); }
void picture_wanted(bool) {}
using HANDLE = void*;
HANDLE GetCurrentThread() { return nullptr; }
void SetThreadDescription(HANDLE, const wchar_t*) {}

// (the rest of the thread: a session that runs, frames each of which makes a copy, and a close the thread sees between frames)
bool make_commands() { State& s = st(); s.pool = &objects[0], s.cmd = &objects[1], s.fence = &objects[2]; return true; }
void events() { State& s = st(); s.running = true; if (!frames_left) s.closing = true; }
bool close_wait_over() { return true; }
bool submit_and_wait(const Picture* p);
const Picture picture{&objects[8], 16, 9, 41, &objects[9]};
bool frame() { --frames_left; return submit_and_wait(&picture); }
#include "cut/headset_close_gpu.inc"
static void one(const char* name, bool in_wait, bool done_after, int frames) {
    scenario = name;
    now = new State;   // (each its own: the cut run() sets the promise once)
    State& s = st();
    s.instance = &objects[3], s.session = &objects[4];
    on_flag = wanted = true;
    gpu_busy = false, close_in_wait = in_wait, done_after_wait = done_after, frames_left = frames;
    destroyed_busy = sessions = instances = pools = fences = 0;
    run();
    CAPTURE(scenario);
    NEED(s.ended.get_future().wait_for(std::chrono::seconds(0)) == std::future_status::ready);
    NEED(!on_flag);
    NEED(destroyed_busy == 0);   // (nothing the copy may still use is destroyed under the GPU)
}

TEST_CASE("the headset's copy: on the session's queue, after its picture") {
    dev.queue = &objects[10], dev.headset_queue = &objects[11];
    one("a close between frames, on the session's own queue", false, false, 2);
    NEED(submitted_to == dev.headset_queue);   // (never the replay's queue, which the replay's work holds)
    NEED(waited_on == picture.done && waited_value == picture.value);
    dev.headset_queue = nullptr;
    one("a close between frames, on the replay's queue", false, false, 2);
    NEED(submitted_to == dev.queue);
    NEED(waited_on == picture.done && waited_value == picture.value);
}

TEST_CASE("the headset's close: nothing destroyed under the GPU") {
    one("closed during the copy, the GPU still at it", true, false, 3);
    one("closed during the copy, the GPU done by the end", true, true, 3);
    NEED(sessions == 1 && instances == 1);
    one("a close between frames", false, false, 3);
    NEED(sessions == 1 && instances == 1 && pools == 1 && fences == 1);
}
