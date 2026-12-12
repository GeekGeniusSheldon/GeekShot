// host/hos_report_run.c: one system-random 128-bit report id per process (the log's run_id line, the crash block's).
#include "self_run.h"
#include <cstring>
extern "C" const char* hos_report_run_id(void);

static int run_case(const std::string&) {
    const char* id = hos_report_run_id();
    if (id != hos_report_run_id()) return 1;   // cached
    std::puts(id);
    return 0;
}

TEST_CASE("each start has its own id, kept for the process") {
    const SelfRun a = run_self("id"), b = run_self("id");
    REQUIRE(a.status == 0);
    REQUIRE(b.status == 0);
    for (const SelfRun* r : {&a, &b}) {
        CHECK(r->out.size() == 33);
        CHECK(r->out.find_first_not_of("0123456789abcdef") == 32);
    }
    CHECK(a.out != b.out);
}

LS_SELF_MAIN(run_case)
