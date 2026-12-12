// Runs spin_always.c once a process (the switch is read once) for each HOS_SPIN_ALWAYS value and mode.
#include "self_run.h"
extern "C" int spin_always_case(const char* mode, int want, const char* next);

static int run_case(const char* name) {
    char mode[16], next[16] = "";
    int want;
    return sscanf(name, "%15s %d %15s", mode, &want, next) >= 2 ? spin_always_case(mode, want, next) : 2;
}

TEST_CASE("HOS_SPIN_ALWAYS read once, by one thread") {
    struct { const char* value; const char* args; } cases[] = {
        {nullptr, "spins 2"}, {"0", "spins 2"}, {"off", "spins 2"}, {"1", "spins 64"}, {"yes", "spins 64"},
        {nullptr, "repeat 2 1"}, {"1", "repeat 64 0"}, {nullptr, "race 2"}, {"1", "race 64"}};
    for (auto c : cases) {
        ScopedEnv e("HOS_SPIN_ALWAYS", c.value);
        const SelfRun r = run_self(c.args);
        CAPTURE(c.args);
        CAPTURE(c.value ? c.value : "(unset)");
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
}

LS_SELF_MAIN(run_case)
