// A capture's page releases mirror-only index bytes only where it differs from the page's previous copy (take_capture's
// comparison, u8_captured): a byte that differs is the CPU's. Unless a GPU write-back landed in guest memory between the two
// copies: it changes bytes the CPU never wrote, older ones of the GPU's than the mirror's, and those must stay guarded until a
// real sync (BeanBot's F9 on #3614). The previous copy vouches only for write-backs done by the timeline (or the recordings'
// part) it was made at, and the replay's own writes on the CPU (memory_u8_patch) by the number it was made at: no write-back
// note has those, nor GPU writes in place past 1 MiB (note_direct_write), kept apart here.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <unordered_map>
#include <vector>
static int fails;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

static struct { bool index_uint8 = false; } dev;
constexpr uint64_t kPage = 0x10000;   // (the page compared: guest 0x10000000)
struct Pool {   // (what the comparison asks of a pool; u8_captured's own bytes are import_reach's)
    uint64_t lo = kPage << 12, hi = (kPage + 1) << 12, synced_gen = 0;
    uint64_t direct_write_epoch = 0, direct_write_value = 0;
    std::vector<int> u8_hidden{1};
    bool u8_overlap(uint64_t, uint64_t) const { return true; }
    int released = 0;   // (u8_captured given a baseline: bytes that differ from it are let go)
    void u8_captured(uint64_t at, uint64_t, bool, const uint8_t* before = nullptr, const uint8_t* after = nullptr) {
        if (at == kPage << 12 && before && after && std::memcmp(before, after, 4096) != 0) released++;
    }
};
static std::map<uint64_t, Pool> imported;
struct Capture { std::vector<uint32_t> pages, copied, slots, late; void* map = nullptr; };
struct CapEntry { uint64_t gen; uint32_t slot; };
static CapEntry cap_entry(uint64_t) { return {1, 0}; }
static uint64_t page_gen(uint64_t) { return 1; }
static std::unordered_map<uint32_t, int> late_pages, late_defer;
struct Replay { bool patched(uint64_t) const { return false; } };
struct CapBuf { uint64_t value = 0; void* map = nullptr; uint64_t late_done = 0, late_reached = 0, replay_seq = 0; Replay replay{}; };
static std::map<uint64_t, CapBuf> cap_bufs;
static bool protect_bare_on() { return false; }
static bool prot_page_since(uint64_t, uint64_t) { return false; }
// (the write-backs: the newest of the page, by its submission's value, and the part reached that it landed by)
static uint64_t wb_value = 0, landed_by_part_at = 0;
static std::mutex wb_pages_mu;
static struct { uint64_t get(uint64_t page) const { return page == kPage ? wb_value : 0; } } wb_pages;
static bool late_landed_by_part(uint64_t page, uint64_t done, uint64_t reached) {
    return page == kPage && wb_value > done && landed_by_part_at && reached >= landed_by_part_at;
}
static std::unordered_map<uint32_t, uint64_t> u8_replay_written;   // (page -> the number of the replay's last write of it)
static uint64_t u8_replay_floor = 0;
struct U8BigDirect { uint64_t lo, hi, value; };
static std::vector<U8BigDirect> u8_big_direct;
static uint64_t u8_big_direct_floor = 0;
static uint64_t mirror_epoch = 1, mem_rec_value = 12, completed = 10;
static uint64_t vk_timeline_completed() { return completed; }
static void early_in_place_write(uint64_t, uint64_t, uint64_t) {}
static void wb_pages_note(uint64_t, uint64_t, uint64_t, uint64_t) {}
#include "cut/u8_baseline_holds.inc"
static uint64_t prev_seq = 0;

static uint8_t before[4096], after[4096];
static void compare(Capture* c, uint64_t g) {
#include "cut/u8_baseline_compare.inc"
}
static int run(uint64_t writeback, uint64_t prev_done, uint64_t part = 0, uint64_t prev_reached = 0) {
    imported.clear(), imported.emplace(kPage << 12, Pool{});
    cap_bufs.clear();
    CapBuf prev;
    prev.map = before, prev.late_done = prev_done, prev.late_reached = prev_reached, prev.replay_seq = prev_seq;
    cap_bufs.emplace(1, prev);
    wb_value = writeback, landed_by_part_at = part;
    std::memset(before, 1, sizeof before), std::memcpy(after, before, sizeof after);
    after[64] = 2;   // (a byte that differs between the two copies)
    Capture c;
    c.pages = c.copied = {(uint32_t)kPage}, c.slots = {0}, c.map = after;
    compare(&c, 2);
    return imported.begin()->second.released;
}

int main() {
    CHECK(run(0, 10) == 1);    // (no write-back of the page: the byte that differs is the CPU's, let go)
    CHECK(run(9, 10) == 1);    // (its write-back done before the previous copy: in both copies)
    CHECK(run(12, 10) == 0);   // (one done after it, maybe before the new copy: not told from the CPU's, kept)
    CHECK(run(12, 10, 5, 5) == 1);   // (its part reached by the previous copy, the submission not done: in both copies)
    CHECK(run(12, 10, 6, 5) == 0);
    CHECK(run(10, 10) == 1);   // (done by it exactly)

    // (a GPU write in place past 1 MiB, noted apart: done after the previous copy, over the page)
    constexpr uint64_t at = kPage << 12;
    Pool large;
    large.hi = at + (8u << 20);
    note_direct_write(large, 0, 2u << 20);
    completed = 12;
    mem_rec_value = 13;
    note_direct_write(large, 4u << 20, 2u << 20);
    CHECK(run(0, 10) == 0);   // the first write completed after the reference capture
    CHECK(run(0, 12) == 1);   // a later capture already includes that write
    for (int i = 0; i < 63; ++i) note_direct_write(large, 4u << 20, 2u << 20);
    CHECK(u8_big_direct.size() <= 64);
    CHECK(run(0, 10) == 0);   // the evicted entry still rules out the old capture
    CHECK(run(0, 12) == 1);
    u8_big_direct_floor = 0;
    u8_big_direct = {{at - 4096, at + 4096, 12}};
    CHECK(run(0, 10) == 0);
    u8_big_direct = {{at - 4096, at + 4096, 10}};
    CHECK(run(0, 10) == 1);
    u8_big_direct = {{at + 4096, at + 8192, 12}, {at - 4096, at, 12}};   // (the pages beside it)
    CHECK(run(0, 10) == 1);
    u8_big_direct.clear(), u8_big_direct_floor = 12;   // (one let go of, past the list's room: any page)
    CHECK(run(0, 10) == 0);
    u8_big_direct_floor = 10;
    CHECK(run(0, 10) == 1);
    u8_big_direct_floor = 0;

    // (the replay's own write of the page on the CPU after the previous copy was made: guest_cpu_write; no stamp)
    prev_seq = 5;
    u8_replay_written[(uint32_t)kPage] = 7;
    CHECK(run(0, 10) == 0);
    u8_replay_written[(uint32_t)kPage] = 5;
    CHECK(run(0, 10) == 1);
    u8_replay_written = {{(uint32_t)kPage + 1, 7}};
    CHECK(run(0, 10) == 1);
    u8_replay_floor = 6;   // (the numbers let go of since: any page)
    CHECK(run(0, 10) == 0);
    u8_replay_floor = 5;
    CHECK(run(0, 10) == 1);
    u8_replay_floor = 0, u8_replay_written.clear(), prev_seq = 0;
    dev.index_uint8 = true;    // (a card with 8-bit index buffers keeps no guards)
    CHECK(run(0, 10) == 0);
    dev.index_uint8 = false;
    if (fails) std::printf("%d failed\n", fails);
    return fails ? 1 : 0;
}
