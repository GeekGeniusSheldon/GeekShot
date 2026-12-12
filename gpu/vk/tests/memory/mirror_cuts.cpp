// The VRAM mirrors' code cut from vk_memory.cpp: mirror_budget()'s rule built where uint64_t is unsigned long (Linux: main
// did not build there after #3331), trims_settle, and the write-backs' bookkeeping, kept only with mirrors (it piled up to
// 8 million entries without them: ~1 % of the replay thread on a Steam Deck).
#include "check.h"
#include "source_text.h"

#include "std_all.h"
#include <iterator>
#include "gpu/vk/wb_cpu_words_fast.h"

namespace lp64 {
using uint64_t = unsigned long;   // (as Linux's <stdint.h> has it on x86-64 and arm64)
using int32_t = int;
struct Settings { int32_t mirror_budget_mb = 0; } settings;
const Settings& settings_start() { return settings; }
struct { struct { bool mirror_small = false; } policy; } dev;
namespace mirror_rule { uint64_t auto_bytes(uint64_t vram) { return vram / 4; } }
uint64_t device_vram_bytes() { return 2048ul << 20; }
uint64_t rule() {
    return
#include "cut/mirror_budget_rule.inc"
    ();
}
}

TEST_CASE("mirror_budget()'s rule, where uint64_t is unsigned long") {
    using namespace lp64;
    CHECK(rule() == (512ul << 20));     // (Auto: auto_bytes of the card)
    dev.policy.mirror_small = true;
    CHECK(rule() == (256ul << 20));     // (mirror_small: 256 MB)
    settings.mirror_budget_mb = 1025;   // (the hidden setting, stored n + 1: 1024 MB, over both)
    CHECK(rule() == (1024ul << 20));
    dev.policy.mirror_small = false;
    CHECK(rule() == (1024ul << 20));
    settings.mirror_budget_mb = 0;
    // (RX_VK_MIRROR_TIGHT's rule, the mirrors' and their trims', on under mirror_small too)
    CHECK(src_count(read_repo_file("gpu/vk/vk_memory.cpp"), "env_on(\"RX_VK_MIRROR_TIGHT\") || dev.policy.mirror_small") == 2);
}

struct Pool {
    uint64_t lo = 0, hi = 0;
    enum : uint8_t { MIRROR_NONE, MIRROR_WANTED, MIRROR_ON, MIRROR_REFUSED } mstate = MIRROR_NONE;
    bool inherit_pending = false, trimmed = false;
};
std::map<uint64_t, Pool> imported;
std::deque<std::map<uint64_t, Pool>::node_type> retired_pools;
static void logf(const char*, ...) {}
int trims_waiting = 0;
#include "cut/mirror_trims_settle.inc"
const uint64_t MB = 1ull << 20, LO = 0x7f00000000, HI = LO + 256 * MB;
Pool& add(uint64_t lo, uint64_t hi, int mstate) {
    Pool p;
    p.lo = lo, p.hi = hi, p.mstate = (decltype(p.mstate))mstate;
    return imported.emplace(lo, p).first->second;
}
Pool& old_one() { return retired_pools.front().mapped(); }
void trim() {   // (the old import retired, as mirrors_trim leaves it, with its mirror wanted by each part)
    imported.clear(), retired_pools.clear(), trims_waiting = 0;
    Pool& o = add(LO, HI, Pool::MIRROR_ON);
    o.inherit_pending = true;
    retired_pools.push_back(imported.extract(LO));
    old_one().trimmed = true;
    trims_waiting++;
    add(LO - 64 * MB, LO - 32 * MB, Pool::MIRROR_NONE);   // (a pool outside its range: not counted)
    add(HI + 4 * MB, HI + 8 * MB, Pool::MIRROR_NONE);
}
TEST_CASE("a trimmed import's old mirror waits for every live part's own") {
    {   // every part has its mirror: the old one waits for no more
        trim();
        add(LO, LO + 20 * MB, Pool::MIRROR_ON), add(LO + 100 * MB, LO + 112 * MB, Pool::MIRROR_ON);
        trims_settle();
        CHECK((!old_one().inherit_pending && !old_one().trimmed && trims_waiting == 0));
    }
    for (int refused : {(int)Pool::MIRROR_NONE, (int)Pool::MIRROR_WANTED, (int)Pool::MIRROR_REFUSED}) {
        // a part refused its mirror (the budget, RX_VK_MIRROR_TIGHT, or a failed allocation): the old mirror is kept for it
        trim();
        add(LO, LO + 20 * MB, Pool::MIRROR_ON);
        Pool& part = add(LO + 100 * MB, LO + 112 * MB, refused);
        trims_settle();
        CHECK((old_one().inherit_pending && old_one().trimmed && trims_waiting == 1));
        // (a failed allocation is tried again at the part's next binding, not refused for good)
        CHECK(part.mstate == (refused == (int)Pool::MIRROR_REFUSED ? (int)Pool::MIRROR_NONE : refused));
        trims_settle();
        CHECK((old_one().inherit_pending && trims_waiting == 1));
        // its mirror made later (with the old one's contents, mirror_make): now the old one goes
        part.mstate = Pool::MIRROR_ON;
        trims_settle();
        CHECK((!old_one().inherit_pending && !old_one().trimmed && trims_waiting == 0));
        trims_settle();   // (nothing left waiting: nothing done)
        CHECK(trims_waiting == 0);
    }
    {   // a pool reaching into the range from below counts too
        trim();
        add(LO - 8 * MB, LO + 20 * MB, Pool::MIRROR_NONE);
        trims_settle();
        CHECK((old_one().inherit_pending && trims_waiting == 1));
    }
    {   // the wait timed out (mirrors_give_back's kIdleEpochs: inherit_lost), or the mirror went: no longer counted
        trim();
        add(LO, LO + 20 * MB, Pool::MIRROR_NONE);
        old_one().inherit_pending = false;
        trims_settle();
        CHECK((!old_one().trimmed && trims_waiting == 0));
    }
}

namespace bk {
namespace wb_cpu_words_fast = mkwvk::wb_cpu_words_fast;
static bool mirrors = false;
static int guest_lookups = 0;
bool mirror_on() { return mirrors; }
bool wb_diff_on() { return true; }
int cw_mode = 0;   // (RX_VK_WB_CPU_WORDS_FAST: 0 the sorted sets, 1 the set by page, 2 both)
int wb_cpu_words_fast_mode() { return cw_mode; }
constexpr int kPageShift = 12;
struct Host { uint64_t (*gpu_guest)(uint64_t); };
static uint64_t same_address(uint64_t a) { return guest_lookups++, a; }
static Host host_stand_in{same_address};
static Host* host = &host_stand_in;
#include "cut/mirror_bookkeeping.inc"
}

TEST_CASE("without mirrors nothing is noted for their write-backs") {
    using namespace bk;
    const uint32_t pages[3] = {1, 2, 3};

    // no mirrors (an integrated GPU, RX_VK_MIRROR=0): no write-back will ever read any of it, so none of it is kept
    mirrors = false;
    for (int i = 0; i < 100000; i++) memory_cpu_owned(0x10000 + 16 * (uint64_t)i, 16);
    CHECK((cpu_words_new.empty() && cpu_words.empty() && cpu_words_recent.empty()));
    shadow_written(pages, 3);
    shadow_written_collected(pages, 3);
    guest_cpu_wrote(0x5000, 8192);
    CHECK((shadow_written_pages.empty() && shadow_written_collected_list.empty() && shadow_written_by_replay.empty()));
    CHECK(!shadow_written_all);
    CHECK(guest_lookups == 0);   // (nor are the pages of the replay's own writes looked up)
    for (cw_mode = 0; cw_mode < 3; cw_mode++) memory_cpu_owned(0x10000, 16);   // (whichever set keeps the words)
    CHECK((cpu_words_new.empty() && cpu_words_set.total_words == 0));
    cw_mode = 0;

    // mirrors: as before
    mirrors = true;
    memory_cpu_owned(0x10000, 16);
    CHECK((cpu_words_new.size() == 2 && cpu_words_new[0] == 0x10000 && cpu_words_new[1] == 0x10008));
    memory_cpu_owned(0, 16);   // (no guest address: nothing)
    CHECK(cpu_words_new.size() == 2);
    cw_mode = 1;   // (the set by page: the words noted before go into it)
    memory_cpu_owned(0x20000, 16);
    CHECK((cpu_words_new.empty() && cpu_words_set.total_words == 4));
    memory_cpu_owned(0, 16);
    CHECK(cpu_words_set.total_words == 4);
    cw_mode = 0;
    shadow_written(pages, 3);
    shadow_written_collected(pages, 2);
    guest_cpu_wrote(0x5000, 8192);
    CHECK((shadow_written_pages.size() == 3 && shadow_written_collected_list.size() == 2));
    CHECK((shadow_written_by_replay.size() == 2 && shadow_written_by_replay[0] == 5 && shadow_written_by_replay[1] == 6));
    CHECK(guest_lookups == 2);
}

// (what reads the bookkeeping is a write-back, and a write-back is a mirror's: the rule the cases above rest on)
TEST_CASE("the bookkeeping is read by the write-backs alone") {
    const std::string mem = read_repo_file("gpu/vk/vk_memory.cpp");
    const size_t wb = src_at(mem, "if (!writebacks.empty()) {");
    const std::string from = mem.substr(wb, mem.find("static thread_local std::vector<WbdChunk> chunks;", wb) - wb);
    CHECK((src_has(from, "shadows_forget_written()") && src_count(mem, "shadows_forget_written()") == 2));
    CHECK((src_count(mem, "cut_cpu_words(") == 2 && src_has(mem.substr(wb), "cut_cpu_words(*p, runs);")));
    const std::string bind = src_block(mem, "BufferRef gpu_buffer_bind(");
    CHECK(src_at(bind, "p->mstate != Pool::MIRROR_ON") < src_at(bind, "writebacks.push_back("));
}
