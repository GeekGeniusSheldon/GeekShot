// The Insert menu's game volume rows (#1633): the Audio tab's first two, how loud the game plays and whether it is
// silent while another window has the focus. Mute in background is on, and locked on, while the Gameplay tab's Pause in
// background is (menu/gameplay.cpp): a held game makes no sound either way, and the moment before a hold is silent too.
#include "menu_module.h"

#include <string>

namespace mkwvk {

namespace {
// (the Mute in background row's hint: while Pause in background is on, why it is on; no hint otherwise. Its variants end
// at 1, as menu_module.h hint_in's: the menu walks variant 1, 2, ... until nullptr to size the help)
const char* hn_mute_background(int v, int variant) {
    (void)v;
    static const char* const note = "On while Pause in background (Gameplay tab) is on.";
    if (variant <= 0) return opts.pause_background ? note : nullptr;
    return variant == 1 ? note : nullptr;
}
} // namespace

MENU_MODULE(volume) {
    menu::tab("audio")
        .row({.key = "volume",
              .label = "Volume",
              .help = "How loud the game plays. The game's own sound settings and Windows' volume still apply.",
              .kind = menu::Kind::Slider,
              .value = &opts.volume,
              .lo = 0, .hi = 100,
              .step = 5,
              .preset_exempt = true,
              .text = menu_text::percent}, menu::before("output_device"))
        .row({.key = "mute_in_background",
              .label = "Mute in background",
              .help = "Silences the game while another window has the focus. The sound comes back when you switch to the game.",
              .kind = menu::Kind::Toggle,
              .value = &opts.mute_background,
              .lo = 0, .hi = 1,
              .preset_exempt = true,
              // (Pause in background first, menu/gameplay.cpp: turning it on turns this on, and this stays on while it is
              // on, a hand-edited longshot_options.ini included; vk_replay.cpp's option answers on for both)
              .locked = [] { return opts.pause_background ? "On while Pause in background (Gameplay tab) is on." : nullptr; },
              .hint = hn_mute_background,
              .sync = [] { return opts.pause_background ? 1 : opts.mute_background; }}, menu::before("output_device"));
}

} // namespace mkwvk
