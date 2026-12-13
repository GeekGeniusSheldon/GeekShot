// mirrors_give_back and mirror_epoch_advance (gpu/vk/vk_memory.cpp) through a pause menu, issue 3851: a mirror the game's
// pause leaves unbound is not given back as long idle (kLongIdle submissions), so the first frame back makes no mirror
// again; with no pause up, the give-back is main's to the submission. The cut is the real code; the pools are stand-ins.
// Built twice: RX_VK_MIRROR_PAUSE_IDLE on (its default) and =0 (MIRROR_PAUSE_IDLE_OFF), which counts the pause as before.
#include "check.h"

#include "std_all.h"

namespace {

struct Pool {
    uint64_t lo = 0, hi = 0;
    enum : uint8_t { MIRROR_NONE, MIRROR_WANTED, MIRROR_ON, MIRROR_REFUSED } mstate = MIRROR_NONE;
    uint64_t synced_epoch = 0, synced_idle = 0, last_value = 0, retired_value = 0, retired_epoch = 0;
    bool gpu_only = false, gpu_written = false, inherit_pending = false, inherit_lost = false;
};
std::map<uint64_t, Pool> imported;
std::deque<std::map<uint64_t, Pool>::node_type> retired_pools;
uint64_t mirror_epoch = 0, mirror_idle_epoch = 0, mem_completed = 0, mirror_bytes = 0, st_mirror_bytes_freed = 0;
int64_t st_mirrors_freed = 0;
uint64_t budget = 512ull << 20;
uint64_t mirror_budget() { return budget; }
std::vector<uint64_t> freed;   // (the pools whose mirror went, by lo)
void mirror_free(Pool& p) {
    freed.push_back(p.lo), mirror_bytes -= p.hi - p.lo, st_mirrors_freed++;
    p.mstate = Pool::MIRROR_NONE;
}
void logf(const char*, ...) {}
#ifdef MIRROR_PAUSE_IDLE_OFF
constexpr bool kSwitch = false;
#else
constexpr bool kSwitch = true;
#endif
bool env_on_or(const char* name, int fallback) { return std::string(name) == "RX_VK_MIRROR_PAUSE_IDLE" ? kSwitch : fallback != 0; }
std::atomic<bool> mirror_game_paused{false};   // (memory_game_paused: the host's HOS_OPT_GAME_PAUSED)

#include "cut/mirror_give_back.inc"

constexpr uint64_t MB = 1ull << 20, WORLD = 0x7f00000000;

/// A world pool with its mirror, brought up to date by the submission now (mirror_sync's stamps)
Pool& world_pool() {
    imported.clear(), retired_pools.clear(), freed.clear();
    Pool& p = imported[WORLD];
    p.lo = WORLD, p.hi = WORLD + 8 * MB, p.mstate = Pool::MIRROR_ON;
    p.synced_epoch = mirror_epoch, p.synced_idle = mirror_idle_epoch;
    mirror_bytes = 8 * MB;
    return p;
}
/// n submissions that bind no world pool: the game's pause menu (paused) or play elsewhere, each followed by
/// memory_begin_submission's give-back every 64th one
void submissions(uint64_t n, bool paused) {
    for (uint64_t i = 0; i < n; ++i) {
        memory_game_paused(paused);   // (the host's HOS_OPT_GAME_PAUSED, as gpu/vk/settings/actions.cpp passes it)
        mirror_epoch_advance();
        mem_completed = mirror_epoch;       // (the GPU keeps up)
        if (mirror_epoch % 64 == 0) mirrors_give_back(0);
    }
}

}  // namespace

TEST_CASE("a mirror left unbound by the game's pause menu stays (issue 3851)") {
    world_pool();
    submissions(7200, true);   // (20 s of pause menu at 6 submissions a present, 60 a second: past kLongIdle's 6000)
    if (!kSwitch) {   // (=0: the pause counted, as before: gone past 6000 submissions, during the pause)
        CHECK(freed == std::vector<uint64_t>{WORLD});
        return;
    }
    CHECK_MESSAGE(freed.empty(), "the world's mirror went during the pause: the first frame back makes it again");
    submissions(5000, false);   // (back in play, still not bound: not long idle yet, the pause not counted)
    CHECK(freed.empty());
    submissions(1100, false);   // (6100 unpaused submissions since its sync: long idle, as main)
    CHECK(freed == std::vector<uint64_t>{WORLD});
}

TEST_CASE("with no pause up, a mirror goes after kLongIdle submissions, as on main") {
    world_pool();
    submissions(5999, false);
    CHECK(freed.empty());
    submissions(128, false);   // (a 64th submission past 6000 among them, wherever the count starts)
    CHECK(freed == std::vector<uint64_t>{WORLD});
}

TEST_CASE("time before and after a pause adds up") {
    world_pool();
    submissions(3000, false), submissions(4000, true), submissions(2900, false);
    if (!kSwitch) {   // (=0: 9900 submissions, the pause counted)
        CHECK(freed == std::vector<uint64_t>{WORLD});
        return;
    }
    CHECK(freed.empty());   // (5900 unpaused)
    submissions(200, false);
    CHECK(freed == std::vector<uint64_t>{WORLD});
}

TEST_CASE("for room, a mirror idle 600 submissions still goes during a pause, as on main") {
    world_pool();
    budget = 8 * MB;
    mirror_bytes += MB;   // (over the budget from the start: a wanted mirror does not fit)
    submissions(512, true);
    CHECK(freed.empty());   // (not idle for 600 yet: kept, over the budget or not)
    submissions(192, true);   // (704 since its sync: a 64th submission past 600 among them, wherever the count starts)
    CHECK(freed == std::vector<uint64_t>{WORLD});
    budget = 512ull << 20;
}

TEST_CASE("a pause that comes just before kLongIdle keeps the mirror through it") {
    world_pool();
    submissions(5990, false);   // (10 submissions short of long idle when the pause menu opens)
    submissions(7200, true);
    if (!kSwitch) {
        CHECK(freed == std::vector<uint64_t>{WORLD});
        return;
    }
    CHECK(freed.empty());
    submissions(128, false);   // (past 6000 unpaused, a 64th submission among them: long idle, as main)
    CHECK(freed == std::vector<uint64_t>{WORLD});
}
