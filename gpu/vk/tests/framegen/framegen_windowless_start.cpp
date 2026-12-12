// A run with no window (HOS_HEADLESS) starts with frame generation off, as it runs: its saved multiplier asks no global
// priority for the replay's queue (NVIDIA's driver on Windows), and the menu's row takes no restart for it. create_device's
// lines (vk_main.cpp) with the real device_policy.h and longshot_env.h, one process a case with its own environment.
#include "self_run.h"
#include "settings_stand_in.h"
#include "std_all.h"
#include "longshot_env.h"
#include "device_policy.h"
using namespace mkwvk;
struct { int framegen = 0; } opts;
LsSettings& start_settings = mkwvk::test_settings();   /* (the start's snapshot, settings_start()'s) */
struct { DevicePolicy policy; } dev;   /* (no switch set: RX_VK_QUEUE_PRIORITY unset) */
static int run_case(const char* name) {
    int menu = 0, row = 0;
    if (std::sscanf(name, "%d,%d", &menu, &row) != 2) return 2;
    opts.framegen = menu;   /* (the menu's row, and the Game queue priority as the run started) */
    start_settings.game_queue_priority = row;
    {
        DeviceFacts pf;
        pf.windows = true, pf.driver_id = VK_DRIVER_ID_NVIDIA_PROPRIETARY;
#include "cut/fg_windowless_start.inc"
        ;
#include "cut/fg_windowless_row.inc"
        ;
        (void)start_settings;
        dev.policy = device_policy(pf);
        std::printf("%d %u ", pf.framegen, (unsigned)dev.policy.replay_queue_priority);
    }
    {
        DeviceFacts pf;
        pf.windows = true, pf.driver_id = VK_DRIVER_ID_NVIDIA_PROPRIETARY;
#include "cut/fg_windowless_row.inc"
        ;
#include "cut/fg_windowless_follows.inc"
        ;
        std::printf("%d\n", (int)follows_fg);
    }
    return 0;
}

TEST_CASE("frame generation at the start with and without a window") {
    constexpr int kLow = 128;   // (VK_QUEUE_GLOBAL_PRIORITY_LOW_KHR)
    struct Case { const char* name; int menu, row; const char* headless; const char* framegen; int fg, level, follows; };
    const Case cases[] = {{"2x in a window", 2, 1, nullptr, nullptr, 2, kLow, 1},
                          {"2x with no window", 2, 1, "1", nullptr, 0, 0, 0},
                          {"2x, HOS_HEADLESS=0 (a window)", 2, 1, "0", nullptr, 2, kLow, 1},
                          {"Auto with no window", 1, 1, "1", nullptr, 0, 0, 0},
                          {"Off with no window", 0, 1, "1", nullptr, 0, 0, 0},
                          {"3x kept off by RX_VK_FRAMEGEN=0", 3, 1, nullptr, "0", 0, 0, 0},
                          {"Off in a window", 0, 1, nullptr, nullptr, 0, 0, 1},
                          {"2x in a window, the row at Off", 2, 0, nullptr, nullptr, 2, 0, 0},
                          {"Off in a window, the row at Off", 0, 0, nullptr, nullptr, 0, 0, 0},
                          {"2x with no window, the row at Off", 2, 0, "1", nullptr, 0, 0, 0}};
    for (const Case& c : cases) {
        CAPTURE(c.name);
        ScopedEnv h("HOS_HEADLESS", c.headless), f("RX_VK_FRAMEGEN", c.framegen), q("RX_VK_QUEUE_PRIORITY", nullptr);
        const SelfRun r = run_self(std::to_string(c.menu) + "," + std::to_string(c.row));
        CAPTURE(r.out);
        REQUIRE(r.status == 0);
        int fg = -1, follows = -1;
        unsigned level = 1;
        REQUIRE(std::sscanf(r.out.c_str(), "%d %u %d", &fg, &level, &follows) == 3);
        CHECK(fg == c.fg);
        CHECK(level == (unsigned)c.level);
        CHECK(follows == c.follows);
    }
}
LS_SELF_MAIN(run_case)
