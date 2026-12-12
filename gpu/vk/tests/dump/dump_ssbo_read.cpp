// The optional SSBO diagnostics (vk_draw.cpp, dump_ssbo_wanted) never read an unbound, null or empty guest address.
#include "check.h"
#include "std_all.h"
static unsigned calls = 0;
struct Host { bool gpu_read(uint64_t, void*, uint64_t) { ++calls; return true; } } instance;
static Host* host = &instance;
static bool sample(bool b, uint64_t addr, unsigned size) {
    std::vector<uint32_t> words(size);
    const uint64_t base = addr;
#include "cut/dump_ssbo_read.inc"
    ;
    return read;
}

TEST_CASE("unbound, null, empty and bound diagnostic reads") {
    CHECK_MESSAGE(!sample(false, 0x1001234000ull, 16), "unbound address read by dump");
    CHECK(calls == 0);
    CHECK(!sample(true, 0, 16));
    CHECK(calls == 0);
    CHECK(!sample(true, 0x1001234000ull, 0));
    CHECK(calls == 0);
    CHECK(sample(true, 0x1001234000ull, 16));
    CHECK(calls == 1);
}
