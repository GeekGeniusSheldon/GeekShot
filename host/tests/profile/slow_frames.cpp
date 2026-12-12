// The slow-frame recorder (slow_frames.c), and its wiring: both samplers feed it with the sweep's time, the present tells
// it, and the vcore wait and main-thread columns are where the frame trace reads them.
#include "check.h"
#include "src_rules.h"
extern "C" int slow_frames_run(const char* base);

TEST_CASE("a slow frame writes its samples, an on-time one nothing") {
    TempDir d;
    CHECK(slow_frames_run((d / "f").c_str()) == 0);
}
