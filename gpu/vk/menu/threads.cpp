// The Insert menu's rows for the renderer's threads and queues (#1633), in the Debug tab's Developer section: Threaded
// rendering (threaded_rendering.h: the render thread and the recorder thread, one row: On both, Auto by the cores, Off; its
// texts V-Sync's, tx_vsync; read once at the start, vk_menu.cpp threaded_choice), Present queue (the presents on a queue of
// their own, vk_main.cpp create_device; off by default since #1549, here so a player can try it) and Game queue priority
// (the replay's queue at global priority low, device_policy.h replay_queue_priority: none by default, Low here for a player
// to try where it was measured; RX_VK_QUEUE_PRIORITY holds it for the run). The rows are the developer system mod's
// (game/mods/developer/mod.toml).
#include "menu_module.h"

#ifndef MENU_LAYOUT_ONLY
#include "device_policy.h"   // (queue_priority_switch_row: RX_VK_QUEUE_PRIORITY read as the device reads it)
#endif

#include "threaded_rendering.h"
#include <string>

#ifndef MENU_LAYOUT_ONLY
#include "menu/settings_apply.h"   // (#2434: MENU_SETTINGS)
#endif

namespace mkwvk {

#ifndef MENU_LAYOUT_ONLY
// (#2434: these rows' values from the game's snapshot, a restart row's from the start's; they have no effect of their own, the renderer reads them where it uses them)
MENU_SETTINGS(threads_rows, "threaded_rendering", "present_queue", "game_queue_priority") {
    take_setting(opts.threaded_rendering, at_start.threaded_rendering, 0, 2);
    take_setting(opts.present_queue, at_start.present_queue, 0, 1);
    take_setting(opts.game_queue_priority, at_start.game_queue_priority, 0, 1);
}

namespace {
/// (Game queue priority locked while RX_VK_QUEUE_PRIORITY holds it: set to a value the device takes, device_policy_env's
/// level name or off word, it chooses the replay's queue's level for the run over the row)
const char* lock_game_queue_priority() {
    return queue_priority_switch_row([](const char* name) -> const char* { return getenv(name); }) >= 0
               ? "Set by RX_VK_QUEUE_PRIORITY (longshot_env.txt or the environment): remove that line to choose here."
               : nullptr;
}
} // namespace
MENU_LOCK(lock_game_queue_priority, "game_queue_priority")
#endif

} // namespace mkwvk
