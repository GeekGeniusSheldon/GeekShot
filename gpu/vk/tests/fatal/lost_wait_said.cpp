// A timeline wait that comes back VK_ERROR_DEVICE_LOST is said as a lost device, not as a wait that timed out
// (vk_replay.cpp vk_timeline_wait, wait_rec_seq and what they keep; cut); timeouts said as before.
#include "self_run.h"
#include "std_all.h"
#include <vulkan/vulkan_core.h>
static std::vector<std::string> logs;
static void logf(const char* format, ...) {
    char line[1024];
    va_list a;
    va_start(a, format);
    std::vsnprintf(line, sizeof line, format, a);
    va_end(a);
    logs.emplace_back(line);
}
static int lost_calls = 0;
[[maybe_unused]] static void device_lost(const char* = nullptr) { lost_calls++; }
struct Dev { VkDevice device = VK_NULL_HANDLE; } dev;
static VkSemaphore timeline = (VkSemaphore)(uintptr_t)1, rec_timeline = (VkSemaphore)(uintptr_t)2;
// (RX_VK_ASYNC_DLSS off: no recording goes past a held tail)
static const VkSemaphore& rec_done_semaphore(uint64_t) { return rec_timeline; }
static VkResult wait_gives = VK_TIMEOUT;
static uint64_t counter = 0;
VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(VkDevice, const VkSemaphoreWaitInfo*, uint64_t) { return wait_gives; }
VKAPI_ATTR VkResult VKAPI_CALL vkGetSemaphoreCounterValue(VkDevice, VkSemaphore, uint64_t* v) {
    *v = counter;   // (a lost device: the value unwritten, 0 here, as completed() read in run 21)
    return wait_gives == VK_ERROR_DEVICE_LOST ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
}
static uint64_t completed() { uint64_t v = 0; vkGetSemaphoreCounterValue(dev.device, timeline, &v); return v; }
enum { FR_VALUE, FR_WAIT };
static uint64_t queue_flush_for(int, uint64_t = 0) { return 0; }   // (the parts' wait before it: none here)
static uint64_t time_left(uint64_t timeout_ns, uint64_t spent) { return timeout_ns == UINT64_MAX ? timeout_ns : spent < timeout_ns ? timeout_ns - spent : 0; }
namespace fps_stats { enum { kGpuWait }; }
static int fps_gpu_wait_kind() { return fps_stats::kGpuWait; }   // (main's #928: the kind of GPU wait, outside the game's fence wait)
struct FpsWait { explicit FpsWait(int) {} };
static bool by_recording = true;
// (vk_replay.cpp, RX_VK_RECORDER_PARTS: no recorder thread here, a recording's submit made before it can be waited for)
[[maybe_unused]] static bool wait_seq_submitted(uint64_t, uint64_t&) { return true; }
namespace rec { struct Settled { Settled() {} ~Settled() {} }; }
static void wait_rec_seq(uint64_t seq, uint64_t timeout_ns, int* ok);
namespace {
#include "cut/lost_wait_pieces.inc"
bool wait_recorded(uint64_t f, uint64_t timeout_ns, int* ok) {
    if (!by_recording) return false;
    wait_rec_seq(f, timeout_ns, ok);
    return true;
}
}
#include "cut/lost_wait_fns.inc"
static int fails = 0;
static bool said(const char* s) {
    for (const auto& l : logs) if (l.find(s) != std::string::npos) return true;
    return false;
}
static void show() { for (const auto& l : logs) std::printf("  %s\n", l.c_str()); }
static void run(bool recording, VkResult gives, uint64_t v) {
    logs.clear(), lost_calls = 0, by_recording = recording, wait_gives = gives, counter = 0;
    vk_timeline_wait(v);
}
static int fixture_main([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    for (bool recording : {true, false}) {
        run(recording, VK_ERROR_DEVICE_LOST, 9646);
        const char* where = recording ? "a wait for recording 9646" : "a capture's wait for write-back 9646";
        const std::string line = std::string(where) + " came back VK_ERROR_DEVICE_LOST: the GPU device is lost";
        if (!said(line.c_str())) std::printf("FAIL: %s: not said as a lost device\n", where), fails++;
        if (said("timed out")) std::printf("FAIL: %s: a lost device said as a wait that timed out (done 0)\n", where), fails++;
        if (lost_calls) std::printf("FAIL: %s: the wait ended the process (device_lost)\n", where), fails++;
        show();
        run(recording, VK_TIMEOUT, 9597);
        if (!said("vk: a capture's wait for write-back 9597 timed out (done 0)") || said("came back") || lost_calls)
            std::printf("FAIL: %s: a wait that timed out not said as before\n", recording ? "recording" : "capture"), fails++;
        show();
        run(recording, VK_SUCCESS, 9598);
        if (!logs.empty() || lost_calls) std::printf("FAIL: %s: a wait that is done says something\n", recording ? "recording" : "capture"), fails++;
    }
    // (a second loss on the same wait path: said at most 8 times in all)
    for (int i = 0; i < 12; i++) run(false, VK_ERROR_DEVICE_LOST, 9700 + i);
    if (!logs.empty()) std::printf("FAIL: the lost wait's line said more than 8 times\n"), fails++;
    std::printf(fails ? "%d failed\n" : "lost waits: every check passed\n", fails);
    return fails ? 1 : 0;
}
static int run_case(const char* name) {
    char exe[] = "x";
    std::string n = name;
    char* argv[] = {exe, n.data(), nullptr};
    return fixture_main(n == "-" ? 1 : 2, argv);
}

TEST_CASE("a lost wait said as a lost device") {
    struct Case { const char* name; std::vector<std::pair<const char*, const char*>> env; };
    const Case cases[] = {
        {"-", {}},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        std::vector<std::unique_ptr<ScopedEnv>> env;
        for (auto& [k, v] : c.env) {
            CAPTURE(k);
            env.push_back(std::make_unique<ScopedEnv>(k, v));
        }
        const SelfRun r = run_self(c.name);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}
LS_SELF_MAIN(run_case)
