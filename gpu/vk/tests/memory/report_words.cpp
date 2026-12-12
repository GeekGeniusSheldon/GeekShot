// The replay's own report words (vk_memory.cpp cut_cpu_words): a write-back run is cut around them, every byte it does
// not own kept, in each RX_VK_WB_CPU_WORDS_FAST mode (the sorted sets, the set by page, both compared); the two sets kept
// apart, promoted, forgotten past 65536 words, and noted words kept when the switch moves.
#include "check.h"
#include "gpu/vk/compat/longshot_env.h"
#include "std_all.h"
#include <iterator>
#include "gpu/vk/wb_cpu_words_fast.h"
namespace wb_cpu_words_fast = mkwvk::wb_cpu_words_fast;
struct Pool { uint64_t lo, hi; };
struct VkBufferCopy { uint64_t srcOffset, dstOffset, size; };
[[maybe_unused]] static bool mirror_on() { return true; }   // (the pools here have mirrors)
std::mutex cpu_words_mu;
std::vector<uint64_t> cpu_words, cpu_words_recent, cpu_words_new;   // (the big and the recent sorted sets, and noted since)
static int cw_mode = 0;   // (RX_VK_WB_CPU_WORDS_FAST: 0 the sorted sets, 1 the set by page, 2 both, compared)
static int wb_cpu_words_fast_mode() { return cw_mode; }
wb_cpu_words_fast::CpuWordsPageSet cpu_words_set;
wb_cpu_words_fast::Stats st_cw_fast;
int cw_last_mode = -1;
[[maybe_unused]] static void logf(const char*, ...) {}
#include "cut/rw_cpu_words.inc"

// after a merge: both sets sorted with no repeats, no word in both, nothing left noted, together exactly `want`
static bool sets_hold(const std::set<uint64_t>& want) {
    for (const auto* v : {&cpu_words, &cpu_words_recent})
        if (!std::is_sorted(v->begin(), v->end()) || std::adjacent_find(v->begin(), v->end()) != v->end()) return false;
    std::vector<uint64_t> both;
    std::set_intersection(cpu_words.begin(), cpu_words.end(), cpu_words_recent.begin(), cpu_words_recent.end(), std::back_inserter(both));
    std::set<uint64_t> all(cpu_words.begin(), cpu_words.end());
    all.insert(cpu_words_recent.begin(), cpu_words_recent.end());
    return both.empty() && cpu_words_new.empty() && all == want;
}
static void reset() { cpu_words.clear(), cpu_words_recent.clear(), cpu_words_new.clear(), cpu_words_set.clear(); }
// owned: words noted since the last merge; kept: words merged before (in the big set already)
static void check(uint64_t start, uint64_t end, std::initializer_list<uint64_t> owned, std::initializer_list<uint64_t> kept = {}) {
    const Pool pool{0x1000, 0x2000};
    for (cw_mode = 0; cw_mode < 3; cw_mode++) {
        CAPTURE(cw_mode);
        CAPTURE(start);
        CAPTURE(end);
        reset();
        cw_last_mode = cw_mode;
        std::set<uint64_t> owned_words;
        for (uint64_t o : kept) cpu_words.push_back(pool.lo + o), owned_words.insert(pool.lo + o);
        std::sort(cpu_words.begin(), cpu_words.end());
        for (uint64_t o : owned) cpu_words_new.push_back(pool.lo + o), owned_words.insert(pool.lo + o);
        if (cw_mode != wb_cpu_words_fast::kOff)
            for (uint64_t w : owned_words) cpu_words_set.insert_range(w, 8);
        if (cw_mode == wb_cpu_words_fast::kOn) cpu_words.clear(), cpu_words_new.clear();
        std::vector<VkBufferCopy> runs{{start, start, end - start}};
        cut_cpu_words(pool, runs);
        if (cw_mode != wb_cpu_words_fast::kOn) CHECK(sets_hold(owned_words));
        std::set<uint64_t> copied;
        uint64_t previous_end = start;
        bool ok = true;
        for (const auto& run : runs) {
            ok &= run.srcOffset == run.dstOffset && run.size && run.srcOffset >= previous_end && run.srcOffset + run.size <= end;
            for (uint64_t byte = run.srcOffset; byte < run.srcOffset + run.size; ++byte) ok &= copied.insert(byte).second;
            previous_end = run.srcOffset + run.size;
        }
        for (uint64_t byte = 0; byte < 96; ++byte)   // (exactly the bytes in the run that no owned word holds)
            ok &= copied.count(byte) == (byte >= start && byte < end && !owned_words.count((pool.lo + byte) & ~7ull));
        CHECK(ok);
        CHECK(st_cw_fast.mismatches == 0);
    }
    cw_mode = cw_last_mode = 0;
}

TEST_CASE("the merges keep the two sets together the set of every word noted (800 rounds, promoted on the way)") {
    reset();
    std::set<uint64_t> want;
    uint64_t seed = 12345;
    auto next = [&seed] { return (seed = seed * 6364136223846793005ull + 1442695040888963407ull) >> 33; };
    for (int round = 0; round < 800; ++round) {
        const int kind = round % 4;   // (0 known only, 1 new only, 2 mixed, 3 none)
        const int n = kind == 3 ? 0 : 1 + (int)(next() % 64);
        for (int i = 0; i < n; ++i) {
            const bool known = (kind == 0 || (kind == 2 && next() % 2)) && !want.empty();
            const uint64_t w = known ? *std::next(want.begin(), (long)(next() % want.size())) : (next() % 16384) * 8;
            cpu_words_new.push_back(w), want.insert(w);
            if (next() % 4 == 0) cpu_words_new.push_back(w);   // (noted twice before the merge)
        }
        cpu_words_merge();
        REQUIRE(sets_hold(want));
    }
    CHECK_FALSE(cpu_words.empty());
}

TEST_CASE("a write-back run cut around the owned report words") {
    check(20, 24, {16});        // (starts inside an owned word)
    check(20, 32, {16});        // (the suffix kept)
    check(12, 20, {16});        // (the prefix kept)
    check(16, 24, {16});        // (the whole word)
    check(0, 48, {8, 16, 32});  // (adjacent words, then a gap)
    check(24, 32, {16});        // (touching is no overlap)
    check(0, 8, {16});
    check(0, 48, {});
    check(0, 48, {8, 32}, {16, 40});   // (new and kept interleaved: both sets walked in order)
    check(0, 48, {16, 24}, {16});      // (a new word already kept: cut once)
    check(0, 48, {}, {0, 8, 16, 24, 32, 40});
    for (uint64_t start = 0; start < 80; start += 4)
        for (uint64_t end = start + 4; end <= 80; end += 4) {
            check(start, end, {16});
            check(start, end, {8, 16, 32, 40});
            check(start, end, {8, 32}, {16, 40});
            check(start, end, {40}, {8, 16, 32});
        }
}

TEST_CASE("the recent set promoted past max(4096, an eighth of the big one); both forgotten past 65536; repeats once") {
    reset();
    std::set<uint64_t> want;
    for (uint64_t i = 0; i < 4096; i++) cpu_words_new.push_back(0x100000 + 16 * i), want.insert(0x100000 + 16 * i);
    cpu_words_merge();
    CHECK((cpu_words.empty() && cpu_words_recent.size() == 4096 && sets_hold(want)));
    cpu_words_new.push_back(0x100008), want.insert(0x100008);
    cpu_words_merge();
    CHECK((cpu_words.size() == 4097 && cpu_words_recent.empty() && sets_hold(want)));
    reset(), want.clear();
    for (uint64_t i = 0; i < 40000; i++) cpu_words.push_back(0x400000 + 8 * i), want.insert(0x400000 + 8 * i);
    for (uint64_t i = 0; i < 5000; i++) cpu_words_new.push_back(0x800000 + 8 * i), want.insert(0x800000 + 8 * i);
    cpu_words_merge();   // (an eighth of 40000: not past it)
    CHECK((cpu_words.size() == 40000 && cpu_words_recent.size() == 5000 && sets_hold(want)));
    cpu_words_new.push_back(0x900000), want.insert(0x900000);
    cpu_words_merge();
    CHECK((cpu_words.size() == 45001 && cpu_words_recent.empty() && sets_hold(want)));
    reset();
    for (uint64_t i = 0; i < 40000; i++) cpu_words.push_back(0x400000 + 8 * i);
    for (uint64_t i = 0; i < 3000; i++) cpu_words_recent.push_back(0x800000 + 8 * i);
    memory_cpu_owned(0x900000, 8);   // (43000: kept)
    CHECK((cpu_words.size() == 40000 && cpu_words_recent.size() == 3000 && cpu_words_new == std::vector<uint64_t>{0x900000}));
    reset();
    for (uint64_t i = 0; i < 62000; i++) cpu_words.push_back(0x400000 + 8 * i);
    for (uint64_t i = 0; i < 3000; i++) cpu_words_recent.push_back(0x800000 + 8 * i);
    for (uint64_t i = 0; i < 600; i++) cpu_words_new.push_back(0x900000 + 8 * i);
    memory_cpu_owned(0xA00000, 16);   // (65600 words: merged, then both forgotten, the word given kept)
    CHECK((cpu_words.empty() && cpu_words_recent.empty() && cpu_words_new == std::vector<uint64_t>{0xA00000, 0xA00008}));
    reset();
    std::set<uint64_t> w2{0x2000, 0x2008};
    cpu_words_new = {0x2008, 0x2000, 0x2008, 0x2000};
    cpu_words_merge();
    CHECK((cpu_words.empty() && cpu_words_recent.size() == 2 && sets_hold(w2)));
    cpu_words_new = {0x2008, 0x2010};   // (0x2008 in the recent set already)
    w2.insert(0x2010);
    cpu_words_merge();
    CHECK((cpu_words.empty() && cpu_words_recent.size() == 3 && sets_hold(w2)));
}

TEST_CASE("the words noted stay noted when the switch moves, either way") {
    const Pool pool{0x1000, 0x2000};
    for (int from = 0; from < 3; from++)
        for (int to = 0; to < 3; to++) {
            reset();
            cw_mode = cw_last_mode = from;
            memory_cpu_owned(0x1010, 8);
            cw_mode = to;
            memory_cpu_owned(0x1020, 8);
            std::vector<VkBufferCopy> runs{{0, 0, 48}};
            cut_cpu_words(pool, runs);
            CHECK((runs.size() == 3 && runs[0].size == 16 && runs[1].srcOffset == 24 && runs[1].size == 8 && runs[2].srcOffset == 40));
        }
    CHECK(st_cw_fast.mismatches == 0);
    cw_mode = cw_last_mode = 0;
}
