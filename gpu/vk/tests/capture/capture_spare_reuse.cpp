// Capture buffers reused through cap_buf_get (vk_memory.cpp cap_buf_size and cap_buf_get, cut): the sizes classes take,
// the spares taken, and the larger classes made ahead (under 32 MB none).
#include "check.h"
#include "settings_stand_in.h"
#include "std_all.h"
using VkBuffer = unsigned;
using VmaAllocation = void*;
constexpr uint64_t MB = 1ull << 20;
std::mutex cap_free_mu;
struct FreeBuf { VkBuffer buffer; VmaAllocation alloc; void* map; uint64_t size; };
std::vector<FreeBuf> cap_free;
uint64_t cap_free_bytes;
std::vector<uint64_t> warm;
static void cap_prewarm_class(uint64_t size) { warm.push_back(size); }
static unsigned driver_allocations;
static bool refuse;
static uint64_t shortfall, budget = UINT64_MAX;
static uint64_t linux_pressure_shortfall() { return shortfall; }
static uint64_t cap_spare_max() { return budget; }
static bool env_on(const char*) { return false; }
static unsigned cap_usage() { return 1; }
// (RX_VK_CAP_READY off: these checks are the buffers as before; gpu/vk/tests/capture/capture_buffers_ready.cpp runs it on)
static bool cap_ready_on() { return false; }
static void cap_pages_touch(const void*, uint64_t) {}
static void cap_note_made(bool, uint64_t, double) {}
static void cap_note_spare_taken() {}
static bool cap_arena_on() { return false; }   // (RX_VK_CAP_ARENA_MB=0: gpu/vk/tests/capture/capture_buffers_ready.cpp runs the arena)
static void cap_arena_start() {}
static bool cap_arena_buffer(uint64_t, unsigned, VkBuffer&, VmaAllocation&, void**) { return false; }
static void cap_note_arena(bool) {}
static bool create_buffer_cached(uint64_t, unsigned, VkBuffer& b, VmaAllocation& a, void** m, bool) {
    ++driver_allocations;
    if (refuse) return false;
    b = 2; a = *m = &warm; return true;
}
#include "cut/cap_size_get.inc"

TEST_CASE("capture buffers reused through cap_buf_get, larger ones made ahead") {
    VkBuffer b = 0;
    VmaAllocation a = nullptr;
    void* m = nullptr;
    uint64_t size = 0;
    cap_free = {{1, &warm, &warm, 128*MB}};
    cap_free_bytes = 128*MB;
    CHECK((cap_buf_get(4*MB, b, a, m, size) && m));
    CHECK((size == 4*MB && cap_free_bytes == 128*MB));
    const unsigned before = driver_allocations;
    warm.clear();
    CHECK((cap_buf_get(110*MB, b, a, m, size) && b == 1 && size == 128*MB));
    CHECK((cap_free_bytes == 0 && driver_allocations == before));
    CHECK((std::count(warm.begin(), warm.end(), 128*MB) == 1));
    // If memory is tight, the exact same oversized spare remains usable.
    cap_free = {{3, &warm, &warm, 64*MB}};
    cap_free_bytes = 64*MB;
    refuse = true;
    CHECK((cap_buf_get(3*MB, b, a, m, size) && b == 3 && size == 64*MB));
    CHECK((cap_free.empty() && cap_free_bytes == 0));
    CHECK((!cap_buf_get(3*MB, b, a, m, size)));
    refuse = false;
    for (int i = 0; i < 2; ++i) {
        shortfall = i == 0 ? MB : 0;
        budget = i == 0 ? UINT64_MAX : 32*MB;
        cap_free = {{4, &warm, &warm, 32*MB}};
        cap_free_bytes = 32*MB;
        const unsigned count = driver_allocations;
        CHECK((cap_buf_get(2*MB, b, a, m, size) && b == 4 && cap_free.empty()));
        CHECK((driver_allocations == count));
    }
    // A tight spare budget should leave room for other common sizes alongside a 17-28 MiB capture.
    budget = 32*MB;
    shortfall = 0;
    for (uint64_t need : {16*MB+1, 20*MB, 20*MB+1, 24*MB, 24*MB+1, 28*MB, 28*MB+1, 32*MB}) {
        CHECK((cap_buf_get(need, b, a, m, size)));
        CHECK((size == ((need+4*MB-1)/(4*MB))*(4*MB)));
    }
    CHECK((cap_buf_size(32*MB+1) == 64*MB));
    CHECK((cap_buf_size(16*MB) == 16*MB));
    budget = UINT64_MAX;
    CHECK((cap_buf_get(16*MB+1, b, a, m, size) && size == 32*MB));
    // no spare of its class: the buffer is made at once, and one of the class made ahead for the next (the 256 MB one too)
    cap_free.clear();
    cap_free_bytes = 0;
    warm.clear();
    CHECK((cap_buf_get(200*MB, b, a, m, size) && size == 256*MB));
    CHECK((std::count(warm.begin(), warm.end(), 256*MB) == 1));
    warm.clear();
    CHECK((cap_buf_get(8*MB, b, a, m, size) && size == 8*MB && warm.empty()));   // (under 32 MB: none made ahead)
}
