// Runs spin_role.c once a process (the spins are read once) for each HOS_SPIN_US / HOS_SPIN_OTHER_US and processor count;
// and the spins' wiring: every spin asks hos_spin_ns, a thread's serial flag follows its name.
#include "self_run.h"
#include "src_rules.h"
#include <cinttypes>
extern "C" int spin_role_case(int64_t serial_ns, int64_t other_ns, int procs);

static int run_case(const char* name) {
    int64_t s, o;
    int p;
    return sscanf(name, "%" SCNd64 " %" SCNd64 " %d", &s, &o, &p) == 3 ? spin_role_case(s, o, p) : 2;
}

TEST_CASE("the spin by the thread's role, the switches and the processors") {
    struct { int procs; const char *spin, *other; long long serial_ns, other_ns; } cases[] = {
        {16, nullptr, nullptr, 20000, 5000}, {16, "0", nullptr, 0, 0}, {16, nullptr, "20", 20000, 20000},
        {16, "3", nullptr, 3000, 3000}, {16, nullptr, "50", 20000, 20000}, {16, "40", nullptr, 40000, 5000},
        {16, "40", "10", 40000, 10000}, {16, nullptr, "0", 20000, 0}, {16, nullptr, "-5", 20000, 0}, {16, "0", "5", 0, 0},
        {16, nullptr, "9223372036854776", 20000, 20000}, {16, "9223372036854776", nullptr, 1000000000, 5000},
        {7, nullptr, nullptr, 20000, 5000}, {6, nullptr, nullptr, 20000, 20000}, {4, nullptr, nullptr, 20000, 20000},
        {0, nullptr, nullptr, 20000, 20000}, {6, "40", nullptr, 40000, 40000}, {6, "0", nullptr, 0, 0},
        {6, nullptr, "5", 20000, 5000}, {6, "-3", nullptr, 0, 0}, {4, "9223372036854776", nullptr, 1000000000, 1000000000}};
    for (auto c : cases) {
        ScopedEnv e1("HOS_SPIN_US", c.spin), e2("HOS_SPIN_OTHER_US", c.other);
        const SelfRun r = run_self(std::to_string(c.serial_ns) + " " + std::to_string(c.other_ns) + " " + std::to_string(c.procs));
        CAPTURE(c.procs);
        CAPTURE(c.spin ? c.spin : "(unset)");
        CAPTURE(c.other ? c.other : "(unset)");
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
}

LS_SELF_MAIN(run_case)
