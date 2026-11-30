// The Insert menu's GPU and memory section (#1633): the Graphics tab's last, the rows to change when something is wrong
// or on a card short of memory. GPU device, the graphics card the game runs on: vk_main.cpp pick_device counts the cards
// (gpu_device_names) and vk_menu.cpp menu_set_gpu_count sets the row's top to them and finds the card the options file saved
// (gpu_device_id=, gpu_choice.h). The card names ask the renderer. On the Debug tab's Developer section, ASTC as RGBA8
// (an AMD texture workaround that takes far more video memory).
#include "menu_module.h"

#include "menu/settings_apply.h"   // (#2434: MENU_SETTINGS)
#include "vk_internal.h"   // (gpu_device_names: vk_main.cpp pick_device)

#include <cstdio>
#include <string>

namespace mkwvk {

// (#2434: these rows' values from the game's snapshot, a restart row's from the start's; they have no effect of their own, the renderer reads them where it uses them)
MENU_SETTINGS(gpu_rows, "gpu_device", "astc_as_rgba8") {
    take_setting(opts.gpu_device, at_start.gpu_device, 0, 8);
    take_setting(opts.astc_rgba8, at_start.astc_as_rgba8, 0, 1);
}

} // namespace mkwvk
