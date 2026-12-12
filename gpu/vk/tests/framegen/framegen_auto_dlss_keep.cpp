// do_present's line that lets DLSS-G's feature go (vk_replay.cpp) with framegen_auto_dlss_keeps (vk_framegen.cpp): Auto
// the renderer's own keeps the feature for the way back, so a change of the cap does not make it again on the replay's
// thread (a long frame); Off and DLSS FG making none let it go.
#include "check.h"
#include "std_all.h"
namespace mkwvk {
std::atomic<int> auto_dlss_settled{-1};   // (framegen_auto_dlss_update's: -1 not Auto, 0 not DLSS FG's, 1, else DLSS-G's M)
#include "cut/fg_auto_dlss_back.inc"
bool made = false;   // (DLSS-G's feature, as vk_dlss.cpp holds it)
int let_go = 0;
void dlss_fg_idle() { if (made) made = false, let_go++; }
// (the swapchain's multiplier: DLSS-G's at Auto's 2x and up; 0 at Off and at Auto the renderer's own)
int swapchain_framegen() { const int s = auto_dlss_settled.load(); return s >= 2 ? s : 0; }
#include "cut/fg_auto_dlss_keeps.inc"
void present_idle() {
#include "cut/fg_auto_dlss_idle.inc"
}
}  // namespace mkwvk
using namespace mkwvk;
static void at(int settled) {   // (as framegen_auto_dlss_update leaves it: Auto ran DLSS-G at 2x before this 1)
    auto_dlss_settled.store(settled);
    if (settled >= 2) auto_dlss_back.store(true); else if (settled <= 0) auto_dlss_back.store(false);
    present_idle();
}
TEST_CASE("Auto the renderer's own keeps DLSS-G's feature; Off and DLSS FG making none let it go") {
    made = true;   // (Auto by DLSS FG at 2x: dlss_fg_frames made it)
    at(2);
    CHECK((made && let_go == 0));
    at(1);   // (the cap raised past 2x, held 2 s: Auto the renderer's own, DLSS-G's feature kept for the way back)
    CHECK((made && let_go == 0));
    at(1);
    CHECK((made && let_go == 0));
    at(2);   // (the cap lowered: DLSS-G again, with the feature it had)
    CHECK((made && let_go == 0));
    at(0);   // (DLSS FG makes no frames now: no temporal Upscaler, NGX gave up, NVIDIA Streamline: let go)
    CHECK((!made && let_go == 1));
    made = true;
    at(1);
    at(-1);   // (Frame generation Off: let go)
    CHECK((!made && let_go == 2));
}
