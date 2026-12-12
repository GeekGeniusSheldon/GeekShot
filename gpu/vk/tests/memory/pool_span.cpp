// A repeated pool-start/end lookup in the same guest pool skips the pool lock (vk_memory.cpp guest_span_covers, cut): the
// locked lookup was ~8% of replay time. A span is reused only inside its generation.
#include "check.h"
#include "source_text.h"
#include "cut/guest_span_covers.inc"

TEST_CASE("a pool span is reused only inside its generation") {
    CHECK(guest_span_covers(150, 100, 200, 4, 4));
    CHECK(guest_span_covers(100, 100, 200, 4, 4));
    CHECK(!guest_span_covers(200, 100, 200, 4, 4));
    CHECK(!guest_span_covers(150, 100, 200, 4, 5));
    CHECK(!guest_span_covers(150, 200, 100, 4, 4));
    CHECK(!guest_span_covers(150, 100, 100, 1, 1));
}

TEST_CASE("the lookups ask the span cache before the lock; a refresh drops it") {
    const std::string src = read_repo_file("gpu/vk/vk_memory.cpp");
    for (const char* fn : {"uint64_t gpu_pool_end(", "uint64_t gpu_pool_start("}) {
        const std::string body = src_block(src, fn);
        CHECK_MESSAGE(src_at(body, "guest_span_cached(") < src_at(body, "std::lock_guard lk(pools_mu);"), fn);
    }
    const std::string sync = src_block(src, "void memory_sync(");
    CHECK(sync.substr(src_at(sync, "guest_pools.swap(next);"), 200).find("guest_pools_gen") != std::string::npos);
}
