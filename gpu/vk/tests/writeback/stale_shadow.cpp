// The write-back diff leaves guest memory as the whole copy does after CPU writes (vk_memory.cpp's report functions as
// they are, PR 1109's review): a CPU write the shadows never heard of would survive a GPU result equal to the old shadow.
// The write-back is the check's model (unknown pages read from guest memory, then the words that differ written).
#include "model_guest.h"
#include "src_rules.h"
constexpr uint64_t kLo = 0x10000000, kPages = 8, kWords = kPages * 1024, kVirtual = 1ull << 40;
struct Pool {
    uint64_t lo = kLo, hi = kLo + kPages * 4096;
    bool shadow = true;
    std::vector<uint64_t> shadow_known = std::vector<uint64_t>(1, 0);
};
std::map<uint64_t, Pool> imported;
uint64_t shadow_bytes = kPages * 4096;
struct Host {   // (GPU addresses under 1 TB are guest addresses; the 8 pages from kVirtual the pool's in reverse)
    static uint64_t gpu_guest(uint64_t gpu) {
        if (gpu < kVirtual) return gpu >= kLo && gpu < kLo + kPages * 4096 ? gpu : 0;
        const uint64_t page = (gpu - kVirtual) >> 12;
        return page < kPages ? kLo + (kPages - 1 - page) * 4096 + (gpu & 4095) : 0;
    }
    static int gpu_write(uint64_t gpu, const void* src, uint64_t n) {
        for (uint64_t i = 0; i < n; i++) {
            const uint64_t g = gpu_guest(gpu + i);
            if (!g) return 0;
            std::memcpy((uint8_t*)guest.data() + (g - kLo), (const uint8_t*)src + i, 1);
        }
        return 1;
    }
} the_host, *host = &the_host;
bool diff_on = true;
bool wb_diff_on() { return diff_on; }
void guest_cpu_wrote(uint64_t gpu, uint64_t n);
#include "gpu/vk/u8_replay.h"
static struct { bool index_uint8 = false; } dev;
static U8Replay u8_replay;
static std::mutex pools_mu;
static U8Replay* u8_overlay(uint64_t) { return &u8_replay; }
static std::unordered_map<uint32_t, uint64_t> u8_replay_pages;   // (memory_u8_read's: the replay's own writes)
static U8Replay u8_live_writes;
constexpr size_t kU8ReplayPages = 1u << 12;
static std::atomic<uint64_t> u8_replay_write_seq{0};
static std::unordered_map<uint32_t, uint64_t> u8_replay_written;
static uint64_t u8_replay_floor = 0;
constexpr size_t kU8ReplayWritten = 1u << 16;
static uint64_t page_gen(uint64_t) { return 1; }
#include "cut/wb_stale_reports.inc"

int64_t filled = 0, written = 0;
static void write_back(uint64_t at, uint64_t len) {
    Pool& p = imported.begin()->second;
    shadows_forget_written();
    for (uint64_t pg = at >> kPageShift; pg <= (at + len - 1) >> kPageShift; pg++) {
        uint64_t& bits = p.shadow_known[pg >> 6];
        if (bits & (1ull << (pg & 63))) continue;
        bits |= 1ull << (pg & 63);
        std::copy(guest.begin() + pg * 1024, guest.begin() + (pg + 1) * 1024, shadow.begin() + pg * 1024);
        filled++;
    }
    for (uint64_t w = at / 4; w < (at + len) / 4; w++)
        if (mirror[w] != shadow[w]) guest[w] = shadow[w] = mirror[w], written++;
}
static void reset() {
    imported.clear();
    imported.emplace(kLo, Pool{});
    guest.assign(kWords, 0), mirror.assign(kWords, 0), shadow.assign(kWords, 0);
    clear_lists();
    st_wbd_known_game = st_wbd_known_collected = st_wbd_known_replay = 0;
    write_back(0, kPages * 4096);   // (every page known, all at 0)
    filled = written = 0;
}
// The review's sequence at word w: the CPU writes 1, the GPU's result is 0 again; the whole copy leaves 0
template <class F> static void review(uint64_t w, F&& cpu, bool want_fixed = true) {
    reset();
    cpu();
    CHECK(guest[w] == 1);
    mirror[w] = 0;
    write_back(w * 4 & ~4095ull, 4096);
    CHECK((guest[w] == 0) == want_fixed);
}
const uint32_t one = 1, page4 = (uint32_t)((kLo >> 12) + 4);

static void run_case() {
    review(5, [&] { CHECK(guest_cpu_write(kLo + 5 * 4, &one, 4) == 1); });   // (the replay's own write)
    CHECK((st_wbd_known_replay == 1 && st_wbd_known_game == 0 && filled == 1 && written == 1));
    review(7 * 1024 + 9, [&] { CHECK(guest_cpu_write(kVirtual + 9 * 4, &one, 4) == 1); });   // (through a virtual address)
    review(2 * 1024 + 3, [&] { Host::gpu_write(kLo + 2 * 4096 + 12, &one, 4), guest_cpu_wrote(kLo + 2 * 4096, 4096); });
    reset();   // (across a page's end: both pages told)
    const uint32_t two[2] = {1, 1};
    CHECK(guest_cpu_write(kLo + 3 * 4096 - 4, two, 8) == 1);
    uint32_t captured[] = {9, 9, 9};
    u8_replay.apply(kLo + 3 * 4096 - 8, captured, 8);
    u8_replay.apply(kLo + 3 * 4096, captured + 2, 4);
    CHECK((captured[0] == 9 && captured[1] == 1 && captured[2] == 1));
    u8_replay = {};   // capture retired
    U8Missing missing;
    std::vector<uint32_t> dirty(65537);
    for (uint32_t i = 0; i < dirty.size(); ++i) dirty[i] = i + 1;
    missing.update(dirty, {});
    CHECK(missing.contains(65536ull * 4096 + 4095, 2));
    missing.update({}, {});
    CHECK(missing.contains(4096, 1));
    missing.update(dirty, dirty);
    CHECK(missing.empty());
    missing.update({1, 2, 3}, {1, 3});
    CHECK((!missing.contains(4096, 4096) && missing.contains(8191, 2)));
    missing.update({3}, {3});
    CHECK(missing.contains(8192, 1));
    missing.update({2}, {2});
    CHECK(missing.empty());
    captured[2] = 9;
    u8_replay.apply(kLo + 3 * 4096, captured + 2, 4);
    CHECK(captured[2] == 9);
    write_back(2 * 4096, 2 * 4096);
    CHECK((guest[3 * 1024 - 1] == 0 && guest[3 * 1024] == 0 && filled == 2));
    review(4 * 1024 + 1, [&] { guest[4 * 1024 + 1] = 1, shadow_written(&page4, 1); });   // (the game's, in a capture)
    CHECK(st_wbd_known_game == 1);
    review(4 * 1024 + 1, [&] { guest[4 * 1024 + 1] = 1, shadow_written_collected(&page4, 1); });   // (in the collection)
    CHECK(st_wbd_known_collected == 1);
    review(4 * 1024 + 1, [&] { guest[4 * 1024 + 1] = 1, shadow_written(&page4, 1), shadow_written_collected(&page4, 1); });
    CHECK((st_wbd_known_game == 1 && st_wbd_known_collected == 0));   // (counted once, under the capture)
    review(6, [&] { Host::gpu_write(kLo + 6 * 4, &one, 4); }, false);   // (untold: the CPU's word stays)
    reset();   // (the GPU's own write past the mirror: forgotten, read again)
    guest[1024 + 2] = 7;
    shadow_forget(imported.begin()->second, 4096 + 8, 4);
    write_back(4096, 4096);
    CHECK((guest[1024 + 2] == 0 && filled == 1));
    reset();
    guest[1024 + 2] = 7;
    write_back(4096, 4096);
    CHECK(guest[1024 + 2] == 7);
    reset();   // (a page of another pool or none)
    const uint32_t elsewhere = 0x7fff0;
    shadow_written(&elsewhere, 1);
    CHECK(guest_cpu_write(kLo - 4096, &one, 4) == 0);
    write_back(0, 4096);
    CHECK((filled == 0 && written == 0));
}

static void lists_as_built() {   // (out of order, twice, two pools in turn: each forgotten, counted once under its first list)
    reset();
    Pool second;
    second.lo = kLo + 16 * 4096, second.hi = second.lo + kPages * 4096;
    second.shadow_known.assign(1, ~0ull);
    imported.emplace(second.lo, second);
    const uint32_t a = (uint32_t)(kLo >> 12), b = (uint32_t)(second.lo >> 12);
    const uint32_t mixed[] = {b + 5, a + 7, b + 1, a + 2, a + 7, 0x7fff0, b + 5, a + 0}, late[] = {a + 3, b + 1, a + 2};
    shadow_written(mixed, 8);
    shadow_written_collected(late, 3);
    shadows_forget_written();
    CHECK(imported[kLo].shadow_known[0] == (0xffull & ~(1ull << 7 | 1ull << 3 | 1ull << 2 | 1ull << 0)));
    CHECK(imported[second.lo].shadow_known[0] == ~(1ull << 5 | 1ull << 1));
    CHECK((st_wbd_known_game == 5 && st_wbd_known_collected == 1 && st_wbd_known_replay == 0));
    CHECK((shadow_written_pages.empty() && shadow_written_collected_list.empty()));
    reset();   // (more pages than the list keeps: every page unknown)
    guest[9] = 1;
    std::vector<uint32_t> many(1u << 20, 0x7fff0);
    for (int i = 0; i < 10; i++) shadow_written(many.data(), (int64_t)many.size());
    CHECK(shadow_written_all);
    write_back(0, kPages * 4096);
    CHECK((guest[9] == 0 && filled == (int64_t)kPages && !shadow_written_all));
    reset();   // (the diff off: nothing listed)
    diff_on = false;
    guest_cpu_write(kLo, &one, 4);
    shadow_written(&page4, 1), shadow_written_collected(&page4, 1);
    CHECK((shadow_written_by_replay.empty() && shadow_written_pages.empty() && shadow_written_collected_list.empty()));
    diff_on = true;
}

static void random_against_whole_copy() {
    reset();
    std::vector<uint32_t> g2(kWords, 0);
    uint64_t seed = 0x9e3779b97f4a7c15ull;
    const auto rnd = [&](uint64_t n) { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return (seed >> 33) % n; };
    bool same = true;
    for (int step = 0; step < 4000; step++) {
        for (int k = 0; k < 3; k++) {
            const uint64_t w = rnd(kWords);
            const uint32_t v = (uint32_t)rnd(3);
            if (rnd(2)) same &= guest_cpu_write(kLo + w * 4, &v, 4) == 1;
            else {
                guest[w] = v;
                const uint32_t pg = (uint32_t)((kLo >> 12) + w / 1024);
                rnd(2) ? shadow_written(&pg, 1) : shadow_written_collected(&pg, 1);
            }
            g2[w] = v, mirror[w] = v;
        }
        for (int k = 0; k < 6; k++) mirror[rnd(kWords)] = (uint32_t)rnd(3);
        const uint64_t pg = rnd(kPages), n = 1 + rnd(kPages - pg);
        write_back(pg * 4096, n * 4096);
        for (uint64_t w = pg * 1024; w < (pg + n) * 1024; w++) g2[w] = mirror[w];
        same &= guest == g2;
    }
    CHECK(same);
}

TEST_CASE("after CPU writes the diff leaves guest memory as the whole copy does, each RX_VK_WB_CPU_WORDS_FAST mode") {
    for (int mode : {0, 1, 2}) {
        CAPTURE(mode);
        cw_mode = mode;
        run_case(), lists_as_built(), random_against_whole_copy();
        CHECK(st_cw_fast.mismatches.load() == 0);
    }
}
