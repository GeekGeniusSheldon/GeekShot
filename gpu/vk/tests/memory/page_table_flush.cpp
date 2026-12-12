// The replay's page-table transfers (vk_memory.cpp memory_table_flush, cut): every pending run lands exactly, the newest
// winning, in ordered updates of at most 64 KB, and four overlapping mappings flush with small scratch.
#include "check.h"
#include "std_all.h"
#include <new>
#include <random>

static size_t largest;
void* operator new(size_t n) {
    largest = std::max(largest, n);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

struct TableRun { uint64_t first, count, address; };
std::vector<TableRun> table_pending;
std::mutex table_flushed_mu;
std::deque<std::vector<TableRun>> table_flushed;
bool table_defer;
using VkCommandBuffer = int;
int guest_pages_buffer = 11;
VkCommandBuffer upload_command_buffer() { return 17; }
struct GprofSpan { GprofSpan(int, const char*) {} int items = 0; uint64_t bytes = 0; };
constexpr uint64_t untouched = UINT64_MAX;
static std::vector<uint64_t> actual(180000, untouched);
static size_t last_end;
static bool updates_ok = true;

void vkCmdUpdateBuffer(int cmd, int buffer, size_t off, size_t bytes, const void* src) {
    updates_ok &= cmd == 17 && buffer == 11 && bytes > 0 && bytes <= 65536 && off % 8 == 0 && bytes % 8 == 0 && off >= last_end &&
                  off + bytes <= actual.size() * 8;
    if (!updates_ok) return;
    std::copy_n(static_cast<const uint64_t*>(src), bytes / 8, actual.begin() + off / 8);
    last_end = off + bytes;
}

#include "cut/memory_table_flush.inc"

static size_t flush(const std::vector<TableRun>& writes) {
    table_pending = writes;
    std::fill(actual.begin(), actual.end(), untouched);
    auto expected = actual;
    for (const auto& r : writes)
        for (uint64_t i = 0; i < r.count; ++i) expected[r.first + i] = r.address ? r.address + (i << 12) : 0;
    table_defer = true;
    last_end = largest = 0;
    CHECK(memory_table_flush() == !writes.empty());
    const size_t scratch = largest;
    CHECK((updates_ok && !table_defer && table_pending.empty()));
    CHECK(actual == expected);
    return scratch;
}

TEST_CASE("pending page-table runs land in order, newest last") {
    flush({});
    flush({{97000, 12, 0}, {8190, 16387, 0x101000}, {8192, 1, 0}, {8190, 2, 0}, {8193, 2, 0x800000}, {24577, 8, 0x10000}, {24577, 8, 0x20000}});
    std::mt19937 rng(7041);
    for (unsigned trial = 0; trial < 50; ++trial) {
        std::vector<TableRun> writes;
        for (unsigned i = 0; i < 128; ++i) writes.push_back({rng() % 16384, 1 + rng() % 2048, i % 5 ? uint64_t(rng()) << 12 : 0});
        flush(writes);
    }
    CHECK(flush({{100, 150000, 0x500000}, {90000, 40000, 0x800000}, {1234, 120000, 0}, {8000, 10000, 0xa00000}}) <= 128 * 1024);
}
