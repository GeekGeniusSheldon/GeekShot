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
#include "gpu/vk/import_grow.h"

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
static std::vector<std::array<uint64_t, 3>> table_sets;   // (guest_pages_set calls: lo, hi, address)
static void guest_pages_set(uint64_t lo, uint64_t hi, uint64_t address) { table_sets.push_back({lo, hi, address}); }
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
static uint64_t mem_rec_value = 7, mem_completed = 6, mirror_epoch = 10;
static int64_t st_async_bytes, st_async_reused, st_async_late, st_async_unread;   // (async_copy_binding's, in the log line)
static int64_t st_bg_grow_sent, st_bg_grown, st_bg_grow_refused[import_grow::kWhys];   // (import_grow.h's, in the same line)
static uint64_t bg_current = UINT64_MAX;   // (the background's import being made: none here, no thread)
static int grow_env = -1;   // (RX_VK_ASYNC_GROW as a case sets it; -1 unset. Read once, by async_grow_on)
static int env_on_or(const char* name, int def) { return grow_env >= 0 && !std::strcmp(name, "RX_VK_ASYNC_GROW") ? grow_env : def; }
static bool async_copy_late(uint64_t, uint64_t) { return false; }   // (no write-back or late capture here: async_copy.cpp)
static ImportHolds import_holds;   // (ranges the driver refused not long ago; the clock is import_now_ms's)
static ImportHolds grow_holds;     // (grown ranges whose new mirror the driver refused: bg_drain)
static std::mutex import_holds_mu;
static void import_remember_failure(uint64_t lo, uint64_t hi) { import_holds.deny_for(lo, hi, import_now_ms()); }   // (off Apple, as vk_memory.cpp's)
// (bg_drain over a mirror: a recording open, gpu_buffer_bind's lookups; mirror_fits asked before anything is retired, as the
// budget answers it; the new mirror's buffer allocated before anything is retired (create_device_buffer: refused by the driver
// when driver_room is off), then mirror_make given it; the mirrored ranges published)
static bool mirror_upload, drain_may_mirror, mirror_room = true, driver_room = true;
static int mirrors_made, cap_publishes, fits_asked, buffers_made, buffers_destroyed;
static bool mirror_on() { return true; }
static bool mirror_fits(uint64_t, uint64_t, uint64_t) { return ++fits_asked, mirror_room; }
static VkBufferUsageFlags pool_usage() { return 0; }
static bool create_device_buffer(uint64_t, VkBufferUsageFlags, VkBuffer& b, VmaAllocation& a) {
    if (!driver_room) return false;
    ++buffers_made;
    b = reinterpret_cast<VkBuffer>(uintptr_t(0x7000 + buffers_made)), a = nullptr;
    return true;
}
static void destroy_buffer(VkBuffer, VmaAllocation) { ++buffers_destroyed; }
static bool mirror_make(Pool& p, VkBuffer made = VK_NULL_HANDLE, VmaAllocation = nullptr) {
    ++mirrors_made;
    p.mstate = mirror_room ? Pool::MIRROR_ON : Pool::MIRROR_NONE;
    if (mirror_room) p.mirror = made;
    return mirror_room;
}
static void publish_cap_ranges() { ++cap_publishes; }
static int64_t st_bg_mirrored, st_bg_mirror_refused, st_bg_mirror_failed, st_bg_later, st_bg_wait_later;
// (alias isolation, memory_admit, SegMem: off here, as everywhere but macOS; grow-alias turns the first on)
static bool alias_isolation = false, admitting = false;
#include "cut/import_grow_on.inc"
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
static bool alias_conflict(uint64_t, uint64_t, VkDeviceMemory = VK_NULL_HANDLE) { return false; }
static bool seg_overlaps(uint64_t, uint64_t) { return false; }
static bool seg_straddles(uint64_t, uint64_t) { return false; }
static void seg_straddle_refused(uint64_t, uint64_t) {}
static void admission_guard(uint64_t, uint64_t) {}
#include "cut/import_scans.inc"

static void reset() {
    imported.clear(), retired_pools.clear(), evicted_pools.clear(), bg_ready.clear(), bg_queue.clear(), bg_inflight.clear();
    allocations.clear(), table_sets.clear(), mirror_wanted.clear();
    mirror_upload = drain_may_mirror = false, mirror_room = driver_room = true;
    mirrors_made = cap_publishes = fits_asked = buffers_made = buffers_destroyed = 0;
    st_bg_mirror_refused = st_bg_mirror_failed = 0;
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
    } else if (c == "takein" || c == "takein-written" || c == "takein-off" || c == "takein-wanted") {
        // A grown import drained over two live ones it holds whole (import_in_background grew a binding's chunks over them):
        // both taken in and retired, the table disjoint and its reach counted, the page table at the new import, and it is as
        // recently bound as they were (not idle at once: imports_give_back) and as written in place. One whose mirror is wanted
        // (none made: the table at guest memory already): taken in anywhere, the new pool's wanted in its place. Dropped, both
        // left as they are: one the GPU wrote through its mirror since the range was sent, or RX_VK_ASYNC_GROW=0 (only the import
        // at its own start, as before growth)
        const bool written = c == "takein-written", off = c == "takein-off", wanted = c == "takein-wanted";
        if (off) grow_env = 0;
        reset();
        put(base, base + chunk_bytes);
        put(base + chunk_bytes, base + 2 * chunk_bytes);
        imported.find(base)->second.last_value = 5;
        imported.find(base + chunk_bytes)->second.last_value = 6;
        imported.find(base + chunk_bytes)->second.direct_write_value = 4;
        imported.find(base + chunk_bytes)->second.direct_write_epoch = 9;
        imported.find(base + chunk_bytes)->second.gpu_written = written;
        if (wanted) {
            Pool& w = imported.find(base + chunk_bytes)->second;
            w.mstate = Pool::MIRROR_WANTED;
            mirror_wanted.push_back(&w);
        }
        Pool b;
        need(import_pool(base, base + 3 * chunk_bytes, b), "fixture background import");
        b.prefetched = true;
        bg_ready.push_back({b.lo, b});
        const int64_t dropped = st_prefetch_dropped;
        bg_drain();
        reach_counts_the_table();
        if (written || off) {
            need(imported.size() == 2 && retired_pools.empty() && live_allocations() == 2 && st_prefetch_dropped == dropped + 1,
                  written ? "a grown import over one the GPU wrote through its mirror was taken in (the copy served meanwhile "
                            "missed its bytes, and its mirror's wait to be inherited may end before the new pool is bound)"
                          : "with RX_VK_ASYNC_GROW=0 a background import took in one past its own start");
        } else {
            need(imported.size() == 1 && retired_pools.size() == 2, "the grown import did not take in the two it holds");
            const Pool& p = imported.begin()->second;
            need(p.lo == base && p.hi == base + 3 * chunk_bytes, "the grown import's range");
            need(p.last_value == 6, "the grown import is idle at once: the pools it took in were bound at 5 and 6");
            need(p.direct_write_value == 4, "the grown import forgot the GPU's write in place in a pool it took in");
            need(p.direct_write_epoch == 9, "the grown import forgot the mirror epoch of a write in place in a pool it took in "
                                             "(mirror_make would build a mirror from guest memory that write has yet to reach)");
            need(!table_sets.empty() && table_sets.back()[0] == base && table_sets.back()[1] == base + 3 * chunk_bytes &&
                      table_sets.back()[2] == p.address, "the page table does not point at the grown import");
            need(!mirrors_made, "the drain made a mirror where none was made before");
            if (wanted)
                need(p.mstate == Pool::MIRROR_WANTED && mirror_wanted.size() == 1 && mirror_wanted[0] == &p,
                      "a grown import over one whose mirror was wanted is not wanted in its place: the range stays in system "
                      "memory where it was to get its mirror at the next submission");
            else
                need(p.mstate == Pool::MIRROR_NONE && mirror_wanted.empty(), "a grown import over none mirrored is wanted");
        }
    } else if (c == "takein-mirrored" || c == "takein-mirror-refused" || c == "takein-mirror-written" || c == "takein-mirror-driver") {
        // The same over one with its mirror made: the page table points shaders at that mirror. Not at a binding (or with no
        // recording open) the drain cannot make the new pool's: kept for a later drain, both left as they are, nothing freed.
        // At a binding, in a recording: taken in and its mirror made at once (the old one kept to inherit: retire_pool), the
        // mirrored ranges published. Its mirror would not fit (over the budget): dropped, the mirror and the page table's
        // entries left as they are (BeanBot's L1 on #3412: retired first, the table pointed at guest memory the game's threads
        // write). This part wrote one in place (mirror_make's guard, as a binding's): kept for a later part. The driver
        // refusing the VRAM all the same, the one thing mirror_fits cannot ask: the new mirror's buffer is allocated before
        // anything is retired (28d2a0633, BeanBot's F1), so the import is dropped too, the old pools, their mirrors and the page
        // table left as they are, and the range held: the next binding there is served its copy, nothing sent
        const bool refused = c == "takein-mirror-refused", written_now = c == "takein-mirror-written",
                   driver = c == "takein-mirror-driver";
        reset();
        put(base, base + chunk_bytes);
        put(base + chunk_bytes, base + 2 * chunk_bytes);
        Pool& m = imported.find(base + chunk_bytes)->second;
        m.mstate = Pool::MIRROR_ON;
        m.direct_write_epoch = written_now ? mirror_epoch : 9;
        Pool b;
        need(import_pool(base, base + 3 * chunk_bytes, b), "fixture background import");
        b.prefetched = true;
        bg_ready.push_back({b.lo, b});
        const int64_t dropped = st_prefetch_dropped, later = st_bg_later;
        // (neither; a binding's lookup with no recording open; a recording open, outside a binding's lookups)
        const bool at_binding[3] = {false, true, false}, recording[3] = {false, false, true};
        for (int k = 0; k < 3; k++) {
            drain_may_mirror = at_binding[k], mirror_upload = recording[k];
            bg_drain();
            need(imported.size() == 2 && retired_pools.empty() && live_allocations() == 3 && bg_ready.size() == 1 &&
                      st_prefetch_dropped == dropped && st_bg_later == later + k + 1 && !mirrors_made,
                  "a grown import over one with a mirror was taken in, or dropped, where its mirror could not be made: the new "
                  "pool would have none, and the page table point shaders at guest memory the game's threads write meanwhile");
        }
        // (kept for later, it is under way: a binding inside it is served its copy and sends nothing, where another import of
        // the same range would be made, then dropped at the drain; the cold review of #3412's takeover)
        drain_may_mirror = false;
        need(import_in_background(base + 2 * chunk_bytes + 16, 64) && bg_queue.empty() && bg_inflight.empty() &&
                  bg_ready.size() == 1,
              "a binding inside an import kept for a later drain sent another import of its range");
        drain_may_mirror = mirror_upload = true;
        mirror_room = !refused, driver_room = !driver;
        bg_drain();
        reach_counts_the_table();
        const bool held = !grow_holds.allow(base, base + 3 * chunk_bytes, import_now_ms());
        need(import_holds.allow(base, base + 3 * chunk_bytes, import_now_ms()),
             "a grown import whose new mirror the driver refused held the range from the synchronous path too: a written "
             "binding, or one taking a device address, got nothing for 2 s where main imported it");
        if (refused || written_now || driver) {
            const bool kept = imported.size() == 2 && retired_pools.empty() && m.mstate == Pool::MIRROR_ON && !mirrors_made &&
                              mirror_wanted.empty() && !cap_publishes && table_sets.empty();
            need(kept, driver ? "a grown import over a mirror whose new buffer the driver refused retired the old pools, or pointed "
                                "the page table at the import, or made a mirror for it (BeanBot's F1: shaders then read guest memory "
                                "the game's threads write, until the next submission's start)"
                      : refused ? "a grown import was taken in over a mirror whose new one would not fit: the old mirror retired "
                                  "and the page table pointed at guest memory the game's threads write meanwhile"
                                : "a grown import was taken in over a mirror this part wrote in place: no mirror can be made "
                                  "for it in this part, and the page table would point at guest memory meanwhile");
            if (driver)
                need(bg_ready.empty() && live_allocations() == 2 && st_prefetch_dropped == dropped + 1 && st_bg_mirror_failed == 1 &&
                         fits_asked == 1 && !buffers_made && !buffers_destroyed && held && !st_bg_mirror_refused,
                     "a grown import over a mirror whose new buffer the driver refused was not dropped, counted and held (the "
                     "next binding there is served its copy, nothing sent)");
            else if (refused)
                need(bg_ready.empty() && live_allocations() == 2 && st_prefetch_dropped == dropped + 1 && st_bg_mirror_refused == 1 &&
                         !held,
                      "a grown import over a mirror whose new one would not fit was not dropped (and counted, not held)");
            else
                need(bg_ready.size() == 1 && live_allocations() == 3 && st_bg_later == later + 5 && fits_asked == 0,   // (three drains above, the binding's own, then this one)
                      "a grown import over a mirror this part wrote in place was not kept for a later part");
        } else {
            need(imported.size() == 1 && retired_pools.size() == 2 && bg_ready.empty() && live_allocations() == 3,
                  "at a binding, a grown import over one with a mirror was not taken in");
            const Pool& p = imported.begin()->second;
            need(p.lo == base && p.hi == base + 3 * chunk_bytes, "the grown import's range");
            bool inherits = false;
            for (const auto& nh : retired_pools)
                if (nh.mapped().lo == base + chunk_bytes) inherits = nh.mapped().inherit_pending && nh.mapped().mstate == Pool::MIRROR_ON;
            need(inherits, "the mirror the grown import took in is not kept for its new mirror to inherit (retire_pool)");
            need(mirrors_made == 1 && buffers_made == 1 && p.mirror == reinterpret_cast<VkBuffer>(uintptr_t(0x7001)) &&
                     p.mstate == Pool::MIRROR_ON && mirror_wanted.empty() && cap_publishes == 1 && !buffers_destroyed && !held &&
                     !table_sets.empty() && table_sets.back()[2] == p.address,
                 "at a binding, a grown import over a mirror did not get its own at once, in the buffer allocated before the old "
                 "pools were retired (or the mirrored ranges were not published for the submit's capture)");
        }
    } else if (c == "grow" || c == "grow-off" || c == "grow-alias") {   // import_in_background, a read binding across an import's end into the next chunk
        // Sent grown over the import, [base, base + 2 chunks); refused, and left to the synchronous path, over one with a
        // mirror, one written in place by a submission not done yet, one the GPU wrote past its copy, or past 64 MB, or with
        // RX_VK_ASYNC_GROW=0. To a range held after the driver refused it: served its copy, nothing sent. A binding next to no
        // import: sent as before
        const bool off = c == "grow-off" || c == "grow-alias";
        if (c == "grow-off") grow_env = 0;
        if (c == "grow-alias") alias_isolation = true;   // (macOS: bg_drain drops an import over another there)
        using W = import_grow::Why;
        const auto refused = [](W w) { return st_bg_grow_refused[(int)w]; };
        // (an import [base, top), a read binding across its end. import_span stays reset()'s 0, RX_VK_IMPORT_SPAN_MB=0: the
        // synchronous plan's span is no cap on growth)
        const auto send = [](uint64_t top, auto&& before) {
            reset();
            import_holds = {};
            put(base, top);
            before(imported.find(base)->second);
            return import_in_background(top - 64, 128);
        };
        const auto nothing = [](Pool&) {};
        const uint64_t one = base + chunk_bytes;
        if (off) {
            need(!send(one, nothing) && bg_queue.empty() && refused(W::kOff) == 1,
                  "with RX_VK_ASYNC_GROW=0, or under alias isolation, a binding next to an import was sent grown over it: "
                  "under alias isolation the drain drops it and the next binding sends it again");
        } else {
            need(send(one, nothing) && bg_queue.size() == 1 && bg_queue[0].first == base &&
                      bg_queue[0].second == base + 2 * chunk_bytes && bg_inflight.count(base) && st_bg_grow_sent == 1,
                  "a binding across an import's end was not sent grown over it");
            // (with a mirror, made or wanted: sent grown, as over one with none. The drain takes it in where it can make the
            // new pool's mirror: takein-mirrored)
            need(send(one, [](Pool& p) { p.mstate = Pool::MIRROR_ON; }) && bg_queue.size() == 1 &&
                      bg_queue[0].second == base + 2 * chunk_bytes,
                  "a binding next to an import with a mirror was not sent grown over it");
            need(send(one, [](Pool& p) { p.mstate = Pool::MIRROR_WANTED; }) && bg_queue.size() == 1,
                  "a binding next to an import whose mirror is wanted was not sent grown over it");
            // (with a mirror whose new one would not fit: not sent, left to the synchronous path. Sent, the drain would drop it
            // and the next binding there send it again, an import in the driver each time (the cold review of the L1 fix on
            // #3412). Twice: neither sends)
            for (int k = 0; k < 2; k++)
                need(!send(one, [](Pool& p) { p.mstate = Pool::MIRROR_ON, mirror_room = false; }) && bg_queue.empty() &&
                          bg_inflight.empty() && refused(W::kNoRoom) == k + 1,
                      "a binding next to an import with a mirror whose new one would not fit was sent: the drain drops it, and "
                      "the next binding sends it again");
            need(!send(one, [](Pool& p) { p.direct_write_value = mem_rec_value; }) && bg_queue.empty() &&
                      refused(W::kWriting) == 1,
                  "a binding next to an import the GPU writes in place, in a submission not done, was sent: its copy reads guest "
                  "memory before that write");
            need(send(one, [](Pool& p) { p.direct_write_value = mem_completed; }) && bg_queue.size() == 1,
                  "a binding next to an import written in place by a submission the GPU is past was refused");
            need(!send(one, [](Pool& p) { p.gpu_only = true; }) && refused(W::kGpuOnly) == 1,
                  "a binding next to an import with GPU-only bytes was sent");
            need(send(one, [](Pool&) { import_holds.deny_for(base, base + 2 * chunk_bytes, import_now_ms()); }) &&
                      bg_queue.empty() && bg_inflight.empty() && refused(W::kHeld) == 1,
                  "a binding grown to a range the driver refused not long ago was sent (the background's import is held at "
                  "once), or not served its copy (the synchronous path's plan is the same range, held: it binds nothing)");
            // (the same over a mirror whose new one would not fit: held first, its copy served, nothing sent; the cold review of
            // 30764c4be on #3412)
            need(send(one, [](Pool& p) {
                      p.mstate = Pool::MIRROR_ON, mirror_room = false;
                      import_holds.deny_for(base, base + 2 * chunk_bytes, import_now_ms());
                  }) && bg_queue.empty() && bg_inflight.empty() && refused(W::kHeld) == 2,
                  "a held range over a mirror with no room was left to the synchronous path, which holds the same range: the "
                  "binding got nothing, where its copy could be served");
            need(!send(base + 4 * chunk_bytes, nothing) && bg_queue.empty() && refused(W::kTooLarge) == 1,
                  "a binding across a 64 MB import's end was sent grown to 80 MB: the background holds the import gate for it");
            reset();   // (next to no import, span 0: the binding's chunk, as before growth)
            const int64_t grown = st_bg_grow_sent;
            need(import_in_background(base + 5 * chunk_bytes + 16, 64) && bg_queue.size() == 1 &&
                      bg_queue[0].first == base + 5 * chunk_bytes && bg_queue[0].second == base + 6 * chunk_bytes &&
                      st_bg_grow_sent == grown,
                  "a binding next to no import was not sent as its chunk");
        }
    } else if (c == "takein-off-start") {   // RX_VK_ASYNC_GROW=0: the import at its own start is still taken in, as before growth
        grow_env = 0;
        reset();
        put(base, base + chunk_bytes);
        Pool b;
        need(import_pool(base, base + 2 * chunk_bytes, b), "fixture background import");
        b.prefetched = true;
        bg_ready.push_back({b.lo, b});
        bg_drain();
        need(imported.size() == 1 && imported.begin()->second.hi == base + 2 * chunk_bytes && retired_pools.size() == 1,
              "with RX_VK_ASYNC_GROW=0 a background import did not take in the smaller one at its own start");
        reach_counts_the_table();
    } else if (c == "merge-epoch") {   // pool_lookup's merge of two imports a binding crosses keeps what is known of their writes in place
        // (direct_write_epoch is mirror_make's guard: a pool written in place this part gets no mirror made from guest memory
        // before that write lands; the merged pool keeps it, as the pool written kept it)
        reset();
        put(base, base + chunk_bytes);
        put(base + chunk_bytes, base + 2 * chunk_bytes);
        Pool& written = imported.find(base + chunk_bytes)->second;
        written.direct_write_epoch = mirror_epoch;
        written.direct_write_value = 4;
        Pool* both = pool_lookup(base + chunk_bytes - 64, 128);
        need(both && both->lo == base && both->hi == base + 2 * chunk_bytes && imported.size() == 1, "the binding's merge");
        need(both && both->direct_write_epoch == mirror_epoch,
              "pool_lookup's merge forgot a write in place this part: mirror_make would make the merged pool's mirror from guest "
              "memory that write has yet to reach");
        need(both && both->direct_write_value == 4, "pool_lookup's merge forgot the GPU's write in place in a pool it took in");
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
    for (const char* c : {"span", "lookup", "query", "note", "drain", "takein", "takein-written", "takein-wanted", "takein-mirrored",
                      "takein-mirror-refused", "takein-mirror-written", "takein-mirror-driver", "takein-off", "takein-off-start",
                      "grow", "grow-off", "grow-alias", "merge-epoch", "background", "prefetch", "retire"}) {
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
