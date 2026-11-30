// The Insert menu's camera rows (#1633), on the Controls tab: the mouse camera and its sensitivity and inversion, the
// camera's inversion and speed (Disable camera centering is the camera-centering system mod's row).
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
MENU_SETTINGS(camera_rows, "mouse_camera", "mouse_sensitivity", "invert_mouse_vertical", "invert_mouse_horizontal", "invert_camera_x", "invert_camera_y", "camera_speed") {
    take_setting(opts.mouse_native, now.mouse_camera, 0, 2);
    take_setting(opts.mouse_sens, now.mouse_sensitivity, 10, 500);
    take_setting(opts.mouse_invert, now.invert_mouse_vertical, 0, 1);
    take_setting(opts.mouse_invert_x, now.invert_mouse_horizontal, 0, 1);
    take_setting(opts.invert_cam_x, now.invert_camera_x, 0, 1);
    take_setting(opts.invert_cam_y, now.invert_camera_y, 0, 1);
    take_setting(opts.camera_speed, now.camera_speed, 50, 400);
}
#endif

} // namespace mkwvk
