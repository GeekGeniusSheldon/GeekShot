// The Insert menu's controller rows (#1633), on the Controls tab: a controller read while another window has the focus,
// the sticks' dead zone and range, and its vibration (#405): how, how strongly, and a test of it, which says what plays it.
#include "menu_module.h"
#include "menu/controller.h"

#include <atomic>
#include <string>

#ifndef MENU_LAYOUT_ONLY
#include "menu/settings_apply.h"   // (#2434: MENU_SETTINGS)
#endif

namespace mkwvk {

// (longshot) Vibration (host/vibration.h): what plays each controller, and how strongly. Auto plays the best a controller
// can do, Basic its motors, Off nothing; the strength is one percent of what the game asks for, every backend's. The host
// writes back what plays the controller used last (HOS_OPT_VIBRATION_STATUS: its kind times 16, plus what it says), which
// Test vibration's cell and help show.
std::atomic<int> vibration_status_cache{0};   // (no controller until the host reports)
// (under Test vibration's help: what plays the controller now; every one, for the help's height)
// (end of the vibration texts: tests/test_vibration_menu.py compiles them)

namespace {
} // namespace


#ifndef MENU_LAYOUT_ONLY
// (#2434: these rows' values from the game's snapshot; they have no effect of their own, the renderer reads them where it uses them)
MENU_SETTINGS(controller_rows, "controller_in_background", "stick_dead_zone", "vibration", "rumble_strength", "dualsense_hd_haptics") {
    take_setting(opts.pad_background, now.controller_in_background, 0, 1);
    take_setting(opts.stick_dead_zone, now.stick_dead_zone, 0, 5);
    take_setting(opts.vibration, now.vibration, 0, 2);
    take_setting(opts.rumble, now.rumble_strength, 25, 200);
    take_setting(opts.ds_hd_haptics, now.dualsense_hd_haptics, 0, 1);
}
#endif

#ifndef MENU_LAYOUT_ONLY
// (#2434: its buttons by their keys, apart from the rows: the game's typed press)
MENU_PRESS(test_vibration, "test_vibration", false) { menu_rumble_test(); }
#endif

} // namespace mkwvk
