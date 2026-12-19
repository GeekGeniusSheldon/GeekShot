// What "DLSS draws" means for leaving the game's anti-aliasing out (vk_temporal.cpp dlss_drew_upscale and
// temporal_dlss_drawing, cut): it drew the game's upscale in this frame or the one or two before; DLAA before the bloom
// and other upscalers do not count.
#include "check.h"
#include "std_all.h"
namespace ur { enum { GAME = 0, DLSS = 1, FSR3 = 2 }; }
struct State { std::atomic<uint64_t> dlss_frame{0}; } state;
State& st() { return state; }
int mode_now = ur::DLSS;
uint64_t frame_now = 0;
int temporal_mode() { return mode_now; }
uint64_t texture_frame_no() { return frame_now; }
#include "cut/dlss_drew.inc"
TEST_CASE("what DLSS drawing means: its upscale in this frame or the two before, not DLAA before the bloom") {
    CHECK((!temporal_dlss_drawing()));   // (never drawn, at frame 0)
    dlss_drew_upscale(state.dlss_frame, ur::FSR3, false, 10);   // (FSR 3.1 drew)
    dlss_drew_upscale(state.dlss_frame, ur::DLSS, true, 10);    // (DLAA before the bloom drew)
    frame_now = 10;
    CHECK((!temporal_dlss_drawing()));
    dlss_drew_upscale(state.dlss_frame, ur::DLSS, false, 10);
    for (uint64_t at = 10; at <= 12; at++) { frame_now = at; CHECK((temporal_dlss_drawing())); }
    frame_now = 13;
    CHECK((!temporal_dlss_drawing()));   // (it stopped drawing: the game's pass is back)
    frame_now = 10, mode_now = ur::FSR3;
    CHECK((!temporal_dlss_drawing()));   // (the Upscaler changed)
    mode_now = ur::DLSS;
    CHECK((temporal_dlss_drawing()));
}
