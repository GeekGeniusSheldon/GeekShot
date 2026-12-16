// On RADV a large dma-buf import first makes room in the system heap (vk_memory.cpp radv_import_headroom, cut): idle
// capture buffers not in VRAM let go, newest first, until the import and a submit reserve fit; nothing when it fits or unknown.
#include "check.h"
#include "source_text.h"
#include <atomic>
#include <mutex>
#include <thread>
constexpr uint64_t MB = 1ull << 20;
constexpr int VK_DRIVER_ID_MESA_RADV = 1;
struct { int driver_id = VK_DRIVER_ID_MESA_RADV; } dev;
struct FreeBuf { unsigned buffer; bool alloc; void* map; uint64_t size; uint64_t ring = UINT64_MAX; };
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
std::vector<FreeBuf> cap_free;
uint64_t cap_free_bytes, used, budget;
bool budget_known = true;
unsigned probes;
namespace rec {
inline uint64_t ring_mark() { return 0; }
struct RetiredCompleted { explicit RetiredCompleted(uint64_t) {} };
}  // namespace rec
std::vector<unsigned> destroyed;
unsigned destroys_unlocked = 0;
bool allocation_in_vram(bool device_local) { return device_local; }
void destroy_buffer(unsigned buffer, bool) {
    // cap_free_mu must NOT be held by this thread during destroy_buffer so game threads are never stalled.
    if (!cap_free_mu.owned_by_this_thread()) ++destroys_unlocked;
    destroyed.push_back(buffer);
}
void logf(const char*, ...) {}
bool system_heap_usage(uint64_t* usage, uint64_t* limit) { return ++probes, *usage = used, *limit = budget, budget_known; }
#include "cut/radv_import_headroom.inc"

TEST_CASE("room made before a large RADV import") {
    budget = 1936 * MB, used = 1000 * MB, cap_free_bytes = 448 * MB;
    cap_free = {{1, false, nullptr, 224 * MB}, {2, false, nullptr, 64 * MB}, {3, true, nullptr, 128 * MB}, {4, false, nullptr, 32 * MB}};
    radv_import_headroom(32 * MB);   // small
    dev.driver_id = 0;
    radv_import_headroom(224 * MB);   // not RADV
    CHECK((probes == 0 && destroyed.empty()));
    dev.driver_id = VK_DRIVER_ID_MESA_RADV;
    radv_import_headroom(224 * MB);   // fits
    CHECK((probes == 1 && destroyed.empty()));
    budget_known = false, used = 1934 * MB;
    radv_import_headroom(224 * MB);
    CHECK(destroyed.empty());
    budget_known = true;
    radv_import_headroom(224 * MB);
    CHECK(destroyed == std::vector<unsigned>{4, 2, 1});
    CHECK((cap_free.size() == 1 && cap_free.front().buffer == 3 && cap_free_bytes == 128 * MB));
    cap_free.push_back({5, false, nullptr, 64 * MB});   // exact room for 64 MiB and the 64 MiB reserve
    cap_free_bytes += 64 * MB, used = budget - 128 * MB;
    radv_import_headroom(64 * MB);
    CHECK((cap_free.size() == 2 && destroyed.back() == 1));
    used += MB;
    radv_import_headroom(64 * MB);
    CHECK((cap_free.size() == 1 && destroyed.back() == 5));
    CHECK(destroys_unlocked == destroyed.size());
    // Multi-batch drain (>64 stack victims): releases all required spares across batches without holding cap_free_mu.
    destroyed.clear(), destroys_unlocked = 0, cap_free.clear(), cap_free_bytes = 0;
    for (unsigned b = 1; b <= 70; b++) cap_free.push_back({b, false, nullptr, 4 * MB}), cap_free_bytes += 4 * MB;
    budget = 512 * MB, used = 500 * MB;
    radv_import_headroom(192 * MB);   // need = 500 - (512 - 256) = 244 MB -> 61..70 spares -> test >64: 260 MB
    CHECK(destroyed.size() == 61);
    CHECK(destroys_unlocked == destroyed.size());
    destroyed.clear(), destroys_unlocked = 0, cap_free.clear(), cap_free_bytes = 0;
    for (unsigned b = 1; b <= 70; b++) cap_free.push_back({b, false, nullptr, 4 * MB}), cap_free_bytes += 4 * MB;
    budget = 512 * MB, used = 520 * MB;   // need = 520 - (512 - 256) = 264 MB -> 66 spares (> 64 stack batch)
    radv_import_headroom(192 * MB);
    CHECK(destroyed.size() == 66);
    CHECK((cap_free.size() == 4 && cap_free_bytes == 16 * MB));
    CHECK(destroys_unlocked == destroyed.size());
    const std::string f = src_block(read_repo_file("gpu/vk/vk_memory.cpp"), "bool import_dma_buf(");
    CHECK(src_at(f, "radv_import_headroom(hi - lo);") < src_at(f, "!import_dma_buf_pieces("));
}
