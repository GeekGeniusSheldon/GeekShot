// Retired capture buffers admitted to a full spare pool (vk_memory.cpp cap_buf_get and cap_buf_free, cut), destroys
// outside the pool's lock; with RX_VK_CAP_READY the places are by size (12 of 32 MiB and up, 32 smaller) and a return
// with no place displaces one of its own kind.
#include "check.h"
#include "std_all.h"
#include <array>
using VkBuffer = unsigned;
using VmaAllocation = void*;
constexpr uint64_t MB = 1ull << 20;
struct FreeBuf { VkBuffer buffer; VmaAllocation alloc; void* map; uint64_t size; uint64_t ring = UINT64_MAX; };
std::vector<FreeBuf> cap_free;
// This fixture is single-threaded. Track the lock explicitly: try_lock on a
// std::mutex already owned by this thread would itself be undefined behaviour.
struct TestMutex {
    bool held = false;
    void lock() { CHECK((!held)); held = true; }
    void unlock() { CHECK((held)); held = false; }
};
TestMutex cap_free_mu;
std::atomic<bool> cap_shutting_down{false};
uint64_t cap_free_bytes, cap_reserved_bytes;
int cap_prewarm_busy;
static uint64_t budget = 768*MB, shortfall;
static bool async_free;
static unsigned allocations, next_buffer = 100;
static std::vector<VkBuffer> destroyed, queued;
static uint64_t linux_pressure_shortfall() { return shortfall; }
static bool submit_refused_lately() { return false; }   // (vk_memory.cpp: no submit refused for want of memory lately)
static uint64_t cap_spare_max() { return budget; }
static bool cap_free_async_on() { return async_free; }
static void release(VkBuffer b, std::vector<VkBuffer>& into) {
    // Driver destruction/its hand-off must happen outside the spare pool lock.
    CHECK((!cap_free_mu.held));
    CHECK((std::find(destroyed.begin(), destroyed.end(), b) == destroyed.end()));
    CHECK((std::find(queued.begin(), queued.end(), b) == queued.end()));
    into.push_back(b);
}
static void destroy_buffer(VkBuffer b, VmaAllocation) { release(b, destroyed); }
static bool destroy_buffer_later(VkBuffer b, VmaAllocation, uint64_t = 0, uint64_t = UINT64_MAX) { release(b, queued); return true; }
namespace rec {
inline uint64_t ring_mark() { return UINT64_MAX; }
struct RetiredCompleted { explicit RetiredCompleted(uint64_t) {} };
}  // namespace rec
static void cap_prewarm_class(uint64_t) {}
// (longshot) What the get and the free ask of RX_VK_CAP_READY: the switch (off, as on Windows: every scenario of main's
// below, twelve places for all sizes), its counts, and the pages' touch (no buffer here is mapped memory).
static bool ready;
static unsigned let_go;
static bool cap_ready_on() { return ready; }
static void cap_note_let_go(uint64_t) { ++let_go; }
static void cap_note_spare_taken() {}
static void cap_note_made(bool, uint64_t, double) {}
static void cap_pages_touch(const void*, uint64_t) {}
// (longshot) RX_VK_CAP_ARENA_MB=0: no arena, every buffer is the driver's or a spare (gpu/vk/tests/capture/capture_buffers_ready.cpp
// runs the arena, whose buffers go back to it before the spares are asked).
static bool cap_arena_on() { return false; }
static void cap_arena_start() {}
static bool cap_arena_buffer(uint64_t, unsigned, VkBuffer&, VmaAllocation&, void**) { return false; }
static bool cap_arena_owns(VmaAllocation) { return false; }
static void cap_note_arena(bool) {}
static void memory_capture_arena_pressure() {}
static bool env_on(const char*) { return false; }
struct StartSettings { int capture_min_mb = 0; };   // (the game's settings as the run started: Auto)
static const StartSettings& settings_start() { static const StartSettings s; return s; }
static unsigned cap_usage() { return 1; }
static bool create_buffer_cached(uint64_t, unsigned, VkBuffer& b, VmaAllocation& a, void** m, bool) {
    ++allocations;
    b = next_buffer++;
    a = *m = &allocations;
    return true;
}
#include "cut/cap_spares.inc"
static void reset(std::initializer_list<uint64_t> sizes) {
    cap_free.clear(); cap_free_bytes = cap_reserved_bytes = cap_prewarm_busy = 0;
    destroyed.clear(); queued.clear(); allocations = 0;
    budget = 768*MB; shortfall = 0; async_free = false; ready = false; let_go = 0;
    for (uint64_t size : sizes) {
        cap_free.push_back({next_buffer++, &allocations, &allocations, size*MB});
        cap_free_bytes += size*MB;
    }
}
static void cycle(uint64_t need) {
    VkBuffer b = 0; VmaAllocation a = nullptr; void* map = nullptr; uint64_t size = 0;
    CHECK((cap_buf_get(need*MB, b, a, map, size)));
    cap_buf_free(b, a, map, size);
    uint64_t bytes = 0;
    for (const auto& f : cap_free) bytes += f.size;
    CHECK((bytes == cap_free_bytes));
    if (!ready) CHECK((cap_free.size() + cap_prewarm_busy <= 12));
    const size_t large = std::count_if(cap_free.begin(), cap_free.end(), [](const FreeBuf& f) { return f.size >= 32*MB; });
    CHECK((large + cap_prewarm_busy <= 12 && cap_free.size() - large <= (ready ? 32u : 12u)));
    CHECK((bytes + cap_reserved_bytes <= std::min<uint64_t>(budget, (shortfall ? 32ull : 768ull)*MB)));
}
TEST_CASE("retired captures' admission to a full spare pool, by size with RX_VK_CAP_READY") {
    // Twelve small spares cannot serve a 128 MiB class. The first returned large
    // buffer must displace a cold spare, rather than be allocated on every submit.
    reset({2,2,2,2,2,2,2,2,2,2,2,2});
    const auto oldest = cap_free.front().buffer;
    for (int i = 0; i < 16; ++i) cycle(96);
    std::printf("full-slot pool: %u driver allocations for 16 requests\n", allocations);
    std::fflush(stdout);
    CHECK((allocations == 1));
    CHECK((destroyed.size() == 1 && destroyed.front() == oldest));
    // Returning many small captures must not flush the only spare of each load
    // class. A load can then use an already-created large buffer immediately.
    reset({32,64,128,192,2,2,2,2,2,2,2,2});
    for (int i = 0; i < 48; ++i)
        cap_buf_free(next_buffer++, &allocations, &allocations, 2*MB);
    for (const uint64_t load_class : {32,64,128,192}) {
        const auto count = std::count_if(cap_free.begin(), cap_free.end(),
            [load_class](const FreeBuf& f) { return f.size == load_class*MB; });
        CHECK((count >= 1));
    }
    cycle(96);
    std::printf("small returns: %u driver allocations for the next load\n", allocations);
    std::fflush(stdout);
    CHECK((allocations == 0));
    // Prefer the most redundant class, not merely the first duplicate. Both
    // large spares must survive small returns for a pair of in-flight loads.
    reset({128,128,2,2,2,2,2,2,2,2,2,2});
    for (int i = 0; i < 48; ++i)
        cap_buf_free(next_buffer++, &allocations, &allocations, 2*MB);
    std::array<FreeBuf, 2> loads;
    for (auto& f : loads)
        CHECK((cap_buf_get(96*MB, f.buffer, f.alloc, f.map, f.size)));
    CHECK((allocations == 0));
    for (const auto& f : loads) cap_buf_free(f.buffer, f.alloc, f.map, f.size);
    // Under a byte limit, the incoming size itself supplies the replacement
    // representative: replace the old 128 MiB spare, not a unique larger class.
    reset({256,192,128,64,32,16,8,4,2});
    const auto old_128 = cap_free[2].buffer;
    const auto old_256 = cap_free.front().buffer;
    budget = 704*MB;
    cap_buf_free(next_buffer++, &allocations, &allocations, 128*MB);
    CHECK((destroyed.size() == 1 && destroyed.front() == old_128));
    CHECK((std::any_of(cap_free.begin(), cap_free.end(),
        [old_256](const FreeBuf& f) { return f.buffer == old_256; })));
    CHECK((cap_free_bytes == 702*MB));
    // Model the retirement delay too: the returned mix must settle after warm-up,
    // even though the cache initially contains no spare for the large class.
    reset({2,2,2,2,2,2,2,2,2,2,2,2});
    std::deque<FreeBuf> in_flight;
    unsigned warmed = 0;
    for (int i = 0; i < 240; ++i) {
        VkBuffer b = 0; VmaAllocation a = nullptr; void* map = nullptr; uint64_t size = 0;
        const uint64_t need = (i % 6 == 0 ? 160 : i % 3 == 0 ? 8 : 2)*MB;
        CHECK((cap_buf_get(need, b, a, map, size)));
        in_flight.push_back({b, a, map, size});
        if (in_flight.size() > 24) {
            const auto f = in_flight.front(); in_flight.pop_front();
            cap_buf_free(f.buffer, f.alloc, f.map, f.size);
        }
        if (i == 119) warmed = allocations;
    }
    CHECK((allocations == warmed));
    // The byte limit can be full even below the entry limit. Adapt to a new large
    // class without raising the 768 MiB ceiling.
    reset({128,128,128,128,128,128});
    async_free = true;
    for (int i = 0; i < 16; ++i) cycle(160);
    CHECK((allocations == 1 && queued.size() == 2 && destroyed.empty()));
    // Likewise, cold large buffers must not force a fresh small allocation forever.
    reset({256,192,192,128});
    for (int i = 0; i < 16; ++i) cycle(2);
    CHECK((allocations == 1 && destroyed.size() == 1));
    // Reservations are promises to workers, not spare bytes/slots to steal.
    reset({2,2,2,2,2,2,2,2,2,2});
    cap_reserved_bytes = 128*MB; cap_prewarm_busy = 2;
    cycle(96);
    CHECK((cap_free.size() == 10 && destroyed.size() == 1));
    reset({32});
    budget = 64*MB; cap_reserved_bytes = 64*MB; cap_prewarm_busy = 1;
    cap_buf_free(next_buffer++, &allocations, &allocations, 8*MB);
    CHECK((cap_free_bytes == 32*MB && destroyed.size() == 1));
    // A speculative prewarm must not evict buffers real submissions returned.
    reset({2,2,2,2,2,2,2,2,2,2,2,2});
    cap_reserved_bytes = 128*MB; cap_prewarm_busy = 1;
    cap_buf_free(next_buffer++, &allocations, &allocations, 128*MB, true);
    CHECK((cap_free.size() == 12 && cap_free_bytes == 24*MB && destroyed.size() == 1));
    // Reject an uncacheable buffer without emptying the useful spare pool.
    reset({2,2});
    cap_buf_free(next_buffer++, &allocations, &allocations, 300*MB);
    CHECK((cap_free.size() == 2 && destroyed.size() == 1));
    shortfall = MB;
    cap_buf_free(next_buffer++, &allocations, &allocations, 64*MB);
    CHECK((cap_free.size() == 2 && destroyed.size() == 2));
    reset({2,2,2,2,2,2,2,2,2,2,2,2});
    budget = 32*MB;
    for (int i = 0; i < 16; ++i) cycle(17);
    CHECK((allocations == 1 && cap_free_bytes <= 32*MB));
    // (longshot) RX_VK_CAP_READY: 32 places for the spares under 32 MiB beside the 12 larger ones. A small return that
    // finds the small places full displaces a small spare, by the rule above among them: not the large spares, though
    // their class is the most represented of all (ten 32 MiB ones; with the returned buffer, nine of 2 MiB).
    const auto count = [](bool large) {
        return (size_t)std::count_if(cap_free.begin(), cap_free.end(), [large](const FreeBuf& f) { return (f.size >= 32*MB) == large; });
    };
    reset({32,32,32,32,32,32,32,32,32,32});
    ready = true;
    for (int i = 0; i < 32; ++i) {
        const uint64_t size = (2ull << (i % 4))*MB;   // (2, 4, 8, 16 MiB: eight of each)
        cap_free.push_back({next_buffer++, &allocations, &allocations, size});
        cap_free_bytes += size;
    }
    CHECK((cap_free_bytes == 560*MB && count(true) == 10 && count(false) == 32));
    const auto oldest_small = cap_free[10].buffer;   // (the oldest 2 MiB one)
    cap_buf_free(next_buffer++, &allocations, &allocations, 2*MB);
    CHECK((destroyed.size() == 1 && destroyed.front() == oldest_small && let_go == 1));
    CHECK((count(true) == 10 && count(false) == 32 && cap_free_bytes == 560*MB));
    for (int i = 0; i < 64; ++i) cycle(3);   // (4 MiB: taken and returned, nothing made, nothing let go)
    CHECK((allocations == 0 && destroyed.size() == 1 && count(true) == 10));
    // A large return that finds the twelve large places full displaces a large spare (the oldest of the eight 32 MiB
    // ones), not the twenty 2 MiB spares, the most represented class of all, which hold none of its places.
    reset({32,32,32,32,32,32,32,32,64,64,64,64,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2});
    ready = true;
    const auto oldest_large = cap_free.front().buffer;
    cap_buf_free(next_buffer++, &allocations, &allocations, 128*MB);
    CHECK((destroyed.size() == 1 && destroyed.front() == oldest_large && let_go == 1));
    CHECK((count(true) == 12 && count(false) == 20 && cap_free.back().size == 128*MB && cap_free_bytes == 648*MB));
    // The bytes short with places free: any spare goes, the most represented class first, as with the switch off; and
    // more than twelve of them at one return (the spares can be 44 then), each destroyed once, outside the lock.
    reset({64,64,64,64});
    ready = true;
    for (int i = 0; i < 32; ++i) {
        cap_free.push_back({next_buffer++, &allocations, &allocations, 16*MB});
        cap_free_bytes += 16*MB;
    }
    CHECK((cap_free_bytes == 768*MB));
    cap_buf_free(next_buffer++, &allocations, &allocations, 256*MB);
    CHECK((destroyed.size() == 16 && let_go == 16 && cap_free_bytes == 768*MB));
    CHECK((count(true) == 5 && count(false) == 16 && cap_free.back().size == 256*MB));
    // A returned buffer that is not kept is counted once too.
    reset({2,2});
    ready = true;
    cap_buf_free(next_buffer++, &allocations, &allocations, 300*MB);
    CHECK((cap_free.size() == 2 && destroyed.size() == 1 && let_go == 1));
}
