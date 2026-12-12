// The host's pool list (gpu_pools.c, a case a process) and the lookups' rule on it (hos_gpu_pools under the lock).
#include "self_run.h"
#include "source_text.h"

extern "C" int pools_case(const char* c);

TEST_CASE("every live pool listed once, in address order") {
    for (const char* c : {"same-start", "same-range", "inside", "outer-first", "ioctl-map", "order", "capture-limit", "cap", "many",
                          "random", "finalize-twice"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

TEST_CASE("hos_gpu_pools reads the list under the lock") {
    const std::string pools = src_block(read_repo_file("host/nvdrv.c"), "int hos_gpu_pools(");
    CHECK(src_has(pools.substr(0, pools.find("UNLOCK();")), "LOCK();"));
    CHECK(src_has(pools, "UNLOCK();"));
}

LS_SELF_MAIN(pools_case)
