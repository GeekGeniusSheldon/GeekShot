// Continuous Game frame rate caps (host/nn_vi.c fps_of and hos_vi_native_interval; gpu/vk/fps_stats.h cap_rate): any cap
// 30..240 is kept as asked, and one under 60 is shown at its own period even with Game speed Per frame.
#include "check.h"
#include "gpu/vk/fps_stats.h"
enum { FPS_UNCAPPED = 1000 };
typedef struct Ctx Ctx;
struct ViPacing { int cap; };
static int present_interval = 1, cap = 60, game_speed = 1;
static int env_on(const char*) { return 0; }
#define HOS_SETTING(field, otherwise) (game_speed)
static ViPacing fps_refresh() { return {cap}; }
#include "cut/pacing_fps_of.inc"
#include "cut/host_vi_interval.inc"
using mkwvk::fps_stats::cap_rate;

TEST_CASE("the host keeps any cap and shows one under 60 at its own period") {
    for (int c : {30, 40, 45, 48, 50, 55, 60, 72, 90, 120, 144, 165, 240, 1000}) CHECK(fps_of(c) == c);
    CHECK((fps_of(0) == 60 && fps_of(29) == 60 && fps_of(1500) == FPS_UNCAPPED));
    game_speed = 0;   // (Per frame)
    for (int c : {30, 40, 45, 48, 60}) {
        CAPTURE(c);
        cap = c, present_interval = 0;
        hos_vi_native_interval(nullptr, 2);
        CHECK(present_interval == (c < 60 ? 1 : 2));
    }
}

TEST_CASE("the renderer's cap_rate: presets, Custom and HOS_FPS_MAX") {
    const int presets[][2] = {{-2, 45}, {-1, 30}, {0, 60}, {6, 0}, {8, 40}, {9, 48}, {10, 50}, {11, 72}, {12, 80}, {13, 100},
                              {14, 180}, {15, 60}};
    for (auto [row, rate] : presets) CHECK(cap_rate(row) == rate);
    for (int c : {40, 48, 72, 73}) CHECK(cap_rate(7, 0, c) == c);
    CHECK((cap_rate(0, 45) == 45 && cap_rate(0, 48) == 48 && cap_rate(0, 1000) == 0));
}
