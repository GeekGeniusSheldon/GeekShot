// vk_memory.cpp memory_guest_imported: which guest pages a live, retiring or evicted GPU import still holds; a freed one
// none; a large import found under a small one inside it.
#include "check.h"
#include "std_all.h"
#include "import_reach.h"

struct Pool { uint64_t lo, hi, memory; };
static std::map<uint64_t, Pool> imported;
static std::deque<decltype(imported)::node_type> retired_pools, evicted_pools;
static std::mutex pools_mu, bg_mu;
static std::map<uint64_t, uint64_t> bg_inflight;
static std::vector<std::pair<uint64_t, Pool>> bg_ready;
struct DeadImport { uint64_t lo, bytes; };
static std::deque<DeadImport> dead_imports;
static import_reach::Reach live_reach;
#include "cut/memory_guest_imported.inc"

TEST_CASE("the pages an import holds") {
    imported.emplace(0x2000, Pool{0x2000, 0x5000, 1});
    live_reach.add(0x3000);
    const auto check = [] {
        CHECK(!memory_guest_imported(0x1000, 0x2000));
        CHECK(!memory_guest_imported(0x5000, 0x6000));
        CHECK(!memory_guest_imported(0x3000, 0x3000));
        CHECK(memory_guest_imported(0x2000, 0x3000));
        CHECK(memory_guest_imported(0x4000, 0x6000));
        CHECK(memory_guest_imported(0x1000, 0x6000));
    };
    check();
    retired_pools.push_back(imported.extract(0x2000));
    check();
    evicted_pools.swap(retired_pools);
    check();
    evicted_pools.front().mapped().memory = 0;
    CHECK(!memory_guest_imported(0x2000, 0x5000));
    imported.emplace(0x100000, Pool{0x100000, 0x900000, 1});
    imported.emplace(0x200000, Pool{0x200000, 0x201000, 1});
    live_reach.add(0x800000), live_reach.add(0x1000);
    CHECK(memory_guest_imported(0x300000, 0x301000));
    CHECK(!memory_guest_imported(0x900000, 0x901000));
}

TEST_CASE("pages a pending import holds: dead, in flight or ready") {   // (was test_pending_guest_import)
    imported.clear(), retired_pools.clear(), evicted_pools.clear(), live_reach = {};
    const auto check = [] {
        CHECK(!memory_guest_imported(0x1000, 0x2000));
        CHECK(!memory_guest_imported(0x5000, 0x6000));
        CHECK(!memory_guest_imported(0x6000, 0x7000));
        CHECK(memory_guest_imported(0x2000, 0x3000));
        CHECK(memory_guest_imported(0x4000, 0x6000));
        CHECK(memory_guest_imported(0x1000, 0x6000));
    };
    SUBCASE("dead") { dead_imports.push_back({0x2000, 0x3000}); check(); dead_imports.clear(); }
    SUBCASE("in flight") { bg_inflight.emplace(0x2000, 0x5000); check(); bg_inflight.clear(); }
    SUBCASE("ready") { bg_ready.emplace_back(0x2000, Pool{0x2000, 0x5000, 1}); check(); bg_ready.clear(); }
    CHECK(!memory_guest_imported(0x2000, 0x5000));
}
