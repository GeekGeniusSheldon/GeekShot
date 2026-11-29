// The Insert menu's Game speed row (#1633), on the Gameplay tab: how the game keeps time below 60 fps (host/nn_vi.c, option
// 0; the Quality presets set it). The tab's rows of the game itself (Field of view, Text speed and size, Skip title screen,
// Skip opening, Discord status) are the game's: game/menu/rows.c, added by game_rows.cpp. Then Pause in background, the
// game held while its window is behind another one or minimised (host/background_pause.c): it turns Mute in background on
// and Controller in background off, and keeps them so while it is on (menu/volume.cpp and menu/controller.cpp lock them).
#include "menu_module.h"

#include <string>

namespace mkwvk {

namespace {
const char* tx_speed(int v) { return v ? "Real time" : "Per frame"; }
MODULE_HINTS(hn_speed, 0, "A step each frame: the game slows down whenever it runs below 60 fps.",
             "Normal speed down to 15 fps, by taking longer steps.")
MODULE_HINTS(hn_pause_background, 0, "The game keeps running behind other windows.",
             "Mute in background is on and Controller in background is off while this is on.")
} // namespace

MENU_MODULE(gameplay) {
    menu::tab("gameplay")
        .row({.key = "game_speed",
              .label = "Game speed",
              .help = "How the game keeps time when it runs below 60 fps. 30 FPS always uses real-time game speed, even when Game speed is Per frame.",
              .value = &opts.realtime,
              .lo = 0, .hi = 1,
              .text = [](int v) { return std::string(tx_speed(v)); },
              .hint = hn_speed}, menu::before("bug_report").order(300))
        .row({.key = "pause_in_background",
              .label = "Pause in background",
              .help = "Stops the game while another window has the focus or the game's window is minimised: no picture, no "
                      "sound, and the PC's processor and graphics card left nearly idle. It goes on where it was when you "
                      "switch back. Turns Mute in background on, and Controller in background off: a paused game can't be "
                      "played from behind.",
              .kind = menu::Kind::Toggle,
              .value = &opts.pause_background,
              .lo = 0, .hi = 1,
              .preset_exempt = true,
              .hint = hn_pause_background,
              // (atomic stores: the game's and the mixer's threads read them through the option callback, vk_replay.cpp)
              .on_change = MENU_HOOK([](int v) {
                  __atomic_store_n(&pause_background_now, v, __ATOMIC_RELAXED);
                  if (!v) return;
                  __atomic_store_n(&opts.mute_background, 1, __ATOMIC_RELAXED);
                  __atomic_store_n(&opts.pad_background, 0, __ATOMIC_RELAXED);
              })},
             menu::before("bug_report").order(305));
}

} // namespace mkwvk
