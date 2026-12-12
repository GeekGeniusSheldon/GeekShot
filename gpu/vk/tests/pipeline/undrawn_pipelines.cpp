// Pipelines made ahead of a draw that no draw takes are let go after two passes of a period, their keys left deferred
// (vk_draw.cpp pipelines_undrawn_tick_at, cut); RX_VK_UNDRAWN_RELEASE_S=0, a preparation and RX_VK_LOAD=create keep them.
// The period is read once into a static: each mode is its own process.
#include "self_run.h"
#include "std_all.h"
#include "gpu/vk/compat/longshot_env.h"
#define VK_NULL_HANDLE nullptr
using VkPipeline = void*;
using VkDevice = void*;
struct { VkDevice device = nullptr; } dev;
static std::vector<VkPipeline> destroyed;
inline void vkDestroyPipeline(VkDevice, VkPipeline pl, const void*) { destroyed.push_back(pl); }
inline void logf(const char*, ...) {}
std::mutex kept_ready_mu;
std::unordered_map<uint64_t, VkPipeline> kept_ready;
std::atomic<size_t> kept_ready_n{0};
uint64_t kept_ready_made = 0;
std::unordered_set<uint64_t> kept_released;
std::atomic<int64_t> kept_rebuilt{0}, kept_rebuilt_cold{0};
static bool load_at_create = false;
bool programs_load_at_create() { return load_at_create; }
#include "cut/undrawn_release.inc"
static int fails = 0;
#define EXPECT(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static VkPipeline h(uintptr_t n) { return reinterpret_cast<VkPipeline>(n); }
static bool gone(VkPipeline pl) { return std::count(destroyed.begin(), destroyed.end(), pl) == 1; }
static bool deferred(uint64_t key) {
    const auto it = kept_ready.find(key);
    return it != kept_ready.end() && !it->second && kept_released.count(key);
}
static void take(uint64_t key) {   // (a draw's take, as graphics_pipeline's)
    std::lock_guard lk(kept_ready_mu);
    kept_ready.erase(key);
    kept_ready_n.store(kept_ready.size(), std::memory_order_release);
}
static int run_case(const std::string& mode) {   // "release", "keeps" or "create"
    const bool keeps = mode != "release";
    load_at_create = mode == "create";
    using namespace std::chrono;
    const auto t0 = steady_clock::time_point{} + hours(1);
    const auto at = [&](int s) { for (int i = 0; i < 64; i++) pipelines_undrawn_tick_at(t0 + seconds(s)); };
    for (uint64_t k : {1, 2, 3, 5}) EXPECT(pipeline_keep_ready(k, h(k * 16)));   // (0x10 .. 0x50)
    pipeline_defer(6);
    pipeline_let_go(7);   // (made and destroyed at once by a start: deferred and let go)
    EXPECT(deferred(7));
    EXPECT(pipeline_keep_ready(8, h(0x80)));
    pipeline_let_go(8);   // (one that waits made keeps its pipeline)
    take(8);
    EXPECT(!kept_released.count(8));
    for (uint64_t k = 100; k < 400; k++) EXPECT(pipeline_keep_ready(k, h(0x1000 + k * 16)));
    at(0);
    take(1);
    at(59);
    EXPECT(destroyed.empty());
    at(60);   // (the first pass only notes what waits)
    EXPECT(destroyed.empty());
    pipeline_keep_ready(4, h(0x40));
    { std::lock_guard lk(kept_ready_mu); kept_ready[5] = h(0x51); }   // (replaced by a new handle since)
    at(119);
    EXPECT(destroyed.empty());
    at(120);
    if (keeps) {
        at(180), at(240);
        EXPECT(destroyed.empty());
        EXPECT((!deferred(2) && !deferred(3)));
        return fails;
    }
    EXPECT((gone(h(0x20)) && gone(h(0x30)) && deferred(2) && deferred(3)));
    for (uint64_t k = 100; k < 400; k++) EXPECT((gone(h(0x1000 + k * 16)) && deferred(k)));
    EXPECT((!gone(h(0x10)) && !gone(h(0x40)) && !gone(h(0x50)) && !gone(h(0x51))));
    EXPECT((!deferred(4) && !deferred(5) && !kept_released.count(6) && deferred(7)));
    EXPECT(destroyed.size() == 302);
    at(180);   // (the one kept since the first pass and the replaced one have now waited a whole period)
    EXPECT((gone(h(0x40)) && deferred(4) && gone(h(0x51)) && deferred(5)));
    const int64_t scans = undrawn.scans;
    at(240);
    EXPECT(destroyed.size() == 304);   // (each destroyed once)
    at(300);   // (nothing waits, nothing kept since: no scan)
    EXPECT(undrawn.scans == scans);
    EXPECT(pipeline_keep_ready(2, h(0x21)));
    at(360);   // (one kept since: scanned again, let go at the pass after)
    EXPECT((undrawn.scans == scans + 1 && !gone(h(0x21))));
    at(420);
    EXPECT((gone(h(0x21)) && deferred(2) && destroyed.size() == 305));
    return fails;
}

TEST_CASE("undrawn pipelines are let go after two passes, unless kept for the session") {
    ScopedEnv a("RX_VK_UNDRAWN_RELEASE_S", nullptr), b("LONGSHOT_PREPARE_ONLY", nullptr);
    CHECK(run_self("release").status == 0);
    CHECK(run_self("create").status == 0);
    { ScopedEnv e("LONGSHOT_PREPARE_ONLY", "1"); CHECK(run_self("keeps").status == 0); }
    { ScopedEnv e("RX_VK_UNDRAWN_RELEASE_S", "0"); CHECK(run_self("keeps").status == 0); }
}
LS_SELF_MAIN(run_case)
