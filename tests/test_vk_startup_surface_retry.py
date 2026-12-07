"""Windows Vulkan startup retries transient VK_ERROR_UNKNOWN (-13) on surface-caps query (#2348).

On Windows AMD dGPUs (RX 9070 XT), vkGetPhysicalDeviceSurfaceCapabilitiesKHR can transiently
return VK_ERROR_UNKNOWN (-13) immediately after window/surface creation on startup. The startup
caller retries up to 3 times (50 ms each), destroying and recreating dev.surface between attempts,
releasing present_image_mu across the sleep so mkwvk_close_asked is never stalled, and checking
dev.closing on every attempt. Runtime create_swapchain() replay callers are untouched and never sleep.

The Win32 startup block, its retry helper (when present), and create_swapchain()'s surface-caps
query are cut from gpu/vk/vk_main.cpp with tests/srccut.py and compiled against stand-ins. No GPU.

Run with: python -I -B tests/test_vk_startup_surface_retry.py [--cxx g++]
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves tests/ off sys.path)
from srccut import between, block   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

using VkResult = int;
using VkSurfaceKHR = uint64_t;
using HWND = void*;
constexpr VkSurfaceKHR VK_NULL_HANDLE = 0;
constexpr VkResult VK_SUCCESS = 0;
constexpr VkResult VK_ERROR_DEVICE_LOST = -4;
constexpr VkResult VK_ERROR_UNKNOWN = -13;
constexpr VkResult VK_ERROR_SURFACE_LOST_KHR = -1000000000;

struct VkSurfaceCapabilitiesKHR { int dummy = 0; };
struct RECT { long left = 0, top = 0, right = 1920, bottom = 1080; };
std::atomic<uint32_t> client_w{1920}, client_h{1080};
void GetClientRect(HWND, RECT* r) {
    r->left = 0; r->top = 0;
    r->right = (long)client_w.load(std::memory_order_acquire);
    r->bottom = (long)client_h.load(std::memory_order_acquire);
}
void window_size(uint32_t* w, uint32_t* h) {
    *w = client_w.load(std::memory_order_acquire);
    *h = client_h.load(std::memory_order_acquire);
}

struct TrackingMutex {
    std::mutex mu;
    std::atomic<bool> held{false};
    void lock() { mu.lock(); held.store(true, std::memory_order_release); }
    bool try_lock() {
        if (!mu.try_lock()) return false;
        held.store(true, std::memory_order_release);
        return true;
    }
    void unlock() { held.store(false, std::memory_order_release); mu.unlock(); }
};

TrackingMutex present_image_mu;
VkResult last_surface_caps_result = VK_SUCCESS;

struct Device {
    int instance = 1;
    int physical = 1;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    bool present_queue_supported = false;
    std::atomic<bool> closing{false};
} dev;

// --- test harness state ---
std::vector<VkResult> caps_script;
std::atomic<int> caps_calls{0};
std::atomic<int> surface_opens{0};
int surface_destroys = 0;
int open_fail_after = -1;
uint64_t next_surface_id = 100;
std::vector<VkSurfaceKHR> caps_surfaces;
std::vector<std::pair<uint32_t, uint32_t>> swapchain_sizes;
bool retry_open_unlocked = false;
bool retry_open_log_disabled = false;
int problems = 0;

void fail(const char* name, const char* msg) {
    ++problems;
    std::printf("FAIL [%s]: %s\n", name, msg);
}

void reset_case(std::vector<VkResult> script, int fail_open_after = -1) {
    dev.surface = VK_NULL_HANDLE;
    dev.present_queue_supported = false;
    dev.closing.store(false, std::memory_order_release);
    last_surface_caps_result = VK_SUCCESS;
    caps_script = std::move(script);
    caps_calls = 0;
    surface_opens = 0;
    surface_destroys = 0;
    open_fail_after = fail_open_after;
    next_surface_id = 100;
    caps_surfaces.clear();
    swapchain_sizes.clear();
    client_w.store(1920, std::memory_order_release);
    client_h.store(1080, std::memory_order_release);
    retry_open_unlocked = false;
    retry_open_log_disabled = false;
}

template<class... T> void logf(const char*, T...) {}

bool invalidate_lost_surface(VkResult result) {
    if (result != VK_ERROR_SURFACE_LOST_KHR) return false;
    if (dev.surface) {
        ++surface_destroys;
        dev.surface = VK_NULL_HANDLE;
        dev.present_queue_supported = false;
    }
    return true;
}

void vkDestroySurfaceKHR(int, VkSurfaceKHR s, void*) {
    if (s) ++surface_destroys;
}

bool open_window_surface(bool log_failure) {
    if (surface_opens.load(std::memory_order_acquire) >= 1) {
        if (!present_image_mu.held.load(std::memory_order_acquire)) retry_open_unlocked = true;
        if (!log_failure) retry_open_log_disabled = true;
    }
    if (open_fail_after >= 0 && surface_opens >= open_fail_after) return false;
    ++surface_opens;
    dev.surface = ++next_surface_id;
    dev.present_queue_supported = true;
    return true;
}

VkResult vkGetPhysicalDeviceSurfaceCapabilitiesKHR(int, VkSurfaceKHR s, VkSurfaceCapabilitiesKHR*) {
    caps_surfaces.push_back(s);
    const int idx = caps_calls++;
    if (idx < (int)caps_script.size()) return caps_script[idx];
    return VK_ERROR_UNKNOWN;
}

bool create_swapchain(uint32_t width, uint32_t height) {
    swapchain_sizes.emplace_back(width, height);
    last_surface_caps_result = VK_SUCCESS;
@SURFACE_CAPS@
    return true;
}

@STARTUP_HELPER@

int start_win32(void* hwnd) {
@START_WIN32@
    return 1;
}

int main() {
    (void)last_surface_caps_result;
    int dummy_hwnd = 1;

    // 1. Happy path: VK_SUCCESS on first attempt.
    reset_case({VK_SUCCESS});
    if (start_win32(&dummy_hwnd) != 1) fail("happy", "expected start_win32 == 1");
    if (caps_calls != 1 || surface_opens != 1 || surface_destroys != 0)
        fail("happy", "unexpected call counts on first-try success");

    // 2. Transient 1x VK_ERROR_UNKNOWN -> VK_SUCCESS: recovers with recreated surface and unlocked sleep.
    reset_case({VK_ERROR_UNKNOWN, VK_SUCCESS});
    std::atomic<bool> probe_acquired{false};
    std::thread probe([&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        while (caps_calls.load(std::memory_order_acquire) < 1 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
        while (surface_opens.load(std::memory_order_acquire) < 2 && std::chrono::steady_clock::now() < deadline) {
            if (present_image_mu.try_lock()) {
                probe_acquired.store(true, std::memory_order_release);
                present_image_mu.unlock();
                break;
            }
            std::this_thread::yield();
        }
    });
    const int r2 = start_win32(&dummy_hwnd);
    probe.join();
    if (r2 != 1) fail("transient-1", "expected recovery from single transient VK_ERROR_UNKNOWN");
    if (caps_calls != 2) fail("transient-1", "expected 2 surface-caps calls");
    if (surface_destroys != 1 || surface_opens != 2) fail("transient-1", "expected surface destroy + recreate");
    if (caps_surfaces.size() == 2 && caps_surfaces[0] == caps_surfaces[1])
        fail("transient-1", "retry reused old VkSurfaceKHR instead of recreating dev.surface");
    if (retry_open_unlocked) fail("transient-1", "retry open_window_surface ran without present_image_mu");
    if (retry_open_log_disabled) fail("transient-1", "retry open_window_surface suppressed failure logging");
    if (!probe_acquired.load(std::memory_order_acquire))
        fail("transient-1", "present_image_mu stayed locked during retry sleep");

    // 3. Transient 3x VK_ERROR_UNKNOWN -> VK_SUCCESS on 4th attempt (max retries = 3).
    reset_case({VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_SUCCESS});
    if (start_win32(&dummy_hwnd) != 1) fail("transient-3", "expected recovery on 3rd retry (4th attempt)");
    if (caps_calls != 4 || surface_destroys != 3 || surface_opens != 4)
        fail("transient-3", "expected 4 caps calls, 3 destroys, 4 opens");

    // 4. Persistent VK_ERROR_UNKNOWN: bounded to <= 3 retries (4 total attempts, <= 3 x 50 ms).
    reset_case({VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_SUCCESS});
    const auto t0 = std::chrono::steady_clock::now();
    const int r4 = start_win32(&dummy_hwnd);
    const auto ms4 = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    if (r4 != 0) fail("bounded", "expected failure after 3 retries exhausted");
    if (caps_calls != 4) fail("bounded", "expected exactly 4 caps calls (1 initial + 3 retries)");
    if (surface_destroys != 3 || surface_opens != 4) fail("bounded", "expected 3 surface recreations");
    if (ms4 < 90 || ms4 > 1500) fail("bounded", "retry sleep duration out of expected 3 x 50 ms window");

    // 5. Non-VK_ERROR_UNKNOWN failure (e.g. VK_ERROR_DEVICE_LOST): no retry, no sleep.
    reset_case({VK_ERROR_DEVICE_LOST, VK_SUCCESS});
    if (start_win32(&dummy_hwnd) != 0) fail("non-unknown", "expected immediate failure on VK_ERROR_DEVICE_LOST");
    if (caps_calls != 1 || surface_destroys != 0 || surface_opens != 1)
        fail("non-unknown", "must not retry non-VK_ERROR_UNKNOWN error");

    // 6. dev.closing already set before startup swapchain: no caps query.
    reset_case({VK_SUCCESS});
    dev.closing.store(true, std::memory_order_release);
    if (start_win32(&dummy_hwnd) != 0) fail("closing-before", "expected failure when dev.closing is already set");
    if (caps_calls != 0) fail("closing-before", "must not call create_swapchain when dev.closing is set");

    // 7. dev.closing set during retry sleep: aborts before 2nd attempt without stalling close.
    reset_case({VK_ERROR_UNKNOWN, VK_SUCCESS});
    std::atomic<bool> closer_locked{false};
    std::thread closer([&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        while (caps_calls.load(std::memory_order_acquire) < 1 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
        while (std::chrono::steady_clock::now() < deadline) {
            if (present_image_mu.try_lock()) {
                dev.closing.store(true, std::memory_order_release);
                closer_locked.store(true, std::memory_order_release);
                present_image_mu.unlock();
                break;
            }
            std::this_thread::yield();
        }
    });
    const int r7 = start_win32(&dummy_hwnd);
    closer.join();
    if (r7 != 0) fail("closing-mid-retry", "expected abort when dev.closing set during sleep");
    if (caps_calls != 1) fail("closing-mid-retry", "retried create_swapchain after dev.closing was set");
    if (surface_opens != 1) fail("closing-mid-retry", "reopened surface after dev.closing was set");
    if (!closer_locked.load(std::memory_order_acquire))
        fail("closing-mid-retry", "present_image_mu blocked close during retry sleep");

    // 8. Surface recreation failure on retry: aborts cleanly.
    reset_case({VK_ERROR_UNKNOWN, VK_SUCCESS}, /*fail_open_after=*/1);
    if (start_win32(&dummy_hwnd) != 0) fail("reopen-fail", "expected failure when surface recreation fails");
    if (caps_calls != 1 || surface_destroys != 1) fail("reopen-fail", "unexpected counts on reopen failure");

    // 9. Window resized/DPI-scaled across retry sleep: retry passes refreshed client size.
    reset_case({VK_ERROR_UNKNOWN, VK_SUCCESS});
    std::thread resizer([&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        while (caps_calls.load(std::memory_order_acquire) < 1 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
        client_w.store(2560, std::memory_order_release);
        client_h.store(1440, std::memory_order_release);
    });
    const int r9 = start_win32(&dummy_hwnd);
    resizer.join();
    if (r9 != 1) fail("resize-retry", "expected recovery after resize during retry sleep");
    if (swapchain_sizes.size() != 2 || swapchain_sizes[0] != std::pair<uint32_t, uint32_t>{1920, 1080} ||
        swapchain_sizes[1] != std::pair<uint32_t, uint32_t>{2560, 1440})
        fail("resize-retry", "retry passed stale (width, height) instead of refreshed client size");

    // 10. Window minimized (0x0) across retry sleep: aborts cleanly without opening a surface.
    reset_case({VK_ERROR_UNKNOWN, VK_SUCCESS});
    std::thread minimizer([&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        while (caps_calls.load(std::memory_order_acquire) < 1 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::yield();
        client_w.store(0, std::memory_order_release);
        client_h.store(0, std::memory_order_release);
    });
    const int r10 = start_win32(&dummy_hwnd);
    minimizer.join();
    if (r10 != 0) fail("minimize-retry", "expected abort when client size is 0x0 on retry");
    if (surface_opens != 1 || caps_calls != 1) fail("minimize-retry", "reopened surface or retried caps on 0x0 client size");

    if (problems) return 1;
    std::printf("PASS: startup VK_ERROR_UNKNOWN retry works, unlocks during sleep, recreates surface, checks dev.closing\n");
    return 0;
}
'''


def check_source(main_cpp, replay_cpp):
    problems = []
    swap = block(main_cpp, "bool create_swapchain(uint32_t width, uint32_t height) {")
    if "sleep_for" in swap or "Sleep(" in swap:
        problems.append("create_swapchain() must not sleep (runtime replay callers share it)")
    if "create_startup_swapchain" in replay_cpp:
        problems.append("vk_replay.cpp must not call startup-only create_startup_swapchain()")
    return problems


def fixture_source(main_cpp):
    swap = block(main_cpp, "bool create_swapchain(uint32_t width, uint32_t height) {")
    caps_cut = between(swap, "    VkSurfaceCapabilitiesKHR caps;", "    if (caps.currentExtent.width != UINT32_MAX)")
    start_body = block(main_cpp, "int start(void* hwnd) {")
    after_headless = start_body[start_body.index("if (!hwnd) {"):]
    win32_cut = between(after_headless, "#ifdef _WIN32\n", "#else\n")
    win32_cut = win32_cut.removeprefix("#ifdef _WIN32\n")
    helper_cut = ""
    if "bool create_startup_swapchain(" in main_cpp:
        helper_cut = block(main_cpp, "bool create_startup_swapchain(")
    return (FIXTURE
            .replace("@SURFACE_CAPS@", caps_cut)
            .replace("@STARTUP_HELPER@", helper_cut)
            .replace("@START_WIN32@", win32_cut))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    main_cpp = (ROOT / "gpu/vk/vk_main.cpp").read_text(encoding="utf-8")
    replay_cpp = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    src_problems = check_source(main_cpp, replay_cpp)
    if src_problems:
        raise SystemExit("FAIL:\n" + "\n".join("- " + p for p in src_problems))
    with tempfile.TemporaryDirectory(prefix="vk-startup-retry-") as tmp:
        cpp, exe = Path(tmp) / "fixture.cpp", Path(tmp) / "fixture.exe"
        cpp.write_text(fixture_source(main_cpp), encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-pthread",
                        str(cpp), "-o", str(exe)], check=True)
        res = subprocess.run([str(exe)], capture_output=True, text=True)
        if res.stdout:
            print(res.stdout, end="")
        if res.stderr:
            print(res.stderr, end="", file=sys.stderr)
        if res.returncode != 0:
            raise SystemExit(res.returncode)


if __name__ == "__main__":
    main()
