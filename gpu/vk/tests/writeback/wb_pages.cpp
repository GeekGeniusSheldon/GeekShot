// The write-back page table (vk_memory.cpp WbPages): values per page in chunks made on first use; max_in reads a range
// skipping chunks never made. Small chunks here, so their edges are easy to reach.
#include "check.h"
#include "std_all.h"
constexpr uint64_t kChunkPages = 16, kPages = 64;   // (vk_memory.cpp: 2048 of 65536)
#include "cut/wb_pages_table.inc"
;
static uint64_t range(const WbPages& t, uint64_t first, uint64_t last, bool want_ever) {
    bool ever = false;
    const uint64_t v = t.max_in(first, last, &ever);
    CHECK(ever == want_ever);
    CHECK(t.max_in(first, last, nullptr) == v);
    return v;
}

TEST_CASE("values per page, ranges over chunks never made, chunk edges and the table's end") {
    WbPages t;
    CHECK((t.empty() && t.get(5) == 0 && range(t, 0, 63, false) == 0));
    t.set(3, 7);
    CHECK((!t.empty() && t.get(3) == 7 && t.get(4) == 0));
    CHECK((range(t, 0, 63, true) == 7 && range(t, 4, 63, false) == 0 && range(t, 3, 3, true) == 7));
    t.set(40, 9);   // (chunk 2; chunk 1 never made)
    CHECK((range(t, 3, 40, true) == 9 && range(t, 4, 39, false) == 0 && range(t, 16, 47, true) == 9));
    t.set(15, 11), t.set(16, 2);
    CHECK((range(t, 15, 15, true) == 11 && range(t, 16, 16, true) == 2 && range(t, 14, 17, true) == 11));
    CHECK(range(t, 16, 39, true) == 2);
    t.set(15, 1);   // (a later value replaces the page's, lower or not)
    CHECK((t.get(15) == 1 && range(t, 15, 15, true) == 1 && range(t, 0, 63, true) == 9));
    t.set(64, 5);   // (past the table: left out)
    CHECK((t.get(64) == 0 && t.get(1000) == 0));
    t.set(63, 4);
    CHECK((range(t, 63, 1000, true) == 4 && range(t, 41, 62, false) == 0 && range(t, 41, 1000, true) == 4));
}
