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
std::mutex seen_mu;
std::vector<std::pair<VkBuffer, std::thread::id>> seen;
void destroy_buffer(VkBuffer b, VmaAllocation) {
    std::lock_guard lk(seen_mu);
    seen.push_back({b, std::this_thread::get_id()});
}
#include "cut/cap_free_async_on.inc"
#include "cut/cap_free_queue.inc"
size_t seen_n() { std::lock_guard lk(seen_mu); return seen.size(); }
bool wait_for(size_t n) {
    for (int i = 0; i < 2000 && seen_n() < n; i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return seen_n() == n;
}
static int run_case(const char*) {
    EXPECT(cap_free_async_on());   // (on unless RX_VK_CAP_FREE_ASYNC=0)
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
    cap_shutting_down = true;   // (the exit: what is queued now is left)
    for (VkBuffer b = 51; b <= 60; b++) EXPECT(destroy_buffer_later(b, nullptr));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT(seen_n() == 50);
    std::puts("ok");
    std::fflush(stdout);
    std::_Exit(0);   // (the worker waits on its queue for ever, as in the game)
}

TEST_CASE("retired capture buffers destroyed on a thread of their own, in order, never at the exit") {
    ScopedEnv sw("RX_VK_CAP_FREE_ASYNC", nullptr);   // (on by default)
    const SelfRun r = run_self("async");
    CAPTURE(r.out);
    CHECK(r.status == 0);
    CHECK(r.out.find("ok") != std::string::npos);
}
LS_SELF_MAIN(run_case)
