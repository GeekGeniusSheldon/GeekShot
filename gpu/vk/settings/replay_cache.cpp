// The Insert menu's rows for the replay's caches (#1633), in the Debug tab's Developer section: Descriptor reuse and
// Sampler cache, which apply in play (vk_draw.cpp debug_rows_apply: told at the start pass and when either changes).
#include "settings/module.h"

#include "vk_draw.h"   // (debug_rows_apply)
#include "settings/settings_apply.h"

#include <string>

namespace mkwvk {

// (#2434: both from the game's snapshot, told to the renderer, which applies them in play: at the start pass (what the run
// starts with), then once when either moved)
ON_SETTINGS(replay_cache, "descriptor_reuse", "sampler_cache") {
    static int told = -1;   // (the two as told last: descriptor_reuse's bit, then sampler_cache's; -1 none yet)
    const int rows = (now.descriptor_reuse != 0 ? 1 : 0) | (now.sampler_cache != 0 ? 2 : 0);
    if (rows == told) return;
    told = rows;
    debug_rows_apply(now.descriptor_reuse, now.sampler_cache);
}

} // namespace mkwvk
