// The Windows start retries a transient VK_ERROR_UNKNOWN from the surface-caps query (#2348, RX 9070 XT) at most 3 times,
// 50 ms apart, on a new surface, with present_image_mu let go across the sleep and dev.closing checked each attempt; the
// replay's create_swapchain never sleeps. vk_main.cpp's start (Win32 side), its helper and the caps query, cut.
#include "check.h"
#include "std_all.h"
#include <utility>
#include "src_rules.h"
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
void fail(const char* name, const char* msg) { FAIL_CHECK(name << ": " << msg); }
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
#include "cut/startup_surface_caps.inc"
    return true;
}
#include "cut/startup_swapchain.inc"
int start_win32(void* hwnd) {
#include "cut/startup_win32.inc"
    return 1;
}

TEST_CASE("the startup retries a transient VK_ERROR_UNKNOWN, unlocked, on a new surface, at most 3 times") {
    int dummy_hwnd = 1;
    reset_case({VK_SUCCESS});
    if (start_win32(&dummy_hwnd) != 1) fail("happy", "expected start_win32 == 1");
    if (caps_calls != 1 || surface_opens != 1 || surface_destroys != 0)
        fail("happy", "unexpected call counts on first-try success");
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
    reset_case({VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_SUCCESS});
    if (start_win32(&dummy_hwnd) != 1) fail("transient-3", "expected recovery on 3rd retry (4th attempt)");
    if (caps_calls != 4 || surface_destroys != 3 || surface_opens != 4)
        fail("transient-3", "expected 4 caps calls, 3 destroys, 4 opens");
    reset_case({VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_SUCCESS});
    const auto t0 = std::chrono::steady_clock::now();
    const int r4 = start_win32(&dummy_hwnd);
    const auto ms4 = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    if (r4 != 0) fail("bounded", "expected failure after 3 retries exhausted");
    if (caps_calls != 4) fail("bounded", "expected exactly 4 caps calls (1 initial + 3 retries)");
    if (surface_destroys != 3 || surface_opens != 4) fail("bounded", "expected 3 surface recreations");
    if (ms4 < 90 || ms4 > 1500) fail("bounded", "retry sleep duration out of expected 3 x 50 ms window");
    reset_case({VK_ERROR_DEVICE_LOST, VK_SUCCESS});
    if (start_win32(&dummy_hwnd) != 0) fail("non-unknown", "expected immediate failure on VK_ERROR_DEVICE_LOST");
    if (caps_calls != 1 || surface_destroys != 0 || surface_opens != 1)
        fail("non-unknown", "must not retry non-VK_ERROR_UNKNOWN error");
    reset_case({VK_SUCCESS});
    dev.closing.store(true, std::memory_order_release);
    if (start_win32(&dummy_hwnd) != 0) fail("closing-before", "expected failure when dev.closing is already set");
    if (caps_calls != 0) fail("closing-before", "must not call create_swapchain when dev.closing is set");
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
    reset_case({VK_ERROR_UNKNOWN, VK_SUCCESS}, /*fail_open_after=*/1);
    if (start_win32(&dummy_hwnd) != 0) fail("reopen-fail", "expected failure when surface recreation fails");
    if (caps_calls != 1 || surface_destroys != 1) fail("reopen-fail", "unexpected counts on reopen failure");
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
}

TEST_CASE("create_swapchain never sleeps; the replay does not use the start's helper") {
    const std::string swap = repo_block("gpu/vk/vk_main.cpp", "bool create_swapchain(uint32_t width, uint32_t height) {");
    src_lacks(swap, {"sleep_for", "Sleep("});
    CHECK(!src_has(read_repo_file("gpu/vk/vk_replay.cpp"), "create_startup_swapchain"));
}
