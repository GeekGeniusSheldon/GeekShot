// A GPU that stops finishing work ends the game with a report (vk_replay.cpp gpu_hang_watch_start): NVIDIA's Xid 109 never
// returned VK_ERROR_DEVICE_LOST and the game froze. A timeline stuck behind what was sent ends the process after
// RX_VK_GPU_HANG_SEC, a lost device at once; a moving timeline and =0 never. Each case its own process; the cut's tick is 100 ms, not 1 s.
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include <regex>
typedef int VkResult;
typedef void* VkDevice;
typedef void* VkSemaphore;
const VkResult VK_SUCCESS = 0, VK_ERROR_DEVICE_LOST = -4;
static struct { VkDevice device; } dev;
static VkSemaphore timeline = (VkSemaphore)1;
static std::atomic<uint64_t> timeline_sent{10}, now_done{5};
static std::string mode;
static VkResult vkGetSemaphoreCounterValue(VkDevice, VkSemaphore, uint64_t* v) {
    if (mode == "lost") return VK_ERROR_DEVICE_LOST;
    if (mode == "moving") now_done++, timeline_sent = now_done + 5;
    *v = now_done;
    return VK_SUCCESS;
}
static void logf(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::vprintf(fmt, a);
    va_end(a);
    std::printf("\n");
    std::fflush(stdout);
}
typedef int HANDLE;
[[maybe_unused]] static HANDLE GetCurrentThread() { return 0; }
[[maybe_unused]] static void SetThreadDescription(HANDLE, const wchar_t*) {}
static std::chrono::steady_clock::time_point started;
[[noreturn]] static void device_lost(const char* why = nullptr) {
    std::printf("device_lost: %s\nended %lld ms after main\n", why ? why : "(VK_ERROR_DEVICE_LOST)",
                (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
    std::fflush(stdout);
    std::_Exit(3);
}
static struct { int gpu_hang_seconds = 0; } fixture_settings;   // (RX_VK_GPU_HANG_SEC plus one; unset: Auto)
static const auto& settings_start() {
    const char* e = std::getenv("RX_VK_GPU_HANG_SEC");
    fixture_settings.gpu_hang_seconds = e ? std::atoi(e) + 1 : 0;
    return fixture_settings;
}
#include "cut/gpu_hang_watch.inc"

static int run_case(const char* c) {   // ("MODE SECONDS": the case and its RX_VK_GPU_HANG_SEC)
    started = std::chrono::steady_clock::now();
    const std::string name = c;
    mode = name.substr(0, name.find(' '));
    ScopedEnv e("RX_VK_GPU_HANG_SEC", name.substr(name.find(' ') + 1).c_str());
    gpu_hang_watch_start();
    gpu_hang_watch_start();   // (once only)
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    std::printf("still running\n");
    return 0;
}

static double took(const std::string& out) {
    std::smatch m;
    return std::regex_search(out, m, std::regex("ended (\\d+) ms after main")) ? std::stoi(m[1]) / 1000.0 : -1;
}

TEST_CASE("stuck, lost, moving, and only logged") {
    // (the four runs at once, each its own process: the time each takes is read inside it)
    const char* names[] = {"stuck 2", "moving 2", "lost 30", "stuck 0"};
    SelfRun runs[4];
    std::vector<std::thread> ts;
    for (int i = 0; i < 4; i++) ts.emplace_back([&, i] { runs[i] = run_self(names[i]); });
    for (auto& t : ts) t.join();
    {
        const SelfRun& r = runs[0];
        CHECK(r.status == 3);
        CHECK(src_has(r.out, "device_lost: the GPU hung"));
        CHECK(src_has(r.out, "ends the game (gpu_hang_seconds)"));
        CHECK(took(r.out) > 0.15);   // (2 ticks)
        CHECK(took(r.out) < 0.6);
        const SelfRun& moving = runs[1];
        CHECK(moving.status == 0);
        CHECK(!src_has(moving.out, "device_lost"));
    }
    {
        const SelfRun& r = runs[2];
        CHECK(r.status == 3);
        CHECK(src_has(r.out, "(VK_ERROR_DEVICE_LOST)"));
        CHECK(took(r.out) >= 0);
        CHECK(took(r.out) <= 0.45);
    }
    const SelfRun& r = runs[3];
    CHECK(r.status == 0);
    CHECK(!src_has(r.out, "device_lost"));
    CHECK(src_has(r.out, "only logged"));
}

LS_SELF_MAIN(run_case)
