// Capture pool enumeration, expiry and range invalidation (vk_memory.cpp refresh_pool_ranges_locked, cut): unchanged pools
// not enumerated again, a change of maps re-read, the ranges' version bumped only when they change. A process a mode.
#undef NDEBUG
#include "self_run.h"
#include "std_all.h"
#include <array>
#include <cassert>
#include <utility>
using Range = std::pair<uint64_t, uint64_t>;
static uint64_t captures_made, pool_cap_built, cap_ranges_ver = 1, expiry;
static uint32_t pool_cap_gen, generation = 1;
static unsigned scans;
static struct { bool index_uint8 = true; } dev;
static std::vector<Range> pool_cap_ranges;
static std::unordered_map<uint64_t, uint64_t> pool_first_seen;
static std::vector<Range> pools = {{0x2000, 0x1000}};
static uint64_t capture_pool_max() { return 1u << 20; }
static uint64_t eager_captures() { return expiry; }
struct Host {
    uint32_t maps_generation() { return generation; }
    int gpu_pools(uint64_t (*out)[2], int max) {
        ++scans;
        assert(pools.size() <= (unsigned)max);
        for (size_t i = 0; i < pools.size(); ++i) { out[i][0] = pools[i].first; out[i][1] = pools[i].second; }
        return (int)pools.size();
    }
} instance, *host = &instance;
#include "cut/refresh_pool_ranges.inc"
static int run_case(const char* ls_case) {
    if (std::string(ls_case) == "widen") {
        dev.index_uint8 = false;
        expiry = 64;
        pools = {{0x2000, 128ull << 20}};
        refresh_pool_ranges_locked();
        captures_made = 128;
        ++generation;
        refresh_pool_ranges_locked();
        assert(pool_cap_ranges.size() == 1 && pool_cap_ranges[0].second == 0x2000 + (128ull << 20));
        return 0;
    }
    expiry = std::string(ls_case) == "expiry" ? 64 : 0;
    refresh_pool_ranges_locked();
    assert(pool_cap_ranges.size() == 1);
    auto version = cap_ranges_ver;
    captures_made = 64;
    refresh_pool_ranges_locked();
    if (expiry) {
        assert(scans == 2 && pool_cap_ranges.empty() && cap_ranges_ver != version);
        pools.clear(); ++generation; refresh_pool_ranges_locked();
        pools.emplace_back(0x2000,0x1000); ++generation; refresh_pool_ranges_locked();
        assert(pool_cap_ranges.size() == 1);
    } else {
        if (scans != 1) { std::fprintf(stderr, "re-enumerated unchanged pools without expiry\n"); return 1; }
        assert(cap_ranges_ver == version);
        ++generation; refresh_pool_ranges_locked();
        assert(scans == 2 && cap_ranges_ver == version);
        pools.emplace_back(0x3000,0x1000); ++generation; refresh_pool_ranges_locked();
        assert(pool_cap_ranges.size() == 1 && pool_cap_ranges.front() == Range(0x2000,0x4000));
        assert(cap_ranges_ver != version);
        pools.clear(); ++generation; refresh_pool_ranges_locked();
        assert(pool_cap_ranges.empty());
    }
    return 0;
}

TEST_CASE("capture pools enumerated again only when their maps change") {
    const SelfRun r = run_self("plain");
    CAPTURE(r.out);
    CHECK(r.status == 0);
}
TEST_CASE("capture pools' ranges expire with eager captures") {
    const SelfRun r = run_self("expiry");
    CAPTURE(r.out);
    CHECK(r.status == 0);
}
TEST_CASE("widening keeps large unmirrored pools in the submit capture") {
    const SelfRun r = run_self("widen");
    CAPTURE(r.out);
    CHECK(r.status == 0);
}
LS_SELF_MAIN(run_case)
