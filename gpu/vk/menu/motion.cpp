// The Insert menu's motion controls (#1633): on the Controls tab, the row that opens the Motion page; on that page, the
// gyroscope's aiming, sensitivity, inversion and dead zone.
#include "menu_module.h"

#include <string>

#ifndef MENU_LAYOUT_ONLY
#include "menu/settings_apply.h"   // (#2434: MENU_SETTINGS)
#endif

namespace mkwvk {

namespace {
} // namespace


#ifndef MENU_LAYOUT_ONLY
// (#2434: these rows' values from the game's snapshot; they have no effect of their own, the renderer reads them where it uses them)
MENU_SETTINGS(motion_rows, "motion_controls", "motion_sensitivity_x", "motion_sensitivity_y", "invert_motion_x", "invert_motion_y", "motion_deadzone") {
    take_setting(opts.gyro, now.motion_controls, 0, 1);
    take_setting(opts.gyro_sens_x, now.motion_sensitivity_x, 10, 600);
    take_setting(opts.gyro_sens_y, now.motion_sensitivity_y, 10, 300);
    take_setting(opts.gyro_inv_x, now.invert_motion_x, 0, 1);
    take_setting(opts.gyro_inv_y, now.invert_motion_y, 0, 1);
    take_setting(opts.gyro_deadzone, now.motion_deadzone, 0, 2);
}
#endif

} // namespace mkwvk
