// host/hos_ab.c's check (hos_ab.c), a process per mode: "main" with the switch unset, "inverse" with HOS_COLLECT_WIDE=0.
#include "self_run.h"

extern "C" int hos_ab_case(const char* mode);

TEST_CASE("the A/B's parser, schedule, frames, cheap path, wired switch and sums") {
    {
        ScopedEnv e("HOS_COLLECT_WIDE", nullptr);
        const SelfRun r = run_self("main");
        CHECK_MESSAGE(r.status == 0, r.out);
    }
    ScopedEnv e("HOS_COLLECT_WIDE", "0");
    const SelfRun r = run_self("inverse");
    CHECK_MESSAGE(r.status == 0, r.out);
}

LS_SELF_MAIN(hos_ab_case)
