// A repeated VR pose returns before publishing a new motion sample, but recalibration must be handled first so a
// request (including the explicit "no resting drift to learn" answer for a VR controller) is never dropped.
#include "check.h"
#include "src_rules.h"

TEST_CASE("recalibration is checked before the repeated VR pose early return") {
    const std::string pads = read_repo_file("host/pad_sdl.c");
    const std::string poll = src_block(pads, "static void motion_poll(int64_t now, int count) {");
    src_in_order(poll, {"const int vr_read =", "motion_calibration_check(want, recalibrate, request_src, request_serial, "
                                             "src, src_serial, now, src_name);",
                        "if (vr_read && vr_state == 0 && !fresh) return;"});
    CHECK(src_has(pads, "if (src == MOTION_SRC_HEADSET) {"));
    CHECK(src_has(pads, "has no resting drift to learn"));
    CHECK(src_has(pads, "if (want && request_src == src && request_serial == src_serial)"));
}
