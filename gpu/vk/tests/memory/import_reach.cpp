// vk_memory.cpp's scans down the import table (cut) find an import above 1 GiB behind a small one (left overlapping by
// pool_lookup's merge escape), and import_reach.h's bound counts exactly the live imports. Imports are recorded ranges, no
// payload or Vulkan; each case runs in its own process (prefetch_chunks reads its switch once).
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include <array>
#include <condition_variable>
#include <regex>
#include "settings_stand_in.h"
#include "gpu/vk/import_reach.h"
#include "gpu/vk/import_hold.h"

namespace mkwvk {
static void need(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); }
}
using VmaAllocation = void*;
constexpr uint64_t GiB = 1ull << 30, MiB = 1ull << 20, base = 0x1000000000ull, chunk_bytes = 16 * MiB;
struct { VkDevice device{}; bool external_memory_host = true, index_uint8 = false; } dev;
struct Host { uint8_t* (*gpu_ptr)(uint64_t, uint64_t*); uint64_t (*gpu_guest)(uint64_t); };
static uint8_t* gpu_ptr(uint64_t, uint64_t*) { return nullptr; }
static uint64_t gpu_guest(uint64_t gpu) { return gpu; }
static Host host_value{gpu_ptr, gpu_guest}, *host = &host_value;
static void logf(const char*, ...) {}
static bool prefetch_on;
static const char* getenv(const char* n) { return prefetch_on && !std::strcmp(n, "RX_VK_PREFETCH_CHUNKS") ? "1" : nullptr; }
static int64_t import_now_ms() { return 1000; }
#include "cut/import_heat.inc"
#include "cut/import_pool_struct.inc"
;
#include "cut/import_log_guest_pool.inc"
;
struct Allocation { uint64_t lo, hi; VkDeviceMemory memory; bool live; };
static std::vector<Allocation> allocations;
static unsigned overlapping_imports;   // (imports made while a live one already held some of the same bytes)
static uint64_t next_handle = 1, reject_lo, reject_hi;
static bool import_pool(uint64_t lo, uint64_t hi, Pool& p) {
    if (lo == reject_lo && hi == reject_hi) return false;
    for (const Allocation& a : allocations) overlapping_imports += a.live && a.lo < hi && lo < a.hi;
    p.lo = lo, p.hi = hi;
    p.memory = reinterpret_cast<VkDeviceMemory>(next_handle);
    p.buffer = reinterpret_cast<VkBuffer>(next_handle);
    p.address = next_handle++ << 40;
    allocations.push_back({lo, hi, p.memory, true});
    return true;
}
static void vkFreeMemory(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks*) {
    for (Allocation& a : allocations)
        if (a.live && a.memory == memory) a.live = false;
}
static void destroy_import_buffer(VkBuffer) {}
static void guest_pages_set(uint64_t, uint64_t, uint64_t) {}
static void shadow_free(Pool&) {}
static uint64_t import_chunk() { return chunk_bytes; }
static uint64_t span_bytes;
static uint64_t import_span() { return span_bytes; }
static unsigned bg_starts;
static void bg_start() { ++bg_starts; }
static bool mem_check_on() { return false; }
static void mem_check_gpu_only(uint64_t, uint64_t) {}
static std::vector<GuestPool> guest_pools;
static std::map<uint64_t, Pool> imported;
static std::deque<std::map<uint64_t, Pool>::node_type> retired_pools, evicted_pools;
static Pool* last_pool;
static Pool* pool_cache[4096];
static std::atomic<uint64_t> pools_gen{1};
uint64_t imports_taken = 0;
static void update_bind_stamp_fast() {}
static std::mutex pools_mu, bg_mu;
static std::condition_variable bg_cv, bg_done_cv;
static std::deque<std::pair<uint64_t, uint64_t>> bg_queue;
static std::map<uint64_t, uint64_t> bg_inflight;
struct DeadImport { uint64_t lo, bytes; };
static std::deque<DeadImport> dead_imports;
static void memory_u8_writes_note(uint64_t, uint64_t) {}
static void memory_gpu_writes_note(uint64_t, uint64_t) {}
[[maybe_unused]] static int ec_kind;
static void early_in_place_write(uint64_t, uint64_t, uint64_t) {}
static std::vector<std::pair<uint64_t, Pool>> bg_ready;
static int64_t st_bg_waits, st_prefetch_sent, st_prefetch_used, st_prefetch_dropped, st_async_sent, st_async_copies;
static std::vector<Pool*> mirror_wanted, sparse_wanted;
static uint64_t mem_rec_value = 7, mirror_epoch = 10;
static int failures;
[[maybe_unused]] static std::atomic<int64_t> st_imports_made{0}, st_imports_refused{0}, st_imports_held{0};
static thread_local bool import_cooling;
static thread_local VkResult import_result = VK_SUCCESS;
static Pool* pool_lookup(uint64_t, uint64_t);
static void retire_pool(std::map<uint64_t, Pool>::iterator);
static bool alias_dirty = false;   // (alias isolation: off here)
static uint64_t alias_epoch = 0;
#include "cut/import_table.inc"
template <class P> static void destroy_import(P& p) {   // (the owner's release, as off Apple: buffer, memory, pieces)
    destroy_import_buffer(p.buffer);
    vkFreeMemory(VK_NULL_HANDLE, p.memory, nullptr);
    for (VkDeviceMemory m : p.pieces) vkFreeMemory(VK_NULL_HANDLE, m, nullptr);
}
// (alias isolation, memory_admit, SegMem: off here, as everywhere but macOS)
static bool alias_isolation = false, admitting = false;
static bool alias_conflict(uint64_t, uint64_t, VkDeviceMemory = VK_NULL_HANDLE) { return false; }
static bool seg_overlaps(uint64_t, uint64_t) { return false; }
static bool seg_straddles(uint64_t, uint64_t) { return false; }
static void seg_straddle_refused(uint64_t, uint64_t) {}
static void admission_guard(uint64_t, uint64_t) {}
#include "cut/import_scans.inc"

static void reset() {
    imported.clear(), retired_pools.clear(), evicted_pools.clear(), bg_ready.clear(), bg_queue.clear(), bg_inflight.clear();
    allocations.clear();
    overlapping_imports = bg_starts = 0;
    span_bytes = 0;
    last_pool = nullptr;
    std::fill(std::begin(pool_cache), std::end(pool_cache), nullptr);
    guest_pools = {{base, base + 8 * GiB}};
    live_reach = {};
}
static unsigned live_allocations() {
    unsigned n = 0;
    for (const Allocation& a : allocations) n += a.live;
    return n;
}
static void reach_counts_the_table() {
    import_reach::Reach r;
    for (const auto& [lo, p] : imported) r.add(p.hi - p.lo);
    need(std::equal(std::begin(r.count), std::end(r.count), std::begin(live_reach.count)) && r.top == live_reach.top,
         "live_reach does not count exactly the imports in the table");
}
// The merge escape leaves a 4 GiB import A over the 16 MiB chunk C inside it
static Pool* large_over_small() {
    reset();
    Pool* c = pool_of(base + GiB, 4096);
    need(c && c->lo == base + GiB && c->hi == base + GiB + chunk_bytes, "the first binding's chunk");
    Pool* a = pool_of(base, 4 * GiB);
    need(a && a != c && a->lo == base && a->hi == base + 4 * GiB, "a 4 GiB binding imported whole");
    need(imported.size() == 2 && overlapping_imports == 1, "the merge escape left the large import over the small one");
    reach_counts_the_table();
    return a;
}
static void put(uint64_t lo, uint64_t hi) {
    Pool p;
    need(import_pool(lo, hi, p), "fixture import");
    imported_add(std::move(p));
}

static int run_case(const char* only) {
    const std::string c = only;
    if (c == "span") {
        const uint64_t edge = base + 3 * chunk_bytes;
        for (int rejected = 0; rejected < 2; rejected++) {
            reset();
            guest_pools = {{edge - chunk_bytes, edge + chunk_bytes}};
            put(base, edge);
            span_bytes = 64 * MiB;
            if (rejected) {
                reject_lo = edge, reject_hi = edge + chunk_bytes;
                Pool* wide = pool_lookup(edge + 4096, 128);
                need(wide && wide->lo == base && wide->hi == reject_hi, "a refused narrow import retries the wider range");
                break;
            }
            Pool* next = pool_lookup(edge + 4096, 128);
            need(next && next->lo == edge && next->hi == edge + chunk_bytes, "a span reimported a live neighbour for 128 bytes");
            need(imported.size() == 2 && overlapping_imports == 0, "the neighbouring import must stay live");
            Pool* both = pool_lookup(edge - 128, 256);
            need(both && both->lo == base && both->hi == edge + chunk_bytes && imported.size() == 1,
                 "a binding across the edge merges both imports");
        }
        reject_lo = reject_hi = 0;
        reach_counts_the_table();
    } else if (c == "lookup") {
        Pool* a = large_over_small();
        const size_t before = allocations.size();
        need(pool_lookup(base + 3 * GiB, 4096) == a, "a lookup behind a small import missed the 4 GiB import covering it");
        need(allocations.size() == before && overlapping_imports == 1, "a live import above 1 GiB imported again");
        reach_counts_the_table();
    } else if (c == "query") {
        large_over_small();
        need(memory_guest_imported(base + 3 * GiB, base + 3 * GiB + 4096) == 1, "memory_guest_imported missed it");
    } else if (c == "note") {
        Pool* a = large_over_small();
        need(!a->gpu_only, "fixture: A starts with no GPU-only data");
        const uint64_t at = base + 3 * GiB;
        a->mstate = Pool::MIRROR_ON;
        memory_note_gpu_write(at, 4096);
        // The transient timeline guard is stubbed out, as after completion.
        need(a->u8_overlap(at + 128, at + 132), "a completed mirror-only write still hides guest bytes");
        need(!a->u8_overlap(at - 4, at) && !a->u8_overlap(at + 4096, at + 4100), "unrelated indices remain readable");
        Pool part;
        part.lo = at + 128, part.hi = at + 256;
        part.u8_omitted(at + 128, at + 256, {{at + 160, at + 192}});
        need(part.u8_overlap(at + 128, at + 160) && !part.u8_overlap(at + 160, at + 192) &&
             part.u8_overlap(at + 192, at + 256), "only omitted bytes stay hidden");
        part.u8_inherit(*a);
        need(part.u8_reveal(at + 160, at + 192), "a CPU overwrite releases its bytes");
        need(!part.u8_overlap(at + 160, at + 192) && part.u8_overlap(at + 159, at + 160) &&
             part.u8_overlap(at + 192, at + 193), "a partial sync preserves both neighboring hazards");
        need(!part.u8_reveal(at + 160, at + 192), "no second release");
        need(part.u8_reveal(at + 159, at + 193), "one write-back can span two hazards");
        need(part.u8_overlap(at + 128, at + 129) && !part.u8_overlap(at + 256, at + 257), "trim clips inherited writes");
        Pool replacement;
        replacement.lo = at, replacement.hi = at + 8192;
        replacement.u8_inherit(*a);
        replacement.u8_hide(at + 12, at + 16);
        replacement.u8_written_back(*a, at, at + 32);
        need(!replacement.u8_overlap(at, at + 12) && replacement.u8_overlap(at + 12, at + 16) &&
             !replacement.u8_overlap(at + 16, at + 32) && replacement.u8_overlap(at + 32, at + 33),
             "retired write-back releases only inherited bytes");
        uint8_t before[4096]{}, after[4096]{};
        after[12] = 1;
        after[13] = 2;
        after[4095] = 3;
        replacement.u8_captured(at, 2, true, before, after);
        need(replacement.u8_overlap(at, at + 4096), "protected mirror survives a capture");
        replacement.u8_captured(at, 2, false);
        need(replacement.u8_overlap(at + 32, at + 36), "a dirty page alone cannot release untouched indices");

        replacement.u8_captured(at, 2, false, before, after);
        need(!replacement.u8_overlap(at + 12, at + 14) && !replacement.u8_overlap(at + 4095, at + 4096),
             "changed bytes need no mirror bind");
        need(replacement.u8_overlap(at + 14, at + 16) && replacement.u8_overlap(at + 32, at + 36),
             "indices next to a CPU write remain hidden");
        need(a->gpu_only, "memory_note_gpu_write missed a live import above 1 GiB");
    } else if (c == "drain") {
        large_over_small();
        Pool b;
        need(import_pool(base + 3 * GiB, base + 3 * GiB + chunk_bytes, b), "fixture background import");
        b.prefetched = true;
        bg_ready.push_back({b.lo, b});
        const size_t tables = imported.size();
        bg_drain();
        need(imported.size() == tables && live_allocations() == 2, "a background import inside A was published");
        reach_counts_the_table();
    } else if (c == "background") {
        large_over_small();
        need(!import_in_background(base + 3 * GiB, 4096) && bg_queue.empty() && !bg_starts,
             "import_in_background sent bytes a live import above 1 GiB holds");
    } else if (c == "prefetch") {
        reset();
        prefetch_on = true;
        put(base + GiB, base + GiB + chunk_bytes);
        put(base, base + 4 * GiB);
        reach_counts_the_table();
        Pool* d = pool_lookup(base + 4 * GiB + 64, 64);
        need(d && d->lo == base + 4 * GiB && d->hi == base + 4 * GiB + chunk_bytes && overlapping_imports == 1,
             "the chunk above the 4 GiB import, imported on its own");
        need(bg_queue.size() == 1 && bg_queue[0].first == base + 4 * GiB + chunk_bytes && st_prefetch_sent == 1,
             "prefetch_chunks sent a chunk a live import above 1 GiB holds");
        reach_counts_the_table();
    } else if (c == "retire") {
        large_over_small();
        retire_pool(imported.find(base));
        reach_counts_the_table();
        need(imported.size() == 1 && live_reach.bound() == 32 * MiB, "the reach shrinks to the 16 MiB chunk left");
        Pool* far = pool_lookup(base + GiB + 2 * chunk_bytes, 4096);
        need(far && far->lo == base + GiB + 2 * chunk_bytes && imported.size() == 2, "a disjoint chunk after A left");
        reach_counts_the_table();
    } else {
        return 2;
    }
    return 0;
}
}  // namespace mkwvk

TEST_CASE("every scan finds the import above 1 GiB behind a small one") {
    for (const char* c : {"span", "lookup", "query", "note", "drain", "background", "prefetch", "retire"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

TEST_CASE("import_reach.h: classes, bound, the stop rule, removal of what was never added") {
    using namespace mkwvk;
    import_reach::Reach r;
    CHECK((r.bound() == 1 && import_reach::beyond(r, 0, 1)));
    r.add(4096), r.add(16 * MiB), r.add(41747087360ull);   // (a 38.9 GiB import: one device's max_import_size)
    CHECK(r.bound() == 64 * GiB);
    CHECK((!import_reach::beyond(r, base, base + 41747087360ull) && import_reach::beyond(r, base, base + 64 * GiB)));
    CHECK(!import_reach::beyond(r, base + 8, base));
    r.remove(41747087360ull);
    CHECK(r.bound() == 32 * MiB);
    r.remove(3 * GiB);
    CHECK(r.bound() == 32 * MiB);
    r.add(UINT64_MAX);
    CHECK((r.bound() == UINT64_MAX && !import_reach::beyond(r, 0, UINT64_MAX - 1)));
}

TEST_CASE("only imported_add / imported_take change the import table, and no scan stops 1 GiB below") {
    const std::string mem = read_repo_file("gpu/vk/vk_memory.cpp");
    std::string rest = mem;
    for (const char* m : {"std::map<uint64_t, Pool>::iterator imported_add(", "std::map<uint64_t, Pool>::node_type imported_take("}) {
        const std::string b = src_block(mem, m);
        rest.erase(rest.find(b), b.size());
    }
    static const std::regex change(R"(\bimported\s*(?:\.\s*(?:emplace|emplace_hint|try_emplace|insert|insert_or_assign|extract|erase|clear|merge|swap)\b|=[^=]|\[))");
    for (std::sregex_iterator m(rest.begin(), rest.end(), change), end; m != end; ++m) FAIL_CHECK("changes the table: ", m->str());
    CHECK(!std::regex_search(mem, std::regex(R"(\.hi \+ \(1ull << 30\) <)")));
}

LS_SELF_MAIN(mkwvk::run_case)
