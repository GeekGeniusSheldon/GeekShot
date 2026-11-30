// The Insert menu's rows for the replay's caches (#1633), in the Debug tab's Developer section: Descriptor reuse and
// Sampler cache, which apply in play (vk_draw.cpp menu_debug_rows: told when either changes, and by vk_menu.cpp when the
// options are loaded). The call into the renderer is fenced from a layout-only build (MENU_LAYOUT_ONLY, MENU_HOOK).
#include "menu_module.h"

#ifndef MENU_LAYOUT_ONLY
#include "vk_draw.h"   // (menu_debug_rows)
#include "menu/settings_apply.h"
#endif

#include <string>

namespace mkwvk {

namespace {
#ifndef MENU_LAYOUT_ONLY
/// (either row changed: both told to the renderer, which applies them in play)
void debug_rows_changed(int) { menu_debug_rows(opts.descriptor_reuse, opts.sampler_cache); }
#endif
} // namespace


#ifndef MENU_LAYOUT_ONLY
// (#2434: both from the game's snapshot, told to the renderer once when either moved)
MENU_SETTINGS(replay_cache, "descriptor_reuse", "sampler_cache") {
    const bool reuse = take_setting(opts.descriptor_reuse, now.descriptor_reuse, 0, 1);
    const bool cache = take_setting(opts.sampler_cache, now.sampler_cache, 0, 1);
    if (reuse || cache) debug_rows_changed(0);
}
#endif

} // namespace mkwvk
