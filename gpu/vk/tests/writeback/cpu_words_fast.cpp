// RX_VK_WB_CPU_WORDS_FAST (wb_cpu_words_fast.h, whole as a cut for its mutants): the page-word set cuts write-back runs
// as vk_memory.cpp's sorted cpu_words did (the model below), through resets, rehashes and mode changes; sparse_all_present
// agrees with sparse_mirror::clip; and the switch's values.
#include "check.h"
#include <algorithm>
#include "cut/wb_cpu_words_fast.inc"
#include "sparse_mirror.h"

using namespace mkwvk::wb_cpu_words_fast;

struct Copy {
    uint64_t srcOffset, dstOffset, size;
    bool operator==(const Copy& o) const { return srcOffset == o.srcOffset && dstOffset == o.dstOffset && size == o.size; }
};
using Runs = std::vector<Copy>;

struct Baseline {   // (vk_memory.cpp's cpu_words, cpu_words_recent, cpu_words_new before the page set)
    std::vector<uint64_t> words, recent, fresh;
    static void merge_into(std::vector<uint64_t>& into, const uint64_t* b, const uint64_t* e) {
        const size_t mid = into.size();
        into.insert(into.end(), b, e);
        std::inplace_merge(into.begin(), into.begin() + (ptrdiff_t)mid, into.end());
    }
    void merge() {
        if (fresh.empty()) return;
        std::sort(fresh.begin(), fresh.end());
        fresh.erase(std::unique(fresh.begin(), fresh.end()), fresh.end());
        size_t n = 0;
        for (const uint64_t w : fresh)
            if (!std::binary_search(words.begin(), words.end(), w) && !std::binary_search(recent.begin(), recent.end(), w))
                fresh[n++] = w;
        if (n) merge_into(recent, fresh.data(), fresh.data() + n);
        if (recent.size() > std::max<size_t>(4096, words.size() / 8)) {
            merge_into(words, recent.data(), recent.data() + recent.size());
            recent.clear();
        }
        fresh.clear();
    }
    void clear() { words.clear(), recent.clear(), fresh.clear(); }
    void insert_range(uint64_t guest, uint64_t size) {
        if (words.size() + recent.size() + fresh.size() > 65536) {
            merge();
            if (words.size() + recent.size() > 65536) words.clear(), recent.clear();
        }
        for (uint64_t a = guest & ~7ull; a < guest + size; a += 8) fresh.push_back(a);
    }
    void cut_runs(uint64_t pool_lo, Runs& runs) {
        merge();
        if (words.empty() && recent.empty()) return;
        Runs out;
        for (const Copy& r : runs) {
            uint64_t at = r.srcOffset;
            const uint64_t end = r.srcOffset + r.size, first = (pool_lo + at) & ~7ull, last = pool_lo + end;
            auto a = std::lower_bound(words.begin(), words.end(), first);
            auto b = std::lower_bound(recent.begin(), recent.end(), first);
            for (;;) {
                const bool in_a = a != words.end() && *a < last, in_b = b != recent.end() && *b < last;
                if (!in_a && !in_b) break;
                const uint64_t w = (in_a && (!in_b || *a < *b) ? *a++ : *b++) - pool_lo;
                if (w > at) out.push_back({at, at, w - at});
                at = std::max(at, w + 8);
            }
            if (end > at) out.push_back({at, at, end - at});
        }
        runs.swap(out);
    }
};

static Runs cut(CpuWordsPageSet& f, uint64_t lo, uint64_t hi, Runs runs) {
    Runs scratch;
    f.cut_runs(lo, hi, runs, scratch);
    return runs;
}
static Runs cut(Baseline& b, uint64_t lo, Runs runs) { return b.cut_runs(lo, runs), runs; }
static void both_insert(Baseline& b, CpuWordsPageSet& f, uint64_t g, uint64_t n) { b.insert_range(g, n), f.insert_range(g, n); }
static void same_cut(Baseline& b, CpuWordsPageSet& f, uint64_t lo, uint64_t hi, const Runs& in) {
    CHECK(cut(b, lo, in) == cut(f, lo, hi, in));
}
static uint64_t xorshift(uint64_t& s) { return s ^= s << 13, s ^= s >> 7, s ^= s << 17, s; }

TEST_CASE("unaligned, multi-word and multi-page runs; the page bounds and the Bloom filter") {
    Baseline b;
    CpuWordsPageSet f;
    const uint64_t lo = 0x10000000ull, hi = 0x10020000ull;
    both_insert(b, f, lo, 8);
    same_cut(b, f, lo, hi, {{0x04, 0x04, 0x20}});   // (starts inside an owned word)
    same_cut(b, f, lo, hi, {{0x02, 0x02, 4}});
    both_insert(b, f, lo + 0x1f8, 16);               // (bits 63 and 64)
    both_insert(b, f, lo + 0xff0, 32);               // (across a page)
    same_cut(b, f, lo, hi, {{0, 0, 0x2000}, {0x3000, 0x3000, 0x1000}});
    same_cut(b, f, lo, lo + 0x1000, {{0, 0, 0x1000}});   // (min and max page hit exactly: not rejected)
    same_cut(b, f, lo + 0x1000, hi, {{0, 0, 0x1000}});
    for (uint64_t p : {uint64_t{0x08000000}, uint64_t{0x20000000}, lo + 0x5000}) same_cut(b, f, p, p + 0x4000, {{0, 0, 0x4000}});
}

TEST_CASE("past 65536 words the set clears on the next insert, as the baseline; rehash over 2048 pages") {
    Baseline b;
    CpuWordsPageSet f;
    for (uint64_t pg = 0; pg < 2048; pg++)
        for (uint64_t w = 0; w < 32; w++) both_insert(b, f, 0x40000000ull + (pg << 12) + w * 8, 8);
    CHECK(f.total_words == 65536);
    CHECK(f.slots.size() >= 2048);
    for (int i = 0; i < 200; i++) both_insert(b, f, 0x40000000ull, 8);   // (duplicates do not clear)
    CHECK(f.total_words == 65536);
    same_cut(b, f, 0x40000000ull, 0x40800000ull, {{0, 0, 0x10000}});
    both_insert(b, f, 0x50000000ull, 8);
    CHECK(f.total_words == 65537);
    same_cut(b, f, 0x40000000ull, 0x40800000ull, {{0, 0, 0x200}});
    same_cut(b, f, 0x50000000ull, 0x50001000ull, {{0, 0, 0x100}});
    both_insert(b, f, 0x60000000ull, 8);
    CHECK(f.total_words == 1);
    same_cut(b, f, 0x40000000ull, 0x40800000ull, {{0, 0, 0x200}});
    same_cut(b, f, 0x60000000ull, 0x60001000ull, {{0, 0, 0x100}});
}

TEST_CASE("4000 random steps through the modes off, on and check match an oracle") {
    Baseline b, oracle;
    CpuWordsPageSet f;
    int mode = 1;   // (0 the baseline only, 1 the set only, 2 both)
    auto to = [&](int next) {
        if (mode == 0) {
            b.merge(), f.clear();
            for (uint64_t w : b.words) f.insert_range_raw(w, 8);
            for (uint64_t w : b.recent) f.insert_range_raw(w, 8);
            if (next == 1) b.clear();
        } else if (mode == 1) {
            b.clear();
            f.for_each_word([&](uint64_t w) { b.words.push_back(w); });
            std::sort(b.words.begin(), b.words.end());
            if (next == 0) f.clear();
        } else if (next == 0) f.clear();
        else b.clear();
        mode = next;
    };
    uint64_t rng = 0x123456789abcdef0ull;
    for (int step = 0; step < 4000; step++) {
        if (step % 137 == 0) to((mode + 1) % 3);
        if (xorshift(rng) % 3 != 0) {
            const uint64_t pg = 0x80000ull + xorshift(rng) % 600, off = xorshift(rng) % 4096, sz = 1 + xorshift(rng) % 96;
            const uint64_t g = (pg << 12) + off;
            oracle.insert_range(g, sz);
            if (mode != 1) b.insert_range(g, sz);
            if (mode != 0) f.insert_range(g, sz);
            continue;
        }
        const uint64_t lo = (0x80000ull + xorshift(rng) % 620) << 12, size = (1 + xorshift(rng) % 16) << 12;
        Runs runs;
        for (uint64_t cur = xorshift(rng) % 64, k = 0; k < 5 && cur < size; k++) {
            const uint64_t len = std::min<uint64_t>(size - cur, 1 + xorshift(rng) % 512);
            runs.push_back({cur, cur, len});
            cur += len + 1 + xorshift(rng) % 256;
        }
        const Runs want = cut(oracle, lo, runs), got = mode == 0 ? cut(b, lo, runs) : cut(f, lo, lo + size, runs);
        if (mode == 2) CHECK(cut(b, lo, runs) == got);
        CHECK(want == got);
    }
}

TEST_CASE("sparse_all_present is whether sparse_mirror::clip keeps every byte") {
    uint64_t rng = 0x9e3779b97f4a7c15ull;
    for (int round = 0; round < 500; round++) {
        const uint64_t block = 65536ull << (round % 3);
        std::vector<uint8_t> present(16, 1);
        if (round % 4) for (auto& p : present) p = xorshift(rng) % 5 != 0;
        auto has = [&](uint64_t o) { return o / block < present.size() && present[o / block]; };
        Runs runs;
        std::vector<sparse_mirror::Copy> in;
        for (uint64_t cur = 0, limit = 16 * block, k = 0; k < 4 && cur < limit; k++) {
            cur = std::min(limit, cur + xorshift(rng) % (block / 2));
            if (cur >= limit) break;
            const uint64_t sz = std::min<uint64_t>(limit - cur, 1 + xorshift(rng) % (block * 3));
            runs.push_back({cur, cur, sz}), in.push_back({cur, cur, sz});
            cur += sz;
        }
        uint64_t before = 0, after = 0;
        for (const auto& c : in) before += c.size;
        for (const auto& c : sparse_mirror::clip(in, block, has, has)) after += c.size;
        CHECK(sparse_all_present(runs, block, has) == (after == before));
    }
    const Runs zero{{0, 0, 0}, {65536, 65536, 1024}};   // (a zero-size run)
    CHECK(sparse_all_present(zero, 65536, [](uint64_t o) { return o >= 65536; }));
}

TEST_CASE("RX_VK_WB_CPU_WORDS_FAST's values") {
    for (const char* v : {(const char*)nullptr, "", "   \t ", "1", "on", "20", "check2"}) CHECK(parse_mode_value(v) == kOn);
    for (const char* v : {"0", "off", "OFF", "false", "False", "no", " NO \n"}) CHECK(parse_mode_value(v) == kOff);
    for (const char* v : {"2", " 2\t", "check", "CHECK", " Check\n"}) CHECK(parse_mode_value(v) == kCheck);
}
