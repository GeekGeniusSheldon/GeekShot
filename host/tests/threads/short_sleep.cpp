// Runs short_sleep.c's case once a process (the choice is made once) under each HOS_SHORT_SLEEP_TIMER/POLLERS setting.
#include "self_run.h"
#include <tuple>
extern "C" int short_sleep_case(int procs, int how, int groups, int cap);

static int run_case(const char* name) {
    int t, h, g, c;
    return sscanf(name, "%d %d %d %d", &t, &h, &g, &c) == 4 ? short_sleep_case(t, h, g, c) : 2;
}

static void expect(int procs, const char* timer, int how, int groups = 1, const char* polled = nullptr, int cap = -1) {
    if (cap < 0) cap = how == 0 && groups == 1 && procs > 6 && !timer ? procs / 4 : 0;
    ScopedEnv e1("HOS_SHORT_SLEEP_TIMER", timer), e2("HOS_SHORT_SLEEP_POLLERS", polled);
    const SelfRun r = run_self(std::to_string(procs) + " " + std::to_string(how) + " " + std::to_string(groups) + " " +
                               std::to_string(cap));
    CAPTURE(procs);
    CAPTURE(timer ? timer : "(unset)");
    CAPTURE(polled ? polled : "(unset)");
    CAPTURE(r.out);
    CHECK(r.status == 0);
}

TEST_CASE("short sleeps by the processors and HOS_SHORT_SLEEP_TIMER") {
    for (int p : {1, 2, 4, 6}) expect(p, nullptr, 1);
    for (int p : {7, 8, 12, 16, 64, -1, 0}) expect(p, nullptr, 0);
    for (auto [p, t] : {std::pair{16, "1"}, {4, "1"}, {-1, "1"}, {16, "on"}, {16, "yes"}, {16, "true"}, {16, "2"}}) expect(p, t, 2);
    for (auto [p, t] : {std::pair{4, "0"}, {16, "0"}, {4, ""}, {16, ""}, {4, "off"}, {4, "no"}, {4, "false"}, {4, " 0 "}})
        expect(p, t, 0);
}

TEST_CASE("several processor groups: one group's mask is not the process's") {
    expect(4, nullptr, 0, 2);
    expect(4, "1", 2, 2);
    expect(4, "0", 0, 2);
}

TEST_CASE("HOS_SHORT_SLEEP_POLLERS caps the game's yielders") {
    const char* none = nullptr;
    for (auto [p, polled, cap] : {std::tuple{16, none, 4}, {8, none, 2}, {12, none, 3}, {16, "0", 0}, {16, "2", 2}, {16, "off", 4},
                                  {64, none, 16}, {-1, none, 0}, {-1, "2", 2}})
        expect(p, nullptr, 0, 1, polled, cap);
    expect(4, nullptr, 1, 1, "2", 0);   // (on the timer: no cap)
}

LS_SELF_MAIN(run_case)
