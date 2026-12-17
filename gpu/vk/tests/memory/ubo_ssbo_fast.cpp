// RX_VK_UBO_SSBO_FAST (ubo_ssbo_fast.h, taken whole as a cut for its mutants, over stub vk_internal.h and settings.h):
// the inline active-UB envelope and the 64x2-way ReadSpanTable, their guards and heat; and where memory, replay and draw
// keep its stamp and use it (draw()'s index and vertex binds do not).
#include "check.h"
#include "std_all.h"
#include "src_rules.h"
#include <random>
#include "vk_internal.h"
#include "cut/ubo_ssbo_header.inc"
namespace mkwvk {
#define EXPECT(x) CHECK_MESSAGE((x), #x)
struct FakePool {
    uint64_t lo = 0, hi = 0;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkBuffer mirror = VK_NULL_HANDLE;
    ReadSpanMirrorState mstate = ReadSpanMirrorState::None;
    uint64_t synced_epoch = 0;
    bool sparse = false;
    uint64_t sparse_block = 0x100000ull;
    std::vector<uint8_t> has{};
    std::vector<uint64_t> last_bound{};
    uint64_t heat = 0;
    ReadSpanPoolView view() {
        return {lo, hi, &heat, mirror, synced_epoch, mstate, sparse, sparse_block, has.data(), has.size(), last_bound.size()};
    }
};
static FakePool make_pool(uint64_t lo, uint64_t hi, VkBuffer buf, VkBuffer mirror, ReadSpanMirrorState mstate,
                          uint64_t synced_epoch, bool sparse, uint8_t default_has = 1) {
    FakePool p;
    p.lo = lo;
    p.hi = hi;
    p.buffer = buf;
    p.mirror = mirror;
    p.mstate = mstate;
    p.synced_epoch = synced_epoch;
    p.sparse = sparse;
    if (sparse) {
        size_t n = (size_t)((hi - lo + p.sparse_block - 1) / p.sparse_block);
        p.has.assign(n, default_has);
        p.last_bound.assign(n, 0);
    }
    return p;
}
static bool g_mirror_on = true;
static bool g_mirror_upload = true;
static uint64_t g_mirror_epoch = 1;
static uint64_t g_pools_gen = 1;
static std::vector<FakePool> g_pools;
static uint64_t fake_stamp() {
    return g_pools_gen ^ (g_mirror_epoch * 0x9E3779B97F4A7C15ull) ^
           (g_mirror_upload ? 0xD6E8FEB86659FD93ull : 0ull);
}
static void sync_stamp() {
    g_bind_stamp_fast.store(fake_stamp(), std::memory_order_relaxed);
}
static FakePool* find_pool(uint64_t gpu, uint64_t size) {
    uint64_t guest = gpu >= (1ull << 40) ? (gpu & ((1ull << 40) - 1)) : gpu;
    for (auto& p : g_pools) {
        if (guest >= p.lo && guest <= p.hi && size <= p.hi - guest) return &p;
    }
    return nullptr;
}
static bool pool_sparse_has(const FakePool& p, uint64_t off, uint64_t size) {
    if (!p.sparse) return true;
    const size_t n = p.has.size();
    const size_t a = (size_t)std::min<uint64_t>(off / p.sparse_block, n);
    const size_t e = size ? (size_t)std::min<uint64_t>((off + size - 1) / p.sparse_block + 1, n) : a;
    if (a >= e || e > n) return false;
    for (size_t i = a; i < e; i++) {
        if (!p.has[i]) return false;
    }
    return true;
}
static void select_bind_buf(const FakePool& p, uint64_t off, uint64_t size, VkBuffer& out_buf, bool& out_sparse_res) {
    if (!g_mirror_on || !g_mirror_upload || p.mstate == ReadSpanMirrorState::Refused ||
        p.mstate == ReadSpanMirrorState::Wanted || p.mstate == ReadSpanMirrorState::None) {
        out_buf = p.buffer;
        out_sparse_res = false;
        return;
    }
    if (p.mstate == ReadSpanMirrorState::On && (!p.sparse || pool_sparse_has(p, off, size))) {
        out_buf = p.mirror;
        out_sparse_res = p.sparse;
        return;
    }
    out_buf = p.buffer;
    out_sparse_res = false;
}
BufferRef gpu_buffer_bind(uint64_t gpu, uint64_t size, bool) {
    FakePool* p = find_pool(gpu, size);
    if (!p) return {};
    uint64_t guest = gpu >= (1ull << 40) ? (gpu & ((1ull << 40) - 1)) : gpu;
    uint64_t off = guest - p->lo;
    std::atomic_ref<uint64_t>(p->heat).fetch_add(read_span_heat_of(size), std::memory_order_relaxed);
    VkBuffer buf = VK_NULL_HANDLE;
    bool sparse_res = false;
    select_bind_buf(*p, off, size, buf, sparse_res);
    return {buf, off, size, 0};
}
BufferRef gpu_buffer_bind_with_span(uint64_t gpu, uint64_t size, ReadSpan* span_out) {
    if (span_out) *span_out = {};
    FakePool* p = find_pool(gpu, size);
    if (!p) return {};
    uint64_t guest = gpu >= (1ull << 40) ? (gpu & ((1ull << 40) - 1)) : gpu;
    uint64_t off = guest - p->lo;
    std::atomic_ref<uint64_t>(p->heat).fetch_add(read_span_heat_of(size), std::memory_order_relaxed);
    VkBuffer buf = VK_NULL_HANDLE;
    bool sparse_res = false;
    select_bind_buf(*p, off, size, buf, sparse_res);
    maybe_populate_read_span(span_out, p->view(), gpu, off, size, buf, sparse_res, fake_stamp(), g_mirror_on,
                             g_mirror_upload, g_mirror_epoch);
    return {buf, off, size, 0};
}

TEST_CASE("ReadSpanTable: O(1) buckets, 2-way MRU, 1 MB crossings, stamps, overflow-safe bounds") {
    static_assert(alignof(ReadSpanTable) == 64);
    static_assert(ReadSpanTable::kBuckets == 64);
    ReadSpanTable table{};
    sync_stamp();
    const uint64_t st1 = g_bind_stamp_fast.load(std::memory_order_relaxed);
    BufferRef out{};
    EXPECT(!table.lookup(0x100000, 64, st1, out));
    table.insert(0x100000, {0x100000, 0x200000, 0x100000, (VkBuffer)0xAAA1, st1, nullptr});
    EXPECT(table.lookup(0x100000, 256, st1, out));
    EXPECT(out.buffer == (VkBuffer)0xAAA1 && out.offset == 0 && out.size == 256);
    EXPECT(table.lookup(0x123400, 128, st1, out));
    EXPECT(out.buffer == (VkBuffer)0xAAA1 && out.offset == 0x23400 && out.size == 128);
    EXPECT(table.lookup(0x1FFF00, 0x100, st1, out));
    EXPECT(out.buffer == (VkBuffer)0xAAA1 && out.offset == 0xFFF00 && out.size == 0x100);
    table.insert(0x5301000, {0x5300000, 0x5400000, 0x5000000, (VkBuffer)0xAAA2, st1, nullptr});
    EXPECT(table.lookup(0x5301200, 64, st1, out));
    EXPECT(out.buffer == (VkBuffer)0xAAA2 && out.offset == 0x301200 && out.size == 64);
    ReadSpan wide{0x0100000, 0x0500000, 0x0100000, (VkBuffer)0xAAA3, st1, nullptr};
    table.insert(0x01FF800, wide);
    EXPECT(table.lookup(0x01FF800, 0x1000, st1, out));
    EXPECT(out.buffer == (VkBuffer)0xAAA3 && out.offset == 0xFF800 && out.size == 0x1000);
    EXPECT(!table.lookup(0x0280000, 0x100, st1, out));
    table.insert(0x0280000, wide);
    EXPECT(table.lookup(0x0280400, 0x200, st1, out));
    EXPECT(out.buffer == (VkBuffer)0xAAA3 && out.offset == 0x180400 && out.size == 0x200);
    EXPECT(table.lookup(0x02FFF00, 0x400, st1, out));
    EXPECT(out.buffer == (VkBuffer)0xAAA3 && out.offset == 0x1FFF00 && out.size == 0x400);
    EXPECT(!table.lookup(0x0FFFF0, 32, st1, out));
    EXPECT(!table.lookup(0x0500000, 16, st1, out));
    EXPECT(!table.lookup(0x02FFF00, UINT64_MAX - 0x0200000, st1, out));
    EXPECT(!table.lookup(0x0100000, 0, st1, out));
    EXPECT(!table.lookup(0x0280000, 64, st1 + 1, out));
    table.insert((1ull << 40), {(1ull << 40), (1ull << 40) + 0x10000, (1ull << 40), (VkBuffer)0xBAD1, st1, nullptr});
    EXPECT(!table.lookup((1ull << 40) + 0x100, 64, st1, out));
    std::memset(&table, 0, sizeof table);
    const uint64_t a0 = 0x00100000ull, a1 = 0x04100000ull, a2 = 0x08100000ull;
    table.insert(a0, {a0, a0 + 0x100000, a0, (VkBuffer)0xB000, st1, nullptr});
    table.insert(a1, {a1, a1 + 0x100000, a1, (VkBuffer)0xB001, st1, nullptr});
    EXPECT(table.lookup(a0 + 0x40, 64, st1, out));
    EXPECT(out.buffer == (VkBuffer)0xB000 && out.offset == 0x40);
    table.insert(a2, {a2, a2 + 0x100000, a2, (VkBuffer)0xB002, st1, nullptr});
    EXPECT(table.lookup(a0 + 0x80, 64, st1, out));
    EXPECT(out.buffer == (VkBuffer)0xB000 && out.offset == 0x80);
    EXPECT(!table.lookup(a1 + 0x40, 64, st1, out));
    EXPECT(table.lookup(a2 + 0x40, 64, st1, out));
    EXPECT(out.buffer == (VkBuffer)0xB002 && out.offset == 0x40);
    g_mirror_upload = false;
    sync_stamp();
    const uint64_t st2 = g_bind_stamp_fast.load(std::memory_order_relaxed);
    EXPECT(st2 != st1);
    EXPECT(!table.lookup(a0 + 0x40, 64, st2, out));
    table.insert(a0, {a0, a0 + 0x100000, a0, (VkBuffer)0xC000, st2, nullptr});
    EXPECT(table.lookup(a0 + 0x40, 64, st2, out));
    EXPECT(out.buffer == (VkBuffer)0xC000);
}

TEST_CASE("maybe_populate_read_span's sparse, sync and virtual-address guards") {
    g_pools.clear();
    g_mirror_on = true;
    g_mirror_upload = true;
    g_mirror_epoch = 5;
    g_pools_gen = 3;
    sync_stamp();
    g_pools.push_back(make_pool(0x1000000, 0x2000000, (VkBuffer)0xA1, (VkBuffer)0xB1, ReadSpanMirrorState::On, 5, false));
    g_pools.push_back(make_pool(0x2000000, 0x3000000, (VkBuffer)0xA2, (VkBuffer)0xB2, ReadSpanMirrorState::On, 5, true, 1));
    g_pools.push_back(make_pool(0x3000000, 0x4000000, (VkBuffer)0xA3, VK_NULL_HANDLE, ReadSpanMirrorState::Wanted, 0, false));
    g_pools.push_back(make_pool(0x4000000, 0x5000000, (VkBuffer)0xA4, VK_NULL_HANDLE, ReadSpanMirrorState::Refused, 0, false));
    g_pools.push_back(make_pool(0x5000000, 0x6000000, (VkBuffer)0xA5, (VkBuffer)0xB5, ReadSpanMirrorState::On, 4, false));
    ReadSpan span{};
    BufferRef r = gpu_buffer_bind_with_span(0x1000400, 256, &span);
    EXPECT(r.buffer == (VkBuffer)0xB1 && r.offset == 0x400);
    EXPECT(span.buf == (VkBuffer)0xB1 && span.lo == 0x1000000 && span.hi == 0x2000000 && span.pool_base == 0x1000000);
    EXPECT(span.heat_ptr == &g_pools[0].heat);
    span = {};
    r = gpu_buffer_bind_with_span(0x2300400, 256, &span);
    EXPECT(r.buffer == (VkBuffer)0xB2 && r.offset == 0x300400);
    EXPECT(span.buf == (VkBuffer)0xB2 && span.lo == 0x2300000 && span.hi == 0x2400000 && span.pool_base == 0x2000000);
    EXPECT(span.heat_ptr == &g_pools[1].heat);
    g_pools[1].has[3] = 0;
    span = {};
    r = gpu_buffer_bind_with_span(0x2300400, 256, &span);
    EXPECT(r.buffer == (VkBuffer)0xA2);
    EXPECT(span.buf == VK_NULL_HANDLE);
    span = {};
    maybe_populate_read_span(&span, g_pools[1].view(), 0x2300400, 0x300400, 256, (VkBuffer)0xB2, true, fake_stamp(),
                             g_mirror_on, g_mirror_upload, g_mirror_epoch);
    EXPECT(span.buf == VK_NULL_HANDLE);
    span = {};
    maybe_populate_read_span(&span, g_pools[1].view(), 0x22FFF00, 0x2FFF00, 0x400, (VkBuffer)0xB2, true, fake_stamp(),
                             g_mirror_on, g_mirror_upload, g_mirror_epoch);
    EXPECT(span.buf == VK_NULL_HANDLE);
    g_pools[1].has[3] = 1;
    span = {};
    maybe_populate_read_span(&span, g_pools[1].view(), 0x2300400, 0x300400, 256, (VkBuffer)0xA2, true, fake_stamp(),
                             g_mirror_on, g_mirror_upload, g_mirror_epoch);
    EXPECT(span.buf == VK_NULL_HANDLE);
    g_pools[1].last_bound.resize(2);
    span = {};
    maybe_populate_read_span(&span, g_pools[1].view(), 0x2300400, 0x300400, 256, (VkBuffer)0xB2, true, fake_stamp(),
                             g_mirror_on, g_mirror_upload, g_mirror_epoch);
    EXPECT(span.buf == VK_NULL_HANDLE);
    g_pools[1].last_bound.assign(g_pools[1].has.size(), 0);
    span = {};
    r = gpu_buffer_bind_with_span(0x3000400, 256, &span);
    EXPECT(r.buffer == (VkBuffer)0xA3);
    EXPECT(span.buf == VK_NULL_HANDLE);
    span = {};
    r = gpu_buffer_bind_with_span(0x4000400, 256, &span);
    EXPECT(r.buffer == (VkBuffer)0xA4);
    EXPECT(span.buf == (VkBuffer)0xA4 && span.lo == 0x4000000 && span.hi == 0x5000000 && span.pool_base == 0x4000000);
    span = {};
    r = gpu_buffer_bind_with_span(0x5000400, 256, &span);
    EXPECT(span.buf == VK_NULL_HANDLE);
    span = {};
    maybe_populate_read_span(&span, g_pools[4].view(), 0x5000400, 0x400, 256, (VkBuffer)0xB5, false, fake_stamp(),
                             g_mirror_on, g_mirror_upload, g_mirror_epoch);
    EXPECT(span.buf == VK_NULL_HANDLE);
    g_pools[1].synced_epoch = 4;
    span = {};
    maybe_populate_read_span(&span, g_pools[1].view(), 0x2300400, 0x300400, 256, (VkBuffer)0xB2, true, fake_stamp(),
                             g_mirror_on, g_mirror_upload, g_mirror_epoch);
    EXPECT(span.buf == VK_NULL_HANDLE);
    g_pools[1].synced_epoch = 5;
    span = {};
    r = gpu_buffer_bind_with_span((1ull << 40) + 0x1000400, 256, &span);
    EXPECT(r.buffer == (VkBuffer)0xB1);
    EXPECT(span.buf == VK_NULL_HANDLE);
    span = {};
    maybe_populate_read_span(&span, g_pools[0].view(), 0x1000400, 0x400, 256, (VkBuffer)0xB1, false, fake_stamp() + 1,
                             g_mirror_on, g_mirror_upload, g_mirror_epoch);
    EXPECT(span.buf == VK_NULL_HANDLE);
}

TEST_CASE("the span table counts heat on a hit as a bind does, not in check mode") {
    g_pools.clear();
    g_mirror_on = true;
    g_mirror_upload = true;
    g_mirror_epoch = 7;
    g_pools_gen = 4;
    sync_stamp();
    g_pools.push_back(make_pool(0x00100000ull, 0x02100000ull, (VkBuffer)0xA10, (VkBuffer)0xB10, ReadSpanMirrorState::On, 7, false));
    g_pools.push_back(make_pool(0x04100000ull, 0x06100000ull, (VkBuffer)0xA20, (VkBuffer)0xB20, ReadSpanMirrorState::On, 7, true, 1));
    FakePool shadow0 = make_pool(0x00100000ull, 0x02100000ull, (VkBuffer)0xA10, (VkBuffer)0xB10, ReadSpanMirrorState::On, 7, false);
    FakePool shadow1 = make_pool(0x04100000ull, 0x06100000ull, (VkBuffer)0xA20, (VkBuffer)0xB20, ReadSpanMirrorState::On, 7, true, 1);
    ReadSpanTable table{};
    const uint64_t stamp = g_bind_stamp_fast.load(std::memory_order_relaxed);
    auto run_fast = [&](uint64_t addr, uint64_t sz, bool count_heat) {
        BufferRef out{};
        if (table.lookup(addr, sz, stamp, out, count_heat)) return out;
        ReadSpan span{};
        out = gpu_buffer_bind_with_span(addr, sz, &span);
        if (span.buf != VK_NULL_HANDLE) table.insert(addr, span);
        return out;
    };
    const std::pair<uint64_t, uint64_t> seq[] = {
        {0x00100000ull, 256},             // miss pool 0
        {0x00104000ull, 512},             // way 0 hit pool 0
        {0x00108000ull, 2ull << 20},      // way 0 hit pool 0, capped at 1 MB
        {0x04100000ull, 1024},            // miss pool 1 (demotes pool 0 to way 1)
        {0x0010C000ull, 4096},            // way 1 hit pool 0 (MRU swap + heat!)
        {0x04120000ull, 8192},            // way 1 hit pool 1 (MRU swap + heat!)
    };
    for (const auto& [addr, sz] : seq) {
        run_fast(addr, sz, true);
        FakePool& sh = (addr < 0x04100000ull) ? shadow0 : shadow1;
        sh.heat += read_span_heat_of(sz);
    }
    EXPECT(g_pools[0].heat == shadow0.heat);
    EXPECT(g_pools[1].heat == shadow1.heat);
    EXPECT(g_pools[0].heat == 256 + 512 + read_span_heat_cap() + 4096);
    EXPECT(g_pools[1].heat == 1024 + 8192);
    const uint64_t before = g_pools[0].heat;
    BufferRef chk{};
    EXPECT(table.lookup(0x0010D000ull, 64, stamp, chk, false));
    EXPECT(g_pools[0].heat == before);
}

TEST_CASE("UbActiveEnvelope: push, prune, overflow, against a 2000-op oracle") {
    g_ub_active.set(0, UINT64_MAX, 0);
    EXPECT(!ub_active_may_overlap(0x1000, 256));
    EXPECT(!ub_active_may_overlap(0, 64));
    g_ub_active.push(0x1000, 0x100);
    EXPECT(!ub_active_may_overlap(0x0F00, 0x100));
    EXPECT(!ub_active_may_overlap(0x1100, 0x100));
    EXPECT(ub_active_may_overlap(0x0FF0, 0x20));
    EXPECT(ub_active_may_overlap(0x10FF, 0x20));
    EXPECT(ub_active_may_overlap(0x1020, 0x40));
    EXPECT(ub_active_may_overlap(UINT64_MAX - 8, 16));
    EXPECT(ub_active_may_overlap(0x0800, 0));
    g_ub_active.push(0x5000, 0x200);
    EXPECT(!ub_active_may_overlap(0x0800, 0x800));
    EXPECT(!ub_active_may_overlap(0x5200, 0x100));
    EXPECT(ub_active_may_overlap(0x2000, 0x100));
    EXPECT(ub_active_may_overlap(0x5100, 0x100));
    g_ub_active.set(1, 0x5000, 0x5200);
    EXPECT(!ub_active_may_overlap(0x1000, 0x100));
    EXPECT(ub_active_may_overlap(0x5000, 0x10));
    g_ub_active.set(0, UINT64_MAX, 0);
    EXPECT(!ub_active_may_overlap(0x5000, 0x100));
    struct Upd { uint64_t lo, hi; };
    std::vector<Upd> list;
    std::mt19937_64 rng(0x8A008A00ull);
    for (int step = 0; step < 2000; step++) {
        uint32_t act = (uint32_t)(rng() % 10);
        if (act < 3) {
            uint64_t lo = (rng() % 200) * 0x100ull + 0x10000ull;
            uint64_t sz = (rng() % 8 + 1) * 0x40ull;
            list.push_back({lo, lo + sz});
            g_ub_active.push(lo, sz);
        } else if (act == 3 && !list.empty()) {
            size_t drop = (size_t)(rng() % list.size()) + 1;
            list.erase(list.begin(), list.begin() + (ptrdiff_t)drop);
            if (list.empty()) {
                g_ub_active.set(0, UINT64_MAX, 0);
            } else {
                uint64_t lo = UINT64_MAX, hi = 0;
                for (const auto& u : list) lo = std::min(lo, u.lo), hi = std::max(hi, u.hi);
                g_ub_active.set((uint32_t)list.size(), lo, hi);
            }
        }
        uint64_t qlo = (rng() % 240) * 0x100ull + 0x08000ull;
        uint64_t qsz = (rng() % 16 + 1) * 0x20ull;
        bool overlap_all = false;
        for (const auto& u : list) {
            if (u.lo < qlo + qsz && qlo < u.hi) overlap_all = true;
        }
        size_t first = list.size() > 2 ? list.size() / 2 : 0;
        bool overlap_cur = false;
        for (size_t i = first; i < list.size(); i++) {
            if (list[i].lo < qlo + qsz && qlo < list[i].hi) overlap_cur = true;
        }
        if (!ub_active_may_overlap(qlo, qsz)) {
            EXPECT(!overlap_all);
            EXPECT(!overlap_cur);
        }
    }
    g_ub_active.set(0, UINT64_MAX, 0);
}

TEST_CASE("HOS_AB modes 0/1/2 bind the same") {
    g_pools.clear();
    g_mirror_on = true;
    g_mirror_upload = true;
    g_mirror_epoch = 10;
    g_pools_gen = 2;
    sync_stamp();
    g_pools.push_back(make_pool(0x10000000ull, 0x12000000ull, (VkBuffer)0xAAA, (VkBuffer)0xBBB, ReadSpanMirrorState::On, 10, false));
    g_pools.push_back(make_pool(0x20000000ull, 0x21000000ull, (VkBuffer)0xCCC, VK_NULL_HANDLE, ReadSpanMirrorState::Refused, 0, false));
    g_pools.push_back(make_pool(0x24000000ull, 0x25000000ull, (VkBuffer)0xDDD, (VkBuffer)0xEEE, ReadSpanMirrorState::On, 10, true, 1));
    ReadSpanTable table{};
    std::mt19937_64 rng(0xAB8A1234ull);
    for (int rec = 0; rec < 15; rec++) {
        int mode = rec % 3;
        g_mirror_upload = false;
        sync_stamp();
        g_mirror_epoch++;
        g_mirror_upload = true;
        sync_stamp();
        for (int q = 0; q < 40; q++) {
            int pick = q % 3;
            uint64_t base = pick == 0 ? 0x10000000ull : (pick == 1 ? 0x20000000ull : 0x24000000ull);
            uint64_t addr = base + (rng() % 2048) * 256ull;
            uint64_t sz = 64 + (rng() % 8) * 16ull;
            BufferRef expected = gpu_buffer_bind(addr, sz, false);
            if (mode == 0) {
                EXPECT(expected.buffer != VK_NULL_HANDLE);
            } else {
                uint64_t stamp = g_bind_stamp_fast.load(std::memory_order_relaxed);
                BufferRef got{};
                bool hit = table.lookup(addr, sz, stamp, got, mode == 1);
                if (hit) {
                    EXPECT(got.buffer == expected.buffer && got.offset == expected.offset && got.size == expected.size);
                } else {
                    ReadSpan span{};
                    got = gpu_buffer_bind_with_span(addr, sz, &span);
                    EXPECT(got.buffer == expected.buffer && got.offset == expected.offset);
                    if (span.buf != VK_NULL_HANDLE) table.insert(addr, span);
                }
            }
        }
    }
}
} // namespace mkwvk

TEST_CASE("wiring: the stamp kept wherever the pools or mirrors change; the envelope kept; the binds that use it") {
    for (const char* f : {"vk_internal.h", "vk_shader.h", "vk_state.h", "vk_shader.cpp"})   // (no shader re-preparation)
        src_lacks(read_repo_file(std::string("gpu/vk/") + f), {"ubo_ssbo_fast", "RX_VK_UBO_SSBO_FAST"});
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp"), mem = read_repo_file("gpu/vk/vk_memory.cpp"),
                      replay = read_repo_file("gpu/vk/vk_replay.cpp");
    for (const std::string* s : {&draw, &mem, &replay}) CHECK(src_has(*s, "#include \"ubo_ssbo_fast.h\""));
    CHECK(src_has(read_repo_file("gpu/vk/switches.def"), "SW(RX_VK_UBO_SSBO_FAST,"));
    src_has_all(mem, {"BufferRef gpu_buffer_bind_with_span(", "maybe_populate_read_span("});
    CHECK(src_has(src_block(mem, "static uint64_t heat_of(uint64_t size) {"), "read_span_heat_of("));
    src_has_all(src_block(mem, "inline void maybe_populate_read_span(Pool& p, uint64_t gpu, uint64_t off, uint64_t size, VkBuffer buf,"),
                {"mkwvk::maybe_populate_read_span(", "&p.heat", "p.has.data()"});
    CHECK(src_has(src_block(mem, "uint64_t gpu_bind_stamp() {"), "calc_bind_stamp()"));
    for (const char* fn : {"void retire_pool(std::map<uint64_t, Pool>::iterator it) {", "void retired_imports_give_back() {",
                           "void mirror_free(Pool& p) {", "void imports_table_changed() {", "void memory_begin_submission() {",
                           "bool mirror_make(Pool& pool) {", "void sparse_grow_all(const std::vector<Pool*>& pools) {",
                           "void sparse_release() {", "void memory_end_submission(VkCommandBuffer cmd, uint64_t part) {"}) {
        CAPTURE(fn);
        CHECK(src_has(src_block(mem, fn), "update_bind_stamp_fast();"));
    }
    for (const char* fn : {"void imports_give_back() {", "void imports_dead_give_back() {"}) CHECK(src_has(src_block(mem, fn), "imports_table_changed();"));
    CHECK(src_has(replay, "g_ub_active.push("));
    for (const char* fn : {"void ub_prune(uint64_t done) {", "void bench_frame(int64_t presents, const nvn_tex* shown) {"})
        CHECK(src_has(src_block(replay, fn), "ub_active_recompute();"));
    CHECK(src_has(src_block(draw, "[[gnu::always_inline]] inline BufferRef fast_read_bind(uint64_t addr, uint64_t size) {"),
                  "tl_read_span_table.lookup(addr, size, stamp, cached, false)"));   // (check mode counts no heat twice)
    CHECK(src_has(src_block(draw, "void draw_begin_recording(int slot, VkCommandBuffer cmd, uint64_t value) {"), "ubo_ssbo_fast_begin_recording();"));
    std::string ur = src_block(draw, "VkDescriptorBufferInfo uniform_range(const NvnState& s, const Stage& st, uint32_t index) {");
    src_has_all(ur, {"ub_prog_key ? program_hooks_now() : nullptr", "fast_read_bind(u.addr, n)"});
    CHECK(ur.find("ub_active_may_overlap(") < ur.rfind("ub_overlay("));
    const std::string mod_note = "the grass system mod's Grass distance: game/mods/grass";
    if (ur.find(mod_note) != std::string::npos) ur.erase(ur.find(mod_note), mod_note.size());
    CHECK(!src_has(ur, "grass"));   // (Grass distance from the mods' constant hooks alone)
    src_has_all(src_block(draw, "void build_descriptors(const NvnState& s, const Program& p) {"), {"storage_binding(s, st, d, k, salign, have_cached_addr_size ? cached_words : nullptr)", "fast_read_bind(base, n)"});
    CHECK(!src_has(src_block(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {"), "fast_read_bind("));
}
