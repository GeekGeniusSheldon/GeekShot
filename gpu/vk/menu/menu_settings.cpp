// The Insert menu's own settings (#1633): how large it is (on the Gameplay tab) and the keys and button that open it
// (on the Controls tab, after the bindings), and the key that opens the mods' command palette in play.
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
MENU_SETTINGS(menu_settings_rows, "menu_size", "menu_theme", "menu_shortcut", "controller_menu_button", "compact_menu_key", "command_palette_key") {
    take_setting(opts.menu_size, now.menu_size, 1, 3);
    take_setting(opts.menu_theme, now.menu_theme, 0, 1);
    take_setting(opts.menu_shortcut, now.menu_shortcut, 0, 2);
    take_setting(opts.pad_menu, now.controller_menu_button, 0, 3);
    take_setting(opts.compact_menu_key, now.compact_menu_key, 0, 1);
    take_setting(opts.palette_key, now.command_palette_key, 0, 8);
}
#endif

} // namespace mkwvk
