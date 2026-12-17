// gpu/vk/precompile_handoff.h's slow first (slow_first, order's first places, Giants::hand_over; reports/2026-11-15-slow-first.md), as
// vk_draw.cpp's precompile_run and behind_worker drive them under dev.fixes.compiler_service (MoltenVK). No GPU: threads stand for
// the precompile's workers, a clock moved by hand for minutes.
// - the switch and the pick: what an earlier run found slow for RX_VK_SLOW_FIRST_S (240) or more, of the compute and mesh fallback
//   programs, none heavy, the longest first, at most the giant limit less one; 0 or a limit of one: none;
// - the order: those first, the rest as before, each item once;
// - run 36's shape before the game: 44511d69 (126,010 words, found slow at 641 s) is the first run any worker gets, a giant like any
//   other: with it the bound is still four giants in flight;
// - at the hand-off, with the memory short of a room as in runs 32 and 34-36 and I41a: handed to play, it keeps no place, so a
//   deferred giant goes on beside it once the hold is over, one at a time, and a heavy one begins beside it once it is stale; not
//   handed (the control, as before the change), it keeps every one of them back until it ends;
// - a try alone still waits for it; while young it still keeps a heavy one back; a run not first, a heavy one's, one whose place was
//   given back for its try alone, or one first but begun after the hand-off: never handed;
// - sixteen workers over 400 items with six heavy ones and the slow one first, the hand-off in the middle, the memory short behind
//   the game: the slow one begun first, four giants at most before the game, one at a time beside it behind the game, giants and
//   the heavy ones built behind the game while it still runs, every item once, every heavy one alone.
//   tests/test_slow_first.py.
#include "precompile_handoff.h"
#include "system_memory.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

using namespace precompile_handoff;

static int fails = 0;
#define CHECK(c, ...)                                                                                                                \
    do {                                                                                                                             \
        if (!(c)) {                                                                                                                  \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                         \
            std::printf(__VA_ARGS__);                                                                                                \
            std::printf("\n");                                                                                                       \
            fails++;                                                                                                                 \
        }                                                                                                                            \
    } while (0)

static void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

/// A clock the tests move by hand (Board::clock): the precompile's minutes in no time
static std::atomic<int64_t> fake_ns{0};
static int64_t fake_now() { return fake_ns.load(); }
static void pass_s(double s) { fake_ns += (int64_t)(s * 1e9); }

/// The system's memory as runs 32 and 34-36 had it behind the game: pressure normal, about 11.7 GB available, short of the 16384 MB
/// room a second giant needs; with none in flight one starts (memory_lets_first_giant)
struct Memory {
    std::mutex mu;
    SystemMemory m;
    Memory() {
        m.known = true, m.level = 1, m.available_mb = 11745, m.physical_mb = 65536, m.footprint_mb = 13625;
        m.swap_used_mb = 19116, m.swap_total_mb = 20480;
    }
    void set(int level, uint64_t available_mb) {
        std::lock_guard lk(mu);
        m.level = level, m.available_mb = available_mb;
    }
    Giants::Read reader() {
        return [this] {
            std::lock_guard lk(mu);
            return m;
        };
    }
};

/// A precompile's order: each item's words and whether it is heavy, handed out through Giants as behind_worker does
struct Order {
    std::vector<uint64_t> words;
    std::vector<bool> heavy;
    std::atomic<size_t> next{0};
    std::vector<uint32_t> runs;
    std::vector<size_t> deferred;
    Giants::Got take(Giants& g, size_t* at, bool* held, bool* alone) {
        size_t n = 0;
        return g.next([&](size_t* t) { return claim_below(next, runs, words.size(), t); }, words.size(),
                      [&](size_t i) { return words[i]; }, [&](size_t i) { return (bool)heavy[i]; },
                      [&](size_t i, size_t) { deferred.push_back(i); }, at, &n, held, alone);
    }
};

/// The precompile's gate on the fake clock with the stale time, sharing a board, as precompile_run makes it (16 workers: 4 giants)
struct Stage {
    Board board{100000};
    Giants g{4, 100000, 16};
    Memory mem;
    Stage() {
        fake_ns = 0;
        board.clock(fake_now), board.stale_s(stale_compile_s(nullptr));
        g.share(&board);
    }
    /// precompile_run's hand-off: the hold, the share's bound (3 of 4 workers), the memory gate; hand_over(first) when handed
    size_t hand_off(size_t first, bool handed) {
        g.hold();
        g.phase(4);
        g.memory(16384, mem.reader(), [](const MemoryTurn&) {});
        return handed ? g.hand_over(first) : 0;
    }
};

/// A run's end as behind_worker has it: left before its place is given back
static void finish(Giants& g, size_t at, bool held, bool alone) {
    g.run_left(at, alone);
    if (held) g.end();
}

/// (1) RX_VK_SLOW_FIRST_S, and which items slow_first picks
static void the_pick() {
    CHECK(slow_first_s(nullptr) == 240.0 && slow_first_s("") == 240.0 && slow_first_s("0") == 0.0 && slow_first_s("90") == 90.0 &&
              slow_first_s("-5") == 0.0,
          "RX_VK_SLOW_FIRST_S not taken");
    // (computes 0-3, fallbacks 4-5 (singles: 6), notes 6-7; the slow list: 1 at 641 s, 2 at 429.8 s (cecd5e31's), 3 at 228.3 s
    // (3e6fe279's), 4 a heavy fallback at 900 s, 5 a fallback at 300 s, note 6 at 999 s)
    const std::vector<double> slow = {0, 641, 429.8, 228.3, 900, 300, 999, 0};
    const std::vector<bool> heavy = {false, false, false, false, true, false, false, false};
    const auto s = [&](size_t i) { return slow[i]; };
    const auto not_heavy = [&](size_t i) { return !heavy[i]; };
    std::vector<uint32_t> f = slow_first(6, s, 240, 3, not_heavy);
    CHECK(f == std::vector<uint32_t>({1, 2, 5}), "pick: got %zu items (%u %u %u), expected 1 2 5: 641 s, 429.8 s, 300 s", f.size(),
          f.size() > 0 ? f[0] : 99, f.size() > 1 ? f[1] : 99, f.size() > 2 ? f[2] : 99);
    f = slow_first(6, s, 240, 1, not_heavy);
    CHECK(f == std::vector<uint32_t>({1}), "pick: at most one: not the longest alone (%zu)", f.size());
    CHECK(slow_first(6, s, 0, 3, not_heavy).empty() && slow_first(6, s, 240, 0, not_heavy).empty(),
          "pick: RX_VK_SLOW_FIRST_S=0, or a giant limit of one, still put some first");
    f = slow_first(6, s, 200, 3, [](size_t) { return true; });
    CHECK(f == std::vector<uint32_t>({4, 1, 2}), "pick: with no heavy one, 200 s: not 4 1 2 (%zu)", f.size());
    f = slow_first(8, s, 240, 9, not_heavy);
    CHECK(f.size() == 4 && f[0] == 6, "pick: the singles' bound passed (a note picked): %zu", f.size());
}

/// (2) The order with first places: them first as given, every other item where it was, each once
static void the_order() {
    // (computes 0-3, fallbacks 4-5, notes 6-9; 1 found slow at 641 s, note 8 at 20 s, 3 at 100 s)
    const std::vector<uint64_t> words = {900, 126010, 10, 300, 70, 20, 0, 0, 0, 0};
    const std::vector<double> slow = {0, 641, 0, 100, 0, 0, 0, 0, 20, 0};
    const auto s = [&](size_t i) { return slow[i]; };
    const auto w = [&](size_t i) { return words[i]; };
    const std::vector<uint32_t> before = order(4, 2, 4, s, w, {});
    CHECK(before == std::vector<uint32_t>({6, 7, 9, 5, 4, 2, 0, 8, 3, 1}), "order without first: changed");
    CHECK(before.back() == 1, "order without first: the slowest is not last, as the twelve runs had it");
    const std::vector<uint32_t> first = slow_first(6, s, 240, 3, [](size_t) { return true; });
    const std::vector<uint32_t> o = order(4, 2, 4, s, w, first);
    CHECK(o == std::vector<uint32_t>({1, 6, 7, 9, 5, 4, 2, 0, 8, 3}), "order with first: got %u %u %u %u %u %u %u %u %u %u", o[0], o[1],
          o[2], o[3], o[4], o[5], o[6], o[7], o[8], o[9]);
    std::vector<int> seen(10, 0);
    for (uint32_t i : o) seen[i]++;
    bool once = true;
    for (int c : seen) once = once && c == 1;
    CHECK(once && o.size() == 10, "order with first: an item twice or left out");
}

/// (3) Before the game: the slow one is the first run, a giant like any other; with it four giants in flight, the fifth deferred
static void bound_before_the_game() {
    Stage st;
    Giants& g = st.g;
    Order o;
    o.words = {126010, 150000, 150000, 150000, 150000, 500};
    o.heavy = std::vector<bool>(6, false);
    size_t at = 99;
    bool held = false, alone = false;
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Run && at == 0 && held, "the slow one not the first run, or not a giant's");
    for (size_t k = 1; k <= 3; k++)
        CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Run && at == k && held, "giant %zu not given beside the slow one", k);
    const Giants::Got got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 5 && !held && o.deferred.size() == 1 && o.deferred[0] == 4,
          "a fifth giant began beside four (the slow one counts in the bound before the game): got %d at %zu, %zu deferred", (int)got,
          at, o.deferred.size());
    CHECK(g.running() == 4 && g.peak() == 4 && g.handed() == 0, "before the game: %u running, peak %u, %u handed (4, 4, 0)", g.running(),
          g.peak(), g.handed());
    CHECK(g.hand_over(0) == 0 && g.handed() == 0, "hand_over(0): something handed with no first places");
    finish(g, 5, false, false);
    for (size_t k = 0; k <= 3; k++) finish(g, k, true, false);
}

/// (4) Run 36's hand-off with the memory short of a room: the slow one in flight 346 s, handed (or, the control, not): giants
/// deferred during the hold go on one at a time beside it, and a heavy one begins beside it, the stale one; not handed, it keeps
/// every one of them back until it ends
static void handed_with_memory_short(bool handed) {
    const char* how = handed ? "handed" : "not handed";
    Stage st;
    Giants& g = st.g;
    Order o;
    o.words = {126010, 150000, 500, 150000, 347403};   // (44511d69's, a giant, a small one, a giant, 5096bcc7's size: heavy)
    o.heavy = {false, false, false, false, true};
    size_t at = 99;
    bool held = false, alone = false;
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Run && at == 0 && held, "%s: the slow one not begun first", how);
    pass_s(346);   // (#36's precompile)
    const size_t n = st.hand_off(1, handed);
    CHECK(n == (handed ? 1u : 0u) && g.handed() == n, "%s: %zu handed, %u still handed", how, n, g.handed());
    Giants::Got got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 2 && !held && o.deferred.size() == 1, "%s: the hold: a giant began, or the small one not "
          "given (got %d at %zu)", how, (int)got, at);
    finish(g, 2, false, false);
    pass_s(2.3);
    g.release();   // (the game's first frame)
    got = o.take(g, &at, &held, &alone);
    if (!handed) {
        CHECK(got == Giants::Got::Wait && g.running() == 1, "control: a giant began beside the slow one with the memory short "
              "(got %d at %zu)", (int)got, at);
        pass_s(600);
        CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait && g.alone_runs() == 0,
              "control: 946 s in, something began beside the slow one");
        finish(g, 0, true, false);   // (made)
        got = o.take(g, &at, &held, &alone);
        CHECK(got == Giants::Got::Run && at == 4 && alone, "control: the slow one made, the heavy one not begun (got %d at %zu)", (int)got,
              at);
        finish(g, 4, true, true);
        for (size_t want : {1, 3}) {
            got = o.take(g, &at, &held, &alone);
            CHECK(got == Giants::Got::Run && at == want && held, "control: after it, giant %zu not given (got %d at %zu)", want, (int)got,
                  at);
            finish(g, at, true, false);
        }
        return;
    }
    CHECK(got == Giants::Got::Run && at == 1 && held && g.running() == 2 && g.handed() == 1,
          "handed: the deferred giant not begun beside the slow one (got %d at %zu, %u running)", (int)got, at, g.running());
    // (another giant: the memory lets only the first one, and the one just begun counts)
    got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Wait && o.deferred.size() == 3 && !g.alone_running(),
          "handed: a second giant, or the heavy one, began with the memory short (got %d at %zu, %zu deferred)", (int)got, at,
          o.deferred.size());
    pass_s(30);
    finish(g, 1, true, false);
    got = o.take(g, &at, &held, &alone);
    const Giants::Beside b = g.alone_beside();
    // (the handed one is the precompile's run on the gate, play's on no list of the board's: one run beside, no giant of play's)
    CHECK(got == Giants::Got::Run && at == 4 && held && alone && b.runs == 1 && b.wanted == 0 && b.giants == 0,
          "handed: the heavy one did not begin beside the stale slow one alone (got %d at %zu; beside %zu runs, %u wanted, %u giants)",
          (int)got, at, b.runs, b.wanted, b.giants);
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait, "handed: something began beside the heavy one");
    pass_s(91.5);
    finish(g, 4, true, true);
    got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 3 && held, "handed: after the heavy one, the giant not given (got %d at %zu)", (int)got, at);
    finish(g, 3, true, false);
    pass_s(500);   // (the slow one made, about 965 s after it began)
    finish(g, 0, true, false);
    CHECK(g.running() == 0 && g.handed() == 0 && g.in_flight() == 0 && st.board.giants() == 0, "handed: left counted (%u running, %u "
          "handed, %u in flight, %u on the board)", g.running(), g.handed(), g.in_flight(), st.board.giants());
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::None, "handed: not every item given");
}

/// (5) What a handed one still does: a try alone waits for it (on the board too); while young (a precompile shorter than the stale
/// time) it keeps a heavy one back, not the giants
static void handed_still_counts() {
    {
        Stage st;
        Giants& g = st.g;
        st.mem.set(1, 40000);   // (room enough)
        Order o;
        o.words = {126010, 150000};
        o.heavy = {false, false};
        size_t at = 99;
        bool held = false, alone = false;
        o.take(g, &at, &held, &alone), o.take(g, &at, &held, &alone);   // (the slow one, then a giant)
        pass_s(300);
        CHECK(st.hand_off(1, true) == 1, "try alone: not handed");
        g.release();
        const size_t t = g.solo_ask(1);   // (the giant failed: its place given back, its try alone queued)
        CHECK(st.board.giants() == 1 && !g.solo(t), "try alone: went with the handed one in flight (%u on the board)", st.board.giants());
        finish(g, 1, false, false);
        pass_s(600);
        CHECK(!g.solo(t), "try alone: went beside a handed one 900 s old");
        finish(g, 0, true, false);
        CHECK(g.solo(t), "try alone: did not go once the handed one ended");
        g.solo_end();
    }
    {
        Stage st;
        Giants& g = st.g;
        Order o;
        o.words = {126010, 347403, 150000, 500};
        o.heavy = {false, true, false, false};
        size_t at = 99;
        bool held = false, alone = false;
        o.take(g, &at, &held, &alone);   // (the slow one)
        pass_s(100);   // (a short precompile: the slow one 100 s old at the hand-off)
        CHECK(st.hand_off(1, true) == 1, "young: not handed");
        g.release();
        Giants::Got got = o.take(g, &at, &held, &alone);   // (the heavy one queued, not ready: the giant claimed after it begins)
        CHECK(got == Giants::Got::Run && at == 2 && held && g.alone_waiting() && g.alone_runs() == 0,
              "young: the giant not begun beside the young handed one, or the heavy one began (got %d at %zu)", (int)got, at);
        finish(g, 2, true, false);
        got = o.take(g, &at, &held, &alone);
        CHECK(got == Giants::Got::Run && at == 3 && !held, "young: the small one not given (got %d)", (int)got);
        finish(g, 3, false, false);
        pass_s(139);
        CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait && g.alone_runs() == 0, "young: 239 s, a heavy one began beside it");
        pass_s(1);
        got = o.take(g, &at, &held, &alone);
        CHECK(got == Giants::Got::Run && at == 1 && alone, "young: 240 s, the heavy one did not begin beside the stale one (got %d)",
              (int)got);
        finish(g, 1, true, true);
        finish(g, 0, true, false);
    }
}

/// (6) Never handed: a run not among the first places, a heavy one's run alone, one whose place was given back for its try alone, a
/// small one's, or a first one that began only after the hand-off (it then counts as any giant: the bound kept)
static void never_handed() {
    {
        Stage st;
        Giants& g = st.g;
        st.mem.set(1, 40000);
        Order o;
        o.words = {347403, 500, 150000, 150000};
        o.heavy = {true, false, false, false};
        size_t at = 99;
        bool held = false, alone = false;
        CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Run && at == 0 && alone, "a heavy one first not run alone");
        CHECK(g.hand_over(4) == 0 && g.handed() == 0, "a heavy one's run handed");
        finish(g, 0, true, true);
        o.take(g, &at, &held, &alone);   // (1: small)
        o.take(g, &at, &held, &alone);   // (2: giant)
        o.take(g, &at, &held, &alone);   // (3: giant)
        const size_t t = g.solo_ask(2);   // (2 failed: its place given back)
        CHECK(g.hand_over(3) == 0, "a small run, or one whose place was given back, handed");
        CHECK(g.hand_over(4) == 1 && g.handed() == 1, "the giant at 3 not handed with four first places");
        const size_t again = g.solo_ask(3);   // (3 failed too: no longer handed, its place given back)
        CHECK(g.handed() == 0 && g.running() == 0, "a handed one's try alone: still handed (%u) or counted (%u)", g.handed(), g.running());
        g.solo_cancel(t), g.solo_cancel(again);
        finish(g, 1, false, false), finish(g, 2, false, false), finish(g, 3, false, false);
    }
    {
        Stage st;
        Giants& g = st.g;
        Order o;
        o.words = {126010, 150000};
        o.heavy = {false, false};
        size_t at = 99;
        bool held = false, alone = false;
        CHECK(st.hand_off(1, true) == 0, "nothing in flight: something handed");   // (the slow one not begun before the game)
        g.release();
        CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Run && at == 0 && held && g.handed() == 0,
              "begun after the hand-off: handed");
        CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait && o.deferred.size() == 1,
              "begun after the hand-off, it does not count: a giant began beside it with the memory short");
        finish(g, 0, true, false);
        CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Run && at == 1, "the deferred giant not given after it");
        finish(g, 1, true, false);
    }
}

/// (7) Sixteen workers over 400 items, six heavy, the slow one first, the clock a quarter of a second a millisecond; once 300 items
/// are done (or 200 s on the clock: the slow one still young), the hand-off: the hold, the share's bound, the memory short of a
/// room, the slow one handed, then the precompile's minutes (346 s, #36's) at once, and the game's first frame 50 ms later. The slow
/// one compiles until four giant compiles have begun beside it behind the game (or 5 s after the hand-off, which then fails). Every
/// heavy one waits until the hand-off (before it the slow one is young), then runs alone: no run beside it but stale ones
static void workers_slow_first() {
    Stage st;
    Giants& g = st.g;
    Order o;
    o.words.push_back(126010), o.heavy.push_back(false);   // (the slow one, first)
    for (size_t i = 1; i < 400; i++) {
        const bool heavy = i % 67 == 13;
        o.words.push_back(heavy ? 350000 : i % 9 == 0 ? 150000 + i : 500 + i);
        o.heavy.push_back(heavy);
    }
    size_t heavy_n = 0;
    for (bool h : o.heavy) heavy_n += h;
    std::vector<std::atomic<int>> built(o.words.size());
    std::atomic<int> done{0}, left{0}, beside_heavy{0}, giants_before{0}, peak_before{0}, giants_behind{0}, peak_behind{0},
        behind_begun{0}, heavy_behind{0}, heavy_before{0};
    std::atomic<bool> handed{false}, slow_done{false}, slow_running{false}, stop{false};
    std::mutex dmu, imu;
    std::map<size_t, int64_t> in_flight;   // (each run's first item: when it began, by the fake clock)
    bool heavy_running = false;            // (under imu)
    const auto peak = [](std::atomic<int>& p, int v) {
        for (int was = p.load(); v > was && !p.compare_exchange_weak(was, v);) {
        }
    };
    std::thread ticker([&] {
        const auto t0 = std::chrono::steady_clock::now();
        bool handed_off = false;
        auto handed_t = t0;
        while (left.load() < 16) {
            if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(20)) {
                stop = true;
                break;
            }
            sleep_ms(1);
            pass_s(0.25);
            if (!handed_off && (done.load() >= 300 || fake_now() >= (int64_t)200e9)) {   // (precompile_run's hand-off)
                handed_off = true, handed_t = std::chrono::steady_clock::now();
                const size_t n = st.hand_off(1, true);
                handed = true;
                pass_s(346);
                if (n != 1) std::printf("FAIL workers: the slow one not in flight at the hand-off, or not handed (%zu)\n", n), fails++;
            }
            if (handed_off && std::chrono::steady_clock::now() - handed_t > std::chrono::milliseconds(50)) g.release();
            if (handed_off && (behind_begun.load() >= 4 || std::chrono::steady_clock::now() - handed_t > std::chrono::seconds(5)))
                slow_done = true;
        }
    });
    std::vector<std::thread> workers;
    for (int w = 0; w < 16; w++)
        workers.emplace_back([&] {
            for (;;) {
                if (stop) break;
                size_t at = 0, n = 0;
                bool held = false, alone = false;
                const bool behind = handed.load();   // (read before the run is asked for: a run said behind began behind)
                const Giants::Got got = g.next([&](size_t* t) { return claim_below(o.next, o.runs, o.words.size(), t); },
                                               o.words.size(), [&](size_t i) { return o.words[i]; },
                                               [&](size_t i) { return (bool)o.heavy[i]; },
                                               [&](size_t i, size_t) {
                                                   std::lock_guard lk(dmu);
                                                   o.deferred.push_back(i);
                                               },
                                               &at, &n, &held, &alone);
                if (got == Giants::Got::None) break;
                if (got == Giants::Got::Wait) {
                    sleep_ms(1);
                    continue;
                }
                const bool slow = at == 0;
                if (slow) slow_running = true;
                {   // (beside a heavy one: a run younger than the stale time, the slow one aside; none at all begins while it runs)
                    std::lock_guard lk(imu);
                    const int64_t now = fake_now();
                    if (alone) {
                        for (const auto& [a, t] : in_flight)
                            if (a != 0 && now - t < (int64_t)240e9) beside_heavy++;
                        heavy_running = true;
                        if (!handed.load()) heavy_before++;      // (before the game: the slow one is young then)
                        else if (slow_running) heavy_behind++;   // (behind it, beside the slow one; after it ends, neither)
                    } else if (heavy_running) {
                        beside_heavy++;
                    }
                    in_flight[at] = now;
                }
                // (giants counted after the gate counted them and let go before it does: never more than the gate's own counts)
                if (held && !behind) peak(peak_before, ++giants_before);
                if (held && behind && !slow) {
                    peak(peak_behind, ++giants_behind);
                    if (slow_running) behind_begun++;
                }
                if (slow) {
                    while (!slow_done && !stop) sleep_ms(1);
                } else {
                    sleep_ms(alone ? 8 : held ? 4 : 1);
                }
                for (size_t k = at; k < at + n; k++) built[k]++;
                {
                    std::lock_guard lk(imu);
                    in_flight.erase(at);
                    if (alone) heavy_running = false;
                }
                if (slow) slow_running = false;
                if (held && !behind) giants_before--;
                if (held && behind && !slow) giants_behind--;
                done++;
                finish(g, at, held, alone);
            }
            left++;
        });
    for (std::thread& t : workers) t.join();
    ticker.join();
    size_t once = 0;
    for (auto& b : built) once += b.load() == 1;
    const bool slow_deferred = std::find(o.deferred.begin(), o.deferred.end(), (size_t)0) != o.deferred.end();
    CHECK(!stop, "workers: not all left within 20 s");
    CHECK(!slow_deferred, "workers: the slow one, first in the order, was deferred");
    CHECK(once == o.words.size(), "workers: %zu of %zu items built once", once, o.words.size());
    CHECK(peak_before.load() <= 4, "workers: %d giants in flight before the game, the bound 4", peak_before.load());
    CHECK(peak_behind.load() <= 1, "workers: %d giants begun behind the game in flight at once beside the slow one, the memory lets 1",
          peak_behind.load());
    CHECK(behind_begun.load() >= 4, "workers: %d giant compiles began behind the game while the slow one was in flight (4 sought, "
          "5 s)", behind_begun.load());
    CHECK(heavy_before.load() == 0 && heavy_behind.load() >= 1,
          "workers: %d heavy ones began before the game (beside the young slow one), %d behind it beside the slow one",
          heavy_before.load(), heavy_behind.load());
    CHECK(beside_heavy.load() == 0 && g.alone_runs() == heavy_n, "workers: %d young runs beside a heavy one; %zu of %zu heavy run alone",
          beside_heavy.load(), g.alone_runs(), heavy_n);
    CHECK(g.running() == 0 && g.handed() == 0 && g.in_flight() == 0 && st.board.giants() == 0, "workers: left counted");
    std::printf("slow first, 16 workers: %zu items built once, %zu heavy run alone (%d behind the game beside the slow one), %d giants "
                "begun behind the game beside it (at most %d at once), at most %d before the game, %zu deferred, %.0f s on the clock\n",
                once, g.alone_runs(), heavy_behind.load(), behind_begun.load(), peak_behind.load(), peak_before.load(),
                o.deferred.size(), (double)fake_ns.load() / 1e9);
}

int main() {
    the_pick();
    the_order();
    bound_before_the_game();
    handed_with_memory_short(true);
    handed_with_memory_short(false);
    handed_still_counts();
    never_handed();
    workers_slow_first();
    if (fails) {
        std::printf("%d failures\n", fails);
        return 1;
    }
    std::printf("PASS slow_first_test\n");
    return 0;
}
