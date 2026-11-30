// The Insert menu's Game speed row (#1633), on the Gameplay tab: how the game keeps time below 60 fps (host/nn_vi.c, option
// 0; the Quality presets set it). The tab's rows of the game itself (Field of view, Text speed and size, Skip title screen,
// Skip opening, Discord status) are its system mods' settings, added by game_rows.cpp. Then Pause in background
// (system/gameplay's pause_in_background), the game held while its window is behind another one or minimised
// (host/background_pause.c): while it is on, the host's sound stays off behind other windows and the controller does not
// play from behind (host/nn_audio.c, host/nn_hid.c), whatever Mute and Controller in background say.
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
MENU_SETTINGS(gameplay_rows, "game_speed", "pause_in_background") {
    take_setting(opts.realtime, now.game_speed, 0, 1);
    take_setting(opts.pause_background, now.pause_in_background, 0, 1);
}
#endif

} // namespace mkwvk
