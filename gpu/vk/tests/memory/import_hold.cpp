// A failed host-memory import is not retried until its hold expires, and the holds are capped (import_hold.h, issue 218).
#include "check.h"
#include "gpu/vk/import_hold.h"
using H = mkwvk::ImportHolds;

TEST_CASE("a failed import is held for its gap") {
    H h;
    CHECK(h.allow(1, 2, 0));
    h.deny_for(1, 2, 0);
    CHECK(!h.allow(1, 2, H::kGapMs - 1));
    CHECK(h.allow(1, 2, H::kGapMs));
    CHECK(h.allow(3, 4, 100));
    h.deny_for(1, 2, 5000);
    CHECK(!h.allow(1, 2, 5000 + H::kGapMs - 1));
}

TEST_CASE("the holds are capped, the oldest let go") {
    H h;
    for (uint64_t i = 0; i < H::kMax + 6; i++) h.deny_for(i, i + 1, 0);
    CHECK(h.rows.size() == H::kMax);
    CHECK(h.allow(0, 1, 0));
    const uint64_t newest = H::kMax + 5;
    CHECK(!h.allow(newest, newest + 1, 0));
}
