// The Insert menu's Set up for a weak laptop (#1633), last in the Debug tab's Developer section, on integrated graphics only:
// Minimum's rows and mip trimming, then lighter still (the game's own upscaler at 33%, the plain window scale, Intel's shaders
// one at a time and quick compute builds). The action is the menu's own (vk_menu.cpp weak_laptop_apply: a preset, the
// samplers, the restart question, the save; menu_module.h). Fenced from a layout-only build (MENU_LAYOUT_ONLY, MENU_HOOK).
#include "menu_module.h"

#ifndef MENU_LAYOUT_ONLY
#include "menu/settings_apply.h"   // (#2434: MENU_PRESS)
#include "vk_internal.h"   // (dev: the GPU's type)
#endif

#include <string>

namespace mkwvk {

namespace {
#ifndef MENU_LAYOUT_ONLY
   // (integrated graphics)
#endif
} // namespace


#ifndef MENU_LAYOUT_ONLY
// (#2434: its buttons by their keys, apart from the rows: the game's typed press)
MENU_PRESS(weak_laptop, "weak_laptop", false) { weak_laptop_apply(); }
#endif

} // namespace mkwvk
