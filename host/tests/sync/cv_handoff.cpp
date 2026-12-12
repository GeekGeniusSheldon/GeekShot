// Runs cv_handoff.c's cases, each in a fresh process: every hand-off case with HOS_NO_HANDOFF unset, 1 and 0 (and the
// other way round must fail: the switch works), then HOS_MUTEX_TRACE's values, read once a process.
#include "sync_run.h"

TEST_CASE("hand-offs on and off: HOS_NO_HANDOFF") {
    for (const char* v : {"", "1", "0"}) {
        CAPTURE(v);
        ScopedEnv t("HOS_MUTEX_TRACE", nullptr);
        const bool on = std::string(v) != "1";
        both_ways("HOS_NO_HANDOFF", *v ? v : nullptr, on ? "1" : "0", on ? "0" : "1");
    }
}

TEST_CASE("HOS_MUTEX_TRACE: only 1 ms .. 2147483647 logs a long wait, naming the holder") {
    const std::pair<const char*, int> values[] = {{nullptr, 0}, {"0", 0}, {"1", 2}, {"-1", 0}, {"1x", 0}, {"2147483648", 0},
                                                  {"99999999999", 0}};
    for (auto [v, logs] : values) {
        const char* shown = v ? v : "(unset)";
        CAPTURE(shown);
        ScopedEnv e("HOS_MUTEX_TRACE", v), h("HOS_NO_HANDOFF", nullptr);
        const SelfRun r = run_self("1 trace");
        CHECK_MESSAGE(r.status == 0, r.out);
        std::istringstream lines(r.out);
        int waited = 0;
        for (std::string l; std::getline(lines, l);)
            if (src_has(l, ": waited ")) {
                waited++;
                CHECK((l.size() >= 14 && l.compare(l.size() - 14, 14, "held by holder") == 0));
            }
        CHECK(waited == logs);
    }
}
LS_SELF_MAIN(run_case)
