// RX_VK_DESC_SPAN_FAST: gpu_buffer_bind's MRU pool-span cache (vk_memory.cpp, the dw_* cuts and direct_write_actual.h),
// the non-wiping tex_desc_memo.h, ub_overlay's empty exit (vk_replay.cpp) and update_ubo_descriptors' skip (vk_draw.cpp),
// each against the switch off; over stub vk_state.h, vk_internal.h, vk_shader.h and vk_texture.h (desc_span_stubs/).
#include "gpu/vk/compat/longshot_env.h"
#include "check.h"
#include "std_all.h"
#include <utility>
#include "src_rules.h"
#include "settings_stand_in.h"
#include "vk_state.h"
#include "vk_internal.h"
#include "vk_shader.h"
#include "vk_texture.h"
#include "cut/ds_tex_desc_memo.inc"
#include "gpu/vk/page_marks.h"
#include "gpu/vk/program_hooks.h"
#include "gpu/vk/sparse_mirror.h"
#include "gpu/vk/mac_paths.h"   // (kMacPaths: DescWriter::present's gate)
namespace mkwvk {
#define EXPECT(x) CHECK_MESSAGE((x), #x)
static bool g_desc_span_fast = true;
bool desc_span_fast_on() { return g_desc_span_fast; }
namespace mem_test {
#include "cut/dw_dims.inc"
using mkwvk::PageMarks;
#include "cut/dw_heat.inc"
#include "cut/dw_pool.inc"
;
#include "cut/dw_tl_pool.inc"
;
#include "cut/dw_write_back.inc"
;
static std::atomic<uint64_t> pools_gen{1};
static uint64_t mirror_epoch = 1, mem_rec_value = 10;
static bool g_mirrors = true, mirror_upload = true;
static thread_local TlPool tl_pools[1024];
static Pool* last_pool = nullptr;
static std::mutex pools_mu;
static std::vector<Pool*> g_pools;
static std::vector<Pool*> mirror_wanted;
static std::vector<WriteBack> writebacks;
static std::unordered_map<uint64_t, std::pair<int64_t, int>> direct_by_pool;
static std::unordered_map<uint64_t, uint64_t> direct_bytes_by_pool;
[[maybe_unused]] static int64_t st_async_copies = 0;
static uint64_t g_pool_of_calls = 0;
static uint64_t g_note_in_place = 0;
static void texture_gpu_wrote(uint64_t, uint64_t) {}
static struct { bool index_uint8 = true; } dev;
static bool wb_leave_out(uint64_t, uint64_t, std::vector<std::pair<uint64_t, uint64_t>>&) { return false; }
static bool wb_skips_log() { return false; }
static void wb_skip_note(uint64_t, uint64_t) {}
static bool mirror_on() { return g_mirrors; }
static thread_local void* tl_span_out = nullptr;
static void maybe_populate_read_span(Pool&, uint64_t, uint64_t, uint64_t, VkBuffer, bool = false) {}
static void note_in_place_read(bool = false) { g_note_in_place++; }
static void early_in_place_write(uint64_t, uint64_t, uint64_t) {}
static Pool* pool_of(uint64_t guest, uint64_t size) {
    g_pool_of_calls++;
    if (!size || size > UINT64_MAX - guest) return nullptr;
    for (Pool* p : g_pools) {
        if (p && guest >= p->lo && guest + size <= p->hi) return p;
    }
    return nullptr;
}
static Pool* span_memo_live_pool(uint64_t lo, const Pool* p) {
    for (Pool* q : g_pools) {
        if (q && q == p && q->lo == lo) return q;
    }
    return nullptr;
}
static bool mirror_make(Pool&) { return false; }
static void mirror_sync(Pool& p) { p.synced_epoch = mirror_epoch; }
static void publish_cap_ranges() {}
static void logf(const char*, ...) {}
static bool import_in_background(uint64_t, uint64_t) { return false; }
static BufferRef stream_copy(const uint8_t*, uint64_t) { return {}; }
// (RX_VK_ASYNC_IMPORT's copy, read as submitted since the map-change proposal 04's B1: never reached, import_in_background is false)
static BufferRef async_copy_binding(uint64_t, uint64_t) { return {}; }
[[maybe_unused]] static bool drain_may_mirror;   // (gpu_buffer_bind's lookups: bg_drain may make a mirror)
static bool g_vmap_ok = true;
static uint64_t g_vmap_guest = 0;
static const uint8_t* fake_gpu_ptr(uint64_t, uint64_t* avail) {
    *avail = g_vmap_ok ? 0x10000ull : 0;
    return g_vmap_ok ? reinterpret_cast<const uint8_t*>(&g_vmap_ok) : nullptr;
}
static uint64_t fake_gpu_guest(uint64_t gpu) {
    return g_vmap_guest ? g_vmap_guest : gpu;
}
struct Host {
    const uint8_t* (*gpu_ptr)(uint64_t, uint64_t*) = fake_gpu_ptr;
    uint64_t (*gpu_guest)(uint64_t) = fake_gpu_guest;
} g_host_inst;
static Host* host = &g_host_inst;
uint64_t memory_writeback_value(uint64_t guest, uint64_t size, bool* ever, uint64_t* part = nullptr, uint64_t* whole = nullptr);
#include "direct_write_actual.h"
static void reset_tls_caches() {
    for (auto& m : bind_memo) m = BindMemo{};
    span_memo_tbl = SpanMemoTable{};
    for (auto& t : tl_pools) t = TlPool{};
}

static uint64_t g_tail_copies = 0;
TEST_CASE("async DLSS: a held tail binds copies of its own, and what was remembered before it counts again after it") {
    for (const bool span_fast : {false, true}) {
        g_desc_span_fast = span_fast, g_mirrors = true, mirror_upload = true, mirror_epoch = 5, mem_rec_value = 42;
        reset_tls_caches();
        Pool p{};
        p.lo = 0x10000000ull, p.hi = p.lo + 0x10000ull, p.buffer = 1000, p.mirror = 2000;
        p.mstate = Pool::MIRROR_ON, p.synced_epoch = mirror_epoch;
        g_pools = {&p};
        g_tail_copies = 0;
        tail_gives = [](uint64_t, uint64_t size) { return BufferRef{7000 + ++g_tail_copies, 0, size, 0}; };
        const auto bound = [&](uint64_t at = 0x100) { return gpu_buffer_bind(p.lo + at, 0x100, false).buffer; };
        CHECK(bound() == 2000);
        const uint64_t lookups = g_pool_of_calls;
        memory_tail_begin();
        CHECK(bound() == 7001);   // (not the binding from before it)
        CHECK(bound() == 7001);   // (the same range again: its copy)
        tail_rebind();            // (a GPU write in the tail: memory_u8_writes_note)
        CHECK(bound() == 7002);
        CHECK(memory_tail_end());
        CHECK(bound() == 2000);   // (no copy of the tail's outlives it)
        CHECK(g_pool_of_calls == lookups);   // (the pool caches stay: no lookup under the lock)
        memory_tail_begin();
        CHECK(bound() == 7003);   // (nor does the next tail take the last one's)
        CHECK(memory_tail_end());
        pools_gen.fetch_add(1);   // (a pool left the table: looked up again)
        CHECK(bound() == 2000);
        CHECK(g_pool_of_calls == lookups + 1);
        // (a write binding in the tail, then a read of the same pool: still its copy)
        memory_tail_begin();
        CHECK(gpu_buffer_bind(p.lo + 0x800, 0x100, true).buffer == 2000);
        CHECK(bound(0x200) == 7004);
        CHECK(memory_tail_end());
        // (a binding that may not be a copy, an indirect draw's indices: in place, never the tail's copy of the same range
        // nor a new one, and the tail sent in order: F8 on #3412)
        memory_tail_begin();
        CHECK(bound(0x300) == 7005);
        CHECK(gpu_buffer_bind(p.lo + 0x300, 0x100, false, false).buffer == 2000);
        CHECK(g_tail_copies == 5);
        CHECK(!memory_tail_end());
        tail_gives = nullptr;
        g_pools.clear();
    }
    reset_tls_caches();
}

TEST_CASE("gpu_buffer_bind's 8-entry span cache: parity, bounds, heat batching, eviction, pool lifetime, flushes") {
    g_desc_span_fast = true;
    g_mirrors = true;
    mirror_upload = true;
    pools_gen.store(1);
    mirror_epoch = 5;
    mem_rec_value = 42;
    reset_tls_caches();
    std::vector<Pool> backing(12);
    g_pools.clear();
    for (size_t i = 0; i < 12; i++) {
        Pool& p = backing[i];
        p.lo = 0x10000000ull + i * 0x100000ull;
        p.hi = p.lo + 0x10000ull;
        p.buffer = 1000 + i;
        p.mirror = 2000 + i;
        p.mstate = Pool::MIRROR_ON;
        p.synced_epoch = mirror_epoch;
        p.sparse = false;
        g_pools.push_back(&p);
    }
    const uint64_t c0 = g_pool_of_calls;
    BufferRef r0 = gpu_buffer_bind(backing[0].lo + 0x100, 0x200, false);
    EXPECT(r0.buffer == backing[0].mirror && r0.offset == 0x100 && r0.size == 0x200);
    EXPECT(g_pool_of_calls == c0 + 1);
    const uint64_t heat_after_first = backing[0].heat;
    EXPECT(heat_after_first == Pool::heat_of(0x200));
    BufferRef r_start = gpu_buffer_bind(backing[0].lo, 64, false);
    EXPECT(r_start.buffer == backing[0].mirror && r_start.offset == 0 && r_start.size == 64);
    BufferRef r_end = gpu_buffer_bind(backing[0].hi - 64, 64, false);
    EXPECT(r_end.buffer == backing[0].mirror && r_end.offset == 0x10000ull - 64 && r_end.size == 64);
    BufferRef r_full = gpu_buffer_bind(backing[0].lo, 0x10000ull, false);
    EXPECT(r_full.buffer == backing[0].mirror && r_full.offset == 0 && r_full.size == 0x10000ull);
    EXPECT(g_pool_of_calls == c0 + 1);
    EXPECT(!gpu_buffer_bind(backing[0].lo - 1, 64, false));
    EXPECT(!gpu_buffer_bind(backing[0].hi - 32, 64, false));
    BufferRef zero_out{};
    EXPECT(!span_memo_hit(backing[0].lo + 16, 0, gpu_bind_stamp(), zero_out));
    for (auto& t : tl_pools) t = {};
    EXPECT(!gpu_buffer_bind(backing[0].lo + 16, 0, false));
    g_vmap_ok = true;
    g_vmap_guest = UINT64_MAX - 8;
    EXPECT(!gpu_buffer_bind((1ull << 40) + 0x100, 16, false));
    g_vmap_guest = backing[0].lo + 0x400;
    EXPECT(gpu_buffer_bind((1ull << 40) + 0x100, 64, false).offset == 0x400);
    g_vmap_guest = 0;
    const size_t wb_before = writebacks.size();
    BufferRef r_wr = gpu_buffer_bind(backing[0].lo + 0x200, 128, true);
    EXPECT(r_wr.buffer == backing[0].mirror && r_wr.offset == 0x200 && r_wr.size == 128);
    EXPECT(writebacks.size() == wb_before + 1);
    backing[10].sparse = true;
    backing[10].has.assign(1, 1);
    backing[10].last_bound.assign(1, 0);
    backing[10].sparse_block_bytes = 0x10000ull;
    BufferRef r_sp = gpu_buffer_bind(backing[10].lo + 64, 64, false);
    EXPECT(r_sp.buffer == backing[10].mirror);
    for (uint32_t i = 0; i < span_memo_tbl.count; i++) EXPECT(span_memo_tbl.entries[i].p != &backing[10]);
    backing[11].mstate = Pool::MIRROR_WANTED;
    const uint64_t ip_before = g_note_in_place;
    BufferRef r_mw = gpu_buffer_bind(backing[11].lo + 64, 64, false);
    EXPECT(r_mw.buffer == backing[11].buffer);
    EXPECT(g_note_in_place == ip_before + 1);
    for (uint32_t i = 0; i < span_memo_tbl.count; i++) EXPECT(span_memo_tbl.entries[i].p != &backing[11]);
    reset_tls_caches();
    backing[0].heat = 0;
    EXPECT(gpu_buffer_bind(backing[0].lo, 1024, false).buffer == backing[0].mirror); // miss + store (heat = 1024)
    EXPECT(backing[0].heat == 1024);
    for (int i = 0; i < 63; i++) {
        EXPECT(gpu_buffer_bind(backing[0].lo + (uint64_t)(i + 1) * 16, 1024, false).buffer == backing[0].mirror);
    }
    EXPECT(backing[0].heat == 1024); // still batched!
    EXPECT(span_memo_tbl.entries[0].pending_heat == 63u * 1024u);
    EXPECT(gpu_buffer_bind(backing[0].lo + 0x800, 1024, false).buffer == backing[0].mirror); // 64th hit!
    EXPECT(backing[0].heat == 65ull * 1024ull);
    EXPECT(span_memo_tbl.entries[0].pending_heat == 0);
    const uint64_t calls_before_exact = g_pool_of_calls;
    EXPECT(gpu_buffer_bind(backing[0].lo + 0x800, 1024, false).buffer == backing[0].mirror);
    EXPECT(g_pool_of_calls == calls_before_exact);
    EXPECT(backing[0].heat == 65ull * 1024ull);
    reset_tls_caches();
    for (int i = 0; i < 8; i++) backing[i].heat = 0;
    for (int i = 0; i < 8; i++) {
        EXPECT(gpu_buffer_bind(backing[i].lo, 512, false).buffer == backing[i].mirror);
    }
    EXPECT(gpu_buffer_bind(backing[0].lo + 16, 256, false).buffer == backing[0].mirror);
    const Pool* victim_p = span_memo_tbl.entries[7].p;
    const uint64_t victim_heat_before = victim_p->heat;
    EXPECT(gpu_buffer_bind(victim_p->lo + 16, 768, false).buffer == victim_p->mirror);
    EXPECT(gpu_buffer_bind(backing[0].lo + 64, 128, false).buffer == backing[0].mirror);
    EXPECT(span_memo_tbl.entries[0].p == &backing[0]);
    EXPECT(gpu_buffer_bind(backing[8].lo, 512, false).buffer == backing[8].mirror);
    for (int i = 0; i < 8; i++) {
        bool in_tbl = false;
        for (uint32_t s = 0; s < span_memo_tbl.count; s++) in_tbl |= (span_memo_tbl.entries[s].p == &backing[i]);
        if (!in_tbl && &backing[i] == victim_p) EXPECT(victim_p->heat == victim_heat_before + 768);
    }
    (void)victim_heat_before;
    for (auto& m : bind_memo) m = {};
    for (auto& t : tl_pools) t = {};
    const uint64_t calls_before_p8 = g_pool_of_calls;
    EXPECT(gpu_buffer_bind(backing[8].lo + 128, 128, false).buffer == backing[8].mirror);
    EXPECT(g_pool_of_calls == calls_before_p8);
    reset_tls_caches();
    backing[0].heat = 0;
    EXPECT(gpu_buffer_bind(backing[0].lo, 256, false).buffer == backing[0].mirror);
    EXPECT(gpu_buffer_bind(backing[0].lo + 64, 256, false).buffer == backing[0].mirror);
    EXPECT(backing[0].heat == 256); // 2nd hit is still in pending_heat
    Pool* heap_pool = new Pool{};
    heap_pool->lo = 0x50000000ull;
    heap_pool->hi = 0x50010000ull;
    heap_pool->buffer = 9001;
    heap_pool->mirror = 9002;
    heap_pool->mstate = Pool::MIRROR_ON;
    heap_pool->synced_epoch = mirror_epoch;
    g_pools.push_back(heap_pool);
    EXPECT(gpu_buffer_bind(heap_pool->lo, 256, false).buffer == 9002);
    EXPECT(gpu_buffer_bind(heap_pool->lo + 64, 256, false).buffer == 9002);
    g_pools.pop_back();
    pools_gen.fetch_add(1);
    mirror_epoch++;
    for (size_t i = 0; i < 10; i++) backing[i].synced_epoch = mirror_epoch;
    delete heap_pool;
    EXPECT(!gpu_buffer_bind(0x50000000ull, 256, false));
    EXPECT(backing[0].heat == 512);
    for (int i = 0; i < 8; i++) {
        EXPECT(gpu_buffer_bind(backing[i].lo, 64, false).buffer == backing[i].mirror);
    }
    for (int mode = 0; mode < 2; mode++) {
        reset_tls_caches();
        g_desc_span_fast = (mode == 1);
        mirror_epoch = 20;
        for (size_t i = 0; i < 10; i++) backing[i].synced_epoch = mirror_epoch;
        uint32_t rng = 0x12345678u;
        static std::vector<BufferRef> results[2];
        results[mode].clear();
        for (int step = 0; step < 200; step++) {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            if (step % 40 == 0) {
                mirror_epoch++;
                for (size_t i = 0; i < 10; i++) backing[i].synced_epoch = mirror_epoch;
            }
            const size_t pi = rng % 10;
            const uint64_t off = (rng >> 8) & 0xFF00u;
            const uint64_t sz = 16 + ((rng >> 16) & 0x3F0u);
            const bool wr = (rng % 7 == 0);
            results[mode].push_back(gpu_buffer_bind(backing[pi].lo + off, sz, wr));
        }
        if (mode == 1) {
            for (size_t i = 0; i < results[0].size(); i++) {
                EXPECT(results[0][i].buffer == results[1][i].buffer &&
                      results[0][i].offset == results[1][i].offset &&
                      results[0][i].size == results[1][i].size);
            }
        }
    }
    reset_tls_caches();
    g_desc_span_fast = true;
    backing[0].heat = 0;
    mirror_epoch = 100;
    for (int sub = 0; sub < 64; sub++) {
        mirror_epoch++;
        backing[0].synced_epoch = mirror_epoch;
        for (int h = 0; h < 10; h++) {
            EXPECT(gpu_buffer_bind(backing[0].lo + (uint64_t)h * 64, 512, false).buffer == backing[0].mirror);
        }
    }
    mirror_epoch++;
    backing[0].synced_epoch = mirror_epoch;
    EXPECT(gpu_buffer_bind(backing[1].lo, 256, false).buffer == backing[1].mirror);
    EXPECT(backing[0].heat == 64ull * 10ull * 512ull);
    reset_tls_caches();
    backing[1].heat = 0;
    mirror_epoch = 200;
    backing[1].synced_epoch = mirror_epoch;
    backing[2].synced_epoch = mirror_epoch;
    for (int h = 0; h < 5; h++) {
        EXPECT(gpu_buffer_bind(backing[1].lo + (uint64_t)h * 64, 512, false).buffer == backing[1].mirror);
    }
    EXPECT(backing[1].heat == 512ull); // 4 hits batched in pending_heat
    mirror_epoch++;
    backing[2].synced_epoch = mirror_epoch;
    {
        std::lock_guard lk(pools_mu);
        span_memo_store(&backing[2], gpu_bind_stamp(), true);
    }
    EXPECT(backing[1].heat == 5ull * 512ull);
    reset_tls_caches();
    backing[3].heat = 0;
    mirror_epoch = 300;
    backing[3].synced_epoch = mirror_epoch;
    for (int h = 0; h < 6; h++) {
        EXPECT(gpu_buffer_bind(backing[3].lo + (uint64_t)h * 64, 256, false).buffer == backing[3].mirror);
    }
    EXPECT(backing[3].heat == 256ull);
    backing[3].mstate = Pool::MIRROR_NONE;
    pools_gen.fetch_add(1);
    mirror_epoch++;
    backing[4].synced_epoch = mirror_epoch;
    EXPECT(gpu_buffer_bind(backing[4].lo, 256, false).buffer == backing[4].mirror);
    EXPECT(backing[3].heat == 6ull * 256ull);
    backing[3].mstate = Pool::MIRROR_ON;
    reset_tls_caches();
    backing[4].heat = 0;
    backing[5].mstate = Pool::MIRROR_WANTED;
    backing[5].heat = 100ull * 1024ull; // wanted pool heat; mirrors_by_heat only evicts if cold_heat < wh / 2 (50 KB)
    mirror_epoch = 0;
    uint64_t expected_decayed_heat = 0;
    for (int sub = 1; sub <= 64; sub++) {
        {
            std::lock_guard lk(pools_mu);
            span_memo_flush(true);
        }
        mirror_epoch++;
        if (mirror_epoch % 16 == 0) {
            backing[4].heat = backing[4].heat / 4 * 3;
            expected_decayed_heat = expected_decayed_heat / 4 * 3;
        }
        if (mirror_epoch % 64 == 0) {
            EXPECT(backing[4].heat == expected_decayed_heat);
            EXPECT(backing[4].heat >= backing[5].heat / 2);
        }
        backing[4].synced_epoch = mirror_epoch;
        for (int h = 0; h < 20; h++) {
            EXPECT(gpu_buffer_bind(backing[4].lo + (uint64_t)h * 64, 1024, false).buffer == backing[4].mirror);
        }
        expected_decayed_heat += 20ull * 1024ull;
    }
    {
        std::lock_guard lk(pools_mu);
        span_memo_flush(true);
    }
    EXPECT(backing[4].heat == expected_decayed_heat);
}
} // namespace mem_test
namespace tex_test {
static uint64_t g_reg_gen = 1, g_samp_gen = 1, g_destroy_gen = 1;
static uint32_t g_tex_epoch = 1;
static uint32_t g_slot_vers[64]{};
static uint64_t g_slot_ver_calls[64]{};
static Texture g_textures[64]{};
static int g_slot_tex_idx[64]{};
static uint32_t fake_slot_ver(int slot) {
    if (slot >= 0 && slot < 64) {
        g_slot_ver_calls[slot]++;
        return g_slot_vers[slot];
    }
    return 1;
}
static VkSampler fake_sampler(int id, bool is_depth, bool one_level) {
    return 0xA0000000ull + g_samp_gen * 10000ull + (uint64_t)id * 4ull + (is_depth ? 2ull : 0ull) +
           (one_level ? 1ull : 0ull);
}
static VkSampler zero_sampler_cb(bool is_depth) { return fake_sampler(0, is_depth, false); }
static bool still_resolved_cb(uint32_t, uint64_t, uint64_t) { return true; }
static void touch_cb(tex_desc_memo::State&, tex_desc_memo::Entry& e, uint32_t ep, bool) {
    e.tex->touched_epoch = ep;
    e.tex_epoch = ep;
}

TEST_CASE("tex_desc_memo keeps unchanged slots across reg_gen++, misses changed ones; samp_gen and wiping mode wipe") {
    auto memo = std::make_unique<tex_desc_memo::State>();
    for (int i = 0; i < 64; i++) {
        g_slot_vers[i] = 1;
        g_slot_ver_calls[i] = 0;
        g_textures[i].id = (uint32_t)i;
        g_textures[i].levels = 4;
        g_slot_tex_idx[i] = (i == 12) ? 0 : i; // slot 12 starts unregistered (dummy)
    }
    const VkImageView kDummy2D = 0xDEAD0001ull;
    auto make_view = [](int tex_idx, VkImageViewType vt) -> VkImageView {
        return tex_idx ? (0xB0000000ull + (uint64_t)tex_idx * 100ull + (uint64_t)vt) : VK_NULL_HANDLE;
    };
    tex_desc_memo::sync_generations(*memo, g_reg_gen, g_samp_gen, fake_slot_ver, true);
    const uint32_t tag0 = memo->gen_tag;
    EXPECT(tag0 == 1);
    const uint32_t h10 = (1u << 20) | 10u;
    const uint32_t h11 = (1u << 20) | 11u;
    const uint32_t h12 = (2u << 20) | 12u; // non-zero dummy
    tex_desc_memo::store(*memo, h10, VK_IMAGE_VIEW_TYPE_2D, false, true, fake_sampler(1, false, false),
                         make_view(10, VK_IMAGE_VIEW_TYPE_2D), &g_textures[10], false, g_destroy_gen, g_slot_vers[10],
                         g_tex_epoch);
    tex_desc_memo::store(*memo, h11, VK_IMAGE_VIEW_TYPE_2D, false, true, fake_sampler(1, false, false),
                         make_view(11, VK_IMAGE_VIEW_TYPE_2D), &g_textures[11], false, g_destroy_gen, g_slot_vers[11],
                         g_tex_epoch);
    tex_desc_memo::store(*memo, h12, VK_IMAGE_VIEW_TYPE_2D, false, true, fake_sampler(2, false, false),
                         VK_NULL_HANDLE, nullptr, false, g_destroy_gen, g_slot_vers[12], g_tex_epoch);
    for (uint32_t k = 0; k < 4; k++) {
        const uint32_t hk = (1u << 20) | (20u + k);
        tex_desc_memo::store(*memo, hk, VK_IMAGE_VIEW_TYPE_2D, false, true, fake_sampler(1, false, false),
                             make_view(20 + (int)k, VK_IMAGE_VIEW_TYPE_2D), &g_textures[20 + k], false, g_destroy_gen,
                             g_slot_vers[20 + k], g_tex_epoch);
    }
    g_slot_vers[11]++;
    g_slot_tex_idx[11] = 30;
    g_slot_vers[12]++;
    g_slot_tex_idx[12] = 31;
    g_slot_vers[22]++;
    g_slot_tex_idx[22] = 32;
    g_slot_vers[0]++;
    g_reg_gen++;
    tex_desc_memo::sync_generations(*memo, g_reg_gen, g_samp_gen, fake_slot_ver, true);
    EXPECT(memo->gen_tag == tag0); // MUST NOT wipe gen_tag!
    const uint64_t ver_calls_10 = g_slot_ver_calls[10];
    tex_desc_memo::HitResult hr{};
    EXPECT(tex_desc_memo::lookup(*memo, h10, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                kDummy2D, hr, still_resolved_cb, zero_sampler_cb, touch_cb, fake_slot_ver));
    EXPECT(hr.img.imageView == make_view(10, VK_IMAGE_VIEW_TYPE_2D));
    EXPECT(g_slot_ver_calls[10] == ver_calls_10 + 1);
    EXPECT(tex_desc_memo::lookup(*memo, h10, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                kDummy2D, hr, still_resolved_cb, zero_sampler_cb, touch_cb, fake_slot_ver));
    EXPECT(g_slot_ver_calls[10] == ver_calls_10 + 1);
    EXPECT(tex_desc_memo::lookup(*memo, 0, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                kDummy2D, hr, still_resolved_cb, zero_sampler_cb, touch_cb, fake_slot_ver));
    EXPECT(hr.fp_word == ((uint64_t)g_slot_vers[0] << 20));
    EXPECT(!tex_desc_memo::peek(*memo, h11, VK_IMAGE_VIEW_TYPE_2D, false, true, g_destroy_gen, true, kDummy2D,
                              still_resolved_cb, fake_slot_ver).hit);
    EXPECT(!tex_desc_memo::lookup(*memo, h11, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                 kDummy2D, hr, still_resolved_cb, zero_sampler_cb, touch_cb, fake_slot_ver));
    EXPECT(!tex_desc_memo::lookup(*memo, h12, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                 kDummy2D, hr, still_resolved_cb, zero_sampler_cb, touch_cb, fake_slot_ver));
    tex_desc_memo::store(*memo, h11, VK_IMAGE_VIEW_TYPE_2D, false, true, fake_sampler(1, false, false),
                         make_view(30, VK_IMAGE_VIEW_TYPE_2D), &g_textures[30], false, g_destroy_gen, g_slot_vers[11],
                         g_tex_epoch);
    EXPECT(tex_desc_memo::lookup(*memo, h11, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                kDummy2D, hr, still_resolved_cb, zero_sampler_cb, touch_cb, fake_slot_ver));
    EXPECT(hr.img.imageView == make_view(30, VK_IMAGE_VIEW_TYPE_2D));
    for (uint32_t k = 0; k < 4; k++) {
        const uint32_t hk = (1u << 20) | (20u + k);
        const bool ok = tex_desc_memo::lookup(*memo, hk, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen,
                                              true, kDummy2D, hr, still_resolved_cb, zero_sampler_cb, touch_cb,
                                              fake_slot_ver);
        EXPECT(ok == (k != 2));
    }
    g_samp_gen++;
    tex_desc_memo::sync_generations(*memo, g_reg_gen, g_samp_gen, fake_slot_ver, true);
    EXPECT(memo->gen_tag == tag0 + 1);
    EXPECT(!tex_desc_memo::lookup(*memo, h10, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                 kDummy2D, hr, still_resolved_cb, zero_sampler_cb, touch_cb, fake_slot_ver));
    tex_desc_memo::store(*memo, h10, VK_IMAGE_VIEW_TYPE_2D, false, true, fake_sampler(1, false, false),
                         make_view(10, VK_IMAGE_VIEW_TYPE_2D), &g_textures[10], false, g_destroy_gen, g_slot_vers[10],
                         g_tex_epoch);
    const uint32_t tag_before_wipe = memo->gen_tag;
    g_reg_gen++;
    tex_desc_memo::sync_generations(*memo, g_reg_gen, g_samp_gen, fake_slot_ver, false);
    EXPECT(memo->gen_tag == tag_before_wipe + 1);
    EXPECT(!tex_desc_memo::lookup(*memo, h10, VK_IMAGE_VIEW_TYPE_2D, false, true, g_tex_epoch, g_destroy_gen, true,
                                 kDummy2D, hr, still_resolved_cb, zero_sampler_cb, touch_cb, fake_slot_ver));
}
} // namespace tex_test
namespace ub_test {
static uint64_t g_cap_view_reads = 0;
static uint64_t g_epoch_reads = 0;
static uint64_t g_alloc_calls = 0;
static uint64_t g_cap_view = 1;
[[maybe_unused]] static int64_t st_ub_overlays = 0;
struct EpochCounter {
    std::atomic<uint64_t> v{1};
    uint64_t load(std::memory_order m) {
        g_epoch_reads++;
        return v.load(m);
    }
    uint64_t fetch_add(uint64_t x, std::memory_order m) { return v.fetch_add(x, m); }
};
#include "cut/ds_ub_update.inc"
;
static std::deque<UbUpdate> ub_updates;
static EpochCounter ub_list_epoch;
static thread_local size_t ub_limit = SIZE_MAX;
static size_t ub_first_of_recording = 0;
static uint64_t rec_value_now = 1;
static uint64_t memory_capture_view() {
    g_cap_view_reads++;
    return g_cap_view;
}
static bool memory_read_as_submitted(uint64_t, void* dst, uint64_t n) {
    std::memset(dst, 0xAA, n);
    return true;
}
static uint64_t memory_page_stamp(uint64_t) { return 1; }
static bool stream_holds(const uint8_t*, uint64_t, uint64_t) { return true; }
static uint64_t test_alloc(uint64_t, uint64_t) {
    g_alloc_calls++;
    return 0;
}
#include "cut/ds_ub_overlay.inc"

TEST_CASE("ub_overlay leaves at once with nothing to overlay") {
    uint8_t buf[256]{};
    ub_updates.clear();
    ub_first_of_recording = 0;
    g_epoch_reads = 0;
    g_cap_view_reads = 0;
    g_alloc_calls = 0;
    EXPECT(ub_overlay(0x1000, 64, buf, test_alloc, 16, true) == UINT64_MAX);
    EXPECT(g_epoch_reads == 0 && g_cap_view_reads == 0 && g_alloc_calls == 0);
    ub_updates.push_back({1, 0x2000, {1, 2, 3, 4}});
    ub_limit = 0;
    EXPECT(ub_overlay(0x2000, 16, buf, test_alloc, 16, true) == UINT64_MAX);
    EXPECT(g_epoch_reads == 0 && g_cap_view_reads == 0 && g_alloc_calls == 0);
    ub_limit = SIZE_MAX;
    EXPECT(ub_overlay(0x2000, 16, buf, test_alloc, 16, true) == 0);
    EXPECT(g_alloc_calls == 1);
    EXPECT(buf[0] == 1 && buf[1] == 2 && buf[2] == 3 && buf[3] == 4 && buf[4] == 0xAA);
}

TEST_CASE("program hooks use private copies of shared uniform overlays") {
    constexpr uint64_t address = 0x3000;
    constexpr uint32_t word = 42;
    constexpr size_t size = 44 * sizeof(float);
    constexpr float original = 0.056f, minimum = 1.0f - 0.866f;
    uint8_t stream[1024]{};
    static uint64_t next;
    auto alloc = [](uint64_t n, uint64_t align) {
        const auto at = (next + align - 1) & ~(align - 1);
        next = at + n;
        return at;
    };
    auto read = [&](uint64_t at) {
        REQUIRE((at < sizeof stream && size <= sizeof stream - at));
        float value;
        std::memcpy(&value, stream + at + word * sizeof(float), sizeof value);
        return value;
    };
    program_hooks::Table hooks;
    hooks.constants.push_back({7, 3, word, minimum, 0});
    auto patch = [&](uint64_t at) {
        REQUIRE((at < sizeof stream && size <= sizeof stream - at));
        CHECK(hooks.patch(7, 3, stream + at, size, [](uint32_t, float, float) {}) == 1);
    };
    for (bool ordinary_first : {true, false}) {
        next = 0;
        rec_value_now++;
        ub_updates.clear();
        const auto* bytes = reinterpret_cast<const uint8_t*>(&original);
        ub_updates.push_back({1, address + word * sizeof(float), {bytes, sizeof original}});
        ub_limit = SIZE_MAX;
        uint64_t ordinary = UINT64_MAX;
        if (ordinary_first) ordinary = ub_overlay(address, size, stream, alloc, 16, true);
        const auto patched = ub_overlay(address, size, stream, alloc, 16, false);
        patch(patched);
        if (!ordinary_first) ordinary = ub_overlay(address, size, stream, alloc, 16, true);
        CHECK(ordinary != patched);
        CHECK(read(ordinary) == original);
        CHECK(read(patched) == minimum);
        CHECK(ub_overlay(address, size, stream, alloc, 16, true) == ordinary);
        const auto again = ub_overlay(address, size, stream, alloc, 16, false);
        CHECK(again != patched);
        CHECK(read(again) == original);
    }
}
} // namespace ub_test
namespace ubo_test {
static uint64_t g_ub_gen = 1;
static uint64_t g_bind_stamp = 1;
static uint64_t g_cap_view = 1;
static uint64_t g_uniform_range_calls = 0;
static bool slow_desc_timing() { return false; }
static void slow_descriptor(std::chrono::steady_clock::time_point, const char*, uint64_t, uint64_t) {}
static uint64_t ub_generation() { return g_ub_gen; }
static uint64_t gpu_bind_stamp() { return g_bind_stamp; }
static uint64_t memory_capture_view() { return g_cap_view; }
static bool ub_snapshot_wanted() { return false; }
static int ub_snap_dedup_mode() { return 1; }
static int ubo_ssbo_fast_mode = 1;
#include "cut/ds_desc_writer.inc"
;
static DescWriter g_dw;
static DescWriter& dw() { return g_dw; }
static VkDescriptorBufferInfo uniform_range(const NvnState& s, const Stage& st, uint32_t index) {
    g_uniform_range_calls++;
    const nvn_p_bind_buf& u = s.ubo[st.nvn_stage][index - 3];
    if (!u.addr) return {VK_NULL_HANDLE, 0, VK_WHOLE_SIZE};
    const uint64_t off = (u.addr & 0xFFFu) + (g_ub_gen & 7u) * 16ull;
    const VkBuffer buf = 0x70000000ull + (g_bind_stamp & 0xFFu) + ((g_cap_view & 0xFu) << 16) + (u.addr >> 20);
    return {buf, off, std::max<uint64_t>(u.size, 16)};
}
#include "cut/ds_update_ubo.inc"
static void init_writer(DescWriter& w, const NvnState& s, const Program& p) {
    w.reset();
    w.prog = &p;
    w.build_id = 1;
    w.ubo_delta_safe = true;
    for (uint32_t k = 0; k < 4; k++) {
        const uint32_t slot = 3 + k;
        const VkDescriptorBufferInfo bi = uniform_range(s, p.stages[0], slot);
        w.bufs.push_back(bi);
        const nvn_p_bind_buf& u = s.ubo[0][k];
        w.ubo_entries.push_back({k, k, 0, (uint8_t)slot, 0, u.addr, u.size, g_ub_gen, g_bind_stamp, g_cap_view, bi});
    }
}

TEST_CASE("update_ubo_descriptors resolves only changed UBOs, the same as without the switch") {
    Program p;
    p.stages.push_back(Stage{0});
    NvnState s{};
    for (int k = 0; k < 4; k++) {
        s.ubo[0][k] = {0x10000000ull + (uint64_t)k * 0x100000ull + 0x40u, 256};
    }
    g_desc_span_fast = true;
    init_writer(g_dw, s, p);
    std::vector<uint32_t> dirty;
    g_uniform_range_calls = 0;
    update_ubo_descriptors(s, p, dirty);
    EXPECT(g_uniform_range_calls == 0 && dirty.empty());
    ubo_ssbo_fast_mode = 0;
    update_ubo_descriptors(s, p, dirty);
    EXPECT(g_uniform_range_calls == 1 && dirty.empty());
    ubo_ssbo_fast_mode = 1;
    g_uniform_range_calls = 0;
    s.ubo[0][1].addr += 0x100;
    update_ubo_descriptors(s, p, dirty);
    EXPECT(g_uniform_range_calls == 1 && dirty.size() == 1 && dirty[0] == 1);
    dirty.clear();
    g_ub_gen++;
    update_ubo_descriptors(s, p, dirty);
    EXPECT(g_uniform_range_calls == 5 && dirty.size() == 4);
    dirty.clear();
    g_bind_stamp++;
    update_ubo_descriptors(s, p, dirty);
    EXPECT(g_uniform_range_calls == 9 && dirty.size() == 4);
    dirty.clear();
    g_cap_view++;
    update_ubo_descriptors(s, p, dirty);
    EXPECT(g_uniform_range_calls == 13 && dirty.size() == 4);
    g_dw.reset();
    EXPECT(g_dw.ubo_entries.empty() && g_dw.prog == nullptr && g_dw.build_id == 0 && !g_dw.ubo_delta_safe);
    std::vector<std::vector<VkDescriptorBufferInfo>> ref_bufs(500);
    std::vector<std::vector<uint32_t>> ref_dirties(500);
    uint32_t rng = 0xCAFEBABEu;
    for (int mode = 0; mode < 2; mode++) {
        rng = 0xCAFEBABEu;
        g_ub_gen = 1;
        g_bind_stamp = 1;
        g_cap_view = 1;
        for (int k = 0; k < 4; k++) s.ubo[0][k] = {0x20000000ull + (uint64_t)k * 0x100000ull, 128};
        g_desc_span_fast = (mode == 1);
        init_writer(g_dw, s, p);
        for (int step = 0; step < 500; step++) {
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            if (step % 13 == 0) s.ubo[0][rng & 3u].addr += 0x40;
            if (step % 17 == 0) s.ubo[0][(rng >> 2) & 3u].size = 64 + ((rng >> 4) & 0xFCu);
            if (step % 29 == 0) g_ub_gen++;
            if (step % 43 == 0) g_bind_stamp++;
            if (step % 61 == 0) g_cap_view++;
            std::vector<uint32_t> dirty_step;
            update_ubo_descriptors(s, p, dirty_step);
            if (mode == 1) {
                EXPECT(ref_dirties[step] == dirty_step);
                EXPECT(g_dw.bufs.size() == ref_bufs[step].size());
                for (size_t i = 0; i < g_dw.bufs.size(); i++) {
                    EXPECT(g_dw.bufs[i].buffer == ref_bufs[step][i].buffer &&
                          g_dw.bufs[i].offset == ref_bufs[step][i].offset &&
                          g_dw.bufs[i].range == ref_bufs[step][i].range);
                }
            } else {
                ref_dirties[step] = dirty_step;
                ref_bufs[step] = g_dw.bufs;
            }
        }
    }
}
} // namespace ubo_test
} // namespace mkwvk

TEST_CASE("wiring: the switch; bind_memo before the span cache; pending heat flushed at each submission's ends") {
    CHECK(src_has(read_repo_file("gpu/vk/switches.def"), "SW(RX_VK_DESC_SPAN_FAST,"));
    CHECK(src_has(read_repo_file("gpu/vk/vk_internal.h"), "bool desc_span_fast_on();"));
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK(src_has(src_block(draw, "void draw_begin_recording("), "desc_span_fast_begin_recording();"));
    CHECK(src_has(src_block(draw, "void desc_span_fast_begin_recording("), "host->ab_value(\"RX_VK_DESC_SPAN_FAST\", env)"));
    CHECK(src_has(draw, "bool desc_span_fast_on() {"));
    src_in_order(repo_block("gpu/vk/vk_replay.cpp", "uint64_t ub_overlay("), {"if (first == lim) return UINT64_MAX;", "ub_gap_holds("});
    const std::string uniforms = src_block(draw, "VkDescriptorBufferInfo uniform_range(");
    src_in_order(uniforms, {"hooks->has_constants(ub_prog_key, index, n)",
                            "ub_overlay(u.addr, n, cur->mapped, stream_alloc, align, false)",
                            "hooks->patch("});
    const std::string mem = read_repo_file("gpu/vk/vk_memory.cpp");
    const std::string bind = src_block(mem, "BufferRef gpu_buffer_bind(");
    src_in_order(bind, {"bind_memo_hit(", "span_memo_hit("});
    src_in_order(bind, {"std::lock_guard lk(pools_mu);", "span_memo_store(p, gpu_bind_stamp(), true)"});   // (no re-lock)
    const std::string begin = src_block(mem, "void memory_begin_submission(");
    src_in_order(begin, {"span_memo_flush(true);", "mirror_epoch_advance();"});
    CHECK(src_has(src_block(mem, "void mirror_epoch_advance() {"), "mirror_epoch++;"));
    src_in_order(begin, {"span_memo_flush(true);", "mirrors_by_heat();"});
    CHECK(src_has(src_block(mem, "void memory_end_submission("), "span_memo_flush(true);"));
}
