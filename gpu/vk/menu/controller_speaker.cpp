// The Insert menu's Controller speaker (host/pad_speaker.c): on the Audio tab, the row that opens its page; on that page,
// the speaker's volume, the sync between it and the TV and headphones in the controller's jack. Where each kind of the
// game's sounds plays is the controller-speaker system mod's rows (game/mods/controller-speaker, drawn by
// gpu/vk/menu/game_rows.cpp). The keys are longshot_options.ini's pad_speaker_* lines and the host's HOS_PAD_SPEAKER_*
// switches' names; the host reads the values by gpu/vk/vk_api.h's HOS_OPT_PAD_SPEAKER_* (gpu/vk/vk_replay.cpp).
#include "menu_module.h"

#include <string>

#ifndef MENU_LAYOUT_ONLY
#include "menu/settings_apply.h"   // (#2434: MENU_SETTINGS)
#endif

namespace mkwvk {

namespace {
// (above 0 the controller waits, below 0 the TV's copy of its sounds does)

} // namespace


#ifndef MENU_LAYOUT_ONLY
// (#2434: these rows' values from the game's snapshot; they have no effect of their own, the renderer reads them where it uses them)
MENU_SETTINGS(controller_speaker_rows, "pad_speaker_volume", "pad_speaker_sync", "pad_speaker_headphones", "pad_speaker_headphone_volume") {
    take_setting(opts.pad_speaker_volume, now.pad_speaker_volume, 0, 200);
    take_setting(opts.pad_speaker_sync, now.pad_speaker_sync, -100, 150);
    take_setting(opts.pad_speaker_headphones, now.pad_speaker_headphones, 0, 2);
    take_setting(opts.pad_speaker_headphone_volume, now.pad_speaker_headphone_volume, 0, 100);
}
#endif

} // namespace mkwvk
