// Unit tests for in-flight batch flushing rules (gpu/vk/batch_inflight.h, RX_VK_BATCH_INFLIGHT).
#include "doctest.h"

#include "batch_inflight.h"

using namespace mkwvk::batch_inflight;

TEST_CASE("RX_VK_BATCH_INFLIGHT parser defaults and clamps cleanly") {
    CHECK(kDefault == 1);
    CHECK(kDeckDefault == 2);
    CHECK(parse(nullptr) == 1);
    CHECK(parse("") == 1);
    CHECK(parse("   ") == 1);
    CHECK(parse("abc") == 1);
    CHECK(parse(nullptr, kDeckDefault) == 2);
    CHECK(parse("", kDeckDefault) == 2);
    CHECK(parse("abc", kDeckDefault) == 2);
    CHECK(parse("0", kDeckDefault) == 1);
    CHECK(parse("1", kDeckDefault) == 1);
    CHECK(parse("0") == 1);
    CHECK(parse("-3") == 1);
    CHECK(parse("1") == 1);
    CHECK(parse("2") == 2);
    CHECK(parse("4") == 4);
    CHECK(parse("99") == kMax);
}

TEST_CASE("batch_inflight::should_flush keeps min_inflight batches queued") {
    CHECK(should_flush(5, 5, 1));
    CHECK_FALSE(should_flush(4, 5, 1));

    CHECK(should_flush(5, 5, 2));
    CHECK(should_flush(4, 5, 2));
    CHECK_FALSE(should_flush(3, 5, 2));

    CHECK(should_flush(3, 5, 3));
    CHECK_FALSE(should_flush(2, 5, 3));
    CHECK(should_flush(10, 5, 2));
}
