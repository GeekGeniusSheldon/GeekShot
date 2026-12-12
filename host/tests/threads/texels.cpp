// Runs texels.c once a process (HOS_TEXELS_KEEP_CORE is read once) for each back end, with and without the switch.
#include "self_run.h"
extern "C" int texels_case(int fallback, int keep);
static int run_case(const char* name) { return texels_case(name[0] == '1', name[1] == '1'); }

TEST_CASE("the texel calls give the virtual core up for the back end's wait") {
    for (const char* c : {"00", "01", "10", "11"}) {
        ScopedEnv e("HOS_TEXELS_KEEP_CORE", c[1] == '1' ? "1" : nullptr);
        const SelfRun r = run_self(c);
        CAPTURE(c);
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
}

LS_SELF_MAIN(run_case)
