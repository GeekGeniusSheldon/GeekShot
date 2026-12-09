"""A present that does not come back holds the next frame's work on the GPU 100 ms at most (gpu/vk/vk_replay.cpp, the present
gate and its watch).

Under FIFO NVIDIA's driver on Wayland does not come back from vkQueuePresentKHR while the game's window is not shown (another
sway workspace, a locked screen). The present gate (#3298) held the first replay submit after each hand-over on the GPU until
the presenter signalled the gate's value, which it did only once vkQueuePresentKHR came back: with the window hidden, every
later submit waited, the timeline stopped a few values short of what was sent, and 30 s later the GPU hang watch ended the game
("FATAL: the GPU hung ... RX_VK_PRESENT_GATE=0 turns it off"; RTX 3090, NVIDIA 620.70.06, sway, V-Sync Auto as FIFO).

The real presenter_loop, the Presenter it reads and the gate's code (its state, its signals and, with the fix, its watch) are
cut from vk_replay.cpp into a fixture with a stand-in driver: a timeline semaphore that queue signals and CPU signals move,
and a vkQueuePresentKHR that does not come back while the window is "hidden". Three presents are handed to the presenter:

- shown: the call comes back at once; its value is signalled on the presents' queue right after it, none from the CPU;
- hidden: the call does not come back for 1.5 s; the gate's value must be signalled within 500 ms all the same (the next
  frame's work let go), and the presenter is still in its call; once the window shows, the present comes back, nothing is
  signalled twice and the presenter is idle;
- shown again: back to the queue's signal, none from the CPU.

python -I -B tests/test_present_gate_hidden.py --headers <Vulkan-Headers include folder> [--cxx "<compiler command>"]
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import between, block  # noqa: E402
from compiler_command import compiler_command, parse_compiler  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx_command}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]

PRELUDE = r"""
#include <vulkan/vulkan.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>
#include "present_depth.h"
#include "present_pace.h"

// ---- the stand-in driver: one timeline semaphore (the gate), the presents' queue running its signals at once ----
static std::mutex drv_mu;
static std::condition_variable drv_cv;
static uint64_t gate_value_now = 0;     // (the gate's value on the "GPU")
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
static char last_log[512];
static void logf(const char* f, ...) {
    va_list a;
    va_start(a, f);
    std::vsnprintf(last_log, sizeof last_log, f, a);
    va_end(a);
    std::printf("log: %s\n", last_log);
}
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
static std::atomic<bool> perf_measure{false};
static std::atomic<int64_t> shown_wait_us{0}, shown_at_ns{0}, shown_sum_us{0}, shown_count{0};
struct Host { int64_t (*now_ns)() = nullptr; } host_obj, *host = &host_obj;
struct Pace {
    present_pace::Line line;
    int gaps = 0, even = 0, lag_n = 0;
    int64_t lag_ns = 0;
} pace;
"""

MAIN = r"""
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
    const Snap b = snap();
    check(b.gate == 2 && b.cpu == 1 && b.bad == 0, "hidden: the value is signalled once (from the CPU), never a value that does not go up");

    hand(3);
    check(idle_within(1000), "shown again: the present is made", true);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const Snap c = snap();
    check(c.gate == 3 && c.cpu == b.cpu && c.bad == 0, "shown again: its value on the presents' queue, none from the CPU");
    finish();
}
"""


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", help="the C++ compiler command (default: CXX, else g++ or clang++)")
    p.add_argument("--headers", required=True, type=Path, help="the Vulkan-Headers include folder")
    a = p.parse_args()
    cxx = parse_compiler(a.cxx) if a.cxx else compiler_command("CXX", "g++", "clang++")
    if not cxx or not cxx[0]:
        print("FAIL: no C++ compiler (--cxx, CXX, g++ or clang++)")
        return 1
    replay = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    gate = between(replay, "VkSemaphore present_gate = VK_NULL_HANDLE;",
                   "/// (dev.present_mu held, right after the frame's copy is submitted")
    presenter = block(replay, "struct Presenter {") + ";\nPresenter presenter;\n"
    loop = between(replay, "void presenter_loop() {", "\nbool present_thread_on() {")
    src = PRELUDE + gate + "\n" + presenter + loop + MAIN
    with tempfile.TemporaryDirectory() as tmp:
        cpp = Path(tmp, "present_gate_hidden.cpp")
        exe = Path(tmp, "present_gate_hidden.exe")
        cpp.write_text(src, encoding="utf-8")
        r = subprocess.run(cxx + ["-std=c++20", "-O1", "-Wall", "-Wextra", "-Wno-unused-function", "-Wno-unused-variable",
                                  "-I", str(ROOT / "gpu" / "vk"), "-I", str(a.headers), str(cpp), "-o", str(exe)] +
                           ([] if os.name == "nt" else ["-pthread"]), capture_output=True, text=True)
        if r.returncode:
            print(r.stdout + r.stderr)
            print("FAIL: the fixture does not build")
            return 1
        out = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        print(out.stdout.strip() + (("\n" + out.stderr.strip()) if out.stderr.strip() else ""))
        return out.returncode


if __name__ == "__main__":
    sys.exit(main())
