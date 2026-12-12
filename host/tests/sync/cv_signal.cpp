// The Signal's early return (cv_signal_early.c, cv_signal_race.c; one is built in, CV_RACE), each run a fresh process:
// with HOS_CV_SIGNAL_ALWAYS unset, 1, 0, off and on; the order the waits rest on as text.
#include "sync_run.h"
#include "self_run_all.h"
#include "src_rules.h"

#if !CV_RACE
TEST_CASE("no waiter, no lock: HOS_CV_SIGNAL_ALWAYS as asked") {
    const std::pair<const char*, bool> values[] = {{nullptr, 0}, {"1", 1}, {"0", 0}, {"off", 0}, {"on", 1}};
    for (auto [v, always] : values) {
        CAPTURE(always);
        both_ways("HOS_CV_SIGNAL_ALWAYS", v, always ? "1" : "0", always ? "0" : "1");
    }
}

TEST_CASE("both waits count the waiter in before cv->lk and before giving the mutex back") {
    const std::string src = read_repo_file("host/nn_os_sync.c");
    for (const char* m : {"HLE(_ZN2nn2os21WaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeE) {",
                          "HLE(_ZN2nn2os26TimedWaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeENS_8TimeSpanE) {"})
        src_in_order(src_block(src, m), {"cv_count_in(cv);", "AcquireSRWLockExclusive(&cv->lk);", "cv_enter(cv, m);",
                                         "mutex_release_all(m);"});
}
#else
TEST_CASE("a signal in the window between a waiter's generation read and its count wakes it") {
    const auto runs = run_self_all({{"race", {"HOS_CV_SIGNAL_ALWAYS"}}, {"race", {"HOS_CV_SIGNAL_ALWAYS=1"}}});
    for (const auto& r : runs) CHECK_MESSAGE(r.status == 0, r.out);
}
#endif
LS_SELF_MAIN(run_case)
