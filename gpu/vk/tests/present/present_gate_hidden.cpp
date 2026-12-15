// A present that does not come back (NVIDIA's FIFO on Wayland with the window hidden) holds the next frame's work 100 ms at
// most: the present gate (#3298) and its watch, with presenter_loop (vk_replay.cpp), on a stand-in driver: shown, hidden 1.5 s
// (the gate let go within 500 ms, signalled once; the held call said with its stages' times once it is back), shown again;
// and a held call under immediate, as headset mode's window is, let go the same way.
// Its own main(): the presenter thread is detached.

#include <vulkan/vulkan.h>
#include "std_all.h"
#include <condition_variable>
#include "present_depth.h"
#include "present_pace.h"

// ---- the stand-in driver: one timeline semaphore (the gate), the presents' queue running its signals at once ----
static std::mutex drv_mu;
static std::condition_variable drv_cv;
static uint64_t gate_value_now = 0;   // (the gate's value on the "GPU")
static int queue_signals = 0, cpu_signals = 0, bad_signals = 0;
static bool window_hidden = false;
static std::atomic<bool> in_present{false};
static std::atomic<int> presents_back{0};

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue, uint32_t n, const VkSubmitInfo2* si, VkFence) {
  std::lock_guard g(drv_mu);
  for (uint32_t i = 0; i < n; i++)
    for (uint32_t k = 0; k < si[i].signalSemaphoreInfoCount; k++) {
      const uint64_t v = si[i].pSignalSemaphoreInfos[k].value;
      if (v <= gate_value_now) bad_signals++;
      gate_value_now = v, queue_signals++;
    }
  drv_cv.notify_all();
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkSignalSemaphore(VkDevice, const VkSemaphoreSignalInfo* ci) {
  std::lock_guard g(drv_mu);
  if (ci->value <= gate_value_now) bad_signals++;   // (a timeline signal must go up)
  gate_value_now = ci->value, cpu_signals++;
  drv_cv.notify_all();
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(VkDevice, const VkSemaphoreWaitInfo* wi, uint64_t timeout) {
  std::unique_lock lk(drv_mu);
  const bool ok = drv_cv.wait_for(lk, std::chrono::nanoseconds(timeout), [&] { return gate_value_now >= wi->pValues[0]; });
  return ok ? VK_SUCCESS : VK_TIMEOUT;
}
VKAPI_ATTR VkResult VKAPI_CALL vkQueuePresentKHR(VkQueue, const VkPresentInfoKHR*) {
  in_present = true;
  {
    std::unique_lock lk(drv_mu);
    drv_cv.wait(lk, [] { return !window_hidden; });   // (FIFO on Wayland: no return while the window is not shown)
  }
  in_present = false;
  presents_back++;
  return VK_SUCCESS;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char*) { return nullptr; }
namespace vkx { using ::vkWaitSemaphores; }   // (vk_work.h's raw dispatch: the watch waits on the driver's own call)

typedef void* HANDLE;
static HANDLE GetCurrentThread() { return nullptr; }
static void SetThreadDescription(HANDLE, const wchar_t*) {}

namespace mkwvk {
static std::mutex stage_mu;
static std::string stage_said;   // (the presenter's line for a slow stage, the last one)
static bool stage_said_locked = false;   // (and whether presenter.mu was held while it was written)
static std::condition_variable stage_cv;   // (told once a stage line is said: it comes after the presenter lets go)
static bool presenter_mu_free();
static void logf(const char* f, ...) {   // (the watch's thread and the presenter's: each its own buffer)
  char line[512];
  va_list a;
  va_start(a, f);
  std::vsnprintf(line, sizeof line, f, a);
  va_end(a);
  std::printf("log: %s\n", line);
  if (std::strstr(line, "presenter thread: a present's stage took")) {
    const bool locked = !presenter_mu_free();
    {
      std::lock_guard g(stage_mu);
      stage_said = line, stage_said_locked = locked;
    }
    stage_cv.notify_all();
  }
}
struct QueueCall { explicit QueueCall(const char*) {} };   // (vk_internal.h: names the call for a long hold's line)
[[noreturn]] void device_lost(const char* = nullptr) { std::puts("FAIL: device lost"); std::exit(1); }
namespace cxx_escape {
template <class F> void spawn_needed(const char*, F&& f) { std::thread(f).detach(); }
}
namespace rec { struct Settled {}; }
struct Dev {
  VkDevice device = (VkDevice)1;
  VkQueue queue = (VkQueue)2, present_queue = (VkQueue)3;
  bool present_wait = false, present_queue_supported = true;
  VkPresentModeKHR swap_mode = VK_PRESENT_MODE_FIFO_KHR;
  std::vector<VkSemaphore> swap_rendered = std::vector<VkSemaphore>(4, (VkSemaphore)4);
  std::mutex present_mu, present_queue_mu, presenter_queue_mu;
} dev;
enum class OutputPath { Unavailable };
struct OutputTrialFrame {
  uint64_t generation{};
  uint64_t swapchain_generation{};
  OutputPath path{};
  uint64_t serial{};
  bool matches_backing{};
};
static void acknowledge_output_trial_frame(const OutputTrialFrame&) {}
static bool fps_breakdown_on() { return false; }
static int64_t fps_clock() { return 0; }
static void pace_present(int64_t, int64_t, int64_t) {}
static VkResult exclusive_lost_as_out_of_date(VkResult r, const char*) { return r; }
static void reflex_present_end(uint64_t) {}
constexpr uint64_t kAntiLagThisFrame = ~0ull;   // (vk_antilag.h, which needs the whole renderer)
static thread_local uint64_t antilag_present_frame = kAntiLagThisFrame;
static void antilag_present() {}
static void present_finish(VkResult, bool) {}
static void acquire_ahead(VkSwapchainKHR, uint64_t) {}
static bool presenter_wait_copy(VkFence) { return true; }
constexpr double kShownBlockedMs = 0.2;
constexpr double kPresenterStageLongMs = 100;   // (vk_replay.cpp's, beside struct Presenter)
static std::atomic<bool> perf_measure{false};
static std::atomic<int64_t> shown_wait_us{0}, shown_at_ns{0}, shown_sum_us{0}, shown_count{0};
struct Host { int64_t (*now_ns)() = nullptr; } host_obj, *host = &host_obj;
struct Pace {
  present_pace::Line line;
  int gaps = 0, even = 0, lag_n = 0;
  int64_t lag_ns = 0;
} pace;
#include "cut/gate_hidden_gate.inc"
#include "cut/gate_hidden_presenter.inc"
;
Presenter presenter;
// (tried from another thread for 50 ms: the logging one may hold it, and main's takes it briefly)
static bool presenter_mu_free() {
  bool free = false;
  std::thread([&] {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
    while (!free && std::chrono::steady_clock::now() < until)
      if (presenter.mu.try_lock()) presenter.mu.unlock(), free = true;
  }).join();
  return free;
}
#include "cut/gate_hidden_loop.inc"

// ---- the presents ----
struct Snap { uint64_t gate; int queue, cpu, bad; };
static Snap snap() {   // (the "GPU"'s state, read whole under the driver's lock)
  std::lock_guard g(drv_mu);
  return {gate_value_now, queue_signals, cpu_signals, bad_signals};
}
static uint64_t gate_now() { return snap().gate; }
static void hand(uint64_t v) {   // (as present_hand_off: one present, its gate value armed)
  std::unique_lock lk(presenter.mu);
  presenter.cv.wait(lk, [] { return !presenter.busy; });
  present_gate_handed = v;
  presenter.index = 0, presenter.swapchain = (VkSwapchainKHR)5, presenter.done = VK_NULL_HANDLE, presenter.busy = true;
  presenter.gate_value = v;
  presenter.cv.notify_all();
}
static bool idle_within(int ms) {
  std::unique_lock lk(presenter.mu);
  return presenter.cv.wait_for(lk, std::chrono::milliseconds(ms), [] { return !presenter.busy; });
}
static int failures = 0;
static void finish() {
  std::printf("%s\n", failures ? "FAILED" : "all passed");
  std::fflush(stdout);
  std::_Exit(failures ? 1 : 0);
}
static void check(bool ok, const char* what, bool stop = false) {   // (stop: the scenario cannot go on after this failing)
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  failures += !ok;
  if (!ok && stop) finish();
}
}  // namespace mkwvk
using namespace mkwvk;
int main() {
  present_gate = (VkSemaphore)6;
  std::thread(presenter_loop).detach();

  hand(1);
  check(idle_within(1000), "shown: the present is made", true);
  const Snap a = snap();
  check(a.gate == 1 && a.queue == 1 && a.cpu == 0,
      "shown: its value is signalled on the presents' queue after the call, none from the CPU");

  {
    std::lock_guard g(drv_mu);
    window_hidden = true;
  }
  hand(2);
  const auto t0 = std::chrono::steady_clock::now();
  bool let_go = false;
  while (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(500)) {
    if (gate_now() >= 2) {
      let_go = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::printf("hidden: the gate at %llu after %.0f ms, the presenter %s its call\n", (unsigned long long)gate_now(), took,
        in_present ? "still in" : "out of");
  check(let_go, "hidden: the next frame's work is let go within 500 ms while the present has not come back (on main it "
          "waits for the call, and the GPU hang watch ends the game after 30 s)");
  check(in_present.load(), "hidden: the presenter is still in its present call meanwhile");
  std::this_thread::sleep_for(std::chrono::milliseconds(1000));
  {
    std::lock_guard g(drv_mu);
    window_hidden = false;
  }
  drv_cv.notify_all();
  check(idle_within(1000), "hidden: once the window shows, the present comes back and the presenter is idle", true);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));   // (the watch's next look: nothing more from it)
  {
    // (the line is written after presenter.mu is let go, so it may come after the presenter is idle: wait for it)
    std::unique_lock lk(stage_mu);
    stage_cv.wait_for(lk, std::chrono::milliseconds(2000),
                      [] { return std::strstr(stage_said.c_str(), "vkQueuePresentKHR ") != nullptr; });
    double call_ms = 0;
    const char* at = std::strstr(stage_said.c_str(), "vkQueuePresentKHR ");
    if (at) call_ms = std::atof(at + std::strlen("vkQueuePresentKHR "));
    check(call_ms >= 1000, "hidden: the held present call is said with its time once it is back (vkQueuePresentKHR, over 1 s)");
    check(!stage_said_locked, "hidden: the stage line is written with presenter.mu let go");
  }
  const Snap b = snap();
  check(b.gate == 2 && b.cpu == 1 && b.bad == 0, "hidden: the value is signalled once (from the CPU), never a value that does not go up");

  hand(3);
  check(idle_within(1000), "shown again: the present is made", true);
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  const Snap c = snap();
  check(c.gate == 3 && c.cpu == b.cpu && c.bad == 0, "shown again: its value on the presents' queue, none from the CPU");

  // (immediate, as in headset mode, where V-Sync Auto is Off: a present call that does not come back holds the next frame's
  // work no longer than under FIFO. PRF-39: the watch covered FIFO alone, and the game froze for 5 s at a time)
  dev.swap_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
  {
    std::lock_guard g(drv_mu);
    window_hidden = true;
  }
  hand(4);
  const auto t4 = std::chrono::steady_clock::now();
  bool let_go4 = false;
  while (std::chrono::steady_clock::now() - t4 < std::chrono::milliseconds(500)) {
    if (gate_now() >= 4) {
      let_go4 = true;
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  check(let_go4, "immediate, held: the next frame's work is let go within 500 ms while the present has not come back");
  {
    std::lock_guard g(drv_mu);
    window_hidden = false;
  }
  drv_cv.notify_all();
  check(idle_within(1000), "immediate, held: once the call comes back the presenter is idle", true);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  const Snap d = snap();
  check(d.gate == 4 && d.cpu == c.cpu + 1 && d.bad == 0, "immediate, held: the value signalled once, from the CPU");
  finish();
}
