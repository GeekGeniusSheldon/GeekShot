// gpu/vk/precompile_handoff.h's ServiceReach, as vk_draw.cpp's create_watched uses it under dev.fixes.compiler_service (MoltenVK):
// whether Metal's compiler service can be reached, read from the compiles' own results (run N3, 2026-11-15: every lookup failed,
// every compile failed in milliseconds, every try alone was spent and 7,932 compute pipelines given up before the game started):
// - (1) compiles made, and slow failures (the service answered), never judge it out of reach; neither do fewer than `burst` fast
//   failures in a row, and anything made or slow between starts the count again;
// - (2) `burst` fast failures in a row: Lost, said once; every compile then waits, but one probe once first_ns has passed;
// - (3) a probe that fails fast backs off twice as long each time, cap_ns at most; a stray fast failure (a compile already in flight
//   at the loss, not the probe) backs nothing off;
// - (4) a probe made, or a slow failure, says Back once, and every compile goes again; a later burst is a new loss, from first_ns;
// - (5) a probe whose result never comes is given up after cap_ns: another may go;
// - (6) RX_VK_SERVICE_BURST=0: never out of reach; the knobs' defaults (250 ms, 8);
// - (7) threads: 16 compiling at once through a loss and a recovery; one probe at a time, every ask answered;
// - (8) Board::alone_refund: a try alone given back, never below none, each program its own.
// tests/test_service_reach.py.
#include "precompile_handoff.h"

#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

using namespace precompile_handoff;
using Ask = ServiceReach::Ask;
using Change = ServiceReach::Change;

static int fails = 0;
#define CHECK(c, ...)                                                                                                                \
    do {                                                                                                                             \
        if (!(c)) {                                                                                                                  \
            std::printf("FAIL: " __VA_ARGS__);                                                                                       \
            std::printf("\n");                                                                                                       \
            fails++;                                                                                                                 \
        }                                                                                                                            \
    } while (0)

constexpr int64_t ms = 1000000;
constexpr int64_t s = 1000 * ms;

static ServiceReach make() { return ServiceReach(250 * ms, 8, 1 * s, 30 * s); }

int main() {
    {   // (1)
        ServiceReach r = make();
        int64_t t = 0;
        for (int i = 0; i < 7; i++) CHECK(r.note(false, 5 * ms, t += ms, false) == Change::None, "(1) fast failure %d judged", i);
        CHECK(r.note(true, 5 * ms, t += ms, false) == Change::None && !r.lost(), "(1) made after 7 fast failures");
        for (int i = 0; i < 7; i++) r.note(false, 5 * ms, t += ms, false);
        CHECK(r.note(false, 400 * ms, t += ms, false) == Change::None && !r.lost(), "(1) slow failure judged");
        for (int i = 0; i < 7; i++) r.note(false, 5 * ms, t += ms, false);
        CHECK(!r.lost() && r.ask(t) == Ask::Go, "(1) 7 fast failures after a slow one: lost");
    }
    {   // (2), (3), (4)
        ServiceReach r = make();
        int64_t t = 0;
        Change c = Change::None;
        for (int i = 0; i < 8; i++) c = r.note(false, 5 * ms, t += ms, false);
        CHECK(c == Change::Lost && r.lost() && r.losses() == 1, "(2) 8 fast failures not Lost");
        CHECK(r.ask(t) == Ask::Wait && r.ask(t + 999 * ms) == Ask::Wait, "(2) a compile went before first_ns");
        CHECK(r.wait_ns(t) == 1 * s, "(2) wait_ns %lld", (long long)r.wait_ns(t));
        t += 1 * s;
        CHECK(r.ask(t) == Ask::Probe, "(2) no probe at first_ns");
        CHECK(r.ask(t) == Ask::Wait, "(2) a second probe beside the first");
        CHECK(r.note(false, 3 * ms, t, false) == Change::None && r.wait_ns(t) == 0 && r.ask(t) == Ask::Wait,
              "(3) a stray fast failure backed off, or let a second probe go");
        CHECK(r.note(false, 3 * ms, t, true) == Change::None && r.lost(), "(3) a failed probe said something");
        CHECK(r.wait_ns(t) == 2 * s, "(3) first back-off %lld, not 2 s", (long long)r.wait_ns(t));
        int64_t expect = 2 * s;
        for (int i = 0; i < 6; i++) {   // (4, 8, 16, 30, 30, 30 s)
            t += r.wait_ns(t);
            CHECK(r.ask(t) == Ask::Probe, "(3) no probe after back-off %d", i);
            r.note(false, 3 * ms, t, true);
            expect = std::min(expect * 2, 30 * s);
            CHECK(r.wait_ns(t) == expect, "(3) back-off %d: %lld, not %lld", i, (long long)r.wait_ns(t), (long long)expect);
        }
        t += r.wait_ns(t);
        CHECK(r.ask(t) == Ask::Probe, "(4) no probe");
        CHECK(r.note(true, 40 * ms, t, true) == Change::Back && !r.lost(), "(4) a made probe not Back");
        CHECK(r.ask(t) == Ask::Go && r.ask(t) == Ask::Go, "(4) compiles do not go after Back");
        CHECK(r.note(true, 10 * ms, t, false) == Change::None, "(4) Back said twice");
        for (int i = 0; i < 8; i++) c = r.note(false, 5 * ms, t += ms, false);
        CHECK(c == Change::Lost && r.losses() == 2 && r.wait_ns(t) == 1 * s, "(4) a second loss not from first_ns");
        t += 1 * s;
        CHECK(r.ask(t) == Ask::Probe, "(4) no probe after the second loss");
        CHECK(r.note(false, 300 * ms, t, true) == Change::Back, "(4) a slow failed probe (the service answered) not Back");
        CHECK(r.skipped() > 0, "(4) waits not counted");
    }
    {   // (5)
        ServiceReach r = make();
        int64_t t = 0;
        for (int i = 0; i < 8; i++) r.note(false, 5 * ms, t += ms, false);
        t += 1 * s;
        CHECK(r.ask(t) == Ask::Probe, "(5) no probe");
        CHECK(r.ask(t + 29 * s) == Ask::Wait, "(5) a second probe before cap_ns");
        CHECK(r.ask(t + 30 * s) == Ask::Probe, "(5) a lost probe not given up after cap_ns");
    }
    {   // (6)
        ServiceReach r(250 * ms, service_burst("0"), 1 * s, 30 * s);
        for (int i = 0; i < 1000; i++) r.note(false, 1 * ms, i * ms, false);
        CHECK(!r.lost() && r.ask(0) == Ask::Go, "(6) RX_VK_SERVICE_BURST=0 judged out of reach");
        CHECK(service_burst(nullptr) == 8 && service_burst("") == 8 && service_burst("3") == 3, "(6) service_burst");
        CHECK(service_fast_ns(nullptr) == 250 * ms && service_fast_ns("40") == 40 * ms, "(6) service_fast_ns");
        CHECK(service_fast_ns("99999999999999999999") == 250 * ms && service_fast_ns("9223372036855") == 250 * ms &&
                  service_fast_ns("9223372036854") == 9223372036854 * ms && service_fast_ns("-1") == 250 * ms &&
                  service_fast_ns("40ms") == 250 * ms,
              "(6) service_fast_ns out of range or not a number: not the default");
    }
    {   // (7)
        ServiceReach r = make();
        std::atomic<int64_t> now{0};   // (5 ms of the board's time an ask: 160 s in all, the service back after about 40 s)
        std::atomic<bool> down{true};
        std::atomic<int> probes_out{0}, most_out{0}, made{0}, waited{0};
        std::vector<std::thread> th;
        for (int k = 0; k < 16; k++)
            th.emplace_back([&] {
                for (int i = 0; i < 2000; i++) {
                    if (i == 500) down = false;   // (the service back after about 40 s of the board's time)
                    const int64_t t = now.fetch_add(5 * ms) + 5 * ms;
                    const Ask a = r.ask(t);
                    if (a == Ask::Wait) {
                        waited++;
                        continue;
                    }
                    if (a == Ask::Probe) {
                        const int out = ++probes_out;
                        int m = most_out.load();
                        while (out > m && !most_out.compare_exchange_weak(m, out)) {}
                    }
                    const bool ok = !down.load();
                    if (a == Ask::Probe) --probes_out;
                    r.note(ok, ok ? 20 * ms : 2 * ms, t, a == Ask::Probe);
                    if (ok) made++;
                }
            });
        for (auto& t : th) t.join();
        CHECK(most_out.load() <= 1, "(7) %d probes at once", most_out.load());
        CHECK(r.losses() >= 1 && !r.lost() && made.load() > 0 && waited.load() > 0,
              "(7) losses %llu lost %d made %d waited %d", (unsigned long long)r.losses(), int(r.lost()), made.load(), waited.load());
    }
    {   // (8) Board::alone_refund: a try alone given back, never below none, each program its own
        Board b(100000);
        b.alone_refund(1, 2);   // (none had: none to give back)
        CHECK(b.alone_left(1, 2, 2) == 2, "(8) a refund with none had gave a try");
        b.alone_spend(1, 2), b.alone_spend(1, 2), b.alone_spend(3, 4);
        CHECK(b.alone_left(1, 2, 2) == 0, "(8) two spent, %u left", b.alone_left(1, 2, 2));
        b.alone_refund(1, 2);
        CHECK(b.alone_left(1, 2, 2) == 1 && b.alone_left(3, 4, 2) == 1, "(8) the refund not its own program's");
        b.alone_refund(1, 2), b.alone_refund(1, 2);
        CHECK(b.alone_left(1, 2, 2) == 2 && !b.alone_used_up(1, 2, 2), "(8) refunds went below none");
    }
    std::printf(fails ? "service_reach_test: %d FAILED\n" : "service_reach_test: all passed\n", fails);
    return fails ? 1 : 0;
}
