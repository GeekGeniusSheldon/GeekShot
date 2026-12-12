// Presents run frame generation's interpolation only when the menu asks for it (Auto, 2x and up) and RX_VK_FRAMEGEN
// allows: framegen_wanted (vk_framegen.cpp), as framegen_on asks it of the value that runs.
#include "check.h"
#include "cut/fg_wanted.inc"

TEST_CASE("interpolation runs only when the menu asks for it") {
    CHECK(!framegen_wanted(0, 1));   // (menu Off: no copy, no luma)
    CHECK(framegen_wanted(1, 1));    // (Auto: as many as fill the display, framegen_auto)
    CHECK(framegen_wanted(2, 1));
    CHECK(framegen_wanted(8, 1));
    CHECK(!framegen_wanted(2, 0));   // (RX_VK_FRAMEGEN=0)
}
