// The sync objects' table bounded under churn, each mode a fresh process.
#include "self_run_all.h"

extern "C" int obj_table_main(const char* mode);
static int run_case(const char* mode) { return obj_table_main(mode); }
LS_SELF_MAIN(run_case)

TEST_CASE("churn, growth, and churn with compaction off") {
    const std::vector<std::string> clean = {"HOS_OBJ_CACHE", "HOS_NO_OBJ_CACHE", "HOS_KEEP_DEAD_OBJECTS", "HOS_SYNC_TABLE_LOCK",
                                            "HOS_MUTEX_GUEST_ID", "HOS_SYNC_TABLE_COMPACT"};
    std::vector<SelfCase> cases = {{"churn", clean}, {"growth", clean}, {"churn-growth", clean}};
    cases[2].env.back() = "HOS_SYNC_TABLE_COMPACT=0";
    const auto runs = run_self_all(cases);
    for (size_t i = 0; i < cases.size(); i++) {
        CAPTURE(cases[i].name);
        CHECK_MESSAGE(runs[i].status == 0, runs[i].out);
    }
}
