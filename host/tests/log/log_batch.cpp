// The host's log writer batches the lines of HOS_LOG_BATCH_MS (default 250 ms) into one write, so a slow game disk is
// not kept busy by 30-90 writes a second; a way out flushes once, a crash report drains without the CRT, the last flush
// takes no line after its batch, the shim's ExitProcess writes the queue then exits with its code. A process a case.
#include "self_run_all.h"

extern "C" int log_batch_case(const char* name);
static int run_case(const char* name) { return log_batch_case(name); }
LS_SELF_MAIN(run_case)

TEST_CASE("each case with its HOS_LOG_BATCH_MS") {
    // (the batch lengths are as short as each case's waits allow: the cases run together)
    const std::vector<SelfCase> cases = {{"batch", {"HOS_LOG_BATCH_MS=400"}}, {"default", {"HOS_LOG_BATCH_MS"}},
        {"off", {"HOS_LOG_BATCH_MS=0"}}, {"burst", {"HOS_LOG_BATCH_MS=2000"}}, {"flush", {"HOS_LOG_BATCH_MS=500"}},
        {"order", {"HOS_LOG_BATCH_MS=0"}}, {"race", {"HOS_LOG_BATCH_MS=0"}}, {"sync", {"HOS_LOG_BATCH_MS=2000", "HOS_LOG_SYNC=1"}},
        {"crash", {"HOS_LOG_BATCH_MS=2000"}}, {"crash-late", {"HOS_LOG_BATCH_MS=2000"}},
        {"crash-admission", {"HOS_LOG_BATCH_MS=2000"}}, {"crash-deadline", {"HOS_LOG_BATCH_MS=2000"}},
        {"crash-pipe", {"HOS_LOG_BATCH_MS=2000"}}, {"crash-stalled", {"HOS_LOG_BATCH_MS=2000"}},
        {"close", {"HOS_LOG_BATCH_MS=2000"}}, {"env", {"HOS_LOG_BATCH_MS=600"}}, {"parse", {"HOS_LOG_BATCH_MS"}},
        {"wakes", {"HOS_LOG_BATCH_MS=600"}}};
    const auto runs = run_self_all(cases);
    for (size_t i = 0; i < cases.size(); i++) {
        CAPTURE(cases[i].name);
        CHECK_MESSAGE(runs[i].status == 0, runs[i].out);
    }
}

TEST_CASE("the shim's ExitProcess writes the queue, then the late line if its log call returned, and exits with its code") {
    ScopedEnv batch("HOS_LOG_BATCH_MS", "2000"), sync("HOS_LOG_SYNC", nullptr);
    TempDir tmp;
    const int st = run_command("\"" + ls_self_exe() + "\" --case exit >\"" + tmp / "out" + "\" 2>\"" + tmp / "err" + "\"");
    std::string lines;
    for (int i = 0; i < 10; i++) lines += "[hos test] line " + std::to_string(i) + "\n";
    const std::string late = lines + "[hos test] late\n", out = read_file(tmp / "out"), err = read_file(tmp / "err");
    CAPTURE(out);
    CAPTURE(err);
    CHECK((WIFEXITED(st) && WEXITSTATUS(st) == 7));
    CHECK((err.find("taken") != std::string::npos ? out == late : out == lines || out == late));
}
