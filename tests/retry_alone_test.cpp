// gpu/vk/precompile_handoff.h's one place for tries alone (Board), as vk_draw.cpp uses it under dev.fixes.compiler_service (MoltenVK)
// for both kinds of failed compile: a giant of the precompile's (behind_worker's compute_alone, through Giants::solo) and a dispatch's
// build (compute_retry_alone, through retry_alone). Threads stand for the precompile's workers and the thread that tries play's
// failed compiles again alone:
// - (1) the precompile's giant that failed gives its place back on the board it shares: the board counts no giant for it, its try
//   runs as the board's one try alone, the giants are deferred meanwhile, and play's try alone runs once it ends;
// - (2) one try alone at a time: a giant of play's waits while the precompile's runs, a small compile does not, and play's try
//   alone waits for it;
// - (3) play's tries go ahead of the precompile's queued ones, and the precompile's goes after them;
// - (4) the hold until the game's first frame holds the precompile's try alone back, never play's;
// - (5) a compile play waits for holds the precompile's try alone back, not play's own;
// - (6) the bound, per program: the precompile's giant tried again alone while it has tries left (alone_left, alone_spend, as
//   behind_worker's compute_alone), queued again between (solo_again) behind play's asked meanwhile; used up, said once;
// - (7) while the precompile's try alone is queued no giant of its starts, and a cancelled one lets them go;
// - (8) one total a program, the precompile's and play's together: the precompile's first try leaves play's retry_alone one; used
//   up, neither path gets another, and it is said once; each program and variant its own; RX_VK_ALONE_TRIES=0 none, said never.
// tests/test_retry_alone.py.
#include "precompile_handoff.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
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
/// A thread left waiting on the board for good: said, and the process ends (its stack would be gone under it otherwise)
[[noreturn]] static void stuck(const char* what) {
    std::printf("FAIL: %s (a thread waits on the board for good: stopping)\nretry_alone: %d failures before\n", what, fails);
    std::fflush(stdout);
    std::_Exit(1);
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

/// Play's try alone on a thread of its own, as compute_retry_alone's: asked at once, then runs (what was in flight seen) until the
/// test lets it end
struct PlayTry {
    Board& board;
    std::atomic<bool> running{false}, release{false};
    std::atomic<int> giants_seen{-1};
    std::thread t;
    explicit PlayTry(Board& b) : board(b) {
        t = std::thread([this] {
            board.alone_begin();
            giants_seen = (int)board.giants();
            running = true;
            while (!release) sleep_ms(2);
            board.alone_end();
        });
    }
    bool runs(const char* what) {
        if (!eventually([&] { return running.load(); })) stuck(what);
        return true;
    }
    void finish(const char* what) {
        runs(what);
        release = true;
        t.join();
    }
};

/// (1) The precompile's giant that failed gives its place back on the board: no giant counted for it, its try runs as the board's
/// one try alone with the giants deferred, and play's try alone runs once it ends
static void one_count() {
    Board board(100);
    Giants g(4, 100, 16);
    g.share(&board);
    Order o;
    o.words = {500, 600, 700};
    size_t at = 0;
    bool held = false;
    CHECK(o.take(g, &at, &held) == Giants::Got::Run && held && board.giants() == 1, "count: the first giant not counted on the board");
    const size_t t = g.solo_ask(at);   // (its compile failed: its place given back)
    CHECK(g.running() == 0 && board.giants() == 0, "count: a giant whose place was given back still counted (%u on the board, %u "
          "running)", board.giants(), g.running());
    CHECK(board.holds() && board.alone_waiting() == 1, "count: the precompile's try alone not queued on the board it shares (holds %d, "
          "%u waiting)", (int)board.holds(), board.alone_waiting());
    CHECK(o.take(g, &at, &held) == Giants::Got::Wait && o.deferred.size() == 2, "count: a giant started while a try alone was queued "
          "(%zu deferred)", o.deferred.size());
    CHECK(g.solo(t) && board.alone_running() && board.giants() == 0 && g.running() == 1, "count: the try alone did not go with nothing "
          "in flight (running %d, %u on the board)", (int)board.alone_running(), board.giants());
    CHECK(o.take(g, &at, &held) == Giants::Got::Wait, "count: a giant started beside the try alone");
    g.solo_end();
    CHECK(!board.alone_running() && !board.holds() && g.solos() == 1 && board.alones() == 1, "count: the board not clear after the try "
          "(holds %d, %zu solos, %zu tries alone)", (int)board.holds(), g.solos(), board.alones());
    PlayTry play(board);
    play.runs("count: play's try alone never ran after the precompile's");
    CHECK(play.giants_seen == 0, "count: play's try alone ran with %d giants in flight", play.giants_seen.load());
    play.finish("count");
    CHECK(o.take(g, &at, &held) == Giants::Got::Run && held && at == 1, "count: the first deferred giant not taken after the tries");
    CHECK(o.take(g, &at, &held) == Giants::Got::Run && held && at == 2, "count: the second deferred giant not taken after the tries");
    g.end(), g.end();
    CHECK(board.giants() == 0 && g.running() == 0 && !board.holds(), "count: %u giants left on the board", board.giants());
}

/// (2) One try alone at a time: while the precompile's runs, a giant of play's waits and a small compile does not; play's try alone
/// waits for it
static void one_slot() {
    Board board(100);
    Giants g(4, 100, 16);
    g.share(&board);
    Order o;
    o.words = {500};
    size_t at = 0;
    bool held = false;
    o.take(g, &at, &held);
    const size_t t = g.solo_ask(at);
    CHECK(g.solo(t), "slot: the precompile's try alone did not go");
    std::atomic<bool> began{false};
    Board::Span ps;
    std::thread big([&] { ps = board.play_begin(800), began = true; });
    sleep_ms(40);
    CHECK(!began, "slot: a giant of play's began beside the precompile's try alone");
    const Board::Span small = board.play_begin(10);
    CHECK(!small.giant, "slot: a small compile of play's waited for the precompile's try alone");
    board.play_end(small);
    g.solo_end();
    if (!eventually([&] { return began.load(); })) stuck("slot: play's giant never began after the precompile's try alone");
    big.join();
    board.play_end(ps);
    const size_t u = g.solo_ask(1);   // (a second giant of the precompile's failed, at 1; it holds no place now)
    CHECK(g.solo(u), "slot: the precompile's second try alone did not go");
    PlayTry play(board);
    CHECK(eventually([&] { return board.alone_waiting() == 1; }), "slot: play's try alone never asked");
    sleep_ms(30);
    CHECK(!play.running, "slot: play's try alone ran beside the precompile's");
    g.solo_end();
    play.finish("slot: play's try alone never ran after the precompile's");
    CHECK(!board.holds() && board.giants() == 0 && board.alones() == 3, "slot: the board not clear (%zu tries alone)", board.alones());
}

/// (3) Play's try alone, asked after the precompile's, goes first; the precompile's after it
static void play_first() {
    Board board(100);
    Giants g(4, 100, 16);
    g.share(&board);
    Order o;
    o.words = {500, 600};
    size_t at = 0;
    bool held = false;
    o.take(g, &at, &held), o.take(g, &at, &held);   // (giants A and B in flight)
    const size_t t = g.solo_ask(at);                // (B failed: queued while A runs)
    CHECK(!g.solo(t), "first: the precompile's try alone went with a giant in flight");
    PlayTry play(board);
    CHECK(eventually([&] { return board.alone_waiting() == 2; }), "first: play's try alone never asked");
    CHECK(!play.running, "first: play's try alone ran with a giant in flight");
    g.end();   // (A ends: nothing in flight)
    play.runs("first: play's try alone, asked after the precompile's, did not go first");
    CHECK(!g.solo(t), "first: the precompile's try alone went beside play's");
    play.finish("first");
    CHECK(g.solo(t), "first: the precompile's try alone did not go after play's");
    g.solo_end();
    CHECK(!board.holds() && g.running() == 0, "first: the board not clear");
}

/// (4) The hold until the game's first frame holds the precompile's try alone back, never play's
static void hold_is_the_precompiles() {
    Board board(100);
    Giants g(4, 100, 16);
    g.share(&board);
    Order o;
    o.words = {500};
    size_t at = 0;
    bool held = false;
    o.take(g, &at, &held);
    const size_t t = g.solo_ask(at);
    g.hold();   // (behind the game, which has shown no frame yet)
    CHECK(!g.solo(t), "hold: the precompile's try alone went before the game's first frame");
    PlayTry play(board);
    play.runs("hold: play's try alone waited for the game's first frame");
    play.finish("hold");
    CHECK(!g.solo(t), "hold: the precompile's try alone went while still held");
    CHECK(g.release(), "hold: release did not end the hold");
    CHECK(g.solo(t), "hold: the precompile's try alone did not go once the hold was over");
    g.solo_end();
    CHECK(!board.holds(), "hold: the board not clear");
}

/// (5) A compile play waits for holds the precompile's try alone back; play's own try alone goes with its want standing
static void want_holds_the_precompiles() {
    Board board(100);
    Giants g(4, 100, 16);
    g.share(&board);
    Order o;
    o.words = {500};
    size_t at = 0;
    bool held = false;
    o.take(g, &at, &held);
    const size_t t = g.solo_ask(at);
    board.want(0x224, 0);   // (a dispatch's compute pipeline not made: its build queued, then failed beside a giant)
    CHECK(!g.solo(t), "want: the precompile's try alone went while play waits for a compile");
    PlayTry play(board);   // (that build's try alone: compute_alone_one lets the want go after it)
    play.runs("want: play's try alone waited for its own want");
    play.finish("want");
    CHECK(!g.solo(t), "want: the precompile's try alone went while the want stands");
    board.unwant(0x224, 0);
    CHECK(g.solo(t), "want: the precompile's try alone did not go once play's compile was made");
    g.solo_end();
    CHECK(!board.holds() && board.wanted() == 0, "want: the board not clear");
}

/// (6) The precompile's giant tried again alone while it has tries left, as behind_worker's compute_alone (alone_spend as each goes,
/// alone_left after): solo_again between its tries, and play's try alone (another program's) asked during its first goes before
/// its second; its tries used up, said once, and none left for its dispatch
static void tries_bounded() {
    Board board(100);
    Giants g(4, 100, 16);
    g.share(&board);
    Order o;
    o.words = {500};
    size_t at = 0;
    bool held = false;
    o.take(g, &at, &held);
    const unsigned tries = alone_tries(nullptr);
    const uint64_t key = 0xd8b2729919914acfull, variant = 7;   // (the precompile's giant)
    const size_t ticket = g.solo_ask(at);
    std::unique_ptr<PlayTry> play;
    unsigned k = 0;
    for (;;) {
        if (!g.solo(ticket)) {
            CHECK(false, "bound: the precompile's try %u did not go", k + 1);
            break;
        }
        k = board.alone_spend(key, variant);
        if (k == 1) {   // (another program's build failed beside a giant meanwhile: its try alone asked)
            play = std::make_unique<PlayTry>(board);
            CHECK(eventually([&] { return board.alone_waiting() == 1; }), "bound: play's try alone never asked");
        }
        g.solo_end();   // (not made)
        if (!board.alone_left(key, variant, tries)) break;
        g.solo_again(ticket);
        if (k == 1) {
            play->runs("bound: play's try alone, asked during the precompile's first, did not go before its second");
            CHECK(!g.solo(ticket), "bound: the precompile's second try went beside play's");
            play->finish("bound");
        }
    }
    if (play && play->t.joinable()) play->finish("bound: play's try alone never ran");
    CHECK(tries == 2 && k == 2 && g.solos() == 2 && board.alones() == 3 && !board.holds(), "bound: %u tries alone of the precompile's "
          "(%zu said; expected %u), %zu in all (3), holds %d", k, g.solos(), tries, board.alones(), (int)board.holds());
    CHECK(board.alone_used_up(key, variant, tries) && !board.alone_used_up(key, variant, tries),
          "bound: the program's tries used up not said exactly once");
    CHECK(board.alone_left(key, variant, tries) == 0, "bound: its dispatch's build would have a try alone left after the precompile's two");
    CHECK(alone_tries("0") == 0 && alone_tries("1") == 1 && alone_tries("") == 2, "RX_VK_ALONE_TRIES: %u %u %u", alone_tries("0"),
          alone_tries("1"), alone_tries(""));
}

/// (7) While the precompile's try alone is queued no giant of its starts; one cancelled (its worker stopped) lets them go
static void queued_holds_and_cancel() {
    Board board(100);
    Giants g(4, 100, 16);
    g.share(&board);
    Order o;
    o.words = {500, 600, 700};
    size_t at = 0;
    bool held = false;
    o.take(g, &at, &held), o.take(g, &at, &held);   // (A and B)
    const size_t t = g.solo_ask(at);                // (B failed; A in flight)
    CHECK(o.take(g, &at, &held) == Giants::Got::Wait && o.deferred.size() == 1, "queued: a giant started while a try alone was queued");
    g.solo_cancel(t);
    CHECK(!board.holds() && board.alone_waiting() == 0, "queued: a cancelled try alone still holds the giants");
    CHECK(o.take(g, &at, &held) == Giants::Got::Run && held && at == 2, "queued: the deferred giant not taken after the cancel");
    g.end(), g.end();
    CHECK(board.giants() == 0 && g.running() == 0 && board.alones() == 0, "queued: the board not clear");
}

/// (8) One total of tries alone a program, the precompile's and play's together, as vk_draw.cpp's alone_left and alone_spend count
/// them: the precompile's first try leaves play's retry_alone one, which is the program's second; used up, neither gets another and
/// it is said once; each program and variant its own; RX_VK_ALONE_TRIES=0 gives none and says nothing
static void per_program_total() {
    Board board(100);
    const unsigned tries = alone_tries(nullptr);
    const uint64_t key = 0x6c022b3f97757822ull, variant = 1;
    CHECK(board.alone_left(key, variant, tries) == 2, "total: a program starts with %u tries alone, not 2",
          board.alone_left(key, variant, tries));
    CHECK(board.alone_spend(key, variant) == 1, "total: the precompile's try alone is not the program's first");
    CHECK(board.alone_left(key, variant, tries) == 1 && !board.alone_used_up(key, variant, tries),
          "total: after the precompile's try, %u left (1), used up %d", board.alone_left(key, variant, tries),
          (int)board.alone_used_up(key, variant, tries));
    unsigned had = 0, attempts = 0;
    const auto fails_again = [&](unsigned) {   // (play's try alone, as compute_alone_one's: one of the program's as it goes)
        had = board.alone_spend(key, variant);
        attempts++;
        return false;
    };
    bool made = retry_alone(board, board.alone_left(key, variant, tries), fails_again, [](unsigned, bool) {});
    CHECK(!made && attempts == 1 && had == 2 && board.alone_left(key, variant, tries) == 0, "total: play's tries alone %u, the last the "
          "program's %u (expected 1, its 2nd)", attempts, had);
    CHECK(board.alone_used_up(key, variant, tries) && !board.alone_used_up(key, variant, tries), "total: used up not said exactly once");
    attempts = 0;
    made = retry_alone(board, board.alone_left(key, variant, tries), [&](unsigned) { return attempts++, true; }, [](unsigned, bool) {});
    CHECK(!made && attempts == 0, "total: a program with its tries used up was tried again alone (%u)", attempts);
    CHECK(board.alone_left(key, variant + 1, tries) == 2 && board.alone_left(key + 1, variant, tries) == 2,
          "total: another variant or program shares this one's tries");
    CHECK(board.alone_left(key + 2, 0, 0) == 0 && !board.alone_used_up(key + 2, 0, 0), "total: RX_VK_ALONE_TRIES=0 gives a try or says "
          "it used up");
    CHECK(board.alones() == 1 && !board.holds(), "total: %zu tries alone went (1)", board.alones());
}

int main() {
    one_count();
    one_slot();
    play_first();
    hold_is_the_precompiles();
    want_holds_the_precompiles();
    tries_bounded();
    queued_holds_and_cancel();
    per_program_total();
    if (fails) {
        std::printf("retry_alone: %d failures\n", fails);
        return 1;
    }
    std::printf("retry_alone: all checks passed\n");
    return 0;
}
