// RX_VK_PART_ADAPTIVE (part_adaptive_fast.h): the switch's parse, the part ramp (32 -> 120 -> 240 -> 512), and the lazy upload
// command buffer's state machine over a ring of slots (eager under gprof, frame overlap, the recorder thread or defer).
#include "check.h"
#include "cut/padapt_header.inc"

#include <limits>

using namespace mkwvk::part_adaptive_fast;

TEST_CASE("parse_part_adaptive_mode") {
    for (const char* v : {(const char*)nullptr, "", "   \t\r\n "}) CHECK(parse_part_adaptive_mode(v) == 5);
    for (const char* v : {"1", "on", "TRUE", "other"}) CHECK(parse_part_adaptive_mode(v) == 1);
    for (const char* v : {"0", "off", "OFF", "Off", "false", "FALSE", "no", "NO", "  0\t", "\n off ", "  False  "}) CHECK(parse_part_adaptive_mode(v) == 0);
    for (const char* v : {"2", "check", "CHECK", "Check", "  2  ", "\tcheck\n"}) CHECK(parse_part_adaptive_mode(v) == 2);
}

TEST_CASE("feedback samples once per part, grows and shrinks at different depths") {
    CHECK(parse_part_adaptive_mode("  FEEDBACK ") == 5);
    CHECK(parse_part_adaptive_mode("5") == 5);
    PartFeedback f;
    int reads = 0;
    uint64_t backlog = 2;
    auto sample = [&](uint64_t& sent, uint64_t& done) {
        ++reads;
        sent = 10 + backlog;
        done = 10;
        return true;
    };
    CHECK(f.choose(1, 0, sample) == 0);
    CHECK(f.choose(2, 1, sample) == 1);
    CHECK(reads == 0);
    CHECK(f.choose(3, 2, sample) == 1);
    backlog = 3;
    CHECK(f.choose(3, 2, sample) == 1);
    CHECK(reads == 1);
    CHECK(f.choose(4, 3, sample) == 2);
    backlog = 4;
    CHECK(f.choose(5, 4, sample) == 2);
    backlog = 5;
    CHECK(f.choose(6, 5, sample) == 3);
    backlog = 4;
    CHECK(f.choose(7, 6, sample) == 3);
    backlog = 2;
    CHECK(f.choose(8, 7, sample) == 2);
    CHECK(f.choose(11, 2, sample) == 1);
    backlog = 5;
    CHECK(f.choose(14, 2, sample) == 2);
    CHECK(f.choose(15, 3, [](uint64_t&, uint64_t& done) { done = 1; return true; }) == 1);
    CHECK(f.choose(16, 4, [](uint64_t&, uint64_t&) { return false; }) == 2);
}

TEST_CASE("part_threshold: legacy and the adaptive ramp") {
    for (int p = 0; p <= 10; ++p) {
        CAPTURE(p);
        CHECK(part_threshold(p, 32, 120, 512, false) == (p == 0 ? 32 : 120));
        CHECK(part_threshold(p, 0, 120, 512, false) == 120);
        CHECK(part_threshold(p, 32, 120, 512, true) == (p == 0 ? 32 : p == 1 ? 120 : p == 2 ? 240 : 512));
        CHECK(part_threshold(p, 0, 120, 512, true) == (p <= 1 ? 120 : p == 2 ? 240 : 512));
        CHECK(verify_part_thresholds(p, 32, 120, 512));
        CHECK(verify_part_thresholds(p, 0, 120, 512));
    }
    const int64_t custom[][2] = {{16, 300}, {32, 64}};   // (kPartFirst, kPartMin; kPartMax 512 and 64: clamped)
    const int64_t want[][4] = {{16, 300, 512, 512}, {32, 64, 64, 64}};
    for (int k = 0; k < 2; k++)
        for (int p = 0; p < 4; p++) CHECK(part_threshold(p, custom[k][0], custom[k][1], k ? 64 : 512, true) == want[k][p]);
    for (int p = 0; p < 3; p++) CHECK(verify_part_thresholds(p, 16, 300, 512));
    const int64_t max = std::numeric_limits<int64_t>::max();   // (the doubling saturates)
    CHECK(part_threshold(2, 32, max - 10, max, true) == max);
}

TEST_CASE("the lazy upload state machine over a ring of 48 slots") {
    CHECK(!lazy_upload_allowed(0, false, false, false));
    CHECK(lazy_upload_allowed(1, false, false, false));
    CHECK(lazy_upload_allowed(2, false, false, false));
    CHECK(!lazy_upload_allowed(1, true, false, false));   // (gprof)
    CHECK(!lazy_upload_allowed(1, false, true, false));   // (frame overlap)
    CHECK(!lazy_upload_allowed(1, false, false, true));   // (the recorder thread or defer)
    constexpr int kSlots = 48;
    UploadSlotState slots[kSlots]{};
    bool dirty[kSlots]{};
    int resets = 0, begins = 0, ends = 0, skips = 0;
    for (int step = 0; step < 300; ++step) {
        CAPTURE(step);
        const int idx = step % kSlots;
        UploadSlotState& st = slots[idx];
        const bool lazy = lazy_upload_allowed(step < 150 ? 1 : step < 220 ? 0 : 2, step % 29 == 0, false, step % 17 == 0);
        const BeginUploadPlan plan = plan_begin_recording(st, lazy);
        resets += plan.reset_pool, begins += plan.begin_cb;
        if (!lazy) {
            CHECK((plan.reset_pool && plan.begin_cb && st.begun && st.pool_dirty));
        } else {
            CHECK(plan.reset_pool == dirty[idx]);   // (reset iff dirty from an earlier use)
            CHECK((!plan.begin_cb && !st.begun && !st.pool_dirty));
        }
        dirty[idx] = !lazy;
        const bool has_upload = step % 3 == 0;   // (late uploads, empty parts, chunks flushed)
        size_t upload_idx = 0;
        if (has_upload) {
            begins += ensure_upload_begun(st);
            CHECK((st.begun && st.pool_dirty));
            dirty[idx] = true;
            CHECK(!ensure_upload_begun(st));
            if (step % 9 == 0) {
                ++upload_idx;
                mark_upload_begun(st);
                CHECK((st.begun && st.pool_dirty));
            }
        }
        const bool was_begun = take_upload_end(st);
        CHECK(!st.begun);
        (was_begun ? ends : skips)++;
        CHECK(verify_upload_submit(was_begun, has_upload, upload_idx));
        if (lazy) {
            CHECK(was_begun == has_upload);
            CHECK(st.pool_dirty == has_upload);
        }
    }
    CHECK(begins == ends);
    CHECK(skips > 0);
    CHECK(resets < 300);
    CHECK(!verify_upload_submit(false, true, 0));
    CHECK(!verify_upload_submit(false, false, 1));
    CHECK(verify_upload_submit(false, false, 0));
    CHECK(verify_upload_submit(true, false, 0));
}
