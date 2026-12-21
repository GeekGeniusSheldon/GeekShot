// The replay's page-table transfers (vk_memory.cpp memory_table_flush, cut): every pending run lands exactly, the newest
// winning, in ordered updates of at most 64 KB, and four overlapping mappings flush with small scratch. The table's host
// copy (entries_put, table_put) gets the same entries, and is given up when a write into the table crosses a transfer the GPU
// has not made yet, or when more transfers are held than are ever in flight.
#include "check.h"
#include "source_text.h"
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
struct TableFlushed { uint64_t value; std::vector<TableRun> runs; };
std::deque<TableFlushed> table_flushed;
uint64_t mem_rec_value = 1, mem_completed = 0;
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

static std::vector<uint64_t> host_copy(180000, untouched), table(180000, untouched);
uint64_t* guest_pages = table.data();
uint64_t* guest_pages_cpu = host_copy.data();
std::atomic<bool> table_copy_on{true};
static int logged;
static void logf(const char*, ...) { logged++; }

#include "cut/memory_table_flush.inc"

static size_t flush(const std::vector<TableRun>& writes) {
    table_pending = writes;
    std::fill(actual.begin(), actual.end(), untouched);
    std::fill(host_copy.begin(), host_copy.end(), untouched);
    auto expected = actual;
    for (const auto& r : writes)
        for (uint64_t i = 0; i < r.count; ++i) expected[r.first + i] = r.address ? r.address + (i << 12) : 0;
    table_defer = true;
    last_end = largest = 0;
    CHECK(memory_table_flush() == !writes.empty());
    const size_t scratch = largest;
    CHECK((updates_ok && !table_defer && table_pending.empty()));
    CHECK(actual == expected);
    CHECK(host_copy == expected);   // (its host copy the same, the newest run winning)
    return scratch;
}

TEST_CASE("a write into the table gives the host copy up only where it crosses a transfer") {
    table_flushed.clear();
    flush({{1000, 10, 0x400000}});
    table_put(2000, 4, 0x900000);   // (beside it: the table and its copy)
    CHECK((table_copy_on && table[2003] == 0x903000 && host_copy[2003] == 0x903000 && logged == 0));
    table_put(1009, 2, 0x700000);   // (over its last entry: which lands last is the GPU's timing)
    CHECK((!table_copy_on && table[1009] == 0x700000 && logged == 1));
    table_put(1009, 2, 0);   // (once off, off: the table alone, nothing logged again)
    CHECK((!table_copy_on && table[1010] == 0 && host_copy[1010] == untouched && logged == 1));
    table_copy_on = true;
    table_flushed.clear();
}

TEST_CASE("a transfer stays in the crossing check until the GPU has made it, and only until then") {
    table_flushed.clear();
    logged = 0;
    mem_completed = 0;
    mem_rec_value = 1;
    flush({{1000, 10, 0x400000}});
    for (mem_rec_value = 2; mem_rec_value <= 49; mem_rec_value++) flush({{3000 + mem_rec_value, 1, 0x600000}});   // (the replay's 48 slots)
    table_put(1009, 1, 0x700000);   // (over the first one's last entry, 48 submissions later, none done on the GPU)
    CHECK((!table_copy_on && logged == 1));
    table_copy_on = true;
    mem_completed = 1;   // (the GPU has made the first one: its entries are the table's)
    flush({});
    table_put(1009, 1, 0x700000);
    CHECK((table_copy_on && host_copy[1009] == 0x700000 && logged == 1));
    mem_completed = 49;
    flush({});
    CHECK(table_flushed.empty());
    table_flushed.clear();
    logged = 0;
    mem_completed = 0, mem_rec_value = 1;
}

TEST_CASE("more transfers held than are ever in flight give the host copy up") {   // (the GPU's progress not seen)
    table_flushed.clear();
    logged = 0;
    for (mem_rec_value = 1; mem_rec_value <= 64; mem_rec_value++) flush({{5000 + mem_rec_value, 1, 0x600000}});
    CHECK((table_copy_on && logged == 0 && table_flushed.size() == 64));
    flush({{5100, 1, 0x600000}});
    CHECK((!table_copy_on && logged == 1 && table_flushed.size() == 64));
    table_copy_on = true;
    table_flushed.clear();
    logged = 0;
    mem_rec_value = 1;
}

TEST_CASE("the table's writes and its cover go through the host copy") {   // (what this cut leaves out)
    const std::string src = read_repo_file("gpu/vk/vk_memory.cpp");
    CHECK_MESSAGE(src_has(src_block(src, "void guest_pages_set("), "table_put(first, count, at);\n        table_mark_changed(first, count);"),
         "guest_pages_set writes the table without its host copy, or marks the change before the write a cover may then miss");
    CHECK_MESSAGE(src_has(src_block(src, "void memory_table_begin("), "table_put(r.first, r.count, r.address);"),
         "a recording's leftover runs are written without the host copy");
    const std::string cover = src_block(src, "TableCover memory_table_cover(");
    const std::string mark = src_block(src, "void table_mark_changed(");
    CHECK_MESSAGE((src_has(mark, "table_marking.fetch_add(1);\n    const uint32_t g = table_generation.fetch_add(1) + 1;") &&
                   src_has(mark, "table_changed_16m[r].store(g, std::memory_order_relaxed);\n    table_marking.fetch_sub(1);")),
                  "a change's generation counted outside its marks being stored: a cover could remember a binding past pieces not yet marked");
    CHECK_MESSAGE(src_has(cover, "const uint32_t counted = table_generation.load();\n    const uint32_t now = table_marking.load() ? 0 : counted;"),
                  "the cover remembers a binding at a generation whose marks may not be stored yet");
    CHECK_MESSAGE(src_has(cover, "lk.lock();\n            copy = table_copy_on.load("), "the cover reads the copy, or asks whether it is on, without its writers' lock");
    CHECK_MESSAGE(src_has(cover, "if (lk.owns_lock()) lk.unlock();\n    if (c.outside) {"), "the cover keeps the copy's lock into pools_mu");
    CHECK_MESSAGE(src_has(cover, "if (!copy)\n                for (const TableFlushed& f : table_flushed)"), "the cover lays the flushed runs over the copy, which has them, or not over the table");
    CHECK_MESSAGE(src_has(cover, "page_table_cover(copy ? guest_pages_cpu : guest_pages,"), "the cover does not read the copy it asked for");
    CHECK_MESSAGE(src_has(src_block(src, "uint64_t memory_guest_pages("), "table_copy_on = guest_pages_cpu != nullptr;"), "the copy is never turned on");
}

TEST_CASE("pending page-table runs land in order, newest last") {
    table_flushed.clear();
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
