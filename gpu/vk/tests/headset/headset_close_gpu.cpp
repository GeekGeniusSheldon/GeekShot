// The headset thread's close (vk_headset.cpp let_go, submit_and_wait, run): its last copy may still be on the GPU when the
// close ends its fence wait; the session and the copy's pool are then left for the process's exit, never destroyed under it.
#include "std_all.h"
#include <future>
#include "check.h"
#define NEED(...) CHECK((__VA_ARGS__))
const char* scenario = "";

// (Vulkan and OpenXR as the cut code uses them)
using VkResult = int;
constexpr VkResult VK_SUCCESS = 0, VK_TIMEOUT = 2;
constexpr unsigned VK_TRUE = 1;
enum VkStructureType { VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO = 1, VK_STRUCTURE_TYPE_SUBMIT_INFO_2 = 2 };
using VkDevice = int*;
using VkQueue = int*;
using VkCommandPool = int*;
using VkCommandBuffer = int*;
using VkFence = int*;
#define VK_NULL_HANDLE nullptr
struct VkCommandBufferSubmitInfo { VkStructureType sType; const void* pNext; VkCommandBuffer commandBuffer; };
struct VkSubmitInfo2 { VkStructureType sType; const void* pNext; unsigned commandBufferInfoCount; const VkCommandBufferSubmitInfo* pCommandBufferInfos; };
using XrInstance = int*;
using XrSession = int*;
#define XR_NULL_HANDLE nullptr
struct { VkDevice device; VkQueue queue; } dev;
int objects[8];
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
VkResult vkQueueSubmit2(VkQueue, unsigned, const VkSubmitInfo2*, VkFence) { gpu_busy = true; return VK_SUCCESS; }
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
template <class F, class... A> auto held(F call, A... args) { const Hold h = queue_hold(); (void)h; return call(args...); }
bool ok(VkResult r, const char*) { return r == VK_SUCCESS || (st().over = true, false); }
void picture_wanted(bool) {}

// (the rest of the thread: a session that runs, frames each of which makes a copy, and a close the thread sees between frames)
bool make_commands() { State& s = st(); s.pool = &objects[0], s.cmd = &objects[1], s.fence = &objects[2]; return true; }
void events() { State& s = st(); s.running = true; if (!frames_left) s.closing = true; }
bool close_wait_over() { return true; }
bool submit_and_wait();
bool frame() { --frames_left; return submit_and_wait(); }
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

TEST_CASE("the headset's close: nothing destroyed under the GPU") {
    one("closed during the copy, the GPU still at it", true, false, 3);
    one("closed during the copy, the GPU done by the end", true, true, 3);
    NEED(sessions == 1 && instances == 1);
    one("a close between frames", false, false, 3);
    NEED(sessions == 1 && instances == 1 && pools == 1 && fences == 1);
}
