// pool_lookup, pool_of, import_pool's guards and prefetch_chunks (vk_memory.cpp, cut) over recording stand-ins: request
// windows per RX_VK_IMPORT_CHUNK_MB, reuse, overlap retirement, range and overflow guards, import limits, and the
// prefetched first use and neighbour queueing per RX_VK_PREFETCH_CHUNKS. Each setting runs in a process of its own.
#include "self_run.h"
#include "std_all.h"
#include <condition_variable>
#include "gpu/vk/import_hold.h"
#include "gpu/vk/import_reach.h"
#include "gpu/vk/import_grow.h"   // (pool_lookup waits for a grown import under way)
using mkwvk::ImportHolds;
struct { int import_chunk_mb = 0, import_span_mb = 0; } fixture_settings;
static const auto& settings_start() {   // (the game's RX_VK_IMPORT_CHUNK_MB: the MB plus one)
    const char* e = std::getenv("RX_VK_IMPORT_CHUNK_MB");
    fixture_settings.import_chunk_mb = e ? std::atoi(e) + 1 : 0;
    return fixture_settings;
}
#define NEED(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
struct Pool { void u8_inherit(const Pool&) {}
 uint64_t lo = 0, hi = 0, range_lo = 0, range_hi = 0, address = 0; bool prefetched = false, gpu_only = false,
              gpu_written = false; uint8_t trims = 0; uint64_t trim_epoch = 0, last_value = 0,
              direct_write_value = 0, direct_write_epoch = 0; };
#include "cut/import_log_guest_pool.inc"
;
std::vector<GuestPool> guest_pools;
std::map<uint64_t, Pool> imported;
uint64_t imports_taken = 0;
enum class DemandClass : uint8_t { Gather, Uniform, Texel, Storage };   // (vk_internal.h)
#include "cut/import_table.inc"
Pool *last_pool = nullptr, *pool_cache[4096]{};
uint64_t max_import_size = 128ull << 20;
int failures = 0, imports = 0, retires = 0, bg_starts = 0;
int64_t st_bg_waits = 0, st_prefetch_used = 0, st_prefetch_sent = 0, st_prefetch_dropped = 0;
std::atomic<int64_t> st_imports_made{0}, st_imports_refused{0}, st_imports_held{0};
struct { bool external_memory_host = true; } dev;
std::mutex bg_mu;
std::condition_variable bg_done_cv, bg_cv;
std::map<uint64_t, uint64_t> bg_inflight;
uint64_t bg_current = UINT64_MAX;   // (no background import being made)
bool async_grow_on() { return true; }   // (RX_VK_ASYNC_GROW's default)
int64_t st_bg_later = 0, st_bg_wait_later = 0;   // (bg_drain's kept imports: none here, its drain is empty)
std::deque<std::pair<uint64_t, uint64_t>> bg_queue;
void bg_start() { bg_starts++; }
void logf(const char*, ...) {}
void bg_drain() {}
void guest_pages_set(uint64_t, uint64_t, uint64_t) {}
void retire_pool(std::map<uint64_t, Pool>::iterator it) {
    imported_take(it);
    last_pool = nullptr;
    std::fill(std::begin(pool_cache), std::end(pool_cache), nullptr);
    retires++;
}
enum { VK_SUCCESS = 0 };
thread_local bool import_cooling = false;
thread_local int import_result = 0;
bool import_on_hold(uint64_t, uint64_t) { return import_cooling = false; }
void import_remember_failure(uint64_t, uint64_t) {}
bool mirror_on() { return true; }
#include "cut/import_windows_guard.inc"
    p.lo = lo, p.hi = hi, imports++;
    return true;
}
// (alias isolation, memory_admit: off here, as everywhere but macOS: no guard, no segmented domain)
struct AdmissionStats { int64_t ops = 0, planned = 0, handoffs = 0, reused = 0, guarded = 0, debts_settled = 0, wait_ns = 0; };
bool alias_isolation = false, alias_dirty = false, admitting = false;
bool alias_conflict(uint64_t, uint64_t) { return false; }
thread_local const char* import_step = "";
#include "cut/import_windows_lookup.inc"

static int prefetch(int mode) {
    const uint64_t base = 0x1000000000ull, chunk = 16ull << 20;
    guest_pools.push_back({base, base + 8 * chunk});
    GuestPool::link(guest_pools);
    dev.external_memory_host = mode != 2;
    Pool seed;
    seed.lo = base + 3 * chunk, seed.hi = base + 4 * chunk, seed.prefetched = true;
    auto& ready = imported_add(Pool(seed))->second;
    NEED(pool_lookup(seed.lo + 64, 64) == &ready && !ready.prefetched && st_prefetch_used == 1 && imports == 0);
    if (mode == 1) {
        NEED(bg_queue.size() == 2 && bg_starts == 2 && st_prefetch_sent == 2);
        NEED(bg_queue[0].first == base + 4 * chunk && bg_queue[0].second == base + 5 * chunk);
        NEED(bg_queue[1].first == base + 2 * chunk && bg_queue[1].second == base + 3 * chunk);
    } else NEED(bg_queue.empty() && bg_starts == 0 && st_prefetch_sent == 0);
    NEED(pool_lookup(seed.lo + 128, 64) == &ready && st_prefetch_used == 1 && imports == 0);
    Pool plain;
    plain.lo = base + 6 * chunk, plain.hi = base + 7 * chunk;
    auto& unprefetched = imported_add(Pool(plain))->second;
    NEED(pool_lookup(plain.lo + 64, 64) == &unprefetched && !unprefetched.prefetched && st_prefetch_used == 1 && imports == 0);
    NEED(bg_starts == (mode == 1 ? 2 : 0) && st_prefetch_sent == (mode == 1 ? 2 : 0));
    auto demand = pool_lookup(base + 64, 64);
    NEED(demand && !demand->prefetched && imports == 1 && st_prefetch_used == 1);
    NEED(st_imports_made == 1 && st_imports_refused == 0 && st_imports_held == 0);
    NEED(bg_queue.size() == (mode == 1 ? 3u : 0u) && bg_starts == (mode == 1 ? 3 : 0) && st_prefetch_sent == (mode == 1 ? 3 : 0));
    NEED(bg_inflight.size() == bg_queue.size() && st_prefetch_dropped == 0 && st_bg_waits == 0);
    for (const auto& [lo, hi] : bg_queue) NEED(bg_inflight.at(lo) == hi);
    return 0;
}

static int windows() {
    const uint64_t base = 0x1000000000ull, extent = 0x99200000ull;
    guest_pools.push_back({base, base + extent});
    GuestPool::link(guest_pools);
    const auto chunk = uint64_t(std::atoi(std::getenv("RX_VK_IMPORT_CHUNK_MB"))) << 20;
    if (!chunk) {
        NEED(!pool_lookup(base + 1234, 64) && imports == 0);
        max_import_size = 4ull << 30;
        auto p = pool_lookup(base + 1234, 64);
        NEED(p && p->lo == base && p->hi == base + extent);
    } else {
        const uint64_t address = base + 1234, expected = address / chunk * chunk;
        auto p = pool_lookup(address, 64);
        NEED(p && p->lo == expected && p->hi == expected + chunk && imports == 1);
        NEED(pool_lookup(address + 100, 64) == p && imports == 1);
        p = pool_lookup(expected + 4 * chunk + 123, 64);
        NEED(p && p->lo == expected + 4 * chunk && p->hi == expected + 5 * chunk && imports == 2);
        p = pool_lookup(expected + chunk - 16, 64);
        NEED(p && p->lo == expected && p->hi == expected + 2 * chunk && retires == 1);
        if (chunk == (16ull << 20)) {   // (a game pool across a chunk's end: its first binding imports both chunks)
            const uint64_t far = base + 0x40000000ull, far2 = base + 0x50000000ull;
            guest_pools.push_back({far + chunk - 4096, far + chunk + 4096});
            guest_pools.push_back({far2 + chunk - 4096, far2 + chunk + 4096});
            GuestPool::link(guest_pools);
            p = pool_lookup(far + chunk - 64, 32);
            NEED(p && p->lo == far && p->hi == far + 2 * chunk);
            NEED(pool_lookup(far + chunk + 64, 32) == p);
            const uint64_t limit = max_import_size;   // (a spanned import that fails is made again without the span)
            max_import_size = chunk;
            p = pool_lookup(far2 + chunk - 64, 32);
            NEED(p && p->lo == far2 && p->hi == far2 + chunk);
            max_import_size = limit;
        }
    }
    const int before = imports;
    NEED(!pool_lookup(base + extent + 1, 1) && !pool_lookup(base + extent - 1, 2));
    NEED(!pool_lookup(base, UINT64_MAX) && !pool_lookup(base, 0));
    NEED(!pool_of(base, UINT64_MAX) && !pool_of(base, 0) && imports == before);
    guest_pools.push_back({UINT64_MAX - 1024, UINT64_MAX});
    GuestPool::link(guest_pools);
    if (chunk) NEED(!pool_lookup(UINT64_MAX - 16, 8) && imports == before);
    Pool rejected;
    NEED(!import_pool(base, base, rejected) && !import_pool(base + 1, base, rejected));
    NEED(!import_pool(base, base + max_import_size + 1, rejected));
    return 0;
}

static int run_case(const char* c) { return c[0] == 'w' ? windows() : prefetch(std::atoi(c + 1)); }

TEST_CASE("import windows, reuse, retirement, guards and limits, per chunk size") {
    ScopedEnv pf("RX_VK_PREFETCH_CHUNKS", "0");
    for (const char* chunk : {"16", "3", "0"}) {
        CAPTURE(chunk);
        ScopedEnv e("RX_VK_IMPORT_CHUNK_MB", chunk);
        const SelfRun r = run_self("w");
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

TEST_CASE("prefetched first use, reuse, unprefetched lookup, neighbour queueing") {
    ScopedEnv e("RX_VK_IMPORT_CHUNK_MB", "16");
    for (const char* mode : {"p1", "p0", "p2"}) {   // (on; off; on without external host memory)
        CAPTURE(mode);
        ScopedEnv pf("RX_VK_PREFETCH_CHUNKS", mode[1] == '0' ? "0" : "1");
        const SelfRun r = run_self(mode);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

LS_SELF_MAIN(run_case)
