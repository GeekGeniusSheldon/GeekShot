// The Headset row (docs/dev/reference/headset.md): the graphics area mod's setting (game/mods/graphics/mod.json), after GPU
// device. Read at the start alone (vk_headset.cpp asked): the instance and the device are made with what the headset's
// runtime asks for, so the renderer holds the start's value.
#include "menu_module.h"
#ifndef MENU_LAYOUT_ONLY
#include "menu/settings_apply.h"   // (#2434: MENU_SETTINGS)
#endif

namespace mkwvk {

#ifndef MENU_LAYOUT_ONLY
// (#2434: the row's value from the start's snapshot, a restart row's; it has no effect of its own)
MENU_SETTINGS(headset_rows, "headset") { take_setting(opts.headset, at_start.headset, 0, 1); }
#endif

} // namespace mkwvk
