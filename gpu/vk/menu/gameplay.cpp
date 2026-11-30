// The Gameplay tab's Game speed (#1633, system/gameplay's game_speed): how the game keeps time below 60 fps (host/nn_vi.c;
// the Quality presets set it). The renderer keeps its value for Set up for a weak laptop (vk_menu.cpp weak_laptop_apply).
#include "menu_module.h"

#include <string>

#include "menu/settings_apply.h"   // (#2434: MENU_SETTINGS)

namespace mkwvk {

// (#2434: these rows' values from the game's snapshot; they have no effect of their own, the renderer reads them where it uses them)
MENU_SETTINGS(gameplay_rows, "game_speed") { take_setting(opts.realtime, now.game_speed, 0, 1); }

} // namespace mkwvk
