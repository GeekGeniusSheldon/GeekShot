// A replay read reuses the last answer for its page until a stamp or a new capture (vk_memory.cpp, cut): 32 pages kept a
// thread, a page and its neighbour apart, only "in no capture" kept (no 4 KB page copies), the cache asked before pools_mu.
#include "check.h"
#include "src_rules.h"

#include <cstdint>

#include "cut/submitted_page.inc"

TEST_CASE("a page's answer is reused only for that page, generation and capture table; neighbours keep their own") {
    CHECK(submitted_page_reuse(9, 4, 7, 9, 4, 7));
    CHECK(!submitted_page_reuse(9, 4, 8, 9, 4, 7));
    CHECK(!submitted_page_reuse(9, 5, 7, 9, 4, 7));
    CHECK(!submitted_page_reuse(10, 4, 7, 9, 4, 7));
    CHECK(!submitted_page_reuse(9, 4, 7, 9, 4, 0));
    CHECK((kSubmittedPages & (kSubmittedPages - 1)) == 0);
    CHECK(sizeof(submitted_pages) <= 1024);
    for (uint64_t p = 0; p < (1u << 20); p++) {
        if (&submitted_page_for(p) == &submitted_page_for(p + 1) || &submitted_page_for(p) == &submitted_page_for(p + kSubmittedPages))
            FAIL("page ", p, " shares a slot with a neighbour or the page a slot count on");
    }
}

TEST_CASE("the cache is asked before pools_mu, the captures read under it, and every change of page state drops it") {
    const std::string src = read_repo_file("gpu/vk/vk_memory.cpp");
    const std::string unlocked = src_block(src, "int submitted_read_unlocked(");
    src_has_all(unlocked, {"submitted_page_reuse("});
    src_lacks(unlocked, {"lock_guard", "unique_lock"});
    CHECK(src_count(unlocked, "submitted_page_for(page0)") == 1);
    src_has_all(src_block(src, "int64_t submitted_read_locked("), {"page0 == page1 && from == 0"});
    for (const char* fn : {"bool memory_read_as_submitted(", "void memory_read_as_submitted_many("}) {
        CAPTURE(fn);
        src_in_order(src_block(src, fn), {"submitted_read_unlocked(", "std::lock_guard lk(pools_mu)", "submitted_read_locked("});
    }
    for (const char* fn : {"void memory_stamp(", "void memory_collect_written(", "bool take_capture("}) {
        CAPTURE(fn);
        src_has_all(src_block(src, fn), {"cap_view_bump()"});
    }
}
