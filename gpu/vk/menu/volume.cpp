// The Insert menu's game volume rows (#1633): the Audio tab's first two, how loud the game plays and whether it is
// silent while another window has the focus. Mute in background is on, and locked on, while the Gameplay tab's Pause in
// background is (menu/gameplay.cpp): a held game makes no sound either way, and the moment before a hold is silent too.
#include "menu_module.h"

#include <string>

#ifndef MENU_LAYOUT_ONLY
#include "menu/settings_apply.h"   // (#2434: MENU_SETTINGS)
#endif

namespace mkwvk {

// (the volume the player's system adds on top: Windows' own on Windows, the desktop's mixer elsewhere)
#ifdef _WIN32
#define VOLUME_HELP "How loud the game plays. The game's own sound settings and Windows' volume still apply."
#else
#define VOLUME_HELP "How loud the game plays. The game's own sound settings and the system's volume still apply."
#endif


#ifndef MENU_LAYOUT_ONLY
// (#2434: these rows' values from the game's snapshot; they have no effect of their own, the renderer reads them where it uses them)
MENU_SETTINGS(volume_rows, "volume", "mute_in_background") {
    take_setting(opts.volume, now.volume, 0, 100);
    take_setting(opts.mute_background, now.mute_in_background, 0, 1);
}
#endif

} // namespace mkwvk
