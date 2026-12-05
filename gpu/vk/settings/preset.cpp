// The Insert menu's Quality preset (#1633), the Graphics tab's first row: the rows a GPU with that much memory runs well with,
// or Auto (this PC), chosen for this PC's graphics card, memory and screen. The rows a preset sets, Custom once one of them
// is changed, Auto's choice at a start and its tuning in play are the game's (longshot-game engine_rules); the renderer
// keeps what it reports of this PC (auto_settings.h's choice and fingerprint, its capabilities) and what it measures in play
// (vk_auto.cpp auto_tune_measure: auto_tuning).
#include "settings/module.h"

#include "settings/preset.h"

namespace mkwvk {

::auto_settings::Choice auto_choice;   // (tier 0: no profile yet, before the card is known)
uint64_t auto_fp = 0;                  // (this PC's hardware, auto_for_gpu)
::auto_settings::Tuning auto_tuning;   // (the play windows measured since the last verdict, auto_tune_measure)

} // namespace mkwvk
