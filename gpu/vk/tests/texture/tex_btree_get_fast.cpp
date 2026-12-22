// RX_VK_TEX_BTREE_GET_FAST (tex_btree_get_fast.h, taken whole as a cut for its mutants): GpuWriteHistoryBTree and
// GpuOwnedBTree fuzzed against reference models, and TexGetMemo's 64x2 LRU, destroy_gen and raw keys.
#include "check.h"
#include "std_all.h"
#include <utility>
#include <random>
#include "gpu_write_history.h"
#include "cut/tex_btree_header.inc"
namespace mkwvk {
struct Texture {
    uint32_t id = 0;
};
}  // namespace mkwvk
using namespace mkwvk;
#define EXPECT(x) REQUIRE_MESSAGE((x), #x)
static uint64_t ref_gpu_owned_since(const std::map<uint64_t, std::pair<uint64_t, uint64_t>>& m,
                                    uint64_t gpu, uint64_t n) {
    uint64_t covered = 0, reach = gpu;
    uint64_t since = UINT64_MAX;
    auto it = m.upper_bound(gpu);
    if (it != m.begin()) --it;
    for (; it != m.end() && it->first < gpu + n; ++it) {
        const uint64_t a = std::max(it->first, gpu), b = std::min(it->second.first, gpu + n);
        if (b <= a) continue;
        since = std::min<uint64_t>(since, it->second.second);
        if (b > std::max(a, reach)) covered += b - std::max(a, reach), reach = b;
    }
    return covered >= n && since != UINT64_MAX ? std::max<uint64_t>(since, 1) : 0;
}
static void ref_gpu_owned_insert(std::map<uint64_t, std::pair<uint64_t, uint64_t>>& m,
                                 uint64_t lo, uint64_t hi, uint64_t gen) {
    if (lo >= hi) return;
    for (auto it = m.lower_bound(lo); it != m.end() && it->first < hi;)
        it = it->second.first <= hi ? m.erase(it) : std::next(it);
    m[lo] = {hi, gen};
    if (m.size() > 65536) m.erase(m.begin());
}
static void ref_gpu_owned_erase_contained(std::map<uint64_t, std::pair<uint64_t, uint64_t>>& m,
                                          uint64_t lo, uint64_t hi) {
    for (auto it = m.lower_bound(lo); it != m.end() && it->first < hi;)
        it = it->second.first <= hi ? m.erase(it) : std::next(it);
}

TEST_CASE("GpuWriteHistoryBTree answers as GpuWriteHistory over a 20,000-op fuzz") {
    GpuWriteHistory ref;
    GpuWriteHistoryBTree bt;
    std::mt19937_64 rng(0x16A001ULL);
    struct Img {
        uint32_t id;
        uint64_t lo;
        uint64_t hi;
    };
    std::vector<Img> imgs;
    uint32_t next_id = 1;
    uint64_t cur_val = 1;
    uint64_t completed = 0;
    for (int i = 0; i < 420; ++i) {
        const uint64_t lo = static_cast<uint64_t>(i) * 0x2000ULL;
        const uint64_t hi = lo + 0x1000ULL;
        const uint64_t v = (i % 5) + 1;
        ref.record(lo, hi, v);
        bt.record(lo, hi, v);
    }
    completed = 5;
    ref.complete(completed);
    bt.complete(completed);
    EXPECT(bt.leaf_count() >= 4);
    for (int op = 0; op < 20000; ++op) {
        const uint64_t kind = rng() % 100;
        if (kind < 40) {
            const bool wide = (rng() % 20) == 0;
            const uint64_t lo = (rng() % 500) * 0x1000ULL;
            const uint64_t len = wide ? ((rng() % 220 + 20) * 0x1000ULL) : ((rng() % 8 + 1) * 0x1000ULL);
            const uint64_t hi = lo + len;
            const uint64_t val = cur_val + (rng() % 4);
            const uint64_t seg = rng() % 2;
            ref.record(lo, hi, val, seg);
            bt.record(lo, hi, val, seg);
        } else if (kind < 50) {
            cur_val += (rng() % 3) + 1;
            completed += (rng() % 3) + 1;
            ref.complete(completed);
            bt.complete(completed);
        } else if (kind < 62) {
            const uint32_t id = next_id++;
            const uint64_t lo = (rng() % 500) * 0x1000ULL;
            static const uint64_t sizes[4] = {0x4000ULL, 0x100000ULL, 0x1000000ULL, 0x20000000ULL};
            const uint64_t hi = lo + sizes[rng() % 4];
            ref.watch(id, lo, hi);
            bt.watch(id, lo, hi);
            imgs.push_back({id, lo, hi});
        } else if (kind < 70 && !imgs.empty()) {
            const auto& im = imgs[rng() % imgs.size()];
            const uint64_t val = cur_val + (rng() % 3);
            ref.drew(im.id, im.lo, im.hi, val);
            bt.drew(im.id, im.lo, im.hi, val);
        } else if (kind < 76 && !imgs.empty()) {
            const size_t idx = rng() % imgs.size();
            const auto im = imgs[idx];
            ref.forget(im.id, im.lo, im.hi);
            bt.forget(im.id, im.lo, im.hi);
            imgs[idx] = imgs.back();
            imgs.pop_back();
        } else if (kind < 96) {
            if (!imgs.empty() && (rng() % 3) == 0) {
                const auto& im = imgs[rng() % imgs.size()];
                EXPECT(bt.newest(im.lo, im.hi, im.id) == ref.newest(im.lo, im.hi, im.id));
            } else {
                const uint64_t lo = (rng() % 550) * 0x1000ULL;
                const uint64_t hi = lo + (rng() % 40 + 1) * 0x1000ULL;
                EXPECT(bt.newest(lo, hi) == ref.newest(lo, hi));
            }
        } else {
            GpuWriteHistory tmp_ref;
            bt.sync_to(tmp_ref);
            GpuWriteHistoryBTree tmp_bt;
            tmp_bt.sync_from(ref);
            for (int q = 0; q < 20; ++q) {
                const uint64_t lo = (rng() % 550) * 0x1000ULL;
                const uint64_t hi = lo + (rng() % 30 + 1) * 0x1000ULL;
                EXPECT(tmp_ref.newest(lo, hi) == ref.newest(lo, hi));
                EXPECT(tmp_bt.newest(lo, hi) == ref.newest(lo, hi));
            }
            if ((rng() % 2) == 0) {
                bt.sync_from(ref);
            } else {
                bt.sync_to(ref);
            }
        }
    }
    {
        GpuWriteHistory r2;
        GpuWriteHistoryBTree b2;
        for (int i = 0; i < 500; ++i) {
            const uint64_t lo = static_cast<uint64_t>(i) * 0x1000ULL;
            r2.record(lo, lo + 0x800ULL, (i % 3) + 1);
            b2.record(lo, lo + 0x800ULL, (i % 3) + 1);
        }
        r2.complete(10);
        b2.complete(10);
        r2.record(0x100ULL, 0x400ULL, 11);
        b2.record(0x100ULL, 0x400ULL, 11);
        r2.record(0x1100ULL, 0x1400ULL, 2);
        b2.record(0x1100ULL, 0x1400ULL, 2);
        r2.record(0x40000ULL, 0x160000ULL, 12);
        b2.record(0x40000ULL, 0x160000ULL, 12);
        r2.complete(20);
        b2.complete(20);
        EXPECT(b2.finished_size() == 215);
        for (uint64_t a = 0; a < 500 * 0x1000ULL; a += 0x400ULL) {
            EXPECT(b2.newest(a, a + 0x400ULL) == r2.newest(a, a + 0x400ULL));
        }
    }
}

// A leaf's first span cut short at its start by a write the leaf before took in (absorbed into its last span, or inserted
// there): the leaf's min_lo has to follow, or newest() picks it for addresses that are now the leaf before's, steps back
// one span only, and misses the write (a GPU write into a texture's storage not seen: the texture not read again).
// Both places publish cuts one: the leaf's own and the neighbour's (c == 0 absorbed, c == 1 inserted)
TEST_CASE("GpuWriteHistoryBTree: a leaf's first span clipped at its start keeps newest() right") {
    for (int c = 0; c < 2; ++c) {
        CAPTURE(c);
        GpuWriteHistory ref;
        GpuWriteHistoryBTree bt;
        // 128 spans, values 1 and 2 in turn: sync_from packs 64 a leaf, [0x3F00, 0x3F80) v2 ends L0, [0x4000, 0x4080) v1 starts L1
        for (int i = 0; i < 128; ++i) {
            const uint64_t lo = static_cast<uint64_t>(i) * 0x100ULL;
            ref.record(lo, lo + 0x80ULL, (i % 2) + 1);
        }
        ref.complete(2);
        bt.sync_from(ref);
        CHECK(bt.leaf_count() == 2);
        const uint64_t steps[3][3] = {
            {c == 0 ? 0x3F80ULL : 0x3E80ULL, 0x4040ULL, c == 0 ? 2ULL : 3ULL},
            {c == 0 ? 0x4010ULL : 0x4020ULL, 0x4030ULL, 4},   // (a write between L1's old start and its new one)
            {0x4012ULL, 0x4014ULL, 5},
        };
        for (const auto& st : steps) {
            ref.record(st[0], st[1], st[2]);
            bt.record(st[0], st[1], st[2]);
            ref.complete(st[2]);
            bt.complete(st[2]);
            for (uint64_t a = 0x3E00ULL; a < 0x4200ULL; a += 2)
                CHECK(bt.newest(a, a + 2) == ref.newest(a, a + 2));
        }
    }
}

TEST_CASE("GpuWriteHistoryBTree: eviction keeps the floor; overflow") {
    GpuWriteHistory ref;
    GpuWriteHistoryBTree bt;
    const std::size_t N = GpuWriteHistoryBTree::max_ranges + 300;
    for (std::size_t i = 0; i < N; ++i) {
        const uint64_t lo = static_cast<uint64_t>(i) * 0x2000ULL;
        const uint64_t v = (i < 200) ? 100ULL : (i < 350 ? 200ULL : 50ULL);
        ref.record(lo, lo + 0x1000ULL, v);
        bt.record(lo, lo + 0x1000ULL, v);
        if ((i % 4096) == 4095) {
            ref.complete(300);
            bt.complete(300);
        }
    }
    ref.complete(300);
    bt.complete(300);
    EXPECT(bt.finished_size() == GpuWriteHistoryBTree::max_ranges);
    EXPECT(bt.newest(0x100000000ULL, 0x100001000ULL) == ref.newest(0x100000000ULL, 0x100001000ULL));
    EXPECT(bt.newest(0x100000000ULL, 0x100001000ULL) == 200ULL);
    GpuWriteHistory ref_copy;
    bt.sync_to(ref_copy);
    EXPECT(ref_copy.newest(0x100000000ULL, 0x100001000ULL) == 200ULL);
    GpuWriteHistoryBTree bt_copy;
    bt_copy.sync_from(ref_copy);
    EXPECT(bt_copy.newest(0x100000000ULL, 0x100001000ULL) == 200ULL);
    GpuWriteHistory oref;
    GpuWriteHistoryBTree obt;
    for (std::size_t i = 0; i < GpuWriteHistoryBTree::max_ranges + 50; ++i) {
        const uint64_t lo = static_cast<uint64_t>(i) * 0x2000ULL;
        const uint64_t val = (i < GpuWriteHistoryBTree::max_ranges) ? 10ULL : (15ULL + (i - GpuWriteHistoryBTree::max_ranges));
        oref.record(lo, lo + 0x1000ULL, val);
        obt.record(lo, lo + 0x1000ULL, val);
    }
    oref.complete(25);
    obt.complete(25);
    EXPECT(obt.newest(0xFFFFFFFF0000ULL, 0xFFFFFFFF1000ULL) == oref.newest(0xFFFFFFFF0000ULL, 0xFFFFFFFF1000ULL));
    EXPECT(obt.newest(0xFFFFFFFF0000ULL, 0xFFFFFFFF1000ULL) == 25ULL);
    oref.complete(100);
    obt.complete(100);
    EXPECT(obt.newest(0xFFFFFFFF0000ULL, 0xFFFFFFFF1000ULL) == oref.newest(0xFFFFFFFF0000ULL, 0xFFFFFFFF1000ULL));
}

TEST_CASE("GpuOwnedBTree answers as a std::map over a 20,000-op fuzz, its MRU and eviction") {
    std::map<uint64_t, std::pair<uint64_t, uint64_t>> ref;
    GpuOwnedBTree bt;
    std::mt19937_64 rng(0x16A002ULL);
    for (int i = 0; i < 360; ++i) {
        const uint64_t lo = static_cast<uint64_t>(i) * 0x2000ULL;
        const uint64_t hi = lo + 0x1000ULL;
        ref_gpu_owned_insert(ref, lo, hi, 1);
        bt.insert(lo, hi, 1);
    }
    EXPECT(bt.leaf_count() >= 3);
    uint64_t gen = 2;
    for (int op = 0; op < 20000; ++op) {
        const uint64_t kind = rng() % 100;
        if (kind < 40) {
            const bool repeat = (rng() % 3) == 0;
            const uint64_t lo = repeat ? ((rng() % 20) * 0x2000ULL) : ((rng() % 400) * 0x1000ULL);
            const uint64_t hi = repeat ? (lo + 0x1000ULL) : (lo + ((rng() % 64) + 1) * 0x1000ULL);
            ++gen;
            ref_gpu_owned_insert(ref, lo, hi, gen);
            bt.insert(lo, hi, gen);
            EXPECT(bt.size() == ref.size());
        } else if (kind < 50) {
            const uint64_t lo = (rng() % 400) * 0x1000ULL;
            const uint64_t hi = lo + ((rng() % 80) + 1) * 0x1000ULL;
            ref_gpu_owned_erase_contained(ref, lo, hi);
            bt.erase_contained(lo, hi);
            EXPECT(bt.size() == ref.size());
        } else if (kind < 65) {
            const uint64_t lo = (rng() % 400) * 0x1000ULL;
            const uint64_t hi = lo + ((rng() % 4) + 1) * 0x1000ULL;
            auto it = ref.find(lo);
            const bool expected = (it != ref.end() && it->second.first == hi);
            EXPECT(bt.has_exact(lo, hi) == expected);
        } else if (kind < 95) {
            const uint64_t gpu = (rng() % 420) * 0x1000ULL;
            const uint64_t n = (rng() % 12 + 1) * 0x1000ULL;
            EXPECT(bt.owned_since(gpu, n) == ref_gpu_owned_since(ref, gpu, n));
        } else {
            std::map<uint64_t, std::pair<uint64_t, uint64_t>> tmp_ref;
            bt.sync_to(tmp_ref);
            EXPECT(tmp_ref == ref);
            GpuOwnedBTree tmp_bt;
            tmp_bt.sync_from(ref);
            EXPECT(tmp_bt.size() == ref.size());
            if ((rng() % 2) == 0) bt.sync_from(ref);
            else bt.sync_to(ref);
        }
    }
    std::map<uint64_t, std::pair<uint64_t, uint64_t>> eref;
    GpuOwnedBTree ebt;
    for (std::size_t i = 0; i < GpuOwnedBTree::max_entries + 200; ++i) {
        const uint64_t lo = static_cast<uint64_t>(i) * 0x2000ULL;
        const uint64_t hi = lo + 0x1000ULL;
        ref_gpu_owned_insert(eref, lo, hi, i + 1);
        ebt.insert(lo, hi, i + 1);
    }
    EXPECT(ebt.size() == GpuOwnedBTree::max_entries);
    std::map<uint64_t, std::pair<uint64_t, uint64_t>> synced;
    ebt.sync_to(synced);
    EXPECT(synced == eref);
    EXPECT(!ebt.has_exact(0, 0x1000ULL));
    EXPECT(ebt.has_exact(200ULL * 0x2000ULL, 200ULL * 0x2000ULL + 0x1000ULL));
}

TEST_CASE("TexGetMemo: 64x2 LRU, destroy_gen, raw keys") {
    TexGetMemo memo{};
    Texture t1{1}, t2{2}, t3{3};
    TexGetKey k1{0x100000ULL, 256, 256, 1, 1, 0, 0x25, 1, 1, 4, 0, 0};
    uint64_t dgen = 1;
    EXPECT(memo.lookup(k1, dgen) == nullptr);
    memo.store(k1, &t1, dgen);
    EXPECT(memo.lookup(k1, dgen) == &t1);
    ++dgen;
    EXPECT(memo.lookup(k1, dgen) == nullptr);
    memo.store(k1, &t2, dgen);
    EXPECT(memo.lookup(k1, dgen) == &t2);
    for (int f = 0; f < 12; ++f) {
        TexGetKey other = k1;
        switch (f) {
        case 0: other.gpu += 0x1000; break;
        case 1: other.width += 1; break;
        case 2: other.height += 1; break;
        case 3: other.depth += 1; break;
        case 4: other.levels += 1; break;
        case 5: other.stride += 64; break;
        case 6: other.format += 1; break;
        case 7: other.target += 1; break;
        case 8: other.samples += 1; break;
        case 9: other.tile_h += 1; break;
        case 10: other.tile_d += 1; break;
        case 11: other.is_linear = 1; break;
        }
        EXPECT(memo.lookup(other, dgen) == nullptr);
    }
    TexGetKey kl1{0x200000ULL, 128, 128, 1, 1, 0, 0x25, 1, 1, 0, 0, 1};
    TexGetKey kl2 = kl1;
    kl2.is_linear = 2;
    memo.store(kl1, &t1, dgen);
    EXPECT(memo.lookup(kl1, dgen) == &t1);
    EXPECT(memo.lookup(kl2, dgen) == nullptr);
    const std::size_t target_set = TexGetMemo::set_of(k1);
    std::vector<TexGetKey> same_set;
    for (uint64_t g = 0x300000ULL; same_set.size() < 3; g += 0x1000ULL) {
        TexGetKey cand = k1;
        cand.gpu = g;
        if (TexGetMemo::set_of(cand) == target_set) same_set.push_back(cand);
    }
    memo.invalidate();
    memo.store(same_set[0], &t1, dgen);
    memo.store(same_set[1], &t2, dgen);
    EXPECT(memo.lookup(same_set[0], dgen) == &t1);
    memo.store(same_set[2], &t3, dgen);
    EXPECT(memo.lookup(same_set[0], dgen) == &t1);
    EXPECT(memo.lookup(same_set[2], dgen) == &t3);
    EXPECT(memo.lookup(same_set[1], dgen) == nullptr);
}

template<class History>
static void check_upload_ranges() {
    History h;
    using Runs = std::vector<std::pair<uint64_t, uint64_t>>;
    auto ranges = [&](uint64_t since) {
        Runs out;
        h.changed_ranges(100, 200, since, out);
        return out;
    };
    h.watch(1, 100, 200);
    h.record(120, 130, 1);
    h.drew(1, 100, 200, 2);
    h.record(90, 105, 3);
    h.record(105, 110, 4);
    h.record(190, 220, 5);
    h.complete(4);
    CHECK(h.newest(100, 200, 1) == 3);
    CHECK(ranges(0) == Runs({{0, 10}, {20, 30}}));
    CHECK(ranges(4).empty());
    h.complete(5);
    CHECK(ranges(4) == Runs({{90, 100}}));
}
TEST_CASE("GPU upload ranges clip and coalesce only completed writes") {
    check_upload_ranges<GpuWriteHistory>();
    check_upload_ranges<GpuWriteHistoryBTree>();
}
