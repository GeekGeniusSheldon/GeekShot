// vk_memory.cpp's pool table (GuestPool, memory_sync, game_pool_of, gpu_pool_piece over a stand-in host): pools nested,
// overlapping, the same start, chains, staircases, 9000 of them; every page and range around them finds the last pool
// holding it (by start, then end), and none where none does. A case a process.
#include "std_all.h"
#include <array>
#include "self_run.h"
#include "source_text.h"
#include "gpu/vk/page_table_census.h"

namespace mkwvk {
// (stand-ins: no log, a plain mutex, a host that lists the pools a case gives it)
using SrwMutex = std::mutex;
enum LogLevel : int { log_error, log_warn, log_info, log_debug, log_trace };
static void logf(const char* fmt, ...) { (void)fmt; }
static void logf_at(LogLevel level, const char* fmt, ...) { (void)level, (void)fmt; }
struct Pool { uint64_t lo = 0, hi = 0; };
struct FakeHost {
    uint32_t gen = 1;
    std::vector<std::array<uint64_t, 2>> pools;   // {start, size}
    uint32_t maps_generation() { return gen; }
    int gpu_pools(uint64_t (*out)[2], int max) {
        int n = 0;
        for (const auto& p : pools) {
            if (n == max) break;
            out[n][0] = p[0], out[n][1] = p[1], n++;
        }
        return n;
    }
    uint8_t* gpu_ptr(uint64_t, uint64_t* avail) { *avail = 0; return nullptr; }
    uint64_t gpu_guest(uint64_t gpu) { return gpu; }
};
FakeHost fake_host;
FakeHost* host = &fake_host;

#include "cut/memory_guest_pool.inc"
;

std::vector<GuestPool> guest_pools;
std::atomic<uint64_t> guest_pools_gen{1};
Pool* last_pool = nullptr;
Pool* pool_cache[4096];
SrwMutex pools_mu;
uint32_t generation = ~0u;
uint64_t align = 4096;
std::mutex page_census_mu;
PageTableCensus page_census;

#include "cut/memory_pools_sync.inc"
} // namespace mkwvk

using namespace mkwvk;

static constexpr uint64_t A = 0x1000000000ull, KB = 1024, MB = 1024 * 1024;
static int failures;
using Span = std::array<uint64_t, 2>;   // [lo, hi)

// The pool a lookup must find for [a, a + n): of the pools holding it, the last one in the table's order (by lo, then hi), as
// the last pool starting at or below a is what every lookup took when it held the address; -1 when none holds it
static long expected(const std::vector<Span>& want, uint64_t a, uint64_t n) {
    long best = -1;
    for (size_t i = 0; i < want.size(); i++)
        if (want[i][0] <= a && want[i][1] > a && want[i][1] - a >= n && (best < 0 || want[i] > want[(size_t)best])) best = (long)i;
    return best;
}

static void run(const char* name, std::vector<Span> pools, uint64_t pool_align = 4096) {
    align = pool_align;
    fake_host.pools = pools;
    fake_host.gen++;
    memory_sync();
    std::vector<Span> want;   // (the host's pools aligned as memory_sync aligns them)
    uint64_t low = UINT64_MAX, high = 0;
    for (const auto& p : pools) {
        const uint64_t lo = p[0] & ~(align - 1), hi = (p[0] + p[1] + align - 1) & ~(align - 1);
        want.push_back({lo, hi});
        low = std::min(low, lo), high = std::max(high, hi);
    }
    if (guest_pools.size() != want.size()) {
        failures++;
        std::printf("FAIL %s: the host listed %zu pools, the table has %zu\n", name, want.size(), guest_pools.size());
        return;
    }
    if (want.size() > 64) return;   // (a long table: its count is the check)
    // (named, two of each: an address in a pool that finds none, one in none that finds one, and one that finds another pool
    // than the last one starting at or below it that holds it)
    int named[3] = {};
    static const char* const kinds[3] = {"finds no pool", "finds a pool", "finds another pool than the last one holding it"};
    for (uint64_t a = low - 8 * KB; a < high + 8 * KB; a += 4 * KB) {
        for (const uint64_t at : {a, a + 4 * KB - 1}) {
            const long e = expected(want, at, 1);
            bool in_pool = false;
            const uint64_t piece = gpu_pool_piece(at, 1ull << 40, in_pool);
            uint64_t lo = 0, hi = 0;
            bool found;
            {
                std::lock_guard lk(pools_mu);
                found = game_pool_of(at, lo, hi);
            }
            int kind = -1;
            if (e >= 0 && (!in_pool || !found)) kind = 0;
            else if (e < 0 && (in_pool || found)) kind = 1;
            else if (e >= 0 && (lo != want[(size_t)e][0] || hi != want[(size_t)e][1] || piece != hi - at)) kind = 2;
            if (kind < 0) continue;
            failures++;
            if (named[kind]++ < 2)
                std::printf("FAIL %s: %#llx, %sin a pool, %s: gpu_pool_piece says %s (%#llx bytes on), game_pool_of %s [%#llx, %#llx)\n",
                            name, (unsigned long long)at, e >= 0 ? "" : "not ", kinds[kind], in_pool ? "in one" : "in none",
                            (unsigned long long)piece, found ? "found" : "found none", (unsigned long long)lo, (unsigned long long)hi);
        }
    }
    // (each pool's link: the last pool before it in the table whose end is past its start, so a lookup skips every pool
    // between, all ending before that start, in one step)
    for (size_t i = 0; i < guest_pools.size(); i++) {
        uint32_t want_outer = GuestPool::kNone;
        for (size_t j = 0; j < i; j++)
            if (guest_pools[j].hi > guest_pools[i].lo) want_outer = (uint32_t)j;
        if (guest_pools[i].outer != want_outer && failures++ < 2)
            std::printf("FAIL %s: pool %zu [%#llx, %#llx) is linked to %u, not %u\n", name, i, (unsigned long long)guest_pools[i].lo,
                        (unsigned long long)guest_pools[i].hi, (unsigned)guest_pools[i].outer, (unsigned)want_outer);
        // (and its reach: the furthest end on its chain, where a lookup stops once its address is past it)
        uint64_t want_reach = 0;
        for (uint32_t j = (uint32_t)i; j != GuestPool::kNone; j = guest_pools[j].outer) want_reach = std::max(want_reach, guest_pools[j].hi);
        if (guest_pools[i].reach != want_reach && failures++ < 2)
            std::printf("FAIL %s: pool %zu reaches %#llx, not %#llx\n", name, i, (unsigned long long)guest_pools[i].reach,
                        (unsigned long long)want_reach);
    }
    // (the same rule for ranges, which pool_lookup, import_in_background and memory_note_texture_upload ask: a binding from inside
    // a short pool past its end, into the long one around it, is held by the long one)
    int ranges_named = 0;
    for (uint64_t a = low - 8 * KB; a < high + 8 * KB; a += 4 * KB) {
        for (const uint64_t n : {uint64_t{1}, 4 * KB, 60 * KB, 64 * KB, 68 * KB, MB, 3 * MB, 16 * MB}) {
            const long e = expected(want, a, n);
            long got;
            bool over;
            {
                std::lock_guard lk(pools_mu);
                got = GuestPool::holding(guest_pools, a, n);
                over = GuestPool::overlapping(guest_pools, a, a + n);
            }
            bool overlaps = false;
            for (const auto& w : want) overlaps |= w[0] < a + n && w[1] > a;
            const bool right = (e < 0) == (got < 0) && over == overlaps &&
                               (e < 0 || (guest_pools[(size_t)got].lo == want[(size_t)e][0] && guest_pools[(size_t)got].hi == want[(size_t)e][1]));
            if (right) continue;
            failures++;
            if (ranges_named++ < 3)
                std::printf("FAIL %s: [%#llx, +%#llx) is %sheld (GuestPool::holding: %ld) and %soverlapped (overlapping: %d)\n", name,
                            (unsigned long long)a, (unsigned long long)n, e >= 0 ? "" : "not ", got, overlaps ? "" : "not ", (int)over);
        }
    }
}

static int run_case(const char* name) {
    const std::string c = name;
    if (c == "disjoint") run("disjoint", {{A, MB}, {A + 2 * MB, MB}, {A + 8 * MB, 64 * KB}});
    else if (c == "adjacent") run("adjacent", {{A, MB}, {A + MB, MB}});
    else if (c == "nested") run("nested", {{A, 16 * MB}, {A + 4 * MB, 64 * KB}});
    else if (c == "nested-many") run("nested-many", {{A, 16 * MB}, {A + MB, 64 * KB}, {A + 2 * MB, 64 * KB}, {A + 2 * MB + 32 * KB, 64 * KB},
                                                     {A + 3 * MB, MB}, {A + 3 * MB + 256 * KB, 64 * KB}, {A + 15 * MB, 2 * MB}});
    else if (c == "same-start") run("same-start", {{A, MB}, {A, 64 * KB}, {A + 2 * MB, MB}});   // (the longer one listed first)
    else if (c == "overlap") run("overlap", {{A + MB, 2 * MB}, {A, 2 * MB}});
    else if (c == "chain") run("chain", {{A, 2 * MB}, {A + MB, 2 * MB}, {A + 2 * MB + 512 * KB, 2 * MB}, {A + 4 * MB + 64 * KB, 64 * KB}, {A + 6 * MB, MB}});
    else if (c == "duplicate") run("duplicate", {{A, MB}, {A, MB}, {A + 512 * KB, 64 * KB}});
    else if (c == "aligned") run("aligned", {{A + 4 * KB, 8 * KB}, {A + 60 * KB, 8 * KB}, {A + 200 * KB, 4 * KB}}, 64 * KB);
    else if (c == "staircase" || c == "staircase-over") {   // (each linked to the one before: a long chain, ends rising)
        std::vector<Span> stairs;
        if (c == "staircase-over") stairs.push_back({A - 64 * KB, 8 * MB});   // (under them all, reaching past them)
        for (uint64_t i = 0; i < 40; i++) stairs.push_back({A + i * 64 * KB, 128 * KB});
        run(c.c_str(), stairs);
    } else if (c == "cap") {   // (more pools than the first list holds: the highest ones were left out)
        std::vector<Span> many;
        for (uint64_t i = 0; i < 9000; i++) many.push_back({A + i * 128 * KB, 64 * KB});
        run("cap", many);
    } else {
        std::printf("no case %s\n", c.c_str());
        return 2;
    }
    return failures ? 1 : 0;
}

TEST_CASE("every address and range in a pool finds the pool that holds it") {
    for (const char* c : {"disjoint", "adjacent", "nested", "nested-many", "same-start", "overlap", "chain", "duplicate", "aligned",
                          "staircase", "staircase-over", "cap"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

TEST_CASE("every lookup of the table takes its pool by GuestPool's rule; the readers ask again for a longer list") {
    const std::string memory = read_repo_file("gpu/vk/vk_memory.cpp");
    const std::pair<const char*, const char*> readers[] = {
        {"Pool* pool_lookup(uint64_t guest, uint64_t size) {", "GuestPool::holding(guest_pools, guest, size)"},
        {"bool import_in_background(", "GuestPool::holding(guest_pools, guest, size)"},
        {"void memory_note_texture_upload(", "GuestPool::holding(guest_pools, guest, size)"},
        {"void prefetch_chunks(", "GuestPool::overlapping(guest_pools, a, b)"},
        {"static bool game_pool_of(", "GuestPool::holding(guest_pools, gpu, 1)"},
        {"uint64_t gpu_pool_piece(", "GuestPool::holding(guest_pools, guest, 1)"}};
    for (const auto& [fn, rule] : readers) CHECK_MESSAGE(src_has(src_block(memory, fn), rule), fn);
    for (const char* fn : {"void memory_sync() {", "void refresh_pool_ranges_locked() {"})
        for (const char* grow : {"== (int)list.size())", "list.resize(list.size() * 2)"}) CHECK_MESSAGE(src_has(src_block(memory, fn), grow), fn);
}

LS_SELF_MAIN(run_case)
