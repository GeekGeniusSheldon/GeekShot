// Capture buffers ready before their copy (vk_memory.cpp cap_buf_size, cap_spare_place, cap_buf_free, cap_buf_get and the
// arena's pressure, cut; RX_VK_CAP_READY): on a Steam Machine untouched buffers took 580,265 page faults in 15 minutes.
// Made buffers touched whole, a larger spare taken first, the small spares settle; the arena's buffers given back under
// pressure, retried once the free thread's destroy returns. Its worker waits for ever: a process of its own.
#undef NDEBUG
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "std_all.h"
#include <array>
#include <cassert>
#include <condition_variable>
#include <new>
#include "gpu/vk/vk_new.h"
#include "settings_stand_in.h"   // (settings_start(): cap_buf_size's capture_min_mb, 0: its 2 MB)
using VkBuffer = unsigned;
using VmaAllocation = void*;
using mkwvk::NewNothrow;
constexpr uint64_t MB = 1ull << 20;
std::mutex cap_free_mu;
struct FreeBuf { VkBuffer buffer; VmaAllocation alloc; void* map; uint64_t size; uint64_t ring = UINT64_MAX; };
std::vector<FreeBuf> cap_free;
uint64_t cap_free_bytes, cap_reserved_bytes;
int cap_prewarm_busy;
std::atomic<bool> cap_shutting_down{false};
static bool ready;
static bool cap_ready_on() { return ready; }
static uint64_t shortfall;
static uint64_t linux_pressure_shortfall() { return shortfall; }
static bool submit_refused_lately() { return false; }   // (vk_memory.cpp: no submit refused for want of memory lately)
static uint64_t cap_spare_max() { return 768 * MB; }
static bool env_on(const char*) { return false; }
static unsigned cap_usage() { return 1; }
static bool async_free;
static bool cap_free_async_on() { return async_free; }
static void* GetCurrentThread() { return nullptr; }
static void SetThreadDescription(void*, const wchar_t*) {}
static unsigned made, destroyed, next_id = 100;
static uint64_t touched_bytes;
static char page_stand_in;
static bool create_buffer_cached(uint64_t, unsigned, VkBuffer& b, VmaAllocation& a, void** m, bool) {
    ++made;
    b = next_id++;
    a = *m = &page_stand_in;
    return true;
}
static void cap_prewarm_class(uint64_t) {}   // (the workers: gpu/vk/tests/capture/capture_spare_reuse.cpp)
static void cap_pages_touch(const void*, uint64_t size) { touched_bytes += size; }
static void cap_note_made(bool, uint64_t, double) {}
static void cap_note_spare_taken() {}
static void cap_note_let_go(uint64_t) {}
/* the arena (RX_VK_CAP_ARENA_MB), a stand-in: room for `arena_room` buffers; its allocations are the ones at &arena_stand_in */
static bool arena;
static int arena_room, arena_made, arena_back;
static char arena_stand_in;
static bool arena_live, hold_destroy, destroy_entered;
static std::mutex arena_mu;
static std::condition_variable arena_cv;
static const auto retiring_thread = std::this_thread::get_id();
static bool cap_arena_on() { return arena; }
static void cap_arena_start() {}
static bool cap_arena_buffer(uint64_t, unsigned, VkBuffer& b, VmaAllocation& a, void** m) {
    std::lock_guard lk(arena_mu);
    if (arena_room <= 0) return false;
    --arena_room;
    arena_live = true;
    b = 900;
    a = *m = &arena_stand_in;
    return true;
}
static bool cap_arena_owns(VmaAllocation a) { return arena && a == &arena_stand_in; }
static void destroy_buffer(VkBuffer, VmaAllocation a) {
    if (a == &arena_stand_in) {
        std::unique_lock lk(arena_mu);
        assert(arena_live);
        if (hold_destroy) {
            assert(std::this_thread::get_id() != retiring_thread);
            destroy_entered = true;
            arena_cv.notify_all();
            arena_cv.wait(lk, [] { return !hold_destroy; });
        }
        arena_live = false;
        ++arena_room;
    }
    ++destroyed;
}
static void cap_note_arena(bool made) { (made ? arena_made : arena_back)++; }
static unsigned give_backs;
static uint64_t given_back;
static uint64_t cap_arena_give_back() {
    std::lock_guard lk(arena_mu);
    ++give_backs;
    if (arena_live || !arena_room) return 0;
    arena_room = 0;
    return 256 * MB;
}
static void cap_note_arena_given_back(uint64_t bytes) {
    std::lock_guard lk(arena_mu);
    given_back += bytes;
    arena_cv.notify_all();
}
#if defined(__APPLE__)
struct { std::mutex present_mu; int queue = 0; } dev;
static void vkQueueWaitIdle(int) {}
#endif
namespace rec {
inline uint64_t ring_mark() { return 0; }
struct RetiredCompleted { explicit RetiredCompleted(uint64_t) {} };
}  // namespace rec
#include "cut/cap_arena_pressure.inc"
#include "cut/cap_free_queue.inc"
#include "cut/cap_spares.inc"
static void reset() {
    cap_free.clear();
    cap_free_bytes = cap_reserved_bytes = 0;
    made = destroyed = 0;
    touched_bytes = 0;
}
/* a run of small captures beside ten large spares, 24 kept, each retired past them as the replay does: the buffers made and
   destroyed after the warm-up */
static void churn(unsigned* made_after, unsigned* destroyed_after) {
    reset();
    for (unsigned i = 0; i < 10; i++) cap_free.push_back({1 + i, &page_stand_in, &page_stand_in, 32 * MB}), cap_free_bytes += 32 * MB;
    std::deque<FreeBuf> kept;
    uint32_t seed = 12345;
    for (int step = 0; step < 6000; step++) {
        if (step == 1000) made = destroyed = 0;   // (the warm-up over)
        seed = seed * 1103515245u + 12345u;
        const uint64_t need = MB + (seed >> 8) % (15 * MB);   // (1-16 MB, no period the spares could follow)
        VkBuffer b = 0;
        VmaAllocation a = nullptr;
        void* m = nullptr;
        uint64_t size = 0;
        assert(cap_buf_get(need, b, a, m, size) && size >= need);
        kept.push_back({b, a, m, size});
        if (kept.size() > 24) {
            const FreeBuf f = kept.front();
            kept.pop_front();
            cap_buf_free(f.buffer, f.alloc, f.map, f.size);
        }
    }
    *made_after = made, *destroyed_after = destroyed;
}
static int run_case(const char* ls_case) {
    (void)ls_case;
    VkBuffer b = 0;
    VmaAllocation a = nullptr;
    void* m = nullptr;
    uint64_t size = 0;
    for (int on = 1; on >= 0; on--) {
        ready = on;
        /* a buffer made at a capture: touched whole before it is returned (on), not (off) */
        reset();
        assert(cap_buf_get(8 * MB, b, a, m, size) && made == 1 && size == 8 * MB);
        assert(touched_bytes == (on ? 8 * MB : 0));
        /* a 40 MB capture with a 256 MB spare there: taken, no allocation (on); a 64 MB buffer made (off) */
        reset();
        cap_free = {{7, &page_stand_in, &page_stand_in, 256 * MB}};
        cap_free_bytes = 256 * MB;
        assert(cap_buf_get(40 * MB, b, a, m, size));
        if (on) assert(made == 0 && b == 7 && size == 256 * MB && cap_free.empty());
        else assert(made == 1 && size == 64 * MB && cap_free.size() == 1);
        /* the small spares settle (on), or keep being made and destroyed (off) */
        unsigned made_after = 0, destroyed_after = 0;
        churn(&made_after, &destroyed_after);
        size_t small = 0;
        uint64_t small_bytes = 0;
        for (const FreeBuf& f : cap_free) if (f.size < 32 * MB) small++, small_bytes += f.size;
        std::printf("%s: after the warm-up %u buffers made, %u destroyed; spares %zu (%zu under 32 MB, %llu MB)\n", on ? "on" : "off",
                    made_after, destroyed_after, cap_free.size(), small, (unsigned long long)(small_bytes / MB));
        std::fflush(stdout);
        // (on: none destroyed, so none made again; the few made are the spares still growing to the mix the run needs. Off: the
        // small ones made and destroyed over and over)
        if (on) assert(destroyed_after == 0 && made_after < 16);
        else assert(destroyed_after > 0 && made_after >= destroyed_after);
    }
    /* the arena: a capture's buffer from it, no driver allocation and nothing to touch; back to it when retired, not a spare;
       with no room, the buffer made as before (and touched where made) */
    ready = true, arena = true;
    reset();
    arena_room = 1, arena_made = arena_back = 0;
    assert(cap_buf_get(3 * MB + 5, b, a, m, size) && made == 0 && touched_bytes == 0 && b == 900);
    assert(size == 3 * MB + 64 * 1024 && arena_made == 1);   /* (in 64 KB steps) */
    cap_buf_free(b, a, m, size);
    assert(arena_back == 1 && cap_free.empty() && destroyed == 1 && arena_room == 1);
    assert(give_backs == 0 && given_back == 0);   /* (no memory pressure: the arena keeps its blocks) */
    assert(cap_buf_get(3 * MB, b, a, m, size) && b == 900);
    shortfall = 64 * MB;   /* (memory pressure: the arena gives back what holds no buffer, as the spares are held to 32 MB) */
    cap_buf_free(b, a, m, size);
    assert(arena_back == 2 && give_backs == 1 && given_back == 256 * MB && cap_free.empty());
    /* The pressure scan finds the queued allocation still live. The worker must retry once the destroy has returned. */
    async_free = hold_destroy = true;
    arena_room = 1;
    const unsigned destroyed_before = destroyed;
    assert(cap_buf_get(3 * MB, b, a, m, size) && b == 900);
    cap_buf_free(b, a, m, size);
    {
        std::unique_lock lk(arena_mu);
        assert(arena_cv.wait_for(lk, std::chrono::seconds(2), [] { return destroy_entered; }));
        assert(destroyed == destroyed_before && arena_live && arena_back == 3);
    }
    {
        std::lock_guard lk(cap_gone_mu);
        assert(cap_gone.empty() && cap_gone_arena_bytes == size && cap_gone_arena_peak_bytes == size);
    }
    memory_capture_arena_pressure();   /* (as on a pressure sample while the worker is blocked) */
    assert(given_back == 256 * MB);
    assert(cap_buf_get(8 * MB, b, a, m, size) && made == 1 && size == 8 * MB && touched_bytes == 8 * MB);   /* (no room) */
    {
        std::unique_lock lk(arena_mu);
        hold_destroy = false;
        arena_cv.notify_all();
        assert(arena_cv.wait_for(lk, std::chrono::seconds(2), [] { return given_back == 512 * MB; }));
        assert(destroyed == destroyed_before + 1 && !arena_live && arena_room == 0);
    }
    {
        std::lock_guard lk(cap_gone_mu);
        assert(cap_gone_arena_bytes == 0);
    }
    std::puts("PASS: capture buffers touched where made, a larger spare taken first, the small spares kept (RX_VK_CAP_READY); "
              "the arena's buffers made and given back with no allocation, its empty blocks given back under memory pressure "
              "(RX_VK_CAP_ARENA_MB)");
    std::fflush(stdout);
    std::_Exit(0);   // (the detached worker waits on its queue)
}

TEST_CASE("capture buffers touched where made, a larger spare taken first, the arena's buffers given back (RX_VK_CAP_READY, RX_VK_CAP_ARENA_MB)") {
    const SelfRun r = run_self("ready");
    CAPTURE(r.out);
    CHECK(r.status == 0);
}
LS_SELF_MAIN(run_case)
