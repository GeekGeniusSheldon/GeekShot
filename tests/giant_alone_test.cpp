// gpu/vk/precompile_handoff.h's heavy compiles (heavy_compile, Giants' run alone; reports/2026-11-15-giant-compile-2.md), as
// vk_draw.cpp's behind_worker drives them under dev.fixes.compiler_service (MoltenVK). No GPU: threads stand for the precompile's
// workers.
// - the defaults and the measure: run 31's three giants (8,013 x 2,276 and 7,982 x 2,316 chains x words) heavy, every other module
//   noted in runs 23-31 (5.4M at most) not; the 1.09M-word mesh fallbacks heavy by size; 0 turns either off;
// - one claimed while others run: deferred (said once), nothing new taken, the runs in flight drain, then it runs alone, the next
//   one only after it has left; giants deferred before it wait behind it;
// - it waits while play's giant is in flight or play waits for a compile, while the hold lasts, and at critical memory pressure;
// - sixteen workers over 400 items with heavy ones among them: every item built once, nothing else in flight while a heavy one
//   runs, at most limit giants at once otherwise, no worker left waiting;
// - next() without heavy_of is the gate as before;
// - a compile that never ends (reports/2026-11-15-giant-starve.md; run 36's 44511d69): play's, wanted and begun, keeps the heavy
//   ones and the giants behind its want back for the stale time and no longer (Board::stale_s, RX_VK_STALE_COMPILE_S); a heavy one
//   of play's for ever; a run of the precompile's for the stale time, a young one until it leaves; critical memory and the hold
//   still do; with no stale time (0) as before; sixteen workers beside a compile of play's that never ends build every item.
//   tests/test_giant_alone.py.
#include "precompile_handoff.h"
#include "private_memory.h"
#include "system_memory.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

using namespace precompile_handoff;
using private_memory::local_weight;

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

/// (1) The defaults and the measure
static void defaults() {
    CHECK(heavy_weight(nullptr) == 10000000 && heavy_weight("") == 10000000 && heavy_weight("0") == 0 && heavy_weight("5") == 5,
          "RX_VK_HEAVY_WEIGHT not taken");
    CHECK(heavy_words(nullptr) == 1000000 && heavy_words("0") == 0, "RX_VK_HEAVY_WORDS not taken");
    const uint64_t w31a = local_weight(8013, 9104), w31b = local_weight(7982, 9264), ecbb = local_weight(2848, 7472),
                   b4b1 = local_weight(2425, 7680), m1 = local_weight(2892, 7472);
    CHECK(w31a == 8013ull * 2276 && w31b == 7982ull * 2316, "the weights: %llu %llu", (unsigned long long)w31a, (unsigned long long)w31b);
    const uint64_t W = heavy_weight(nullptr), N = heavy_words(nullptr);
    CHECK(heavy_compile(w31a, 346889, W, N) && heavy_compile(w31b, 463330, W, N), "run 31's giants not heavy");
    CHECK(!heavy_compile(ecbb, 536158, W, N) && !heavy_compile(b4b1, 563834, W, N), "a module that compiles in 17-27 s heavy");
    CHECK(heavy_compile(m1, 1087093, W, N) && !heavy_compile(m1, 1087093, W, 0), "the 1.09M-word mesh fallbacks by size");
    CHECK(!heavy_compile(w31a, 346889, 0, 0), "RX_VK_HEAVY_WEIGHT=0 RX_VK_HEAVY_WORDS=0: still heavy");
    CHECK(!heavy_compile(local_weight(141, 3456), 555383, W, N), "184791cd (141 chains) heavy");
}

/// (2) One worker's view: a heavy one claimed while two runs are in flight is deferred, nothing new is taken until they have left,
/// then it runs alone; the others wait until it has left, then the order goes on, the giant deferred meanwhile included
static void drains_then_alone() {
    Board board(100);
    Giants g(4, 100, 16);
    g.share(&board);
    Order o;
    o.words = {50, 60, 500, 70, 600};
    o.heavy = {false, false, true, false, false};
    size_t a = 99, b = 99, at = 99;
    bool held = false, alone = false;
    CHECK(o.take(g, &a, &held, &alone) == Giants::Got::Run && a == 0 && !held && !alone, "the first small item");
    CHECK(o.take(g, &b, &held, &alone) == Giants::Got::Run && b == 1 && g.in_flight() == 2, "the second small item");
    Giants::Got got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Wait && o.deferred.size() == 1 && o.deferred[0] == 2 && g.alone_waiting(),
          "a heavy one with two in flight: not deferred (got %d, %zu deferred)", (int)got, o.deferred.size());
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait && o.next.load() == 3, "something new taken while a heavy one waits");
    g.run_left(a, false);
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait, "a heavy one started with one run in flight");
    g.run_left(b, false);
    got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 2 && held && alone && board.giants() == 1 && g.in_flight() == 1 && g.alone_running(),
          "drained: the heavy one not run alone (got %d at %zu held %d alone %d)", (int)got, at, (int)held, (int)alone);
    const Giants::Beside none = g.alone_beside();
    CHECK(!none.runs && !none.wanted && !none.giants, "drained: the heavy one said to begin beside others");
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait && o.next.load() == 3, "something taken while a heavy one runs alone");
    g.end(), g.run_left(2, true);
    CHECK(!g.alone_running() && g.in_flight() == 0 && board.giants() == 0 && g.alone_runs() == 1, "the heavy one did not leave");
    got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 3 && !alone, "after it, the order did not go on (got %d at %zu)", (int)got, at);
    got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 4 && held && !alone, "a giant after it not taken beside a small item");
    g.end(), g.run_left(3, false), g.run_left(4, false);
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::None && g.in_flight() == 0, "nothing left: not None");
}

/// (3) A heavy one waits while play's giant is in flight, while play waits for a compile, while the hold lasts, and while the
/// memory pressure is critical, the other runs going on meanwhile (no drain for it yet); it goes once each has passed
static void waits_for_play_hold_memory() {
    Board board(100);
    Giants g(4, 100, 16);
    g.share(&board);
    g.phase(4);
    SystemMemory m;
    m.known = true, m.level = 4, m.available_mb = 900, m.physical_mb = 65536, m.footprint_mb = 10000;
    std::mutex mu;
    g.memory(16384, [&] { std::lock_guard lk(mu); return m; }, [](const MemoryTurn&) {});
    Order o;
    o.words = {500, 50};
    o.heavy = {true, false};
    size_t at = 99;
    bool held = false, alone = false;
    Giants::Got got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 1 && !alone && g.alone_waiting() && o.deferred.size() == 1,
          "critical: the small item behind a heavy one kept back (got %d at %zu)", (int)got, at);
    g.run_left(1, false);
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait && g.alone_waiting(), "critical: a heavy one started");
    {
        std::lock_guard lk(mu);
        m.level = 2, m.available_mb = 9000;   // (warning, short of a room: none in flight, so a giant may start)
    }
    const Board::Span s = board.play_begin(500);   // (play's giant in flight)
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait, "a heavy one started beside play's giant");
    board.play_end(s);
    board.want(0x7, 0);
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait, "a heavy one started while play waits for a compile");
    board.unwant(0x7, 0);
    g.hold();
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait, "a heavy one started during the hold");
    g.release();
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Run && at == 0 && alone, "everything passed: the heavy one did not start");
    g.end(), g.run_left(0, true);
}

/// (4) Sixteen workers over 400 items, some giants and six heavy ones: every item built once; nothing else in flight while a heavy
/// one runs; giants at most the limit at once; every worker leaves
static void workers_build_everything() {
    Board board(100000);
    Giants g(4, 100000, 16);
    g.share(&board);
    Order o;
    for (size_t i = 0; i < 400; i++) {
        const bool heavy = i % 67 == 13;
        o.words.push_back(heavy ? 350000 : i % 9 == 0 ? 150000 + i : 500 + i);
        o.heavy.push_back(heavy);
    }
    size_t heavy_n = 0;
    for (bool h : o.heavy) heavy_n += h;
    std::vector<std::atomic<int>> built(o.words.size());
    std::atomic<int> in_flight{0}, giants{0}, beside_heavy{0}, giant_peak{0};
    std::atomic<bool> heavy_running{false};
    std::mutex dmu;
    std::vector<std::thread> workers;
    for (int w = 0; w < 16; w++)
        workers.emplace_back([&] {
            for (;;) {
                size_t at = 0, n = 0;
                bool held = false, alone = false;
                const Giants::Got got = g.next([&](size_t* t) { return claim_below(o.next, o.runs, o.words.size(), t); },
                                               o.words.size(), [&](size_t i) { return o.words[i]; },
                                               [&](size_t i) { return (bool)o.heavy[i]; },
                                               [&](size_t i, size_t) {
                                                   std::lock_guard lk(dmu);
                                                   o.deferred.push_back(i);
                                               },
                                               &at, &n, &held, &alone);
                if (got == Giants::Got::None) return;
                if (got == Giants::Got::Wait) {
                    sleep_ms(1);
                    continue;
                }
                const int f = ++in_flight;
                if (alone) {
                    if (f != 1) beside_heavy++;
                    heavy_running = true;
                } else if (heavy_running) {
                    beside_heavy++;
                }
                if (held) {
                    const int k = ++giants;
                    int p = giant_peak.load();
                    while (k > p && !giant_peak.compare_exchange_weak(p, k)) {}
                }
                sleep_ms(alone ? 8 : held ? 4 : 1);
                for (size_t k = at; k < at + n; k++) built[k]++;
                if (alone) heavy_running = false;
                if (held) giants--, g.end();
                in_flight--;
                g.run_left(at, alone);
            }
        });
    for (std::thread& t : workers) t.join();
    size_t once = 0;
    for (auto& b : built) once += b.load() == 1;
    CHECK(once == o.words.size(), "%zu of %zu items built once", once, o.words.size());
    CHECK(beside_heavy.load() == 0, "%d runs in flight beside a heavy one", beside_heavy.load());
    CHECK(g.alone_runs() == heavy_n, "%zu heavy ones run alone, %zu heavy", g.alone_runs(), heavy_n);
    CHECK(giant_peak.load() <= (int)g.limit(), "giants in flight %d, limit %u", giant_peak.load(), g.limit());
    CHECK(g.in_flight() == 0 && g.running() == 0 && board.giants() == 0 && !g.alone_waiting(), "left in flight");
    std::printf("workers: %zu items built once, %zu heavy run alone, %zu deferred, peak %d giants\n", once, g.alone_runs(),
                o.deferred.size(), giant_peak.load());
}

/// (5) next() without heavy_of: no run is heavy, the bound as before
static void as_before() {
    Giants g(4, 100, 16);
    std::atomic<size_t> next{0};
    std::vector<uint32_t> runs;
    std::vector<uint64_t> words = {500, 600};
    size_t at = 0, n = 0;
    bool held = false;
    const auto take = [&] {
        return g.next([&](size_t* t) { return claim_below(next, runs, words.size(), t); }, words.size(),
                      [&](size_t i) { return words[i]; }, [](size_t, size_t) {}, &at, &n, &held);
    };
    CHECK(take() == Giants::Got::Run && held && take() == Giants::Got::Run && held && g.running() == 2 && g.alone_runs() == 0,
          "the gate without heavy ones changed");
    g.end(), g.end();
}

/// A clock the tests move by hand, for the stale time (Board::clock): run 36's minutes in no time
static std::atomic<int64_t> fake_ns{0};
static int64_t fake_now() { return fake_ns.load(); }
static void pass_s(double s) { fake_ns += (int64_t)(s * 1e9); }
static constexpr uint64_t K44 = 0x44511d69b52282adull;   // (run 36's compile that never ended: compute, 126,010 words, not heavy)

/// A board on the fake clock with a stale time, and a precompile behind the game sharing it
struct Stage {
    Board board{100000};
    Giants g{4, 100000, 16};
    explicit Stage(double stale_s) {
        fake_ns = 0;
        board.clock(fake_now), board.stale_s(stale_s);
        g.share(&board), g.phase(4);
    }
};

/// (6) Run 36: play asks for and begins its compile of 44511d69 at the load into play, and it never ends. The heavy ones wait for it
/// the stale time and no longer, then run alone one after the other, each saying what it began beside; the giant deferred behind
/// its want goes on then too
static void never_ending_play() {
    CHECK(stale_compile_s(nullptr) == 240.0 && stale_compile_s("") == 240.0 && stale_compile_s("0") == 0.0 &&
              stale_compile_s("90") == 90.0,
          "RX_VK_STALE_COMPILE_S not taken");
    CHECK(stale_compile_s("1e300") == 240.0 && stale_compile_s("inf") == 240.0 && stale_compile_s("nan") == 240.0 &&
              stale_compile_s("-5") == 240.0 && stale_compile_s("9x") == 240.0 && stale_compile_s("x") == 240.0 &&
              stale_compile_s("1e9") == 1e9,
          "RX_VK_STALE_COMPILE_S out of range or not a number: not the default");
    Stage st(stale_compile_s(nullptr));
    Board& board = st.board;
    Giants& g = st.g;
    board.want(K44, 0);
    const Board::Span s = board.play_begin(126010, false);
    CHECK(s.giant && !s.heavy && board.play_giants() == 1 && board.wanted() == 1, "play's compile not wanted and in flight");
    Order o;
    o.words = {347403, 150000, 463914, 500};   // (5096bcc7's size, a giant, 5c945415's, a small one)
    o.heavy = {true, false, true, false};
    size_t at = 99;
    bool held = false, alone = false;
    Giants::Got got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 3 && !held && !alone && o.deferred.size() == 3 && g.alone_waiting(),
          "play's compile fresh: a heavy one or the giant not held back, or the small one not given (got %d at %zu, %zu deferred)",
          (int)got, at, o.deferred.size());
    g.run_left(3, false);
    pass_s(239);
    got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Wait && g.alone_runs() == 0 && board.wanted() == 1, "239 s: a heavy one began beside play's compile "
          "(got %d)", (int)got);
    pass_s(1);
    CHECK(board.wanted() == 0 && !board.holds() && !board.play_keeps_heavy(), "240 s: play's compile still holds the precompile");
    got = o.take(g, &at, &held, &alone);
    const Giants::Beside b = g.alone_beside();
    CHECK(got == Giants::Got::Run && at == 0 && held && alone, "240 s: the first heavy one did not begin (got %d at %zu)", (int)got,
          at);
    CHECK(b.runs == 0 && b.wanted == 1 && b.giants == 1, "the heavy one began beside %zu runs, %u wanted, %u giants (0, 1, 1)", b.runs,
          b.wanted, b.giants);
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait, "something of the precompile's began beside a heavy one");
    g.end(), g.run_left(0, true);
    pass_s(91.5);
    got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 2 && alone, "after it, the next heavy one did not begin at once (got %d at %zu)", (int)got,
          at);
    g.end(), g.run_left(2, true);
    got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 1 && held && !alone, "the giant behind play's want not taken (got %d at %zu)", (int)got,
          at);
    g.end(), g.run_left(1, false);
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::None && g.alone_runs() == 2, "not every item handed out");
    board.play_end(s), board.unwant(K44, 0);
    CHECK(board.play_giants() == 0 && board.play_wants() == 0 && board.giants() == 0, "play's compile not left");
}

/// (7) A heavy compile of play's that never ends keeps the precompile's heavy ones back whatever its age (one heavy compile never
/// begins beside another); the giant behind its want goes on after the stale time
static void heavy_play_holds() {
    Stage st(240);
    Board& board = st.board;
    Giants& g = st.g;
    const uint64_t k = 0x79116b290d46542full, v = 0x400000006ccull;   // (79116b29, 1,230,352 words: heavy)
    board.want(k, v);
    const Board::Span s = board.play_begin(1230352, true);
    CHECK(s.giant && s.heavy && board.play_keeps_heavy(), "play's heavy compile not counted as one");
    Order o;
    o.words = {463914, 150000};
    o.heavy = {true, false};
    size_t at = 99;
    bool held = false, alone = false;
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait && o.deferred.size() == 2, "fresh: the heavy one or the giant not held");
    pass_s(2400);
    Giants::Got got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 1 && held && !alone, "the giant behind play's stale want not taken (got %d at %zu)",
          (int)got, at);
    g.end(), g.run_left(1, false);
    for (int t = 0; t < 3; t++, pass_s(1000))
        CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait && g.alone_runs() == 0,
              "a heavy one began beside play's heavy compile, %d s after it began", 2400 + 1000 * t);
    board.play_end(s);
    got = o.take(g, &at, &held, &alone);
    const Giants::Beside b = g.alone_beside();
    CHECK(got == Giants::Got::Run && at == 0 && alone && b.wanted == 1 && b.giants == 0,
          "play's heavy compile ended: the heavy one did not begin (got %d at %zu; %u wanted, %u giants beside it)", (int)got, at,
          b.wanted, b.giants);
    g.end(), g.run_left(0, true);
    board.unwant(k, v);
}

/// (8) A run of the precompile's that never ends (as 44511d69 was in runs 17-19, in hand at the hand-off for minutes): while it is a
/// fresh giant run a heavy one does not drain the others, the small ones go on; once it is stale they drain, a young run keeps the
/// heavy one back until it leaves, and it begins beside the stale one
static void never_ending_run() {
    Stage st(240);
    Giants& g = st.g;
    Order o;
    o.words = {126010, 347403, 500, 600};
    o.heavy = {false, true, false, false};
    size_t at = 99;
    bool held = false, alone = false;
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Run && at == 0 && held, "the giant not given");   // (never left)
    Giants::Got got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 2 && !held && g.alone_waiting(),
          "a fresh giant run: the heavy one drained the others, or the small one not given (got %d at %zu)", (int)got, at);
    pass_s(200);
    got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 3, "200 s: the order did not go on beside the fresh giant run (got %d at %zu)", (int)got,
          at);
    g.run_left(2, false);
    pass_s(40);
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait && g.alone_runs() == 0, "240 s: a heavy one began beside a run 40 s old");
    g.run_left(3, false);
    got = o.take(g, &at, &held, &alone);
    const Giants::Beside b = g.alone_beside();
    CHECK(got == Giants::Got::Run && at == 1 && alone && b.runs == 1 && !b.wanted && !b.giants,
          "only the stale run left: the heavy one did not begin beside it (got %d at %zu, %zu runs beside)", (int)got, at, b.runs);
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait, "something began beside the heavy one");
    g.end(), g.run_left(1, true);
    g.end(), g.run_left(0, false);
    CHECK(g.in_flight() == 0 && g.running() == 0, "runs left in flight");
}

/// (9) With only stale compiles in flight, what still keeps a heavy one back: a compile play asked for since (young), critical
/// memory pressure, the hold
static void young_memory_hold() {
    Stage st(240);
    Board& board = st.board;
    Giants& g = st.g;
    SystemMemory m;
    m.known = true, m.level = 1, m.available_mb = 40000, m.physical_mb = 65536, m.footprint_mb = 20000;
    std::mutex mu;
    g.memory(16384, [&] { std::lock_guard lk(mu); return m; }, [](const MemoryTurn&) {});
    board.want(K44, 0);
    const Board::Span s = board.play_begin(126010, false);
    Order o;
    o.words = {347403};
    o.heavy = {true};
    size_t at = 99;
    bool held = false, alone = false;
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait, "fresh: a heavy one began");
    pass_s(230);
    board.want(0x6344c53d07706e30ull, 0);   // (another compile play waits for, asked at 230 s)
    pass_s(10);
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait && board.wanted() == 1,
          "240 s: a heavy one began while play waits for a compile it asked for 10 s ago");
    board.unwant(0x6344c53d07706e30ull, 0);
    {
        std::lock_guard lk(mu);
        m.level = 4;
    }
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait, "critical: a heavy one began beside stale compiles only");
    {
        std::lock_guard lk(mu);
        m.level = 2, m.available_mb = 9000;   // (warning, short of a room: with none in flight a giant may start)
    }
    g.hold();
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait, "the hold: a heavy one began");
    g.release();
    const Giants::Got got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 0 && alone, "everything passed: the heavy one did not begin (got %d)", (int)got);
    g.end(), g.run_left(0, true);
    board.play_end(s), board.unwant(K44, 0);
}

/// (10) The stale time 0 (RX_VK_STALE_COMPILE_S=0): a compile counts until it ends, as before. Play's compile of 44511d69 keeps the
/// heavy one and the giant behind its want back however long it runs; they go once it ends
static void never_stale() {
    Stage st(0);
    Board& board = st.board;
    Giants& g = st.g;
    board.want(K44, 0);
    const Board::Span s = board.play_begin(126010, false);
    Order o;
    o.words = {347403, 150000};
    o.heavy = {true, false};
    size_t at = 99;
    bool held = false, alone = false;
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait && o.deferred.size() == 2, "no stale time: the heavy one or giant began");
    pass_s(1e6);
    CHECK(o.take(g, &at, &held, &alone) == Giants::Got::Wait && g.alone_runs() == 0 && board.wanted() == 1 && board.holds() &&
              board.play_keeps_heavy(),
          "no stale time: play's compile went stale");
    board.play_end(s), board.unwant(K44, 0);
    Giants::Got got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 0 && alone, "play's compile ended: the heavy one did not begin (got %d)", (int)got);
    g.end(), g.run_left(0, true);
    got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 1 && held, "play's compile ended: the giant not taken (got %d)", (int)got);
    g.end(), g.run_left(1, false);
}

/// (11) Sixteen workers over 400 items with six heavy ones, beside a compile of play's that never ends (wanted and in flight from the
/// start), the clock going a quarter of a second each millisecond (a run goes stale only if it holds its worker a second): every
/// item built once, every heavy one run alone with none of the precompile's runs beside it, every worker leaves (with no stale time
/// they would wait for ever: a 20 s deadline says so)
static void workers_beside_never_ending() {
    Stage st(240);
    Board& board = st.board;
    Giants& g = st.g;
    board.want(K44, 0);
    const Board::Span s = board.play_begin(126010, false);
    Order o;
    for (size_t i = 0; i < 400; i++) {
        const bool heavy = i % 67 == 13;
        o.words.push_back(heavy ? 350000 : i % 9 == 0 ? 150000 + i : 500 + i);
        o.heavy.push_back(heavy);
    }
    size_t heavy_n = 0;
    for (bool h : o.heavy) heavy_n += h;
    std::vector<std::atomic<int>> built(o.words.size());
    std::atomic<int> in_flight{0}, beside_heavy{0}, left{0};
    std::atomic<bool> heavy_running{false}, stop{false};
    std::mutex dmu;
    std::thread ticker([&] {
        const auto t0 = std::chrono::steady_clock::now();
        while (left.load() < 16) {
            if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(20)) {
                stop = true;
                break;
            }
            sleep_ms(1);
            pass_s(0.25);
        }
    });
    std::vector<std::thread> workers;
    for (int w = 0; w < 16; w++)
        workers.emplace_back([&] {
            for (;;) {
                if (stop) break;
                size_t at = 0, n = 0;
                bool held = false, alone = false;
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
                const int f = ++in_flight;
                if (alone) {
                    if (f != 1) beside_heavy++;
                    heavy_running = true;
                } else if (heavy_running) {
                    beside_heavy++;
                }
                sleep_ms(alone ? 8 : held ? 4 : 1);
                for (size_t k = at; k < at + n; k++) built[k]++;
                if (alone) heavy_running = false;
                if (held) g.end();
                in_flight--;
                g.run_left(at, alone);
            }
            left++;
        });
    for (std::thread& t : workers) t.join();
    ticker.join();
    size_t once = 0;
    for (auto& b : built) once += b.load() == 1;
    const Giants::Beside b = g.alone_beside();
    CHECK(!stop, "the workers did not all leave within 20 s beside play's compile that never ends");
    CHECK(once == o.words.size(), "%zu of %zu items built once", once, o.words.size());
    CHECK(beside_heavy.load() == 0, "%d runs of the precompile's in flight beside a heavy one", beside_heavy.load());
    CHECK(g.alone_runs() == heavy_n && b.runs == 0 && b.wanted == 1 && b.giants == 1,
          "%zu of %zu heavy ones run alone; the last beside %zu runs, %u wanted, %u giants (0, 1, 1)", g.alone_runs(), heavy_n, b.runs,
          b.wanted, b.giants);
    std::printf("beside a compile that never ends: %zu items built once, %zu heavy run alone, %zu deferred, %.0f s on the clock\n",
                once, g.alone_runs(), o.deferred.size(), (double)fake_ns.load() / 1e9);
    board.play_end(s), board.unwant(K44, 0);
}

/// (12) The check and the admission at once (BeanBot F3): a worker past next()'s first check while another begins a heavy run alone
/// does not admit its claimed run beside it, small or giant; the small one is kept and handed out first once the heavy one leaves
static void admission_atomic() {
    Board board(100);
    Giants g(4, 100, 16);
    g.share(&board);
    Order o;
    o.words = {50, 500, 600, 70};
    o.heavy = {false, true, false, false};
    size_t at = 99, n = 0;
    bool held = false, alone = false;
    // (the other worker's next() runs inside this one's claim: after its first check, before its admission)
    const auto racing = [&](size_t first) {
        bool raced = false;
        return [&, first, raced](size_t* t) mutable {
            const size_t i = claim_below(o.next, o.runs, o.words.size(), t);
            if (!raced && i == first) {
                raced = true;
                size_t hat = 99, hn = 0;
                bool hheld = false, halone = false;
                size_t take = 1;
                const Giants::Got hgot = g.next([&](size_t* t2) { *t2 = take; return (size_t)1; }, o.words.size(),
                                                [&](size_t j) { return o.words[j]; }, [&](size_t j) { return (bool)o.heavy[j]; },
                                                [&](size_t, size_t) {}, &hat, &hn, &hheld, &halone);
                CHECK(hgot == Giants::Got::Run && hat == 1 && halone, "the heavy one did not begin alone (got %d)", (int)hgot);
            }
            return i;
        };
    };
    Giants::Got got = g.next(racing(0), o.words.size(), [&](size_t i) { return o.words[i]; },
                             [&](size_t i) { return (bool)o.heavy[i]; }, [&](size_t, size_t) {}, &at, &n, &held, &alone);
    CHECK(got == Giants::Got::Wait && g.in_flight() == 1 && g.alone_running(),
          "a small run admitted beside a heavy one alone (got %d, %u in flight)", (int)got, g.in_flight());
    o.next = 2;   // (the heavy one's place taken by the other worker)
    got = g.next(racing(99), o.words.size(), [&](size_t i) { return o.words[i]; }, [&](size_t i) { return (bool)o.heavy[i]; },
                 [&](size_t, size_t) {}, &at, &n, &held, &alone);
    CHECK(got == Giants::Got::Wait && g.in_flight() == 1, "something admitted while a heavy one runs alone (got %d)", (int)got);
    g.end(), g.run_left(1, true);
    got = o.take(g, &at, &held, &alone);
    CHECK(got == Giants::Got::Run && at == 0 && !held && !alone, "the kept small run not handed out first (got %d at %zu)", (int)got, at);
    g.run_left(0, false);
    size_t rest = 0;
    for (int k = 0; k < 8 && (got = o.take(g, &at, &held, &alone)) != Giants::Got::None; k++)
        if (got == Giants::Got::Run) {
            rest++;
            if (held) g.end();
            g.run_left(at, alone);
        }
    CHECK(got == Giants::Got::None && rest == 2, "the rest not built once each (%zu, got %d)", rest, (int)got);
}

int main() {
    defaults();
    drains_then_alone();
    waits_for_play_hold_memory();
    workers_build_everything();
    as_before();
    never_ending_play();
    heavy_play_holds();
    never_ending_run();
    young_memory_hold();
    never_stale();
    workers_beside_never_ending();
    admission_atomic();
    if (fails) {
        std::printf("%d failures\n", fails);
        return 1;
    }
    std::printf("PASS giant_alone_test\n");
    return 0;
}
