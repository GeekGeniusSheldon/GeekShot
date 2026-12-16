// A real prewarm worker (vk_memory.cpp cap_prewarm_class, cap_spare_make and the release path, cut) held inside its
// allocator while a retirement and a pressure sample arrive: its buffer released, its accounting cleared, no class made.
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "check.h"
#include "settings_stand_in.h"
#include "std_all.h"
#include <array>
#include <condition_variable>
using VkBuffer = unsigned;
using VmaAllocation = void*;
constexpr unsigned VK_NULL_HANDLE = 0;
constexpr uint64_t MB = 1ull << 20;
struct FreeBuf { VkBuffer buffer; VmaAllocation alloc; void* map; uint64_t size; uint64_t ring = UINT64_MAX; };
std::vector<FreeBuf> cap_free;
std::mutex cap_free_mu, gate;
std::condition_variable cap_workers_done, gate_cv;
std::atomic<bool> cap_shutting_down{false};
std::atomic<uint64_t> shortfall{0};
uint64_t cap_reserved_bytes, cap_free_bytes;
int cap_prewarm_busy;
bool cap_prewarm_class_busy[5], entered, finish;
std::atomic<unsigned> destroyed{0};
static uint64_t cap_spare_max() { return 64*MB; }
static uint64_t linux_pressure_shortfall() { return shortfall.load(); }
static void destroy_buffer(VkBuffer, VmaAllocation) { ++destroyed; }
static bool cap_free_async_on() { return false; }   // (RX_VK_CAP_FREE_ASYNC=0: destroyed here, counted; gpu/vk/tests/capture/cap_free_async.cpp runs it on)
static bool destroy_buffer_later(VkBuffer b, VmaAllocation a, uint64_t = 0, uint64_t = UINT64_MAX) { destroy_buffer(b, a); return true; }
namespace rec {
inline uint64_t ring_mark() { return UINT64_MAX; }
struct RetiredCompleted { explicit RetiredCompleted(uint64_t) {} };
}  // namespace rec
static bool env_on(const char*) { return false; }
static bool env_on_or(const char*, int) { return false; }   // (RX_VK_CAP_PREFAULT off: the fake buffers below have no pages to touch)
static unsigned cap_usage() { return 1; }
static void logf(const char*, ...) {}
static bool cap_ready_on() { return false; }   // (RX_VK_CAP_READY off: the spares' places as before)
static void cap_pages_touch(const void*, uint64_t) {}
static void cap_note_made(bool, uint64_t, double) {}
static void cap_note_let_go(uint64_t) {}
static bool cap_arena_on() { return false; }
static bool cap_arena_owns(VmaAllocation) { return false; }
static void cap_note_arena(bool) {}
static void memory_capture_arena_pressure() {}
static void* GetCurrentThread() { return nullptr; }
static void SetThreadDescription(void*, const wchar_t*) {}
static bool create_buffer_cached(uint64_t, unsigned, VkBuffer& b, VmaAllocation& a, void** m, bool) {
    std::unique_lock lk(gate);
    entered = true;
    gate_cv.notify_all();
    gate_cv.wait(lk, [] { return finish; });
    b = 2; a = *m = &gate; return true;
}
#include "cut/cap_prewarm.inc"

TEST_CASE("a prewarm worker held in its allocator while a retirement and memory pressure come") {
    CHECK((cap_prewarm_index(192*MB) == 3 && cap_prewarm_index(256*MB) == 4 && cap_prewarm_index(256*MB+1) == -1));
    {
        std::lock_guard lk(cap_free_mu);
        cap_prewarm_class(64*MB);
        cap_prewarm_class(32*MB);
        CHECK((cap_prewarm_busy == 1 && cap_reserved_bytes == 64*MB));
    }
    {
        std::unique_lock lk(gate);
        gate_cv.wait(lk, [] { return entered; });
    }
    cap_buf_free(1, &gate, &gate, 8*MB);
    CHECK((destroyed == 1));
    shortfall = MB;
    {
        std::lock_guard lk(gate);
        finish = true;
        gate_cv.notify_all();
    }
    {
        std::unique_lock lk(cap_free_mu);
        while (cap_prewarm_busy) cap_workers_done.wait_for(lk, std::chrono::milliseconds(10));
        CHECK((destroyed == 2 && cap_reserved_bytes == 0 && cap_free.empty()));
        cap_prewarm_class(32*MB);
        CHECK((cap_prewarm_busy == 0));
    }
}
