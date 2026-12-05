// The renderer's part of the display settings (#1633, #2434): fullscreen or a window, V-Sync, and the filter the picture is
// scaled to the window with. The fullscreen monitor is the game's (api services/devices.rs tells the host).
#include "settings/module.h"

#include "settings/settings_apply.h"

namespace mkwvk {

ON_SETTINGS(display, "fullscreen", "vsync", "upscaling") {
    take_setting(opts.fullscreen, now.fullscreen);   // (the window's too: fullscreen_tick takes F11's from it)
    take_setting(opts.vsync, now.vsync);   // (held while an Output resolution preview is under way: held_now)
    take_setting(opts.upscale, now.upscaling);   // (held where nothing is scaled: lock_upscaling)
}

} // namespace mkwvk
