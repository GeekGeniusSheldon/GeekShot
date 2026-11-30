// The Quality preset's renderer part (#1633): the rows each preset sets are the game's (engine_rules preset_lines); the
// renderer keeps Auto (this PC)'s state, chosen for this PC's graphics card, memory and screen (auto_settings.h) and
// tuned in play (vk_menu.cpp menu_auto_tune), and a chosen preset's mip trimming (gpu/vk/menu/preset.h).
#include "menu_module.h"

#include "menu/preset.h"

namespace mkwvk {

// (longshot) the Quality preset "Auto (this PC)", kAutoPreset: the profile menu_auto_for_gpu chose for this PC (auto_settings.h)
::auto_settings::Choice auto_choice;   // (tier 0: no profile yet, before the card is known)
uint64_t auto_for = 0;               // (the fingerprint of the hardware the options' Auto settings were chosen for: auto_for=)
uint64_t auto_fp = 0;                // (this PC's, menu_auto_for_gpu)
uint64_t auto_tuned = 0;             // (the fingerprint the measured tuning in play finished for: auto_tuned=)
::auto_settings::Tuning auto_tuning;   // (the measured tuning in play, menu_auto_tune; its steps kept as auto_steps=)
/// Auto (this PC) chosen (on the row, a first start, the hardware changed): the renderer's part, its tier's mip
/// trimming and its tuning begun again. The rows are the game's (engine_rules preset_lines)
void auto_chosen() {
    if (auto_choice.tier >= 1) opts.budget = auto_choice.tier;
    auto_tuned = 0;   // (chosen again: measured again in play)
    auto_tuning = {};
    auto_for = auto_fp;   // (chosen for this PC, whether at a start or on the menu's row)
}

} // namespace mkwvk
