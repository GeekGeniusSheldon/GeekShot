// Capture buffers destroyed off the replay's thread (vk_memory.cpp destroy_buffer_later and its queue, cut;
// RX_VK_CAP_FREE_ASYNC): takes of 25-49 ms were the retire loop with pools_mu held. Each buffer handed over destroyed
// once, in order, on one other thread; at the exit what is queued is left. The worker waits for ever: a process of its own.
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/vk_new.h"
#include "std_all.h"
#include <condition_variable>
#include <new>
#include <utility>
#define EXPECT(ok) do { if (!(ok)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #ok); std::exit(1); } } while (0)
void logf(const char*, ...) {}
static void* GetCurrentThread() { return nullptr; }   // (the queue's thread names itself: the shim's call, a stand-in)
static void SetThreadDescription(void*, const wchar_t*) {}
using VkBuffer = uintptr_t;
using mkwvk::NewNothrow;
struct VmaAllocationT {};
using VmaAllocation = VmaAllocationT*;
std::atomic<bool> cap_shutting_down{false};
uint64_t linux_pressure_shortfall() { return 0; }
void memory_capture_arena_pressure() {}
struct TrackMutex {
    std::mutex m;
    std::atomic<std::thread::id> owner{};
    void lock() {
        m.lock();
        owner.store(std::this_thread::get_id(), std::memory_order_release);
    }
    void unlock() {
        owner.store(std::thread::id{}, std::memory_order_release);
        m.unlock();
    }
    bool owned_by_this_thread() const {
        return owner.load(std::memory_order_acquire) == std::this_thread::get_id();
    }
};
TrackMutex cap_free_mu;
struct FreeBuf { VkBuffer buffer; VmaAllocation alloc; void* map; uint64_t size; uint64_t ring = UINT64_MAX; };
std::vector<FreeBuf> cap_free;
uint64_t cap_free_bytes = 0;
std::mutex seen_mu;
std::vector<std::pair<VkBuffer, std::thread::id>> seen;
std::atomic<unsigned> seen_unlocked{0};
void destroy_buffer(VkBuffer b, VmaAllocation) {
    if (!cap_free_mu.owned_by_this_thread()) seen_unlocked.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard lk(seen_mu);
    seen.push_back({b, std::this_thread::get_id()});
}
#if defined(__APPLE__)
struct { std::mutex present_mu; int queue = 0; } dev;
static void vkQueueWaitIdle(int) {}
#endif
namespace rec {
inline uint64_t ring_mark() { return 0; }
struct RetiredCompleted { explicit RetiredCompleted(uint64_t) {} };
}  // namespace rec
#include "cut/cap_free_async_on.inc"
#include "cut/cap_free_queue.inc"
#include "cut/cap_free_trim.inc"
size_t seen_n() { std::lock_guard lk(seen_mu); return seen.size(); }
bool wait_for(size_t n) {
    for (int i = 0; i < 2000 && seen_n() < n; i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return seen_n() == n;
}
static int run_case(const char* mode) {
    if (std::strcmp(mode, "trim_sync") == 0) {
        EXPECT(!cap_trim_async_on());
        constexpr uint64_t MB = 1ull << 20;
        for (VkBuffer b = 1; b <= 6; b++) cap_free.push_back({b, nullptr, nullptr, 16 * MB}), cap_free_bytes += 16 * MB;
        EXPECT(cap_free_trim(32 * MB) == 64 * MB);   // (what it let go: the refusal's line and the arbiter's figure)
        EXPECT(cap_free.size() == 2 && cap_free_bytes == 32 * MB);
        EXPECT(seen_n() == 4 && seen_unlocked.load() == 4);
        for (size_t i = 0; i < 4; i++) EXPECT(seen[i].first == 6 - i && seen[i].second == std::this_thread::get_id());
        std::puts("ok");
        std::fflush(stdout);
        std::_Exit(0);
    }
    EXPECT(cap_free_async_on());   // (on unless RX_VK_CAP_FREE_ASYNC=0)
    EXPECT(cap_trim_async_on());   // (on unless RX_VK_CAP_TRIM_ASYNC=0)
    for (VkBuffer b = 1; b <= 50; b++) EXPECT(destroy_buffer_later(b, nullptr));
    EXPECT(wait_for(50));
    {
        std::lock_guard lk(seen_mu);
        for (size_t i = 0; i < seen.size(); i++) {
            EXPECT(seen[i].first == i + 1);                              // (each once, in order)
            EXPECT(seen[i].second != std::this_thread::get_id());        // (not on the caller's thread)
            EXPECT(seen[i].second == seen[0].second);                    // (one thread)
        }
    }
    // cap_free_trim trims down to keep_bytes off cap_free_mu and hands victims to the capture free thread.
    {
        constexpr uint64_t MB = 1ull << 20;
        for (VkBuffer b = 101; b <= 105; b++) cap_free.push_back({b, nullptr, nullptr, 16 * MB}), cap_free_bytes += 16 * MB;
        cap_free_trim(32 * MB);
        EXPECT(cap_free.size() == 2 && cap_free_bytes == 32 * MB);
        EXPECT(wait_for(53));
        std::lock_guard lk(seen_mu);
        for (size_t i = 50; i < 53; i++) {
            EXPECT(seen[i].first == 105 - (i - 50));
            EXPECT(seen[i].second == seen[0].second);
        }
        EXPECT(seen_unlocked.load() == 53);
    }
    cap_shutting_down = true;   // (the exit: what is queued now is left)
    for (VkBuffer b = 51; b <= 60; b++) EXPECT(destroy_buffer_later(b, nullptr));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT(seen_n() == 53);
    std::puts("ok");
    std::fflush(stdout);
    std::_Exit(0);   // (the worker waits on its queue for ever, as in the game)
}

TEST_CASE("retired capture buffers destroyed on a thread of their own, in order, never at the exit") {
    ScopedEnv sw("RX_VK_CAP_FREE_ASYNC", nullptr), tr("RX_VK_CAP_TRIM_ASYNC", nullptr);   // (on by default)
    const SelfRun r = run_self("async");
    CAPTURE(r.out);
    CHECK(r.status == 0);
    CHECK(r.out.find("ok") != std::string::npos);
}

TEST_CASE("RX_VK_CAP_TRIM_ASYNC=0 destroys trimmed capture spares synchronously without holding cap_free_mu") {
    ScopedEnv sw("RX_VK_CAP_FREE_ASYNC", nullptr), tr("RX_VK_CAP_TRIM_ASYNC", "0");
    const SelfRun r = run_self("trim_sync");
    CAPTURE(r.out);
    CHECK(r.status == 0);
    CHECK(r.out.find("ok") != std::string::npos);
}
LS_SELF_MAIN(run_case)
