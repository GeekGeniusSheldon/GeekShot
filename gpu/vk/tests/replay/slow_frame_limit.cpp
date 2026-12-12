// Requested slow-frame logs (RX_VK_SLOW_LOG; vk_replay.cpp log_slow_frame, cut, on a fixture clock) include multi-second
// frames, without changing the start filter, the threshold or the 800-line cap; unset, nothing is read or logged.
#include "self_run.h"

#include "std_all.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
static int64_t clock_ns, draws;
static int clock_reads, stats_reads;
static std::vector<std::string> logs;
namespace std { namespace chrono {
struct fixture_clock {
    using duration = nanoseconds;
    using time_point = std::chrono::time_point<fixture_clock, duration>;
    static time_point now() { ++clock_reads; return time_point(duration(clock_ns)); }
};
}}
enum { PROF_SUBMIT, PROF_DRAW, PROF_DESC, PROF_PIPE, PROF_PROGRAM, PROF_CMDS, PROF_MEMSYNC, PROF_QSUBMIT, PROF_SLOTWAIT, PROF_COUNT };
static int64_t prof_ns[PROF_COUNT], presents;
static void draw_stats(int64_t *d, int64_t *sk, int64_t *di, int64_t *pl) { ++stats_reads; *d = draws; *sk = *di = *pl = 0; }
static void shader_stats(int64_t *tr, int64_t *fl) { *tr = *fl = 0; }
static void texture_stats(int64_t *up, int64_t *astc, int64_t *upb) { *up = *astc = *upb = 0; }
static void logf(const char *format, ...) {
    char line[2048]; va_list args; va_start(args, format); vsnprintf(line, sizeof line, format, args); va_end(args);
    logs.emplace_back(line);
}
#define steady_clock fixture_clock
#include "cut/slow_frame_log.inc"
#undef steady_clock

static void step(int64_t elapsed_ns, int64_t added_draws) { clock_ns += elapsed_ns; draws += added_draws; ++presents; log_slow_frame(); }
static int run_case(const char* c) {
    log_slow_frame();
    if (!strcmp(c, "disabled")) {
        step(7000000000LL, 1000);
        return logs.empty() && !clock_reads && !stats_reads ? 0 : 1;
    }
    if (!strcmp(c, "cap")) {
        for (int i = 0; i < 801; ++i) step(35000000, 500);
        return logs.size() == 800 ? 0 : 1;
    }
    step(35000000, 499); /* original startup/draw-count filter retained */
    if (!logs.empty()) return 2;
    step(35000000, 500); /* existing ordinary slow frame retained */
    if (logs.size() != 1 || logs[0].find("35.0 ms") == std::string::npos) return 3;
    step(7000000000LL, 500); /* the previously invisible multi-second hitch */
    if (logs.size() != 2 || logs[1].find("7000.0 ms") == std::string::npos) return 1;
    step(10000000, 500); /* existing configured lower threshold retained */
    if (logs.size() != 2) return 4;
    return 0;
}

TEST_CASE("RX_VK_SLOW_LOG logs a 7 s frame, keeps its start filter, threshold and 800-line cap, and is off unset") {
    for (const char* c : {"hitch", "disabled", "cap"}) {
        ScopedEnv e("RX_VK_SLOW_LOG", strcmp(c, "disabled") ? "35" : nullptr);
        CAPTURE(c);
        CHECK(run_self(c).status == 0);
    }
}

LS_SELF_MAIN(run_case)
