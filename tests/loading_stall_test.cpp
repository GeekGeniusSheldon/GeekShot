// gpu/vk/precompile_handoff.h's Board, as vk_draw.cpp's dispatch and precompile_run use it under dev.fixes.compiler_service
// (MoltenVK), and gpu/vk/skip_log.h (RX_VK_SKIP_LOG). Threads stand for the precompile's workers behind the game, a dispatch's
// build on a worker and the thread that tries a failed compile again alone:
// - while play wants a compile, the precompile starts no giant (a deferred one included), the small items go on, and the giants
//   deferred meanwhile are taken once it is made;
// - play's own giant compile never waits for the precompile's giants;
// - a compile of play's that failed beside a giant compile is seen as such (overlapped), one alone is not;
// - a retry alone waits until no giant compile is in flight, none starts meanwhile, a giant of play's waits while it runs and a
//   small compile does not; the tries are bounded;
// - the whole start-18 shape: three giants behind the game, a dispatch's giant failing beside them, tried again alone once they
//   end, then the deferred giants built;
// - skip_log: each program key and reason once, a cap said once. tests/test_loading_stall.py.
#include "precompile_handoff.h"
#include "skip_log.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

using namespace precompile_handoff;

static int fails = 0;
#define CHECK(c, ...)                                                                                                                \
    do {                                                                                                                             \
        if (!(c)) {                                                                                                                  \
            std::printf("FAIL: " __VA_ARGS__);                                                                                       \
            std::printf("\n");                                                                                                       \
            fails++;                                                                                                                 \
        }                                                                                                                            \
    } while (0)

static void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
/// Waits up to 5 s for pred; whether it came true
template <class Pred> static bool eventually(Pred&& pred) {
    for (int i = 0; i < 500; i++) {
        if (pred()) return true;
        sleep_ms(10);
    }
    return pred();
}

/// A precompile's order of items and their words, handed out through Giants as behind_worker does
struct Order {
    std::vector<uint64_t> words;
    std::atomic<size_t> next{0};
    std::vector<uint32_t> runs;   // (none: one item a run)
    std::vector<size_t> deferred;
    Giants::Got take(Giants& g, size_t* at, bool* held) {
        size_t n = 0;
        return g.next([&](size_t* t) { return claim_below(next, runs, words.size(), t); }, words.size(),
                      [&](size_t i) { return words[i]; }, [&](size_t i, size_t) { deferred.push_back(i); }, at, &n, held);
    }
};

/// (1) While play wants a compile, the precompile starts no giant, with places free; the small items go on; once it ends the giants
/// deferred meanwhile are taken, each counted in flight on the board
static void hold_defers_giants() {
    Board board(100);
    Giants g(4, 100, 16);
    g.share(&board);
    Order o;
    o.words = {50, 500, 60, 700};
    board.want(0x51, 0);
    size_t at = 99;
    bool held = true;
    Giants::Got got = o.take(g, &at, &held);
    CHECK(got == Giants::Got::Run && at == 0 && !held, "hold: the first small item not given (got %d at %zu)", (int)got, at);
    got = o.take(g, &at, &held);
    CHECK(got == Giants::Got::Run && at == 2 && !held && o.deferred.size() == 1 && o.deferred[0] == 1,
          "hold: a giant started while play wants a compile (got %d at %zu, %zu deferred)", (int)got, at, o.deferred.size());
    got = o.take(g, &at, &held);
    CHECK(got == Giants::Got::Wait && o.deferred.size() == 2 && g.running() == 0 && board.giants() == 0,
          "hold: with only giants left, %d (expected Wait), %zu deferred, %u running", (int)got, o.deferred.size(), g.running());
    board.unwant(0x51, 0);
    got = o.take(g, &at, &held);
    CHECK(got == Giants::Got::Run && at == 1 && held && board.giants() == 1, "hold: the deferred giant not taken once play's ended "
          "(got %d at %zu, %u on the board)", (int)got, at, board.giants());
    got = o.take(g, &at, &held);
    CHECK(got == Giants::Got::Run && at == 3 && held && board.giants() == 2, "hold: the second deferred giant not taken");
    g.end(), g.end();
    CHECK(board.giants() == 0 && g.running() == 0, "hold: %u giants left on the board after both ended", board.giants());
    // (a Giants that shares no board: as it was)
    Giants alone(4, 100, 16);
    Order p;
    p.words = {500};
    board.want(0x52, 0);
    got = p.take(alone, &at, &held);
    CHECK(got == Giants::Got::Run && held && p.deferred.empty(), "a Giants without a board deferred a giant");
    board.unwant(0x52, 0);
}

/// (2) Play's own giant compile never waits for the precompile's giants; overlapped says whether another giant was in flight
static void play_and_overlap() {
    Board board(100);
    board.giant_begin(), board.giant_begin(), board.giant_begin();   // (three of the precompile's, behind the game)
    std::atomic<bool> began{false};
    Board::Span s;
    std::thread t([&] { s = board.play_begin(500), began = true; });
    CHECK(eventually([&] { return began.load(); }), "play's giant waited for the precompile's giants");
    t.join();
    CHECK(board.overlapped(s) && s.giant && board.giants() == 4, "play beside three giants: overlapped %d, %u in flight",
          (int)board.overlapped(s), board.giants());
    board.play_end(s);
    board.giant_end(), board.giant_end(), board.giant_end();
    s = board.play_begin(500);
    CHECK(!board.overlapped(s), "a giant of play's alone counted as beside another");
    board.giant_begin();   // (one begins while it runs)
    CHECK(board.overlapped(s), "a giant begun during play's compile not seen");
    board.giant_end();
    board.play_end(s);
    s = board.play_begin(50);
    CHECK(!s.giant && !board.overlapped(s) && board.giants() == 0, "a small compile alone: giant %d, overlapped %d", (int)s.giant,
          (int)board.overlapped(s));
    board.play_end(s);
    board.giant_begin();
    s = board.play_begin(50);
    CHECK(board.overlapped(s), "a small compile beside a giant not seen as beside it");
    board.play_end(s);
    board.giant_end();
}

/// (3) A retry alone waits for every giant in flight, holds the precompile meanwhile, and runs with no giant beginning beside it: a
/// giant of play's waits while it runs, a small compile does not
static void alone_waits_and_holds() {
    Board board(100);
    Giants g(4, 100, 16);
    g.share(&board);
    Order o;
    o.words = {500, 600};
    size_t at = 0;
    bool held = false;
    CHECK(o.take(g, &at, &held) == Giants::Got::Run && held, "alone: the first giant not started");
    std::atomic<bool> running{false}, release{false}, done{false};
    std::atomic<unsigned> giants_seen{99};
    std::thread retry([&] {
        board.alone_begin();
        giants_seen = board.giants(), running = true;
        while (!release) sleep_ms(2);
        board.alone_end();
        done = true;
    });
    CHECK(eventually([&] { return board.alone_waiting() == 1; }), "alone: the retry never waited");
    sleep_ms(30);
    CHECK(!running && board.holds(), "alone: the retry ran with a giant in flight (running %d, holds %d)", (int)running.load(),
          (int)board.holds());
    const Giants::Got got = o.take(g, &at, &held);
    CHECK(got == Giants::Got::Wait && o.deferred.size() == 1, "alone: a giant started while a retry waited (got %d)", (int)got);
    g.end();   // (the giant in flight ends)
    CHECK(eventually([&] { return running.load(); }) && giants_seen == 0, "alone: the retry did not run once no giant was in flight "
          "(%u seen)", giants_seen.load());
    std::atomic<bool> play_began{false};
    Board::Span ps;
    std::thread play([&] { ps = board.play_begin(800), play_began = true; });
    sleep_ms(40);
    CHECK(!play_began, "alone: a giant of play's began beside the retry");
    const Board::Span small = board.play_begin(10);
    CHECK(!small.giant, "alone: a small compile waited for the retry");
    board.play_end(small);
    CHECK(o.take(g, &at, &held) == Giants::Got::Wait, "alone: the precompile started a giant while the retry ran");
    release = true;
    CHECK(eventually([&] { return play_began.load(); }), "alone: play's giant never began after the retry");
    retry.join(), play.join();
    board.play_end(ps);
    CHECK(done && !board.alone_running() && board.alone_waiting() == 0 && board.giants() == 0, "alone: the board not left clear");
    CHECK(o.take(g, &at, &held) == Giants::Got::Run && held && at == 1, "alone: the deferred giant not taken after the retry");
    g.end();
}

/// (4) retry_alone: bounded, stopped at the first made, each try said; RX_VK_ALONE_TRIES
static void tries_bounded() {
    Board board(100);
    int attempts = 0, said = 0;
    bool made = retry_alone(board, 2, [&](unsigned) { return attempts++, false; }, [&](unsigned, bool) { said++; });
    CHECK(!made && attempts == 2 && said == 2, "retry_alone never making it: %d tries, %d said (expected 2 and 2)", attempts, said);
    attempts = said = 0;
    made = retry_alone(board, 3, [&](unsigned k) { return attempts++, k == 2; }, [&](unsigned, bool) { said++; });
    CHECK(made && attempts == 2 && said == 2, "retry_alone making it at the second: %d tries", attempts);
    attempts = 0;
    made = retry_alone(board, 0, [&](unsigned) { return attempts++, true; }, [](unsigned, bool) {});
    CHECK(!made && attempts == 0, "retry_alone with no tries tried %d", attempts);
    bool thrown = false;
    try {
        retry_alone(board, 2, [](unsigned) -> bool { throw 1; }, [](unsigned, bool) {});
    } catch (int) {
        thrown = true;
    }
    CHECK(thrown && !board.alone_running(), "retry_alone: a try that throws left the board held");
    CHECK(alone_tries(nullptr) == 2 && alone_tries("") == 2 && alone_tries("0") == 0 && alone_tries("3") == 3,
          "RX_VK_ALONE_TRIES: %u %u %u %u", alone_tries(nullptr), alone_tries(""), alone_tries("0"), alone_tries("3"));
}

/// (5) Start 18's shape: three giants behind the game (the share's bound), more deferred; a dispatch's giant wanted, built at once,
/// failing beside them; tried again alone once the three end, none starting meanwhile; then the deferred giants go on
static void start_18_shape() {
    Board board(100000);
    Giants g(4, 100000, 16);
    g.share(&board);
    g.phase(4);   // (behind the game: at most 3)
    Order o;
    o.words = {130360, 139938, 122243, 131975, 563735};
    size_t at = 0;
    bool held = false;
    for (int k = 0; k < 3; k++) o.take(g, &at, &held);
    CHECK(g.running() == 3 && board.giants() == 3, "start 18: %u giants in flight (expected 3)", g.running());
    board.want(0x18, 0);   // (a dispatch's compute pipeline not made: its build queued)
    Board::Span s = board.play_begin(250083);
    CHECK(board.giants() == 4, "start 18: the dispatch's giant waited on the bound");
    const bool beside = board.overlapped(s);
    board.play_end(s);   // (its compile failed: the compiler service ended under it)
    CHECK(beside, "start 18: the dispatch's failed compile not seen beside the precompile's giants");
    CHECK(o.take(g, &at, &held) == Giants::Got::Wait && o.deferred.size() == 2, "start 18: a giant started while play waited");
    std::atomic<bool> made{false};
    std::atomic<int> attempts{0}, seen_in_flight{-1};
    std::thread retry([&] {
        made = retry_alone(board, 2, [&](unsigned) { seen_in_flight = (int)board.giants() + (int)g.running(), attempts++; return true; },
                           [](unsigned, bool) {});
        board.unwant(0x18, 0);
    });
    sleep_ms(30);
    CHECK(attempts == 0, "start 18: the retry ran beside the precompile's giants");
    g.end(), g.end(), g.end();
    retry.join();
    CHECK(made && attempts == 1 && seen_in_flight == 0, "start 18: the retry alone: made %d, %d tries, %d giants in flight",
          (int)made.load(), attempts.load(), seen_in_flight.load());
    CHECK(!board.holds(), "start 18: the board still holds after the retry");
    CHECK(o.take(g, &at, &held) == Giants::Got::Run && held && at == 3, "start 18: the deferred giants not taken after the retry");
    g.end();
}

/// (6) RX_VK_SKIP_LOG: a key and reason once; another reason or key again; the cap said once
static void skip_log_once() {
    skip_log::Seen seen;
    const char* a = "its program did not translate";
    CHECK(seen.first(0xe409733c45530d75ull, a), "skip log: the first not named");
    CHECK(!seen.first(0xe409733c45530d75ull, a), "skip log: the same key and reason named twice");
    CHECK(seen.first(0xe409733c45530d75ull, "its compute pipeline is still compiling"), "skip log: a new reason not named");
    CHECK(seen.first(0x3f6f2b1d671badcdull, a), "skip log: another key not named");
    skip_log::Seen two(2);
    CHECK(two.first(1, a) && two.first(2, a) && !two.first(3, a), "skip log: the cap not kept");
    CHECK(two.capped() && !two.capped(), "skip log: the cap not said once");
    CHECK(!seen.capped(), "skip log: capped under the cap");
}

int main() {
    hold_defers_giants();
    play_and_overlap();
    alone_waits_and_holds();
    tries_bounded();
    start_18_shape();
    skip_log_once();
    if (fails) {
        std::printf("loading_stall: %d failures\n", fails);
        return 1;
    }
    std::printf("loading_stall: all checks passed\n");
    return 0;
}
