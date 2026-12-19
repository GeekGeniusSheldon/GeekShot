// Unified 4-tier onscreen-first texture streaming queue (RX_VK_TEX_STREAM_QUEUE, gpu/vk/texture_stream_queue.h):
// verifies eligibility guards, P1 DemandQueue (dedup, smallest-first, removal), P2 RegisteredQueue (LIFO newest-settled,
// stale expiry, cap eviction, zero-buffer detection), and adaptive gameplay/loading budgets.
#include "check.h"
#include "gpu/vk/texture_stream_queue.h"
#include <vector>

using namespace mkwvk::texture_stream;

TEST_CASE("eligibility keeps terrain, arrays, large surfaces, and non-ASTC strictly P0 sync") {
    CHECK(eligible_small_astc(true, 512, 512, 1));
    CHECK(eligible_small_astc(true, 1024, 1024, 1));
    CHECK(eligible_small_astc(true, 2048, 512, 1));      // not >1024 both ways
    CHECK_FALSE(eligible_small_astc(true, 2048, 2048, 1)); // large surface: never deferred
    CHECK_FALSE(eligible_small_astc(true, 512, 512, 6));   // layer array / cube: never deferred
    CHECK_FALSE(eligible_small_astc(false, 512, 512, 1));  // uncompressed/LUT: never deferred
    CHECK_FALSE(eligible_small_astc(true, 0, 512, 1));

    CHECK(eligible_proactive(true, 0x10000000ull, 512, 512, 1, 128 * 1024));
    CHECK(eligible_proactive(true, 0x10000000ull, 1536, 1536, 1, 2 * 1024 * 1024)); // gameplay building/NPC <=2048, <=4 MB
    CHECK_FALSE(eligible_proactive(true, 0, 512, 512, 1, 128 * 1024));
    CHECK_FALSE(eligible_proactive(true, 1ull << 39, 512, 512, 1, 128 * 1024));   // outside low guest range
    CHECK_FALSE(eligible_proactive(true, 0x10000000ull, 4096, 1024, 1, 128 * 1024)); // >2048 dim
    CHECK_FALSE(eligible_proactive(true, 0x10000000ull, 512, 512, 1, kRegMaxBytes + 16)); // >4 MB
    CHECK_FALSE(eligible_proactive(true, 0x10000000ull, 512, 512, 1, 64));         // <256 B
}

TEST_CASE("DemandQueue deduplicates, drains smallest-first with FIFO ties, and removes freed addresses") {
    DemandQueue<int> q;
    CHECK(q.push(0x1000, 4096, 1));
    CHECK(q.push(0x2000, 1024, 2));
    CHECK(q.push(0x3000, 1024, 3));
    CHECK(q.push(0x4000, 8192, 4));
    CHECK_FALSE(q.push(0x2000, 1024, 22));   // dedup updates payload in place
    CHECK(q.size() == 4);

    CHECK(q.remove(0x4000));
    CHECK_FALSE(q.remove(0x9999));
    CHECK(q.size() == 3);

    int out = 0;
    uint64_t gpu = 0;
    CHECK(q.take_smallest(&out, &gpu));
    CHECK(gpu == 0x2000);
    CHECK(out == 22);   // smaller size, earlier seq than 0x3000
    CHECK(q.take_smallest(&out, &gpu));
    CHECK(gpu == 0x3000);
    CHECK(out == 3);
    CHECK(q.take_smallest(&out, &gpu));
    CHECK(gpu == 0x1000);
    CHECK(out == 1);
    CHECK(q.empty());
    CHECK_FALSE(q.take_smallest(&out, &gpu));
}

TEST_CASE("RegisteredQueue drains newest-settled-first (LIFO), expires stale entries, and skips zero buffers") {
    RegisteredQueue<int> q;
    q.push(0x1000, 1000, 4096, 1);
    q.push(0x2000, 1100, 4096, 2);
    q.push(0x3000, 1300, 4096, 3);

    int out = 0;
    uint64_t gpu = 0;
    // At t=1200: only 0x1000 settled (>=150 ms); 0x2000 (100 ms) and 0x3000 (future) not yet settled.
    CHECK(q.take_newest_settled(1200, &out, &gpu));
    CHECK(gpu == 0x1000);
    CHECK(out == 1);
    CHECK_FALSE(q.take_newest_settled(1200, &out, &gpu));

    // At t=1500: both 0x2000 and 0x3000 are settled -> LIFO returns newest (0x3000) first!
    CHECK(q.take_newest_settled(1500, &out, &gpu));
    CHECK(gpu == 0x3000);
    CHECK(out == 3);

    // Re-registering refreshes timestamp and keeps it alive.
    q.push(0x2000, 20000, 4096, 22);
    CHECK(q.trim(20500) == 0);
    CHECK(q.take_newest_settled(20500, &out, &gpu));
    CHECK(gpu == 0x2000);
    CHECK(out == 22);

    // Expired entries (> kRegStaleMs) are trimmed cleanly.
    q.push(0x5000, 1000, 4096, 5);
    CHECK(q.trim(1000 + kRegStaleMs + 1) == 1);
    CHECK(q.empty());

    // Regression (F1): take_newest_settled with expired entries present before or after settled candidates
    // must never read out-of-bounds after erase_at() shrinks items_.
    q.push(0x6000, 1000, 4096, 6);    // expired at now=30000
    q.push(0x6100, 29000, 4096, 61);  // settled at now=30000 (age 1000 ms)
    CHECK(q.take_newest_settled(30000, &out, &gpu));
    CHECK(gpu == 0x6100);
    CHECK(out == 61);
    CHECK(q.empty());

    // Settled -> expired -> newer settled: picks newest settled and drops expired entry.
    q.push(0x7000, 29000, 4096, 70);  // settled older
    q.push(0x7100, 1000, 4096, 71);   // expired
    q.push(0x7200, 29500, 4096, 72);  // settled newer
    CHECK(q.take_newest_settled(30000, &out, &gpu));
    CHECK(gpu == 0x7200);
    CHECK(out == 72);
    CHECK(q.size() == 1);
    CHECK(q.take_newest_settled(30000, &out, &gpu));
    CHECK(gpu == 0x7000);
    CHECK(out == 70);
    CHECK(q.empty());

    // All expired entries -> returns false and leaves queue empty without OOB.
    q.push(0x8000, 1000, 4096, 80);
    q.push(0x8100, 2000, 4096, 81);
    CHECK_FALSE(q.take_newest_settled(30000, &out, &gpu));
    CHECK(q.empty());

    // storage_looks_populated catches uninitialized all-zero buffers.
    std::vector<uint8_t> zeros(512, 0);
    CHECK_FALSE(storage_looks_populated(zeros.data(), zeros.size(), zeros.size()));
    zeros[260] = 0xAB;
    CHECK(storage_looks_populated(zeros.data(), zeros.size(), zeros.size()));
    CHECK_FALSE(storage_looks_populated(zeros.data(), 100, zeros.size()));   // truncated avail
}

TEST_CASE("adaptive budgets guarantee forward progress and yield P2 on heavy frames or pending P1") {
    CHECK(frame_work_budget_ns(2400, 0) == kGameplayBudgetNs);
    CHECK(frame_work_budget_ns(50, 0) == kLoadBudgetNs);
    CHECK(frame_work_budget_ns(2400, 7000) == 7000000);
    // Negative override_us preserves upload_budget_us == 1 (deferral explicitly disabled).
    CHECK(frame_work_budget_ns(2400, -1) == 0);
    CHECK(frame_work_budget_ns(50, -1) == 0);
    CHECK_FALSE(should_defer_onscreen(100000000, 5, frame_work_budget_ns(2400, -1)));

    // At least 1 texture ALWAYS completes per frame (made_this_frame == 0 never defers).
    CHECK_FALSE(should_defer_onscreen(10000000, 0, kGameplayBudgetNs));
    CHECK_FALSE(should_defer_onscreen(kGameplayBudgetNs - 1, 2, kGameplayBudgetNs));
    CHECK(should_defer_onscreen(kGameplayBudgetNs, 1, kGameplayBudgetNs));

    // P2 proactive scales to <=6% of frame time (250 us..1.5 ms) so 120+ fps PCs protect 1% lows while 30-45 fps
    // hardware keeps full 1.5 ms; yields on heavy frames (>= 35 ms), pending P1, or loading screens (< 200 draws).
    CHECK(proactive_budget_ns(2400, 26.5, true, 12000000) == kProactiveBudgetNs);
    CHECK(proactive_budget_ns(2400, 16.0, true, 12000000) == 960000);
    CHECK(proactive_budget_ns(2400, 8.0, true, 12000000) == 480000);
    CHECK(proactive_budget_ns(2400, 3.0, true, 12000000) == 250000);
    CHECK(proactive_budget_ns(2400, 35.0, true, 12000000) == 0);
    CHECK(proactive_budget_ns(2400, 26.5, false, 12000000) == 0);
    CHECK(proactive_budget_ns(40, 80.0, true, 12000000) == 0);

    CHECK(proactive_max_items(2400, 26.5) == kProactiveMaxPerFrame);
    CHECK(proactive_max_items(2400, 16.0) == 2);
    CHECK(proactive_max_items(2400, 8.3) == 1);
    CHECK(proactive_max_items(40, 25.0) == 64);

    CHECK(proactive_has_room(2200ull << 20, 2560ull << 20));
    CHECK_FALSE(proactive_has_room(2350ull << 20, 2560ull << 20));

    // Whitespace-trimmed RX_VK_TEX_STREAM_BUDGET_US parsing (F10): padded "0" stays Auto, off-words / < 0 disable deferral.
    CHECK(parse_budget_override_us(nullptr) == 0);
    CHECK(parse_budget_override_us("") == 0);
    CHECK(parse_budget_override_us("   \t ") == 0);
    CHECK(parse_budget_override_us("0") == 0);
    CHECK(parse_budget_override_us(" 0 ") == 0);
    CHECK(parse_budget_override_us("0\t\n") == 0);
    CHECK(parse_budget_override_us(" 4500 ") == 4500);
    CHECK(parse_budget_override_us("-1") == -1);
    CHECK(parse_budget_override_us(" -5 ") == -1);
    CHECK(parse_budget_override_us("off") == -1);
    CHECK(parse_budget_override_us(" OFF ") == -1);
    CHECK(parse_budget_override_us("false") == -1);
    CHECK(parse_budget_override_us("no") == -1);
    CHECK(parse_budget_override_us("none") == -1);
    CHECK(parse_budget_override_us(" DISABLED\n") == -1);
}
